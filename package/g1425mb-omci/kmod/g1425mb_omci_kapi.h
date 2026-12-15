/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * In-kernel side of /dev/g1425mb-omci (kmod-g1425mb-omci): what a GPON MAC
 * driver (the provider, e.g. the ONU module of packages/g1425mb-gpon-onu)
 * calls to hand OMCI frames and the OMCC state to the OMCI daemon.
 *
 * Transmit: the provider registers omci_xmit with g1425mb_omci_set_xmit().
 * write() on the character device then hands each frame (baseline 48 bytes
 * with its trailer, as omcid builds it) to it; the provider sends it on the
 * OMCC GEM port only while it is in O5 with the OMCC up, and refuses it
 * otherwise. Without a registered hook write() is refused with -EPERM.
 */
#ifndef G1425MB_OMCI_KAPI_H
#define G1425MB_OMCI_KAPI_H

#include <linux/types.h>

/*
 * One OMCI frame received on the OMCC GEM port (GEM header removed,
 * 48 bytes baseline incl. trailer). Safe from any context; the frame is
 * copied. Frames for any other GEM port must not be passed. Returns 0, or
 * -ENOSPC when the daemon is not reading (the frame is dropped and counted).
 */
int g1425mb_omci_rx(u16 gem_port, const void *frame, size_t len);

/*
 * ONU activation state (G.984.3 O1..O7), PLOAM ONU-ID (0xff unassigned)
 * and the OMCC port ID from Configure_Port-ID (valid = false when it is
 * withdrawn). Reported to the daemon through G1425MB_OMCI_IOC_INFO.
 */
void g1425mb_omci_set_link(u8 onu_state, u8 onu_id, u16 omcc_port, bool omcc_valid);

/*
 * Provider transmit hook: send one OMCI frame on the OMCC port. May sleep.
 * Returns 0 or a negative error (the frame is dropped). NULL unregisters;
 * on return no write() is still inside the old hook.
 */
void g1425mb_omci_set_xmit(int (*xmit)(void *arg, u16 omcc_port,
				      const void *frame, size_t len), void *arg);

/*
 * Provider datapath hook: called (process context, may sleep) with the
 * committed datapath each time omcid commits one, and once right away
 * with the current one when the hook is registered. The arrays are only
 * valid during the call. NULL unregisters; on return no call is still
 * inside the old hook. struct g1425mb_omci_gem / _vlan: g1425mb_omci_uapi.h.
 */
struct g1425mb_omci_gem;
struct g1425mb_omci_vlan;
void g1425mb_omci_set_dp(void (*commit)(void *arg,
				       const struct g1425mb_omci_gem *gem, unsigned int ngem,
				       const struct g1425mb_omci_vlan *vl, unsigned int nvl),
			void *arg);

#endif /* G1425MB_OMCI_KAPI_H */
