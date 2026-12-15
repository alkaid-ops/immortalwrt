/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Nokia G-1425-MB GPON ONU identity parsers: the owner override from
 * /etc/config/g1425mb-gpon (written by the helper into a root-only sysfs
 * file) and the factory `ri` record. Pure functions, no I/O, no logging:
 * the values never leave the buffers the caller passes in.
 */
#ifndef G1425MB_ONU_IDENTITY_H
#define G1425MB_ONU_IDENTITY_H

#include "onu-compat.h"

#define ONU_RI_RECORD_LEN		0x100	/* first record, as scfg.ko reads it */

struct onu_identity_text {
	bool has_serial;
	bool has_password;
	u8 sn[8];
	u8 passwd[10];
};

/* "ABCD" + 8 hex digits (vendor ID + VSSN) -> 8 octets */
int onu_parse_serial(const char *s, size_t len, u8 sn[8]);
/*
 * G.984 PLOAM password: exactly 20 hex digits (optionally "0x"-prefixed)
 * are 10 octets; otherwise 1..10 printable ASCII characters, padded with
 * 0x00. Longer values (G.987 registration IDs) are refused.
 */
int onu_parse_password(const char *s, size_t len, u8 passwd[10]);
/*
 * "serial=...\npassword=...\n" (either line optional, an empty value
 * means "not overridden"). Returns -EINVAL on anything else.
 */
int onu_parse_identity_text(const char *buf, size_t len,
			    struct onu_identity_text *out);
/*
 * `ri` record (gpon/tools/ri_parse.py): Checksum (0x7c) and Checksum1
 * (0xfc) must verify; MfrID (0x02, 4 ASCII) + G984Serial (0x58, 4 octets)
 * form the serial number, Password (0x4e, 10 octets) the PLOAM password.
 */
int onu_parse_ri(const u8 *rec, size_t len, u8 sn[8], u8 passwd[10]);

#endif /* G1425MB_ONU_IDENTITY_H */
