package main

import (
	"fmt"
	"io"
	"net"
	"sync"
	"time"
)

// ESP 只有一个连接名额. 同一进程的 CAN 和 485 页面共用连接,
// 从发包到验完应答一直持锁, 不让另一条请求插队.
type tcpLink struct {
	mu   sync.Mutex
	addr string
	conn net.Conn
	seq  uint16
	idle *time.Timer
}

func networkBoard(host string) board {
	addr := net.JoinHostPort(host, "8266")
	return board{
		path: "tcp://" + addr,
		tcp:  &tcpLink{addr: addr},
	}
}

// 上一个客户端刚退出时, ESP 可能还没释放连接. 只在发包前重试建连.
func (t *tcpLink) connect() error {
	// 模组刚从上个会话退出时偶尔几秒才响应 SYN. 让单次拨号
	// 提前超时, 总期限内还能重新建连, 不重发任何业务帧.
	deadline := time.Now().Add(6 * time.Second)
	dialer := net.Dialer{Deadline: deadline, Timeout: 850 * time.Millisecond}

	for {
		conn, err := dialer.Dial("tcp4", t.addr)
		if err == nil {
			t.conn = conn
			return nil
		}
		if time.Now().After(deadline) {
			return fmt.Errorf("连接 %s 失败, 请检查板端监听和其他客户端, %w", t.addr, err)
		}
		time.Sleep(50 * time.Millisecond)
	}
}

func (t *tcpLink) disconnect() {
	if t.conn != nil {
		t.conn.Close()
		t.conn = nil
	}
}

// 连续轮询时复用连接, 停下后尽快让出给 CLI. 旧回调即使已排队,
// 也不能关掉下一个请求刚续期的连接.
func (t *tcpLink) releaseLater() {
	var timer *time.Timer
	timer = time.AfterFunc(500*time.Millisecond, func() {
		t.mu.Lock()
		defer t.mu.Unlock()
		if t.idle == timer {
			t.disconnect()
			t.idle = nil
		}
	})
	t.idle = timer
}

func (t *tcpLink) query(cmd byte, p []byte) ([]byte, error) {
	t.mu.Lock()
	defer t.mu.Unlock()

	if t.idle != nil {
		t.idle.Stop()
		t.idle = nil
	}
	if t.conn == nil {
		if err := t.connect(); err != nil {
			return nil, err
		}
	}

	// 即使没拿到应答, 对端也可能已经发出 CAN 帧或取走了记录.
	// 断线后由下一条命令重新建连, 当前命令不自动重发.
	t.seq++
	req := packet(cmd, t.seq, p)
	if err := t.conn.SetDeadline(time.Now().Add(3 * time.Second)); err != nil {
		t.disconnect()
		return nil, err
	}
	n, err := t.conn.Write(req)
	if err == nil && n != len(req) {
		err = io.ErrShortWrite
	}
	if err != nil {
		t.disconnect()
		return nil, fmt.Errorf("TCP 写入失败, 命令结果未知, %w", err)
	}

	data, err := response(t.conn, req)
	if err != nil {
		t.disconnect()
		return nil, fmt.Errorf("TCP 应答失败, 命令结果未知, %w", err)
	}
	t.releaseLater()
	return payload(data)
}
