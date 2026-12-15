# SPDX-License-Identifier: GPL-2.0-only
# Host unit tests for the G-1425-MB GPON ONU engine, safety controller,
# identity parsers, 0x800 BOSA layout and QDMA1 message encoding (the same
# C files/headers that go into gpon-onu.ko / ux3320-onu.ko).
#   make -C packages/g1425mb-gpon-onu/test        build and run
#   make -C packages/g1425mb-gpon-onu/test V=1    with the controller's event log
CC ?= cc
CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter \
	  -fsanitize=address,undefined -fno-omit-frame-pointer
SRC := ../src/onu-ploam.c ../src/onu-ctl.c ../src/onu-identity.c test_onu.c
OUT := $(or $(TMPDIR),/tmp)/g1425mb-onu-test
BOUT := $(or $(TMPDIR),/tmp)/g1425mb-bosa-test
POUT := $(or $(TMPDIR),/tmp)/g1425mb-pon-msg-test
BOARD := ../../g1425mb-gpon/src/g1425mb_board.h

all: run bosa pon-msg

$(OUT): $(SRC) ../src/onu-ploam.h ../src/onu-ctl.h ../src/onu-identity.h ../src/onu-compat.h
	$(CC) $(CFLAGS) -o $@ $(SRC)

run: $(OUT)
	$(OUT) $(if $(V),-v)

$(BOUT): test_bosa.c $(BOARD)
	$(CC) $(CFLAGS) -I../../g1425mb-gpon/src -o $@ test_bosa.c

bosa: $(BOUT)
	$(BOUT)

$(POUT): test_pon_msg.c ../src/g1425mb_pon_msg.h
	$(CC) $(CFLAGS) -I../src -o $@ test_pon_msg.c

pon-msg: $(POUT)
	$(POUT)

.PHONY: all run bosa pon-msg
