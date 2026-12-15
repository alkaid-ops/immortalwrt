// SPDX-License-Identifier: GPL-2.0-only
/*
 * omcid: the OMCI daemon of the Nokia G-1425-MB OpenWrt port.
 *
 *   omcid [-f] [-v] [-d device] [-r root]
 *
 * Talks to the OLT through /dev/g1425mb-omci (include/g1425mb_omci_uapi.h,
 * kernel module kmod-g1425mb-omci). Until the GPON MAC transmits, write()
 * on that device fails with EPERM: the daemon answers into the void and
 * counts it. Runtime state (RAM): /var/run/g1425mb-omci/{status,datapath,
 * software}.json; /var/run/g1425mb-omci/wan is written by the hotplug
 * helper (up / down / auth).
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include "omci.h"
#include "include/g1425mb_omci_uapi.h"

static volatile sig_atomic_t stop, reload;
static int devfd = -1;
static bool tx_refused_logged;
static uint32_t tx_refused;

static void on_signal(int s)
{
	if (s == SIGHUP)
		reload = 1;
	else
		stop = 1;
}

static void out_dev(struct omci_ctx *ctx, const uint8_t *f, size_t len)
{
	(void)ctx;
	if (devfd < 0)
		return;
	if (write(devfd, f, len) < 0) {
		tx_refused++;
		if (errno == EPERM && !tx_refused_logged) {
			logmsg(5, "OMCI transmit refused by the kernel (GPON MAC receive-only); answers are dropped");
			tx_refused_logged = true;
		}
	}
}

static int read_int(const char *path, int dflt)
{
	char buf[32];
	int fd = open(path, O_RDONLY | O_CLOEXEC), n;

	if (fd < 0)
		return dflt;
	n = (int)read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return dflt;
	buf[n] = 0;
	return atoi(buf);
}

static void poll_links(struct omci_ctx *ctx)
{
	for (unsigned i = 0; i < NLAN; i++) {
		char p[128], d[16] = "";
		int carrier, speed, fd;
		bool full = true;

		snprintf(p, sizeof(p), "/sys/class/net/%s/carrier", ctx->cfg.lan_ifname[i]);
		carrier = read_int(p, -1);
		if (carrier < 0)
			continue;
		snprintf(p, sizeof(p), "/sys/class/net/%s/speed", ctx->cfg.lan_ifname[i]);
		speed = read_int(p, 0);
		snprintf(p, sizeof(p), "/sys/class/net/%s/duplex", ctx->cfg.lan_ifname[i]);
		fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			if (read(fd, d, sizeof(d) - 1) > 0)
				full = strncmp(d, "half", 4) != 0;
			close(fd);
		}
		struct uni_link *l = &ctx->link[i];

		if (!l->known || l->up != (carrier == 1) || (carrier == 1 && (l->speed != (unsigned)speed || l->full != full)))
			uni_link_set(ctx, i, carrier == 1, speed > 0 ? (unsigned)speed : 0, full, true);
	}
}

static void poll_wan(struct omci_ctx *ctx)
{
	char p[200], buf[16] = "";
	int fd, n;

	snprintf(p, sizeof(p), "%s/wan", ctx->cfg.state_dir);
	fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	n = (int)read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n <= 0)
		return;
	bool down = strncmp(buf, "up", 2) != 0, auth = !strncmp(buf, "auth", 4);

	if (down != ctx->wan_down || auth != ctx->wan_auth_fail) {
		ctx->wan_down = down;
		ctx->wan_auth_fail = auth;
		wan_alarm_update(ctx);
	}
}

static void write_status(struct omci_ctx *ctx)
{
	struct g1425mb_omci_info info = { 0 };
	char path[200];
	FILE *f;
	int fd;

	if (devfd >= 0 && ioctl(devfd, G1425MB_OMCI_IOC_INFO, &info) < 0)
		memset(&info, 0, sizeof(info));
	snprintf(path, sizeof(path), "%s/status.json", ctx->cfg.state_dir);
	fd = ram_open_write(path);
	if (fd < 0 || !(f = fdopen(fd, "w"))) {
		if (fd >= 0)
			close(fd);
		return;
	}
	fprintf(f, "{\"device\":%s,\"rx_only\":%s,\"onu_state\":%u,\"omcc_port\":%d,\"identity\":\"%s\","
		"\"mib_data_sync\":%u,\"rx\":%u,\"tx\":%u,\"tx_refused\":%u,\"duplicates\":%u,"
		"\"bad\":%u,\"extended_ignored\":%u,\"reboots\":%u,\"wan_alarm\":\"%s\"}\n",
		devfd >= 0 ? "true" : "false", (info.flags & G1425MB_OMCI_F_RX_ONLY) || devfd < 0 ? "true" : "false",
		info.onu_state, (info.flags & G1425MB_OMCI_F_OMCC_UP) ? info.omcc_port : -1, ctx->id.source,
		ctx->mib_sync, ctx->stats_rx, ctx->stats_tx, tx_refused, ctx->stats_dup, ctx->stats_bad,
		ctx->stats_ext, ctx->stats_reboots,
		ctx->wan_auth_fail ? "auth" : ctx->wan_down ? "down" : "none");
	fclose(f);
}

static void apply_datapath(struct omci_ctx *ctx)
{
	struct dp *dp;

	/* only a configuration image arrived: the apply script, the
	 * datapath is not pushed again */
	if (!ctx->dp_dirty) {
		dp_run_apply(ctx);
		ctx->cfgimg_new = false;
		return;
	}
	dp = dp_build(ctx);
	if (!dp) {
		/* a configuration image may come before the service */
		if (ctx->cfgimg_new)
			dp_run_apply(ctx);
		ctx->cfgimg_new = false;
		return;
	}
	dp_write(ctx, dp);
	if (devfd >= 0 && dp_push(dp, devfd) < 0)
		logmsg(4, "datapath not accepted by the kernel: %s", strerror(errno));
	dp_free(dp);
	dp_run_apply(ctx);
	ctx->dp_dirty = false;
	ctx->cfgimg_new = false;
}

/* The ONU driver cannot restart activation itself: leave the request
 * in the state dir (tmpfs) for the apply script, which restarts the
 * fibre link (laser off, the ONU modules reloaded, ranging again; this
 * daemon keeps running and keeps the image states). At most once a
 * minute: a request within that minute waits for its end (an OLT that
 * pushes two files activates the second about 40 s after the first
 * restart, and waits for this one too). */
static time_t pr_last;
static bool pr_pending;

static void pon_restart_run(struct omci_ctx *ctx, time_t now)
{
	char path[200];
	int fd;

	pr_pending = false;
	snprintf(path, sizeof(path), "%s/pon-restart", ctx->cfg.state_dir);
	fd = ram_open_write(path);
	if (fd < 0)
		return;
	close(fd);
	pr_last = now;
	logmsg(5, "PON restart: handed to the apply script (fibre link restart)");
	dp_run_apply(ctx);
}

static void pon_restart_userspace(struct omci_ctx *ctx, time_t now)
{
	if (errno != EOPNOTSUPP && errno != ENOTTY) {
		logmsg(4, "PON restart failed: %s", strerror(errno));
		return;
	}
	if (!ctx->cfg.state_dir[0]) {
		logmsg(5, "PON restart not available");
		return;
	}
	if (pr_last && now - pr_last < 60) {
		if (!pr_pending)
			logmsg(5, "PON restart: one ran %ld s ago, this one waits", (long)(now - pr_last));
		pr_pending = true;
		return;
	}
	pon_restart_run(ctx, now);
}

static void usage(void)
{
	fputs("usage: omcid [-f] [-v] [-d device] [-r root]\n", stderr);
	exit(2);
}

int main(int argc, char **argv)
{
	static struct omci_ctx ctx;
	const char *dev = G1425MB_OMCI_DEV;
	bool foreground = false;
	time_t last_tick = 0, last_frame = 0, last_open = 0;
	int opt;

	while ((opt = getopt(argc, argv, "fvd:r:")) != -1) {
		switch (opt) {
		case 'f': foreground = true; break;
		case 'v': omcid_debug = 1; break;
		case 'd': dev = optarg; break;
		case 'r': snprintf(ctx.cfg.root, sizeof(ctx.cfg.root), "%s", optarg); break;
		default: usage();
		}
	}
	if (!foreground) {
		omcid_use_syslog = 1;
		openlog("omcid", LOG_PID, LOG_DAEMON);
	}
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	signal(SIGHUP, on_signal);
	signal(SIGCHLD, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);

	config_load(&ctx);
	if (ctx.cfg.debug)
		omcid_debug = 1;
	mkdir(ctx.cfg.state_dir, 0700);
	identity_load(&ctx);
	ctx.out = out_dev;
	omci_init(&ctx);
	apply_datapath(&ctx);
	sw_state_save(&ctx);

	while (!stop) {
		struct pollfd pfd = { .fd = devfd, .events = POLLIN };
		time_t now = time(NULL);

		if (reload) {
			reload = 0;
			config_load(&ctx);
			identity_load(&ctx);
			sw_state_init(&ctx);
			logmsg(5, "configuration reloaded (takes effect at the next MIB reset)");
		}
		if (devfd < 0 && now - last_open >= 5) {
			last_open = now;
			devfd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
			if (devfd >= 0)
				logmsg(6, "OMCI channel open");
		}
		if (poll(&pfd, devfd >= 0 ? 1 : 0, 1000) > 0 && (pfd.revents & POLLIN)) {
			uint8_t buf[G1425MB_OMCI_MAX_FRAME];
			ssize_t n;

			while ((n = read(devfd, buf, sizeof(buf))) > 0) {
				omci_handle(&ctx, buf, (size_t)n);
				last_frame = now;
			}
			if (n < 0 && errno != EAGAIN && errno != EINTR) {
				logmsg(4, "OMCI channel read failed: %s", strerror(errno));
				close(devfd);
				devfd = -1;
			}
		}
		if (ctx.reboot_pending) {
			struct g1425mb_omci_reset rs = { .what = G1425MB_RESET_PON };

			ctx.reboot_pending = false;
			if (devfd >= 0 && ioctl(devfd, G1425MB_OMCI_IOC_RESET, &rs) < 0)
				pon_restart_userspace(&ctx, now);
		}
		if (pr_pending && now - pr_last >= 60)
			pon_restart_run(&ctx, now);
		/* provisioning comes in bursts: apply 2 s after the last change */
		if ((ctx.dp_dirty || ctx.cfgimg_new) && now - last_frame >= 2)
			apply_datapath(&ctx);
		if (now != last_tick) {
			last_tick = now;
			poll_links(&ctx);
			poll_wan(&ctx);
			if (now % 5 == 0)
				write_status(&ctx);
		}
	}
	omci_free(&ctx);
	if (devfd >= 0)
		close(devfd);
	return 0;
}
