package main

import (
	"bytes"
	"context"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"hash/crc32"
	"io"
	"net/http"
	"os"
	"slices"
	"strconv"
	"strings"
	"time"
)

type pwmOutput struct {
	Pin  string
	Hz   uint32
	Duty uint16
	Stop bool
}

type labArgs struct {
	Session, Start, Before            uint32
	FlushSeconds                      uint16
	Analyze, VCD                      bool
	Baud                              uint32
	Decode, UARTFormat                string
	TriggerPin, Levels                string
	PreTrigger, TimeoutMS             uint16
	Device                            string
	Offset                            byte
	ReadOnly, Loop                    bool
	Celsius                           *float64
	Axes                              []int16
	Segments                          []digitalStep
	Divider                           uint16
	NewName                           string
	Overwrite                         bool
	Minutes                           *uint16
	Outputs                           []pwmOutput
	ReferenceMV                       uint16
	Points                            uint32
	Values                            []uint16
	Pin, Drive, Pattern               string
	Pins, Bits                        []string
	LED, BeepMS, Code                 *uint16
	BeepHold                          bool
	Hz                                uint32
	Duty, Samples                     uint16
	SCL, SDA, Clock, MOSI, MISO, CS   string
	Address, Read, Mode, HalfUS       byte
	Data                              string
	Keep                              []string
	Trigger, ID, Prefix, RXPin, TXPin string
	Once                              bool
	Interval                          uint32
	Threshold                         uint16
	Actions                           []ruleAction
	Slot                              int
	Name                              string
	Content                           []byte
}

type object = map[string]any

// 用芯片的端口名编码, 具体能否用还要看板端的占用表.
func portCode(name string) (byte, error) {
	if len(name) == 4 && (name[0] == 'P' || name[0] == 'p') && name[1] >= '0' && name[1] <= '8' {
		bit, e := strconv.ParseUint(name[2:], 10, 4)
		if e == nil {
			return (name[1]-'0')<<4 | byte(bit), nil
		}
	}
	return 0, fmt.Errorf("引脚 %q 无效, 请用 P101 这样的端口名", name)
}
func portName(pin byte) string { return fmt.Sprintf("P%d%02d", pin>>4, pin&15) }
func ports(names ...string) ([]byte, error) {
	p := make([]byte, 0, len(names))
	for _, name := range names {
		code, e := portCode(name)
		if e != nil {
			return nil, e
		}
		if slices.Contains(p, code) {
			return nil, fmt.Errorf("重复选择 %s", name)
		}
		p = append(p, code)
	}
	return p, nil
}
func unhex(s string) ([]byte, error) {
	p, err := hex.DecodeString(strings.Join(strings.Fields(s), ""))
	if err != nil {
		return nil, errors.New("请输入完整的 HEX 字节")
	}
	return p, nil
}

var keepNames = []string{"can", "rs485", "ttl", "led"}

func (a labArgs) request(op string) (byte, []byte, error) {
	fail := func(msg string) (byte, []byte, error) { return 0, nil, errors.New(msg) }
	if a.reference() < 1800 || a.reference() > 5500 {
		return fail("参考电压应为 1800 到 5500 mV")
	}
	switch op {
	case "logicRecord":
		return a.logicRequest()
	case "logicStop":
		return 0x6e, []byte{0}, nil
	case "logicStatus":
		return 0x6e, nil, nil
	case "resources":
		return 0x6d, nil, nil
	case "i2cSlave", "i2cSlaveStatus", "i2cSlaveStop", "regWrite", "regRead", "spiSlave", "spiSlaveStatus", "spiSlaveStop", "pattern", "patternStatus", "patternStop", "meter", "meterStatus", "meterStop":
		return a.instrument(op)
	case "temperature":
		return 0x5f, nil, nil
	case "adcStatus":
		return 0x65, nil, nil
	case "adcStop":
		return 0x65, []byte{0}, nil
	case "adcCapture", "adcRecord":
		names := a.Pins
		if len(names) == 0 {
			names = []string{a.Pin}
		} else if a.Pin != "" {
			return fail("Pin 和 Pins 选一种")
		}
		if len(names) > 4 {
			return fail("一次定时扫描最多四路")
		}
		codes, e := ports(names...)
		if e != nil {
			return 0, nil, e
		}
		lanes := uint32(len(names))
		if a.Hz == 0 || a.Hz > 100000/lanes {
			return fail("总采样率上限 100000 点/秒")
		}
		if op == "adcCapture" {
			if a.Hz < 100 || a.Samples < 2 || uint32(a.Samples)*lanes > 2048 || a.Points != 0 {
				return fail("抓取每路至少 100 Hz 和 2 点, 合计最多 2048 点")
			}
			p := le.AppendUint32(le.AppendUint16([]byte{128, codes[0]}, a.Samples), a.Hz)
			return 0x57, append(p, codes[1:]...), nil
		}
		if a.Samples != 0 || a.Points == 1 || a.Points > 7680*236/lanes || (a.Hz*lanes > 5000 && (a.Points < 2 || a.Points*lanes > 2048)) {
			return fail("记录用每路 Points, 总速率超过 5000 时至多 2048 点, 不支持写满")
		}
		p := le.AppendUint32(le.AppendUint32([]byte{codes[0]}, a.Hz), a.Points)
		return 0x65, append(le.AppendUint16(p, a.reference()), codes[1:]...), nil
	case "pwmGroup":
		if len(a.Outputs) < 1 || len(a.Outputs) > 12 {
			return fail("请配置 1 到 12 个 PWM 输出")
		}
		var group []byte
		for _, v := range a.Outputs {
			action := "pwm"
			if v.Stop {
				action = "pwmOff"
			}
			_, p, e := (labArgs{Pin: v.Pin, Hz: v.Hz, Duty: v.Duty}).request(action)
			if e != nil {
				return 0, nil, e
			}
			group = append(group, p...)
		}
		return 0x56, group, nil
	case "board":
		if a.LED == nil && a.BeepMS == nil && !a.BeepHold {
			return 0x52, nil, nil
		}
		p := []byte{0, 0, 255, 255}
		if a.LED != nil {
			if *a.LED > 7 {
				return fail("LED 为 0 到 7 的位图")
			}
			p[0], p[1] = 7, byte(*a.LED)
		}
		if a.BeepHold {
			if a.BeepMS != nil {
				return fail("持续鸣响和定时蜂鸣不能同时设置")
			}
			// 不改旧命令的 FFFF 语义, 持续鸣响单独加一个标记.
			p = append(p, 1)
		}
		if a.BeepMS != nil {
			if *a.BeepMS > 65534 {
				return fail("蜂鸣时长为 0 到 65534 ms")
			}
			le.PutUint16(p[2:], *a.BeepMS)
		}
		return 0x52, p, nil
	case "adc":
		names := a.Pins
		if len(names) == 0 {
			names = []string{a.Pin}
		}
		if len(names) > 16 {
			return fail("最多一次读 16 路")
		}
		p, e := ports(names...)
		return 0x53, p, e
	case "dac", "dacOff":
		v := uint16(65535)
		if op == "dac" {
			if a.Code == nil || *a.Code > 4095 {
				return fail("DAC Code 应为 0 到 4095")
			}
			v = *a.Code
		}
		return 0x58, le.AppendUint16(nil, v), nil
	case "i2c", "scan":
		p := []byte{0x48, 0x49}
		if a.SCL != "" || a.SDA != "" {
			var e error
			p, e = ports(a.SCL, a.SDA)
			if e != nil {
				return 0, nil, e
			}
		}
		if op == "scan" {
			return 0x5c, p, nil
		}
		tx, e := unhex(a.Data)
		if e != nil || len(tx) > 128 || a.Read > 128 || a.Address < 8 || a.Address > 119 {
			return fail("I²C 地址为 8 到 119, 读写各最多 128 字节")
		}
		return 0x54, append(append(p, a.Address, a.Read), tx...), nil
	case "spi":
		names := []string{a.Clock, a.MOSI, a.MISO}
		if a.CS != "" {
			names = append(names, a.CS)
		}
		p, e := ports(names...)
		if e != nil {
			return 0, nil, e
		}
		if len(p) == 3 {
			p = append(p, 255)
		}
		if a.HalfUS == 0 {
			a.HalfUS = 4
		}
		tx, e := unhex(a.Data)
		if e != nil || len(tx) == 0 || len(tx) > 256 || a.Mode > 3 || a.HalfUS > 40 {
			return fail("SPI 模式 0 到 3, 1 到 256 字节, 半周期延时 1 到 40 µs")
		}
		return 0x55, append(append(p, a.Mode, a.HalfUS), tx...), nil
	case "waveStatus":
		return 0x5e, nil, nil
	case "waveStop":
		return 0x5e, []byte{0}, nil
	case "wave":
		if a.Hz == 0 || a.Hz > 20000 || len(a.Values) < 2 || len(a.Values) > 256 {
			return fail("每秒更新 1 到 20000 点, 每周期 2 到 256 点")
		}
		p := le.AppendUint32(nil, a.Hz)
		for _, code := range a.Values {
			if code > 4095 {
				return fail("每点输出码为 0 到 4095")
			}
			p = le.AppendUint16(p, code)
		}
		return 0x5e, p, nil
	case "pwmList":
		return 0x56, nil, nil
	case "pwm", "pwmOff":
		pin, e := portCode(a.Pin)
		if e != nil {
			return 0, nil, e
		}
		if op == "pwmOff" {
			a.Hz = 0
			a.Duty = 0
		} else if a.Hz < 1 || a.Hz > 1000000 || a.Duty == 0 || a.Duty >= 1000 {
			return fail("PWM 频率 1 到 1000000 Hz, Duty 为千分之 1 到 999")
		}
		return 0x56, le.AppendUint16(le.AppendUint32([]byte{pin}, a.Hz), a.Duty), nil
	case "scope":
		if err := a.validateDecode(len(a.Pins)); err != nil {
			return 0, nil, err
		}
		codes, e := ports(a.Pins...)
		if e != nil {
			return 0, nil, e
		}
		if len(codes) == 0 {
			return fail("至少选择一个采样脚")
		}
		for _, pin := range codes {
			if pin>>4 != codes[0]>>4 {
				return fail("请在同一个端口组内选采样脚")
			}
		}
		drive := byte(255)
		if a.Drive != "" {
			drive, e = portCode(a.Drive)
			if e != nil {
				return 0, nil, e
			}
			if len(a.Pattern) < 1 || len(a.Pattern) > 2047 || strings.Trim(a.Pattern, "01") != "" {
				return fail("Pattern 请填写 1 到 2047 个 0 或 1")
			}
			a.Samples = uint16(len(a.Pattern) + 1)
		} else if a.Pattern != "" {
			return fail("播放序列需要指定 Drive")
		}
		if a.Samples < 2 || a.Samples > 2048 || a.Hz < 100 || a.Hz > 200000 {
			return fail("采样 2 到 2048 点, 100 到 200000 Hz")
		}
		p := le.AppendUint32(le.AppendUint16([]byte{codes[0] >> 4, drive}, a.Samples), a.Hz)
		if drive != 255 {
			p = append(p, make([]byte, (a.Samples+7)/8)...)
			for i, v := range a.Pattern {
				if v == '1' {
					p[8+i/8] |= 1 << (i % 8)
				}
			}
		}
		return 0x57, p, nil
	case "runtime":
		return 0x66, nil, nil
	case "historyClear":
		return 0x66, []byte("HCLR"), nil
	case "checkpoint":
		return 0x66, []byte{1}, nil
	case "historyInterval":
		if a.Minutes == nil || *a.Minutes > 1440 {
			return fail("快照间隔为 0 到 1440 分钟, 0 关闭定时写入")
		}
		return 0x5a, le.AppendUint16([]byte{3}, *a.Minutes), nil
	case "profile":
		return 0x5a, nil, nil
	case "restore":
		return 0x5a, []byte{2}, nil
	case "clear":
		return 0x5a, []byte{1, 0}, nil
	case "save":
		var mask byte
		for _, name := range a.Keep {
			k := slices.Index(keepNames, name)
			if k < 0 {
				return fail("配置可保存 can, rs485, ttl, led")
			}
			mask |= 1 << k
		}
		if mask == 0 {
			return fail("请选择记忆项目")
		}
		return 0x5a, []byte{1, mask}, nil
	case "presets":
		return 0x5d, nil, nil
	case "presetRun", "presetSave", "presetDelete":
		if op == "presetSave" && a.Slot > 4 {
			return fail("Data Flash 的第 5 到 7 块已留给运行快照")
		}
		if a.Slot < 1 || a.Slot > 7 {
			return fail("Data Flash 规则槽为 1 到 7")
		}
		p := []byte{byte(a.Slot), 0}
		if op == "presetDelete" {
			return 0x5d, p, nil
		}
		if op == "presetRun" {
			p[1] = 1
			return 0x5d, p, nil
		}
		code, err := a.compile()
		if err != nil {
			return 0, nil, err
		}
		if len(code) > 988 || len(a.Name) == 0 || len(a.Name) > 24 {
			return fail("名称 1 到 24 字节, 规则最多 988 字节")
		}
		p[1] = 2
		v := make([]byte, 36)
		copy(v, "RUL1")
		le.PutUint16(v[8:], uint16(len(code)))
		v[10] = byte(len(a.Name))
		copy(v[12:], a.Name)
		v = append(v, code...)
		le.PutUint32(v[4:], crc32.ChecksumIEEE(v[8:]))
		return 0x5d, append(p, v...), nil
	case "rule":
		return 0x59, nil, nil
	case "disarm":
		return 0x59, []byte{0}, nil
	case "arm":
		p, e := a.compile()
		return 0x59, p, e
	}
	return fail("未知仪器操作")
}

func profileStatus(p []byte) (any, error) {
	if len(p) != 69 {
		return nil, badSize
	}
	v := object{"Version": le.Uint32(p[4:]), "LED": p[9], "BootError": p[68]}
	keep := []string{}
	for i, name := range keepNames {
		if p[8]&(1<<i) != 0 {
			keep = append(keep, name)
		}
	}
	v["Keep"] = keep
	if p[30] != 0 {
		raw := make([]byte, 208)
		copy(raw, p[16:32])
		cfg, e := decodeConfig(raw)
		if e != nil {
			return nil, e
		}
		v["CAN"] = cfg
	}
	list := make([]byte, 195)
	for i, kind := range p[10:13] {
		if kind != 0 {
			s := list[i*65:]
			s[0] = kind
			copy(s[1:13], p[32+12*i:])
			s[13] = 1
		}
	}
	state, e := decodePorts(list)
	v["Ports"] = state
	return v, e
}

func (b board) labQuery(ctx context.Context, cmd byte, p []byte, a labArgs) (any, error) {
	// 板端按整组采样, 不在排针上的位会被清零. 先按板子返回的引脚表
	// 核对请求, 才不会把保留脚误报成一直为低电平.
	if (cmd == 0x57 && p[0] != 128) || (cmd == 0x6e && len(p) > 1) {
		raw, err := b.query(0x50, nil)
		if err != nil {
			return nil, err
		}
		pins, err := decodePins(raw)
		if err != nil {
			return nil, err
		}
		for _, name := range a.Pins {
			if !slices.ContainsFunc(pins, func(pin pinState) bool {
				return pin.Mode != "fixed" && pin.Name != "P200" && strings.EqualFold(name, pin.Name)
			}) {
				return nil, fmt.Errorf("%s 不在可采样的排针上", name)
			}
		}
	}
	request := p
	if cmd == 0x57 {
		var err error
		request, err = a.traceRequest(p)
		if err != nil {
			return nil, err
		}
	}
	raw, e := b.query(cmd, request)
	if e != nil {
		return nil, e
	}
	switch cmd {
	case 0x6e:
		return logicStatus(raw)
	case 0x6d:
		return resources(raw)
	case 0x67, 0x68, 0x69, 0x6a:
		return instrumentResult(cmd, p, raw)
	case 0x66:
		if len(raw) != 76 {
			return nil, badSize
		}
		return object{"Minutes": le.Uint32(raw), "Error": le.Uint32(raw[4:]), "Capacity": le.Uint32(raw[8:]), "Live": decodeSnapshot(raw[12:])}, nil
	case 0x5f:
		return temperature(raw, a.reference())
	case 0x65:
		if len(raw) != 32 && (len(raw) < 34 || len(raw) > 36) {
			return nil, badSize
		}
		pins := []string{portName(raw[24])}
		if len(raw) > 32 {
			pins = nil
			for _, pin := range raw[32:] {
				pins = append(pins, portName(pin))
			}
		}
		v := object{"Running": le.Uint32(raw) != 0, "Pin": portName(raw[24]), "Pins": pins}
		for i, k := range []string{"Hz", "Target", "Received", "Saved", "Error", "Port", "ReferenceMV"} {
			v[k] = le.Uint32(raw[4+i*4:])
		}
		return v, nil
	case 0x52:
		if len(raw) != 12 {
			return nil, badSize
		}
		ms := le.Uint16(raw[4:])
		hold := ms == 65535
		if hold {
			ms = 0
		}
		return object{"LED": raw[0], "Keys": raw[2], "BeepMS": ms, "BeepHold": hold,
			"Buzzer": raw[6] != 0, "DAC": le.Uint16(raw[8:]), "LEDRead": raw[10]}, nil
	case 0x53:
		if len(raw) != 2*len(p) {
			return nil, badSize
		}
		rows := []object{}
		for i, c := range p {
			code := int(le.Uint16(raw[i*2:]))
			rows = append(rows, object{"Pin": portName(c), "Code": code, "MV": millivolts(uint16(code), a.reference())})
		}
		return rows, nil
	case 0x54:
		if len(raw) < 1 {
			return nil, badSize
		}
		return object{"ACK": raw[0] == 1, "Data": fmt.Sprintf("% X", raw[1:])}, nil
	case 0x5c:
		list := []string{}
		for _, addr := range raw {
			list = append(list, fmt.Sprintf("0x%02X", addr))
		}
		return object{"Addresses": list}, nil
	case 0x55:
		return object{"Data": fmt.Sprintf("% X", raw)}, nil
	case 0x56:
		if len(raw)%8 != 0 {
			return nil, badSize
		}
		list := []object{}
		for len(raw) > 0 {
			list = append(list, object{"Pin": portName(raw[0]), "Timer": raw[1], "Hz": le.Uint32(raw[2:]), "Duty": le.Uint16(raw[6:])})
			raw = raw[8:]
		}
		return list, nil
	case 0x57:
		return b.capture(ctx, raw, p, a)
	case 0x58:
		return object{"Pin": "P014", "Code": le.Uint16(p)}, nil
	case 0x5e:
		if len(raw) != 12 {
			return nil, badSize
		}
		rate, points := le.Uint32(raw), le.Uint32(raw[4:])
		return object{"Running": points != 0, "Hz": rate, "Points": points, "Frequency": float64(rate) / float64(max(1, points))}, nil
	case 0x5d:
		if len(p) == 0 {
			if len(raw) != 252 {
				return nil, badSize
			}
			slots := []object{}
			for i := 1; i <= 7; i++ {
				if raw[0] == 2 {
					raw = raw[36:]
					continue
				}
				if raw[10] > 24 {
					return nil, badSize
				}
				slots = append(slots, object{"Slot": i, "Name": string(raw[12 : 12+raw[10]]), "Length": le.Uint16(raw[8:]), "Invalid": raw[0] == 1})
				raw = raw[36:]
			}
			return slots, nil
		}
		if p[1] != 1 {
			return object{"Slot": p[0], "OK": true}, nil
		}
		fallthrough
	case 0x59:
		return decodeRule(raw)
	case 0x5a:
		return profileStatus(raw)
	}
	return nil, badSize
}

// 采样先在板上跑完, 然后分批带票据读. 网络往返不会改变采样间隔.
func (b board) capture(ctx context.Context, resp, p []byte, a labArgs) (result any, err error) {
	if len(resp) != 8 {
		return nil, badSize
	}
	defer func() {
		if _, e := b.query(0x57, resp[:4]); e != nil && err == nil {
			err = e
		}
	}()
	count := int(le.Uint16(p[2:]))
	rate := int(le.Uint32(resp[4:]))
	if rate == 0 {
		return nil, badSize
	}
	// Web 上按停止时, 即使还在等慢速采样, 也要尽快用原票号归还 DTC 和缓冲区.
	wait := func(d time.Duration) error {
		timer := time.NewTimer(d)
		defer timer.Stop()
		select {
		case <-timer.C:
			return nil
		case <-ctx.Done():
			return ctx.Err()
		}
	}
	if e := wait(time.Duration(count) * time.Second / time.Duration(rate)); e != nil {
		return nil, e
	}
	end := time.Now().Add(3*time.Second + time.Duration(max(a.TimeoutMS, 1000))*time.Millisecond)
	if p[0] == 128 {
		count *= len(p) - 7
	}
	data := make([]byte, 0, 2*count)
	for len(data) < count*2 {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		part, e := b.query(0x6c, le.AppendUint16(bytes.Clone(resp[:4]), uint16(len(data)/2)))
		if e != nil {
			return nil, e
		}
		if len(part) == 0 {
			if time.Now().After(end) {
				return nil, errors.New("等待采样结束超时")
			}
			if e := wait(5 * time.Millisecond); e != nil {
				return nil, e
			}
			continue
		}
		if len(part) != min(1400, 2*count-len(data)) {
			return nil, badSize
		}
		data = append(data, part...)
	}
	if p[0] == 128 {
		if len(p) == 8 {
			row, e := analogSamples(p[1], uint32(rate), 0, a.reference(), data)
			if e == nil {
				a.analyzeAnalog(row)
			}
			return row, e
		}
		rows, e := analogGroup(append([]byte{p[1]}, p[8:]...), uint32(rate), 0, a.reference(), data)
		for _, row := range rows {
			a.analyzeAnalog(row)
		}
		return object{"Channels": rows, "Hz": rate, "Samples": a.Samples}, e
	}
	var channels []string
	for _, name := range a.Pins {
		pin, _ := portCode(name)
		bits := make([]byte, count)
		for i := range bits {
			bits[i] = '0' + byte(le.Uint16(data[2*i:])>>(pin&15)&1)
		}
		channels = append(channels, string(bits))
	}
	return a.digitalResult(channels, rate), nil
}

func (a labArgs) digitalResult(channels []string, rate int) object {
	rows := []object{}
	for i, name := range a.Pins {
		rows = append(rows, measure(name, []byte(channels[i]), rate))
	}
	decoded := object{"Hz": rate, "Samples": len(channels[0]), "Channels": rows}
	if a.Trigger != "" {
		decoded["TriggerIndex"] = a.PreTrigger
	}
	if a.Decode != "" {
		decoded["Decoded"] = decodeBus(a, channels, rate)
	}
	if a.VCD {
		decoded["VCD"] = vcd(a.Pins, channels, rate)
	}
	return decoded
}

func measure(name string, v []byte, rate int) object {
	var edges []int
	for i := 1; i < len(v); i++ {
		if v[i-1] == '0' && v[i] == '1' {
			edges = append(edges, i)
		}
	}
	r := object{"Pin": name, "Bits": string(v), "Rising": len(edges)}
	if len(edges) >= 2 {
		// 去掉两端的残缺周期, 避免占空比随触发相位变化.
		whole := v[edges[0]:edges[len(edges)-1]]
		high := bytes.Count(whole, []byte{'1'})
		r["Frequency"] = float64(rate*(len(edges)-1)) / float64(len(whole))
		r["Duty"] = float64(100*high) / float64(len(whole))
		r["HighUS"] = 1e6 * float64(high) / float64(rate*(len(edges)-1))
	}
	return r
}

func (b board) lab(ctx context.Context, op string, a labArgs) (any, error) {
	if op == "decode" {
		return a.decodeWindow()
	}
	if op == "logicList" {
		return b.logicList(ctx, a.Before, a.Session)
	}
	if op == "logicRead" {
		return b.logicRead(ctx, a)
	}
	if op == "capabilities" {
		return b.capabilities(ctx)
	}
	if op == "history" {
		return b.history()
	}
	if strings.HasPrefix(op, "file") {
		return b.files(op, a)
	}
	cmd, p, e := a.request(op)
	if e != nil {
		return nil, e
	}
	return b.labQuery(ctx, cmd, p, a)
}

func (b board) labAPI(w http.ResponseWriter, r *http.Request) {
	var a labArgs
	limit := int64(100000)
	if r.PathValue("op") == "fileSave" {
		limit = 5 << 20
		// 整盘经 ESP-AT 分页写入时, 大文件可能超过普通接口的写超时.
		_ = http.NewResponseController(w).SetWriteDeadline(time.Now().Add(90 * time.Minute))
	} else if r.PathValue("op") == "fileLoad" {
		_ = http.NewResponseController(w).SetWriteDeadline(time.Now().Add(90 * time.Minute))
	}
	if e := parseJSON(http.MaxBytesReader(w, r.Body, limit), &a); e != nil {
		http.Error(w, e.Error(), 400)
		return
	}
	result, e := b.lab(r.Context(), r.PathValue("op"), a)
	if e != nil {
		http.Error(w, e.Error(), 400)
		return
	}
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(result)
}

func (b board) labCLI(args []string) error {
	if len(args) < 1 || len(args) > 2 {
		return errors.New("用法 ra2l1 lab 操作 [JSON 或 -]")
	}
	var a labArgs
	if len(args) == 2 {
		var input io.Reader = strings.NewReader(args[1])
		if args[1] == "-" {
			input = os.Stdin
		}
		if e := parseJSON(input, &a); e != nil {
			return e
		}
	}
	v, e := b.lab(context.Background(), args[0], a)
	if e != nil {
		return e
	}
	return json.NewEncoder(os.Stdout).Encode(v)
}
