/*
 * rkvencmft.h - names shared by the encoder MFT and its tool
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef RKVENCMFT_H
#define RKVENCMFT_H

/* One DLL, two encoders. H.264: {FF41F06F-51EC-49A6-AEA7-8B8142A3A809} */
static const GUID CLSID_RkVideoEncoder =
    { 0xff41f06f, 0x51ec, 0x49a6, { 0xae, 0xa7, 0x8b, 0x81, 0x42, 0xa3, 0xa8, 0x09 } };
/* HEVC: {5B0E6B0C-6D0F-4C53-9A0B-6A7F3C1E2D58} */
static const GUID CLSID_RkHevcEncoder =
    { 0x5b0e6b0c, 0x6d0f, 0x4c53, { 0x9a, 0x0b, 0x6a, 0x7f, 0x3c, 0x1e, 0x2d, 0x58 } };

#define RKM_CLSID_TEXT  L"{FF41F06F-51EC-49A6-AEA7-8B8142A3A809}"
#define RKM_NAME        L"Rockchip H.264 Encoder MFT"
#define RKM_URL         L"rkvenc-h264-encoder"
#define RKM_HEVC_CLSID_TEXT L"{5B0E6B0C-6D0F-4C53-9A0B-6A7F3C1E2D58}"
#define RKM_HEVC_NAME   L"Rockchip HEVC Encoder MFT"
#define RKM_HEVC_URL    L"rkvenc-hevc-encoder"
/* Media Foundation ties an encoder to a graphics adapter by this text: VEN_
 * and the adapter's DXGI VendorId in hex. Our display drivers' ID is the
 * four letters RKCP. */
#define RKM_VENDOR      L"VEN_50434B52"
#define RKM_DLL         L"rkvencmft.dll"
#define RKM_FOLDER      L"rkvencmft"        /* in Program Files (the DLL) and ProgramData (logs, only when asked for) */

#endif
