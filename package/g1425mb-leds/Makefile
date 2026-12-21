#
# Nokia G-1425-MB front-panel LED mode controller.
#
# green:led-enable (GPIO9, active low) gates the whole front-panel LED
# rail.  This package implements four modes (default/user/quiet/off),
# wires the physical LED button to cycle them, keeps the 2.4G/5G mt76
# LEDs steady in default mode, and lets a user script own the LEDs in
# user mode.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-leds
PKG_VERSION:=1.1
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKGARCH:=all

include $(INCLUDE_DIR)/package.mk

define Package/g1425mb-leds
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Nokia G-1425-MB LED mode controller
  DEPENDS:=@TARGET_econet
endef

define Package/g1425mb-leds/description
 LED mode controller for the Nokia G-1425-MB: default/user/quiet/off modes
 via green:led-enable (GPIO9), a button handler that cycles the modes, a
 boot-time restore, Wi-Fi steady-on handling, and an optional user script
 hook for custom LED patterns.
endef

define Package/g1425mb-leds/conffiles
/etc/config/g1425mb-leds
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
endef

define Build/Configure
endef

define Build/Compile
endef

define Package/g1425mb-leds/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/usr/share/g1425mb-leds \
		$(1)/etc/init.d $(1)/etc/hotplug.d/button \
		$(1)/etc/config $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/g1425mb-leds $(1)/usr/sbin/g1425mb-leds
	$(INSTALL_BIN) ./files/g1425mb-leds.init $(1)/etc/init.d/g1425mb-leds
	$(INSTALL_BIN) ./files/00-g1425mb-leds.hotplug \
		$(1)/etc/hotplug.d/button/00-g1425mb-leds
	$(INSTALL_CONF) ./files/g1425mb-leds.config $(1)/etc/config/g1425mb-leds
	$(INSTALL_DATA) ./files/user.example \
		$(1)/usr/share/g1425mb-leds/user.example
	$(INSTALL_BIN) ./files/96-g1425mb-leds.uci-defaults \
		$(1)/etc/uci-defaults/96-g1425mb-leds
endef

$(eval $(call BuildPackage,g1425mb-leds))
