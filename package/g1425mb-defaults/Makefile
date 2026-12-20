#
# Nokia G-1425-MB first-boot defaults.
#
# OpenWrt images normally ship with an empty root password and let LuCI
# ask for one on first login.  This board's documented recovery/default
# login is root/password, so set that deterministically on a fresh
# image, but never overwrite a password the user has already set.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-defaults
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKGARCH:=all

include $(INCLUDE_DIR)/package.mk

define Package/g1425mb-defaults
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Nokia G-1425-MB first-boot defaults
  DEPENDS:=@TARGET_econet
endef

define Package/g1425mb-defaults/description
 Set the documented first-boot root password (root/password) only when
 the image still has an empty root hash, and mark it for change so
 shadow-aware tools ask for a new password.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
endef

define Build/Configure
endef

define Build/Compile
endef

define Package/g1425mb-defaults/install
	$(INSTALL_DIR) $(1)/etc/uci-defaults $(1)/etc/profile.d
	$(INSTALL_BIN) ./files/99-g1425mb-root-password \
		$(1)/etc/uci-defaults/99-g1425mb-root-password
	$(INSTALL_DATA) ./files/99-g1425mb-default-password.sh \
		$(1)/etc/profile.d/99-g1425mb-default-password.sh
endef

$(eval $(call BuildPackage,g1425mb-defaults))
