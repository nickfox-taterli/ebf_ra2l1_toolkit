package main

import (
	"math"
	"strings"
	"testing"
)

func TestSpectrum(t *testing.T) {
	values := make([]float64, 1024)
	for i := range values {
		values[i] = 1500 + 400*math.Sin(2*math.Pi*float64(i)/32)
	}
	fft := spectrum(values, 1500, 32000)
	if fft["PeakHz"] != 1000.0 || math.Abs(fft["MV"].([]float64)[32]-400) > .01 {
		t.Fatal(fft["PeakHz"])
	}
}

func TestDigitalSymbols(t *testing.T) {
	bits := ""
	for _, b := range "111010100101111" {
		bits += strings.Repeat(string(b), 10)
	}
	s := decodeBus(labArgs{Decode: "uart"}, []string{bits}, 96000)
	symbols := s["Symbols"].([]symbol)
	if s["Baud"] != 9600 || len(symbols) != 1 || symbols[0].Text != "A5" {
		t.Fatal(s)
	}
	if !strings.Contains(vcd([]string{"P101"}, []string{"100"}, 100000), "#10000\n0p0") {
		t.Fatal("时间戳错误")
	}
}

func TestTriggerParams(t *testing.T) {
	pins := []string{"P100", "P103"}
	args := labArgs{Pins: pins, Hz: 25000, Samples: 512, Trigger: "match", PreTrigger: 42, Levels: "01"}
	p, e := args.traceRequest([]byte{1})
	if e != nil || le.Uint16(p[3:]) != 9 || le.Uint16(p[5:]) != 8 || le.Uint16(p[7:]) != 42 {
		t.Fatal(p, e)
	}
	for _, bad := range []string{"1", "XX", "2x", "010"} {
		args.Levels = bad
		if _, e := args.traceRequest([]byte{1}); e == nil {
			t.Fatal(bad)
		}
	}
}

func TestDecodeWindow(t *testing.T) {
	line := ""
	for _, b := range "111010100101111" {
		line += strings.Repeat(string(b), 10)
	}
	a := labArgs{Decode: "uart", Hz: 96000, Bits: []string{line}}
	got, err := a.decodeWindow()
	if err != nil || got["Baud"] != 9600 || len(got["Symbols"].([]symbol)) != 1 {
		t.Fatal(got, err)
	}
	for _, bad := range []labArgs{
		{Decode: "spi", Hz: 1000, Bits: []string{"01"}},
		{Decode: "i2c", Hz: 1000, Bits: []string{"01", "0"}},
		{Decode: "nec", Hz: 1000, Bits: []string{"0x1"}},
		{Decode: "uart", Hz: 1000, Bits: []string{""}},
		{Decode: "ps2", Hz: 1000},
		{Decode: "uart", Bits: []string{"01"}},
		{Decode: "uart", Hz: 1000, Bits: []string{strings.Repeat("1", 16385)}},
	} {
		if _, err := bad.decodeWindow(); err == nil {
			t.Fatal("接受了错误的波形参数", bad.Decode)
		}
	}
}
