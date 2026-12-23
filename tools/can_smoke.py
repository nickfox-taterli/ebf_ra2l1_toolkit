"""两节点实板测试. 会重配 CAN 并通过 H7 和 RA2L1 互发报文."""

import argparse
import json
import subprocess
import time
from can_helper import CAN, CLOSE, PORT
from upgrade import Device, DeviceError


def external(bus, exe, all_rates, common_rates):
    def h7(*args):
        return subprocess.check_output([exe, "can", *args], text=True)

    def read():
        lines = h7("read", "-json", "-duration", "350ms").splitlines()
        return [json.loads(line) for line in lines]

    rates = [80, 100, 125, 200, 250, 1000, 500] if common_rates or all_rates else [500]
    if all_rates:
        rates = [20, 25, 50] + rates
    for rate in rates:
        bus.command(CLOSE)
        h7("start", "-rate", str(rate))
        assert json.loads(h7("config"))["rate"] == rate
        # H7 有时还留着上一轮未取的发送记录. 在测试发帧前读完它们.
        h7("read", "-duration", "100ms")
        bus.start(rate * 1000)
        bus.job(2, "322#CAFE1234", trigger="321")
        # 换速率后让两端先同步, 尤其是 20 kbit/s.
        time.sleep(0.4)
        h7("send", "-id", "321", "-data", "11223344")
        h = read()
        r = bus.read()
        assert [(i["direction"], i["id"], i["data"], i["error"]) for i in h] == [
            ("TX", "0x321", "11 22 33 44", False),
            ("RX", "0x322", "CA FE 12 34", False),
        ], h
        assert [(i[2], i[3], i[-1]) for i in r] == [
            ("RX", "321", "11 22 33 44"),
            ("TX", "322", "CA FE 12 34"),
        ], r
        if common_rates:
            # 不触发上面 321 的应答规则. 核对两端实际收到的 30 个连续 ID.
            h7("send", "-id", "410", "-data", "11223344", "-count", "30", "-period", "30", "-step", "1")
            time.sleep(1.05)
            sent = read()
            received = bus.read() + bus.read() + bus.read()
            expected = [f"{i:03X}" for i in range(0x410, 0x410 + 30)]
            assert [f["id"] for f in sent] == ["0x" + k for k in expected], sent
            assert all(f["direction"] == "TX" and not f["error"] for f in sent), sent
            assert [(f[2], f[3], f[-1]) for f in received] == [
                ("RX", k, "11 22 33 44") for k in expected
            ], received
        print(rate, "kbit/s 双向通过")
    for args, expected in [
        (
            ["-ext", "-id", "1ABCDEF0", "-data", "005C22FF"],
            ("1ABCDEF0", "EXT", "DATA", 4, "00 5C 22 FF"),
        ),
        (["-id", "321", "-rtr", "-dlc", "8"], ("321", "STD", "RTR", 8, "")),
        (["-ext", "-id", "123", "-rtr", "-dlc", "2"], ("00000123", "EXT", "RTR", 2, "")),
    ]:
        h7("send", *args)
        h = read()
        r = bus.read()
        assert len(h) == 1 and not h[0]["error"] and len(r) == 1 and r[0][3:] == expected, (
            h,
            r,
        )
    bus.job(1, "18FF0010#01020304", period=10, count=60, step=1)
    time.sleep(0.75)
    frames = read()
    assert [f["id"] for f in frames] == [f"0x{0x18ff0010 + i:08X}" for i in range(60)], frames
    assert all(f["data"] == "01 02 03 04" and f["direction"] == "RX" for f in frames)
    # H7 核对线上内容, 板端核对 TX 时间. 500 kbit/s 下 16 位计数会多次回绕.
    tx = []
    for _ in range(6):
        tx.extend(bus.read())
    assert len(tx) == 60 and all(f[2] == "TX" for f in tx), tx
    intervals = [b[1] - a[1] for a, b in zip(tx, tx[1:])]
    assert all(9000 < dt < 11000 for dt in intervals), intervals
    print("60 帧周期实测", min(intervals), "到", max(intervals), "us")
    s = bus.status()
    assert not any(s[k] for k in ("missed", "overflow", "failed", "tec", "rec", "bus_off")), s
    print("扩展帧, 远程帧和 60 帧跨 HID 报告读取通过")

    bus.start(accept=0x321, mask=0x7FF)
    h7("send", "-id", "320", "-data", "FF", "-count", "3", "-period", "100", "-step", "1")
    time.sleep(0.35)
    assert len(read()) == 3
    frames = bus.read()
    assert [(f[2], f[3]) for f in frames] == [("RX", "321")], frames
    assert bus.status()["filtered"] == 2

    # 两端只有一个正常节点时, 只听节点不提供 ACK. 这里只检查发送被拒绝.
    bus.start(mode="listen")
    try:
        bus.send("321#11")
    except DeviceError as exc:
        assert "status=3" in str(exc)
    else:
        raise AssertionError("只听模式接受了发送命令")
    print("接收过滤和只听模式通过")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default=PORT)
    parser.add_argument("--h7", required=True)
    parser.add_argument("--host", help="板端 IP, TCP 8266")
    parser.add_argument("--all-rates", action="store_true")
    parser.add_argument("--common-rates", action="store_true", help="80 到 1000 kbit/s 双向应答和 30 帧连发")
    args = parser.parse_args()
    device = Device(args.port, args.host)
    can = CAN(device)
    try:
        external(can, args.h7, args.all_rates, args.common_rates)
    finally:
        can.command(CLOSE)
        device.close()
