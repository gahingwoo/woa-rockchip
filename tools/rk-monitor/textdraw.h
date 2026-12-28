/*
 * rk-monitor: smooth text on a bitmap with per-pixel alpha.
 * See textdraw.cpp.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef RKMON_TEXTDRAW_H
#define RKMON_TEXTDRAW_H

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A font: family, FW_ weight, em height in pixels. */
typedef struct TextFont {
    const wchar_t *face;
    int weight;
    int px;
} TextFont;

/* Draw one line of text over px, a top-down w x h bitmap of premultiplied
 * BGRA, inside rc: vertically centred, from the left or centred, cut with an
 * ellipsis when it does not fit. FALSE when DirectWrite failed. UI thread only. */
BOOL TextDraw(DWORD *px, int w, int h, const RECT *rc, const wchar_t *s, const TextFont *font,
              COLORREF col, BOOL centre);

/* From now on TextDraw puts an outline of this many pixels under the text, for
 * a background that hardly covers what is behind it; 0: none. */
void TextOutline(int px, COLORREF col);

/* The width of the text in pixels, rounded up; 0 on failure. */
int TextWidth(const wchar_t *s, const TextFont *font);

#ifdef __cplusplus
}
#endif

#endif
