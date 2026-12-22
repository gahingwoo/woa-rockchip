/*
 * rkvencmft.h - names shared by the encoder MFT and its tool
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: MIT
 */

#ifndef RKVENCMFT_H
#define RKVENCMFT_H

/* {FF41F06F-51EC-49A6-AEA7-8B8142A3A809} */
static const GUID CLSID_RkVideoEncoder =
    { 0xff41f06f, 0x51ec, 0x49a6, { 0xae, 0xa7, 0x8b, 0x81, 0x42, 0xa3, 0xa8, 0x09 } };

#define RKM_CLSID_TEXT  L"{FF41F06F-51EC-49A6-AEA7-8B8142A3A809}"
#define RKM_NAME        L"Rockchip H.264 Encoder MFT"
#define RKM_URL         L"rkvenc-h264-encoder"
/* Media Foundation ties an encoder to a graphics adapter by this text: VEN_
 * and the adapter's DXGI VendorId in hex. Our display drivers' ID is the
 * four letters RKCP. */
#define RKM_VENDOR      L"VEN_50434B52"
#define RKM_DLL         L"rkvencmft.dll"
#define RKM_FOLDER      L"rkvencmft"        /* in Program Files (the DLL) and ProgramData (logs, only when asked for) */

#endif
