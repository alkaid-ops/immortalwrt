// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host test for the QDMA1/GPON descriptor encoding used by gpon-onu.ko
 * (g1425mb_pon_msg.h).  Synthetic values only; no hardware.
 *
 *   make -C packages/g1425mb-gpon-onu/test pon-msg
 */
#include <stdio.h>

#include "g1425mb_pon_msg.h"

static int failures, checks;

#define OK(c) do {							\
	checks++;							\
	if (!(c)) {							\
		failures++;						\
		printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);	\
	}								\
} while (0)

int main(void)
{
	u32 w0, w1;

	/* documented example: GEM 257, channel 3, queue 7, OAM 1 */
	w0 = g1425mb_pon_tx_msg0(257, 3, 7, true);
	w1 = g1425mb_pon_tx_msg1(2);
	OK((w0 & G1425MB_PON_GEM_MASK) >> G1425MB_PON_GEM_SHIFT == 257);
	OK((w0 & G1425MB_PON_TX_CHAN_MASK) >> G1425MB_PON_TX_CHAN_SHIFT == 3);
	OK((w0 & G1425MB_PON_TX_QUEUE_MASK) == 7);
	OK(w0 & G1425MB_PON_OAM);
	OK(w0 == (257u << 12 | 3u << 3 | 7u | (1u << 11)));
	OK((w1 & G1425MB_PON_TX_FPORT_MASK) >> G1425MB_PON_TX_FPORT_SHIFT == 2);
	OK(w1 == (2u << 19));

	/* RX decode of a downstream-word layout: GEM 257, channel 3, err 0 */
	OK(g1425mb_pon_rx_gem(257u << 12 | 3u << 3) == 257);
	OK(g1425mb_pon_rx_chan(257u << 12 | 3u << 3) == 3);
	OK(g1425mb_pon_rx_err(257u << 12 | 3u << 3) == 0);

	/* error bits are the low three bits; they must not leak into GEM */
	OK(g1425mb_pon_rx_err(0x7) == 7);
	OK(g1425mb_pon_rx_gem(0x7) == 0);
	OK(g1425mb_pon_rx_chan(0xffffffffu) == 0xff);

	/* reserved bits outside the masks stay clear in the encoders */
	OK((g1425mb_pon_tx_msg0(0xffff, 0xff, 0xff, false) & ~(
		G1425MB_PON_GEM_MASK | G1425MB_PON_TX_CHAN_MASK |
		G1425MB_PON_TX_QUEUE_MASK)) == 0);
	OK((g1425mb_pon_tx_msg1(0xff) & ~G1425MB_PON_TX_FPORT_MASK) == 0);

	printf("pon message encoding: %d passed, %d failed\n",
	       checks - failures, failures);
	return failures ? 1 : 0;
}
