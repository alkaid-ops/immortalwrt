/* SPDX-License-Identifier: GPL-2.0-only WITH Linux-syscall-note */
/*
 * Nokia G-1425-MB OpenWrt port: interface between the OMCI daemon (omcid)
 * and the GPON MAC driver.
 *
 * One misc character device, /dev/g1425mb-omci:
 *
 *   read()   returns exactly one OMCI frame received on the OMCC GEM port
 *            (48 bytes baseline incl. the 8-byte trailer; up to
 *            G1425MB_OMCI_MAX_FRAME for extended frames). O_NONBLOCK and
 *            poll() are supported. The driver strips the GEM header; the
 *            OMCC port ID is the one the OLT assigned with the PLOAM
 *            Configure_Port_ID message (the daemon never chooses it).
 *   write()  queues exactly one OMCI frame for the OMCC GEM port. The
 *            daemon computes the trailer (CPCS-UU 0, CPI 0, length 0x28,
 *            CRC-32). While the MAC is receive-only this returns -EPERM
 *            and the frame is dropped and counted; nothing is sent.
 *   ioctl()  datapath programming below. All of it only describes the
 *            datapath; none of it can enable the laser or move the ONU
 *            out of the state the PLOAM side put it in.
 *
 * Datapath model (what the daemon derives from the OMCI MIB):
 *   T-CONT   alloc-ID -> upstream scheduler (QDMA channel on the EN7528)
 *   GEM port port-ID, direction, T-CONT, role (unicast/broadcast/mcast)
 *   VLAN     translation between the router side of pon0 ("UNI side",
 *            what OpenWrt sees: pon0 untagged, pon0.4051, ...) and the
 *            network side carried in GEM frames, plus the GEM port
 *            chosen per 802.1p priority bit (802.1p mapper)
 *   MCAST    IPv4 destination ranges accepted on a multicast GEM port
 *
 * A programming session is FLUSH, then any number of TCONT/GEM/VLAN/
 * MCAST calls, then COMMIT. The driver applies nothing until COMMIT and
 * keeps the previous committed set until then.
 */
#ifndef G1425MB_OMCI_UAPI_H
#define G1425MB_OMCI_UAPI_H

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/ioctl.h>
#else
#include <stdint.h>
#include <sys/ioctl.h>
typedef uint8_t __u8;
typedef uint16_t __u16;
typedef uint32_t __u32;
#endif

#define G1425MB_OMCI_DEV			"/dev/g1425mb-omci"
/* the router side of the GEM ports: the netdev gpon-onu creates and the
 * device omcid's datapath.json names (shell and ucode: g1425mb-gpon's
 * gpon.sh GPON_NETDEV, g1425mb.cwmp PON; ci/ssot.d/hw-fibre.sh) */
#define G1425MB_PON_NETDEV		"pon0"
#define G1425MB_OMCI_API_VERSION		1
#define G1425MB_OMCI_BASELINE_LEN	48
#define G1425MB_OMCI_MAX_FRAME		1980

/* g1425mb_omci_info.flags */
#define G1425MB_OMCI_F_RX_ONLY		0x0001	/* write() always -EPERM */
#define G1425MB_OMCI_F_OMCC_UP		0x0002	/* OMCC port ID assigned */
#define G1425MB_OMCI_F_STUB		0x0004	/* no hardware behind it */

/* ONU activation states, G.984.3 */
enum g1425mb_onu_state {
	G1425MB_ONU_O1 = 1, G1425MB_ONU_O2, G1425MB_ONU_O3, G1425MB_ONU_O4,
	G1425MB_ONU_O5, G1425MB_ONU_O6, G1425MB_ONU_O7,
};

struct g1425mb_omci_info {
	__u32 api_version;		/* G1425MB_OMCI_API_VERSION */
	__u32 flags;			/* G1425MB_OMCI_F_* */
	__u8  onu_state;		/* enum g1425mb_onu_state, 0 unknown */
	__u8  onu_id;			/* PLOAM ONU-ID, 0xff unassigned */
	__u16 omcc_port;		/* OMCC GEM port ID, 0xffff unassigned */
	__u32 rx_frames;
	__u32 tx_frames;
	__u32 tx_refused;		/* write() refused (RX-only) */
	__u32 rx_dropped;		/* receive queue overflow */
};

struct g1425mb_omci_tcont {
	__u16 me_id;			/* T-CONT ME instance (0x8001..) */
	__u16 alloc_id;			/* 0x00ff / 0xffff = unassigned */
};

/* g1425mb_omci_gem.direction */
#define G1425MB_GEM_US			0x01
#define G1425MB_GEM_DS			0x02
#define G1425MB_GEM_BIDIR		0x03
/* g1425mb_omci_gem.role */
#define G1425MB_GEM_UNICAST		0
#define G1425MB_GEM_BROADCAST		1	/* downstream broadcast */
#define G1425MB_GEM_MULTICAST		2

struct g1425mb_omci_gem {
	__u16 port_id;
	__u16 alloc_id;			/* upstream T-CONT, 0xffff none */
	__u8  direction;
	__u8  role;
	__u8  us_priority_queue;	/* 0..7 inside the T-CONT, 0xff none */
	__u8  encrypted;		/* downstream AES (key from PLOAM) */
};

/* VLAN match on the router (UNI) side of pon0 */
#define G1425MB_VID_UNTAGGED		0xffff
#define G1425MB_VID_PRIO_TAGGED		0x0000	/* VID 0, any PCP */
#define G1425MB_VID_ANY			0x1000
/* g1425mb_omci_vlan.action */
#define G1425MB_VLAN_TRANSLATE		1	/* replace the outer VID */
#define G1425MB_VLAN_PUSH		2	/* untagged -> add a tag */
#define G1425MB_VLAN_TRANSPARENT		3	/* pass the tag unchanged */
#define G1425MB_VLAN_DROP		4
/* g1425mb_omci_vlan.pcp_mode */
#define G1425MB_PCP_COPY			0	/* keep the received PCP */
#define G1425MB_PCP_FIXED		1	/* use .pcp */

struct g1425mb_omci_vlan {
	__u16 uni_vid;			/* G1425MB_VID_* or 1..4094 */
	__u16 net_vid;			/* VID in the GEM frame, 0xffff none */
	__u8  action;
	__u8  pcp_mode;
	__u8  pcp;
	__u8  double_tagged;		/* rule matches the outer of two tags */
	__u16 gem_by_pcp[8];		/* upstream GEM port per PCP, 0 none */
};

struct g1425mb_omci_mcast {
	__u16 gem_port;
	__u16 reserved;
	__u32 ip_start;			/* host byte order */
	__u32 ip_end;
};

/* g1425mb_omci_reset.what */
#define G1425MB_RESET_PON		1	/* restart activation (O1) */

struct g1425mb_omci_reset {
	__u32 what;
};

#define G1425MB_OMCI_MAGIC		0xD7
#define G1425MB_OMCI_IOC_INFO		_IOR(G1425MB_OMCI_MAGIC, 0, struct g1425mb_omci_info)
#define G1425MB_OMCI_IOC_FLUSH		_IO(G1425MB_OMCI_MAGIC, 1)
#define G1425MB_OMCI_IOC_TCONT		_IOW(G1425MB_OMCI_MAGIC, 2, struct g1425mb_omci_tcont)
#define G1425MB_OMCI_IOC_GEM		_IOW(G1425MB_OMCI_MAGIC, 3, struct g1425mb_omci_gem)
#define G1425MB_OMCI_IOC_VLAN		_IOW(G1425MB_OMCI_MAGIC, 4, struct g1425mb_omci_vlan)
#define G1425MB_OMCI_IOC_MCAST		_IOW(G1425MB_OMCI_MAGIC, 5, struct g1425mb_omci_mcast)
#define G1425MB_OMCI_IOC_COMMIT		_IO(G1425MB_OMCI_MAGIC, 6)
#define G1425MB_OMCI_IOC_RESET		_IOW(G1425MB_OMCI_MAGIC, 7, struct g1425mb_omci_reset)

#endif /* G1425MB_OMCI_UAPI_H */
