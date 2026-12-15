#
# Nokia G-1425-MB GPON, RECEIVE-ONLY bring-up (laser held off).
#
# Forked from dtechterminal/g2425g-openwrt commit cbe3738, package
# packages/g2425g-gpon (GPL-2.0-only), for the Nokia G-1425-MB board.
# The original source comments and SPDX headers are preserved below.
#
# Kernel modules, all out of tree and none autoloaded:
#   i2c-en7528-sif   SIF I2C master 0 @1fbf8000 (i2c-mt7621 + airoha caps)
#   optical_frontend optical frontend class + hwmon bridge
#   ux3320           UX3320 optics controller @0x51 (UX3320S0 on the G-1425-MB), read-only
#   phy-airoha-xpon, phy-airoha-xpon-en7528   EN7528 PON PHY
#   gpon-rxmon       downstream-only GPON MAC monitor, held at O2
# plus /usr/sbin/g1425mb-gpon (manual load/unload/status), the rpcd
# ucode object cortex.gpon (status, read-only) and /etc/config/g1425mb-gpon
# (an owner-typed ONU identity override, 0600; not used while RX-only).
#
# Source: the GPL-2.0-only drivers of
#   https://github.com/Sirherobrine23/airoha_kernel  branch airoha_all
#   commit 83fc64e197ba81758c38054245335d4d81ea7816 (2026-11-30)
#   drivers/i2c/busses/i2c-mt7621.c (GPL-2.0), drivers/net/optical/{core,
#   hwmon}.c, drivers/net/optical/ux/ux3320.c, drivers/phy/airoha/xpon/
#   {core,en7528}.c + xpon.h, include/linux/{optical_frontend.h,
#   phy/phy-airoha-xpon.h}; gpon-rxmon.c is new and takes its register
#   layout from drivers/net/ethernet/airoha/airoha_xpon.{c,h}.
# They are copied into src/ (the tree is a whole kernel) and changed for
# the RX-only build: g1425mb_rx_only.h defines G1425MB_GPON_RX_ONLY and every
# file includes it; the TX paths are removed or return -EPERM. Audit and
# procedure: notes/research/gpon.md, "RX-only bring-up log".
#
include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-gpon
PKG_VERSION:=0.1
PKG_RELEASE:=7
PKG_LICENSE:=GPL-2.0-only GPL-2.0
PKG_MAINTAINER:=Ankur Pandey <ankurpandeyvns@gmail.com>

include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/g1425mb-sif-i2c
  SUBMENU:=Other modules
  TITLE:=EN7528 SIF I2C master (G-1425-MB optics bus)
  DEPENDS:=@TARGET_econet +kmod-i2c-core
  FILES:=$(PKG_BUILD_DIR)/src/i2c-en7528-sif.ko
endef

define KernelPackage/g1425mb-sif-i2c/description
 I2C master 0 of the EcoNet EN7528 SIF block, which carries the UX3320
 optics controller on the Nokia G-1425-MB. Not autoloaded.
endef

define KernelPackage/g1425mb-optics
  SUBMENU:=Other modules
  TITLE:=UX3320 optics, read-only (G-1425-MB GPON RX-only)
  DEPENDS:=+kmod-g1425mb-sif-i2c +kmod-hwmon-core
  FILES:= \
	$(PKG_BUILD_DIR)/src/optical_frontend.ko \
	$(PKG_BUILD_DIR)/src/ux3320.ko
endef

define KernelPackage/g1425mb-optics/description
 Optical frontend class and a read-only UX3320 driver (B1 or S0): chip ID, DDM
 (temperature, supply, RX power), LOS and TX-disable state. Its only writes
 are the bank selector, the stock soft-TX-disable value 0x42 for 0x6e, and
 (rx_init) the receive-side volatile registers: the bank 6 APD table and
 non-TX bank 3 device settings. No laser calibration, no bias/modulation
 LUT, no NVM; it cannot enable the laser. Not
 autoloaded.
endef

define KernelPackage/g1425mb-pon-phy
  SUBMENU:=Other modules
  TITLE:=EN7528 PON PHY, receive-only (G-1425-MB)
  DEPENDS:=@TARGET_econet
  FILES:= \
	$(PKG_BUILD_DIR)/src/phy-airoha-xpon.ko \
	$(PKG_BUILD_DIR)/src/phy-airoha-xpon-en7528.ko
endef

define KernelPackage/g1425mb-pon-phy/description
 EN7528 digital GPON PHY (downstream CDR/framing, LOS, counters). Upstream
 burst framing, TX calibration and TX enable are not built. Not
 autoloaded.
endef

define KernelPackage/g1425mb-gpon-rxmon
  SUBMENU:=Other modules
  TITLE:=EN7528 GPON MAC receive-only monitor (G-1425-MB)
  DEPENDS:=+kmod-g1425mb-pon-phy +kmod-g1425mb-optics
  FILES:=$(PKG_BUILD_DIR)/src/gpon-rxmon.ko
endef

define KernelPackage/g1425mb-gpon-rxmon/description
 Holds the GPON MAC at O2 and reports downstream sync, frame counters and
 PLOAM message types/counts. No upstream code; halts on any sign of TX.
 Not autoloaded.
endef

define Package/g1425mb-gpon
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Nokia G-1425-MB GPON RX-only tools and cortex.gpon status
  DEPENDS:=@TARGET_econet +rpcd-mod-ucode
  PKGARCH:=all
endef

define Package/g1425mb-gpon/description
 /usr/sbin/g1425mb-gpon loads the RX-only GPON modules by hand and prints
 their status; the rpcd ucode object cortex.gpon (method status) reports
 RX power, temperature, supply, LOS, sync and ONU state read-only.
 /etc/config/g1425mb-gpon holds an optional ONU identity override
 (serial number, PLOAM password or registration ID, LOID) typed in by
 the owner, for registration once upstream exists.
endef

define Package/g1425mb-gpon/conffiles
/etc/config/g1425mb-gpon
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src $(PKG_BUILD_DIR)/
endef

define Build/Compile
	+$(KERNEL_MAKE) M=$(PKG_BUILD_DIR)/src modules
endef

define Package/g1425mb-gpon/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/usr/share/rpcd/ucode $(1)/usr/share/rpcd/acl.d $(1)/etc/config
	$(INSTALL_CONF) ./files/g1425mb-gpon.config $(1)/etc/config/g1425mb-gpon
	$(INSTALL_BIN) ./files/g1425mb-gpon.sh $(1)/usr/sbin/g1425mb-gpon
	$(INSTALL_DIR) $(1)/lib/g1425mb
	$(INSTALL_DATA) ./files/gpon.sh $(1)/lib/g1425mb/gpon.sh
	$(INSTALL_DATA) ./files/cortex-gpon.uc $(1)/usr/share/rpcd/ucode/cortex-gpon.uc
	$(INSTALL_DATA) ./files/cortex-gpon.acl.json $(1)/usr/share/rpcd/acl.d/cortex-gpon.json
endef

define Package/g1425mb-gpon/postinst
#!/bin/sh
[ -n "$${IPKG_INSTROOT}" ] && exit 0
chmod 0600 /etc/config/g1425mb-gpon
exit 0
endef

$(eval $(call KernelPackage,g1425mb-sif-i2c))
$(eval $(call KernelPackage,g1425mb-optics))
$(eval $(call KernelPackage,g1425mb-pon-phy))
$(eval $(call KernelPackage,g1425mb-gpon-rxmon))
$(eval $(call BuildPackage,g1425mb-gpon))
