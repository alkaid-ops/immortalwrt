#!/bin/sh
# Host tests for g1425mb-gpon: the shell tools' traces, and the cortex.gpon
# rpcd plugin against fake driver files (host ucode of the OpenWrt tree,
# openwrt/staging_dir/hostpkg; skipped without it).
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../.." && pwd)
U=${UCODE_HOST:-$root/openwrt/staging_dir/hostpkg}
sh "$here/test-scripts.sh"
if [ -x "$U/bin/ucode" ]; then
	tmp=$(mktemp -d)
	trap 'rm -rf "$tmp"' EXIT
	mkdir "$tmp/real" "$tmp/root"
	ln -s "$U/lib/ucode/fs.so" "$tmp/real/realfs.so"
	GPON_TEST_ROOT=$tmp/root LD_LIBRARY_PATH="$U/lib" "$U/bin/ucode" -L "$here/stubs/*.uc" \
		-L "$tmp/real/*.so" -L "$U/lib/ucode/*.so" "$here/test-status.uc" \
		"$here/../files/cortex-gpon.uc" "$here/../files/gpon.sh"
else
	echo "cortex.gpon status: SKIPPED (no host ucode in $U)"
fi
