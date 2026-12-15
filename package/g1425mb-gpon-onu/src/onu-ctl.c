// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nokia G-1425-MB GPON ONU: activation controller and laser safety gates.
 * See onu-ctl.h for the rules. New code for this port; the hardware split
 * (what happens on O2/O3/O4/O5/O7 entry, TO1, BER/REI timer, EqD, OMCC)
 * follows gpon_cb_*() and the timers in drivers/net/ethernet/airoha/
 * airoha_xpon.c of github.com/Sirherobrine23/airoha_kernel, branch
 * airoha_all, commit 83fc64e197ba81758c38054245335d4d81ea7816
 * (GPL-2.0-only, Matheus Sampaio Queiroga), with the laser policy made
 * stricter: no O6/POPUP recovery, no automatic restart after a
 * deactivation, and a person has to arm the transmitter.
 */
#include "onu-ctl.h"

/* the DDM is refreshed about once a second; give it time after laser off */
#define ONU_OPTICS_SETTLE_MS		2500

#define ctl_eventf(c, crit, ...) do {						\
	onu_snprintf((c)->last_event, sizeof((c)->last_event), __VA_ARGS__);	\
	(c)->hw->event((c)->hw_priv, (crit), (c)->last_event);			\
} while (0)

static const char *const id_src_names[] = {
	[ONU_ID_SRC_NONE] = "none",
	[ONU_ID_SRC_RI] = "ri",
	[ONU_ID_SRC_UCI] = "uci",
	[ONU_ID_SRC_MIXED] = "uci+ri",
};

const char *onu_identity_source_name(enum onu_identity_source s)
{
	return (unsigned int)s < ARRAY_SIZE(id_src_names) ? id_src_names[s] : "?";
}

static void ctl_halt(struct onu_ctl *c, const char *why);

/*
 * The one laser-off path. Always commands the hardware (also when the
 * controller already believes the laser is off), so every abnormal event
 * re-asserts TX_DISABLE and the soft TX disable.
 */
static void ctl_laser_off(struct onu_ctl *c, const char *why)
{
	int ret = c->hw->laser(c->hw_priv, false);

	if (c->laser_on) {
		c->laser_on = false;
		c->laser_off_at = c->now;
		c->laser_on_total_ms += c->now - c->laser_on_at;
		c->off_baseline_valid = false;
		ctl_eventf(c, false, "laser off: %s", why);
	}
	c->prev_valid = false;
	if (ret && !c->halted)
		ctl_halt(c, "laser-off readback failed (TX_DISABLE or optics)");
}

static void ctl_halt(struct onu_ctl *c, const char *why)
{
	if (c->halted) {
		c->hw->laser(c->hw_priv, false);
		return;
	}
	c->halted = true;
	c->armed = false;
	onu_snprintf(c->halt_reason, sizeof(c->halt_reason), "%s", why);
	ctl_laser_off(c, why);
	c->hw->mpi_tx(c->hw_priv, false);
	c->hw->set_serial(c->hw_priv, NULL);
	c->hw->set_onu_id(c->hw_priv, ONU_ID_UNASSIGNED);
	c->hw->us_fec(c->hw_priv, false);
	c->hw->set_activation(c->hw_priv, ONU_O1);
	c->onu_id_hw = ONU_ID_UNASSIGNED;
	c->omci_gem_valid = false;
	c->ber_interval_ms = 0;
	/* O7 stays visible as the state; everything else reads O1 */
	if (c->pp.state != ONU_O7)
		c->pp.state = ONU_O1;
	c->pp.onu_id = ONU_ID_UNASSIGNED;
	ctl_eventf(c, true, "HALT: %s; laser off, reload the module to clear", why);
}

void onu_ctl_halt(struct onu_ctl *c, const char *why)
{
	ctl_halt(c, why);
}

/* Laser off, engine back to O1, then O2 again if the downstream is up. */
static void ctl_deactivate(struct onu_ctl *c, const char *why, bool disarm)
{
	if (disarm && c->armed) {
		c->armed = false;
		ctl_eventf(c, false, "disarmed: %s", why);
	}
	ctl_laser_off(c, why);
	if (c->halted)
		return;
	onu_ploam_reset(&c->pp);
	if (c->synced && !c->halted)
		onu_ploam_start(&c->pp);
}

/* ------------------------------------------------------------------
 * Engine callbacks
 * ---------------------------------------------------------------- */

static void cb_send(void *priv, const u32 w[ONU_PLOAM_WORDS], int times)
{
	struct onu_ctl *c = priv;
	enum onu_state s = c->pp.state;

	/* Never queue upstream PLOAM unless the laser is on in O3..O5. */
	if (!c->laser_on || c->halted || s < ONU_O3 || s > ONU_O5) {
		c->ploam_tx_dropped++;
		return;
	}
	if (c->hw->ploam_tx(c->hw_priv, w, times)) {
		c->ploam_tx_dropped++;
		return;
	}
	c->ploam_tx += times;
}

static void cb_set_onu_id(void *priv, u8 onu_id)
{
	struct onu_ctl *c = priv;

	c->onu_id_hw = onu_id;
	c->hw->set_onu_id(c->hw_priv, onu_id);
	ctl_eventf(c, false, "assigned ONU-ID %u", onu_id);
}

static int cb_set_eqd_o4(void *priv, u32 eqd)
{
	struct onu_ctl *c = priv;

	if (eqd > c->p.eqd_max) {
		ctl_halt(c, "Ranging_Time EqD outside the G.984 range");
		return -ERANGE;
	}
	c->eqd_hw = eqd;
	c->hw->set_eqd(c->hw_priv, eqd);
	ctl_eventf(c, false, "ranged: EqD %u bits", eqd);
	return 0;
}

static int cb_adjust_eqd_o5(void *priv, u32 cur_eqd, u32 new_eqd)
{
	struct onu_ctl *c = priv;

	if (new_eqd > c->p.eqd_max) {
		ctl_halt(c, "EqD adjustment outside the G.984 range");
		return -ERANGE;
	}
	c->hw->adjust_eqd(c->hw_priv, cur_eqd, new_eqd);
	c->eqd_hw = new_eqd;
	return 0;
}

static void cb_enable_us_fec(void *priv)
{
	struct onu_ctl *c = priv;

	c->hw->us_fec(c->hw_priv, true);
}

static const char *ctl_gate(struct onu_ctl *c)
{
	if (c->halted)
		return "halted";
	if (c->o7)
		return "disabled by the OLT (O7)";
	if (!c->armed)
		return "not armed";
	if (!c->synced)
		return "no downstream sync";
	if (!c->uo_valid)
		return "no valid Upstream_Overhead since sync";
	if (!c->identity_loaded)
		return "no identity loaded";
	if (c->p.require_dark_test && !c->dark_tested)
		return "no dark test passed since load";
	if (c->p.tx_max_ms && c->tx_window_valid &&
	    c->now - c->tx_window_start >= c->p.tx_max_ms)
		return "TX watchdog expired: re-arm";
	if (c->pp.state != ONU_O2)
		return "not in O2";
	return NULL;
}

static void ctl_gate_note(struct onu_ctl *c, const char *why)
{
	if (!strncmp(c->gate, why, sizeof(c->gate) - 1))
		return;
	onu_snprintf(c->gate, sizeof(c->gate), "%s", why);
	ctl_eventf(c, false, "Upstream_Overhead: staying in O2 (%s)", why);
}

/*
 * O2 -> O3: the only place the laser is switched on. Returning non-zero
 * keeps the engine in O2, where the MAC does not answer serial number
 * requests.
 */
static int cb_set_overhead(void *priv, const struct onu_burst_overhead *uo)
{
	struct onu_ctl *c = priv;
	const char *why = ctl_gate(c);
	int ret;

	if (!why && c->hw->optics_ready(c->hw_priv))
		why = "optics: no calibrated transmitter setup";
	if (why) {
		ctl_gate_note(c, why);
		return -EAGAIN;
	}
	c->gate[0] = '\0';

	ret = c->hw->set_burst(c->hw_priv, uo);
	if (ret) {
		ctl_halt(c, "burst overhead programming failed");
		return ret;
	}
	if (c->ebl_valid)
		c->hw->set_t3(c->hw_priv, c->ebl[0], c->ebl[1]);

	ret = c->hw->laser(c->hw_priv, true);
	c->laser_on = true;
	c->laser_on_at = c->now;
	c->laser_on_count++;
	c->prev_valid = false;
	if (!c->tx_window_valid) {
		c->tx_window_valid = true;
		c->tx_window_start = c->now;
	}
	if (ret) {
		ctl_halt(c, "laser enable readback failed");
		return -EIO;
	}

	/* MAC still O2 and MPI TX stopped: nothing may be emitted now. */
	c->dark_ret = c->hw->dark_check(c->hw_priv, c->p.dark_live_ms, &c->dark);
	if (c->dark_ret) {
		ctl_halt(c, "dark check failed: light or bursts with no grant (burst enable polarity or stuck laser?)");
		return -EIO;
	}

	c->hw->set_serial(c->hw_priv, c->sn);
	c->hw->mpi_tx(c->hw_priv, true);
	ctl_eventf(c, false, "laser on (dark check passed): O2 -> O3");
	return 0;
}

static void cb_set_t3_preamble(void *priv, u8 o3_t3, u8 o5_t3)
{
	struct onu_ctl *c = priv;

	c->hw->set_t3(c->hw_priv, o3_t3, o5_t3);
}

static void cb_set_key_switch_time(void *priv, u32 superframe)
{
	struct onu_ctl *c = priv;

	c->hw->aes_switch(c->hw_priv, superframe);
}

static int cb_new_key(void *priv, u8 key[ONU_AES_KEY_LEN])
{
	struct onu_ctl *c = priv;

	return c->hw->aes_new_key(c->hw_priv, key);
}

static void cb_set_ber_interval(void *priv, u32 interval_ms)
{
	struct onu_ctl *c = priv;

	c->ber_interval_ms = interval_ms;
	c->ber_next = c->now + interval_ms;
}

static int cb_set_omci_gem(void *priv, u16 port_id, bool valid)
{
	struct onu_ctl *c = priv;
	int ret = c->hw->omci_gem(c->hw_priv, port_id, valid, c->pp.onu_id);

	if (!ret) {
		c->omci_gem = port_id;
		c->omci_gem_valid = valid;
		ctl_eventf(c, false, "OMCI GEM port %u %s", port_id,
			   valid ? "configured" : "removed");
	}
	return ret;
}

static void cb_set_gem_encryption(void *priv, u16 port_id, u8 mode)
{
	struct onu_ctl *c = priv;

	/* G.984.3: encrypt field 0b11 = encrypted, else not */
	c->hw->gem_encrypt(c->hw_priv, port_id, mode == 3);
	ctl_eventf(c, false, "GEM %u AES %s", port_id, mode == 3 ? "on" : "off");
}

static void cb_set_alloc_id(void *priv, u16 alloc_id, bool allocate)
{
	struct onu_ctl *c = priv;

	int slot = c->hw->alloc_id(c->hw_priv, alloc_id, allocate);

	if (allocate && slot > 0)
		c->alloc_ids++;
	else if (!allocate && slot > 0 && c->alloc_ids)
		c->alloc_ids--;
	ctl_eventf(c, slot < 0, "Alloc-ID %u %s (T-CONT slot %d)", alloc_id,
		   allocate ? "assigned" : "removed", slot);
}

static void cb_state_changed(void *priv, enum onu_state old, enum onu_state now)
{
	struct onu_ctl *c = priv;

	/* the MAC is never put in O7: O1 is its known-quiet state */
	c->hw->set_activation(c->hw_priv, now == ONU_O7 ? ONU_O1 : now);
	ctl_eventf(c, false, "state %s -> %s", onu_state_name(old), onu_state_name(now));

	switch (now) {
	case ONU_O1:
	case ONU_O2:
		ctl_laser_off(c, now == ONU_O1 ? "state O1" : "state O2");
		c->hw->mpi_tx(c->hw_priv, false);
		c->hw->set_onu_id(c->hw_priv, ONU_ID_UNASSIGNED);
		c->hw->us_fec(c->hw_priv, false);
		c->onu_id_hw = ONU_ID_UNASSIGNED;
		c->ber_interval_ms = 0;
		c->omci_gem_valid = false;
		c->alloc_ids = 0;
		break;
	case ONU_O3:
		if (!c->laser_on || c->halted) {
			ctl_halt(c, "O3 entered without the laser gate");
			return;
		}
		c->to1_start = c->now;
		break;
	case ONU_O4:
		c->to1_start = c->now;
		break;
	case ONU_O5:
		c->to1_count = 0;
		break;
	case ONU_O6:
		/* LOS is handled before the engine could enter O6 */
		ctl_deactivate(c, "unexpected O6", true);
		break;
	case ONU_O7:
		c->o7 = true;
		ctl_halt(c, "OLT sent Disable_Serial_Number: emergency stop (O7)");
		break;
	}
}

static void cb_deactivate(void *priv)
{
	struct onu_ctl *c = priv;

	c->deactivations++;
	ctl_deactivate(c, "OLT sent Deactivate_ONU-ID", true);
}

static const struct onu_ploam_ops ctl_ploam_ops = {
	.send = cb_send,
	.set_onu_id = cb_set_onu_id,
	.set_eqd_o4 = cb_set_eqd_o4,
	.adjust_eqd_o5 = cb_adjust_eqd_o5,
	.enable_us_fec = cb_enable_us_fec,
	.set_overhead = cb_set_overhead,
	.set_t3_preamble = cb_set_t3_preamble,
	.set_key_switch_time = cb_set_key_switch_time,
	.new_key = cb_new_key,
	.set_ber_interval = cb_set_ber_interval,
	.set_omci_gem = cb_set_omci_gem,
	.set_gem_encryption = cb_set_gem_encryption,
	.set_alloc_id = cb_set_alloc_id,
	.state_changed = cb_state_changed,
	.deactivate = cb_deactivate,
};

/* ------------------------------------------------------------------
 * Public API
 * ---------------------------------------------------------------- */

void onu_ctl_init(struct onu_ctl *c, const struct onu_hw_ops *hw, void *hw_priv,
		  const struct onu_params *p)
{
	memset(c, 0, sizeof(*c));
	c->hw = hw;
	c->hw_priv = hw_priv;
	c->p = *p;
	c->dark_ret = 1;
	c->onu_id_hw = ONU_ID_UNASSIGNED;
	onu_ploam_init(&c->pp, &ctl_ploam_ops, c);
}

int onu_ctl_set_identity(struct onu_ctl *c, const u8 sn[ONU_SN_LEN],
			 const u8 passwd[ONU_PASSWD_LEN],
			 enum onu_identity_source src)
{
	if (c->armed || c->laser_on)
		return -EBUSY;
	memcpy(c->sn, sn, ONU_SN_LEN);
	memcpy(c->passwd, passwd, ONU_PASSWD_LEN);
	onu_ploam_set_identity(&c->pp, sn, passwd);
	c->id_src = src;
	c->identity_loaded = true;
	return 0;
}

int onu_ctl_arm(struct onu_ctl *c, u64 now_ms, const char **why)
{
	c->now = now_ms;
	if (c->halted) {
		*why = "halted: reload the module";
		return -EPERM;
	}
	if (c->o7) {
		*why = "disabled by the OLT (O7)";
		return -EPERM;
	}
	if (!c->identity_loaded) {
		*why = "no identity loaded";
		return -ENOKEY;
	}
	if (!c->synced) {
		*why = "no downstream sync";
		return -ENOLINK;
	}
	if (c->p.require_dark_test && !c->dark_tested) {
		*why = "run the dark test first (fibre unplugged)";
		return -EPERM;
	}
	if (c->hw->optics_ready(c->hw_priv)) {
		*why = "optics do not hold a calibrated transmitter setup";
		return -ENODEV;
	}
	if (c->armed) {
		/* re-arm: a new watchdog window from now */
		c->tx_window_valid = c->laser_on;
		c->tx_window_start = now_ms;
		ctl_eventf(c, false, "re-armed: TX watchdog restarted");
		*why = NULL;
		return 0;
	}
	c->armed = true;
	c->armed_at = now_ms;
	c->tx_window_valid = false;
	c->to1_count = 0;
	c->gate[0] = '\0';
	ctl_eventf(c, false, "armed: the laser may go on at the next Upstream_Overhead");
	*why = NULL;
	return 0;
}

int onu_ctl_dark_test(struct onu_ctl *c, u64 now_ms, const char **why)
{
	int ret;

	c->now = now_ms;
	*why = NULL;
	if (c->halted) {
		*why = "halted: reload the module";
		return -EPERM;
	}
	if (c->armed || c->laser_on) {
		*why = "disarm first";
		return -EBUSY;
	}
	if (c->synced) {
		*why = "downstream is synchronised: unplug the fibre for the dark test";
		return -EBUSY;
	}
	if (c->hw->optics_ready(c->hw_priv)) {
		*why = "optics do not hold a calibrated transmitter setup";
		return -ENODEV;
	}
	c->dark_tests++;
	c->dark_tested = false;
	ret = c->hw->laser(c->hw_priv, true);
	c->laser_on = true;
	c->laser_on_at = c->now;
	c->laser_on_count++;
	c->prev_valid = false;
	c->dark_ret = ret ? ret : c->hw->dark_check(c->hw_priv, c->p.dark_test_ms, &c->dark);
	ctl_laser_off(c, "dark test done");
	if (ret) {
		*why = "laser enable readback failed";
		ctl_halt(c, "dark test: laser enable readback failed");
		return -EIO;
	}
	if (c->dark_ret) {
		*why = "light or bursts with the laser released and no grant";
		ctl_halt(c, "dark test failed: light or bursts with no grant (burst enable polarity or stuck laser?)");
		return -EIO;
	}
	if (c->halted) {
		*why = "laser-off readback failed after the dark test";
		return -EIO;
	}
	c->dark_tested = true;
	ctl_eventf(c, false, "dark test passed: %u samples, TX power max %u uW, bias max %u uA, bursts %u",
		   c->dark.samples, c->dark.tx_power_uw_max, c->dark.bias_ua_max, c->dark.bursts);
	return 0;
}

void onu_ctl_disarm(struct onu_ctl *c, const char *why)
{
	ctl_deactivate(c, why, true);
	c->armed = false;
}

void onu_ctl_rx(struct onu_ctl *c, const u32 w[ONU_PLOAM_WORDS])
{
	u8 content[ONU_PLOAM_CONTENT_LEN];
	struct onu_burst_overhead uo;
	u8 onu_id, type;

	if (c->halted || !c->synced)
		return;
	c->ploam_rx++;
	onu_ploam_unpack(w, &onu_id, &type, content);
	if (onu_id == ONU_ID_BCAST && type == PLOAMD_UPSTREAM_OVERHEAD) {
		const char *bad = NULL;

		onu_ploam_decode_uo(content, &uo);
		c->uo_seen++;
		if (!uo.guard_bits || uo.guard_bits > 64)
			bad = "Upstream_Overhead guard bits out of range";
		else if ((!uo.delimiter[0] && !uo.delimiter[1] && !uo.delimiter[2]) ||
			 (uo.delimiter[0] == 0xff && uo.delimiter[1] == 0xff &&
			  uo.delimiter[2] == 0xff))
			bad = "Upstream_Overhead delimiter invalid";
		else if (uo.t1_bits + uo.t2_bits > 128)
			bad = "Upstream_Overhead preamble too long";
		else if (uo.sn_mask)
			bad = "Upstream_Overhead asks for SN masking (not supported)";
		else if (uo.power_level)
			bad = "Upstream_Overhead asks for power levelling (not supported)";
		if (bad) {
			c->uo_valid = false;
			ctl_gate_note(c, bad);
		} else {
			c->uo = uo;
			c->uo_valid = true;
		}
	} else if (onu_id == ONU_ID_BCAST && type == PLOAMD_EXT_BURST_LENGTH) {
		c->ebl[0] = content[0];
		c->ebl[1] = content[1];
		c->ebl_valid = true;
	}
	onu_memzero(content, sizeof(content));
	onu_ploam_rx(&c->pp, w);
}

static void ctl_check_mac(struct onu_ctl *c, const struct onu_readings *r)
{
	enum onu_state s = c->pp.state;
	u8 expect = s == ONU_O7 ? ONU_O1 : (u8)s;
	u32 d_mac, d_phy, d_frames;

	c->int_seen |= r->int_status;
	if (r->int_status & ONU_INT_SN_ONU_SEND_O3)
		c->sn_responses++;
	if (r->int_status & ONU_INT_SN_ONU_SEND_O4)
		c->ranging_responses++;

	if (r->act != expect) {
		if (r->act > expect) {
			ctl_halt(c, "MAC activation state ahead of the controller");
		} else {
			ctl_deactivate(c, "MAC activation state fell back", true);
		}
		return;
	}

	if (!c->laser_on) {
		/* a burst in flight when the laser went off may still count */
		bool settled = !c->laser_on_count ||
			       c->now - c->laser_off_at >= c->p.settle_ms;

		if (!r->mpi_tx_stopped) {
			ctl_halt(c, "MPI TX running while the laser is off");
			return;
		}
		if (settled && (r->int_status & ONU_INT_UPSTREAM_SENT)) {
			ctl_halt(c, "upstream-sent status while the laser is off");
			return;
		}
		if (!c->off_baseline_valid) {
			if (settled) {
				c->base_mac_bursts = r->mac_tx_bursts;
				c->base_mac_gem = r->mac_tx_gem;
				c->base_phy_bursts = r->phy_tx_bursts;
				c->base_phy_frames = r->phy_tx_frames;
				c->off_baseline_valid = true;
			}
		} else if (r->mac_tx_bursts != c->base_mac_bursts ||
			   r->mac_tx_gem != c->base_mac_gem ||
			   r->phy_tx_bursts != c->base_phy_bursts ||
			   r->phy_tx_frames != c->base_phy_frames) {
			ctl_halt(c, "upstream burst counters moved while the laser is off");
		}
		return;
	}

	/* laser on */
	if (r->int_status & ONU_INT_ROGUE) {
		ctl_halt(c, "MAC reported a late or mismatched upstream burst");
		return;
	}
	if (c->prev_valid) {
		d_mac = r->mac_tx_bursts - c->prev_mac_bursts;
		d_phy = r->phy_tx_bursts - c->prev_phy_bursts;
		d_frames = (u32)(r->ds_frames - c->prev_ds_frames);
		if (d_phy > d_mac + c->p.burst_slack + d_mac / 16) {
			ctl_halt(c, "PHY sent more bursts than the MAC scheduled");
			return;
		}
		if (d_mac > d_frames + c->p.burst_slack ||
		    d_phy > d_frames + c->p.burst_slack) {
			ctl_halt(c, "more upstream bursts than downstream frames");
			return;
		}
	}
	c->prev_mac_bursts = r->mac_tx_bursts;
	c->prev_phy_bursts = r->phy_tx_bursts;
	c->prev_ds_frames = r->ds_frames;
	c->prev_valid = true;
}

static void ctl_check_optics(struct onu_ctl *c, const struct onu_readings *r)
{
	if (r->tx_fault) {
		ctl_halt(c, "optics report TX fault");
		return;
	}
	if (!c->laser_on) {
		if (!r->soft_tx_disable) {
			ctl_halt(c, "optics soft TX disable off while the laser is off");
			return;
		}
		if (r->tx_power_uw > c->p.dark_tx_uw &&
		    (!c->laser_on_count || c->now - c->laser_off_at >= ONU_OPTICS_SETTLE_MS))
			ctl_halt(c, "optical TX power measured while the laser is off");
		return;
	}
	if (r->soft_tx_disable) {
		ctl_halt(c, "optics soft TX disable came back on while the laser is on");
		return;
	}
	if (r->tx_power_uw > c->p.tx_power_max_uw)
		ctl_halt(c, "optical TX power above tx_power_max_uw");
}

void onu_ctl_tick(struct onu_ctl *c, const struct onu_readings *r)
{
	enum onu_state s, s0 = c->pp.state;
	bool laser0 = c->laser_on;

	c->now = r->now_ms;
	if (c->halted) {
		/* keep asserting the laser-off state */
		if (r->gpio_valid && !r->txdis_high)
			c->hw->laser(c->hw_priv, false);
		return;
	}

	/* 1. downstream sync */
	if (!r->synced) {
		if (c->synced) {
			c->synced = false;
			c->uo_valid = false;
			c->ebl_valid = false;
			c->sync_losses++;
			ctl_deactivate(c, "downstream sync lost", true);
			onu_ploam_reset(&c->pp);
		}
	} else if (!c->synced) {
		c->synced = true;
		c->uo_valid = false;
		c->ebl_valid = false;
		c->prev_valid = false;
		ctl_eventf(c, false, "downstream sync acquired");
		onu_ploam_start(&c->pp);
		if (c->halted)
			return;
	}
	/*
	 * The readings were taken before the sync handling above. If it just
	 * changed the state or the laser, they describe the previous state:
	 * check the hardware again at the next poll.
	 */
	if (c->pp.state != s0 || c->laser_on != laser0)
		return;

	/* 2. the hardware must be in the commanded state */
	if (r->gpio_valid) {
		if (!c->laser_on && !r->txdis_high) {
			ctl_halt(c, "TX_DISABLE not driven high while the laser is off");
			return;
		}
		if (c->laser_on && r->txdis_high) {
			ctl_halt(c, "TX_DISABLE high while the laser should be on");
			return;
		}
	}
	if (r->mac_valid) {
		ctl_check_mac(c, r);
		if (c->halted)
			return;
	}
	if (r->optics_valid) {
		ctl_check_optics(c, r);
		if (c->halted)
			return;
	}

	/* 3. timers */
	/* tx_max_ms 0: no laser time limit */
	if (c->p.tx_max_ms && c->laser_on && c->tx_window_valid &&
	    c->now - c->tx_window_start >= c->p.tx_max_ms) {
		c->watchdog_expiries++;
		ctl_deactivate(c, "TX watchdog expired (tx_max_seconds)", true);
		return;
	}
	s = c->pp.state;
	if ((s == ONU_O3 || s == ONU_O4) && c->now - c->to1_start >= c->p.to1_ms) {
		bool disarm = ++c->to1_count >= c->p.max_to1;

		ctl_deactivate(c, disarm ? "TO1 expired too often" : "TO1 expired, back to O2",
			       disarm);
		return;
	}
	if (s == ONU_O5 && c->ber_interval_ms && c->now >= c->ber_next) {
		u32 bip = 0;
		int ret = c->hw->read_bip(c->hw_priv, &bip);

		if (!ret || ret == -EOPNOTSUPP)
			onu_ploam_notify_ber(&c->pp, ret ? 0 : bip);
		c->ber_next = c->now + c->ber_interval_ms;
	}
}

void onu_ctl_shutdown(struct onu_ctl *c)
{
	c->armed = false;
	ctl_laser_off(c, "shutdown");
	c->hw->mpi_tx(c->hw_priv, false);
	c->hw->set_serial(c->hw_priv, NULL);
	c->hw->set_onu_id(c->hw_priv, ONU_ID_UNASSIGNED);
	c->hw->set_activation(c->hw_priv, ONU_O1);
	if (c->pp.state != ONU_O7)
		c->pp.state = ONU_O1;
	onu_memzero(c->sn, sizeof(c->sn));
	onu_memzero(c->passwd, sizeof(c->passwd));
	onu_ploam_clear_identity(&c->pp);
	c->identity_loaded = false;
}
