# ImmortalWrt 25.12 Nokia G-1425-MB port notes

Branch: `g1425mb/immortalwrt-25.12-port` (WIP, pushed; ff-only merged
into `g1425mb/immortalwrt-25.12`)
Base: ImmortalWrt `v25.12.2` (`4fc16f2`), kernel 6.12.103
Target: `econet/en7528`, device `nokia_g1425-mb-single-a`
Tag: `g1425mb-immortalwrt-25.12-prehw-20261216` (pre-hardware-verification)

The device support, packages and kernel patches are ported from the
OpenWrt 25.12 WIP branch `g1425mb/openwrt-25.12-port2`. That branch adds
the Airoha EN7528 pinctrl driver, the Airoha watchdog and the full
Nokia G-1425-MB userspace. No image was flashed and no hardware was
tested.

## 1. Porting method

The OpenWrt device support was applied as a source patch to the
ImmortalWrt tree. Shared upstream files that ImmortalWrt already
carries (target Makefile, image Makefile, tclinux-trx.sh, en75_bmt.c,
en751221.mk) were merged with the OpenWrt port changes; ImmortalWrt's
own versions of the pre-existing econet patches (`300`, `301`, `310`,
`901`, `902`) were kept untouched.

The inherited Airoha pinctrl/watchdog work is identical to OpenWrt:

- `103-pinctrl-core-add-pinfunction-api.patch` adds the 6.18
  `pinmux_generic_add_pinfunction()` helper on top of 6.12's embedded
  `struct function_desc`.
- `104-pinctrl-airoha-add-en7528-support.patch` adds the full upstream
  `drivers/pinctrl/airoha` common driver and the EN7528 variant, with
  three 6.12 API adaptations (embedded `desc->func`, int-returning
  `gpio_chip.set`, `PIN_CONFIG_OUTPUT` instead of `PIN_CONFIG_LEVEL`).
- `920-watchdog-airoha-add-driver.patch` adds
  `drivers/watchdog/airoha_wdt.c` and wires it into Kconfig/Makefile
  with the ECONET dependency. The imported source includes the
  max_timeout clamp for the 500/540 MHz EN7528 SCU bus clock.

`target/linux/econet/en7528/config-6.12` enables
`CONFIG_PINCTRL_AIROHA`, `CONFIG_PINCTRL_AIROHA_EN7528` and
`CONFIG_AIROHA_WATCHDOG`.

## 2. ImmortalWrt-specific differences

- ImmortalWrt v25.12.2 uses kernel 6.12.103, not 6.12.121. The OpenWrt
  kernel patches apply cleanly to 6.12.103; no patch was rewritten.
- `93-g1425mb-apk-feeds` now points at the ImmortalWrt v25.12.2
  `downloads.immortalwrt.org` package repositories instead of the
  OpenWrt snapshot URLs.
- ImmortalWrt's own `en751221` profile defaults, feed pins and procd
  package version are preserved. The procd watchdog patch is added
  under `package/system/procd/patches/` and applies to the ImmortalWrt
  procd source.
- Kernel 6.12.103 has the older `void gpiod_set_raw_value_cansleep()`
  API (6.12.121 changed it to return `int`). The imported
  `g1425mb-gpon-onu` laser code no longer assigns its return value; it
  checks the TXDIS pin state directly, so the source builds on both
  6.12.103 and 6.12.121.
- ImmortalWrt's `luci-base` package owns `/www/index.html`, while the
  OpenWrt econet base-files landing page also installed it. The
  duplicate landing page was dropped from
  `target/linux/econet/base-files/www/index.html` for ImmortalWrt;
  LuCI provides the web entry point. Without this, apk fails
  `package/install` with an overwrite error.
- ImmortalWrt's `VERSION_DIST-REVISION` string is 31 characters and
  `tclinux-trx.sh` counts the trailing newline, so the TRX version
  check rejected it. `target/linux/econet/image/Makefile` now defines
  `TRX_VERSION` truncated to 30 characters for the TRX header; the
  full version remains in the image metadata and manifest.
- No private firmware/calibration blobs are committed. The four blob
  paths stay gitignored.

## 3. Sandbox build overrides (not committed)

As with the OpenWrt 25.12 tree, the sandbox cannot reach the official
source hosts. Local-only overrides were used and reverted before the
commit:

- kernel 6.12.103 was repacked from the GitHub `gregkh/linux`
  `v6.12.103` archive into `dl/linux-6.12.103.tar.xz`, with a local
  hash in `target/linux/generic/kernel-6.12`. The sandbox repack
  initially prefixed 62 symlink targets with the archive directory
  name; those symlink targets were fixed in the build tree so the DTBs
  could be compiled. The committed branch expects the official
  `dl/linux-6.12.103.tar.xz` and its original hash.
- the toolchain was built as GCC 15.3.0 / musl 1.2.6 by temporarily
  using the 6.18 tree's `toolchain/gcc` and `toolchain/musl` sources
  and config. The ImmortalWrt default is GCC 14.3.0 / musl 1.2.5;
  the committed branch keeps the ImmortalWrt defaults.
- host tool source versions/patches were taken from the 6.18/OpenWrt
  build cache (`tools/gnulib`, `tools/lzma`, `tools/erofs-utils`,
  `tools/fakeroot`, `tools/firmware-utils`, `tools/mkimage`,
  `tools/make-ext4fs`, `tools/elfutils`).
- ImmortalWrt's base package commits are not present in the OpenWrt
  `dl` cache. For the sandbox build only,
  `package/libs/*`, `package/network/config/*`,
  `package/network/services/*`, `package/network/ipv6/*`,
  `package/network/utils/*`, `package/system/*` and
  `package/kernel/mac80211` were temporarily replaced with the
  corresponding OpenWrt 25.12 package versions (mac80211 6.18.67
  instead of ImmortalWrt 6.18.39). These replacements are not part of
  the committed branch.
- `package/system/openwrt-keyring`: the cached keyring source only
  contains `openwrt-snapshots.pem`; a local copy named
  `openwrt-25.12.pem` was placed in the build dir so the OpenWrt 25.12
  install rule could finish.

The committed branch does not contain these overrides and is intended
for a build host with normal access to the official mirrors.

## 4. Build result

Kernel 6.12.103 compiled successfully (`vmlinux` and
`arch/mips/boot/vmlinuz.bin`). The final kernel `.config` contains
`CONFIG_PCIE_MEDIATEK=y`, `CONFIG_PINCTRL_AIROHA=y`,
`CONFIG_PINCTRL_AIROHA_EN7528=y` and `CONFIG_AIROHA_WATCHDOG=y`.
`System.map` contains `pcie_retrain_link`,
`pinmux_generic_add_pinfunction`, `airoha_pinctrl_probe`,
`airoha_pinmux_set_mux` and `airoha_wdt_probe`; the `vmlinux` string
table contains `link retrained, speed %s` and
`failed to retrain port`.

`make world -j24` completed with `rc=0` on 2026-12-16: toolchain,
kernel, all selected packages, package/install, image generation and
checksums finished. Log:
`/tmp/opencode/immortalwrt-25.12-world.log`.

Final single-A artifacts (2026-12-16, local private build):

```text
kernel.bin (3429299)
  68866a1c9a06011b29919ccf8f54a2cbfb257ce2f00e75d826d5d12133e45fde
squashfs-slot_a_install.bin (12451840)
  07921b371adbc1cd19d0f5e351fa14d88963bed1f837a8de15e8d6438ec871c6
squashfs-sysupgrade.bin (10332449)
  9cbd5db94f9e3539271e5178f9b5ecdf8b5cb878a9528bdf8d4b842eddf1352f
squashfs-ubi.bin (8126464)
  5afb0f544e09ffd6197fa4f842b315a7153e7d7495d8d70b340d68ee04986625
manifest (6472)
  164fc35e4a4ee74f2324e212acdbdee1875af131294571cbfc6c4150c27d53f2
```

The single-A kernel image starts with `HDR3`; the UBI image is a valid
8 MiB `UBI#` volume. The manifest contains the `g1425mb-*`,
`en75xx-*` and `kmod-g1425mb-*` packages. **This local build contains
private per-unit blobs**: `root-econet/lib/firmware/airoha-voice/` has
`DXS_FW.bin` (20168 bytes) and `DXS_BBD_IBB12.bin` (498 bytes);
`root-econet/etc/wifi_cal/` has `2g.bin` (512 bytes) and `5g.bin`
(1536 bytes). The same files are present in the squashfs inside
`squashfs-ubi.bin` and `squashfs-sysupgrade.bin`, and
`slot_a_install.bin` is the HDR3 kernel plus that same `ubi.bin`.
The blobs are never committed. **Do not redistribute this image.**

Sandbox note: the local build used the OpenWrt 25.12 `firewall4`
package without ImmortalWrt's `001-firewall4-add-support-for-fullcone-nat.patch`,
because that patch does not apply to the source version reachable in
this sandbox. The committed branch still carries the ImmortalWrt
package; only this local image lacks the fullcone firewall extension.

## 4a. PCIe Gen2 retrain

`041-pci-mediatek-add-en7528.patch` includes the Gen2 retrain quirk.
6.12 already provides `pcie_retrain_link()` and the `rwsem_read` guard,
so the 6.18 `MTK_PCIE_RETRAIN` path is applied here as well. The patch
also relaxes the `PCIE_MEDIATEK` Kconfig dependency to `ECONET`; without
that 6.12 `oldconfig` drops the host driver. `pcie-mediatek.o` contains
the retrain strings and a call relocation from `mtk_pcie_probe` to
`pcie_retrain_link`; `vmlinux`/`System.map` confirm the link. Runtime
Gen1/Gen2 speed remains to be measured on hardware.

## 5. Remaining hardware validation

None of the following was exercised: booting, NAND/BMT, Ethernet,
PCIe/WiFi, USB, GPIO LEDs/buttons, PCM/voice, watchdog reset. The
image is a compile-verified artifact only.
