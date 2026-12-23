#
# SK-D743S FXS VoIP glue: Asterisk + chan_en75xx + minimal dialplan.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=sk-d743s-voip
PKG_VERSION:=1.0
PKG_RELEASE:=1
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

define Package/sk-d743s-voip
  SECTION:=net
  CATEGORY:=Network
  TITLE:=SK-D743S FXS VoIP glue (Asterisk + chan_en75xx)
  DEPENDS:=@TARGET_sanechips +asterisk +asterisk-pjsip \
	+asterisk-res-rtp-asterisk +asterisk-codec-ulaw \
	+asterisk-codec-alaw +asterisk-bridge-simple \
	+asterisk-res-timing-timerfd +asterisk-chan-en75xx +kmod-sk-fxs
endef

define Package/sk-d743s-voip/description
 Minimal Asterisk configuration for the SK-D743S FXS port.
 Starts Asterisk once /dev/en75xx-fxs0 exists and loads chan_en75xx.
 Extension 600 runs Echo() (dial tone / two-way audio test) and 700
 rings the analog phone from a SIP extension.
endef

define Package/sk-d743s-voip/install
	$(INSTALL_DIR) $(1)/etc/init.d $(1)/etc/uci-defaults \
		$(1)/usr/share/sk-d743s-voip $(1)/lib/upgrade/keep.d
	$(INSTALL_BIN) ./files/sk-d743s-voip.init $(1)/etc/init.d/sk-d743s-voip
	$(INSTALL_BIN) ./files/95-sk-d743s-voip.uci-defaults $(1)/etc/uci-defaults/95-sk-d743s-voip
	$(INSTALL_DATA) ./files/extensions.conf $(1)/usr/share/sk-d743s-voip/extensions.conf
	$(INSTALL_DATA) ./files/pjsip.conf $(1)/usr/share/sk-d743s-voip/pjsip.conf
	$(INSTALL_DATA) ./files/keep.d/sk-d743s-voip $(1)/lib/upgrade/keep.d/sk-d743s-voip
endef

$(eval $(call BuildPackage,sk-d743s-voip))
