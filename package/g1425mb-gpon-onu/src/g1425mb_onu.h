/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Nokia G-1425-MB GPON, TRANSMIT-CAPABLE ONU variant: build switch.
 *
 * Every kernel source file of package g1425mb-gpon-onu includes this header
 * first. It is the counterpart of g1425mb_rx_only.h in package g1425mb-gpon
 * and the two can never meet in one object: including both is a build
 * error, so a file of the receive-only package cannot pick up the ONU
 * switch (or the other way round) by accident.
 *
 * In this variant the laser can be enabled, but only by gpon-onu.ko and
 * only through its gates (onu-ctl.h). The paths that remain refused here as
 * in the RX-only build: TGEN/PRBS23 transmitter calibration, XGS-PON burst
 * profiles, the PHY's own TX enable, and every UX3320 laser calibration
 * write (ux3320-onu.c).
 */
#ifndef G1425MB_ONU_H
#define G1425MB_ONU_H

#ifdef G1425MB_RX_ONLY_H
#error "g1425mb_onu.h and g1425mb_rx_only.h must not be included together"
#endif
#ifdef G1425MB_GPON_RX_ONLY
#error "G1425MB_GPON_RX_ONLY is set: this is the receive-only build"
#endif
#ifdef G1425MB_GPON_ONU
#error "G1425MB_GPON_ONU is set by g1425mb_onu.h only; do not define it elsewhere"
#endif

#define G1425MB_GPON_ONU			1
#define G1425MB_ONU_BUILD		"onu-tx"
#define G1425MB_ONU_VERSION		"0.1-onu"

/* Paths that stay refused in the ONU variant too. */
#define g1425mb_tx_refused(dev, what) ({					\
	dev_warn_ratelimited((dev), "ONU build: refusing %s\n", (what));	\
	-EPERM;								\
})

#endif /* G1425MB_ONU_H */
