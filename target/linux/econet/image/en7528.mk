TRX_ENDIAN := le

define Device/en7528_generic
  DEVICE_VENDOR := EN7528
  DEVICE_MODEL := Generic
  DEVICE_DTS := en7528_generic
endef
TARGET_DEVICES += en7528_generic

define Device/dasan_h660gm-a
  $(call Device/tclinux-ubi)
  DEVICE_VENDOR := DASAN
  DEVICE_MODEL := H660GM-A
  FACTORY_SIZE := 32m
  TRX_MODEL := Dewberry
  DEVICE_PACKAGES := kmod-usb2 kmod-mt7603 kmod-mt7615e kmod-mt7663-firmware-ap
endef

define Device/dasan_h660gm-a-airtel
  $(Device/dasan_h660gm-a)
  DEVICE_VARIANT := Airtel
  DEVICE_DTS := en7528_dasan_h660gm-a-airtel
endef
TARGET_DEVICES += dasan_h660gm-a-airtel

define Device/dasan_h660gm-a-generic
  $(Device/dasan_h660gm-a)
  DEVICE_VARIANT := Generic
  DEVICE_DTS := en7528_dasan_h660gm-a-generic
endef
TARGET_DEVICES += dasan_h660gm-a-generic

define Device/jiofiber_en7528
  $(call Device/tclinux-ubi)
  DEVICE_VENDOR := JioFiber
  FACTORY_SIZE := 40m
  TRX_LOADADDR := 0x80002000
  KERNEL := kernel-bin | append-dtb | tclinux-free-bootbase-jump | lzma | \
    kernel-trx
  DEVICE_PACKAGES := kmod-usb3 kmod-mt7603 kmod-mt7615e kmod-mt7663-firmware-ap
endef

define Device/jiofiber_jcow414
  $(Device/jiofiber_en7528)
  DEVICE_MODEL := JCOW414
  DEVICE_ALT0_VENDOR := JioFiber
  DEVICE_ALT0_MODEL := JCO4032
  DEVICE_DTS := en7528_jiofiber_jcow414
endef
TARGET_DEVICES += jiofiber_jcow414

define Device/jiofiber_jcow407
  $(Device/jiofiber_en7528)
  DEVICE_MODEL := JCOW407
  DEVICE_ALT0_VENDOR := JioFiber
  DEVICE_ALT0_MODEL := JCOW407-IN
  DEVICE_DTS := en7528_jiofiber_jcow407
endef
TARGET_DEVICES += jiofiber_jcow407

# Nokia G-1425-MB (EN7528HU, 512 MiB RAM, 256 MiB SPI-NAND,
# MT7592N + MT7613BEN). Initramfs-only bring-up image: read-only partitions,
# read-only BMT/BBT probe, no UBI auto-attach. The stock bootloader is
# EcoNet bootbase + an embedded LZMA bootram (NOT U-Boot); it accepts an
# unsigned HDR3 image after magic/length/CRC32 checks. Requires
# Build/tclinux-hdr3.
define Device/nokia_g1425-mb
  DEVICE_VENDOR := Nokia
  DEVICE_MODEL := G-1425-MB
  DEVICE_DTS := en7528_nokia_g1425-mb
  TRX_LOADADDR := 0x80002000
  HDR3_BOARD := 3FE49218KJJJ02
  # Wrapper sanity cap; the binding check is check-size $(KERNEL_SIZE) below
  # (7480k decompression buffer). 0x62e000 left only 19 KB over the current
  # 0x629560 stream and breaks on the next DTS/watchdog change.
  HDR3_MAX_KERNEL := 0x760000
  KERNEL_INITRAMFS := kernel-bin | append-dtb | tclinux-free-bootbase-jump | \
    check-size $$(KERNEL_SIZE) | lzma-no-dict -lc3 -lp0 -pb2 | tclinux-hdr3
  # wpad/hostapd are left out for the first compressed-size-limited trial.
  DEVICE_PACKAGES := kmod-mt7603 kmod-mt7615e kmod-mt7663-firmware-ap iw \
    -wpad-basic-mbedtls -hostapd-common -ppp -ppp-mod-pppoe -firewall4 \
    -nftables -dnsmasq -odhcpd-ipv6only -odhcp6c -apk-mbedtls -ca-bundle \
    -urngd -usign -libustream-mbedtls -nand-utils -procd-ujail -procd-seccomp
endef
TARGET_DEVICES += nokia_g1425-mb





# Nokia G-1425-MB persistent slot B (2026-12-13).
#
# Kernel-only HDR3 at slot offset 0. The bootbase CRC covers only total_len,
# so the writable UBI must be a separate partition at 0x2720000. kernel_b is
# 0x420000: 4 MiB HDR3 cap plus a 128 KiB guard for the bootram
# rootfs_start=(kernel_len+0x10100)&~0xffff overread. ubi_b is 0x1840000 and
# ends exactly at the stock rootfs_slave end; reserved1 stays untouched.
#
# slot_b_install.bin = kernel HDR3 + pad to 0x420000 + UBI image. Write it at
# stock /dev/mtd15 offset 0 after erasing 227 blocks (kernel_b + ubi_b).
define Device/nokia_g1425-mb-persistent
  DEVICE_VENDOR := Nokia
  DEVICE_MODEL := G-1425-MB
  DEVICE_VARIANT := Persistent
  DEVICE_DTS := en7528_nokia_g1425-mb-persistent
  TRX_LOADADDR := 0x80002000
  HDR3_BOARD := 3FE49218KJJJ02

  # stream <= 0x3f0000 -> HDR3 total <= 0x3f0100 < 0x420000.
  HDR3_MAX_KERNEL := 0x3f0000

  KERNEL := kernel-bin | append-dtb | tclinux-free-bootbase-jump | \
    check-size $$(KERNEL_SIZE) | lzma-no-dict -lc3 -lp0 -pb2 | tclinux-hdr3
  KERNEL_INITRAMFS :=
  KERNEL_INSTALL := 1

  IMAGES := slot_b_install.bin ubi.bin sysupgrade.bin
  IMAGE/slot_b_install.bin := append-kernel | pad-to 4224k | append-ubi | \
    check-size 29056k
  IMAGE/ubi.bin := append-ubi
  IMAGE/sysupgrade.bin := sysupgrade-tar | append-metadata

  DEVICE_PACKAGES := wpad-basic-mbedtls hostapd-common dnsmasq firewall4 \
    odhcpd-ipv6only odhcp6c ppp ppp-mod-pppoe kmod-nft-offload \
    kmod-mt7603 kmod-mt7615e kmod-mt7663-firmware-ap iw \
    kmod-usb3 kmod-usb-storage kmod-fs-vfat nand-utils \
    g1425mb-boot g1425mb-wifi -ca-bundle -urngd \
    luci-ssl luci-app-package-manager luci-app-firewall \
    cgi-io liblucihttp-ucode ucode-mod-html \
    rpcd rpcd-mod-luci rpcd-mod-rrdns rpcd-mod-file rpcd-mod-ucode \
    block-mount blockd kmod-fs-ext4 kmod-fs-exfat \
    kmod-g1425mb-sif-i2c kmod-g1425mb-optics kmod-g1425mb-pon-phy \
    kmod-g1425mb-gpon-rxmon g1425mb-gpon kmod-g1425mb-omci g1425mb-omci \
    g1425mb-gpon-onu \
    g1425mb-fxs g1425mb-dxs-firmware en75xx-fxs-bench-test
endef
TARGET_DEVICES += nokia_g1425-mb-persistent

# Nokia G-1425-MB single A (2026-12-14).
#
# One contiguous OpenWrt slot at 0x80000..0x3f60000:
#   kernel_a 0x80000..0x4a0000 (4.125 MiB, 33 blocks)
#   ubi_a    0x4a0000..0x3f60000 (58.75 MiB, 470 blocks)
# The old slot-B and reserved0 regions are absorbed into ubi_a.
# config is kept read-only; stock_data/oopsfs/log/reserved2 become
# openwrt_data (0x5080000..0xeb00000, 154.5 MiB).
#
# slot_a_install.bin = kernel HDR3 + pad to 4224k + UBI image. Write at
# absolute 0x80000 after erasing 503 blocks (0x80000..0x3f60000).
define Device/nokia_g1425-mb-single-a
  DEVICE_VENDOR := Nokia
  DEVICE_MODEL := G-1425-MB
  DEVICE_VARIANT := SingleA
  # DEVICE_VARIANT is internal; the user-visible model comes from the single-A DTS model.
  DEVICE_DTS := en7528_nokia_g1425-mb-single-a
  # The single-A DTS keeps the persistent compatible so board.d/network
  # and other userspace defaults stay shared.  The image metadata must
  # therefore accept both names; platform.sh verifies the actual layout.
  SUPPORTED_DEVICES := nokia,g1425-mb-single-a nokia,g1425-mb-persistent
  TRX_LOADADDR := 0x80002000
  HDR3_BOARD := 3FE49218KJJJ02

  # stream <= 0x3f0000 -> HDR3 total <= 0x3f0100 < 0x420000.
  HDR3_MAX_KERNEL := 0x3f0000

  KERNEL := kernel-bin | append-dtb | tclinux-free-bootbase-jump | \
    check-size $$(KERNEL_SIZE) | lzma-no-dict -lc3 -lp0 -pb2 | tclinux-hdr3
  KERNEL_INITRAMFS :=
  KERNEL_INSTALL := 1

  IMAGES := slot_a_install.bin ubi.bin sysupgrade.bin
  IMAGE/slot_a_install.bin := append-kernel | pad-to 4224k | append-ubi | \
    check-size 62m
  IMAGE/ubi.bin := append-ubi
  IMAGE/sysupgrade.bin := sysupgrade-tar | append-metadata

  DEVICE_PACKAGES := wpad-basic-mbedtls hostapd-common dnsmasq firewall4 \
    odhcpd-ipv6only odhcp6c ppp ppp-mod-pppoe kmod-nft-offload \
    kmod-mt7603 kmod-mt7615e kmod-mt7663-firmware-ap iw \
    kmod-usb3 kmod-usb-storage kmod-fs-vfat nand-utils \
    g1425mb-boot g1425mb-wifi -ca-bundle -urngd \
    luci-ssl luci-app-package-manager luci-app-firewall \
    cgi-io liblucihttp-ucode ucode-mod-html \
    rpcd rpcd-mod-luci rpcd-mod-rrdns rpcd-mod-file rpcd-mod-ucode \
    block-mount blockd kmod-fs-ext4 kmod-fs-exfat \
    kmod-g1425mb-sif-i2c kmod-g1425mb-optics kmod-g1425mb-pon-phy \
    kmod-g1425mb-gpon-rxmon g1425mb-gpon kmod-g1425mb-omci g1425mb-omci \
    g1425mb-gpon-onu \
    g1425mb-fxs g1425mb-dxs-firmware en75xx-fxs-bench-test \
    asterisk asterisk-pjsip asterisk-res-rtp-asterisk \
    asterisk-codec-ulaw asterisk-codec-alaw asterisk-bridge-simple \
    asterisk-res-timing-timerfd asterisk-chan-en75xx g1425mb-voip \
    g1425mb-leds
endef
TARGET_DEVICES += nokia_g1425-mb-single-a
