// SPDX-License-Identifier: GPL-2.0-only
/*
 * ME class table: attribute sizes and access from ITU-T G.988 for the
 * standard classes; for the vendor classes (Nokia/ALCL range 0xFF00+ and
 * the vendor-reserved 160/247/253) the sizes are inferred from the stock
 * ONU's MIB upload and the OLT's Set/Create payloads in the reference
 * trace (notes/research/omci.md, "Vendor MEs"). Where the trace does not
 * fix a size, the choice below keeps every observed payload consistent
 * and is marked "guess".
 *
 * up[]: the exact MIB upload layout of the stock ONU (one upload-next
 * message per mask, in this order). Classes without up[] are packed
 * first-fit (G.988 does not prescribe a split).
 */
#include <stddef.h>
#include "omci.h"

#define R	{0, A_R}
#define S(n, f)	{(n), (f)}
#define RO	A_R
#define RW	(A_R | A_W)
#define RWC	(A_R | A_W | A_SBC)
#define RT	(A_R | A_TABLE)
#define RWT	(A_R | A_W | A_TABLE)
#define NU	A_NOUP

static const struct me_class classes[] = {
	{ 2, "ONU data", 0, 1, { S(1, RW) }, 1, { 0x8000 } },
	{ 5, "Cardholder", 0, 9,
	  { S(1, RO), S(1, RW), S(1, RW), S(20, RW), S(20, RO), S(1, RW), S(1, RW), S(1, RW), S(1, RW) },
	  2, { 0xf000, 0x0f80 } },
	{ 6, "Circuit pack", 0, 14,
	  { S(1, RO), S(1, RO), S(8, RO), S(14, RO), S(4, RO), S(1, RW), S(1, RO), S(1, RW),
	    S(20, RO), S(1, RW), S(1, RO), S(1, RO), S(1, RO), S(4, RW) },
	  4, { 0xf000, 0x0f00, 0x00f8, 0x0004 } },
	{ 7, "Software image", 0, 6,
	  { S(14, RO), S(1, RO), S(1, RO), S(1, RO), S(25, RO | NU), S(16, RO | NU) },
	  1, { 0xf000 } },
	/* C_CREATE so the OLT can add the two WiFi LAN-type instances
	 * (0x0105/0x0106) that the live no-PON default does not contain. */
	{ 11, "PPTP Ethernet UNI", C_CREATE, 15,
	  { S(1, RW), S(1, RO), S(1, RW), S(1, RW), S(1, RW), S(1, RO), S(1, RO), S(2, RW),
	    S(1, RW), S(2, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW) },
	  1, { 0xfff0 } },	/* stock uploads attributes 1-12 only */
	/* 53: POTS UNI PPTP. The live default MIB has one instance 0x0201;
	 * the display order fixes the nine attribute sizes below. */
	{ 53, "POTS UNI PPTP", 0, 9,
	  { S(1, RW), S(2, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW),
	    S(1, RO) } },
	{ 45, "MAC bridge service profile", C_CREATE, 10,
	  { S(1, RWC), S(1, RWC), S(1, RWC), S(2, RWC), S(2, RWC), S(2, RWC), S(2, RWC),
	    S(1, RWC), S(1, RWC), S(4, RWC) } },
	{ 47, "MAC bridge port configuration data", C_CREATE, 13,
	  { S(2, RWC), S(1, RWC), S(1, RWC), S(2, RWC), S(2, RWC), S(2, RWC), S(1, RWC),
	    S(1, RWC), S(1, RWC), S(6, RO), S(2, RW), S(2, RW), S(1, RWC) } },
	{ 84, "VLAN tagging filter data", C_CREATE, 3,
	  { S(24, RWC), S(1, RWC), S(1, RWC) } },
	{ 130, "IEEE 802.1p mapper service profile", C_CREATE, 13,
	  { S(2, RWC), S(2, RWC), S(2, RWC), S(2, RWC), S(2, RWC), S(2, RWC), S(2, RWC),
	    S(2, RWC), S(2, RWC), S(1, RWC), S(24, RW), S(1, RWC), S(1, RWC) } },
	{ 131, "OLT-G", C_IDENTITY, 4, { S(4, RW), S(20, RW), S(14, RW), S(14, RW) },
	  3, { 0xc000, 0x2000, 0x1000 } },
	{ 133, "ONU power shedding", 0, 11,
	  { S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW),
	    S(2, RW), S(2, RW), S(2, RO) } },
	{ 134, "IP host config data", C_IDENTITY, 16,
	  { S(1, RW), S(6, RO), S(25, RW), S(4, RW), S(4, RW), S(4, RW), S(4, RW), S(4, RW),
	    S(4, RO), S(4, RO), S(4, RO), S(4, RO), S(4, RO), S(25, RO), S(25, RO), S(2, RW) },
	  2, { 0xde00, 0x2000 } },
	{ 138, "VoIP config data", 0, 8,
	  { S(1, RO), S(1, RW), S(4, RO), S(1, RW), S(2, RW), S(1, RO), S(1, RW), S(25, RO) },
	  1, { 0xfe00 } },
	/* 160: not in the live advertised list, but the live eqptextn
	 * instance exists. Its printed "Alarm Mask" is the ME alarm bitmap,
	 * not an attribute; keep the two modelled attributes. */
	{ 160, "Equipment extension package", 0, 2, { S(2, RW), S(2, RW) }, 1, { 0xc000 } },
	{ 171, "Extended VLAN tagging operation config data", C_CREATE, 8,
	  { S(1, RWC), S(2, RO), S(2, RW), S(2, RW), S(1, RW), S(16, RWT), S(2, RWC), S(24, RW) } },
	/* vendor-reserved range: attribute 3 = model name (\"G-1425-MB\") */
	{ 247, "vendor 247 (model)", C_VENDOR, 3,
	  { S(1, RW | NU), S(1, RW | NU), S(20, RO) }, 1, { 0x2000 } },
	{ 253, "vendor 253 (per UNI)", C_VENDOR, 2, { S(1, RW | NU), S(1, RW) }, 1, { 0x4000 } },
	{ 256, "ONU-G", C_IDENTITY, 13,
	  { S(4, RO), S(14, RO), S(8, RO), S(1, RO), S(1, RO), S(1, RW), S(1, RW), S(1, RO),
	    S(1, RO), S(24, RO), S(12, RO), S(1, RW), S(2, RW) },
	  4, { 0xe000, 0x1f80, 0x0040, 0x0038 } },
	/* Live CTC order/sizes after GEM ports: QoS 2, current mode 1,
	 * PQ scale 1, connectivity 2, uptime 2 (docs/23 4.2). */
	{ 257, "ONU2-G", 0, 14,
	  { S(20, RO), S(1, RO), S(2, RO), S(1, RO), S(1, RW), S(2, RO), S(1, RO), S(1, RO),
	    S(2, RO), S(2, RO), S(1, RW), S(1, RW), S(2, RO), S(2, RO) },
	  2, { 0xf800, 0x07fc } },
	{ 262, "T-CONT", 0, 3, { S(2, RW), S(1, RO), S(1, RW) } },
	{ 263, "ANI-G", 0, 16,
	  { S(1, RO), S(2, RO), S(2, RW), S(1, RO), S(1, RO), S(1, RW), S(1, RW), S(1, RW),
	    S(1, RW), S(2, RO), S(1, RW), S(1, RW), S(2, RO), S(2, RO), S(1, RW), S(1, RW) },
	  1, { 0xffff } },
	{ 264, "UNI-G", C_CREATE, 5, { S(2, RW), S(1, RW), S(1, RO), S(2, RW), S(2, RW) } },
	{ 266, "GEM interworking TP", C_CREATE, 8,
	  { S(2, RWC), S(1, RWC), S(2, RWC), S(2, RWC), S(1, RO), S(1, RO), S(2, RWC), S(1, RW) } },
	{ 268, "GEM port network CTP", C_CREATE, 10,
	  { S(2, RWC), S(2, RWC), S(1, RWC), S(2, RWC), S(2, RWC), S(1, RO), S(2, RWC), S(1, RO),
	    S(2, RWC), S(1, RWC) } },
	{ 272, "GAL Ethernet profile", C_CREATE, 1, { S(2, RWC) } },
	{ 273, "Threshold data 1", C_CREATE, 7,
	  { S(4, RWC), S(4, RWC), S(4, RWC), S(4, RWC), S(4, RWC), S(4, RWC), S(4, RWC) } },
	{ 274, "Threshold data 2", C_CREATE, 7,
	  { S(4, RWC), S(4, RWC), S(4, RWC), S(4, RWC), S(4, RWC), S(4, RWC), S(4, RWC) } },
	{ 277, "Priority queue", 0, 16,
	  { S(1, RO), S(2, RO), S(2, RW), S(2, RW), S(2, RW), S(4, RW), S(2, RW), S(1, RW),
	    S(2, RW), S(4, RW), S(2, RW), S(2, RW), S(8, RW), S(2, RW), S(1, RW), S(1, RW) },
	  2, { 0xfff0, 0x000f } },
	{ 278, "Traffic scheduler", 0, 4, { S(2, RO), S(2, RO), S(1, RO), S(1, RW) } },
	{ 281, "Multicast GEM interworking TP", C_CREATE, 10,
	  { S(2, RWC), S(1, RWC), S(2, RWC), S(2, RWC), S(1, RO), S(1, RO), S(2, RWC), S(1, RWC),
	    S(12, RWT), S(24, RWT) } },
	{ 287, "OMCI", C_NOUPLOAD, 2, { S(2, RT), S(1, RT) } },
	/* 290: Dot1X port extension package. The live default has four
	 * instances (0x0101..0x0104), enable 0, action_register 3. */
	{ 290, "Dot1X port extension", 0, 2, { S(1, RW), S(1, RW) }, 1, { 0xc000 } },
	{ 309, "Multicast operations profile", C_CREATE, 16,
	  { S(1, RWC), S(1, RWC), S(1, RWC), S(2, RWC), S(1, RWC), S(4, RWC), S(24, RWT), S(24, RWT),
	    S(10, RT), S(1, RWC), S(4, RWC), S(4, RWC), S(4, RWC), S(4, RW), S(1, RW), S(3, RWC) } },
	{ 310, "Multicast subscriber config info", C_CREATE, 7,
	  { S(1, RWC), S(2, RWC), S(2, RWC), S(4, RWC), S(1, RWC), S(20, RWT), S(22, RWT) } },
	{ 311, "Multicast subscriber monitor", C_CREATE, 5,
	  { S(1, RWC), S(4, RO), S(4, RO), S(4, RO), S(24, RT) } },
	{ 329, "Virtual Ethernet interface point", 0, 5,
	  { S(1, RW), S(1, RO), S(25, RW), S(2, RW), S(2, RO) }, 1, { 0x1000 } },
	{ 340, "BBF TR-069 management server", 0, 3, { S(1, RW), S(2, RW), S(2, RW) },
	  1, { 0xe000 } },
	/* 349: PoE control. Four instances 0x0101..0x0104 in the live
	 * default MIB, all fields zero. The live omcime list does not
	 * advertise 349; keep the class local and do not add it to the
	 * advertised set until the OLT evidence says otherwise. */
	{ 349, "PoE control", 0, 12,
	  { S(2, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW), S(2, RW), S(2, RW),
	    S(2, RW), S(2, RW), S(2, RW), S(1, RW) } },
	/* 0xFF01: created by the OLT with attribute 2 = 0xffff (a pointer,
	 * null), then polled with Get (all zero on stock): counters? sizes
	 * of 1 and 3..12 are guesses */
	{ 0xff01, "vendor 0xFF01", C_CREATE | C_VENDOR, 12,
	  { S(1, RO), S(2, RWC), S(2, RO), S(2, RO), S(2, RO), S(2, RO), S(2, RO), S(2, RO),
	    S(2, RO), S(2, RO), S(2, RO), S(2, RO) } },
	/* 0xFF10 "ONT generic v2": values redacted in the trace; only the
	 * masks are known (upload ff40/0020/0010, OLT Set d880). Sizes guess. */
	{ 0xff10, "vendor 0xFF10 (ONT generic v2)", C_IDENTITY | C_VENDOR, 12,
	  { S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW),
	    S(16, RW | NU), S(2, RW), S(20, RW), S(20, RW) },
	  3, { 0xff40, 0x0020, 0x0010 } },
	/* 0xFF11 "UNI supplemental 1 v2": 12 bytes, sizes fixed by the
	 * upload and four Sets except which of 2..7 is 16-bit (guess: 2) */
	{ 0xff11, "vendor 0xFF11 (UNI supplemental 1 v2)", C_VENDOR, 11,
	  { S(1, RW), S(2, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW), S(1, RW),
	    S(1, RW), S(1, RW), S(1, RW) },
	  1, { 0xffe0 } },
	/* 0xFF15 (65301), per UNI and VEIP: all 0xff on stock (unset filters?) */
	{ 0xff15, "vendor 0xFF15", C_VENDOR, 13,
	  { S(1, RW), S(4, RW), S(4, RW), S(4, RW), S(4, RW), S(4, RW), S(4, RW), S(5, RW),
	    S(5, RW), S(5, RW), S(5, RW), S(6, RW), S(6, RW) },
	  3, { 0xfe00, 0x01e0, 0x0018 } },
	/* 0xFF18: OLT time. 9 = UTC seconds (Set, then SetTable every few
	 * minutes), 10 = offset minutes (330 = UTC+5:30); 1..7 sizes guess */
	{ 0xff18, "vendor 0xFF18 (OLT time)", C_VENDOR, 10,
	  { S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(4, RW), S(1, RW), S(16, RW | NU),
	    S(4, RW), S(2, RW) },
	  1, { 0xfec0 } },
	/* 0xFF19 "DS VLAN egress": 1 = mode, 2 = table (00 81 <VID>) */
	{ 0xff19, "vendor 0xFF19 (DS VLAN egress)", C_VENDOR, 2, { S(1, RW), S(4, RWT) },
	  1, { 0x8000 } },
	/* 0xFF1F (65311), per UNI: 1500-byte MTU/MRU-like values */
	{ 0xff1f, "vendor 0xFF1F", C_VENDOR, 13,
	  { S(1, RW), S(1, RW), S(25, RW), S(2, RW), S(2, RW), S(2, RW), S(2, RW), S(1, RW),
	    S(1, RW), S(4, RW), S(4, RW), S(2, RW), S(8, RW) },
	  4, { 0xc000, 0x2000, 0x1ff0, 0x0008 } },
	/* 0xFF20 (65312), ANI side 0x8001: four (byte, byte, word) groups */
	{ 0xff20, "vendor 0xFF20", C_VENDOR, 16,
	  { S(1, RW), S(1, RW), S(4, RW), S(1, RW), S(1, RW), S(4, RW), S(1, RW), S(1, RW),
	    S(4, RW), S(1, RW), S(1, RW), S(4, RW), S(1, RW), S(2, RW), S(1, RW), S(2, RW) },
	  2, { 0xfff8, 0x0007 } },
	{ 0xff26, "vendor 0xFF26", C_VENDOR, 1, { S(1, RW) }, 1, { 0x8000 } },
	/* 0xFF2C "ONT customized alarm": no attributes, alarms only */
	{ 0xff2c, "vendor 0xFF2C (ONT customized alarm)", C_VENDOR, 0, { R }, 1, { 0x0000 } },
	/* 0xFF37 "ONU lock key data": written by the OLT at the end of
	 * provisioning; not seen in the upload tail. Sizes guess. */
	{ 0xff37, "vendor 0xFF37 (ONU lock key data)", C_IDENTITY | C_VENDOR | C_NOUPLOAD, 2,
	  { S(4, RW), S(24, RW) } },
	/* The stock omcime list advertises 0xFF02/0xFF04/0xFF0F/0xFF14/
	 * 0xFFFA/0xFFFB but the display-name to class-id binding is not
	 * proven. These six definitions carry the live display names below
	 * as a documented guess; the profile creates the instances with the
	 * same tentative IDs. Verify the binding with a passive OMCI trace
	 * before relying on OLT Get/Create (docs/23 5.3, 6.8). */
	{ 0xff02, "vendor 0xFF02 (GatewayUniSupp_1?)", C_VENDOR, 1, { S(1, RW) } },
	{ 0xff04, "vendor 0xFF04 (OntOpticalSupervision?)", C_VENDOR, 10,
	  { S(1, RW), S(2, RW), S(1, RW), S(2, RW), S(1, RW), S(2, RW), S(1, RW), S(2, RW),
	    S(1, RW), S(2, RW) } },
	{ 0xff0f, "vendor 0xFF0F (Loid?)", C_IDENTITY | C_VENDOR, 4,
	  { S(4, RO), S(25, RO), S(13, RO), S(1, RO) } },
	{ 0xff14, "vendor 0xFF14 (OnuCapacity?)", C_VENDOR, 4,
	  { S(4, RO), S(1, RO), S(1, RO), S(1, RO) } },
	{ 0xfffa, "vendor 0xFFFA (OperatorCUOnuCapability?)", C_VENDOR, 4,
	  { S(4, RO), S(1, RO), S(1, RO), S(1, RO) } },
	{ 0xfffb, "vendor 0xFFFB (unbound)", C_VENDOR, 1, { S(1, RW) } },
	/* 0xFFF8/0xFFF9: start with the ONU serial number (vendor + VSSN) */
	{ 0xfff8, "vendor 0xFFF8", C_IDENTITY | C_VENDOR, 4,
	  { S(8, RO), S(1, RO), S(2, RO), S(1, RO) }, 1, { 0xf000 } },
	{ 0xfff9, "vendor 0xFFF9", C_IDENTITY | C_VENDOR, 4,
	  { S(8, RO), S(1, RO), S(1, RO), S(1, RO) }, 1, { 0xf000 } },
};

/* ME 287 omcime table, exactly the 85 non-zero IDs printed by the stock
 * G-1425-MB default MIB (docs/23 3.3). This is deliberately independent
 * of classes[]: P0 implements only a subset, and a few local classes
 * (PoE 349, 160, 340) are not in the live advertised set. */
static const uint16_t me_adv_ids[] = {
	0x0002, 0x0005, 0x0006, 0x0007, 0x000b, 0x000c, 0x0018, 0x002d,
	0x002e, 0x002f, 0x0031, 0x0032, 0x0035, 0x003a, 0x0052, 0x0054,
	0x0059, 0x005a, 0x0082, 0x0083, 0x0085, 0x0086, 0x0087, 0x0088,
	0x0089, 0x008a, 0x008b, 0x008c, 0x008d, 0x008e, 0x008f, 0x0090,
	0x0091, 0x0092, 0x0093, 0x0094, 0x0096, 0x0097, 0x0098, 0x0099,
	0x009b, 0x009c, 0x009d, 0x00ab, 0x0100, 0x0101, 0x0106, 0x0107,
	0x0108, 0x010a, 0x010b, 0x010c, 0x0110, 0x0111, 0x0112, 0x0115,
	0x0116, 0x0119, 0x011a, 0x011b, 0x011c, 0x011d, 0x011f, 0x0122,
	0x0128, 0x012a, 0x0135, 0x0136, 0x0137, 0x0138, 0x0141, 0x0142,
	0x0149, 0x014e, 0xff01, 0xff02, 0xff04, 0xff0f, 0xff10, 0xff11,
	0xff14, 0xfff8, 0xfff9, 0xfffa, 0xfffb,
};

unsigned me_advertised_count(void)
{
	return sizeof(me_adv_ids) / sizeof(me_adv_ids[0]);
}

uint16_t me_advertised_id(unsigned i)
{
	return i < me_advertised_count() ? me_adv_ids[i] : 0;
}

const struct me_class *me_class_find(uint16_t cls)
{
	for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++)
		if (classes[i].id == cls)
			return &classes[i];
	return NULL;
}

const char *me_class_name(uint16_t cls)
{
	const struct me_class *c = me_class_find(cls);

	return c ? c->name : "unknown";
}

bool class_is_vendor_range(uint16_t cls)
{
	return (cls >= 240 && cls <= 255) || cls >= 0xff00;
}

unsigned me_class_count(void)
{
	return sizeof(classes) / sizeof(classes[0]);
}

const struct me_class *me_class_at(unsigned i)
{
	return i < me_class_count() ? &classes[i] : NULL;
}
