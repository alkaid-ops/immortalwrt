#!/bin/sh
# files/g1425mb-omci.uci-defaults (the old IPTV default on the second fibre VLAN becomes
# the voice VLAN) against a fake uci (fake/uci) and the real g1425mb-cwmp
# voip_table() through the host ucode.
#   test-uci-defaults.sh HOST_UCODE_DIR
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
U=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/bin" "$tmp/mods/g1425mb"
ln -s "$root/packages/g1425mb-cwmp/files/cwmp.uc" "$tmp/mods/g1425mb/cwmp.uc"
ln -s "$root/packages/g1425mb-voice/files/voice.uc" "$tmp/mods/g1425mb/voice.uc"
ln -s "$here/fake/uci" "$tmp/bin/uci"
cat >"$tmp/bin/ucode" <<UC
#!/bin/sh
[ -n "\$FAKE_UCODE_FAIL" ] && exit 1
LD_LIBRARY_PATH="$U/lib" exec "$U/bin/ucode" -L "$U/lib/ucode" -L "$tmp/mods" "\$@"
UC
chmod +x "$tmp/bin/ucode"

# the VLAN the script migrates, from the script itself; its table is
# 1000 + VLAN (cwmp.uc voip_table(), restated here as the test's oracle)
vid=$(sed -n 's/^\[ "\$vid" = \([0-9]*\) \].*/\1/p' "$root/packages/g1425mb-omci/files/g1425mb-omci.uci-defaults")
[ -n "$vid" ] || { echo "FAIL no VLAN test in the uci-defaults script"; exit 1; }
want=$((1000 + vid))

pass=0 fail=0
ok() { pass=$((pass + 1)); echo "ok   $1"; }
bad() { fail=$((fail + 1)); echo "FAIL $1"; }

# a router from before the voice-VLAN default: that VLAN set up as IPTV
old() {
	sed "s/@VID@/$vid/g" >"$tmp/uci.json" <<'JSON'
{
 "g1425mb-omci": [ [ "wan", "wan", { "wan2_vlan": "@VID@", "wan2_service": "IPTV" } ] ],
 "network": [ [ "wan", "interface", { "proto": "pppoe", "device": "pon0.100" } ],
              [ "iptv", "interface", { "proto": "dhcp", "device": "pon0.@VID@", "defaultroute": "1" } ] ],
 "firewall": [ [ "zl", "zone", { "name": "lan", "network": [ "lan" ] } ],
               [ "zw", "zone", { "name": "wan", "network": [ "wan", "wan6", "iptv" ] } ] ],
 "igmpproxy": [ [ "up", "phyint", { "network": "iptv", "direction": "upstream" } ] ]
}
JSON
}
run() { (cd "$tmp" && FAKE_UCI="$tmp/uci.json" PATH="$tmp/bin:$PATH" sh "$root/packages/g1425mb-omci/files/g1425mb-omci.uci-defaults"); }
get() { FAKE_UCI="$tmp/uci.json" "$here/fake/uci" -q get "$1" || true; }

old
if run; then
	[ "$(get network.voip.ip4table)" = "$want" ] && [ "$(get network.voip.ip6table)" = "$want" ] &&
		ok "iptv on VLAN $vid becomes voip with table $want (voip_table)" || bad "voip table: '$(get network.voip.ip4table)'"
	[ "$(get network.voip.peerdns)" = 0 ] && [ -z "$(get network.voip.defaultroute)" ] && [ -z "$(get network.iptv.device)" ] &&
		ok "voip: no DNS, no default route, iptv gone" || bad "voip options"
	[ "$(get g1425mb-omci.wan.wan2_service)" = VOIP ] && ok "wan2_service VOIP" || bad "wan2_service"
	[ "$(get firewall.zw.network)" = "wan wan6 voip" ] && ok "wan zone lists voip" || bad "zone: $(get firewall.zw.network)"
	[ "$(get igmpproxy.up.network)" = wan ] && ok "IGMP upstream on wan" || bad "igmpproxy: $(get igmpproxy.up.network)"
else bad "migration exited $?"; fi

# ucode cannot answer: nothing changes, the script stays (exit status != 0)
old
cp "$tmp/uci.json" "$tmp/before.json"
if FAKE_UCODE_FAIL=1 run; then bad "ucode failure: exit 0 (uci-defaults would delete the script)"
else cmp -s "$tmp/uci.json" "$tmp/before.json" && ok "ucode failure: nothing changed, script kept" || bad "ucode failure changed the config"; fi

# another VLAN: left alone
old
sed -i "s/\"$vid\"/\"200\"/" "$tmp/uci.json"
cp "$tmp/uci.json" "$tmp/before.json"
run && cmp -s "$tmp/uci.json" "$tmp/before.json" && ok "VLAN 200: left alone" || bad "VLAN 200 changed"

# files/g1425mb-omci.hw-version: profile.hw_version moves to the identity
hw() { (cd "$tmp" && FAKE_UCI="$tmp/uci.json" PATH="$tmp/bin:$PATH" sh "$root/packages/g1425mb-omci/files/g1425mb-omci.hw-version"); }
cat >"$tmp/uci.json" <<'JSON'
{ "g1425mb-omci": [ [ "profile", "profile", { "hw_version": "DOCHW0000001" } ] ],
  "g1425mb-gpon": [ [ "identity", "identity", { "serial": "TEST12345678" } ] ] }
JSON
hw && [ "$(get g1425mb-gpon.identity.hw_version)" = DOCHW0000001 ] && [ -z "$(get g1425mb-omci.profile.hw_version)" ] &&
	[ "$(get g1425mb-gpon.identity.serial)" = TEST12345678 ] &&
	ok "hw_version moved from the omci profile to the identity" || bad "hw_version move: '$(get g1425mb-gpon.identity.hw_version)'"
cat >"$tmp/uci.json" <<'JSON'
{ "g1425mb-omci": [ [ "profile", "profile", { "hw_version": "DOCHW0000001" } ] ],
  "g1425mb-gpon": [ [ "identity", "identity", { "hw_version": "DOCHW0000002" } ] ] }
JSON
hw && [ "$(get g1425mb-gpon.identity.hw_version)" = DOCHW0000002 ] && [ -z "$(get g1425mb-omci.profile.hw_version)" ] &&
	ok "hw_version: the identity's own value is kept" || bad "hw_version overwrote the identity"
cat >"$tmp/uci.json" <<'JSON'
{ "g1425mb-omci": [ [ "profile", "profile", { } ] ], "g1425mb-gpon": [ ] }
JSON
cp "$tmp/uci.json" "$tmp/before.json"
hw && cmp -s "$tmp/uci.json" "$tmp/before.json" && ok "hw_version: nothing to move, nothing changed" || bad "hw_version: changed a config without the option"

echo "uci-defaults: $pass passed, $fail failed"
[ "$fail" = 0 ]
