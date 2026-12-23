# SPDX-License-Identifier: GPL-2.0-only
# Host test of gt9271 and ft5x06 against a model of the controller: make run
CC = gcc
CFLAGS = -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror -Wno-multichar -Wno-unused-value -Wno-unknown-pragmas
O ?= build
WDK = ntddk.h wdf.h ntstrsafe.h acpiioct.h reshub.h spb.h gpio.h vhf.h

run: $(O)/gt9271 $(O)/ft5x06
	$(O)/gt9271; a=$$?; $(O)/ft5x06 && exit $$a

$(O)/wdk: Makefile
	mkdir -p $@
	for h in $(WDK); do echo '#include "wdk.h"' > $@/$$h; done
	echo '#pragma pack(push, 1)' > $@/pshpack1.h
	echo '#pragma pack(pop)' > $@/poppack.h
	touch $@

$(O)/gt9271: touchtest.c wdk.h $(wildcard ../gt9271/*.[ch]) $(O)/wdk
	$(CC) $(CFLAGS) -DTEST_GT -I. -I$(O)/wdk -o $@ touchtest.c ../gt9271/driver.c ../gt9271/hid.c

$(O)/ft5x06: touchtest.c wdk.h $(wildcard ../ft5x06/*.[ch]) $(O)/wdk
	$(CC) $(CFLAGS) -DTEST_FT -I. -I$(O)/wdk -o $@ touchtest.c ../ft5x06/driver.c ../ft5x06/hid.c

clean:
	rm -rf $(O)
.PHONY: run clean
