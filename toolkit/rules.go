package main

import (
	"errors"
	"slices"
)

type ruleAction struct {
	ID, Prefix, Mask                               string
	WindowMS                                       uint16
	Conditions                                     []waitCondition
	Op, Pin, Mode, Frame, Data, Text, TXPin, RXPin string
	LED, BeepMS, Code                              *uint16
	BeepHold                                       bool
	MS, DelayMS, Threshold, TimeoutMS, Times       uint16
	Offset                                         byte
	CRC                                            bool
}

func levelCondition(modeName, name string, threshold uint16) ([]byte, error) {
	pin, err := portCode(name)
	if err != nil {
		return nil, err
	}
	// key 和 released 读板载按键, 不让它们混进可设置方向的排针列表.
	mode := map[string]byte{"high": 2, "low": 3, "above": 4, "below": 5, "key": 6, "released": 13}[modeName]
	if mode == 0 || threshold > 4095 {
		return nil, errors.New("条件可选 high, low, above, below, key, released, ADC 阈值 0 到 4095")
	}
	if (mode == 6 || mode == 13) && pin != 1 && pin != 2 {
		return nil, errors.New("按键可选 P001 或 P002")
	}
	return le.AppendUint16([]byte{mode, pin}, threshold), nil
}

func (r ruleAction) encode() (byte, []byte, error) {
	isWait := r.Op == "wait" || r.Op == "waitUntil"
	if r.Conditions != nil || r.WindowMS != 0 || r.ID != "" || r.Prefix != "" || r.Mask != "" ||
		isWait && (r.Mode == "can" || r.Mode == "rs485" || r.Mode == "ttl" || r.Mode == "all" || r.Mode == "any" || r.Offset != 0) {
		if !isWait {
			return 0, nil, errors.New("收包与组合条件仅用于 wait 或 waitUntil")
		}
		p, err := r.waitGroup()
		return 0x78, p, err
	}
	switch r.Op {
	case "if", "wait", "waitUntil", "while":
		p, err := levelCondition(r.Mode, r.Pin, r.Threshold)
		if err != nil {
			return 0, nil, err
		}
		op := map[string]byte{"if": 0x70, "wait": 0x74, "waitUntil": 0x75, "while": 0x76}[r.Op]

		if r.Op == "wait" {
			if r.TimeoutMS == 0 {
				return 0, nil, errors.New("等待超时为 1 到 65535 ms, 无限等待请用 waitUntil")
			}
			p = le.AppendUint16(p, r.TimeoutMS)
		} else if r.TimeoutMS != 0 {
			return 0, nil, errors.New("只有 wait 支持 TimeoutMS")
		}
		return op, p, nil
	case "break":
		return 0x77, nil, nil
	case "else":
		return 0x71, nil, nil
	case "end":
		return 0x72, nil, nil
	case "repeat":
		if r.Times < 1 || r.Times > 1000 {
			return 0, nil, errors.New("重复次数为 1 到 1000")
		}
		return 0x73, le.AppendUint16(nil, r.Times), nil
	case "regWrite":
		return (labArgs{Offset: r.Offset, Data: r.Data}).request("regWrite")
	case "board", "dac", "dacOff":
		if r.Op == "board" && r.LED == nil && r.BeepMS == nil && !r.BeepHold {
			return 0, nil, errors.New("请设置灯或蜂鸣器")
		}
		return (labArgs{LED: r.LED, BeepMS: r.BeepMS, BeepHold: r.BeepHold, Code: r.Code}).request(r.Op)
	case "gpio":
		pin, e := portCode(r.Pin)
		mode := gpioMode(r.Mode, r.MS > 0)
		if mode < 0 || (r.MS > 0 && mode < 2) {
			return 0, nil, errors.New("GPIO 脉冲请用 low, high, od-low 或 od-release")
		}
		return 0x51, le.AppendUint16([]byte{pin, byte(mode)}, r.MS), e
	case "can":
		f, e := frame(r.Frame)
		return 0x24, f, e
	case "ttl", "rs485":
		req := serialRequest{TXPin: r.TXPin, RXPin: r.RXPin, Data: r.Data, Text: r.Text, CRC: r.CRC}
		v, e := req.payload()
		if e != nil {
			return 0, nil, e
		}
		if r.Op == "rs485" {
			return 0x34, v, nil
		}
		if r.TXPin == "" && r.RXPin == "" {
			return 0, nil, errors.New("TTL 规则要指定收发接线")
		}
		i, e := req.route(true)
		return 0x47, append([]byte{i, 0x44}, v...), e
	}
	return 0, nil, errors.New("规则动作可用 board, gpio, dac, dacOff, can, rs485, ttl, regWrite, if, else, repeat, end, wait, waitUntil, while, break")
}

func (a labArgs) compile() ([]byte, error) {
	k := slices.Index([]string{"period", "high", "low", "above", "below", "key", "can", "rs485", "ttl", "i2cWrite", "spiRx", "start"}, a.Trigger) + 1
	if k == 0 || len(a.Actions) == 0 {
		return nil, errors.New("需要触发条件和动作")
	}
	pin := byte(0)
	value := uint32(a.Threshold)
	var err error
	switch a.Trigger {
	case "high", "low", "above", "below", "key":
		pin, err = portCode(a.Pin)
	case "can":
		value, err = key(a.ID)
	case "ttl":
		if a.TXPin == "" && a.RXPin == "" {
			return nil, errors.New("请指定 TTL 接线")
		}
		pin, err = (serialRequest{TXPin: a.TXPin, RXPin: a.RXPin}).route(true)
	}
	if err != nil {
		return nil, err
	}
	if a.Interval > 86400000 {
		return nil, errors.New("触发间隔最多 86400000 ms")
	}
	if a.Trigger == "key" && pin != 1 && pin != 2 {
		return nil, errors.New("按键可选 P001 或 P002")
	}
	if (a.Trigger == "above" || a.Trigger == "below") && a.Threshold > 4095 {
		return nil, errors.New("ADC 阈值为 0 到 4095")
	}
	prefix, e := unhex(a.Prefix)
	if e != nil || len(prefix) > 16 || k == 7 && len(prefix) > 8 || (k < 7 || k == 12) && len(prefix) > 0 ||
		k == 10 && len(prefix) > 2 || k == 11 && len(prefix) > 1 {
		return nil, errors.New("接收前缀上限为串口 16 字节, CAN 8 字节, I²C 偏移和值 2 字节, SPI 1 字节")
	}
	if a.Interval == 0 {
		a.Interval = 100
	}
	p := []byte{byte(k), pin, 0, byte(len(prefix))}
	if a.Once || a.Trigger == "start" {
		p[2] = 1
	}
	p = le.AppendUint32(p, a.Interval)
	p = append(le.AppendUint32(p, value), prefix...)
	var stack []string
	for _, act := range a.Actions {
		switch act.Op {
		case "repeat", "if", "while":
			if len(stack) == 4 {
				return nil, errors.New("分支和循环最多嵌套 4 层")
			}
			stack = append(stack, act.Op)
		case "break":
			if !slices.Contains(stack, "repeat") && !slices.Contains(stack, "while") {
				return nil, errors.New("跳出循环需要放在 while 或 repeat 内")
			}
		case "else":
			if len(stack) == 0 || stack[len(stack)-1] != "if" {
				return nil, errors.New("否则需要配对的如果")
			}
			stack[len(stack)-1] = "else"
		case "end":
			if len(stack) == 0 {
				return nil, errors.New("多余的结束块")
			}
			stack = stack[:len(stack)-1]
		}
		cmd, arg, e := act.encode()
		if e != nil {
			return nil, e
		}
		if len(arg) > 255 {
			return nil, errors.New("单条动作参数最多 255 字节")
		}
		p = le.AppendUint16(append(p, cmd, byte(len(arg))), act.DelayMS)
		p = append(p, arg...)
		if len(p) > 1024 {
			return nil, errors.New("规则编码超过 1024 字节")
		}
	}
	if len(stack) > 0 {
		return nil, errors.New("请在分支或循环末尾添加结束块")
	}
	return p, nil
}
