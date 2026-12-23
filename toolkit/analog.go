package main

import (
	"fmt"
	"math"
)

// ReferenceMV 是本板 AVCC 的实测值. 片内 1.48 V 只有典型值,
// 因此从它反推的供电仅供观察, 不拿来直接校准其它读数.
func (a labArgs) reference() uint16 {
	if a.ReferenceMV == 0 {
		return 3300
	}
	return a.ReferenceMV
}

func millivolts(code, ref uint16) int {
	return (int(code)*int(ref) + 2048) / 4096
}

func temperature(raw []byte, ref uint16) (object, error) {
	if len(raw) != 6 {
		return nil, badSize
	}
	code, internal, cal := le.Uint16(raw), le.Uint16(raw[2:]), le.Uint16(raw[4:])
	if code > 4095 || internal == 0 || internal > 4095 || cal == 0 || cal >= 4095 {
		return nil, badSize
	}
	// TRM 32.3.1, 每颗芯片自己的 CAL125 配合典型斜率 -3.3 mV/°C.
	c := 125 - (float64(code)*float64(ref)-float64(cal)*3300)/4096/3.3
	return object{"Celsius": math.Round(c*10) / 10, "Code": code, "CAL125": cal, "InternalCode": internal,
		"ReferenceMV": ref, "EstimatedVCCMV": int(math.Round(1480 * 4096 / float64(internal)))}, nil
}

type analogData struct {
	Measurements         object  `json:",omitempty"`
	Spectrum             object  `json:",omitempty"`
	TriggerIndex         *uint16 `json:",omitempty"`
	Pin                  string
	Hz, Offset           uint32
	ReferenceMV          uint16
	Codes                []uint16
	MinMV, MaxMV, MeanMV int
}

func analogSamples(pin byte, hz, offset uint32, ref uint16, raw []byte) (*analogData, error) {
	if len(raw) < 2 || len(raw)%2 != 0 || hz == 0 || hz > 100000 || ref < 1800 || ref > 5500 {
		return nil, badSize
	}
	v := &analogData{Pin: portName(pin), Hz: hz, Offset: offset, ReferenceMV: ref, Codes: make([]uint16, len(raw)/2), MinMV: int(ref)}
	var total uint64
	for i := range v.Codes {
		code := le.Uint16(raw[i*2:])
		if code > 4095 {
			return nil, badSize
		}
		v.Codes[i] = code
		mv := millivolts(code, ref)
		v.MinMV = min(v.MinMV, mv)
		v.MaxMV = max(v.MaxMV, mv)
		total += uint64(code) * uint64(ref)
	}
	v.MeanMV = int(math.Round(float64(total) / 4096 / float64(len(v.Codes))))
	return v, nil
}

func analogGroup(pins []byte, hz, offset uint32, ref uint16, data []byte) ([]*analogData, error) {
	if len(pins) < 1 || len(pins) > 4 || len(data)%(2*len(pins)) != 0 {
		return nil, badSize
	}
	n := len(data) / len(pins)
	rows := make([]*analogData, 0, len(pins))
	for i, pin := range pins {
		row, e := analogSamples(pin, hz, offset, ref, data[i*n:(i+1)*n])
		if e != nil {
			return nil, e
		}
		rows = append(rows, row)
	}
	return rows, nil
}

func (r *logEntry) decodeADC(body []byte) error {
	if len(body) < 14 || len(body) > 484 {
		return badSize
	}
	pins, content := body[:1], body[12:]
	if k := body[1]; k != 0 {
		if k < 2 || k > 4 || len(body) < 16 || body[12] != body[0] {
			return badSize
		}
		pins, content = body[12:12+k], body[16:]
	}
	lanes, err := analogGroup(pins, le.Uint32(body[4:]), le.Uint32(body[8:]), le.Uint16(body[2:]), content)
	if err != nil {
		return err
	}
	r.Direction = "ADC"
	if len(lanes) == 1 {
		r.ADC = lanes[0]
	} else {
		r.Channels = lanes
	}
	for i, v := range lanes {
		if i != 0 {
			r.ID += ", "
			r.Data += " / "
		}
		r.ID += v.Pin
		r.Data += fmt.Sprintf("%d 到 %d mV", v.MinMV, v.MaxMV)
	}
	row := lanes[0]
	r.Data = fmt.Sprintf("%d Hz · 第 %d 点起 · 每路 %d 点 · %s", row.Hz, row.Offset, len(row.Codes), r.Data)
	return nil
}
