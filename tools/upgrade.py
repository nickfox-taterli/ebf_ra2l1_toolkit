"""SCI1 用 2M 8N1, 无线用 --host IP. 安装已打包的 APP 不需要开发密钥."""
import argparse
import getpass
import os
import sys
from pathlib import Path
import socket
import struct
import time
import zlib

# 命令行和导入 Device 的实板脚本共用这个选择, 显式传入的串口优先.
PORT = os.environ.get("RA2L1_PORT") or "/dev/serial/by-id/usb-1a86_USB_Serial-if00-port0"
INFO, ENTER, BEGIN, DATA, INSTALL, RUN, WIFI = range(1, 8)
ESP_INFO, ESP_READ, ESP_WRITE, ESP_ERASE, WIFI_OFF, WIFI_JOIN = range(8, 14)
BLOCK = 2048
PAGE = 256
SECTOR = 4096
HEADER = struct.Struct("<2sBBBHH")
SYNC = b"\x5a\xa5"


def frame(cmd, seq=0, payload=b""):
    data = HEADER.pack(SYNC, 1, 1, cmd, seq, len(payload)) + payload
    return data + struct.pack("<I", zlib.crc32(data))


class DeviceError(Exception):
    pass


def locate(host):
    """用与工作台相同的 UDP 问句唤醒空闲监听. 多块板时不猜升级目标."""
    auto = host == "auto"
    target = "255.255.255.255" if auto else socket.gethostbyname(host)
    found = set()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        for _ in range(3 if auto else 1):
            sock.sendto(b"RA2L1 FIND 1", (target, 8267))
            end = time.monotonic() + 0.45
            while time.monotonic() < end:
                sock.settimeout(max(0.001, end - time.monotonic()))
                try:
                    data, (ip, port) = sock.recvfrom(64)
                except socket.timeout:
                    break
                if port == 8267 and data == b"RA2L1 APP 1 8266" and (auto or ip == target):
                    found.add(ip)
                    if not auto:
                        return ip
    if not auto:
        return target
    if not found:
        raise DeviceError("未发现设备, 请检查 WiFi 或用 --host 指定板子 IP")
    if len(found) > 1:
        raise DeviceError("发现多块板子, 请用 --host 指定其中一块: " + ", ".join(sorted(found)))
    return found.pop()


def image_version(image):
    # 本机先排除误选的 ELF, Bootloader 或残缺镜像. 最终认证由板上的 Bootloader 做.
    if not 256 < len(image) <= 0x3a000 or len(image) % 4:
        raise ValueError("APP 大小错误, 请使用构建出的 app.bin")
    magic, fmt, flags, board, version, base, size = struct.unpack_from("<4sHHIIII", image, 192)
    if ((magic, fmt, flags, board, base, size) != (b"R2A1", 1, 0, 0x2a11ab01, 0x6000, len(image))
            or image[252:256] != b"CMIT"):
        raise ValueError("APP 头不匹配, 请使用本板打包好的 app.bin")
    return version


class Device:
    def __init__(self, port=PORT, host=None, exclusive=None):
        self.host = host
        if host:
            self.io = socket.create_connection((host, 8266), timeout=5)
        else:
            import serial
            self.io = serial.Serial(port, 2_000_000, timeout=0.1, write_timeout=2, exclusive=exclusive)
            self.io.reset_input_buffer()

    def close(self):
        self.io.close()

    def read(self, n, end):
        buf = bytearray()
        while len(buf) < n:
            remaining = end - time.monotonic()
            if remaining <= 0:
                raise TimeoutError("no response")
            if self.host:
                self.io.settimeout(remaining)
                data = self.io.recv(n - len(buf))
                if not data:
                    raise ConnectionError("TCP disconnected")
            else:
                data = self.io.read(n - len(buf))
            buf.extend(data)
        return bytes(buf)

    def exchange(self, packet, timeout=2):
        if self.host:
            self.io.sendall(packet)
        else:
            self.io.write(packet)
        end = time.monotonic() + timeout
        while True:
            while self.read(1, end) != SYNC[:1]:
                pass
            if self.read(1, end) != SYNC[1:]:
                continue
            head = SYNC + self.read(HEADER.size - 2, end)
            _, ver, mod, cmd, seq, n = HEADER.unpack(head)
            if (ver, mod) != (1, 1) or not 1 <= n <= 2048:
                continue
            body = self.read(n, end)
            crc, = struct.unpack("<I", self.read(4, end))
            if crc == zlib.crc32(head + body) and cmd == packet[4] | 0x80 and head[5:7] == packet[5:7]:
                return body

    def command(self, cmd, seq=0, payload=b"", timeout=2):
        packet = frame(cmd, seq, payload)
        for attempt in range(3):
            try:
                body = self.exchange(packet, timeout)
            except TimeoutError:
                if attempt == 2 or cmd != DATA:
                    raise
                continue
            if body[0] == 1 and cmd == DATA and attempt < 2:
                continue
            if body[0]:
                raise DeviceError(f"cmd={cmd}, seq={seq}, status={body[0]}")
            return body[1:]

    def info(self, timeout=1):
        data = self.command(INFO, timeout=timeout)
        role, result, version, size, tag = struct.unpack("<BBII16s", data)
        return dict(mode=("bootloader", "app")[role], result=result, version=version,
                    size=size, tag=tag.hex())

    def wait(self, seconds=35):
        end = time.monotonic() + seconds
        if self.host:
            self.close()
        time.sleep(1 if self.host else 0.2)
        while time.monotonic() < end:
            try:
                if self.host:
                    self.io = socket.create_connection((self.host, 8266), timeout=1)
                return self.info(2 if self.host else 0.4)
            except OSError:
                if self.host:
                    self.close()
                    time.sleep(0.5)
        raise TimeoutError("device did not restart")

    def stage(self, image, progress=False):
        image_version(image)
        self.command(BEGIN, payload=struct.pack("<I", len(image)))
        for i in range(0, len(image), BLOCK):
            self.command(DATA, i // BLOCK, image[i:i + BLOCK])
            if progress and (i + BLOCK >= len(image) or (i // BLOCK + 1) % 8 == 0):
                print(f"暂存 {min(i + BLOCK, len(image))} / {len(image)} B", file=sys.stderr)

    def install(self, image, progress=False):
        self.stage(image, progress)
        self.command(INSTALL)
        if progress:
            print("等待 Bootloader 安装、复位并核对 APP…", file=sys.stderr)
        info = self.wait()
        if (info["mode"] != "app" or info["result"] != 1 or info["size"] != len(image)
                or info["version"] != image_version(image) or info["tag"] != image[236:252].hex()):
            raise DeviceError(f"安装结果或新镜像核对失败, {info}")
        return info

    def esp_info(self):
        data = self.command(ESP_INFO, timeout=20)
        state, ip, size, listening, ssid = struct.unpack("<B4sIB32s", data)
        return dict(state=state, ip=socket.inet_ntoa(ip), user_data=size,
                    listening=bool(listening), ssid=ssid.rstrip(b"\0").decode(errors="replace"))

    def join(self, ssid, password):
        name, password = ssid.encode(), password.encode()
        if not 0 < len(name) <= 32 or len(password) > 64:
            raise ValueError("SSID 或密码过长, 或 SSID 为空")
        self.command(WIFI_JOIN, payload=bytes([len(name)]) + name + password, timeout=65)
        return self.esp_info()

    def esp_flash(self, op, offset, size, data=None):
        if offset < 0 or size <= 0 or offset + size > self.esp_info()["user_data"]:
            raise ValueError("超出 ESP user_data 范围")
        if op == ESP_ERASE:
            if offset % SECTOR or size % SECTOR:
                raise ValueError("按 4096 字节对齐擦除")
            for pos in range(offset, offset + size, SECTOR):
                self.command(op, payload=struct.pack("<I", pos), timeout=5)
            return
        result = bytearray()
        for i in range(0, size, PAGE):
            length = min(PAGE, size - i)
            addr = struct.pack("<I", offset + i)
            if op == ESP_WRITE:
                self.command(op, payload=addr + data[i:i + length], timeout=5)
            block = self.command(ESP_READ, payload=addr + struct.pack("<H", length), timeout=5)
            if len(block) != length or (op == ESP_WRITE and block != data[i:i + length]):
                raise DeviceError(f"user_data 回读校验失败, 偏移 {offset + i:#x}")
            result.extend(block)
        return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--port", default=PORT)
    group.add_argument("--host", help="ESP8266 IP 或 auto 自动发现, 支持 info 和 install")
    sub = parser.add_subparsers(dest="action", required=True)
    for action, help_text in {
        "info": "查询当前固件", "enter": "进入串口救援", "run": "复位运行 APP",
        "wifi": "打开 120 秒无线升级窗口", "wifi-off": "关闭无线升级",
        "esp-info": "查询热点, IP, 监听状态和 user_data 容量",
    }.items():
        sub.add_parser(action, help=help_text)
    join = sub.add_parser("wifi-join", help="串口配网并让模组记住热点, 密码交互输入")
    join.add_argument("ssid")
    install = sub.add_parser("install", help="升级并复位, 核对新 APP 的认证标签")
    install.add_argument("file", type=Path, nargs="?", default=Path(__file__).resolve().parents[1] / "build/app.bin")
    for action, help_text in [("esp-read", "读到文件"), ("esp-write", "写入文件并回读, 不自动擦除"),
                              ("esp-erase", "按 4 KiB 擦除")]:
        cmd = sub.add_parser(action, help="ESP user_data " + help_text)
        cmd.add_argument("offset", type=lambda x: int(x, 0), help="分区内字节偏移")
        if action != "esp-write":
            cmd.add_argument("size", type=lambda x: int(x, 0), help="字节数")
        if action != "esp-erase":
            cmd.add_argument("file", type=Path)
    args = parser.parse_args()
    action = args.action
    if args.host and action not in ("info", "install"):
        parser.error("这个操作仅支持串口")
    if action == "install":
        image = args.file.read_bytes()
        version = image_version(image)
    host = locate(args.host) if args.host else None
    # 和 Go 工具共享串口文件锁, 避免网页轮询拿走升级应答.
    dev = Device(args.port, host, exclusive=True if action == "install" else None)
    try:
        if action == "install":
            before = dev.info()
            print(f"升级 {host or args.port} ({before['mode']}) 到 APP v{version}, {len(image)} B",
                  file=sys.stderr)
            print(dev.install(image, progress=True))
        elif action == "info":
            print(dev.info())
        elif action in ("wifi", "wifi-off", "esp-info"):
            if action != "esp-info":
                dev.command(WIFI if action == "wifi" else WIFI_OFF, timeout=15)
            print(dev.esp_info())
        elif action == "wifi-join":
            print(dev.join(args.ssid, getpass.getpass("Wi-Fi 密码 ")))
        elif action == "esp-read":
            args.file.write_bytes(dev.esp_flash(ESP_READ, args.offset, args.size))
        elif action == "esp-write":
            data = args.file.read_bytes()
            dev.esp_flash(ESP_WRITE, args.offset, len(data), data)
        elif action == "esp-erase":
            dev.esp_flash(ESP_ERASE, args.offset, args.size)
        else:
            dev.command(ENTER if action == "enter" else RUN)
            print(dev.wait())
    finally:
        dev.close()


if __name__ == "__main__":
    try:
        main()
    except (OSError, DeviceError, ValueError) as error:
        sys.exit(f"操作失败, {error}")
