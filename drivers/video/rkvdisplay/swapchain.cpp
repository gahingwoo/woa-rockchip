/*
 * swapchain.cpp - rkvdisplay: takes the desktop's pictures and drops them
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */
#include "vdisplay.h"

/*
 * A Direct3D device on an adapter Windows draws on. BGRA support is what
 * IddCx's debug overlay wants. Mesa's driver on the Mali-G52 is at 10_1.
 */
static HRESULT VdCreateDevice(IDXGIAdapter1 *Adapter, ID3D11Device **Device)
{
    static const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0
    };

    return D3D11CreateDevice(Adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                             levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, Device, nullptr, nullptr);
}

BOOL VdFindAdapter(BOOL Software, LUID *Luid)
{
    IDXGIFactory4 *factory;
    IDXGIAdapter1 *a;
    BOOL found = FALSE;

    if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))))
        return FALSE;
    if (Software) {
        if (SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&a)))) {
            DXGI_ADAPTER_DESC1 desc;

            if (SUCCEEDED(a->GetDesc1(&desc))) {
                *Luid = desc.AdapterLuid;
                found = TRUE;
            }
            a->Release();
        }
    } else {
        for (UINT i = 0; !found && factory->EnumAdapters1(i, &a) == S_OK; i++) {
            DXGI_ADAPTER_DESC1 desc;

            if (SUCCEEDED(a->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                *Luid = desc.AdapterLuid;
                found = TRUE;
            }
            a->Release();
        }
    }
    factory->Release();
    return found;
}

/* With ChainLock held. */
static void VdDropDevice(VD_DEV *D)
{
    if (D->D3d != nullptr)
        D->D3d->Release();
    D->D3d = nullptr;
}

/* With ChainLock held: the device for Luid, the one of the last swap chain if it still works. */
static HRESULT VdDevice(VD_DEV *D, LUID Luid)
{
    IDXGIFactory4 *factory;
    IDXGIAdapter1 *a;
    DXGI_ADAPTER_DESC1 desc = {};
    HRESULT hr;

    if (InterlockedExchange(&D->D3dBad, 0) ||
        (D->D3d != nullptr && (D->D3dLuid.LowPart != Luid.LowPart || D->D3dLuid.HighPart != Luid.HighPart ||
                               D->D3d->GetDeviceRemovedReason() != S_OK)))
        VdDropDevice(D);
    if (D->D3d != nullptr)
        return S_OK;
    D->D3dSoftware = FALSE;
    hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
    if (FAILED(hr))
        return hr;
    hr = factory->EnumAdapterByLuid(Luid, IID_PPV_ARGS(&a));
    factory->Release();
    if (FAILED(hr))
        return hr;
    if (SUCCEEDED(a->GetDesc1(&desc))) {
        D->D3dSoftware = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
        AcquireSRWLockExclusive(&D->Lock);
        CopyMemory(D->St.RenderName, desc.Description, sizeof(D->St.RenderName));
        D->St.RenderIsSoftware = D->D3dSoftware;
        ReleaseSRWLockExclusive(&D->Lock);
    }
    hr = VdCreateDevice(a, &D->D3d);
    a->Release();
    if (FAILED(hr)) {
        D->D3d = nullptr;
        return hr;
    }
    D->D3dLuid = Luid;
    return S_OK;
}

static HRESULT VdRun(VD_CHAIN *C, ULONG *Step)
{
    HANDLE ev[2] = { C->Stop, C->Available };
    IDARG_IN_SWAPCHAINSETDEVICE dev = {};
    HRESULT hr;

    dev.pDevice = C->Dxgi;
    *Step = VD_STEP_SET_DEVICE;
    hr = IddCxSwapChainSetDevice(C->Chain, &dev);
    if (FAILED(hr))
        return hr;
    for (;;) {
        IDARG_OUT_RELEASEANDACQUIREBUFFER buf = {};

        /* Windows ends the driver when a picture waits for 10 s. */
        *Step = VD_STEP_ACQUIRE;
        hr = IddCxSwapChainReleaseAndAcquireBuffer(C->Chain, &buf);
        if (hr == E_PENDING) {
            /* the time limit is only for an event lost to a race */
            if (WaitForMultipleObjects(2, ev, FALSE, 1000) == WAIT_OBJECT_0)
                return S_OK;
            continue;
        }
        if (FAILED(hr))
            return hr;
        /* A streaming driver would copy or encode MetaData.pSurface here. */
        if (buf.MetaData.pSurface != nullptr)
            buf.MetaData.pSurface->Release();
        InterlockedIncrement64(&C->Dev->Frames);
        *Step = VD_STEP_FINISH;
        hr = IddCxSwapChainFinishedProcessingFrame(C->Chain);
        if (FAILED(hr))
            return hr;
        if (WaitForSingleObject(C->Stop, 0) == WAIT_OBJECT_0)
            return S_OK;
    }
}

static DWORD WINAPI VdChainThread(PVOID Arg)
{
    VD_CHAIN *C = (VD_CHAIN *)Arg;
    ULONG step = VD_STEP_NONE;
    HRESULT hr = VdRun(C, &step);

    /* Windows takes the swap chain away with an error too: that is no failure. */
    if (FAILED(hr) && WaitForSingleObject(C->Stop, 50) != WAIT_OBJECT_0) {
        InterlockedExchange(&C->Dev->D3dBad, 1);
        VdFailed(C->Dev, step, hr, C->Software);
    }
    /* Deleting it makes Windows send a new one, if the monitor is still there. */
    WdfObjectDelete(C->Chain);
    return 0;
}

/* With ChainLock held. */
static void VdStopLocked(VD_DEV *D)
{
    VD_CHAIN *C = D->Chain;

    if (C == nullptr)
        return;
    D->Chain = nullptr;
    SetEvent(C->Stop);
    WaitForSingleObject(C->Thread, INFINITE);
    CloseHandle(C->Thread);
    CloseHandle(C->Stop);
    C->Dxgi->Release();
    HeapFree(GetProcessHeap(), 0, C);
}

void VdChainStop(VD_DEV *D)
{
    AcquireSRWLockExclusive(&D->ChainLock);
    VdStopLocked(D);
    ReleaseSRWLockExclusive(&D->ChainLock);
}

void VdChainRelease(VD_DEV *D)
{
    AcquireSRWLockExclusive(&D->ChainLock);
    VdStopLocked(D);
    VdDropDevice(D);
    ReleaseSRWLockExclusive(&D->ChainLock);
}

/*
 * After success the thread owns the swap chain. Any error but ABANDON makes
 * IddCx end the driver, so every failure is that one, and VdFailed counts.
 */
NTSTATUS VdChainAssign(VD_DEV *D, const IDARG_IN_SETSWAPCHAIN *In)
{
    VD_CHAIN *C = nullptr;
    ULONG step = VD_STEP_DEVICE;
    BOOL software;
    HRESULT hr;

    AcquireSRWLockExclusive(&D->ChainLock);
    VdStopLocked(D);
    if (D->Closing) {
        ReleaseSRWLockExclusive(&D->ChainLock);
        return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
    }
    AcquireSRWLockExclusive(&D->Lock);
    D->St.SwapChains++;
    ReleaseSRWLockExclusive(&D->Lock);

    hr = VdDevice(D, In->RenderAdapterLuid);
    software = D->D3dSoftware;
    if (SUCCEEDED(hr)) {
        step = VD_STEP_THREAD;
        hr = E_OUTOFMEMORY;
        C = (VD_CHAIN *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*C));
        if (C != nullptr) {
            C->Dev = D;
            C->Chain = In->hSwapChain;
            C->Available = In->hNextSurfaceAvailable;
            C->Software = software;
            C->Stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (C->Stop != nullptr)
                hr = D->D3d->QueryInterface(IID_PPV_ARGS(&C->Dxgi));
            if (SUCCEEDED(hr)) {
                C->Thread = CreateThread(nullptr, 0, VdChainThread, C, 0, nullptr);
                if (C->Thread == nullptr)
                    hr = E_OUTOFMEMORY;
            }
        }
    }
    if (SUCCEEDED(hr)) {
        D->Chain = C;
    } else if (C != nullptr) {
        if (C->Dxgi != nullptr)
            C->Dxgi->Release();
        if (C->Stop != nullptr)
            CloseHandle(C->Stop);
        HeapFree(GetProcessHeap(), 0, C);
    }
    ReleaseSRWLockExclusive(&D->ChainLock);
    if (SUCCEEDED(hr))
        return STATUS_SUCCESS;
    VdFailed(D, step, hr, software);
    return STATUS_GRAPHICS_INDIRECT_DISPLAY_ABANDON_SWAPCHAIN;
}
