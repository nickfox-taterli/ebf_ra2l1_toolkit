package main

import (
	"crypto/rand"
	"encoding/binary"
	"errors"
	"fmt"
	"hash/crc32"
	"io"
	"os"
	"syscall"
	"time"
	"unsafe"
)

// 和 Python 升级、实板测试共用串口选择. 不自动试开其它 USB 设备.
var defaultDevice = func() string {
	if path := os.Getenv("RA2L1_PORT"); path != "" {
		return path
	}
	return "/dev/serial/by-id/usb-1a86_USB_Serial-if00-port0"
}()

var le = binary.LittleEndian

// 一次操作持有串口锁, 包括重试. 两次轮询之间可以用另一个终端操作.
func openPort(path string) (*os.File, error) {
	f, err := os.OpenFile(path, os.O_RDWR|syscall.O_NOCTTY|syscall.O_NONBLOCK, 0)
	if err != nil {
		return nil, err
	}
	fd := f.Fd()
	for i := 0; i < 200; i++ {
		err = syscall.Flock(int(fd), syscall.LOCK_EX|syscall.LOCK_NB)
		if err != syscall.EWOULDBLOCK {
			break
		}
		time.Sleep(5 * time.Millisecond)
	}
	if err == nil {
		err = syscall.SetNonblock(int(fd), true)
	}
	if err == nil {
		t := syscall.Termios{
			Cflag:  syscall.CS8 | syscall.CREAD | syscall.CLOCAL | syscall.B2000000,
			Ispeed: 2000000,
			Ospeed: 2000000,
		}
		t.Cc[syscall.VMIN] = 1
		if _, _, e := syscall.Syscall(syscall.SYS_IOCTL, fd, syscall.TCSETS, uintptr(unsafe.Pointer(&t))); e != 0 {
			err = e
		}
	}
	if err != nil {
		f.Close()
		return nil, err
	}
	return f, nil
}

func packet(cmd byte, seq uint16, p []byte) []byte {
	b := le.AppendUint16([]byte{0x5a, 0xa5, 1, 1, cmd}, seq)
	b = le.AppendUint16(b, uint16(len(p)))
	b = append(b, p...)
	return le.AppendUint32(b, crc32.ChecksumIEEE(b))
}

// 按帧头给出的长度读满应答, 串口分段和 TCP 拆包都交给 ReadFull 处理.
func response(r io.Reader, req []byte) ([]byte, error) {
	limit := 263
	if req[4] == 0x6c {
		limit = 1401
	}
	b := make([]byte, 9+limit+4)
	if _, err := io.ReadFull(r, b[:9]); err != nil {
		return nil, err
	}
	n := int(le.Uint16(b[7:9]))
	sameCommand := b[4] == req[4]|0x80
	sameSeq := le.Uint16(b[5:]) == le.Uint16(req[5:])
	if le.Uint32(b) != 0x0101a55a || !sameCommand || !sameSeq || n < 1 || n > limit {
		return nil, errors.New("设备应答头不匹配")
	}
	end := 9 + n
	if _, err := io.ReadFull(r, b[9:end+4]); err != nil {
		return nil, err
	}
	if le.Uint32(b[end:]) != crc32.ChecksumIEEE(b[:end]) {
		return nil, errors.New("设备应答 CRC 错误")
	}
	if b[9] == 1 {
		return nil, errors.New("板端请求 CRC 错误")
	}
	return b[9:end], nil
}

type board struct {
	path string
	tcp  *tcpLink
}

func payload(data []byte) ([]byte, error) {
	if data[0] == 0 {
		return data[1:], nil
	}

	desc := map[byte]string{
		6: "等待触发超时",
		2: "参数错误或 APP 不支持此命令",
		3: "操作顺序错误, 请检查启动状态和工作模式",
		4: "硬件访问失败",
		5: "设备忙, 请检查通道、引脚和可用内存. 多路 TTL 请指定接线, 485 和 PMOD1 的 TTL 共用 SCI9",
	}
	return nil, fmt.Errorf("设备错误 %d, %s", data[0], desc[data[0]])
}

func (b board) query(cmd byte, p []byte) ([]byte, error) {
	if b.tcp != nil {
		return b.tcp.query(cmd, p)
	}

	f, err := openPort(b.path)
	if err != nil {
		return nil, fmt.Errorf("打开串口失败, %w", err)
	}
	defer f.Close()
	return transact(f, cmd, p)
}

func transact(f *os.File, cmd byte, p []byte) ([]byte, error) {
	token := make([]byte, 8)
	if _, err := rand.Read(token); err != nil {
		return nil, err
	}
	// 同一次调用重发完全相同的帧, 固件认出这个编号就回放上一包.
	attempts, timeout := 5, 500*time.Millisecond
	if cmd == wifiJoin || cmd == wifiIPv4 {
		// 原始串口命令不支持事务回放. 连接热点或复位模组可能需要几秒.
		attempts, timeout = 1, 12*time.Second
		if len(p) > 0 {
			timeout = 65 * time.Second
		}
	} else if cmd != 1 && cmd != 0x6c {
		p = append(append(token, cmd), p...)
		cmd = 0x2a
	}
	req := packet(cmd, le.Uint16(token), p)
	var err error
	for attempt := 0; attempt < attempts; attempt++ {
		if attempt > 0 {
			time.Sleep(15 * time.Millisecond)
		}
		// Linux TCFLSH / TCIFLUSH, 清掉上一次坏包留下的字节.
		if _, _, e := syscall.Syscall(syscall.SYS_IOCTL, f.Fd(), 0x540b, 0); e != 0 {
			return nil, e
		}
		if err = f.SetDeadline(time.Now().Add(timeout)); err != nil {
			return nil, err
		}
		if n, e := f.Write(req); e != nil {
			return nil, e
		} else if n != len(req) {
			return nil, io.ErrShortWrite
		}
		var data []byte
		data, err = response(f, req)
		if err != nil {
			continue
		}
		if cmd == wifiIPv4 || cmd == wifiJoin {
			if data[0] == 5 {
				return nil, errors.New("请先停止 Flash 记录再修改 WiFi")
			}
			if data[0] == 4 && cmd == wifiJoin {
				return nil, errors.New("热点连接失败, 请检查 SSID、密码和信号")
			}
		}
		return payload(data)
	}
	return nil, fmt.Errorf("未收到有效应答, 请检查串口和板端状态, %w", err)
}
