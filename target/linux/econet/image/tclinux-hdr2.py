#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""
Build the 0x118-byte little-endian "HDR2" image used by Nokia EN7528
bootloaders (G-1425 family, G-2425G).

Derived from dtechterminal/g2425g-openwrt
(target/linux/econet/image/tclinux-hdr2.py, GPL-2.0).

Layout (all u32 little-endian, every other byte zero):
  0x00  magic "HDR2"
  0x04  header length (0x118)
  0x08  total length = 0x118 + kernel + rootfs + trailer
  0x0c  CRC-32/JAMCRC (~crc32) of image[0x118:total]
  0x10  version string, NUL padded (max 31 chars)
  0x50  kernel length
  0x54  rootfs length
  0x7c  load / decompress address
  0x9c  trailer length

Output = header | kernel | rootfs | trailer (no padding).
"""

import argparse
import struct
import sys
import zlib

HDR_LEN = 0x118
MAGIC = b"HDR2"


def read(path):
    if not path:
        return b""
    with open(path, "rb") as f:
        return f.read()


def build(kernel, rootfs=b"", trailer=b"", version="", loadaddr=0x80002000,
          max_kernel=0):
    if max_kernel and len(kernel) > max_kernel:
        raise ValueError(
            "kernel too large: 0x%x > max 0x%x" % (len(kernel), max_kernel))
    ver = version.encode("ascii")
    if len(ver) > 31:
        raise ValueError("version string longer than 31 bytes")
    payload = kernel + rootfs + trailer
    total = HDR_LEN + len(payload)

    hdr = bytearray(HDR_LEN)
    struct.pack_into("<4sIII", hdr, 0x00, MAGIC, HDR_LEN, total,
                     (~zlib.crc32(payload)) & 0xFFFFFFFF)
    hdr[0x10:0x10 + len(ver)] = ver
    struct.pack_into("<II", hdr, 0x50, len(kernel), len(rootfs))
    struct.pack_into("<I", hdr, 0x7C, loadaddr)
    struct.pack_into("<I", hdr, 0x9C, len(trailer))
    return bytes(hdr) + payload


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--rootfs", default="")
    ap.add_argument("--trailer", default="")
    ap.add_argument("--version", default="OpenWrt")
    ap.add_argument("--loadaddr", type=lambda s: int(s, 0),
                    default=0x80002000)
    ap.add_argument("--max-kernel", type=lambda s: int(s, 0), default=0)
    ap.add_argument("--output", required=True)
    args = ap.parse_args()

    try:
        image = build(read(args.kernel), read(args.rootfs), read(args.trailer),
                      args.version, args.loadaddr, args.max_kernel)
    except ValueError as e:
        sys.exit("error: %s" % e)
    with open(args.output, "wb") as f:
        f.write(image)
    print("HDR2: %d bytes (kernel %d, rootfs %d, trailer %d)" %
          (len(image), len(read(args.kernel)), len(read(args.rootfs)),
           len(read(args.trailer))))


if __name__ == "__main__":
    main()
