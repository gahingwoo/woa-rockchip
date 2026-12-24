# SPDX-License-Identifier: GPL-2.0-or-later
# Host tests of driver code that decides what the DMA may do: make run
CC = gcc
CXX = g++
SAN = -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror
CFLAGS = -std=gnu11 $(SAN)
D = ../../drivers
A = $(D)/audio/csaudiork3x/Source

run: pl330test dmactest policytest audiotest gpiotest uarttest bustest
	./pl330test
	./dmactest
	./policytest
	./audiotest
	./bustest
	./gpiotest
	./uarttest

# insn.c without the WDK (wdkstub.h); it has emitters nobody calls
pl330test: pl330test.c wdkstub.h $(D)/dma/pl330dma/insn.c $(D)/dma/pl330dma/opcodes.h $(D)/audio/csaudiork3x/Source/Inc/dmabuffer.h
	$(CC) $(CFLAGS) -Wno-unused-function -include wdkstub.h -o $@ pl330test.c $(D)/dma/pl330dma/insn.c

dmactest: dmactest.c $(wildcard dmastub/*.h) $(wildcard $(D)/dma/pl330dma/*.[ch]) $(D)/include/pl330dma.h
	$(CC) $(CFLAGS) -Wno-unused-variable -Wno-unused-function -Wno-unused-but-set-variable -Wno-unknown-pragmas -Wno-multichar -Wno-sign-compare \
		-Idmastub -I$(D)/dma/pl330dma -I$(D)/include -D_start=pl330_start -o $@ dmactest.c $(D)/dma/pl330dma/dmacontroller.c $(D)/dma/pl330dma/threads.c

policytest: policytest.c $(D)/video/vdpu383/vdpu383_policy.h $(D)/video/rk3xhdmirx/hdmirx_guard.h $(D)/net/dwc_eqos/rxlength.h
	$(CC) $(CFLAGS) -o $@ policytest.c

# csaudiork3x's own files without portcls (audiostub/); the warnings that are
# off are Microsoft's sample code and pragmas
audiotest: audiotest.cpp $(wildcard audiostub/*.h) $(wildcard $(A)/Utilities/*) $(A)/Main/minwavertstream.cpp $(A)/Main/minwavertstream.h $(A)/Inc/dmabuffer.h $(D)/include/pl330dma.h
	$(CXX) -std=gnu++17 $(SAN) -fshort-wchar -Wno-multichar -Wno-unknown-pragmas -Wno-unused-parameter -Wno-cast-function-type -Wno-missing-field-initializers -Wno-unused-but-set-variable \
		-Iaudiostub -I$(A)/Utilities -I$(A)/Main -I$(A)/Inc -I$(D)/include -o $@ audiotest.cpp

bustest: bustest.cpp $(wildcard audiostub/*.h) $(wildcard $(D)/audio/rk3xi2sbus/*)
	$(CXX) -std=gnu++17 $(SAN) -fshort-wchar -Wno-multichar -Wno-unknown-pragmas -Wno-unused-parameter -Wno-cast-function-type -Wno-missing-field-initializers -Wno-unused-but-set-variable \
		-Iaudiostub -I$(D)/audio/rk3xi2sbus -o $@ bustest.cpp

gpiotest: gpiotest.c $(wildcard gpiostub/*.h) $(D)/gpio/rk3xgpio/rk3xgpio.c
	$(CC) $(CFLAGS) -Wno-unknown-pragmas -Wno-unused-function -Wno-switch -Wno-unused-but-set-variable -Igpiostub -o $@ gpiotest.c

uarttest: uarttest.c $(wildcard uartstub/*.h) $(wildcard $(D)/serial/rk3xuart/*.[ch])
	$(CC) $(CFLAGS) -Wno-unknown-pragmas -Wno-multichar -Iuartstub -I$(D)/serial/rk3xuart -o $@ uarttest.c

clean:
	rm -f bustest uarttest gpiotest pl330test dmactest policytest audiotest
.PHONY: run clean
