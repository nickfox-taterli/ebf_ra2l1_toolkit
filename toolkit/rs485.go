package main

import (
	"context"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"net/http"
	"os"
	"os/signal"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
)

// 接线编号和 APP 的 routes 一致. 只给 RX 时优先匹配排针上的 TX.
type ttlRoute struct {
	SCI                       int
	TX, RX, TXPin, RXPin, GND string
}

var ttlRoutes = []ttlRoute{
	{0, "J11-2", "J11-3", "P101", "P100", "J11-5"},
	{9, "J9-2", "J9-3", "P203", "P202", "J9-5"},
	{3, "U11-4", "U11-3", "P409", "P408", "U11-2"},
	{0, "J11-2", "J11-7", "P101", "P104", "J11-5"},
	{0, "J11-2", "J9-1", "P101", "P206", "J9-5"},
	{0, "R52", "J11-3", "P205", "P100", "J11-5"},
	{0, "R52", "J11-7", "P205", "P104", "J11-5"},
	{0, "R52", "J9-1", "P205", "P206", "J9-5"},
}

func (o serialRequest) route(ttl bool) (byte, error) {
	if o.RXPin == "" && o.TXPin == "" {
		return 0, nil
	}
	if !ttl {
		return 0, errors.New("只有 TTL 能选择收发脚")
	}
	for index, r := range ttlRoutes {
		tx := o.TXPin == "" || strings.EqualFold(r.TXPin, o.TXPin) || strings.EqualFold(r.TX, o.TXPin)
		rx := o.RXPin == "" || strings.EqualFold(r.RXPin, o.RXPin) || strings.EqualFold(r.RX, o.RXPin)
		if tx && rx {
			return byte(index), nil
		}
	}
	return 0, errors.New("未知 TTL 接线组合, 请用 ttl help 查看接线")
}

// Lines 为空时沿用普通双向串口. 单向不占用另一根脚.
func (o serialRequest) flags(ttl bool) (byte, error) {
	if o.Lines == "" || o.Lines == "both" {
		if o.Echo {
			return 1, nil
		}
		return 0, nil
	}
	if ttl && !o.Echo && o.Slave == 0 {
		switch o.Lines {
		case "rx":
			return 2, nil
		case "tx":
			return 4, nil
		}
	}
	return 0, errors.New("单向 TTL 只能使用普通收发模式, Lines 可选 both, rx, tx")
}

type serialRequest struct {
	TXPin   string
	Lines   string
	RXPin   string
	Device  string
	Baud    int
	Bits    int
	Stop    int
	Slave   int
	Gap     int
	Parity  string
	Echo    bool
	WithCAN bool
	CRC     bool
	Data    string
	Text    string
	Period  uint32
	Count   uint32
}

type serialRow struct {
	Time      string
	Direction string
	Hex       string
	Length    int
	CRC       string
}

type serialResult struct {
	Lines     string `json:",omitempty"`
	RXPin     string `json:",omitempty"`
	TXPin     string `json:",omitempty"`
	Baud      int
	Bits      int
	Stop      int
	Gap       int
	Slave     int
	Parity    string
	Running   bool
	Echo      bool
	Repeating bool
	Busy      bool
	Actual    uint32
	RX        uint32
	TX        uint32
	Lost      uint32
	Errors    uint32
	Overrun   uint32
	Skipped   uint32
	BadCRC    uint32
	Period    uint32
	Remaining uint32
	Rows      []serialRow
}

var parityList = []string{"N", "O", "E"}
var baudList = []int{
	1200,
	2400,
	4800,
	9600,
	19200,
	38400,
	57600,
	76800,
	115200,
	230400,
	460800,
	500000,
	921600,
	1000000,
}

// Modbus 的 CRC 低字节在前. 校验时把末尾两字节一起算进去, 结果为 0 就通过.
func serialCRC(p []byte) uint16 {
	crc := uint16(0xffff)
	for _, v := range p {
		crc ^= uint16(v)
		for i := 0; i < 8; i++ {
			if crc&1 != 0 {
				crc = crc>>1 ^ 0xa001
			} else {
				crc >>= 1
			}
		}
	}
	return crc
}

func serialRecord(stamp, dir string, data []byte) serialRow {
	result := "—"
	if len(data) >= 4 {
		result = "不符"
		if serialCRC(data) == 0 {
			result = "通过"
		}
	}
	return serialRow{stamp, dir, fmt.Sprintf("% X", data), len(data), result}
}

func (o serialRequest) params() error {
	knownRate := slices.Contains(baudList, o.Baud)
	knownParity := slices.Contains(parityList, o.Parity)
	validBits := o.Bits == 7 || o.Bits == 8
	validStop := o.Stop == 1 || o.Stop == 2
	if !knownRate || !knownParity || !validBits || !validStop {
		return errors.New("请检查波特率、数据位、校验和停止位")
	}
	invalidSlave := o.Slave < 0 || o.Slave > 247 || o.Slave > 0 && (o.Echo || o.Bits != 8)
	if o.Gap < 0 || o.Gap > 1000 || invalidSlave {
		return errors.New("空闲时间 0 到 1000 ms, RTU 从站地址 1 到 247, 需 8 位且关闭回显")
	}
	return nil
}

// 线上长度包括附加的 CRC. 先转成字节再检查长度, 避免按字符数截断 UTF-8.
func (o serialRequest) payload() ([]byte, error) {
	if o.Data != "" && o.Text != "" {
		return nil, errors.New("HEX 和文本只选一种")
	}
	data := []byte(o.Text)
	if o.Data != "" {
		p, err := hex.DecodeString(strings.Join(strings.Fields(o.Data), ""))
		if err != nil {
			return nil, errors.New("请填写完整的十六进制字节")
		}
		data = p
	}
	if len(data) == 0 {
		return nil, errors.New("发送内容为空")
	}
	if o.CRC {
		data = binary.LittleEndian.AppendUint16(data, serialCRC(data))
	}
	if len(data) > 256 {
		return nil, errors.New("每次最多发送 256 字节, 包括 CRC")
	}
	return data, nil
}

func serialAPI(b board, ttl bool) http.HandlerFunc {
	var mu sync.Mutex
	return func(w http.ResponseWriter, r *http.Request) {
		var o serialRequest
		d := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096))
		d.DisallowUnknownFields()
		if d.Decode(&o) != nil || d.Decode(&struct{}{}) != io.EOF {
			http.Error(w, "请求参数错误", 400)
			return
		}
		a := r.PathValue("op")
		w.Header().Set("Content-Type", "application/json")
		if a == "about" {
			json.NewEncoder(w).Encode(map[string]any{
				"routes":  ttlRoutes,
				"board":   true,
				"devices": []string{b.path},
				"rates":   baudList,
			})
			return
		}

		// 启动和紧接着的状态查询放在一起, 避免页面并发改写参数.
		mu.Lock()
		defer mu.Unlock()
		if ttl && a == "list" {
			ports, err := b.ports()
			if err != nil {
				http.Error(w, err.Error(), 400)
				return
			}
			json.NewEncoder(w).Encode(ports)
			return
		}
		v, e := b.serial(a, o, ttl)
		if e != nil {
			http.Error(w, e.Error(), 400)
			return
		}
		json.NewEncoder(w).Encode(v)
	}
}

func serialCLI(b board, name string, args []string) error {
	ttl := name == "ttl"
	if len(args) == 0 || args[0] == "help" || args[0] == "-h" || args[0] == "--help" {
		fmt.Println(name + " start -baud 115200 -bits 8 -parity N -stop 1")
		if ttl {
			fmt.Println("ttl list   多路开启时, send/read/status/every/cancel/stop 也带 -rx 和 -tx 指定接线")
			fmt.Println("ttl start -lines both|rx|tx    双向、只收或只发. R52 仅限未焊电阻时的 MCU 侧焊盘")
			for _, r := range ttlRoutes {
				fmt.Printf("ttl start -tx %s -rx %s    SCI%d TX %s %s, RX %s %s, GND %s\n", r.TXPin, r.RXPin, r.SCI, r.TX, r.TXPin, r.RX, r.RXPin, r.GND)
			}
		}
		fmt.Println(name + " start -slave 1     模拟 Modbus RTU 从站, 地址 1 到 247, 寄存器 0 到 15")
		fmt.Println(name + " start -echo        自动回显")
		fmt.Println(name + " every -period 500 -count 5 -data 11223344")
		fmt.Println(name + " cancel")
		fmt.Println(name + " status")
		fmt.Println(name + " send -data 010300000002 -crc -wait 300ms")
		fmt.Println(name + " send -text hello")
		fmt.Println(name + " read -duration 2s -json")
		fmt.Println(name + " stop")
		return nil
	}
	a := args[0]
	if ttl && a == "list" && len(args) == 1 {
		v, err := b.ports()
		if err != nil {
			return err
		}
		return json.NewEncoder(os.Stdout).Encode(v)
	}
	var o serialRequest
	var wait time.Duration
	var once, asJSON bool
	f := flag.NewFlagSet(name+" "+a, flag.ContinueOnError)
	if ttl {
		f.StringVar(&o.RXPin, "rx", "", "接收脚或排针编号")
		f.StringVar(&o.TXPin, "tx", "", "发送脚或排针编号")
	}
	switch a {
	case "start":
		if ttl {
			f.StringVar(&o.Lines, "lines", "both", "both 双向, rx 只收, tx 只发")
		}
		f.IntVar(&o.Baud, "baud", 115200, "波特率")
		f.IntVar(&o.Bits, "bits", 8, "7 或 8 个数据位")
		f.IntVar(&o.Stop, "stop", 1, "1 或 2 个停止位")
		f.StringVar(&o.Parity, "parity", "N", "N 无校验, O 奇, E 偶")
		f.BoolVar(&o.Echo, "echo", false, "自动回显")
		f.IntVar(&o.Gap, "gap", 0, "空闲分包时间 ms, 0 自动")
		f.IntVar(&o.Slave, "slave", 0, "Modbus RTU 从站地址, 0 关闭")
	case "send", "every":
		f.StringVar(&o.Data, "data", "", "HEX 数据")
		f.StringVar(&o.Text, "text", "", "UTF-8 文本")
		f.BoolVar(&o.CRC, "crc", false, "追加 Modbus CRC16")
		if a == "every" {
			o.Period = 500
			for _, spec := range []struct {
				name string
				dst  *uint32
			}{{"period", &o.Period}, {"count", &o.Count}} {
				f.Func(spec.name, "周期 ms 或次数, 次数 0 持续", func(s string) error {
					v, e := strconv.ParseUint(s, 10, 32)
					*spec.dst = uint32(v)
					return e
				})
			}
		} else {
			f.DurationVar(&wait, "wait", 0, "发送后读取总线记录, 如 300ms")
		}
	case "read":
		f.DurationVar(&wait, "duration", 0, "读取时长, 默认持续读取")
		f.BoolVar(&once, "once", false, "只取一批")
		f.BoolVar(&asJSON, "json", false, "每条记录输出一行 JSON")
	case "status", "stop", "cancel":
	default:
		return errors.New("请用 " + name + " help 查看命令")
	}
	if e := f.Parse(args[1:]); e != nil {
		if errors.Is(e, flag.ErrHelp) {
			return nil
		}
		return e
	}
	if len(f.Args()) > 0 || wait < 0 {
		return errors.New("多余参数或时长无效")
	}
	o.Parity = strings.ToUpper(o.Parity)
	enc := json.NewEncoder(os.Stdout)
	if a != "read" {
		v, e := b.serial(a, o, ttl)
		if e != nil {
			return e
		}
		if a != "send" || wait == 0 {
			return enc.Encode(v)
		}
		for _, r := range v.Rows {
			if e = enc.Encode(r); e != nil {
				return e
			}
		}
		asJSON = true
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt)
	defer stop()
	until := time.Now().Add(wait)
	for ctx.Err() == nil && (wait == 0 || time.Now().Before(until)) {
		v, e := b.serial("read", o, ttl)
		if e != nil {
			return e
		}
		for _, r := range v.Rows {
			if asJSON {
				if e = enc.Encode(r); e != nil {
					return e
				}
			} else {
				fmt.Printf("%s  %s  %3d  %s\n", r.Time, r.Direction, r.Length, r.Hex)
			}
		}
		if once {
			break
		}
		if len(v.Rows) == 0 {
			time.Sleep(10 * time.Millisecond)
		}
	}
	return nil
}
