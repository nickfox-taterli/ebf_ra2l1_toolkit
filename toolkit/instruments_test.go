package main

import (
	"bytes"
	"testing"
)

func TestInstrumentRequests(t *testing.T) {
	celsius := -3.5
	image, err := (labArgs{Device: "LM75", Celsius: &celsius}).targetImage()
	if err != nil || !bytes.Equal(image[:6], []byte{1, 0x48, 2, 0, 0xfc, 0x80}) {
		t.Fatal(err, image)
	}
	a := labArgs{Pins: []string{"P101", "P100"}, Segments: []digitalStep{{"10", 2}, {"01", 1}}, Hz: 4000}
	got, err := a.patternData()
	if err != nil || !bytes.Equal(got, []byte{1, 1, 3, 0, 160, 15, 0, 0, 2, 0, 2, 0, 1, 0}) {
		t.Fatal(err, got)
	}
	for _, test := range []struct {
		op   string
		args labArgs
	}{
		{"regWrite", labArgs{Offset: 255, Data: "11 22"}},
		{"spiSlave", labArgs{Mode: 4, Data: "11"}},
		{"meter", labArgs{Pin: "P100", Divider: 2}},
		{"pattern", labArgs{Pins: []string{"P101", "P407"}, Segments: a.Segments, Hz: 100}},
		{"pattern", labArgs{Pins: a.Pins, Segments: []digitalStep{{"00", 257}}, Loop: true, Hz: 100}},
		{"pattern", labArgs{Pins: a.Pins, Segments: []digitalStep{{"X1", 1}}, Hz: 100}},
	} {
		if _, _, err := test.args.request(test.op); err == nil {
			t.Fatal("应拦截无效参数", test.op)
		}
	}
}

func TestStructuredRules(t *testing.T) {
	block := ruleAction{Op: "if", Pin: "P003", Mode: "high"}
	otherwise := ruleAction{Op: "else"}
	end := ruleAction{Op: "end"}
	repeat := ruleAction{Op: "repeat", Times: 12}
	args := labArgs{Trigger: "i2cWrite", Prefix: "10 AA", Actions: []ruleAction{repeat, block, {Op: "regWrite", Offset: 1, Data: "02"}, otherwise, {Op: "wait", Pin: "P000", Mode: "below", Threshold: 1000, TimeoutMS: 800}, end, end}}
	if _, err := args.compile(); err != nil {
		t.Fatal(err)
	}
	for _, bad := range [][]ruleAction{
		{block}, {end}, {repeat, otherwise, end}, {block, otherwise, otherwise, end},
		{block, block, block, block, block, end, end, end, end, end},
		{{Op: "repeat", Times: 0}, end}, {{Op: "wait", Pin: "P003", Mode: "low"}},
	} {
		args.Actions = bad
		if _, err := args.compile(); err == nil {
			t.Fatal("放过了错误的积木", bad)
		}
	}
}
