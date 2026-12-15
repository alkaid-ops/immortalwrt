#
# OMCI (ITU-T G.988) ONU side for the Nokia G-1425-MB GPON port.
#
# Forked from dtechterminal/g2425g-openwrt commit cbe3738, package
# packages/g2425g-omci (GPL-2.0-only), for the Nokia G-1425-MB board.
# Profile: CTC HGU, 4 PPTP UNIs, VEIP 0x0e01, NBEL/NG1426V06t01.
#
# omcid answers the ISP's OLT the way the stock unit does (MIB, vendor
# MEs, software image versions), turns the provisioned service (T-CONT,
# GEM ports, 802.1p mapper, Extended VLAN rules, multicast) into the pon0
# datapath and into UCI (through the g1425mb-cwmp planner), and raises the
# vendor WAN/PPPoE alarm. Software images pushed by the OLT are never
# written to flash. Off by default (g1425mb-omci.main.enabled).
#
# kmod-g1425mb-omci is the receive-only channel /dev/g1425mb-omci between
# the GPON MAC and omcid: it has no transmit path (write() = EPERM) and
# programs nothing. Not autoloaded. See notes/research/omci.md.
#
include $(TOPDIR)/rules.mk

PKG_NAME:=g1425mb-omci
PKG_VERSION:=0.1
PKG_RELEASE:=12
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Ankur Pandey <ankurpandeyvns@gmail.com>

include $(INCLUDE_DIR)/kernel.mk
include $(INCLUDE_DIR)/package.mk

define KernelPackage/g1425mb-omci
  SUBMENU:=Other modules
  TITLE:=G-1425-MB OMCI channel for omcid (receive-only)
  DEPENDS:=@TARGET_econet
  FILES:=$(PKG_BUILD_DIR)/kmod/g1425mb-omci.ko
endef

define KernelPackage/g1425mb-omci/description
 /dev/g1425mb-omci: OMCI frames from the GPON MAC to omcid, the ONU state
 and OMCC port, and the datapath description omcid derives. This build
 has no transmit path (write() is refused) and programs no hardware.
 Not autoloaded.
endef

define Package/g1425mb-omci
  SECTION:=net
  CATEGORY:=Network
  TITLE:=G-1425-MB OMCI daemon (ITU-T G.988 ONU side, off by default)
  # Fork/port status: the shipped apply script still imports the
  # G-2425G TR-069 planner (g1425mb.cwmp).  The planner is not part of
  # this scratch port, so the package must not depend on a non-existent
  # g1425mb-cwmp feed package.  P0 compiles and tests omcid; P3 will
  # either port the planner or replace the apply hook with a minimal one.
  DEPENDS:=@TARGET_econet +kmod-g1425mb-omci +ucode +ucode-mod-fs +ucode-mod-uci +jsonfilter
endef

define Package/g1425mb-omci/description
 omcid: the G.988 OMCI ONU side for the Nokia G-1425-MB. Reproduces the
 stock unit's MIB for the ISP's OLT, maps the provisioned service onto
 pon0 and UCI, never writes a pushed software image anywhere but RAM.
endef

define Package/g1425mb-omci/conffiles
/etc/config/g1425mb-omci
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src ./kmod $(PKG_BUILD_DIR)/
endef

define Build/Configure
endef

define Build/Compile
	+$(KERNEL_MAKE) M=$(PKG_BUILD_DIR)/kmod modules
	$(MAKE) -C $(PKG_BUILD_DIR)/src \
		CC="$(TARGET_CC)" CFLAGS="$(TARGET_CFLAGS)" \
		CPPFLAGS="$(TARGET_CPPFLAGS)" LDFLAGS="$(TARGET_LDFLAGS)" omcid
endef

define Package/g1425mb-omci/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/usr/libexec/g1425mb-omci $(1)/etc/config \
		$(1)/etc/init.d $(1)/etc/hotplug.d/iface
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/src/omcid $(1)/usr/sbin/omcid
	$(INSTALL_BIN) ./files/omci-apply.uc $(1)/usr/libexec/g1425mb-omci/apply
	$(INSTALL_BIN) ./files/pon-restart.sh $(1)/usr/libexec/g1425mb-omci/pon-restart
	$(INSTALL_CONF) ./files/g1425mb-omci.config $(1)/etc/config/g1425mb-omci
	$(INSTALL_BIN) ./files/g1425mb-omci.init $(1)/etc/init.d/g1425mb-omci
	$(INSTALL_DATA) ./files/g1425mb-omci.hotplug $(1)/etc/hotplug.d/iface/50-g1425mb-omci
	$(INSTALL_DIR) $(1)/etc/uci-defaults
	$(INSTALL_DATA) ./files/g1425mb-omci.fibre-default $(1)/etc/uci-defaults/89-g1425mb-fibre-wan
	$(INSTALL_DATA) ./files/g1425mb-omci.uci-defaults $(1)/etc/uci-defaults/90-g1425mb-omci-voip
	$(INSTALL_DATA) ./files/g1425mb-omci.hw-version $(1)/etc/uci-defaults/88-g1425mb-omci-hw-version
endef

$(eval $(call KernelPackage,g1425mb-omci))
$(eval $(call BuildPackage,g1425mb-omci))
