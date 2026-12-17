// The buildings' boxes of the third person's view (bld3d.cpp): buildings kept as a data tile's rings come, drawn into a
// frame as the app draws them (Bld3dDraw over a tilted view at z16, 55 degrees), checked by the pixels the driver sees
// where tilt.cpp puts the ground and the roofs. Exit code: the number of failed checks. (test_bld3d.bat builds and
// runs it.)
#include "yamaps.h"
#include <stdio.h>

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
    BldRing(big, 16382, 9);
    BldRing(tri, 3, 9);
    BldEnd();
    Check(BldCount(k2) == 1, "keep: a triangle kept; past the room nothing more");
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

static void TestSides()   // a box left of the view: its east wall seen (dark; its west one hidden by the rest)
{
    MapRequest k = Key(2);
    Box b = { -150, 300, 40, 40, 30 };
    Keep(k, &b, 1);
    Draw(k, 16, false);
    double ex, ey;
    At(-130, 300, 0, &ex, &ey);
    Check(Px(ex, ey - 2) == kDark, "sides: the east wall (facing the camera) dark");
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

static void TestWide()   // a wide one, its middle off the screen's side, its end on it: drawn
{
    MapRequest k = Key(12);
    Box b = { -580, 300, 700, 40, 10 };
    Keep(k, &b, 1);
    Check(Draw(k, 16, false) == 1, "wide: its end seen - drawn");
    double x, y;
    At(-240, 280, 0, &x, &y);
    Check(Px(x, y - 2) == kLit, "wide: its near wall on the screen");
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
    TestSides();
    TestOrder();
    TestCourtyard();
    TestFog();
    TestCap();
    TestFogColour();
    TestTurned();
    TestWide();
    TestTall();
    TestStyles();
    TestEvict();
    printf("bld3d: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}
