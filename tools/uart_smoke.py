"""复位并检查串口协议. --upgrade 改写暂存区和 APP, --debug 另接 SWD 检查寄存器."""
import argparse
from pathlib import Path
import struct
import subprocess
import time

from upgrade import BEGIN, BLOCK, DATA, ENTER, INFO, INSTALL, PORT, RUN, Device, frame

ROOT = Path(__file__).resolve().parents[1]


def check_protocol(dev, image):
    info = dev.wait()
    assert info["mode"] == "app" and info["tag"] == image[236:252].hex(), info
    for i in range(100):
        packet = frame(INFO, i)
        assert dev.exchange(packet)[0] == 0
    bad = packet[:-1] + bytes([packet[-1] ^ 1])
    assert dev.exchange(bad) == b"\x01"
    assert dev.exchange(frame(INSTALL)) == b"\x03"
    print("PASS 100 INFO, bad CRC, out-of-order INSTALL", flush=True)


def check_upgrade(dev, image):
    changed = bytearray(image)
    changed[-1] ^= 1
    dev.command(BEGIN, payload=struct.pack("<I", len(changed)))
    assert dev.exchange(frame(DATA, 1, changed[BLOCK:2 * BLOCK])) == b"\x03"
    dev.command(DATA, 0, changed[:BLOCK])
    for i in range(0, len(changed), BLOCK):
        dev.command(DATA, i // BLOCK, changed[i:i + BLOCK])
    dev.command(INSTALL)
    info = dev.wait()
    assert info["mode"] == "app" and info["result"] == 2 and info["tag"] == image[236:252].hex(), info
    dev.command(ENTER)
    assert dev.wait()["mode"] == "bootloader"
    assert dev.install(image)["mode"] == "app"
    print("PASS block order, duplicate ACK, CMAC rejection, serial recovery", flush=True)


def check_debug():
    server = subprocess.Popen([
        "openocd", "-f", "openocd/probe.cfg", "-f", "openocd/ra2l1.cfg",
        "-c", "init"], cwd=ROOT)
    try:
        time.sleep(0.5)
        if server.poll() is not None:
            raise RuntimeError("OpenOCD 启动失败")
        subprocess.run(["gdb-multiarch", "-q", "-batch", "build/app.elf", "-x",
                        "tools/gdb_smoke_test.gdb"], cwd=ROOT, check=True, timeout=15)
    finally:
        server.terminate()
        server.wait(timeout=5)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", nargs="?", default=PORT)
    parser.add_argument("--upgrade", action="store_true")
    parser.add_argument("--debug", action="store_true", help="需要 Debug 固件、OpenOCD 和 gdb-multiarch")
    args = parser.parse_args()
    image = (ROOT / "build/app.bin").read_bytes()
    dev = Device(args.port)
    try:
        dev.command(RUN)
        check_protocol(dev, image)
        if args.upgrade:
            check_upgrade(dev, image)
        if args.debug:
            check_debug()
    finally:
        dev.close()


if __name__ == "__main__":
    main()
