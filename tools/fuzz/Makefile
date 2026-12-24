# SPDX-License-Identifier: GPL-2.0-only
# Fuzz targets for the drivers' parsers, on any Linux host:
#   make run              gcc, ASan and UBSan, RUNS mutated inputs each
#   make libfuzzer        clang: the same targets with libFuzzer (*.lf)
CC = gcc
RUNS = 200000
SAN = -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror
D = ../../drivers
BWL = $(addprefix $(D)/net/bcmwlsdio/bwl_, sdio.c chip.c bringup.c fw.c proto.c ctl.c wlan.c data.c)
RTW = $(addprefix $(D)/net/rtw8852be/rtw, mac.c pci.c h2c.c core.c rx.c fw.c phy.c rfk.c tx.c sta.c data.c iqk.c)
T = fuzz_bwl fuzz_rtw fuzz_usbpd fuzz_btfw fuzz_vdpu383 fuzz_vdec
fuzz_bwl_SRC = $(BWL)
fuzz_rtw_SRC = $(RTW)
fuzz_usbpd_SRC = $(D)/usb/rkusbcpd/fusb302.c
fuzz_btfw_SRC = $(D)/bluetooth/bcm4345bt/hcd.c $(D)/bluetooth/rtkbtusb/rtkfw.c

fuzz_vdec_SRC = $(wildcard $(D)/video/vdpu383/lib/*.c)

all: $(T)
.SECONDEXPANSION:
$(T): $$@.c run.c fuzz.h $$($$@_SRC)
	$(CC) $(SAN) -o $@ $@.c run.c $($@_SRC)
$(T:=.lf): $$(basename $$@).c fuzz.h $$($$(basename $$@)_SRC)
	clang -g -O1 -fsanitize=fuzzer,address,undefined -o $@ $(basename $@).c $($(basename $@)_SRC)
libfuzzer: $(T:=.lf)
run: $(T)
	set -e; for t in $(T); do ./$$t $(RUNS); done
clean:
	rm -f $(T) $(T:=.lf)
.PHONY: all run clean libfuzzer
