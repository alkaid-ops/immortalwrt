#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""
Prepend a "free bootbase" jump stub that first arms the EcoNet hardware
watchdog (little-endian EN7528 only).

Derived from dtechterminal/g2425g-openwrt
(target/linux/econet/image/econet-wdt-jump.py, GPL-2.0).

The free-bootbase loader decompresses the image to 0x80002000 and jumps
there; the kernel must run at 0x80020000, so the stub pads to that address
(122880 bytes). Before jumping it arms timer 5 of the timer block at
0x1fbf0100 as the watchdog, because the loader disables every timer just
before it jumps.

Only use this if the kernel carries the EN7528 watchdog driver (the
G-2425G port's airoha_wdt patches). Otherwise the board will reset 30 s
after boot when the watchdog is not fed.

usage: econet-wdt-jump.py <kernel> <out>
"""

import struct
import sys

LOAD = 0x80002000
KERNEL = 0x80020000
PAD = KERNEL - LOAD               # 122880
WDT_LOAD = 0xC92A69C0             # 30 s * 112.5 MHz

STUB = [
    0x3C08BFBF,                   # lui   t0, 0xbfbf
    0x3C090000 | (WDT_LOAD >> 16),   # lui   t1, hi(WDT_LOAD)
    0x35290000 | (WDT_LOAD & 0xFFFF),  # ori   t1, t1, lo(WDT_LOAD)
    0xAD09012C,                   # sw    t1, 0x12c(t0)   timer5 load
    0x8D090100,                   # lw    t1, 0x100(t0)   timer ctl
    0x3C0A0200,                   # lui   t2, 0x0200
    0x354A0020,                   # ori   t2, t2, 0x0020
    0x012A4825,                   # or    t1, t1, t2
    0xAD090100,                   # sw    t1, 0x100(t0)   WDT + timer5 on
    0x24090001,                   # li    t1, 1
    0xAD090138,                   # sw    t1, 0x138(t0)   reload
    0x3C080000 | (KERNEL >> 16),  # lui   t0, hi(KERNEL)
    0x01000008,                   # jr    t0
    0x00000000,                   # nop   (delay slot)
]


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: econet-wdt-jump.py <kernel> <out>")
    kernel = open(sys.argv[1], "rb").read()
    stub = struct.pack("<%dI" % len(STUB), *STUB)
    stub += b"\0" * (PAD - len(stub))
    assert len(stub) == PAD
    with open(sys.argv[2], "wb") as f:
        f.write(stub + kernel)


if __name__ == "__main__":
    main()
