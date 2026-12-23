package main

import (
	"strings"
	"testing"
)

func TestNEC(t *testing.T) {
	// 16 kS/s 下, 一个时间单位正好是 9 点. 前面故意留一段不完整的低电平.
	low := func(n int) string { return strings.Repeat("0", 9*n) }
	high := func(n int) string { return strings.Repeat("1", 9*n) }
	message := func(data ...byte) string {
		line := "00111" + low(16) + high(8)
		for _, v := range data {
			for j := 0; j < 8; j++ {
				line += low(1) + high(1+2*int((v>>j)&1))
			}
		}
		return line + low(1) + "1"
	}

	line := message(0x12, 0xed, 0x34, 0xcb)
	repeat := high(10) + low(16) + high(4) + low(1) + "1"
	got := decodeNEC(line+repeat, 16000)
	if len(got) != 2 || got[0] != (symbol{5, len(line) - 2, "NEC 地址 0x12 · 命令 0x34", false}) ||
		got[1].Text != "NEC 重复码" || got[1].End != len(line)+len(repeat)-2 {
		t.Fatal(got)
	}
	got = decodeNEC(message(0x34, 0x12, 0x81, 0x7f), 16000)
	if len(got) != 1 || !got[0].Error || !strings.Contains(got[0].Text, "扩展地址 0x1234") {
		t.Fatal(got)
	}
	for _, cut := range []string{line[:len(line)-1], strings.Replace(line, high(3)+low(1)+high(1), high(3)+low(2)+high(1), 1)} {
		if got := decodeNEC(cut, 16000); len(got) != 0 {
			t.Fatal("接受了残缺或畸形脉冲", got)
		}
	}
}

func TestDHT(t *testing.T) {
	// 100 kS/s, 0 和 1 分别保持 30 us 和 70 us. 直接从响应开始采.
	wave := func(data ...byte) string {
		line := "0000000011111111"
		for _, v := range data {
			for j := 7; j >= 0; j-- {
				line += "00000111"
				if v&(1<<j) != 0 {
					line += "1111"
				}
			}
		}
		return line + "000001"
	}
	d11 := wave(55, 0, 23, 0, 78)
	d22 := wave(2, 0x92, 0x80, 46, 0x42)
	for _, tc := range []struct{ kind, line, want string }{
		{"dht11", d11, "DHT11 55.0 %RH · 23.0 °C"},
		{"dht22", d22, "DHT22 65.8 %RH · -4.6 °C"},
	} {
		got := decodeDHT(tc.line, 100000, tc.kind)
		if len(got) != 1 || got[0] != (symbol{0, len(tc.line) - 7, tc.want, false}) {
			t.Fatal(got)
		}
	}
	got := decodeDHT(wave(55, 0, 23, 0, 77), 100000, "dht11")
	if len(got) != 1 || !got[0].Error || !strings.Contains(got[0].Text, "校验和错误") {
		t.Fatal(got)
	}
	for _, line := range []string{d11[:len(d11)-6], d11[:32] + "11111111111" + d11[32:], "1111"} {
		if got := decodeDHT(line, 100000, "dht11"); len(got) != 0 {
			t.Fatal("误判为完整帧", got)
		}
	}
}

func TestPS2(t *testing.T) {
	var clk, data string
	send := func(bits string) {
		for _, bit := range bits {
			clk += "11110000"
			data += strings.Repeat(string(bit), 8)
		}
		clk += strings.Repeat("1", 20)
		data += strings.Repeat("1", 20)
	}
	send("000")
	send("0" + "00111000" + "01")
	send("0" + "00111000" + "10")
	got := decodePS2(clk, data, 100000)
	if len(got) != 2 || got[0] != (symbol{48, 128, "PS/2 1C", false}) || !got[1].Error ||
		!strings.Contains(got[1].Text, "奇校验错误 停止位错误") {
		t.Fatal(got)
	}
	if err := (labArgs{Pins: []string{"P100"}, Decode: "ps2"}).validateDecode(); err == nil {
		t.Fatal("PS/2 缺数据线")
	}
}

func TestDecodeRateLimits(t *testing.T) {
	for _, kind := range []string{"ps2", "nec", "dht11", "dht22"} {
		a := labArgs{Decode: kind, Pins: []string{"P100", "P101"}, Hz: 1000, Samples: 32}
		if _, _, err := a.request("scope"); err != nil {
			t.Fatal(err)
		}
		got := decodeBus(a, []string{"01", "01"}, 1000)
		if got["Warning"] == nil || len(got["Symbols"].([]symbol)) != 0 {
			t.Fatal(kind, got)
		}
	}
}
