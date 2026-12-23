package main

import (
	"bytes"
	"strings"
	"testing"
)

func TestRS485(t *testing.T) {
	o := serialRequest{Data: "01 03 00 00 00 02", CRC: true}
	p, err := o.payload()
	if err != nil || !bytes.Equal(p, []byte{1, 3, 0, 0, 0, 2, 0xc4, 0x0b}) || serialCRC(p) != 0 {
		t.Fatal(p, err)
	}
	r := serialRecord("1.2", "RX", p)
	if r.Hex != "01 03 00 00 00 02 C4 0B" || r.CRC != "通过" {
		t.Fatal(r)
	}
	for _, bad := range []serialRequest{
		{Data: "0"},
		{Data: "ff", Text: "hi"},
		{},
		{Data: strings.Repeat("55", 255), CRC: true},
	} {
		if _, err = bad.payload(); err == nil {
			t.Fatal(bad)
		}
	}
	for _, bad := range []serialRequest{
		{Baud: 115200, Bits: 8, Stop: 1, Parity: "N", Echo: true, Slave: 1},
		{Baud: 115200, Bits: 7, Stop: 1, Parity: "E", Slave: 1},
		{Baud: 115200, Bits: 8, Stop: 1, Parity: "X"},
		{Baud: 1200, Bits: 8, Stop: 2, Parity: "N", Gap: 1001},
	} {
		if bad.params() == nil {
			t.Fatal(bad)
		}
	}
}

func Test485Status(t *testing.T) {
	p := make([]byte, 64)
	le.PutUint32(p, 115200)
	p[4], p[5], p[6], p[7] = 2, 1, 8, 1
	p[12], p[20], p[24], p[60] = 1, 8, 9, 3
	v, e := parse485Status(p)
	if e != nil || v.Parity != "E" || v.RX != 8 || v.TX != 9 || v.BadCRC != 3 || !v.Running {
		t.Fatal(v, e)
	}
	if _, e = parse485Status(p[:61]); e == nil {
		t.Fatal("短包")
	}
}
