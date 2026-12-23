package main

import (
	"fmt"
	"math"
	"math/bits"
)

// 两个边沿之间最短的那段当作一位. 如果数据里没有单比特脉冲, 就得手填波特率.
func estimateBaud(line string, rate int) int {
	last, run := -1, len(line)
	for i := 1; i < len(line); i++ {
		if line[i] != line[i-1] {
			if last >= 0 {
				run = min(run, i-last)
			}
			last = i
		}
	}
	if run == len(line) || run < 4 {
		return 0
	}
	for _, b := range []int{300, 600, 1200, 2400, 4800, 9600, 14400, 19200, 28800, 38400} {
		if math.Abs(float64(rate)/float64(b)-float64(run)) < 1.1 && b <= rate/4 {
			return b
		}
	}
	return rate / run
}

type uartByte struct {
	start, end int
	value      byte
	issue      string
}

func decodeUART(a labArgs, line string, rate int, result object) []symbol {
	out := []symbol{}
	baud := int(a.Baud)
	if baud == 0 {
		baud = estimateBaud(line, rate)
		if baud == 0 {
			result["Warning"] = "无法估计波特率，请提高采样率或手动指定"
			return out
		}
		result["Estimated"] = true
	}
	result["Baud"] = baud
	if baud < 1 || baud > rate/4 {
		result["Warning"] = "每位至少需要 4 个采样点"
		return out
	}

	format := a.UARTFormat
	if format == "" {
		format = "8N1"
	}
	width := 10
	if format != "8N1" {
		width = 11
	}
	step := float64(rate) / float64(baud)
	var stream []uartByte
	for i := 1; i < len(line); i++ {
		if line[i-1:i+1] != "10" {
			continue
		}
		// 每一位都从同一个起始沿算中心点, 波特率除不尽时也不会逐位积累误差.
		at := func(k int) int { return i + int((float64(k)+.5)*step) }
		end := at(width - 1)
		if end >= len(line) {
			break
		}
		if line[at(0)] != '0' {
			continue
		}
		b := uartByte{start: i, end: end}
		for k := 0; k < 8; k++ {
			b.value |= (line[at(k+1)] - '0') << k
		}
		if format == "8E1" || format == "8O1" {
			odd := (bits.OnesCount8(b.value)+int(line[at(9)]-'0'))%2 == 1
			if odd != (format == "8O1") {
				b.issue = " 校验位错误"
			}
		}
		if line[end] != '1' || (format == "8N2" && line[at(9)] != '1') {
			b.issue += " 停止位错误"
		}
		if a.Decode == "uart" {
			out = append(out, symbol{i, end, fmt.Sprintf("%02X", b.value) + b.issue, b.issue != ""})
		} else {
			stream = append(stream, b)
		}
		i = end
	}
	if a.Decode == "modbus" {
		return modbusFrames(stream, rate, baud, width)
	}
	return out
}

func modbusFrames(stream []uartByte, rate, baud, width int) []symbol {
	out := []symbol{}
	char := float64(width*rate) / float64(baud)
	within, between := 1.5*char, 3.5*char
	if baud > 19200 {
		within = .00075 * float64(rate)
		between = .00175 * float64(rate)
	}
	var data []byte
	var start int
	var issue string
	for i, b := range stream {
		if len(data) == 0 {
			start = b.start
			issue = ""
		}
		data = append(data, b.value)
		if issue == "" {
			issue = b.issue
		}
		if i+1 < len(stream) {
			// 相邻起始沿的距离减去一个字符才是空闲时间, 两端取样共留一点误差.
			gap := float64(stream[i+1].start-b.start) - char
			if gap < between-1 {
				if gap > within+1 {
					issue = " 字符间隔过长"
				}
				continue
			}
		}

		// 窗口两端常有半帧. 至少要收到站号, 功能码和两字节 CRC 才能核对.
		if len(data) >= 4 {
			text := fmt.Sprintf("站号 %d · 功能 %02X", data[0], data[1])
			if len(data) > 4 {
				label := "数据"
				if data[1]&0x80 != 0 {
					label = "异常码"
				}
				text += fmt.Sprintf(" · %s % X", label, data[2:len(data)-2])
			}
			if len(data) > 256 {
				issue = " 超过 256 字节"
			}
			if serialCRC(data) != 0 {
				issue += " CRC 错误"
			}
			bad := issue != ""
			if !bad {
				issue = " CRC 通过"
			}
			out = append(out, symbol{start, b.end, text + " ·" + issue, bad})
		}
		data = data[:0]
	}
	return out
}
