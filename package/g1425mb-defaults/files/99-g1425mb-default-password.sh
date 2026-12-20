#!/bin/sh
#
# Login suggestion while the documented first-boot password is unchanged.
# This is only a hint; it never blocks login or forces an expiry.

DEFAULT_HASH='$6$g1425mb$enjupTE9v0.IoTBVSCNB5hQIzsRzwQtWRpW1CUZ68pzwMzknlH4KSkW3JzA9rjoThE5KV3Wt.HfA1j6Umqd4x/'

if [ -r /etc/shadow ]; then
	cur=$(awk -F: '$1 == "root" { print $2 }' /etc/shadow 2>/dev/null)
	if [ "$cur" = "$DEFAULT_HASH" ]; then
		echo "默认 root 密码仍是 password，建议运行 passwd 修改。"
	fi
fi
