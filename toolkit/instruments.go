package main

import (
	"encoding/binary"
	"errors"
	"fmt"
	"math"
	"slices"
	"strings"
)

// 线序和寄存器内容都由主机编译. MCU 只收已经能直接使用的映像.
var profiles = []string{"register", "pcf8574", "lm75", "mpu6050", "at24c02"}
var dividers = []uint16{1, 4, 16, 64, 256, 1024}

type digitalStep struct {
	Levels string
	Ticks  int
}

func (a labArgs) targetImage() ([]byte, error) {
	kind := slices.Index(profiles, strings.ToLower(a.Device))
	if a.Device == "" {
		kind = 0
	}
	if kind < 0 {
		return nil, errors.New("不支持的 I²C 模板")
	}
	addr := a.Address
	if addr == 0 {
		addr = []byte{0x32, 0x20, 0x48, 0x68, 0x50}[kind]
	}
	if addr < 8 || addr > 119 {
		return nil, errors.New("从机 7 位地址为 8 到 119")
	}
	p := make([]byte, 260)
	p[0], p[1], p[2] = 1, addr, byte(kind)
	if a.ReadOnly {
		p[3] = 1
	}
	regs := p[4:]
	switch kind {
	case 1:
		regs[0] = 255
	case 2:
		// LM75 温度为大端有符号数, 0.5 度一步. 指针值 0 到 3 每项留两字节.
		temp := 25.0
		if a.Celsius != nil {
			temp = *a.Celsius
		}
		if temp < -55 || temp > 125 {
			return nil, errors.New("LM75 温度范围 -55 到 125 °C")
		}
		binary.BigEndian.PutUint16(regs, uint16(int16(math.Round(temp*2))<<7))
		regs[4], regs[6] = 75, 80
	case 3:
		regs[0x75] = 0x68
		regs[0x6b] = 0x40
		regs[0x3f] = 0x40
		if a.Axes != nil {
			if len(a.Axes) != 3 {
				return nil, errors.New("加速度请给出 X, Y, Z 三个原始码")
			}
			for i, v := range a.Axes {
				binary.BigEndian.PutUint16(regs[0x3b+2*i:], uint16(v))
			}
		}
	case 4:
		for i := range regs {
			regs[i] = 255
		}
	}
	data, e := unhex(a.Data)
	if e != nil || len(data)+int(a.Offset) > 256 {
		return nil, errors.New("初始寄存器须为 HEX, 不超过 256 字节")
	}
	copy(regs[a.Offset:], data)
	return p, nil
}

func (a labArgs) patternData() ([]byte, error) {
	pins, e := ports(a.Pins...)
	if e != nil {
		return nil, e
	}
	if len(pins) == 0 || len(pins) > 16 || a.Hz < 1 || a.Hz > 200000 {
		return nil, errors.New("请选择同一端口的 1 到 16 根引脚, 步频 1 到 200000 Hz")
	}
	bank := pins[0] >> 4
	var mask uint16
	for _, v := range pins {
		if v>>4 != bank || bank > 9 {
			return nil, errors.New("时序输出必须在同一个端口组内")
		}
		mask |= 1 << (v & 15)
	}
	kind, limit := byte(1), 1000
	if a.Loop {
		kind, limit = 2, 256
	}
	p := le.AppendUint32(le.AppendUint16([]byte{kind, bank}, mask), a.Hz)
	if len(a.Segments) == 0 {
		return nil, errors.New("请添加电平段")
	}
	for _, step := range a.Segments {
		if len(step.Levels) != len(pins) || step.Ticks <= 0 || step.Ticks > limit {
			return nil, errors.New("电平位数应与引脚数相同, 每段至少 1 步, 总长单次 1000 步或循环 256 步")
		}
		limit -= step.Ticks
		var bits uint16
		for i, b := range []byte(step.Levels) {
			if b == '1' {
				bits |= 1 << (pins[i] & 15)
			} else if b != '0' {
				return nil, errors.New("电平只能填 0 和 1")
			}
		}
		for j := 0; j < step.Ticks; j++ {
			p = le.AppendUint16(p, bits)
		}
	}
	return p, nil
}

func (a labArgs) instrument(op string) (byte, []byte, error) {
	switch op {
	case "i2cSlave":
		v, e := a.targetImage()
		return 0x67, v, e
	case "i2cSlaveStatus":
		return 0x67, nil, nil
	case "i2cSlaveStop":
		return 0x67, []byte{0}, nil
	case "regRead":
		return 0x67, []byte{3}, nil
	case "regWrite":
		data, e := unhex(a.Data)
		if e != nil || len(data) < 1 || len(data)+int(a.Offset) > 256 {
			return 0, nil, errors.New("寄存器写入需要 1 到 256 字节 HEX, 不可越界")
		}
		return 0x67, append([]byte{2, a.Offset}, data...), nil
	case "spiSlave":
		data, e := unhex(a.Data)
		if e != nil || len(data) < 1 || len(data) > 128 || a.Mode > 3 {
			return 0, nil, errors.New("请输入 1 到 128 字节 HEX 回复, 模式 0 到 3")
		}
		return 0x68, append([]byte{1, a.Mode}, data...), nil
	case "spiSlaveStatus":
		return 0x68, nil, nil
	case "spiSlaveStop":
		return 0x68, []byte{0}, nil
	case "pattern":
		p, e := a.patternData()
		return 0x69, p, e
	case "patternStatus":
		return 0x69, nil, nil
	case "patternStop":
		return 0x69, []byte{0}, nil
	case "meter":
		pin, e := portCode(a.Pin)
		if e != nil {
			return 0, nil, e
		}
		if a.Divider == 0 {
			a.Divider = 1
		}
		scale := slices.Index(dividers, a.Divider)
		if a.Samples == 0 {
			a.Samples = 16
		}
		if scale < 0 || a.Samples > 1024 {
			return 0, nil, errors.New("捕获 1 到 1024 个周期, 分频 1, 4, 16, 64, 256 或 1024")
		}
		return 0x6a, le.AppendUint16([]byte{pin, byte(scale)}, a.Samples), nil
	case "meterStatus":
		return 0x6a, nil, nil
	case "meterStop":
		return 0x6a, []byte{0}, nil
	}
	return 0, nil, fmt.Errorf("未知仪器 %s", op)
}

func instrumentResult(cmd byte, p, raw []byte) (any, error) {
	switch cmd {
	case 0x67:
		if len(p) == 1 && p[0] == 3 {
			if len(raw) != 256 {
				return nil, badSize
			}
			return object{"Data": fmt.Sprintf("% X", raw)}, nil
		}
		if len(raw) != 20 || int(raw[1]) >= len(profiles) {
			return nil, badSize
		}
		return object{"Running": raw[0] != 0, "Address": raw[0], "Device": profiles[raw[1]], "ReadOnly": raw[2] != 0, "Cursor": raw[3], "RX": le.Uint32(raw[4:]), "TX": le.Uint32(raw[8:]), "Starts": le.Uint32(raw[12:]), "Stops": le.Uint32(raw[16:])}, nil
	case 0x68:
		if len(raw) < 8 || len(raw) > 136 {
			return nil, badSize
		}
		return object{"Running": raw[1] != 0, "Mode": raw[0], "Length": raw[1], "Index": raw[2], "Error": raw[3], "Received": le.Uint32(raw[4:]), "Data": fmt.Sprintf("% X", raw[8:])}, nil
	case 0x69:
		if len(raw) != 24 {
			return nil, badSize
		}
		pins := []string{}
		for bit := byte(0); bit < 16; bit++ {
			if le.Uint32(raw[20:])&(1<<bit) != 0 {
				pins = append(pins, portName(raw[16]<<4|bit))
			}
		}
		return object{"Running": raw[0] != 0, "Loop": raw[4] != 0, "Hz": le.Uint32(raw[8:]), "Ticks": le.Uint32(raw[12:]), "Pins": pins}, nil
	case 0x6a:
		if len(raw) < 36 || len(raw) > 228 || (len(raw)-36)%8 != 0 {
			return nil, badSize
		}
		v := object{"Active": raw[0] != 0}
		if raw[0] == 0 {
			return v, nil
		}
		v["Pin"] = portName(raw[0])
		for i, k := range []string{"Clock", "Samples", "Count", "Error", "PeriodTicks", "HighTicks", "MinTicks", "MaxTicks"} {
			v[k] = le.Uint32(raw[4+i*4:])
		}
		v["Running"] = v["Count"] != v["Samples"] && v["Error"] == uint32(0)
		// 频率、占空比和脉宽在主机换算, 也保留每个边沿的原始计数.
		ticks := [][2]uint32{}
		var period, high float64
		for i := 36; i < len(raw); i += 8 {
			pair := [2]uint32{le.Uint32(raw[i:]), le.Uint32(raw[i+4:])}
			if pair[0] <= pair[1] || pair[1] == 0 {
				return nil, badSize
			}
			ticks = append(ticks, pair)
			period += float64(pair[0])
			high += float64(pair[1])
		}
		v["Captures"] = ticks
		if len(ticks) > 0 {
			clock := float64(le.Uint32(raw[4:])) * float64(len(ticks))
			if clock == 0 {
				return nil, badSize
			}
			v["Frequency"] = clock / period
			v["Duty"] = high * 100 / period
			v["HighUS"] = high * 1e6 / clock
			v["LowUS"] = (period - high) * 1e6 / clock
			v["PeriodUS"] = period * 1e6 / clock
		}
		return v, nil
	}
	return nil, badSize
}
