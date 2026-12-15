#!/bin/sh
# omci-apply.uc against the real g1425mb-cwmp planner, uci stubbed (the
# g1425mb-cwmp test stub: committed state in $G1425MB_CWMP_TEST_ROOT/uci.json).
#   test-apply.sh HOST_UCODE_DIR DATAPATH_JSON
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
U=$1 DP=$2
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
passed=0 failed=0
mkdir -p "$tmp/mods/g1425mb" "$tmp/state" "$tmp/root"
ln -s "$root/packages/g1425mb-cwmp/files/cwmp.uc" "$tmp/mods/g1425mb/cwmp.uc"
ln -s "$root/packages/g1425mb-voice/files/voice.uc" "$tmp/mods/g1425mb/voice.uc"
cp "$root/packages/g1425mb-cwmp/tests/stubs/uci.uc" "$tmp/mods/uci.uc"
cp "$DP" "$tmp/state/datapath.json"

run() { # initial uci.json
	printf '%s' "$1" > "$tmp/root/uci.json"
	G1425MB_CWMP_TEST_ROOT="$tmp/root" G1425MB_OMCI_STATE="$tmp/state" G1425MB_OMCI_TEST=1 \
		LD_LIBRARY_PATH="$U/lib" "$U/bin/ucode" -L "$U/lib/ucode" -L "$tmp/mods" \
		"$here/../files/omci-apply.uc" 2>"$tmp/err"
}
q() { # python expression over d (uci.json) and a (apply.json)
	python3 -I -c 'import json, sys
d = json.load(open(sys.argv[1])); a = json.load(open(sys.argv[2]))
sys.exit(0 if eval(sys.argv[3]) else 1)' "$tmp/root/uci.json" "$tmp/state/apply.json" "$1"
}
ok() {
	if q "$1"; then passed=$((passed + 1)); else failed=$((failed + 1)); echo "FAIL: $2" >&2; sed 's/^/  /' "$tmp/err" >&2; fi
}

FW='"firewall":{"wan":{".type":"zone",".index":1,"name":"wan","network":["wan","wan6"]}},"igmpproxy":{"x":{".type":"phyint",".index":2,"direction":"downstream","network":"lan","zone":"lan"}}'

# fibre WAN chosen with PPPoE credentials typed in locally
run '{"network":{"wan":{".type":"interface",".index":0,"device":"pon0","proto":"pppoe","username":"u","password":"p"}},'"$FW"'}'
ok 'd["network"]["wan"]["device"] == "pon0.4051" and d["network"]["wan"]["proto"] == "pppoe"' "WAN moved to pon0.4051, PPPoE"
ok 'd["network"]["wan"]["username"] == "u" and d["network"]["wan"]["password"] == "p"' "local PPPoE credentials kept"
ok 'd["network"]["voip"]["device"] == "pon0.4052" and d["network"]["voip"]["proto"] == "dhcp" and "iptv" not in d["network"]' "voice VLAN on pon0.4052 (network.voip)"
ok 'd["network"]["voip"]["ip4table"] == "5052" and d["network"]["voip"]["peerdns"] == "0" and "defaultroute" not in d["network"]["voip"]' "voice VLAN: own routing table, no DNS, never the default route"
ok '"voip" in d["firewall"]["wan"]["network"]' "voip joined the wan zone"
ok 'any(s.get("direction") == "upstream" and s.get("network") == "wan" for s in d["igmpproxy"].values())' "IGMP proxy upstream = wan (multicast on VLAN 4051)"
ok 'd["firewall"]["isp_iptv_mcast"]["dest_ip"] == "224.0.0.0/4"' "multicast firewall rule"
cp "$tmp/root/uci.json" "$tmp/first.json"
# second run on the result: nothing changes
G1425MB_CWMP_TEST_ROOT="$tmp/root" G1425MB_OMCI_STATE="$tmp/state" G1425MB_OMCI_TEST=1 \
	LD_LIBRARY_PATH="$U/lib" "$U/bin/ucode" -L "$U/lib/ucode" -L "$tmp/mods" "$here/../files/omci-apply.uc" 2>"$tmp/err"
ok 'not any(a["changed"].values())' "idempotent: second run changes nothing"

# an existing "voip" on pon0.4052 (e.g. from the ISP's pre-configuration) gets the routing table
run '{"network":{"wan":{".type":"interface",".index":0,"device":"pon0.4051","proto":"pppoe","username":"u"},"voip":{".type":"interface",".index":1,"device":"pon0.4052","proto":"dhcp","defaultroute":"1"}},'"$FW"'}'
ok 'd["network"]["voip"]["ip4table"] == "5052" and "defaultroute" not in d["network"]["voip"] and "iptv" not in d["network"]' "existing voip interface updated, nothing stacked"

# an old "iptv" on pon0.4052 (before the VOIP default, not migrated): no voip stacked on it
run '{"network":{"wan":{".type":"interface",".index":0,"device":"pon0.4051","proto":"pppoe","username":"u"},"iptv":{".type":"interface",".index":1,"device":"pon0.4052","proto":"dhcp"}},'"$FW"'}'
ok '"voip" not in d["network"] and d["network"]["iptv"]["device"] == "pon0.4052"' "no voip stacked on an old iptv interface"

# another interface the owner put on pon0.4052: no voip on top
run '{"network":{"wan":{".type":"interface",".index":0,"device":"pon0.4051","proto":"pppoe","username":"u"},"mine":{".type":"interface",".index":1,"device":"pon0.4052","proto":"static"}},'"$FW"'}'
ok '"voip" not in d["network"] and d["network"]["mine"]["proto"] == "static"' "no second interface on the owner's VLAN interface"
ok 'any("already used" in n for n in a["notes"])' "the reason is noted"

# no PPPoE user name yet: WAN left alone
run '{"network":{"wan":{".type":"interface",".index":0,"device":"pon0","proto":"pppoe"}},'"$FW"'}'
ok 'd["network"]["wan"]["device"] == "pon0"' "no PPPoE user name: network.wan unchanged"
ok 'any("user name" in n for n in a["notes"])' "the reason is noted"

# WAN on Ethernet: nothing applied
run '{"network":{"wan":{".type":"interface",".index":0,"device":"eth1","proto":"dhcp"}},'"$FW"'}'
ok 'd["network"]["wan"]["device"] == "eth1" and "iptv" not in d["network"]' "WAN not on pon0: nothing written"

# TR-069 provisions the WAN: TR-069 wins
run '{"network":{"wan":{".type":"interface",".index":0,"device":"pon0","proto":"pppoe","username":"u"}},"g1425mb-cwmp":{"main":{".type":"cwmp",".index":5,"mode":"provision"},"c1":{".type":"isp_conn",".index":6,"services":"INTERNET"}},'"$FW"'}'
ok 'd["network"]["wan"]["device"] == "pon0" and any("TR-069" in n for n in a["notes"])' "ACS-provisioned WAN: OMCI defers"

# omcid's PON restart request: taken and cleared
: > "$tmp/state/pon-restart"
run '{"network":{"wan":{".type":"interface",".index":0,"device":"eth1","proto":"dhcp"}},'"$FW"'}'
ok 'any("PON restart" in n for n in a["notes"])' "PON restart request handled"
[ -e "$tmp/state/pon-restart" ] && { failed=$((failed + 1)); echo "FAIL: PON restart request not cleared" >&2; } || passed=$((passed + 1))

# a configuration image the OLT committed: its version remembered in uci
printf '%s' '{"policy":"emulate","images":[{"instance":0,"version":"FW0","committed":1,"active":1,"valid":1},{"instance":2,"version":"PRETEST001","committed":1,"active":1,"valid":1},{"instance":3,"version":"OLDTEST001","committed":0,"active":0,"valid":1},{"instance":4,"version":"VOICE00001","committed":0,"active":1,"valid":1}]}' > "$tmp/state/software.json"
run '{"network":{"wan":{".type":"interface",".index":0,"device":"eth1","proto":"dhcp"}},"g1425mb-omci":{"i2":{".type":"image",".index":1,"instance":"2","version":"","valid":"0"},"i3":{".type":"image",".index":2,"instance":"3","version":"OLDTEST001","valid":"1","active":"1","committed":"1"}},'"$FW"'}'
ok 'd["g1425mb-omci"]["i2"]["version"] == "PRETEST001" and d["g1425mb-omci"]["i2"]["committed"] == "1" and d["g1425mb-omci"]["i2"]["active"] == "1"' "committed configuration image remembered"
ok 'd["g1425mb-omci"]["i3"]["active"] == "0" and d["g1425mb-omci"]["i3"]["committed"] == "0" and d["g1425mb-omci"]["i3"]["version"] == "OLDTEST001"' "its pair partner inactive, version kept"
ok '"image4" not in d["g1425mb-omci"] and not any(s.get("instance") == "4" for s in d["g1425mb-omci"].values())' "an image not yet committed is not remembered"
ok 'any("remembered" in n for n in a["notes"])' "noted"
G1425MB_CWMP_TEST_ROOT="$tmp/root" G1425MB_OMCI_STATE="$tmp/state" G1425MB_OMCI_TEST=1 \
	LD_LIBRARY_PATH="$U/lib" "$U/bin/ucode" -L "$U/lib/ucode" -L "$tmp/mods" "$here/../files/omci-apply.uc" 2>"$tmp/err"
ok 'not any("remembered" in n for n in a["notes"])' "remembered once"
rm -f "$tmp/state/software.json"

# a configuration image omcid kept: handed over once, again when it changes
mkdir -p "$tmp/state/config-images"
echo one > "$tmp/state/config-images/image4"
echo partial > "$tmp/state/config-images/image4.new"
run '{"network":{"wan":{".type":"interface",".index":0,"device":"eth1","proto":"dhcp"}},'"$FW"'}'
ok 'any("configuration image" in n for n in a["notes"])' "configuration image handed to the TR-069 client (even before a service)"
run '{"network":{"wan":{".type":"interface",".index":0,"device":"eth1","proto":"dhcp"}},'"$FW"'}'
ok 'not any("configuration image" in n for n in a["notes"])' "the same image: not handed over again"
echo second-version > "$tmp/state/config-images/image4"
run '{"network":{"wan":{".type":"interface",".index":0,"device":"eth1","proto":"dhcp"}},'"$FW"'}'
ok 'any("configuration image" in n for n in a["notes"])' "a changed image: handed over again"
rm -rf "$tmp/state/config-images" "$tmp/state/config-images.seen"

echo "apply: $passed passed, $failed failed"
[ "$failed" = 0 ]
