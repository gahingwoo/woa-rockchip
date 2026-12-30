/*
 * woadisk.c - the disks of an RK3588 board, for deploy-rk3588.cmd in WinPE:
 * which of them Windows may go on, where a firmware lies on them, and the
 * partitions for Windows next to it.
 *
 *   woadisk list    [/usb] [/not X:]...        every disk, for people
 *   woadisk find <nvme|sd|emmc|usb> [...]      the number of the one such disk
 *   woadisk check <n> [/usb] [/not X:]...      id=, fw=, name= of disk n; exit 1
 *                                              with the reason when it is refused
 *   woadisk prepare <n> <id> [...]             ERASES disk n, except a firmware;
 *                                              S: and W: are the new partitions
 *   woadisk finish <n>                         makes S: an EFI system partition
 *
 * /not X:  the disk of volume X: is no target (the installer's stick)
 * /usb     USB drives are targets
 * /virtual virtual disks are targets (the tests)
 *
 * Why not diskpart alone: its "clean" clears the first MiB, where the loader
 * of the board's firmware lies, it does not show what is on a disk that has
 * no partition table Windows accepts (a firmware image written with dd), and
 * it does not make partitions of these types on removable media (SD cards).
 *
 * prepare reads the first 16 MiB before it writes anything, and once more
 * afterwards. When a firmware is there and one byte of it differs, it
 * writes the old bytes back and says so.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <windows.h>
#include <winioctl.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include "fwlayout.h"

#define MAX_DISKS   32
#define MIN_BYTES   28000000000ull      /* 32 GB parts have 31.2 GB */
#define MAX_VOLUMES 32

typedef struct {
    DWORD    Number;
    int      Present, Removable, ReadOnly;
    STORAGE_BUS_TYPE Bus;
    uint64_t Bytes;
    DWORD    Sector;
    char     Name[64];
    uint32_t Id;
    const char *Refused;                /* NULL: a target */
    FW_PLAN  Plan;
} DISK;

static int OptUsb, OptVirtual;
static DWORD NotDisk[26];
static unsigned NotCount;

/* The firmware's own partition in the released images, for a disk that has
 * the firmware and no partition table: type "Linux filesystem", "uboot". */
static const GUID TypeLinux = { 0x0FC63DAF, 0x8483, 0x4772, { 0x8E, 0x79, 0x3D, 0x69, 0xD8, 0x47, 0x7D, 0xE4 } };
static const GUID TypeBasic = { 0xEBD0A0A2, 0xB9E5, 0x4433, { 0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7 } };
static const GUID TypeMsr = { 0xE3C9E316, 0x0B5C, 0x4DB8, { 0x81, 0x7D, 0xF9, 0x2D, 0xF0, 0x02, 0x15, 0xAE } };
static const GUID TypeEsp = { 0xC12A7328, 0xF81F, 0x11D2, { 0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B } };

static int Fail(const char *what)
{
    printf("%s (error %lu).\n", what, GetLastError());
    return 1;
}

static HANDLE OpenDisk(DWORD n, DWORD access)
{
    wchar_t path[64];
    swprintf(path, 64, L"\\\\.\\PhysicalDrive%lu", n);
    return CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
}

static int Io(HANDLE h, uint64_t offset, void *buf, DWORD bytes, int write)
{
    LARGE_INTEGER o;
    DWORD got = 0;
    BOOL good;

    o.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(h, o, NULL, FILE_BEGIN)) {
        return 0;
    }
    good = write ? WriteFile(h, buf, bytes, &got, NULL) : ReadFile(h, buf, bytes, &got, NULL);
    return good && got == bytes;
}

/* In pieces of 1 MiB: some storage drivers take no more at once. */
static int IoAll(HANDLE h, uint64_t offset, uint8_t *buf, uint64_t bytes, int write)
{
    uint64_t at;
    for (at = 0; at < bytes; at += MIB) {
        uint64_t n = bytes - at < MIB ? bytes - at : MIB;
        if (!Io(h, offset + at, buf + at, (DWORD)n, write)) {
            return 0;
        }
    }
    return 1;
}

/* The disk volume X: lies on, or MAXDWORD. */
static DWORD DiskOfVolume(HANDLE h, DWORD *partition)
{
    STORAGE_DEVICE_NUMBER s;
    DWORD got;
    if (h == INVALID_HANDLE_VALUE ||
        !DeviceIoControl(h, IOCTL_STORAGE_GET_DEVICE_NUMBER, NULL, 0, &s, sizeof(s), &got, NULL) ||
        s.DeviceType != FILE_DEVICE_DISK) {
        return MAXDWORD;
    }
    if (partition != NULL) {
        *partition = s.PartitionNumber;
    }
    return s.DeviceNumber;
}

static void NotTheDiskOf(wchar_t letter)
{
    wchar_t path[] = L"\\\\.\\X:";
    HANDLE h;
    DWORD n;

    path[4] = letter;
    h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    n = DiskOfVolume(h, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
    }
    if (n != MAXDWORD && NotCount < 26) {
        NotDisk[NotCount++] = n;
    }
}

static const char *BusName(STORAGE_BUS_TYPE b)
{
    switch (b) {
    case BusTypeMmc:  return "eMMC";
    case BusTypeSd:   return "SD card";
    case BusTypeNvme: return "NVMe";
    case BusTypeUsb:  return "USB";
    case BusTypeSata:
    case BusTypeAta:
    case BusTypeRAID: return "SATA";
    case BusTypeVirtual:
    case BusTypeFileBackedVirtual: return "virtual";
    default:          return "other";
    }
}

/* cmd.exe prints the name: nothing in it that means something there. */
static void AddName(char *to, size_t max, const char *from)
{
    size_t n = strlen(to);
    if (n > 0 && n + 1 < max) {
        to[n++] = ' ';
    }
    for (; *from != 0 && n + 1 < max; from++) {
        char c = *from;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            c == '-' || c == '_' || c == '.') {
            to[n++] = c;
        } else if (n > 0 && to[n - 1] != ' ') {
            to[n++] = ' ';
        }
    }
    while (n > 0 && to[n - 1] == ' ') {
        n--;
    }
    to[n] = 0;
}

static void Describe(HANDLE h, DISK *d)
{
    STORAGE_PROPERTY_QUERY q;
    DWORD got = 0;
    union {
        STORAGE_DEVICE_DESCRIPTOR D;
        char Raw[1024];
    } u;
    char serial[128] = "";

    memset(&q, 0, sizeof(q));
    memset(&u, 0, sizeof(u));
    q.PropertyId = StorageDeviceProperty;
    q.QueryType = PropertyStandardQuery;
    d->Bus = BusTypeUnknown;
    if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof(q), &u, sizeof(u) - 1, &got, NULL)) {
        d->Bus = u.D.BusType;
        d->Removable = u.D.RemovableMedia != 0;
        if (u.D.VendorIdOffset != 0 && u.D.VendorIdOffset < got) {
            AddName(d->Name, sizeof(d->Name), u.Raw + u.D.VendorIdOffset);
        }
        if (u.D.ProductIdOffset != 0 && u.D.ProductIdOffset < got) {
            AddName(d->Name, sizeof(d->Name), u.Raw + u.D.ProductIdOffset);
        }
        if (u.D.SerialNumberOffset != 0 && u.D.SerialNumberOffset < got) {
            AddName(serial, sizeof(serial), u.Raw + u.D.SerialNumberOffset);
        }
    }
    if (d->Name[0] == 0) {
        strcpy(d->Name, "no name");
    }
    /* Which disk this is, so that prepare erases the one that was confirmed. */
    d->Id = FwCrc32((const uint8_t *)d->Name, strlen(d->Name)) ^ FwCrc32((const uint8_t *)serial, strlen(serial)) * 31u ^
            (uint32_t)d->Bytes ^ (uint32_t)(d->Bytes >> 32) * 7u ^ ((uint32_t)d->Bus << 24);
}

/* Reads the disk's partition table: the first, or the second when that is damaged. */
static int ReadTable(HANDLE h, const DISK *d, const uint8_t *head, GPT_ENTRY *e)
{
    uint8_t *buf;
    uint64_t lastLba = d->Bytes / d->Sector - 1;
    uint32_t sectors = (GPT_ENTRIES * GPT_ENTRY_SIZE + d->Sector - 1) / d->Sector;
    DWORD bytes = (sectors + 1) * d->Sector;
    int n = FwReadGpt(head + d->Sector, head + 2 * (size_t)d->Sector, 1, e, GPT_ENTRIES);

    if (n >= 0) {
        return n;
    }
    buf = (uint8_t *)malloc(bytes);
    if (buf != NULL && Io(h, (lastLba - sectors) * d->Sector, buf, bytes, 0)) {
        n = FwReadGpt(buf + (size_t)sectors * d->Sector, buf, lastLba, e, GPT_ENTRIES);
    }
    free(buf);
    return n;
}

/* Everything there is to know of disk n. head, when given, gets its first 16 MiB. */
static void Look(DWORD n, DISK *d, uint8_t *head)
{
    static GPT_ENTRY e[GPT_ENTRIES];
    static uint8_t own[FW_KEEP];
    HANDLE h = OpenDisk(n, GENERIC_READ);
    DISK_GEOMETRY_EX g;
    GET_LENGTH_INFORMATION len;
    DWORD got;
    unsigned i;
    int count;
    const char *why;

    memset(d, 0, sizeof(*d));
    d->Number = n;
    if (h == INVALID_HANDLE_VALUE) {
        return;
    }
    d->Present = 1;
    if (head == NULL) {
        head = own;
    }
    if (!DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_GEOMETRY_EX, NULL, 0, &g, sizeof(g), &got, NULL) ||
        !DeviceIoControl(h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &len, sizeof(len), &got, NULL)) {
        Describe(h, d);
        d->Refused = "no card or disk in it, or it cannot be read";
        CloseHandle(h);
        return;
    }
    d->Bytes = (uint64_t)len.Length.QuadPart;
    d->Sector = g.Geometry.BytesPerSector;
    Describe(h, d);
    d->ReadOnly = !DeviceIoControl(h, IOCTL_DISK_IS_WRITABLE, NULL, 0, NULL, 0, &got, NULL) &&
                  GetLastError() == ERROR_WRITE_PROTECT;
    for (i = 0; i < NotCount; i++) {
        if (NotDisk[i] == n) {
            d->Refused = "the installer, the Windows image or the running Windows is on it";
        }
    }
    if (d->Refused == NULL) {
        switch (d->Bus) {
        case BusTypeMmc:
        case BusTypeSd:
        case BusTypeNvme:
            break;
        case BusTypeUsb:
            d->Refused = OptUsb ? NULL : "Windows is not installed on USB drives";
            break;
        case BusTypeSata:
        case BusTypeAta:
        case BusTypeRAID:
            d->Refused = "the SATA driver of Windows does not work on the RK3588";
            break;
        case BusTypeVirtual:
        case BusTypeFileBackedVirtual:
            d->Refused = OptVirtual ? NULL : "a virtual disk";
            break;
        default:
            d->Refused = "not a kind of disk this installer knows";
            break;
        }
    }
    if (d->Refused == NULL && d->ReadOnly) {
        d->Refused = "write protected";
    }
    if (d->Bytes < 2 * FW_KEEP || (d->Sector != 512 && d->Sector != 4096)) {
        if (d->Refused == NULL) {
            d->Refused = "too small for Windows";
        }
    } else if (!IoAll(h, 0, head, FW_KEEP, 0)) {
        if (d->Refused == NULL) {
            d->Refused = "its first 16 MiB cannot be read";
        }
        d->Plan.Fw = FwUnclear;
    } else {
        /* The partition table has the disk's own GUID: two disks of one model differ. */
        d->Id ^= FwCrc32(head, 34 * 512);
        count = ReadTable(h, d, head, e);
        why = FwPlan(head, d->Bytes, d->Sector, MIN_BYTES, e, count, &d->Plan);
        if (d->Refused == NULL) {
            d->Refused = why;
        }
    }
    CloseHandle(h);
}

static const char *FwText(FW_KIND k)
{
    switch (k) {
    case FwUefi:    return "the UEFI firmware";
    case FwLoader:  return "another boot loader";
    case FwUnclear: return "parts of a firmware";
    default:        return "no firmware";
    }
}

static void PrintDisk(const DISK *d)
{
    printf("  %lu   %-8s %5llu GB   %s\n", d->Number, BusName(d->Bus),
           (unsigned long long)(d->Bytes / 1000000000ull), d->Name);
    if (d->Refused != NULL) {
        printf("               cannot be used: %s\n", d->Refused);
    } else if (d->Plan.Fw == FwUefi) {
        printf("               holds the UEFI firmware, which stays\n");
    } else if (d->Plan.Fw == FwLoader) {
        printf("               holds another boot loader, which goes\n");
    }
}

static int List(void)
{
    DISK d;
    DWORD n;
    int targets = 0;

    for (n = 0; n < MAX_DISKS; n++) {
        Look(n, &d, NULL);
        if (d.Present) {
            PrintDisk(&d);
            targets += d.Refused == NULL;
        }
    }
    return targets > 0 ? 0 : 1;
}

static int Find(const wchar_t *what)
{
    DISK d;
    DWORD n, found = 0;
    int count = 0;

    for (n = 0; n < MAX_DISKS; n++) {
        Look(n, &d, NULL);
        if (!d.Present || d.Refused != NULL) {
            continue;
        }
        if ((_wcsicmp(what, L"nvme") == 0 && d.Bus == BusTypeNvme) ||
            (_wcsicmp(what, L"sd") == 0 && d.Bus == BusTypeSd) ||
            (_wcsicmp(what, L"emmc") == 0 && d.Bus == BusTypeMmc) ||
            (_wcsicmp(what, L"usb") == 0 && d.Bus == BusTypeUsb) ||
            (_wcsicmp(what, L"virtual") == 0 && strcmp(BusName(d.Bus), "virtual") == 0)) {
            found = n;
            count++;
        }
    }
    if (count != 1) {
        return 1;
    }
    printf("%lu\n", found);
    return 0;
}

static int Check(DWORD n)
{
    DISK d;
    Look(n, &d, NULL);
    if (!d.Present) {
        printf("There is no disk %lu.\n", n);
        return 1;
    }
    if (d.Refused != NULL) {
        printf("Disk %lu cannot be used: %s.\n", n, d.Refused);
        return 1;
    }
    printf("id=%08x\n", d.Id);
    printf("bus=%s\n", BusName(d.Bus));
    printf("fw=%s\n", d.Plan.Fw == FwUefi ? "uefi" : d.Plan.Fw == FwLoader ? "loader" : "none");
    printf("name=%s, %llu GB, %s, %s\n", BusName(d.Bus), (unsigned long long)(d.Bytes / 1000000000ull),
           d.Name, FwText(d.Plan.Fw));
    return 0;
}

/* Lets go of every volume of the disk; the handles stay open until the new table is in. */
static unsigned TakeVolumes(DWORD disk, HANDLE *held)
{
    wchar_t name[MAX_PATH];
    HANDLE f = FindFirstVolumeW(name, MAX_PATH);
    unsigned n = 0;
    DWORD got;

    if (f == INVALID_HANDLE_VALUE) {
        return 0;
    }
    do {
        size_t len = wcslen(name);
        HANDLE v;
        int t;
        if (len == 0 || n == MAX_VOLUMES) {
            continue;
        }
        name[len - 1] = 0;      /* the volume, not its root folder */
        v = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (DiskOfVolume(v, NULL) != disk) {
            if (v != INVALID_HANDLE_VALUE) {
                CloseHandle(v);
            }
            continue;
        }
        for (t = 0; t < 10; t++) {
            if (DeviceIoControl(v, FSCTL_LOCK_VOLUME, NULL, 0, NULL, 0, &got, NULL)) {
                break;
            }
            Sleep(200);
        }
        DeviceIoControl(v, FSCTL_DISMOUNT_VOLUME, NULL, 0, NULL, 0, &got, NULL);
        held[n++] = v;
    } while (FindNextVolumeW(f, name, MAX_PATH));
    FindVolumeClose(f);
    return n;
}

static void Guid(GUID *g, const uint8_t *p)
{
    memcpy(g, p, sizeof(*g));   /* a GPT stores them as Windows does */
}

static void NewPart(PARTITION_INFORMATION_EX *p, DWORD number, const GUID *type, uint64_t offset, uint64_t bytes, const wchar_t *name)
{
    p->PartitionStyle = PARTITION_STYLE_GPT;
    p->PartitionNumber = number;
    p->RewritePartition = TRUE;
    p->StartingOffset.QuadPart = (LONGLONG)offset;
    p->PartitionLength.QuadPart = (LONGLONG)bytes;
    p->Gpt.PartitionType = *type;
    (void)CoCreateGuid(&p->Gpt.PartitionId);
    wcsncpy(p->Gpt.Name, name, 35);
}

static int SameLayout(HANDLE h, const DRIVE_LAYOUT_INFORMATION_EX *want)
{
    static uint8_t buf[sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 160 * sizeof(PARTITION_INFORMATION_EX)];
    const DRIVE_LAYOUT_INFORMATION_EX *is = (const DRIVE_LAYOUT_INFORMATION_EX *)buf;
    DWORD got, i, k, used = 0;

    if (!DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, buf, sizeof(buf), &got, NULL) ||
        is->PartitionStyle != PARTITION_STYLE_GPT) {
        return 0;
    }
    for (i = 0; i < is->PartitionCount; i++) {
        used += is->PartitionEntry[i].PartitionLength.QuadPart != 0;
    }
    for (k = 0; k < want->PartitionCount; k++) {
        const PARTITION_INFORMATION_EX *w = &want->PartitionEntry[k];
        for (i = 0; i < is->PartitionCount; i++) {
            const PARTITION_INFORMATION_EX *p = &is->PartitionEntry[i];
            if (p->StartingOffset.QuadPart == w->StartingOffset.QuadPart &&
                p->PartitionLength.QuadPart == w->PartitionLength.QuadPart &&
                IsEqualGUID(&p->Gpt.PartitionType, &w->Gpt.PartitionType)) {
                break;
            }
        }
        if (i == is->PartitionCount) {
            return 0;
        }
    }
    return used == want->PartitionCount;
}

/* Gives the volume of the disk that starts at offset the letter. */
static int Letter(DWORD disk, uint64_t offset, const wchar_t *root)
{
    int t;
    for (t = 0; t < 60; t++) {
        wchar_t name[MAX_PATH];
        HANDLE f = FindFirstVolumeW(name, MAX_PATH);
        int more = f != INVALID_HANDLE_VALUE;
        while (more) {
            size_t len = wcslen(name);
            PARTITION_INFORMATION_EX p;
            DWORD got;
            HANDLE v;
            int hit;
            name[len - 1] = 0;
            v = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
            hit = DiskOfVolume(v, NULL) == disk &&
                  DeviceIoControl(v, IOCTL_DISK_GET_PARTITION_INFO_EX, NULL, 0, &p, sizeof(p), &got, NULL) &&
                  (uint64_t)p.StartingOffset.QuadPart == offset;
            if (v != INVALID_HANDLE_VALUE) {
                CloseHandle(v);
            }
            name[len - 1] = L'\\';
            if (hit) {
                wchar_t old[MAX_PATH] = L"";
                DWORD chars = 0;
                FindVolumeClose(f);
                /* Windows may have given it another letter already. */
                if (GetVolumePathNamesForVolumeNameW(name, old, MAX_PATH - 1, &chars) && old[0] != 0) {
                    if (_wcsicmp(old, root) == 0) {
                        return 1;
                    }
                    DeleteVolumeMountPointW(old);
                }
                return SetVolumeMountPointW(root, name) != 0;
            }
            more = FindNextVolumeW(f, name, MAX_PATH);
        }
        if (f != INVALID_HANDLE_VALUE) {
            FindVolumeClose(f);
        }
        Sleep(500);
    }
    return 0;
}

static int Prepare(DWORD n, uint32_t id)
{
    static uint8_t before[FW_KEEP], after[FW_KEEP];
    static uint8_t raw[sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 16 * sizeof(PARTITION_INFORMATION_EX)];
    DRIVE_LAYOUT_INFORMATION_EX *l = (DRIVE_LAYOUT_INFORMATION_EX *)raw;
    CREATE_DISK c;
    HANDLE held[MAX_VOLUMES], h;
    unsigned nheld, i;
    DISK d;
    DWORD got, k = 0;
    uint64_t table;     /* the bytes the partition table takes */
    int good;

    if (GetLogicalDrives() & ((1u << (L'S' - L'A')) | (1u << (L'W' - L'A')))) {
        printf("S: or W: is in use.\n");
        return 1;
    }
    Look(n, &d, before);
    if (!d.Present || d.Refused != NULL) {
        printf("Disk %lu cannot be used: %s.\n", n, d.Present ? d.Refused : "it is not there");
        return 1;
    }
    if (d.Id != id) {
        printf("Disk %lu is not the disk that was chosen.\n", n);
        return 1;
    }

    memset(&c, 0, sizeof(c));
    c.PartitionStyle = PARTITION_STYLE_GPT;
    c.Gpt.MaxPartitionCount = GPT_ENTRIES;
    (void)CoCreateGuid(&c.Gpt.DiskId);
    memset(raw, 0, sizeof(raw));
    l->PartitionStyle = PARTITION_STYLE_GPT;
    l->Gpt.DiskId = c.Gpt.DiskId;
    l->Gpt.MaxPartitionCount = GPT_ENTRIES;
    table = 2ull * d.Sector + GPT_ENTRIES * GPT_ENTRY_SIZE;
    l->Gpt.StartingUsableOffset.QuadPart = (LONGLONG)table;
    l->Gpt.UsableLength.QuadPart = (LONGLONG)(d.Bytes - table - GPT_ENTRIES * GPT_ENTRY_SIZE - d.Sector);
    for (i = 0; i < d.Plan.Kept; i++) {
        const GPT_ENTRY *e = &d.Plan.Keep[i];
        PARTITION_INFORMATION_EX *p = &l->PartitionEntry[k];
        GUID type;
        Guid(&type, e->Type);
        NewPart(p, ++k, &type, e->First * 512, (e->Last - e->First + 1) * 512, L"");
        Guid(&p->Gpt.PartitionId, e->Id);
        p->Gpt.Attributes = e->Attr;
        memcpy(p->Gpt.Name, e->Name, sizeof(p->Gpt.Name));
    }
    if (d.Plan.Fw == FwUefi && d.Plan.Kept == 0) {
        NewPart(&l->PartitionEntry[k], k + 1, &TypeLinux, FW_FIT, FW_KEEP - FW_FIT, L"uboot");
        k++;
    }
    /* The system partition is a plain one until finish: Windows gives an EFI
     * system partition on removable media no letter. */
    NewPart(&l->PartitionEntry[k], k + 1, &TypeBasic, d.Plan.EspOffset, d.Plan.EspBytes, L"EFI system partition");
    k++;
    NewPart(&l->PartitionEntry[k], k + 1, &TypeMsr, d.Plan.MsrOffset, MSR_BYTES, L"Microsoft reserved partition");
    k++;
    NewPart(&l->PartitionEntry[k], k + 1, &TypeBasic, d.Plan.WinOffset, d.Plan.WinBytes, L"Windows");
    k++;
    l->PartitionCount = k;

    h = OpenDisk(n, GENERIC_READ | GENERIC_WRITE);
    if (h == INVALID_HANDLE_VALUE) {
        return Fail("The disk cannot be opened for writing");
    }
    nheld = TakeVolumes(n, held);
    good = DeviceIoControl(h, IOCTL_DISK_CREATE_DISK, &c, sizeof(c), NULL, 0, &got, NULL) &&
           DeviceIoControl(h, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &got, NULL);
    if (!good) {
        Fail("The partition table cannot be written");
    }
    for (i = 0; i < nheld; i++) {
        CloseHandle(held[i]);
    }
    /* No partition is there now, so Windows lets this program write anywhere. */
    if (good && d.Plan.Fw != FwUefi) {
        memset(after, 0, sizeof(after));
        good = IoAll(h, FW_IDBLOCK, after, FW_KEEP - FW_IDBLOCK, 1);
        if (!good) {
            Fail("The first 16 MiB cannot be cleared");
        }
    }
    if (good) {
        good = DeviceIoControl(h, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, l,
                               (DWORD)(FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry) + k * sizeof(PARTITION_INFORMATION_EX)),
                               NULL, 0, &got, NULL) &&
               DeviceIoControl(h, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &got, NULL);
        if (!good) {
            Fail("The partitions cannot be made");
        }
    }
    /* From behind the table on, the firmware is byte for byte what it was. */
    if (d.Plan.Fw == FwUefi) {
        int read = IoAll(h, 0, after, FW_KEEP, 0);
        if (!read || memcmp(before + table, after + table, (size_t)(FW_END - table)) != 0) {
            int back = IoAll(h, FW_IDBLOCK, before + FW_IDBLOCK, FW_END - FW_IDBLOCK, 1) &&
                       IoAll(h, 0, after, FW_KEEP, 0) &&
                       memcmp(before + FW_IDBLOCK, after + FW_IDBLOCK, (size_t)(FW_END - FW_IDBLOCK)) == 0;
            printf("The firmware on disk %lu had changed. %s\n", n,
                   back ? "It was written back and is as it was."
                        : "WRITING IT BACK FAILED: write your firmware image again before you switch the board off.");
            good = 0;
        }
    }
    if (good && !SameLayout(h, l)) {
        printf("Windows does not show the new partitions.\n");
        good = 0;
    }
    CloseHandle(h);
    if (!good) {
        return 1;
    }
    if (!Letter(n, d.Plan.EspOffset, L"S:\\") || !Letter(n, d.Plan.WinOffset, L"W:\\")) {
        return Fail("The new partitions got no drive letter");
    }
    printf("Disk %lu: %s, new partitions S: and W:.\n", n,
           d.Plan.Fw == FwUefi ? "the firmware is unchanged" : "empty");
    return 0;
}

static int Finish(DWORD n)
{
    static uint8_t buf[sizeof(DRIVE_LAYOUT_INFORMATION_EX) + 160 * sizeof(PARTITION_INFORMATION_EX)];
    DRIVE_LAYOUT_INFORMATION_EX *l = (DRIVE_LAYOUT_INFORMATION_EX *)buf;
    HANDLE h, v;
    DWORD got, i;
    PARTITION_INFORMATION_EX s;

    v = CreateFileW(L"\\\\.\\S:", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (DiskOfVolume(v, NULL) != n ||
        !DeviceIoControl(v, IOCTL_DISK_GET_PARTITION_INFO_EX, NULL, 0, &s, sizeof(s), &got, NULL)) {
        return Fail("S: is not on this disk");
    }
    FlushFileBuffers(v);
    CloseHandle(v);
    h = OpenDisk(n, GENERIC_READ | GENERIC_WRITE);
    if (h == INVALID_HANDLE_VALUE ||
        !DeviceIoControl(h, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, buf, sizeof(buf), &got, NULL)) {
        return Fail("The partition table cannot be read");
    }
    for (i = 0; i < l->PartitionCount; i++) {
        PARTITION_INFORMATION_EX *p = &l->PartitionEntry[i];
        if (p->StartingOffset.QuadPart == s.StartingOffset.QuadPart && p->PartitionLength.QuadPart != 0) {
            p->Gpt.PartitionType = TypeEsp;
            p->RewritePartition = TRUE;
        }
    }
    if (!DeviceIoControl(h, IOCTL_DISK_SET_DRIVE_LAYOUT_EX, l,
                         (DWORD)(FIELD_OFFSET(DRIVE_LAYOUT_INFORMATION_EX, PartitionEntry) + l->PartitionCount * sizeof(PARTITION_INFORMATION_EX)),
                         NULL, 0, &got, NULL)) {
        return Fail("The system partition's type cannot be set");
    }
    DeviceIoControl(h, IOCTL_DISK_UPDATE_PROPERTIES, NULL, 0, NULL, 0, &got, NULL);
    FlushFileBuffers(h);
    CloseHandle(h);
    return 0;
}

int wmain(int argc, wchar_t **argv)
{
    const wchar_t *arg[3] = { NULL, NULL, NULL };
    wchar_t sys[8];
    int i, n = 0;
    DWORD disk = MAXDWORD;

    for (i = 1; i < argc; i++) {
        if (_wcsicmp(argv[i], L"/usb") == 0) {
            OptUsb = 1;
        } else if (_wcsicmp(argv[i], L"/virtual") == 0) {
            OptVirtual = 1;
        } else if (_wcsicmp(argv[i], L"/not") == 0 && i + 1 < argc) {
            NotTheDiskOf(argv[++i][0]);
        } else if (n < 3) {
            arg[n++] = argv[i];
        } else {
            n = 4;
            break;
        }
    }
    /* Never the disk of the Windows this runs in; WinPE's X: is no disk. */
    if (GetEnvironmentVariableW(L"SystemDrive", sys, 8) == 2) {
        NotTheDiskOf(sys[0]);
    }
    if (n >= 2 && arg[1][0] >= L'0' && arg[1][0] <= L'9' && wcsspn(arg[1], L"0123456789") == wcslen(arg[1]) &&
        wcslen(arg[1]) < 3) {
        disk = wcstoul(arg[1], NULL, 10);
    }
    if (n == 1 && _wcsicmp(arg[0], L"list") == 0) {
        return List();
    }
    if (n == 2 && _wcsicmp(arg[0], L"find") == 0) {
        return Find(arg[1]);
    }
    if (n == 2 && _wcsicmp(arg[0], L"check") == 0) {
        if (disk == MAXDWORD) {
            printf("That is no disk number.\n");
            return 1;
        }
        return Check(disk);
    }
    if (n == 3 && _wcsicmp(arg[0], L"prepare") == 0 && disk != MAXDWORD) {
        return Prepare(disk, wcstoul(arg[2], NULL, 16));
    }
    if (n == 2 && _wcsicmp(arg[0], L"finish") == 0 && disk != MAXDWORD) {
        return Finish(disk);
    }
    printf("woadisk list | find <nvme|sd|emmc|usb> | check <n> | prepare <n> <id> | finish <n>  [/usb] [/not X:]\n");
    return 2;
}
