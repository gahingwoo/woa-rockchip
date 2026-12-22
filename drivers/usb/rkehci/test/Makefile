# rkehci host test: make run
CC ?= gcc
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover
SRC = test.c sim.c ../ehci_core.c

test: $(SRC) sim.h ../ehci_core.h
	$(CC) $(CFLAGS) -o $@ $(SRC)

run: test
	./test
	# the core as the kernel build sees it: no C library
	$(CC) -std=c99 -ffreestanding -nostdinc -fno-builtin -Wall -Wextra -Werror -c ../ehci_core.c -o /dev/null

mutants:
	python3 mutants.py

clean:
	rm -f test

.PHONY: run mutants clean
