package main

import (
	"errors"
	"fmt"
	"slices"
	"strings"
)

// 复用信号来自 RA2L1 手册表 A1.1. 引脚顺序和占用模式由板子返回,
// 这样 CLI 和接线图不会各维护一份接线表.
var alternates = map[string]string{
	"P003": "AN003 TS24", "P004": "AN004 TS25 IRQ3", "P005": "AN011", "P006": "AN012", "P007": "AN013", "P008": "AN014",
	"P010": "AN005 TS30-CFC", "P011": "AN006 TS31-CFC", "P012": "AN007 TS32-CFC",
	"P013": "AN008 TS33-CFC", "P014": "AN009 DA0", "P015": "AN010 TS28-CFC IRQ7_A",
	"P100": "RXD0_A MISO0_A SCL0_A SCK1_A SCL1_B MISOA_A GTIOC5B_A IRQ2_A CMPIN0 TS26-CFC AGTIO0_A GTETRGA_A KRM00",
	"P101": "TXD0_A MOSI0_A SDA0_A CTS1_RTS1_A SDA1_B MOSIA_A GTIOC5A_A IRQ1_A CMPREF0 TS16-CFC AGTEE0 GTETRGB_A KRM01",
	"P102": "SCK0_A TXD2_D MOSI2_D SDA2_D RSPCKA_A CRX0_C GTIOC2B_A CMPIN1 ADTRG0_A TS15-CFC AGTO0 GTOWLO_A KRM02",
	"P103": "CTS0_RTS0_A SSLA0_A CTX0_C GTIOC2A_A CMPREF1 TS14-CFC GTOWUP_A KRM03",
	"P104": "RXD0_C MISO0_C SCL0_C SSLA1_A GTIOC1B_C IRQ1_B TS13-CFC GTETRGB_B KRM04",
	"P105": "GTIOC1A_C SSLA2_A IRQ0_B TS34-CFC GTETRGA_C KRM05",
	"P106": "GTIOC8B_A SSLA3_A KRM06", "P107": "GTIOC8A_A KRM07",
	"P113": "GTIOC2A_C TS27-CFC", "P114": "GTIOC2B_C TS29-CFC", "P115": "GTIOC4A_C TS35-CFC",
	"P200": "NMI", "P202": "MISOB_A RXD9_A MISO9_A SCL9_A SCK2_A",
	"P203": "MOSIB_A TXD9_A MOSI9_A SDA9_A CTS2_RTS2_A",
	"P204": "RSPCKB_A SCK0_D SCK9_A SCL0_B GTIOC4B_B CACREF_A TS00 AGTIO1_A GTIW_A",
	"P205": "TXD0_D MOSI0_D SDA0_D",
	"P206": "SSLB1_A RXD0_D MISO0_D SCL0_D SDA1_A IRQ0 GTIU_A", "P208": "AGTOB0_A",
	"P303": "GTIOC7B_A TS02-CFC", "P304": "GTIOC7A_A",
	"P402": "RXD1_B MISO1_B SCL1_B CRX0_B IRQ4 TS18 AGTIO0_E AGTIO1_D",
	"P407": "CTS0_RTS0_D SDA0_B SSLB3_A ADTRG0_B AGTIO0_C RTCOUT",
	"P408": "SCL3_A RXD3_A MISO3_A CTS1_RTS1_D SCL0_C IRQ7_B TS04 GTOWLO_B GTIOC5B_B",
	"P409": "SDA3_A TXD3_A MOSI3_A IRQ6_B TS05 GTOWUP_B GTIOC5A_B",
	"P414": "GTIOC0B_C SSLA1_B", "P415": "GTIOC0A_C SSLA2_B",
	"P500": "GTIOC2A_B GTIU_B", "P503": "SCK1_C AN019 GTETRGA_E", "P504": "CTS1_RTS1_C AN020 GTETRGB_E",
	"P603": "CTS9_RTS9_C GTIOC7A_B", "P608": "GTIOC4B_C", "P609": "GTIOC5A_C", "P610": "GTIOC5B_C",
	"P708": "RXD1_D MISO1_D SCL1_D SSLA3_B",
}

var pinModes = []string{"input", "pullup", "low", "high", "tx", "rx", "fixed", "bus", "pwm", "dac", "scope", "od-low", "od-release"}

func gpioMode(name string, pulse bool) int {
	if name == "release" {
		name = "input"
	}
	i := slices.Index(pinModes, name)
	switch i {
	case 2, 3, 11, 12:
		return i
	case 0, 1:
		if !pulse {
			return i
		}
	}
	return -1
}

var fixedPins = []string{"GND", "3V3", "5V", "MD"}

type pinState struct {
	Pin       string
	Name      string
	Mode      string
	Level     bool
	Pulse     bool
	Writable  bool
	Functions string
	Resources []string
}

// Functions 保留手册里的复用名. Resources 按工具真正使用的接线归类,
// 例如 GPT0 已留给 CAN, SCI1/2 留给控制链路, 不列进 PWM 和 TTL.
func pinResources(p pinState) []string {
	if p.Mode == "fixed" {
		return []string{p.Name}
	}
	if p.Name == "P200" {
		return []string{"NMI"}
	}
	tags := []string{"GPIO", "PORT" + p.Name[1:2]}
	for _, signal := range strings.Fields(p.Functions) {
		switch {
		case strings.HasPrefix(signal, "AN0"):
			tags = append(tags, "ADC "+signal)
		case signal == "DA0":
			tags = append(tags, "DAC "+signal)
		case strings.HasPrefix(signal, "GTIOC") && len(signal) >= 7 && signal[5] != '0':
			tags = append(tags, "PWM GPT"+signal[5:7], "METER GPT"+signal[5:7])
		case strings.HasPrefix(signal, "IRQ"):
			tags = append(tags, strings.Split(signal, "_")[0])
		}
	}
	for _, route := range ttlRoutes {
		role := ""
		if p.Pin == route.TX {
			role = "TX"
		} else if p.Pin == route.RX {
			role = "RX"
		}
		if role != "" {
			tags = append(tags, fmt.Sprintf("TTL SCI%d %s", route.SCI, role))
			break
		}
	}
	switch p.Name {
	case "P100":
		tags = append(tags, "I2C SCL", "SPI MISO")
	case "P101":
		tags = append(tags, "I2C SDA", "SPI MOSI")
	case "P102":
		tags = append(tags, "SPI SCK")
	case "P103":
		tags = append(tags, "SPI CS")
	}
	return tags
}

func findPins(pins []pinState, q string) ([]pinState, error) {
	words := strings.Fields(strings.ToUpper(q))
	if len(words) == 0 {
		return nil, errors.New("请填写要查找的资源, 例如 PWM 或 SCI0 RX")
	}
	found := []pinState{}
	for _, p := range pins {
		text := p.Pin + " " + p.Name + " " + p.Functions + " " + strings.Join(p.Resources, " ")
		if !slices.ContainsFunc(words, func(w string) bool { return !strings.Contains(text, w) }) {
			found = append(found, p)
		}
	}
	return found, nil
}

func connector(i int) string {
	switch {
	case i < 50:
		return fmt.Sprintf("J10-%d", i+1)
	case i < 62:
		return fmt.Sprintf("J9-%d", i-49)
	case i < 74:
		return fmt.Sprintf("J11-%d", i-61)
	default:
		return fmt.Sprintf("U11-%d", i-73)
	}
}

func decodePins(p []byte) ([]pinState, error) {
	if len(p) != 241 {
		return nil, badSize
	}
	pins := make([]pinState, 80)
	for i := range pins {
		code, mode := p[3*i], p[3*i+1]
		if int(mode) >= len(pinModes) || code >= 0xf4 || (mode == 6) != (code >= 0xf0) {
			return nil, badSize
		}
		name := fmt.Sprintf("P%d%02d", code>>4, code&15)
		if code >= 0xf0 {
			name = fixedPins[code-0xf0]
		}
		pins[i] = pinState{Pin: connector(i), Name: name, Mode: pinModes[mode], Level: p[3*i+2] != 0,
			Pulse: int(p[240]) == i, Writable: gpioMode(pinModes[mode], false) >= 0 && name != "P200", Functions: alternates[name]}
		pins[i].Resources = pinResources(pins[i])
	}
	return pins, nil
}

func (b board) gpio(action string, o extraRequest) (any, error) {
	p, e := b.query(0x50, nil)
	if e != nil {
		return nil, e
	}
	pins, e := decodePins(p)
	if e != nil {
		return nil, e
	}
	if action == "find" {
		return findPins(pins, o.Resource)
	}
	if action == "list" {
		return pins, nil
	}
	name := strings.ToUpper(strings.TrimSpace(o.Pin))
	i := slices.IndexFunc(pins, func(v pinState) bool { return v.Pin == name || (v.Mode != "fixed" && v.Name == name) })
	if i < 0 {
		return nil, errors.New("请填写排针编号或端口名, 例如 J10-13 或 P407")
	}
	if action == "get" {
		return pins[i], nil
	}
	if !pins[i].Writable || pins[i].Pulse {
		return nil, errors.New("引脚只读或正在使用, 请先释放该脚")
	}
	mode := gpioMode(o.Mode, action == "pulse")
	if mode < 0 || !(action == "set" && o.MS == 0 || action == "pulse" && mode >= 2 && o.MS > 0) {
		return nil, errors.New("可用 release, input, pullup, low, high, od-low, od-release, 脉冲需要电平和 1 到 65535 ms")
	}
	p, e = b.query(0x51, le.AppendUint16([]byte{byte(i), byte(mode)}, o.MS))
	if e != nil {
		return nil, e
	}
	pins, e = decodePins(p)
	if e != nil {
		return nil, e
	}
	return pins[i], nil
}
