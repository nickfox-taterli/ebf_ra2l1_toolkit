"""用 J10, J11 的两根回环线验收仪器. --storage 会改写 EEPROM, 复位并清除测试配置."""

import argparse
import base64
import json
from pathlib import Path
import struct
import subprocess
import time

from bench_smoke import reject, serial, stop_serial
from can_helper import CAN, CLOSE, OPEN, SETTINGS
from upgrade import Device, RUN

ROOT = Path(__file__).resolve().parents[1]
CLI = ROOT / "toolkit/bin/ra2l1"


def run(*args):
    result = subprocess.run([CLI, *args], capture_output=True, text=True, timeout=60)
    assert result.returncode == 0, result.stderr + result.stdout
    return json.loads(result.stdout)


def lab(op, **args):
    return run("lab", op, json.dumps(args))


def check_sequence(link):
    before = run("memory")["FreeBytes"]
    report = run(*link, "run", str(ROOT / "tools/lab_run.json"))
    assert report["OK"], report
    values = report["Results"]
    assert abs(values[2]["Value"][0]["Code"] - 1850) < 25
    pwm, bits = [r["Value"]["Channels"][0] for r in values if r["Op"] == "lab.scope"]
    assert abs(pwm["Frequency"] - 1000) < 5 and abs(pwm["Duty"] - 25) < 2, pwm
    assert bits["Bits"][1:] == "00101100110101", bits
    assert run("memory")["FreeBytes"] == before
    print("流程, DAC 回读, PWM, 位序列, TTL 触发, 堆回收通过", link or "UART")


def check_instruments(q):
    def adc(pin):
        return struct.unpack("<H", q(0x53, bytes([pin])))[0]

    try:
        assert q(0x52, bytes([7, 3, 80, 0]))[6] == 1
        time.sleep(0.12)
        assert q(0x52)[6] == 0
        for mode in range(4):
            data = bytes(range(256))
            pins = bytes([0x12, 0x11, 0x10, 0x13])
            assert q(0x55, pins + bytes([mode, 2]) + data) == data

        # 短接 J10-13 和 J10-15 后, 用一路数字输出检查另一路模拟输入.
        for mode, code in ((2, 0), (3, 4095)):
            q(0x51, bytes([12, mode, 0, 0]))
            assert abs(adc(3) - code) < 25

        for hz, points in [(50, [1000, 2000, 3000]), (2000, [1024] * 128 + [3072] * 128)]:
            q(0x5e, struct.pack("<I" + "H" * len(points), hz, *points))
            reject(5, q, 0x58, b"\x01\0")
            samples = []
            for _ in range(40):
                samples.append(adc(14))
                time.sleep(0.009)
            for code in set(points):
                assert any(abs(x - code) < 25 for x in samples), samples
            q(0x5e, b"\0")
    finally:
        q(0x5e, b"\0")
        q(0x51, bytes([12, 0, 0, 0]))
        q(0x52, bytes([7, 0, 0, 0]))
    print("蜂鸣定时, SPI 四模式, J10 高低电平和 DAC 循环表通过")


def check_pwm_group():
    # 接在这些脚上的对端先切到输入. 同一 PORT 所有输出一起采, 不需要外部回环.
    pins = [
        "P104", "P105", "P102", "P103", "P115", "P608",
        "P100", "P101", "P303", "P304", "P106", "P107",
    ]
    outputs = [dict(Pin=p, Hz=1000, Duty=300 + 400 * (i % 2)) for i, p in enumerate(pins)]
    assert not lab("pwmList")
    assert all(p["Mode"] == "input" for p in run("gpio", "list") if p["Name"] in pins)

    def conflict(items):
        args = json.dumps({"Outputs": items})
        result = subprocess.run([CLI, "lab", "pwmGroup", args], capture_output=True, text=True)
        assert result.returncode and "设备错误 5" in result.stderr, result

    try:
        run("gpio", "set", "P106", "pullup")
        conflict(outputs)
        assert not lab("pwmList")
        assert all(p["Mode"] != "pwm" for p in run("gpio", "list"))
    finally:
        run("gpio", "set", "P106", "release")

    try:
        active = lab("pwmGroup", Outputs=outputs)
        assert len(active) == len(pins)
        # 同一个计数器不能分两种频率, 同侧也不能再占另一根脚.
        conflict([dict(Pin="P101", Hz=2000, Duty=230)])
        conflict([dict(Pin="P609", Hz=1000, Duty=200)])
        assert lab("pwmList") == active
        for bank in ["P1", "P3", "P6"]:
            names = [pin for pin in pins if pin.startswith(bank)]
            data = lab("scope", Pins=names, Hz=200000, Samples=1800)
            assert len(data["Channels"]) == len(names)
            for row in data["Channels"]:
                duty = outputs[pins.index(row["Pin"])]["Duty"] / 10
                assert abs(row["Frequency"] - 1000) < 6 and abs(row["Duty"] - duty) < 2, row
    finally:
        lab("pwmGroup", Outputs=[dict(Pin=p, Stop=True) for p in pins])
    print("12 路 PWM 并行输出, 引脚冲突回退, 同端口读回通过")


def check_j10():
    # J10-13 和 J10-15 保留原短接, J11 不用短接. 对端的输出先关掉.
    assert not lab("adcStatus")["Running"] and not lab("pwmList")
    assert not run("log", "status")["Sources"]
    free = run("memory")["FreeBytes"]
    try:
        run("gpio", "set", "P003", "pullup")
        for mode, level in [("od-low", False), ("od-release", True), ("low", False), ("high", True)]:
            run("gpio", "set", "P407", mode)
            assert run("gpio", "get", "P003")["Level"] is level
        run("gpio", "set", "P407", "od-release")
        run("gpio", "pulse", "P407", "od-low", "200")
        assert not run("gpio", "get", "P003")["Level"]
        time.sleep(0.25)
        assert run("gpio", "get", "P003")["Level"]
        assert run("gpio", "get", "P407")["Mode"] == "od-release"
        run("gpio", "set", "P003", "release")
        run("gpio", "set", "P407", "high")
        lab("dac", Code=1940)
        pins = ["P014", "P003", "P000", "P008"]
        rows = lab("adc", Pins=pins)
        assert abs(rows[0]["Code"] - 1940) < 30 and rows[1]["Code"] > 4050
        for lanes in (2, 3, 4):
            names = pins[:lanes]
            n = 2048 // lanes
            shot = lab("adcCapture", Pins=names, Hz=100000 // lanes, Samples=n)
            verify_scan(shot["Channels"], names, n, 0)
    finally:
        lab("dacOff")
        run("gpio", "set", "P407", "release")
        run("gpio", "set", "P003", "release")
    assert run("memory")["FreeBytes"] == free
    print("J10 开漏, 脉冲恢复, 点读和 2 到 4 路定时扫描通过")


def verify_scan(rows, pins, count, offset):
    assert [row["Pin"] for row in rows] == pins
    assert all(len(row["Codes"]) == count and row["Offset"] == offset for row in rows)
    assert max(abs(v - 1940) for v in rows[0]["Codes"]) < 30
    assert min(rows[1]["Codes"]) > 4050


def check_group_log():
    # 两个已知输入用于检查 DTC 搬运的通道顺序. 每路点数刻意不对齐到块边界.
    run("gpio", "set", "P407", "high")
    try:
        lab("dac", Code=1940)
        for lanes in (2, 3, 4):
            pins = ["P014", "P003", "P000", "P008"][:lanes]
            first = run("log", "status")["Blocks"]
            lab("adcRecord", Pins=pins, Hz=5000 // lanes, Points=1307)
            deadline = time.monotonic() + 5
            while lab("adcStatus")["Running"]:
                assert time.monotonic() < deadline
                time.sleep(0.1)
            state = lab("adcStatus")
            assert not state["Error"] and state["Saved"] == 1307, state
            data = subprocess.check_output([CLI, "log", "read", "-block", str(first)], timeout=30)
            offset = 0
            for line in data.splitlines():
                rows = json.loads(line)["Channels"]
                n = len(rows[0]["Codes"])
                verify_scan(rows, pins, n, offset)
                offset += n
            assert offset == 1307
    finally:
        lab("adcStop")
        lab("dacOff")
        run("gpio", "set", "P407", "release")
    print("2 到 4 路连续采集和跨扇区存档通过")


def check_adc_log():
    # 在已有日志之后追加, 不替用户清理 W25Q32. 用 P014 同脚回读, 不用多接线.
    before = run("log", "status")
    assert before["Capacity"] - before["Blocks"] >= 34 and not before["Sources"]
    temp = lab("temperature")
    assert 0 < temp["CAL125"] < 4095 and 0 < temp["InternalCode"] < 4095
    lab("wave", Hz=1000, Values=[1000, 1700, 2000, 3000])
    try:
        shot = lab("adcCapture", Pin="P014", Hz=100000, Samples=1000)
        assert min(shot["Codes"]) < 1050 and max(shot["Codes"]) > 2950
        for rate, count in [(100000, 2048), (5000, 5555)]:
            first = run("log", "status")["Blocks"]
            lab("adcRecord", Pin="P014", Hz=rate, Points=count)
            deadline = time.monotonic() + 5
            while lab("adcStatus")["Running"]:
                assert time.monotonic() < deadline
                time.sleep(0.1)
            state = lab("adcStatus")
            assert state["Error"] == 0 and state["Saved"] == count, state
            size = (count + 235) // 236
            output = subprocess.check_output(
                [CLI, "log", "read", "-block", str(first), "-count", str(size)], timeout=50
            )
            samples = []
            for row in output.splitlines():
                span = json.loads(row)["ADC"]
                assert span["Pin"] == "P014" and span["Hz"] == rate
                assert span["Offset"] == len(samples)
                samples.extend(span["Codes"])
            assert len(samples) == count
            assert 960 < min(samples) < 1040 and 2960 < max(samples) < 3040
        lab("adcRecord", Pin="P014", Hz=100, Points=0)
        time.sleep(0.4)
        state = lab("adcStop")
        assert 0 < state["Saved"] < 236 and not state["Error"], state
    finally:
        lab("adcStop")
        lab("waveStop")
    print("ADC 定速抓取, 快速整段写入, 四块轮换, 手动停止提交尾块通过")


def check_storage():
    # 只用空槽. 先写入, 复位后再对照, 目录里的未知数据不要动.
    slot = next(x["Slot"] for x in reversed(lab("presets")) if not x["Invalid"] and not x["Name"])
    name = "tmp/smoke.bin"
    assert all(x["Name"] != name for x in lab("fileList"))
    binary = base64.b64encode(bytes(i % 251 for i in range(5303))).decode()
    lab("fileSave", Name=name, Content=binary)
    try:
        lab("presetSave", Slot=slot, Name="smoke", Trigger="period", Interval=20,
            Once=True, Actions=[{"Op": "board", "LED": 5}])
        try:
            check_profile()
            assert lab("fileLoad", Name=name)["Content"] == binary
            assert lab("rule")["Kind"] == 0
            lab("presetRun", Slot=slot)
            time.sleep(0.1)
            assert lab("rule")["Completed"] == 1 and lab("board")["LEDRead"] == 5
        finally:
            lab("disarm")
            lab("board", LED=0)
            lab("presetDelete", Slot=slot)
    finally:
        lab("fileDelete", Name=name)
    print("Data Flash 规则, ESP 跨扇区文件和 EEPROM 配置复位通过")


def check_profile():
    dev = Device()
    q = CAN(dev).command

    def reboot():
        dev.command(RUN)
        assert dev.wait()["mode"] == "app"
        time.sleep(0.4)

    try:
        q(0x52, bytes([7, 1, 0, 0]))
        q(0x5a, bytes([1, 8]))
        q(OPEN, SETTINGS.pack(500000, 0, 0, 0, 1, 128))
        q(0x30, serial(115200, 0, 1))
        q(0x40, serial(115200))
        q(0x40, serial(9600, 2, 4))
        q(0x5a, bytes([1, 15]))
        reboot()
        # 复位先空出所有调试通道. 读配置不分配队列, 手动加载才恢复它们.
        assert q(0x48)[::65] == bytes(3) and q(0x52)[0] == 1
        assert struct.unpack("<12I", q(14, b"\x01"))[8:] == (0, 0, 0, 0)
        assert q(0x5a)[8] == 15
        q(0x5a, bytes([2]))
        ports = q(0x48)
        assert ports[::65] == bytes([1, 1, 2]) and ports[141] == 0
        assert struct.unpack("<12I", q(14, b"\x01"))[8:] == (3072, 1472, 2944, 0)
        assert q(0x5a)[68] == 0
        q(0x5a, bytes([1, 8]))
        reboot()
        assert q(0x48)[::65] == bytes(3) and q(0x52)[0] == 1
    finally:
        try:
            q(0x5a, bytes([1, 0]))
            reboot()
            assert q(0x52)[0] == 0 and q(0x5a)[8] == 0
        finally:
            dev.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pwm-group", action="store_true", help="仅测 12 路 PWM, 请先释放测试引脚")
    parser.add_argument("--j10-only", action="store_true", help="只需 J10 短接, 跳过 J11 回环和整板配置复位")
    parser.add_argument("--storage", action="store_true")
    parser.add_argument("--wifi", action="store_true")
    args = parser.parse_args()
    if args.pwm_group:
        check_pwm_group()
        raise SystemExit
    if args.j10_only:
        check_j10()
        if args.storage:
            check_group_log()
        raise SystemExit

    dev = Device()
    try:
        q = CAN(dev).command
        q(CLOSE)
        stop_serial(q)
        check_instruments(q)
    finally:
        dev.close()
    check_sequence([])
    if args.wifi:
        check_sequence(["-tcp", "auto"])
    if args.storage:
        check_adc_log()
        check_storage()
