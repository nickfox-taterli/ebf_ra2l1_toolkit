package main

import (
	"bytes"
	"encoding/hex"
	"net/http/httptest"
	"os"
	"testing"
)

func TestWire(t *testing.T) {
	if got := hex.EncodeToString(packet(1, 0, nil)); got != "5aa5010101000000000fc793b3" {
		t.Fatal(got)
	}
	req := packet(0x2a, 42, nil)
	reply := packet(0xaa, 42, []byte{0, 12, 5})
	for i := range reply {
		bad := bytes.Clone(reply)
		bad[i] ^= 0x10
		if _, e := response(bytes.NewReader(bad), req); e == nil {
			t.Fatal(i)
		}
		if _, e := response(bytes.NewReader(reply[:i]), req); e == nil {
			t.Fatal(i)
		}
	}
	if got, err := response(bytes.NewReader(reply), req); err != nil || !bytes.Equal(got, []byte{0, 12, 5}) {
		t.Fatal(got, err)
	}
}

func TestFrames(t *testing.T) {
	for _, s := range []string{"321#CAFEBABE", "00000321#R8", "000#", "1FFFFFFF#00FF", "001#R0"} {
		v, err := frame(s)
		if err != nil || describe(v) != s {
			t.Fatal(s, err)
		}
	}
	for _, s := range []string{"", "0000#FF", "800#", "123#R9", "123#234", "123#001122334455667788", "20000000#11"} {
		if _, err := frame(s); err == nil {
			t.Fatal(s)
		}
	}
	c := options{Slot: 2, Frame: "322#CAFE1234", Trigger: "321#R", Count: 7}
	_, p, e := c.request("reply")
	if e != nil || p[0] != 1 {
		t.Fatal(e)
	}
	buf := make([]byte, 208)
	copy(buf[48:], p[1:])
	cfg, e := decodeConfig(buf)
	if e != nil || len(cfg.Jobs) != 1 || cfg.Jobs[0] != (job{2, c.Frame, c.Trigger, 0, 7, 0}) {
		t.Fatal(cfg, e)
	}
	if _, err := records(make([]byte, 25), 0); err == nil {
		t.Fatal("短帧未检出")
	}
}

func TestLiveSerial(t *testing.T) {
	if os.Getenv("RA2L1_LIVE") == "" {
		t.Skip("设置 RA2L1_LIVE=1 才会访问实板")
	}
	b := board{path: defaultDevice}
	for _, action := range []string{"info", "status", "config"} {
		v, e := b.command(action, options{})
		if e != nil {
			t.Fatal(action, e)
		}
		t.Log(v)
	}
	for i := 0; i < 100; i++ {
		if _, err := b.stats(); err != nil {
			t.Fatal(i, err)
		}
	}
}

func TestWeb(t *testing.T) {
	b := board{path: "/dev/does-not-exist"}
	for _, tc := range []struct {
		lan                  bool
		method, path, origin string
		code                 int
	}{
		{true, "GET", "/", "", 200},
		{false, "GET", "/", "", 403},
		{true, "POST", "/api/send", "http://other", 403},
		{true, "POST", "/api/send", "", 400},
		{true, "POST", "/api/erase", "", 400},
		{true, "GET", "/go.mod", "", 404},
	} {
		req := httptest.NewRequest(tc.method, "http://192.0.2.2:28788"+tc.path, bytes.NewBufferString("{}"))
		req.Header.Set("Origin", tc.origin)
		w := httptest.NewRecorder()
		sameOrigin(newConnections(b, b), tc.lan).ServeHTTP(w, req)
		if w.Code != tc.code {
			t.Fatal(tc, w.Code)
		}
	}
}
