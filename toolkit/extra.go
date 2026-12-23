package main

import (
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"net/http"
	"os"
	"strconv"
	"strings"
)

// GPIO 和存档命令都走同一条串口或 TCP 连接. CLI 和 HTTP 共享参数校验.
type extraRequest struct {
	Resource string
	Pin      string
	Mode     string
	MS       uint16
	Sources  []string
	Block    uint32
	Confirm  bool
}

func extraAPI(run func(string, extraRequest) (any, error)) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		var o extraRequest
		d := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096))
		d.DisallowUnknownFields()
		if d.Decode(&o) != nil || d.Decode(&struct{}{}) != io.EOF {
			http.Error(w, "请求参数错误", 400)
			return
		}
		v, err := run(r.PathValue("op"), o)
		if err != nil {
			http.Error(w, err.Error(), 400)
			return
		}
		w.Header().Set("Content-Type", "application/json")
		json.NewEncoder(w).Encode(v)
	}
}

const extraHelp = `ra2l1 gpio list
ra2l1 gpio find "PWM GPT2"
ra2l1 gpio get P407
ra2l1 gpio set J10-13 input|release|pullup|low|high|od-low|od-release
ra2l1 gpio pulse J10-13 low 100        脉冲 1 到 65535 ms 后恢复原模式
ra2l1 log start -sources can,rs485,ttl,gpio
ra2l1 log status | stop
ra2l1 log read [-block 0] [-count 0]    按块导出 JSONL, 默认读到查询时的末尾
ra2l1 log clear -yes                    清空全部记录`

func extraCLI(b board, args []string) error {
	if len(args) < 2 || args[1] == "help" || args[1] == "-h" {
		fmt.Println(extraHelp)
		return nil
	}
	var o extraRequest
	var v any
	var err error
	action := args[1]
	rest := args[2:]
	enc := json.NewEncoder(os.Stdout)
	usage := errors.New(extraHelp)
	if args[0] == "gpio" {
		want, ok := map[string]int{"list": 0, "find": 1, "get": 1, "set": 2, "pulse": 3}[action]
		if !ok || len(rest) != want {
			return usage
		}
		if action == "find" {
			o.Resource = rest[0]
		} else if want > 0 {
			o.Pin = rest[0]
		}
		if want > 1 {
			o.Mode = rest[1]
		}
		if want > 2 {
			ms, e := strconv.ParseUint(rest[2], 10, 16)
			if e != nil || ms == 0 {
				return usage
			}
			o.MS = uint16(ms)
		}
		v, err = b.gpio(action, o)
	} else {
		f := flag.NewFlagSet("log "+action, flag.ContinueOnError)
		var sources string
		var first, count uint
		switch action {
		case "start":
			f.StringVar(&sources, "sources", "can,rs485,ttl,gpio", "逗号分隔的记录源")
		case "clear":
			f.BoolVar(&o.Confirm, "yes", false, "确认清空")
		case "read":
			f.UintVar(&first, "block", 0, "起始块")
			f.UintVar(&count, "count", 0, "块数, 0 读到最后")
		case "stop", "status":
		default:
			return usage
		}
		if f.Parse(rest) != nil || f.NArg() != 0 {
			return usage
		}
		if action == "start" {
			o.Sources = strings.Split(sources, ",")
		}
		if action == "read" {
			s, e := b.logStatus()
			if e != nil {
				return e
			}
			end := uint(s.Blocks)
			if first > end {
				return usage
			}
			if count > 0 && count < end-first {
				end = first + count
			}
			for i := first; i < end; i++ {
				rows, e := b.logBlock(uint32(i))
				if e != nil {
					return e
				}
				for _, r := range rows {
					if e = enc.Encode(r); e != nil {
						return e
					}
				}
			}
			return nil
		}
		v, err = b.logCommand(action, o)
	}
	if err != nil {
		return err
	}
	return enc.Encode(v)
}
