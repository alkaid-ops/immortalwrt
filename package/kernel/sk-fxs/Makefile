#
# Skyworth SK-D743S (ZX279128S + Si3218x ProSLIC) FXS driver.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=sk-fxs
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/sk-fxs
  SUBMENU:=Voice over IP
  TITLE:=Skyworth SK-D743S ZX279128S TDM + Si3218x FXS driver
  DEPENDS:=@TARGET_sanechips
  FILES:=$(PKG_BUILD_DIR)/sk-fxs.ko
  AUTOLOAD:=$(call AutoLoad,50,sk-fxs)
endef

define KernelPackage/sk-fxs/description
 ZX279128S TDM/PCM engine and Silicon Labs Si3218x ProSLIC driver for
 the SK-D743S FXS port. Exposes signed 16-bit linear 8 kHz audio and
 line control through /dev/en75xx-fxs0 (shared en75xx-voip UAPI).
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/. $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(KERNEL_MAKE) M="$(PKG_BUILD_DIR)" modules
endef

define KernelPackage/sk-fxs/install
	$(INSTALL_DIR) $(1)/lib/firmware/sk-fxs
	$(INSTALL_DATA) ./src/firmware/si3218x_a_lcqc.fw $(1)/lib/firmware/sk-fxs/
endef

$(eval $(call KernelPackage,sk-fxs))
