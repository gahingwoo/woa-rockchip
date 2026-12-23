/*
 * simdevice.cpp - an encoder without hardware, for the tests
 *
 * It returns the pictures it is given uncompressed (I_PCM, pcm_flag in HEVC), so that a
 * decoder must give back exactly what went in, and it holds the caller to
 * the driver's rules: a P picture only after another one of the same
 * stream, and so on. Pictures asked for as P pictures are intra pictures
 * here too. RKVENC_SIM_FAIL=n in the environment fails the n-th encode
 * the way a hung encoder does.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "device.h"

#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

#include "../mftenctest/graystream.h"
#include "../mftenctest/hevcstream.h"

struct Sim {
    /* The encoder allocates pictures on one thread and encodes on another. The
     * real device takes its requests one at a time (a synchronous handle). */
    std::mutex lock;
    std::map<unsigned int, std::vector<unsigned char>> buffers;
    unsigned int next = 0, encodes = 0, pictures = 0, fail = 0;
    bool have = false, last_idr = false;
    unsigned int width = 0, height = 0, profile = 0, level = 0, poc = 0;
};

static unsigned int WriteHeaders(unsigned int width, unsigned int height, unsigned int profile, unsigned int level,
                                 RKVENC_ENCODE_OUT *out)
{
    level = level ? level : 41;
    return profile == RKVENC_PROFILE_HEVC_MAIN ?
        hevc_headers(width, height, level, out->headers, sizeof(out->headers)) :
        gray_headers(width, height, profile, level, out->headers, sizeof(out->headers));
}

HRESULT RkDevice::Open()
{
    char text[16] = "";
    Sim *s;

    Close();
    s = new Sim;
    if (GetEnvironmentVariableA("RKVENC_SIM_FAIL", text, sizeof(text)))
        s->fail = (unsigned int)atoi(text);
    impl_ = s;
    return S_OK;
}

void RkDevice::Close()
{
    delete static_cast<Sim *>(impl_);
    impl_ = nullptr;
}

HRESULT RkDevice::Alloc(unsigned int size, RkBuffer *b)
{
    Sim *s = static_cast<Sim *>(impl_);
    unsigned int handle;

    if (!s)
        return E_HANDLE;
    std::lock_guard<std::mutex> guard(s->lock);
    if (!size || size > 64u << 20 || s->buffers.size() > 8)
        return E_INVALIDARG;
    handle = ++s->next;
    std::vector<unsigned char> &v = s->buffers[handle];
    v.resize((size + 4095) & ~4095u);
    b->handle = handle;
    b->size = (unsigned int)v.size();
    b->data = v.data();
    return S_OK;
}

void RkDevice::Free(RkBuffer *b)
{
    Sim *s = static_cast<Sim *>(impl_);

    if (s) {
        std::lock_guard<std::mutex> guard(s->lock);
        s->buffers.erase(b->handle);
    }
    *b = RkBuffer();
}

HRESULT RkDevice::Headers(const RKVENC_HEADERS_IN &in, RKVENC_HEADERS_OUT *out)
{
    RKVENC_ENCODE_OUT all = {};

    memset(out, 0, sizeof(*out));
    if (!impl_)
        return E_HANDLE;
    out->header_bytes = WriteHeaders(in.width, in.height, in.profile_idc, in.level_idc, &all);
    memcpy(out->headers, all.headers, sizeof(out->headers));
    return S_OK;
}

HRESULT RkDevice::Encode(const RKVENC_ENCODE_IN &in, RKVENC_ENCODE_OUT *out)
{
    Sim *s = static_cast<Sim *>(impl_);
    const bool hevc = in.profile_idc == RKVENC_PROFILE_HEVC_MAIN;
    bool idr = (in.flags & RKVENC_FLAG_IDR) != 0;
    unsigned int poc;

    memset(out, 0, sizeof(*out));
    if (!s)
        return E_HANDLE;
    std::lock_guard<std::mutex> guard(s->lock);
    auto src = s->buffers.find(in.source), bs = s->buffers.find(in.bitstream);

    out->result = RKVENC_BAD_PARAMETERS;
    if (src == s->buffers.end() || bs == s->buffers.end() || src == bs || in.width < 64 || in.width > 4096 ||
        in.height < 64 || in.height > 4096 || (in.width & 1) || (in.height & 1) || in.stride < in.width ||
        (in.stride & 15) || (unsigned long long)in.stride * in.height * 3 / 2 > src->second.size() || in.qp > 51 ||
        (in.flags & ~RKVENC_FLAG_ALL) || (idr && (in.flags & RKVENC_FLAG_REDO)) ||
        (in.qp_range && (in.qp_range > 15 || in.qp_min > in.qp || in.qp > in.qp_max || in.qp_max > 51 ||
                         !in.target_bits)))
        return S_OK;
    if (!idr && (!s->have || s->width != in.width || s->height != in.height || s->profile != in.profile_idc ||
                 s->level != in.level_idc)) {
        out->result = RKVENC_NEED_IDR;
        return S_OK;
    }
    if (in.flags & RKVENC_FLAG_REDO)
        idr = s->last_idr;
    Sleep(1);
    if (++s->encodes == s->fail) {
        s->have = false;
        out->result = RKVENC_TIMEOUT;
        return S_OK;
    }
    if (!(in.flags & RKVENC_FLAG_REDO))
        s->pictures++;
    poc = idr ? 0 : in.flags & RKVENC_FLAG_REDO ? s->poc : s->poc + 1;
    out->slice_bytes = hevc ?
        hevc_raw_picture(in.width, in.height, poc, src->second.data(), in.stride, bs->second.data(),
                         (unsigned int)bs->second.size()) :
        pcm_picture(in.width, in.height, s->pictures, src->second.data(), in.stride, bs->second.data(),
                    (unsigned int)bs->second.size());
    if (!out->slice_bytes) {
        s->have = false;
        out->result = RKVENC_HW_ERROR;
        return S_OK;
    }
    s->have = true;
    s->last_idr = idr;
    s->poc = poc;
    s->width = in.width;
    s->height = in.height;
    s->profile = in.profile_idc;
    s->level = in.level_idc;
    out->result = RKVENC_OK;
    out->idr = idr;
    out->qp_blocks = hevc ? ((in.width + 7) / 8) * ((in.height + 7) / 8) :
                            ((in.width + 15) / 16) * ((in.height + 15) / 16);
    out->qp_sum = in.qp * out->qp_blocks;
    out->elapsed_us = 1000;
    if (idr)
        out->header_bytes = WriteHeaders(in.width, in.height, in.profile_idc, in.level_idc, out);
    return S_OK;
}
