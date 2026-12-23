"""J10-13 和 J10-15 短接. 验证脱机等待、嵌套循环和停止, 会短暂鸣响."""
import time

from bench_smoke import reject
from can_helper import CAN
from lab_smoke import lab, run
from upgrade import Device


def wait_for(test, timeout=2):
    deadline = time.monotonic() + timeout
    while True:
        s = lab("rule")
        if test(s):
            return s
        assert time.monotonic() < deadline, s
        time.sleep(.02)


def finished():
    s = wait_for(lambda v: not v["Kind"])
    assert s["Fires"] == s["Completed"] == 1 and not s["Error"], s
    return s


def drive(value):
    run("gpio", "set", "P407", value)


def invalid_packets():
    # 刻意绕过 Go 的积木校验, 板子也要拦住越界的跳出、按键和持续鸣响参数.
    d = Device()
    try:
        q = CAN(d).command
        header = bytes([12, 0, 1, 0, 100, 0, 0, 0, 0, 0, 0, 0])
        for actions in ["77 00 0000", "75 04 0000 06 03 0000", "76 04 0000 02 03 0000",
                        "52 05 0000 00 00 0100 01", "74 06 0000 06 01 0000 0000"]:
            reject(2, q, 0x59, header + bytes.fromhex(actions))
        # 组内嵌长参数, 确保截断的帧号、掩码、非法接线和多余尾巴都被拦住.
        for bad in ["00 0000 0000", "09 0000 0000", "01 0000 0000 07 00 00 00",
                    "81 0000 0100 02 03 0000", "01 0000 0000 08 82 00 00 AA BB FF",
                    "01 0000 0000 09 00 ff 00", "01 0000 0000 02 03 0000 00"]:
            data = bytes.fromhex(bad)
            reject(2, q, 0x59, header + bytes([0x78, len(data), 0, 0]) + data)
    finally:
        d.close()


def verify():
    hold = dict(Op="board", BeepHold=True)
    mute = dict(Op="board", BeepMS=0)
    high = dict(Mode="high", Pin="P003")
    released = dict(Mode="released", Pin="P002")
    end = dict(Op="end")
    jump = dict(Op="break")
    drive("low")
    assert not run("gpio", "get", "P003")["Level"]
    # 启动命令已经退出, 上位机没有后台续响进程. 另一条链路还能查询和改变条件.
    lab("arm", Trigger="start", Actions=[hold, dict(Op="waitUntil", **high), mute])
    wait_for(lambda s: s["Step"] == 1)
    b = run("-tcp", "auto", "lab", "board")
    assert b["BeepHold"] and b["Buzzer"] and b["BeepMS"] == 0
    drive("high")
    assert finished()["Step"] == 3
    assert not lab("board")["Buzzer"]
    print("J10 回环停响, WiFi 查询, 串口改变条件通过")

    drive("low")
    lab("arm", Trigger="start", Actions=[hold, dict(Op="waitUntil", **high)])
    wait_for(lambda s: s["Step"] == 1)
    assert lab("board", LED=2)["BeepHold"]
    lab("disarm")
    assert not lab("board")["Buzzer"]
    lab("arm", Trigger="start", Actions=[hold, dict(Op="wait", TimeoutMS=80, **high)])
    assert wait_for(lambda s: not s["Kind"])["Error"] == 6
    assert not lab("board")["Buzzer"]
    lab("arm", Trigger="start", Actions=[hold, dict(Op="waitUntil", **high)])
    wait_for(lambda s: s["Step"] == 1)
    assert lab("board", BeepHold=True)["BeepHold"]
    lab("disarm")
    assert lab("board")["BeepHold"]
    assert not lab("board", BeepMS=0)["Buzzer"]
    print("手动停用, 超时关断, 手动接管通过")

    # repeat 内跳出 while, if 的反向分支要能跳过嵌套结构.
    lab("arm", Trigger="start", Actions=[
        dict(Op="repeat", Times=3),
        dict(Op="while", **released),
        dict(Op="if", **high), dict(Op="board", LED=1), dict(Op="else"),
        jump, end, dict(Op="board", LED=4), end, end,
        dict(Op="while", **high), dict(Op="repeat", Times=2), end, end,
        dict(Op="waitUntil", **released),
    ])
    assert finished()["Step"] == 15
    assert lab("board")["LEDRead"] == 2
    # 反过来在 while 内跳出 repeat. 循环要重新判断, 不能越跑越占栈.
    lab("arm", Trigger="start", Actions=[
        dict(Op="while", Mode="low", Pin="P003"),
        dict(Op="repeat", Times=4), jump, dict(Op="board", LED=1), end,
        end, dict(Op="board", LED=4),
    ])
    wait_for(lambda s: s["Step"] > 50)
    assert lab("board")["LEDRead"] == 2
    drive("high")
    finished()
    assert lab("board")["LEDRead"] == 4
    print("按键松开条件, 内外层循环与分支跳出通过")

    # 一个脚先后出现的两种电平不可同时命中. 这一步也检查第八个条件.
    low = dict(Mode="low", Pin="P003")
    tests = [high, released, dict(Mode="above", Pin="P000", Threshold=0)] + [released] * 4 + [low]
    lab("arm", Trigger="start", Actions=[dict(Op="waitUntil", Mode="all", Conditions=tests)])
    wait_for(lambda s: s.get("Wait", {}).get("Matched") == 0x7f)
    drive("low")
    wait_for(lambda s: s.get("Wait", {}).get("Matched") == 0xfe)
    lab("disarm")
    lab("arm", Trigger="start", Actions=[
        dict(Op="waitUntil", Mode="any", Conditions=[high, dict(Mode="ttl", RXPin="P100")]),
        dict(Op="board", LED=2),
    ])
    drive("high")
    finished()
    assert lab("board")["LEDRead"] == 2
    print("八条件状态刷新和任一满足通过")


if __name__ == "__main__":
    before = lab("board")
    assert not before["Buzzer"] and not before["Keys"] and not lab("rule")["Kind"]
    assert all(run("gpio", "get", pin)["Mode"] == "input" for pin in ("P003", "P407"))
    free = run("memory")["FreeBytes"]
    try:
        invalid_packets()
        verify()
    finally:
        lab("disarm")
        lab("board", LED=before["LED"], BeepMS=0)
        drive("input")
    assert run("memory")["FreeBytes"] == free
