/*
 * mftenctest.h - names shared by the test encoder and its tool
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef MFTENCTEST_H
#define MFTENCTEST_H

/* {6A0B3F52-9E0D-4D0B-9C52-3588E0C0DE01} */
static const GUID CLSID_RkTestEncoder =
    { 0x6a0b3f52, 0x9e0d, 0x4d0b, { 0x9c, 0x52, 0x35, 0x88, 0xe0, 0xc0, 0xde, 0x01 } };

#define RKT_CLSID_TEXT  L"{6A0B3F52-9E0D-4D0B-9C52-3588E0C0DE01}"
#define RKT_NAME        L"rkvenc test encoder (grey pictures)"
#define RKT_URL         L"rkvenc-test-encoder"
/* Media Foundation ties an encoder to a graphics adapter by this text: VEN_
 * and the adapter's DXGI VendorId in hex. Our display drivers' ID is the
 * four letters RKCP. "VEN_RKCP" itself does not match. */
#define RKT_VENDOR      L"VEN_50434B52"
#define RKT_DLL         L"rkenctestmft.dll"
#define RKT_FOLDER      L"rkenctest"        /* in Program Files (the DLL) and ProgramData (the logs) */

#endif
