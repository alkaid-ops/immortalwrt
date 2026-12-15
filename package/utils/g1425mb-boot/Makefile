# SPDX-License-Identifier: MIT
#
# Nokia G-1425-MB boot-flag helpers for the persistent slot-B image.
# The package is only selected by Device/nokia_g1425-mb-persistent; the
# initramfs/probe profile does not include it.

include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-boot
PKG_VERSION:=1.1
PKG_RELEASE:=1
PKG_LICENSE:=MIT

include $(INCLUDE_DIR)/package.mk

define Package/g1425mb-boot
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Nokia G-1425-MB boot flag helpers
  DEPENDS:=+mtd +busybox
endef

define Package/g1425mb-boot/description
  Resolves the EcoNet flag/flagback MTD partitions by their labels and
  writes the 20-byte boot flag block.  It marks startok=1 only when
  /overlay is mounted and the active image is slot B, and provides a
  one-command rollback to stock A.  It does not depend on stat or od.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) \
		-o $(PKG_BUILD_DIR)/g1425mb-flag-write \
		$(PKG_BUILD_DIR)/g1425mb-flag-write.c
endef

define Package/g1425mb-boot/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/g1425mb-flag-write $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/g1425mb-boot-ok $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/g1425mb-rollback $(1)/usr/sbin/
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/g1425mb-boot-ok.init $(1)/etc/init.d/g1425mb-boot-ok
endef

$(eval $(call BuildPackage,g1425mb-boot))
