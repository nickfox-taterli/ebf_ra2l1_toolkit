package main

import (
	"strings"
	"testing"
)

func TestUARTFormats(t *testing.T) {
	for _, tc := range []struct {
		format, tail string
		bad          bool
	}{
		{"8N1", "1", false},
		{"8N2", "11", false},
		{"8N2", "01", true},
		{"8E1", "01", false},
		{"8E1", "11", true},
		{"8O1", "11", false},
		{"8O1", "10", true},
	} {
		// 0x53 有四个 1. 每位只采 4 点, 也要能区分校验位和停止位.
		var line string
		for _, digit := range "11011001010" + tc.tail {
			line += strings.Repeat(string(digit), 4)
		}
		a := labArgs{Decode: "uart", Baud: 19200, UARTFormat: tc.format}
		got := decodeBus(a, []string{line}, 76800)["Symbols"].([]symbol)
		if len(got) != 1 || !strings.HasPrefix(got[0].Text, "53") || got[0].Error != tc.bad {
			t.Fatal(tc, got)
		}
	}
	if err := (labArgs{Decode: "modbus", UARTFormat: "7E1"}).validateDecode(1); err == nil {
		t.Fatal("不支持的格式")
	}
}

func TestModbusRTU(t *testing.T) {
	// 按 9600 8N1 发已知的读寄存器请求和异常回复, 空闲恰好 3.5 个字符.
	serial := func(data ...byte) string {
		var line string
		for _, v := range data {
			line += strings.Repeat("0", 10)
			for i := 0; i < 8; i++ {
				line += strings.Repeat([]string{"0", "1"}[(v>>i)&1], 10)
			}
			line += strings.Repeat("1", 10)
		}
		return line
	}
	req := serial(1, 3, 0, 0, 0, 10, 0xc5, 0xcd)
	resp := serial(1, 0x83, 2, 0xc0, 0xf1)
	a := labArgs{Decode: "modbus"}
	dec := func(line string) []symbol {
		return decodeBus(a, []string{"11" + line}, 96000)["Symbols"].([]symbol)
	}
	got := dec(req + strings.Repeat("1", 350) + resp)
	if len(got) != 2 || got[0] != (symbol{2, 797, "站号 1 · 功能 03 · 数据 00 00 00 0A · CRC 通过", false}) ||
		got[1].Start != 1152 || got[1].Error || !strings.Contains(got[1].Text, "异常码 02") {
		t.Fatal(got)
	}
	for _, tc := range []struct{ line, issue string }{
		{req[:100] + strings.Repeat("1", 200) + req[100:], "字符间隔过长"},
		{req[:90] + strings.Repeat("0", 10) + req[100:], "停止位错误"},
		{req[:700] + serial(0xcc), "CRC 错误"},
	} {
		got := dec(tc.line)
		if len(got) != 1 || !got[0].Error || !strings.Contains(got[0].Text, tc.issue) {
			t.Fatal(tc.issue, got)
		}
	}
	if got := dec(req[:301]); len(got) != 0 {
		t.Fatal("无 CRC 的半帧", got)
	}
	a.Baud = 115200
	if decodeBus(a, []string{req}, 200000)["Warning"] == nil {
		t.Fatal("采样率不足")
	}
}
