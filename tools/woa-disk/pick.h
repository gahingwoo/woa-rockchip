/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * woa-disk: which disk the install may write, decided from numbers only
 * (bus type, size, disk GUID, partition starts), never from words a tool
 * prints in the language of the Windows PE. This file is the decision; it
 * has no Windows in it, so tools/woa-disk/picktest.c runs it on any host.
 */
#ifndef WOA_DISK_PICK_H
#define WOA_DISK_PICK_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WD_MAX_PARTS 64
#define WD_MAX_DISKS 32

enum { WD_BUS_ANY = -1, WD_BUS_OTHER = 0, WD_BUS_SD, WD_BUS_NVME, WD_BUS_USB };

struct wd_part { unsigned long long start, size; };

struct wd_disk {
    int index;                      /* N of \\.\PhysicalDriveN */
    int bus;
    unsigned long long size;        /* bytes */
    char guid[40];                  /* GPT disk GUID, lower case, no braces; MBR: 8 hex digits; none: "" */
    int nparts;
    struct wd_part part[WD_MAX_PARTS];
};

struct wd_filter {
    int all;                        /* print every disk; the exit code still tells */
    int bus;
    unsigned long long min_size;
    int has_p1;                     /* the first partition must start and be as long as this */
    struct wd_part p1;
    char guid[40];
    int not_disk;                   /* -1: none left out */
};

static const char *wd_bus_name(int bus)
{
    return bus == WD_BUS_SD ? "sd" : bus == WD_BUS_NVME ? "nvme" : bus == WD_BUS_USB ? "usb" : "other";
}

/* A whole decimal number, nothing else; 0 when it is not one. */
static int wd_number(const char *s, const char *end, unsigned long long *out)
{
    unsigned long long v = 0;
    if (s == end) return 0;
    for (; s != end; s++) {
        if (*s < '0' || *s > '9') return 0;
        if (v > (~0ULL - (unsigned)(*s - '0')) / 10) return 0;
        v = v * 10 + (unsigned)(*s - '0');
    }
    *out = v;
    return 1;
}

static void wd_lower(char *d, size_t n, const char *s)
{
    size_t i = 0;
    for (; s[i] && i + 1 < n; i++) d[i] = (char)(s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]);
    d[i] = 0;
}

/* The command line: all bus=sd|nvme|usb min=<bytes> p1=<start>:<size> guid=<GUID> not=<N>. 0 when a word is not understood. */
static int wd_parse(int argc, char **argv, struct wd_filter *f)
{
    int i;
    memset(f, 0, sizeof(*f));
    f->bus = WD_BUS_ANY;
    f->not_disk = -1;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        unsigned long long v;
        if (!strcmp(a, "all")) f->all = 1;
        else if (!strcmp(a, "bus=sd")) f->bus = WD_BUS_SD;
        else if (!strcmp(a, "bus=nvme")) f->bus = WD_BUS_NVME;
        else if (!strcmp(a, "bus=usb")) f->bus = WD_BUS_USB;
        else if (!strncmp(a, "min=", 4)) { if (!wd_number(a + 4, a + strlen(a), &f->min_size)) return 0; }
        else if (!strncmp(a, "not=", 4)) { if (!wd_number(a + 4, a + strlen(a), &v) || v >= WD_MAX_DISKS) return 0; f->not_disk = (int)v; }
        else if (!strncmp(a, "guid=", 5)) { if (!a[5] || strlen(a + 5) >= sizeof(f->guid)) return 0; wd_lower(f->guid, sizeof(f->guid), a + 5); }
        else if (!strncmp(a, "p1=", 3)) {
            const char *c = strchr(a + 3, ':');
            if (!c || !wd_number(a + 3, c, &f->p1.start) || !wd_number(c + 1, c + 1 + strlen(c + 1), &f->p1.size)) return 0;
            f->has_p1 = 1;
        } else return 0;
    }
    return 1;
}

static int wd_fits(const struct wd_disk *d, const struct wd_filter *f)
{
    if (d->index == f->not_disk) return 0;
    if (f->bus != WD_BUS_ANY && d->bus != f->bus) return 0;
    if (d->size < f->min_size) return 0;
    if (f->guid[0] && strcmp(f->guid, d->guid)) return 0;
    if (f->has_p1) {
        /* The first partition on the disk, not the first in the table. */
        int i, first = -1;
        for (i = 0; i < d->nparts; i++) if (first < 0 || d->part[i].start < d->part[first].start) first = i;
        if (first < 0 || d->part[first].start != f->p1.start || d->part[first].size != f->p1.size) return 0;
    }
    return 1;
}

/* How many disks fit; *which is the one when it is one. */
static int wd_pick(const struct wd_disk *d, int n, const struct wd_filter *f, int *which)
{
    int i, hits = 0;
    for (i = 0; i < n; i++) if (wd_fits(&d[i], f)) { if (!hits++) *which = i; }
    return hits;
}

/* 0 exactly one disk fits, 1 none, 2 more than one: the caller stops on anything but 0. */
static int wd_exit(int hits) { return hits == 1 ? 0 : hits == 0 ? 1 : 2; }

/* disk=N bus=... size=... guid=... part=<n>:<start>:<size> ... (n counts from 1 in the order on the disk). */
static void wd_line(char *out, size_t n, const struct wd_disk *d)
{
    int i, j, k = 0, order[WD_MAX_PARTS];
    size_t at;
    for (i = 0; i < d->nparts; i++) order[i] = i;
    for (i = 1; i < d->nparts; i++) for (j = i; j > 0 && d->part[order[j]].start < d->part[order[j - 1]].start; j--) { k = order[j]; order[j] = order[j - 1]; order[j - 1] = k; }
    at = (size_t)snprintf(out, n, "disk=%d bus=%s size=%llu guid=%s", d->index, wd_bus_name(d->bus), d->size, d->guid[0] ? d->guid : "none");
    for (i = 0; i < d->nparts && at < n; i++)
        at += (size_t)snprintf(out + at, n - at, " part=%d:%llu:%llu", i + 1, d->part[order[i]].start, d->part[order[i]].size);
}

#endif
