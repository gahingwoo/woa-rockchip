/*
 * cx_padded.h - a structure for WiFiCx, with zeros behind it
 *
 * A structure with a Size field grows with each WiFiCx version, and a newer
 * WiFiCx has to look at Size before it reads the newer fields. Windows 11
 * 26100 does not always (seen in wificx.sys 10.0.26100.4202): for a driver
 * that declares WDI 2.0.5 or later, WifiDeviceSetStationCapabilities takes
 * NumAkmsSupported and AkmsList, 0x88 and 0x90 of the WiFiCx 1.2 structure,
 * and copies the list. The 1.0 structure ends at 0x88. What it took was the
 * stack behind it, and rtw8852bewifi took Windows down at its first start.
 * 10.0.26100.9549 checks Size.
 *
 * So every WIFI_ structure with a Size is made like this:
 *
 *     CX_PADDED<WIFI_STATION_CAPABILITIES> staPad;
 *     WIFI_STATION_CAPABILITIES &sta = staPad.Value;
 *
 *     sta.Size = sizeof(sta);
 *
 * Where several of them meet in one function they go into a block from the
 * pool: each is more than 256 bytes.
 *
 * Size stays that of the version the driver is built for; a field read too
 * far is 0: no entries, no list, not supported. tools/checks/cxstruct.py
 * finds one that is not. NetAdapterCx needs none of this: it refuses any
 * Size but its own.
 *
 * C++ with no headers, shared by the drivers and tools/cxpadtest.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#pragma once

/* the largest one grew by 0x30 bytes from 1.0 to 1.2 */
#define CX_PAD_BYTES 0x100u

template<class T>
struct CX_PADDED
{
    T Value = {};
    unsigned char Zeros[CX_PAD_BYTES] = {};

    CX_PADDED()
    {
        /* volatile, once more: nothing here reads Zeros, so the compiler could
         * leave out the writes above, and the gaps inside T are zero too */
        unsigned char volatile *p = reinterpret_cast<unsigned char volatile *>(this);

        static_assert(sizeof(CX_PADDED) >= sizeof(T) + CX_PAD_BYTES, "no zeros behind it");
        for (unsigned i = 0; i < sizeof(*this); i++) {
            p[i] = 0;
        }
    }
};
