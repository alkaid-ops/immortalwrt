#
# G-1425-MB MaxLinear PEF32001 DXS firmware/BBD (private per-unit blobs).
# The blobs are copied from the owner's own stock rootfs; they are never
# downloaded or redistributed. Keep any image built with this package private.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-dxs-firmware
PKG_VERSION:=1.0
PKG_RELEASE:=1
PKG_LICENSE:=Proprietary
PKG_MAINTAINER:=local

include $(INCLUDE_DIR)/package.mk

define Package/g1425mb-dxs-firmware
  SECTION:=firmware
  CATEGORY:=Firmware
  TITLE:=G-1425-MB PEF32001 DXS PRAM + BBD (private)
  DEPENDS:=@TARGET_econet
  PKGARCH:=all
endef

define Package/g1425mb-dxs-firmware/description
 Installs the owner's own G-1425-MB DXS_FW.bin and DXS_BBD_IBB12.bin
 (extracted from the stock NAND rootfs) into /lib/firmware/airoha-voice.
 Local/private package; do not distribute the resulting image.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
endef

define Build/Configure
endef

define Build/Compile
endef

define Package/g1425mb-dxs-firmware/install
	$(INSTALL_DIR) $(1)/lib/firmware/airoha-voice
	if [ -f ./files/airoha-voice/DXS_FW.bin ] && \
	   [ -f ./files/airoha-voice/DXS_BBD_IBB12.bin ]; then \
		$(INSTALL_DATA) ./files/airoha-voice/DXS_FW.bin $(1)/lib/firmware/airoha-voice/DXS_FW.bin; \
		$(INSTALL_DATA) ./files/airoha-voice/DXS_BBD_IBB12.bin $(1)/lib/firmware/airoha-voice/DXS_BBD_IBB12.bin; \
	else \
		echo "WARNING: g1425mb-dxs-firmware blobs are absent; package built empty"; \
	fi
endef

$(eval $(call BuildPackage,g1425mb-dxs-firmware))
