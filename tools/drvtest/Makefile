# SPDX-License-Identifier: GPL-2.0-or-later
# Host tests of driver code that decides what the DMA may do: make run
CC = gcc
CFLAGS = -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror
D = ../../drivers

run: pl330test policytest
	./pl330test
	./policytest

# insn.c without the WDK (wdkstub.h); it has emitters nobody calls
pl330test: pl330test.c wdkstub.h $(D)/dma/pl330dma/insn.c $(D)/dma/pl330dma/opcodes.h $(D)/audio/csaudiork3x/Source/Inc/dmabuffer.h
	$(CC) $(CFLAGS) -Wno-unused-function -include wdkstub.h -o $@ pl330test.c $(D)/dma/pl330dma/insn.c

policytest: policytest.c $(D)/video/vdpu383/vdpu383_policy.h $(D)/video/rk3xhdmirx/hdmirx_guard.h $(D)/net/dwc_eqos/rxlength.h
	$(CC) $(CFLAGS) -o $@ policytest.c

clean:
	rm -f pl330test policytest
.PHONY: run clean
