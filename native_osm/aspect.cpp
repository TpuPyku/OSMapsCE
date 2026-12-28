// aspect.cpp - GDI's shapes with their x narrowed about a centre (aspect.h): the marks, signs and discs drawn by hand.
#include "aspect.h"

#ifndef UNDER_CE
bool g_asp;   // (the PC: wWinMain, /aspect)
#endif

static int AX(int x, int cx)
{
    return AspAround(x, cx, g_asp);
}

void ABox(HDC dc, AspBoxFn f, int cx, int l, int t, int r, int b)
{
    f(dc, AX(l, cx), t, AX(r, cx), b);
}

void ARoundRect(HDC dc, int cx, int l, int t, int r, int b, int d)
{
    RECT n = AspAbout(cx, l, t, r, b, g_asp);
    RoundRect(dc, n.left, n.top, n.right, n.bottom, PxAspX(d, g_asp), d);
}

void AFillRect(HDC dc, int cx, const RECT& r, HBRUSH b)
{
    RECT n = AspAbout(cx, r.left, r.top, r.right, r.bottom, g_asp);
    FillRect(dc, &n, b);
}

void APoly(HDC dc, AspPolyFn f, int cx, const POINT* p, int n)
{
    POINT q[kAspPolyMax];
    if (n > kAspPolyMax)
        return;
    for (int i = 0; i < n; i++) {
        q[i].x = AX(p[i].x, cx);
        q[i].y = p[i].y;
    }
    f(dc, q, n);
}
