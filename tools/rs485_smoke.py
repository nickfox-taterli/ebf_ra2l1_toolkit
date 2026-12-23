"""实板双向收发. 会重新配置 H7 和 RA2L1, 只在两节点实验总线上运行."""

import argparse
import json
from pathlib import Path
import subprocess


def call(exe, *args):
    raw = subprocess.check_output([*exe, "rs485", *args], text=True, timeout=10)
    return [json.loads(line) for line in raw.splitlines()]


def rx(rows):
    return b"".join(bytes.fromhex(v["Hex"]) for v in rows if v["Direction"] == "RX")


def check(ra, h7, all_rates):
    rates = (
        [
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
        ]
        if all_rates
        else [115200]
    )
    cases = [(n, "N", 8, 1) for n in rates] + [
        (19200, "E", 8, 1),
        (38400, "O", 8, 2),
        (115200, "E", 7, 1),
    ]
    for rate, parity, bits, stop in cases:
        config = [
            "start",
            "-baud",
            str(rate),
            "-parity",
            parity,
            "-bits",
            str(bits),
            "-stop",
            str(stop),
        ]
        call(h7, *config)
        call(ra, *config, "-echo")
        # H7 切波特率时仍保留上次监视的报文. 发测试包前先取完,
        # 避免把上轮其它工具留下的数据也算进这次回显.
        call(h7, "read", "-duration", "100ms", "-json")
        # 115200 跑满单包, 低波特率用短包控制每轮耗时.
        count = 10
        if rate == 115200 and bits == 8:
            count = 256
        elif rate > 50000:
            count = 100
        data = bytes(range(count))
        wait = str(150 + count * 24000 // rate) + "ms"
        replies = call(h7, "send", "-data", data.hex(), "-wait", wait)
        assert rx(replies) == data, replies
        status = call(ra, "status")[0]
        assert status["RX"] == status["TX"] == count, status
        assert not any(status[k] for k in ("Lost", "Overrun", "Errors", "Skipped")), status
        # 回显已经到 H7, 板上此时有原始接收和发送两条记录. 不依赖 TCP 建连时间.
        records = call(ra, "read", "-json", "-once")
        assert rx(records) == data, (records, status)
        print(rate, str(bits) + parity + str(stop), count, "字节回显通过")

    call(h7, "start", "-with-can")
    call(ra, "start")
    call(ra, "every", "-data", "00ff41", "-period", "100", "-count", "3")
    echo = call(h7, "read", "-duration", "450ms", "-json")
    assert rx(echo) == bytes.fromhex("00ff41") * 3, echo
    assert not call(ra, "status")[0]["Repeating"]
    call(ra, "start", "-slave", "1")
    for req, reply in [
        ("010600001234", "010600001234"),
        ("011000000002041234abcd", "011000000002"),
        ("010300000002", "0103041234abcd"),
        ("010300100001", "018302"),
    ]:
        rows = call(h7, "send", "-data", req, "-crc", "-wait", "170ms")
        assert rx(rows)[:-2] == bytes.fromhex(reply) and len(rows) == 2, rows
        assert all(v["CRC"] == "通过" for v in rows)
    assert not rx(call(h7, "send", "-data", "0103000000020000", "-wait", "150ms"))
    status = call(ra, "status")[0]
    assert status["BadCRC"] == 1 and not status["Errors"], status
    print("周期发送, RTU 03/06/10, 越界异常和错误 CRC 通过")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--ra", default=str(Path(__file__).resolve().parents[1] / "toolkit/bin/ra2l1")
    )
    parser.add_argument("--h7", required=True)
    parser.add_argument("--all-rates", action="store_true")
    parser.add_argument("--tcp", help="板端 IP, TCP 8266")
    args = parser.parse_args()
    ra = [args.ra]
    if args.tcp:
        ra.extend(["-tcp", args.tcp])
    h7 = [args.h7]
    try:
        check(ra, h7, args.all_rates)
    finally:
        # 测试结束恢复普通收发, 不继续扮演总线上的从站.
        call(ra, "start")
        call(h7, "start", "-with-can")
