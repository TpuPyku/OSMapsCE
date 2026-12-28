#include "yamaps.h"
#include <string.h>

// The scanline fillers' shared pieces - vtile.cpp's areas in a tile, bld3d.cpp's roofs in the frame: a row's crossings
// (px, 16.16) kept sorted, filled even-odd between them - and the frame times' counter of their logs.

void SpanInsert(int* xs, int& nx, int cap, int x)   // insertion: few crossings a row
{
    if (nx >= cap)
        return;
    int j = nx++;
    for (; j > 0 && xs[j - 1] > x; j--)
        xs[j] = xs[j - 1];
    xs[j] = x;
}

unsigned short Half565(unsigned short a, unsigned short b)   // half and half (each channel's low bit dropped)
{
    return (unsigned short)(((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1));
}

void SpanFill(unsigned short* row, const int* xs, int nx, int w, unsigned short color, bool half)
{
    for (int i = 0; i + 1 < nx; i += 2) {
        int a = (xs[i] + 0x7FFF) >> 16, b = (xs[i + 1] + 0x7FFF) >> 16;   // the pixels whose centres are in [a, b)
        a = a < 0 ? 0 : a;
        b = b > w ? w : b;
        if (half)   // (the test out of the pixels' loop: vtile.cpp's tiles fill this way)
            for (int x = a; x < b; x++)
                row[x] = Half565(row[x], color);
        else
            for (int x = a; x < b; x++)
                row[x] = color;
    }
}

int CmpFirstInt(const void* a, const void* b)
{
    return *(const int*)a - *(const int*)b;
}

bool FrameTimesAdd(FrameTimes& t, DWORD ms, int a, int b)
{
    if (t.frames == kFrameTimesN)
        memset(&t, 0, sizeof(t));
    t.ms += ms;
    t.max = ms > t.max ? ms : t.max;
    t.a += a;
    t.b += b;
    return ++t.frames == kFrameTimesN;
}
