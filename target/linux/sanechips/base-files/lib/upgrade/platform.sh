# SPDX-License-Identifier: GPL-2.0-only
REQUIRE_IMAGE_METADATA=1

# The ZTE bootloader (cspboot) boots slot 0 (0x700000-0x2700000 on the chip)
# when its kernel starts with a 32-byte ZTE slot marker and a slot header
# below slot 1 holds the kernel's length and CRC32.  With a rootfs length of
# 0 in the header it checks nothing else.  Otherwise it falls back to the
# stock firmware in slot 1.
#
# Slot 0 holds the kernel and the trailer. UBI is above slot 1: cspboot
# mistakes its erase-counter headers for boot headers and stops scanning
# after two headers, so it must find both genuine slot headers first.
#
# Header layout (little endian):
#   0x34 kernel length (uImage, without the 32-byte marker)
#   0x3c kernel CRC32
#   0x40 rootfs length (0: no rootfs to check)
#   0xa4 CRC32 of header bytes 0x00..0xa3
#   0xf4 header magic
#   0x1f4 image serial
#
# The bootloader boots slot 0 first only while its serial is at least
# slot 1's.

H3600_MARKER="33333333cccccccc88888888dddddddd"
H3600_HDR_MAGIC="333333336666666699999999cccccccc"

# h3600_do_upgrade runs in the sysupgrade stage2 ramfs, which only has the
# tools listed in /lib/upgrade/stage2 (no head, no tr): use dd instead.

h3600_trailer_template() {
	# The first 512 bytes of the factory slot-0 trailer (V9.0.24P5_HOP,
	# ZXHN H1600V9), with the length and CRC fields zeroed.  The rest of
	# the block stays erased.
	printf '\000\000\000\000\000\000\000\000\146\002\000\000\010\000\000\000'
	printf '\126\071\056\060\056\062\064\120\065\137\110\117\120\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\001\000\000\000'
	printf '\000\000\230\001\000\000\000\000\064\002\000\000\000\000\000\000'
	printf '\000\000\000\000\024\002\066\000\000\000\000\000\000\000\160\000'
	printf '\000\000\000\002\000\000\000\000\000\000\000\001\000\000\160\002'
	printf '\000\000\000\002\000\000\000\000\000\000\000\001\132\130\110\116'
	printf '\040\110\061\066\060\060\126\071\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\001\000\000\000'
	printf '\001\000\000\000\000\000\000\000\062\060\062\061\061\061\061\060'
	printf '\061\062\062\060\065\060\000\000\000\000\000\000\377\377\377\377'
	printf '\377\377\377\377\000\000\000\010\000\000\001\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\063\063\063\063\146\146\146\146\231\231\231\231'
	printf '\314\314\314\314\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000\000'
	printf '\000\000\160\000\000\000\160\002\000\000\160\002\000\000\160\004'
	printf '\000\000\000\000\002\000\000\000\000\000\000\000\035\314\131\253'
}

h3600_crc32() {
	# CRC32 of stdin, printed as 4 raw little-endian bytes.  The gzip
	# trailer carries the standard CRC32 of the uncompressed data.
	gzip -c | tail -c 8 | dd bs=4 count=1 2>/dev/null
}

h3600_u32le() {
	local v="$1"

	printf "\\$(printf %03o $((v & 0xff)))\\$(printf %03o $(((v >> 8) & 0xff)))"
	printf "\\$(printf %03o $(((v >> 16) & 0xff)))\\$(printf %03o $(((v >> 24) & 0xff)))"
}

h3600_put() {
	# h3600_put <file> <offset>: copy stdin into <file> at <offset>
	dd of="$1" bs=1 seek="$2" conv=notrunc 2>/dev/null
}

h3600_hex() {
	# h3600_hex <file> <offset> <count>: <count> bytes at <offset> as hex
	dd if="$1" bs=1 skip="$2" count="$3" 2>/dev/null | hexdump -v -e '1/1 "%02x"'
}

h3600_header_serial() {
	# h3600_header_serial <file> <offset>: print the serial of the valid
	# image header at <offset>, nothing if there is none
	local file="$1" off="$2"

	[ "$(h3600_hex "$file" $((off + 0xf4)) 16)" = "$H3600_HDR_MAGIC" ] || return
	[ "$(dd if="$file" bs=1 skip="$off" count=$((0xa4)) 2>/dev/null |
		h3600_crc32 | hexdump -v -e '1/1 "%02x"')" = \
		"$(h3600_hex "$file" $((off + 0xa4)) 4)" ] || return
	dd if="$file" bs=1 skip=$((off + 0x1f4)) count=4 2>/dev/null |
		hexdump -v -e '1/4 "%u"'
}

h3600_partition_serial() {
	# The serial of a valid header in the named physical partition
	local dev size ebs off=0 s

	dev=/dev/mtd$(find_mtd_index "$1")
	[ -c "$dev" ] || return
	size=$(cat /sys/class/mtd/"${dev##*/}"/size)
	ebs=$(cat /sys/class/mtd/"${dev##*/}"/erasesize)
	while [ "$off" -lt "$size" ]; do
		s=$(h3600_header_serial "$dev" "$off")
		[ -n "$s" ] && echo "$s" && return
		off=$((off + ebs))
	done
}

h3600_check_image() {
	local tar_file="$1" board_dir magic ubi klen

	[ "$#" -eq 1 ] || return 1
	[ "$(get_magic_long "$tar_file")" = "73797375" ] || {
		echo "Invalid image: expected an H3600 sysupgrade archive"
		return 1
	}

	ubi=$(find_mtd_index ubi)
	[ -n "$ubi" ] &&
		[ "$(cat /sys/class/mtd/mtd"$ubi"/offset)" = "$((0x4700000))" ] &&
		[ "$(cat /sys/class/mtd/mtd"$ubi"/size)" = "$((0x3900000))" ] &&
		[ "$(cat /sys/class/mtd/mtd"$ubi"/erasesize)" = 131072 ] || {
		echo "Flash layout does not match the H3600; boot the matching initramfs over TFTP before migrating to UBI"
		return 1
	}

	nand_do_platform_check "zte_zxhn-h3600" "$tar_file" || return 1

	board_dir=$(tar tf "$tar_file" | grep -m 1 '^sysupgrade-.*/$')
	case "$board_dir" in
	sysupgrade-zte_zxhn-h3600/|sysupgrade-zte,zxhn-h3600/) ;;
	*)
		echo "Invalid image: expected the H3600 archive directory"
		return 1
		;;
	esac
	magic=$(tar xf "$tar_file" "${board_dir%/}/kernel" -O | \
		dd bs=16 count=1 2>/dev/null | hexdump -v -e '16/1 "%02x"')
	[ "$magic" = "$H3600_MARKER" ] || {
		echo "Invalid image: kernel lacks the ZTE slot marker"
		return 1
	}
	magic=$(tar xf "$tar_file" "${board_dir%/}/kernel" -O | \
		dd bs=1 skip=32 count=4 2>/dev/null | hexdump -v -e '4/1 "%02x"')
	[ "$magic" = "27051956" ] || {
		echo "Invalid image: expected a uImage after the ZTE slot marker"
		return 1
	}
	klen=$(tar xf "$tar_file" "${board_dir%/}/kernel" -O | wc -c)
	[ "$klen" -gt 96 ] && [ "$klen" -le "$((0x400000))" ] || {
		echo "Invalid image: kernel does not fit its 4 MiB partition"
		return 1
	}
	[ "$(identify_tar "$tar_file" cat "${board_dir%/}/root")" = squashfs ] || {
		echo "Invalid image: expected squashfs for the UBI rootfs volume"
		return 1
	}

	return 0
}

h3600_do_upgrade() {
	local tar_file="$1"
	local board_dir kernel serial stock_serial klen trailer=/tmp/h3600-trailer.bin

	board_dir=$(tar tf "$tar_file" | grep -m 1 '^sysupgrade-.*/$')
	kernel="${board_dir%/}/kernel"

	# Keep the layout guard even when sysupgrade was invoked with -F.
	h3600_check_image "$tar_file" || nand_do_upgrade_failed

	# Both genuine headers must precede UBI in the boot-loader scan.
	# Keep slot 0's serial at least as high as stock's, also on migration.
	stock_serial=$(h3600_partition_serial stock)
	[ -n "$stock_serial" ] || {
		echo "No valid stock-slot header found; refusing to write flash"
		nand_do_upgrade_failed
	}
	serial=$(h3600_partition_serial trailer)
	[ -n "$serial" ] || serial=2
	[ "$serial" -ge "$stock_serial" ] || serial="$stock_serial"

	# Clear the old rootfs, misplaced UBI headers and a stock slot 0
	# header left in the gap before sealing the new slot header.
	mtd erase slot0_gap || nand_do_upgrade_failed

	# Invalidate slot 0 first.  If the upgrade is interrupted, the
	# bootloader then falls back to slot 1 instead of booting a
	# half-written kernel.
	mtd erase trailer || nand_do_upgrade_failed

	# The kernel into its partition, the rootfs into its UBI volume
	nand_do_flash_file "$tar_file" || nand_do_upgrade_failed

	# Only the 512-byte header: mtd write pads the block with 0xff and,
	# like the erase above, skips a bad first block of the trailer.
	h3600_trailer_template > "$trailer"
	[ "$(wc -c < "$trailer")" = 512 ] || nand_do_upgrade_failed
	h3600_u32le "$serial" | h3600_put "$trailer" $((0x1f4))
	klen=$(($(tar xf "$tar_file" "$kernel" -O | wc -c) - 32))
	h3600_u32le "$klen" | h3600_put "$trailer" $((0x34))
	tar xf "$tar_file" "$kernel" -O | tail -c +33 | \
		h3600_crc32 | h3600_put "$trailer" $((0x3c))
	h3600_u32le 0 | h3600_put "$trailer" $((0x40))
	dd if="$trailer" bs=$((0xa4)) count=1 2>/dev/null | \
		h3600_crc32 | h3600_put "$trailer" $((0xa4))

	echo "Sealing trailer..."
	mtd write "$trailer" trailer || nand_do_upgrade_failed

	nand_do_upgrade_success
}

# ---------------------------------------------------------------------------
# Skyworth SK-D743S stock U-Boot A/B kernel slots.
#
# Layout (OpenWrt-only phase 1, 7 MTD partitions):
#   kernel0      @ 0x00200000, 32 MiB  (U-Boot raw slot 0, OpenWrt)
#   kernel1      @ 0x02200000, 32 MiB  (U-Boot raw slot 1, stock fallback)
#   others       @ 0x04200000, 6 MiB   (first 4 KiB: BootImageNum=0x0000000X)
#   parameter_tags @ 0x04800000, 4 MiB (factory MAC/SN, read-only)
#   wlan         @ 0x05800000, 4 MiB   (factory WiFi EEPROM, read-only)
#   rootfs_data  @ 0x05c00000, 164 MiB (UBI rootfs_data overlay/data)
# The old usercfg+middleware region (0x04c00000..0x05800000) is an
# unpartitioned gap.
#
# Each slot has a 0x1e0 byte vendor header followed by a Legacy uImage.
# U-Boot reads the selected slot, validates the slot header CRC at 0x118 and
# the uImage CRC at 0x60, and retries the other slot once if the image is
# invalid.  It does NOT revert on a kernel panic/hang, so this updater only
# ever writes the inactive slot, verifies it from NAND, and only then patches
# BootImageNum in "others".  Original stock kernel1 (slot 1, version V1.x) is
# protected as the recovery slot unless /etc/sk-d743s/allow-overwrite-stock
# exists (explicit opt-in after preserving the stock backup elsewhere).
#
# Note: stock U-Boot boots only the raw kernel slot, not a UBI kernel volume.
# The slot kernel must remain self-contained (initramfs); persistent settings
# live in the UBI rootfs_data volume in the 164 MiB rootfs_data partition.
# ---------------------------------------------------------------------------

SKD_SLOT_HDR_SIZE=480
SKD_SLOT_SIZE=33554432
SKD_SLOT_MAGIC="999999994444444455555555aaaaaaaa"
SKD_UIMAGE_MAGIC="27051956"
SKD_STOCK_HDR_PREFIX="56312e"	# "V1." in ASCII hex
SKD_OTHERS_KEY_HEX="426f6f74496d6167654e756d3d3078"	# "BootImageNum=0x"

skd_mtd_attr() { # <partname> <attr> -> prints integer
	local idx
	idx=$(find_mtd_index "$1") || return 1
	[ -n "$idx" ] || return 1
	cat "/sys/class/mtd/mtd$idx/$2" 2>/dev/null
}

skd_layout_check() {
	[ "$(skd_mtd_attr kernel0 offset)" = "2097152" ] && \
	[ "$(skd_mtd_attr kernel0 size)" = "33554432" ] && \
	[ "$(skd_mtd_attr kernel1 offset)" = "35651584" ] && \
	[ "$(skd_mtd_attr kernel1 size)" = "33554432" ] && \
	[ "$(skd_mtd_attr others offset)" = "69206016" ] && \
	[ "$(skd_mtd_attr others size)" = "6291456" ] && \
	[ "$(skd_mtd_attr rootfs_data offset)" = "96468992" ] && \
	[ "$(skd_mtd_attr rootfs_data size)" = "171966464" ] && \
	[ "$(skd_mtd_attr kernel0 erasesize)" = "131072" ]
}

skd_crc32_hex() {
	gzip -c | tail -c 8 | dd bs=4 count=1 2>/dev/null | \
		hexdump -v -e '4/1 "%02x"'
}

# gzip stores the CRC32 in little-endian byte order; Legacy uImage headers
# store their header CRC in big-endian byte order.
skd_rev32_hex() {
	printf '%s' "$1" | sed 's/^\(..\)\(..\)\(..\)\(..\)$/\4\3\2\1/'
}

skd_hex_at() { # <file> <offset> <count>
	dd if="$1" bs=1 skip="$2" count="$3" 2>/dev/null | \
		hexdump -v -e '1/1 "%02x"'
}

skd_u32_at() { # <file> <offset> -> decimal host-endian uint32
	dd if="$1" bs=1 skip="$2" count=4 2>/dev/null | \
		hexdump -v -e '1/4 "%u"'
}

skd_file_crc_range_hex() { # <file> <skip> <len>
	local f="$1" skip="$2" len="$3"

	if [ $((skip % 4)) -eq 0 ] && [ $((len % 4)) -eq 0 ]; then
		dd if="$f" bs=4 skip=$((skip / 4)) count=$((len / 4)) 2>/dev/null
	else
		dd if="$f" bs=1 skip="$skip" count="$len" 2>/dev/null
	fi | skd_crc32_hex
}

skd_dev_uimage_crc_hex() { # <mtd char dev> <uimage len>; uImage starts at 0x1e0
	local dev="$1" len="$2" n r

	n=$((len / 480))
	r=$((len % 480))
	if [ "$r" -eq 0 ]; then
		dd if="$dev" bs=480 skip=1 count="$n" 2>/dev/null | skd_crc32_hex
	else
		{
			dd if="$dev" bs=480 skip=1 count="$n" 2>/dev/null
			dd if="$dev" bs=1 skip=$((480 + n * 480)) count="$r" 2>/dev/null
		} | skd_crc32_hex
	fi
}

skd_check_uimage_head() { # <file> <offset>
	local f="$1" off="$2" tmp="/tmp/sk-uimghdr.$$" hcrc calc magic
	[ "$(skd_hex_at "$f" "$off" 4)" = "$SKD_UIMAGE_MAGIC" ] || {
		echo "SK-D743S: kernel has no Legacy uImage magic at +0x1e0" >&2
		return 1
	}
	dd if="$f" bs=1 skip="$off" count=64 of="$tmp" 2>/dev/null
	[ "$(wc -c < "$tmp")" -eq 64 ] || { rm -f "$tmp"; return 1; }
	printf '\000\000\000\000' |
		dd of="$tmp" bs=1 seek=4 conv=notrunc 2>/dev/null
	hcrc=$(skd_hex_at "$f" $((off + 4)) 4)
	calc=$(skd_rev32_hex "$(dd if="$tmp" bs=1 count=64 2>/dev/null | skd_crc32_hex)")
	rm -f "$tmp"
	[ "$hcrc" = "$calc" ] || {
		echo "SK-D743S: uImage header CRC mismatch" >&2
		return 1
	}
	return 0
}

skd_check_slot_file() { # <slot image file>
	local f="$1" size total ulen off hcrc calc uimcrc magic
	[ -f "$f" ] || return 1
	size=$(wc -c < "$f")
	magic=$(skd_hex_at "$f" 0 16)
	[ "$magic" = "$SKD_SLOT_MAGIC" ] || {
		echo "SK-D743S: slot header magic mismatch" >&2
		return 1
	}
	total=$(skd_u32_at "$f" 84)	# 0x54
	ulen=$(skd_u32_at "$f" 88)	# 0x58
	off=$(skd_u32_at "$f" 92)	# 0x5c
	[ "$off" = "$SKD_SLOT_HDR_SIZE" ] || {
		echo "SK-D743S: slot uImage offset is not 0x1e0" >&2
		return 1
	}
	[ "$ulen" -ge 64 ] || return 1
	[ "$total" = $((SKD_SLOT_HDR_SIZE + ulen)) ] || {
		echo "SK-D743S: slot header total length is inconsistent" >&2
		return 1
	}
	[ "$size" -eq "$total" ] || {
		echo "SK-D743S: kernel file size does not match slot header length" >&2
		return 1
	}
	[ "$total" -le "$SKD_SLOT_SIZE" ] && \
		[ $(( ((total + 15) / 16) * 16 )) -le "$SKD_SLOT_SIZE" ] || {
		echo "SK-D743S: slot image (including U-Boot aligned read) exceeds 32 MiB" >&2
		return 1
	}
	hcrc=$(skd_hex_at "$f" 280 4)	# 0x118
	calc=$(dd if="$f" bs=1 skip=20 count=260 2>/dev/null | skd_crc32_hex)
	[ "$hcrc" = "$calc" ] || {
		echo "SK-D743S: slot header CRC mismatch" >&2
		return 1
	}
	uimcrc=$(skd_hex_at "$f" 96 4)	# 0x60
	calc=$(skd_file_crc_range_hex "$f" 480 "$ulen")
	[ "$uimcrc" = "$calc" ] || {
		echo "SK-D743S: slot uImage CRC mismatch" >&2
		return 1
	}
	skd_check_uimage_head "$f" 480 || return 1
	return 0
}

skd_others_head_file() { # <mtd char dev> <output file>; read first 512 bytes
	dd if="$1" bs=512 count=1 of="$2" 2>/dev/null
	[ "$(wc -c < "$2")" -eq 512 ]
}

skd_others_file_key_offset() { # <file> -> byte offset of BootImageNum hex value
	local f="$1" hex pos
	hex=$(dd if="$f" bs=1 count=512 2>/dev/null | \
		hexdump -v -e '1/1 "%02x"')
	pos=$(awk -v h="$hex" -v p="$SKD_OTHERS_KEY_HEX" \
		'BEGIN { print index(h, p) }')
	[ -n "$pos" ] && [ "$pos" -gt 0 ] || return 1
	echo $(( (pos - 1) / 2 + 15 ))
}

skd_others_parse_file() { # <file with first 512 bytes> -> prints 0/1
	local f="$1" voff digits
	voff=$(skd_others_file_key_offset "$f") || return 1
	digits=$(dd if="$f" bs=1 skip="$voff" count=8 2>/dev/null)
	case "$digits" in
	0x*|*[!0-9a-fA-F]*) return 1 ;;
	esac
	case "$digits" in
	00000000) echo 0 ;;
	00000001) echo 1 ;;
	*) return 1 ;;
	esac
}

skd_others_bootnum() {
	local idx dev tmp val
	idx=$(find_mtd_index others) || return 1
	[ -n "$idx" ] || return 1
	dev="/dev/mtd$idx"
	[ -c "$dev" ] || return 1
	tmp="/tmp/sk-others-head.$$"
	skd_others_head_file "$dev" "$tmp" || { rm -f "$tmp"; return 1; }
	val=$(skd_others_parse_file "$tmp" 2>/dev/null)
	rm -f "$tmp"
	[ -n "$val" ] && echo "$val"
}

skd_part_read_head() { # <partname> <dest 0x1e0 file>
	local idx dev
	idx=$(find_mtd_index "$1") || return 1
	[ -n "$idx" ] || return 1
	dev="/dev/mtd$idx"
	[ -c "$dev" ] || return 1
	dd if="$dev" bs=1 count=480 of="$2" 2>/dev/null
	[ "$(wc -c < "$2")" -eq 480 ]
}

skd_part_is_stock() { # <partname>
	local tmp="/tmp/sk-stockhdr.$$" rc=1 magic prefix
	if skd_part_read_head "$1" "$tmp"; then
		magic=$(skd_hex_at "$tmp" 0 16)
		prefix=$(skd_hex_at "$tmp" 36 3)
		if [ "$magic" = "$SKD_SLOT_MAGIC" ] && \
		   [ "$prefix" = "$SKD_STOCK_HDR_PREFIX" ]; then
			rc=0
		fi
	fi
	rm -f "$tmp"
	return $rc
}

skd_part_valid() { # <partname>: validate header + full uImage CRC from NAND
	local part="$1" idx dev tmp total ulen off hcrc calc uimcrc uimhead
	idx=$(find_mtd_index "$part") || return 1
	[ -n "$idx" ] || return 1
	dev="/dev/mtd$idx"
	tmp="/tmp/sk-validhdr.$$"
	skd_part_read_head "$part" "$tmp" || { rm -f "$tmp"; return 1; }
	[ "$(skd_hex_at "$tmp" 0 16)" = "$SKD_SLOT_MAGIC" ] || { rm -f "$tmp"; return 1; }
	total=$(skd_u32_at "$tmp" 84)
	ulen=$(skd_u32_at "$tmp" 88)
	off=$(skd_u32_at "$tmp" 92)
	[ "$off" = "$SKD_SLOT_HDR_SIZE" ] && [ "$ulen" -ge 64 ] && \
		[ "$total" = $((SKD_SLOT_HDR_SIZE + ulen)) ] && \
		[ "$total" -le "$SKD_SLOT_SIZE" ] && \
		[ $(( ((total + 15) / 16) * 16 )) -le "$SKD_SLOT_SIZE" ] || { rm -f "$tmp"; return 1; }
	hcrc=$(skd_hex_at "$tmp" 280 4)
	calc=$(dd if="$tmp" bs=1 skip=20 count=260 2>/dev/null | skd_crc32_hex)
	[ "$hcrc" = "$calc" ] || { rm -f "$tmp"; return 1; }
	uimcrc=$(skd_hex_at "$tmp" 96 4)
	uimhead="/tmp/sk-validuimg.$$"
	dd if="$dev" bs=1 skip=480 count=64 of="$uimhead" 2>/dev/null
	[ "$(wc -c < "$uimhead")" -eq 64 ] || { rm -f "$tmp" "$uimhead"; return 1; }
	[ "$(skd_hex_at "$uimhead" 0 4)" = "$SKD_UIMAGE_MAGIC" ] || { rm -f "$tmp" "$uimhead"; return 1; }
	hcrc=$(skd_hex_at "$uimhead" 4 4)
	printf '\000\000\000\000' | dd of="$uimhead" bs=1 seek=4 conv=notrunc 2>/dev/null
	calc=$(skd_rev32_hex "$(dd if="$uimhead" bs=1 count=64 2>/dev/null | skd_crc32_hex)")
	[ "$hcrc" = "$calc" ] || { rm -f "$tmp" "$uimhead"; return 1; }
	rm -f "$tmp" "$uimhead"
	calc=$(skd_dev_uimage_crc_hex "$dev" "$ulen")
	[ "$uimcrc" = "$calc" ]
}

skd_others_set_bootnum() { # <0|1>
	local target="$1" idx dev blk tmp voff new positions
	[ "$target" = "0" ] || [ "$target" = "1" ] || return 1
	idx=$(find_mtd_index others) || return 1
	[ -n "$idx" ] || return 1
	dev="/dev/mtd$idx"
	[ -c "$dev" ] || return 1
	blk="/tmp/sk-others.$$"
	tmp="/tmp/sk-others-head.$$"
	# Preserve the complete first 128 KiB erase block; only BootImageNum's
	# eight hex digits are changed.  The rest of the 6 MiB partition is not
	# touched (mtd only writes the 128 KiB file from offset 0).
	dd if="$dev" bs=131072 count=1 of="$blk" 2>/dev/null
	[ "$(wc -c < "$blk")" -eq 131072 ] || { rm -f "$blk"; return 1; }
	dd if="$blk" bs=1 count=512 of="$tmp" 2>/dev/null
	voff=$(skd_others_file_key_offset "$tmp") || { rm -f "$blk" "$tmp"; return 1; }
	rm -f "$tmp"
	new=$(printf '%08x' "$target")
	printf '%s' "$new" | dd of="$blk" bs=1 seek="$voff" conv=notrunc 2>/dev/null
	# Sanity-check the patched block before erasing/writing NAND.
	[ "$(skd_others_parse_file "$blk" 2>/dev/null)" = "$target" ] || {
		rm -f "$blk"; return 1
	}
	mtd write "$blk" others || { rm -f "$blk"; return 1; }
	rm -f "$blk"
	sync
	[ "$(skd_others_bootnum 2>/dev/null)" = "$target" ]
}

skd_upgrade_failed() {
	sync
	echo "sysupgrade failed"
	umount -a
	reboot -f
}

skd_do_upgrade() { # <sysupgrade tar>
	local tar_file="$1" board_dir kernel ktmp bootnum active target target_part

	skd_layout_check || skd_upgrade_failed
	ktmp="/tmp/sk-kernel.$$"
	board_dir=$(tar tf "$tar_file" | grep -m 1 '^sysupgrade-.*/$')
	[ -n "$board_dir" ] || skd_upgrade_failed
	kernel="${board_dir%/}/kernel"
	tar xf "$tar_file" "$kernel" -O > "$ktmp" 2>/dev/null || skd_upgrade_failed
	skd_check_slot_file "$ktmp" || skd_upgrade_failed

	bootnum=$(skd_others_bootnum 2>/dev/null)
	case "$bootnum" in 0|1) ;; *) bootnum=0 ;; esac
	active="$bootnum"
	# U-Boot falls back to the other slot when the selected image is invalid;
	# mirror that fallback when choosing the really active slot.
	if ! skd_part_valid "kernel$active"; then
		if skd_part_valid "kernel$((1 - active))"; then
			active=$((1 - active))
		fi
	fi
	target=$((1 - active))
	target_part="kernel$target"

	if [ "$target_part" = "kernel1" ] && skd_part_is_stock kernel1 && \
	   [ ! -e /etc/sk-d743s/allow-overwrite-stock ]; then
		rm -f "$ktmp"
		echo "SK-D743S: refusing to overwrite stock fallback slot kernel1" >&2
		echo "SK-D743S: remove/disable this guard only after storing a stock backup" >&2
		skd_upgrade_failed
	fi

	echo "SK-D743S: writing slot $target ($target_part)"
	mtd write "$ktmp" "$target_part" || { rm -f "$ktmp"; skd_upgrade_failed; }
	rm -f "$ktmp"
	sync
	if ! skd_part_valid "$target_part"; then
		echo "SK-D743S: readback validation failed; BootImageNum left unchanged" >&2
		skd_upgrade_failed
	fi
	if ! skd_others_set_bootnum "$target"; then
		echo "SK-D743S: failed to update BootImageNum; BootImageNum left on old slot" >&2
		skd_upgrade_failed
	fi
	sync
	echo "SK-D743S: slot $target written and verified; BootImageNum=$target; rebooting"
	umount -a
	reboot -f
}

skd_check_image() {
	local tar_file="$1" board_dir kernel ktmp rc
	[ "$#" -eq 1 ] || return 1
	[ "$(get_magic_long "$tar_file")" = "73797375" ] || {
		echo "Invalid image: expected a sysupgrade tar archive" >&2
		return 1
	}
	nand_do_platform_check "skyworth_sk-d743s" "$tar_file" || return 1
	board_dir=$(tar tf "$tar_file" | grep -m 1 '^sysupgrade-.*/$')
	case "$board_dir" in
	sysupgrade-skyworth_sk-d743s/|sysupgrade-skyworth,sk-d743s/) ;;
	*)
		echo "Invalid image: unexpected sysupgrade archive directory" >&2
		return 1
		;;
	esac
	skd_layout_check || {
		echo "SK-D743S: unexpected MTD layout; refusing to write flash" >&2
		return 1
	}
	ktmp="/tmp/sk-check-kernel.$$"
	tar xf "$tar_file" "${board_dir%/}/kernel" -O > "$ktmp" 2>/dev/null || {
		rm -f "$ktmp"
		echo "Invalid image: failed to extract kernel" >&2
		return 1
	}
	skd_check_slot_file "$ktmp"
	rc=$?
	rm -f "$ktmp"
	return $rc
}

platform_check_image() {
	local board=$(board_name)

	case "$board" in
	zte,zxhn-h3600)
		h3600_check_image "$1"
		return $?
		;;
	skyworth,sk-d743s)
		# The guarded slot updater below is kept for later hardware
		# validation, but remains locked off by default. Even optional
		# logic must not write flash until the stock U-Boot slot boot,
		# sysupgrade path and NAND write/readback have been verified on
		# the real unit.
		if [ ! -e /etc/sk-d743s/allow-sysupgrade ]; then
			echo "SK-D743S: firmware flashing is disabled until verified on hardware"
			echo "SK-D743S: create /etc/sk-d743s/allow-sysupgrade only after RAM-boot validation"
			return 74
		fi
		skd_check_image "$1"
		return $?
		;;
	esac

	return 0
}

platform_do_upgrade() {
	local board=$(board_name)

	case "$board" in
	zte,zxhn-h3600)
		h3600_do_upgrade "$1"
		;;
	skyworth,sk-d743s)
		if [ ! -e /etc/sk-d743s/allow-sysupgrade ]; then
			echo "SK-D743S: refusing to write flash (missing /etc/sk-d743s/allow-sysupgrade)" >&2
			skd_upgrade_failed
			return 1
		fi
		skd_do_upgrade "$1"
		;;
	*)
		default_do_upgrade "$1"
		;;
	esac
}
