package main

import (
	"context"
	"embed"
	"encoding/csv"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"io/fs"
	"log"
	"net"
	"net/http"
	"os"
	"os/signal"
	"strconv"
	"time"
)

//go:embed web/*
var site embed.FS

const help = `RA2L1 Toolkit   Linux / 串口或 WiFi
  ra2l1 -host 0.0.0.0 -port 28788       启动 Web
  ra2l1 -tcp auto info                  自动发现 WiFi 设备
  ra2l1 -tcp 192.0.2.10 info         手动指定 IP
  ra2l1 info
  ra2l1 wifi status | dhcp | static IP 网关 掩码   通过串口设置板端 WiFi
  ra2l1 wifi -                         从标准输入读配网 JSON, 支持 join
  ra2l1 memory                         查询 APP 堆, 栈水位和外设缓冲用量
  ra2l1 lab board                       查询灯、按键、DAC、蜂鸣器, 参数见 docs/LAB.md
  ra2l1 lab adc '{"Pins":["P000","P003"]}'
  ra2l1 run test.json                   运行自动化流程, 用 - 读取标准输入
  ra2l1 gpio list | get J10-13 | set P407 high | pulse J10-13 low 100
  ra2l1 ttl list | help                 最多三路 TTL, SCI9 在 PMOD1 和 485 之间二选一
  ra2l1 log start | status | stop | read | clear -yes
  ra2l1 rs485 help                     RS-485 串口和 Modbus RTU
  ra2l1 can start -rate 500 -mode normal -depth 128  实时队列可选 64/128/256 帧
  ra2l1 can start -mode listen -accept 0x321 -mask 0x7ff
  ra2l1 can status | config | stop
  ra2l1 can send 321#11223344
  ra2l1 can send 00000321#R8
  ra2l1 can every -slot 1 -period 100 -step 1 -count 10 18FF0001#00FF
  ra2l1 can reply -slot 2 -trigger 321 322#CAFE1234
  ra2l1 can cancel -slot 1
  ra2l1 can read -duration 5s -json     不限时用 Ctrl+C 结束, -once 取一批
全局选项 -device 控制串口路径 或 -tcp 板子IP 放在子命令前. 周期和应答任务在板上运行, 次数 0 表示持续.
`

func output(w io.Writer, asJSON bool) func([]record) error {
	enc := json.NewEncoder(w)
	c := csv.NewWriter(w)
	first := true
	return func(rows []record) error {
		if !asJSON && first {
			first = false
			if e := c.Write([]string{"session", "time_us", "direction", "id", "format", "type", "dlc", "hex"}); e != nil {
				return e
			}
		}
		for _, r := range rows {
			if asJSON {
				if err := enc.Encode(r); err != nil {
					return err
				}
				continue
			}

			line := []string{
				fmt.Sprint(r.Session),
				strconv.FormatFloat(r.Micros, 'f', -1, 64),
				r.Direction,
				r.ID,
				r.Format,
				r.Type,
				fmt.Sprint(r.DLC),
				r.Data,
			}
			if err := c.Write(line); err != nil {
				return err
			}
		}
		c.Flush()
		return c.Error()
	}
}

func cli(b board, args []string) error {
	if len(args) == 0 || args[0] == "help" || args[0] == "-h" {
		fmt.Print(help)
		return nil
	}
	a := args[0]
	f := flag.NewFlagSet(a, flag.ContinueOnError)
	var o options
	var rate, timeout, accept, mask, step, count, period uint64
	var duration time.Duration
	var once, asJSON bool
	switch a {
	case "start":
		f.IntVar(&o.Depth, "depth", 256, "实时队列帧数 64, 128 或 256, 改动前停止 CAN")
		f.Uint64Var(&rate, "rate", 500, "速率 kbit/s")
		f.StringVar(&o.Mode, "mode", "normal", "normal, listen")
		f.Uint64Var(&timeout, "timeout", 0, "超时 ms, 0 单次尝试")
		f.Uint64Var(&accept, "accept", 0, "筛选值, 如 0x321")
		f.Uint64Var(&mask, "mask", 0, "掩码, 如 0x7ff")
	case "every", "reply", "cancel":
		f.IntVar(&o.Slot, "slot", 0, "槽号 1 到 6")
		if a != "cancel" {
			f.Uint64Var(&count, "count", 0, "发送次数, 0 无限")
		}
		if a == "every" {
			f.Uint64Var(&period, "period", 100, "周期 ms")
			f.Uint64Var(&step, "step", 0, "ID 增量")
		}
		if a == "reply" {
			f.StringVar(&o.Trigger, "trigger", "", "触发 ID, 远程帧加 #R")
		}
	case "read":
		f.BoolVar(&asJSON, "json", false, "逐行 JSON")
		f.DurationVar(&duration, "duration", 0, "读取时长, 如 2s")
		f.BoolVar(&once, "once", false, "只读一批")
	case "stop", "status", "config", "send", "info", "memory":
	default:
		return errors.New("未知命令, 用 ra2l1 help 查看用法")
	}
	if err := f.Parse(args[1:]); err != nil {
		return err
	}
	if max(rate, accept, mask, step, count, period) > 0xffffffff || timeout > 65535 || duration < 0 {
		return errors.New("数值超出范围")
	}
	o.Rate = uint32(rate)
	o.Timeout = uint16(timeout)
	o.Accept = uint32(accept)
	o.Mask = uint32(mask)
	o.Count = uint32(count)
	o.Step = uint32(step)
	o.Period = uint32(period)

	if a == "every" || a == "reply" || a == "send" {
		if f.NArg() != 1 {
			return badFrame
		}
		o.Frame = f.Arg(0)
	} else if f.NArg() != 0 {
		return errors.New("多余参数")
	}
	if a == "read" {
		emit := output(os.Stdout, asJSON)
		if err := emit(nil); err != nil {
			return err
		}
		ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt)
		defer stop()
		end := time.Now().Add(duration)
		for ctx.Err() == nil && (duration == 0 || time.Now().Before(end)) {
			v, err := b.command(a, o)
			if err != nil {
				return err
			}
			rows := v.([]record)
			if err = emit(rows); err != nil {
				return err
			}
			if once {
				break
			}
			if len(rows) == 0 {
				time.Sleep(8 * time.Millisecond)
			}
		}
		return nil
	}
	v, e := b.command(a, o)
	if e != nil {
		return e
	}
	return json.NewEncoder(os.Stdout).Encode(v)
}

func deviceHandler(b board) http.Handler {
	root, _ := fs.Sub(site, "web")
	mux := http.NewServeMux()
	mux.HandleFunc("POST /api/rs485/{op}", serialAPI(b, false))
	mux.HandleFunc("POST /api/ttl/{op}", serialAPI(b, true))
	mux.HandleFunc("POST /api/gpio/{op}", extraAPI(b.gpio))
	mux.HandleFunc("POST /api/log/{op}", extraAPI(b.logCommand))
	mux.HandleFunc("POST /api/run", b.runSequence)
	mux.HandleFunc("POST /api/lab/{op}", b.labAPI)
	mux.Handle("GET /", http.FileServerFS(root))
	mux.HandleFunc("POST /api/{action}", func(w http.ResponseWriter, r *http.Request) {
		var o options
		d := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096))
		d.DisallowUnknownFields()
		if d.Decode(&o) != nil || d.Decode(&struct{}{}) != io.EOF {
			http.Error(w, "请求参数错误", 400)
			return
		}
		a := r.PathValue("action")
		v, err := b.command(a, o)
		if err != nil {
			http.Error(w, err.Error(), 400)
			return
		}
		w.Header().Set("Content-Type", "application/json")
		json.NewEncoder(w).Encode(v)
	})
	return mux
}

func sameOrigin(mux http.Handler, lan bool) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		host, _, e := net.SplitHostPort(r.Host)
		if e != nil {
			host = r.Host
		}
		origin := r.Header.Get("Origin")
		invalidHost := !lan && host != "localhost" && host != "127.0.0.1"
		foreignOrigin := origin != "" && origin != "http://"+r.Host
		if invalidHost || foreignOrigin || r.Header.Get("Sec-Fetch-Site") == "cross-site" {
			http.Error(w, "请从工具页面同源访问", 403)
			return
		}
		w.Header().Set("Content-Security-Policy", "default-src 'self'; frame-ancestors 'self'; object-src 'none'; base-uri 'none'")
		w.Header().Set("Cache-Control", "no-store")
		w.Header().Set("X-Content-Type-Options", "nosniff")
		mux.ServeHTTP(w, r)
	})
}

func run() error {
	dev := flag.String("device", defaultDevice, "串口设备路径, 默认读取 RA2L1_PORT")
	host := flag.String("host", "127.0.0.1", "监听地址")
	port := flag.Int("port", 28788, "Web 端口")
	tcp := flag.String("tcp", "", "WiFi 连接, 填写板子 IP 或 auto 自动发现")
	flag.Usage = func() {
		fmt.Print(help)
		flag.PrintDefaults()
	}
	flag.Parse()
	uart := board{path: *dev}
	b := uart
	if *tcp != "" {
		ip, err := locate(*tcp)
		if err != nil {
			if flag.NArg() != 0 || *tcp != "auto" {
				return err
			}
			// 主板还没上电也要能打开页面, 稍后可以手动发现.
			log.Print(err)
		} else {
			b = networkBoard(ip)
		}
	}

	if flag.NArg() != 0 {
		args := flag.Args()
		switch args[0] {
		case "wifi":
			return b.wifiCLI(args[1:])
		case "lab":
			return b.labCLI(args[1:])
		case "rs485", "ttl":
			return serialCLI(b, args[0], args[1:])
		case "run":
			return sequenceCLI(b, args[1:])
		case "gpio", "log":
			return extraCLI(b, args)
		}
		if args[0] == "can" {
			args = args[1:]
		} else if args[0] != "info" && args[0] != "memory" && args[0] != "help" {
			return errors.New("用 ra2l1 help 查看用法")
		}
		return cli(b, args)
	}
	l, e := net.Listen("tcp4", net.JoinHostPort(*host, strconv.Itoa(*port)))
	if e != nil {
		return e
	}
	log.Printf("RA2L1 Toolkit  http://%s/", l.Addr())
	lan := *host != "127.0.0.1" && *host != "localhost"
	links := newConnections(uart, b)
	go links.keepListening()

	s := &http.Server{
		Handler:           sameOrigin(links, lan),
		ReadHeaderTimeout: 5 * time.Second,
		ReadTimeout:       10 * time.Second,
		WriteTimeout:      5 * time.Minute,
		IdleTimeout:       time.Minute,
	}
	return s.Serve(l)
}

func main() {
	if e := run(); e != nil && !errors.Is(e, flag.ErrHelp) {
		fmt.Fprintln(os.Stderr, e)
		os.Exit(1)
	}
}
