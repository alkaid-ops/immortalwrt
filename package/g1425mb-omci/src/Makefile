# SPDX-License-Identifier: GPL-2.0-only
# omcid; the OpenWrt package passes CC/CFLAGS/LDFLAGS. Host: make -C src
CC ?= cc
CFLAGS ?= -O2
CFLAGS += -std=gnu11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
CORE = omci.o me_defs.o mib.o profile.o swdl.o config.o identity.o datapath.o log.o
OBJS = $(CORE) main.o

omcid: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $(OBJS)

%.o: %.c omci.h include/g1425mb_omci_uapi.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	rm -f omcid *.o

.PHONY: clean
