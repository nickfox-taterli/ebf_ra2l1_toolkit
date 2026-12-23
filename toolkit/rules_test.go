package main

import (
	"bytes"
	"testing"
)

func TestKeySilence(t *testing.T) {
	zero := uint16(0)
	a := labArgs{Trigger: "start", Actions: []ruleAction{
		{Op: "board", BeepHold: true},
		{Op: "waitUntil", Mode: "key", Pin: "P002"},
		{Op: "board", BeepMS: &zero},
	}}
	buf, err := a.compile()
	want := []byte{
		12, 0, 1, 0, 100, 0, 0, 0, 0, 0, 0, 0,
		0x52, 5, 0, 0, 0, 0, 255, 255, 1,
		0x75, 4, 0, 0, 6, 2, 0, 0,
		0x52, 4, 0, 0, 0, 0, 0, 0,
	}
	if err != nil || !bytes.Equal(buf, want) {
		t.Fatal(buf, err)
	}

	// 定时、关、只改灯仍分别用旧 4 字节格式.
	for _, tc := range []struct {
		a    labArgs
		want []byte
	}{
		{labArgs{BeepMS: &zero}, []byte{0, 0, 0, 0}},
		{labArgs{LED: &zero}, []byte{7, 0, 255, 255}},
		{labArgs{BeepHold: true}, []byte{0, 0, 255, 255, 1}},
	} {
		cmd, p, err := tc.a.request("board")
		if err != nil || cmd != 0x52 || !bytes.Equal(p, tc.want) {
			t.Fatal(cmd, p, err)
		}
	}
}

func TestRuleLoops(t *testing.T) {
	loop := ruleAction{Op: "while", Mode: "released", Pin: "P001"}
	group := ruleAction{Op: "repeat", Times: 2}
	stop := ruleAction{Op: "break"}
	branch := ruleAction{Op: "if", Mode: "key", Pin: "P002"}
	otherwise := ruleAction{Op: "else"}
	end := ruleAction{Op: "end"}
	a := labArgs{Trigger: "period", Actions: []ruleAction{group, loop, branch, stop, otherwise, stop, end, end, end}}
	p, err := a.compile()
	if err != nil || p[18] != 0x76 || p[22] != 13 || p[34] != 0x77 {
		t.Fatal(p, err)
	}
	zero := uint16(0)
	for _, bad := range [][]ruleAction{
		{stop}, {group, end, stop}, {branch, stop, end}, {branch, otherwise, stop, end},
		{loop, otherwise, end}, {loop, group, loop, branch, loop, end, end, end, end, end},
		{{Op: "waitUntil", Pin: "P003", Mode: "key"}},
		{{Op: "waitUntil", Pin: "P002", Mode: "released", TimeoutMS: 20}},
		{{Op: "board", BeepHold: true, BeepMS: &zero}},
	} {
		a.Actions = bad
		if _, e := a.compile(); e == nil {
			t.Fatal("接受了不合法的规则", bad)
		}
	}
}
