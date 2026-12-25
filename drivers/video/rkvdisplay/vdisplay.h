/*
 * vdisplay.h - rkvdisplay, a virtual display for Windows on ARM64
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#pragma once

#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <winioctl.h>
#include <d3d11.h>
#include <dxgi1_4.h>
#include <avrt.h>
#include <cfgmgr32.h>
#include <wdf.h>
#include <iddcx.h>

#include "rkvdisplay_ioctl.h"
#include "modes.h"
#include "policy.h"

struct VD_DEV;

/* A swap chain Windows handed over, and the thread that empties it. */
struct VD_CHAIN {
    VD_DEV          *Dev;
    IDDCX_SWAPCHAIN  Chain;
    HANDLE           Available;     /* owned by IddCx */
    HANDLE           Stop;
    HANDLE           Thread;
    IDXGIDevice     *Dxgi;
    BOOL             Software;
};

struct VD_SETTINGS {
    ULONG Mode, Width, Height, Render;
};

struct VD_DEV {
    WDFDEVICE        Wdf;
    IDDCX_ADAPTER    Adapter;
    IDDCX_MONITOR    Monitor;       /* control thread only */
    ULONG            MonitorMode;   /* preferred mode it was plugged in with */

    HANDLE           Stop, Wake, Thread;
    HCMNOTIFICATION  NotifyMonitor, NotifyAdapter;

    SRWLOCK          ChainLock;     /* Chain and the cached device */
    VD_CHAIN        *Chain;
    BOOL             Closing;
    ID3D11Device    *D3d;           /* kept from one swap chain to the next */
    LUID             D3dLuid;
    BOOL             D3dSoftware;
    volatile LONG    D3dBad;

    SRWLOCK          Lock;          /* everything below */
    VD_SETTINGS      Set;
    BOOL             Starting;      /* no APPLY yet */
    BOOL             AdapterReady;
    BOOL             GivenUp;
    VD_FAILS         Fails;
    VD_STATUS        St;
    volatile LONG64  Frames;
};

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VD_DEV, VdDev)

/* Adapter and monitor objects point back to the device. */
struct VD_REF { VD_DEV *Dev; };
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(VD_REF, VdRef)

/* control.cpp */
void VdLoadSettings(VD_DEV *D);
NTSTATUS VdControlStart(VD_DEV *D);
void VdControlStop(VD_DEV *D);
void VdFailed(VD_DEV *D, ULONG Step, HRESULT Hr, BOOL Software);

/* swapchain.cpp */
NTSTATUS VdChainAssign(VD_DEV *D, const IDARG_IN_SETSWAPCHAIN *In);
void VdChainStop(VD_DEV *D);
void VdChainRelease(VD_DEV *D);
/* The GPU to draw on, or the software adapter. FALSE if there is none. */
BOOL VdFindAdapter(BOOL Software, LUID *Luid);
