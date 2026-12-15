/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * G.984.3 PLOAM protocol engine (ONU activation O1..O7) for the Nokia
 * G-1425-MB GPON ONU variant.
 *
 * Ported from the GPON half of drivers/net/ethernet/airoha/airoha_ploam.{c,h}
 * in github.com/Sirherobrine23/airoha_kernel branch airoha_all, commit
 * 83fc64e197ba81758c38054245335d4d81ea7816 (GPL-2.0-only, Matheus Sampaio
 * Queiroga). The engine is hardware-free: every effect goes through
 * struct onu_ploam_ops, which onu-ctl.c implements (and gates). See
 * onu-ploam.c for what differs from the reference.
 */
#ifndef G1425MB_ONU_PLOAM_H
#define G1425MB_ONU_PLOAM_H

#include "onu-compat.h"

#define ONU_PLOAM_WORDS			3	/* FIFO words per message */
#define ONU_PLOAM_CONTENT_LEN		10	/* octets 3..12 */
#define ONU_SN_LEN			8
#define ONU_PASSWD_LEN			10
#define ONU_AES_KEY_LEN			16
#define ONU_ID_BCAST			0xff
#define ONU_ID_UNASSIGNED		0xff

/* Values equal the EN7528 GPON MAC activation register (G_ACTIVATION_ST). */
enum onu_state {
	ONU_O1 = 1,	/* initial */
	ONU_O2,		/* standby */
	ONU_O3,		/* serial number */
	ONU_O4,		/* ranging */
	ONU_O5,		/* operation */
	ONU_O6,		/* POPUP */
	ONU_O7,		/* emergency stop */
};

/* Downstream message identifiers, G.984.3 9.2.3 */
#define PLOAMD_UPSTREAM_OVERHEAD	0x01
#define PLOAMD_SN_MASK			0x02
#define PLOAMD_ASSIGN_ONU_ID		0x03
#define PLOAMD_RANGING_TIME		0x04
#define PLOAMD_DEACTIVATE_ONU_ID	0x05
#define PLOAMD_DISABLE_SN		0x06
#define PLOAMD_ENCRYPTED_PORT_ID	0x08
#define PLOAMD_REQUEST_PASSWORD		0x09
#define PLOAMD_ASSIGN_ALLOC_ID		0x0a
#define PLOAMD_NO_MESSAGE		0x0b
#define PLOAMD_POPUP			0x0c
#define PLOAMD_REQUEST_KEY		0x0d
#define PLOAMD_CONFIGURE_PORT_ID	0x0e
#define PLOAMD_PEE			0x0f
#define PLOAMD_CHANGE_POWER_LEVEL	0x10
#define PLOAMD_PST			0x11
#define PLOAMD_BER_INTERVAL		0x12
#define PLOAMD_KEY_SWITCHING_TIME	0x13
#define PLOAMD_EXT_BURST_LENGTH		0x14
#define PLOAMD_PON_ID			0x15
#define PLOAMD_SWIFT_POPUP		0x16
#define PLOAMD_RANGING_ADJUSTMENT	0x17
#define PLOAMD_SLEEP_ALLOW		0x18

/* Upstream message identifiers, G.984.3 9.2.4 */
#define PLOAMU_SN_ONU			0x01	/* built by the MAC itself */
#define PLOAMU_PASSWORD			0x02
#define PLOAMU_DYING_GASP		0x03
#define PLOAMU_NO_MESSAGE		0x04
#define PLOAMU_ENCRYPTION_KEY		0x05
#define PLOAMU_PEE			0x06
#define PLOAMU_PST			0x07
#define PLOAMU_REI			0x08
#define PLOAMU_ACK			0x09
#define PLOAMU_SLEEP_REQUEST		0x0a

/* Disable_Serial_Number octet 3, G.984.3 9.2.3.6 */
#define DISABLE_SN_DENIED		0xff	/* this SN: denied upstream access */
#define DISABLE_SN_DENIED_ALL		0xf0	/* all ONUs denied */
#define DISABLE_SN_PARTICIPATE_ALL	0x0f	/* all denied ONUs may range again */
#define DISABLE_SN_PARTICIPATE		0x00	/* this SN may range again */

/* Upstream_Overhead, G.984.3 9.2.3.1 (OLT parameters, not identity) */
struct onu_burst_overhead {
	u8 guard_bits;
	u8 t1_bits;
	u8 t2_bits;
	u8 t3_pattern;
	u8 delimiter[3];
	u8 options;		/* octet 10 as received */
	bool pre_eqd;		/* octet 10 bit 5: pre-assigned EqD used */
	bool sn_mask;		/* octet 10 bit 4 */
	u8 extra_sn;		/* octet 10 bits 3:2 */
	u8 power_level;		/* octet 10 bits 1:0 */
	u16 pre_delay;		/* octets 11-12 */
};

/*
 * Effects requested by the engine. All run in the caller's context (the
 * ONU poll thread), never re-enter the engine except where noted, and are
 * the only way the engine reaches hardware.
 */
struct onu_ploam_ops {
	/* queue @times copies of an upstream PLOAM (FIFO word order) */
	void (*send)(void *priv, const u32 w[ONU_PLOAM_WORDS], int times);
	void (*set_onu_id)(void *priv, u8 onu_id);
	/* O4 -> O5: absolute EqD in bits; non-zero return keeps O4 */
	int (*set_eqd_o4)(void *priv, u32 eqd);
	/* O5: new absolute EqD; non-zero return keeps the old value */
	int (*adjust_eqd_o5)(void *priv, u32 cur_eqd, u32 new_eqd);
	void (*enable_us_fec)(void *priv);
	/* O2 -> O3 gate: non-zero return holds O2 (and keeps silent) */
	int (*set_overhead)(void *priv, const struct onu_burst_overhead *uo);
	void (*set_t3_preamble)(void *priv, u8 o3_t3, u8 o5_t3);
	void (*set_key_switch_time)(void *priv, u32 superframe);
	/* fill @key with a new AES key and load it as the shadow key */
	int (*new_key)(void *priv, u8 key[ONU_AES_KEY_LEN]);
	void (*set_ber_interval)(void *priv, u32 interval_ms);
	/* non-zero return: Configure_Port-ID not acknowledged (OLT retries) */
	int (*set_omci_gem)(void *priv, u16 port_id, bool valid);
	void (*set_gem_encryption)(void *priv, u16 port_id, u8 mode);
	void (*set_alloc_id)(void *priv, u16 alloc_id, bool allocate);
	void (*state_changed)(void *priv, enum onu_state old, enum onu_state now);
	/* Deactivate_ONU-ID for us; may call onu_ploam_reset()/_start() */
	void (*deactivate)(void *priv);
};

struct onu_ploam {
	const struct onu_ploam_ops *ops;
	void *priv;

	enum onu_state state;
	u8 onu_id;
	bool emergency;		/* sticky O7 until Disable_SN "participate" */

	u8 sn[ONU_SN_LEN];
	u8 passwd[ONU_PASSWD_LEN];

	u8 aes_key[ONU_AES_KEY_LEN];
	u8 key_idx;

	u8 rei_seq;		/* 4-bit REI sequence number */
	u32 eqd;		/* current absolute EqD (bits) */

	/* EN7521 downstream duplicate filter (reference) */
	u32 dedup_prev[ONU_PLOAM_WORDS];
	bool dedup_valid;
	u32 dedup_cnt;

	/* statistics (no payloads) */
	u32 rx_handled;
	u32 rx_suppressed;
};

void onu_ploam_init(struct onu_ploam *pp, const struct onu_ploam_ops *ops,
		    void *priv);
void onu_ploam_set_identity(struct onu_ploam *pp, const u8 sn[ONU_SN_LEN],
			    const u8 passwd[ONU_PASSWD_LEN]);
void onu_ploam_clear_identity(struct onu_ploam *pp);
/* back to O1 (state_changed is called if the state changes) */
void onu_ploam_reset(struct onu_ploam *pp);
/* O1 -> O2, or O7 if the OLT had disabled this ONU */
void onu_ploam_start(struct onu_ploam *pp);
void onu_ploam_rx(struct onu_ploam *pp, const u32 w[ONU_PLOAM_WORDS]);
void onu_ploam_notify_ber(struct onu_ploam *pp, u32 bip_count);

static inline enum onu_state onu_ploam_state(const struct onu_ploam *pp)
{
	return pp->state;
}

/* Decode the Upstream_Overhead content octets (3..12). */
void onu_ploam_decode_uo(const u8 c[ONU_PLOAM_CONTENT_LEN],
			 struct onu_burst_overhead *uo);
/* Split FIFO words into ONU-ID, type and content octets. */
void onu_ploam_unpack(const u32 w[ONU_PLOAM_WORDS], u8 *onu_id, u8 *type,
		      u8 c[ONU_PLOAM_CONTENT_LEN]);
void onu_ploam_pack(u32 w[ONU_PLOAM_WORDS], u8 onu_id, u8 type,
		    const u8 c[ONU_PLOAM_CONTENT_LEN]);

const char *onu_state_name(enum onu_state s);

#endif /* G1425MB_ONU_PLOAM_H */
