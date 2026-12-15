// SPDX-License-Identifier: GPL-2.0-only
/*
 * The G-1425-MB CTC HGU default MIB, as the live stock boot-time MIB
 * shows it before any OLT sync (docs/23). Counts and the ONU2-G layout
 * follow that capture, not the older g2425g reference trace:
 *   T-CONT 16, traffic schedulers 16, US PQ 16x8 = 128,
 *   DS PQ 65 (32 generic 0x0001..0x0020 + 33 LAN-side 0x0021..0x0041),
 *   ONU-G 1, ONU2-G 1, 2 cards (LAN/VEIP), 4 ETH UNI + VEIP,
 *   2 software images, 2 IP hosts.
 *
 * The default has only four Ethernet PPTP instances because the capture
 * had no PON link and no WiFi UNI. PPTP Ethernet UNI (class 11) is
 * OLT-creatable, so the same profile still supports the HGU's two WiFi
 * LAN-type UNIs (0x0105/0x0106) when the OLT creates them; they are
 * deliberately not auto-created here. The WiFi instance IDs are still
 * unconfirmed (docs/23 6.3).
 *
 * MIB upload order/count is not published by displaymibs. P0 therefore
 * does not assert a magic upload-message number; tests compare the
 * upload answer with the profile builder's own count (docs/23 5.5).
 */
#include <string.h>
#include "omci.h"

#define NPPTP		4	/* default MIB: 4 Ethernet UNIs on slot 1 */
#define NTCONT		16
#define NUS_PQ		128	/* 16 T-CONT x 8 queues */
#define NDS_PQ_GENERIC	32
#define NDS_PQ_LAN	33	/* all related to 0x0101, IDs 0x0021..0x0041 */
#define VEIP_ID		0x0e01
#define ANI_ID		0x8001
#define IPHOST_N	2
#define VENDOR_PRODUCT_CODE	0x3136	/* live ONU2-G vendor product code */

/* Board-level fallbacks; the unit's own RI/UCI identity wins.  No
 * per-unit serial, LOID or password is ever compiled in. */
#define G1425MB_VENDOR_DEFAULT		"NBEL"
#define G1425MB_HW_VERSION_DEFAULT	"3FE49878AAAA"

static struct me *mk(struct omci_ctx *ctx, uint16_t cls, uint16_t id)
{
	return me_new(ctx, cls, id);
}

static void serial_bytes(struct omci_ctx *ctx, uint8_t out[8])
{
	memset(out, 0, 8);
	if (!ctx->id.have_serial)
		return;
	memcpy(out, ctx->id.vendor, 4);
	memcpy(out + 4, ctx->id.vssn, 4);
}

/* the owner's override (g1425mb-gpon identity) or the unit's own (ri) */
static const char *hw_version(struct omci_ctx *ctx)
{
	return ctx->id.hw_version[0] ? ctx->id.hw_version :
	       G1425MB_HW_VERSION_DEFAULT;
}

static const char *equipment_id(struct omci_ctx *ctx)
{
	if (ctx->cfg.equipment_id[0])
		return ctx->cfg.equipment_id;
	return ctx->id.model[0] ? ctx->id.model : ctx->cfg.model;
}

void sw_images_apply(struct omci_ctx *ctx)
{
	for (unsigned i = 0; i < SW_IMAGES; i++) {
		struct me *m = me_find(ctx, 7, (uint16_t)i);

		if (!m)
			continue;
		me_fill(m, 0, 0);
		me_set_str(m, 0, ctx->img[i].version);
		me_set_u8(m, 1, ctx->img[i].committed);
		me_set_u8(m, 2, ctx->img[i].active);
		me_set_u8(m, 3, ctx->img[i].valid);
	}
}

static void pptp_link(struct omci_ctx *ctx, struct me *m, unsigned idx)
{
	struct uni_link *l = idx < NLAN ? &ctx->link[idx] : NULL;
	uint8_t ci = 0;

	if (l && l->known && l->up) {
		ci = l->speed >= 1000 ? 0x03 : l->speed >= 100 ? 0x02 : 0x01;
		if (!l->full)
			ci |= 0x10;
	}
	me_set_u8(m, 5, (l && l->known && l->up) ? 0 : 1);	/* operational state */
	me_set_u8(m, 6, ci);					/* configuration ind */
}

/* LAN-LOS (alarm 0) is reported only while the UNI is unlocked */
static void pptp_alarm(struct omci_ctx *ctx, struct me *m, unsigned idx)
{
	struct uni_link *l = idx < NLAN ? &ctx->link[idx] : NULL;
	bool unlocked = me_uint(m, 4) == 0;

	if (!l || !l->known)
		return;
	omci_alarm(ctx, 11, m->id, 0, unlocked && !l->up);
}

void uni_link_set(struct omci_ctx *ctx, unsigned idx, bool up, unsigned speed, bool full, bool notify)
{
	struct me *m;

	if (idx >= NLAN)
		return;
	ctx->link[idx].known = true;
	ctx->link[idx].up = up;
	ctx->link[idx].speed = speed;
	ctx->link[idx].full = full;
	m = me_find(ctx, 11, (uint16_t)(0x0101 + idx));
	if (!m)
		return;
	pptp_link(ctx, m, idx);
	if (notify)
		pptp_alarm(ctx, m, idx);
}

static void priority_queue(struct omci_ctx *ctx, uint16_t id, uint32_t related,
			   uint16_t sched, uint8_t weight, uint16_t max, uint16_t alloc)
{
	struct me *m = mk(ctx, 277, id);

	me_set_u8(m, 0, 1);		/* queue configuration option (live: 1) */
	me_set_u16(m, 1, max);		/* maximum queue size */
	me_set_u16(m, 2, alloc);	/* allocated queue size */
	me_set_u32(m, 5, related);	/* related port */
	me_set_u16(m, 6, sched);	/* traffic scheduler pointer */
	me_set_u8(m, 7, weight);
	me_set_u16(m, 13, 0xffff);	/* packet drop max p (live) */
	me_set_u8(m, 14, 9);		/* queue drop w_q */
}

void mib_build_default(struct omci_ctx *ctx)
{
	struct config *cfg = &ctx->cfg;
	uint8_t sn[8];
	struct me *m;

	serial_bytes(ctx, sn);

	m = mk(ctx, 256, 0);					/* ONU-G */
	if (ctx->id.have_serial)
		me_set(m, 0, ctx->id.vendor, 4);
	else
		me_set(m, 0, G1425MB_VENDOR_DEFAULT, 4);
	me_set_str(m, 1, hw_version(ctx));
	me_set(m, 2, sn, 8);
	me_set_u8(m, 3, 2);		/* traffic management: priority+rate */
	me_set_str(m, 9, ctx->id.loid);
	me_set_str(m, 10, ctx->id.loid_pw);

	m = mk(ctx, 257, 0);					/* ONU2-G */
	me_set_str(m, 0, equipment_id(ctx));
	me_set_u8(m, 1, 0x86);		/* live OMCC version */
	me_set_u16(m, 2, VENDOR_PRODUCT_CODE);
	me_set_u8(m, 3, 1);		/* security capability: AES */
	me_set_u8(m, 4, 1);		/* security mode: AES */
	me_set_u16(m, 5, 160);		/* live total priority queues */
	me_set_u8(m, 6, NTCONT);	/* live total traffic schedulers */
	me_set_u8(m, 7, 1);		/* ONU mode / deprecated = 1 */
	me_set_u16(m, 8, 256);		/* GEM ports */
	/* live attribute order after GEM ports: QoS (2), current mode (1),
	 * PQ scale (1), connectivity (2), uptime (2) */
	me_set_u16(m, 9, 30);		/* QoS configuration flexibility */
	me_set_u8(m, 10, 5);		/* ONU current connection mode */
	me_set_u8(m, 11, 1);		/* priority queue scale factor */
	me_set_u16(m, 12, 120);		/* connectivity capability */
	me_set_u16(m, 13, 0);		/* system uptime: boot default */

	mk(ctx, 131, 0);					/* OLT-G */
	mk(ctx, 133, 0);					/* ONU power shedding */

	/* Stock default cards are LAN 0x0101, POTS 0x0102, VEIP 0x010e.
	 * This OpenWrt port has no FXS/VoIP implementation, so the POTS
	 * card and POTS UNI are intentionally not advertised: the OLT must
	 * not provision a voice service that cannot work. No GPON circuit
	 * pack 0x0180 is in the default MIB. */
	static const struct { uint16_t id; uint8_t type, ports; } slots[] = {
		{ 0x0101, 47, NPPTP },	/* 10/100/1000BASE-T */
		{ 0x010e, 48, 1 },	/* VEIP (stock: VEIP_CARD,14,1) */
	};
	for (unsigned i = 0; i < 2; i++) {
		m = mk(ctx, 5, slots[i].id);
		me_set_u8(m, 0, slots[i].type);
		me_set_u8(m, 1, slots[i].type);
		me_set_u8(m, 2, slots[i].ports);
	}
	for (unsigned i = 0; i < 2; i++) {
		m = mk(ctx, 6, slots[i].id);
		me_set_u8(m, 0, slots[i].type);
		me_set_u8(m, 1, slots[i].ports);
		me_set_str(m, 3, hw_version(ctx));
		if (ctx->id.have_serial)
			me_set(m, 4, ctx->id.vendor, 4);
		me_set_str(m, 8, equipment_id(ctx));
	}

	m = mk(ctx, 263, ANI_ID);				/* ANI-G */
	me_set_u8(m, 0, 1);		/* SR indication */
	me_set_u16(m, 1, NTCONT);
	me_set_u16(m, 2, 48);		/* GEM block length */
	me_set_u8(m, 5, 5);		/* SF threshold */
	me_set_u8(m, 6, 9);		/* SD threshold */
	me_set_u8(m, 10, 0xff);		/* optical thresholds: ONU policy */
	me_set_u8(m, 11, 0xff);
	me_set_u8(m, 14, 0x81);
	me_set_u8(m, 15, 0x81);

	for (unsigned i = 0; i < NPPTP; i++)			/* UNI-G */
		mk(ctx, 264, (uint16_t)(0x0101 + i));
	mk(ctx, 264, VEIP_ID);

	for (unsigned i = 0; i < NTCONT; i++) {			/* T-CONT */
		m = mk(ctx, 262, (uint16_t)(0x8001 + i));
		me_set_u16(m, 0, 0x00ff);	/* alloc-ID: unassigned (G-PON) */
		me_set_u8(m, 1, 1);
		me_set_u8(m, 2, 1);		/* strict priority */
	}
	for (unsigned i = 0; i < NTCONT; i++) {			/* traffic schedulers */
		m = mk(ctx, 278, (uint16_t)(0x8001 + i));
		me_set_u16(m, 0, (uint16_t)(0x8001 + i));
		me_set_u8(m, 2, 1);
	}
	/* downstream queues: 32 generic + 33 LAN-side, exactly the live
	 * IDs/related ports (docs/23 4.5) */
	for (unsigned i = 0; i < NDS_PQ_GENERIC; i++)
		priority_queue(ctx, (uint16_t)(1 + i), 0x80000000u, 0, 0, 0x0014, 0x0002);
	for (unsigned i = 0; i < NDS_PQ_LAN; i++)
		priority_queue(ctx, (uint16_t)(0x0021 + i), 0x01010000u, 0x0101, 0, 0x0014, 0x0014);

	/* upstream queues: 16 T-CONT x 8, related port = TCONT<<16 | queue */
	for (unsigned t = 0; t < NTCONT; t++)
		for (unsigned p = 0; p < 8; p++)
			priority_queue(ctx, (uint16_t)(0x8001 + t * 8 + p),
				       (uint32_t)(0x8001 + t) << 16 | (7 - p),
				       0, 1, 0xffff, 0x1fff);

	for (unsigned i = 0; i < NPPTP; i++) {			/* PPTP Ethernet UNI */
		m = mk(ctx, 11, (uint16_t)(0x0101 + i));
		me_set_u8(m, 0, 0x2f);
		me_set_u8(m, 1, 0x2f);
		me_set_u8(m, 4, 1);		/* locked until the OLT unlocks it */
		me_set_u16(m, 7, 2000);		/* max frame size */
		pptp_link(ctx, m, i);
	}

	m = mk(ctx, 340, VEIP_ID);				/* TR-069 management server */
	me_set_u8(m, 0, 1);
	me_set_u16(m, 1, 0xffff);
	me_set_u16(m, 2, 0xffff);

	m = mk(ctx, 329, VEIP_ID);				/* VEIP */
	me_set_u8(m, 0, 1);		/* administrative state: enabled */
	me_set_u8(m, 1, 1);		/* operational state: enabled */

	for (unsigned h = 0; h < IPHOST_N; h++) {		/* 2 IP hosts */
		m = mk(ctx, 134, (uint16_t)h);
		if (ctx->id.have_mac) {
			uint8_t mac[6];
			unsigned carry = (unsigned)cfg->iphost_mac_offset + h;

			memcpy(mac, ctx->id.mac, 6);
			for (int i = 5; i >= 3 && carry; i--) {
				carry += mac[i];
				mac[i] = (uint8_t)carry;
				carry >>= 8;
			}
			me_set(m, 1, mac, 6);
		}
	}

	m = mk(ctx, 138, 0);					/* VoIP config data */
	me_set_u8(m, 0, 1);		/* SIP */
	me_set_u32(m, 2, 1);		/* configured by OMCI */
	me_set_u16(m, 4, 0xffff);

	/* exactly the two live image instances; banks 2..5 stay available
	 * for OLT configuration images but are not in the default MIB. A
	 * configuration bank that already holds a valid pushed image is
	 * re-created after a MIB reset/reboot, as stock does from flash. */
	for (unsigned i = 0; i < SW_DEFAULT_IMAGES; i++)
		mk(ctx, 7, (uint16_t)i);
	for (unsigned i = SW_DEFAULT_IMAGES; i < SW_IMAGES; i++)
		if (ctx->img[i].valid)
			mk(ctx, 7, (uint16_t)i);
	sw_images_apply(ctx);

	m = mk(ctx, 160, 0);					/* equipment extension package */
	me_set_u16(m, 0, 0x5400);	/* environmental sense */

	mk(ctx, 2, 0);						/* ONU data */

	/* ---- live default instances missing from the old profile ---- */
	/* Stock also has POTS UNI 0x0201. It is omitted here because there
	 * is no FXS/VoIP implementation; advertising it would let the OLT
	 * provision a service this image cannot provide. */
	for (unsigned i = 0; i < 4; i++)			/* PoE control */
		mk(ctx, 349, (uint16_t)(0x0101 + i));	/* all fields zero */
	for (unsigned i = 0; i < 4; i++) {			/* Dot1X */
		m = mk(ctx, 290, (uint16_t)(0x0101 + i));
		me_set_u8(m, 1, 3);	/* action_register: live default */
	}

	/* GatewayUniSupp_1 lives on 4 instances, not on 0x0104 (docs/23 4.3).
	 * The vendor class id is a documented guess; see me_defs.c. */
	for (unsigned i = 0; i < 3; i++) {
		m = mk(ctx, 0xff02, (uint16_t)(0x0101 + i));
		me_set_u8(m, 0, 1);	/* PON loss behaviour mode */
	}
	m = mk(ctx, 0xff02, VEIP_ID);
	me_set_u8(m, 0, 1);

	/* OntOpticalSupervision 0x8001: capability indicators only; the
	 * per-unit optical values are runtime data and stay 0/TODO here. */
	m = mk(ctx, 0xff04, ANI_ID);
	me_set_u8(m, 0, 1);		/* power feed voltage supported */
	me_set_u8(m, 2, 1);		/* RX optical power supported */
	me_set_u8(m, 4, 0);		/* TX optical power not supported */
	me_set_u8(m, 6, 1);		/* laser bias current supported */
	me_set_u8(m, 8, 1);		/* temperature supported */

	/* Loid: runtime identity only, never compiled-in values. */
	m = mk(ctx, 0xff0f, 0);
	if (ctx->id.operator_id[0])
		me_set_str(m, 0, ctx->id.operator_id);
	me_set_str(m, 1, ctx->id.loid);
	me_set_str(m, 2, ctx->id.loid_pw);

	/* OnuCapacity / OperatorCUOnuCapability: same four live fields. The
	 * operator id is the printable CTC field, not the RI OPID. */
	for (unsigned v = 0; v < 2; v++) {
		m = mk(ctx, v ? 0xfffa : 0xff14, 0);
		if (ctx->id.operator_id[0])
			me_set_str(m, 0, ctx->id.operator_id);
		me_set_u8(m, 1, 0);	/* operator spec version */
		me_set_u8(m, 2, 1);	/* ONU type: HGU */
		me_set_u8(m, 3, 2);	/* ONU power supply */
	}

	m = mk(ctx, 0xfff8, 0);					/* 0xFFF8 */
	me_set(m, 0, sn, 8);
	me_set_u8(m, 1, 0xd0);
	me_set_u16(m, 2, 0x002c);

	mk(ctx, 0xff10, 0);					/* ONT generic v2 */

	for (unsigned i = 0; i <= NPPTP; i++) {			/* 0xFF11 */
		m = mk(ctx, 0xff11, i < NPPTP ? (uint16_t)(0x0101 + i) : VEIP_ID);
		me_set_u8(m, 0, 2);
		me_set_u16(m, 1, 0x0010);
		me_set_u8(m, 3, 8);
		me_set_u8(m, 7, 0x0a);
		me_set_u8(m, 8, 0x0a);
		me_set_u8(m, 10, 2);
	}

	m = mk(ctx, 0xfff9, 0);					/* 0xFFF9 */
	me_set(m, 0, sn, 8);

	/* Definitions kept, but not in the live default MIB: 0xFF15,
	 * 0xFF18, 0xFF19, 0xFF1F, 0xFF20, 0xFF26, 0xFF2C, 0xFF37, 247,
	 * 253. 0xFF2C is created on the first WAN alarm by
	 * wan_alarm_update() so alarm reporting still works. */

	/* ---- exist on stock, not part of the upload ---- */
	mk(ctx, 287, 0);					/* OMCI */
}

/* ------------------------------------------------------------- hooks */

void me_after_create(struct omci_ctx *ctx, struct me *m)
{
	(void)ctx;
	switch (m->cls) {
	case 11:		/* OLT-created WiFi LAN-type UNI */
		me_set_u8(m, 0, 0x2f);
		me_set_u8(m, 1, 0x2f);
		me_set_u8(m, 4, 1);		/* locked until the OLT unlocks */
		me_set_u16(m, 7, 2000);		/* max frame size */
		break;
	case 171:
		me_set_u16(m, 1, 64);		/* table max size */
		me_set_u16(m, 2, 0x8100);
		me_set_u16(m, 3, 0x8100);
		me_ext_vlan_defaults(m);
		break;
	}
}

void me_after_set(struct omci_ctx *ctx, struct me *m, uint16_t mask)
{
	switch (m->cls) {
	case 11:
		if (mask & 0x0800) {		/* administrative state */
			unsigned idx = m->id - 0x0101u;

			if (idx < NLAN && ctx->link[idx].known)
				pptp_alarm(ctx, m, idx);
			else if (me_uint(m, 4))
				omci_alarm(ctx, 11, m->id, 0, false);
		}
		break;
	case 0xff18:
		if (mask & 0x0040) {
			int16_t tz = (int16_t)me_uint(m, 9);

			ctx->olt_tz_minutes = tz;
		}
		break;
	}
}

void me_before_get(struct omci_ctx *ctx, struct me *m)
{
	(void)ctx;
	(void)m;
}
