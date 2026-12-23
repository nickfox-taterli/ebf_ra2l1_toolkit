package main

import (
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"hash/crc32"
	"slices"
	"strings"
)

type logStats struct {
	Sources      uint32
	Blocks       uint32
	Capacity     uint32
	Records      uint32
	Dropped      uint32
	Session      uint32
	Fault        uint32
	BufferBytes  uint32
	PendingBytes uint32
}

type logEntry struct {
	Logic     *logicData    `json:",omitempty"`
	Channels  []*analogData `json:",omitempty"`
	ADC       *analogData   `json:",omitempty"`
	Session   uint32
	Block     uint32
	Number    uint32
	MS        uint32
	Source    string
	Direction string
	ID        string
	Data      string
	DLC       int
	Format    string
	Type      string
	Micros    float64
}

var channels = []string{"can", "rs485", "ttl", "gpio", "adc", "logic"}

func (b board) logStatus() (logStats, error) {
	var s logStats
	raw, e := b.query(0x62, nil)
	if e != nil {
		return s, e
	}
	if len(raw) != binary.Size(s) {
		return s, badSize
	}
	e = binary.Read(bytes.NewReader(raw), le, &s)
	if s.Blocks > s.Capacity || s.Capacity > 7680 {
		return s, badSize
	}
	return s, e
}

// 每个块都能独立读, 编号和 CRC 一起检查, 不把不同批次的两页拼成一条记录.
func decodeBlock(index uint32, p []byte) ([]logEntry, error) {
	if len(p) != 512 || le.Uint32(p) != 0x31474c52 || uint32(le.Uint16(p[4:])) != index ||
		crc32.ChecksumIEEE(p[:508]) != le.Uint32(p[508:]) {
		return nil, fmt.Errorf("Flash 块 %d 头部或 CRC 校验失败", index)
	}
	used := int(le.Uint16(p[6:]))
	session, total := le.Uint32(p[8:]), le.Uint32(p[12:])
	if used < 8 || used > 492 {
		return nil, badSize
	}
	data := p[16 : 16+used]
	var rows []logEntry
	for len(data) > 0 {
		if len(data) < 8 || data[0] < 1 || int(data[0]) > len(channels) || data[1]&15 > 1 {
			return nil, badSize
		}
		route := int(data[1] >> 4)
		if route >= len(ttlRoutes) || (route != 0 && data[0] != 3) {
			return nil, badSize
		}
		n := int(le.Uint16(data[2:]))
		if n == 0 || (n > 256 && data[0] < 5) || n > len(data)-8 {
			return nil, badSize
		}
		body := data[8 : 8+n]
		r := logEntry{Session: session, Block: index, MS: le.Uint32(data[4:]), Source: channels[data[0]-1],
			Direction: []string{"RX", "TX"}[data[1]&1], DLC: n}
		switch r.Source {
		case "logic":
			if data[1] != 0 || r.decodeLogic(body) != nil {
				return nil, badSize
			}
		case "adc":
			if data[1] != 0 || r.decodeADC(body) != nil {
				return nil, badSize
			}
		case "can":
			frames, e := records(body, session)
			if e != nil || len(frames) != 1 || frames[0].Direction != r.Direction {
				return nil, badSize
			}
			f := frames[0]
			r.ID, r.Data, r.Format, r.Type, r.DLC, r.Micros = f.ID, f.Data, f.Format, f.Type, int(f.DLC), f.Micros
		case "gpio":
			if n != 4 || body[0] >= 80 || int(body[1]) >= len(pinModes) || gpioMode(pinModes[body[1]], le.Uint16(body[2:]) > 0) < 0 {
				return nil, badSize
			}
			r.ID = connector(int(body[0]))
			r.Direction = "SET"
			r.Data = pinModes[body[1]]
			if ms := le.Uint16(body[2:]); ms > 0 {
				r.Data += fmt.Sprintf(" %d ms", ms)
			}
		default:
			if r.Source == "ttl" {
				r.ID = ttlRoutes[route].RX
				if r.Direction == "TX" {
					r.ID = ttlRoutes[route].TX
				}
			}
			r.Data = fmt.Sprintf("% X", body)
		}
		rows = append(rows, r)
		data = data[8+n:]
	}
	if total < uint32(len(rows)) {
		return nil, badSize
	}
	for i := range rows {
		rows[i].Number = total - uint32(len(rows)-i-1)
	}
	return rows, nil
}

func (b board) logBlock(index uint32) ([]logEntry, error) {
	if index >= 7680 {
		return nil, badSize
	}
	buf := make([]byte, 0, 512)
	for i := uint16(0); i < 2; i++ {
		p, e := b.query(0x63, le.AppendUint16(nil, uint16(2*index)+i))
		if e != nil {
			return nil, e
		}
		if len(p) != 256 {
			return nil, badSize
		}
		buf = append(buf, p...)
	}
	return decodeBlock(index, buf)
}

func (b board) logCommand(action string, o extraRequest) (any, error) {
	var data []byte
	var cmd byte
	switch action {
	case "status":
		return b.logStatus()
	case "read":
		return b.logBlock(o.Block)
	case "start":
		var mask byte
		for _, name := range o.Sources {
			i := slices.Index(channels[:4], strings.ToLower(strings.TrimSpace(name)))
			if i < 0 {
				return nil, errors.New("记录源可选 can, rs485, ttl, gpio")
			}
			mask |= 1 << i
		}
		if mask == 0 {
			return nil, errors.New("请至少选择一个记录源")
		}
		cmd, data = 0x60, []byte{mask}
	case "stop":
		cmd = 0x61
	case "clear":
		if !o.Confirm {
			return nil, errors.New("清空记录需要确认, CLI 使用 -yes")
		}
		cmd, data = 0x64, []byte("CLR!")
	default:
		return nil, errors.New("未知记录命令")
	}
	if _, e := b.query(cmd, data); e != nil {
		return nil, e
	}
	return b.logStatus()
}
