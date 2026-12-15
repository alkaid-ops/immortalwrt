#!/bin/sh
# Nokia G-1425-MB GPON, receive-only bring-up helper. Nothing here runs at boot.
#
#   g1425mb-gpon laser          check that the laser is held off (GPIO$GPON_TXDIS_GPIO + optics)
#   g1425mb-gpon softdis        UX3320 0x6e <- 0x42 (stock value: soft TX disable on)
#   g1425mb-gpon rxinit FILE..  UX3320 receive-side volatile init, one batch per file
#                              ("B RR VV" hex lines; bank 6 APD table, non-TX bank 3)
#   g1425mb-gpon load optics    I2C master + UX3320 (read-only)
#   g1425mb-gpon load phy       + PON PHY, started by gpon-rxmon with mac=0
#   g1425mb-gpon load mac       + GPON MAC downstream monitor (held at O2)
#   g1425mb-gpon unload         remove every GPON module (MAC, PHY, optics, I2C)
#   g1425mb-gpon status         status of whatever is loaded
#
# Extra module options for the PHY: PHY_OPTS="pon_pinmux=1" g1425mb-gpon load phy
# (routes pads 17-20 to the PHY, GPIO18 included: only with the owner's OK)
# The modules are built RX-only (g1425mb_rx_only.h): no code path in them can
# enable the laser, and gpon-rxmon refuses to start unless GPIO$GPON_TXDIS_GPIO is driven
# high and the optics report TX disabled.

MODDIR=${MODDIR:-/lib/modules/$(uname -r)}
# the drivers' paths, module names, the TX_DISABLE GPIO and
# txdis_gpio_ok(): package g1425mb-gpon's include
GPON_SH=/lib/g1425mb/gpon.sh
[ -r "$GPON_SH" ] || { echo "g1425mb-gpon: $GPON_SH is missing (package g1425mb-gpon): nothing done" >&2; exit 1; }
. "$GPON_SH"
UX=$GPON_UX_RX
RXMON=$GPON_RXMON

die() { echo "g1425mb-gpon: $*" >&2; mark "failed: $*"; exit 1; }
# Marker in the kernel log (and so in ramoops) before every step.
mark() { echo "gpon-step: $*" > /dev/kmsg 2>/dev/null; }

ux_status() {
	local f
	for f in "$UX"/*/status; do [ -r "$f" ] && { cat "$f"; return 0; }; done
	return 1
}

rxmon_status() {
	local f
	for f in "$RXMON"/*/status; do [ -r "$f" ] && { cat "$f"; return 0; }; done
	return 1
}

laser() {
	local st pin soft
	if txdis_gpio_ok; then
		echo "GPIO$GPON_TXDIS_GPIO TX_DISABLE: output, driven high (laser off)"
	else
		echo "GPIO$GPON_TXDIS_GPIO TX_DISABLE: NOT driven high"
		return 1
	fi
	grep -E "gpio-$GPON_TXDIS_GPIO " /sys/kernel/debug/gpio 2>/dev/null
	st=$(ux_status 2>/dev/null) || { echo "UX3320 not loaded: chip-side check unavailable"; return 0; }
	pin=$(echo "$st" | sed -n 's/^tx_disable_pin=//p')
	soft=$(echo "$st" | sed -n 's/^soft_tx_disable=//p')
	# A2 0x6e bit 7 (pin sense) only reads 1 once stock's volatile chip
	# configuration is loaded; after a power cycle the chip is blank and
	# reports 0 although GPIO$GPON_TXDIS_GPIO is high (notes/research/gpon.md 12.9). So
	# the optics must report TX disabled by the pin bit or the soft bit.
	[ "$pin" = 1 ] && echo "UX3320 sees TX_DISABLE asserted (A2 0x6e bit 7)"
	[ "$soft" = 1 ] && echo "UX3320 soft TX disable on (A2 0x6e bit 6)"
	if [ "$pin" != 1 ] && [ "$soft" != 1 ]; then
		echo "UX3320 reports TX enabled (pin sense 0, soft TX disable 0): run 'g1425mb-gpon softdis'"
		return 1
	fi
	[ "$pin" = 1 ] || echo "note: UX3320 pin sense 0 (chip configuration not loaded)"
	return 0
}

# Stock's volatile runtime value 0x42 for A2 0x6e: soft TX disable on.
softdis() {
	local f
	for f in "$UX"/*/rx_ctrl; do
		[ -w "$f" ] || continue
		mark "ux3320 0x6e <- 0x42 (soft TX disable)"
		echo 1 > "$f" || die "rx_ctrl write failed"
		sleep 1
		ux_status | grep -q '^soft_tx_disable=1$' || die "soft TX disable did not stick"
		return 0
	done
	die "ux3320 not loaded"
}

# Bias and TX power must read 0 and the optics must report TX disabled.
tx_zero() {
	local st
	st=$(ux_status) || return 1
	echo "$st" | grep -q '^bias_ua=0$' && echo "$st" | grep -q '^tx_power_nw=0$' &&
		echo "$st" | grep -q '^tx_enabled=0$'
}

rxinit() {
	local dev f
	for dev in "$UX"/*/rx_init; do [ -w "$dev" ] && break; done
	[ -w "$dev" ] || die "ux3320 (with rx_init) not loaded"
	txdis_gpio_ok || die "GPIO$GPON_TXDIS_GPIO is not driven high"
	ux_status | grep -q '^soft_tx_disable=1$' || softdis
	tx_zero || die "bias/TX power not 0 before rx_init"
	for f in "$@"; do
		[ -r "$f" ] || die "no file $f"
		mark "ux3320 rx_init batch $(basename "$f") ($(wc -l < "$f") registers)"
		cat "$f" > "$dev" || die "rx_init batch $f refused or rolled back (see dmesg)"
		sleep 1
		txdis_gpio_ok || die "GPIO$GPON_TXDIS_GPIO not driven high after $f"
		tx_zero || die "bias/TX power not 0 after $f: stopping"
		echo "batch $(basename "$f"): written; bias 0, TX power 0, TX disabled"
	done
}

ins() {
	local m=$1; shift
	mark "insmod $m $*"
	grep -q "^$(echo "$m" | tr - _) " /proc/modules && return 0
	insmod "$MODDIR/$m.ko" "$@" || die "insmod $m failed"
}

load() {
	txdis_gpio_ok || die "GPIO$GPON_TXDIS_GPIO is not driven high: refusing to load anything"
	case "$1" in
	optics|phy|mac) ;;
	*) die "load optics|phy|mac" ;;
	esac
	ins i2c-en7528-sif
	ins optical_frontend
	ins ux3320
	mark "laser-off check"
	sleep 1
	ux_status >/dev/null || die "ux3320 did not bind (see dmesg); not going further"
	ux_status | grep -q '^soft_tx_disable=1$' || softdis
	laser || die "laser-off check failed after loading the optics driver"
	ux_status | grep -q '^tx_enabled=0$' || die "UX3320 does not report TX disabled: not going further"
	[ "$1" = optics ] && return 0
	ins phy-airoha-xpon $PHY_OPTS
	ins phy-airoha-xpon-en7528
	if grep -q "^gpon_rxmon " /proc/modules; then
		rmmod gpon-rxmon || die "rmmod gpon-rxmon failed"
	fi
	if [ "$1" = phy ]; then
		ins gpon-rxmon mac=0
	else
		ins gpon-rxmon mac=1
	fi
}

unload() {
	local m
	for m in $(gpon_unload_order $GPON_RX_MODULES); do
		grep -q "^$m " /proc/modules && { mark "rmmod $m"; rmmod "$m"; }
	done
	laser
}

status() {
	echo "== laser"; laser
	echo "== optics"; ux_status || echo "(ux3320 not loaded)"
	echo "== gpon-rxmon"; rxmon_status || echo "(gpon-rxmon not loaded)"
}

case "$1" in
	laser) laser ;;
	softdis) softdis ;;
	rxinit) shift; rxinit "$@" ;;
	load) load "$2" ;;
	unload) unload ;;
	status|"") status ;;
	*) sed -n '2,16p' "$0"; exit 1 ;;
esac
