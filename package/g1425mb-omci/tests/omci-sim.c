// SPDX-License-Identifier: GPL-2.0-only
/*
 * Host driver for the omcid core (everything except main.c), for the
 * replay harness (test_replay.py). The transport is stdin/stdout:
 *
 *   F <hex>                 an OLT->ONU frame (40 or 48 bytes)
 *   LINK <n> up <speed> full|half   /   LINK <n> down   (LAN port n, 0-based)
 *   WAN up|down|auth        the WAN state the hotplug helper reports
 *   DP                      print the datapath description (JSON, one line)
 *   STAT                    print counters
 *
 * Every frame the daemon sends is printed as "O <hex48>"; each command
 * ends with a line ".". -r ROOT reads config/identity below ROOT; -v sends
 * the debug log to stderr (the harness checks it for identity leaks).
 */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../src/omci.h"

static void out(struct omci_ctx *ctx, const uint8_t *f, size_t len)
{
	(void)ctx;
	fputs("O ", stdout);
	for (size_t i = 0; i < len; i++)
		printf("%02x", f[i]);
	fputc('\n', stdout);
}

int main(int argc, char **argv)
{
	static struct omci_ctx ctx;
	char line[4096];
	int opt;

	while ((opt = getopt(argc, argv, "r:v")) != -1) {
		if (opt == 'r')
			snprintf(ctx.cfg.root, sizeof(ctx.cfg.root), "%s", optarg);
		else if (opt == 'v')
			omcid_debug = 1;
	}
	config_load(&ctx);
	ctx.cfg.apply = 0;
	ctx.cfg.state_dir[0] = 0;	/* no files: the harness checks writes */
	if (omcid_debug)
		ctx.cfg.debug = 1;
	identity_load(&ctx);
	ctx.out = out;
	omci_init(&ctx);

	while (fgets(line, sizeof(line), stdin)) {
		line[strcspn(line, "\r\n")] = 0;
		if (line[0] == 'F' && line[1] == ' ') {
			uint8_t f[2048];
			int n = hex_decode(line + 2, f, sizeof(f));

			if (n > 0)
				omci_handle(&ctx, f, (size_t)n);
		} else if (!strncmp(line, "LINK ", 5)) {
			unsigned idx = 0, speed = 0;
			char st[8] = "", dx[8] = "full";

			sscanf(line + 5, "%u %7s %u %7s", &idx, st, &speed, dx);
			uni_link_set(&ctx, idx, !strcmp(st, "up"), speed, strcmp(dx, "half") != 0, true);
		} else if (!strncmp(line, "WAN ", 4)) {
			ctx.wan_down = strcmp(line + 4, "up") != 0;
			ctx.wan_auth_fail = !strcmp(line + 4, "auth");
			wan_alarm_update(&ctx);
		} else if (!strcmp(line, "DP")) {
			struct dp *dp = dp_build(&ctx);

			dp_json(dp, stdout);
			dp_free(dp);
		} else if (!strcmp(line, "STAT")) {
			printf("mib_sync %u rx %u tx %u dup %u ram_write_opens %u spawns %u reboots %u\n",
			       ctx.mib_sync, ctx.stats_rx, ctx.stats_tx, ctx.stats_dup, ram_write_opens,
			       dp_spawns, ctx.stats_reboots);
		}
		puts(".");
		fflush(stdout);
	}
	omci_free(&ctx);
	return 0;
}
