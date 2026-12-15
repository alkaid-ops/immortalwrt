// SPDX-License-Identifier: GPL-2.0-only
#include <stdarg.h>
#include <stdio.h>
#include <syslog.h>
#include "omci.h"

int omcid_use_syslog;
int omcid_debug;
void (*omcid_log_hook)(int prio, const char *msg);

void logmsg(int prio, const char *fmt, ...)
{
	char buf[512];
	va_list ap;

	if (prio >= 7 && !omcid_debug)
		return;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (omcid_log_hook) {
		omcid_log_hook(prio, buf);
		return;
	}
	if (omcid_use_syslog)
		syslog(prio, "%s", buf);
	else
		fprintf(stderr, "omcid: %s\n", buf);
}
