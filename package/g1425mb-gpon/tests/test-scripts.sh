#!/bin/sh
# Host test for the GPON shell tools (g1425mb-gpon, g1425mb-gpon-onu and the
# g1425mb-fibre service): each scenario runs the shipped script against a
# fake /sys, /proc/modules and devmem, and its trace (every devmem read,
# insmod, rmmod and kernel-log mark, its output and exit code) must equal
# tests/expected/<scenario>.trace, recorded from the scripts as they were
# before their paths, module names and GPIO check moved into
# files/gpon.sh. Nothing touches the host's modules, GPIOs or /dev/mem.
#
#   sh test-scripts.sh            check
#   sh test-scripts.sh --record   rewrite tests/expected (review the diff)
here=$(cd "$(dirname "$0")" && pwd)
pkg=$(cd "$here/.." && pwd)
onu=$(cd "$pkg/../g1425mb-gpon-onu" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
F=$tmp/fake
B=$tmp/bin
record=
[ "$1" = --record ] && record=1
passed=0 failed=0

# the scripts with every absolute path moved under $F (and $B for the
# tools they call); the kernel-log marks go to the trace
fake() {
	sed -e "s#> /dev/kmsg#>> $F/trace#g" \
		-e "s#/sys/#$F/sys/#g" -e "s#/proc/modules#$F/modules#g" -e "s#/proc/mtd#$F/mtd#g" \
		-e "s#/lib/g1425mb/#$B/lib/#g" -e "s#/usr/sbin/#$B/#g" -e "s#/etc/init.d/#$B/#g" \
		-e "s#/var/run/#$F/run/#g" -e "s#exec sleep 2147483647#exit 0#g" "$1" > "$2"
}

mkdir -p "$B/lib"
fake "$pkg/files/g1425mb-gpon.sh" "$B/g1425mb-gpon"
fake "$onu/files/g1425mb-gpon-onu.sh" "$B/g1425mb-gpon-onu"
fake "$onu/files/g1425mb-fibre.sh" "$B/g1425mb-fibre"
[ -f "$pkg/files/gpon.sh" ] && fake "$pkg/files/gpon.sh" "$B/lib/gpon.sh"
printf '#!/bin/sh\necho "omci $*" >> %s/trace\n' "$F" > "$B/g1425mb-omci"

# stubs every script gets (sourced before it)
cat > "$B/stubs" <<EOF
F=$F
MODDIR=/MOD
EOF
cat >> "$B/stubs" <<'EOF'
devmem() {
	echo "devmem $*" >> "$F/trace"
	case $1 in
	0x1fbf0200) echo "${GPIO_CTRL0:-0x1}" ;;
	0x1fbf0220) echo "${GPIO_CTRL1:-0x401}" ;;
	*) echo "${GPIO_BITS:-0x210000}" ;;
	esac
}
status_file() { # dir, lines...
	local d=$1; shift
	mkdir -p "$d"
	printf '%s\n' "$@" > "$d/status"
}
insmod() {
	local m=${1##*/}; shift
	m=${m%.ko}
	echo "insmod $m $*" >> "$F/trace"
	m=$(echo "$m" | tr - _)
	echo "$m 1 0 - Live 0x0" >> "$F/modules"
	case $m in
	ux3320) status_file "$F/sys/bus/i2c/drivers/ux3320b1/0-0050" driver='ux3320 0.1-rx' \
		chip_id=UX3320S0 soft_tx_disable=1 tx_disable_pin=1 tx_enabled=0 bias_ua=0 tx_power_nw=0
		: > "$F/sys/bus/i2c/drivers/ux3320b1/0-0050/rx_init"
		: > "$F/sys/bus/i2c/drivers/ux3320b1/0-0050/rx_ctrl" ;;
	ux3320_onu) status_file "$F/sys/bus/i2c/drivers/ux3320-onu/0-0050" driver='ux3320 0.2-onu' \
		chip_id=UX3320S0 soft_tx_disable=1 tx_enabled=0 ;;
	gpon_rxmon) status_file "$F/sys/bus/platform/drivers/gpon-rxmon/1fb64000.pon" driver='gpon-rxmon 0.1-rx' sync=0 ;;
	gpon_onu) mkdir -p "$F/sys/bus/platform/drivers/gpon-onu/module"
		status_file "$F/sys/bus/platform/drivers/gpon-onu/1fb64000.pon" state=O2 laser=off \
			armed=0 synced="${ONU_SYNCED:-1}" identity_loaded=1 identity_source=ri halted="${ONU_HALTED:-0}" \
			halt_reason=test onu_id=1
		: > "$F/sys/bus/platform/drivers/gpon-onu/1fb64000.pon/arm" ;;
	esac
}
rmmod() {
	echo "rmmod $*" >> "$F/trace"
	grep -v "^$1 " "$F/modules" > "$F/modules.new"; mv "$F/modules.new" "$F/modules"
	case $1 in
	ux3320) rm -rf "$F/sys/bus/i2c/drivers/ux3320b1" ;;
	ux3320_onu) rm -rf "$F/sys/bus/i2c/drivers/ux3320-onu" ;;
	gpon_rxmon) rm -rf "$F/sys/bus/platform/drivers/gpon-rxmon" ;;
	gpon_onu) rm -rf "$F/sys/bus/platform/drivers/gpon-onu" ;;
	esac
}
modprobe() { echo "modprobe $*" >> "$F/trace"; }
ip() { echo "ip $*" >> "$F/trace"; }
logger() { echo "logger $*" >> "$F/trace"; }
uci() { :; }
uname() { echo 0.0.0; }
sleep() {
	SLEEPS=$((${SLEEPS:-0} + 1))
	[ "$SLEEPS" -gt "${MAX_SLEEPS:-1000}" ] && { echo "(stopped after $SLEEPS sleeps)" >> "$F/trace"; exit 0; }
	:
}
EOF
# a tool another script calls runs with the same stubs
for t in g1425mb-gpon g1425mb-gpon-onu; do
	mv "$B/$t" "$B/$t.sh"
	printf '#!/bin/sh\n. %s/stubs\n. %s/%s.sh\n' "$B" "$B" "$t" > "$B/$t"
	chmod +x "$B/$t"
done
chmod +x "$B/g1425mb-omci"

# run NAME TOOL ARGS...: a fresh fake root unless KEEP=1
run() {
	local name=$1 tool=$2 rc
	shift 2
	if [ -z "$KEEP" ]; then
		rm -rf "$F"
		mkdir -p "$F/sys/kernel/debug" "$F/run"
		: > "$F/modules"
		printf ' gpio-16  (                    |tx-disable          ) out hi\n' > "$F/sys/kernel/debug/gpio"
	fi
	: > "$F/trace"
	(
		cd "$tmp" || exit 1
		if [ "$tool" = g1425mb-fibre ]; then
			# shellcheck disable=SC1090
			sh -c 's=$1 t=$2; shift 2; . "$s"; . "$t"' sh "$B/stubs" "$B/g1425mb-fibre" > "$F/out" 2>&1
		else
			# dash's "." takes no arguments, so the tool's arguments
			# are set as the positional parameters before it is sourced
			sh -c 's=$1 t=$2; shift 2; . "$s"; . "$t"' sh "$B/stubs" "$B/$tool.sh" "$@" > "$F/out" 2>&1
		fi
	)
	rc=$?
	{ echo "== trace"; cat "$F/trace"; echo "== output"; cat "$F/out"; echo "== exit $rc"; } |
		sed "s#$F#@#g; s#$B#@bin#g; s#$tmp#@tmp#g" > "$tmp/got"
	if [ -n "$record" ]; then
		mkdir -p "$here/expected"
		cp "$tmp/got" "$here/expected/$name.trace"
		echo "recorded $name"
	elif cmp -s "$tmp/got" "$here/expected/$name.trace"; then
		passed=$((passed + 1))
	else
		failed=$((failed + 1))
		echo "FAIL: $name" >&2
		diff -u "$here/expected/$name.trace" "$tmp/got" >&2
	fi
}

# g1425mb-gpon (receive-only tools)
run gpon-laser g1425mb-gpon laser
run gpon-load-optics g1425mb-gpon load optics
run gpon-load-phy g1425mb-gpon load phy
run gpon-load-mac g1425mb-gpon load mac
KEEP=1 run gpon-unload g1425mb-gpon unload
GPIO_BITS=0 run gpon-load-gpio-low g1425mb-gpon load mac
run gpon-status-empty g1425mb-gpon status
printf '6 00 01\n' > "$tmp/bank6.txt"
KEEP= run gpon-load-optics-2 g1425mb-gpon load optics
KEEP=1 run gpon-rxinit g1425mb-gpon rxinit "$tmp/bank6.txt"
KEEP=1 run gpon-status g1425mb-gpon status

# g1425mb-gpon-onu (transmit-capable driver), from the optics loaded
run onu-load-no-i2c g1425mb-gpon-onu load
run onu-prep g1425mb-gpon load mac
KEEP=1 run onu-load g1425mb-gpon-onu load
KEEP=1 run onu-arm g1425mb-gpon-onu arm
KEEP=1 run onu-disarm g1425mb-gpon-onu disarm
KEEP=1 run onu-status g1425mb-gpon-onu status
KEEP=1 run onu-halt g1425mb-gpon-onu halt
KEEP=1 run onu-unload g1425mb-gpon-onu unload

# g1425mb-fibre: a cold start up to the watch loop, and a halted ONU
mkdir -p "$tmp/rxinit"
printf '6 00 01\n' > "$tmp/rxinit/bank6.txt"
printf '3 00 01\n' > "$tmp/rxinit/bank3.txt"
RXINIT_DIR=$tmp/rxinit MAX_SLEEPS=6 run fibre-cold g1425mb-fibre
RXINIT_DIR=$tmp/rxinit ONU_HALTED=1 run fibre-halted g1425mb-fibre
RXINIT_DIR=$tmp/rxinit ONU_SYNCED=0 MAX_SLEEPS=6 run fibre-no-signal g1425mb-fibre

# without the include every tool stops before it touches anything
if [ -f "$B/lib/gpon.sh" ]; then
	mv "$B/lib/gpon.sh" "$B/lib/gpon.sh.away"
	run no-include-gpon g1425mb-gpon load mac
	run no-include-onu g1425mb-gpon-onu load
	RXINIT_DIR=$tmp/rxinit run no-include-fibre g1425mb-fibre
	mv "$B/lib/gpon.sh.away" "$B/lib/gpon.sh"
fi

# g1425mb-fibre.init wan_on_pon: an interface on gpon.sh's GPON_NETDEV
# (pon0) or a VLAN on it, against a fake "uci show network"
sed -n '/^wan_on_pon() {/,/^}/p' "$onu/files/g1425mb-fibre.init" > "$tmp/wan_on_pon"
wop() { # name, want (0 on the fibre, 1 not), uci show lines...
	local name=$1 want=$2 got
	shift 2
	printf '%s\n' "$@" > "$tmp/uci-network"
	got=$(uci() { cat "$tmp/uci-network"; }; . "$pkg/files/gpon.sh"; . "$tmp/wan_on_pon"; wan_on_pon; echo $?)
	if [ "$got" = "$want" ]; then
		passed=$((passed + 1))
	else
		echo "FAIL wan_on_pon $name: $got, want $want"
		failed=$((failed + 1))
	fi
}
if [ -z "$record" ]; then
	wop pon0 0 "network.wan=interface" "network.wan.device='pon0'"
	wop vlan 0 "network.lan.device='br-lan'" "network.internet.device='pon0.100'"
	wop eth 1 "network.wan.device='eth0'" "network.wan6.device='@wan'"
	wop other-vlan 1 "network.wan.device='eth0.100'" "network.x.device='pon00'"
fi

[ -n "$record" ] && exit 0
echo "g1425mb-gpon scripts: $passed passed, $failed failed"
[ "$failed" = 0 ]
