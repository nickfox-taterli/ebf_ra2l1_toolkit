package main

import (
	"bytes"
	"encoding/binary"
)

// 顺序和 APP 的 0x0e 一致. 缓冲大小只算有效载荷, 堆空闲量还会扣掉分配器的开销.
type memoryStats struct {
	HeapBytes            uint32
	FreeBytes            uint32
	MinFreeBytes         uint32
	LargestFreeBytes     uint32
	FreeBlocks           uint32
	Allocations          uint32
	Frees                uint32
	AppStackMinFreeBytes uint32
	CANBytes             uint32
	RS485Bytes           uint32
	TTLBytes             uint32
	LogBytes             uint32
}

func decodeMemory(p []byte) (memoryStats, error) {
	var m memoryStats
	if len(p) == 40 {
		p = append(p, make([]byte, 8)...)
	}
	if len(p) != binary.Size(m) {
		return m, badSize
	}
	err := binary.Read(bytes.NewReader(p), le, &m)
	return m, err
}
