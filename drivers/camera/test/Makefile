# SPDX-License-Identifier: GPL-2.0-only
# Host test of the plain C parts of rkimx415 (imx415.h): make run
CC = gcc
CFLAGS = -std=gnu11 -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Wall -Wextra -Werror
O ?= build

run: $(O)/imx415test
	$(O)/imx415test

$(O)/imx415test: imx415test.c ../rkimx415/imx415.h ../rkimx415/rkimx415_ioctl.h
	mkdir -p $(O)
	$(CC) $(CFLAGS) -o $@ imx415test.c

clean:
	rm -rf $(O)
.PHONY: run clean
