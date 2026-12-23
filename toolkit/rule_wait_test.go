package main

import (
	"bytes"
	"testing"
)

func TestWaitEncoding(t *testing.T) {
	r := ruleAction{Op: "wait", Mode: "all", TimeoutMS: 1000, WindowMS: 200, Conditions: []waitCondition{
		{Mode: "can", ID: "321", Prefix: "A0", Mask: "f0", Offset: 1},
		{Mode: "ttl", RXPin: "P100", Prefix: "AA 55"},
		{Mode: "rs485", Prefix: "01 03"},
		{Mode: "high", Pin: "P003"},
	}}
	cmd, p, err := r.encode()
	expected := []byte{4, 232, 3, 200, 0, 7, 129, 0, 1, 0x21, 3, 0, 0, 0xa0, 0xf0,
		9, 2, 0, 0, 0xaa, 0x55, 8, 2, 0, 0, 1, 3, 2, 3, 0, 0}
	if err != nil || cmd != 0x78 || !bytes.Equal(p, expected) {
		t.Fatal(cmd, p, err)
	}
	r.Op = "waitUntil"
	r.Mode = "any"
	r.TimeoutMS = 0
	r.WindowMS = 0
	_, p, err = r.encode()
	if err != nil || p[0] != 132 {
		t.Fatal(p, err)
	}
	for _, id := range []string{"*", "", "00000321"} {
		_, p, err = (ruleAction{Op: "waitUntil", Mode: "can", ID: id}).encode()
		if err != nil || p[0] != 1 || p[5] != 7 {
			t.Fatal(p, err)
		}
		want := ^uint32(0)
		if len(id) == 8 {
			want = ext | 0x321
		}
		if le.Uint32(p[9:]) != want {
			t.Fatal(id, p)
		}
	}
	raw := append(make([]byte, 28), 4, 232, 3, 200, 0, 5, 250, 0)
	s, e := decodeRule(raw)
	if e != nil {
		t.Fatal(e)
	}
	w := s["Wait"].(object)
	if w["Count"] != byte(4) || w["Matched"] != byte(5) || w["RemainingMS"] != uint16(250) || w["TimeoutMS"] != uint16(1000) || w["WindowMS"] != uint16(200) {
		t.Fatal(w)
	}
	if _, e := decodeRule(raw[:33]); e == nil {
		t.Fatal("截断的等待状态")
	}
}
func TestWaitRejected(t *testing.T) {
	for _, r := range []ruleAction{
		{Op: "wait", Mode: "can"},
		{Op: "waitUntil", Mode: "rs485", TimeoutMS: 1},
		{Op: "if", Mode: "ttl", RXPin: "P100"},
		{Op: "waitUntil", Mode: "all"},
		{Op: "waitUntil", Mode: "all", Conditions: make([]waitCondition, 9)},
		{Op: "waitUntil", Mode: "all", Conditions: []waitCondition{{Mode: "any"}}},
		{Op: "waitUntil", Mode: "any", WindowMS: 50, Conditions: []waitCondition{{Mode: "can"}}},
		{Op: "waitUntil", Mode: "ttl"},
		{Op: "waitUntil", Mode: "ttl", RXPin: "P003"},
		{Op: "waitUntil", Mode: "can", Prefix: "00 11", Offset: 7},
		{Op: "waitUntil", Mode: "rs485", Prefix: "ab cd", Offset: 255},
		{Op: "waitUntil", Mode: "rs485", Prefix: "A1", Mask: "11 22"},
		{Op: "waitUntil", Mode: "rs485", Prefix: "0"},
		{Op: "waitUntil", Mode: "rs485", TXPin: "P101"},
		{Op: "waitUntil", Mode: "can", ID: "900"},
	} {
		if _, _, err := r.encode(); err == nil {
			t.Fatal("错误参数未拒绝", r)
		}
	}
}
