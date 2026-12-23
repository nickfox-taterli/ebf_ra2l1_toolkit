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


def verify(kind, levels, expected, mode=0):
    pins = ["P100", "P101", "P102", "P103"][:len(levels[0])]
    lab("pattern", Pins=pins, Loop=True, Hz=9600, Segments=[dict(Levels=v, Ticks=1) for v in levels])
    try:
        result = lab("scope", Pins=pins, Hz=96000, Samples=2048, Decode=kind, Mode=mode, VCD=True)
        s = result["Decoded"]
        assert "$enddefinitions" in result["VCD"]
        assert expected in [x["Text"] for x in s["Symbols"]], s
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
