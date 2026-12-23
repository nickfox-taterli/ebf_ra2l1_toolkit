package main

import (
	"fmt"
	"strings"
)

// NEC 接收头和 DHT 都是先拉低, 再用高电平的长度表示 0 和 1.
// next 是下一次拉低的位置. 窗口末尾看不到下降沿时, 只保留最后一个低脉冲.
type pulsePair struct {
	start, rise, next int
	lowUS, highUS     float64
}

func pulsePairs(line string, rate int) []pulsePair {
	var pairs []pulsePair
	us := 1e6 / float64(rate)
	for i := 0; i < len(line); {
		if line[i] != '0' {
			i++
			continue
		}
		start := i
		for i < len(line) && line[i] == '0' {
			i++
		}
		if i == len(line) {
			break
		}
		rise := i
		for i < len(line) && line[i] == '1' {
			i++
		}
		p := pulsePair{start: start, rise: rise, next: i, lowUS: float64(rise-start) * us}
		if i < len(line) {
			p.highUS = float64(i-rise) * us
		}
		pairs = append(pairs, p)
	}
	return pairs
}

func decodeNEC(line string, rate int) []symbol {
	out := []symbol{}
	pairs := pulsePairs(line, rate)
	// 低电平是解调后的红外脉冲. 数据位和结尾都要有约 560 us 的低电平.
	mark := func(p pulsePair) bool { return p.lowUS >= 300 && p.lowUS <= 850 }
	for i, lead := range pairs {
		if lead.lowUS < 7500 || lead.lowUS > 10500 || i+1 >= len(pairs) {
			continue
		}
		if lead.highUS >= 1700 && lead.highUS <= 2800 && mark(pairs[i+1]) {
			out = append(out, symbol{lead.start, pairs[i+1].rise - 1, "NEC 重复码", false})
			continue
		}
		if lead.highUS < 3500 || lead.highUS > 5500 || i+33 >= len(pairs) || !mark(pairs[i+33]) {
			continue
		}

		var data [4]byte
		valid := true
		for k, p := range pairs[i+1 : i+33] {
			if !mark(p) {
				valid = false
				break
			}
			if p.highUS >= 1200 && p.highUS <= 2200 {
				data[k/8] |= 1 << (k % 8)
			} else if p.highUS < 300 || p.highUS > 900 {
				valid = false
				break
			}
		}
		if !valid {
			continue
		}

		// 标准地址带反码, 扩展地址把这两字节当作小端数. 两种都检查命令反码.
		text := fmt.Sprintf("NEC 地址 0x%02X", data[0])
		if data[0] != ^data[1] {
			text = fmt.Sprintf("NEC 扩展地址 0x%04X", le.Uint16(data[:]))
		}
		text += fmt.Sprintf(" · 命令 0x%02X", data[2])
		bad := data[2] != ^data[3]
		if bad {
			text += " · 命令反码错误"
		}
		out = append(out, symbol{lead.start, pairs[i+33].rise - 1, text, bad})
	}
	return out
}

func decodeDHT(line string, rate int, kind string) []symbol {
	out := []symbol{}
	pairs := pulsePairs(line, rate)
	for i, lead := range pairs {
		// 从传感器的 80 us 低 + 80 us 高开始找, 允许主机的长起始脉冲落在窗口外.
		if lead.lowUS < 65 || lead.lowUS > 105 || lead.highUS < 60 || lead.highUS > 105 || i+40 >= len(pairs) {
			continue
		}
		var data [5]byte
		valid := true
		for k, p := range pairs[i+1 : i+41] {
			if p.lowUS < 30 || p.lowUS > 65 {
				valid = false
				break
			}
			// 0 约 26 us, 1 约 70 us. 中间留出空档, 毛刺和截断不能凑成一帧.
			if p.highUS >= 50 && p.highUS <= 95 {
				data[k/8] |= 0x80 >> (k % 8)
			} else if p.highUS < 12 || p.highUS > 44 {
				valid = false
				break
			}
		}
		if !valid {
			continue
		}

		s := symbol{Start: lead.start, End: pairs[i+40].next - 1}
		if data[0]+data[1]+data[2]+data[3] != data[4] {
			s.Error = true
			s.Text = fmt.Sprintf("%s 校验和错误 · % X", strings.ToUpper(kind), data)
		} else {
			// 统一换成十分之一度和十分之一 %RH. DHT22 的温度最高位单独表示正负.
			rh := int(data[0])*10 + int(data[1])
			temp := int(data[2])*10 + int(data[3])
			if kind == "dht22" {
				rh = int(data[0])<<8 | int(data[1])
				temp = int(data[2]&0x7f)<<8 | int(data[3])
				if data[2]&0x80 != 0 {
					temp = -temp
				}
			}
			s.Text = fmt.Sprintf("%s %.1f %%RH · %.1f °C", strings.ToUpper(kind), float64(rh)/10, float64(temp)/10)
		}
		out = append(out, s)
	}
	return out
}

// 只看键鼠发往主机的方向. 下降沿依次锁存起始位, 8 位数据, 奇校验和停止位.
func decodePS2(clock, data string, rate int) []symbol {
	out := []symbol{}
	var start, last, count, value, parity int
	for i := 1; i < len(clock); i++ {
		if clock[i-1:i+1] != "10" {
			continue
		}
		// 窗口可能从半个字节开始. 遇到帧间空闲或异常短的时钟就重新找起始位.
		period := float64(i-last) * 1e6 / float64(rate)
		if period > 130 || period < 25 {
			count = 0
		}
		last = i
		bit := int(data[i] - '0')
		switch count {
		case 0:
			if bit != 0 {
				continue
			}
			start, value, parity = i, 0, 0
		case 9:
			parity ^= bit
		case 10:
			text := fmt.Sprintf("PS/2 %02X", value)
			if parity != 1 {
				text += " 奇校验错误"
			}
			if bit != 1 {
				text += " 停止位错误"
			}
			out = append(out, symbol{start, i, text, parity != 1 || bit != 1})
			count = 0
			continue
		default:
			value |= bit << (count - 1)
			parity ^= bit
		}
		count++
	}
	return out
}
