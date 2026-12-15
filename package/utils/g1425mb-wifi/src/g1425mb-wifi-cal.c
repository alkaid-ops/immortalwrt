// SPDX-License-Identifier: MIT
/*
 * g1425mb-wifi-cal -- write per-unit G-1425-MB WiFi calibration.
 *
 * The persistent DTS has a one-erase-block "wifi_cal" partition at
 * 0x3f60000 (inside slot B, after ubi_b).  This helper:
 *   - validates /etc/wifi_cal/2g.bin (512 B, chip ID 0x7592)
 *   - validates /etc/wifi_cal/5g.bin (1536 B, chip ID 0x7663,
 *     MT_EE_CALDATA_FLASH must be 0 because DCOC/TXDPD are not included)
 *   - resolves wifi_cal by its exact /proc/mtd label
 *   - compares the desired 0x20000 block with the current partition
 *   - writes only if the current block is entirely 0xff
 *   - refuses to overwrite a block with any non-FF vendor data
 *   - logs to kmsg
 *
 * Layout:
 *   0x0000: 2.4 GHz EEPROM (512 B), rest of the 2G read window 0xff
 *   0x0400: 5 GHz EEPROM (1536 B); mt7615 reads 0x4da8 from here, but
 *           CALDATA_FLASH=0 means the DCOC/TXDPD tail is not used.
 *
 * No stat/od dependency; test hooks use G1425MB_PROC_MTD/DEV_DIR/
 * WIFI_CAL_DIR/TEST_NO_IOCTL/LOG.
 */

#define _GNU_SOURCE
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

#define TWO_SIZE 512
#define FIVE_SIZE 1536
#define TWO_OFF 0
#define FIVE_OFF 0x400
#define FIVE_FULL_SIZE 0x4da8
#define CAL_SIZE 0x20000U
#define FIVE_CALDATA_FLASH_OFF 0x52

static const char *proc_mtd;
static const char *dev_dir;
static const char *cal_dir;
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
	fprintf(stderr, "g1425mb-wifi-cal: %s\n", buf);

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
		static const char prefix[] = "g1425mb-wifi-cal: ";

		write(fd, prefix, sizeof(prefix) - 1);
		write(fd, buf, n);
		write(fd, "\n", 1);
		close(fd);
	}
}

static int read_file(const char *name, uint8_t *buf, size_t size)
{
	char path[256];
	FILE *f;
	size_t got;

	snprintf(path, sizeof(path), "%s/%s", cal_dir, name);
	f = fopen(path, "rb");
	if (!f) {
		logmsg("cannot open %s: %s", path, strerror(errno));
		return -1;
	}
	got = fread(buf, 1, size, f);
	if (got != size || fgetc(f) != EOF) {
		logmsg("%s: expected exactly %zu bytes, got %zu", path, size, got);
		fclose(f);
		return -1;
	}
	fclose(f);
	return 0;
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
		if (sscanf(line, "mtd%d:", &idx) == 1 && strstr(line, quoted)) {
			fclose(f);
			return idx;
		}
	}
	fclose(f);
	logmsg("MTD label \"%s\" not found in %s", label, proc_mtd);
	return -1;
}

static size_t first_diff(const uint8_t *want, const uint8_t *have, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (want[i] != have[i])
			return i;
	return n;
}

static int block_is_all_ff(const uint8_t *block, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		if (block[i] != 0xff)
			return 0;
	return 1;
}

static const char *region_name(size_t off)
{
	if (off < FIVE_OFF)
		return "2g";
	if (off < FIVE_OFF + FIVE_SIZE)
		return "5g";
	if (off < FIVE_OFF + FIVE_FULL_SIZE)
		return "read-window-pad";
	return "block-pad";
}

static int open_cal(unsigned int *size, unsigned int *erase_size)
{
	char path[128];
	int idx, fd;

	idx = find_mtd("wifi_cal");
	if (idx < 0)
		return -1;
	snprintf(path, sizeof(path), "%s/mtd%d", dev_dir, idx);
	fd = open(path, O_RDWR | O_SYNC);
	if (fd < 0) {
		logmsg("cannot open %s: %s", path, strerror(errno));
		return -1;
	}
	if (test_no_ioctl) {
		*size = CAL_SIZE;
		*erase_size = CAL_SIZE;
	} else {
		struct mtd_info_user info;

		if (ioctl(fd, MEMGETINFO, &info) < 0) {
			logmsg("MEMGETINFO %s: %s", path, strerror(errno));
			close(fd);
			return -1;
		}
		if (info.size != CAL_SIZE) {
			logmsg("%s: partition size 0x%x != 0x%x; refusing",
			       path, info.size, CAL_SIZE);
			close(fd);
			return -1;
		}
		if (!info.erasesize || CAL_SIZE % info.erasesize) {
			logmsg("%s: erase size 0x%x does not divide 0x%x; "
			       "refusing", path, info.erasesize, CAL_SIZE);
			close(fd);
			return -1;
		}
		*size = info.size;
		*erase_size = info.erasesize;
	}
	if (*size < FIVE_OFF + FIVE_FULL_SIZE) {
		logmsg("%s: partition 0x%x cannot hold 5G EEPROM window 0x%x",
		       path, *size, FIVE_OFF + FIVE_FULL_SIZE);
		close(fd);
		return -1;
	}
	logmsg("resolved wifi_cal -> %s (partition 0x%x, erase 0x%x)",
	       path, *size, *erase_size);
	return fd;
}

static int read_block(int fd, uint8_t *block, unsigned int size)
{
	size_t off = 0;

	if (lseek(fd, 0, SEEK_SET) < 0) {
		logmsg("lseek wifi_cal: %s", strerror(errno));
		return -1;
	}
	while (off < size) {
		ssize_t r = read(fd, block + off, size - off);

		if (r <= 0) {
			logmsg("read wifi_cal: %s",
			       r < 0 ? strerror(errno) : "short read");
			return -1;
		}
		off += (size_t)r;
	}
	return 0;
}

static int write_block(int fd, uint8_t *block, unsigned int size,
		       unsigned int erase_size)
{
	size_t off = 0;

	if (!test_no_ioctl) {
		unsigned int eoff;

		for (eoff = 0; eoff < size; eoff += erase_size) {
			struct erase_info_user erase;

			erase.start = eoff;
			erase.length = erase_size;
			if (ioctl(fd, MEMERASE, &erase) < 0) {
				logmsg("MEMERASE wifi_cal @0x%x: %s",
				       eoff, strerror(errno));
				return -1;
			}
		}
	} else if (ftruncate(fd, size) < 0) {
		logmsg("ftruncate wifi_cal: %s", strerror(errno));
		return -1;
	}

	if (lseek(fd, 0, SEEK_SET) < 0) {
		logmsg("lseek wifi_cal: %s", strerror(errno));
		return -1;
	}
	while (off < size) {
		ssize_t w = write(fd, block + off, size - off);

		if (w <= 0) {
			logmsg("write wifi_cal: %s",
			       w < 0 ? strerror(errno) : "short write");
			return -1;
		}
		off += (size_t)w;
	}
	fsync(fd);
	return 0;
}

static int show(int fd, unsigned int size)
{
	uint8_t *block;
	uint16_t id2, id5;

	block = malloc(size);
	if (!block)
		return 1;
	if (read_block(fd, block, size) < 0) {
		free(block);
		return 1;
	}
	id2 = block[TWO_OFF] | ((uint16_t)block[TWO_OFF + 1] << 8);
	id5 = block[FIVE_OFF] | ((uint16_t)block[FIVE_OFF + 1] << 8);
	printf("wifi_cal: 2g_id=0x%04x 5g_id=0x%04x caldata_flash=0x%02x\n",
	       id2, id5, block[FIVE_OFF + FIVE_CALDATA_FLASH_OFF]);
	logmsg("show: 2g_id=0x%04x 5g_id=0x%04x caldata_flash=0x%02x",
	       id2, id5, block[FIVE_OFF + FIVE_CALDATA_FLASH_OFF]);
	free(block);
	return 0;
}

int main(int argc, char **argv)
{
	uint8_t two[TWO_SIZE], five[FIVE_SIZE];
	uint8_t *desired, *current;
	unsigned int size = 0, erase_size = 0;
	int fd, ret = 1;

	proc_mtd = getenv("G1425MB_PROC_MTD");
	if (!proc_mtd || !proc_mtd[0])
		proc_mtd = "/proc/mtd";
	dev_dir = getenv("G1425MB_DEV_DIR");
	if (!dev_dir || !dev_dir[0])
		dev_dir = "/dev";
	cal_dir = getenv("G1425MB_WIFI_CAL_DIR");
	if (!cal_dir || !cal_dir[0])
		cal_dir = "/etc/wifi_cal";
	test_log = getenv("G1425MB_LOG");
	test_no_ioctl = getenv("G1425MB_TEST_NO_IOCTL") != NULL;

	if (read_file("2g.bin", two, TWO_SIZE) < 0)
		return 1;
	if (read_file("5g.bin", five, FIVE_SIZE) < 0)
		return 1;
	if (two[0] != 0x92 || two[1] != 0x75) {
		logmsg("2g.bin chip ID %02x%02x != 7592; refusing to write",
		       two[1], two[0]);
		return 1;
	}
	if (five[0] != 0x63 || five[1] != 0x76) {
		logmsg("5g.bin chip ID %02x%02x != 7663; refusing to write",
		       five[1], five[0]);
		return 1;
	}
	if (five[FIVE_CALDATA_FLASH_OFF] != 0) {
		logmsg("5g.bin CALDATA_FLASH=0x%02x; full DCOC/TXDPD data is "
		       "required but the 1536-byte file has none; refusing",
		       five[FIVE_CALDATA_FLASH_OFF]);
		return 1;
	}

	fd = open_cal(&size, &erase_size);
	if (fd < 0)
		return 1;
	if (argc > 1 && !strcmp(argv[1], "show")) {
		ret = show(fd, size);
		close(fd);
		return ret;
	}

	desired = malloc(size);
	current = malloc(size);
	if (!desired || !current) {
		logmsg("malloc %u failed", size);
		goto out;
	}
	memset(desired, 0xff, size);
	memcpy(desired + TWO_OFF, two, TWO_SIZE);
	memcpy(desired + FIVE_OFF, five, FIVE_SIZE);

	if (read_block(fd, current, size) < 0)
		goto out;
	{
		size_t diff = first_diff(desired, current, size);

		if (diff == size) {
			logmsg("wifi_cal unchanged");
			ret = 0;
			goto out;
		}
		if (!block_is_all_ff(current, size)) {
			logmsg("wifi_cal contains non-FF data, refusing to "
			       "overwrite (first mismatch at 0x%zx, %s: "
			       "current=0x%02x expected=0x%02x)",
			       diff, region_name(diff), current[diff],
			       desired[diff]);
			ret = 1;
			goto out;
		}
	}
	if (write_block(fd, desired, size, erase_size) < 0)
		goto out;
	logmsg("wifi_cal written: 2g@0x0 512B, 5g@0x400 1536B, rest 0xff");
	ret = 0;
out:
	free(desired);
	free(current);
	close(fd);
	return ret;
}
