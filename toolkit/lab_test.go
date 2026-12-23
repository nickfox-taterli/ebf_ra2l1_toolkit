package main

import (
	"bytes"
	"hash/crc32"
	"testing"
)

func TestLabWaveAndScope(t *testing.T) {
	a := labArgs{Pins: []string{"P100", "P107"}, Drive: "P101", Pattern: "110000011", Hz: 200000}
	cmd, p, err := a.request("scope")
	// 9 位跨两个字节, 另留一个启动前的样本, 最后一拍输出低.
	if err != nil || cmd != 0x57 || !bytes.Equal(p, []byte{1, 0x11, 10, 0, 64, 13, 3, 0, 0x83, 1}) {
		t.Fatal(cmd, p, err)
	}
	a = labArgs{Values: []uint16{1, 4095}, Hz: 20000}
	cmd, p, err = a.request("wave")
	if err != nil || cmd != 0x5e || !bytes.Equal(p, []byte{32, 78, 0, 0, 1, 0, 255, 15}) {
		t.Fatal(cmd, p, err)
	}
	r := measure("P100", []byte("11010001000100"), 4000)
	if r["Frequency"] != 1000.0 || r["Duty"] != 25.0 || r["HighUS"] != 250.0 {
		t.Fatal(r)
	}
	if _, found := measure("P100", []byte("000111"), 100)["Frequency"]; found {
		t.Fatal("不足一个完整周期")
	}
}

func TestLabBadInput(t *testing.T) {
	for _, tc := range []struct {
		op string
		a  labArgs
	}{
		{"wave", labArgs{Hz: 1, Values: []uint16{0, 4096}}},
		{"wave", labArgs{Hz: 1, Values: make([]uint16, 257)}},
		{"scope", labArgs{Pins: []string{"P100", "P003"}, Samples: 64, Hz: 1000}},
		{"scope", labArgs{Pins: []string{"P100"}, Pattern: "1x", Drive: "P101", Hz: 1000}},
		{"spi", labArgs{Clock: "P102", MOSI: "P101", MISO: "p101", Data: "aa"}},
		{"adc", labArgs{Pins: []string{"P016"}}},
		{"save", labArgs{Keep: []string{"gpio"}}},
		{"presetDelete", labArgs{Slot: 0}},
		{"arm", labArgs{Trigger: "key", Pin: "P003", Actions: []ruleAction{{Op: "dacOff"}}}},
		{"arm", labArgs{Trigger: "can", ID: "321", Prefix: "000102030405060708", Actions: []ruleAction{{Op: "dacOff"}}}},
	} {
		if _, _, err := tc.a.request(tc.op); err == nil {
			t.Errorf("不应接受 %s %+v", tc.op, tc.a)
		}
	}
}

func TestLabStorage(t *testing.T) {
	a := labArgs{Slot: 4, Name: "试验", Trigger: "rs485", Once: true, Prefix: "01 03",
		Actions: []ruleAction{{Op: "gpio", Pin: "P407", Mode: "high", MS: 50, DelayMS: 300}}}
	cmd, p, err := a.request("presetSave")
	if err != nil || cmd != 0x5d || !bytes.Equal(p[:6], []byte{4, 2, 'R', 'U', 'L', '1'}) ||
		le.Uint32(p[6:]) != crc32.ChecksumIEEE(p[10:]) || int(le.Uint16(p[10:])) != len(p)-38 || p[12] != 6 {
		t.Fatal(cmd, p, err)
	}
	want := []byte{8, 0, 1, 2, 100, 0, 0, 0, 0, 0, 0, 0, 1, 3, 0x51, 4, 44, 1, 0x47, 3, 50, 0}
	if !bytes.Equal(p[38:], want) {
		t.Fatal(p[38:])
	}
	a.Keep = []string{"can", "ttl", "led"}
	if _, p, err := a.request("save"); err != nil || !bytes.Equal(p, []byte{1, 13}) {
		t.Fatal(p, err)
	}

}

func TestAnalogAcquisition(t *testing.T) {
	a := labArgs{Pin: "P003", Hz: 5000, Points: 5555, ReferenceMV: 3265}
	cmd, p, err := a.request("adcRecord")
	if err != nil || cmd != 0x65 || len(p) != 11 || p[0] != 3 || le.Uint32(p[1:]) != 5000 || le.Uint32(p[5:]) != 5555 || le.Uint16(p[9:]) != 3265 {
		t.Fatal(cmd, p, err)
	}
	a.Hz = 5001
	if _, _, err = a.request("adcRecord"); err == nil {
		t.Fatal("快速抓取不得超过 RAM 容量")
	}
	if _, _, err = a.request("adcCapture"); err == nil {
		t.Fatal("波形抓取使用 Samples")
	}

	t1, err := temperature([]byte{102, 3, 64, 7, 102, 3}, 3300)
	if err != nil || t1["Celsius"] != 125.0 {
		t.Fatal(t1, err)
	}
	if _, err = temperature(make([]byte, 6), 3300); err == nil {
		t.Fatal("内参为零")
	}

	b := make([]byte, 512)
	copy(b, "RLG1")
	le.PutUint16(b[6:], 492)
	le.PutUint32(b[8:], 1)
	le.PutUint32(b[12:], 1)
	b[16] = 5
	le.PutUint16(b[18:], 484)
	b[24] = 14
	le.PutUint16(b[26:], 3300)
	le.PutUint32(b[28:], 5000)
	le.PutUint32(b[32:], 236)
	le.PutUint16(b[506:], 2048)
	le.PutUint32(b[508:], crc32.ChecksumIEEE(b[:508]))
	rows, err := decodeBlock(0, b)
	if err != nil || len(rows) != 1 || rows[0].ADC == nil {
		t.Fatal(err, rows)
	}
	v := rows[0].ADC
	if len(v.Codes) != 236 || v.Pin != "P014" || v.MaxMV != 1650 || v.Offset != 236 {
		t.Fatal(v)
	}
	b[506] ^= 1
	if _, err = decodeBlock(0, b); err == nil {
		t.Fatal("不应接收 CRC 错误的 ADC 块")
	}
}
