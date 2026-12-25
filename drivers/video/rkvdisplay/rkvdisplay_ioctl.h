/*
 * rkvdisplay_ioctl.h - settings and status of the virtual display
 *
 * The settings are REG_DWORD values in the device's hardware key ("Device
 * Parameters"). tools/rkvdisplay writes them and sends VD_IOCTL_APPLY; the
 * driver reads them there and when it starts, so they survive a restart.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef RKVDISPLAY_IOCTL_H
#define RKVDISPLAY_IOCTL_H

/* {8B1F0B7E-6C1D-4C6E-9A53-52B1D0E7A0D1} */
#define VD_INTERFACE_GUID \
    { 0x8b1f0b7e, 0x6c1d, 0x4c6e, { 0x9a, 0x53, 0x52, 0xb1, 0xd0, 0xe7, 0xa0, 0xd1 } }

#define VD_HARDWARE_ID      L"ROOT\\RKVDISPLAY"

#define VD_VALUE_MODE       L"Mode"     /* VD_MODE_xxx, 0 when absent */
#define VD_VALUE_WIDTH      L"Width"    /* preferred size, 1920x1080 when absent or unknown */
#define VD_VALUE_HEIGHT     L"Height"
#define VD_VALUE_RENDER     L"Render"   /* VD_RENDER_xxx */

enum { VD_MODE_OFF = 0, VD_MODE_ON = 1, VD_MODE_AUTO = 2 };
enum { VD_RENDER_GPU = 0, VD_RENDER_SOFTWARE = 1 };

/* No input or output. Needs write access. */
#define VD_IOCTL_APPLY      CTL_CODE(FILE_DEVICE_UNKNOWN, 0x900, METHOD_BUFFERED, FILE_WRITE_ACCESS)
/* Output: VD_STATUS. */
#define VD_IOCTL_STATUS     CTL_CODE(FILE_DEVICE_UNKNOWN, 0x901, METHOD_BUFFERED, FILE_READ_ACCESS)

#define VD_STATUS_VERSION   1

typedef struct _VD_STATUS {
    ULONG     Version;          /* VD_STATUS_VERSION */
    ULONG     Mode;             /* the settings in use */
    ULONG     Width, Height;
    ULONG     Render;
    ULONG     IddCxVersion;     /* IddCxGetVersion */
    LONG      AdapterStatus;    /* NTSTATUS of the adapter; 0x103 while starting */
    ULONG     Connected;        /* the virtual monitor is plugged in */
    ULONG     GivenUp;          /* unplugged after too many errors, until the next APPLY */
    LONG      MonitorStatus;    /* NTSTATUS of the last plug in or out */
    ULONG     RealMonitors;     /* other monitors Windows has now */
    ULONG     Active;           /* Windows sends a picture */
    ULONG     ActiveWidth, ActiveHeight;
    ULONG     ActiveMilliHz;
    ULONG     SoftwareForced;   /* the GPU failed too often; asked for the software adapter */
    ULONG     RenderIsSoftware; /* adapter of the last swap chain */
    LONG      LastError;        /* HRESULT of the last failure */
    ULONG     LastErrorStep;    /* VD_STEP_xxx */
    ULONG     Failures;         /* since the start */
    ULONG     SwapChains;       /* since the start */
    ULONG     Reserved;
    ULONGLONG Frames;           /* taken and dropped, since the start */
    WCHAR     RenderName[128];
} VD_STATUS;

enum {
    VD_STEP_NONE = 0, VD_STEP_ADAPTER = 1, VD_STEP_DEVICE = 2, VD_STEP_THREAD = 3,
    VD_STEP_SET_DEVICE = 4, VD_STEP_ACQUIRE = 5, VD_STEP_FINISH = 6
};

#endif
