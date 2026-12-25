/*
 * imx415test.c - host test of imx415.h, the plain C parts of rkimx415
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stdio.h>
#include <string.h>

#include "../rkimx415/imx415.h"
#include "../rkimx415/rkimx415_ioctl.h"

static int g_fail;

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

/* The pins as a model: apply the steps and record the order of changes. */
static void Apply(const IMX415_STEP *s, unsigned int n, unsigned char pins[IMX415_LINE_COUNT],
                  unsigned char order[IMX415_LINE_COUNT])
{
    unsigned int i;

    for (i = 0; i < n; i++) {
        CHECK(s[i].Line < IMX415_LINE_COUNT);
        CHECK(s[i].Level <= 1);
        CHECK(s[i].DelayUs >= 1000);
        pins[s[i].Line] = s[i].Level;
        order[i] = s[i].Line;
    }
}

int main(void)
{
    unsigned char a[2], raw[2], pins[IMX415_LINE_COUNT], order[IMX415_LINE_COUNT];
    IMX415_STEP s[IMX415_LINE_COUNT];
    unsigned int p, n, line;

    /* Register addresses go out high byte first. */
    Imx415RegAddress(IMX415_REG_SENSOR_INFO, a);
    CHECK(a[0] == 0x3F && a[1] == 0x12);
    Imx415RegAddress(IMX415_REG_MODE, a);
    CHECK(a[0] == 0x30 && a[1] == 0x00);

    /* SENSOR_INFO is little endian, and only 12 bits are the model. */
    raw[0] = 0x14; raw[1] = 0x05;
    CHECK(Imx415Model(raw) == 0x514 && Imx415IsImx415(raw));
    raw[1] = 0xF5;
    CHECK(Imx415Model(raw) == 0x514 && Imx415IsImx415(raw));
    raw[0] = 0x05; raw[1] = 0x14;               /* bytes swapped */
    CHECK(!Imx415IsImx415(raw));
    raw[0] = 0x00; raw[1] = 0x00;               /* bus held low */
    CHECK(!Imx415IsImx415(raw));
    raw[0] = 0xFF; raw[1] = 0xFF;               /* bus floating */
    CHECK(!Imx415IsImx415(raw));

    /* Every polarity: up ends on the run levels, down on the opposite. */
    for (p = 0; p <= IMX415_RUN_HIGH_ALL; p++) {
        memset(pins, 0xEE, sizeof(pins));
        n = Imx415PowerSteps(1, p, s);
        CHECK(n == IMX415_LINE_COUNT);
        Apply(s, n, pins, order);
        for (line = 0; line < IMX415_LINE_COUNT; line++) {
            CHECK(pins[line] == ((p >> line) & 1u));
        }
        /* Supplies first, reset released last. */
        CHECK(order[0] == IMX415_LINE_POWER && order[1] == IMX415_LINE_PWDN &&
              order[2] == IMX415_LINE_RESET);
        CHECK(s[2].DelayUs >= IMX415_RESET_RELEASE_US);

        n = Imx415PowerSteps(0, p, s);
        Apply(s, n, pins, order);
        for (line = 0; line < IMX415_LINE_COUNT; line++) {
            CHECK(pins[line] == (((p >> line) & 1u) ^ 1u));
        }
        /* Reset asserted first, supplies last. */
        CHECK(order[0] == IMX415_LINE_RESET && order[2] == IMX415_LINE_POWER);
    }

    /* The polarity bits are the line numbers. */
    CHECK(IMX415_RUN_HIGH_RESET == 1u << IMX415_LINE_RESET);
    CHECK(IMX415_RUN_HIGH_PWDN == 1u << IMX415_LINE_PWDN);
    CHECK(IMX415_RUN_HIGH_POWER == 1u << IMX415_LINE_POWER);

    /* The interface: sizes camtest and the driver must agree on. */
    CHECK(sizeof(RKIMX415_INFO) == 40);
    CHECK(sizeof(RKIMX415_PROBE) == 8);
    CHECK(sizeof(RKIMX415_REG) == 8);
    CHECK(IOCTL_RKIMX415_PROBE != IOCTL_RKIMX415_GET_INFO);

    printf(g_fail ? "imx415test: %d FAILED\n" : "imx415test: all passed\n", g_fail);
    return g_fail != 0;
}
