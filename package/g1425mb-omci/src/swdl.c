// SPDX-License-Identifier: GPL-2.0-only
/*
 * Software download (G.988 A.2.25-A.2.30: Start software download,
 * Download section, End software download, Activate image, Commit image).
 *
 * POLICY: an image the OLT pushes never reaches flash and no program is
 * started for it. Two behaviours (uci g1425mb-omci.main.download):
 *
 *   emulate (default)  answer every step as G.988 describes, check the
 *       image CRC and size, keep only the current window (at most
 *       256 x 31 bytes) and the first 0x118 bytes (image header, for the
 *       version string) in RAM, then drop them. End/Activate/Commit only
 *       change the image state the daemon REPORTS (software image ME,
 *       in RAM): after an emulated activation the OLT sees the version it
 *       pushed as active and stops pushing it. A real reboot of the
 *       router returns to the versions in the config, so the OLT may push
 *       once per router boot; it does not loop or alarm within a boot.
 *   refuse  Start software download is answered "not supported" (2).
 *       Simpler, but an OLT with a planned version keeps retrying.
 *
 * Optional capture (main.capture, default off): the image bytes are also
 * copied to a file in capture_dir, which must be on tmpfs/ramfs; RAM
 * only, size-capped, for looking at what the ISP pushes.
 *
 * Configuration images (main.config_images, default on): an image pushed
 * to instance 2..5 (the ISP's configuration files, e.g. a Nokia OLT's
 * pre-configuration) of at most SWDL_CFG_MAX bytes is kept in RAM and,
 * when its CRC is right, stored as <state_dir>/config-images/image<n>
 * (tmpfs) for the apply script, which hands it to the TR-069 client
 * (g1425mb-cwmp reads the WAN and ACS settings from it). Its version is
 * the name of the tar member the OLT wraps it in. Nothing is run from it.
 *
 * Section size: 31 data bytes in a baseline message. Some OLTs (Nokia)
 * send longer sections with the baseline device id and a 4-byte MIC;
 * the length comes from the frame (swdl_content_len) and no section of
 * a download may be longer than its first.
 *
 * Every file this daemon writes is opened by ram_open_write() below. It
 * refuses /dev, /sys and /proc paths, symlinks, non-regular files and
 * anything whose filesystem is not tmpfs or ramfs, so there is no code
 * path that can open an MTD or UBI device or a file on flash.
 */
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>
#include "omci.h"

#ifndef TMPFS_MAGIC
#define TMPFS_MAGIC	0x01021994
#endif
#ifndef RAMFS_MAGIC
#define RAMFS_MAGIC	0x858458f6
#endif

unsigned ram_write_opens;

static bool ram_fs(long type)
{
	return type == (long)TMPFS_MAGIC || type == (long)RAMFS_MAGIC;
}

int ram_open_write(const char *path)
{
	char dir[256];
	struct statfs sfs;
	struct stat st;
	int fd;

	if (!path || path[0] != '/' || strstr(path, "/..") || strlen(path) >= sizeof(dir) ||
	    !strncmp(path, "/dev/", 5) || !strncmp(path, "/sys/", 5) || !strncmp(path, "/proc/", 6)) {
		errno = EPERM;
		return -1;
	}
	strcpy(dir, path);
	if (statfs(dirname(dir), &sfs) || !ram_fs((long)sfs.f_type)) {
		logmsg(4, "refusing to write outside tmpfs/ramfs");
		errno = EPERM;
		return -1;
	}
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		return -1;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || fstatfs(fd, &sfs) || !ram_fs((long)sfs.f_type)) {
		close(fd);
		errno = EPERM;
		return -1;
	}
	ram_write_opens++;
	return fd;
}

/* ------------------------------------------------------------ state */

void sw_state_init(struct omci_ctx *ctx)
{
	memcpy(ctx->img, ctx->cfg.sw, sizeof(ctx->img));
}

void sw_state_save(struct omci_ctx *ctx)
{
	char path[200];
	FILE *f;
	int fd;

	if (!ctx->cfg.state_dir[0])
		return;
	snprintf(path, sizeof(path), "%s/software.json", ctx->cfg.state_dir);
	fd = ram_open_write(path);
	if (fd < 0 || !(f = fdopen(fd, "w"))) {
		if (fd >= 0)
			close(fd);
		return;
	}
	fprintf(f, "{\"policy\":\"%s\",\"images\":[", ctx->cfg.download_policy ? "emulate" : "refuse");
	for (unsigned i = 0; i < SW_IMAGES; i++) {
		fprintf(f, "%s{\"instance\":%u,\"version\":\"", i ? "," : "", i);
		for (const char *p = ctx->img[i].version; *p; p++)
			if (*p >= 0x20 && *p < 0x7f && *p != '"' && *p != '\\')
				fputc(*p, f);
		fprintf(f, "\",\"committed\":%u,\"active\":%u,\"valid\":%u}", ctx->img[i].committed,
			ctx->img[i].active, ctx->img[i].valid);
	}
	fprintf(f, "],\"download\":{\"active\":%s,\"instance\":%u,\"size\":%u,\"received\":%u,"
		"\"windows_ok\":%u,\"windows_bad\":%u}}\n", ctx->sw.active ? "true" : "false",
		ctx->sw.inst, ctx->sw.size, ctx->sw.received, ctx->sw.windows_ok, ctx->sw.windows_bad);
	fclose(f);
}

/* ---------------------------------------------------------- download */

void swdl_reset(struct omci_ctx *ctx)
{
	struct swdl *s = &ctx->sw;

	if (s->cap_fd >= 0)
		close(s->cap_fd);
	free(s->win);
	free(s->img);
	memset(s, 0, sizeof(*s));
	s->cap_fd = -1;
}

/* the content length (section number + data) of a Download section
 * frame of len bytes: 32 for a baseline-sized frame. A longer one (a
 * Nokia OLT: baseline device id, 256 data bytes) is laid out like an
 * extended message without its length field: the 8-byte header, the
 * content, and a 4-byte MIC instead of the 8-byte baseline trailer.
 * Seen live: 269-byte frames, 8 + 1 + 256 + 4. */
size_t swdl_content_len(const uint8_t *f, size_t len)
{
	if (len <= OMCI_FRAME_LEN)
		return OMCI_CONTENT;
	return len - 8 - 4;
}

/* the name of the tar member an OLT wraps a configuration file in (at
 * most 14 printable characters, "ustar" at 257) */
static bool tar_member_name(const uint8_t *head, size_t len, char out[15])
{
	size_t n = 0;

	out[0] = 0;
	if (len < 262 || memcmp(head + 257, "ustar", 5))
		return false;
	while (n < 14 && head[n] >= 0x21 && head[n] < 0x7f && head[n] != '/') {
		out[n] = (char)head[n];
		n++;
	}
	out[n] = 0;
	return n > 0 && (n == 14 || head[n] == 0);
}

/* <state_dir>/config-images/image<inst>, written as .new then renamed
 * (a reader never sees half a file) */
static bool cfgimg_store(struct omci_ctx *ctx, uint16_t inst, const uint8_t *d, uint32_t n)
{
	char dir[200], tmp[230], path[230];
	ssize_t w = 0;
	int fd;

	if (!ctx->cfg.state_dir[0])
		return false;
	snprintf(dir, sizeof(dir), "%s/" OMCI_CONFIG_IMAGES, ctx->cfg.state_dir);
	mkdir(dir, 0700);
	snprintf(tmp, sizeof(tmp), "%s/image%u.new", dir, inst);
	snprintf(path, sizeof(path), "%s/image%u", dir, inst);
	fd = ram_open_write(tmp);
	if (fd < 0)
		return false;
	for (uint32_t off = 0; off < n; off += (uint32_t)w) {
		w = write(fd, d + off, n - off);
		if (w <= 0)
			break;
	}
	if (close(fd) || w <= 0 || rename(tmp, path)) {
		unlink(tmp);
		return false;
	}
	return true;
}

/* the version string of a Nokia HDR2 image (the format of tools/hdr2.py:
 * magic "HDR2", version at 0x10); false for anything else */
bool swdl_header_version(const uint8_t *head, size_t len, char out[15])
{
	size_t n = 0;

	out[0] = 0;
	if (len < 0x10 + 14 || memcmp(head, "HDR2", 4))
		return false;
	while (n < 14 && head[0x10 + n] >= 0x21 && head[0x10 + n] < 0x7f) {
		out[n] = (char)head[0x10 + n];
		n++;
	}
	out[n] = 0;
	return n > 0;
}

void swdl_start(struct omci_ctx *ctx, uint16_t inst, const uint8_t *c, uint8_t *r)
{
	struct swdl *s = &ctx->sw;
	unsigned window = c[0] + 1u;
	uint32_t size = be32(c + 1);

	r[1] = c[0];
	r[2] = 1;
	put16(r + 3, inst);
	if (!ctx->cfg.download_policy) {
		r[0] = RC_NOT_SUPP;
		r[5] = RC_NOT_SUPP;
		logmsg(5, "software download to image %u refused (policy refuse)", inst);
		return;
	}
	if (inst >= SW_IMAGES || ctx->img[inst].active || size == 0 || size > SWDL_MAX_SIZE ||
	    window > SWDL_WINDOW_MAX) {
		r[0] = RC_PARAM_ERR;
		r[5] = RC_PARAM_ERR;
		return;
	}
	swdl_reset(ctx);
	/* The live default MIB has only images 0/1. A download to a
	 * configuration bank (2..5) creates that Software image ME on
	 * demand, the same way the OLT's first configuration push does. */
	if (!me_find(ctx, 7, inst))
		me_new(ctx, 7, inst);
	if (inst >= 2 && ctx->cfg.config_images && size <= SWDL_CFG_MAX)
		s->img = malloc(size);
	s->active = true;
	s->inst = inst;
	s->size = size;
	s->window = window;
	s->crc_be = 0xffffffffu;
	s->crc_le = 0xffffffffu;
	/* the inactive bank is being "overwritten": invalid until End */
	memset(&ctx->img[inst], 0, sizeof(ctx->img[inst]));
	sw_images_apply(ctx);
	if (ctx->cfg.capture && ctx->cfg.capture_dir[0] && size <= ctx->cfg.capture_max) {
		char path[200];

		snprintf(path, sizeof(path), "%s/omci-image%u.bin", ctx->cfg.capture_dir, inst);
		s->cap_fd = ram_open_write(path);
	}
	logmsg(5, "software download to image %u started: %u bytes, window %u (kept in RAM only)",
	       inst, size, window);
	r[0] = RC_OK;
	r[5] = RC_OK;
	sw_state_save(ctx);
}

int swdl_section(struct omci_ctx *ctx, const uint8_t *c, size_t clen, bool last)
{
	struct swdl *s = &ctx->sw;
	unsigned sec = c[0];
	size_t dl = clen - 1;

	if (!s->active)
		return RC_PARAM_ERR;
	if (clen < 2 || dl > SWDL_SEC_MAX)
		return RC_PARAM_ERR;
	if (!s->sec_len) {
		s->win = calloc(s->window, dl);
		if (!s->win)
			return RC_PROC_ERR;
		s->sec_len = (unsigned)dl;
		if (dl != 31)
			logmsg(5, "software download to image %u: %u data bytes per section (%zu-byte frames)",
			       s->inst, s->sec_len, clen + 12);
	} else if (dl > s->sec_len) {
		return RC_PARAM_ERR;
	}
	if (sec < s->window) {
		memset(s->win + (size_t)sec * s->sec_len, 0, s->sec_len);
		memcpy(s->win + (size_t)sec * s->sec_len, c + 1, dl);
		s->have[sec] = 1;
	}
	if (!last)
		return RC_OK;

	for (unsigned i = 0; i <= sec && i < s->window; i++)
		if (!s->have[i]) {
			memset(s->have, 0, sizeof(s->have));
			s->windows_bad++;
			return RC_PROC_ERR;	/* the OLT sends the window again */
		}
	if (sec >= s->window) {
		memset(s->have, 0, sizeof(s->have));
		s->windows_bad++;
		return RC_PARAM_ERR;
	}
	for (unsigned i = 0; i <= sec; i++) {
		uint32_t left = s->size - s->received;
		unsigned n = left < s->sec_len ? left : s->sec_len;
		const uint8_t *d = s->win + (size_t)i * s->sec_len;

		if (!n)
			break;
		s->crc_be = crc32_be(s->crc_be, d, n);
		s->crc_le = crc32_le(s->crc_le, d, n);
		if (s->received < SWDL_HEAD) {
			unsigned k = SWDL_HEAD - s->received < n ? SWDL_HEAD - s->received : n;

			memcpy(s->head + s->received, d, k);
		}
		if (s->img)
			memcpy(s->img + s->received, d, n);
		if (s->cap_fd >= 0 && write(s->cap_fd, d, n) != (ssize_t)n) {
			close(s->cap_fd);
			s->cap_fd = -1;
		}
		s->received += n;
	}
	memset(s->have, 0, sizeof(s->have));
	s->windows_ok++;
	return RC_OK;
}

void swdl_end(struct omci_ctx *ctx, uint16_t inst, const uint8_t *c, uint8_t *r)
{
	struct swdl *s = &ctx->sw;
	uint32_t crc = be32(c), size = be32(c + 4);
	uint8_t rc = RC_OK;

	r[1] = 1;
	put16(r + 2, inst);
	if (!s->active || inst != s->inst)
		rc = RC_PARAM_ERR;
	else if (size != s->size || s->received != s->size ||
		 (crc != ~s->crc_be && crc != ~s->crc_le))
		rc = RC_PROC_ERR;
	if (rc == RC_OK) {
		struct sw_image *im = &ctx->img[inst];

		bool kept = false;

		if (!swdl_header_version(s->head, s->received, s->version) &&
		    !(inst >= 2 && tar_member_name(s->head, s->received, s->version)))
			logmsg(5, "image %u: no HDR2 header, version unknown", inst);
		memset(im, 0, sizeof(*im));
		memcpy(im->version, s->version, sizeof(im->version));
		im->version[sizeof(im->version) - 1] = 0;
		im->valid = 1;
		sw_images_apply(ctx);
		if (s->img) {
			kept = cfgimg_store(ctx, inst, s->img, s->received);
			if (kept)
				ctx->cfgimg_new = true;
		}
		logmsg(5, "software download to image %u complete (%u bytes, CRC ok, version \"%s\"); %s",
		       inst, s->received, im->version,
		       kept ? "configuration image kept in RAM for the apply script" : "discarded, nothing written");
	} else if (s->active) {
		logmsg(4, "software download to image %u failed the size/CRC check", inst);
	}
	r[0] = rc;
	r[4] = rc;
	if (s->active && inst == s->inst) {
		uint32_t ok = s->windows_ok, bad = s->windows_bad;

		swdl_reset(ctx);
		s->windows_ok = ok;
		s->windows_bad = bad;
	}
	sw_state_save(ctx);
}

int swdl_activate(struct omci_ctx *ctx, uint16_t inst)
{
	if (!ctx->cfg.download_policy)
		return RC_NOT_SUPP;
	if (inst >= SW_IMAGES || !ctx->img[inst].valid)
		return RC_PARAM_ERR;
	/* banks pair up as 0/1, 2/3, 4/5 (stock: one active per pair) */
	ctx->img[inst].active = 1;
	ctx->img[inst ^ 1].active = 0;
	sw_images_apply(ctx);
	logmsg(5, "activate image %u: reported as active, nothing booted or written", inst);
	sw_state_save(ctx);
	return RC_OK;
}

int swdl_commit(struct omci_ctx *ctx, uint16_t inst)
{
	if (!ctx->cfg.download_policy)
		return RC_NOT_SUPP;
	if (inst >= SW_IMAGES || !ctx->img[inst].valid)
		return RC_PARAM_ERR;
	ctx->img[inst].committed = 1;
	ctx->img[inst ^ 1].committed = 0;
	sw_images_apply(ctx);
	logmsg(5, "commit image %u: reported as committed, nothing written", inst);
	sw_state_save(ctx);
	return RC_OK;
}
