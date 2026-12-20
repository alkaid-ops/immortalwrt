#
# Nokia G-1425-MB LED on/off switch.
#
# green:led-enable (GPIO9, active low) gates the whole front-panel LED
# rail.  This package turns it into a small on/off/status/toggle tool,
# wires the physical LED button to it, and keeps the 2.4G/5G mt76 LEDs
# in a steady-on state instead of their default activity blink.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-leds
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKGARCH:=all

include $(INCLUDE_DIR)/package.mk

define Package/g1425mb-leds
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Nokia G-1425-MB LED on/off switch
  DEPENDS:=@TARGET_econet
endef

define Package/g1425mb-leds/description
 Small LED control for the Nokia G-1425-MB: on/off/toggle/status via
 green:led-enable (GPIO9), a button handler for the LED switch, and a
 boot-time restore that also sets the mt76 WiFi LEDs steady on.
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
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d \
		$(1)/etc/hotplug.d/button $(1)/etc/config $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/g1425mb-leds $(1)/usr/sbin/g1425mb-leds
	$(INSTALL_BIN) ./files/g1425mb-leds.init $(1)/etc/init.d/g1425mb-leds
	$(INSTALL_BIN) ./files/00-g1425mb-leds.hotplug \
		$(1)/etc/hotplug.d/button/00-g1425mb-leds
	$(INSTALL_CONF) ./files/g1425mb-leds.config $(1)/etc/config/g1425mb-leds
	$(INSTALL_BIN) ./files/96-g1425mb-leds.uci-defaults \
		$(1)/etc/uci-defaults/96-g1425mb-leds
endef

$(eval $(call BuildPackage,g1425mb-leds))
