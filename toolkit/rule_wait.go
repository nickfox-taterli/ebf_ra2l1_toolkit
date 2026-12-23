package main

import (
	"errors"
	"fmt"
)

// 组里只有输入条件, 不允许在等待期间隐式执行动作.
type waitCondition struct {
	Mode, Pin                      string
	Threshold                      uint16
	ID, Prefix, Mask, TXPin, RXPin string
	Offset                         byte
}

func (c waitCondition) encode() ([]byte, error) {
	kind := map[string]byte{"can": 7, "rs485": 8, "ttl": 9}[c.Mode]
	if kind == 0 {
		if c.Prefix != "" || c.Mask != "" || c.ID != "" || c.TXPin != "" || c.RXPin != "" || c.Offset != 0 {
			return nil, errors.New("电平、按键和 ADC 条件不使用收包参数")
		}
		return levelCondition(c.Mode, c.Pin, c.Threshold)
	}
	if c.Pin != "" || c.Threshold != 0 {
		return nil, errors.New("收包条件不使用 Pin 或 Threshold")
	}
	if c.Mode != "can" && c.ID != "" {
		return nil, errors.New("帧 ID 只用于 CAN")
	}
	if c.Mode == "ttl" && c.TXPin == "" && c.RXPin == "" {
		return nil, errors.New("请选择要接收的 TTL 接线")
	}
	route, err := (serialRequest{RXPin: c.RXPin, TXPin: c.TXPin}).route(c.Mode == "ttl")
	if err != nil {
		return nil, err
	}
	data, err := unhex(c.Prefix)
	if err != nil || len(data) > 16 || len(data)+int(c.Offset) > 256 {
		return nil, errors.New("匹配数据需要 0 到 16 字节 HEX, 加偏移不能超出 256 字节")
	}
	mask, err := unhex(c.Mask)
	if err != nil || len(mask) != 0 && len(mask) != len(data) {
		return nil, errors.New("掩码需要留空或与匹配数据等长的 HEX")
	}
	if c.Offset != 0 && len(data) == 0 {
		return nil, errors.New("设置偏移时请填写匹配数据")
	}
	// 没有掩码就不存一串 FF. 大部分规则只需要匹配两三个字节.
	p := []byte{kind, byte(len(data)), route, c.Offset}
	if len(mask) > 0 {
		p[1] |= 128
	}
	if kind == 7 {
		if len(data)+int(c.Offset) > 8 {
			return nil, errors.New("CAN 匹配范围不能超过 8 字节")
		}
		id := ^uint32(0)
		if c.ID != "" && c.ID != "*" {
			id, err = key(c.ID)
			if err != nil {
				return nil, err
			}
		}
		p = le.AppendUint32(p, id)
	}
	p = append(p, data...)
	return append(p, mask...), nil
}

func (r ruleAction) waitGroup() ([]byte, error) {
	if r.Op == "wait" && r.TimeoutMS == 0 {
		return nil, errors.New("限时等待需要 TimeoutMS, 无限等待请用 waitUntil")
	}
	if r.Op == "waitUntil" && r.TimeoutMS != 0 {
		return nil, errors.New("waitUntil 不设超时, 限时等待请用 wait")
	}
	conditions := r.Conditions
	if r.Mode != "all" && r.Mode != "any" {
		if conditions != nil {
			return nil, errors.New("多个条件请选择 all 或 any")
		}
		conditions = []waitCondition{{Mode: r.Mode, ID: r.ID, Prefix: r.Prefix, Mask: r.Mask, Offset: r.Offset,
			Pin: r.Pin, Threshold: r.Threshold, TXPin: r.TXPin, RXPin: r.RXPin}}
	} else if r.ID != "" || r.Prefix != "" || r.Mask != "" || r.Offset != 0 || r.Pin != "" || r.Threshold != 0 || r.TXPin != "" || r.RXPin != "" {
		return nil, errors.New("组合等待请把各参数放在 Conditions 内")
	}
	if len(conditions) < 1 || len(conditions) > 8 {
		return nil, errors.New("一次等待可设置 1 到 8 个条件")
	}
	flags := byte(len(conditions))
	if r.Mode == "any" {
		flags |= 128
	}
	p := le.AppendUint16([]byte{flags}, r.TimeoutMS)
	p = le.AppendUint16(p, r.WindowMS)
	hasBus := false
	for i, c := range conditions {
		part, e := c.encode()
		if e != nil {
			return nil, fmt.Errorf("等待条件 %d, %w", i+1, e)
		}
		hasBus = hasBus || part[0] >= 7 && part[0] <= 9
		p = append(p, part...)
	}
	if r.WindowMS != 0 && (r.Mode != "all" || !hasBus) {
		return nil, errors.New("时间窗口只用于包含收包条件的全部满足模式")
	}
	if len(p) > 255 {
		return nil, errors.New("等待参数超过 255 字节, 请减少匹配字节或掩码")
	}
	return p, nil
}

// 规则状态在组合等待期间附加一段短快照, 位 0 对应第一个条件.
func decodeRule(raw []byte) (object, error) {
	if len(raw) != 28 && len(raw) != 36 {
		return nil, badSize
	}
	s := object{}
	for i, k := range []string{"Kind", "Fires", "Completed", "Missed", "Error", "Bytes", "Step"} {
		s[k] = le.Uint32(raw[i*4:])
	}
	if len(raw) == 36 {
		mode := "all"
		if raw[28]&128 != 0 {
			mode = "any"
		}
		s["Wait"] = object{"Mode": mode, "Count": raw[28] & 127, "TimeoutMS": le.Uint16(raw[29:]),
			"WindowMS": le.Uint16(raw[31:]), "Matched": raw[33], "RemainingMS": le.Uint16(raw[34:])}
	}
	return s, nil
}
