// The buildings' boxes of the third person's view (bld3d.cpp): buildings kept as a data tile's rings come, drawn into a
// frame as the app draws them (Bld3dDraw over a tilted view at z16, 55 degrees), checked by the pixels the driver sees
// where tilt.cpp puts the ground and the roofs. Exit code: the number of failed checks. (test_bld3d.bat builds and
// runs it.)
#include "yamaps.h"
#include <stdio.h>
#include <math.h>

enum { kBldPts_Test = 1024 };   // (bld3d.cpp's kBldPts)

Config  g_cfg;
void Log(const char*, ...) {}
bool SameKey(const MapRequest& a, const MapRequest& b)
{
    return a.src == b.src && a.z == b.z && a.x == b.x && a.y == b.y;
}

static int s_failed, s_checks;

static void Check(bool ok, const char* what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAIL: %s\n", what);
    }
}

enum { W = 800, H = 480, kBg = 0x1234 };
static const double kCar = H * 0.25, kMpp = 1.0;   // (a metre a px: the heights in px)
static unsigned short s_px[W * H];
static Tilt s_t;

static unsigned short Roof(bool night)
{
    return night ? RGB565(54, 60, 70) : RGB565(232, 226, 218);
}
static const unsigned short kLit = RGB565(206, 197, 187), kDark = RGB565(184, 175, 165);

static MapRequest Key(int i)   // a data tile of its own per check, far from the others
{
    MapRequest k = { SRC_OSM, VEC_ZBASE + 14, 1000 + i * 20, 1000 + i * 20 };
    return k;
}

// A box in the key's tile: its centre at flat (cx, ahead px before the car), w x d px, h m; the view at the tile's
// centre, north up (z16: 4 tile units a px)
struct Box { double cx, ahead, w, d; int h; };

static void Ring(const MapRequest& k, const Box& b, bool hole)
{
    double ox = 2048 + b.cx * 4, oy = 2048 + (kCar - b.ahead) * 4, hw = b.w * 2, hd = b.d * 2;
    short xy[8] = { (short)(ox - hw), (short)(oy - hd), (short)(ox + hw), (short)(oy - hd),
                    (short)(ox + hw), (short)(oy + hd), (short)(ox - hw), (short)(oy + hd) };
    if (hole) {   // (the other way round)
        short r[8] = { xy[0], xy[1], xy[6], xy[7], xy[4], xy[5], xy[2], xy[3] };
        memcpy(xy, r, sizeof(xy));
    }
    BldRing(xy, 4, b.h);
}

static void Keep(const MapRequest& k, const Box* b, int n)
{
    BldBegin(k);
    for (int i = 0; i < n; i++)
        Ring(k, b[i], false);
    BldEnd();
}

static int s_style;   // (BldFrame's: solid unless a check sets it)
static unsigned short Half(unsigned short a, unsigned short b);

static int Draw(const MapRequest& k, int z, bool night)
{
    for (int i = 0; i < W * H; i++)
        s_px[i] = kBg;
    double tile = 256.0 * (1 << (z - 14));
    BldFrame f = { s_px, W, W, H, k.x * tile + tile / 2, k.y * tile + tile / 2, 0, kMpp * 4 / (1 << (z - 14)), z, night,
                   s_style };
    return Bld3dDraw(s_t, f);
}

static unsigned short Px(double x, double y)
{
    int ix = (int)floor(x), iy = (int)floor(y);
    return ix >= 0 && iy >= 0 && ix < W && iy < H ? s_px[iy * W + ix] : 0;
}

// The screen point of the flat point (x, ahead px before the car), h px over the ground
static void At(double x, double ahead, double h, double* sx, double* sy)
{
    TiltProject(s_t, x, kCar - ahead, sx, sy);
    double s = s_t.f / (ahead + s_t.f);
    *sx += W / 2.0;
    *sy += H / 2.0 - h * s;
}

static void TestKeep()
{
    MapRequest k = Key(0);
    Check(BldCount(k) == -1, "keep: none before");
    Check(BldBegin(k), "keep: a new tile taken");
    Box out = { 0, 300, 40, 40, 20 }, in = { 0, 300, 10, 10, 20 }, other = { 100, 300, 20, 20, 33 };
    Ring(k, in, true);   // a hole before any building: left out
    Ring(k, out, false);
    Ring(k, in, true);   // its courtyard
    Ring(k, other, false);
    short flat[6] = { 0, 0, 10, 0, 20, 0 };
    BldRing(flat, 3, 9);   // no area: left out
    BldRing(flat, 2, 9);   // two points: left out
    BldEnd();
    Check(BldCount(k) == 2, "keep: two buildings (the hole joins the first, the stray hole and the line left out)");
    Check(BldHeight(k, 0) == 20 && BldHeight(k, 1) == 33, "keep: their heights");
    Check(BldHeight(k, 2) == -1 && BldHeight(k, -1) == -1, "keep: no third");
    Check(!BldBegin(k), "keep: kept already - not read again");
    Check(BldHeightM(0) == kBldDefaultM && BldHeightM(-5) == kBldDefaultM, "height: none - the default");
    Check(BldHeightM(1) == 3 && BldHeightM(3) == 3 && BldHeightM(25) == 25, "height: 3 m at least, else as tagged");
    Check(BldHeightM(250) == 250 && BldHeightM(251) == 250 && BldHeightM(900) == 250, "height: 250 m at most");
    MapRequest k2 = Key(9);
    BldBegin(k2);
    short tri[6] = { 0, 0, 100, 0, 100, 100 };
    BldRing(tri, 3, 9);   // a triangle: a building
    static short big[2 * 16384];
    for (int i = 0; i < 16384; i++) {   // a ring past the room: left out, and every ring after it
        big[i * 2] = (short)(i % 2 ? 4000 : i / 4);
        big[i * 2 + 1] = (short)(i % 2 ? i / 4 : 0);
    }
    big[0] = 0;
    big[1] = 4000;
    BldRing(big, 16382, 7);
    BldRing(tri, 3, 9);
    BldEnd();
    Check(BldCount(k2) == 1 && BldHeight(k2, 0) == 9, "keep: a triangle kept; past the room nothing more");
    MapRequest k3 = Key(16);
    BldBegin(k3);
    short tiny[6] = { 0, 0, 1, 0, 1, 1 }, odd[10] = { 50, 70, 90, 20, 130, 60, 110, 95, 60, 99 };
    BldRing(tiny, 3, 9);   // (twice its area: 1) a building, the first
    BldRing(odd, 5, 9);
    BldEnd();
    short box[4] = { 0 };
    Check(BldCount(k3) == 2 && BldBox(k3, 1, box) && box[0] == 50 && box[1] == 20 && box[2] == 130 && box[3] == 99,
          "keep: the tiny one a building; a ring's box");
    Check(!BldBox(k3, 2, box) && !BldBox(k3, -1, box) && !BldBox(Key(17), 0, box) && BldBox(k3, 0, box) && box[2] == 1,
          "keep: no box past them; the first one's");
    BldRing(tri, 3, 9);   // no tile begun: nothing (nor a crash)
    Check(BldCount(k3) == 2, "keep: a ring with no tile begun - nothing");
}

static void TestMany()   // 5000 triangles in a tile: each a building, its height kept
{
    MapRequest k = Key(18);
    BldBegin(k);
    for (int i = 0; i < 5000; i++) {
        short x = (short)(i % 70 * 58), y = (short)(i / 70 * 56), tri[6] = { x, y, (short)(x + 20), y, (short)(x + 20), (short)(y + 20) };
        BldRing(tri, 3, 3 + i % 200);
    }
    BldEnd();
    bool ok = BldCount(k) == 5000;
    for (int i = 0; ok && i < 5000; i++)
        ok = BldHeight(k, i) == 3 + i % 200;
    Check(ok, "many: 5000 kept, their heights");
}

static void TestBox()
{
    MapRequest k = Key(1);
    Box b = { 0, 300, 40, 40, 20 };
    Keep(k, &b, 1);
    Check(Draw(k, 15, false) == 0, "box: none at z15");
    Check(Draw(k, 16, false) == 1, "box: drawn at z16");
    double x, gy, ry, fy;
    At(0, 280, 0, &x, &gy);   // the near wall's middle: the ground, the roof
    At(0, 280, 20, &x, &ry);
    At(0, 320, 20, &x, &fy);   // the roof's far edge
    Check(Px(x, gy - 2) == kLit, "box: the near wall (facing south: lit) over the ground");
    Check(Px(x, gy + 2) == kBg, "box: nothing under the ground's line");
    Check(Px(x, ry - 2) == Roof(false), "box: the roof over the wall");
    Check(Px(x, (ry + gy) / 2) == kLit, "box: the wall between");
    Check(Px(x, fy - 2) == kBg, "box: nothing over the roof's far edge");
    Check(ry < gy - 10, "box: the roof lifted");
    Check(Draw(k, 16, true) == 1 && Px(x, ry - 2) == Roof(true), "box: the night's roof");
}

// The box alone in its tile drawn (as style): the pixel at the flat point (x, ahead), h px over the ground, dy under it
static unsigned short PxOf(int key, const Box& b, int style, double x, double ahead, double h, double dy)
{
    MapRequest k = Key(key);
    Keep(k, &b, 1);
    s_style = style;
    Draw(k, 16, false);
    s_style = 0;
    double sx, sy;
    At(x, ahead, h, &sx, &sy);
    return Px(sx, sy + dy);
}

static void TestOrder()   // a tall one behind a near one: the near one's roof over the far one's wall
{
    MapRequest k = Key(3);
    Box b[2] = { { 0, 300, 40, 40, 80 }, { 0, 470, 40, 40, 200 } };
    Keep(k, b, 2);
    Check(Draw(k, 16, false) == 2, "order: both drawn");
    double x, nr, fr, fg;
    At(0, 280, 80, &x, &nr);    // the near roof's near edge
    At(0, 320, 80, &x, &fr);    // ... far edge
    At(0, 450, 0, &x, &fg);     // the far one's ground
    Check(fr < fg && fg < nr, "order: the far wall behind the near roof (the check's premise)");
    Check(Px(x, (fg + nr) / 2) == Roof(false), "order: the near roof over the far wall");
    Check(Px(x, fr - 3) == kLit, "order: the far wall over the near roof's far edge");
}

static void TestCourtyard()
{
    MapRequest k = Key(4);
    Box out = { 0, 300, 120, 120, 6 }, in = { 0, 300, 80, 80, 6 };
    BldBegin(k);
    Ring(k, out, false);
    Ring(k, in, true);
    BldEnd();
    Draw(k, 16, false);
    double x, y, ny, nr;
    At(0, 300, 6, &x, &y);
    Check(Px(x, y) != Roof(false), "courtyard: no roof over it");
    At(0, 345, 6, &x, &ny);   // the roof behind the courtyard
    At(0, 355, 6, &x, &nr);
    Check(Px(x, (ny + nr) / 2) == Roof(false), "courtyard: the roof round it");
    At(0, 340, 0, &x, &ny);
    Check(Px(x, ny - 2) == kLit, "courtyard: its far wall seen");
}

static void TestFog()
{
    MapRequest k = Key(5);
    Box b[2] = { { 0, 700, 40, 40, 10 }, { 0, 1300, 40, 40, 10 } };
    Keep(k, b, 2);
    Check(Draw(k, 16, false) == 1, "fog: the one in it not drawn");
    double x, y;
    At(0, 700, 10, &x, &y);
    unsigned short c = Px(x, y);
    Check(c != Roof(false) && c != kBg && c != kLit, "fog: the far roof mixed with the fog");
    Box behind = { 0, -900, 40, 40, 10 };
    MapRequest k2 = Key(6);
    Keep(k2, &behind, 1);
    Check(Draw(k2, 16, false) == 0, "fog: none far behind the car");
    Box side = { 2000, 300, 40, 40, 10 };
    MapRequest k3 = Key(7);
    Keep(k3, &side, 1);
    Check(Draw(k3, 16, false) == 0, "fog: none far off the side");
}

static void TestCap()   // more than kBldDraw in view: the nearest kBldDraw
{
    MapRequest k = Key(8);
    static Box b[1600];
    for (int i = 0; i < 1600; i++) {
        Box e = { (i % 40) * 8 - 160.0, 40 + (i / 40) * 10.0, 3, 3, 10 };
        b[i] = e;
    }
    Keep(k, b, 1600);
    Check(BldCount(k) == 1600, "cap: all kept");
    Check(Draw(k, 16, false) == kBldDraw, "cap: kBldDraw drawn");
    double x, y;
    At(-160, 40, 10, &x, &y);
    Check(Px(x, y) == Roof(false), "cap: the nearest drawn");
}

static void TestFogColour()   // the far roof: its colour mixed with the fog's at its first point's row, as TiltWarp's
{
    MapRequest k = Key(10);
    Box b = { 0, 700, 40, 40, 10 };
    Keep(k, &b, 1);
    Draw(k, 16, false);
    double x, y, gx, gy, fy, kk, fade;
    At(0, 700, 10, &x, &y);
    At(-20, 720, 0, &gx, &gy);   // (the first point: the far left corner)
    int row = (int)(gy * 16) >> 4;
    unsigned char c[3];
    TiltFog(s_t, row - H / 2.0, false, c);
    TiltRow(s_t, row - H / 2.0, &fy, &kk, &fade);
    unsigned short want = Blend565(Roof(false), RGB565(c[0], c[1], c[2]), (int)(fade * 32 + 0.5));
    Check(Px(x, y) == want, "fog colour: the roof mixed by its row's fog");
}

static void TestTurned()   // heading east (90 degrees): a box east of the view straight ahead of the car
{
    MapRequest k = Key(11);
    double ox = 2048 + (300 - kCar) * 4, oy = 2048;   // (300 px ahead: east of the car)
    short xy[8] = { (short)(ox - 80), (short)(oy - 80), (short)(ox + 80), (short)(oy - 80),
                    (short)(ox + 80), (short)(oy + 80), (short)(ox - 80), (short)(oy + 80) };
    BldBegin(k);
    BldRing(xy, 4, 20);
    BldEnd();
    for (int i = 0; i < W * H; i++)
        s_px[i] = kBg;
    double tile = 1024;
    BldFrame f = { s_px, W, W, H, k.x * tile + tile / 2, k.y * tile + tile / 2, 90, kMpp, 16, false, 0 };
    Check(Bld3dDraw(s_t, f) == 1, "turned: drawn");
    double x, gy, ry;
    At(0, 280, 0, &x, &gy);
    At(0, 280, 20, &x, &ry);
    Check(Px(x, gy - 2) == kLit, "turned: the near wall (facing west: lit) over the ground");
    Check(Px(x, gy + 2) == kBg, "turned: nothing under it");
    Check(Px(x, ry - 2) == Roof(false), "turned: the roof over it");
}

static void TestTall()   // a steep view (75 degrees: the camera low), 250 m at 2 px a metre: the roof kept at 3/4 of rc
{
    MapRequest k = Key(13);
    Box b = { 0, 480, 40, 400, 250 };   // (deep: the roof seen from just over it)
    Keep(k, &b, 1);
    Tilt t0 = s_t;
    TiltMake(&s_t, kCar, kCar, 1150, 75);
    for (int i = 0; i < W * H; i++)
        s_px[i] = kBg;
    BldFrame f = { s_px, W, W, H, k.x * 1024.0 + 512, k.y * 1024.0 + 512, 0, kMpp / 2, 16, false, 0 };
    Bld3dDraw(s_t, f);
    double x, ly;
    At(0, 280, s_t.rc * 0.75, &x, &ly);
    Check(ly > 10 && Px(x, ly - 3) == Roof(false) && Px(x, ly + 3) != kBg && Px(x, ly + 3) != Roof(false),
          "tall: the roof at 3/4 of rc, the wall under it");
    s_t = t0;
}

// The silhouette: a convex box drawn solid is the convex hull of its eight corners on the screen - a pixel whose centre
// is over 0.2 px inside it painted, over 0.2 px outside not (the edges' rounding, the screen's sides)
struct P2 { double x, y; };

static double Cross(const P2& o, const P2& a, const P2& b)
{
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

static int Hull(P2* p, int n, P2* h)   // (the monotone chain: left turns kept)
{
    for (int i = 1; i < n; i++)
        for (int j = i; j > 0 && (p[j].x < p[j - 1].x || (p[j].x == p[j - 1].x && p[j].y < p[j - 1].y)); j--) {
            P2 t = p[j];
            p[j] = p[j - 1];
            p[j - 1] = t;
        }
    int k = 0;
    for (int i = 0; i < n; i++) {
        while (k >= 2 && Cross(h[k - 2], h[k - 1], p[i]) <= 0)
            k--;
        h[k++] = p[i];
    }
    for (int i = n - 2, t = k + 1; i >= 0; i--) {
        while (k >= t && Cross(h[k - 2], h[k - 1], p[i]) <= 0)
            k--;
        h[k++] = p[i];
    }
    return k - 1;
}

static double Inside(const P2* h, int n, double x, double y)   // the distance to the nearest edge: > 0 inside
{
    double d = 1e9;
    P2 q = { x, y };
    for (int i = 0; i < n; i++) {
        const P2& a = h[i];
        const P2& b = h[(i + 1) % n];
        double e = Cross(a, b, q) / sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
        d = e < d ? e : d;
    }
    return d;
}

// The box turned by deg about its centre (tile units, its ring as MVT's), drawn at z16 (mpp: metres a px) as style;
// the pixels off its hull
static int Outline(int key, const Box& b, double deg, double mpp, int style)
{
    MapRequest k = Key(key);
    double a = deg * M_PI / 180, c = cos(a), s = sin(a);
    double lx[4] = { -b.w * 2, b.w * 2, b.w * 2, -b.w * 2 }, ly[4] = { -b.d * 2, -b.d * 2, b.d * 2, b.d * 2 };
    short xy[8];
    for (int i = 0; i < 4; i++) {
        xy[i * 2] = (short)floor(2048 + b.cx * 4 + lx[i] * c - ly[i] * s + 0.5);
        xy[i * 2 + 1] = (short)floor(2048 + (kCar - b.ahead) * 4 + lx[i] * s + ly[i] * c + 0.5);
    }
    BldBegin(k);
    BldRing(xy, 4, b.h);
    BldEnd();
    for (int i = 0; i < W * H; i++)
        s_px[i] = kBg;
    BldFrame f = { s_px, W, W, H, k.x * 1024.0 + 512, k.y * 1024.0 + 512, 0, mpp, 16, false, style };
    Bld3dDraw(s_t, f);
    int top16 = (int)(s_t.rc * 16) * 3 / 4, h16 = (int)(b.h * 16 / mpp);
    double h = (h16 < top16 ? h16 : top16) / 16.0;
    P2 p[8], hl[9];
    for (int i = 0; i < 8; i++)
        At((xy[i % 4 * 2] - 2048) / 4.0, kCar - (xy[i % 4 * 2 + 1] - 2048) / 4.0, i < 4 ? 0 : h, &p[i].x, &p[i].y);
    int n = Hull(p, 8, hl), bad = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            double d = Inside(hl, n, x + 0.5, y + 0.5);
            bool painted = s_px[y * W + x] != kBg;
            bad += (d > 0.2 && !painted) || (d < -0.2 && painted);
        }
    return bad;
}

static void TestOutline()
{
    Box b = { 40, 300, 60, 30, 25 }, wide = { -580, 300, 700, 40, 10 }, low = { 30, -60, 80, 200, 10 };
    Check(Outline(50, b, 30, kMpp, 0) == 0, "outline: a turned box - its hull");
    Check(Outline(51, b, -50, kMpp, kBldSeeThrough) == 0, "outline: see-through - its hull");
    Check(Outline(56, b, 150, kMpp, 0) == 0, "outline: turned round - its first side facing");
    Check(Outline(52, wide, 10, kMpp, 0) == 0, "outline: past the screen's left side");
    Check(Outline(53, low, 15, kMpp, 0) == 0, "outline: past the screen's bottom");
    Box right = { 580, 300, 700, 40, 10 };
    Check(Outline(54, right, -10, kMpp, 0) == 0, "outline: past the screen's right side");
    Tilt t0 = s_t;
    TiltMake(&s_t, kCar, kCar, 1150, 70);   // (steeper: the roof past the screen's top)
    Box tall = { 0, 480, 40, 400, 250 };
    Check(Outline(55, tall, 20, kMpp / 2, 0) == 0, "outline: past the screen's top");
    s_t = t0;
}

// A building of n points (a square, its sides split): drawn up to kBldPts, past them not
static bool DrawnOf(int key, int n)
{
    MapRequest k = Key(key);
    static short xy[2 * 1100];
    int side = n / 4;
    for (int i = 0; i < n; i++) {   // (clockwise from the far left corner, as Ring's; the last side takes the rest)
        int e = i / side < 3 ? i / side : 3, j = i - e * side, m = e < 3 ? side : n - 3 * side;
        double t = 160.0 * j / m;
        double x = e == 0 ? -80 + t : e == 1 ? 80 : e == 2 ? 80 - t : -80;
        double y = e == 0 ? -80 : e == 1 ? -80 + t : e == 2 ? 80 : 80 - t;
        xy[i * 2] = (short)(2048 + x);
        xy[i * 2 + 1] = (short)(2048 + (kCar - 300) * 4 + y);
    }
    BldBegin(k);
    BldRing(xy, n, 20);
    BldEnd();
    Draw(k, 16, false);
    double x, gy;
    At(0, 280, 0, &x, &gy);
    return Px(x, gy - 2) == kLit;
}

static void TestPoints()
{
    Check(DrawnOf(36, kBldPts_Test), "points: 1024 drawn");
    Check(!DrawnOf(37, kBldPts_Test + 1), "points: 1025 not");
}

// A 10 x 10 px box (its circle's radius taken: 10 px) at (cx, ahead) alone in its tile: in view
static bool SeenAt(int key, double cx, double ahead)
{
    MapRequest k = Key(key);
    Box b = { cx, ahead, 10, 10, 10 };
    Keep(k, &b, 1);
    return Draw(k, 16, false) == 1;
}

static void TestSeen()   // the boxes' circles against the depths seen and the screen's sides (16 px past them)
{
    double top = TiltAhead(s_t, -H / 2.0), farA = top < s_t.fog ? top : s_t.fog, nearA = TiltAhead(s_t, H / 2.0) - 256;
    Check(SeenAt(60, 0, farA + 5) && !SeenAt(61, 0, farA + 15), "seen: the far end - its circle's near edge");
    Check(SeenAt(62, 0, nearA - 5) && !SeenAt(63, 0, nearA - 15), "seen: the near end - its circle's far edge");
    double side = 10 + (W / 2.0 + 16) * (300 + 10 + s_t.f) / s_t.f;
    Check(SeenAt(64, -(side - 0.6), 300) && !SeenAt(65, -(side + 0.6), 300), "seen: the left side, 16 px past it");
    Check(SeenAt(66, side - 0.6, 300) && !SeenAt(67, side + 0.6, 300), "seen: the right side");
    MapRequest k = { SRC_OSM, VEC_ZBASE + 15, Key(68).x, Key(68).y };   // (not z14 data: none)
    Box b = { 0, 300, 40, 40, 20 };
    Keep(k, &b, 1);
    Check(Draw(Key(68), 16, false) == 0, "seen: a z15 tile's buildings - none");
}

// A U open to the camera, left of the view, tall: its right arm's front (lit) in front of the left arm's inner wall
// (facing east: dark) - the walls far to near
static void TestConcave()
{
    MapRequest k = Key(69);
    double x0 = -260, x1 = -230, x2 = -216, x3 = -186, af = 100, am = 600, ab = 630;
    double px[8] = { x3, x2, x2, x1, x1, x0, x0, x3 }, pa[8] = { af, af, am, am, af, af, ab, ab };   // (the near wall first)
    short xy[16];
    for (int i = 0; i < 8; i++) {
        xy[i * 2] = (short)(2048 + px[i] * 4);
        xy[i * 2 + 1] = (short)(2048 + (kCar - pa[i]) * 4);
    }
    BldBegin(k);
    BldRing(xy, 8, 150);
    BldEnd();
    Draw(k, 16, false);
    double x, y, rx, ry;
    At(-213, af, 100, &x, &y);   // the right arm's front, the left arm's inner wall behind it
    At(-195, af, 30, &rx, &ry);  // ... its front alone
    Check(Px(x, y) == Px(rx, ry) && Px(rx, ry) != kBg, "concave: the nearer wall over the farther");
}

// One box's faces: left of the view its east wall (facing the camera: dark), a wide one's end on the screen (its middle
// off the side), see-through: the walls facing away not drawn (the far one under the roof)
static void TestFaces()
{
    Box side = { -150, 300, 40, 40, 30 }, wide = { -580, 300, 700, 40, 10 }, b = { 0, 300, 40, 40, 20 };
    Check(PxOf(2, side, 0, -130, 300, 0, -2) == kDark, "faces: the east wall (facing the camera) dark");
    Check(PxOf(12, wide, 0, -240, 280, 0, -2) == kLit, "faces: a wide one's end seen - its near wall on the screen");
    Check(PxOf(70, b, kBldSeeThrough, 0, 317, 20, 0) == Half(Roof(false), kBg), "faces: see-through - the roof alone over the far wall");
}

static void TestSpans()   // spans.cpp's pieces alone
{
    int buf[5] = { 1000, 0, 0, 0, 77 }, *xs = buf + 1, nx = 0;   // (guards round it)
    SpanInsert(xs, nx, 3, 5);
    SpanInsert(xs, nx, 3, 1);
    SpanInsert(xs, nx, 3, 3);
    SpanInsert(xs, nx, 3, 2);
    Check(nx == 3 && xs[0] == 1 && xs[1] == 3 && xs[2] == 5 && buf[0] == 1000 && buf[4] == 77, "spans: sorted, cap kept");
    unsigned short row[14];
    for (int i = 0; i < 14; i++)
        row[i] = kBg;
    int x2[4] = { 0x26666, 0x56666, 0x86666, 0x96666 };   // 2.4 .. 5.4 px: the pixels 2..4; 8.4 .. 9.4: 8
    SpanFill(row + 2, x2, 4, 10, 9, false);
    Check(row[3] == kBg && row[4] == 9 && row[6] == 9 && row[7] == kBg && row[9] == kBg && row[10] == 9 && row[11] == kBg,
          "spans: the pixels whose centres are in");
    int odd[4] = { -0x30000, 0xC0000, 0x10000, 0x20000 };   // past both sides; a third crossing alone: nothing
    for (int i = 0; i < 14; i++)
        row[i] = kBg;
    SpanFill(row + 2, odd, 3, 10, 9, false);
    Check(row[1] == kBg && row[2] == 9 && row[11] == 9 && row[12] == kBg, "spans: clipped to the row");
    int three[4] = { 0x18000, 0x38000, 0x68000, 0x78000 };   // an odd count: the last one alone
    SpanFill(row + 2, three, 3, 10, 5, false);
    Check(row[3] == 5 && row[4] == 5 && row[8] == 9, "spans: an odd crossing left");
    SpanFill(row + 2, x2, 2, 10, 0, true);
    Check(row[5] == Half565(9, 0) && row[7] == 9, "spans: half over");
    int a = 1, b = 2;
    Check(CmpFirstInt(&a, &b) < 0 && CmpFirstInt(&b, &a) > 0, "spans: the ints' order");
    FrameTimes t = { 0 };
    bool due = false;
    for (int i = 0; i < kFrameTimesN; i++)
        due = FrameTimesAdd(t, i == 5 ? 9 : 2, 1, 3);
    Check(due && t.ms == 2 * (kFrameTimesN - 1) + 9 && t.max == 9 && t.a == kFrameTimesN && t.b == 3 * kFrameTimesN,
          "frame times: the sums due");
    Check(!FrameTimesAdd(t, 4, 2, 5) && t.frames == 1 && t.ms == 4 && t.max == 4 && t.a == 2 && t.b == 5,
          "frame times: then again from nought");
}

static unsigned short Half(unsigned short a, unsigned short b)
{
    return (unsigned short)(((a & 0xF7DE) >> 1) + ((b & 0xF7DE) >> 1));
}

static void TestStyles()   // the user 2026-12-17: the cross streets hidden behind the buildings - see-through, low
{
    MapRequest k = Key(14);
    Box b = { 0, 300, 40, 40, 20 };
    Keep(k, &b, 1);
    double x, gy, ry, ly;
    At(0, 280, 0, &x, &gy);
    At(0, 280, 20, &x, &ry);
    s_style = kBldSeeThrough;
    Check(Draw(k, 16, false) == 1, "see-through: drawn");
    Check(Px(x, ry - 3) == Half(Roof(false), kBg), "see-through: the roof half over the map");
    Check(Px(x, (gy + ry) / 2) == Half(kLit, kBg), "see-through: the wall half over the map");
    Check(Px(x, gy + 3) == kBg, "see-through: nothing under it");
    s_style = kBldLow;   // half as high, kBldLowM at most
    Draw(k, 16, false);
    At(0, 280, 10, &x, &ly);
    Check(Px(x, ly - 3) == Roof(false) && Px(x, ly + 3) == kLit, "low: 20 m drawn 10");
    Box t = { 0, 300, 40, 40, 200 };
    MapRequest k2 = Key(15);
    Keep(k2, &t, 1);
    Draw(k2, 16, false);
    At(0, 280, kBldLowM, &x, &ly);
    Check(Px(x, ly - 3) == Roof(false) && Px(x, ly + 3) == kLit, "low: 200 m drawn kBldLowM");
    s_style = kBldSeeThrough | kBldLow;
    Draw(k2, 16, false);
    Check(Px(x, ly - 3) == Half(Roof(false), kBg), "both: low and see-through");
    s_style = kBldLow;
    Box m = { 0, 300, 40, 40, 22 };   // (11 m halved: kBldLowM)
    MapRequest k3 = Key(71);
    Keep(k3, &m, 1);
    Draw(k3, 16, false);
    At(0, 280, kBldLowM, &x, &ly);
    Check(Px(x, ly - 1.5) == Roof(false) && Px(x, ly + 1.5) == kLit, "low: 22 m drawn kBldLowM");
    Box n = { 0, 300, 40, 40, 14 };
    MapRequest k4 = Key(72);
    Keep(k4, &n, 1);
    Draw(k4, 16, false);
    At(0, 280, 7, &x, &ly);
    Check(Px(x, ly - 1.5) == Roof(false) && Px(x, ly + 1.5) == kLit, "low: 14 m drawn 7");
    s_style = 0;
}

static void TestEvict()   // the least recently used tile goes
{
    Box b = { 0, 300, 10, 10, 10 };
    Sleep(20);   // (the checks before: in one tick)
    for (int i = 0; i < 12; i++) {
        Keep(Key(20 + i), &b, 1);
        Sleep(20);   // (GetTickCount's steps)
    }
    Draw(Key(20), 16, false);   // (seen: renewed)
    Sleep(20);
    Keep(Key(40), &b, 1);
    Check(BldCount(Key(20)) == 1, "evict: the one seen kept");
    Check(BldCount(Key(21)) == -1, "evict: the oldest gone");
    Check(BldCount(Key(40)) == 1, "evict: the new one kept");
}

int main()
{
    BldInit();
    TiltMake(&s_t, kCar, kCar, 1150, 55);
    TestKeep();
    TestBox();
    TestOrder();
    TestCourtyard();
    TestFog();
    TestCap();
    TestFogColour();
    TestTurned();
    TestTall();
    TestStyles();
    TestEvict();
    TestMany();
    TestOutline();
    TestPoints();
    TestSpans();
    TestFaces();
    TestSeen();
    TestConcave();
    printf("bld3d: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}
