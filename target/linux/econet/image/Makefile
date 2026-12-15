include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/image.mk

DEVICE_VARS += TRX_MODEL TRX_LOADADDR HDR2_VERSION HDR2_MAX_KERNEL HDR2_TRAILER HDR3_BOARD HDR3_MAX_KERNEL HDR3_TEMPLATE

# The TRX header version field is limited to 31 characters. ImmortalWrt's
# "<dist>-<revision>" string is longer than that, so truncate it (the full
# version remains in the image metadata/manifest).
TRX_VERSION ?= $(shell echo "$(VERSION_DIST)-$(REVISION)" | cut -c1-30)

define Target/Description
	Build firmware images for EcoNet MIPS based boards.
endef

# tclinux-trx is the default format used in the SDK
define Build/tclinux-trx
  ./tclinux-trx.sh --kernel $@ --rootfs $(IMAGE_ROOTFS) \
    --version $(TRX_VERSION) --endian $(TRX_ENDIAN) \
    $(if $(TRX_MODEL),--model $(TRX_MODEL)) \
    $(if $(TRX_LOADADDR),--loadaddr $(TRX_LOADADDR)) > $@.new
	mv $@.new $@
endef

# Build TRX without rootfs, for use with UBI root
define Build/kernel-trx
  ./tclinux-trx.sh --kernel $@ \
    --version $(TRX_VERSION) --endian $(TRX_ENDIAN) \
    $(if $(TRX_MODEL),--model $(TRX_MODEL)) \
    $(if $(TRX_LOADADDR),--loadaddr $(TRX_LOADADDR)) > $@.new
	mv $@.new $@
endef

# If TCSUPPORT_FREE_BOOTBASE is enabled, bootloader will decompress the kernel
# at 0x80002000 instead of 0x80020000.
#
# You can tell it by looking at the bootloader version string
# " at %s version %s free bootbase".
define Build/tclinux-free-bootbase-jump
	@[ "$(KERNEL_LOADADDR)" = 0x80020000 ] || { \
		$(call ERROR_MESSAGE,WARNING: KERNEL_LOADADDR changed); \
		rm -f $@; \
	}
	printf '$(if $(CONFIG_BIG_ENDIAN),\010\000\200\000,\000\200\000\010)' > $@.new
	dd if=/dev/zero bs=122876 count=1 >> $@.new
	cat $@ >> $@.new
	mv $@.new $@
endef

# Nokia HDR2 (0x118-byte little-endian header). The Nokia bootloader reads
# the LZMA kernel from slot offset 0x118; the generic 256-byte TRX header is
# not accepted by it.
define Build/tclinux-hdr2
	$(PYTHON) ./tclinux-hdr2.py --kernel $@ \
		--version "$(if $(HDR2_VERSION),$(HDR2_VERSION),$(VERSION_DIST)-$(REVISION))" \
		--loadaddr $(if $(TRX_LOADADDR),$(TRX_LOADADDR),0x80002000) \
		$(if $(HDR2_MAX_KERNEL),--max-kernel $(HDR2_MAX_KERNEL)) \
		$(if $(HDR2_TRAILER),--trailer "$(HDR2_TRAILER)") \
		--output $@.new
	mv $@.new $@
endef

# Nokia HDR3 (0x100-byte little-endian header). The stock EcoNet bootbase +
# embedded LZMA bootram reads magic at 0x0, total length at 0x08, CRC at 0x0c,
# kernel length at 0x50 and load address at 0x7c; it decompresses the kernel
# from slot+0x100. HDR2 (0x118-byte header) is NOT compatible: the bootram
# always checks CRC from 0x100 and starts decompression at 0x100.
define Build/tclinux-hdr3
	$(PYTHON) ./tclinux-hdr3.py --kernel $@ \
		--board "$(if $(HDR3_BOARD),$(HDR3_BOARD),3FE49218KJJJ02)" \
		--loadaddr $(if $(TRX_LOADADDR),$(TRX_LOADADDR),0x80002000) \
		$(if $(HDR3_MAX_KERNEL),--max-kernel $(HDR3_MAX_KERNEL)) \
		$(if $(HDR3_TEMPLATE),--template "$(HDR3_TEMPLATE)") \
		--output $@.new
	mv $@.new $@
endef


# Same as tclinux-free-bootbase-jump, but arms the EcoNet watchdog (30 s)
# before jumping. Only use when the kernel carries the EN7528 watchdog
# driver; otherwise the board resets after 30 s.
define Build/econet-wdt-jump
	@[ "$(KERNEL_LOADADDR)" = 0x80020000 ] || { \
		$(call ERROR_MESSAGE,WARNING: KERNEL_LOADADDR changed); \
		rm -f $@; \
		}
	$(if $(CONFIG_BIG_ENDIAN),$(error econet-wdt-jump is little-endian only))
	$(PYTHON) ./econet-wdt-jump.py $@ $@.new
	mv $@.new $@
endef


# tclinux bootloader requires LZMA, BUT only provides 7.5MB of space
# to decompress into. So we use vmlinuz and decompress twice.
define Device/Default
  DEVICE_DTS_DIR := ../dts
  BLOCKSIZE := 128k
  PAGESIZE := 2048
  # decompression buffer limit, the size of LZMA-compressed data is read from
  # the trx header
  KERNEL_SIZE := 7480k
  KERNEL_NAME := vmlinuz.bin
  KERNEL_LOADADDR := 0x80020000
  KERNEL := kernel-bin | append-dtb
  UBINIZE_OPTS := -E 5
  TRX_MODEL :=
  TRX_LOADADDR :=
  HDR3_BOARD :=
  HDR3_MAX_KERNEL :=
  HDR3_TEMPLATE :=
  HDR2_VERSION :=
  HDR2_MAX_KERNEL :=
  HDR2_TRAILER :=
  HDR2_VERSION :=
  HDR2_MAX_KERNEL :=
  HDR2_TRAILER :=
endef

# Kernel in a raw TRX partition, root squashfs in UBI. FACTORY_SIZE must be the
# size of the partition the .trx is written into; that write is linear, so an
# oversized image overruns it into the next partition.
define Device/tclinux-ubi
  KERNEL_SIZE := 4096k
  KERNEL := kernel-bin | append-dtb | lzma | kernel-trx
  KERNEL_INITRAMFS := kernel-bin | append-dtb
  IMAGES := tclinux.trx sysupgrade.bin
  IMAGE/tclinux.trx := append-kernel | pad-to $$$$(KERNEL_SIZE) | append-ubi | \
    check-size $$$$(FACTORY_SIZE)
  IMAGE/sysupgrade.bin := sysupgrade-tar | append-metadata
endef

include $(SUBTARGET).mk

$(eval $(call BuildImage))
