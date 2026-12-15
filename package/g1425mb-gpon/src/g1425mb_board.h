/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Nokia G-1425-MB board constants and the read-only BOSA (UX3320 flash)
 * layout.  Forked from the G-2425G packages of
 * dtechterminal/g2425g-openwrt commit cbe3738; the register-level logic
 * originates from Sirherobrine23/airoha_kernel commit 83fc64e
 * (GPL-2.0-only).
 *
 * These are board-level defaults only.  GPIO numbers are overridable by
 * the DT properties "tx-disable-gpios" and "tx-power-gpios"; BOSA offsets
 * are fixed by this board's stock bosa_ux3320.ko and mtd6 layout.
 *
 * No per-unit calibration, serial number, LOID or password belongs here.
 * The BOSA partition is read at runtime and only validated / used from
 * RAM; it is never written.
 */
#ifndef G1425MB_BOARD_H
#define G1425MB_BOARD_H

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#endif

/* G-1425-MB: GPIO16 = TX_DISABLE (high = laser off)
 *             GPIO21 = TX_POWER_ENABLE (low = supply on, high = off)
 * The G-2425G had these roles swapped; every check must use the role,
 * never a bare pin number. */
#define G1425MB_TXDIS_GPIO_DEFAULT	16
#define G1425MB_TXPWR_GPIO_DEFAULT	21

/* BOSA / mtd "bosa": 0x800 bytes, two independent 0x55aa/CRC records. */
#define G1425MB_BOSA_LEN		0x800
#define G1425MB_BOSA_PARAMS_OFF		0x000
#define G1425MB_BOSA_PARAMS_LEN		0x080
#define G1425MB_BOSA_PARAMS_HEAD	0x55aa
#define G1425MB_BOSA_PARAMS_CRC_OFF	0x07e
#define G1425MB_BOSA_MOD_LUT_OFF	0x100
#define G1425MB_BOSA_MOD_LUT_LEN	0x100
#define G1425MB_BOSA_BIAS_LUT_OFF	0x200
#define G1425MB_BOSA_BIAS_LUT_LEN	0x100
#define G1425MB_BOSA_REGTABLES_OFF	0x400
#define G1425MB_BOSA_REGTABLES_LEN	0x400
#define G1425MB_BOSA_REGTABLES_HEAD	0x55aa
#define G1425MB_BOSA_REGTABLES_CRC_OFF	0x3fe

/* 0x400 regtables: six 128-byte slots, the first at +0x002. */
#define G1425MB_BOSA_REG_DDM		0x002
#define G1425MB_BOSA_REG_USER		0x082
#define G1425MB_BOSA_REG_DEVICE		0x102
#define G1425MB_BOSA_REG_BIAS		0x182
#define G1425MB_BOSA_REG_MOD		0x202
#define G1425MB_BOSA_REG_APD		0x282
#define G1425MB_BOSA_REG_SLOT_LEN	0x080

/* LUT entries are 10 bits, packed 4-per-5-bytes; stock has 84 entries. */
#define G1425MB_BOSA_LUT_N		84
#define G1425MB_BOSA_LUT_LEN		105

static inline u16 g1425mb_le16(const u8 *p)
{
	return (u16)p[0] | (u16)p[1] << 8;
}

/* CRC-16/MODBUS, as stock bosa_ux3320.ko. */
static inline u16 g1425mb_crc16_modbus(const u8 *d, size_t n)
{
	u16 crc = 0xffff;

	while (n--) {
		int i;

		crc ^= *d++;
		for (i = 0; i < 8; i++)
			crc = crc & 1 ? (crc >> 1) ^ 0xa001 : crc >> 1;
	}
	return crc;
}

static inline bool g1425mb_bosa_params_ok(const u8 *bosa)
{
	const u8 *p = bosa + G1425MB_BOSA_PARAMS_OFF;

	return g1425mb_le16(p) == G1425MB_BOSA_PARAMS_HEAD &&
	       g1425mb_crc16_modbus(p, G1425MB_BOSA_PARAMS_CRC_OFF) ==
	       g1425mb_le16(p + G1425MB_BOSA_PARAMS_CRC_OFF);
}

static inline bool g1425mb_bosa_regtables_ok(const u8 *bosa)
{
	const u8 *r = bosa + G1425MB_BOSA_REGTABLES_OFF;

	return g1425mb_le16(r) == G1425MB_BOSA_REGTABLES_HEAD &&
	       g1425mb_crc16_modbus(r, G1425MB_BOSA_REGTABLES_CRC_OFF) ==
	       g1425mb_le16(r + G1425MB_BOSA_REGTABLES_CRC_OFF);
}

/* slot 0..5 = DDM, user, device, bias, mod, APD */
static inline const u8 *g1425mb_bosa_regtable(const u8 *bosa, unsigned int slot)
{
	return bosa + G1425MB_BOSA_REGTABLES_OFF + 2 +
	       slot * G1425MB_BOSA_REG_SLOT_LEN;
}

#endif /* G1425MB_BOARD_H */
