package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"sync"
	"time"
)

const discoveryPort = 8267

// 一次只找一块板. 广播和手动填 IP 都走这个入口, 端口由协议固定.
// 手动指定时也发一次单播, 可以唤醒空闲后关闭的监听. 旧固件直接走 TCP.
func locate(host string) (string, error) {
	target := net.IPv4bcast
	automatic := host == "auto"
	if !automatic {
		target = net.ParseIP(host).To4()
		if target == nil || !target.IsGlobalUnicast() {
			return "", errors.New("请填写有效的 IPv4 地址")
		}
	}

	socket, err := net.ListenUDP("udp4", nil)
	if err != nil {
		if !automatic {
			return host, nil
		}
		return "", err
	}
	defer socket.Close()

	remote := &net.UDPAddr{IP: target, Port: discoveryPort}
	var buf [64]byte
	for attempt := 0; attempt < 3; attempt++ {
		if _, err := socket.WriteToUDP([]byte("RA2L1 FIND 1"), remote); err != nil {
			if !automatic {
				return host, nil
			}
			return "", err
		}
		socket.SetReadDeadline(time.Now().Add(400 * time.Millisecond))

		for {
			n, from, err := socket.ReadFromUDP(buf[:])
			if err != nil {
				break
			}
			if from.Port != discoveryPort || string(buf[:n]) != "RA2L1 APP 1 8266" {
				continue
			}
			if automatic || target.Equal(from.IP) {
				return from.IP.String(), nil
			}
		}

		if !automatic {
			return host, nil
		}
	}
	return "", errors.New("没有发现设备，请检查 WiFi 或手动输入 IP")
}

// 两个页面共用当前 WiFi 地址. 只在验证新地址后替换连接, 失败时旧配置仍然有效.
type connections struct {
	mu     sync.RWMutex
	local  board
	wired  http.Handler
	wifi   http.Handler
	remote board
}

func newConnections(uart, preferred board) *connections {
	c := &connections{local: uart, wired: deviceHandler(uart)}
	if preferred.tcp != nil {
		c.remote = preferred
		c.wifi = deviceHandler(preferred)
	}
	return c
}

func (c *connections) configure(host string) error {
	ip, err := locate(host)
	if err != nil {
		return err
	}

	c.mu.Lock()
	defer c.mu.Unlock()

	return c.connectLocked(ip)
}

func (c *connections) connectLocked(ip string) error {
	candidate := networkBoard(ip)
	if c.remote.path == candidate.path {
		candidate = c.remote
	}

	// UDP 应答只用来找地址, 真正连接后再用二进制 INFO 检查 APP.
	info, err := candidate.query(1, nil)
	if err != nil {
		return err
	}
	if len(info) != 26 || info[0] != 1 {
		return fmt.Errorf("%s 未运行 RA2L1 APP", ip)
	}

	c.remote = candidate
	c.wifi = deviceHandler(candidate)
	return nil
}

func (c *connections) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	if r.URL.Path == "/api/wifi" {
		c.boardWiFi(w, r)
		return
	}
	if r.URL.Path == "/api/links" {
		c.settings(w, r)
		return
	}

	c.mu.RLock()
	wifi := c.wifi
	c.mu.RUnlock()

	link := r.Header.Get("X-RA-Link")
	switch {
	case link == "uart" || (link == "" && wifi == nil):
		c.wired.ServeHTTP(w, r)
	case (link == "tcp" || link == "") && wifi != nil:
		wifi.ServeHTTP(w, r)
	default:
		http.Error(w, "请先设置 WiFi 连接", http.StatusBadRequest)
	}
}

func (c *connections) settings(w http.ResponseWriter, r *http.Request) {
	if r.Method == http.MethodPost {
		var request struct{ IP string }
		dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, 256))
		dec.DisallowUnknownFields()
		if dec.Decode(&request) != nil || dec.Decode(&struct{}{}) != io.EOF {
			http.Error(w, "请检查网络参数", http.StatusBadRequest)
			return
		}
		if err := c.configure(request.IP); err != nil {
			http.Error(w, err.Error(), http.StatusBadRequest)
			return
		}
	} else if r.Method != http.MethodGet {
		http.Error(w, "不支持此操作", http.StatusMethodNotAllowed)
		return
	}

	c.mu.RLock()
	defer c.mu.RUnlock()
	links := map[string]string{"uart": "串口", "tcp": "WiFi"}
	if c.remote.tcp != nil {
		host, _, _ := net.SplitHostPort(c.remote.tcp.addr)
		links["ip"] = host
	}
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(links)
}

// APP 空闲 120 秒会关闭整个监听. Web 服务用 INFO 保持连接, 不消费总线记录.
func (c *connections) keepListening() {
	ticker := time.NewTicker(45 * time.Second)
	defer ticker.Stop()
	for range ticker.C {
		c.mu.RLock()
		remote := c.remote
		c.mu.RUnlock()
		if remote.tcp == nil {
			continue
		}

		if _, err := remote.query(1, nil); err != nil {
			log.Printf("WiFi 保活失败, %v", err)
		}
	}
}
