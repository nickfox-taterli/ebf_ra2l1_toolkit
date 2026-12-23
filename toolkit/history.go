package main

import (
	"hash/crc32"
	"slices"
)

// 读取历史不触碰 CAN 和串口的接收队列. 这里只汇总当前打开的串口.
type snapshot struct {
	Sequence, Boot, MS, Free, Minimum          uint32
	CANRX, CANTX, CANLost                      uint32
	RS485RX, RS485TX, TTLRX, TTLTX, SerialLost uint32
	Automatic                                  bool
}

func decodeSnapshot(p []byte) snapshot {
	var s snapshot
	for i, x := range []*uint32{&s.Sequence, &s.Boot, &s.MS, &s.Free, &s.Minimum, &s.CANRX, &s.CANTX, &s.CANLost, &s.RS485RX, &s.RS485TX, &s.TTLRX, &s.TTLTX, &s.SerialLost} {
		*x = le.Uint32(p[4+i*4:])
	}
	s.Automatic = le.Uint32(p[56:]) != 0
	return s
}

func (b board) history() ([]snapshot, error) {
	list := []snapshot{}
	for page := byte(0); page < 12; page++ {
		data, err := b.query(0x66, []byte{2, page})
		if err != nil {
			return nil, err
		}
		if len(data) != 256 {
			return nil, badSize
		}
		for ; len(data) > 0; data = data[64:] {
			if le.Uint32(data) == 0 {
				continue
			}
			if string(data[:4]) != "HST1" || le.Uint32(data[60:]) != crc32.ChecksumIEEE(data[:60]) {
				return nil, badSize
			}
			list = append(list, decodeSnapshot(data))
		}
	}
	slices.SortFunc(list, func(a, b snapshot) int { return int(int32(b.Sequence - a.Sequence)) })
	return list, nil
}
