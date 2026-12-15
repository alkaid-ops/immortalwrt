# Nokia G-1425-MB GPON: the drivers' fixed facts and the laser-off GPIO
# check, one place. Installed as /lib/g1425mb/gpon.sh by g1425mb-gpon and
# sourced by g1425mb-gpon, g1425mb-gpon-onu and the g1425mb-fibre service
# (g1425mb-gpon-onu depends on g1425mb-gpon). The cortex.gpon rpcd plugin
# (and luci-cortex's cortex.hw) read its NAME=value lines, so keep those
# plain: one per line, no comment after the value, double quotes around
# a value with spaces.
#
# Board roles (G-1425-MB):
#   TX_DISABLE      GPIO16, high = laser off
#   TX_POWER_ENABLE GPIO21, low = supply on, high = off
# The G-2425G had them the other way round; never key the interlock to a
# bare pin number.  Both values can be overridden in
# /etc/config/g1425mb-gpon, section board.

# where the drivers publish their status (<dir>/<device>/status): the
# receive-only and the transmit-capable optics driver, the receive-only
# GPON MAC monitor and the ONU driver
GPON_UX_RX=/sys/bus/i2c/drivers/ux3320b1
GPON_UX_ONU=/sys/bus/i2c/drivers/ux3320-onu
GPON_RXMON=/sys/bus/platform/drivers/gpon-rxmon
GPON_ONU=/sys/bus/platform/drivers/gpon-onu

_gpon_cfg() {
	local v
	command -v uci >/dev/null 2>&1 || return 1
	v=$(uci -q get "g1425mb-gpon.board.$1") || return 1
	case "$v" in ''|*[!0-9]*) return 1 ;; esac
	echo "$v"
}

GPON_TXDIS_GPIO=$(_gpon_cfg tx_disable_gpio)
: "${GPON_TXDIS_GPIO:=16}"
GPON_TXPWR_GPIO=$(_gpon_cfg tx_power_gpio)
: "${GPON_TXPWR_GPIO:=21}"

# the router side of the fibre: the ONU driver's netdev
GPON_NETDEV=pon0

# the kernel modules, as src/Kbuild names them, in load order; unloaded
# in reverse. The receive-only stack, then the transmit-capable one that
# replaces all of it but the I2C master and the optical frontend.
GPON_RX_MODULES="i2c-en7528-sif optical_frontend ux3320 phy-airoha-xpon phy-airoha-xpon-en7528 gpon-rxmon"
GPON_ONU_MODULES="ux3320-onu phy-airoha-xpon-onu phy-airoha-xpon-en7528-onu gpon-onu"

# One GPIO line as the SoC sees it: output enabled (CTRL bits = 01),
# OE set, DATA bit as requested.  Generic over pins 0..31.
gpon_gpio_is() { # pin, high|low
	local pin=$1 level=$2 base=0x1fbf0200 ctrl shift bit
	case "$pin" in ''|*[!0-9]*) return 1 ;; esac
	[ "$pin" -ge 0 ] && [ "$pin" -le 31 ] || return 1
	if [ "$pin" -lt 16 ]; then ctrl=$((base + 0x000)); else ctrl=$((base + 0x020)); fi
	shift=$((2 * (pin % 16)))
	bit=$((1 << pin))
	local c o d line
	if command -v devmem >/dev/null 2>&1; then
		c=$(devmem "$(printf '0x%x' "$ctrl")" 32) &&
		o=$(devmem 0x1fbf0214 32) &&
		d=$(devmem 0x1fbf0204 32) || return 1
		[ $(( (c >> shift) & 3 )) -eq 1 ] || return 1
		[ $(( o & bit )) -ne 0 ] || return 1
		if [ "$level" = high ]; then
			[ $(( d & bit )) -ne 0 ]
		else
			[ $(( d & bit )) -eq 0 ]
		fi
		return
	fi
	# Fallback for images without the BusyBox devmem applet: the
	# kernel's gpio debugfs view shows the same requested output state.
	line=$(grep -E "gpio-$pin " /sys/kernel/debug/gpio 2>/dev/null) || return 1
	case "$level" in
	high) echo "$line" | grep -q 'out hi' ;;
	low)  echo "$line" | grep -q 'out lo' ;;
	*)    return 1 ;;
	esac
}

# TX_DISABLE must be an output driven high.  This is the only gate the
# scripts trust; TX_POWER may be low (supply on) while the laser is still
# off, so it is reported, not required.
txdis_gpio_ok() {
	gpon_gpio_is "$GPON_TXDIS_GPIO" high
}

txpwr_gpio_state() {
	if ! gpon_gpio_is "$GPON_TXPWR_GPIO" high; then
		if gpon_gpio_is "$GPON_TXPWR_GPIO" low; then
			echo "low (supply on)"
		else
			echo "not driven"
		fi
	else
		echo "high (supply off)"
	fi
}

# gpon_unload_order MODULES...: their /proc/modules names, last first
gpon_unload_order() {
	local m r=
	for m in "$@"; do r="$(echo "$m" | tr - _) $r"; done
	echo $r
}
