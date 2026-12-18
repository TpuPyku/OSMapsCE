// aspect.h - the head unit's pixels 1.106 times wider than tall (VestaCore vaspect.h: the factor, the math): what must
// keep its real proportions - the car's arrow, the marks and signs, the round buttons and discs, the turn's picture, the
// buttons' pictures - drawn narrower about its own middle; text, rectangular cards and panels, layout and the touch
// zones as they are. g_asp: the correction on (the unit: always; the PC's square pixels: started with /aspect).
// The pure part here (test_ui); the GDI calls narrowed about a centre in aspect.cpp.
#ifndef ASPECT_H
#define ASPECT_H
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "vaspect.h"

#ifdef UNDER_CE
static const bool g_asp = true;
#else
extern bool g_asp;
#endif

// x moved toward the centre cx (or away from it): as far across as it looks on the unit
static int AspAround(int x, int cx, bool on)
{
    return cx + PxAspX(x - cx, on);
}

// A box narrowed about cx ...
static RECT AspAbout(int cx, int l, int t, int r, int b, bool on)
{
    RECT n = { AspAround(l, cx, on), t, AspAround(r, cx, on), b };
    return n;
}

// ... about its own middle
static RECT AspRect(const RECT& r, bool on)
{
    return AspAbout((r.left + r.right) / 2, r.left, r.top, r.right, r.bottom, on);
}

// A box w x h with corners of d across (RoundRect's) is a disc: square, its corners meeting; false too when off (as
// a rounded box then: nothing to narrow)
static bool AspDisc(int w, int h, int d, bool on)
{
    return on && w == h && d >= w;
}

// One row of w px drawn over what was there (under): what the drawing changed narrowed to PxAspX(w) about the row's
// middle - a new pixel drawn where over half of it was - the rest as under. (For a picture drawn by another's code at
// its own width: VestaCore VNavDrawTurn.) Wider than kAspRowMax: left as drawn.
enum { kAspRowMax = 256 };

static void AspNarrowRow(unsigned short* row, const unsigned short* under, int w, bool on)
{
    if (w > kAspRowMax)
        return;
    int dw = PxAspX(w, on);
    unsigned short drawn[kAspRowMax], mask[kAspRowMax];
    for (int x = 0; x < w; x++) {
        drawn[x] = row[x];
        mask[x] = row[x] != under[x] ? 0xFFFF : 0;
        row[x] = under[x];
    }
    PxAspSqueeze(drawn, w, 1, dw);
    PxAspSqueeze(mask, w, 1, dw);
    unsigned short* out = row + (w - dw) / 2;
    for (int x = 0; x < dw; x++)
        if ((mask[x] & 0x07E0) >= 0x0400)   // (its green, 6 bits: drawn over 32 of 63)
            out[x] = drawn[x];
}

// The box r all in a frame cw x ch, not empty
static bool AspInFrame(const RECT& r, int cw, int ch)
{
    return r.left >= 0 && r.top >= 0 && r.right <= cw && r.bottom <= ch && r.left < r.right && r.top < r.bottom;
}

// A box of the frame (rows bottom-up, stride px apart, cw x ch) before a drawing into it: its rows top-down in a new
// block, for AspNarrowBox after the drawing; NULL: not wanted (off), no frame, the box not all in it, no memory
static unsigned short* AspGrab(const unsigned short* frame, int stride, int cw, int ch, const RECT& r, bool on)
{
    if (!on || !frame || !AspInFrame(r, cw, ch))
        return NULL;
    int w = r.right - r.left;
    unsigned short* under = (unsigned short*)malloc(w * (r.bottom - r.top) * sizeof(*under));
    for (int y = r.top; under && y < r.bottom; y++)
        memcpy(under + (y - r.top) * w, frame + (ch - 1 - y) * stride + r.left, w * sizeof(*under));
    return under;
}

// ... after it: what the drawing changed in the box narrowed about its middle, row by row (AspNarrowRow); under freed
static void AspNarrowBox(unsigned short* frame, int stride, int ch, const RECT& r, unsigned short* under)
{
    if (!under)
        return;
    int w = r.right - r.left;
    for (int y = r.top; y < r.bottom; y++)
        AspNarrowRow(frame + (ch - 1 - y) * stride + r.left, under + (y - r.top) * w, w, true);
    free(under);
}

// GDI's shapes with their x narrowed about cx (aspect.cpp): the box's right and bottom as GDI's (not drawn)
typedef BOOL (WINAPI* AspBoxFn)(HDC, int, int, int, int);    // Ellipse, Rectangle
typedef BOOL (WINAPI* AspPolyFn)(HDC, const POINT*, int);    // Polygon, Polyline
void ABox(HDC dc, AspBoxFn f, int cx, int l, int t, int r, int b);
void ARoundRect(HDC dc, int cx, int l, int t, int r, int b, int d);   // d: the corners across (RoundRect's), tall
void AFillRect(HDC dc, int cx, const RECT& r, HBRUSH b);
enum { kAspPolyMax = 16 };
void APoly(HDC dc, AspPolyFn f, int cx, const POINT* p, int n);   // n <= kAspPolyMax (more: none drawn)

#endif
