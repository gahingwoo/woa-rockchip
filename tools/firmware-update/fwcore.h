/*
 * fwcore: what rockchip-firmware-update knows about a UEFI firmware image, the
 * partition table and the order of the writes. No operating system in here: the
 * disk is a struct of functions, so the tests run the same code on a file.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef FWCORE_H
#define FWCORE_H

#include <stddef.h>
#include <stdint.h>

#define SEC 512u
#define IDB_LBA 64u
#define IDB2_LBA 1088u          /* the BootROM's next place: 64 + 1024 */

typedef struct {
    uint32_t first;             /* first sector */
    uint32_t last;              /* last sector, 0: any */
    const char *name;           /* GPT name, NULL: any */
} fw_part;

typedef struct {
    const char *id, *title;
    const char *repo;
    const char *asset_head, *asset_tail;    /* the release file: head...tail */
    const char *features_key;               /* its key in FEATURES.json */
    const char *smbios;                     /* part of SMBIOS SystemProductName */
    const char *compatible;                 /* device tree */
    const char *fit_desc;                   /* the FIT's default configuration */
    const char *stamp;                      /* part of the version string, UTF-16 in the image */
    const char *main_image;                 /* the FIT image with EDK2 */
    uint32_t fit_lba, nv_lba, nv_count;
    uint32_t fit_b;             /* where a second FIT's header would be, 0: no such place */
    uint32_t end;                           /* first sector past the firmware's area; the copy ends here */
    fw_part own[2];                         /* the firmware's own partitions, all have to be there */
    int own_count;
} fw_board;

extern const fw_board fw_boards[];
extern const int fw_board_count;
const fw_board *fw_board_by_id(const char *id);
/* the board whose release file has this name, or NULL */
const fw_board *fw_board_by_asset(const char *name);
int fw_asset_matches(const fw_board *b, const char *name);

typedef struct disk {
    uint64_t sectors;
    int (*read)(struct disk *, uint64_t lba, void *buf, uint32_t count);          /* 0: good */
    int (*write)(struct disk *, uint64_t lba, const void *buf, uint32_t count);   /* 0: good */
    int (*flush)(struct disk *);
    void *priv;
} disk;

void sha256(const void *data, size_t len, uint8_t out[32]);
uint32_t crc32_ieee(const void *data, size_t len);

/* The firmware found in a buffer that holds the medium's sectors 0..end-1. */
typedef enum { FW_OK = 0, FW_NO_FIT, FW_BAD } fw_state;
typedef struct {
    fw_state state;
    const fw_board *board;      /* by the FIT, NULL: none of ours */
    char desc[64];              /* the FIT's configuration */
    char version[80];           /* "" when it is not in there */
    uint32_t idb_count;         /* sectors of the idblock, 0: not whole */
    uint32_t fit_end;           /* first sector past the FIT and its images, the settings aside */
    uint32_t nv_lba, nv_count;
    char why[160];              /* English, for FW_NO_FIT and FW_BAD */
} fw_info;
void fw_inspect(const uint8_t *m, uint32_t sectors, const fw_board *b, fw_info *out);
/* length of a whole idblock (every SHA-256 right) at `lba`, else 0 */
uint32_t fw_idb_sectors(const uint8_t *m, uint32_t sectors, uint32_t lba);
/* the version string of this board's EDK2 lies where the FIT belongs, whatever its header looks like */
int fw_has_stamp(const uint8_t *m, const fw_board *b);
int fw_is_store(const uint8_t *sector);     /* a UEFI variable store starts here */
int fw_is_empty(const uint8_t *p, size_t n);

/* 0: the table leaves [first, end) to the firmware; else a reason in `why`. */
typedef enum { GPT_OK = 0, GPT_NONE, GPT_NOT_OURS, GPT_IN_THE_WAY } gpt_result;
gpt_result fw_check_gpt(const uint8_t *m, const fw_board *b, uint32_t first, uint32_t end, char *why, size_t n);

/* One region of the write: its first sector ("the mark") goes away first and comes back last. */
typedef struct {
    const char *what;
    uint32_t lba, count;
    const uint8_t *data;
    uint32_t keep_lba, keep_count;          /* never read as wrong, never written */
} fw_region;
typedef struct {
    fw_region r[4];
    int count;
    int second_place;           /* the idblock is written to its second place too */
} fw_plan;
/* `cur` and `img` hold sectors 0..end-1 of the medium and of the new firmware. */
void fw_make_plan(const fw_board *b, const uint8_t *cur, const uint8_t *img, const fw_info *next, fw_plan *p);
/* sectors that differ, over all regions */
uint32_t fw_plan_sectors(const fw_plan *p, const uint8_t *cur);
/* 0: written and read back the same. `wrote` counts what was sent to the medium. */
int fw_run_plan(disk *d, const fw_plan *p, void (*progress)(uint32_t done, uint32_t total), uint32_t total, uint32_t *wrote);

/* SHA256SUMS.txt: 1 found and equal, 0 found and different, -1 not listed */
int sums_check(const char *text, const char *name, const uint8_t hash[32]);

/* a little JSON: pointers into the text, NULL when it is not there */
const char *js_get(const char *obj, const char *key);
const char *js_first(const char *arr);
const char *js_next(const char *val);
int js_str(const char *val, char *out, size_t n);   /* 1: it was a string that fits */
int js_true(const char *val);

typedef struct { char tag[64], image[300], sums[300], features[300]; int pre; } fw_release;
/* the newest release with this board's file and SHA256SUMS.txt; a pre-release only when there is no other */
int fw_pick_release(const char *json, const fw_board *b, fw_release *out);

#endif
