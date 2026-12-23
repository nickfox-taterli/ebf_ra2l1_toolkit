package main

import (
	"errors"
	"fmt"
	"math"
	"math/cmplx"
	"strings"
)

// 采样值保持原样. 主机去直流后加 Hann 窗, 补零到 2 的幂做 FFT.
// 幅度按窗系数之和校正, 输出单边峰值 mV, 不把直流算作主频.
func spectrum(samples []float64, mean float64, rate uint32) object {
	n := 1
	for n < len(samples) {
		n *= 2
	}
	z := make([]complex128, n)
	var weight float64
	for i, x := range samples {
		w := .5 - .5*math.Cos(2*math.Pi*float64(i)/float64(len(samples)))
		weight += w
		z[i] = complex((x-mean)*w, 0)
	}
	for i, j := 1, 0; i < n; i++ {
		b := n >> 1
		for j&b != 0 {
			j ^= b
			b >>= 1
		}
		j ^= b
		if i < j {
			z[i], z[j] = z[j], z[i]
		}
	}
	for m := 2; m <= n; m *= 2 {
		root := cmplx.Rect(1, -2*math.Pi/float64(m))
		for j := 0; j < n; j += m {
			w := complex(1, 0)
			for k := j; k < j+m/2; k++ {
				q := w * z[k+m/2]
				z[k], z[k+m/2] = z[k]+q, z[k]-q
				w *= root
			}
		}
	}
	mv := make([]float64, n/2+1)
	peak := 0
	for i := 1; i < len(mv); i++ {
		amplitude := 2 * cmplx.Abs(z[i]) / weight
		if i == n/2 {
			amplitude *= .5
		}
		mv[i] = math.Round(amplitude*1000) / 1000
		if mv[i] > mv[peak] {
			peak = i
		}
	}
	step := float64(rate) / float64(n)
	return object{"StepHz": step, "PeakHz": float64(peak) * step, "MV": mv}
}

func (a labArgs) analyzeAnalog(row *analogData) {
	if a.Trigger != "" {
		row.TriggerIndex = &a.PreTrigger
	}
	if !a.Analyze {
		return
	}
	x := make([]float64, len(row.Codes))
	lo, hi := math.Inf(1), math.Inf(-1)
	var sum, squares float64
	for i, code := range row.Codes {
		v := float64(code) * float64(row.ReferenceMV) / 4096
		lo = min(lo, v)
		hi = max(hi, v)
		x[i] = v
		squares += v * v
		sum += v
	}
	count := float64(len(x))
	metrics := object{"RMSMV": math.Sqrt(squares / count), "PeakToPeakMV": hi - lo}
	// 小于 8 个 ADC 码的起伏不估算周期. 两个完整上升沿之间再统计占空比.
	if hi-lo >= float64(row.ReferenceMV)*8/4096 {
		bits := make([]byte, len(x))
		high := false
		for i, v := range x {
			if v > lo+.55*(hi-lo) {
				high = true
			}
			if v < lo+.45*(hi-lo) {
				high = false
			}
			bits[i] = '0'
			if high {
				bits[i] = '1'
			}
		}
		measurements := measure(row.Pin, bits, int(row.Hz))
		if hz, ok := measurements["Frequency"].(float64); ok {
			metrics["Frequency"] = hz
			metrics["PeriodUS"] = 1e6 / hz
			metrics["Duty"] = measurements["Duty"]
			metrics["HighUS"] = measurements["HighUS"]
		}
	}
	row.Measurements = metrics
	if len(x) >= 8 {
		row.Spectrum = spectrum(x, sum/count, row.Hz)
	}
}

type symbol struct {
	Start, End int
	Text       string
	Error      bool
}

// 起止索引是闭区间, 便于在工作台放大选中的字节或有问题的停止位.
func decodeBus(a labArgs, bits []string, rate int) object {
	values := []symbol{}
	result := object{}
	n := len(bits[0])
	sample := func(pin, i int) int { return int(bits[pin][i] - '0') }
	emit := func(start, end int, txt string, failed bool) {
		values = append(values, symbol{start, end, txt, failed})
	}
	switch a.Decode {
	case "uart":
		// 以最短完整脉冲估算码元时间. 没有单比特脉冲时请手动指定波特率.
		baud := int(a.Baud)
		if baud == 0 {
			last, run := -1, n
			for i := 1; i < n; i++ {
				if bits[0][i] != bits[0][i-1] {
					if last >= 0 {
						run = min(run, i-last)
					}
					last = i
				}
			}
			if run == n || run < 4 {
				result["Warning"] = "无法估计波特率，请提高采样率或手动指定"
				break
			}
			for _, b := range []int{300, 600, 1200, 2400, 4800, 9600, 14400, 19200, 28800, 38400, 57600, 115200} {
				if abs := math.Abs(float64(rate)/float64(b) - float64(run)); abs < 1.1 {
					baud = b
					break
				}
			}
			if baud == 0 {
				baud = rate / run
			}
			result["Estimated"] = true
		}
		result["Baud"] = baud
		if baud < 1 || baud > rate/4 {
			result["Warning"] = "每位至少需要 4 个采样点"
			break
		}
		for i := 1; i < n; i++ {
			if bits[0][i-1:i+1] != "10" {
				continue
			}
			at := func(k int) int { return i + int(math.Floor((float64(k)+.5)*float64(rate)/float64(baud))) }
			if at(9) >= n {
				break
			}
			if sample(0, at(0)) != 0 {
				continue
			}
			value := 0
			for k := 0; k < 8; k++ {
				value |= sample(0, at(k+1)) << k
			}
			bad := sample(0, at(9)) != 1
			txt := fmt.Sprintf("%02X", value)
			if bad {
				txt += " 停止位错误"
			}
			emit(i, at(9), txt, bad)
			i = at(9)
		}
	case "nec":
		if rate < 5000 {
			result["Warning"] = "NEC 至少需要 5 kS/s"
		} else {
			values = decodeNEC(bits[0], rate)
			if len(values) == 0 && float64(n)/float64(rate) < .068 {
				result["Warning"] = "NEC 整帧约需 68 ms，试试 16 kS/s、2048 点"
			}
		}
	case "dht11", "dht22":
		if rate < 80000 {
			result["Warning"] = "DHT 至少需要 80 kS/s，建议 100 kS/s"
		} else {
			values = decodeDHT(bits[0], rate, a.Decode)
		}
	case "ps2":
		if rate < 80000 {
			result["Warning"] = "PS/2 至少需要 80 kS/s，建议 100 kS/s 或更高"
		} else {
			values = decodePS2(bits[0], bits[1], rate)
		}
	case "i2c":
		// 引脚顺序为 SCL, SDA. 起始或重复起始后第一组按 7 位地址解码.
		active, address := false, false
		start, v, k := 0, 0, 0
		for i := 1; i < n; i++ {
			clock, data := sample(0, i), sample(1, i)
			if clock == 1 && sample(0, i-1) == 1 && data != sample(1, i-1) {
				if data == 0 {
					text := "START"
					if active {
						text = "RESTART"
					}
					emit(i, i, text, false)
					active, address = true, true
					k, v = 0, 0
				} else if active {
					emit(i, i, "STOP", false)
					active = false
				}
			} else if active && clock == 1 && sample(0, i-1) == 0 {
				if k == 0 {
					start = i
				}
				if k < 8 {
					v = v<<1 | data
					k++
					continue
				}
				text := fmt.Sprintf("%02X", v)
				if address {
					text = fmt.Sprintf("0x%02X %s", v>>1, []string{"W", "R"}[v&1])
					address = false
				}
				emit(start, i, text+[]string{" ACK", " NACK"}[data], false)
				k, v = 0, 0
			}
		}
	case "spi":
		// SCK, MOSI, 可选 MISO, 可选低有效 CS. 8 位, 高位先行.
		start, tx, rx, k := 0, 0, 0, 0
		for i := 1; i < n; i++ {
			if len(bits) > 3 && sample(3, i) != 0 {
				k, tx, rx = 0, 0, 0
				continue
			}
			if sample(0, i) == sample(0, i-1) || sample(0, i) != 1-int(a.Mode>>1^a.Mode&1) {
				continue
			}
			if k == 0 {
				start = i
			}
			tx = tx<<1 | sample(1, i)
			if len(bits) > 2 {
				rx = rx<<1 | sample(2, i)
			}
			k++
			if k == 8 {
				text := fmt.Sprintf("TX %02X", tx)
				if len(bits) > 2 {
					text += fmt.Sprintf(" · RX %02X", rx)
				}
				emit(start, i, text, false)
				tx, rx, k = 0, 0, 0
			}
		}
	}
	result["Symbols"] = values
	return result
}

var decoders = []string{"uart", "i2c", "spi", "ps2", "nec", "dht11", "dht22"}

func (a labArgs) validateDecode() error {
	switch a.Decode {
	case "", "uart", "nec", "dht11", "dht22":
		return nil
	case "spi", "i2c", "ps2":
		if len(a.Pins) < 2 {
			return errors.New("请依次选择时钟线和数据线")
		}
		if a.Decode == "spi" && a.Mode > 3 {
			return errors.New("SPI 模式为 0 到 3")
		}
		return nil
	}
	return errors.New("解码支持 " + strings.Join(decoders, "、"))
}

// 时间只在导出时转成 ns, 避免用取整后的单步时间累加引入漂移.
func vcd(pins, bits []string, rate int) string {
	var text strings.Builder
	text.WriteString("$timescale 1ns $end\n$scope module ra2l1 $end\n")
	for i, name := range pins {
		fmt.Fprintf(&text, "$var wire 1 p%d %s $end\n", i, name)
	}
	text.WriteString("$upscope $end\n$enddefinitions $end\n")
	for j := range bits[0] {
		stamp := false
		for i, row := range bits {
			if j == 0 || row[j] != row[j-1] {
				if !stamp {
					fmt.Fprintf(&text, "#%d\n", int64(j)*1e9/int64(rate))
					stamp = true
				}
				fmt.Fprintf(&text, "%cp%d\n", row[j], i)
			}
		}
	}
	fmt.Fprintf(&text, "#%d\n", int64(len(bits[0]))*1e9/int64(rate))
	return text.String()
}
