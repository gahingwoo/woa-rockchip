# rkehci host test: make run
CC ?= gcc
CFLAGS ?= -std=gnu11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover
CORE = ../ehci_core.c ../ehci_iso.c
SRC = test.c sim.c $(CORE)

test: $(SRC) sim.h ../ehci_core.h
	$(CC) $(CFLAGS) -o $@ $(SRC)

run: test
	./test all
	# the core as the kernel build sees it: no C library
	for f in $(CORE); do $(CC) -std=c99 -ffreestanding -nostdinc -fno-builtin -Wall -Wextra -Werror -c $$f -o /dev/null || exit 1; done

mutants:
	python3 mutants.py

clean:
	rm -f test

.PHONY: run mutants clean
