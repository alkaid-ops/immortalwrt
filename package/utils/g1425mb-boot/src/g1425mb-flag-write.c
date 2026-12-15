// SPDX-License-Identifier: MIT
/*
 * g1425mb-flag-write -- Nokia G-1425-MB EcoNet boot flag helper.
 *
 * The persistent DTS makes flag/flagback mtd10/mtd11 (not mtd8/mtd9), so
 * this helper resolves the MTD index by the exact partition label from
 * /proc/mtd.  It never uses stat, od, or a hardcoded MTD number.
 *
 * Usage:
 *   g1425mb-flag-write b        active=1 curimg=1 startok=0 count=1
 *   g1425mb-flag-write a        active=0 curimg=0 startok=0 count=14
 *   g1425mb-flag-write startok  preserve active/curimg/count, set startok=1
 *
 * Both partitions are written as the first 128 KiB erase block with the
 * first 20 bytes set and the rest 0xff. flagback is written first.
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <mtd/mtd-user.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define BLOCK_SIZE_DEFAULT 0x20000U
#define FLAG_BYTES 20

static const char *proc_mtd;
static const char *dev_dir;
static const char *test_log;
static int test_no_ioctl;

static void logmsg(const char *fmt, ...)
{
	va_list ap;
	char buf[512];
	int n, fd;

	va_start(ap, fmt);
	n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if (n >= (int)sizeof(buf))
		n = sizeof(buf) - 1;

	fprintf(stderr, "g1425mb-flag-write: %s\n", buf);

	if (test_log && test_log[0]) {
		fd = open(test_log, O_WRONLY | O_APPEND | O_CREAT, 0600);
		if (fd >= 0) {
			write(fd, buf, n);
			write(fd, "\n", 1);
			close(fd);
		}
		return;
	}

	fd = open("/dev/kmsg", O_WRONLY | O_APPEND);
	if (fd < 0)
		fd = open("/tmp/g1425mb-boot-ok.log",
			  O_WRONLY | O_APPEND | O_CREAT, 0600);
	if (fd >= 0) {
		static const char prefix[] = "g1425mb-flag-write: ";

		write(fd, prefix, sizeof(prefix) - 1);
		write(fd, buf, n);
		write(fd, "\n", 1);
		close(fd);
	}
}

static int find_mtd(const char *label)
{
	FILE *f;
	char line[256];
	char quoted[96];
	int idx;

	snprintf(quoted, sizeof(quoted), "\"%s\"", label);
	f = fopen(proc_mtd, "r");
	if (!f) {
		logmsg("cannot open %s: %s", proc_mtd, strerror(errno));
		return -1;
	}
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "mtd%d:", &idx) == 1 &&
		    strstr(line, quoted)) {
			fclose(f);
			return idx;
		}
	}
	fclose(f);
	logmsg("MTD label \"%s\" not found in %s", label, proc_mtd);
	return -1;
}

static int open_label(const char *label, unsigned int *block_size)
{
	char path[128];
	int idx, fd;

	idx = find_mtd(label);
	if (idx < 0)
		return -1;
	snprintf(path, sizeof(path), "%s/mtd%d", dev_dir, idx);
	fd = open(path, O_RDWR | O_SYNC);
	if (fd < 0) {
		logmsg("cannot open %s for %s: %s", path, label, strerror(errno));
		return -1;
	}

	if (test_no_ioctl) {
		*block_size = BLOCK_SIZE_DEFAULT;
	} else {
		struct mtd_info_user info;

		if (ioctl(fd, MEMGETINFO, &info) < 0) {
			logmsg("MEMGETINFO %s: %s", path, strerror(errno));
			close(fd);
			return -1;
		}
		if (info.erasesize < FLAG_BYTES || info.erasesize > 0x100000U) {
			logmsg("%s: unusable erasesize %u", path, info.erasesize);
			close(fd);
			return -1;
		}
		*block_size = info.erasesize;
	}
	logmsg("resolved \"%s\" -> %s (%u byte block)", label, path, *block_size);
	return fd;
}

static int write_block(const char *label, const uint8_t flag[FLAG_BYTES])
{
	unsigned int block_size = 0;
	uint8_t *block;
	int fd, ret = -1;
	size_t off = 0;

	fd = open_label(label, &block_size);
	if (fd < 0)
		return -1;

	block = malloc(block_size);
	if (!block) {
		logmsg("malloc %u failed", block_size);
		close(fd);
		return -1;
	}
	memset(block, 0xff, block_size);
	memcpy(block, flag, FLAG_BYTES);

	if (test_no_ioctl) {
		if (ftruncate(fd, block_size) < 0)
			logmsg("ftruncate %s: %s", label, strerror(errno));
	} else {
		struct erase_info_user erase;

		erase.start = 0;
		erase.length = block_size;
		if (ioctl(fd, MEMERASE, &erase) < 0) {
			logmsg("MEMERASE %s: %s", label, strerror(errno));
			goto out;
		}
	}

	if (lseek(fd, 0, SEEK_SET) < 0) {
		logmsg("lseek %s: %s", label, strerror(errno));
		goto out;
	}
	while (off < block_size) {
		ssize_t w = write(fd, block + off, block_size - off);

		if (w <= 0) {
			logmsg("write %s: %s", label,
			       w < 0 ? strerror(errno) : "short write");
			goto out;
		}
		off += (size_t)w;
	}
	fsync(fd);
	logmsg("wrote %s", label);
	ret = 0;
out:
	free(block);
	close(fd);
	return ret;
}

static int read_flag(const char *label, uint8_t flag[FLAG_BYTES])
{
	char path[128];
	int idx, fd;
	ssize_t r;
	size_t off = 0;

	idx = find_mtd(label);
	if (idx < 0)
		return -1;
	snprintf(path, sizeof(path), "%s/mtd%d", dev_dir, idx);
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		logmsg("cannot read %s: %s", path, strerror(errno));
		return -1;
	}
	if (lseek(fd, 0, SEEK_SET) < 0) {
		logmsg("lseek %s: %s", path, strerror(errno));
		close(fd);
		return -1;
	}
	while (off < FLAG_BYTES) {
		r = read(fd, flag + off, FLAG_BYTES - off);
		if (r <= 0) {
			logmsg("read %s: %s", path,
			       r < 0 ? strerror(errno) : "short read");
			close(fd);
			return -1;
		}
		off += (size_t)r;
	}
	close(fd);
	return 0;
}

static void pack_le32(uint8_t *p, uint32_t v)
{
	p[0] = v & 0xff;
	p[1] = (v >> 8) & 0xff;
	p[2] = (v >> 16) & 0xff;
	p[3] = (v >> 24) & 0xff;
}

static uint32_t unpack_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int write_both(const uint8_t flag[FLAG_BYTES])
{
	if (write_block("flagback", flag) < 0)
		return -1;
	if (write_block("flag", flag) < 0)
		return -1;
	return 0;
}

int main(int argc, char **argv)
{
	const char *cmd;
	uint8_t flag[FLAG_BYTES];

	proc_mtd = getenv("G1425MB_PROC_MTD");
	if (!proc_mtd || !proc_mtd[0])
		proc_mtd = "/proc/mtd";
	dev_dir = getenv("G1425MB_DEV_DIR");
	if (!dev_dir || !dev_dir[0])
		dev_dir = "/dev";
	test_log = getenv("G1425MB_LOG");
	test_no_ioctl = getenv("G1425MB_TEST_NO_IOCTL") != NULL;

	if (argc != 2) {
		logmsg("usage: %s b|a|startok|show", argv[0]);
		return 2;
	}
	cmd = argv[1];

	if (!strcmp(cmd, "b")) {
		uint32_t v[5] = { 1, 1, 0, 1, 0xffffffffU };

		for (int i = 0; i < 5; i++)
			pack_le32(flag + i * 4, v[i]);
		return write_both(flag) < 0 ? 1 : 0;
	}
	if (!strcmp(cmd, "a")) {
		uint32_t v[5] = { 0, 0, 0, 14, 0xffffffffU };

		for (int i = 0; i < 5; i++)
			pack_le32(flag + i * 4, v[i]);
		return write_both(flag) < 0 ? 1 : 0;
	}
	if (!strcmp(cmd, "show")) {
		uint8_t back[FLAG_BYTES];

		if (read_flag("flag", flag) < 0)
			return 1;
		if (read_flag("flagback", back) < 0)
			return 1;
		printf("flag:     active=%u curimg=%u startok=%u count=%u\n",
		       unpack_le32(flag), unpack_le32(flag + 4),
		       unpack_le32(flag + 8), unpack_le32(flag + 12));
		printf("flagback: active=%u curimg=%u startok=%u count=%u\n",
		       unpack_le32(back), unpack_le32(back + 4),
		       unpack_le32(back + 8), unpack_le32(back + 12));
		logmsg("show: flag active=%u curimg=%u startok=%u count=%u; "
		       "flagback active=%u curimg=%u startok=%u count=%u",
		       unpack_le32(flag), unpack_le32(flag + 4),
		       unpack_le32(flag + 8), unpack_le32(flag + 12),
		       unpack_le32(back), unpack_le32(back + 4),
		       unpack_le32(back + 8), unpack_le32(back + 12));
		return 0;
	}
	if (!strcmp(cmd, "startok")) {
		uint32_t active, curimg, count;

		if (read_flag("flag", flag) < 0)
			return 1;
		active = unpack_le32(flag + 0);
		curimg = unpack_le32(flag + 4);
		count = unpack_le32(flag + 12);
		if (!((active == 1 && curimg == 1) ||
		      (active == 0 && curimg == 0))) {
			logmsg("startok skipped: active=%u curimg=%u (not A/B)",
			       active, curimg);
			return 0;
		}
		pack_le32(flag + 8, 1);
		logmsg("startok active=%u curimg=%u count=%u -> flagback then flag",
		       active, curimg, count);
		return write_both(flag) < 0 ? 1 : 0;
	}

	logmsg("unknown command \"%s\"", cmd);
	return 2;
}
