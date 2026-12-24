/*
 * camtest.exe - talk to rkimx415.sys (IMX415 camera, step 1)
 *
 *   camtest            what the driver found when it started
 *   camtest probe      power cycle the module and read the sensor id again
 *   camtest sweep      probe with all 8 pin polarities and say which answer
 *   camtest probe N    probe with polarity N (bit 0 reset, bit 1 power-down,
 *                      bit 2 supply enable; set = high while running)
 *
 * Exit code 0 when an IMX415 answered, 1 when not, 2 on a tool error.
 * Run it as administrator.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <windows.h>
#include <winioctl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "..\..\drivers\camera\rkimx415\imx415.h"
#include "..\..\drivers\camera\rkimx415\rkimx415_ioctl.h"

static HANDLE g_dev = INVALID_HANDLE_VALUE;

static int Show(const RKIMX415_INFO *info)
{
    int found = info->IdStatus == 0 && info->Model == IMX415_CHIP_ID;

    printf("polarity %u (reset %s, pwdn %s, supply %s while running): ",
           info->RunHigh,
           (info->RunHigh & IMX415_RUN_HIGH_RESET) ? "high" : "low",
           (info->RunHigh & IMX415_RUN_HIGH_PWDN) ? "high" : "low",
           (info->RunHigh & IMX415_RUN_HIGH_POWER) ? "high" : "low");
    if (info->I2cUsed == 0xFFFFFFFFu) {
        printf("no answer on I2C (status 0x%08X)\n", info->IdStatus);
    } else {
        printf("address index %u, SENSOR_INFO 0x%04X, model 0x%03X: %s\n",
               info->I2cUsed, info->SensorInfo, info->Model,
               found ? "IMX415" : "not an IMX415");
    }
    return found;
}

static int Probe(unsigned int runHigh, RKIMX415_INFO *info)
{
    RKIMX415_PROBE req;
    DWORD got = 0;

    req.RunHigh = runHigh;
    req.LeaveOn = 0;
    memset(info, 0, sizeof(*info));
    if (!DeviceIoControl(g_dev, IOCTL_RKIMX415_PROBE, &req, sizeof(req), info, sizeof(*info), &got, NULL) ||
        got < sizeof(*info)) {
        fprintf(stderr, "PROBE failed (error %lu)\n", GetLastError());
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    RKIMX415_INFO info;
    DWORD got = 0;
    int found = 0;

    g_dev = CreateFileW(RKIMX415_USER_PATH, GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (g_dev == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        fprintf(stderr, "cannot open %ls (error %lu)%s\n", RKIMX415_USER_PATH, e,
                e == ERROR_ACCESS_DENIED ? ": run as administrator" :
                e == ERROR_FILE_NOT_FOUND ? ": is rkimx415 installed, and is the camera option on in the firmware setup?" : "");
        return 2;
    }
    memset(&info, 0, sizeof(info));
    if (!DeviceIoControl(g_dev, IOCTL_RKIMX415_GET_INFO, NULL, 0, &info, sizeof(info), &got, NULL) ||
        got < sizeof(info) || info.Version != RKIMX415_INTERFACE_VERSION) {
        fprintf(stderr, "GET_INFO failed (error %lu, version %u)\n", GetLastError(), info.Version);
        return 2;
    }
    printf("rkimx415: %u I2C addresses, %u GPIO lines\n", info.I2cTargets, info.Gpios);

    if (argc >= 2 && strcmp(argv[1], "sweep") == 0) {
        unsigned int p;

        for (p = 0; p <= IMX415_RUN_HIGH_ALL; p++) {
            if (!Probe(p, &info)) {
                return 2;
            }
            found |= Show(&info);
        }
    } else if (argc >= 2 && strcmp(argv[1], "probe") == 0) {
        unsigned int p = argc >= 3 ? (unsigned int)strtoul(argv[2], NULL, 0) : info.RunHigh;

        if (p > IMX415_RUN_HIGH_ALL || !Probe(p, &info)) {
            fprintf(stderr, "polarity is 0..7\n");
            return 2;
        }
        found = Show(&info);
    } else if (argc >= 2) {
        fprintf(stderr, "usage: camtest [probe [0..7] | sweep]\n");
        return 2;
    } else {
        found = Show(&info);
    }
    CloseHandle(g_dev);
    return found ? 0 : 1;
}
