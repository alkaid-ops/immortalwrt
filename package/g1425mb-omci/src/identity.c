// SPDX-License-Identifier: GPL-2.0-only
/*
 * Per-unit identity, from runtime sources only (nothing is built in):
 *   1. /etc/config/g1425mb-gpon, section identity: serial (vendor ID + 8
 *      hex digits), loid, loid_password, operator_id, typed in by the
 *      owner (operator_id is the printable CTC MIB field, not the RI
 *      4-byte OPID);
 *   2. the unit's own factory record, the read-only "ri" partition
 *      (layout: notes/research/gpon.md 4.1, gpon/tools/ri_parse.py),
 *      read through the kernel's nvmem interface
 *      /sys/bus/nvmem/devices/mtdN/nvmem, O_RDONLY. No MTD device node is
 *      opened. Fields used: MfrID (vendor ID), G984Serial (VSSN),
 *      MACAddress, HardwareVersion, Mnemonic.
 * The values stay in memory. Logs only say where they came from.
 */
#include <ctype.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "omci.h"

#define RI_LEN 0x100

static void ascii_field(const uint8_t *b, unsigned off, unsigned len, char *out, size_t n)
{
	size_t k = 0;

	for (unsigned i = off; i < off + len && k + 1 < n; i++) {
		if (b[i] == 0 || b[i] == 0xff)
			break;
		if (b[i] >= 0x20 && b[i] < 0x7f)
			out[k++] = (char)b[i];
	}
	while (k && out[k - 1] == ' ')
		k--;
	out[k] = 0;
}

static bool blank(const uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (b[i] != 0 && b[i] != 0xff)
			return false;
	return true;
}

/* checksum at 0x7c: -(sum of 0x00..0x7b), 16-bit little endian */
int ri_parse(const uint8_t *b, size_t len, struct identity *id, bool want_serial)
{
	unsigned sum = 0;

	if (len < RI_LEN)
		return -1;
	for (unsigned i = 0; i < 0x7c; i++)
		sum += b[i];
	if (((-sum) & 0xffff) != (unsigned)(b[0x7c] | b[0x7d] << 8))
		return -1;
	if (want_serial && !blank(b + 0x58, 4) && !blank(b + 0x02, 4)) {
		memcpy(id->vendor, b + 0x02, 4);
		id->vendor[4] = 0;
		memcpy(id->vssn, b + 0x58, 4);
		id->have_serial = true;
		snprintf(id->source, sizeof(id->source), "ri");
	}
	if (!blank(b + 0x3e, 6) && !(b[0x3e] & 1)) {
		memcpy(id->mac, b + 0x3e, 6);
		id->have_mac = true;
	}
	ascii_field(b, 0x08, 12, id->hw_version, sizeof(id->hw_version));
	{
		char m1[9], m2[5];

		ascii_field(b, 0x30, 8, m1, sizeof(m1));
		ascii_field(b, 0x4a, 4, m2, sizeof(m2));
		snprintf(id->model, sizeof(id->model), "%s%s", m1, m2);
	}
	return 0;
}

struct gpon_uci {
	struct identity *id;
	char serial[32];
	char hw_version[32];
};

static void gpon_cb(void *arg, const char *stype, const char *sname, const char *opt, const char *v)
{
	struct gpon_uci *g = arg;

	if (!opt || strcmp(stype, "identity") || strcmp(sname, "identity"))
		return;
	if (!strcmp(opt, "serial"))
		snprintf(g->serial, sizeof(g->serial), "%s", v);
	else if (!strcmp(opt, "hw_version"))
		snprintf(g->hw_version, sizeof(g->hw_version), "%s", v);
	else if (!strcmp(opt, "loid"))
		snprintf(g->id->loid, sizeof(g->id->loid), "%s", v);
	else if (!strcmp(opt, "loid_password"))
		snprintf(g->id->loid_pw, sizeof(g->id->loid_pw), "%s", v);
	else if (!strcmp(opt, "operator_id"))
		snprintf(g->id->operator_id, sizeof(g->id->operator_id), "%s", v);
}

/* the ONU-G version attribute: 1..14 characters, letters, digits . _ - */
static bool hw_version_ok(const char *s)
{
	size_t n = strlen(s);

	if (n < 1 || n > 14)
		return false;
	for (size_t i = 0; i < n; i++)
		if (!isalnum((unsigned char)s[i]) && !strchr("._-", s[i]))
			return false;
	return true;
}

static bool parse_serial(const char *s, struct identity *id)
{
	uint8_t v[4];

	if (strlen(s) != 12)
		return false;
	for (int i = 0; i < 4; i++)
		if (!isalnum((unsigned char)s[i]))
			return false;
	if (hex_decode(s + 4, v, 4) != 4)
		return false;
	memcpy(id->vendor, s, 4);
	id->vendor[4] = 0;
	for (int i = 0; i < 4; i++)
		id->vendor[i] = (char)toupper((unsigned char)id->vendor[i]);
	memcpy(id->vssn, v, 4);
	id->have_serial = true;
	return true;
}

static int ri_nvmem_read(const char *root, uint8_t *buf)
{
	char path[300], line[160], dev[16] = "";
	FILE *f;
	int fd, n = 0;

	path_join(path, sizeof(path), root, "/proc/mtd");
	f = fopen(path, "r");
	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f)) {
		char name[32];
		unsigned num;

		if (sscanf(line, "mtd%u: %*x %*x \"%31[^\"]\"", &num, name) == 2 && !strcmp(name, "ri"))
			snprintf(dev, sizeof(dev), "mtd%u", num);
	}
	fclose(f);
	if (!dev[0])
		return -1;
	snprintf(line, sizeof(line), "/sys/bus/nvmem/devices/%s/nvmem", dev);
	path_join(path, sizeof(path), root, line);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	while (n < RI_LEN) {
		ssize_t r = read(fd, buf + n, (size_t)(RI_LEN - n));

		if (r <= 0)
			break;
		n += (int)r;
	}
	close(fd);
	return n == RI_LEN ? 0 : -1;
}

void identity_load(struct omci_ctx *ctx)
{
	struct identity *id = &ctx->id;
	struct gpon_uci g = { .id = id };
	uint8_t ri[RI_LEN];
	char path[300];

	memset(id, 0, sizeof(*id));
	snprintf(id->source, sizeof(id->source), "none");
	path_join(path, sizeof(path), ctx->cfg.root, "/etc/config/g1425mb-gpon");
	uci_lite_read(path, gpon_cb, &g);
	if (g.serial[0]) {
		if (parse_serial(g.serial, id))
			snprintf(id->source, sizeof(id->source), "uci");
		else
			logmsg(4, "identity: g1425mb-gpon serial is not 4 characters + 8 hex digits, ignored");
	}
	memset(g.serial, 0, sizeof(g.serial));
	if (ri_nvmem_read(ctx->cfg.root, ri) == 0) {
		if (ri_parse(ri, sizeof(ri), id, !id->have_serial))
			logmsg(4, "identity: ri record checksum mismatch, not used");
	}
	memset(ri, 0, sizeof(ri));
	/* after the ri, which fills in the unit's own hardware version */
	if (g.hw_version[0]) {
		if (hw_version_ok(g.hw_version))	/* at most 14 + NUL: fits */
			memcpy(id->hw_version, g.hw_version, strlen(g.hw_version) + 1);
		else
			logmsg(4, "identity: g1425mb-gpon hw_version is not 1..14 letters, digits, '.', '_' or '-', ignored");
	}
	logmsg(6, "identity: serial from %s, hardware version from %s, MAC %s, LOID %s", id->source,
	       g.hw_version[0] && hw_version_ok(g.hw_version) ? "uci" : id->hw_version[0] ? "ri" : "nowhere",
	       id->have_mac ? "from ri" : "absent", id->loid[0] ? "set" : "empty");
}
