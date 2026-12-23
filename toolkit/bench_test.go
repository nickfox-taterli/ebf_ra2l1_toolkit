package main

import (
	"context"
	"fmt"
	"hash/crc32"
	"strings"
	"testing"
)

func TestPinTable(t *testing.T) {
	p := make([]byte, 241)
	p[0], p[1], p[36], p[37], p[38], p[240] = 0xf2, 6, 0x47, 3, 1, 12
	pins, err := decodePins(p)
	if err != nil || pins[0].Name != "5V" || pins[0].Writable || pins[12].Name != "P407" || !pins[12].Pulse || !pins[12].Level {
		t.Fatal(err, pins)
	}
	for index, want := range map[int]string{12: "J10-13", 50: "J9-1", 63: "J11-2", 79: "U11-6"} {
		if pins[index].Pin != want {
			t.Fatal(pins[index])
		}
	}
	p[1] = 0
	if _, err := decodePins(p); err == nil {
		t.Fatal("不能操作电源脚")
	}
	if _, err := decodePins(p[:240]); err == nil {
		t.Fatal("缺少脉冲状态")
	}
}

func TestLogBlock(t *testing.T) {
	p := make([]byte, 512)
	copy(p, []byte("RLG1"))
	p[4], p[6], p[8], p[12] = 7, 12, 3, 45
	copy(p[16:], []byte{4, 1, 4, 0, 1, 0, 0, 0, 12, 2, 100, 0})
	seal := func() { le.PutUint32(p[508:], crc32.ChecksumIEEE(p[:508])) }
	seal()
	rows, err := decodeBlock(7, p)
	if err != nil || len(rows) != 1 || rows[0].Number != 45 || rows[0].ID != "J10-13" || rows[0].Data != "low 100 ms" {
		t.Fatal(err, rows)
	}
	if _, err := decodeBlock(8, p); err == nil {
		t.Fatal("错块")
	}
	p[18] = 255
	if _, err := decodeBlock(7, p); err == nil {
		t.Fatal("CRC 有误")
	}
	seal()
	if _, err := decodeBlock(7, p); err == nil {
		t.Fatal("记录超出块边界")
	}
}

func TestSequence(t *testing.T) {
	for _, bad := range []string{
		`{"Steps":[{"Op":"lab.scope","Args":{"Pins":["P004"],"Hz":1000,"Samples":512,"Trigger":"match","Levels":"X"}}]}`,
		`{"Steps":[{"Op":"lab.adcCapture","Args":{"Pin":"P003","Hz":1000,"Samples":512,"Trigger":"falling","PreTrigger":512}}]}`,
		`{"Steps":[{"Op":"gpio.pulse","TimeoutMS":30}]}`,
		`{"Steps":[{"Op":"log.clear","Args":{"Confirm":true}}]}`,
		`{"Steps":[{"Op":"info","DelayMS":180001}]}`,
		`{"Steps":[{"Op":"ttl.send","Args":{"Txt":"x"}}]}`,
		`{"Steps":[{"Op":"can.start"}],"Finally":[{"Op":"unknown"}]}`,
	} {
		if _, e := prepareSequence(strings.NewReader(bad), board{}); e == nil {
			t.Fatal(bad)
		}
	}
	want := map[string]any{"Direction": "RX", "Length": float64(2)}
	if matches([]serialRow{{Direction: "RX"}, {Length: 2}}, want) {
		t.Fatal("条件必须在同一帧满足")
	}
	count := 0
	read := step{Op: "ttl.read", TimeoutMS: 500, Expect: want, run: func(context.Context) (any, error) {
		count++
		return serialResult{Rows: []serialRow{{Direction: "RX", Length: count}}}, nil
	}}
	fail := step{Expect: want, run: func(context.Context) (any, error) { return nil, nil }}
	seq := sequence{Steps: []step{read, fail, read}, Finally: []step{fail, {run: func(context.Context) (any, error) { return true, nil }}}}
	result := seq.execute(context.Background())
	if result.OK || count != 2 || len(result.Results) != 4 || !result.Results[3].Cleanup || result.Results[3].Value != true {
		t.Fatal(result)
	}
}

func TestTTLRoutes(t *testing.T) {
	for i, route := range ttlRoutes {
		for _, name := range []string{route.RXPin, route.RX} {
			req := serialRequest{RXPin: name, TXPin: route.TXPin}
			if idx, err := req.route(true); err != nil || int(idx) != i {
				t.Fatal(idx, err)
			}
			if _, err := req.route(false); err == nil {
				t.Fatal("485 不能选接线")
			}
		}
		if !strings.Contains(alternates[route.TXPin], fmt.Sprintf("TXD%d_", route.SCI)) ||
			!strings.Contains(alternates[route.RXPin], fmt.Sprintf("RXD%d_", route.SCI)) {
			t.Fatal(route)
		}
		p := make([]byte, 512)
		copy(p, []byte("RLG1"))
		p[6], p[8], p[12] = 18, 1, 2
		for d := 0; d < 2; d++ {
			copy(p[16+9*d:], []byte{3, byte(i<<4 | d), 1, 0, 0, 0, 0, 0, 0x55})
		}
		le.PutUint32(p[508:], crc32.ChecksumIEEE(p[:508]))
		result, err := decodeBlock(0, p)
		if err != nil || result[0].ID != route.RX || result[1].ID != route.TX {
			t.Fatal(err, result)
		}
	}
}

func TestSerialChannels(t *testing.T) {
	p := make([]byte, 195)
	for i, route := range []byte{0, 2, 1} {
		s := p[65*i:]
		s[0], s[12], s[13] = 1, route, 1
		le.PutUint32(s[1:], 115200)
	}
	p[11], p[76] = 2, 4
	ports, err := decodePorts(p)
	if err != nil || ports[0].Lines != "rx" || ports[1].Lines != "tx" || ports[2].RXPin != "P202" {
		t.Fatal(err, ports)
	}
	p[12] = 2
	if _, err := decodePorts(p); err == nil {
		t.Fatal("SCI0 不能用 SCI3 的接线")
	}
	if _, err := decodePorts(p[:194]); err == nil {
		t.Fatal("长度不对")
	}
	if _, err := (serialRequest{TXPin: "P101", RXPin: "P408"}).route(true); err == nil {
		t.Fatal("跨通道选脚")
	}
	if _, err := (serialRequest{Lines: "rx", Echo: true}).flags(true); err == nil {
		t.Fatal("只收不能回显")
	}
	if _, err := (serialRequest{Lines: "tx"}).flags(false); err == nil {
		t.Fatal("485 不支持单向接线")
	}
}

func TestCANDepth(t *testing.T) {
	for _, d := range []int{64, 128, 256} {
		_, p, e := (options{Depth: d, Rate: 500, Mode: "normal"}).request("start")
		if e != nil {
			t.Fatal(e)
		}
		cfg, err := decodeConfig(append(p, make([]byte, 192)...))
		if err != nil || cfg.Depth != d {
			t.Fatal(cfg, err)
		}
	}
	if _, _, e := (options{Depth: 192, Rate: 500, Mode: "normal"}).request("start"); e == nil {
		t.Fatal("非法容量")
	}
}

func TestPinResources(t *testing.T) {
	for name, want := range map[string]string{"P100": "PWM GPT5B", "P004": "ADC AN004", "P014": "DAC", "P103": "SPI CS", "P101": "I2C SDA"} {
		pin := pinState{Name: name, Functions: alternates[name]}
		pin.Resources = pinResources(pin)
		list, err := findPins([]pinState{pin}, want)
		if len(list) != 1 || err != nil {
			t.Fatal(name, list, err)
		}
	}
	p := pinState{Name: "P414", Functions: alternates["P414"]}
	p.Resources = pinResources(p)
	if list, _ := findPins([]pinState{p}, "PWM"); len(list) != 0 {
		t.Fatal("GPT0 被列入 PWM")
	}
}
