#
# Nokia G-1425-MB GPON, TRANSMIT-CAPABLE ONU variant (laser gated).
#
# Forked from dtechterminal/g2425g-openwrt commit cbe3738, package
# packages/g2425g-gpon-onu (GPL-2.0-only), for the Nokia G-1425-MB board.
# The original source comments and SPDX headers are preserved below.
#
# Not selected by default and in no diffconfig: build it on purpose with
#   make package/g1425mb-gpon-onu/compile
# and install the .ipk files by hand for a supervised hardware run.
#
# Kernel modules, all out of tree and none autoloaded:
#   ux3320-onu                   UX3320 @0x51: DDM, calibration check (read
#                                only) and the soft TX disable (0x6e) only
#   phy-airoha-xpon-onu,
#   phy-airoha-xpon-en7528-onu   EN7528 PON PHY with upstream burst framing
#   gpon-onu                     GPON MAC, G.984.3 O1..O7, gated laser
# plus /usr/sbin/g1425mb-gpon-onu (load / darktest / arm / status / disarm /
# unload). Each module is exclusive with its RX-only counterpart in package
# g1425mb-gpon (same compatibles, renamed exported symbols).
#
# Source: github.com/Sirherobrine23/airoha_kernel branch airoha_all, commit
# 83fc64e197ba81758c38054245335d4d81ea7816 (GPL-2.0-only):
# drivers/net/ethernet/airoha/airoha_ploam.c -> src/onu-ploam.c,
# airoha_xpon.{c,h} -> src/gpon-onu-hw.c (EN7528 register sequences),
# drivers/phy/airoha/xpon/{core,en7528}.c -> src/phy-xpon-*-onu.c,
# drivers/net/optical/ux/ux3320.c -> src/ux3320-onu.c. onu-ctl.c (laser
# gates) and onu-identity.c are new. Design and owner procedure:
# notes/research/gpon.md section 13.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-gpon-onu
PKG_VERSION:=0.1
PKG_RELEASE:=8
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Ankur Pandey <ankurpandeyvns@gmail.com>

include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/g1425mb-onu-optics
  SUBMENU:=Other modules
  TITLE:=UX3320 optics for the GPON ONU variant (G-1425-MB)
  DEPENDS:=@TARGET_econet +kmod-g1425mb-sif-i2c
  FILES:=$(PKG_BUILD_DIR)/src/ux3320-onu.ko
endef

define KernelPackage/g1425mb-onu-optics/description
 UX3320 driver for the transmit-capable ONU: DDM, a read-only check that
 the laser is calibrated, and the soft TX disable (A2 0x6e = 0x42/0x02)
 as its only TX-side write. No calibration, LUT, APC or NVM writes.
 Exclusive with ux3320.ko. Not autoloaded.
endef

define KernelPackage/g1425mb-onu-phy
  SUBMENU:=Other modules
  TITLE:=EN7528 PON PHY with upstream bursts (G-1425-MB ONU variant)
  DEPENDS:=@TARGET_econet
  FILES:= \
	$(PKG_BUILD_DIR)/src/phy-airoha-xpon-onu.ko \
	$(PKG_BUILD_DIR)/src/phy-airoha-xpon-en7528-onu.ko
endef

define KernelPackage/g1425mb-onu-phy/description
 EN7528 GPON PHY with the upstream burst formatter (overhead, extended
 preamble, bit delay, ranging/operation states). TX calibration and the
 PHY's own TX enable stay refused. Exclusive with the RX-only PHY. Not
 autoloaded.
endef

define KernelPackage/g1425mb-gpon-onu
  SUBMENU:=Other modules
  TITLE:=EN7528 GPON ONU with a gated laser (G-1425-MB, supervised use)
  DEPENDS:=+kmod-g1425mb-onu-phy +kmod-g1425mb-onu-optics
  FILES:=$(PKG_BUILD_DIR)/src/gpon-onu.ko
endef

define KernelPackage/g1425mb-gpon-onu/description
 GPON MAC driver running G.984.3 activation (O1..O5). The laser comes on
 only when armed by a person, in downstream sync, after an
 Upstream_Overhead, with an identity loaded and calibrated optics; it is
 turned off on any loss, error, O7, deactivation, unload and after
 tx_max_seconds. Reports to kmod-g1425mb-omci if that is loaded. Not
 autoloaded.
endef

define Package/g1425mb-gpon-onu
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Nokia G-1425-MB GPON ONU (transmit) helper
  DEPENDS:=@TARGET_econet +kmod-g1425mb-gpon-onu +g1425mb-gpon +g1425mb-omci
  PKGARCH:=all
endef

define Package/g1425mb-gpon-onu/description
 /usr/sbin/g1425mb-gpon-onu loads the ONU modules by hand, runs the dark
 test, arms and disarms the transmitter and prints status. It refuses to
 arm unless GPIO16 (TX_DISABLE) is driven high and downstream is in sync.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)/src
	$(CP) ./src/. $(PKG_BUILD_DIR)/src/
	$(CP) ../g1425mb-gpon/src/include $(PKG_BUILD_DIR)/src/
	$(CP) ../g1425mb-gpon/src/xpon.h $(PKG_BUILD_DIR)/src/
	$(CP) ../g1425mb-gpon/src/g1425mb_board.h $(PKG_BUILD_DIR)/src/
	$(CP) ../g1425mb-omci/src/include/g1425mb_omci_uapi.h $(PKG_BUILD_DIR)/src/include/
endef

define Build/Compile
	+$(KERNEL_MAKE) M=$(PKG_BUILD_DIR)/src modules
endef

define Package/g1425mb-gpon-onu/conffiles
/etc/config/g1425mb-fibre
endef

define Package/g1425mb-gpon-onu/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config
	$(INSTALL_BIN) ./files/g1425mb-gpon-onu.sh $(1)/usr/sbin/g1425mb-gpon-onu
	$(INSTALL_BIN) ./files/g1425mb-fibre.sh $(1)/usr/sbin/g1425mb-fibre
	$(INSTALL_BIN) ./files/g1425mb-fibre.init $(1)/etc/init.d/g1425mb-fibre
	$(INSTALL_CONF) ./files/g1425mb-fibre.config $(1)/etc/config/g1425mb-fibre
	$(INSTALL_DIR) $(1)/usr/share/g1425mb-fibre/rxinit
	$(INSTALL_DATA) ./files/rxinit/bank6.txt ./files/rxinit/bank3.txt $(1)/usr/share/g1425mb-fibre/rxinit/
	$(INSTALL_DIR) $(1)/usr/share/g1425mb-fibre/rxinit-b1
	$(INSTALL_DATA) ./files/rxinit-b1/bank6.txt ./files/rxinit-b1/bank3.txt $(1)/usr/share/g1425mb-fibre/rxinit-b1/
	$(INSTALL_DIR) $(1)/lib/upgrade/keep.d
	$(INSTALL_DATA) ./files/g1425mb-fibre.keep $(1)/lib/upgrade/keep.d/g1425mb-gpon-onu
endef

$(eval $(call KernelPackage,g1425mb-onu-optics))
$(eval $(call KernelPackage,g1425mb-onu-phy))
$(eval $(call KernelPackage,g1425mb-gpon-onu))
$(eval $(call BuildPackage,g1425mb-gpon-onu))
