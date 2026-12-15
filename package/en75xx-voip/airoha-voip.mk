#
# The airoha_voip source pin: the one place that says which commit of
# Sirherobrine23/airoha_voip the EN75xx voice stack is built from.
# Included by en75xx-voip (kernel modules, test tools) and by
# asterisk-chan-en75xx (the Asterisk channel), which must come from the
# same tree: chan_en75xx and the kernel modules share the ioctl UAPI.
#
# Include it after rules.mk. A new commit means a new PKG_MIRROR_HASH
# here, by hand (make .../check FIXUP=1 rewrites only the Makefile).
#
PKG_SOURCE_PROTO:=git
PKG_SOURCE_URL:=https://github.com/Sirherobrine23/airoha_voip.git
PKG_SOURCE_DATE:=2026-11-27
PKG_SOURCE_VERSION:=01cb43c19f3fd3b4b49d9e8fe03cb282b77eac15
PKG_MIRROR_HASH:=09c9365963137de39353956c3f5543a74cc1da28815c029b4ace564260ab4834

# The source tarball's name without .tar.zst (and its top directory): what
# download.mk makes for package en75xx-voip, the date and an 8-character
# commit. asterisk-chan-en75xx names it explicitly to share that dl/ file.
AIROHA_VOIP_SUBDIR:=en75xx-voip-$(subst -,.,$(PKG_SOURCE_DATE))~$(shell printf '%.8s' $(PKG_SOURCE_VERSION))
