// SPDX-License-Identifier: GPL-2.0-only
/*
 * G.984.3 PLOAM protocol engine (ONU activation O1..O7), Nokia G-1425-MB GPON
 * ONU variant.
 *
 * Port of the GPON engine in drivers/net/ethernet/airoha/airoha_ploam.c,
 * github.com/Sirherobrine23/airoha_kernel branch airoha_all, commit
 * 83fc64e197ba81758c38054245335d4d81ea7816, GPL-2.0-only, (c) Matheus
 * Sampaio Queiroga. Message handlers, the EN7521 duplicate filter, the
 * acknowledgement/REI/password/encryption-key encodings and the state
 * transitions follow the reference. Differences:
 *  - the message codec (net/xpon/ploam_msg.h, not part of the checkout) is
 *    replaced by onu_ploam_pack()/_unpack() on the same FIFO word order
 *    (first wire octet in bits 31:24 of word 0);
 *  - set_eqd_o4/adjust_eqd_o5 return an error to refuse an EqD (the
 *    safety controller range-checks it); O4 -> O5 happens only on success;
 *  - set_overhead receives the decoded Upstream_Overhead, and the O2 -> O3
 *    transition happens only when it returns 0 (the laser gate);
 *  - onu_ploam_reset() reports the transition to O1 through state_changed,
 *    so the hardware activation register always follows the engine;
 *  - Deactivate_ONU-ID is honoured in O3 as well (a broadcast deactivate
 *    reaches an ONU before it has an ONU-ID);
 *  - Request_Key returns the key synchronously (new_key) instead of the
 *    reference's later ploam_set_aes_key() call;
 *  - dying gasp and LOS->O6 entry are not used: the controller turns the
 *    laser off and drops to O1 on any loss of downstream sync instead.
 * The engine has no hardware access and no logging: nothing it handles
 * (serial numbers, passwords, keys) can leak from here.
 */
#include "onu-ploam.h"

#define PLOAM_REPEATED_MSG_REPS		3	/* EN7523 vendor activation path */

static const char *const onu_state_names[] = {
	[0] = "O?", [ONU_O1] = "O1", [ONU_O2] = "O2", [ONU_O3] = "O3",
	[ONU_O4] = "O4", [ONU_O5] = "O5", [ONU_O6] = "O6", [ONU_O7] = "O7",
};

const char *onu_state_name(enum onu_state s)
{
	return (unsigned int)s < ARRAY_SIZE(onu_state_names) ?
	       onu_state_names[s] : "O?";
}

/* --------------------------------------------------------------------
 * Codec. Wire format (12 octets, CRC added/checked by the MAC):
 *   octet 1: ONU-ID, octet 2: message ID, octets 3..12: content.
 * The FIFO presents them as three numeric words, octet 1 in bits 31:24.
 * ------------------------------------------------------------------ */

void onu_ploam_unpack(const u32 w[ONU_PLOAM_WORDS], u8 *onu_id, u8 *type,
		      u8 c[ONU_PLOAM_CONTENT_LEN])
{
	u8 body[ONU_PLOAM_WORDS * 4];
	int i;

	for (i = 0; i < ONU_PLOAM_WORDS; i++)
		put_unaligned_be32(w[i], body + 4 * i);
	*onu_id = body[0];
	*type = body[1];
	memcpy(c, body + 2, ONU_PLOAM_CONTENT_LEN);
}

void onu_ploam_pack(u32 w[ONU_PLOAM_WORDS], u8 onu_id, u8 type,
		    const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	u8 body[ONU_PLOAM_WORDS * 4];
	int i;

	body[0] = onu_id;
	body[1] = type;
	memcpy(body + 2, c, ONU_PLOAM_CONTENT_LEN);
	for (i = 0; i < ONU_PLOAM_WORDS; i++)
		w[i] = get_unaligned_be32(body + 4 * i);
}

void onu_ploam_decode_uo(const u8 c[ONU_PLOAM_CONTENT_LEN],
			 struct onu_burst_overhead *uo)
{
	/*
	 * c[0] guard bits, c[1] type 1 preamble bits, c[2] type 2 preamble
	 * bits, c[3] type 3 pattern, c[4..6] delimiter, c[7] options
	 * (bits 7:6 reserved, 5 pre-assigned EqD, 4 SN mask, 3:2 extra SN
	 * transmissions, 1:0 power level mode), c[8..9] pre-assigned delay.
	 */
	uo->guard_bits = c[0];
	uo->t1_bits = c[1];
	uo->t2_bits = c[2];
	uo->t3_pattern = c[3];
	memcpy(uo->delimiter, &c[4], 3);
	uo->options = c[7];
	uo->pre_eqd = (c[7] >> 5) & 1;
	uo->sn_mask = (c[7] >> 4) & 1;
	uo->extra_sn = (c[7] >> 2) & 3;
	uo->power_level = c[7] & 3;
	uo->pre_delay = (u16)(c[8] << 8 | c[9]);
}

/* --------------------------------------------------------------------
 * EN7521 duplicate filter (reference): the OLT repeats critical messages;
 * of each run of identical consecutive messages, the 1st, 4th, 7th, ...
 * pass. Ranging_Time compares ONU-ID, type and content[0..4] only.
 * ------------------------------------------------------------------ */

static bool ploam_filter_suppress(struct onu_ploam *pp,
				  const u32 w[ONU_PLOAM_WORDS], u8 type)
{
	bool same;

	if (!pp->dedup_valid) {
		memcpy(pp->dedup_prev, w, sizeof(pp->dedup_prev));
		pp->dedup_valid = true;
		pp->dedup_cnt = 1;
		return false;
	}

	if (type == PLOAMD_RANGING_TIME)
		same = w[0] == pp->dedup_prev[0] &&
		       (w[1] >> 8) == (pp->dedup_prev[1] >> 8);
	else
		same = w[0] == pp->dedup_prev[0] &&
		       w[1] == pp->dedup_prev[1] &&
		       w[2] == pp->dedup_prev[2];

	memcpy(pp->dedup_prev, w, sizeof(pp->dedup_prev));
	if (!same) {
		pp->dedup_cnt = 1;
		return false;
	}
	pp->dedup_cnt++;
	return (pp->dedup_cnt % 3) != 1;
}

/* --------------------------------------------------------------------
 * Upstream messages (sent through ops->send, which onu-ctl.c gates)
 * ------------------------------------------------------------------ */

static void ploam_send(struct onu_ploam *pp, u8 type,
		       const u8 c[ONU_PLOAM_CONTENT_LEN], int times)
{
	u32 w[ONU_PLOAM_WORDS];

	onu_ploam_pack(w, pp->onu_id, type, c);
	pp->ops->send(pp->priv, w, times);
	onu_memzero(w, sizeof(w));
}

static void ploam_send_password(struct onu_ploam *pp)
{
	u8 c[ONU_PLOAM_CONTENT_LEN] = { 0 };

	memcpy(c, pp->passwd, ONU_PASSWD_LEN);
	ploam_send(pp, PLOAMU_PASSWORD, c, PLOAM_REPEATED_MSG_REPS);
	onu_memzero(c, sizeof(c));
}

static void ploam_send_rei(struct onu_ploam *pp, u32 bip_count)
{
	u8 c[ONU_PLOAM_CONTENT_LEN] = { 0 };

	put_unaligned_be32(bip_count, &c[0]);
	c[4] = pp->rei_seq & 0x0f;
	pp->rei_seq = (pp->rei_seq + 1) & 0x0f;
	ploam_send(pp, PLOAMU_REI, c, 1);
}

/* Acknowledge: DM_ID, then octets 1..9 of the downstream message */
static void ploam_send_ack(struct onu_ploam *pp, u8 onu_id, u8 type,
			   const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	u8 ack[ONU_PLOAM_CONTENT_LEN] = { 0 };

	ack[0] = type;
	ack[1] = onu_id;
	ack[2] = type;
	memcpy(&ack[3], c, 7);
	ploam_send(pp, PLOAMU_ACK, ack, PLOAM_REPEATED_MSG_REPS);
}

static void ploam_send_encrypt_key(struct onu_ploam *pp)
{
	u8 c[ONU_PLOAM_CONTENT_LEN] = { 0 };
	int i;

	/*
	 * Two fragments of 8 key bytes (reference, as the Nokia/ALCL OLT
	 * expects): octet 3 key index, octet 4 fragment index, 5..12 key.
	 */
	for (i = 0; i < 2; i++) {
		c[0] = pp->key_idx;
		c[1] = i;
		memcpy(&c[2], pp->aes_key + i * 8, 8);
		ploam_send(pp, PLOAMU_ENCRYPTION_KEY, c, PLOAM_REPEATED_MSG_REPS);
	}
	onu_memzero(c, sizeof(c));
}

static void ploam_set_state(struct onu_ploam *pp, enum onu_state state)
{
	enum onu_state old = pp->state;

	if (old == state)
		return;
	pp->state = state;
	/*
	 * Serial_Number_ONU is not queued on entering O3: the GPON MAC builds
	 * it from G_VENDOR_ID/G_VS_SN and sends it in the OLT's serial number
	 * grant itself (reference).
	 */
	pp->ops->state_changed(pp->priv, old, state);
}

/* --------------------------------------------------------------------
 * Downstream handlers; called after the ONU-ID and duplicate checks.
 * c[N] is message octet N+3.
 * ------------------------------------------------------------------ */

static void handle_upstream_overhead(struct onu_ploam *pp, u8 onu_id,
				     const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	struct onu_burst_overhead uo;

	if (onu_id != ONU_ID_BCAST || pp->state != ONU_O2)
		return;
	onu_ploam_decode_uo(c, &uo);
	if (pp->ops->set_overhead(pp->priv, &uo))
		return;		/* not authorised: stay in O2, silent */
	ploam_set_state(pp, ONU_O3);
}

static void handle_assign_onu_id(struct onu_ploam *pp, u8 onu_id,
				 const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	if (onu_id != ONU_ID_BCAST || pp->state != ONU_O3)
		return;
	/* c[0] new ONU-ID, c[1..8] the serial number it is meant for */
	if (memcmp(&c[1], pp->sn, ONU_SN_LEN))
		return;
	if (c[0] == ONU_ID_UNASSIGNED)
		return;
	/* reference order: O4 first, then the ONU-ID register */
	ploam_set_state(pp, ONU_O4);
	pp->onu_id = c[0];
	pp->ops->set_onu_id(pp->priv, pp->onu_id);
}

static void handle_ranging_time(struct onu_ploam *pp,
				const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	u32 eqd;

	if (pp->state != ONU_O4 && pp->state != ONU_O5)
		return;
	/* c[0] bit 0: path (1 = protection, ignored); c[1..4] EqD */
	if (c[0] & 1)
		return;
	eqd = get_unaligned_be32(&c[1]);

	if (pp->state == ONU_O4) {
		if (pp->ops->set_eqd_o4(pp->priv, eqd))
			return;
		pp->eqd = eqd;
		pp->ops->enable_us_fec(pp->priv);
		ploam_set_state(pp, ONU_O5);
	} else if (!pp->ops->adjust_eqd_o5(pp->priv, pp->eqd, eqd)) {
		pp->eqd = eqd;
	}
}

static void handle_deactivate_onu(struct onu_ploam *pp, u8 onu_id)
{
	if (onu_id != pp->onu_id && onu_id != ONU_ID_BCAST)
		return;
	if (pp->state != ONU_O3 && pp->state != ONU_O4 &&
	    pp->state != ONU_O5 && pp->state != ONU_O6)
		return;
	pp->ops->deactivate(pp->priv);
}

static void handle_disable_sn(struct onu_ploam *pp,
			      const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	u8 mode = c[0];
	bool ours = !memcmp(&c[1], pp->sn, ONU_SN_LEN);

	if (pp->state == ONU_O7) {
		if (mode == DISABLE_SN_PARTICIPATE_ALL ||
		    (mode == DISABLE_SN_PARTICIPATE && ours)) {
			pp->emergency = false;
			onu_ploam_reset(pp);
			onu_ploam_start(pp);
		}
	} else if (pp->state != ONU_O1) {
		if (mode == DISABLE_SN_DENIED_ALL ||
		    (mode == DISABLE_SN_DENIED && ours)) {
			pp->emergency = true;
			ploam_set_state(pp, ONU_O7);
		}
	}
}

static void handle_encrypted_port_id(struct onu_ploam *pp, u8 onu_id,
				     u8 type, const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	u16 port_id;

	if (onu_id != pp->onu_id)
		return;
	/* c[0] bits 1:0 encrypt; c[1] port bits 11:4; c[2] bits 7:4 port 3:0 */
	port_id = (u16)(c[1] << 4 | (c[2] >> 4));
	pp->ops->set_gem_encryption(pp->priv, port_id, c[0] & 3);
	ploam_send_ack(pp, onu_id, type, c);
}

static void handle_request_password(struct onu_ploam *pp, u8 onu_id)
{
	if (onu_id != pp->onu_id)
		return;
	if (pp->state == ONU_O5)
		ploam_send_password(pp);
}

static void handle_assign_alloc_id(struct onu_ploam *pp, u8 onu_id, u8 type,
				   const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	u16 alloc_id;

	if (onu_id != pp->onu_id)
		return;
	if (pp->state == ONU_O5) {
		/* c[0] Alloc-ID 11:4, c[1] bits 7:4 Alloc-ID 3:0, c[2] type */
		alloc_id = (u16)(c[0] << 4 | (c[1] >> 4));
		if (alloc_id != pp->onu_id)
			pp->ops->set_alloc_id(pp->priv, alloc_id, c[2] == 0x01);
	}
	ploam_send_ack(pp, onu_id, type, c);
}

static void handle_popup(struct onu_ploam *pp, u8 onu_id)
{
	if (onu_id != pp->onu_id && onu_id != ONU_ID_BCAST)
		return;
	if (pp->state != ONU_O6)
		return;
	ploam_set_state(pp, onu_id == ONU_ID_BCAST ? ONU_O4 : ONU_O5);
}

static void handle_request_key(struct onu_ploam *pp, u8 onu_id)
{
	if (onu_id != pp->onu_id || pp->state != ONU_O5)
		return;
	if (pp->ops->new_key(pp->priv, pp->aes_key))
		return;
	/*
	 * Announce the key under the index the OLT is still using and only
	 * then flip (reference).
	 */
	ploam_send_encrypt_key(pp);
	pp->key_idx ^= 1;
}

static void handle_configure_port_id(struct onu_ploam *pp, u8 onu_id,
				     u8 type, const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	u16 port_id;

	if (onu_id != pp->onu_id)
		return;
	if (pp->state == ONU_O5) {
		/* c[0] bit 0 activate; c[1] port 11:4; c[2] bits 7:4 port 3:0 */
		port_id = (u16)(c[1] << 4 | (c[2] >> 4));
		/* no acknowledgement until the hardware accepted it */
		if (pp->ops->set_omci_gem(pp->priv, port_id, c[0] & 1))
			return;
	}
	ploam_send_ack(pp, onu_id, type, c);
}

static void handle_ber_interval(struct onu_ploam *pp, u8 onu_id, u8 type,
				const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	if (onu_id != pp->onu_id && onu_id != ONU_ID_BCAST)
		return;
	/* c[0..3] interval in 125 us frames */
	if (pp->state == ONU_O5)
		pp->ops->set_ber_interval(pp->priv, get_unaligned_be32(&c[0]) >> 3);
	ploam_send_ack(pp, onu_id, type, c);
}

static void handle_key_switching_time(struct onu_ploam *pp, u8 onu_id,
				      u8 type, const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	if (onu_id != pp->onu_id)
		return;
	if (pp->state == ONU_O5)
		pp->ops->set_key_switch_time(pp->priv, get_unaligned_be32(&c[0]));
	ploam_send_ack(pp, onu_id, type, c);
}

static void handle_extended_burst_length(struct onu_ploam *pp, u8 onu_id,
					 const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	if (onu_id != ONU_ID_BCAST || pp->state != ONU_O3)
		return;
	/* c[0] type 3 preamble bytes before ranging, c[1] after */
	pp->ops->set_t3_preamble(pp->priv, c[0], c[1]);
}

static void handle_swift_popup(struct onu_ploam *pp, u8 onu_id)
{
	if (onu_id == ONU_ID_BCAST && pp->state == ONU_O6)
		ploam_set_state(pp, ONU_O5);
}

static void handle_ranging_adjustment(struct onu_ploam *pp, u8 onu_id,
				      u8 type, const u8 c[ONU_PLOAM_CONTENT_LEN])
{
	u32 offset, eqd;

	if (onu_id != pp->onu_id && onu_id != ONU_ID_BCAST)
		return;
	if (pp->state == ONU_O5) {
		/* c[0] bit 1: 1 = decrease; c[1..4] EqD offset */
		offset = get_unaligned_be32(&c[1]);
		if (offset) {
			eqd = (c[0] & 2) ? pp->eqd - offset : pp->eqd + offset;
			if (!pp->ops->adjust_eqd_o5(pp->priv, pp->eqd, eqd))
				pp->eqd = eqd;
		}
	}
	ploam_send_ack(pp, onu_id, type, c);
}

/* --------------------------------------------------------------------
 * Public API
 * ------------------------------------------------------------------ */

void onu_ploam_init(struct onu_ploam *pp, const struct onu_ploam_ops *ops,
		    void *priv)
{
	memset(pp, 0, sizeof(*pp));
	pp->ops = ops;
	pp->priv = priv;
	pp->state = ONU_O1;
	pp->onu_id = ONU_ID_UNASSIGNED;
}

void onu_ploam_set_identity(struct onu_ploam *pp, const u8 sn[ONU_SN_LEN],
			    const u8 passwd[ONU_PASSWD_LEN])
{
	memcpy(pp->sn, sn, ONU_SN_LEN);
	memcpy(pp->passwd, passwd, ONU_PASSWD_LEN);
}

void onu_ploam_clear_identity(struct onu_ploam *pp)
{
	onu_memzero(pp->sn, sizeof(pp->sn));
	onu_memzero(pp->passwd, sizeof(pp->passwd));
	onu_memzero(pp->aes_key, sizeof(pp->aes_key));
}

void onu_ploam_reset(struct onu_ploam *pp)
{
	enum onu_state old = pp->state;

	pp->state = ONU_O1;
	pp->onu_id = ONU_ID_UNASSIGNED;
	pp->rei_seq = 0;
	pp->eqd = 0;
	pp->dedup_valid = false;
	pp->dedup_cnt = 0;
	/* emergency is sticky: only Disable_SN "participate" clears it */
	if (old != ONU_O1)
		pp->ops->state_changed(pp->priv, old, ONU_O1);
}

void onu_ploam_start(struct onu_ploam *pp)
{
	if (pp->state != ONU_O1)
		return;
	ploam_set_state(pp, pp->emergency ? ONU_O7 : ONU_O2);
}

void onu_ploam_rx(struct onu_ploam *pp, const u32 w[ONU_PLOAM_WORDS])
{
	u8 c[ONU_PLOAM_CONTENT_LEN];
	u8 onu_id, type;

	onu_ploam_unpack(w, &onu_id, &type, c);
	if (onu_id != ONU_ID_BCAST && onu_id != pp->onu_id)
		return;
	if (ploam_filter_suppress(pp, w, type)) {
		pp->rx_suppressed++;
		return;
	}
	pp->rx_handled++;

	switch (type) {
	case PLOAMD_UPSTREAM_OVERHEAD:
		handle_upstream_overhead(pp, onu_id, c);
		break;
	case PLOAMD_ASSIGN_ONU_ID:
		handle_assign_onu_id(pp, onu_id, c);
		break;
	case PLOAMD_RANGING_TIME:
		handle_ranging_time(pp, c);
		break;
	case PLOAMD_DEACTIVATE_ONU_ID:
		handle_deactivate_onu(pp, onu_id);
		break;
	case PLOAMD_DISABLE_SN:
		handle_disable_sn(pp, c);
		break;
	case PLOAMD_ENCRYPTED_PORT_ID:
		handle_encrypted_port_id(pp, onu_id, type, c);
		break;
	case PLOAMD_REQUEST_PASSWORD:
		handle_request_password(pp, onu_id);
		break;
	case PLOAMD_ASSIGN_ALLOC_ID:
		handle_assign_alloc_id(pp, onu_id, type, c);
		break;
	case PLOAMD_POPUP:
		handle_popup(pp, onu_id);
		break;
	case PLOAMD_REQUEST_KEY:
		handle_request_key(pp, onu_id);
		break;
	case PLOAMD_CONFIGURE_PORT_ID:
		handle_configure_port_id(pp, onu_id, type, c);
		break;
	case PLOAMD_BER_INTERVAL:
		handle_ber_interval(pp, onu_id, type, c);
		break;
	case PLOAMD_KEY_SWITCHING_TIME:
		handle_key_switching_time(pp, onu_id, type, c);
		break;
	case PLOAMD_EXT_BURST_LENGTH:
		handle_extended_burst_length(pp, onu_id, c);
		break;
	case PLOAMD_SWIFT_POPUP:
		handle_swift_popup(pp, onu_id);
		break;
	case PLOAMD_RANGING_ADJUSTMENT:
		handle_ranging_adjustment(pp, onu_id, type, c);
		break;
	default:
		/* PEE, PST, Change_Power_Level, PON-ID, Sleep_Allow, ... */
		break;
	}
	onu_memzero(c, sizeof(c));
}

void onu_ploam_notify_ber(struct onu_ploam *pp, u32 bip_count)
{
	if (pp->state == ONU_O5)
		ploam_send_rei(pp, bip_count);
}
