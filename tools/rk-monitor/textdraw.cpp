/*
 * rk-monitor: smooth text on a bitmap with per-pixel alpha.
 *
 * The widget and the tray icon have an alpha channel, so ClearType, which
 * has a coverage per colour, is out. GDI's grey smoothing is no better at
 * their sizes: at 100% to 150% scaling a font's gasp table and embedded
 * bitmaps make GDI fit the stems to whole pixels and draw them two pixels
 * wide or not smoothed at all (Chinese, always). DirectWrite's grey mode
 * smooths in both directions at every size and ignores embedded bitmaps.
 *
 * The text is drawn white on black by DirectWrite on the CPU, into a GDI
 * bitmap of its own (IDWriteBitmapRenderTarget; no Direct2D, no GPU device),
 * and the result is the coverage the colour is laid over the target with. So
 * the alpha of a glyph's edge is right too, over any wallpaper.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <dwrite_1.h>
#include <string.h>
#include <wchar.h>

#include "textdraw.h"

static IDWriteFactory *s_factory;
static IDWriteBitmapRenderTarget *s_target;
static IDWriteRenderingParams *s_params;
static wchar_t s_locale[LOCALE_NAME_MAX_LENGTH];    /* picks the fallback font for Chinese */
static int s_tw, s_th;

/* The formats in use: three for the widget, and the sizes the tray icon tries
 * every second. */
static struct {
    TextFont f;
    IDWriteTextFormat *fmt;
} s_formats[32];
static unsigned s_nextFormat;

template <class T> static void Drop(T *&p)
{
    if (p)
        p->Release();
    p = NULL;
}

/* Hands the glyphs of a layout to the bitmap. A static object: not counted. */
class Renderer : public IDWriteTextRenderer {
public:
    STDMETHODIMP QueryInterface(REFIID iid, void **out)
    {
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWritePixelSnapping) ||
            iid == __uuidof(IDWriteTextRenderer)) {
            *out = this;
            return S_OK;
        }
        *out = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 1; }
    STDMETHODIMP_(ULONG) Release() { return 1; }

    STDMETHODIMP IsPixelSnappingDisabled(void *, BOOL *off)
    {
        *off = FALSE;               /* baselines on whole pixels */
        return S_OK;
    }
    STDMETHODIMP GetCurrentTransform(void *, DWRITE_MATRIX *m)
    {
        const DWRITE_MATRIX one = { 1, 0, 0, 1, 0, 0 };
        *m = one;
        return S_OK;
    }
    STDMETHODIMP GetPixelsPerDip(void *, FLOAT *v)
    {
        *v = 1.0f;
        return S_OK;
    }
    STDMETHODIMP DrawGlyphRun(void *, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN *run,
                              const DWRITE_GLYPH_RUN_DESCRIPTION *, IUnknown *)
    {
        return s_target->DrawGlyphRun(x, y, mode, run, s_params, RGB(255, 255, 255), NULL);
    }
    STDMETHODIMP DrawUnderline(void *, FLOAT, FLOAT, const DWRITE_UNDERLINE *, IUnknown *) { return S_OK; }
    STDMETHODIMP DrawStrikethrough(void *, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH *, IUnknown *) { return S_OK; }
    STDMETHODIMP DrawInlineObject(void *ctx, FLOAT x, FLOAT y, IDWriteInlineObject *obj, BOOL sideways, BOOL rtl,
                                  IUnknown *effect)
    {
        return obj->Draw(ctx, this, x, y, sideways, rtl, effect);       /* the ellipsis */
    }
};
static Renderer s_renderer;

static BOOL Factory(void)
{
    IUnknown *u = NULL;

    if (s_factory)
        return TRUE;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &u)))
        return FALSE;
    s_factory = static_cast<IDWriteFactory *>(u);
    if (!GetUserDefaultLocaleName(s_locale, LOCALE_NAME_MAX_LENGTH))
        wcscpy_s(s_locale, LOCALE_NAME_MAX_LENGTH, L"en-US");
    return TRUE;
}

/* The bitmap, at least w x h. */
static BOOL Target(int w, int h)
{
    IDWriteGdiInterop *gdi = NULL;
    IDWriteBitmapRenderTarget1 *t1 = NULL;
    HRESULT hr;

    if (!s_params &&
        FAILED(s_factory->CreateCustomRenderingParams(1.0f, 0.5f, 0.0f, DWRITE_PIXEL_GEOMETRY_FLAT,
                                                      DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL_SYMMETRIC, &s_params)))
        return FALSE;
    if (s_target && w <= s_tw && h <= s_th)
        return TRUE;
    if (w < s_tw) w = s_tw;
    if (h < s_th) h = s_th;
    Drop(s_target);
    s_tw = s_th = 0;
    if (FAILED(s_factory->GetGdiInterop(&gdi)))
        return FALSE;
    hr = gdi->CreateBitmapRenderTarget(NULL, (UINT32)w, (UINT32)h, &s_target);
    gdi->Release();
    if (SUCCEEDED(hr))
        hr = s_target->SetPixelsPerDip(1.0f);       /* sizes here are pixels */
    if (SUCCEEDED(hr))
        hr = s_target->QueryInterface(__uuidof(IDWriteBitmapRenderTarget1), reinterpret_cast<void **>(&t1));
    if (SUCCEEDED(hr)) {
        hr = t1->SetTextAntialiasMode(DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        t1->Release();
    }
    if (FAILED(hr)) {
        Drop(s_target);
        return FALSE;
    }
    s_tw = w;
    s_th = h;
    return TRUE;
}

/* Every line as high as the font itself says, whatever font a character
 * falls back to: Chinese and Latin text of a row share a baseline. */
static void LineHeight(IDWriteTextFormat *fmt, const TextFont *f)
{
    IDWriteFontCollection *all = NULL;
    IDWriteFontFamily *family = NULL;
    IDWriteFont *font = NULL;
    UINT32 i;
    BOOL found = FALSE;
    DWRITE_FONT_METRICS m;

    if (SUCCEEDED(s_factory->GetSystemFontCollection(&all, FALSE)) &&
        SUCCEEDED(all->FindFamilyName(f->face, &i, &found)) && found &&
        SUCCEEDED(all->GetFontFamily(i, &family)) &&
        SUCCEEDED(family->GetFirstMatchingFont((DWRITE_FONT_WEIGHT)f->weight, DWRITE_FONT_STRETCH_NORMAL,
                                               DWRITE_FONT_STYLE_NORMAL, &font))) {
        font->GetMetrics(&m);
        int up = MulDiv(m.ascent, f->px, m.designUnitsPerEm), down = MulDiv(m.descent, f->px, m.designUnitsPerEm);
        fmt->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, (FLOAT)(up + down), (FLOAT)up);
    }
    Drop(font);
    Drop(family);
    Drop(all);
}

static IDWriteTextFormat *Format(const TextFont *f)
{
    IDWriteTextFormat *fmt = NULL;
    IDWriteInlineObject *dots = NULL;
    const DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };

    if (!Factory())
        return NULL;
    for (unsigned i = 0; i < ARRAYSIZE(s_formats); i++)
        if (s_formats[i].fmt && s_formats[i].f.px == f->px && s_formats[i].f.weight == f->weight &&
            !wcscmp(s_formats[i].f.face, f->face))
            return s_formats[i].fmt;
    if (FAILED(s_factory->CreateTextFormat(f->face, NULL, (DWRITE_FONT_WEIGHT)f->weight, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, (FLOAT)f->px, s_locale, &fmt)))
        return NULL;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    LineHeight(fmt, f);
    if (SUCCEEDED(s_factory->CreateEllipsisTrimmingSign(fmt, &dots))) {
        fmt->SetTrimming(&trim, dots);
        dots->Release();
    }
    Drop(s_formats[s_nextFormat].fmt);
    s_formats[s_nextFormat].f = *f;
    s_formats[s_nextFormat].fmt = fmt;
    s_nextFormat = (s_nextFormat + 1) % ARRAYSIZE(s_formats);
    return fmt;
}

static IDWriteTextLayout *Layout(const wchar_t *s, const TextFont *font, int w, int h)
{
    IDWriteTextFormat *fmt = Format(font);
    IDWriteTextLayout *l = NULL;

    if (!fmt || FAILED(s_factory->CreateTextLayout(s, (UINT32)wcslen(s), fmt, (FLOAT)w, (FLOAT)h, &l)))
        return NULL;
    return l;
}

int TextWidth(const wchar_t *s, const TextFont *font)
{
    IDWriteTextLayout *l = Layout(s, font, 10000, 1000);
    DWRITE_TEXT_METRICS m;
    int w = 0;

    if (l && SUCCEEDED(l->GetMetrics(&m)))
        w = (int)(m.widthIncludingTrailingWhitespace + 0.999f);
    Drop(l);
    return w;
}

static int s_outline;
static COLORREF s_outlineCol;

void TextOutline(int px, COLORREF col)
{
    s_outline = px;
    s_outlineCol = col;
}

/* col over px at (left, top), as opaque as the render target's bitmap says. */
static void Blend(DWORD *px, int w, int h, int left, int top, const BITMAP *bm, int bw, int bh, COLORREF col)
{
    const DWORD r = GetRValue(col), g = GetGValue(col), b = GetBValue(col);

    for (int y = 0; y < bh; y++) {
        /* top-down, 32 bits a pixel */
        const DWORD *cov = reinterpret_cast<const DWORD *>(static_cast<const BYTE *>(bm->bmBits) +
                                                          (size_t)y * bm->bmWidthBytes);
        const int ty = top + y;
        if (ty < 0 || ty >= h)
            continue;
        for (int x = 0; x < bw; x++) {
            const DWORD c = (cov[x] >> 8) & 0xFF, n = 255 - c;
            const int tx = left + x;
            if (!c || tx < 0 || tx >= w)
                continue;
            DWORD *d = &px[ty * w + tx];
            const DWORD p = *d;
            *d = (((255 * c + (p >> 24) * n + 127) / 255) << 24) |
                 (((r * c + ((p >> 16) & 0xFF) * n + 127) / 255) << 16) |
                 (((g * c + ((p >> 8) & 0xFF) * n + 127) / 255) << 8) |
                 ((b * c + (p & 0xFF) * n + 127) / 255);
        }
    }
}

BOOL TextDraw(DWORD *px, int w, int h, const RECT *rc, const wchar_t *s, const TextFont *font, COLORREF col,
              BOOL centre)
{
    IDWriteTextLayout *l;
    DWRITE_TEXT_METRICS m;
    DIBSECTION ds;
    HDC dc;
    HRESULT hr;
    const int bw = rc->right - rc->left, bh = rc->bottom - rc->top;

    if (bw <= 0 || bh <= 0)
        return TRUE;
    l = Layout(s, font, bw, bh);
    if (!l)
        return FALSE;
    if (!Target(bw, bh) || FAILED(l->GetMetrics(&m))) {
        l->Release();
        return FALSE;
    }
    if (centre)
        l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    dc = s_target->GetMemoryDC();
    PatBlt(dc, 0, 0, s_tw, s_th, BLACKNESS);
    /* centred as DT_VCENTER does, on a whole pixel */
    hr = l->Draw(NULL, &s_renderer, 0.0f, (FLOAT)((bh - (int)(m.height + 0.5f)) / 2));
    l->Release();
    GdiFlush();
    if (FAILED(hr) || GetObjectW(GetCurrentObject(dc, OBJ_BITMAP), sizeof(ds), &ds) != sizeof(ds) || !ds.dsBm.bmBits)
        return FALSE;

    if (s_outline)
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
                if (dx || dy)
                    Blend(px, w, h, rc->left + dx * s_outline, rc->top + dy * s_outline, &ds.dsBm, bw, bh, s_outlineCol);
    Blend(px, w, h, rc->left, rc->top, &ds.dsBm, bw, bh, col);
    return TRUE;
}
