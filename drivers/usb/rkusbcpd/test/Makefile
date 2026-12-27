# rkusbcpd host test: make run
CC ?= gcc
CFLAGS ?= -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function
SRC = test.c ../fusb302.c ../udphy.c ../udphy76.c

test: $(SRC) ../fusb302.h ../udphy.h ../udphy76.h ../usbpd_dp.h ../typec_map.h
	$(CC) $(CFLAGS) -o $@ $(SRC)

contract: contract.c ../../../include/rk_usbc_port.h
	$(CC) $(CFLAGS) -o $@ contract.c

run: test contract
	./test
	./contract
	# the core as the kernel build sees it: no C library
	$(CC) -std=c99 -ffreestanding -nostdinc -fno-builtin -Wall -Wextra -Werror -c ../fusb302.c -o /dev/null
	$(CC) -std=c99 -ffreestanding -nostdinc -fno-builtin -Wall -Wextra -Werror -c ../udphy.c -o /dev/null
	$(CC) -std=c99 -ffreestanding -nostdinc -fno-builtin -Wall -Wextra -Werror -c ../udphy76.c -o /dev/null

clean:
	rm -f test contract

.PHONY: run clean
