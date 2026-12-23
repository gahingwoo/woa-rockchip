/*
 * rkvenc_ioctl.h - the interface of rkvenc.sys
 *
 * A caller names buffers by handle and says what to encode. It never sees
 * or gives an address, and cannot read or write a register: the driver
 * builds the register file itself (lib/). Include after
 * <windows.h> or <ntddk.h>.
 *
 * Each open handle is one H.264 or HEVC stream. The driver keeps its last
 * reconstructed picture and counts the pictures.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only OR MIT
 */

#ifndef RKVENC_IOCTL_H
#define RKVENC_IOCTL_H

#define RKVENC_DOS_NAME             L"\\DosDevices\\RKVENC"
#define RKVENC_USER_PATH            L"\\\\.\\RKVENC"
#define RKVENC_INTERFACE_VERSION    3u

#define RKVENC_DEVICE_TYPE          0x8580u
#define IOCTL_RKVENC_GET_INFO  CTL_CODE(RKVENC_DEVICE_TYPE, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_RKVENC_ALLOC     CTL_CODE(RKVENC_DEVICE_TYPE, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define IOCTL_RKVENC_FREE      CTL_CODE(RKVENC_DEVICE_TYPE, 0x802, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define IOCTL_RKVENC_ENCODE    CTL_CODE(RKVENC_DEVICE_TYPE, 0x803, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)

#define IOCTL_RKVENC_HEADERS   CTL_CODE(RKVENC_DEVICE_TYPE, 0x804, METHOD_BUFFERED, FILE_READ_ACCESS)

typedef struct RKVENC_INFO {
    unsigned int interface_version;
    unsigned int hw_version;            /* register 0; 0x50603312 on the RK3588 */
    unsigned int iommu;                 /* 1: translation is on. 0: nothing can be encoded */
    unsigned int mmu_status[2];
    unsigned int interrupts;            /* encoder interrupts seen */
    unsigned int mmu_faults;
    unsigned int last_irq;
    unsigned int last_fault;            /* IO address */
    unsigned int encodes, failures;
    unsigned int resets, reset_failures;
    unsigned int stopped;               /* 1: a reset failed, no more encodes until a restart */
    unsigned int pages;                 /* 4 KiB pages the encoder can reach now */
} RKVENC_INFO;

typedef struct RKVENC_ALLOC_IN {
    unsigned int size;                  /* rounded up to 4 KiB, at most 64 MiB */
    unsigned int reserved;              /* 0 */
} RKVENC_ALLOC_IN;

typedef struct RKVENC_ALLOC_OUT {
    unsigned int handle;
    unsigned int size;
    unsigned long long user_va;         /* in the calling process, write combined */
} RKVENC_ALLOC_OUT;

typedef struct RKVENC_FREE_IN {
    unsigned int handle;
} RKVENC_FREE_IN;

/* flags */
#define RKVENC_FLAG_IDR     0x1         /* an IDR picture; without it a P picture */
#define RKVENC_FLAG_REDO    0x2         /* the last picture again, in its place, e.g. at another QP */
#define RKVENC_FLAG_STILL   0x4         /* H.264: tuned for still scenes; both: adaptive QP */
#define RKVENC_FLAG_ALL     0x7

/* profile_idc, which also says H.264 or HEVC */
#define RKVENC_PROFILE_HEVC_MAIN    1
#define RKVENC_PROFILE_BASELINE     66
#define RKVENC_PROFILE_MAIN         77
#define RKVENC_PROFILE_HIGH         100

/* One picture. */
typedef struct RKVENC_ENCODE_IN {
    unsigned int flags;
    unsigned int source;                /* handle: NV12, chroma right after stride * height bytes */
    unsigned int bitstream;             /* handle */
    unsigned int width, height;         /* 64 to 4096, even */
    unsigned int stride;                /* bytes, a multiple of 16 */
    unsigned int profile_idc;           /* RKVENC_PROFILE_* */
    unsigned int level_idc;             /* 10 * level, 0: from the picture size */
    unsigned int qp;                    /* 0 to 51 */
    /*
     * 0: the whole picture uses qp. Otherwise the core moves the QP row by
     * row (of macroblocks, or of HEVC CTUs), by up to qp_range (1 to 15) within qp_min to qp_max, to come
     * close to target_bits for the picture.
     */
    unsigned int qp_range;
    unsigned int qp_min, qp_max;
    unsigned int target_bits;
} RKVENC_ENCODE_IN;

#define RKVENC_OK               0
#define RKVENC_BAD_PARAMETERS   1       /* detail: V580_Result */
#define RKVENC_NOT_READY        2       /* no IOMMU, no interrupt, or stopped */
#define RKVENC_HW_ERROR         3       /* irq says which */
#define RKVENC_TIMEOUT          4
#define RKVENC_MMU_FAULT        5       /* detail: IO address */
#define RKVENC_NEED_IDR         6       /* no last picture of this size, profile and level */

#define RKVENC_HEADER_BYTES     128

/* The parameter sets (HEVC: VPS, SPS, PPS; H.264: SPS, PPS) that such pictures get, before one is encoded. */
typedef struct RKVENC_HEADERS_IN {
    unsigned int width, height, profile_idc, level_idc;     /* as in RKVENC_ENCODE_IN */
} RKVENC_HEADERS_IN;

typedef struct RKVENC_HEADERS_OUT {
    unsigned int header_bytes;          /* 0: not a stream the encoder makes */
    unsigned char headers[RKVENC_HEADER_BYTES];
} RKVENC_HEADERS_OUT;

typedef struct RKVENC_ENCODE_OUT {
    unsigned int result;
    unsigned int detail;
    unsigned int irq;                   /* interrupt status, V580_INT_* */
    unsigned int slice_bytes;           /* at the start of the bitstream buffer */
    unsigned int qp_sum;                /* over qp_blocks blocks of the picture */
    unsigned int qp_blocks;
    unsigned int elapsed_us;            /* start to completion */
    unsigned int reset;                 /* after a failure: 0 reset, else the firmware's answer */
    unsigned int idr;                   /* 1: this is an IDR picture */
    unsigned int header_bytes;          /* 0 for a P picture */
    unsigned char headers[RKVENC_HEADER_BYTES];     /* the parameter sets, to go in front of the slice */
} RKVENC_ENCODE_OUT;

#endif
