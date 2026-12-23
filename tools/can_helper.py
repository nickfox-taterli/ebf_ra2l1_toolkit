"""RA2L1 CAN 助手. 帧用 123#112233 或 18FF0001#R8, 八位 ID 表示扩展帧."""

import argparse
import csv
import fcntl
import json
import os
import re
import struct
import sys
import time

from upgrade import Device, DeviceError, PORT

OPEN, CLOSE, STATUS, READ, SEND, JOB, CONFIG = range(0x20, 0x27)
EXT, RTR, MATCH = 1 << 31, 1 << 30, 1 << 29
MODES = ("off", "normal", "listen")
RECORD = struct.Struct("<QIBBH8s")
FRAME = struct.Struct("<IB8s3x")
SETTINGS = struct.Struct("<IIIHBB")
COLUMNS = ("session", "time_us", "direction", "id", "format", "type", "dlc", "hex")


def frame(text):
    m = re.fullmatch(
        r"([0-9A-Fa-f]{1,3}|[0-9A-Fa-f]{8})#([Rr][0-8]|(?:[0-9A-Fa-f]{2}){0,8})", text
    )
    if not m:
        raise ValueError("帧格式示例 321#11223344, 00000321#R8")
    name, payload = m.groups()
    extended = len(name) == 8
    key = int(name, 16)
    if key > (0x1FFFFFFF if extended else 0x7FF):
        raise ValueError("ID 超出范围")
    if extended:
        key |= EXT
    if payload.upper().startswith("R"):
        return FRAME.pack(key | RTR, int(payload[1]), b"")
    data = bytes.fromhex(payload)
    return FRAME.pack(key, len(data), data)


def describe(key, dlc, data):
    name = f"{key & 0x1fffffff:08X}" if key & EXT else f"{key & 0x7ff:03X}"
    return name + "#" + (f"R{dlc}" if key & RTR else data[:dlc].hex().upper())


def records(data, session=0):
    for ticks, key, dlc, tx, clocks, payload in RECORD.iter_unpack(data):
        yield (
            session,
            ticks * clocks / 8,
            "TX" if tx else "RX",
            describe(key, dlc, payload).split("#")[0],
            "EXT" if key & EXT else "STD",
            "RTR" if key & RTR else "DATA",
            dlc,
            "" if key & RTR else payload[:dlc].hex(" ").upper(),
        )


class CAN:
    def __init__(self, device):
        self.device = device

    def command(self, cmd, payload=b""):
        if self.device.host:
            # TCP 只发一次. 超时后不知道对端是否已发到总线.
            return self.device.command(cmd, payload=payload)

        # 每次新操作换一个号. 重试时板上直接回放应答, 不会再发一次.
        token = os.urandom(8)
        packet = token + bytes([cmd]) + payload
        fcntl.flock(self.device.io, fcntl.LOCK_EX)
        try:
            for attempt in range(5):
                self.device.io.reset_input_buffer()
                try:
                    return self.device.command(
                        0x2A, int.from_bytes(token[:2], "little"), packet, timeout=0.5
                    )
                except (TimeoutError, DeviceError) as exc:
                    if attempt == 4 or (
                        isinstance(exc, DeviceError) and "status=1" not in str(exc)
                    ):
                        raise
        finally:
            fcntl.flock(self.device.io, fcntl.LOCK_UN)

    def start(self, rate=500000, mode="normal", timeout=0, accept=0, mask=0):
        self.command(
            OPEN, payload=SETTINGS.pack(rate, accept, mask, timeout, MODES.index(mode), 0)
        )

    def send(self, text):
        self.command(SEND, payload=frame(text))

    def job(self, slot, text=None, period=0, count=0, step=0, trigger=None):
        if not 1 <= slot <= 6:
            raise ValueError("任务槽为 1 到 6")
        match = 0
        if trigger:
            (key,) = struct.unpack_from(
                "<I", frame(trigger + ("0" if trigger.upper().endswith("#R") else "#"))
            )
            match = key | MATCH
        params = frame(text) if text else bytes(16)
        params += struct.pack("<IIII", period, count, step, match)
        self.command(JOB, payload=bytes([slot - 1]) + params)

    def status(self):
        # 保留区照原偏移跳过, 这样旧版抓包也能解码.
        names = "rx tx failed missed overflow live_lost filtered ms active pending bcr flags errors"
        words = struct.unpack("<6I4x5I8x2I", self.command(STATUS))
        stats = dict(zip(names.split(), words))
        stats["running"] = bool(stats.pop("flags") & 1)
        err = stats.pop("errors")
        stats.update(
            tec=err & 255,
            rec=err >> 8 & 255,
            ecsr=err >> 16 & 255,
            passive=bool(err & 1 << 24),
            bus_off=bool(err & 1 << 25),
        )
        return stats

    def config(self):
        raw = self.command(CONFIG)
        rate, accept, mask, timeout, mode, _ = SETTINGS.unpack_from(raw)
        jobs = {}
        for i in range(6):
            start = 16 + i * 32
            period, count, step, match = struct.unpack_from("<IIII", raw, start + 16)
            if period or match:
                job = dict(frame=describe(*FRAME.unpack_from(raw, start)), count=count)
                if match:
                    job["trigger"] = describe(match & ~MATCH, 0, b"")[:-1]
                else:
                    job.update(period_ms=period, step=step)
                jobs[i + 1] = job
        return dict(
            rate=rate,
            mode=MODES[mode],
            timeout=timeout,
            accept=hex(accept),
            mask=hex(mask),
            jobs=jobs,
        )

    def read(self):
        return list(records(self.command(READ)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default=PORT)
    parser.add_argument("--host", help="板端 IP, TCP 8266")
    sub = parser.add_subparsers(dest="cmd", required=True)
    start = sub.add_parser("start", help="启动并清空 RAM 中的任务和实时队列")
    start.add_argument("--rate", type=int, default=500000, help="bit/s")
    start.add_argument("--mode", choices=MODES[1:], default="normal")
    start.add_argument("--timeout", type=int, default=0, help="重试超时 ms, 0 单次尝试")
    for key in ("accept", "mask"):
        start.add_argument("--" + key, type=lambda v: int(v, 0), default=0)
    for action in ("stop", "status", "config"):
        sub.add_parser(action)
    sub.add_parser("send").add_argument("frame")
    for action in ("every", "reply", "cancel"):
        task = sub.add_parser(action)
        task.add_argument("slot", type=int)
        if action == "cancel":
            continue
        if action == "every":
            task.add_argument("ms", type=int)
            task.add_argument("--step", type=lambda v: int(v, 0), default=0)
        else:
            task.add_argument("trigger", help="匹配数据帧 321 或远程帧 321#R")
        task.add_argument("frame")
        task.add_argument("--count", type=int, default=0, help="0 无限次")
    sub.add_parser("read").add_argument(
        "--seconds", type=float, default=0, help="默认清空待读队列后退出"
    )
    a = parser.parse_args()
    dev = Device(a.port, a.host)
    bus = CAN(dev)
    try:
        if a.cmd == "start":
            bus.start(a.rate, a.mode, a.timeout, a.accept, a.mask)
        elif a.cmd == "stop":
            bus.command(CLOSE)
        elif a.cmd == "send":
            bus.send(a.frame)
        elif a.cmd == "every":
            if a.ms < 1:
                parser.error("周期至少为 1 ms")
            bus.job(a.slot, a.frame, a.ms, a.count, a.step)
        elif a.cmd == "reply":
            bus.job(a.slot, a.frame, count=a.count, trigger=a.trigger)
        elif a.cmd == "cancel":
            bus.job(a.slot)
        elif a.cmd == "config":
            print(json.dumps(bus.config()))
            return
        elif a.cmd == "read":
            writer = csv.writer(sys.stdout)
            writer.writerow(COLUMNS)
            end = time.monotonic() + a.seconds
            while True:
                batch = bus.read()
                writer.writerows(batch)
                if (a.seconds <= 0 and len(batch) < 10) or (
                    a.seconds > 0 and time.monotonic() >= end
                ):
                    return
                if not batch:
                    time.sleep(0.01)
        print(json.dumps(bus.status()))
    finally:
        dev.close()


if __name__ == "__main__":
    main()
