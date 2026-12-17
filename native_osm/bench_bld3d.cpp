// The buildings' boxes' speed (bld3d.cpp) on the device or the Device Emulator, as bench_tilt.cpp: a city's z14 tiles
// (bench_bld3d.bin next to the exe: n, then n x (x, y, length, MVT) - a pack's tiles round a centre, the middle one
// the view's) kept as the app keeps them, then frames like the app's (800 x 480, z16 at 55 degrees, z17 at 65,
// turning): the tilted frame (TiltWarp, as bench_tilt) and the boxes over it, each timed. Writes bench_bld3d.txt
// next to the exe (and prints it).
#include "yamaps.h"
#include <stdio.h>
#include <stdlib.h>

Config  g_cfg;
wchar_t g_dir[MAX_PATH];
void Log(const char*, ...) {}
const wchar_t* MapFace() { return L"Tahoma"; }
bool SameKey(const MapRequest& a, const MapRequest& b)
{
    return a.src == b.src && a.z == b.z && a.x == b.x && a.y == b.y;
}
bool VPackTile(const MapRequest&, unsigned char**, int*) { return false; }
int VOverviewZ() { return -1; }
bool VOverviewTile(const MapRequest&, unsigned char**, int*) { return false; }
void CachePath(wchar_t* out, const MapRequest&) { out[0] = 0; }
bool ReadWholeFile(const wchar_t*, unsigned char**, int*) { return false; }
void CacheCountSaved(int, int) {}

static const int W = 800, H = 480, kNear = 5 * TILE, kFar = 6 * TILE;
static unsigned short *s_near, *s_far, *s_dst;
static FILE* s_out;

static void Say(const char* fmt, int a, int b, int c, int d)
{
    char line[200];
    _snprintf(line, sizeof(line), fmt, a, b, c, d);
    printf("%s", line);
    fputs(line, s_out);
}

static __int64 Us()   // (the tick count's 15 ms steps too coarse here)
{
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return c.QuadPart * 1000000 / f.QuadPart;
}

static RingView View(const unsigned short* bits, int px, double cx, double cy, double half)
{
    int i0 = (int)floor((cx - half) / TILE), j0 = (int)floor((cy - half) / TILE);
    int i1 = (int)floor((cx + half) / TILE), j1 = (int)floor((cy + half) / TILE);
    RingView v = { bits + (px - 1) * px, -px, px, 0, i0 * TILE, j0 * TILE, (i1 + 1) * TILE, (j1 + 1) * TILE };
    return v;
}

static int Load(const wchar_t* path, int* cx, int* cy)   // the tiles kept; the middle one's x, y
{
    FILE* f = _wfopen(path, L"rb");
    int n = 0, kept = 0;
    if (!f || fread(&n, 4, 1, f) != 1)
        return 0;
    for (int i = 0; i < n; i++) {
        int h[3];
        if (fread(h, 4, 3, f) != 3)
            break;
        unsigned char* data = (unsigned char*)malloc(h[2]);
        fread(data, 1, h[2], f);
        MapRequest r = { SRC_OSM, 14, h[0], h[1] };
        Image im = { 0 };
        if (VTileRender(r, data, h[2], &im))
            kept++;
        ImageFree(&im);
        free(data);
        if (i == n / 2) {
            *cx = h[0];
            *cy = h[1];
        }
    }
    fclose(f);
    return kept;
}

static void Frames(int z, int pitch, int cx, int cy, bool boxes, int style)
{
    int frames = 200, drawn = 0;
    __int64 warp = 0, bld = 0;
    double tile = 256.0 * (1 << (z - 14));
    for (int f = 0; f < frames; f++) {
        double angle = f * 13.0, vx = (cx + 0.5) * tile + f * 7.25, vy = (cy + 0.5) * tile - f * 5.5;
        double a = angle * M_PI / 180;
        RingView rings[2] = { View(s_near, kNear, vx, vy, 511),
                              View(s_far, kFar, vx + 600 * sin(a), vy - 600 * cos(a), 639) };
        Tilt t;
        TiltMake(&t, H * 0.25, H * 0.25, 1150, pitch);
        __int64 t0 = Us();
        TiltWarp(rings, 2, t, W, H, vx, vy, angle, false, s_dst + (H - 1) * W, -W);
        __int64 t1 = Us();
        BldFrame bf = { s_dst + (H - 1) * W, -W, W, H, vx, vy, angle, 156543.034 * 0.6 / (1 << z), z, false,
                        style };
        if (boxes)
            drawn += Bld3dDraw(t, bf);
        warp += t1 - t0;
        bld += Us() - t1;
    }
    Say("z%d pitch %d style %d:%c", z, pitch, style, ' ');
    Say(" the frame %d us, the boxes %d us%c%c", (int)(warp / frames),
        (int)(bld / frames), ' ', ' ');
    Say(" (%d buildings a frame)%c%c%c\r\n", drawn / frames, ' ', ' ', ' ');
}

#ifdef UNDER_CE
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
#else
int main()
#endif
{
    wchar_t path[MAX_PATH];
    GetModuleFileName(NULL, path, MAX_PATH);
    wcscpy(wcsrchr(path, L'\\') + 1, L"bench_bld3d.txt");
    s_out = _wfopen(path, L"w");
    wcscpy(wcsrchr(path, L'\\') + 1, L"bench_bld3d.bin");
    s_near = (unsigned short*)malloc(kNear * kNear * 2);
    s_far = (unsigned short*)malloc(kFar * kFar * 2);
    s_dst = (unsigned short*)malloc(W * H * 2);
    for (int i = 0; i < kNear * kNear; i++)
        s_near[i] = (unsigned short)(i * 2654435761u >> 16);
    for (int i = 0; i < kFar * kFar; i++)
        s_far[i] = (unsigned short)(i * 40503u >> 8);
    VTileInit();
    g_cfg.buildings3d = 1;
    int cx = 0, cy = 0;
    DWORD t0 = GetTickCount();
    int kept = Load(path, &cx, &cy);
    Say("tiles parsed and kept: %d (%d ms)%c%c\r\n", kept, (int)(GetTickCount() - t0), ' ', ' ');
    for (int z = 16; z <= 18; z++) {   // (the styles: solid, see-through, low, both)
        Frames(z, 45 + (z - 15) * 10, cx, cy, false, 0);
        for (int style = 0; style < 4; style++)
            Frames(z, 45 + (z - 15) * 10, cx, cy, true, style);
    }
    fclose(s_out);
    return 0;
}
