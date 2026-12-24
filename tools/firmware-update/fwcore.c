/*
 * fwcore.c - see fwcore.h
 *
 * The order of the writes. The BootROM takes the first idblock (DDR init and
 * SPL, "RKNS") that is whole, at sector 64 or 1088; the SPL then takes the one
 * FIT (TF-A, EDK2) at its fixed sector. EDK2 has no hash in the FIT, so a
 * half-written one would be started. Therefore every region is written like
 * this: its first sector, which holds the magic number, is made zero; then the
 * sectors that differ; then the first sector, last. A power cut leaves a
 * region that is either whole or plainly not there. The idblock's second place
 * is written and compared before the first one is touched. Sectors 0 to 63 and
 * the UEFI settings are in no write at all.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "fwcore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RK3576_REPO "gahingwoo/edk2-rk3576"

const fw_board fw_boards[] = {
    { "tspi3m", "TaishanPi 3M", RK3576_REPO, "TaishanPi3M-emmc-edk2-", ".img", "TaishanPi3M",
      "TaishanPi 3M", "lckfb,tspi-3m-rk3576", "rk3576-lckfb-tspi-3m", "rk3576-TaishanPi3M-", "edk2",
      16384, 43648, 384, 12288, 65536, { { 64, 131071, NULL }, { 0, 0, NULL } }, 1 },
    { "cm5io", "ArmSoM CM5-IO", RK3576_REPO, "CM5IO-emmc-edk2-", ".img", "CM5IO",
      "CM5-IO", "armsom,cm5-io", "rk3576-armsom-cm5-io", "rk3576-CM5IO-", "edk2",
      16384, 43648, 384, 12288, 65536, { { 64, 131071, NULL }, { 0, 0, NULL } }, 1 },
    { "tspi4m", "TaishanPi 4M", "gahingwoo/edk2-rk3588", "tspi-4m_UEFI_Release_", ".img", "tspi4m",
      "TaishanPi 4M", "lckfb,tspi-4m-rk3588", "tspi-4m", "-tspi4m.", "edk2",
      2048, 15872, 384, 0, 18432, { { 2048, 0, "uboot" }, { 0, 0, NULL } }, 1 },
    { "tspi1m", "TaishanPi 1M", "gahingwoo/quartz64_uefi", "TAISHANPI-1M_EFI.img.gz", "", "tspi1m",
      "TaishanPi 1M", "lckfb,tspi-rk3566", "rk3566-lckfb-tspi", "-tspi1m.", "uboot",
      20480, 26368, 256, 0, 30720, { { 64, 20479, "loader" }, { 20480, 0, "uboot" } }, 2 },
};
const int fw_board_count = (int)(sizeof fw_boards / sizeof fw_boards[0]);

const fw_board *fw_board_by_id(const char *id)
{
    for (int i = 0; i < fw_board_count; i++)
        if (!strcmp(fw_boards[i].id, id)) return &fw_boards[i];
    return NULL;
}

int fw_asset_matches(const fw_board *b, const char *name)
{
    size_t n = strlen(name), h = strlen(b->asset_head), t = strlen(b->asset_tail);
    if (strstr(name, "from-lba34")) return 0;
    if (!t) return !strcmp(name, b->asset_head);
    return n > h + t && !strncmp(name, b->asset_head, h) && !strcmp(name + n - t, b->asset_tail);
}

const fw_board *fw_board_by_asset(const char *name)
{
    for (int i = 0; i < fw_board_count; i++)
        if (fw_asset_matches(&fw_boards[i], name)) return &fw_boards[i];
    return NULL;
}

/* ------------------------------------------------------------ numbers, sums */

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p + 4) << 32 | le32(p); }

uint32_t crc32_ieee(const void *data, size_t len)
{
    static uint32_t t[256];
    const uint8_t *p = data;
    uint32_t c = 0xffffffffu;
    if (!t[1])
        for (uint32_t n = 0; n < 256; n++) {
            uint32_t v = n;
            for (int k = 0; k < 8; k++) v = (v & 1) ? 0xedb88320u ^ (v >> 1) : v >> 1;
            t[n] = v;
        }
    while (len--) c = t[(c ^ *p++) & 0xff] ^ (c >> 8);
    return ~c;
}

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};
#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))

static void sha_block(uint32_t s[8], const uint8_t *p)
{
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++) w[i] = be32(p + 4 * i);
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + w[i - 7] + (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ w[i - 15] >> 3)
             + (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ w[i - 2] >> 10);
    memcpy(v, s, sizeof v);
    for (int i = 0; i < 64; i++) {
        uint32_t a = v[7] + (ROR(v[4], 6) ^ ROR(v[4], 11) ^ ROR(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        uint32_t b = (ROR(v[0], 2) ^ ROR(v[0], 13) ^ ROR(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + a;
        v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = a + b;
    }
    for (int i = 0; i < 8; i++) s[i] += v[i];
}

void sha256(const void *data, size_t len, uint8_t out[32])
{
    uint32_t s[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    const uint8_t *p = data;
    uint8_t tail[128] = { 0 };
    size_t left = len % 64, n = left < 56 ? 64 : 128;
    uint64_t bits = (uint64_t)len * 8;
    for (size_t i = 0; i + 64 <= len; i += 64) sha_block(s, p + i);
    if (left) memcpy(tail, p + len - left, left);
    tail[left] = 0x80;
    for (int i = 0; i < 8; i++) tail[n - 1 - (size_t)i] = (uint8_t)(bits >> (8 * i));
    sha_block(s, tail);
    if (n == 128) sha_block(s, tail + 64);
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(s[i / 4] >> (24 - 8 * (i % 4)));
}

/* ------------------------------------------------------------------ idblock */

uint32_t fw_idb_sectors(const uint8_t *m, uint32_t sectors, uint32_t lba)
{
    uint8_t h[32];
    if (lba + 4 > sectors) return 0;
    const uint8_t *p = m + (size_t)lba * SEC;
    if (memcmp(p, "RKNS", 4) || (le32(p + 12) & 0xf) != 1) return 0;
    sha256(p, 0x600, h);
    if (memcmp(h, p + 0x600, 32)) return 0;
    uint32_t n = le32(p + 8) >> 16, end = 4;
    if (!n || n > 4) return 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t *e = p + 120 + 88 * i;
        uint32_t off = le32(e) & 0xffff, size = le32(e) >> 16;
        if (!size || lba + off + size > sectors) return 0;
        sha256(p + (size_t)off * SEC, (size_t)size * SEC, h);
        if (memcmp(h, e + 24, 32)) return 0;
        if (off + size > end) end = off + size;
    }
    return end <= IDB2_LBA - IDB_LBA ? end : 0;
}

/* ---------------------------------------------------------------------- FIT */

typedef struct {
    char name[32];
    uint32_t offset, size;
    int has_offset, has_size, from_start, sha, bad_hash;
    uint8_t hash[32];
} fit_image;

typedef struct {
    uint32_t total;
    char def[64], desc[64];
    fit_image img[16];
    int n;
} fit;

static int token(const char *a, const char *b, size_t n) { return strlen(b) == n && !memcmp(a, b, n); }

/* Two passes: the default configuration's name comes before or after its node. */
static int parse_fit(const uint8_t *b, size_t room, fit *f, char *why, size_t wn)
{
    memset(f, 0, sizeof *f);
    if (room < 40 || be32(b) != 0xd00dfeed) { snprintf(why, wn, "there is no FIT"); return -1; }
    uint32_t total = be32(b + 4), st = be32(b + 8), str = be32(b + 12);
    snprintf(why, wn, "the FIT header is damaged");
    if (total > room || total > 0x10000 || total < 40 || st >= total || str >= total) return -1;
    f->total = total;
    for (int pass = 0; pass < 2; pass++) {
        const char *path[8];
        size_t plen[8];
        int depth = 0, done = 0;
        uint32_t p = st;
        while (!done) {
            if (p > total - 4) return -1;
            uint32_t tok = be32(b + p);
            p += 4;
            if (tok == 1) {
                const uint8_t *e = p < total ? memchr(b + p, 0, total - p) : NULL;
                if (!e || depth == 8) return -1;
                path[depth] = (const char *)b + p;
                plen[depth++] = (size_t)(e - (b + p));
                p = ((uint32_t)(e - b) + 4) & ~3u;
            } else if (tok == 2) {
                if (!depth--) return -1;
            } else if (tok == 3) {
                if (p > total - 8) return -1;
                uint32_t len = be32(b + p), no = be32(b + p + 4);
                p += 8;
                if (len > total - p || no >= total - str) return -1;
                const char *name = (const char *)b + str + no;
                const uint8_t *e = memchr(name, 0, total - str - no), *v = b + p;
                if (!e) return -1;
                size_t nl = (size_t)((const char *)e - name);
                p = (p + len + 3) & ~3u;
                if (!pass) {
                    if (depth == 2 && token(path[1], "configurations", plen[1]) && token(name, "default", nl) && len && len <= sizeof f->def && !v[len - 1])
                        memcpy(f->def, v, len);
                    continue;
                }
                if (depth == 3 && token(path[1], "configurations", plen[1]) && token(path[2], f->def, plen[2])
                    && token(name, "description", nl) && len && len <= sizeof f->desc && !v[len - 1])
                    memcpy(f->desc, v, len);
                if (depth < 3 || !token(path[1], "images", plen[1])) continue;
                int i = 0;
                while (i < f->n && !token(path[2], f->img[i].name, plen[2])) i++;
                if (i == f->n) {
                    if (f->n == 16 || plen[2] >= sizeof f->img[0].name) return -1;
                    memcpy(f->img[f->n++].name, path[2], plen[2]);
                }
                fit_image *g = &f->img[i];
                if (depth == 3 && len == 4) {
                    if (token(name, "data-size", nl)) { g->size = be32(v); g->has_size = 1; }
                    else if (token(name, "data-offset", nl)) { g->offset = be32(v); g->has_offset = 1; }
                    else if (token(name, "data-position", nl)) { g->offset = be32(v); g->has_offset = g->from_start = 1; }
                } else if (depth == 4 && plen[3] >= 4 && !memcmp(path[3], "hash", 4)) {
                    if (token(name, "algo", nl) && !(len == 7 && !memcmp(v, "sha256", 7))) g->bad_hash = 1;
                    if (token(name, "value", nl)) {
                        if (len == 32) { memcpy(g->hash, v, 32); g->sha = 1; } else g->bad_hash = 1;
                    }
                }
            } else if (tok == 9) {
                if (depth) return -1;
                done = 1;
            } else if (tok != 4) return -1;
        }
    }
    return 0;
}

static void find_version(const uint8_t *p, size_t n, const char *stamp, char *out, size_t on)
{
    size_t sl = strlen(stamp);
    for (size_t i = 0; i + 2 * sl + 2 <= n; i++) {
        const uint8_t *at = memchr(p + i, stamp[0], n - i - 2 * sl);
        if (!at) return;
        i = (size_t)(at - p);
        if (p[i + 1]) continue;
        size_t k = 1;
        while (k < sl && p[i + 2 * k] == (uint8_t)stamp[k] && !p[i + 2 * k + 1]) k++;
        if (k < sl) continue;
        size_t a = i, e = i + 2 * sl, len;
        while (a >= 2 && !p[a - 1] && p[a - 2] > 0x20 && p[a - 2] < 0x7f && i - a < 60) a -= 2;
        while (e + 1 < n && !p[e + 1] && p[e] > 0x20 && p[e] < 0x7f) e += 2;
        len = (e - a) / 2;
        if (e + 1 >= n || p[e] || p[e + 1] || len >= on || e == i + 2 * sl) continue;
        for (k = 0; k < len; k++) out[k] = (char)p[a + 2 * k];
        out[len] = 0;
        return;
    }
}

int fw_has_stamp(const uint8_t *m, const fw_board *b)
{
    char v[80] = "";
    find_version(m + (size_t)b->fit_lba * SEC, (size_t)(b->nv_lba - b->fit_lba) * SEC, b->stamp, v, sizeof v);
    return v[0] != 0;
}

int fw_is_store(const uint8_t *s)
{
    static const uint8_t guid[16] = { 0x8d, 0x2b, 0xf1, 0xff, 0x96, 0x76, 0x8b, 0x4c, 0xa9, 0x85, 0x27, 0x47, 0x07, 0x5b, 0x4f, 0x50 };
    return !memcmp(s + 0x28, "_FVH", 4) && !memcmp(s + 16, guid, 16);
}

int fw_is_empty(const uint8_t *p, size_t n)
{
    if (n && p[0] != 0 && p[0] != 0xff) return 0;
    for (size_t i = 1; i < n; i++)
        if (p[i] != p[0]) return 0;
    return 1;
}

void fw_inspect(const uint8_t *m, uint32_t sectors, const fw_board *b, fw_info *o)
{
    fit f;
    int have_main = 0;
    memset(o, 0, sizeof *o);
    o->idb_count = fw_idb_sectors(m, sectors, IDB_LBA);
    o->nv_lba = b->nv_lba;
    o->nv_count = b->nv_count;
    o->state = FW_NO_FIT;
    if (sectors <= b->fit_lba) { snprintf(o->why, sizeof o->why, "it is too short"); return; }
    uint64_t base = (uint64_t)b->fit_lba * SEC, room = (uint64_t)sectors * SEC;
    if (parse_fit(m + base, (size_t)(room - base), &f, o->why, sizeof o->why)) return;
    o->state = FW_BAD;
    memcpy(o->desc, f.desc, sizeof o->desc);
    for (int i = 0; i < fw_board_count; i++)
        if (!strcmp(f.desc, fw_boards[i].fit_desc)) o->board = &fw_boards[i];
    if (!o->board) { snprintf(o->why, sizeof o->why, "it is for \"%s\"", f.desc); return; }
    /* The images follow the header at the next sector: the releases are made with mkimage -B 0x200. */
    uint64_t nv0 = (uint64_t)b->nv_lba * SEC, nv1 = nv0 + (uint64_t)b->nv_count * SEC, end = base + f.total;
    for (int i = 0; i < f.n; i++) {
        fit_image *g = &f.img[i];
        if (!g->has_offset && !g->has_size) continue;       /* its data is in the header */
        uint64_t s = base + (g->from_start ? 0 : (f.total + SEC - 1) & ~(SEC - 1)) + g->offset, e = s + g->size;
        uint8_t h[32];
        if (!g->has_offset || !g->has_size) { snprintf(o->why, sizeof o->why, "it is not whole (%s)", g->name); return; }
        if (!strcmp(g->name, "nvdata")) {       /* may lie behind the end of a file: it is not in there */
            if (s != nv0 || e != nv1) { snprintf(o->why, sizeof o->why, "it keeps the UEFI settings at another place"); return; }
            continue;
        }
        if (e > room) { snprintf(o->why, sizeof o->why, "it is not whole (%s)", g->name); return; }
        if (!strcmp(g->name, b->main_image)) {
            have_main = 1;
            find_version(m + s, g->size, b->stamp, o->version, sizeof o->version);
            /* TaishanPi 1M: the settings are the end of the UEFI image itself */
            if (e == nv1 && s < nv0) e = nv0;
        }
        if (s < nv1 && e > nv0) { snprintf(o->why, sizeof o->why, "it runs into the UEFI settings"); return; }
        if (g->bad_hash) { snprintf(o->why, sizeof o->why, "%s has a checksum this tool does not know", g->name); return; }
        if (g->sha) {
            sha256(m + s, g->size, h);
            if (memcmp(h, g->hash, 32)) { snprintf(o->why, sizeof o->why, "%s does not match its checksum", g->name); return; }
        }
        if (e > end) end = e;
    }
    if (!have_main) { snprintf(o->why, sizeof o->why, "it holds no UEFI firmware"); return; }
    o->fit_end = (uint32_t)((end + SEC - 1) / SEC);
    if (o->fit_end > b->end) { snprintf(o->why, sizeof o->why, "it is too long"); return; }
    o->state = FW_OK;
    o->why[0] = 0;
}

/* ---------------------------------------------------------- partition table */

gpt_result fw_check_gpt(const uint8_t *m, const fw_board *b, uint32_t first, uint32_t end, char *why, size_t n)
{
    const uint8_t *h = m + SEC, *t = m + 2 * SEC;
    uint8_t c[SEC];
    int have = 0;
    uint32_t hs = le32(h + 12), cnt = le32(h + 80), es = le32(h + 84);
    snprintf(why, n, "no valid GPT");
    if (memcmp(h, "EFI PART", 8) || hs < 92 || hs > SEC) return GPT_NONE;
    memcpy(c, h, SEC);
    memset(c + 16, 0, 4);
    if (crc32_ieee(c, hs) != le32(h + 16)) return GPT_NONE;
    if (le64(h + 24) != 1 || le64(h + 72) != 2 || es != 128 || !cnt || cnt > 128) return GPT_NONE;
    if (crc32_ieee(t, (size_t)cnt * es) != le32(h + 88)) return GPT_NONE;
    static const uint8_t none[16] = { 0 };
    /* first: everything that is not ours and lies in the firmware's area */
    for (uint32_t i = 0; i < cnt; i++) {
        const uint8_t *e = t + (size_t)i * es;
        uint64_t a = le64(e + 32), z = le64(e + 40);
        char name[37] = { 0 };
        int own = 0;
        if (!memcmp(e, none, 16)) continue;
        for (int k = 0; k < 36 && e[56 + 2 * k]; k++) name[k] = e[57 + 2 * k] || e[56 + 2 * k] < 0x20 || e[56 + 2 * k] > 0x7e ? '?' : (char)e[56 + 2 * k];
        for (int k = 0; k < b->own_count; k++) {
            const fw_part *o = &b->own[k];
            if (a == o->first && (!o->last || z == o->last) && (!o->name || !strcmp(name, o->name))) { own = 1; have |= 1 << k; }
        }
        if (z < a) { snprintf(why, n, "partition %u ends before it starts", (unsigned)i + 1); return GPT_IN_THE_WAY; }
        if (own) {
            /* ours, but it stops before the firmware does */
            if (a == b->fit_lba || b->own_count == 1) {
                if (z + 1 < end) { snprintf(why, n, "partition %u \"%s\" ends at sector %llu, the firmware at %u", (unsigned)i + 1, name, (unsigned long long)z, (unsigned)end - 1); return GPT_IN_THE_WAY; }
            }
            continue;
        }
        if (a < end && z >= first) {
            snprintf(why, n, "partition %u \"%s\", sectors %llu to %llu", (unsigned)i + 1, name, (unsigned long long)a, (unsigned long long)z);
            return GPT_IN_THE_WAY;
        }
    }
    if (have != (1 << b->own_count) - 1) { snprintf(why, n, "no firmware partition at sector %u", (unsigned)b->own[0].first); return GPT_NOT_OURS; }
    return GPT_OK;
}

/* --------------------------------------------------------------- the writes */

static int kept(const fw_region *r, uint32_t lba) { return lba >= r->keep_lba && lba < r->keep_lba + r->keep_count; }

static uint32_t differ(const fw_region *r, const uint8_t *cur)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < r->count; i++)
        if (!kept(r, r->lba + i) && memcmp(cur + (size_t)i * SEC, r->data + (size_t)i * SEC, SEC)) n++;
    return n;
}

static void add(fw_plan *p, const char *what, uint32_t lba, uint32_t count, const uint8_t *data, const uint8_t *cur, const fw_board *b)
{
    fw_region r = { what, lba, count, data, b->nv_lba, b->nv_count };
    if (differ(&r, cur + (size_t)lba * SEC)) p->r[p->count++] = r;
}

void fw_make_plan(const fw_board *b, const uint8_t *cur, const uint8_t *img, const fw_info *next, fw_plan *p)
{
    const uint8_t *idb = img + (size_t)IDB_LBA * SEC, *two = cur + (size_t)IDB2_LBA * SEC;
    uint32_t n = next->idb_count;
    memset(p, 0, sizeof *p);
    if (memcmp(cur + (size_t)IDB_LBA * SEC, idb, (size_t)n * SEC)) {
        /* The second place, for an idblock that ends before the 4M's FIT at 2048
         * (one limit for all boards), and when an idblock, nothing, or our own torn
         * copy (its first sector is zero) lies there. Anything else stays. */
        if (n <= 960 && (!memcmp(two, "RKNS", 4) || fw_is_empty(two, SEC))) {
            p->second_place = 1;
            add(p, "idblock 2", IDB2_LBA, n, idb, cur, b);
        }
        add(p, "idblock", IDB_LBA, n, idb, cur, b);
    }
    add(p, "FIT", b->fit_lba, next->fit_end - b->fit_lba, img + (size_t)b->fit_lba * SEC, cur, b);
    /* A second FIT, from a firmware with two copies: this tool writes one, so the
     * other must not stay behind as a different version. Last, when the first is whole. */
    static const uint8_t zero[SEC] = { 0 };
    if (b->fit_b && be32(cur + (size_t)b->fit_b * SEC) == 0xd00dfeed) add(p, "FIT 2 off", b->fit_b, 1, zero, cur, b);
}

uint32_t fw_plan_sectors(const fw_plan *p, const uint8_t *cur)
{
    uint32_t n = 0;
    for (int i = 0; i < p->count; i++) n += differ(&p->r[i], cur + (size_t)p->r[i].lba * SEC);
    return n;
}

#define CHUNK 128u      /* sectors */

static int read_region(disk *d, const fw_region *r, uint8_t *buf)
{
    for (uint32_t i = 0; i < r->count; i += CHUNK) {
        uint32_t n = r->count - i < CHUNK ? r->count - i : CHUNK;
        if (d->read(d, r->lba + i, buf + (size_t)i * SEC, n)) return -1;
    }
    return 0;
}

/* one sector, flushed, read back */
static int put_mark(disk *d, uint32_t lba, const uint8_t *s, uint8_t *tmp)
{
    for (int k = 0; k < 3; k++)
        if (!d->write(d, lba, s, 1) && !d->flush(d) && !d->read(d, lba, tmp, 1) && !memcmp(s, tmp, SEC)) return 0;
    return -1;
}

static int write_region(disk *d, const fw_region *r, uint8_t *buf, void (*progress)(uint32_t, uint32_t), uint32_t total, uint32_t *wrote)
{
    static const uint8_t zero[SEC] = { 0 };
    if (read_region(d, r, buf)) return -1;
    if (!differ(r, buf)) return 0;
    if (memcmp(buf, zero, SEC) && put_mark(d, r->lba, zero, buf)) return -1;
    for (int k = 0;; k++) {
        uint32_t bad = 0;
        for (uint32_t i = 1; i < r->count;) {
            uint32_t n = 0;
            while (i + n < r->count && n < CHUNK && !kept(r, r->lba + i + n)
                   && memcmp(buf + (size_t)(i + n) * SEC, r->data + (size_t)(i + n) * SEC, SEC)) n++;
            if (!n) { i++; continue; }
            bad += n;
            if (k == 3) return -1;
            if (d->write(d, r->lba + i, r->data + (size_t)i * SEC, n)) return -1;
            i += n;
            if (!k) { *wrote += n; if (progress) progress(*wrote, total); }
        }
        if (!bad) break;
        if (d->flush(d) || read_region(d, r, buf)) return -1;
    }
    if (put_mark(d, r->lba, r->data, buf)) return -1;
    ++*wrote;
    if (progress) progress(*wrote, total);
    return read_region(d, r, buf) || differ(r, buf) ? -1 : 0;
}

int fw_run_plan(disk *d, const fw_plan *p, void (*progress)(uint32_t, uint32_t), uint32_t total, uint32_t *wrote)
{
    uint32_t max = 0;
    int rc = 0;
    *wrote = 0;
    for (int i = 0; i < p->count; i++) if (p->r[i].count > max) max = p->r[i].count;
    if (!max) return 0;
    uint8_t *buf = malloc((size_t)max * SEC);
    if (!buf) return -1;
    for (int i = 0; i < p->count && !rc; i++) rc = write_region(d, &p->r[i], buf, progress, total, wrote);
    free(buf);
    return rc;
}

/* ------------------------------------------------------------ SHA256SUMS.txt */

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int sums_check(const char *t, const char *name, const uint8_t hash[32])
{
    size_t nl = strlen(name);
    while (*t) {
        size_t n = strcspn(t, "\r\n");
        if (n == 66 + nl && t[64] == ' ' && (t[65] == ' ' || t[65] == '*') && !memcmp(t + 66, name, nl)) {
            for (int i = 0; i < 32; i++) {
                int a = hexval(t[2 * i]), b = hexval(t[2 * i + 1]);
                if (a < 0 || b < 0 || (uint8_t)(a << 4 | b) != hash[i]) return 0;
            }
            return 1;
        }
        t += n;
        t += strspn(t, "\r\n");
    }
    return -1;
}

/* --------------------------------------------------------------------- JSON */

static const char *ws(const char *p) { return p + strspn(p, " \t\r\n"); }

/* past the string that starts at p, or NULL */
static const char *past_str(const char *p)
{
    for (p++; *p && *p != '"'; p++)
        if (*p == '\\' && !*++p) return NULL;
    return *p ? p + 1 : NULL;
}

static const char *past(const char *p)
{
    int depth = 0;
    do {
        if (*p == '"') { if (!(p = past_str(p))) return NULL; continue; }
        if (!*p) return NULL;
        if (*p == '{' || *p == '[') depth++;
        else if (*p == '}' || *p == ']') depth--;
        else if (!depth) return p + strcspn(p, ",]} \t\r\n");
        p++;
    } while (depth > 0);
    return p;
}

const char *js_get(const char *o, const char *key)
{
    size_t kl = strlen(key);
    if (!o || *(o = ws(o)) != '{') return NULL;
    o = ws(o + 1);
    while (*o == '"') {
        const char *k = o + 1, *e = past_str(o);
        if (!e) return NULL;
        size_t n = (size_t)(e - 1 - k);
        e = ws(e);
        if (*e != ':') return NULL;
        e = ws(e + 1);
        if (n == kl && !memcmp(k, key, n)) return e;
        if (!(e = past(e))) return NULL;
        o = ws(e);
        if (*o != ',') return NULL;
        o = ws(o + 1);
    }
    return NULL;
}

const char *js_first(const char *a)
{
    if (!a || *(a = ws(a)) != '[') return NULL;
    a = ws(a + 1);
    return *a && *a != ']' ? a : NULL;
}

const char *js_next(const char *v)
{
    if (!(v = past(v)) || *(v = ws(v)) != ',') return NULL;
    v = ws(v + 1);
    return *v ? v : NULL;
}

int js_str(const char *v, char *out, size_t n)
{
    size_t k = 0;
    out[0] = 0;
    if (!v || *v != '"') return 0;
    for (v++; *v && *v != '"'; v++) {
        if (*v == '\\' || k + 1 >= n) { out[0] = 0; return 0; }     /* nothing we read has an escape */
        out[k++] = *v;
    }
    out[k] = 0;
    return *v == '"';
}

int js_true(const char *v) { return v && !strncmp(v, "true", 4); }

/* only our own release's files, and only characters a shell leaves alone */
static int good_url(const char *u, const char *repo)
{
    char want[128];
    int n = snprintf(want, sizeof want, "https://github.com/%s/releases/download/", repo);
    return !strncmp(u, want, (size_t)n) && !strstr(u, "..")
        && !u[strspn(u, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._/:%+-")];
}

int fw_pick_release(const char *json, const fw_board *b, fw_release *out)
{
    int found = 0;
    memset(out, 0, sizeof *out);
    for (const char *r = js_first(json); r; r = js_next(r)) {
        fw_release c;
        char name[128], url[300];
        memset(&c, 0, sizeof c);
        c.pre = js_true(js_get(r, "prerelease"));
        if (js_true(js_get(r, "draft")) || !js_str(js_get(r, "tag_name"), c.tag, sizeof c.tag) || !strcmp(c.tag, "ci")) continue;
        if (c.tag[strspn(c.tag, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-")]) continue;
        for (const char *a = js_first(js_get(r, "assets")); a; a = js_next(a)) {
            if (!js_str(js_get(a, "name"), name, sizeof name) || !js_str(js_get(a, "browser_download_url"), url, sizeof url) || !good_url(url, b->repo)) continue;
            if (fw_asset_matches(b, name)) strcpy(c.image, url);
            else if (!strcmp(name, "SHA256SUMS.txt")) strcpy(c.sums, url);
            else if (!strcmp(name, "FEATURES.json")) strcpy(c.features, url);
        }
        if (!c.image[0] || !c.sums[0] || (c.pre && found)) continue;
        *out = c;
        found = 1;
        if (!c.pre) break;      /* the list is newest first */
    }
    return found;
}
