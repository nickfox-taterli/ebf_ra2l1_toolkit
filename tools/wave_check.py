"""用 J11-1 到 J11-4 输出再读回, 测试前释放这些脚, 外部设备不得同时驱动这些线."""
import argparse
import json
from pathlib import Path
import subprocess

p = argparse.ArgumentParser(description=__doc__)
p.add_argument("--wifi", action="store_true")
cli = [Path(__file__).resolve().parents[1] / "toolkit/bin/ra2l1"]
if p.parse_args().wifi:
    cli.extend(["-tcp", "auto"])


def lab(op, **args):
    return json.loads(subprocess.check_output([*cli, "lab", op, json.dumps(args)], timeout=15))


def verify(kind, levels, expected, mode=0, *, step=9600, rate=96000, **args):
    pins = ["P100", "P101", "P102", "P103"][:len(levels[0])]
    lab("pattern", Pins=pins, Loop=True, Hz=step, Segments=[dict(Levels=v, Ticks=1) for v in levels])
    try:
        result = lab("scope", Pins=pins, Hz=rate, Samples=2048, Decode=kind, Mode=mode, VCD=True, **args)
        s = result["Decoded"]
        assert "$enddefinitions" in result["VCD"]
        assert any(x["Text"] == expected and not x["Error"] for x in s["Symbols"]), s
        assert all(0 <= x["Start"] <= x["End"] < result["Samples"] for x in s["Symbols"]), s
        if kind == "uart":
            assert s["Baud"] == 9600
        print(kind, mode, expected, len(s["Symbols"]))
    finally:
        lab("patternStop")


verify("uart", list("1110"+"10100101"+"111"), "A5")
s = ["11", "10"]
for bit in "011001000":
    s.extend(["0"+bit,"1"+bit,"0"+bit])
verify("i2c", s + ["00", "10", "11"], "0x32 W ACK")
for mode in range(4):
    idle = str(mode >> 1)
    s = [idle+"001"]
    for a, b in zip("10100101", "00111100"):
        for clk in [idle, str(1-int(idle)), idle]:
            s.append(clk+a+b+"0")
    verify("spi", s + [idle+"001"], "TX A5 · RX 3C", mode)

# 直接产生 9600 8E1 的读寄存器请求. 数据和 CRC 都是固定的, 不借用被测解码器计算.
rtu = "1" * 40
for value in bytes.fromhex("01 03 00 00 00 0A C5 CD"):
    bits = f"{value:08b}"[::-1]
    rtu += "0" + bits + str(bits.count("1") % 2) + "1"
verify("modbus", rtu, "站号 1 · 功能 03 · 数据 00 00 00 0A · CRC 通过",
       rate=76800, Baud=9600, UARTFormat="8E1")

# 键盘扫出 1C, 在下降沿之前先放好数据.
ps2 = ["11"] * 8
for bit in "0" + "00111000" + "01":
    ps2.extend(["1" + bit, "0" + bit])
verify("ps2", ps2, "PS/2 1C", step=24000, rate=100000)

# NEC 的基本单位约 562 us. 采集窗口要放得下两个循环, 这样从任意相位开始都能抓到整帧.
nec = "1" * 10 + "0" * 16 + "1" * 8
for value in bytes.fromhex("12 ED 34 CB"):
    for bit in f"{value:08b}"[::-1]:
        nec += "0111" if bit == "1" else "01"
verify("nec", nec + "0", "NEC 地址 0x12 · 命令 0x34", step=1778, rate=12500)

# DHT 按 25 us 一步模拟响应, 两种传感器各发一帧, 顺便检查负温度.
for kind, data, expected in [
    ("dht11", "37 00 17 00 4E", "DHT11 55.0 %RH · 23.0 °C"),
    ("dht22", "02 92 80 2E 42", "DHT22 65.8 %RH · -4.6 °C"),
]:
    line = "111111000111"
    for value in bytes.fromhex(data):
        for bit in f"{value:08b}":
            line += "00111" if bit == "1" else "001"
    verify(kind, line + "00", expected, step=40000, rate=100000)
