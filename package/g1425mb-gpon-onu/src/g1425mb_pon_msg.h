/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * G-1425-MB QDMA1 / GPON message descriptor encoding (the four words
 * en75_pon_attach/xmit carry).  Derived from the G-2425G gpon-onu driver
 * (dtechterminal/g2425g-openwrt cbe3738) and the EN7528 stock layout:
 *
 * RX word 0: [2:0] error, [10:3] channel, [11] OAM, [23:12] GEM port.
 * TX word 0: [2:0] queue, [10:3] channel, [11] OAM, [23:12] GEM port.
 * TX word 1: [21:19] fport (2 = GDM2 / GPON MAC).
 *
 * Pure arithmetic so the same header can be compiled on the host for
 * tests.  No hardware fields or per-unit data.
 */
#ifndef G1425MB_PON_MSG_H
#define G1425MB_PON_MSG_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdbool.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#endif

#define G1425MB_PON_RX_ERR_MASK		0x00000007u
#define G1425MB_PON_RX_CHAN_SHIFT	3
#define G1425MB_PON_RX_CHAN_MASK		0x000007f8u
#define G1425MB_PON_OAM			(1u << 11)
#define G1425MB_PON_GEM_SHIFT		12
#define G1425MB_PON_GEM_MASK		0x00fff000u

#define G1425MB_PON_TX_QUEUE_MASK	0x00000007u
#define G1425MB_PON_TX_CHAN_SHIFT	3
#define G1425MB_PON_TX_CHAN_MASK	0x000007f8u
#define G1425MB_PON_TX_FPORT_SHIFT	19
#define G1425MB_PON_TX_FPORT_MASK	0x00380000u
#define G1425MB_PON_TX_FPORT_GDM2	2

static inline u32 g1425mb_pon_tx_msg0(u16 gem, u8 chan, u8 queue, bool oam)
{
	return (((u32)gem & 0xfff) << G1425MB_PON_GEM_SHIFT) |
	       (((u32)chan << G1425MB_PON_TX_CHAN_SHIFT) &
		G1425MB_PON_TX_CHAN_MASK) |
	       ((u32)queue & G1425MB_PON_TX_QUEUE_MASK) |
	       (oam ? G1425MB_PON_OAM : 0);
}

static inline u32 g1425mb_pon_tx_msg1(u8 fport)
{
	return ((u32)fport << G1425MB_PON_TX_FPORT_SHIFT) &
	       G1425MB_PON_TX_FPORT_MASK;
}

static inline u16 g1425mb_pon_rx_gem(u32 w0)
{
	return (w0 & G1425MB_PON_GEM_MASK) >> G1425MB_PON_GEM_SHIFT;
}

static inline u8 g1425mb_pon_rx_chan(u32 w0)
{
	return (w0 & G1425MB_PON_RX_CHAN_MASK) >> G1425MB_PON_RX_CHAN_SHIFT;
}

static inline u8 g1425mb_pon_rx_err(u32 w0)
{
	return w0 & G1425MB_PON_RX_ERR_MASK;
}

#endif /* G1425MB_PON_MSG_H */
