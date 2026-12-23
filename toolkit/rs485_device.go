package main

import (
	"errors"
	"fmt"
	"slices"
)

func parse485Status(p []byte) (serialResult, error) {
	if len(p) != 64 || p[4] > 2 {
		return serialResult{}, badSize
	}
	// 配置和统计共用一个应答. 0..11 对应启动参数, 其余是板端实时快照.
	return serialResult{
		Baud:      int(le.Uint32(p)),
		Parity:    parityList[p[4]],
		Stop:      int(p[5]),
		Bits:      int(p[6]),
		Slave:     int(p[7]),
		Gap:       int(le.Uint16(p[8:])),
		Echo:      p[10] == 1,
		Running:   p[12] != 0,
		Actual:    le.Uint32(p[16:]),
		RX:        le.Uint32(p[20:]),
		TX:        le.Uint32(p[24:]),
		Lost:      le.Uint32(p[28:]),
		Errors:    le.Uint32(p[32:]),
		Overrun:   le.Uint32(p[36:]),
		Busy:      p[40] != 0,
		Repeating: p[44] != 0,
		Period:    le.Uint32(p[48:]),
		Remaining: le.Uint32(p[52:]),
		Skipped:   le.Uint32(p[56:]),
		BadCRC:    le.Uint32(p[60:]),
	}, nil
}

func (b board) serial(a string, o serialRequest, ttl bool) (serialResult, error) {
	// 显式选脚时, 读取和控制都带上接线号. 防止另一路启动后误操作.
	route, err := o.route(ttl)
	if err != nil {
		return serialResult{}, err
	}
	exact := ttl && (o.RXPin != "" || o.TXPin != "" || a == "start")
	query := func(cmd byte, p []byte) ([]byte, error) {
		if exact && cmd != 0x40 {
			return b.query(0x47, append([]byte{route, cmd}, p...))
		}
		return b.query(cmd, p)
	}
	var offset byte
	if ttl {
		offset = 0x10
	}
	var v serialResult
	var cmd byte
	var data []byte
	switch a {
	case "start":
		if e := o.params(); e != nil {
			return v, e
		}
		cmd = 0x30
		data = le.AppendUint32(nil, uint32(o.Baud))
		data = append(data, byte(slices.Index(parityList, o.Parity)), byte(o.Stop), byte(o.Bits), byte(o.Slave))
		data = le.AppendUint16(data, uint16(o.Gap))
		flags, e := o.flags(ttl)
		if e != nil {
			return v, e
		}
		data = append(data, flags, route)
	case "stop":
		cmd = 0x31
	case "cancel":
		cmd = 0x36
	case "send", "every":
		raw, e := o.payload()
		if e != nil {
			return v, e
		}
		cmd = 0x34
		if a == "every" {
			if o.Period < 1 || o.Period > 86400000 {
				return v, errors.New("周期为 1 到 86400000 ms")
			}
			cmd = 0x35
			data = le.AppendUint32(data, o.Period)
			data = le.AppendUint32(data, o.Count)
		}
		data = append(data, raw...)
	case "read":
		p, e := query(0x33+offset, nil)
		if e != nil || len(p) == 0 {
			return v, e
		}
		// 最高位记方向, 后面是板端毫秒时间和原始字节.
		if len(p) < 7 || int(le.Uint16(p)&0x7fff) != len(p)-6 {
			return v, badSize
		}
		dir := "RX"
		if p[1]&128 != 0 {
			dir = "TX"
		}
		ms := le.Uint32(p[2:])
		v.Rows = []serialRow{serialRecord(fmt.Sprintf("%d.%03d", ms/1000, ms%1000), dir, p[6:])}
		return v, nil
	case "status":
	default:
		return v, errors.New("未知的串口操作")
	}
	if cmd != 0 {
		if _, e := query(cmd+offset, data); e != nil {
			return v, e
		}
	}
	p, e := query(0x32+offset, nil)
	if e != nil {
		return v, e
	}
	return decodeSerial(p, ttl)
}

func decodeSerial(p []byte, ttl bool) (serialResult, error) {
	v, e := parse485Status(p)
	if e == nil && ttl && v.Baud != 0 {
		if int(p[11]) >= len(ttlRoutes) {
			return v, badSize
		}
		switch p[10] {
		case 0, 1:
			v.Lines = "both"
		case 2:
			v.Lines = "rx"
		case 4:
			v.Lines = "tx"
		default:
			return v, badSize
		}
		r := ttlRoutes[p[11]]
		v.RXPin, v.TXPin = r.RXPin, r.TXPin
	}
	return v, e
}

type portState struct {
	SCI   int
	Kind  string
	Route int
	serialResult
}

// 一包拿三路状态, 刷新占用表不会消费实时数据.
func (b board) ports() ([]portState, error) {
	p, err := b.query(0x48, nil)
	if err != nil {
		return nil, err
	}
	return decodePorts(p)
}
func decodePorts(p []byte) ([]portState, error) {
	channels := []int{0, 3, 9}
	if len(p) != 65*len(channels) {
		return nil, badSize
	}
	ports := make([]portState, len(channels))
	for i, ch := range channels {
		kind := p[0]
		if kind > 2 || (kind == 2 && ch != 9) {
			return nil, badSize
		}
		port := portState{SCI: ch, Kind: []string{"off", "ttl", "rs485"}[kind], Route: -1}
		if kind != 0 {
			v, err := decodeSerial(p[1:65], kind == 1)
			if err != nil || !v.Running {
				return nil, badSize
			}
			port.serialResult = v
			if kind == 1 {
				port.Route = int(p[12])
				if port.Route >= len(ttlRoutes) || ttlRoutes[port.Route].SCI != ch {
					return nil, badSize
				}
			}
		}
		ports[i] = port
		p = p[65:]
	}
	return ports, nil
}
