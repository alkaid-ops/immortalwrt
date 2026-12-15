#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""
Build the 0x100-byte little-endian "HDR3" image used by the Nokia
G-1425-MB / EN7528 "free bootbase" + bootram loader.

Format recovered from rea-work/bootram.elf (decompressed bootram):

  0x00  "HDR3"                     magic (HDR2/HDR4 are also accepted)
  0x04  0x00000100                 header length (bootram ignores it, but
                                   stock images carry 0x100)
  0x08  total length               bytes from slot start to end of payload
  0x0c  CRC-32/JAMCRC              standard reflected CRC-32 (poly
                                   0xEDB88320), init 0xffffffff, **no final
                                   XOR**, over image[0x100:total]
  0x10  board string               e.g. "3FE49218KJJJ02" (16 bytes max)
  0x50  kernel length              length of the LZMA stream at 0x100
  0x54  rootfs length              squashfs length, 0 for kernel-only
  0x7c  load address               0x80002000 for free bootbase
  0x90  bootloader CRC / 0x94 len  optional, copied from a stock template
  0xa0  "gbnj"                     plaintext/old-version marker checked by
                                   stock /sbin/upgrade_image (cipherdb skip)

Kernel placement:
  * kernel starts at slot+0x100
  * rootfs start = (kernel_len + 0x10100) & ~0xffff  (stock: 0x2383fe -> 0x240000)
  * for an initramfs-only image, omit the rootfs and set total = 0x100 + kernel_len

Bootram limits (observed in FUN_83fe5208 / FUN_83fbb264):
  * compressed-kernel read window ends at 0x807b0000, starting at 0x80002000
    => a practical compressed-kernel maximum around 0x6ae000; the port keeps
    0x62e000 for margin
  * decompressed kernel may use up to 0x83000004
  * total length must be <= 0x2280000 (36 MiB vendor NSB slot)

This tool never touches a device. It only writes the requested output file.
"""

import argparse
import struct
import sys
import zlib

HDR_LEN = 0x100
MAGIC = b"HDR3"
BOARD_DEFAULT = b"3FE49218KJJJ02"
SLOT_MAX = 0x2280000


def read(path):
    if not path:
        return b""
    with open(path, "rb") as f:
        return f.read()


def crc32_jam(data):
    """Standard reflected CRC-32 without the final XOR (matches bootram)."""
    return (zlib.crc32(data) & 0xFFFFFFFF) ^ 0xFFFFFFFF


def build(kernel, rootfs=b"", board=BOARD_DEFAULT, loadaddr=0x80002000,
          max_kernel=0, template=b"", rootfs_gap=0x10100):
    if not kernel:
        raise ValueError("empty kernel")
    if max_kernel and len(kernel) > max_kernel:
        raise ValueError("kernel too large: 0x%x > max 0x%x" %
                         (len(kernel), max_kernel))
    if len(board) > 16:
        raise ValueError("board string longer than 16 bytes")

    payload = kernel
    rootfs_off = 0
    if rootfs:
        rootfs_off = (len(kernel) + rootfs_gap) & ~0xFFFF
        pad = rootfs_off - HDR_LEN - len(kernel)
        if pad < 0:
            raise ValueError("rootfs offset underflows")
        payload = kernel + b"\x00" * pad + rootfs
    total = HDR_LEN + len(payload)
    if total > SLOT_MAX:
        raise ValueError("total image 0x%x exceeds slot 0x%x" %
                         (total, SLOT_MAX))

    if template:
        if len(template) < HDR_LEN:
            raise ValueError("template shorter than 0x100")
        hdr = bytearray(template[:HDR_LEN])
    else:
        hdr = bytearray(HDR_LEN)

    hdr[0x00:0x04] = MAGIC
    struct.pack_into("<I", hdr, 0x04, HDR_LEN)
    struct.pack_into("<I", hdr, 0x08, total)
    struct.pack_into("<I", hdr, 0x0C, crc32_jam(payload))
    hdr[0x10:0x20] = b"\x00" * 16
    hdr[0x10:0x10 + len(board)] = board
    struct.pack_into("<I", hdr, 0x50, len(kernel))
    struct.pack_into("<I", hdr, 0x54, len(rootfs))
    struct.pack_into("<I", hdr, 0x7C, loadaddr)
    hdr[0xA0:0xA4] = b"gbnj"

    return bytes(hdr) + payload, rootfs_off


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--rootfs", default="")
    ap.add_argument("--output", required=True)
    ap.add_argument("--board", default="3FE49218KJJJ02")
    ap.add_argument("--loadaddr", type=lambda s: int(s, 0),
                    default=0x80002000)
    ap.add_argument("--max-kernel", type=lambda s: int(s, 0), default=0)
    ap.add_argument("--template", default="",
                    help="stock 0x100-byte HDR3 header to copy board/secure fields from")
    args = ap.parse_args()

    try:
        image, rootfs_off = build(
            read(args.kernel), read(args.rootfs),
            args.board.encode("ascii"), args.loadaddr,
            args.max_kernel, read(args.template))
    except ValueError as e:
        sys.exit("error: %s" % e)
    with open(args.output, "wb") as f:
        f.write(image)
    klen = len(read(args.kernel))
    rlen = len(read(args.rootfs))
    print("HDR3: %d bytes (kernel %d, rootfs %d, rootfs_off 0x%x, crc 0x%08x)" %
          (len(image), klen, rlen, rootfs_off,
           struct.unpack_from("<I", image, 0x0C)[0]))


if __name__ == "__main__":
    main()
