/*
 * host.c - test of the virtual display's modes, EDID and policy (run.sh)
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include <stdio.h>
#include <string.h>
#include "../../../drivers/video/rkvdisplay/modes.h"
#include "../../../drivers/video/rkvdisplay/policy.h"

static int failed;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failed++; } } while (0)

static void timing(uint32_t w, uint32_t h, uint32_t ht, uint32_t vt, uint32_t clk)
{
    VD_TIMING t;
    int i = vd_mode_find(w, h);

    CHECK(i >= 0);
    if (i < 0) return;
    vd_mode_timing((unsigned)i, &t);
    if (t.HTotal != ht || t.VTotal != vt || t.PixelClock != clk) {
        printf("FAIL %ux%u: %u %u %u, expected %u %u %u\n", w, h, t.HTotal, t.VTotal, t.PixelClock, ht, vt, clk);
        failed++;
    }
}

static void modes(const char *dir)
{
    uint8_t e[VD_EDID_SIZE];

    /* the published CVT reduced blanking timings (cvt -r) */
    timing(2560, 1440, 2720, 1481, 241500000);
    timing(1920, 1200, 2080, 1235, 154000000);
    timing(1920, 1080, 2080, 1111, 138500000);
    timing(1680, 1050, 1840, 1080, 119000000);
    timing(1440, 900, 1600, 926, 88750000);
    timing(1024, 768, 1184, 790, 56000000);
    CHECK(vd_mode_find(640, 480) == -1);
    CHECK(vd_mode_default() == (unsigned)vd_mode_find(1920, 1080));
    for (unsigned i = 0; i < vd_mode_count(); i++) {
        VD_TIMING t;
        double hz;
        char name[256];
        FILE *f;

        vd_mode_timing(i, &t);
        hz = (double)t.PixelClock / ((double)t.HTotal * t.VTotal);
        CHECK(hz > 59.7 && hz <= 60.0);
        CHECK(t.Width <= 2560 && t.Height <= 1440);
        vd_edid_make(i, e);
        CHECK(vd_edid_mode(e, sizeof e) == (int)i);
        CHECK(vd_edid_mode(e, 127) == -1);
        e[127] ^= 1;
        CHECK(vd_edid_mode(e, sizeof e) == -1);
        e[127] ^= 1;
        snprintf(name, sizeof name, "%s/%ux%u.bin", dir, t.Width, t.Height);
        f = fopen(name, "wb");
        CHECK(f && fwrite(e, 1, sizeof e, f) == sizeof e);
        if (f) fclose(f);
    }
    memset(e, 0, sizeof e);
    CHECK(vd_edid_mode(e, sizeof e) == -1);
    CHECK(vd_edid_mode(0, 0) == -1);
}

static void policy(void)
{
    uint32_t w;
    VD_POLICY p = { .mode = 0, .now = 100000, .started = 100000, .changed = 100000, .starting = 1 };

    /* off, and off again after errors */
    CHECK(vd_want(&p, &w) == 0 && w == VD_FOREVER);
    p.mode = 1; p.given_up = 1;
    CHECK(vd_want(&p, &w) == 0 && w == VD_FOREVER);
    p.given_up = 0;

    /* on, at boot: 10 s for a real monitor, 1.5 s once there is one */
    CHECK(vd_want(&p, &w) == 0 && w == VD_START_MS);
    p.now += VD_START_MS;
    CHECK(vd_want(&p, &w) == 1);
    p.now = p.started + 4000; p.real = 1; p.changed = p.started + 3000;
    CHECK(vd_want(&p, &w) == 0 && w == 500);
    p.now += 500;
    CHECK(vd_want(&p, &w) == 1);
    /* a real one that flaps does not hold it back for ever */
    p.now = p.started + VD_START_MS; p.changed = p.now - 1;
    CHECK(vd_want(&p, &w) == 1);
    /* on by the tool: at once, and whatever real monitors do */
    p.starting = 0; p.now = p.changed = p.started;
    CHECK(vd_want(&p, &w) == 1 && w == VD_FOREVER);

    /* auto at boot: a real monitor in time, never plugged in */
    p.mode = 2; p.starting = 1; p.real = 0; p.connected = 0;
    p.now = p.changed = p.started;
    CHECK(vd_want(&p, &w) == 0 && w == VD_START_MS);
    p.real = 1; p.now += 2000; p.changed = p.now;
    CHECK(vd_want(&p, &w) == 0 && w == VD_FOREVER);
    /* headless */
    p.real = 0; p.changed = p.started; p.now = p.started + VD_START_MS;
    CHECK(vd_want(&p, &w) == 1);
    p.connected = 1;
    CHECK(vd_want(&p, &w) == 1 && w == VD_FOREVER);
    /* a real monitor comes back: kept 1.5 s, then gone */
    p.now += 50000; p.real = 1; p.changed = p.now;
    CHECK(vd_want(&p, &w) == 1 && w == VD_CAME_MS);
    p.now += VD_CAME_MS;
    CHECK(vd_want(&p, &w) == 0);
    p.connected = 0;
    /* and goes: 3 s, a blink changes nothing */
    p.real = 0; p.changed = p.now;
    CHECK(vd_want(&p, &w) == 0 && w == VD_GONE_MS);
    p.now += 1000; p.real = 1; p.changed = p.now;
    CHECK(vd_want(&p, &w) == 0 && w == VD_FOREVER);
}

static void failures(void)
{
    VD_FAILS f;
    uint64_t t = 5000;
    int i;

    vd_fails_reset(&f, 0);
    for (i = 0; i < 100; i++)   /* one every 20 s: never */
        CHECK(vd_fail(&f, t += 20000, 0) == VD_RETRY);
    vd_fails_reset(&f, 0);
    for (i = 0; i < VD_FAIL_LIMIT - 1; i++)
        CHECK(vd_fail(&f, t += 10, 0) == VD_RETRY);
    CHECK(vd_fail(&f, t += 10, 0) == VD_GO_SOFTWARE);
    /* Windows may still hand out the GPU: that ends too */
    for (i = 0; i < VD_FAIL_LIMIT - 1; i++)
        CHECK(vd_fail(&f, t += 10, 0) == VD_RETRY);
    CHECK(vd_fail(&f, t += 10, 0) == VD_GIVE_UP);
    vd_fails_reset(&f, 0);
    for (i = 0; i < VD_FAIL_LIMIT - 1; i++)
        CHECK(vd_fail(&f, t += 10, 1) == VD_RETRY);
    CHECK(vd_fail(&f, t += 10, 1) == VD_GIVE_UP);
}

int main(int argc, char **argv)
{
    modes(argc > 1 ? argv[1] : ".");
    policy();
    failures();
    printf(failed ? "%d FAILED\n" : "PASS\n", failed);
    return failed != 0;
}
