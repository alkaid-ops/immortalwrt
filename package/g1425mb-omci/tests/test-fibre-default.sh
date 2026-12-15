#!/bin/sh
# Host test of the first-boot fibre default (files/g1425mb-omci.fibre-default)
# with a stand-in uci (one "key=value" line per option in $DB).
set -e
here=$(cd "$(dirname "$0")" && pwd)
S="$here/../files/g1425mb-omci.fibre-default"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/bin" "$tmp/root/etc/init.d"
cat > "$tmp/bin/uci" <<'EOU'
#!/bin/sh
[ "$1" = -q ] && shift
case "$1" in
get) v=$(grep "^$2=" "$DB" | tail -1 | cut -d= -f2-); [ -n "$v" ] && echo "$v" || exit 1 ;;
set) echo "$2" >> "$DB" ;;
commit) echo "commit $2" >> "$DB.log" ;;
esac
EOU
chmod +x "$tmp/bin/uci"
pass=0 fail=0
ok() { if eval "$1"; then pass=$((pass + 1)); else fail=$((fail + 1)); echo "FAIL: $2" >&2; fi; }
run() { # initial uci lines, fibre service present (1/0)
	printf '%s' "$1" > "$tmp/db"; : > "$tmp/db.log"
	if [ "$2" = 1 ]; then : > "$tmp/root/etc/init.d/g1425mb-fibre"; chmod +x "$tmp/root/etc/init.d/g1425mb-fibre"; else rm -f "$tmp/root/etc/init.d/g1425mb-fibre"; fi
	DB="$tmp/db" G1425MB_TEST_ROOT="$tmp/root" PATH="$tmp/bin:$PATH" sh "$S"
}
has() { grep -qx "$1" "$tmp/db"; }

run '' 1
ok '! has network.wan=interface && ! has g1425mb-omci.main.enabled=1' "fresh router, fibre service off: nothing changes"
run 'g1425mb-fibre.main.enabled=1
' 1
ok 'has network.wan=interface && has network.wan.device=pon0 && has network.wan.proto=dhcp && has g1425mb-omci.main.enabled=1' "fibre explicitly enabled: WAN on the fibre, ONU on"
ok 'grep -qx "commit network" "$tmp/db.log" && grep -qx "commit g1425mb-omci" "$tmp/db.log"' "fibre explicitly enabled: committed"
run 'cortex.setup.done=1
g1425mb-fibre.main.enabled=1
' 1
ok '! has network.wan.device=pon0 && ! has g1425mb-omci.main.enabled=1' "setup done: nothing changes"
run 'network.wan=interface
g1425mb-fibre.main.enabled=1
' 1
ok '! has network.wan.device=pon0 && ! has g1425mb-omci.main.enabled=1' "a WAN already: nothing changes"
run 'g1425mb-fibre.main.enabled=1
' 0
ok '! has network.wan=interface' "no fibre service installed: nothing changes"
echo "fibre default: $pass passed, $fail failed"
[ $fail = 0 ]
