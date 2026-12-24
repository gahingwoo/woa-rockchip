/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The decision of woa-disk on a host: cc -Wall -Wextra -Werror -o picktest picktest.c && ./picktest */
#include <stdarg.h>
#include "pick.h"

static int fails;
#define OK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static int run(const struct wd_disk *d, int n, int *which, int argc, ...)
{
    char *argv[8] = { "woa-disk" };
    struct wd_filter f;
    int i;
    va_list ap;
    va_start(ap, argc);
    for (i = 0; i < argc; i++) argv[i + 1] = va_arg(ap, char *);
    va_end(ap);
    if (!wd_parse(argc + 1, argv, &f)) return 3;
    return wd_exit(wd_pick(d, n, &f, which));
}

int main(void)
{
    /* A TaishanPi 3M: eMMC with the firmware partition at sector 2048 (64 MiB), an SD card, a USB stick. */
    struct wd_disk d[4] = {
        { 0, WD_BUS_SD, 62537072640ULL, "11111111-2222-3333-4444-555555555555", 3, { { 68157440ULL, 1048576ULL }, { 1048576ULL, 67108864ULL }, { 69206016ULL, 1000ULL } } },
        { 1, WD_BUS_SD, 31914983424ULL, "aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee", 1, { { 1048576ULL, 536870912ULL } } },
        { 2, WD_BUS_USB, 15000000000ULL, "0badf00d", 1, { { 1048576ULL, 100ULL } } },
        { 3, WD_BUS_NVME, 256060514304ULL, "", 0, { { 0, 0 } } },
    };
    struct wd_filter f;
    char line[512];
    int w = -1;
    char *bad[] = { "woa-disk", "bus=sata" };
    char *bad2[] = { "woa-disk", "min=12x" };
    char *bad3[] = { "woa-disk", "p1=5" };
    char *bad4[] = { "woa-disk", "min=99999999999999999999999" };

    OK(run(d, 4, &w, 1, "bus=nvme") == 0 && w == 3);
    OK(run(d, 4, &w, 1, "bus=usb") == 0 && w == 2);
    /* Two SD or eMMC disks: refused, not the first taken. */
    OK(run(d, 4, &w, 1, "bus=sd") == 2);
    OK(run(d, 4, &w, 2, "bus=sd", "not=1") == 0 && w == 0);
    OK(run(d, 4, &w, 2, "bus=sd", "min=40000000000") == 0 && w == 0);
    /* The firmware partition is the first on the disk although the table names it second. */
    OK(run(d, 4, &w, 2, "bus=sd", "p1=1048576:67108864") == 0 && w == 0);
    OK(run(d, 4, &w, 2, "bus=sd", "p1=1048576:67108865") == 1);
    OK(run(d, 4, &w, 1, "p1=1048576:536870912") == 0 && w == 1);
    OK(run(d, 4, &w, 1, "guid=AAAAAAAA-BBBB-CCCC-DDDD-EEEEEEEEEEEE") == 0 && w == 1);
    OK(run(d, 4, &w, 2, "guid=aaaaaaaa-bbbb-cccc-dddd-eeeeeeeeeeee", "bus=nvme") == 1);
    OK(run(d, 4, &w, 0) == 2);
    OK(run(d, 0, &w, 0) == 1);
    OK(run(d, 4, &w, 2, "bus=nvme", "min=300000000000") == 1);
    /* A disk without partitions never fits a first partition. */
    OK(run(d, 4, &w, 2, "bus=nvme", "p1=0:0") == 1);
    OK(!wd_parse(2, bad, &f) && !wd_parse(2, bad2, &f) && !wd_parse(2, bad3, &f) && !wd_parse(2, bad4, &f));

    wd_line(line, sizeof(line), &d[0]);
    OK(!strcmp(line, "disk=0 bus=sd size=62537072640 guid=11111111-2222-3333-4444-555555555555 part=1:1048576:67108864 part=2:68157440:1048576 part=3:69206016:1000"));
    wd_line(line, sizeof(line), &d[3]);
    OK(!strcmp(line, "disk=3 bus=nvme size=256060514304 guid=none"));

    printf(fails ? "%d failed\n" : "picktest: all passed\n", fails);
    return fails ? 1 : 0;
}
