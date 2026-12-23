# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/image.mk

# Wrap a Legacy uImage in the Skyworth/ZXIC 0x1e0-byte kernel slot header
# accepted by the stock SK-D743S U-Boot 2013.04 (see sk_slot.py for the
# layout verified byte-for-byte against mtd3/mtd6 and U-Boot disassembly).
# Run this after "uImage none" (or "uImage-ramboot") and before check-size.
define Build/sk-slot-header
	python3 $(TOPDIR)/target/linux/sanechips/image/sk_slot.py pack \
		--uimage $@ --output $@.new --version OWRT \
		$(if $(SOURCE_DATE_EPOCH),--epoch $(SOURCE_DATE_EPOCH),)
	mv $@.new $@
endef

# cspboot only boots a kernel that starts with the 32-byte ZTE slot marker.
define Build/zte-slot-marker
	( printf '\063\063\063\063\314\314\314\314\210\210\210\210\335\335\335\335'; \
	  printf '\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377\377'; \
	  cat $@ ) > $@.new
	mv $@.new $@
endef

# The initramfs image is started from U-Boot after a TFTP download.  U-Boot
# leaves its Ethernet running, with its packet buffers at 0x41000000 and its
# free-buffer list at 0x41800000.  A kernel unpacked at 0x40008000 lands on
# top of them, and a frame that arrives during early boot makes the buffer
# manager read kernel bytes as buffer numbers: it locks up (no RX, no TX)
# and the hardware writes packet data into the kernel.  Load the initramfs
# kernel at 0x48008000 instead (AUTO_ZRELADDR unpacks it there); the RAM
# below 0x48000000 is left unused by this RAM-only system.
define Build/uImage-ramboot
	$(if $(UIMAGE_TIME),SOURCE_DATE_EPOCH="$(UIMAGE_TIME)") \
	mkimage -A $(LINUX_KARCH) -O linux -T kernel -C none \
		-a 0x48008000 -e 0x48008000 \
		-n '$(call toupper,$(LINUX_KARCH)) $(VERSION_DIST) Linux-$(LINUX_VERSION)' \
		-d $@ $@.new
	mv $@.new $@
endef

define Device/Default
  PROFILES := Default
  DEVICE_VENDOR := ZTE
  DEVICE_DTS_DIR := ../dts
  KERNEL_LOADADDR := 0x40008000
  KERNEL_ENTRY := 0x40008000
  KERNEL_NAME := zImage
  KERNEL_SIZE := 4096k
  KERNEL := kernel-bin | append-dtb | uImage none | zte-slot-marker | \
	check-size $$(KERNEL_SIZE)
  BLOCKSIZE := 128k
  PAGESIZE := 2048
  UBINIZE_OPTS := -E 5
  KERNEL_INITRAMFS := kernel-bin | append-dtb | uImage-ramboot
  KERNEL_INITRAMFS_SUFFIX := .uImage
endef

define Device/zte_zxhn-h3600
  DEVICE_MODEL := ZXHN H3600
  DEVICE_ALT0_VENDOR := ZTE
  DEVICE_ALT0_MODEL := ZXHN H1600
  DEVICE_DTS := zx279128s-zte-zxhn-h3600
  DEVICE_PACKAGES := kmod-mt7915e kmod-mt7915-firmware kmod-usb3 \
	kmod-usb-dwc3-of-simple kmod-usb-ledtrig-usbport
  IMAGES := sysupgrade.bin
  IMAGE/sysupgrade.bin := sysupgrade-tar | append-metadata
endef
TARGET_DEVICES += zte_zxhn-h3600

# Skyworth SK-D743S (ZX279128S, 512 MiB DDR4, 256 MiB W25N02KV SPI NAND).
#
# Boot format (verified from the read-only backup of kernel0/kernel1 and the
# vendor U-Boot 2013.04 disassembly): U-Boot selects kernel0 (0x200000) or
# kernel1 (0x2200000) from "BootImageNum" in the first bytes of "others",
# scans 128 KiB blocks for the slot header magic and validates header
# CRC32(0x14..0x117) (offset 0x118) and CRC32(uImage) (offset 0x60). Each
# 32 MiB slot starts with this 0x1e0-byte Skyworth/ZXIC header; the Legacy
# uImage at slot+0x1e0 is loaded to 0x40008000 (or 0x48008000 for the
# initramfs RAM-boot variant). U-Boot retries the other slot once on a
# header/uImage failure, but does NOT fall back on a kernel panic or hang.
#
# Stock U-Boot only boots the raw kernel slot (there is no UBI kernel volume),
# so phase 1 uses a self-contained initramfs slot kernel. The former 32 MiB
# kernel0 slot is split into a 16 MiB kernel0 mount point (slot header +
# uImage) and a 16 MiB rootfs_data JFFS2 partition for persistent settings.
# Both the standalone initramfs slot image (...-initramfs.uImage) and the
# "kernel" member of the sysupgrade tar contain that same slot-wrapped
# initramfs image. platform.sh keeps flashing disabled until hardware
# validation and an explicit guard file.
define Device/skyworth_sk-d743s
  DEVICE_VENDOR := Skyworth
  DEVICE_MODEL := SK-D743S
  DEVICE_DTS := zx279128s-skyworth-sk-d743s
  DEVICE_PACKAGES := kmod-mt7603 kmod-mt7615e kmod-mt7663-firmware-ap \
	kmod-usb3 kmod-usb-dwc2 kmod-usb-dwc3-of-simple kmod-sk-fxs \
	asterisk asterisk-pjsip asterisk-res-rtp-asterisk \
	asterisk-codec-ulaw asterisk-codec-alaw asterisk-bridge-simple \
	asterisk-res-timing-timerfd asterisk-chan-en75xx sk-d743s-voip
  KERNEL_SIZE := 16384k
  KERNEL := kernel-bin | append-dtb | uImage none | sk-slot-header | \
	check-size $$(KERNEL_SIZE)
  KERNEL_INITRAMFS := kernel-bin | append-dtb | uImage-ramboot | \
	sk-slot-header | check-size $$(KERNEL_SIZE)
  IMAGES := sysupgrade.bin
  IMAGE/sysupgrade.bin := append-image-stage initramfs.uImage | \
	sysupgrade-tar kernel=$$$$@ | append-metadata
endef
TARGET_DEVICES += skyworth_sk-d743s

$(eval $(call BuildImage))
