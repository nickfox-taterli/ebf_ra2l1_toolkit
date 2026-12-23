package main

import (
	"encoding/hex"
	"errors"
	"fmt"
	"strconv"
	"strings"
)

const (
	ext   uint32 = 1 << 31
	rtr   uint32 = 1 << 30
	match uint32 = 1 << 29
)

var modes = []string{"off", "normal", "listen"}
var badSize = errors.New("板端应答长度错误, 请确认 APP 版本")
var badFrame = errors.New("请用 321#11223344 或 18FF0001#R8, 扩展 ID 固定八位")

type options struct {
	Depth   int
	Rate    uint32
	Mode    string
	Timeout uint16
	Accept  uint32
	Mask    uint32
	Slot    int
	Period  uint32
	Count   uint32
	Step    uint32
	Frame   string
	Trigger string
}

// 八位写法能区分 00000321 这样的扩展帧和标准帧 321.
func key(s string) (uint32, error) {
	id, err := strconv.ParseUint(s, 16, 29)
	if err != nil {
		return 0, badFrame
	}
	if len(s) == 8 {
		return uint32(id) | ext, nil
	}
	if len(s) > 3 || id > 0x7ff {
		return 0, badFrame
	}
	return uint32(id), nil
}

func frame(text string) ([]byte, error) {
	id, data, ok := strings.Cut(strings.ToUpper(strings.TrimSpace(text)), "#")
	k, err := key(id)
	if !ok || err != nil {
		return nil, badFrame
	}
	f := make([]byte, 16)
	data = strings.Join(strings.Fields(data), "")
	if len(data) == 2 && data[0] == 'R' && data[1] >= '0' && data[1] <= '8' {
		k |= rtr
		f[4] = data[1] - '0'
	} else {
		p, err := hex.DecodeString(data)
		if err != nil || len(p) > 8 {
			return nil, badFrame
		}
		f[4] = byte(len(p))
		copy(f[5:], p)
	}
	le.PutUint32(f, k)
	return f, nil
}

func name(k uint32) string {
	if k&ext != 0 {
		return fmt.Sprintf("%08X", k&0x1fffffff)
	}
	return fmt.Sprintf("%03X", k&0x7ff)
}

func trigger(k uint32) string {
	id := name(k)
	if k&rtr != 0 {
		id += "#R"
	}
	return id
}

func describe(f []byte) string {
	k := le.Uint32(f)
	if k&rtr != 0 {
		return fmt.Sprintf("%s#R%d", name(k), f[4])
	}
	return name(k) + "#" + strings.ToUpper(hex.EncodeToString(f[5:5+min(f[4], 8)]))
}

func (o options) request(action string) (byte, []byte, error) {
	fail := func(msg string) (byte, []byte, error) {
		return 0, nil, errors.New(msg)
	}

	switch action {
	case "start":
		if o.Depth != 0 && o.Depth != 64 && o.Depth != 128 && o.Depth != 256 {
			return fail("实时队列可选 64, 128 或 256 帧")
		}
		if o.Rate < 10 || o.Rate > 1000 {
			return fail("速率单位为 kbit/s, 范围 10 到 1000")
		}
		for i := 1; i < len(modes); i++ {
			if modes[i] != o.Mode {
				continue
			}
			p := le.AppendUint32(nil, o.Rate*1000)
			p = le.AppendUint32(p, o.Accept)
			p = le.AppendUint32(p, o.Mask)
			p = le.AppendUint16(p, o.Timeout)
			return 0x20, append(p, byte(i), byte(o.Depth)), nil
		}
		return fail("模式只支持 normal 和 listen")
	case "stop":
		return 0x21, nil, nil
	case "send":
		f, e := frame(o.Frame)
		return 0x24, f, e
	case "every", "reply", "cancel":
		if o.Slot < 1 || o.Slot > 6 {
			return fail("任务槽为 1 到 6")
		}
		// 首字节是从 0 开始的槽号. 清除任务时后面的参数全填 0.
		p := make([]byte, 33)
		p[0] = byte(o.Slot - 1)
		if action == "cancel" {
			return 0x25, p, nil
		}
		f, err := frame(o.Frame)
		if err != nil {
			return 0, nil, err
		}
		copy(p[1:], f)
		le.PutUint32(p[21:], o.Count)
		if action == "every" {
			if o.Period < 1 || o.Period > 86400000 {
				return fail("周期为 1 到 86400000 ms")
			}
			le.PutUint32(p[17:], o.Period)
			le.PutUint32(p[25:], o.Step)
		} else {
			s := strings.ToUpper(strings.TrimSpace(o.Trigger))
			k, e := key(strings.TrimSuffix(s, "#R"))
			if e != nil {
				return fail("触发 ID 示例 321, 00000321 或 321#R")
			}
			if strings.HasSuffix(s, "#R") {
				k |= rtr
			}
			if k == le.Uint32(f) {
				return fail("应答帧不能和触发帧的 ID、格式、类型全部相同")
			}
			le.PutUint32(p[29:], k|match)
		}
		return 0x25, p, nil

	}
	return fail("未知命令")
}

type job struct {
	Slot    int
	Frame   string
	Trigger string
	Period  uint32
	Count   uint32
	Step    uint32
}

type config struct {
	Depth   int
	Rate    uint32
	Accept  uint32
	Mask    uint32
	Mode    string
	Timeout uint16
	Jobs    []job
}

func decodeConfig(p []byte) (config, error) {
	if len(p) != 208 || p[14] >= byte(len(modes)) {
		return config{}, badSize
	}
	// 头部是 16 字节启动参数, 后面固定六个 32 字节任务槽.
	c := config{
		Rate:    le.Uint32(p) / 1000,
		Accept:  le.Uint32(p[4:]),
		Mask:    le.Uint32(p[8:]),
		Timeout: le.Uint16(p[12:]),
		Mode:    modes[p[14]],
		Jobs:    []job{},
	}

	c.Depth = int(p[15])
	if c.Depth == 0 {
		c.Depth = 256
	}
	for i := 0; i < 6; i++ {
		s := p[16+i*32:]
		period := le.Uint32(s[16:])
		k := le.Uint32(s[28:])
		if period == 0 && k == 0 {
			continue
		}
		if s[4] > 8 {
			return config{}, badSize
		}
		j := job{
			Slot:   i + 1,
			Frame:  describe(s),
			Period: period,
			Count:  le.Uint32(s[20:]),
			Step:   le.Uint32(s[24:]),
		}
		if k&match != 0 {
			j.Trigger = trigger(k)
		}
		c.Jobs = append(c.Jobs, j)
	}
	return c, nil
}

type status struct {
	RX       uint32
	TX       uint32
	Failed   uint32
	Missed   uint32
	Overflow uint32
	LiveLost uint32
	Filtered uint32
	MS       uint32
	Active   uint32
	Pending  uint32
	BCR      uint32
	Running  bool
	TEC      byte
	REC      byte
	ECSR     byte
	Passive  bool
	BusOff   bool
}

func decodeStatus(p []byte) (status, error) {
	if len(p) != 64 {
		return status{}, badSize
	}

	// 24..27 和 48..55 是保留区. 新旧 APP 的错误计数偏移保持一致.
	return status{
		RX:       le.Uint32(p),
		TX:       le.Uint32(p[4:]),
		Failed:   le.Uint32(p[8:]),
		Missed:   le.Uint32(p[12:]),
		Overflow: le.Uint32(p[16:]),
		LiveLost: le.Uint32(p[20:]),
		Filtered: le.Uint32(p[28:]),
		MS:       le.Uint32(p[32:]),
		Active:   le.Uint32(p[36:]),
		Pending:  le.Uint32(p[40:]),
		BCR:      le.Uint32(p[44:]),
		Running:  p[56]&1 != 0,
		TEC:      p[60],
		REC:      p[61],
		ECSR:     p[62],
		Passive:  p[63]&1 != 0,
		BusOff:   p[63]&2 != 0,
	}, nil
}

type record struct {
	Session   uint32
	Micros    float64
	Direction string
	ID        string
	Format    string
	Type      string
	DLC       byte
	Data      string
}

func records(p []byte, session uint32) ([]record, error) {
	if len(p)%24 != 0 || len(p) > 240 {
		return nil, badSize
	}
	rows := make([]record, 0, len(p)/24)
	for len(p) > 0 {
		k := le.Uint32(p[8:])
		if p[12] > 8 || p[13] > 1 {
			return nil, badSize
		}
		// 时间由板端采样. Wi-Fi 的排队和分包都不会改变这里的帧间隔.
		ticks := le.Uint64(p)
		clocksPerBit := le.Uint16(p[14:])
		r := record{
			Session:   session,
			Micros:    float64(ticks) * float64(clocksPerBit) / 8,
			Direction: "RX",
			ID:        name(k),
			Format:    "STD",
			Type:      "DATA",
			DLC:       p[12],
		}
		if k&ext != 0 {
			r.Format = "EXT"
		}
		if p[13] != 0 {
			r.Direction = "TX"
		}
		if k&rtr != 0 {
			r.Type = "RTR"
		} else {
			r.Data = fmt.Sprintf("% X", p[16:16+r.DLC])
		}
		rows = append(rows, r)
		p = p[24:]
	}
	return rows, nil
}

func (b board) stats() (status, error) {
	p, err := b.query(0x22, nil)
	if err != nil {
		return status{}, err
	}
	return decodeStatus(p)
}

func (b board) command(action string, o options) (any, error) {
	switch action {
	case "memory":
		p, err := b.query(0x0e, []byte{1})
		if err != nil {
			return nil, err
		}
		return decodeMemory(p)
	case "info":
		p, err := b.query(1, nil)
		if err != nil {
			return nil, err
		}
		if len(p) != 26 || p[0] > 1 {
			return nil, badSize
		}
		return map[string]any{
			"role":    []string{"Bootloader", "APP"}[p[0]],
			"version": le.Uint32(p[2:]),
			"size":    le.Uint32(p[6:]),
			"port":    b.path,
		}, nil
	case "status":
		return b.stats()
	case "config":
		p, e := b.query(0x26, nil)
		if e != nil {
			return nil, e
		}
		return decodeConfig(p)
	case "read":
		p, e := b.query(0x23, nil)
		if e != nil {
			return nil, e
		}
		return records(p, 0)
	}
	cmd, p, e := o.request(action)
	if e != nil {
		return nil, e
	}
	_, e = b.query(cmd, p)
	return map[string]string{"accepted": action}, e
}
