#
# Nokia G-1425-MB FXS port glue: /etc/init.d/g1425mb-fxs and its UCI switch,
# which load the EN75xx PCM/CSI + MaxLinear DXS stack (package en75xx-voip).
# Shipped disabled; see files/g1425mb-fxs.init and notes/research/fxs.md.
# The DXS blobs come from package g1425mb-dxs-firmware or are copied to
# /lib/firmware/airoha-voice/ by hand (kept across sysupgrade by keep.d).
#
include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-fxs
PKG_VERSION:=1.0
PKG_RELEASE:=8
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Ankur Pandey <ankurpandeyvns@gmail.com>

include $(INCLUDE_DIR)/package.mk

define Package/g1425mb-fxs
  SECTION:=utils
  CATEGORY:=Utilities
  SUBMENU:=Voice over IP
  TITLE:=Nokia G-1425-MB FXS bring-up (disabled by default)
  DEPENDS:=@TARGET_econet +kmod-en75xx-slic-dxs-ibb12 +g1425mb-dxs-firmware
  PKGARCH:=all
endef

define Package/g1425mb-fxs/description
 /etc/init.d/g1425mb-fxs loads the EN75xx PCM, CSI and MaxLinear DXS
 modules for the G-1425-MB analog phone port, in a chosen bring-up stage.
 It does nothing unless g1425mb-fxs.main.enabled is set to 1 and the
 image's FXS device tree nodes are enabled.
endef

define Package/g1425mb-fxs/conffiles
/etc/config/g1425mb-fxs
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
endef

define Build/Configure
endef

define Build/Compile
endef

define Package/g1425mb-fxs/install
	$(INSTALL_DIR) $(1)/etc/init.d $(1)/etc/config $(1)/etc/uci-defaults \
		$(1)/lib/upgrade/keep.d $(1)/usr/share/g1425mb-fxs
	$(INSTALL_BIN) ./files/g1425mb-fxs.init $(1)/etc/init.d/g1425mb-fxs
	$(INSTALL_CONF) ./files/g1425mb-fxs.config $(1)/etc/config/g1425mb-fxs
	$(INSTALL_BIN) ./files/g1425mb-fxs.uci-defaults $(1)/etc/uci-defaults/90-g1425mb-fxs
	$(INSTALL_DATA) ./files/g1425mb-fxs.keep $(1)/lib/upgrade/keep.d/g1425mb-fxs
	$(INSTALL_DATA) ./files/firmware.list $(1)/usr/share/g1425mb-fxs/firmware.list
	$(INSTALL_DATA) ./files/fxs.env $(1)/usr/share/g1425mb-fxs/fxs.env
endef

$(eval $(call BuildPackage,g1425mb-fxs))
