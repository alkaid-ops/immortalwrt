/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Nokia G-1425-MB GPON bring-up: receive-only build switch.
 *
 * Every source file of this package includes this header first. It defines
 * G1425MB_GPON_RX_ONLY itself and refuses to build if anything (a -D on the
 * command line, a Kbuild flag) tried to define it earlier, so the switch
 * cannot be turned off without editing this file. There is deliberately no
 * module parameter or sysfs knob that relaxes it.
 *
 * In this build the code that could make the ONU transmit is not present:
 * the functions that would enable the laser, release TX_DISABLE, program
 * upstream burst framing, write upstream PLOAM, or move the GPON MAC beyond
 * O2 return -EPERM (see notes/research/gpon.md, "TX-path audit").
 */
#ifndef G1425MB_RX_ONLY_H
#define G1425MB_RX_ONLY_H

#ifdef G1425MB_GPON_RX_ONLY
#error "G1425MB_GPON_RX_ONLY is set by g1425mb_rx_only.h only; do not define it elsewhere"
#endif

#define G1425MB_GPON_RX_ONLY		1
#define G1425MB_GPON_BUILD		"rx-only"
#define G1425MB_GPON_VERSION		"0.1-rx"

/* Log once per call site and return -EPERM: an upstream path was asked for. */
#define g1425mb_tx_refused(dev, what) ({					\
	dev_warn_ratelimited((dev), "RX-only build: refusing %s\n", (what)); \
	-EPERM;								\
})

#endif /* G1425MB_RX_ONLY_H */
