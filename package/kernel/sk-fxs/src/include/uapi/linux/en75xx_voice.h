/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
#ifndef _UAPI_LINUX_EN75XX_VOICE_H
#define _UAPI_LINUX_EN75XX_VOICE_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define EN75XX_VOICE_IOC_MAGIC 'V'
#define EN75XX_VOICE_ABI_VERSION 1

#define EN75XX_VOICE_RATE 8000
#define EN75XX_VOICE_SAMPLE_BITS 16
#define EN75XX_VOICE_FRAME_SAMPLES 80
#define EN75XX_VOICE_FRAME_BYTES (EN75XX_VOICE_FRAME_SAMPLES * 2)

enum en75xx_voice_hook_state {
	EN75XX_VOICE_ONHOOK = 0,
	EN75XX_VOICE_OFFHOOK = 1,
};

enum en75xx_voice_linefeed {
	EN75XX_VOICE_LINEFEED_OPEN = 0,
	EN75XX_VOICE_LINEFEED_STANDBY = 1,	/* forward, on-hook transmission */
	EN75XX_VOICE_LINEFEED_ACTIVE = 2,
	EN75XX_VOICE_LINEFEED_REVERSE = 3,	/* reverse active */
	EN75XX_VOICE_LINEFEED_REVERSE_STANDBY = 4, /* reverse, on-hook tx */
};

struct en75xx_voice_info {
	__u32 abi_version;
	__u32 line;
	__u32 pcm_channel;
	__u32 sample_rate;
	__u32 sample_bits;
	__u32 frame_samples;
	__u32 capabilities;
	__u32 reserved;
	char slic[32];
};

#define EN75XX_VOICE_CAP_RING (1U << 0)
#define EN75XX_VOICE_CAP_HOOK (1U << 1)
#define EN75XX_VOICE_CAP_LINEFEED (1U << 2)
#define EN75XX_VOICE_CAP_PCM (1U << 3)
#define EN75XX_VOICE_CAP_TONE (1U << 4)
#define EN75XX_VOICE_CAP_CID (1U << 5)

struct en75xx_voice_line_state {
	__u32 hook;
	__u32 linefeed;
	__u32 ringing;
	__u32 faults;
};

struct en75xx_voice_ring {
	__u32 enable;
	__u32 cadence_on_ms;
	__u32 cadence_off_ms;
	__u32 reserved;
};

/*
 * A tone played by the SLIC itself: one or two sine waves summed onto
 * the line, with an optional on/off cadence, and no host involvement
 * once it is running. Both frequencies zero stops whatever is playing.
 *
 * Only advertised when EN75XX_VOICE_CAP_TONE is set; SLICs without
 * oscillators fail EN75XX_VOICE_SET_TONE with EOPNOTSUPP and the caller
 * is expected to fall back to synthesising the tone in software.
 */
struct en75xx_voice_tone {
	__u32 freq1_hz;
	__u32 freq2_hz;
	__s32 level_dbm;	/* per oscillator, dBm into 600 ohm, <= 0 */
	__u32 on_ms;		/* 0 for a continuous tone */
	__u32 off_ms;
	__u32 reserved;
};

struct en75xx_voice_stats {
	__u64 rx_bytes;
	__u64 tx_bytes;
	__u64 rx_overruns;
	__u64 tx_underruns;
	__u64 hook_changes;
	__u64 dma_errors;
};

enum en75xx_voice_cid_modulation {
	EN75XX_VOICE_CID_MOD_BELL202 = 0,	/* 1200/2200 Hz, 1200 baud */
	EN75XX_VOICE_CID_MOD_V23 = 1,		/* 1300/2100 Hz, 1200 baud */
};

enum en75xx_voice_cid_format {
	EN75XX_VOICE_CID_FMT_MDMF = 0,		/* multiple data message format */
	EN75XX_VOICE_CID_FMT_SDMF = 1,		/* single data message format */
};

/* Do not abort the transfer if the loop looks off-hook. Used for
 * pre-ring alerting schemes where the TE may apply a DC load during
 * the alert/V.23 phase (e.g. BT SIN 227 wetting pulse). */
#define EN75XX_VOICE_CID_F_IGNORE_HOOK (1U << 0)

/*
 * A Type-1 (on-hook) FSK Caller ID message. The line must be on-hook:
 * either idle, before the first ring (after any alerting signal), or in
 * a ring cadence's silent interval. date/time is sent as MMDDHHMM; an
 * empty number or name is sent as the corresponding "absent" parameter.
 *
 * modulation selects Bell 202 (Telcordia/Bellcore) or V.23 (ETSI/BT).
 * seizure_bits is the number of alternating 0/1 channel-seizure bits
 * (even, starts with 0), mark_bits the mark signal before the message
 * and tail_mark_bits the mark after the checksum. linefeed is either
 * STANDBY (forward OHT) or REVERSE_STANDBY (reverse OHT, used with the
 * ETSI/BT line-reversal alerting schemes).
 */
struct en75xx_voice_cid {
	__u32 month;		/* 1..12 */
	__u32 day;		/* 1..31 */
	__u32 hour;		/* 0..23 */
	__u32 minute;		/* 0..59 */
	__u32 reserved;		/* must be zero */
	char number[32];	/* NUL-terminated, digits and +*# */
	char name[32];		/* NUL-terminated printable ASCII */
	__u32 modulation;	/* enum en75xx_voice_cid_modulation */
	__u32 format;		/* enum en75xx_voice_cid_format */
	__u32 seizure_bits;	/* 0..512, even */
	__u32 mark_bits;	/* 0..512 */
	__u32 tail_mark_bits;	/* 0..256 */
	__u32 linefeed;		/* STANDBY or REVERSE_STANDBY */
	__u32 flags;		/* reserved, must be zero */
};

#define EN75XX_VOICE_GET_INFO       _IOR(EN75XX_VOICE_IOC_MAGIC, 0x00, struct en75xx_voice_info)
#define EN75XX_VOICE_GET_STATE      _IOR(EN75XX_VOICE_IOC_MAGIC, 0x01, struct en75xx_voice_line_state)
#define EN75XX_VOICE_SET_RING       _IOW(EN75XX_VOICE_IOC_MAGIC, 0x02, struct en75xx_voice_ring)
#define EN75XX_VOICE_SET_LINEFEED   _IOW(EN75XX_VOICE_IOC_MAGIC, 0x03, __u32)
#define EN75XX_VOICE_FLUSH          _IO(EN75XX_VOICE_IOC_MAGIC, 0x04)
#define EN75XX_VOICE_GET_STATS      _IOR(EN75XX_VOICE_IOC_MAGIC, 0x05, struct en75xx_voice_stats)
#define EN75XX_VOICE_SET_TONE       _IOW(EN75XX_VOICE_IOC_MAGIC, 0x06, struct en75xx_voice_tone)
/* 0 suspends automatic level control on this line, 1 resumes it. */
#define EN75XX_VOICE_SET_ALC        _IOW(EN75XX_VOICE_IOC_MAGIC, 0x07, __u32)
#define EN75XX_VOICE_SEND_CID       _IOW(EN75XX_VOICE_IOC_MAGIC, 0x08, struct en75xx_voice_cid)

#endif /* _UAPI_LINUX_EN75XX_VOICE_H */
