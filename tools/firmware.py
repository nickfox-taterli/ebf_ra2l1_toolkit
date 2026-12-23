"""给 APP 的 ELF 填认证头, 同时生成可直接传输的 BIN. 需要 OpenSSL 3."""
import argparse
import ctypes
import ctypes.util
import os
from pathlib import Path
import secrets
import struct
import subprocess
import tempfile

BASE = 0x6000
LIMIT = 0x40000
HEADER = 192
COMMIT = b"CMIT"
KEY = Path(__file__).resolve().parents[1] / ".keys" / "firmware.key"


def cmac(key, data):
    # 通过 OpenSSL 接口传密钥, 避免它出现在进程命令行里.
    lib = ctypes.CDLL(ctypes.util.find_library("crypto") or "libcrypto.so.3")
    mac = lib.EVP_Q_mac
    ptr, size, string = ctypes.c_void_p, ctypes.c_size_t, ctypes.c_char_p
    mac.argtypes = [ptr, string, string, string, ptr, ptr, size, ptr, size, ptr, size, ptr]
    mac.restype = ptr
    tag = ctypes.create_string_buffer(16)
    if not mac(None, b"CMAC", None, b"AES-128-CBC", None, key, len(key),
               data, len(data), tag, 16, None):
        raise RuntimeError("OpenSSL CMAC failed")
    return tag.raw


def pack(raw, key, version):
    if not 256 < len(raw) <= LIMIT - BASE or len(raw) % 4:
        raise ValueError("APP length")
    sp, pc = struct.unpack_from("<II", raw)
    if not (0x20000000 < sp <= 0x20007FF0 and sp % 8 == 0 and pc & 1
            and BASE + 256 <= pc < BASE + len(raw)):
        raise ValueError("APP vectors")
    prefix = struct.pack("<4sHHIIIII16x", b"R2A1", 1, 0, 0x2A11AB01, version, BASE,
                         len(raw), int(os.getenv("SOURCE_DATE_EPOCH", "0")))
    signed = raw[:HEADER] + prefix
    return signed + cmac(key, signed + raw[256:]) + COMMIT + raw[256:]


def check_segments(elf, image):
    # OpenOCD 按 ELF 的 LOAD 段写入. 只看 BIN 无法发现链接器附加的页对齐区.
    buf = elf.read_bytes()
    if buf[:6] != b"\x7fELF\x01\x01":
        raise ValueError("expected ELF32 little endian")
    table, = struct.unpack_from("<I", buf, 28)
    stride, count = struct.unpack_from("<HH", buf, 42)
    loaded = bytearray(b"\xff" * len(image))
    for i in range(count):
        kind, pos, _, addr, size = struct.unpack_from("<5I", buf, table + i * stride)
        if kind != 1 or not size:
            continue
        if addr < BASE or addr + size > BASE + len(image):
            raise ValueError(f"unsafe APP LOAD {addr:#x} + {size:#x}")
        loaded[addr - BASE:addr - BASE + size] = buf[pos:pos + size]
    if loaded != image:
        raise ValueError("APP LOAD differs from BIN")


def run():
    parser = argparse.ArgumentParser()
    parser.add_argument("--key", type=Path, default=KEY)
    parser.add_argument("--init", action="store_true")
    parser.add_argument("--header", type=Path)
    parser.add_argument("--elf", type=Path)
    parser.add_argument("--objcopy", default="arm-none-eabi-objcopy")
    parser.add_argument("--version", type=lambda x: int(x, 0), default=1)
    args = parser.parse_args()
    if args.init and not args.key.exists():
        args.key.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        with os.fdopen(os.open(args.key, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600), "wb") as f:
            f.write(secrets.token_bytes(16))
        print(f"生成开发密钥 {args.key}, 迁移时请单独保存")
    key = args.key.read_bytes()
    if len(key) != 16:
        raise ValueError("key must be exactly 16 bytes")
    if args.header:
        args.header.write_text("{" + ",".join(map(str, key)) + "}\n")
    if args.elf:
        with tempfile.TemporaryDirectory() as d:
            tmp = Path(d) / "raw"
            subprocess.run([args.objcopy, "-O", "binary", "--gap-fill", "0xff", args.elf, tmp], check=True)
            image = pack(tmp.read_bytes(), key, args.version)
            tmp.write_bytes(image[HEADER:256])
            subprocess.run([args.objcopy, "--update-section", f".manifest={tmp}", args.elf], check=True)
            check_segments(args.elf, image)


if __name__ == "__main__":
    run()
