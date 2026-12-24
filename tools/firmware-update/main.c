/*
 * rockchip-firmware-update: writes a new UEFI firmware to the eMMC of the board
 * it runs on. The scripts beside it download the files; everything that decides
 * or writes is in here and in fwcore.c, the same for Windows and Linux.
 *
 *   rockchip-firmware-update --identify
 *   rockchip-firmware-update --pick releases.json
 *   rockchip-firmware-update --file IMAGE --sums SHA256SUMS.txt [--asset FILE.gz]
 *                            [--features FEATURES.json] [--backup FILE] [--check] [--yes]
 *
 * Exit code: 0 done or nothing to do, 1 refused or failed with nothing written,
 * 2 wrong use, 3 stopped while writing (run it again), 4 the user said no.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef _WIN32
#define _GNU_SOURCE
#endif
#include "fwcore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#include <io.h>
#include <malloc.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <linux/fs.h>
#endif

static int zh;
#define T(en, cn) (zh ? (cn) : (en))
#define say(...) do { printf(__VA_ARGS__); putchar('\n'); fflush(stdout); } while (0)

#define MAX_IO 128u     /* sectors, as in fwcore.c */

/* ------------------------------------------------------- the operating system */

typedef struct {
#ifdef _WIN32
    HANDLE h;
#else
    int fd;
#endif
    uint8_t *bounce;    /* unbuffered I/O wants aligned memory */
    unsigned writes;
} raw;

static char err[256];   /* what the system said */

#ifdef _WIN32
static void os_error(void)
{
    WCHAR w[200] = L"";
    DWORD e = GetLastError();
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, e, 0, w, 200, NULL);
    w[wcscspn(w, L"\r\n")] = 0;
    int n = snprintf(err, sizeof err, "%lu ", e);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, err + n, (int)sizeof err - n, NULL, NULL);
    err[sizeof err - 1] = 0;
}
static WCHAR *wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    WCHAR *w = malloc((size_t)n * sizeof *w);
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}
static FILE *open_file(const char *path, const char *mode)
{
    WCHAR *p = wide(path), m[8];
    FILE *f = NULL;
    MultiByteToWideChar(CP_UTF8, 0, mode, -1, m, 8);
    if (p) f = _wfopen(p, m);
    free(p);
    return f;
}
static int file_flush(FILE *f) { return fflush(f) || !FlushFileBuffers((HANDLE)_get_osfhandle(_fileno(f))); }
#else
static void os_error(void) { snprintf(err, sizeof err, "%s", strerror(errno)); }
static FILE *open_file(const char *path, const char *mode)
{
    if (*mode != 'w') return fopen(path, mode);
    /* the copy holds the UEFI settings: for its owner only */
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    return fd < 0 ? NULL : fdopen(fd, mode);
}
static int file_flush(FILE *f) { return fflush(f) || fsync(fileno(f)); }
#endif

static int raw_io(raw *r, uint64_t lba, uint32_t n, int write)
{
#ifdef _WIN32
    LARGE_INTEGER at;
    DWORD done = 0;
    at.QuadPart = (LONGLONG)(lba * SEC);
    if (!SetFilePointerEx(r->h, at, NULL, FILE_BEGIN)
        || !(write ? WriteFile(r->h, r->bounce, n * SEC, &done, NULL) : ReadFile(r->h, r->bounce, n * SEC, &done, NULL))) {
        os_error();
        return -1;
    }
    if (done != n * SEC) { snprintf(err, sizeof err, "short"); return -1; }
#else
    size_t left = (size_t)n * SEC, at = 0;
    while (left) {
        ssize_t k = write ? pwrite(r->fd, r->bounce + at, left, (off_t)(lba * SEC + at)) : pread(r->fd, r->bounce + at, left, (off_t)(lba * SEC + at));
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0 || k % SEC) { if (k < 0) os_error(); else snprintf(err, sizeof err, "short"); return -1; }
        at += (size_t)k;
        left -= (size_t)k;
    }
#endif
    return 0;
}

static int raw_read(disk *d, uint64_t lba, void *buf, uint32_t n)
{
    raw *r = d->priv;
    if (n > MAX_IO || lba + n > d->sectors || raw_io(r, lba, n, 0)) return -1;
    memcpy(buf, r->bounce, (size_t)n * SEC);
    return 0;
}

static int raw_write(disk *d, uint64_t lba, const void *buf, uint32_t n)
{
    raw *r = d->priv;
    if (n > MAX_IO || lba < IDB_LBA || lba + n > d->sectors) return -1;
    memcpy(r->bounce, buf, (size_t)n * SEC);
    r->writes++;
#ifdef RFU_TEST
    {   /* RFU_CUT=5: the power goes after write 5; 5t: during it, 5h: half of it is there.
           RFU_BAD=5: write 5 arrives damaged, once. */
        const char *cut = getenv("RFU_CUT"), *bad = getenv("RFU_BAD");
        if (bad && (unsigned)atoi(bad) == r->writes) r->bounce[7] ^= 0x55;
        if (cut && (unsigned)atoi(cut) == r->writes) {
            if (strchr(cut, 't')) for (size_t i = 0; i < (size_t)n * SEC; i++) r->bounce[i] = (uint8_t)(i * 131 + 7);
            if (strchr(cut, 'h') && n > 1) n /= 2;
            raw_io(r, lba, n, 1);
            _exit(99);
        }
    }
#endif
    return raw_io(r, lba, n, 1);
}

static int raw_flush(disk *d)
{
    raw *r = d->priv;
#ifdef _WIN32
    if (!FlushFileBuffers(r->h)) { os_error(); return -1; }
#else
    if (fsync(r->fd)) { os_error(); return -1; }
#endif
    return 0;
}

static int raw_open(disk *d, raw *r, const char *path, int write)
{
    memset(r, 0, sizeof *r);
    d->priv = r;
    d->read = raw_read;
    d->write = raw_write;
    d->flush = raw_flush;
#ifdef _WIN32
    WCHAR *w = wide(path);
    LARGE_INTEGER size;
    DWORD n;
    if (!w) return -1;
    r->h = CreateFileW(w, GENERIC_READ | (write ? GENERIC_WRITE : 0), FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_FLAG_NO_BUFFERING | (write ? FILE_FLAG_WRITE_THROUGH : 0), NULL);
    free(w);
    if (r->h == INVALID_HANDLE_VALUE) { os_error(); return -1; }
    if (!GetFileSizeEx(r->h, &size) || !size.QuadPart) {
        GET_LENGTH_INFORMATION li;
        DISK_GEOMETRY g;
        if (!DeviceIoControl(r->h, IOCTL_DISK_GET_LENGTH_INFO, NULL, 0, &li, sizeof li, &n, NULL)
            || !DeviceIoControl(r->h, IOCTL_DISK_GET_DRIVE_GEOMETRY, NULL, 0, &g, sizeof g, &n, NULL)) { os_error(); CloseHandle(r->h); return -1; }
        if (g.BytesPerSector != SEC) { snprintf(err, sizeof err, "%lu bytes per sector", g.BytesPerSector); CloseHandle(r->h); return -1; }
        size = li.Length;
    }
    d->sectors = (uint64_t)size.QuadPart / SEC;
    r->bounce = _aligned_malloc(MAX_IO * SEC, 4096);
    if (!r->bounce) { CloseHandle(r->h); return -1; }
#else
    struct stat st;
    int fl = (write ? O_RDWR : O_RDONLY) | O_CLOEXEC | O_SYNC;
    if (stat(path, &st)) { os_error(); return -1; }
    r->fd = open(path, fl | O_DIRECT);
    if (r->fd < 0 && errno == EINVAL && S_ISREG(st.st_mode)) r->fd = open(path, fl);
    if (r->fd < 0) { os_error(); return -1; }
    if (S_ISBLK(st.st_mode)) {
        uint64_t size = 0;
        int ss = 0;
        if (ioctl(r->fd, BLKGETSIZE64, &size) || ioctl(r->fd, BLKSSZGET, &ss)) { os_error(); close(r->fd); return -1; }
        if (ss != SEC) { snprintf(err, sizeof err, "%d bytes per sector", ss); close(r->fd); return -1; }
        d->sectors = size / SEC;
    } else d->sectors = (uint64_t)st.st_size / SEC;
    if (posix_memalign((void **)&r->bounce, 4096, MAX_IO * SEC)) { close(r->fd); return -1; }
#endif
    return 0;
}

static void raw_close(raw *r)
{
#ifdef _WIN32
    CloseHandle(r->h);
    _aligned_free(r->bounce);
#else
    close(r->fd);
    free(r->bounce);
#endif
}

/* A whole file, with a zero behind it. */
static uint8_t *load(const char *path, size_t *len, size_t max)
{
    FILE *f = open_file(path, "rb");
    uint8_t *b = NULL;
    size_t n = 0, cap = 1 << 20;
    if (!f) { os_error(); return NULL; }
    for (;;) {
        uint8_t *q = realloc(b, cap + 1);
        if (!q) break;
        b = q;
        n += fread(b + n, 1, cap - n, f);
        if (n < cap) {
            if (ferror(f)) break;
            fclose(f);
            b[n] = 0;
            *len = n;
            return b;
        }
        if (cap >= max) { snprintf(err, sizeof err, "too large"); break; }
        cap *= 2;
    }
    fclose(f);
    free(b);
    return NULL;
}

/* ---------------------------------------------------- the board, its eMMC */

typedef struct { char product[128], version[128]; const fw_board *board; int rock4d; } machine;

static void identify(machine *m)
{
    memset(m, 0, sizeof *m);
#ifdef _WIN32
    static const WCHAR key[] = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    WCHAR w[128];
    DWORD n = sizeof w;
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, key, L"SystemProductName", RRF_RT_REG_SZ, NULL, w, &n))
        WideCharToMultiByte(CP_UTF8, 0, w, -1, m->product, sizeof m->product - 1, NULL, NULL);
    n = sizeof w;
    if (!RegGetValueW(HKEY_LOCAL_MACHINE, key, L"BIOSVersion", RRF_RT_REG_SZ, NULL, w, &n))
        WideCharToMultiByte(CP_UTF8, 0, w, -1, m->version, sizeof m->version - 1, NULL, NULL);
#else
    const char *root = "";
#ifdef RFU_TEST
    if (getenv("RFU_ROOT")) root = getenv("RFU_ROOT");
#endif
    char p[300], b[1024];
    const struct { const char *path; char *to; } f[] = { { "product_name", m->product }, { "bios_version", m->version } };
    for (int i = 0; i < 2; i++) {
        snprintf(p, sizeof p, "%s/sys/class/dmi/id/%s", root, f[i].path);
        FILE *h = fopen(p, "r");
        if (!h) continue;
        if (fgets(f[i].to, 128, h)) f[i].to[strcspn(f[i].to, "\r\n")] = 0;
        fclose(h);
    }
    snprintf(p, sizeof p, "%s/proc/device-tree/compatible", root);
    FILE *h = fopen(p, "rb");
    if (h) {
        size_t n = fread(b, 1, sizeof b - 1, h);
        b[n] = 0;
        fclose(h);
        for (const char *s = b; s < b + n; s += strlen(s) + 1) {
            for (int i = 0; i < fw_board_count; i++) if (!strcmp(s, fw_boards[i].compatible)) m->board = &fw_boards[i];
            if (!strcmp(s, "radxa,rock-4d")) m->rock4d = 1;
        }
    }
#endif
    for (int i = 0; !m->board && i < fw_board_count; i++)
        if (strstr(m->product, fw_boards[i].smbios)) m->board = &fw_boards[i];
    if (strstr(m->product, "ROCK 4D")) m->rock4d = 1;
}

/* Paths of the soldered eMMCs. Cards in a slot are left out. */
static int find_emmc(char out[4][64])
{
    int n = 0;
#ifdef _WIN32
    for (int i = 0; i < 32 && n < 4; i++) {
        char p[64];
        union { STORAGE_DEVICE_DESCRIPTOR d; uint8_t room[1024]; } u;
        STORAGE_PROPERTY_QUERY q;
        DWORD got;
        snprintf(p, sizeof p, "\\\\.\\PhysicalDrive%d", i);
        HANDLE h = CreateFileA(p, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        memset(&q, 0, sizeof q);
        memset(&u, 0, sizeof u);
        q.PropertyId = StorageDeviceProperty;
        q.QueryType = PropertyStandardQuery;
        if (DeviceIoControl(h, IOCTL_STORAGE_QUERY_PROPERTY, &q, sizeof q, &u, sizeof u, &got, NULL)
            && (u.d.BusType == BusTypeMmc || u.d.BusType == BusTypeSd) && !u.d.RemovableMedia)
            memcpy(out[n++], p, sizeof p);
        CloseHandle(h);
    }
#else
    glob_t g;
    if (!glob("/sys/block/mmcblk*/device/type", 0, NULL, &g)) {
        for (size_t i = 0; i < g.gl_pathc && n < 4; i++) {
            char t[8] = "", *s = g.gl_pathv[i] + strlen("/sys/block/");
            FILE *f = fopen(g.gl_pathv[i], "r");
            if (!f) continue;
            if (!fgets(t, sizeof t, f)) t[0] = 0;
            fclose(f);
            size_t len = strcspn(s, "/");
            if (strncmp(t, "MMC", 3) || strspn(s + 6, "0123456789") != len - 6) continue;     /* not mmcblk0boot0 */
            snprintf(out[n++], 64, "/dev/%.*s", (int)len, s);
        }
        globfree(&g);
    }
#endif
    return n;
}

static void hold(void)      /* from here on Ctrl+C would only do harm */
{
#ifdef _WIN32
    SetConsoleCtrlHandler(NULL, TRUE);
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
#else
    signal(SIGINT, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
#endif
}

/* ------------------------------------------------------------------ messages */

static void progress(uint32_t done, uint32_t total)
{
    static uint32_t last = 101;
    uint32_t pc = total ? (uint32_t)((uint64_t)done * 100 / total) : 100;
    if (pc > 100) pc = 100;
    if (pc == last) return;
    last = pc;
    printf("\r%s %3u%%", T("Writing", "正在写入"), (unsigned)pc);
    fflush(stdout);
}

static int stop(const char *en, const char *cn)
{
    say("%s", T(en, cn));
    say("%s", T("Nothing was written.", "没有写入任何内容。"));
    return 1;
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
#ifdef _WIN32
    const char *t = strrchr(p, '\\');
    if (t && (!s || t > s)) s = t;
#endif
    return s ? s + 1 : p;
}

static int usage(void)
{
    say("%s", T("Use: rockchip-firmware-update --file IMAGE --sums SHA256SUMS.txt [--check] [--yes] [--lang en|zh]",
                "用法：rockchip-firmware-update --file 镜像 --sums SHA256SUMS.txt [--check] [--yes] [--lang en|zh]"));
    return 2;
}

/* ---------------------------------------------------------------------- main */

static int run(int argc, char **argv)
{
    const char *file = NULL, *asset = NULL, *sums = NULL, *features = NULL, *backup = NULL, *dev = NULL, *bid = NULL, *pick = NULL;
    int check = 0, yes = 0, ident = 0, no_sums = 0, other = 0;
    const struct { const char *opt; const char **val; int *flag; } opts[] = {
        { "--file", &file, NULL }, { "--asset", &asset, NULL }, { "--sums", &sums, NULL }, { "--features", &features, NULL },
        { "--backup", &backup, NULL }, { "--disk", &dev, NULL }, { "--board", &bid, NULL }, { "--pick", &pick, NULL },
        { "--check", NULL, &check }, { "--yes", NULL, &yes }, { "--identify", NULL, &ident }, { "--no-sums", NULL, &no_sums },
        { "--other-firmware", NULL, &other },
    };
    for (int i = 1; i < argc; i++) {
        size_t k = 0, n = sizeof opts / sizeof opts[0];
        if (!strcmp(argv[i], "--lang") && i + 1 < argc) { zh = !strncmp(argv[++i], "zh", 2); continue; }
        while (k < n && strcmp(argv[i], opts[k].opt)) k++;
        if (k == n || (opts[k].val && i + 1 == argc)) return usage();
        if (opts[k].val) *opts[k].val = argv[++i]; else *opts[k].flag = 1;
    }

    /* 1. the board */
    machine m;
    identify(&m);
    const fw_board *b = m.board;
    if (m.rock4d) {
        if (ident) { printf("board=rock4d\n"); return 0; }
        return stop("ROCK 4D: its firmware lies in the SPI flash, which this tool does not write: Windows has no driver for that flash, "
                    "and there is no second copy to start from if the power fails. Use Maskrom Studio on a PC.",
                    "ROCK 4D：固件在 SPI 闪存里，本工具不写它：Windows 没有这块闪存的驱动，而且闪存里没有第二份固件，断电后无法启动。请用电脑上的 Maskrom Studio 更新。");
    }
    if (bid) {
        const fw_board *want = fw_board_by_id(bid);
        if (!want) return usage();
        if (b && b != want && !dev) { say(T("This board is a %s, not a %s.", "这块板子是 %s，不是 %s。"), b->title, want->title); return stop("Leave out --board.", "请去掉 --board。"); }
        b = want;
    }
    if (ident) {
        printf("board=%s\n", b ? b->id : "");
        if (b) printf("name=%s\nrepo=%s\nversion=%s\n", b->title, b->repo, m.version);
        return b ? 0 : 1;
    }
    if (!b) {
        say(T("This computer calls itself \"%s\".", "这台电脑的名称是 \"%s\"。"), m.product);
        return stop("It is none of the boards this tool knows: TaishanPi 1M, 3M, 4M and CM5-IO.", "本工具只支持：泰山派 1M、3M、4M 和 CM5-IO。");
    }
    if (pick) {
        size_t n;
        fw_release r;
        char *j = (char *)load(pick, &n, 64u << 20);
        int ok = j && fw_pick_release(j, b, &r);
        free(j);
        if (!ok) return stop("No release with a firmware for this board was found.", "没有找到这块板子的固件发布。");
        printf("tag=%s\nimage=%s\nsums=%s\nfeatures=%s\n", r.tag, r.image, r.sums, r.features);
        return 0;
    }
    if (!file) return usage();

    /* 2. the new firmware */
    size_t len, alen = 0;
    uint8_t *img = load(file, &len, 64u << 20), hash[32], *whole;
    if (!img) { say("%s: %s", file, err); return stop("The firmware file could not be read.", "读不出固件文件。"); }
    if (!asset) asset = file;
    const fw_board *named = fw_board_by_asset(base_name(asset));
    if (named && named != b) { say(T("%s is for the %s, this board is a %s.", "%s 是 %s 的固件，这块板子是 %s。"), base_name(asset), named->title, b->title); return stop("Wrong firmware file.", "固件文件不对。"); }
    if (sums) {
        uint8_t *a = asset == file ? img : load(asset, &alen, 64u << 20);
        if (a == img) alen = len;
        size_t tlen;
        char *t = (char *)load(sums, &tlen, 1u << 20);
        if (!a || !t) return stop("The firmware file or its checksums could not be read.", "读不出固件文件或校验和文件。");
        sha256(a, alen, hash);
        int r = sums_check(t, base_name(asset), hash);
        if (r < 0) return stop("SHA256SUMS.txt does not list this file.", "SHA256SUMS.txt 里没有这个文件。");
        if (!r) return stop("The firmware file is damaged: its checksum is wrong. Download it again.", "固件文件已损坏：校验和不对。请重新下载。");
        size_t name_len = strlen(asset);
        int gz = name_len > 3 && !strcmp(asset + name_len - 3, ".gz");
        if (!gz && (alen != len || memcmp(a, img, len))) return stop("--file and --asset are not the same file.", "--file 和 --asset 不是同一个文件。");
        if (gz) {           /* the unpacked file has to be the one in there */
            uint8_t e[8];
            uint32_t c = crc32_ieee(img, len);
            for (int i = 0; i < 4; i++) { e[i] = (uint8_t)(c >> (8 * i)); e[4 + i] = (uint8_t)((uint32_t)len >> (8 * i)); }
            if (alen < 18 || a[0] != 0x1f || a[1] != 0x8b || memcmp(a + alen - 8, e, 8)) return stop("The unpacked file is not the one in the archive.", "解压出的文件和压缩包不一致。");
        }
        if (a != img) free(a);
        if (features) {
            uint8_t *fj = load(features, &alen, 16u << 20);
            if (fj) sha256(fj, alen, hash);
            if (!fj || sums_check(t, "FEATURES.json", hash) != 1) return stop("FEATURES.json is damaged: its checksum is wrong.", "FEATURES.json 已损坏：校验和不对。");
            free(fj);
        }
        free(t);
    } else if (!no_sums) {
        return stop("No checksums: give SHA256SUMS.txt of the same release with --sums.", "没有校验和：请用 --sums 指定同一发布里的 SHA256SUMS.txt。");
    }
    whole = calloc(b->end, SEC);
    if (!whole) return stop("Not enough memory.", "内存不足。");
    /* a release file starts at sector 0; a part of one starts at 34 or 64 */
    static const uint32_t starts[] = { 0, 34, IDB_LBA };
    fw_info next;
    memset(&next, 0, sizeof next);
    snprintf(next.why, sizeof next.why, "there is no idblock");
    for (int i = 0; i < 3; i++) {
        size_t at = (size_t)(IDB_LBA - starts[i]) * SEC, room = (size_t)(b->end - starts[i]) * SEC, n = len < room ? len : room;
        if (len < at + 4 || memcmp(img + at, "RKNS", 4)) continue;
        memcpy(whole + (size_t)starts[i] * SEC, img, n);
        fw_inspect(whole, starts[i] + (uint32_t)(n / SEC), b, &next);
        break;
    }
    free(img);
    img = whole;
    if (next.state == FW_OK && !next.idb_count) { next.state = FW_BAD; snprintf(next.why, sizeof next.why, "its idblock does not match its checksum"); }
    if (next.board && next.board != b) { say(T("The file holds the firmware of the %s, this board is a %s.", "文件里是 %s 的固件，这块板子是 %s。"), next.board->title, b->title); return stop("Wrong firmware file.", "固件文件不对。"); }
    if (next.state != FW_OK) { say(T("The file is not a firmware of the %s: %s.", "文件不是 %s 的固件：%s。"), b->title, next.why); return stop("Wrong or damaged firmware file.", "固件文件不对或已损坏。"); }
    if (features) {
        char *j = (char *)load(features, &alen, 16u << 20), v[80];
        const char *e = j ? js_get(js_get(j, "boards"), b->features_key) : NULL;
        if (!e || !js_str(js_get(e, "firmwareVersion"), v, sizeof v)) return stop("FEATURES.json does not list this board.", "FEATURES.json 里没有这块板子。");
        if (next.version[0] && strcmp(v, next.version)) { say("FEATURES.json: %s, %s: %s", v, base_name(asset), next.version); return stop("FEATURES.json is of another release.", "FEATURES.json 属于另一个发布。"); }
        if (!next.version[0]) snprintf(next.version, sizeof next.version, "%s", v);
        free(j);
    }

    /* 3. the eMMC and what is on it */
    char list[4][64];
    disk d;
    raw r;
    if (!dev) {
        int n = find_emmc(list);
        if (!n) return stop("No eMMC was found.", "没有找到 eMMC。");
        if (n > 1) return stop("More than one eMMC was found. Name the right one with --disk.", "找到多个 eMMC。请用 --disk 指定。");
        dev = list[0];
    }
    if (raw_open(&d, &r, dev, 0)) { say("%s: %s", dev, err); return stop("The eMMC cannot be opened. Run this as administrator (Linux: with sudo).", "打不开 eMMC。请用管理员身份运行（Linux：加 sudo）。"); }
    uint8_t *cur = malloc((size_t)b->end * SEC);
    int bad = !cur || d.sectors < b->end;
    for (uint32_t i = 0; !bad && i < b->end; i += MAX_IO) bad = raw_read(&d, i, cur + (size_t)i * SEC, b->end - i < MAX_IO ? b->end - i : MAX_IO);
    raw_close(&r);
    if (bad) { say("%s: %s", dev, err); return stop("The eMMC could not be read.", "读不出 eMMC。"); }

    char why[160];
    uint32_t top = next.fit_end > b->nv_lba + b->nv_count ? next.fit_end : b->nv_lba + b->nv_count;
    switch (fw_check_gpt(cur, b, IDB_LBA, top, why, sizeof why)) {
    case GPT_OK: break;
    case GPT_IN_THE_WAY:
        say("%s: %s", T("Partition table", "分区表"), why);
        return stop("There is not enough free space for the firmware before your partitions.", "你的分区前面没有足够的空间放固件。");
    default:
        say("%s: %s", T("Partition table", "分区表"), why);
        return stop("This eMMC does not have the partition layout of our firmware. Use Maskrom Studio on a PC.", "这块 eMMC 不是我们固件的分区布局。请用电脑上的 Maskrom Studio。");
    }
    fw_info now;
    fw_inspect(cur, b->end, b, &now);
    const uint8_t *nv = cur + (size_t)b->nv_lba * SEC;
    size_t nvb = (size_t)b->nv_count * SEC;
    int store = fw_is_store(nv) || fw_is_empty(nv, nvb), repair = 0;
    if (now.board && now.board != b) { say(T("The eMMC holds the firmware of the %s.", "eMMC 里是 %s 的固件。"), now.board->title); return stop("That does not fit this board.", "和这块板子不符。"); }
    if (now.state != FW_OK || !now.idb_count) {
        /* An update that was cut off: the FIT's first sector is zero or half written, or parts are old and parts
         * new. The settings or our EDK2 behind it say that this place is ours. */
        repair = store && (now.board == b || (now.state == FW_NO_FIT && fw_is_empty(cur + (size_t)b->fit_lba * SEC, SEC)) || fw_is_store(nv) || fw_has_stamp(cur, b));
        if (!repair) { say("eMMC: %s", now.why); return stop("The eMMC does not hold our UEFI firmware. Use Maskrom Studio on a PC.", "eMMC 里没有我们的 UEFI 固件。请用电脑上的 Maskrom Studio。"); }
    }
    if (!store) return stop("The UEFI settings are not where this firmware keeps them. Use Maskrom Studio on a PC.", "UEFI 设置不在固件应有的位置。请用电脑上的 Maskrom Studio。");

    say("%s: %s", T("Board", "板子"), b->title);
    say("%s: %s", T("Running firmware", "正在运行的固件"), m.version[0] ? m.version : T("unknown", "未知"));
    say("%s: %s", T("Firmware in the eMMC", "eMMC 里的固件"), repair ? T("not whole, an update was cut off", "不完整，上次更新中断了") : now.version[0] ? now.version : T("unknown", "未知"));
    say("%s: %s", T("New firmware", "新固件"), next.version[0] ? next.version : base_name(asset));

    fw_plan p;
    fw_make_plan(b, cur, img, &next, &p);
    uint32_t total = fw_plan_sectors(&p, cur);
    if (!total) { say("%s", T("The eMMC already holds this firmware. Nothing to do.", "eMMC 里已经是这个固件，不用更新。")); return 0; }
    /* Started from another medium (SD card), or updated and not restarted yet? */
    if (!repair && !other && now.version[0] && m.version[0] && strcmp(now.version, m.version))
        return stop("The running firmware is not the one in the eMMC. If you have just updated it, restart first. "
                    "If the board started from an SD card, take the card out and start again. To write anyway: --other-firmware",
                    "正在运行的固件不是 eMMC 里的那个。如果刚更新过，请先重启；如果是从 SD 卡启动的，请拔卡后重新开机。仍要写入：--other-firmware");
    say(T("To write: %u KiB on %s. Your partitions and the UEFI settings are not touched.", "要写入：%u KiB，磁盘 %s。你的分区和 UEFI 设置不会被改动。"), (unsigned)(total / 2 + 1), dev);
    if (check) { for (int i = 0; i < p.count; i++) say("  %-10s %u..%u", p.r[i].what, (unsigned)p.r[i].lba, (unsigned)(p.r[i].lba + p.r[i].count - 1)); say("%s", T("Only checked. Nothing was written.", "只做检查，没有写入任何内容。")); return 0; }

    /* 4. ask */
    say("%s", T("\nUse mains power, not a battery. Do not switch off while it writes (about a minute):\n"
                "a board that loses power then may not start until you write the firmware from a PC\n"
                "with Maskrom Studio. Your files stay.",
                "\n请接好电源。写入时（约一分钟）不要断电：断电后板子可能无法启动，\n需要用电脑上的 Maskrom Studio 重新写固件。你的文件不受影响。"));
    if (!yes) {
        char a[16] = "";
        printf("%s ", T("Type yes to start:", "输入 yes 开始："));
        fflush(stdout);
        if (!fgets(a, sizeof a, stdin)) a[0] = 0;
        a[strcspn(a, "\r\n")] = 0;
        if (strcmp(a, "yes") && strcmp(a, "YES")) { say("%s", T("Nothing was written.", "没有写入任何内容。")); return 4; }
    }

    /* 5. the old firmware into a file, with the settings */
    if (!backup) backup = "old-firmware.img";
    char name[1024];
    size_t bytes = (size_t)b->end * SEC;
    FILE *f = open_file(backup, "wb");
    int ok = f && fwrite(cur, 1, bytes, f) == bytes && !file_flush(f);
    if (f && fclose(f)) ok = 0;
    size_t got = 0;
    uint8_t *again = ok ? load(backup, &got, 64u << 20) : NULL;
    ok = again && got == bytes && !memcmp(again, cur, bytes);
    free(again);
    if (ok) {
        sha256(cur, bytes, hash);
        snprintf(name, sizeof name, "%s.sha256", backup);
        f = open_file(name, "wb");
        ok = f != NULL;
        if (f) {
            for (int i = 0; i < 32; i++) fprintf(f, "%02x", hash[i]);
            fprintf(f, "  %s\n", base_name(backup));
            if (file_flush(f)) ok = 0;
            if (fclose(f)) ok = 0;
        }
    }
    if (!ok) { say("%s", backup); return stop("The old firmware could not be saved to this file.", "无法把旧固件保存到这个文件。"); }
    say("%s: %s", T("Old firmware saved", "旧固件已保存"), backup);

    /* 6. write */
    if (raw_open(&d, &r, dev, 1)) { say("%s: %s", dev, err); return stop("The eMMC cannot be opened for writing.", "无法以写入方式打开 eMMC。"); }
    /* May this system write there? The last sector of the FIT, with what it already holds. */
    uint8_t s[SEC], back[SEC];
    uint32_t probe = next.fit_end - 1;
    ok = !raw_read(&d, probe, s, 1) && !memcmp(s, cur + (size_t)probe * SEC, SEC) && !raw_io(&r, probe, 1, 1) && !raw_flush(&d) && !raw_read(&d, probe, back, 1) && !memcmp(s, back, SEC);
    if (!ok) { say("%s: %s", dev, err); raw_close(&r); return stop("The system does not allow writing to the firmware's place.", "系统不允许写入固件所在的位置。"); }
    hold();
    uint32_t wrote = 0;
    err[0] = 0;
    int rc = fw_run_plan(&d, &p, progress, total, &wrote);
    putchar('\n');
    /* everything once more, and what must not have changed */
    for (uint32_t i = 0; !rc && i < b->end; i += MAX_IO) {
        uint32_t n = b->end - i < MAX_IO ? b->end - i : MAX_IO;
        uint8_t *q = cur + (size_t)i * SEC, tmp[MAX_IO * SEC];
        rc = raw_read(&d, i, tmp, n);
        for (uint32_t k = 0; !rc && k < n; k++) {
            uint32_t l = i + k;
            const uint8_t *want = q + (size_t)k * SEC;
            if (l >= b->nv_lba && l < b->nv_lba + b->nv_count) continue;    /* the running system may save a setting */
            for (int j = 0; j < p.count; j++) if (l >= p.r[j].lba && l < p.r[j].lba + p.r[j].count) want = p.r[j].data + (size_t)(l - p.r[j].lba) * SEC;
            if (memcmp(want, tmp + (size_t)k * SEC, SEC)) { snprintf(err, sizeof err, "sector %u", (unsigned)l); rc = -1; }
        }
    }
    raw_close(&r);
    if (rc) {
        say("%s %s", T("The write failed.", "写入失败。"), err);
        say("%s", T("Do NOT restart or switch off now. Run this update again. If it fails again, write the old firmware back:",
                    "现在不要重启或断电。请再运行一次更新。如果还是失败，把旧固件写回去："));
        say("  rockchip-firmware-update --file \"%s\" --sums \"%s.sha256\"", backup, backup);
        return 3;
    }
    say("%s", T("Done, written and compared. Restart now: the new firmware starts then.\nThe first start can take a little longer.",
                "完成，已写入并核对。请现在重启，重启后使用新固件。\n第一次启动可能稍慢。"));
    return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t **w)
{
    char **v = calloc((size_t)argc + 1, sizeof *v);
    if (!v) return 1;
    for (int i = 0; i < argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, w[i], -1, NULL, 0, NULL, NULL);
        v[i] = malloc((size_t)n);
        if (!v[i]) return 1;
        WideCharToMultiByte(CP_UTF8, 0, w[i], -1, v[i], n, NULL, NULL);
    }
    UINT cp = GetConsoleOutputCP();
    SetConsoleOutputCP(CP_UTF8);
    zh = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_CHINESE;
    int rc = run(argc, v);
    if (cp) SetConsoleOutputCP(cp);
    return rc;
}
#else
int main(int argc, char **argv)
{
    const char *l = getenv("LC_ALL");
    if (!l || !*l) l = getenv("LC_MESSAGES");
    if (!l || !*l) l = getenv("LANG");
    zh = l && !strncmp(l, "zh", 2);
    return run(argc, argv);
}
#endif
