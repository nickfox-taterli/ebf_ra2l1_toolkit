package main

import (
	"bytes"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"testing"
	"time"
)

func TestNetworkSettings(t *testing.T) {
	uart := board{path: "/dev/does-not-exist"}
	links := newConnections(uart, uart)
	h := sameOrigin(links, true)

	// 地址无效时保留已有连接. 显式指定 WiFi 的请求也不能误发给串口.
	for _, tc := range []struct {
		method   string
		path     string
		data     string
		link     string
		expected int
	}{
		{"GET", "links", "", "", 200},
		{"POST", "links", `{"ip":"bad"}`, "", 400},
		{"POST", "links", `{"ip":"192.168.1.2:9999"}`, "", 400},
		{"POST", "links", `{"ip":"255.255.255.255"}`, "", 400},
		{"POST", "info", "{}", "tcp", 400},
		{"POST", "info", "{}", "unknown", 400},
		{"POST", "start", `{"Mode":"loop","Rate":500}`, "uart", 400},
	} {
		req := httptest.NewRequest(tc.method, "http://localhost/api/"+tc.path, bytes.NewBufferString(tc.data))
		req.Header.Set("X-RA-Link", tc.link)
		w := httptest.NewRecorder()
		h.ServeHTTP(w, req)
		if w.Code != tc.expected || links.wifi != nil {
			t.Fatalf("%s %s: %d %s", tc.method, tc.path, w.Code, w.Body.String())
		}
	}
}

func TestSplitResponse(t *testing.T) {
	// 最大的 485 记录连同状态码共 263 字节, 故意把帧头和载荷拆开.
	request := packet(0x33, 71, nil)
	data := make([]byte, 263)
	le.PutUint16(data[1:], 256)
	data[262] = 0xff
	reply := packet(0xb3, 71, data)
	fragments := io.MultiReader(
		bytes.NewReader(reply[:2]),
		bytes.NewReader(reply[2:46]),
		bytes.NewReader(reply[46:]),
	)
	got, err := response(fragments, request)
	if err != nil || !bytes.Equal(got, data) {
		t.Fatal(len(got), err)
	}
}

func TestNoRetryAfterWrite(t *testing.T) {
	client, peer := net.Pipe()
	tcp := tcpLink{conn: client}
	go func() {
		defer peer.Close()
		buf := make([]byte, 13)
		io.ReadFull(peer, buf)
	}()
	if _, err := tcp.query(0x23, nil); err == nil || tcp.conn != nil {
		t.Fatal("应答中断后必须报告错误并丢弃连接")
	}
}

func TestLiveWiFi(t *testing.T) {
	if os.Getenv("RA2L1_WIFI") == "" {
		t.Skip("设置 RA2L1_WIFI=1 才访问局域网设备")
	}
	uart := board{path: "/dev/does-not-exist"}
	links := newConnections(uart, uart)
	if err := links.configure("auto"); err != nil {
		t.Fatal(err)
	}
	ip, _, _ := net.SplitHostPort(links.remote.tcp.addr)
	if err := links.configure(ip); err != nil {
		t.Fatal(err)
	}
	// 同一块板只有一个 WiFi 连接名额, 两个页面的请求必须排队.
	done := make(chan int, 2)
	for _, path := range []string{"status", "rs485/status"} {
		go func() {
			req := httptest.NewRequest(http.MethodPost, "http://localhost/api/"+path, bytes.NewBufferString("{}"))
			req.Header.Set("X-RA-Link", "tcp")
			w := httptest.NewRecorder()
			links.ServeHTTP(w, req)
			done <- w.Code
		}()
	}
	for i := 0; i < 2; i++ {
		if code := <-done; code != 200 {
			t.Fatal(code)
		}
	}
	time.Sleep(800 * time.Millisecond)
	tcp := links.remote.tcp
	tcp.mu.Lock()
	defer tcp.mu.Unlock()
	if tcp.conn != nil {
		t.Fatal("空闲时仍占用 TCP 连接")
	}
}
