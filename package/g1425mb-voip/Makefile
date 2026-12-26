#
# G-1425-MB FXS VoIP glue: Asterisk + chan_en75xx + minimal dialplan.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-voip
PKG_VERSION:=1.0
PKG_RELEASE:=6
PKG_LICENSE:=GPL-2.0-only
PKGARCH:=all

include $(INCLUDE_DIR)/package.mk

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
endef

define Build/Configure
endef

define Build/Compile
endef

define Package/g1425mb-voip
  SECTION:=net
  CATEGORY:=Network
  TITLE:=G-1425-MB FXS VoIP glue (Asterisk + chan_en75xx)
  DEPENDS:=@TARGET_econet +asterisk +asterisk-chan-en75xx +g1425mb-fxs +zoneinfo-asia
endef

define Package/g1425mb-voip/description
 Minimal Asterisk configuration for the G-1425-MB FXS port.
 Loads the EN75xx PCM/DXS stack in voice mode, then starts Asterisk
 with chan_en75xx. Extension 600 runs Echo() for a first audio test.
endef

define Package/g1425mb-voip/install
	$(INSTALL_DIR) $(1)/etc/init.d $(1)/etc/uci-defaults \
		$(1)/usr/share/g1425mb-voip $(1)/lib/upgrade/keep.d
	$(INSTALL_BIN) ./files/g1425mb-voip.init $(1)/etc/init.d/g1425mb-voip
	$(INSTALL_BIN) ./files/95-g1425mb-voip.uci-defaults $(1)/etc/uci-defaults/95-g1425mb-voip
	$(INSTALL_DATA) ./files/extensions.conf $(1)/usr/share/g1425mb-voip/extensions.conf
	$(INSTALL_DATA) ./files/pjsip.conf $(1)/usr/share/g1425mb-voip/pjsip.conf
	$(INSTALL_DATA) ./files/keep.d/g1425mb-voip $(1)/lib/upgrade/keep.d/g1425mb-voip
endef

$(eval $(call BuildPackage,g1425mb-voip))
