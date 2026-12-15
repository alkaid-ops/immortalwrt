/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Nokia G-1425-MB GPON ONU (transmit-capable variant): the few kernel helpers
 * the protocol engine (onu-ploam.c), the safety controller (onu-ctl.c) and
 * the identity parsers (onu-identity.c) use, so that the same three files
 * build as kernel code and as a host program for the unit tests in
 * ../test/. Nothing here touches hardware.
 */
#ifndef G1425MB_ONU_COMPAT_H
#define G1425MB_ONU_COMPAT_H

#ifdef __KERNEL__

#include "g1425mb_onu.h"
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/unaligned.h>

#define onu_memzero(p, n)	memzero_explicit((p), (n))
#define onu_snprintf		snprintf

#else /* host build for ../test */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
typedef int64_t s64;

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a)		(sizeof(a) / sizeof((a)[0]))
#endif
#define fallthrough		__attribute__((__fallthrough__))
#define onu_snprintf		snprintf

static inline u16 get_unaligned_be16(const void *p)
{
	const u8 *b = p;

	return (u16)(b[0] << 8 | b[1]);
}

static inline u32 get_unaligned_be32(const void *p)
{
	const u8 *b = p;

	return (u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3];
}

static inline u16 get_unaligned_le16(const void *p)
{
	const u8 *b = p;

	return (u16)(b[1] << 8 | b[0]);
}

static inline void put_unaligned_be32(u32 v, void *p)
{
	u8 *b = p;

	b[0] = v >> 24;
	b[1] = v >> 16;
	b[2] = v >> 8;
	b[3] = v;
}

static inline void onu_memzero(void *p, size_t n)
{
	volatile u8 *q = p;

	while (n--)
		*q++ = 0;
}

#endif /* __KERNEL__ */

#endif /* G1425MB_ONU_COMPAT_H */
