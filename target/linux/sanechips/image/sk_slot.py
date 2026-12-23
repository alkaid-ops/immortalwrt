#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
#
# Skyworth SK-D743S / ZXIC ZX279128S U-Boot kernel slot tool.
#
# Stock U-Boot 2013.04 scans kernel0 (0x200000) and kernel1 (0x2200000) in
# 128 KiB steps.  A valid slot consists of a 0x1e0-byte vendor header followed
# by a standard Legacy uImage:
#
#   0x000  magic       4 x LE32: 0x99999999 0x44444444 0x55555555 0xaaaaaaaa
#   0x024  version     8-byte NUL-padded string (stock: V1.0.0 / V1.1.0)
#   0x054  total_len   LE32: 0x1e0 + len(uImage)
#   0x058  uimage_len  LE32: len(uImage), including its 0x40-byte uImage header
#   0x05c  uimage_off  LE32: 0x1e0
#   0x060  uimage_crc  LE32: zlib.crc32(uImage header + payload)
#   0x064  status      LE32: 0 (non-zero makes U-Boot report slot status 8)
#   0x068  total_len2  LE32: same as 0x54
#   0x118  hdr_crc     LE32: zlib.crc32(header[0x14:0x118]) (260 bytes)
#   0x11c  timestamp   14 ASCII digits YYYYMMDDHHMMSS + NUL padding to 16 bytes
#   0x12c  flags       0; 0x130/0x134 = 0xffffffff; 0x138 = 0x10000000
#
# U-Boot accepts a slot only when the header magic, 0x118 CRC and 0x060 CRC
# over the uImage all match.  The remaining bytes in the stock header are
# copied verbatim from the stock kernel1 (V1.1.0) header template; they are
# either outside the fields U-Boot tests or are fixed stock partition/pack
# metadata (0x70..0x94 partition table, 0x98.. pack strings).
#
# The script has no dependency besides Python 3's standard library and does
# not touch any device.

import argparse
import base64
import binascii
import datetime
import pathlib
import struct
import sys
import zlib

SLOT_MAGIC = struct.pack("<4I", 0x99999999, 0x44444444, 0x55555555, 0xAAAAAAAA)
SLOT_HDR_SIZE = 0x1E0
UIMAGE_HDR_SIZE = 0x40
UIMAGE_MAGIC = b"\x27\x05\x19\x56"
SLOT_SIZE = 0x1000000  # 16 MiB kernel0 partition (tail half is rootfs_data)

# Stock kernel1 (V1.1.0, mtd6.bin[0:0x1e0]) header template.  Dynamic fields
# (version, lengths, CRCs, timestamp) are always overwritten by pack().
_TEMPLATE_B64 = (
    "mZmZmURERERVVVVVqqqqqgAAAAAAAAAAAAAAAAAAAAAAAAAAVjEuMS4wAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAABAAAAUPw1AXD6NQHgAQAAdMLjEAAAAABQ/DUBAAAAAAAA"
    "IAAAAAACAAAgAgAAAAAAACACAAAAAgAAIAQAAAAAAAAAAAAAAABaWElDIDFHUE9OIFVOSSAyMDc0"
    "MjEgQ00gT1NHSQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAEAAAAAAQAAAH+puNsy"
    "MDIzMTIwMTE4MDUyMQAAAAAAAP//////////AAAAEP//AQBWMS4wAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAADFHUE9OAAAAAAAAAAAAAAAVViRWWlgwMQMwAAAA4AACQ01DVjEuMC4wMDEAAAAA"
    "AP//////////////////////////////////////////////////////////////////////////"
    "////////////////////////////////"
)
TEMPLATE = base64.b64decode(_TEMPLATE_B64)
assert len(TEMPLATE) == SLOT_HDR_SIZE
assert TEMPLATE[:16] == SLOT_MAGIC


def crc32(data: bytes) -> int:
    return zlib.crc32(data) & 0xFFFFFFFF


def parse_uimage(data: bytes) -> dict:
    """Validate a Legacy uImage and return its decoded fields."""
    if len(data) < UIMAGE_HDR_SIZE:
        raise ValueError("uImage too short")
    if data[:4] != UIMAGE_MAGIC:
        raise ValueError("uImage magic is not 0x27051956")
    hcrc, ts, size, load, entry, dcrc = struct.unpack(">IIIIII", data[4:28])
    os_, arch, image_type, comp = data[28:32]
    name = data[32:64].split(b"\0", 1)[0].decode("latin1", "replace")
    if size > len(data) - UIMAGE_HDR_SIZE:
        raise ValueError(
            f"uImage payload truncated: header says {size}, file has "
            f"{len(data) - UIMAGE_HDR_SIZE}"
        )
    # U-Boot validates the header CRC with the header-crc field set to 0.
    calc_hcrc = crc32(data[:4] + b"\0\0\0\0" + data[8:UIMAGE_HDR_SIZE])
    if calc_hcrc != hcrc:
        raise ValueError(f"uImage header CRC mismatch: {calc_hcrc:#010x} != {hcrc:#010x}")
    payload = data[UIMAGE_HDR_SIZE:UIMAGE_HDR_SIZE + size]
    calc_dcrc = crc32(payload)
    if calc_dcrc != dcrc:
        raise ValueError(f"uImage data CRC mismatch: {calc_dcrc:#010x} != {dcrc:#010x}")
    if comp != 0:
        raise ValueError(f"uImage compression must be 0 (none), got {comp}")
    if arch != 2 or os_ != 5 or image_type != 2:
        raise ValueError(
            f"unexpected uImage os/arch/type {os_}/{arch}/{image_type}; expected Linux ARM kernel"
        )
    return {
        "header_crc": hcrc,
        "timestamp": ts,
        "data_size": size,
        "load": load,
        "entry": entry,
        "data_crc": dcrc,
        "name": name,
    }


def make_header(uimage: bytes, version: str, timestamp: str) -> bytes:
    if len(uimage) < UIMAGE_HDR_SIZE:
        raise ValueError("uImage too short")
    version_b = version.encode("ascii")
    if len(version_b) > 8:
        raise ValueError("version string must be at most 8 bytes")
    if len(timestamp) != 14 or not timestamp.isdigit():
        raise ValueError("timestamp must be 14 digits (YYYYMMDDHHMMSS)")
    total_len = SLOT_HDR_SIZE + len(uimage)
    # Stock U-Boot derives its NAND read length from 0x58 + 0x1e0 rounded up
    # to 16 bytes; enforce both the exact length and that rounded read.
    if total_len > SLOT_SIZE or ((total_len + 15) // 16) * 16 > SLOT_SIZE:
        raise ValueError(
            f"slot image of {total_len} bytes (16-byte aligned read "
            f"{((total_len + 15) // 16) * 16}) exceeds 16 MiB kernel0 slot"
        )
    h = bytearray(TEMPLATE)
    h[0x24:0x2C] = version_b.ljust(8, b"\0")
    h[0x54:0x58] = struct.pack("<I", total_len)
    h[0x58:0x5C] = struct.pack("<I", len(uimage))
    h[0x5C:0x60] = struct.pack("<I", SLOT_HDR_SIZE)
    h[0x60:0x64] = struct.pack("<I", crc32(uimage))
    h[0x64:0x68] = struct.pack("<I", 0)          # slot status: normal
    h[0x68:0x6C] = struct.pack("<I", total_len)
    h[0x118:0x11C] = b"\0\0\0\0"                # clear header CRC
    h[0x11C:0x12C] = timestamp.encode("ascii").ljust(16, b"\0")
    h[0x12C:0x130] = struct.pack("<I", 0)
    h[0x130:0x134] = struct.pack("<I", 0xFFFFFFFF)
    h[0x134:0x138] = struct.pack("<I", 0xFFFFFFFF)
    h[0x138:0x13C] = struct.pack("<I", 0x10000000)
    h[0x118:0x11C] = struct.pack("<I", crc32(bytes(h[0x14:0x118])))
    assert h[:16] == SLOT_MAGIC
    return bytes(h)


def parse_slot(data: bytes) -> dict:
    """Validate a Skyworth slot image and return summary information."""
    if len(data) < SLOT_HDR_SIZE + UIMAGE_HDR_SIZE:
        raise ValueError("slot image too short")
    h = data[:SLOT_HDR_SIZE]
    if h[:16] != SLOT_MAGIC:
        raise ValueError("slot magic mismatch")
    total_len, uimage_len, uimage_off = struct.unpack("<I", h[0x54:0x58])[0], \
        struct.unpack("<I", h[0x58:0x5C])[0], struct.unpack("<I", h[0x5C:0x60])[0]
    uimage_crc = struct.unpack("<I", h[0x60:0x64])[0]
    status = struct.unpack("<I", h[0x64:0x68])[0]
    hdr_crc = struct.unpack("<I", h[0x118:0x11C])[0]
    calc_hdr_crc = crc32(h[0x14:0x118])
    if calc_hdr_crc != hdr_crc:
        raise ValueError(f"slot header CRC mismatch: {calc_hdr_crc:#010x} != {hdr_crc:#010x}")
    if uimage_off != SLOT_HDR_SIZE:
        raise ValueError(f"uImage offset {uimage_off:#x} is not 0x1e0")
    if total_len != uimage_off + uimage_len:
        raise ValueError("slot total length does not equal 0x1e0 + uImage length")
    if len(data) != total_len:
        # Build artifacts may be padded to an erase block; accept padding only
        # when it is all 0xff, as mtd write pads the final erase block.
        if len(data) < total_len or any(b != 0xFF for b in data[total_len:]):
            raise ValueError(
                f"slot length mismatch: header {total_len}, file {len(data)}, non-0xff tail"
            )
    uimage = data[uimage_off:uimage_off + uimage_len]
    if crc32(uimage) != uimage_crc:
        raise ValueError("slot uImage CRC mismatch")
    uinfo = parse_uimage(uimage)
    version = h[0x24:0x2C].split(b"\0", 1)[0].decode("latin1", "replace")
    timestamp = h[0x11C:0x12C].split(b"\0", 1)[0].decode("latin1", "replace")
    return {
        "version": version,
        "timestamp": timestamp,
        "total_len": total_len,
        "uimage_len": uimage_len,
        "uimage_crc": uimage_crc,
        "header_crc": hdr_crc,
        "status": status,
        "uimage": uinfo,
    }


def parse_epoch(epoch: str) -> str:
    dt = datetime.datetime.fromtimestamp(int(epoch), datetime.timezone.utc)
    return dt.strftime("%Y%m%d%H%M%S")


def cmd_pack(args) -> int:
    uimage = pathlib.Path(args.uimage).read_bytes()
    parse_uimage(uimage)
    if args.timestamp:
        timestamp = args.timestamp
    elif args.epoch:
        timestamp = parse_epoch(args.epoch)
    else:
        timestamp = "19700101000000"
    header = make_header(uimage, args.version, timestamp)
    out = header + uimage
    pathlib.Path(args.output).write_bytes(out)
    info = parse_slot(out)
    print(
        f"packed {args.output}: version={info['version']} total={info['total_len']:#x} "
        f"uimage={info['uimage_len']:#x} uimage_crc={info['uimage_crc']:#010x} "
        f"header_crc={info['header_crc']:#010x} timestamp={info['timestamp']}"
    )
    return 0


def cmd_check(args) -> int:
    data = pathlib.Path(args.image).read_bytes()
    info = parse_slot(data)
    print(
        f"OK: version={info['version']} timestamp={info['timestamp']} "
        f"total={info['total_len']:#x} uimage={info['uimage_len']:#x} "
        f"uimage_crc={info['uimage_crc']:#010x} header_crc={info['header_crc']:#010x} "
        f"load={info['uimage']['load']:#x} entry={info['uimage']['entry']:#x}"
    )
    return 0


def cmd_info(args) -> int:
    data = pathlib.Path(args.image).read_bytes()
    h = data[:SLOT_HDR_SIZE]
    if h[:16] != SLOT_MAGIC:
        print("magic=invalid")
        return 1
    version = h[0x24:0x2C].split(b"\0", 1)[0].decode("latin1", "replace")
    timestamp = h[0x11C:0x12C].split(b"\0", 1)[0].decode("latin1", "replace")
    total_len = struct.unpack("<I", h[0x54:0x58])[0]
    uimage_len = struct.unpack("<I", h[0x58:0x5C])[0]
    uimage_crc = struct.unpack("<I", h[0x60:0x64])[0]
    hdr_crc = struct.unpack("<I", h[0x118:0x11C])[0]
    print(
        f"version={version}\n"
        f"timestamp={timestamp}\n"
        f"total_len={total_len:#x}\n"
        f"uimage_len={uimage_len:#x}\n"
        f"uimage_crc={uimage_crc:#010x}\n"
        f"header_crc={hdr_crc:#010x}"
    )
    return 0


def _find_bootnum(buf: bytes) -> tuple[int, int, str]:
    """Find BootImageNum=<hex> using the same boundaries as stock U-Boot.

    U-Boot searches the first 0x1000 bytes for "BootImageNum=" at offset 0 or
    immediately after a comma, then parses the following hex value with
    strtoul(..., 16).
    """
    key = b"BootImageNum="
    start = 0
    while start <= min(len(buf), 0x1000) - len(key):
        pos = buf.find(key, start, min(len(buf), 0x1000))
        if pos < 0:
            break
        if pos == 0 or buf[pos - 1] == ord(","):
            vstart = pos + len(key)
            vend = vstart
            if buf[vstart:vstart + 2] in (b"0x", b"0X"):
                vend += 2
            dstart = vend
            while vend < min(len(buf), 0x1000) and buf[vend] in b"0123456789abcdefABCDEF":
                vend += 1
            digits = buf[dstart:vend]
            if digits:
                return pos, dstart, digits.decode("ascii")
        start = pos + 1
    raise ValueError("BootImageNum key not found in first 0x1000 bytes")


def read_bootnum(data: bytes) -> int:
    _, _, digits = _find_bootnum(data)
    value = int(digits, 16)
    if value not in (0, 1):
        raise ValueError(f"BootImageNum value {value} is not 0 or 1")
    return value


def patch_bootnum(data: bytes, value: int) -> bytes:
    if value not in (0, 1):
        raise ValueError("BootImageNum must be 0 or 1")
    out = bytearray(data)
    _, dstart, digits = _find_bootnum(out)
    # Preserve the exact width so every surrounding field stays at its offset.
    replacement = ("0" * len(digits) + str(value))[-len(digits):]
    if len(digits) < 1:
        raise ValueError("empty BootImageNum value")
    out[dstart:dstart + len(digits)] = replacement.encode("ascii")
    # Verify U-Boot's own parser would read the requested value back.
    if read_bootnum(bytes(out)) != value:
        raise ValueError("failed to verify patched BootImageNum")
    return bytes(out)


def cmd_others_get(args) -> int:
    data = pathlib.Path(args.file).read_bytes()
    print(read_bootnum(data))
    return 0


def cmd_others_set(args) -> int:
    data = pathlib.Path(args.file).read_bytes()
    out = patch_bootnum(data, args.value)
    pathlib.Path(args.output).write_bytes(out)
    print(
        f"patched {args.file} -> {args.output}: "
        f"BootImageNum={read_bootnum(out)} (other bytes preserved)"
    )
    return 0


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)

    sp = sub.add_parser("pack", help="wrap a Legacy uImage in a Skyworth 0x1e0 slot header")
    sp.add_argument("--uimage", required=True)
    sp.add_argument("--output", required=True)
    sp.add_argument("--version", default="OWRT", help="slot version string (max 8 bytes; default OWRT)")
    g = sp.add_mutually_exclusive_group()
    g.add_argument("--epoch", help="Unix epoch for slot timestamp (UTC)")
    g.add_argument("--timestamp", help="14-digit YYYYMMDDHHMMSS timestamp")
    sp.set_defaults(func=cmd_pack)

    sp = sub.add_parser("check", help="validate slot header, CRCs and embedded uImage")
    sp.add_argument("image")
    sp.set_defaults(func=cmd_check)

    sp = sub.add_parser("info", help="print raw slot header fields")
    sp.add_argument("image")
    sp.set_defaults(func=cmd_info)

    sp = sub.add_parser("others-get", help="read BootImageNum from an others-partition image")
    sp.add_argument("file")
    sp.set_defaults(func=cmd_others_get)

    sp = sub.add_parser("others-set", help="patch BootImageNum in an others-partition image")
    sp.add_argument("file")
    sp.add_argument("output")
    sp.add_argument("value", type=int, choices=(0, 1))
    sp.set_defaults(func=cmd_others_set)

    args = p.parse_args()
    try:
        return args.func(args)
    except (ValueError, OSError, binascii.Error) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
