# SPDX-License-Identifier: GPL-2.0-only
# Host tests of driver code that decides what the DMA may do: make run
CC = gcc
CXX = g++
SAN = -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror
CFLAGS = -std=gnu11 $(SAN)
D = ../../drivers
A = $(D)/audio/csaudiork3x/Source

run: pl330test policytest audiotest
	./pl330test
	./policytest
	./audiotest

# insn.c without the WDK (wdkstub.h); it has emitters nobody calls
pl330test: pl330test.c wdkstub.h $(D)/dma/pl330dma/insn.c $(D)/dma/pl330dma/opcodes.h $(D)/audio/csaudiork3x/Source/Inc/dmabuffer.h
	$(CC) $(CFLAGS) -Wno-unused-function -include wdkstub.h -o $@ pl330test.c $(D)/dma/pl330dma/insn.c

policytest: policytest.c $(D)/video/vdpu383/vdpu383_policy.h $(D)/video/rk3xhdmirx/hdmirx_guard.h $(D)/net/dwc_eqos/rxlength.h
	$(CC) $(CFLAGS) -o $@ policytest.c

# csaudiork3x's own files without portcls (audiostub/); the warnings that are
# off are Microsoft's sample code and pragmas
audiotest: audiotest.cpp $(wildcard audiostub/*.h) $(wildcard $(A)/Utilities/*) $(A)/Main/minwavertstream.cpp $(A)/Main/minwavertstream.h $(A)/Inc/dmabuffer.h $(D)/include/pl330dma.h
	$(CXX) -std=gnu++17 $(SAN) -fshort-wchar -Wno-multichar -Wno-unknown-pragmas -Wno-unused-parameter -Wno-cast-function-type -Wno-missing-field-initializers \
		-Iaudiostub -I$(A)/Utilities -I$(A)/Main -I$(A)/Inc -I$(D)/include -o $@ audiotest.cpp

clean:
	rm -f pl330test policytest audiotest
.PHONY: run clean
