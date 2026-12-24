# SPDX-License-Identifier: GPL-2.0-only
# csaudiork3x host test: what the HDMI jack takes from the display driver
# (drivers/include/rk_hdmi_sink.h). make run
CC ?= gcc
CFLAGS ?= -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
CFLAGS += -std=gnu11 -Wall -Wextra -Werror

hdmisink: hdmisink.c wdk.h ../../../include/rk_hdmi_sink.h
	$(CC) $(CFLAGS) -o $@ hdmisink.c

run: hdmisink
	./hdmisink

clean:
	rm -f hdmisink
