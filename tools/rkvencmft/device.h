/*
 * device.h - rkvenc.sys as the MFT sees it: buffers and one picture at a time
 *
 * device.cpp talks to the driver. simdevice.cpp stands in for it in the
 * tests on a machine without the hardware.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef RKVENC_DEVICE_H
#define RKVENC_DEVICE_H

#include <windows.h>
#include <winioctl.h>

#include "../../drivers/video/rkvenc/rkvenc_ioctl.h"

struct RkBuffer {
    unsigned int handle = 0;
    unsigned int size = 0;
    unsigned char *data = nullptr;      /* write combined: write in order, avoid reading */
};

class RkDevice {
public:
    RkDevice() = default;
    ~RkDevice() { Close(); }
    RkDevice(const RkDevice &) = delete;
    RkDevice &operator=(const RkDevice &) = delete;

    HRESULT Open();
    void Close();                       /* frees every buffer */
    HRESULT Alloc(unsigned int size, RkBuffer *b);
    void Free(RkBuffer *b);
    HRESULT Headers(const RKVENC_HEADERS_IN &in, RKVENC_HEADERS_OUT *out);
    /* S_OK when the driver answered: out->result says what came of it */
    HRESULT Encode(const RKVENC_ENCODE_IN &in, RKVENC_ENCODE_OUT *out);

private:
    void *impl_ = nullptr;
};

#endif
