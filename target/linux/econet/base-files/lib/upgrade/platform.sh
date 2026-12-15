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
		# This board keeps the kernel in a separate MTD partition and the
		# rootfs in UBI (kernel_b + ubi_b). OpenWrt's generic nand_do_upgrade
		# expects the kernel as a UBI volume and would rewrite/destroy the
		# running UBI rootfs. Refuse the unsafe path explicitly.
		echo "ERROR: $board cannot be sysupgraded from the running slot-B system." >&2
		echo "Use the stock A /dev/mtd15 install procedure (docs/17-persistent-install.md)." >&2
		return 1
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
		echo "ERROR: refusing slot-B sysupgrade; use stock A /dev/mtd15 installer." >&2
		return 1
		;;
	esac
}
