package main

import (
	"context"
	"errors"
	"fmt"
	"slices"
	"strings"
)

// W25Q32 的一个块有 464 字节可放数字位流, 每组必须含所有选中引脚.
const logicBits = 464 * 8

type logicData struct {
	Hz, Offset, Samples uint32
	Pins, Bits          []string
}

func (a labArgs) logicRequest() (byte, []byte, error) {
	codes, err := ports(a.Pins...)
	if err != nil {
		return 0, nil, err
	}
	if len(codes) == 0 || len(codes) > 16 || a.Hz < 1 || a.Hz > 5000 || a.Samples != 0 || a.Trigger != "" || a.Drive != "" {
		return 0, nil, errors.New("长记录用 Pins、Hz (1 到 5000)、Points (0 写满), 不带触发和同步输出")
	}
	for _, pin := range codes {
		if pin>>4 != codes[0]>>4 || pin == 0x20 {
			return 0, nil, errors.New("请选择同一 PORT 内的排针, P200 不可采样")
		}
	}
	per := uint32(logicBits / len(codes))
	if a.FlushSeconds != 0 {
		per = min(per, a.Hz*uint32(a.FlushSeconds))
	}
	if a.Points > 7680*per {
		return 0, nil, errors.New("点数超过整盘容量")
	}
	p := le.AppendUint32(nil, a.Hz)
	p = le.AppendUint32(p, a.Points)
	p = le.AppendUint16(p, uint16(per))
	return 0x6e, append(p, codes...), nil
}

func logicStatus(raw []byte) (object, error) {
	if len(raw) < 32 || len(raw) > 48 {
		return nil, badSize
	}
	pins := []string{}
	for _, pin := range raw[32:] {
		pins = append(pins, portName(pin))
	}
	res := object{"Running": le.Uint32(raw) != 0, "Pins": pins}
	for i, name := range []string{"Hz", "Target", "Received", "Saved", "Error", "Port", "PerBlock"} {
		res[name] = le.Uint32(raw[4+4*i:])
	}
	return res, nil
}

func (r *logEntry) decodeLogic(body []byte) error {
	if len(body) < 21 || len(body) > 484 || body[0] > 8 {
		return badSize
	}
	lanes, count := int(body[1]), int(le.Uint16(body[2:]))
	hz, off := le.Uint32(body[4:]), le.Uint32(body[8:])
	if lanes < 1 || lanes > 16 || count < 1 || len(body) != 20+(count*lanes+7)/8 || hz == 0 || hz > 5000 || off > 7680*logicBits {
		return badSize
	}
	l := &logicData{Hz: hz, Offset: off, Samples: uint32(count)}
	for i := 0; i < lanes; i++ {
		code := body[0]<<4 | ((body[12+i/2] >> (4 * (i % 2))) & 15)
		name := portName(code)
		if slices.Contains(l.Pins, name) || code == 0x20 {
			return badSize
		}
		l.Pins = append(l.Pins, name)
		bits := make([]byte, count)
		for j := range bits {
			n := j*lanes + i
			bits[j] = '0' + (body[20+n/8]>>(n%8))&1
		}
		l.Bits = append(l.Bits, string(bits))
	}
	r.Logic = l
	r.ID = strings.Join(l.Pins, " ")
	r.Direction = "IN"
	r.DLC = count
	r.Data = fmt.Sprintf("%d Hz · %d 到 %d 点", hz, off, off+uint32(count)-1)
	return nil
}

// 会话号就是首块号加一. 从末块往前跳, 每次只读一块就能越过整段记录.
func (b board) logicList(ctx context.Context, before, session uint32) (object, error) {
	status, e := b.logStatus()
	if e != nil {
		return nil, e
	}
	end := status.Blocks
	if session != 0 {
		// 归档页可能从很早的一块跳过来. 按递增会话号二分查末块,
		// 不把长会话错误地截到当前目录页边界.
		if session > end {
			return nil, errors.New("会话不存在")
		}
		first := session - 1
		for first < end {
			if ctx.Err() != nil {
				return nil, ctx.Err()
			}
			mid := (first + end) / 2
			rows, e := b.logBlock(mid)
			if e != nil {
				return nil, e
			}
			if rows[0].Session > session {
				end = mid
			} else {
				first = mid + 1
			}
		}
	} else if before > 0 {
		end = min(before, end)
	}
	sessions := []object{}
	for i := 0; i < 32 && end > 0; i++ {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		rows, e := b.logBlock(end - 1)
		if e != nil {
			return nil, e
		}
		r := rows[0]
		if r.Session == 0 || r.Session > end {
			return nil, badSize
		}
		if session != 0 && (r.Session != session || r.Logic == nil) {
			return nil, errors.New("未找到这段逻辑记录")
		}
		if d := r.Logic; d != nil {
			sessions = append(sessions, object{"Session": r.Session, "Pins": d.Pins, "Hz": d.Hz, "Samples": d.Offset + d.Samples, "Blocks": end - r.Session + 1})
		}
		end = r.Session - 1
		if session != 0 {
			break
		}
	}
	return object{"Sessions": sessions, "Before": end}, nil
}

// 直接定位到含 Start 的块. 遇到下个会话就停, 避免把另一段信号拼进来.
func (b board) logicRead(ctx context.Context, a labArgs) (object, error) {
	if a.Session < 1 || a.Session > 7680 || a.Samples > 16384 || a.Start >= 7680*logicBits {
		return nil, errors.New("请指定会话号 Session、起点 Start 和窗口 Samples (最多 16384)")
	}
	if a.Samples == 0 {
		a.Samples = 4096
	}
	status, e := b.logStatus()
	if e != nil {
		return nil, e
	}
	first := a.Session - 1
	if first >= status.Blocks {
		return nil, errors.New("会话不存在")
	}
	rows, e := b.logBlock(first)
	if e != nil {
		return nil, e
	}
	header := rows[0].Logic
	if header == nil || rows[0].Session != a.Session || header.Offset != 0 {
		return nil, errors.New("请选择逻辑采集的会话")
	}
	a.Pins = header.Pins
	if e := a.validateDecode(len(a.Pins)); e != nil {
		return nil, e
	}
	pos := a.Start
	end := pos + uint32(a.Samples)
	buffers := make([]strings.Builder, len(a.Pins))
	for block := first + pos/header.Samples; pos < end && block < status.Blocks; block++ {
		if ctx.Err() != nil {
			return nil, ctx.Err()
		}
		if block != first {
			rows, e = b.logBlock(block)
			if e != nil {
				return nil, e
			}
		}
		if rows[0].Session != a.Session {
			break
		}
		d := rows[0].Logic
		if d == nil || d.Hz != header.Hz || !slices.Equal(d.Pins, a.Pins) || d.Offset != (block-first)*header.Samples || d.Samples > header.Samples {
			return nil, badSize
		}
		index := pos - d.Offset
		if index >= d.Samples {
			break
		}
		n := min(end-pos, d.Samples-index)
		for i := range buffers {
			buffers[i].WriteString(d.Bits[i][index : index+n])
		}
		pos += n
		if d.Samples < header.Samples {
			break
		}
	}
	if pos == a.Start {
		return nil, errors.New("起点已超出记录范围")
	}
	bits := make([]string, len(buffers))
	for i := range buffers {
		bits[i] = buffers[i].String()
	}
	result := a.digitalResult(bits, int(header.Hz))
	result["Session"], result["Offset"] = a.Session, a.Start
	return result, nil
}
