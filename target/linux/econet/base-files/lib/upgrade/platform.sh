# Single-A layout has kernel_a + ubi_a + openwrt_data.  The DTS compatible
# (and therefore board_name) is shared with the persistent profile, so
# detect the layout from /proc/mtd instead of the board name.
single_a_layout() {
	grep -q '"kernel_a"' /proc/mtd 2>/dev/null &&
	grep -q '"ubi_a"' /proc/mtd 2>/dev/null &&
	grep -q '"openwrt_data"' /proc/mtd 2>/dev/null
}

platform_check_image() {
	local board=$(board_name)

	case "$board" in
	chinamobile,gs3101|\
	dasan,h660gm-a-airtel|\
	dasan,h660gm-a-generic|\
	jiofiber,jcow407|\
	jiofiber,jcow414)
		return 0
		;;
	nokia,g1425-mb|\
	nokia,g1425-mb-persistent)
		if ! single_a_layout; then
			echo "ERROR: $board is not running the single-A layout; refusing sysupgrade." >&2
			echo "Use slot_a_install.bin / U-Boot for the persistent layout." >&2
			return 1
		fi
		# The image tar is named for the single-a profile even though the
		# running board_name is shared with the persistent profile.
		nand_do_platform_check "nokia,g1425-mb-single-a" "$1"
		return $?
		;;
	esac

	return 1
}

platform_do_upgrade() {
	local board=$(board_name)

	case "$board" in
	chinamobile,gs3101|\
	dasan,h660gm-a-airtel|\
	dasan,h660gm-a-generic|\
	jiofiber,jcow407|\
	jiofiber,jcow414)
		CI_KERNPART="tclinux_kernel"
		nand_do_upgrade "$1"
		;;
	nokia,g1425-mb|\
	nokia,g1425-mb-persistent)
		if ! single_a_layout; then
			echo "ERROR: refusing sysupgrade on non-single-A layout." >&2
			return 1
		fi
		CI_KERNPART="kernel_a"
		CI_UBIPART="ubi_a"
		CI_ROOTPART="rootfs"
		nand_do_upgrade "$1"
		;;
	esac
}
