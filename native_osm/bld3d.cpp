#include "yamaps.h"
#include <stdlib.h>
#include <string.h>

// The buildings as boxes in the third person's view (the user 2026-12-17: "3D houses - a trial: will it be slow?
// Navitel copes"). The z14 data tiles' building outlines with their heights (Protomaps' "height", OpenMapTiles'
// "render_height", metres) kept as vtile.cpp parses a tile (BldBegin .. BldRing .. BldEnd, its lock held); drawn into
// the tilted frame (TiltWarp's) from z16: per building its walls that face the camera, far to near, then its roof - the
// ground ring lifted by the height; the buildings far to near, the nearest kBldDraw of them.
// The camera (tilt.cpp) is a pinhole f px behind the car and rc px over the ground, its image plane upright: a point
// h px over the ground at the depth D = v + f (v: ahead of the car) is s = f / D times its flat offset sideways and
// h s px over its ground point. In integers (the unit's ARM has no FPU): 1/16 px, the scale s in 2.14, one division
// a point. Each face one colour: the roof lighter than the walls, a wall by its side (lit facing south or west), mixed
// with the fog's colour at the building's row.

enum { kSets = 12,          // the data tiles kept (a z16 view sees up to 3 x 3 z14 tiles)
       kSetPts = 16384,     // a tile's points kept at most (64 KB)
       kSetRings = kSetPts / 3,   // ... its rings and buildings (3 points a ring at least)
       kCands = 4096,       // the buildings in view a frame considered
       kBldPts = 1024,      // a building's points (bigger: not drawn)
       kBehindPx = 256,     // the depth behind the screen's bottom a roof may still rise into it from
       kRows = 1024, kXs = 256, kMinD = 256 };

struct Bld { int ring0; unsigned short nrings, npts; unsigned char hm; short x0, y0, x1, y1; };
struct BldSet { MapRequest key; short* pts; int npts; int* rings; int nrings; Bld* b; int nb; DWORD useTick; };

static BldSet s_sets[kSets];
static BldSet s_new;        // the tile being read (vtile.cpp's lock held)
static bool   s_newFull;    // ... a ring did not fit: the rest left out (a hole must not join another building)
static CRITICAL_SECTION s_cs;

void BldInit()
{
    InitializeCriticalSection(&s_cs);
}

int BldHeightM(int tagged)
{
    return tagged <= 0 ? kBldDefaultM : tagged < 3 ? 3 : tagged > 250 ? 250 : tagged;
}

static void FreeSet(BldSet& s)   // (a set is one block: pts, rings, buildings)
{
    free(s.pts);
    memset(&s, 0, sizeof(s));
}

// One block for np points, nr rings, nb buildings: the set's arrays in it; false - no memory
static bool Alloc(BldSet& s, int np, int nr, int nb)
{
    int ap = (np * 2 * sizeof(short) + 3) & ~3, ar = nr * 2 * sizeof(int);
    char* m = (char*)malloc(ap + ar + nb * sizeof(Bld) + 4);
    s.pts = (short*)m;
    s.rings = (int*)(m + ap);
    s.b = (Bld*)(m + ap + ar);
    return m != NULL;
}

static BldSet* Kept(const MapRequest& key)   // (s_cs held)
{
    for (int i = 0; i < kSets; i++)
        if (s_sets[i].useTick && SameKey(s_sets[i].key, key))
            return &s_sets[i];
    return NULL;
}

bool BldBegin(const MapRequest& key)
{
    EnterCriticalSection(&s_cs);
    BldSet* k = Kept(key);
    if (k)
        k->useTick = GetTickCount();
    LeaveCriticalSection(&s_cs);
    if (k)
        return false;
    FreeSet(s_new);
    s_newFull = false;
    s_new.key = key;
    return Alloc(s_new, kSetPts, kSetRings, kSetRings);
}

// Twice the ring's area, tile units (y down): positive - an exterior ring (MVT's), negative - a hole
static __int64 Area2(const short* xy, int n)
{
    __int64 a = 0;
    for (int i = 0, j = n - 1; i < n; j = i++)
        a += (__int64)xy[j * 2] * xy[i * 2 + 1] - (__int64)xy[i * 2] * xy[j * 2 + 1];
    return a;
}

static void Box(Bld& b, const short* xy, int n)
{
    b.x0 = b.x1 = xy[0];
    b.y0 = b.y1 = xy[1];
    for (int i = 1; i < n; i++) {
        short x = xy[i * 2], y = xy[i * 2 + 1];
        b.x0 = x < b.x0 ? x : b.x0;
        b.x1 = x > b.x1 ? x : b.x1;
        b.y0 = y < b.y0 ? y : b.y0;
        b.y1 = y > b.y1 ? y : b.y1;
    }
}

static void NewBld(BldSet& s, const short* xy, int n, int heightM)   // a building begun by its exterior ring
{
    Bld& b = s.b[s.nb++];
    b.ring0 = s.nrings;
    b.nrings = b.npts = 0;
    b.hm = (unsigned char)heightM;
    Box(b, xy, n);
}

// The ring kept: an exterior (area > 0) starts a building, a hole (< 0) joins the last; none past the room (nor any
// after: a hole must not join another building), no area, a hole before any building - left out
static bool Wanted(const BldSet& s, const short* xy, int n, __int64* area)
{
    s_newFull |= s.npts + n > kSetPts;
    *area = Area2(xy, n);
    return !s_newFull && *area && (*area > 0 || s.nb);
}

void BldRing(const short* xy, int n, int heightM)
{
    BldSet& s = s_new;
    __int64 a;
    if (!s.pts || n < 3 || !Wanted(s, xy, n, &a))
        return;
    if (a > 0)
        NewBld(s, xy, n, heightM);
    Bld& b = s.b[s.nb - 1];
    s.rings[s.nrings * 2] = s.npts;
    s.rings[s.nrings * 2 + 1] = n;
    s.nrings++;
    b.nrings++;
    b.npts = (unsigned short)(b.npts + n);   // (kSetPts at most)
    memcpy(s.pts + s.npts * 2, xy, n * 2 * sizeof(short));
    s.npts += n;
}

// The set read moved into a block of its own size (no memory: left as it is)
static void Pack(BldSet& s)
{
    BldSet e = s;
    if (!Alloc(e, s.npts, s.nrings, s.nb))
        return;
    memcpy(e.pts, s.pts, s.npts * 2 * sizeof(short));
    memcpy(e.rings, s.rings, s.nrings * 2 * sizeof(int));
    memcpy(e.b, s.b, s.nb * sizeof(Bld));
    free(s.pts);
    s = e;
}

void BldEnd()
{
    if (!s_new.pts)
        return;
    Pack(s_new);
    s_new.useTick = GetTickCount();
    Log("bld3d: %d/%d/%d: %d buildings, %d points%s", s_new.key.z - VEC_ZBASE, s_new.key.x, s_new.key.y, s_new.nb,
        s_new.npts, s_newFull ? " (full)" : "");
    EnterCriticalSection(&s_cs);
    BldSet* old = &s_sets[0];
    for (int i = 1; i < kSets; i++)
        old = s_sets[i].useTick < old->useTick ? &s_sets[i] : old;
    FreeSet(*old);
    *old = s_new;
    LeaveCriticalSection(&s_cs);
    memset(&s_new, 0, sizeof(s_new));
}

static int KeptNumber(const MapRequest& key, int i)   // the buildings kept (i < 0), the i-th one's height; -1: none
{
    EnterCriticalSection(&s_cs);
    BldSet* k = Kept(key);
    int n = !k ? -1 : i < 0 ? k->nb : i < k->nb ? k->b[i].hm : -1;
    LeaveCriticalSection(&s_cs);
    return n;
}

int BldCount(const MapRequest& key)
{
    return KeptNumber(key, -1);
}

int BldHeight(const MapRequest& key, int i)
{
    return i < 0 ? -1 : KeptNumber(key, i);
}

bool BldBox(const MapRequest& key, int i, short box[4])
{
    EnterCriticalSection(&s_cs);
    BldSet* k = Kept(key);
    const Bld* b = k && i >= 0 && i < k->nb ? &k->b[i] : NULL;
    if (b) {
        box[0] = b->x0;
        box[1] = b->y0;
        box[2] = b->x1;
        box[3] = b->y1;
    }
    LeaveCriticalSection(&s_cs);
    return b != NULL;
}

// ---------------------------------------------------------------- the frame

// The frame's projection in integers: 1/16 px, the depth from the camera (D), the rows' fog
struct Proj {
    int f16, cf16, hz16, rc16, cx16;   // f, the car's flat row, the horizon's screen row, rc, the screen's middle
    int vmin16, vmax16;                // the depths ahead of the car seen: the bottom row's (less kBehindPx), the top's
    int unit, hk, maxH16;              // 1/16 px a tile unit; 1/16 px a metre (16.16); the highest roof
    int w, h, stride;
    unsigned short* top;
    bool night;
    int style;                         // kBldSeeThrough, kBldLow
};
// A data tile's units to the turned flat map (offsets from the view's centre, 1/16 px): (b + u * u. + v * v.) >> 16
struct SetXf { __int64 bx, by; int ux, uy, vx, vy; };
struct Pt { int x, gy, ry, d; };       // a point on the screen: x, its ground's row, its roof's (1/16 px), its D
struct Cand { int depth, set, bld; };
struct Wall { int a, b, d; bool lit; };

static Cand           s_cand[kCands];
static Pt             s_pt[kBldPts];
static Wall           s_wall[kBldPts];
static int            s_xs[kXs];
static unsigned char  s_rowA[kRows];       // the fog over a screen row, 32nds
static unsigned short s_rowFog[kRows];     // ... its colour

// roof, lit wall, dark wall; by day, at night
static const unsigned char kFace[2][3][3] = { { { 232, 226, 218 }, { 206, 197, 187 }, { 184, 175, 165 } },
                                              { { 54, 60, 70 }, { 40, 45, 54 }, { 29, 33, 40 } } };

static int RowOf(int y16)   // the first row whose centre is at y16 or past it
{
    return (y16 + 7) >> 4;
}

static void FogRows(const Tilt& t, Proj& p)
{
    for (int y = 0; y < p.h; y++) {
        double fy, k, fade;
        unsigned char c[3];
        TiltFog(t, y - p.h / 2.0, p.night, c);
        s_rowFog[y] = RGB565(c[0], c[1], c[2]);
        s_rowA[y] = (unsigned char)(TiltRow(t, y - p.h / 2.0, &fy, &k, &fade) ? (fade > 1 ? 32 : (int)(fade * 32 + 0.5))
                                                                               : 32);
    }
}

static void MakeProj(const Tilt& t, const BldFrame& f, Proj& p)
{
    p.w = f.w;
    p.h = f.h < kRows ? f.h : kRows;
    p.top = f.top;
    p.stride = f.stride;
    p.night = f.night;
    p.style = f.style;
    p.f16 = (int)(t.f * 16);
    p.cf16 = (int)(t.cf * 16);
    p.rc16 = (int)(t.rc * 16);
    p.hz16 = (int)((t.cs - t.rc + f.h / 2.0) * 16);
    p.cx16 = f.w * 8;
    p.unit = 1 << (f.z - VEC_MAXZ);
    p.hk = (int)(16 / f.mpp * 65536);
    p.maxH16 = p.rc16 * 3 / 4;
    p.vmin16 = (int)((TiltAhead(t, f.h / 2.0) - kBehindPx) * 16);
    double top = TiltAhead(t, -f.h / 2.0);
    p.vmax16 = (int)((top < t.fog ? top : t.fog) * 16);
    FogRows(t, p);
}

static SetXf MakeXf(const BldFrame& f, const Proj& p, const MapRequest& key)
{
    double a = f.angle * M_PI / 180, c = cos(a) * 65536, s = sin(a) * 65536;
    double tile = (double)TILE * p.unit;   // a data tile's world px at the view's zoom
    double x0 = (key.x * tile - f.vx) * 16, y0 = (key.y * tile - f.vy) * 16;
    SetXf x;
    x.bx = (__int64)(x0 * c + y0 * s);
    x.by = (__int64)(-x0 * s + y0 * c);
    x.ux = (int)(p.unit * c);
    x.vx = (int)(p.unit * s);
    x.uy = (int)(-p.unit * s);
    x.vy = (int)(p.unit * c);
    return x;
}

static void Flat(const SetXf& x, int u, int v, int* fx, int* fy)
{
    *fx = (int)((x.bx + (__int64)u * x.ux + (__int64)v * x.vx) >> 16);
    *fy = (int)((x.by + (__int64)u * x.uy + (__int64)v * x.vy) >> 16);
}

static void Project(const Proj& p, const SetXf& x, int u, int v, int h16, Pt* o)
{
    int fx, fy;
    Flat(x, u, v, &fx, &fy);
    int d = p.cf16 + p.f16 - fy;
    d = d < kMinD ? kMinD : d;
    int s = (p.f16 << 14) / d;   // (f16 < 2^17)
    o->x = p.cx16 + (int)(((__int64)fx * s) >> 14);   // (Seen: s <= ~1.4 - the fills' 16.16 px within an int)
    o->gy = p.hz16 + (int)(((__int64)p.rc16 * s) >> 14);
    o->ry = o->gy - (int)(((__int64)h16 * s) >> 14);
    o->d = d;
}

// The building in view: its box's circle within the seen depths and the screen's sides; its depth ahead of the car
static bool Seen(const Proj& p, const SetXf& x, const Bld& b, int* depth)
{
    int fx, fy, r = ((b.x1 - b.x0) + (b.y1 - b.y0)) / 2 * p.unit;   // (over the half diagonal)
    Flat(x, (b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2, &fx, &fy);
    int ahead = p.cf16 - fy;
    if (ahead + r < p.vmin16 || ahead - r > p.vmax16 || ahead - r + p.f16 < kMinD)
        return false;
    int side = fx < 0 ? -fx : fx;   // (the far side's scale is the smallest: the screen's half wide there)
    *depth = ahead;
    return (__int64)(side - r) * p.f16 <= (__int64)(p.w * 8 + 16 * 16) * (ahead + r + p.f16);
}

static int Collect(const BldFrame& f, const Proj& p, SetXf* xf)   // (s_cs held) the candidates, nearest first
{
    int n = 0;
    DWORD now = GetTickCount();
    for (int si = 0; si < kSets; si++) {
        const BldSet& s = s_sets[si];
        if (!s.useTick || s.key.z != VEC_ZBASE + VEC_MAXZ)
            continue;
        xf[si] = MakeXf(f, p, s.key);
        int n0 = n;
        for (int bi = 0; bi < s.nb && n < kCands; bi++)
            if (Seen(p, xf[si], s.b[bi], &s_cand[n].depth)) {
                s_cand[n].set = si;
                s_cand[n++].bld = bi;
            }
        if (n > n0)
            s_sets[si].useTick = now;   // (seen: kept before the others)
    }
    qsort(s_cand, n, sizeof(Cand), CmpFirstInt);   // (by depth)
    return n;
}

// ---- the faces

static void FillColumn(const Proj& p, int c, int y0, int y1, unsigned short color)   // rows of [y0, y1) 1/16 px
{
    int r0 = RowOf(y0), r1 = RowOf(y1);
    r0 = r0 < 0 ? 0 : r0;
    r1 = r1 > p.h ? p.h : r1;
    unsigned short* d = p.top + r0 * p.stride + c;
    if (p.style & kBldSeeThrough)
        for (int r = r0; r < r1; r++, d += p.stride)
            *d = Half565(*d, color);
    else
        for (int r = r0; r < r1; r++, d += p.stride)
            *d = color;
}

// A wall from the screen points l to r (l left), its top the roofs' line, its bottom the ground's: by columns
static void FillWall(const Proj& p, const Pt& l, const Pt& r, unsigned short color)
{
    int c0 = RowOf(l.x), c1 = RowOf(r.x), dx = r.x - l.x;
    c0 = c0 < 0 ? 0 : c0;
    c1 = c1 > p.w ? p.w : c1;
    if (c0 >= c1)
        return;
    __int64 tdx = ((__int64)(r.ry - l.ry) << 16) / dx, bdx = ((__int64)(r.gy - l.gy) << 16) / dx;
    int x = c0 * 16 + 8 - l.x;
    __int64 t = ((__int64)l.ry << 16) + tdx * x, b = ((__int64)l.gy << 16) + bdx * x;
    for (int c = c0; c < c1; c++, t += tdx * 16, b += bdx * 16)
        FillColumn(p, c, (int)(t >> 16), (int)(b >> 16), color);
}

static void SortWalls(int n)   // far to near (insertion: few)
{
    for (int i = 1; i < n; i++) {
        Wall w = s_wall[i];
        int j = i;
        for (; j > 0 && s_wall[j - 1].d < w.d; j--)
            s_wall[j] = s_wall[j - 1];
        s_wall[j] = w;
    }
}

// The walls facing the camera: an exterior ring goes clockwise (MVT), a hole the other way - either way the face
// seen is the edge going right to left on the screen. Lit: its outward side (dy, -dx) to the south or the west.
static int Walls(const BldSet& s, const Bld& b)
{
    int n = 0;
    for (int ri = 0, k = 0; ri < b.nrings; ri++) {
        int p0 = s.rings[(b.ring0 + ri) * 2], pn = s.rings[(b.ring0 + ri) * 2 + 1];
        for (int i = 0; i < pn; i++) {
            int j = i + 1 < pn ? i + 1 : 0;
            const Pt& a = s_pt[k + i];
            const Pt& c = s_pt[k + j];
            int dx = s.pts[(p0 + j) * 2] - s.pts[(p0 + i) * 2], dy = s.pts[(p0 + j) * 2 + 1] - s.pts[(p0 + i) * 2 + 1];
            if (c.x >= a.x)
                continue;
            Wall w = { k + i, k + j, a.d + c.d, dx + dy < 0 };
            s_wall[n++] = w;
        }
        k += pn;
    }
    SortWalls(n);
    return n;
}

// The roof's edges: the rows [r0, r1) whose centre the edge a - b spans, x at r0's centre and a row on (px, 16.16)
struct Span { int r0, r1; __int64 x, dx; };
static Span s_span[kBldPts];

static bool SpanOf(const Pt& a, const Pt& b, Span* e)
{
    const Pt& u = a.ry < b.ry ? a : b;
    const Pt& d = a.ry < b.ry ? b : a;
    e->r0 = RowOf(u.ry);
    e->r1 = RowOf(d.ry);
    if (e->r0 >= e->r1)
        return false;
    e->dx = ((__int64)(d.x - u.x) << 16) / (d.ry - u.ry);   // (1/16 px a 1/16 px of y = px a row)
    e->x = ((((__int64)u.x) << 16) + e->dx * (e->r0 * 16 + 8 - u.ry)) >> 4;
    return true;
}

static int Spans(const BldSet& s, const Bld& b, int* r0, int* r1)   // the roof's edges into s_span; their rows
{
    int n = 0;
    *r0 = 1 << 30;
    *r1 = -(1 << 30);
    for (int ri = 0, k = 0; ri < b.nrings; ri++) {
        int pn = s.rings[(b.ring0 + ri) * 2 + 1];
        for (int i = 0; i < pn; i++)
            if (SpanOf(s_pt[k + i], s_pt[k + (i + 1 < pn ? i + 1 : 0)], &s_span[n])) {
                *r0 = s_span[n].r0 < *r0 ? s_span[n].r0 : *r0;
                *r1 = s_span[n].r1 > *r1 ? s_span[n].r1 : *r1;
                n++;
            }
        k += pn;
    }
    return n;
}

static void Roof(const Proj& p, const BldSet& s, const Bld& b, unsigned short color)
{
    int r0, r1, n = Spans(s, b, &r0, &r1);
    r0 = r0 < 0 ? 0 : r0;
    r1 = r1 > p.h ? p.h : r1;
    for (int r = r0; r < r1; r++) {
        int nx = 0;
        for (int i = 0; i < n; i++)
            if (r >= s_span[i].r0 && r < s_span[i].r1)
                SpanInsert(s_xs, nx, kXs, (int)(s_span[i].x + s_span[i].dx * (r - s_span[i].r0)));
        SpanFill(p.top + r * p.stride, s_xs, nx, p.w, color, (p.style & kBldSeeThrough) != 0);
    }
}

static unsigned short Face(const Proj& p, int face, int row)   // a face's colour mixed with the fog at the row
{
    const unsigned char* c = kFace[p.night ? 1 : 0][face];
    row = row < 0 ? 0 : row >= p.h ? p.h - 1 : row;
    return Blend565(RGB565(c[0], c[1], c[2]), s_rowFog[row], s_rowA[row]);
}

static int ProjectAll(const Proj& p, const BldSet& s, const SetXf& x, const Bld& b)   // the points into s_pt
{
    int hm = p.style & kBldLow ? (b.hm / 2 < kBldLowM ? b.hm / 2 : kBldLowM) : b.hm;
    int h16 = (int)(((__int64)hm * p.hk) >> 16), n = 0;
    h16 = h16 > p.maxH16 ? p.maxH16 : h16;
    for (int ri = 0; ri < b.nrings; ri++) {
        int p0 = s.rings[(b.ring0 + ri) * 2], pn = s.rings[(b.ring0 + ri) * 2 + 1];
        for (int i = 0; i < pn; i++, n++)
            Project(p, x, s.pts[(p0 + i) * 2], s.pts[(p0 + i) * 2 + 1], h16, &s_pt[n]);
    }
    return n;
}

static void DrawBld(const Proj& p, const BldSet& s, const SetXf& x, const Bld& b)
{
    if (b.npts > kBldPts)
        return;
    ProjectAll(p, s, x, b);
    int row = s_pt[0].gy >> 4;
    unsigned short lit = Face(p, 1, row), dark = Face(p, 2, row);
    for (int i = 0, n = Walls(s, b); i < n; i++)
        FillWall(p, s_pt[s_wall[i].b], s_pt[s_wall[i].a], s_wall[i].lit ? lit : dark);
    Roof(p, s, b, Face(p, 0, row));
}

int Bld3dDraw(const Tilt& t, const BldFrame& f)
{
    if (f.z < kBldMinZ)
        return 0;
    DWORD t0 = GetTickCount();
    Proj p;
    MakeProj(t, f, p);
    static SetXf xf[kSets];
    EnterCriticalSection(&s_cs);
    int seen = Collect(f, p, xf), n = seen < kBldDraw ? seen : kBldDraw;
    for (int i = n; i-- > 0;)   // far to near
        DrawBld(p, s_sets[s_cand[i].set], xf[s_cand[i].set], s_sets[s_cand[i].set].b[s_cand[i].bld]);
    LeaveCriticalSection(&s_cs);
    static FrameTimes s_t;
    if (FrameTimesAdd(s_t, GetTickCount() - t0, n, seen))
        Log("bld3d: %d drawn of %d in view per frame, %lu ms avg, %lu max", s_t.a / kFrameTimesN, s_t.b / kFrameTimesN,
            s_t.ms / kFrameTimesN, s_t.max);
    return n;
}
