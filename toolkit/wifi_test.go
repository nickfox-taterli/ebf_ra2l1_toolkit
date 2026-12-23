package main

import (
	"bytes"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

func TestWiFiStatic(t *testing.T) {
	w := wifiRequest{Action: "static", IP: "192.0.2.200", Gateway: "192.0.2.1", Mask: "255.255.255.0"}
	cmd, p, err := w.encode()
	if cmd != wifiIPv4 || err != nil || !bytes.Equal(p, []byte{0, 192, 0, 2, 200, 192, 0, 2, 1, 255, 255, 255, 0}) {
		t.Fatal(cmd, p, err)
	}
	raw := make([]byte, 56)
	raw[1] = 1
	copy(raw[2:], p[1:])
	copy(raw[14:], []byte{1, 2, 3, 4, 5, 6, 1, 7, 0xdc, 0xff})
	copy(raw[24:], "测试")
	s, err := decodeWiFi(raw)
	if err != nil || !w.matches(s) || s.RSSI != -36 || s.Channel != 7 || s.MAC != "01:02:03:04:05:06" || s.SSID != "测试" {
		t.Fatal(s, err)
	}
	for _, v := range []struct{ ip, gw, mask string }{
		{"192.0.2.0", w.Gateway, w.Mask}, {"192.0.2.255", w.Gateway, w.Mask},
		{w.IP, w.IP, w.Mask}, {w.IP, "192.168.0.1", w.Mask}, {w.IP, w.Gateway, "255.255.0.255"},
		{w.IP, w.Gateway, "255.255.255.254"}, {w.IP, w.Gateway, "255.255.255.128"},
		{"::1", w.Gateway, w.Mask}, {"bad", w.Gateway, w.Mask}, {"224.0.0.7", "224.0.0.1", w.Mask},
	} {
		bad := wifiRequest{Action: "static", IP: v.ip, Gateway: v.gw, Mask: v.mask}
		if _, _, err := bad.encode(); err == nil {
			t.Fatal(v)
		}
	}
	if _, err := decodeWiFi(raw[:55]); err == nil {
		t.Fatal("接受了截断帧")
	}
	raw[0] = 1
	w.Action = "dhcp"
	_, p, err = w.encode()
	s, _ = decodeWiFi(raw)
	if err != nil || !bytes.Equal(p, []byte{1}) || !w.matches(s) {
		t.Fatal(s, p, err)
	}
	raw[0] = 255
	s, _ = decodeWiFi(raw)
	if w.matches(s) || s.Mode != "unknown" {
		t.Fatal(s)
	}
}
func TestWiFiJoin(t *testing.T) {
	w := wifiRequest{Action: "join", SSID: "测试", Password: "secret"}
	cmd, p, err := w.encode()
	if err != nil || cmd != wifiJoin || !bytes.Equal(p, append([]byte{6}, "测试secret"...)) {
		t.Fatal("SSID 要按字节数计算")
	}
	for _, bad := range []wifiRequest{
		{Action: "join"}, {Action: "join", SSID: "ab\x00cd"}, {Action: "join", SSID: strings.Repeat("网", 11)},
		{Action: "join", SSID: "test", Password: "a\nb"}, {Action: "join", SSID: "test", Password: strings.Repeat("a", 65)},
	} {
		if _, _, err := bad.encode(); err == nil {
			t.Fatal("接受了无效的入网参数")
		}
	}
	out, _ := json.Marshal(wifiState{})
	if bytes.Contains(out, []byte("Password")) {
		t.Fatal("状态里不能有密码")
	}
	if _, err := networkBoard("127.0.0.1").wifiCommand(w); err == nil {
		t.Fatal("配网绕过了串口")
	}
}
func TestWiFiHTTP(t *testing.T) {
	uart := board{path: "/dev/no-such-serial"}
	h := newConnections(uart, networkBoard("127.0.0.1"))
	for _, raw := range []string{`{"Action":"dhcp"}{}`, `{"Action":"static"}`, `{"Action":"join","Token":"secret"}`, `{"Action":"join","SSID":"a","Password":"secret"}`} {
		req := httptest.NewRequest(http.MethodPost, "/api/wifi", strings.NewReader(raw))
		req.Header.Set("X-RA-Link", "tcp")
		out := httptest.NewRecorder()
		h.ServeHTTP(out, req)
		if out.Code != 400 || strings.Contains(out.Body.String(), "secret") || h.remote.tcp == nil {
			t.Fatal("错误处理时要保护凭据和原连接", out.Code)
		}
	}
}
