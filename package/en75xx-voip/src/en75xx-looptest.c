// SPDX-License-Identifier: GPL-2.0
/*
 * en75xx-looptest: PCM round trip through the SLIC without a phone.
 *
 * Load en75xx-slic-dxs with test_loop=1 (the DXS closes its 8 kHz loop, so
 * what the SLIC receives on PCM comes straight back on its PCM transmit
 * slot), then run:
 *
 *   en75xx-looptest /dev/en75xx-fxs0 SECONDS [HZ] [loop|hwtone] [active|standby]
 *
 * loop (default): writes a sine tone (default 1000 Hz, about -12 dBFS) and
 * analyses what it reads back. hwtone: writes silence and has the SLIC's own
 * tone generator play HZ on the line (needs en75xx-slic-dxs hardware_tones=1
 * and no test_loop); on an open line the hybrid returns part of it on the
 * PCM, which checks the receive direction on its own.
 *
 * For what was read it prints RMS, peak and the share of the energy at HZ
 * under four byte orders: as read, bytes swapped in each sample, adjacent
 * samples swapped, and both. A share near 1.0 for one of them means the
 * timeslots match and tells which conversion the receive path needs. Run it
 * with the echo canceller and ALC off (en75xx_pcm lec_enable=0,
 * alc_enable=0), or the canceller removes the looped tone.
 *
 * The line is put in the requested linefeed (default active) for the test and
 * back to standby afterwards. On hook only; nothing here rings.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "include/uapi/linux/en75xx_voice.h"

#define RATE 8000.0
#define PI 3.141592653589793

static int64_t now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

struct acc {
	double sum2, s1, s2, peak;
	uint64_t n, nonzero;
};

static const char *const variant[4] = {
	"as read", "byte-swapped", "pair-swapped", "pair+byte-swapped"
};

static void goertzel_add(struct acc *a, double coeff, int v)
{
	double s0 = v + coeff * a->s1 - a->s2;

	a->s2 = a->s1;
	a->s1 = s0;
	a->sum2 += (double)v * v;
	if (fabs((double)v) > a->peak)
		a->peak = fabs((double)v);
	a->n++;
	a->nonzero += !!v;
}

/* share of the energy in the HZ bin: |X(f)|^2 * 2/N over sum(x^2) */
static double share(const struct acc *a, double coeff)
{
	double p;

	if (!a->n || a->sum2 <= 0)
		return 0;
	p = a->s1 * a->s1 + a->s2 * a->s2 - coeff * a->s1 * a->s2;
	return p * 2.0 / a->n / a->sum2;
}

int main(int argc, char **argv)
{
	unsigned char tx[EN75XX_VOICE_FRAME_BYTES], rx[4096];
	struct en75xx_voice_line_state st;
	struct en75xx_voice_stats s0, s1;
	struct acc acc[4] = {{0}};
	unsigned char *cap;
	size_t caplen = 0, capmax;
	int hwtone = 0;
	unsigned int feed = EN75XX_VOICE_LINEFEED_ACTIVE, standby = EN75XX_VOICE_LINEFEED_STANDBY;
	double hz = 1000, coeff, phase = 0;
	size_t off = sizeof(tx);
	int64_t start, end, warm;
	uint64_t got = 0, sent = 0;
	int fd, secs, ret = 1;
	unsigned int i;

	if (argc < 3 || argc > 6) {
		fprintf(stderr, "usage: %s DEVICE SECONDS [HZ] [loop|hwtone] [active|standby]\n", argv[0]);
		return 2;
	}
	secs = atoi(argv[2]);
	if (secs < 2 || secs > 60)
		return 2;
	if (argc > 3)
		hz = atof(argv[3]);
	if (hz < 100 || hz > 3400)
		return 2;
	if (argc > 4 && !strcmp(argv[4], "hwtone"))
		hwtone = 1;
	if (argc > 5 && !strcmp(argv[5], "standby"))
		feed = EN75XX_VOICE_LINEFEED_STANDBY;
	capmax = (size_t)secs * 16000 + 8192;
	cap = malloc(capmax);
	if (!cap)
		return 1;
	coeff = 2.0 * cos(2.0 * PI * hz / RATE);

	fd = open(argv[1], O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		perror(argv[1]);
		return 1;
	}
	if (ioctl(fd, EN75XX_VOICE_GET_STATE, &st)) {
		perror("GET_STATE");
		goto out;
	}
	printf("before: hook=%u linefeed=%u faults=%#x\n", st.hook, st.linefeed, st.faults);
	if (st.hook) {
		fprintf(stderr, "line is off hook; this test is for an idle line\n");
		goto out;
	}
	if (ioctl(fd, EN75XX_VOICE_SET_LINEFEED, &feed)) {
		perror("SET_LINEFEED");
		goto out;
	}
	ioctl(fd, EN75XX_VOICE_GET_STATS, &s0);
	ioctl(fd, EN75XX_VOICE_FLUSH);
	if (hwtone) {
		struct en75xx_voice_tone t = { .freq1_hz = (unsigned int)hz, .level_dbm = -10 };

		if (ioctl(fd, EN75XX_VOICE_SET_TONE, &t)) {
			perror("SET_TONE (load en75xx-slic-dxs with hardware_tones=1)");
			goto out;
		}
		printf("SLIC tone generator: %.0f Hz, -10 dBm, towards the line\n", hz);
	}

	start = now_ms();
	warm = start + 1000;		/* let the loop and DMA settle */
	end = start + secs * 1000;
	while (now_ms() < end) {
		struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT };
		ssize_t n;

		if (off == sizeof(tx)) {
			for (i = 0; i < EN75XX_VOICE_FRAME_SAMPLES; i++) {
				int16_t v = hwtone ? 0 : (int16_t)lrint(8192.0 * sin(phase));
				uint16_t u = (uint16_t)v;

				tx[2 * i] = u & 255;
				tx[2 * i + 1] = u >> 8;
				phase += 2.0 * PI * hz / RATE;
				if (phase > 2.0 * PI)
					phase -= 2.0 * PI;
			}
			off = 0;
		}
		if (poll(&p, 1, 50) < 0 && errno != EINTR)
			break;
		if (p.revents & POLLOUT) {
			n = write(fd, tx + off, sizeof(tx) - off);
			if (n > 0) {
				off += n;
				sent += n;
			}
		}
		if (p.revents & POLLIN) {
			n = read(fd, rx, sizeof(rx));
			if (n > 0) {
				got += n;
				if (now_ms() < warm || caplen + n > capmax)
					continue;
				memcpy(cap + caplen, rx, n);
				caplen += n;
			}
		}
	}
	if (hwtone) {
		struct en75xx_voice_tone silence = {0};

		ioctl(fd, EN75XX_VOICE_SET_TONE, &silence);
	}
	caplen &= ~(size_t)3;	/* whole sample pairs */
	for (i = 0; i + 3 < caplen; i += 4) {
		const unsigned char *b = cap + i;
		/* samples k, k+1 as read: k = b0|b1<<8, k+1 = b2|b3<<8 */
		int16_t v[4][2] = {
			{ (int16_t)(b[0] | b[1] << 8), (int16_t)(b[2] | b[3] << 8) },
			{ (int16_t)(b[1] | b[0] << 8), (int16_t)(b[3] | b[2] << 8) },
			{ (int16_t)(b[2] | b[3] << 8), (int16_t)(b[0] | b[1] << 8) },
			{ (int16_t)(b[3] | b[2] << 8), (int16_t)(b[1] | b[0] << 8) },
		};
		unsigned int k;

		for (k = 0; k < 4; k++) {
			goertzel_add(&acc[k], coeff, v[k][0]);
			goertzel_add(&acc[k], coeff, v[k][1]);
		}
	}
	ioctl(fd, EN75XX_VOICE_GET_STATS, &s1);
	ioctl(fd, EN75XX_VOICE_GET_STATE, &st);
	printf("after: hook=%u linefeed=%u faults=%#x\n", st.hook, st.linefeed, st.faults);
	printf("tone %.0f Hz, TX %llu bytes, RX %llu bytes; kernel rx_overruns +%llu tx_underruns +%llu dma_errors +%llu\n",
	       hz, (unsigned long long)sent, (unsigned long long)got,
	       (unsigned long long)(s1.rx_overruns - s0.rx_overruns),
	       (unsigned long long)(s1.tx_underruns - s0.tx_underruns),
	       (unsigned long long)(s1.dma_errors - s0.dma_errors));
	for (i = 0; i < 4; i++)
		printf("%-18s RMS %7.1f peak %5.0f nonzero %llu/%llu tone share %.3f\n",
		       variant[i], acc[i].n ? sqrt(acc[i].sum2 / acc[i].n) : 0.0, acc[i].peak,
		       (unsigned long long)acc[i].nonzero, (unsigned long long)acc[i].n,
		       share(&acc[i], coeff));
	ret = 0;
out:
	ioctl(fd, EN75XX_VOICE_SET_LINEFEED, &standby);
	close(fd);
	return ret;
}
