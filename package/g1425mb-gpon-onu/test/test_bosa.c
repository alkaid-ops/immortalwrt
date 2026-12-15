// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host test for the G-1425-MB board constants and the 0x800 BOSA layout.
 * Synthetic bytes only: no per-unit value, no device access.
 *
 *   make -C packages/g1425mb-gpon-onu/test bosa
 */
#include <stdio.h>
#include <string.h>

#include "g1425mb_board.h"

static int failures, checks;

#define OK(c) do {							\
	checks++;							\
	if (!(c)) {							\
		failures++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);	\
	}								\
} while (0)

static void set_crc(u8 *p, size_t len, size_t crc_off)
{
	u16 crc = g1425mb_crc16_modbus(p, crc_off);

	p[crc_off] = crc & 0xff;
	p[crc_off + 1] = crc >> 8;
}

int main(void)
{
	u8 bosa[G1425MB_BOSA_LEN];
	const u8 *t;
	int i;

	OK(G1425MB_TXDIS_GPIO_DEFAULT == 16);
	OK(G1425MB_TXPWR_GPIO_DEFAULT == 21);
	OK(G1425MB_BOSA_LEN == 0x800);
	OK(G1425MB_BOSA_MOD_LUT_OFF == 0x100);
	OK(G1425MB_BOSA_BIAS_LUT_OFF == 0x200);
	OK(G1425MB_BOSA_REGTABLES_OFF == 0x400);
	OK(g1425mb_crc16_modbus((const u8 *)"123456789", 9) == 0x4b37);

	memset(bosa, 0, sizeof(bosa));
	OK(!g1425mb_bosa_params_ok(bosa));
	OK(!g1425mb_bosa_regtables_ok(bosa));

	/* params record: head + CRC16/MODBUS over 0x00..0x7d */
	bosa[0] = 0xaa;
	bosa[1] = 0x55;
	set_crc(bosa + G1425MB_BOSA_PARAMS_OFF, 0x80, G1425MB_BOSA_PARAMS_CRC_OFF);
	OK(g1425mb_bosa_params_ok(bosa));

	/* regtables record: head + CRC over 0x400..0x7fd */
	bosa[G1425MB_BOSA_REGTABLES_OFF] = 0xaa;
	bosa[G1425MB_BOSA_REGTABLES_OFF + 1] = 0x55;
	set_crc(bosa + G1425MB_BOSA_REGTABLES_OFF, 0x400,
		G1425MB_BOSA_REGTABLES_CRC_OFF);
	OK(g1425mb_bosa_regtables_ok(bosa));

	/* slot pointers must match the stock bob_regtables layout */
	t = g1425mb_bosa_regtable(bosa, 0);
	OK(t == bosa + 0x402);
	t = g1425mb_bosa_regtable(bosa, 1);
	OK(t == bosa + 0x482);
	t = g1425mb_bosa_regtable(bosa, 2);
	OK(t == bosa + 0x502);
	t = g1425mb_bosa_regtable(bosa, 3);
	OK(t == bosa + 0x582);
	t = g1425mb_bosa_regtable(bosa, 4);
	OK(t == bosa + 0x602);
	t = g1425mb_bosa_regtable(bosa, 5);
	OK(t == bosa + 0x682);

	/* each slot is 128 bytes and stays inside 0x400..0x7ff */
	for (i = 0; i < 6; i++) {
		t = g1425mb_bosa_regtable(bosa, i);
		OK(t >= bosa + 0x400);
		OK(t + G1425MB_BOSA_REG_SLOT_LEN <= bosa + 0x800);
	}

	/* a bit flip in either record must be detected */
	bosa[0x20] ^= 1;
	OK(!g1425mb_bosa_params_ok(bosa));
	bosa[0x20] ^= 1;
	OK(g1425mb_bosa_params_ok(bosa));

	bosa[0x500] ^= 1;
	OK(!g1425mb_bosa_regtables_ok(bosa));
	bosa[0x500] ^= 1;
	OK(g1425mb_bosa_regtables_ok(bosa));

	printf("bosa layout: %d passed, %d failed\n", checks - failures, failures);
	return failures ? 1 : 0;
}
