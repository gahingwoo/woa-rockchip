/*
 * cxpadtest - host test for drivers/include/cx_padded.h: what a newer WiFiCx
 * that does not look at Size reads behind an older structure.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>

#include "../../drivers/include/cx_padded.h"

/* The end of WIFI_STATION_CAPABILITIES, at its real offsets: WiFiCx 1.0
 * (WDK 26100) ends at 0x88, 1.2 goes on to 0xB8. */
struct Sta10 {
    uint32_t Size;
    uint32_t Fields[29];
    uint32_t MaxLinks;              /* 0x78 */
    uint8_t LinksEnabled;
    void *Links;                    /* 0x80 */
};
static_assert(sizeof(Sta10) == 0x88 && offsetof(Sta10, MaxLinks) == 0x78 && offsetof(Sta10, Links) == 0x80, "1.0");

/* WIFI_DEVICE_CAPABILITIES: its size is no multiple of 8 */
struct Dev10 {
    uint32_t Size;
    uint8_t Fields[0x118];
};
static_assert(sizeof(Dev10) == 0x11C, "1.0");

static int bad;

static void check(bool ok, const char *what)
{
    if (!ok) {
        std::printf("FAIL %s\n", what);
        bad = 1;
    }
}

/* NumAkmsSupported and AkmsList as wificx.sys 10.0.26100.4202 takes them */
static uint32_t akmCount(const Sta10 *s)
{
    uint32_t v;
    std::memcpy(&v, reinterpret_cast<const uint8_t *>(s) + 0x88, sizeof(v));
    return v;
}

static uint64_t akmList(const Sta10 *s)
{
    uint64_t v;
    std::memcpy(&v, reinterpret_cast<const uint8_t *>(s) + 0x90, sizeof(v));
    return v;
}

template<class T> static void allZero(const char *what)
{
    /* memory with something in it, as a kernel stack has */
    alignas(16) static uint8_t mem[sizeof(CX_PADDED<T>)];
    unsigned i, set = 0;

    std::memset(mem, 0xA5, sizeof(mem));
    CX_PADDED<T> *p = new (mem) CX_PADDED<T>;
    check(static_cast<void *>(p) == static_cast<void *>(&p->Value), "the structure is not at the start");
    p->Value.Size = sizeof(T);
    for (i = sizeof(uint32_t); i < sizeof(mem); i++) {
        set += mem[i] != 0;
    }
    check(set == 0, what);
}

int main()
{
    allZero<Sta10>("station capabilities: not all zero");
    allZero<Dev10>("device capabilities: not all zero");

    CX_PADDED<Sta10> pad;
    Sta10 &sta = pad.Value;
    sta.Size = sizeof(sta);
    check(sta.Size == 0x88, "Size is not that of the 1.0 structure");
    check(akmCount(&sta) == 0, "WiFiCx 26100 finds an AKM count");
    check(akmList(&sta) == 0, "WiFiCx 26100 finds an AKM list");
    check(0xB8 <= sizeof(Sta10) + CX_PAD_BYTES, "the 1.2 structure does not fit");

    std::printf("cxpadtest: %s\n", bad ? "FAILED" : "all passed");
    return bad;
}
