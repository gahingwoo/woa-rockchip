/*
 * rtkbtprobe.exe - ask the Realtek Bluetooth controller what it runs
 *
 *   rtkbtprobe            local version, ROM version (0xFC6D), key id (0xFC61)
 *   rtkbtprobe --raw      also print each event as it came back
 *
 * Goes through the Windows Bluetooth stack (IOCTL_BTH_GET_LOCAL_INFO and
 * IOCTL_BTH_HCI_VENDOR_COMMAND on the first radio), so it works with the
 * inbox BthUsb alone and with rtkbtusb below it. Run as administrator:
 * BthPort refuses vendor commands otherwise.
 *
 * LMP subversion 0x8852 is the RTL8852B ROM; after rtkbtusb has loaded
 * rtl8852bu_fw.bin it reads as the patch's version instead.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <windows.h>
#include <winioctl.h>
#include <bthdef.h>
#include <bluetoothapis.h>
#include <bthioctl.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma comment(lib, "bthprops.lib")

#define RTK_MFG 0x005D /* Realtek Semiconductor */

static int g_raw;

static void Hex(const char *what, const UCHAR *p, DWORD n)
{
    DWORD i;

    printf("  %s (%lu bytes):", what, n);
    for (i = 0; i < n; i++) {
        printf("%s%02x", (i % 16) ? " " : "\n    ", p[i]);
    }
    printf("\n");
}

/*
 * Sends one vendor command and finds its Command Complete in what comes
 * back. BthPort returns the event with or without a BTH_VENDOR_EVENT_INFO
 * in front, depending on the build; look for 0E <len> <ncmd> <opcode>
 * rather than assume an offset. On success *Ret points at the return
 * parameters (status first) and *RetLen is their length.
 */
static BOOL Vendor(HANDLE radio, USHORT op, const UCHAR *param, UCHAR plen,
                   UCHAR *out, DWORD outSize, const UCHAR **ret, DWORD *retLen)
{
    UCHAR in[64];
    PBTH_VENDOR_SPECIFIC_COMMAND cmd = (PBTH_VENDOR_SPECIFIC_COMMAND)in;
    DWORD inLen = (DWORD)FIELD_OFFSET(BTH_VENDOR_SPECIFIC_COMMAND, Data) + plen;
    DWORD got = 0, i;

    ZeroMemory(in, sizeof(in));
    cmd->ManufacturerId = RTK_MFG;
    cmd->LmpVersion = 0;
    cmd->MatchAnySinglePattern = FALSE;
    cmd->HciHeader.OpCode = op;
    cmd->HciHeader.TotalParameterLength = plen;
    if (plen) {
        memcpy(cmd->Data, param, plen);
    }
    ZeroMemory(out, outSize);
    if (!DeviceIoControl(radio, IOCTL_BTH_HCI_VENDOR_COMMAND, in, inLen, out, outSize, &got, NULL)) {
        printf("  0x%04x: DeviceIoControl failed, error %lu\n", op, GetLastError());
        return FALSE;
    }
    if (g_raw) {
        Hex("event", out, got);
    }
    for (i = 0; i + 6 <= got; i++) {
        if (out[i] == 0x0E && out[i + 3] == (UCHAR)(op & 0xFF) && out[i + 4] == (UCHAR)(op >> 8)
            && out[i + 1] >= 4 && i + 2 + out[i + 1] <= got) {
            *ret = out + i + 5;
            *retLen = (DWORD)out[i + 1] - 3;
            return TRUE;
        }
    }
    printf("  0x%04x: no Command Complete in the %lu bytes returned\n", op, got);
    if (!g_raw) {
        Hex("event", out, got);
    }
    return FALSE;
}

int main(int argc, char **argv)
{
    BLUETOOTH_FIND_RADIO_PARAMS fp = { sizeof(fp) };
    BTH_LOCAL_RADIO_INFO li;
    HANDLE radio = NULL;
    HBLUETOOTH_RADIO_FIND f;
    UCHAR out[512];
    const UCHAR *r;
    DWORD rl, got = 0;
    int rc = 0;
    static const UCHAR secProj[5] = { 0x10, 0xA4, 0xAD, 0x00, 0xB0 }; /* btrtl RTL_SEC_PROJ */

    if (argc > 1 && strcmp(argv[1], "--raw") == 0) {
        g_raw = 1;
    }
    f = BluetoothFindFirstRadio(&fp, &radio);
    if (f == NULL) {
        printf("no Bluetooth radio (error %lu)\n", GetLastError());
        return 2;
    }
    BluetoothFindRadioClose(f);

    ZeroMemory(&li, sizeof(li));
    if (!DeviceIoControl(radio, IOCTL_BTH_GET_LOCAL_INFO, NULL, 0, &li, sizeof(li), &got, NULL)) {
        printf("IOCTL_BTH_GET_LOCAL_INFO failed, error %lu\n", GetLastError());
        CloseHandle(radio);
        return 2;
    }
    printf("radio %012llx\n", (unsigned long long)li.localInfo.address);
    printf("  manufacturer 0x%04x, HCI version %u revision 0x%04x, LMP version %u subversion 0x%04x\n",
           li.radioInfo.mfg, li.hciVersion, li.hciRevision, li.radioInfo.lmpVersion, li.radioInfo.lmpSubversion);
    if (li.radioInfo.mfg != RTK_MFG) {
        printf("not a Realtek controller\n");
        CloseHandle(radio);
        return 3;
    }
    if (li.radioInfo.lmpSubversion == 0x8852) {
        printf("  LMP subversion 0x8852: ROM firmware, no patch loaded\n");
    } else {
        printf("  LMP subversion is not the ROM's 0x8852: a patch is loaded\n");
    }

    if (Vendor(radio, 0xFC6D, NULL, 0, out, sizeof(out), &r, &rl) && rl >= 2) {
        printf("  ROM version (0xFC6D): status 0x%02x, version %u (patch chip id %u)\n", r[0], r[1], r[1] + 1);
        if (r[0]) {
            rc = 1;
        }
    } else {
        rc = 1;
    }
    if (Vendor(radio, 0xFC61, secProj, sizeof(secProj), out, sizeof(out), &r, &rl) && rl >= 3) {
        printf("  key id (0xFC61 reg 0xAD a4): status 0x%02x, key id %u\n", r[0], r[1]);
        if (r[0]) {
            rc = 1;
        }
    } else {
        rc = 1;
    }
    CloseHandle(radio);
    return rc;
}
