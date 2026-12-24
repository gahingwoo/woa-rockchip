# SPDX-License-Identifier: GPL-2.0-only
# rkohci host test: make run
CC ?= gcc
CFLAGS ?= -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
	-Wall -Wextra -Werror -Wno-multichar -Wno-implicit-fallthrough -Wno-unknown-pragmas -Wno-unused-function \
	-Wno-unused-parameter -Wno-unused-but-set-variable

test: test.c $(wildcard ../*.c ../*.h stub/*.h)
	$(CC) $(CFLAGS) -Istub -I../../../include -o $@ test.c

run: test
	./test

clean:
	rm -f test

.PHONY: run clean
