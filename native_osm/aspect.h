// aspect.h - the head unit's pixels 1.106 times wider than tall (VestaCore vaspect.h: the factor, the math): what must
// keep its real proportions - the car's arrow, the marks and signs, the round buttons and discs, the turn's picture, the
// buttons' pictures - drawn narrower about its own middle; text, rectangular cards and panels, layout and the touch
// zones as they are. g_asp: the correction on (the unit: always; the PC's square pixels: started with /aspect).
// The pure part here (test_ui); the GDI calls narrowed about a centre in aspect.cpp.
#ifndef ASPECT_H
#define ASPECT_H
#include <windows.h>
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

// GDI's shapes with their x narrowed about cx (aspect.cpp): the box's right and bottom as GDI's (not drawn)
typedef BOOL (WINAPI* AspBoxFn)(HDC, int, int, int, int);    // Ellipse, Rectangle
typedef BOOL (WINAPI* AspPolyFn)(HDC, const POINT*, int);    // Polygon, Polyline
void ABox(HDC dc, AspBoxFn f, int cx, int l, int t, int r, int b);
void ARoundRect(HDC dc, int cx, int l, int t, int r, int b, int d);   // d: the corners across (RoundRect's), tall
void AFillRect(HDC dc, int cx, const RECT& r, HBRUSH b);
enum { kAspPolyMax = 16 };
void APoly(HDC dc, AspPolyFn f, int cx, const POINT* p, int n);   // n <= kAspPolyMax (more: none drawn)

#endif
