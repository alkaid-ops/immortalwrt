#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Restart the fibre link for an emulated ONU reboot (omcid, after the OLT
# activated an image or asked for a reboot): laser off, the ONU modules
# reloaded, ranging again. omcid keeps running and keeps its state. The
# same sequence clears an ONU halt. Started detached by the apply script.
exec >/dev/null 2>&1
logger -t g1425mb-omci "PON restart: fibre link going down for an emulated ONU reboot"
/etc/init.d/g1425mb-fibre stop
/usr/sbin/g1425mb-gpon-onu unload
/etc/init.d/g1425mb-fibre start
logger -t g1425mb-omci "PON restart: fibre link started again"
