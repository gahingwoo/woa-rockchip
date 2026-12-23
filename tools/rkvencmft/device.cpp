/*
 * device.cpp - see device.h
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "device.h"

static HRESULT Call(void *device, DWORD code, const void *in, DWORD in_size, void *out, DWORD out_size)
{
    DWORD got = 0;

    if (!device)
        return E_HANDLE;
    if (!DeviceIoControl(device, code, const_cast<void *>(in), in_size, out, out_size, &got, nullptr))
        return HRESULT_FROM_WIN32(GetLastError());
    return got == out_size ? S_OK : E_UNEXPECTED;
}

HRESULT RkDevice::Open()
{
    RKVENC_INFO info = {};
    HANDLE h;
    HRESULT hr;

    Close();
    h = CreateFileW(RKVENC_USER_PATH, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                    OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());
    impl_ = h;
    hr = Call(impl_, IOCTL_RKVENC_GET_INFO, nullptr, 0, &info, sizeof(info));
    if (SUCCEEDED(hr) && info.interface_version != RKVENC_INTERFACE_VERSION)
        hr = HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
    if (SUCCEEDED(hr) && (!info.iommu || info.stopped))
        hr = HRESULT_FROM_WIN32(ERROR_NOT_READY);
    if (FAILED(hr))
        Close();
    return hr;
}

void RkDevice::Close()
{
    if (impl_)
        CloseHandle(impl_);
    impl_ = nullptr;
}

HRESULT RkDevice::Alloc(unsigned int size, RkBuffer *b)
{
    RKVENC_ALLOC_IN in = { size, 0 };
    RKVENC_ALLOC_OUT out = {};
    HRESULT hr = Call(impl_, IOCTL_RKVENC_ALLOC, &in, sizeof(in), &out, sizeof(out));

    if (SUCCEEDED(hr)) {
        b->handle = out.handle;
        b->size = out.size;
        b->data = reinterpret_cast<unsigned char *>(static_cast<ULONG_PTR>(out.user_va));
    }
    return hr;
}

void RkDevice::Free(RkBuffer *b)
{
    RKVENC_FREE_IN in = { b->handle };

    if (b->handle)
        (void)Call(impl_, IOCTL_RKVENC_FREE, &in, sizeof(in), nullptr, 0);
    *b = RkBuffer();
}

HRESULT RkDevice::Headers(const RKVENC_HEADERS_IN &in, RKVENC_HEADERS_OUT *out)
{
    return Call(impl_, IOCTL_RKVENC_HEADERS, &in, sizeof(in), out, sizeof(*out));
}

HRESULT RkDevice::Encode(const RKVENC_ENCODE_IN &in, RKVENC_ENCODE_OUT *out)
{
    return Call(impl_, IOCTL_RKVENC_ENCODE, &in, sizeof(in), out, sizeof(*out));
}
