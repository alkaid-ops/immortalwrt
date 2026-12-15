// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nokia G-1425-MB GPON ONU identity parsers. The `ri` layout and checksums
 * are those of gpon/tools/ri_parse.py (field table and scfg_drv_checksum()
 * of the stock scfg.ko); the override format is that of
 * /etc/config/g1425mb-gpon (package g1425mb-gpon). Nothing here logs or
 * stores a value.
 */
#include "onu-identity.h"

#define RI_MFRID		0x02
#define RI_PASSWORD		0x4e
#define RI_G984SERIAL		0x58
#define RI_CHECKSUM		0x7c
#define RI_CHECKSUM1		0xfc

static int hexval(char ch)
{
	if (ch >= '0' && ch <= '9')
		return ch - '0';
	if (ch >= 'a' && ch <= 'f')
		return ch - 'a' + 10;
	if (ch >= 'A' && ch <= 'F')
		return ch - 'A' + 10;
	return -1;
}

static bool is_alnum(char ch)
{
	return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') ||
	       (ch >= 'A' && ch <= 'Z');
}

static int parse_hex(const char *s, size_t nchars, u8 *out)
{
	size_t i;

	for (i = 0; i < nchars; i += 2) {
		int hi = hexval(s[i]), lo = hexval(s[i + 1]);

		if (hi < 0 || lo < 0)
			return -EINVAL;
		out[i / 2] = (u8)(hi << 4 | lo);
	}
	return 0;
}

int onu_parse_serial(const char *s, size_t len, u8 sn[8])
{
	int i;

	if (len != 12)
		return -EINVAL;
	for (i = 0; i < 4; i++)
		if (!is_alnum(s[i]))
			return -EINVAL;
	if (parse_hex(s + 4, 8, sn + 4))
		return -EINVAL;
	memcpy(sn, s, 4);
	return 0;
}

int onu_parse_password(const char *s, size_t len, u8 passwd[10])
{
	size_t i;

	if (len == 22 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		s += 2;
		len -= 2;
	}
	if (len == 20) {
		u8 tmp[10];

		if (!parse_hex(s, 20, tmp)) {
			memcpy(passwd, tmp, 10);
			onu_memzero(tmp, sizeof(tmp));
			return 0;
		}
		onu_memzero(tmp, sizeof(tmp));
	}
	if (!len || len > 10)
		return -EINVAL;
	for (i = 0; i < len; i++)
		if (s[i] < 0x20 || s[i] > 0x7e)
			return -EINVAL;
	memset(passwd, 0, 10);
	memcpy(passwd, s, len);
	return 0;
}

int onu_parse_identity_text(const char *buf, size_t len,
			    struct onu_identity_text *out)
{
	size_t pos = 0;
	bool keys = false;

	memset(out, 0, sizeof(*out));
	while (pos < len) {
		const char *line = buf + pos, *val;
		size_t n = 0, klen, vlen;

		while (pos + n < len && buf[pos + n] != '\n')
			n++;
		pos += n + 1;
		if (n && line[n - 1] == '\r')
			n--;
		if (!n)
			continue;
		val = memchr(line, '=', n);
		if (!val)
			goto bad;
		klen = (size_t)(val - line);
		val++;
		vlen = n - klen - 1;
		keys = true;
		if (klen == 6 && !memcmp(line, "serial", 6)) {
			if (vlen) {
				if (onu_parse_serial(val, vlen, out->sn))
					goto bad;
				out->has_serial = true;
			}
		} else if (klen == 8 && !memcmp(line, "password", 8)) {
			if (vlen) {
				if (onu_parse_password(val, vlen, out->passwd))
					goto bad;
				out->has_password = true;
			}
		} else {
			goto bad;
		}
	}
	/* each write loads an identity: a stray fragment with no key (the
	 * tail of a split write) must not reset it to `ri` */
	if (!keys)
		goto bad;
	return 0;
bad:
	onu_memzero(out, sizeof(*out));
	return -EINVAL;
}

static u16 ri_checksum(const u8 *p, size_t n)
{
	u32 sum = 0;
	size_t i;

	for (i = 0; i < n; i++)
		sum += p[i];
	return (u16)(0x10000 - (sum & 0xffff));
}

int onu_parse_ri(const u8 *rec, size_t len, u8 sn[8], u8 passwd[10])
{
	bool blank = true;
	int i;

	if (len < ONU_RI_RECORD_LEN)
		return -EINVAL;
	if (get_unaligned_le16(rec + RI_CHECKSUM) != ri_checksum(rec, RI_CHECKSUM) ||
	    get_unaligned_le16(rec + RI_CHECKSUM1) !=
	    ri_checksum(rec + 0x80, RI_CHECKSUM1 - 0x80))
		return -EBADMSG;
	for (i = 0; i < 4; i++)
		if (!is_alnum((char)rec[RI_MFRID + i]))
			return -ENODATA;
	for (i = 0; i < 4; i++)
		if (rec[RI_G984SERIAL + i] != 0x00 && rec[RI_G984SERIAL + i] != 0xff)
			blank = false;
	if (blank)
		return -ENODATA;
	memcpy(sn, rec + RI_MFRID, 4);
	memcpy(sn + 4, rec + RI_G984SERIAL, 4);
	memcpy(passwd, rec + RI_PASSWORD, 10);
	return 0;
}
