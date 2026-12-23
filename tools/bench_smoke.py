"""J10 和 PMOD2 回环, 485, CAN 与离线存档. 会清空日志并重启 APP."""

import argparse
import itertools
import struct
import time
import zlib

from can_helper import CAN, CLOSE, OPEN, SETTINGS, records
from upgrade import Device, DeviceError, PORT, RUN


def reject(status, fn, *args):
    try:
        fn(*args)
    except DeviceError as error:
        assert f"status={status}" in str(error), error
        return
    raise AssertionError(f"应当拒绝 {args}")


def serial(baud, route=0, flags=0):
    return struct.pack("<IBBBBHBB", baud, 0, 1, 8, 0, 0, flags, route)


def stop_serial(q):
    # 不猜当前在用哪一路, 按实际占用停止.
    snapshot = q(0x48)
    assert len(snapshot) == 195
    for offset in range(0, 195, 65):
        if snapshot[offset] == 1:
            q(0x47, bytes([snapshot[offset + 12], 0x41]))
        elif snapshot[offset] == 2:
            q(0x31)


def check_start_order(q, memory):
    # SCI3_RXI 和 SCI9_RXI 的中断槽位有限, 不能只有 CAN 最后开才分得出来.
    free = memory()[1]
    for depth in (64, 128):
        settings = SETTINGS.pack(500000, 0, 0, 0, 1, depth)
        for order in itertools.permutations(("can", 0, 1, 2)):
            try:
                for port in order:
                    if port == "can":
                        q(OPEN, settings)
                    else:
                        q(0x40, serial(1000000, port))
                q(0x60, b"\x07")
                assert q(0x48)[::65] == bytes([1, 1, 1]), order
                assert memory()[8:] == (24 * depth, 0, 4416, 2560), order
            finally:
                q(0x61)
                stop_serial(q)
                q(CLOSE)
            assert memory()[1] == free, order
    print("CAN 64/128 帧与三路 TTL 的 48 种启动组合通过")


def check_parallel(q, memory):
    # 仍只用 J11 的回环线. 其它两口只验证独立发送计数, 定时任务和 Flash.
    idle = memory()
    q(0x64, b"CLR!")
    check_start_order(q, memory)
    try:
        q(OPEN, SETTINGS.pack(500000, 0, 0, 0, 1, 128))
        q(0x40, serial(115200))
        q(0x40, serial(19200, 1))
        q(0x40, serial(9600, 2, 4))
        reject(5, q, 0x30, serial(115200))
        reject(5, q, 0x40, serial(115200, 3))
        reject(5, q, 0x41)
        q(0x60, b"\x04")
        assert memory()[8:] == (3072, 0, 4416, 2560)
        for r in range(3):
            job = struct.pack("<II", 50, 5) + bytes([r, 0x55, 0xaa])
            q(0x47, bytes([r, 0x45]) + job)
        time.sleep(0.45)
        q(0x61)
        for r in range(3):
            status = q(0x47, bytes([r, 0x42]))
            assert status[11] == r and struct.unpack_from("<I", status, 24)[0] == 15
            assert not any(status[28:44]) and not any(status[56:])
        rows = read_log(q, min_blocks=1)
        for r in range(3):
            sent = [row[2] for row in rows if row[:2] == (3, (r << 4) | 1)]
            assert sent == [bytes([r, 0x55, 0xaa])] * 5
        assert [row[2] for row in rows if row[:2] == (3, 0)] == [b"\x00\x55\xaa"] * 5
        # 把 SCI9 交回 485, SCI0 和 SCI3 继续运行.
        q(0x47, b"\x01\x41")
        q(0x30, serial(115200))
        assert q(0x48)[::65] == bytes([1, 1, 2])
        assert memory()[8:] == (3072, 1472, 2944, 0)
        # 只收时保留 TX 的上拉, 同样禁止发帧.
        q(0x47, b"\x00\x41")
        q(0x51, pin(63, 1))
        q(0x40, serial(115200, 0, 2))
        reject(3, q, 0x47, b"\x00\x44A")
        assert q(0x50)[190] == 1
    finally:
        q(0x61)
        stop_serial(q)
        q(CLOSE)
        q(0x51, pin(63, 0))
    assert memory()[1] == idle[1]
    print("三路并发, 独立寻址, 只收只发, SCI9 互斥与记录通过")


def pin(index, mode, ms=0):
    return struct.pack("<BBH", index, mode, ms)


def check_pins(q):
    # 索引从零算. J10-15 保持输入, 用它观察 J10-13 的变化.
    state = q(0x50)
    assert len(state) == 241 and state[36] == 0x47 and state[42] == 3
    assert (state[189], state[192]) == (0x11, 0x10)
    reject(2, q, 0x51, pin(0, 3))
    reject(2, q, 0x51, pin(9, 3))
    q(0x51, pin(14, 0))
    try:
        q(0x51, pin(12, 3))
        assert q(0x50)[44] == 1
        q(0x51, pin(12, 2, 150))
        assert q(0x50)[44] == 0
        reject(5, q, 0x51, pin(12, 0))
        time.sleep(0.2)
        state = q(0x50)
        assert state[37] == 3 and state[44] == 1 and state[240] == 255
    finally:
        time.sleep(0.16)
        q(0x51, pin(12, 0))
    print("J10 高低电平, 定时恢复和占用检查通过")


def check_ttl(q):
    for rate in [9600, 115200, 1000000]:
        q(0x40, serial(rate))
        try:
            reject(5, q, 0x40, serial(rate, 3))
            reject(5, q, 0x51, pin(63, 0))
            # 高速口连续覆盖短包, 刚好填满 DTC, 重新挂接后的首字节.
            sizes = [48, 256, 1] if rate == 1000000 else [48]
            for size in sizes:
                data = bytes(range(size))
                q(0x44, data)
                time.sleep(0.12)
                tx, rx = q(0x43), q(0x43)
                assert tx[1] & 128 and not rx[1] & 128
                assert tx[6:] == rx[6:] == data
            status = q(0x42)
            assert struct.unpack_from("<II", status, 20) == (sum(sizes), sum(sizes))
            assert not any(status[28:44])
        finally:
            q(0x41)
        print("PMOD2", rate, "8N1 回环通过")


def read_log(q, min_blocks=17):
    mask, blocks, capacity, count, lost, _, fault, memory, pending = struct.unpack(
        "<9I", q(0x62)
    )
    assert not any((mask, lost, fault, memory, pending))
    assert min_blocks <= blocks <= capacity == 7680
    result = []
    for index in range(blocks):
        raw = b"".join(q(0x63, struct.pack("<H", 2 * index + i)) for i in range(2))
        assert len(raw) == 512 and zlib.crc32(raw[:508]) == struct.unpack_from("<I", raw, 508)[0]
        magic, block, used, session, total = struct.unpack_from("<4sHHII", raw)
        assert (magic, block) == (b"RLG1", index) and used <= 492
        pos = 16
        while pos < 16 + used:
            src, tx, length, ms = struct.unpack_from("<BBHI", raw, pos)
            pos += 8
            result.append((src, tx, raw[pos:pos + length], ms, session))
            pos += length
        assert pos == 16 + used and len(result) == total
    assert count == len(result)
    reject(2, q, 0x63, struct.pack("<H", blocks * 2))
    return result


def check(port):
    device = Device(port)
    bus = CAN(device)
    q = bus.command

    def memory():
        return struct.unpack("<12I", q(0x0E, b"\x01"))

    try:
        q(0x61)
        stop_serial(q)
        q(CLOSE)
        assert len(q(0x0E)) == 40
        initial = memory()
        check_pins(q)
        check_ttl(q)
        check_parallel(q, memory)
        q(0x64, b"CLR!")
        bus.start()
        q(0x40, serial(115200))
        q(0x60, b"\x0f")
        reject(5, q, 0x64, b"CLR!")
        reject(5, q, 0x60, b"\x01")
        combined = memory()
        assert combined[8:] == (6144, 0, 1472, 2560)
        # 堆随链接布局变化, 用超出当前空闲量的采样缓冲测试拒绝路径.
        # 正在工作的通道和引脚不能因此丢掉.
        reject(5, q, 0x57, struct.pack("<BBHI", 1, 255, 2048, 100000))
        reject(5, q, OPEN, SETTINGS.pack(500000, 0, 0, 0, 1, 64))
        assert memory()[8:] == combined[8:]
        pulse = pin(12, 3, 10)
        data = bytes(range(256))
        q(0x51, pulse)
        q(0x44, data)
        time.sleep(0.1)
        q(0x41)
        q(0x30, serial(115200))
        reject(5, q, 0x40, serial(115200, 1))
        assert memory()[8:] == (6144, 1472, 0, 2560)
        q(0x34, b"\x01\x02\x03\x04")
        time.sleep(0.04)
        q(0x31)

        # 主机下线, 板上继续发送. 实时队列只能装 256 条, Flash 要留全 300 条.
        bus.job(1, "100#1234", period=8, count=300, step=1)
        device.close()
        time.sleep(3)
        device = Device(port)
        bus = CAN(device)
        q = bus.command
        status = bus.status()
        assert status["tx"] == 300 and status["live_lost"] == 44, status
        q(0x61)
        q(CLOSE)
        rows = read_log(q)
        assert [r[:3] for r in rows[:4]] == [
            (4, 1, pulse), (3, 1, data), (3, 0, data), (2, 1, b"\x01\x02\x03\x04")
        ]
        assert len(rows) == 304
        for i, (src, tx, payload, _, _) in enumerate(rows[4:]):
            frame, = records(payload)
            assert (src, tx, frame[3], frame[-1]) == (1, 1, f"{0x100+i:03X}", "12 34")
        after = memory()
        assert (after[1], after[3:5], after[8:]) == (initial[1], initial[3:5], initial[8:])
        print("堆空闲字节", initial[1], "->", combined[1], "->", after[1])
        device.command(RUN)
        assert device.wait()["mode"] == "app"
        assert rows == read_log(q)
        # 复位后再追加一个未满块. RUN 要先落盘, 旧记录也不能被覆盖.
        q(0x60, b"\x08")
        q(0x51, pin(12, 0))
        device.command(RUN)
        assert device.wait()["mode"] == "app"
        appended = read_log(q)
        assert appended[:-1] == rows and appended[-1][:3] == (4, 1, pin(12, 0))
        print("305 条记录, 跨扇区读写, 两次复位和追加通过")
    finally:
        device.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default=PORT)
    parser.add_argument("--clear", action="store_true", required=True, help="清空板上记录")
    check(parser.parse_args().port)
