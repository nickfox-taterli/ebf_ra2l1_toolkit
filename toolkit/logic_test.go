package main

import "testing"

func TestLogicStorage(t *testing.T) {
	args := labArgs{Pins: []string{"P005", "P004", "P006"}, Hz: 25, FlushSeconds: 3}
	cmd, p, err := args.request("logicRecord")
	if err != nil || cmd != 0x6e || le.Uint16(p[8:]) != 75 || p[10] != 5 {
		t.Fatal(cmd, p, err)
	}
	// 三路不按整字节排布. 最后一组跨过第一个字节.
	body := make([]byte, 22)
	body[1], body[2], body[4] = 3, 3, 25
	body[12], body[13] = 0x45, 6
	body[20], body[21] = 0b11010001, 1
	var row logEntry
	if row.decodeLogic(body) != nil {
		t.Fatal("没能解包")
	}
	l := row.Logic
	if l.Pins[0] != "P005" || l.Bits[0] != "101" || l.Bits[1] != "011" || l.Bits[2] != "001" {
		t.Fatal(l)
	}
	if row.decodeLogic(body[:21]) == nil {
		t.Fatal("接受了缺失的尾位")
	}
	body[12] = 0x55
	if row.decodeLogic(body) == nil {
		t.Fatal("接受了重复引脚")
	}
	for _, a := range []labArgs{
		{Hz: 100, Pins: []string{"P003", "P101"}},
		{Hz: 5001, Pins: args.Pins},
		{Hz: 0, Pins: args.Pins},
		{Hz: 1, Pins: args.Pins, FlushSeconds: 1, Points: 7681},
		{Hz: 1, Pins: []string{"P200"}},
		{Hz: 1, Pins: []string{"P003", "P003"}},
	} {
		if _, _, err := a.request("logicRecord"); err == nil {
			t.Fatal(a)
		}
	}
}
