# SPDX-License-Identifier: GPL-2.0-only
#
# Copyright (C) 2009-2025 OpenWrt.org

include $(TOPDIR)/rules.mk

ARCH:=mips
BOARD:=econet
BOARDNAME:=EcoNet EN75xx MIPS
FEATURES:=dt source-only squashfs nand usb
SUBTARGETS:=en751221 en7528

KERNEL_PATCHVER:=6.12

define Target/Description
	Build firmware image for EcoNet EN75xx MIPS based boards.
endef

# include the profiles
include $(INCLUDE_DIR)/target.mk

# nand-utils is used by base-files/sbin/en75_chboot
# econet-eth provides the gmac0 netdev which is the DSA conduit for the
# built-in MT7530 switch; without it no lan*/wan* netdevs appear.
DEFAULT_PACKAGES += nand-utils \
	kmod-econet-eth

$(eval $(call BuildTarget))
