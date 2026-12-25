/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026 The GRAPHYX Authors */

/*
 * CoreText — glyphs for the UI runtime.
 *
 * One monospace 5x7 bitmap face, scaled to the requested size. This is the
 * placeholder the real component replaces: the public shape (a font, a measured
 * string, a draw at a top-left origin) is what AppKit codes against, so swapping
 * in a real outline font later does not move AppKit.
 *
 * Coordinates are the UI runtime's flipped ones: y grows down, and (x, y) is the
 * top-left of the string's line box.
 */
#ifndef CORETEXT_H
#define CORETEXT_H

#include <CoreGraphics/CoreGraphics.h>

typedef struct CTFont CTFont;
typedef CTFont *CTFontRef;

CTFontRef CTFontCreate(const char *family, CGFloat size);
void CTFontRelease(CTFontRef font);
CGFloat CTFontGetSize(CTFontRef font);
CGFloat CTFontGetLineHeight(CTFontRef font);
CGFloat CTFontGetAscent(CTFontRef font);

CGSize CTFontMeasureString(CTFontRef font, const char *text);
void CTFontDrawString(CGContextRef context, CTFontRef font, const char *text, CGFloat x, CGFloat y,
                      CGColorRef color);

#endif /* CORETEXT_H */
