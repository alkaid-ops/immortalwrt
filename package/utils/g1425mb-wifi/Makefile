# SPDX-License-Identifier: MIT
#
# Nokia G-1425-MB persistent WiFi config, wpad startup, and per-unit
# calibration.  Selected only by Device/nokia_g1425-mb-persistent.

include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-wifi
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=MIT

include $(INCLUDE_DIR)/package.mk

define Package/g1425mb-wifi
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Nokia G-1425-MB persistent WiFi config and calibration
  DEPENDS:=+wpad-basic-mbedtls +wifi-scripts +ucode
endef

define Package/g1425mb-wifi/description
  Static tested wireless/network config for the G-1425-MB persistent
  image, the S19wpad startup link, and the per-unit 2.4/5 GHz calibration
  blobs written to the wifi_cal partition by a preinit helper.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) \
		-o $(PKG_BUILD_DIR)/g1425mb-wifi-cal \
		$(PKG_BUILD_DIR)/g1425mb-wifi-cal.c
endef

define Package/g1425mb-wifi/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/g1425mb-wifi-cal $(1)/usr/sbin/
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_DATA) ./files/etc/config/wireless $(1)/etc/config/wireless
	$(INSTALL_DATA) ./files/etc/config/network $(1)/etc/config/network
	$(INSTALL_DIR) $(1)/etc/wifi_cal
	if [ -f ./files/etc/wifi_cal/2g.bin ] && \
	   [ -f ./files/etc/wifi_cal/5g.bin ]; then \
		$(INSTALL_DATA) ./files/etc/wifi_cal/2g.bin $(1)/etc/wifi_cal/2g.bin; \
		$(INSTALL_DATA) ./files/etc/wifi_cal/5g.bin $(1)/etc/wifi_cal/5g.bin; \
	else \
		echo "WARNING: g1425mb-wifi calibration blobs are absent; package built without them"; \
	fi
	$(INSTALL_DIR) $(1)/lib/preinit
	$(INSTALL_BIN) ./files/lib/preinit/30_g1425mb_wifi_cal \
		$(1)/lib/preinit/30_g1425mb_wifi_cal
	$(INSTALL_DIR) $(1)/etc/rc.d
	ln -sf ../init.d/wpad $(1)/etc/rc.d/S19wpad
endef

$(eval $(call BuildPackage,g1425mb-wifi))
