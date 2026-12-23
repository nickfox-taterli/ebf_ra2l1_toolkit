package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"os/signal"
	"reflect"
	"strings"
	"sync"
	"time"
)

// 脚本只调用板端已有操作. 同一份 JSON 可以从文件, 标准输入或网页运行.
type step struct {
	Op        string
	Args      json.RawMessage
	DelayMS   uint32
	TimeoutMS uint32
	Expect    map[string]any
	run       func(context.Context) (any, error)
}

type sequence struct {
	Steps   []step
	Finally []step
}

type stepResult struct {
	Op        string
	Cleanup   bool
	ElapsedMS int64
	Value     any
	Error     string `json:",omitempty"`
}

type report struct {
	OK      bool
	Results []stepResult
}

func parseJSON(src io.Reader, dst any) error {
	d := json.NewDecoder(src)
	d.DisallowUnknownFields()
	if err := d.Decode(dst); err != nil {
		return err
	}
	if d.Decode(new(any)) != io.EOF {
		return errors.New("只能输入一份 JSON")
	}
	return nil
}

func (s *step) prepare(b board) error {
	if len(s.Args) == 0 {
		s.Args = json.RawMessage("{}")
	}
	if s.Args[0] != '{' {
		return errors.New("Args 应为对象")
	}
	group, op, _ := strings.Cut(s.Op, ".")
	if s.TimeoutMS > 0 {
		// 只重复读取. 发送, 脉冲等有副作用的操作永远只执行一次.
		switch s.Op {
		case "lab.logicStatus", "lab.resources", "lab.meterStatus", "lab.patternStatus", "lab.spiSlaveStatus", "lab.i2cSlaveStatus", "lab.runtime", "lab.temperature", "lab.adcStatus", "lab.adc", "lab.rule", "lab.pwmList", "lab.profile", "gpio.get", "can.status", "ttl.status", "rs485.status", "log.status", "can.read", "ttl.read", "rs485.read", "memory":
		default:
			return errors.New("该操作不支持等待")
		}
		if len(s.Expect) == 0 {
			return errors.New("等待需要 Expect 条件")
		}
	}
	src := bytes.NewReader(s.Args)
	switch group {
	case "lab":
		var a labArgs
		if err := parseJSON(src, &a); err != nil {
			return err
		}
		if op == "logicList" || op == "logicRead" {
			s.run = func(ctx context.Context) (any, error) { return b.lab(ctx, op, a) }
			break
		}
		if op == "capabilities" {
			s.run = b.capabilities
			break
		}
		if op == "clear" || op == "historyClear" {
			return errors.New("清除配置或历史请单独执行")
		}
		cmd, p, e := a.request(op)
		if e != nil {
			return e
		}
		// 在执行第一步之前就检查触发条件. 其它步骤有可能会开启输出.
		if cmd == 0x57 {
			if _, err := a.traceRequest(p); err != nil {
				return err
			}
		}
		s.run = func(ctx context.Context) (any, error) { return b.labQuery(ctx, cmd, p, a) }
	case "gpio", "log":
		var a extraRequest
		if err := parseJSON(src, &a); err != nil {
			return err
		}
		switch s.Op {
		case "gpio.list", "gpio.find", "gpio.get", "gpio.set", "gpio.pulse":
			s.run = func(context.Context) (any, error) { return b.gpio(op, a) }
		case "log.start", "log.stop", "log.status", "log.read":
			s.run = func(context.Context) (any, error) { return b.logCommand(op, a) }
		}
	case "ttl", "rs485":
		a := serialRequest{Baud: 115200, Bits: 8, Stop: 1, Parity: "N"}
		if err := parseJSON(src, &a); err != nil {
			return err
		}
		if _, e := a.route(group == "ttl"); e != nil {
			return e
		}
		if s.Op == "ttl.list" {
			s.run = func(context.Context) (any, error) { return b.ports() }
			break
		}
		switch op {
		case "start":
			if _, e := a.flags(group == "ttl"); e != nil {
				return e
			}
			if e := a.params(); e != nil {
				return e
			}
		case "send", "every":
			if _, e := a.payload(); e != nil {
				return e
			}
		case "stop", "status", "cancel", "read":
		default:
			return errors.New("未知串口操作")
		}
		s.run = func(context.Context) (any, error) { return b.serial(op, a, group == "ttl") }
	case "can", "memory", "info":
		a := options{Rate: 500, Mode: "normal"}
		if err := parseJSON(src, &a); err != nil {
			return err
		}
		if s.Op == "info" || s.Op == "memory" {
			op = s.Op
		} else if group != "can" {
			return errors.New("未知操作")
		} else {
			switch op {
			case "config", "status", "read":
			default:
				if _, _, e := a.request(op); e != nil {
					return e
				}
			}
		}
		s.run = func(context.Context) (any, error) { return b.command(op, a) }
	}
	if s.run == nil {
		return fmt.Errorf("不支持操作 %q", s.Op)
	}
	return nil
}

func prepareSequence(src io.Reader, b board) (sequence, error) {
	var seq sequence
	if e := parseJSON(src, &seq); e != nil {
		return seq, e
	}
	if len(seq.Steps) == 0 || len(seq.Steps)+len(seq.Finally) > 128 {
		return seq, errors.New("流程需要 1 到 128 步")
	}
	var ms uint64
	for _, steps := range [][]step{seq.Steps, seq.Finally} {
		for i := range steps {
			s := &steps[i]
			ms += uint64(s.DelayMS) + uint64(s.TimeoutMS)
			if ms > 180000 {
				return seq, errors.New("等待和延时合计最多 180 秒")
			}
			if err := s.prepare(b); err != nil {
				return seq, fmt.Errorf("第 %d 步 %s, %w", i+1, s.Op, err)
			}
		}
	}
	return seq, nil
}

// 把 JSON 数字统一为 float64. 收发记录按一行匹配, 不会把两条不同的帧拼起来满足条件.
func matches(v any, want map[string]any) bool {
	if len(want) == 0 {
		return true
	}
	data, err := json.Marshal(v)
	if err != nil || json.Unmarshal(data, &v) != nil {
		return false
	}
	rows, ok := v.([]any)
	if !ok {
		rows = []any{v}
	}
	for _, item := range rows {
		obj, ok := item.(map[string]any)
		if !ok {
			continue
		}
		match := true
		for k, w := range want {
			if x, found := obj[k]; !found || !reflect.DeepEqual(x, w) {
				match = false
				break
			}
		}
		if match {
			return true
		}
	}
	return false
}

func waitStep(ctx context.Context, ms uint32) error {
	if ms == 0 {
		return ctx.Err()
	}
	select {
	case <-ctx.Done():
		return ctx.Err()
	case <-time.After(time.Duration(ms) * time.Millisecond):
		return nil
	}
}

func (s step) execute(ctx context.Context) (any, error) {
	if err := waitStep(ctx, s.DelayMS); err != nil {
		return nil, err
	}
	deadline := time.Now().Add(time.Duration(s.TimeoutMS) * time.Millisecond)
	for {
		value, err := s.run(ctx)
		if err != nil {
			return nil, err
		}
		target := value
		if s.Op == "ttl.read" || s.Op == "rs485.read" {
			target = value.(serialResult).Rows
		}
		if matches(target, s.Expect) {
			return value, nil
		}
		if s.TimeoutMS == 0 || time.Until(deadline) <= 10*time.Millisecond {
			return value, errors.New("返回值未满足 Expect 条件")
		}
		if err := waitStep(ctx, 10); err != nil {
			return value, err
		}
		if !time.Now().Before(deadline) {
			return value, errors.New("等待超时")
		}
	}
}

func (seq sequence) execute(ctx context.Context) report {
	result := report{OK: true}
	run := func(ctx context.Context, s step, cleanup bool) {
		start := time.Now()
		v, e := s.execute(ctx)
		row := stepResult{Op: s.Op, Cleanup: cleanup, ElapsedMS: time.Since(start).Milliseconds(), Value: v}
		if e != nil {
			row.Error = e.Error()
			result.OK = false
		}
		result.Results = append(result.Results, row)
	}
	for _, s := range seq.Steps {
		run(ctx, s, false)
		if !result.OK {
			break
		}
	}
	// 浏览器断开或 Ctrl+C 也执行收尾, 其中某一步失败不跳过其它收尾操作.
	for _, s := range seq.Finally {
		run(context.Background(), s, true)
	}
	return result
}

var sequenceLock sync.Mutex

func (b board) runSequence(w http.ResponseWriter, r *http.Request) {
	seq, err := prepareSequence(http.MaxBytesReader(w, r.Body, 65536), b)
	if err != nil {
		http.Error(w, err.Error(), 400)
		return
	}
	if !sequenceLock.TryLock() {
		http.Error(w, "已有流程正在执行", 409)
		return
	}
	defer sequenceLock.Unlock()
	w.Header().Set("Content-Type", "application/json")
	json.NewEncoder(w).Encode(seq.execute(r.Context()))
}

func sequenceCLI(b board, args []string) error {
	if len(args) > 1 {
		return errors.New("用法 ra2l1 run [文件名或 -]")
	}
	f := os.Stdin
	if len(args) == 1 && args[0] != "-" {
		file, err := os.Open(args[0])
		if err != nil {
			return err
		}
		defer file.Close()
		f = file
	}
	seq, err := prepareSequence(f, b)
	if err != nil {
		return err
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt)
	defer stop()
	r := seq.execute(ctx)
	if err = json.NewEncoder(os.Stdout).Encode(r); err != nil {
		return err
	}
	if !r.OK {
		return errors.New("流程失败, 请查看步骤结果")
	}
	return nil
}
