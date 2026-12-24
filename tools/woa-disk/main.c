/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * woa-disk.exe (Windows on ARM64, also in Windows PE; static C runtime).
 *
 *   woa-disk [all] [bus=sd|nvme|usb] [min=<bytes>] [p1=<start>:<size>] [guid=<GUID>] [not=<N>]
 *
 * Prints one line for each disk that fits (with "all": for every disk):
 *   disk=N bus=sd|nvme|usb|other size=<bytes> guid=<GUID|none> part=<n>:<start bytes>:<size bytes> ...
 * Exit code: 0 exactly one disk fits, 1 none, 2 more than one, 3 the command
 * line or a disk could not be read. A script takes a disk only on 0.
 *
 * eMMC and SD card both are bus=sd. The numbers come from the storage
 * drivers (IOCTL_STORAGE_QUERY_PROPERTY, IOCTL_DISK_GET_LENGTH_INFO,
 * IOCTL_DISK_GET_DRIVE_LAYOUT_EX), so the language of Windows plays no part.
 */
#include <windows.h>
#include <winioctl.h>
#include "pick.h"

static int bus_of(HANDLE h)
{
    STORAGE_PROPERTY_QUERY q;
    union { STORAGE_DEVICE_DESCRIPTOR d; BYTE raw[1024]; } u;
    DWORD got = 0;
    memset(&q, 0, sizeof(q));
    q.PropertyId = StorageDeviceProperty;
    q.QueryType = PropertyStandardQuery;
    if (!DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), &u, sizeof(u), &got, NULL) || got < sizeof(STORAGE_DEVICE_DESCRIPTOR))
        return WD_BUS_OTHER;
    switch (u.d.BusType) {
    case BusTypeSd: case BusTypeMmc: return WD_BUS_SD;
    case BusTypeNvme: return WD_BUS_NVME;
    case BusTypeUsb: return WD_BUS_USB;
    default: return WD_BUS_OTHER;
    }
}

/* 1 read, 0 no such disk, -1 a disk that is there and cannot be read. */
static int read_disk(int n, struct wd_disk *d)
{
    static BYTE buf[sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 128 * sizeof(PARTITION_INFORMATION_EX)];
    DRIVE_LAYOUT_INFORMATION_EX *l = (DRIVE_LAYOUT_INFORMATION_EX *)buf;
    GET_LENGTH_INFORMATION len;
    WCHAR path[40];
    HANDLE h;
    DWORD got = 0, i;

    memset(d, 0, sizeof(*d));
    d->index = n;
    wsprintfW(path, L"\\\\.\\PhysicalDrive%d", n);
    h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : -1;
    d->bus = bus_of(h);
    if (!DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &len, sizeof(len), &got, NULL)) { CloseHandle(h); return -1; }
    d->size = (unsigned long long)len.Length.QuadPart;
    /* A disk without a partition table is a disk without partitions, not an error. */
    if (DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, buf, sizeof(buf), &got, NULL)) {
        if (l->PartitionStyle == PARTITION_STYLE_GPT) {
            const GUID *g = &l->Gpt.DiskId;
            snprintf(d->guid, sizeof(d->guid), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", (unsigned long)g->Data1, g->Data2, g->Data3,
                     g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
        } else if (l->PartitionStyle == PARTITION_STYLE_MBR) {
            snprintf(d->guid, sizeof(d->guid), "%08lx", (unsigned long)l->Mbr.Signature);
        }
        for (i = 0; i < l->PartitionCount && d->nparts < WD_MAX_PARTS; i++) {
            const PARTITION_INFORMATION_EX *p = &l->PartitionEntry[i];
            if (p->PartitionLength.QuadPart == 0) continue;
            if (l->PartitionStyle == PARTITION_STYLE_MBR && p->Mbr.PartitionType == PARTITION_ENTRY_UNUSED) continue;
            d->part[d->nparts].start = (unsigned long long)p->StartingOffset.QuadPart;
            d->part[d->nparts].size = (unsigned long long)p->PartitionLength.QuadPart;
            d->nparts++;
        }
    }
    CloseHandle(h);
    return 1;
}

int main(int argc, char **argv)
{
    static struct wd_disk disks[WD_MAX_DISKS];
    struct wd_filter f;
    char line[4096];
    int n = 0, i, which = -1, hits, unread = 0;

    if (!wd_parse(argc, argv, &f)) {
        fprintf(stderr, "woa-disk [all] [bus=sd|nvme|usb] [min=<bytes>] [p1=<start>:<size>] [guid=<GUID>] [not=<N>]\n");
        return 3;
    }
    for (i = 0; i < WD_MAX_DISKS; i++) {
        int r = read_disk(i, &disks[n]);
        if (r > 0) n++;
        else if (r < 0) { fprintf(stderr, "disk=%d error=%lu\n", i, (unsigned long)GetLastError()); unread++; }
    }
    hits = wd_pick(disks, n, &f, &which);
    for (i = 0; i < n; i++) {
        if (!f.all && !wd_fits(&disks[i], &f)) continue;
        wd_line(line, sizeof(line), &disks[i]);
        puts(line);
    }
    /* A disk that could not be read might have fitted as well: no choice then. */
    if (unread) return 3;
    return wd_exit(hits);
}
