/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Nokia G-1425-MB GPON ONU: activation controller and laser safety gates.
 *
 * Sits between the G.984.3 engine (onu-ploam.c) and the hardware
 * (gpon-onu.c, or the fake in ../test). It owns the decision to turn the
 * laser on, and every path that turns it off. Hardware-free, so the host
 * unit tests drive exactly the code that runs in the kernel.
 *
 * Laser on only when ALL hold (checked at the O2 -> O3 transition, the only
 * place it is switched on):
 *   - armed by a person (sysfs "arm" or the "arm" module parameter), and
 *     the arm is not older than tx_max_ms of laser time (watchdog; 0 = no
 *     limit);
 *   - downstream synchronised, and a sane Upstream_Overhead received since
 *     the last sync gain;
 *   - ONU identity loaded;
 *   - the optics report a calibrated transmitter (fresh read-only check);
 *   - not halted (halt is sticky until the module is reloaded) and the OLT
 *     has not disabled this ONU (O7, also sticky);
 *   - with require_dark_test, a dark test passed since load (fibre
 *     unplugged, onu_ctl_dark_test());
 *   - the dark check passes at this O2 -> O3: with the laser released but
 *     no upstream grant possible (MAC still O2, MPI TX stopped), the optics
 *     must see no light and no burst counter may move. This catches an
 *     inverted or stuck burst enable.
 *
 * Laser off at once (and disarm) on: loss of downstream sync, O2/O1 entry,
 * TO1 expiry, Deactivate_ONU-ID, watchdog expiry, disarm, module unload.
 * Laser off and HALT (sticky) on: O7, rogue indications (upstream counters
 * moving or upstream-sent status while the laser is off, more PHY bursts
 * than MAC bursts, more bursts than downstream frames, late-burst status,
 * MAC activation state not the one written), optics TX fault or TX power
 * out of range, TX_DISABLE/optics not in the commanded state, an EqD outside
 * the G.984 range, or any hardware error on a laser path.
 */
#ifndef G1425MB_ONU_CTL_H
#define G1425MB_ONU_CTL_H

#include "onu-ploam.h"

/* GPON MAC G_INT_STATUS bits (airoha_xpon.h names) used by the checks */
#define ONU_INT_PLOAMU_SEND		(1u << 1)
#define ONU_INT_SN_REQ_RECV		(1u << 2)
#define ONU_INT_SN_ONU_SEND_O3		(1u << 3)
#define ONU_INT_RANGING_REQ_RECV	(1u << 4)
#define ONU_INT_SN_ONU_SEND_O4		(1u << 5)
#define ONU_INT_BST_SGL_DIFF		(1u << 18)
#define ONU_INT_TX_LATE_START		(1u << 19)
#define ONU_INT_UPSTREAM_SENT		(ONU_INT_PLOAMU_SEND | ONU_INT_SN_ONU_SEND_O3 | \
					 ONU_INT_SN_ONU_SEND_O4)
#define ONU_INT_ROGUE			(ONU_INT_BST_SGL_DIFF | ONU_INT_TX_LATE_START)

enum onu_identity_source {
	ONU_ID_SRC_NONE = 0,
	ONU_ID_SRC_RI,
	ONU_ID_SRC_UCI,
	ONU_ID_SRC_MIXED,	/* serial from one, password from the other */
};

struct onu_params {
	u32 tx_max_ms;		/* laser-on watchdog per arm, 0: none */
	u32 to1_ms;		/* G.984.3 TO1, O3/O4 timeout (10 s) */
	u32 max_to1;		/* TO1 expiries per arm before disarming */
	u32 settle_ms;		/* after laser off: counters settle, then frozen */
	u32 eqd_max;		/* largest acceptable EqD, bits */
	u32 dark_tx_uw;		/* dark check / laser-off TX power limit */
	u32 tx_power_max_uw;	/* laser-on TX power limit */
	u32 burst_slack;	/* allowed PHY-over-MAC bursts per tick */
	u32 dark_test_ms;	/* dark test (fibre unplugged) duration */
	u32 dark_live_ms;	/* dark check at every O2 -> O3 on the PON */
	bool require_dark_test;	/* arm only after a passed dark test */
};

/* One poll's worth of hardware state, filled by the glue. */
struct onu_readings {
	u64 now_ms;
	bool synced;		/* PHY ready and no LOS */

	bool mac_valid;		/* the fields below were read this tick */
	u8 act;			/* MAC activation register, 1..7 */
	u32 int_status;		/* G_INT_STATUS snapshot (W1C, cleared after) */
	bool mpi_tx_stopped;
	u32 mac_tx_bursts, mac_tx_gem, phy_tx_bursts, phy_tx_frames;
	u64 ds_frames;		/* PHY downstream frame counter */

	bool gpio_valid;
	bool txdis_high;	/* TX_DISABLE output, driven high (laser off) */

	bool optics_valid;	/* slow: once a second */
	bool soft_tx_disable;
	bool tx_fault;
	u32 tx_power_uw;
	u32 bias_ua;
};

struct onu_dark_result {
	u32 tx_power_uw_max;
	u32 bias_ua_max;
	u32 bursts;		/* PHY + MAC burst counter movement */
	u32 samples;
};

/* Hardware, implemented by gpon-onu.c (and by the fake in ../test). */
struct onu_hw_ops {
	/*
	 * on:  optics soft TX disable off, then TX_DISABLE low (laser released);
	 * off: TX_DISABLE high, then optics soft TX disable on, MPI TX stopped,
	 *      PHY burst formatter disabled. Must verify what it set and
	 *      return an error if the readback disagrees. "off" is always
	 *      attempted in full even after an error.
	 */
	int (*laser)(void *hw, bool on);
	/*
	 * laser released, MAC O1/O2, MPI TX stopped, PHY formatter disabled:
	 * sample for up to @ms (stop at the first bad sample); 0 if dark
	 */
	int (*dark_check)(void *hw, u32 ms, struct onu_dark_result *res);
	/* read-only: 0 if the optics hold a calibrated TX setup */
	int (*optics_ready)(void *hw);
	void (*mpi_tx)(void *hw, bool run);
	/* MAC activation register (and PHY burst formatter state) */
	void (*set_activation)(void *hw, enum onu_state state);
	/* NULL clears the Serial_Number_ONU registers */
	void (*set_serial)(void *hw, const u8 *sn);
	int (*set_burst)(void *hw, const struct onu_burst_overhead *uo);
	void (*set_t3)(void *hw, u8 o3_t3, u8 o5_t3);
	void (*set_onu_id)(void *hw, u8 onu_id);
	void (*set_eqd)(void *hw, u32 eqd);
	void (*adjust_eqd)(void *hw, u32 cur_eqd, u32 new_eqd);
	void (*us_fec)(void *hw, bool on);
	int (*ploam_tx)(void *hw, const u32 w[ONU_PLOAM_WORDS], int times);
	int (*omci_gem)(void *hw, u16 port_id, bool valid, u8 onu_id);
	int (*aes_new_key)(void *hw, u8 key[ONU_AES_KEY_LEN]);
	void (*aes_switch)(void *hw, u32 superframe);
	/* per-GEM AES flag (Encrypted_Port-ID) */
	void (*gem_encrypt)(void *hw, u16 port_id, bool on);
	/* data T-CONT: >= 0 slot (upstream channel) or negative error */
	int (*alloc_id)(void *hw, u16 alloc_id, bool allocate);
	int (*read_bip)(void *hw, u32 *count);
	/* human-readable event for the log; never carries identity */
	void (*event)(void *hw, bool crit, const char *msg);
};

#define ONU_REASON_LEN			96

struct onu_ctl {
	struct onu_ploam pp;
	const struct onu_hw_ops *hw;
	void *hw_priv;
	struct onu_params p;
	u64 now;

	/* identity (never exposed) */
	u8 sn[ONU_SN_LEN];
	u8 passwd[ONU_PASSWD_LEN];
	enum onu_identity_source id_src;
	bool identity_loaded;

	/* gate inputs */
	bool armed;
	u64 armed_at;
	bool synced;
	bool uo_valid, ebl_valid;
	struct onu_burst_overhead uo;
	u8 ebl[2];
	u32 uo_seen;		/* Upstream_Overhead messages since load */

	/* laser */
	bool laser_on;
	bool tx_window_valid;
	u64 tx_window_start;	/* first laser-on of this arm */
	u64 laser_on_at, laser_off_at;
	u64 laser_on_total_ms;
	u32 laser_on_count;
	bool off_baseline_valid;
	u32 base_mac_bursts, base_mac_gem, base_phy_bursts, base_phy_frames;
	struct onu_dark_result dark;
	int dark_ret;		/* last dark check: 0, -EIO, or 1 = not run */
	bool dark_tested;	/* a dark test passed since load */
	u32 dark_tests;

	/* previous tick, for deltas while the laser is on */
	bool prev_valid;
	u32 prev_mac_bursts, prev_phy_bursts;
	u64 prev_ds_frames;

	/* sticky stop */
	bool halted;
	bool o7;
	char halt_reason[ONU_REASON_LEN];
	char gate[ONU_REASON_LEN];	/* why the last O3 attempt was held */
	char last_event[ONU_REASON_LEN];

	/* activation bookkeeping */
	u64 to1_start;
	u32 to1_count;
	u32 ber_interval_ms;
	u64 ber_next;
	u16 omci_gem;
	bool omci_gem_valid;
	u32 alloc_ids;
	u8 onu_id_hw;
	u32 eqd_hw;
	bool in_set_overhead;

	/* counters (no payloads) */
	u32 ploam_tx, ploam_tx_dropped, ploam_rx;
	u32 sn_responses, ranging_responses;
	u32 int_seen;
	u32 deactivations, sync_losses, watchdog_expiries;
};

void onu_ctl_init(struct onu_ctl *c, const struct onu_hw_ops *hw, void *hw_priv,
		  const struct onu_params *p);
/* Identity: refused (-EBUSY) while armed. Copies; caller wipes its buffer. */
int onu_ctl_set_identity(struct onu_ctl *c, const u8 sn[ONU_SN_LEN],
			 const u8 passwd[ONU_PASSWD_LEN],
			 enum onu_identity_source src);
/*
 * Arm (a person asked for it). Returns 0, or an error with *why set. While
 * armed, a second call restarts the watchdog window.
 */
int onu_ctl_arm(struct onu_ctl *c, u64 now_ms, const char **why);
/*
 * Dark test, with the fibre unplugged (refused while the downstream is
 * synchronised): release the laser with no grant possible and check that
 * the optics stay dark. Proves the burst-enable polarity before the laser
 * is ever released on the PON. Halts on failure.
 */
int onu_ctl_dark_test(struct onu_ctl *c, u64 now_ms, const char **why);
/* Disarm: laser off, back to O2 (receive only). */
void onu_ctl_disarm(struct onu_ctl *c, const char *why);
/* Sticky stop: laser off, MAC O1, no restart until reload. */
void onu_ctl_halt(struct onu_ctl *c, const char *why);
/* Once per poll, before the downstream PLOAM FIFO is drained. */
void onu_ctl_tick(struct onu_ctl *c, const struct onu_readings *r);
/* One downstream PLOAM message (only acted on while synced and running). */
void onu_ctl_rx(struct onu_ctl *c, const u32 w[ONU_PLOAM_WORDS]);
/* Unload: laser off, MAC O1, identity wiped. */
void onu_ctl_shutdown(struct onu_ctl *c);

static inline enum onu_state onu_ctl_state(const struct onu_ctl *c)
{
	return c->pp.state;
}

const char *onu_identity_source_name(enum onu_identity_source s);

#endif /* G1425MB_ONU_CTL_H */
