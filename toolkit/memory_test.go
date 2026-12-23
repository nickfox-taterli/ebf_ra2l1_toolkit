package main

import (
	"os"
	"testing"
)

func TestDecodeMemory(t *testing.T) {
	p := make([]byte, 41)
	for i := 0; i < 10; i++ {
		le.PutUint32(p[4*i:], uint32(1000+i))
	}
	want := memoryStats{1000, 1001, 1002, 1003, 1004, 1005, 1006, 1007, 1008, 1009, 0, 0}
	if got, err := decodeMemory(p[:40]); err != nil || got != want {
		t.Fatal(got, err)
	}
	for _, n := range []int{0, 39, 41} {
		if _, err := decodeMemory(p[:n]); err != badSize {
			t.Fatal(n, err)
		}
	}
}

// 这个测试会清掉两路任务和队列, 单独开关, 避免普通的状态测试改了板子配置.
func TestLiveMemory(t *testing.T) {
	link := os.Getenv("RA2L1_MEMORY_LIVE")
	if link == "" {
		t.Skip("设置 RA2L1_MEMORY_LIVE=uart 或 auto 才会反复启停两路总线")
	}
	b := board{path: defaultDevice}
	if link != "uart" {
		ip, err := locate(link)
		if err != nil {
			t.Fatal(err)
		}
		b = networkBoard(ip)
	}

	can := func(action string) {
		t.Helper()
		if _, err := b.command(action, options{Rate: 500, Mode: "listen"}); err != nil {
			t.Fatal("CAN", action, err)
		}
	}
	rs := func(action string) {
		t.Helper()
		if _, err := b.serial(action, serialRequest{Baud: 115200, Bits: 8, Stop: 1, Parity: "N"}, false); err != nil {
			t.Fatal("485", action, err)
		}
	}
	check := func(canBytes, rsBytes uint32) memoryStats {
		t.Helper()
		raw, err := b.command("memory", options{})
		if err != nil {
			t.Fatal(err)
		}
		m := raw.(memoryStats)
		if m.CANBytes != canBytes || m.RS485Bytes != rsBytes ||
			m.MinFreeBytes > m.FreeBytes || m.LargestFreeBytes > m.FreeBytes ||
			m.FreeBytes+canBytes+rsBytes > m.HeapBytes || m.AppStackMinFreeBytes == 0 {
			t.Fatalf("内存快照异常 %+v", m)
		}
		return m
	}

	can("stop")
	rs("stop")
	idle := check(0, 0)
	t.Logf("初始 %+v", idle)
	for i := 0; i < 10; i++ {
		can("start")
		check(6144, 0)
		rs("start")
		check(6144, 1472)

		// 485 隔开了两块空闲内存, CAN 重新启动时要能拿回刚释放的那一块.
		can("stop")
		check(0, 1472)
		can("start")
		can("start")
		rs("start")
		check(6144, 1472)
		rs("stop")
		can("stop")
		after := check(0, 0)
		if after.FreeBytes != idle.FreeBytes || after.LargestFreeBytes != idle.LargestFreeBytes ||
			after.FreeBlocks != idle.FreeBlocks || after.Allocations-idle.Allocations != after.Frees-idle.Frees {
			t.Fatalf("第 %d 轮停止后未恢复 %+v", i+1, after)
		}
	}
	t.Logf("结束 %+v", check(0, 0))
}
