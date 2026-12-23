package main

import (
	"bytes"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/netip"
	"os"
	"strings"
	"time"
)

const (
	wifiJoin = 0x0d
	wifiIPv4 = 0x0f
)

// 入参和回读故意分开. 密码只随 join 发一次, 不进应答或日志.
type wifiRequest struct {
	Action, SSID, Password string
	IP, Gateway, Mask      string
}

type wifiState struct {
	Mode, IP, Gateway, Mask string
	MAC, SSID               string
	Listening, Connected    bool
	Channel                 byte
	RSSI                    int16
	Warning                 string `json:",omitempty"`
}

func (w wifiRequest) encode() (byte, []byte, error) {
	switch w.Action {
	case "status":
		return wifiIPv4, nil, nil
	case "dhcp":
		return wifiIPv4, []byte{1}, nil
	case "join":
		if len(w.SSID) < 1 || len(w.SSID) > 32 || len(w.Password) > 64 ||
			strings.ContainsAny(w.SSID+w.Password, "\x00\r\n") {
			return 0, nil, errors.New("SSID 需要 1 到 32 字节, 密码最多 64 字节, 不允许换行或空字符")
		}
		p := append([]byte{byte(len(w.SSID))}, w.SSID...)
		return wifiJoin, append(p, w.Password...), nil
	case "static":
		ip, _ := netip.ParseAddr(w.IP)
		gw, _ := netip.ParseAddr(w.Gateway)
		mask, _ := netip.ParseAddr(w.Mask)
		if !mask.Is4() {
			return 0, nil, errors.New("请填写点分十进制子网掩码")
		}
		bits, _ := net.IPMask(mask.AsSlice()).Size()
		if bits < 1 || bits > 30 {
			return 0, nil, errors.New("子网掩码需要连续, 长度为 1 到 30 位")
		}
		// 这是局域网站点, 网关也要能在本网段直接访问.
		valid := func(a netip.Addr) bool {
			if !a.Is4() || !a.IsGlobalUnicast() || a.As4()[0] == 0 || a.As4()[0] >= 224 {
				return false
			}
			hostMask := ^uint32(0) >> bits
			host := binary.BigEndian.Uint32(a.AsSlice()) & hostMask
			return host != 0 && host != hostMask
		}
		if !valid(ip) || !valid(gw) || ip == gw || !netip.PrefixFrom(ip, bits).Contains(gw) {
			return 0, nil, errors.New("IP 和网关必须是同一子网的两个有效主机地址")
		}
		p := append([]byte{0}, ip.AsSlice()...)
		p = append(p, gw.AsSlice()...)
		return wifiIPv4, append(p, mask.AsSlice()...), nil
	default:
		return 0, nil, errors.New("请选择 status、join、dhcp 或 static")
	}
}

func decodeWiFi(p []byte) (wifiState, error) {
	if len(p) != 56 {
		return wifiState{}, errors.New("板端 WiFi 应答长度不符")
	}
	mode := "unknown"
	if p[0] == 0 {
		mode = "static"
	} else if p[0] == 1 {
		mode = "dhcp"
	}
	return wifiState{
		Mode: mode, Listening: p[1] != 0,
		IP: net.IP(p[2:6]).String(), Gateway: net.IP(p[6:10]).String(), Mask: net.IP(p[10:14]).String(),
		MAC: net.HardwareAddr(p[14:20]).String(), Connected: p[20] != 0, Channel: p[21],
		RSSI: int16(le.Uint16(p[22:24])), SSID: string(bytes.TrimRight(p[24:], "\x00")),
	}, nil
}

func (w wifiRequest) matches(s wifiState) bool {
	if !s.Connected || !s.Listening || s.IP == "0.0.0.0" {
		return false
	}
	switch w.Action {
	case "join":
		return w.SSID == s.SSID
	case "static":
		return s.Mode == "static" && s.IP == w.IP && s.Gateway == w.Gateway && s.Mask == w.Mask
	case "dhcp":
		return s.Mode == "dhcp"
	}
	return false
}

func (b board) wifiCommand(w wifiRequest) (wifiState, error) {
	var state wifiState
	if b.tcp != nil {
		return state, errors.New("板端配网只走控制串口, 请去掉 -tcp")
	}
	cmd, p, err := w.encode()
	if err != nil {
		return state, err
	}
	f, err := openPort(b.path)
	if err != nil {
		return state, fmt.Errorf("请检查主机到板子的控制串口, %w", err)
	}
	defer f.Close()
	if w.Action != "status" {
		if _, err = transact(f, cmd, p); err != nil {
			return state, err
		}
	}
	// ESP 复位完成和取得地址是两件事. 写只发一次, 后面只读实际状态.
	deadline := time.Now().Add(15 * time.Second)
	for {
		raw, e := transact(f, wifiIPv4, nil)
		if e != nil {
			return state, e
		}
		state, err = decodeWiFi(raw)
		if err != nil || w.Action == "status" || w.matches(state) {
			return state, err
		}
		if time.Now().After(deadline) {
			state.Warning = "板端已接收设置, 尚未确认网络就绪. 请保留串口连接并刷新状态"
			return state, nil
		}
		time.Sleep(600 * time.Millisecond)
	}
}

func readWiFi(r io.Reader) (wifiRequest, error) {
	var w wifiRequest
	d := json.NewDecoder(r)
	d.DisallowUnknownFields()
	if d.Decode(&w) != nil || d.Decode(&struct{}{}) != io.EOF {
		return wifiRequest{}, errors.New("请检查 WiFi 请求格式")
	}
	return w, nil
}

func (b board) wifiCLI(args []string) error {
	var w wifiRequest
	switch {
	case len(args) == 1 && args[0] == "-":
		req, err := readWiFi(os.Stdin)
		if err != nil {
			return err
		}
		w = req
	case len(args) == 1 && (args[0] == "dhcp" || args[0] == "status"):
		w.Action = args[0]
	case len(args) == 4 && args[0] == "static":
		w = wifiRequest{Action: "static", IP: args[1], Gateway: args[2], Mask: args[3]}
	default:
		return errors.New("用法 ra2l1 wifi status | dhcp | static IP 网关 掩码 | - (从标准输入读 JSON)")
	}
	state, err := b.wifiCommand(w)
	if err != nil {
		return err
	}
	return json.NewEncoder(os.Stdout).Encode(state)
}

// 网页即便正在走 TCP, 配置仍发给本机串口上的板子. 变更时暂停选路,
// 旧连接不重发, 只有新地址的 INFO 通过后才把各页面切到新地址.
func (c *connections) boardWiFi(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "请使用 POST", http.StatusMethodNotAllowed)
		return
	}
	req, err := readWiFi(http.MaxBytesReader(w, r.Body, 1024))
	if err != nil {
		http.Error(w, err.Error(), http.StatusBadRequest)
		return
	}
	if req.Action != "status" {
		c.mu.Lock()
		defer c.mu.Unlock()
	}
	state, err := c.local.wifiCommand(req)
	if err != nil {
		http.Error(w, err.Error(), http.StatusBadRequest)
		return
	}
	if req.Action != "status" {
		if old := c.remote.tcp; old != nil {
			old.mu.Lock()
			old.disconnect()
			old.mu.Unlock()
		}
		c.remote = board{}
		c.wifi = nil
		if state.Warning == "" {
			if err := c.connectLocked(state.IP); err != nil {
				state.Warning = "板端已回读设置, 主机还连不到新地址. 请检查网段或改用串口"
			}
		}
	}
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(state)
}
