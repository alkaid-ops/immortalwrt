/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * UX3320 optics, G-1425-MB GPON ONU variant (ux3320-onu.ko): the interface
 * gpon-onu.ko uses. The only chip writes behind it are the bank selector
 * (0x7f) and the two stock values of A2 0x6e (0x42 soft TX disable on,
 * 0x02 off). The TX calibration load runs only at bind (ux3320-onu.c).
 */
#ifndef G1425MB_UX3320_ONU_H
#define G1425MB_UX3320_ONU_H

#include <linux/types.h>

struct device;
struct device_node;
struct g1425mb_ux3320;

struct g1425mb_ux3320_ddm {
	u8 status;		/* A2 0x6e */
	bool data_not_ready, rx_los, tx_fault, soft_tx_disable, tx_disable_pin;
	int temperature_mc;
	u32 voltage_uv;
	u32 bias_ua;
	u32 tx_power_uw;	/* 0.1 uW resolution rounded down */
	u32 rx_power_nw;
};

/* counts of non-zero bytes only: never the values */
struct g1425mb_ux3320_cal {
	u16 bank0_nz;		/* user settings, 0x80..0xff */
	u16 bank3_cal_nz;	/* the 33 per-unit TX calibration registers */
	u16 bank4_nz;		/* bias LUT, 0x80..0xe8 */
	u16 bank5_nz;		/* modulation LUT, 0x80..0xe8 */
	bool ok;
};

/* the chip behind @np, if bound to ux3320-onu (else ERR_PTR) */
struct g1425mb_ux3320 *g1425mb_ux3320_get(struct device_node *np, struct device **devp);
void g1425mb_ux3320_put(struct g1425mb_ux3320 *u);
int g1425mb_ux3320_soft_tx_disable(struct g1425mb_ux3320 *u, bool disable);
int g1425mb_ux3320_read_ddm(struct g1425mb_ux3320 *u, struct g1425mb_ux3320_ddm *d);
/* read-only: 0 if a calibrated transmitter setup is loaded, else -ENODEV */
int g1425mb_ux3320_tx_calibrated(struct g1425mb_ux3320 *u, struct g1425mb_ux3320_cal *cal);

#endif /* G1425MB_UX3320_ONU_H */
