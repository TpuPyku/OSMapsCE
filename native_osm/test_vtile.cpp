// The vector tiles (vtile.cpp) on hand-made Mapbox Vector Tiles: water in the top left quarter, a primary road
// across at 3/4 of the height, a town's point; a town's tile with every kind of area, road, street name and sign.
// Drawn as OSMapsCE draws them (VTileRender, VLabelsDraw), checked by the pixels the driver would see. Exit code: the number of failed checks. (test_vtile.bat builds and runs it.)
#include "yamaps.h"
#include <stdio.h>

Config  g_cfg;
wchar_t g_dir[MAX_PATH];

void Log(const char*, ...) {}
const wchar_t* MapFace() { return L"Tahoma"; }
bool SameKey(const MapRequest& a, const MapRequest& b)
{
    return a.src == b.src && a.z == b.z && a.x == b.x && a.y == b.y;
}

// The local data VTileLocal reads: a region's pack's tiles, the cache's file (one), each read counted
enum { kFakePack = 2 };
static MapRequest           s_packKey[kFakePack];
static const unsigned char* s_packData[kFakePack];
static int                  s_packLen[kFakePack], s_nPack, s_reads;
static wchar_t              s_file[32];
static const unsigned char* s_fileData;
static int                  s_fileLen;

static bool Give(const unsigned char* from, int n, unsigned char** data, int* len)
{
    *data = (unsigned char*)malloc(n);
    memcpy(*data, from, n);
    *len = n;
    s_reads++;
    return true;
}

bool VPackTile(const MapRequest& d, unsigned char** data, int* len)
{
    for (int i = 0; i < s_nPack; i++)
        if (SameKey(s_packKey[i], d))
            return Give(s_packData[i], s_packLen[i], data, len);
    return false;
}

// The overview pack (the CIS's small zooms whole): its deepest zoom (-1 none), its tiles - any key asked, one data
static int                  s_ovZ = -1;
static const unsigned char* s_ovData;
static int                  s_ovLen;

int VOverviewZ()
{
    return s_ovZ;
}

bool VOverviewTile(const MapRequest& d, unsigned char** data, int* len)
{
    return d.z - VEC_ZBASE <= s_ovZ && s_ovData && Give(s_ovData, s_ovLen, data, len);
}

void CachePath(wchar_t* out, const MapRequest& r)
{
    _snwprintf(out, MAX_PATH, L"%d/%d/%d", r.z, r.x, r.y);
}

bool ReadWholeFile(const wchar_t* path, unsigned char** data, int* len)
{
    return s_file[0] && !wcscmp(path, s_file) && Give(s_fileData, s_fileLen, data, len);
}
void CacheCountSaved(int, int) {}   // (image.cpp's broken tiles)

static int s_failed, s_checks;

static void Check(bool ok, const char* what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAIL: %s\n", what);
    }
}

// ---- a protobuf writer (only what an MVT needs)
struct Pbw { unsigned char b[4096]; int n; };

static void Var(Pbw& w, unsigned int v)
{
    while (v >= 0x80) {
        w.b[w.n++] = (unsigned char)(v | 0x80);
        v >>= 7;
    }
    w.b[w.n++] = (unsigned char)v;
}

static void Bytes(Pbw& w, int field, const void* p, int len)
{
    Var(w, field << 3 | 2);
    Var(w, len);
    memcpy(w.b + w.n, p, len);
    w.n += len;
}

static void Str(Pbw& w, int field, const char* s)
{
    Bytes(w, field, s, (int)strlen(s));
}

static unsigned int Zz(int v)
{
    return (unsigned int)((v << 1) ^ (v >> 31));
}

// a feature: tags (key, value index pairs), type, the geometry's commands
static void Feature(Pbw& layer, const unsigned int* tags, int ntags, int type, const unsigned int* geom, int ngeom)
{
    Pbw f = { { 0 }, 0 }, t = { { 0 }, 0 }, g = { { 0 }, 0 };
    for (int i = 0; i < ntags; i++)
        Var(t, tags[i]);
    for (int i = 0; i < ngeom; i++)
        Var(g, geom[i]);
    Bytes(f, 2, t.b, t.n);
    Var(f, 3 << 3);
    Var(f, type);
    Bytes(f, 4, g.b, g.n);
    Bytes(layer, 2, f.b, f.n);
}

static void Value(Pbw& layer, const char* s)
{
    Pbw v = { { 0 }, 0 };
    Str(v, 1, s);
    Bytes(layer, 4, v.b, v.n);
}

static int MakeTile(unsigned char* out)
{
    Pbw tile = { { 0 }, 0 };
    Pbw water = { { 0 }, 0 };
    Str(water, 1, "water");
    unsigned int sq[] = { 9, Zz(0), Zz(0), 2 | 3 << 3, Zz(2048), Zz(0), Zz(0), Zz(2048), Zz(-2048), Zz(0), 15 };
    Feature(water, NULL, 0, 3, sq, sizeof(sq) / 4);
    Bytes(tile, 3, water.b, water.n);

    Pbw road = { { 0 }, 0 };
    Str(road, 1, "transportation");
    Str(road, 3, "class");
    Value(road, "primary");
    unsigned int rt[] = { 0, 0 };
    unsigned int ln[] = { 9, Zz(0), Zz(3072), 2 | 1 << 3, Zz(4096), Zz(0) };
    Feature(road, rt, 2, 2, ln, sizeof(ln) / 4);
    Bytes(tile, 3, road.b, road.n);

    Pbw place = { { 0 }, 0 };
    Str(place, 1, "place");
    Str(place, 3, "class");
    Str(place, 3, "name");
    Value(place, "town");
    Value(place, "Town");
    unsigned int pt[] = { 0, 0, 1, 1 };
    unsigned int pg[] = { 9, Zz(1024), Zz(3584) };
    Feature(place, pt, 4, 1, pg, sizeof(pg) / 4);
    Bytes(tile, 3, place.b, place.n);
    memcpy(out, tile.b, tile.n);
    return tile.n;
}

// ---- a layer with the keys "class" and a name key; each feature brings its own values
struct Layer { Pbw w; int nv; };

static void Begin(Layer& l, const char* name, const char* nameKey)
{
    l.w.n = 0;
    l.nv = 0;
    Str(l.w, 1, name);
    Str(l.w, 3, "class");
    Str(l.w, 3, nameKey);
}

static void Add(Layer& l, const char* cls, const char* nm, int type, const unsigned int* geom, int ngeom)
{
    unsigned int tags[4];
    int nt = 0;
    if (cls) {
        Value(l.w, cls);
        tags[nt++] = 0;
        tags[nt++] = l.nv++;
    }
    if (nm) {
        Value(l.w, nm);
        tags[nt++] = 1;
        tags[nt++] = l.nv++;
    }
    Feature(l.w, tags, nt, type, geom, ngeom);
}

static void End(Pbw& tile, Layer& l)
{
    Bytes(tile, 3, l.w.b, l.w.n);
}

// geometries in the z14 tile's pixels (16 units each)
static int Box(unsigned int* g, int x0, int y0, int x1, int y1)
{
    unsigned int b[] = { 9, Zz(x0 * 16), Zz(y0 * 16), 2 | 3 << 3, Zz((x1 - x0) * 16), 0, 0, Zz((y1 - y0) * 16),
                         Zz((x0 - x1) * 16), 0, 15 };
    memcpy(g, b, sizeof(b));
    return sizeof(b) / 4;
}

static int HLine(unsigned int* g, int x0, int x1, int y)
{
    unsigned int b[] = { 9, Zz(x0 * 16), Zz(y * 16), 2 | 1 << 3, Zz((x1 - x0) * 16), 0 };
    memcpy(g, b, sizeof(b));
    return sizeof(b) / 4;
}

static int Point(unsigned int* g, int x, int y)
{
    g[0] = 9;
    g[1] = Zz(x * 16);
    g[2] = Zz(y * 16);
    return 3;
}

// A town's tile: areas in two rows, roads of every class across, then the names (streets, signs, places).
static int MakeCity(unsigned char* out, bool village)
{
    Pbw tile = { { 0 }, 0 };
    unsigned int g[16];
    Layer l;
    Begin(l, "building", "name");
    Add(l, NULL, NULL, 3, g, Box(g, 32, 32, 64, 64));
    End(tile, l);
    Begin(l, "park", "name");
    Add(l, "park", NULL, 3, g, Box(g, 128, 32, 192, 64));
    End(tile, l);
    Begin(l, "landcover", "name");
    Add(l, "wood", NULL, 3, g, Box(g, 192, 32, 256, 64));
    Add(l, "grass", NULL, 3, g, Box(g, 128, 96, 192, 128));
    Add(l, "farmland", NULL, 3, g, Box(g, 64, 32, 128, 64));   // not drawn (the fields of small zooms)
    End(tile, l);
    Begin(l, "landuse", "name");
    Add(l, "residential", NULL, 3, g, Box(g, 0, 96, 64, 128));
    Add(l, "retail", NULL, 3, g, Box(g, 64, 96, 128, 128));
    Add(l, "farmland", NULL, 3, g, Box(g, 192, 96, 256, 128));   // not drawn
    End(tile, l);
    Begin(l, "transportation", "name");
    Add(l, "trunk", NULL, 2, g, HLine(g, 0, 256, 144));
    Add(l, "tertiary", NULL, 2, g, HLine(g, 0, 256, 164));
    Add(l, "minor", NULL, 2, g, HLine(g, 0, 256, 184));
    Add(l, "rail", NULL, 2, g, HLine(g, 0, 256, 204));
    Add(l, "service", NULL, 2, g, HLine(g, 0, 256, 236));
    Add(l, "ferry", NULL, 2, g, HLine(g, 0, 256, 250));   // not drawn
    End(tile, l);
    Begin(l, "waterway", "name");
    Add(l, "river", NULL, 2, g, HLine(g, 0, 256, 220));
    End(tile, l);

    Begin(l, "transportation_name", "name");
    // a short step, then the long segment the name goes on
    unsigned int st[] = { 9, Zz(0), Zz(164 * 16), 2 | 2 << 3, Zz(16 * 16), Zz(0), Zz(240 * 16), Zz(0) };
    Add(l, "primary", "Main St", 2, st, sizeof(st) / 4);
    Add(l, "primary", "Main St", 2, g, HLine(g, 0, 256, 210));      // the same street close by: not again
    Add(l, "secondary", "Side St", 2, g, HLine(g, 0, 256, 240));
    End(tile, l);
    Begin(l, "poi", "name");
    Add(l, "fuel", "Fuel", 1, g, Point(g, 64, 144));
    Add(l, "parking", NULL, 1, g, Point(g, 192, 144));
    Add(l, "cafe", "Cafe", 1, g, Point(g, 100, 60));   // not drawn
    End(tile, l);
    Begin(l, "housenumber", "housenumber");
    Add(l, NULL, "12", 1, g, Point(g, 176, 144));
    End(tile, l);
    Begin(l, "place", "name");
    Add(l, "city", "City", 1, g, Point(g, 128, 64));
    if (village)
        Add(l, "village", "Vil", 1, g, Point(g, 128, 64));   // under the city: not drawn
    End(tile, l);
    memcpy(out, tile.b, tile.n);
    return tile.n;
}

// A quarter's tile: 176 house numbers "1", 16 by 11, 12 by 10 px apart around the tile's centre (z16: 48 by 40 px)
enum { kHouseCols = 16, kHouseRows = 11 };

static int MakeHouses(unsigned char* out)
{
    Pbw tile = { { 0 }, 0 };
    Layer l;
    Begin(l, "housenumber", "housenumber");
    Value(l.w, "1");
    unsigned int tags[] = { 1, 0 }, g[3];
    for (int j = 0; j < kHouseRows; j++)
        for (int i = 0; i < kHouseCols; i++)
            Feature(l.w, tags, 2, 1, g, Point(g, 38 + 12 * i, 78 + 10 * j));
    End(tile, l);
    memcpy(out, tile.b, tile.n);
    return tile.n;
}

// A small-scale tile's places: five along the middle row, one below
enum { kPlaces = 6 };
static const int kPlaceXY[kPlaces][2] = { { 30, 128 }, { 80, 128 }, { 130, 128 }, { 180, 128 }, { 230, 128 },
                                          { 130, 200 } };

// OpenMapTiles' places (rank and capital as numbers): a country's capital (rank 1, capital 2), a region's centre
// (rank 10, capital 3), a big city (rank 7), a middle one (rank 8), a town (rank 8), a big city of rank 1
static int MakeCountry(unsigned char* out)
{
    static const char* kName[kPlaces] = { "Cap", "Reg", "Big", "Mid", "Twn", "One" };
    static const char* kClass[kPlaces] = { "city", "city", "city", "city", "town", "city" };
    static const unsigned int kRank[kPlaces] = { 1, 10, 7, 8, 8, 1 }, kCapital[kPlaces] = { 2, 3, 0, 0, 0, 0 };
    Pbw tile = { { 0 }, 0 }, l = { { 0 }, 0 };
    Str(l, 1, "place");
    Str(l, 3, "class");
    Str(l, 3, "name");
    Str(l, 3, "rank");
    Str(l, 3, "capital");
    int nv = 0;
    for (int i = 0; i < kPlaces; i++) {
        Value(l, kClass[i]);
        Value(l, kName[i]);
        Pbw v = { { 0 }, 0 };   // the rank: a uint value (field 5)
        Var(v, 5 << 3);
        Var(v, kRank[i]);
        Bytes(l, 4, v.b, v.n);
        unsigned int tags[8] = { 0, nv, 1, nv + 1, 2, nv + 2, 3, nv + 3 };
        int nt = 6;
        if (kCapital[i]) {
            Pbw c = { { 0 }, 0 };
            Var(c, 5 << 3);
            Var(c, kCapital[i]);
            Bytes(l, 4, c.b, c.n);
            nt = 8;
        }
        nv += nt / 2;
        unsigned int g[3];
        Point(g, kPlaceXY[i][0], kPlaceXY[i][1]);
        Feature(l, tags, nt, 1, g, 3);
    }
    Bytes(tile, 3, l.b, l.n);
    memcpy(out, tile.b, tile.n);
    return tile.n;
}

// ---- a layer with any keys; each feature brings its own values: a string, "%n" an int, "#n" a uint, "?n" a bool,
// NULL no such tag
struct Keyed { Pbw w; int nk, nv; };

static void BeginKeys(Keyed& l, const char* name, const char* const* keys, int nk)
{
    l.w.n = 0;
    l.nk = nk;
    l.nv = 0;
    Str(l.w, 1, name);
    for (int i = 0; i < nk; i++)
        Str(l.w, 3, keys[i]);
}

static void AddVals(Keyed& l, const char* const* vals, int type, const unsigned int* geom, int ngeom)
{
    unsigned int tags[16];
    int nt = 0;
    for (int i = 0; i < l.nk; i++) {
        if (!vals[i])
            continue;
        Pbw v = { { 0 }, 0 };
        const char* kNumbers = "%#?";   // an int value (field 4), a uint (5), a bool (7)
        const char* num = vals[i][0] ? strchr(kNumbers, vals[i][0]) : NULL;
        if (num) {
            Var(v, (num == kNumbers ? 4 : num == kNumbers + 1 ? 5 : 7) << 3);
            Var(v, (unsigned int)atoi(vals[i] + 1));
        } else
            Str(v, 1, vals[i]);
        Bytes(l.w, 4, v.b, v.n);
        tags[nt++] = i;
        tags[nt++] = l.nv++;
    }
    Feature(l.w, tags, nt, type, geom, ngeom);
}

// The same town in OpenMapTiles' schema (OpenFreeMap, planetiler) and in Protomaps' (their planet build, cut into a
// region's pack): a row's feature in each, a named road in Protomaps also its street's name (OpenMapTiles: a
// transportation_name feature). Shapes in the z14 tile's pixels: 'b' box a,b - c,d; 'h' line a - b at height c;
// 'p' point a,b.
struct Twin { const char *omt, *cls, *pm, *kind, *detail, *name; char shape; short a, b, c, d; };
static const Twin kTwins[] = {
    { "building", NULL, "buildings", "building", NULL, NULL, 'b', 32, 32, 64, 64 },
    { "water", NULL, "water", "water", NULL, NULL, 'b', 64, 32, 128, 64 },
    { "park", "park", "landuse", "park", NULL, NULL, 'b', 128, 32, 192, 64 },
    { "landcover", "wood", "landuse", "wood", NULL, NULL, 'b', 192, 32, 256, 64 },
    { "landcover", "grass", "landuse", "grass", NULL, NULL, 'b', 128, 96, 192, 128 },
    { "landuse", "residential", "landuse", "residential", NULL, NULL, 'b', 0, 96, 64, 128 },
    { "landuse", "retail", "landuse", "retail", NULL, NULL, 'b', 64, 96, 128, 128 },
    { "transportation", "motorway", "roads", "highway", "motorway", "M5", 'h', 0, 256, 136 },
    { "transportation", "trunk", "roads", "major_road", "trunk_link", NULL, 'h', 0, 256, 146 },
    { "transportation", "primary", "roads", "major_road", "primary", "Main St", 'h', 0, 256, 158 },
    { "transportation", "secondary", "roads", "major_road", "secondary_link", NULL, 'h', 0, 256, 170 },
    { "transportation", "tertiary", "roads", "major_road", "tertiary", "Side St", 'h', 0, 256, 182 },
    { "transportation", "minor", "roads", "minor_road", "residential", "Lane", 'h', 0, 256, 194 },
    { "transportation", "service", "roads", "minor_road", "service", "Yard", 'h', 0, 256, 206 },   // (no name drawn)
    { "transportation", "path", "roads", "path", "footway", NULL, 'h', 0, 256, 214 },
    { "transportation", "rail", "roads", "rail", "tram", NULL, 'h', 0, 256, 222 },
    { "transportation", "ferry", "roads", "ferry", NULL, NULL, 'h', 0, 256, 244 },
    { "waterway", "river", "water", "river", NULL, NULL, 'h', 0, 256, 232 },
    { "poi", "fuel", "pois", "fuel", NULL, "Fuel", 'p', 64, 80 },
    { "place", "city", "places", "locality", "city", "City", 'p', 128, 64 },
    { "place", "village", "places", "locality", "village", "Vil", 'p', 200, 80 },
    { "place", "suburb", "places", "neighbourhood", "suburb", "Sub", 'p', 40, 80 },
};
static const int kNTwins = sizeof(kTwins) / sizeof(kTwins[0]);

static int TwinShape(const Twin& t, unsigned int* g, int& type)
{
    type = t.shape == 'b' ? 3 : t.shape == 'h' ? 2 : 1;
    return t.shape == 'b' ? Box(g, t.a, t.b, t.c, t.d) : t.shape == 'h' ? HLine(g, t.a, t.b, t.c) : Point(g, t.a, t.b);
}

static const char* TwinLayer(const Twin& t, bool pm, bool names)
{
    return names ? (t.name && !strcmp(t.omt, "transportation") ? "transportation_name" : NULL) : pm ? t.pm : t.omt;
}

// The rows of one layer (the first row naming it, and the rest), the OpenMapTiles' street names a layer of their own
static void TwinLayerOut(Pbw& tile, bool pm, bool names, const char* layer)
{
    static const char* kOmt[] = { "class", "name" };
    static const char* kPm[] = { "kind", "kind_detail", "name" };   // (a name taken from a key not there: wrong)
    Keyed l;
    BeginKeys(l, layer, pm ? kPm : kOmt, pm ? 3 : 2);
    for (int j = 0; j < kNTwins; j++) {
        const Twin& t = kTwins[j];
        const char* lj = TwinLayer(t, pm, names);
        if (!lj || strcmp(lj, layer))
            continue;
        const char* nm = names || pm || strcmp(t.omt, "transportation") ? t.name : NULL;
        const char* vals[3] = { pm ? t.kind : t.cls, pm ? t.detail : nm, nm };
        unsigned int g[16];
        int type, ng = TwinShape(t, g, type);
        AddVals(l, vals, type, g, ng);
    }
    Bytes(tile, 3, l.w.b, l.w.n);
}

static int MakeTwin(unsigned char* out, bool pm)
{
    Pbw tile = { { 0 }, 0 };
    for (int i = 0; i < kNTwins; i++) {
        bool first = true;
        for (int k = 0; k < i; k++)
            first = first && strcmp(TwinLayer(kTwins[k], pm, false), TwinLayer(kTwins[i], pm, false)) != 0;
        if (first)
            TwinLayerOut(tile, pm, false, TwinLayer(kTwins[i], pm, false));
    }
    if (!pm)
        TwinLayerOut(tile, false, true, "transportation_name");
    memcpy(out, tile.b, tile.n);
    return tile.n;
}

// Protomaps' places as MakeCountry's: the country's capital "yes", a region's centre "4" (both strings), a city of
// 240 000 people, a city of 150 000, a town, a city of a million
static int MakePmCountry(unsigned char* out)
{
    static const char* kKeys[] = { "kind", "name", "kind_detail", "capital", "population" };
    static const char* kRows[kPlaces][5] = { { "locality", "Cap", "city", "yes", "#9000000" },
                                             { "locality", "Reg", "city", "4", "#200000" },
                                             { "locality", "Big", "city", NULL, "%240000" },   // (an int)
                                             { "locality", "Mid", "city", NULL, "#150000" },
                                             { "locality", "Twn", "town", NULL, "#50000" },
                                             { "locality", "One", "city", NULL, "#1000000" } };
    Pbw tile = { { 0 }, 0 };
    Keyed l;
    BeginKeys(l, "places", kKeys, 5);
    for (int i = 0; i < kPlaces; i++) {
        unsigned int g[3];
        Point(g, kPlaceXY[i][0], kPlaceXY[i][1]);
        AddVals(l, kRows[i], 1, g, 3);
    }
    Bytes(tile, 3, l.w.b, l.w.n);
    memcpy(out, tile.b, tile.n);
    return tile.n;
}

// ---- the frame the labels are drawn on (800 x 480, black)
struct Frame { Image im; unsigned short* bits; HDC dc; HGDIOBJ old; };

static void Open(Frame& f)
{
    memset(&f, 0, sizeof(f));
    f.bits = ImageCreate(800, 480, &f.im);
    memset(f.bits, 0, 800 * 480 * 2);
    f.dc = CreateCompatibleDC(NULL);
    f.old = SelectObject(f.dc, f.im.bmp);
}

static void Close(Frame& f)
{
    SelectObject(f.dc, f.old);
    DeleteDC(f.dc);
    ImageFree(&f.im);
}

// The labels with the view's centre on the z14 tile's pixel (px, py) of data tile (tx, ty)
static void Labels(Frame& f, int tx, int ty, int px, int py, int z, double angle, const RECT& mr,
                   const RECT* avoid, int navoid)
{
    memset(f.bits, 0, 800 * 480 * 2);
    double s = (double)(1 << (z - 14));
    VLabelsDraw(f.dc, mr, 400, 240, (tx * 256.0 + px) * s, (ty * 256.0 + py) * s, angle, z, avoid, navoid);
    GdiFlush();
}

static int Count(const Frame& f, int x0, int y0, int x1, int y1, unsigned short c)
{
    int n = 0;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            n += f.bits[(479 - y) * 800 + x] == c;
    return n;
}

static int Lit(const Frame& f, int x0, int y0, int x1, int y1)   // anything drawn
{
    return (x1 - x0) * (y1 - y0) - Count(f, x0, y0, x1, y1, 0);
}

static unsigned short Px(const Image& im, int x, int y)   // the DIB's rows are bottom-up
{
    DIBSECTION ds;
    GetObject(im.bmp, sizeof(ds), &ds);
    return ((unsigned short*)ds.dsBm.bmBits)[(im.h - 1 - y) * im.w + x];
}

// The places' names by zoom (the user 2026-10-27): capitals from z3, regions' centres and big cities from z7, every
// city and town from z10 - a tile of MakeCountry's places, schema's in the checks' names
static void PlacesByZoom(const unsigned char* tile, int len, int col, const char* schema)
{
    static const int kZoom[3] = { 3, 7, 10 };
    static const bool kShown[3][kPlaces] = { { true, false, false, false, false, false },
                                             { true, true, true, false, false, true },
                                             { true, true, true, true, true, true } };
    static const char* kWhat[3] = { "z3: the capital only", "z7: the capital, the region's centre, the big city",
                                    "z10: every city and town" };
    const unsigned short white = RGB565(255, 255, 255);
    Frame h;
    Open(h);
    RECT whole = { 0, 0, 800, 480 };
    for (int k = 0; k < 3; k++) {
        int n = (1 << (kZoom[k] - 1)) + col;   // a tile in the middle of the world (another column per schema)
        MapRequest q = { SRC_OSM, kZoom[k], n, n - col };
        Image ti = { 0 };
        bool ok = VTileRender(q, tile, len, &ti);
        ImageFree(&ti);
        memset(h.bits, 0, 800 * 480 * 2);
        VLabelsDraw(h.dc, whole, 400, 240, n * 256.0 + 128, (n - col) * 256.0 + 128, 0, kZoom[k], NULL, 0);
        GdiFlush();
        for (int i = 0; i < kPlaces; i++) {
            int sx = 272 + kPlaceXY[i][0], sy = 112 + kPlaceXY[i][1];
            ok = ok && (kShown[k][i] ? Count(h, sx - 20, sy - 12, sx + 20, sy + 12, white) > 10
                                     : Lit(h, sx - 12, sy - 12, sx + 12, sy + 12) == 0);
        }
        char what[128];
        sprintf(what, "%s %s", schema, kWhat[k]);
        Check(ok, what);
    }
    Close(h);
}

static bool SameImage(const Image& a, const Image& b)
{
    DIBSECTION da, db;
    GetObject(a.bmp, sizeof(da), &da);
    GetObject(b.bmp, sizeof(db), &db);
    return a.w == b.w && a.h == b.h && !memcmp(da.dsBm.bmBits, db.dsBm.bmBits, a.w * a.h * 2);
}

// The same town in both schemas (kTwins): the same tiles at z14 and z15, the same names at z14 and z16
static void Twins()
{
    static unsigned char omt[4096], pmt[4096];
    int no = MakeTwin(omt, false), np = MakeTwin(pmt, true);
    static const int kQuarter[3][3] = { { 14, 0, 0 }, { 15, 0, 1 }, { 15, 1, 0 } };   // z, then the z15 quarter
    for (int i = 0; i < 3; i++) {
        int s = kQuarter[i][0] - 14;
        MapRequest a = { SRC_OSM, kQuarter[i][0], (9300 << s) + kQuarter[i][1], (5000 << s) + kQuarter[i][2] };
        MapRequest b = { SRC_OSM, kQuarter[i][0], (9400 << s) + kQuarter[i][1], (5000 << s) + kQuarter[i][2] };
        Image ia = { 0 }, ib = { 0 };
        bool ok = VTileRender(a, omt, no, &ia) && VTileRender(b, pmt, np, &ib) && SameImage(ia, ib);
        Check(ok, i ? "Protomaps: the town's z15 quarter as OpenMapTiles'" : "Protomaps: the town's z14 tile as OpenMapTiles'");
        ImageFree(&ia);
        ImageFree(&ib);
    }
    Frame f, g;
    Open(f);
    Open(g);
    RECT mr = { 0, 0, 800, 480 };
    static const int kAt[2] = { 14, 16 };
    for (int i = 0; i < 2; i++) {
        Labels(f, 9300, 5000, 128, 160, kAt[i], 0, mr, NULL, 0);
        Labels(g, 9400, 5000, 128, 160, kAt[i], 0, mr, NULL, 0);
        Check(Lit(f, 0, 0, 800, 480) > 500 && !memcmp(f.bits, g.bits, 800 * 480 * 2),
              i ? "Protomaps: the town's z16 names as OpenMapTiles'" : "Protomaps: the town's z14 names as OpenMapTiles'");
    }
    Close(f);
    Close(g);
}

// A region's pack's z15 tiles (Protomaps: the house numbers, the car parks) drawn for z15 and up instead of the z14
// tile; the z14 tile's names only in the quarters no z15 tile is drawn for. Tile (9500, 5000): its z14 data
// (OpenMapTiles) has house numbers in each quarter, on the quarters' borders (128 px: the right, the lower one) and
// just before them (100 px: still the top left);
// its top left z15 child (Protomaps) a building, a street, the house number "34" and a car park, its bottom right one
// the house number "90".
struct Num { const char* nm; short x, y; };
static const Num kNums14[] = { { "12", 40, 40 }, { "78", 192, 40 }, { "56", 192, 192 }, { "x2", 128, 200 },
                               { "y2", 200, 128 }, { "x1", 100, 40 },
                               { "y1", 40, 100 } };

static int MakeDeep15(unsigned char* out, bool topLeft)
{
    unsigned int g[16];
    Pbw t = { { 0 }, 0 };
    static const char* kBKeys[] = { "kind", "name", "addr_housenumber" };
    static const char* kHouse[2][3] = { { "address", NULL, "90" }, { "address", NULL, "34" } };
    static const char* kBuilding[] = { "building", "Hall", NULL };   // (a name key in the layer: not the number's)
    Keyed b;
    BeginKeys(b, "buildings", kBKeys, 3);
    AddVals(b, kBuilding, 3, g, Box(g, 0, 0, 64, 64));               // the z15 tile's pixels: 0..256
    AddVals(b, kHouse[topLeft], 1, g, topLeft ? Point(g, 176, 176) : Point(g, 64, 64));
    Bytes(t, 3, b.w.b, b.w.n);
    if (topLeft) {
        static const char* kKeys[] = { "kind", "name" };
        static const char* kPark[] = { "parking", NULL };
        static const char* kLane[] = { "minor_road", "Lane" };
        Keyed p, r;
        BeginKeys(p, "pois", kKeys, 2);
        AddVals(p, kPark, 1, g, Point(g, 64, 176));
        Bytes(t, 3, p.w.b, p.w.n);
        BeginKeys(r, "roads", kKeys, 2);
        AddVals(r, kLane, 2, g, HLine(g, 0, 256, 40));
        Bytes(t, 3, r.w.b, r.w.n);
    }
    memcpy(out, t.b, t.n);
    return t.n;
}

static void Deep()
{
    unsigned int g[16];
    Pbw t14 = { { 0 }, 0 };
    Layer l;
    Begin(l, "housenumber", "housenumber");
    for (int i = 0; i < (int)(sizeof(kNums14) / sizeof(kNums14[0])); i++)
        Add(l, NULL, kNums14[i].nm, 1, g, Point(g, kNums14[i].x, kNums14[i].y));
    End(t14, l);
    // a street in the bottom right quarter, whose z15 tile has the house number only (a pack's z15 since 2026-11-11)
    Begin(l, "transportation_name", "name");
    Add(l, "primary", "Wide St", 2, g, HLine(g, 136, 250, 236));
    End(t14, l);
    static unsigned char tl[2048], br[2048];
    int ntl = MakeDeep15(tl, true), nbr = MakeDeep15(br, false);

    MapRequest r14 = { SRC_OSM, 14, 9500, 5000 }, r16 = { SRC_OSM, 16, 38000, 20000 };
    MapRequest r16b = { SRC_OSM, 16, 38002, 20002 };
    MapRequest d15 = { SRC_OSM, VEC_ZBASE + 15, 19000, 10000 }, d15b = { SRC_OSM, VEC_ZBASE + 15, 19001, 10001 };
    Check(SameKey(VTileDataAt(r16, VEC_PACKZ), d15) && VTileDataAt(r16, VEC_MAXZ).z == VEC_ZBASE + 14,
          "z16: drawn from its z15 ancestor in a pack, else from the z14 one");
    Image im = { 0 };
    Check(VTileRender(r14, t14.b, t14.n, &im), "deep: the z14 tile drawn");
    ImageFree(&im);
    Check(VTileRenderFrom(r16, d15, tl, ntl, &im) && Px(im, 100, 100) == RGB565(224, 217, 208)
          && Px(im, 200, 200) != RGB565(224, 217, 208), "z16 from the z15 tile: its building, larger");
    ImageFree(&im);
    Check(VTileRenderFrom(r16b, d15b, br, nbr, &im), "z16 from the other z15 tile");
    ImageFree(&im);
    VTileAutoReset();
    VTileSetDetail(-1);
    for (int i = 0; i < 12; i++) {
        VTileRenderFrom(r16, d15, tl, ntl, &im);
        ImageFree(&im);
    }
    Check(VTileDetail() == 0, "auto: the tiles' own time - this PC draws them fast, full");
    VTileSetDetail(0);
    const unsigned short house = RGB565(120, 112, 104), blue = RGB565(46, 110, 190), white = RGB565(255, 255, 255);
    Frame f;
    Open(f);
    RECT mr = { 0, 0, 800, 480 };
    Labels(f, 9500, 5000, 64, 64, 15, 0, mr, NULL, 0);
    Check(Count(f, 360, 142, 440, 162, white) > 20, "z15: the z15 tile's street name");
    Labels(f, 9500, 5000, 64, 64, 17, 0, mr, NULL, 0);
    Check(Count(f, 572, 422, 612, 442, house) > 3, "z17: the z15 tile's house number");
    Check(Lit(f, 188, 38, 228, 58) == 0, "z17: not the z14 tile's in the z15 tile's quarter");
    Check(Count(f, 134, 422, 155, 443, blue) > 100, "z17: the z15 tile's car park");
    Labels(f, 9500, 5000, 192, 40, 17, 0, mr, NULL, 0);
    Check(Count(f, 383, 230, 418, 250, house) > 3, "z17: the z14 tile's house number where no z15 tile is");
    static const int kHidden[5][2] = { { 192, 192 }, { 128, 200 }, { 200, 128 }, { 100, 40 }, { 40, 100 } };
    bool hidden = true;
    for (int i = 0; i < 5; i++) {
        Labels(f, 9500, 5000, kHidden[i][0], kHidden[i][1], 17, 0, mr, NULL, 0);
        hidden = hidden && Lit(f, 380, 230, 420, 250) == 0;
    }
    Check(hidden, "z17: the z14 tile's numbers in the z15 tiles' quarters, at their borders too, not drawn");
    Labels(f, 9500, 5000, 193, 236, 16, 0, mr, NULL, 0);
    Check(Count(f, 300, 225, 500, 255, white) > 20,
          "z16: the z14 tile's street name where the z15 tile has house numbers only (names yield to names)");
    Close(f);
}

// Roads by their level (the user 2026-10-27, the first step of the 3D view): a road on the ground across the z14 tile
// at y 128, over it a bridge at x 128, under it a tunnel at x 64 (in the tile: the bridge first, the tunnel last) -
// OpenMapTiles' "brunnel", Protomaps' is_bridge / is_tunnel (bools)
static int MakeLevels(unsigned char* out, bool pm)
{
    static const char* kOmt[] = { "class", "brunnel" };
    static const char* kPm[] = { "kind", "kind_detail", "is_bridge", "is_tunnel" };
    static const char* kRows[2][3][4] = { { { "primary", "bridge" }, { "primary", NULL }, { "primary", "tunnel" } },
                                          { { "major_road", "primary", "?1", NULL }, { "major_road", "primary", NULL, NULL },
                                            { "major_road", "primary", NULL, "?1" } } };
    Pbw tile = { { 0 }, 0 };
    Keyed l;
    BeginKeys(l, pm ? "roads" : "transportation", pm ? kPm : kOmt, pm ? 4 : 2);
    for (int i = 0; i < 3; i++) {
        unsigned int g[6] = { 9, Zz(128 * 16), 0, 2 | 1 << 3, 0, Zz(256 * 16) };   // (the bridge: down at x 128)
        if (i == 1)
            HLine(g, 0, 256, 128);
        else if (i == 2)
            g[1] = Zz(64 * 16);
        AddVals(l, kRows[pm][i], 2, g, 6);
    }
    Bytes(tile, 3, l.w.b, l.w.n);
    memcpy(out, tile.b, tile.n);
    return tile.n;
}

static int Column(const Image& im, int x, int y0, int y1, unsigned short c)
{
    int n = 0;
    for (int y = y0; y < y1; y++)
        n += Px(im, x, y) == c;
    return n;
}

static int Row(const Image& im, int y, int x0, int x1, unsigned short c)
{
    int n = 0;
    for (int x = x0; x < x1; x++)
        n += Px(im, x, y) == c;
    return n;
}

static void Levels()
{
    static unsigned char omt[4096], pmt[4096];
    int no = MakeLevels(omt, false), np = MakeLevels(pmt, true);
    const unsigned short casing = RGB565(224, 182, 120);
    MapRequest a = { SRC_OSM, 14, 9600, 5000 }, b = { SRC_OSM, 14, 9700, 5000 }, n = { SRC_OSM, 14, 9800, 5000 };
    MapRequest ka = { SRC_OSM, VEC_ZBASE + 14, 9650, 5000 }, kb = { SRC_OSM, VEC_ZBASE + 14, 9750, 5000 };
    // a road in a tunnel near a place (the dead reckoning's gate, the user 2026-11-14: only in tunnels): the tunnel at
    // x 1024 units (64 px), the bridge at 2048, the ground road along y 2048
    Check(VTileTunnelIn(ka, omt, no, 1100, 3000, 100), "tunnel near: 76 units off the tunnel, within 100");
    Check(VTileTunnelIn(ka, NULL, 0, 1024, 100, 1), "tunnel near: on it (the tile parsed already)");
    Check(!VTileTunnelIn(ka, NULL, 0, 1300, 3000, 100), "tunnel near: 276 units off - not");
    Check(!VTileTunnelIn(ka, NULL, 0, 2048, 3000, 100), "tunnel near: on the bridge - not a tunnel");
    Check(!VTileTunnelIn(ka, NULL, 0, 1100, 4200, 100), "tunnel near: past its end aside, 129 units from the end - not");
    Check(VTileTunnelIn(ka, NULL, 0, 1050, 4150, 100), "tunnel near: past its end, 60 units from the end");
    Check(!VTileTunnelIn(ka, NULL, 0, 3000, 2048, 100), "tunnel near: on the ground road - not");
    Check(VTileTunnelIn(kb, pmt, np, 1000, 500, 100), "tunnel near: Protomaps' is_tunnel too");
    MapRequest kp;
    int pu, pv, pr;
    VTileTunnelPlace(0.0001, -0.0001, 100, &kp, &pu, &pv, &pr);
    Check(kp.z == VEC_ZBASE + 14 && kp.x == 8192 && kp.y == 8192 && pu == 18 && pv == 18 && pr == 167,
          "tunnel near: the place's z14 data tile, its units, 100 m at the equator 167 units");
    VTileTunnelPlace(37.6173, 55.7558, 20, &kp, &pu, &pv, &pr);
    Check(kp.x == 9904 && kp.y == 5121 && pr == 60, "tunnel near: Moscow's tile, 20 m - 60 units (cos 55.8)");
    Image ia = { 0 }, ib = { 0 };
    g_cfg.night = 0;
    Check(VTileRender(a, omt, no, &ia) && Row(ia, 128, 118, 138, casing) == 2,
          "the bridge's casing over the road it crosses: 1 px each side");
    Check(Column(ia, 64, 116, 140, casing) >= 2, "the road's casing over the tunnel under it");
    Check(Px(ia, 64, 40) == RGB565(249, 234, 205), "the tunnel paler: half the background");
    Check(Row(ia, 40, 54, 74, casing) == 0, "the tunnel without a casing");
    // the user 2026-10-28: a bridge's height shown by its shadow; 2026-10-31: see-through - what is under it darker by 5/32
    const unsigned short shadow = Blend565(RGB565(243, 240, 235), 0, 5);
    Check(Row(ia, 40, 133, 145, shadow) >= 4 && Row(ia, 40, 110, 123, shadow) == 0,
          "the bridge's shadow beside it, to one side (south-east), over the ground");
    Check(Row(ia, 40, 120, 150, shadow) == 6 && Px(ia, 138, 40) == shadow,
          "the shadow: the bridge's casing wide, 3/4 of its width aside");
    Check(Px(ia, 136, 128) == Blend565(Px(ia, 60, 128), 0, 5) && Column(ia, 136, 123, 133, shadow) == 0,
          "the shadow over the road under the bridge: the road seen through it, darker");
    Check(Px(ia, 136, 12) != shadow && Px(ia, 136, 13) == shadow,
          "the shadow shifted down too (south-east), its ends cut back to the bridge's");
    Check(Row(ia, 40, 50, 80, shadow) == 0 && Column(ia, 20, 116, 150, shadow) == 0,
          "no shadow of the tunnel, of the road on the ground");
    Check(VTileRender(b, pmt, np, &ib) && SameImage(ia, ib), "Protomaps' bridge and tunnel as OpenMapTiles'");
    ImageFree(&ib);
    g_cfg.night = 1;   // (no casings at night: the bridge's own, of the background)
    Check(VTileRender(n, omt, no, &ib) && Row(ib, 128, 118, 138, RGB565(17, 19, 23)) >= 2,
          "night: the bridge parted from the road it crosses");
    Check(Row(ib, 40, 133, 145, Blend565(RGB565(17, 19, 23), 0, 16)) >= 4,
          "night: the bridge's shadow darker than the night's ground");
    Check(Column(ib, 64, 118, 138, RGB565(17, 19, 23)) == 0, "night: no casing of the ground road over the tunnel");
    g_cfg.night = 0;
    ImageFree(&ia);
    VTileSetDetail(1);
    Check(VTileRender(a, omt, no, &ia) && Row(ia, 40, 133, 145, shadow) == 0 && Row(ia, 128, 118, 138, casing) == 0,
          "medium: no bridge's shadow, no casing");
    VTileSetDetail(0);
    ImageFree(&ia);
    ImageFree(&ib);
}

// Bridges over bridges (the user 2026-10-31: interchanges of more than two floors): OpenMapTiles' "layer" - in the tile
// the first road down at x 128, the second across at y 128
static int TwoFloors(unsigned char* out, const char* const* first, const char* const* second)
{
    static const char* kKeys[] = { "class", "brunnel", "layer" };
    Pbw w = { { 0 }, 0 };
    Keyed l;
    BeginKeys(l, "transportation", kKeys, 3);
    unsigned int g[6] = { 9, Zz(128 * 16), 0, 2 | 1 << 3, 0, Zz(256 * 16) };
    AddVals(l, first, 2, g, 6);
    HLine(g, 0, 256, 128);
    AddVals(l, second, 2, g, 6);
    Bytes(w, 3, l.w.b, l.w.n);
    memcpy(out, w.b, w.n);
    return w.n;
}

static void Floors()
{
    static const char* kUp[] = { "primary", "bridge", "%2" }, *kLow[] = { "primary", "bridge", "%1" };
    static unsigned char tile[4096];
    int n = TwoFloors(tile, kUp, kLow);
    const unsigned short casing = RGB565(224, 182, 120);
    MapRequest a = { SRC_OSM, 14, 9600, 5100 }, b = { SRC_OSM, 14, 9600, 5101 }, c = { SRC_OSM, 14, 9600, 5102 };
    Image im = { 0 };
    g_cfg.night = 0;
    Check(VTileRender(a, tile, n, &im) && Row(im, 128, 118, 138, casing) == 2 && Column(im, 128, 116, 140, casing) == 0,
          "floors: the upper bridge over the lower one, whatever their order in the tile");
    Check(Px(im, 136, 128) == Blend565(Px(im, 60, 128), 0, 5) && Px(im, 136, 40) == Blend565(RGB565(243, 240, 235), 0, 5),
          "floors: the upper one's shadow over the lower bridge and over the ground, both seen through it");
    ImageFree(&im);
    static const char* kDeepest[] = { "motorway", "tunnel", "%-9" }, *kTunnel2[] = { "primary", "tunnel", "%-2" },
                       *kTunnel1[] = { "primary", "tunnel", "%-1" }, *kMotorway2[] = { "motorway", "tunnel", "%-2" };
    n = TwoFloors(tile, kDeepest, kTunnel2);
    Check(VTileRender(b, tile, n, &im) && Px(im, 128, 128) == Px(im, 60, 128) && Px(im, 128, 40) != Px(im, 60, 128),
          "floors: tunnels too, the deeper under (a layer past the floors' as the deepest)");
    ImageFree(&im);
    n = TwoFloors(tile, kTunnel1, kMotorway2);   // (on one floor the motorway would be over the primary road)
    Check(VTileRender(c, tile, n, &im) && Px(im, 128, 128) == Px(im, 128, 40), "floors: layer -1 over layer -2");
    ImageFree(&im);
}

// The third person's view (the user 2026-10-27): the flat map tilted, the car at its row and size, the far smaller and
// higher, nothing past the fog (the visibility: a circle around the car)
static bool Near(double a, double b)
{
    return fabs(a - b) < 0.01;
}

// The buildings' heights for the 3D boxes (bld3d.cpp, ini buildings3d): Protomaps' "height" a double (or a float),
// OpenMapTiles' "render_height" an int; none - the default; kept for a z14 data tile only, with the switch on
static void RealValue(Pbw& layer, const void* p, int n)   // a double (field 3) or a float (2)
{
    Pbw v = { { 0 }, 0 };
    Var(v, n == 8 ? (3 << 3 | 1) : (2 << 3 | 5));
    memcpy(v.b + v.n, p, n);
    v.n += n;
    Bytes(layer, 4, v.b, v.n);
}

static void IntValue(Pbw& layer, unsigned int x)
{
    Pbw v = { { 0 }, 0 };
    Var(v, 4 << 3);
    Var(v, x);
    Bytes(layer, 4, v.b, v.n);
}

static int MakeHeights(unsigned char* out)
{
    Pbw tile = { { 0 }, 0 }, pm = { { 0 }, 0 }, omt = { { 0 }, 0 };
    unsigned int g[16];
    Str(pm, 1, "buildings");
    Str(pm, 3, "kind");
    Str(pm, 3, "height");
    Value(pm, "building");
    double d = 24.7, huge = 3e9, tiny = 0.4;
    float fl = 15.5f;
    RealValue(pm, &d, 8);
    RealValue(pm, &fl, 4);
    RealValue(pm, &huge, 8);
    RealValue(pm, &tiny, 8);
    unsigned int tags[5][4] = { { 0, 0, 1, 1 }, { 0, 0, 1, 2 }, { 0, 0 }, { 0, 0, 1, 3 }, { 0, 0, 1, 4 } };
    for (int i = 0; i < 5; i++)
        Feature(pm, tags[i], i == 2 ? 2 : 4, 3, g, Box(g, 10 + i * 20, 10, 20 + i * 20, 20));
    Bytes(tile, 3, pm.b, pm.n);
    Str(omt, 1, "building");
    Str(omt, 3, "render_height");
    IntValue(omt, 12);
    unsigned int ot[2] = { 0, 0 };
    Feature(omt, ot, 2, 3, g, Box(g, 10, 100, 20, 110));
    unsigned int yard[] = { 9, Zz(200 * 16), Zz(10 * 16), 2 | 3 << 3, Zz(40 * 16), 0, 0, Zz(40 * 16), Zz(-40 * 16), 0, 15,
                            9, Zz(10 * 16), Zz(-30 * 16), 2 | 3 << 3, 0, Zz(20 * 16), Zz(20 * 16), 0, 0, Zz(-20 * 16), 15 };
    Feature(omt, ot, 2, 3, yard, 22);   // (two rings: the building, its yard)
    Bytes(tile, 3, omt.b, omt.n);
    memcpy(out, tile.b, tile.n);
    return tile.n;
}

// A tag's value as a number: a double's, a float's whole part toward 0 (past an int: 0), the varints' kinds
static int RealOf(double d, bool dbl)
{
    unsigned char b[9];
    float f = (float)d;
    b[0] = dbl ? (3 << 3 | 1) : (2 << 3 | 5);
    memcpy(b + 1, dbl ? (const void*)&d : (const void*)&f, dbl ? 8 : 4);
    return VTileNumber(b, dbl ? 9 : 5);
}

static void NumberChecks()
{
    static const double kD[] = { 24.7, 1.0, 1.5, 0.99, -7.9, 123456.75, 3000000.0, 33554435.0, 1073741824.5, 2147483648.0,
                                 1048577.0, 1048577.5 };
    static const int kDi[] = { 24, 1, 1, 0, -7, 123456, 3000000, 33554435, 1073741824, 0, 1048577, 1048577 };
    bool ok = true;
    for (int i = 0; i < 12; i++)
        ok = ok && RealOf(kD[i], true) == kDi[i];
    Check(ok, "number: doubles - their whole parts");
    Check(RealOf(15.5, false) == 15 && RealOf(1e9, false) == 1000000000 && RealOf(-3, false) == -3 &&
          RealOf(0.25, false) == 0 && RealOf(5e9, false) == 0 && RealOf(8388609, false) == 8388609, "number: floats");
    unsigned char sint[] = { 6 << 3, 3 }, sint2[] = { 6 << 3, 4 }, u[] = { 5 << 3, 9 }, bo[] = { 7 << 3, 1 };
    Check(VTileNumber(sint, 2) == -2 && VTileNumber(sint2, 2) == 2 && VTileNumber(u, 2) == 9 && VTileNumber(bo, 2) == 1,
          "number: sint, uint, bool");
    unsigned char other[] = { 8 << 3 | 1, 1, 2, 3, 4, 5, 6, 7, 8, 4 << 3, 5 }, f32[] = { 9 << 3 | 5, 1, 2, 3, 4 };
    unsigned char cut[] = { 3 << 3 | 1, 0, 0, 0, 0 }, v8[] = { 8 << 3, 5 }, last[] = { 4 << 3, 5, 8 << 3 | 1, 0x40, 0, 0, 0, 0, 0, 0, 0 };
    Check(VTileNumber(last, 11) == 5, "number: another fixed field after it - the number kept");
    Check(VTileNumber(other, 11) == 5 && VTileNumber(f32, 5) == 0 && VTileNumber(cut, 5) == 0 && VTileNumber(v8, 2) == 0,
          "number: another fixed field skipped, a cut double, another varint - none");
}

static int KeptOf(int x, const unsigned char* data, int len)   // a z14 tile drawn: its buildings kept (-2: not drawn)
{
    MapRequest r = { SRC_OSM, 14, x, 4000 }, key = { SRC_OSM, VEC_ZBASE + 14, x, 4000 };
    Image im = { 0 };
    bool ok = VTileRender(r, data, len, &im);
    ImageFree(&im);
    return ok ? BldCount(key) : -2;
}

static void HeightChecks()
{
    unsigned char data[2048];
    int len = MakeHeights(data);
    MapRequest r = { SRC_OSM, 14, 4000, 4000 }, key = { SRC_OSM, VEC_ZBASE + 14, 4000, 4000 };
    MapRequest r15 = { SRC_OSM, 15, 9000, 9000 }, key15 = { SRC_OSM, VEC_ZBASE + 15, 9000, 9000 };
    Image im = { 0 };
    Check(VTileRender(r, data, len, &im) && BldCount(key) == -1, "heights: none kept with the switch off");
    ImageFree(&im);
    VTileBuildings(0);   // (the settings' switch: the tiles parsed with it off - all of them parsed again)
    for (int i = 0; i < 3; i++)
        Check(g_cfg.buildings3d == 0 && KeptOf(4010 + i, data, len) == -1, "heights: switched off - none");
    VTileBuildings(3);
    for (int i = 0; i < 3; i++)
        Check(g_cfg.buildings3d == 3 && KeptOf(4010 + i, data, len) == 7, "heights: switched on - kept");
    VTileBuildings(0);
    g_cfg.buildings3d = 1;
    MapRequest r2 = { SRC_OSM, 14, 4001, 4000 }, key2 = { SRC_OSM, VEC_ZBASE + 14, 4001, 4000 };
    Check(VTileRender(r2, data, len, &im), "heights: drawn");
    ImageFree(&im);
    Check(BldCount(key2) == 7, "heights: seven buildings kept");
    Check(BldHeight(key2, 0) == 24, "heights: a double (24.7 m: 24)");
    Check(BldHeight(key2, 1) == 15, "heights: a float (15.5 m: 15)");
    Check(BldHeight(key2, 2) == kBldDefaultM, "heights: none - the default");
    Check(BldHeight(key2, 3) == kBldDefaultM, "heights: past an int - as none");
    Check(BldHeight(key2, 4) == kBldDefaultM, "heights: under a metre - as none");
    Check(BldHeight(key2, 5) == 12, "heights: OpenMapTiles' render_height");
    short b0[4] = { 0 }, b6[4] = { 0 };
    Check(BldCount(key2) == 7 && BldBox(key2, 0, b0) && BldBox(key2, 6, b6), "heights: the yard joins its building");
    Check(b0[0] == 160 && b0[1] == 160 && b0[2] == 320 && b0[3] == 320 && b6[0] == 3200 && b6[1] == 160 &&
          b6[2] == 3840 && b6[3] == 800, "heights: the buildings' outlines (their boxes)");
    Check(VTileRenderFrom(r15, key15, data, len, &im, false) && BldCount(key15) == -1, "heights: z15 data - not kept");
    ImageFree(&im);
    g_cfg.buildings3d = 0;
}

static void TiltChecks()
{
    Check(TiltEase(-1, 55, 0) == 55, "tilt ease: the first - the zoom's pitch at once");
    POINT pts[3] = { { -30934, 36666 }, { 500, 260 }, { 495, 252 } };
    bool on[3] = { true, true, false };
    Check(MarkAt(pts, on, 1, 493, 249, 26) == -1, "mark at: one far off the screen (its square past int) - none");
    Check(MarkAt(pts, on, 2, 493, 249, 26) == 1, "mark at: the near one");
    Check(MarkAt(pts, on, 3, 493, 249, 26) == 1, "mark at: the nearer one not drawn - not it");
    on[2] = true;
    Check(MarkAt(pts, on, 3, 493, 249, 26) == 2, "mark at: the nearest of two");
    Check(MarkAt(pts, on, 2, 493, 249 - 26, 26) == -1 && MarkAt(pts, on, 2, 500, 260 + 25, 26) == 1,
          "mark at: 26 px off - not, 25 - it");
    POINT two[2] = { { 10, 20 }, { 20, 0 } };
    bool both[2] = { true, true };
    Check(MarkAt(two, both, 2, 0, 0, 26) == 1, "mark at: by the distance (20 px off) - not the one 10 across, 20 down");
    Check(MarkAt(two + 1, both, 1, 0, 0, 26) == 0, "mark at: the first one");
    POINT corner = { 20, 20 };
    Check(MarkAt(&corner, both, 1, 0, 0, 26) == -1, "mark at: 20 across, 20 down (28 px) - not, a circle not a box");
    POINT tie[2] = { { 10, 0 }, { -10, 0 } };
    Check(MarkAt(tie, both, 2, 0, 0, 26) == 0, "mark at: two as near - the first");
    Check(MarkSeen(400, 240, 800, 480, 20) && MarkSeen(-19, -19, 800, 480, 20) && MarkSeen(819, 499, 800, 480, 20),
          "mark seen: on the screen, or its sign reaching in from 19 px past the edge");
    Check(!MarkSeen(-21, 240, 800, 480, 20) && !MarkSeen(821, 240, 800, 480, 20) && !MarkSeen(400, -21, 800, 480, 20) &&
          !MarkSeen(400, 501, 800, 480, 20), "mark seen: 21 px past an edge - not drawn");
    Check(!MarkSeen(-30934, 36666, 800, 480, 20) && !MarkSeen(1e9, -1e9, 800, 480, 20),
          "mark seen: far off (the 3D view's far points) - not drawn (the emulator: 40 ms each in GDI)");
    Check(!MarkSeen(-20, 240, 800, 480, 20) && !MarkSeen(820, 240, 800, 480, 20) && !MarkSeen(400, -20, 800, 480, 20) &&
          !MarkSeen(400, 500, 800, 480, 20), "mark seen: r px past an edge - the sign ends at the screen's edge, not in");
    Check(fabs(TiltEase(0, 55, 200) - 5) < 1e-9, "tilt ease: from 0 (a shown pitch, not the first) - eased");
    Check(fabs(TiltEase(55, 65, 200) - 60) < 1e-9, "tilt ease: 200 ms - 5 degrees on (25 a second)");
    Check(fabs(TiltEase(65, 55, 200) - 60) < 1e-9, "tilt ease: down the same");
    Check(TiltEase(55, 65, 400) == 65 && TiltEase(55, 65, 5000) == 65, "tilt ease: there at 400 ms, never past");
    Check(TiltEase(65, 45, 5000) == 45, "tilt ease: down, never past");
    Check(TiltEase(60, 60, 100) == 60, "tilt ease: there - stays");
    Check(fabs(TiltEase(55, 65, 0) - 55) < 1e-9, "tilt ease: no time - no step");
    Tilt t, t70;
    TiltMake(&t, 120, 150, 300, 60);    // the car 120 px below the flat map's centre, on the screen 150; the fog at
    TiltMake(&t70, 120, 150, 300, 70);  // 300 px ahead; the camera 60 degrees from straight down (70: lower)
    double sx, sy, fy, k, fade, sx2, sy2;
    Check(TiltPoint(t, 0, 120, &sx, &sy) && Near(sx, 0) && Near(sy, 150), "tilt: the car at its row");
    Check(TiltPoint(t, 10, 120, &sx, &sy) && Near(sx, 10), "tilt: at the car's row the map's own size");
    Check(TiltPoint(t, 0, 119, &sx, &sy) && fabs(150 - sy - 1 / tan(60 * M_PI / 180)) < 0.005 &&
          TiltPoint(t70, 0, 119, &sx2, &sy2) && sy2 > sy, "tilt: at the car the depth shortened by the camera's angle");
    Check(TiltPoint(t, 10, 20, &sx, &sy) && TiltPoint(t, 10, -60, &sx2, &sy2) && sy2 < sy && sy < 150 &&
          sx2 < sx && sx < 10, "tilt: the farther the higher on the screen and the smaller");
    Check(TiltPoint(t, 0, 120 - 299, &sx, &sy) && !TiltPoint(t, 0, 120 - 301, &sx, &sy), "tilt: the fog at 300 px ahead");
    Check(!TiltPoint(t, 0, 120 - 300, &sx, &sy), "tilt: the fog's very edge not seen");
    TiltProject(t, 0, 120 - 300, &sx, &sy);                              // (a line cut there: its end drawn)
    Check(Near(sy, t.fr) && Near(sx, 0), "tilt: the fog's edge projected to the fog's row");
    Check(TiltPoint(t, 1000, 20, &sx, &sy), "tilt: the fog by the depth only: far aside seen");
    Check(TiltPoint(t, 0, 400, &sx, &sy) && sy > 240 && !TiltPoint(t, 0, 120 + 300, &sx, &sy),
          "tilt: behind the car below the screen, behind the fog's depth none");
    Check(TiltRow(t, 100, &fy, &k, &fade) && TiltPoint(t, 30 * k, fy, &sx, &sy) && Near(sx, 30) && Near(sy, 100),
          "tilt: a screen row back to the flat map");
    Check(TiltRow(t, 140, &fy, &k, &fade) && fade == 0, "tilt: no fog near the car");
    double row75 = t.cs - t.rc + t.rc * t.f / (225 + t.f), row40 = t.cs - t.rc + t.rc * t.f / (120 + t.f);
    Check(TiltRow(t, row75, &fy, &k, &fade) && Near(fade, 0.5) && TiltRow(t, row40, &fy, &k, &fade) && fade == 0,
          "tilt: the fog thickening from half its depth (the user 2026-10-28)");
    unsigned char c[3];
    TiltFog(t, t.fr + 10, false, c);
    Check(c[0] == 243 && c[1] == 240 && c[2] == 235, "fog: by day the map's cream at the ground");
    TiltFog(t, t.fr - 200, false, c);
    Check(c[0] == 170 && c[1] == 205 && c[2] == 238, "fog: by day sky blue high above");
    TiltFog(t, t.fr - 60, false, c);
    Check(c[0] > 170 && c[0] < 243 && c[2] > 235 && c[2] < 238 + 1, "fog: by day a gradient between");
    TiltFog(t, t.fr - 200, true, c);
    unsigned char d[3];
    TiltFog(t, t.fr + 10, true, d);
    Check(!c[0] && !c[1] && !c[2] && !d[0] && !d[1] && !d[2], "fog: at night just black");
    double fogRow = 150 - t.rc * 300 / (300 + t.f);
    Check(!TiltRow(t, fogRow - 1, &fy, &k, &fade) && TiltRow(t, fogRow + 1, &fy, &k, &fade),
          "tilt: above the fog's row only fog");
    Check(Near(t.fr, fogRow), "tilt: the fog's row kept");
    Check(!TiltRow(t, t.cs - t.rc - 1, &fy, &k, &fade), "tilt: above the horizon only fog");
    double x0 = 0, y0 = 120, x1 = 0, y1 = -580;
    Check(TiltClip(t, &x0, &y0, &x1, &y1) && Near(y0, 120) && Near(y1, 120 - 300), "tilt: a line cut at the fog");
    x0 = 100, y0 = 120, x1 = 700, y1 = -480;
    Check(TiltClip(t, &x0, &y0, &x1, &y1) && Near(x0, 100) && Near(x1, 400) && Near(y1, -180),
          "tilt: a line aslant cut where it reaches the fog's depth");
    x0 = 0, y0 = 500, x1 = 0, y1 = 300;
    Check(TiltClip(t, &x0, &y0, &x1, &y1) && Near(y0, 420) && Near(y1, 300), "tilt: a line from behind cut there");
    x0 = -400, y0 = 20, x1 = 400, y1 = 20;
    Check(TiltClip(t, &x0, &y0, &x1, &y1) && Near(x0, -400) && Near(x1, 400), "tilt: a line across seen whole");
    x0 = 0, y0 = -300, x1 = 0, y1 = -400;
    Check(!TiltClip(t, &x0, &y0, &x1, &y1), "tilt: a line beyond the fog: none");
    x0 = 0, y0 = 100, x1 = 1, y1 = 100;
    Check(TiltClip(t, &x0, &y0, &x1, &y1) && Near(x0, 0) && Near(x1, 1), "tilt: a line of 1 px kept");
    x0 = 0, y0 = -179.5, x1 = 0, y1 = -180.5;  // 1 px deep across the fog's depth
    Check(TiltClip(t, &x0, &y0, &x1, &y1) && Near(y1, -180), "tilt: a line 1 px deep cut at the fog");
    x0 = -10, y0 = -200, x1 = 10, y1 = -200;
    Check(!TiltClip(t, &x0, &y0, &x1, &y1), "tilt: a line across beyond the fog: none");
}

// A road on the ground, then its bridge, then the ground again, in one line at y 64 (the joints at x 100 and 180): the
// bridge's casing along its sides only - no casing across the road at the joints (the user 2026-10-28: the bridge one
// with its road)
static int MakeJoint(unsigned char* out)
{
    static const char* kKeys[] = { "class", "brunnel" };
    static const char* kRows[3][2] = { { "primary", NULL }, { "primary", "bridge" }, { "primary", NULL } };
    static const int kX[4] = { 0, 100, 180, 256 };
    Pbw tile = { { 0 }, 0 };
    Keyed l;
    BeginKeys(l, "transportation", kKeys, 2);
    for (int i = 0; i < 3; i++) {   // (the bridge: a first piece of 2 px, shorter than its casing's cut)
        unsigned int g[8] = { 9, Zz(kX[i] * 16), Zz(64 * 16), 2 | 2 << 3, Zz(2 * 16), 0, Zz((kX[i + 1] - kX[i] - 2) * 16), 0 };
        if (i != 1)
            HLine(g, kX[i], kX[i + 1], 64);
        AddVals(l, kRows[i], 2, g, i == 1 ? 8 : 6);
    }
    unsigned int dead[6];   // a road on the ground ending in the tile: its casing round its end
    HLine(dead, 20, 100, 150);
    AddVals(l, kRows[0], 2, dead, 6);
    HLine(dead, 200, 204, 200);   // a bridge shorter than its casing's cut
    AddVals(l, kRows[1], 2, dead, 6);
    Bytes(tile, 3, l.w.b, l.w.n);
    memcpy(out, tile.b, tile.n);
    return tile.n;
}

static void Joints()
{
    static unsigned char d[4096];
    int n = MakeJoint(d);
    const unsigned short casing = RGB565(224, 182, 120), road = RGB565(255, 228, 176);
    MapRequest r = { SRC_OSM, 14, 9900, 5000 };
    Image im = { 0 };
    bool ok = VTileRender(r, d, n, &im);
    int across = 0;
    for (int x = 94; x < 107; x++)
        across += Column(im, x, 61, 68, casing) + Column(im, x + 80, 61, 68, casing);
    Check(ok && across == 0 && Row(im, 64, 90, 190, road) == 100, "a bridge's joints with its road: no casing across");
    Check(Px(im, 140, 59) == casing && Px(im, 140, 68) == casing, "the bridge's casing along its sides");
    Check(Row(im, 61, 94, 107, road) == 13 && Row(im, 67, 174, 187, road) == 13,
          "the bridge's road whole up to its ends, its edges too");
    Check(Px(im, 104, 150) == casing && Px(im, 103, 150) == road, "a road's end on the ground: its casing round it");
    Check(Row(im, 59, 88, 112, casing) == 21 && Row(im, 59, 168, 196, casing) == 25,
          "the bridge's casing cut at its ends only a little (3 px of its top side)");
    const unsigned short shade = Blend565(RGB565(243, 240, 235), 0, 5), shadeRoad = Blend565(road, 0, 5);
    Check(Row(im, 70, 168, 196, shade) == 12 && Row(im, 67, 168, 196, shadeRoad) == 0,
          "its shadow ends with it: not over the road on the ground after it");
    int shortCasing = 0;
    for (int y = 190; y < 211; y++)
        shortCasing += Row(im, y, 190, 216, casing) + Row(im, y, 190, 216, RGB565(206, 200, 190));
    Check(shortCasing == 0 && Px(im, 202, 200) == road, "a bridge shorter than its casing's cut: no casing, no shadow");
    ImageFree(&im);
}

// The junction card (the user 2026-10-28, on in the settings): the route round a complex maneuver - 110 m before it,
// 70 m after - on the map turned so the way in points up
static void YoChecks()   // a device's font without Ё (Shturmann NSL 500, 2026-10-29: squares): Е instead
{
    wchar_t s[] = L"\x0401\x043B\x043A\x0438 \x0451\x0436 \x0415";
    NoYo(s);
    Check(!wcscmp(s, L"\x0415\x043B\x043A\x0438 \x0435\x0436 \x0415"), "yo: capital and small yo as ye");
}

static void WheelChecks()
{
    // HU 2026-10-31: the wheel's up / down are 9 / 8 (up the next track - they were swapped); short - the music's
    // (the user: leave them to it), held - the zoom
    Check(WheelZoom(9, 2) == 1 && WheelZoom(8, 2) == -1 && WheelZoom(9, 3) == 1 && WheelZoom(8, 3) == -1,
          "wheel: up / down held - zoom in / out");
    Check(!WheelZoom(9, 1) && !WheelZoom(8, 1), "wheel: up / down short - the music's");
    Check(WheelZoom(0x0A, 1) == 1 && WheelZoom(0x0B, 1) == -1, "wheel: the MCU's held up / down (0x0A / 0x0B)");
    Check(WheelZoom(0x12, 2) == 1 && WheelZoom(0x14, 2) == -1, "wheel: phone / hang up held - as before");
    Check(!WheelZoom(0x12, 1) && !WheelZoom(0x14, 1) && !WheelZoom(7, 2), "wheel: phone keys short, other keys - VestaHome's");
    Check(WheelNow(9, 1) && WheelNow(8, 1) && !WheelNow(9, 0) && !WheelNow(8, 0),
          "wheel: up / down zoom when let go (the MCU sends only that)");
    Check(WheelNow(0x0A, 0) && WheelNow(0x12, 0) && !WheelNow(0x0A, 1) && !WheelNow(0x14, 1), "wheel: the others when pressed");
}

// Between the GPS's fixes (the user 2026-10-31: the map jerks - a frame a second): the car carried on by its speed and
// course, the turn of the view eased in over the second
static void GlideChecks()
{
    Check(Near(GlideCourse(350, 10, 0), 350) && Near(GlideCourse(350, 10, 500), 0) && Near(GlideCourse(350, 10, 1000), 10) &&
          Near(GlideCourse(10, 350, 500), 0) && Near(GlideCourse(90, 270, 2000), 270),
          "glide: the turn eased in over a second, the short way round");
    double sl, sb;
    // the user 2026-11-02: a second late, no prediction - from where it is shown to the fix's known point in the time
    // between the fixes
    double ve = 1, vn = 1, kx55 = 111320 * cos(55 * M_PI / 180);
    Check(GlideAim(37.0, 55.0, 37.0, 55.0 + 10 / 110540.0, 1000, &ve, &vn) && fabs(vn - 0.01) < 1e-9 && fabs(ve) < 1e-9,
          "glide aim: 10 m north in a second - 0.01 m a ms north");
    Check(GlideAim(37.0, 55.0, 37.0 + 10 / kx55, 55.0, 500, &ve, &vn) && fabs(ve - 0.02) < 1e-9 && fabs(vn) < 1e-9,
          "glide aim: 10 m east in half a second");
    Check(!GlideAim(37.0, 55.0, 37.0, 55.0 + 50.1 / 110540.0, 1000, &ve, &vn) && ve == 0 && vn == 0 &&
          GlideAim(37.0, 55.0, 37.0, 55.0 + 49.9 / 110540.0, 1000, &ve, &vn),
          "glide aim: more than 50 m off (a jump) - none, put there");
    Check(!GlideAim(37.0, 55.0, 37.0, 55.0, 0, &ve, &vn) && ve == 0 && vn == 0, "glide aim: no time - none");
    Check(GlideAim(37.0, 55.0, 37.0, 55.0 + 1 / 110540.0, 1, &ve, &vn) && fabs(vn - 1) < 1e-9, "glide aim: in 1 ms");
    sl = 37.0, sb = 55.0;
    GlideMove(&sl, &sb, 0.02, 0.01, 1000);
    Check(fabs((sb - 55.0) * 110540 - 10) < 0.001 && fabs((sl - 37.0) * kx55 - 20) < 0.01,
          "glide move: 1000 ms at 0.02 east, 0.01 north - 20 m east, 10 m north");
}

static void JunctionChecks()
{
    Check(JunctionComplex("fork") && JunctionComplex("off ramp") && JunctionComplex("on ramp") &&
          JunctionComplex("roundabout") && JunctionComplex("rotary") && JunctionComplex("exit roundabout") &&
          JunctionComplex("merge") && !JunctionComplex("turn") && !JunctionComplex("new name") &&
          !JunctionComplex("arrive") && !JunctionComplex("depart"), "junction: only the complex maneuvers");
    Check(JunctionShown(true, true, 300, false, 300) && !JunctionShown(true, true, 301, false, 300) &&
          !JunctionShown(false, true, 100, false, 300) && !JunctionShown(true, false, 100, false, 300) &&
          !JunctionShown(true, true, 100, true, 300), "junction: on in the settings, complex, within its reach, on the route");
    // HU 2026-10-31: at 110 km/h the card came ~50 m before - its reach 15 s of the way, at least 300 m
    Check(JunctionReachM(0) == 300 && JunctionReachM(72) == 300 && JunctionReachM(110) == 458 && JunctionReachM(130) == 541,
          "junction: shown 15 s ahead at speed, 300 m at least");
    Check(JunctionZoom(15, true, true, 300, false, 300) == 17 && JunctionZoom(16, true, true, 0, false, 300) == 17,
          "auto zoom: z17 within the card's reach of a complex maneuver, heading-up");
    Check(JunctionZoom(15, true, true, 301, false, 300) == 15 && JunctionZoom(15, false, true, 100, false, 300) == 15 &&
          JunctionZoom(15, true, false, 100, false, 300) == 15 && JunctionZoom(15, true, true, 100, true, 300) == 15 &&
          JunctionZoom(18, true, true, 100, false, 300) == 18 && JunctionZoom(17, true, true, 100, false, 300) == 17 &&
          JunctionZoom(15, true, true, 450, false, 458) == 17,
          "auto zoom: else the user's (farther, north-up, a plain turn, off the route, closer already)");
    // a line north 300 m then east 300 m (at 53 N), the maneuver at the corner (point 3)
    const double la = 53.0, dla = 100 / 110540.0, dlo = 100 / (111320.0 * cos(la * M_PI / 180));
    double ll[] = { 50, la, 50, la + dla, 50, la + 2 * dla, 50, la + 3 * dla, 50 + dlo, la + 3 * dla,
                    50 + 2 * dlo, la + 3 * dla, 50 + 3 * dlo, la + 3 * dla };
    double out[32], course;
    int at, n = JunctionSlice(ll, 7, 3, 110, 70, out, 16, &at, &course);
    Check(n == 4 && at == 2 && fabs(out[1] - (la + 1.9 * dla)) < 1e-7 && fabs(out[0] - 50) < 1e-9 &&
          fabs(out[6] - (50 + 0.7 * dlo)) < 1e-7 && fabs(out[7] - (la + 3 * dla)) < 1e-9,
          "junction: the route from 110 m before the maneuver to 70 m after, its ends cut on the line");
    Check(fabs(course) < 0.01, "junction: the way in's course (north: 0)");
    double want[8] = { 50, la + 1.9 * dla, 50, la + 2 * dla, 50, la + 3 * dla, 50 + 0.7 * dlo, la + 3 * dla };
    bool same = true;
    for (int i = 0; i < 8; i++)
        same = same && fabs(out[i] - want[i]) < 1e-7;
    Check(same, "junction: every point of the piece");
    for (int i = 0; i < 32; i++)
        out[i] = -1;
    n = JunctionSlice(ll, 7, 3, 110, 70, out, 2, &at, &course);
    Check(n == 2 && out[4] == -1 && out[5] == -1 && fabs(course) < 0.01,
          "junction: no more points than room for (the maneuver's left out: the line's first piece's course)");
    n = JunctionSlice(ll, 7, 1, 110, 70, out, 16, &at, &course);
    Check(n == 3 && at == 1 && out[0] == 50 && out[1] == la && fabs(course) < 0.01,
          "junction: less than 110 m from the line's start: from the start");
    n = JunctionSlice(ll, 7, 4, 110, 70, out, 16, &at, &course);
    double want4 = atan2(100 * cos((la + 3 * dla) * M_PI / 180) / cos(la * M_PI / 180), 10.0) * 180 / M_PI;
    Check(fabs(course - want4) < 0.05 && n == 4 && at == 2,
          "junction: the way in from 110 m before to the maneuver (the approach, not its last bend)");
    n = JunctionSlice(ll + 4, 5, 0, 110, 70, out, 16, &at, &course);   // from the corner's point before: north, then east
    Check(fabs(course) < 0.01, "junction: at the start the course of the first piece, not of the next");
    n = JunctionSlice(ll + 6, 4, 0, 110, 70, out, 16, &at, &course);   // from the corner east
    Check(fabs(course - 90) < 0.05, "junction: at the start of a line going east: 90");
    n = JunctionSlice(ll + 8, 2, 0, 110, 70, out, 16, &at, &course);
    Check(n == 2 && fabs(course - 90) < 0.05, "junction: a line of two points");
    double one[2] = { 50, la };
    n = JunctionSlice(one, 1, 0, 110, 70, out, 16, &at, &course);
    Check(n == 1 && at == 0 && course == 0, "junction: a line of one point");
    n = JunctionSlice(ll, 7, 6, 110, 70, out, 16, &at, &course);
    Check(n == 3 && at == 2 && fabs(course - 90) < 0.01, "junction: at the line's end no after, the course east 90");
    n = JunctionSlice(ll, 7, 0, 110, 70, out, 16, &at, &course);
    Check(n == 2 && at == 0 && fabs(course) < 0.01, "junction: at the line's start the course of its first piece");
    // the turned map: a 4 x 4 canvas, the card 2 x 2 turned 90 degrees round their centres
    unsigned short src[16], dst[4];
    for (int i = 0; i < 16; i++)
        src[i] = (unsigned short)i;
    JunctionTurn(src, 4, 4, 4, 2, 2, dst, 2, 2, 2, 1, 1, 90, 0xFFFF, 0);   // up-left on the card: north-east on the map
    Check(dst[0] == src[1 * 4 + 3] && dst[1] == src[2 * 4 + 3] && dst[2] == src[1 * 4 + 2] && dst[3] == src[2 * 4 + 2],
          "junction: the canvas turned into the card (a course of 90: east up)");
    unsigned short flip[16], up[4];                                        // rows bottom-up (a DIB's): negative strides
    for (int i = 0; i < 16; i++)
        flip[i] = src[(3 - i / 4) * 4 + i % 4];
    JunctionTurn(flip + 12, 4, 4, -4, 2, 2, up + 2, 2, 2, -2, 1, 1, 90, 0xFFFF, 0);
    Check(up[2] == dst[0] && up[3] == dst[1] && up[0] == dst[2] && up[1] == dst[3], "junction: bottom-up rows too");
    JunctionTurn(src, 4, 4, 4, 0, 0, dst, 2, 2, 2, 1, 1, 0, 0xFFFF, 0);
    Check(dst[0] == 0xFFFF && dst[1] == 0xFFFF && dst[2] == 0xFFFF && dst[3] == src[0],
          "junction: off the canvas the background (left, above)");
    JunctionTurn(src, 4, 4, 4, 3, 3, dst, 2, 2, 2, 0, 0, 0, 0xFFFF, 0);
    Check(dst[0] == src[15] && dst[1] == 0xFFFF && dst[2] == 0xFFFF && dst[3] == 0xFFFF,
          "junction: off the canvas the background (right, below)");
    static unsigned short big[64 * 64];
    for (int i = 0; i < 64 * 64; i++)
        big[i] = (unsigned short)i;
    unsigned short far1;
    JunctionTurn(big, 64, 64, 64, 32, 62, &far1, 1, 1, 1, 60, 0, 90, 0xFFFF, 0);   // 60 px left on the card: 60 north
    Check(far1 == big[2 * 64 + 32], "junction: the turn exact 60 px away");
    static unsigned short card[16 * 16];   // round corners of radius 6: the corners' pixels left as they were
    for (int i = 0; i < 256; i++)
        card[i] = 1;
    JunctionTurn(big, 64, 64, 64, 32, 32, card, 16, 16, 16, 8, 8, 0, 0xFFFF, 6);
    Check(card[0] == 1 && card[3] == 1 && card[4] != 1 && card[16] == 1 && card[17] == 1 && card[18] != 1 &&
          card[3 * 16] == 1 && card[4 * 16] != 1 && card[15] == 1 && card[15 * 16] == 1 && card[255] == 1 &&
          card[15 * 16 + 3] == 1 && card[15 * 16 + 4] != 1 && card[8 * 16] != 1 && card[8 * 16 + 15] != 1 &&
          card[6 * 16 + 6] != 1, "junction: the card's corners round");
    Check(CornerInset(6, 0, 0, 16) == 4 && CornerInset(6, 1, 0, 16) == 2 && CornerInset(6, 3, 0, 16) == 1 &&
          CornerInset(6, 4, 0, 16) == 0 && CornerInset(6, 15, 0, 16) == 4 && CornerInset(6, 11, 0, 16) == 0 &&
          CornerInset(6, 8, 0, 16) == 0 && CornerInset(0, 0, 0, 16) == 0 && CornerInset(6, 10, 10, 26) == 4,
          "the rounded corners' inset by the row");
}

// The tilted frame out of the rings (ring.cpp): the near ring (the view's zoom) where it is loaded, the far one (two
// zooms out: 4 world px a ring px) past it, the fog above and fading in over the far rows
static unsigned short RingPx(const RingView& r, double wx, double wy)
{
    int x = ((int)floor(wx) >> r.shift) % r.size, y = ((int)floor(wy) >> r.shift) % r.size;
    return r.top[y * r.stride + x];
}

// The far ring of the third person's view (the user 2026-10-31: the view's own zoom, not two out): its centre ahead by
// the course; a slot keeps its exact tile when only the memory let it go
static void FarRingChecks()
{
    double x, y;
    RingAhead(1000, 2000, 0, 600, &x, &y);
    Check(Near(x, 1000) && Near(y, 1400), "far ring: course north - its centre 600 px up (the world's y down)");
    RingAhead(1000, 2000, 90, 600, &x, &y);
    Check(Near(x, 1600) && Near(y, 2000), "far ring: course east - to the right");
    RingAhead(1000, 2000, 225, 600, &x, &y);
    Check(Near(x, 1000 - 600 * sqrt(0.5)) && Near(y, 2000 + 600 * sqrt(0.5)), "far ring: course south-west");
    SlotShown s = { 7, 9, 0x111, 0x22, true, true };
    Check(SlotRedraw(SlotShown(), 7, 9, 0x111, 0x22, true), "slot: never drawn - drawn");
    Check(SlotRedraw(s, 8, 9, 0x111, 0x22, true) && SlotRedraw(s, 7, 10, 0x111, 0x22, true), "slot: another tile - drawn");
    Check(!SlotRedraw(s, 7, 9, 0x111, 0x22, true), "slot: what it shows - kept");
    Check(!SlotRedraw(s, 7, 9, 0x333, 0x22, false), "slot: its exact tile gone from the memory only - kept");
    Check(SlotRedraw(s, 7, 9, 0x333, 0x23, false), "slot: exact tile gone and the night or the traffic changed - drawn");
    Check(SlotRedraw(s, 7, 9, 0x333, 0x22, true), "slot: the exact tile changed (refined, new) - drawn");
    Check(SlotHas(s, 7, 9) && !SlotHas(s, 8, 9) && !SlotHas(s, 7, 10) && !SlotHas(SlotShown(), 0, 0),
          "slot: has its exact tile only");
    s.stale = true;   // (the names' language, the detail changed)
    Check(!SlotHas(s, 7, 9), "slot: stale - its tile loaded again");
    Check(!SlotRedraw(s, 7, 9, 0x333, 0x22, false), "slot: stale - the old one kept till the new one comes");
    Check(SlotRedraw(s, 7, 9, 0x111, 0x22, true), "slot: stale - the new one drawn, the same signature too");
    SlotShown coarse = { 7, 9, 0x111, 0x22, true, false };
    Check(SlotRedraw(coarse, 7, 9, 0x333, 0x22, false) && SlotRedraw(coarse, 7, 9, 0x333, 0x22, true),
          "slot: a coarser tile shown - drawn on any change");
    Check(!SlotHas(coarse, 7, 9), "slot: a coarser one - the exact one still to load");
}

// The search's places fitted into the map beside its panel (design v3, the user 2026-11-02): the world's px at z0
// The names in the third person's view (the user 2026-11-02: the house numbers blinked like a garland): none of them
static void LabelPassChecks()
{
    int house = VLabelPasses() - 1, street = house - 1;
    Check(VLabelPassOn(house, 16, 0, false) && !VLabelPassOn(house, 15, 0, false) && !VLabelPassOn(house, 17, 2, false),
          "names: the house numbers from z16, not in the fast detail");
    Check(!VLabelPassOn(house, 17, 0, true) && VLabelPassOn(street, 17, 0, true) && VLabelPassOn(0, 10, 0, true),
          "names: tilted - no house numbers, the streets and places as they are");
    Check(!VLabelPassOn(street, 14, 0, false) && VLabelPassOn(street, 15, 0, false), "names: the small streets from z15");
}

static void FitZoomChecks()
{
    double one[2] = { 100, 50 }, cx, cy;
    Check(FitZoom(one, 1, 400, 300, 5, 16, &cx, &cy) == 16 && Near(cx, 100) && Near(cy, 50),
          "fit: one place - the closest zoom, centred on it");
    double two[4] = { 100, 50, 100 + 400.0 / 32768, 50 + 100.0 / 32768 };   // 400 x 100 px at z15
    Check(FitZoom(two, 2, 400, 300, 5, 18, &cx, &cy) == 15 && Near(cx, 100 + 200.0 / 32768) &&
          Near(cy, 50 + 50.0 / 32768), "fit: as wide as the area at z15 - z15, the box's centre");
    Check(FitZoom(two, 2, 399, 300, 5, 18, &cx, &cy) == 14, "fit: a px wider than the area - one out");
    double tall[4] = { 100, 50 + 301.0 / 32768, 100, 50 };
    Check(FitZoom(tall, 2, 400, 300, 5, 18, &cx, &cy) == 14 && Near(cy, 50 + 150.5 / 32768),
          "fit: too tall at z15 - one out (the top one second)");
    double whole[4] = { 0, 0, 256, 256 };
    Check(FitZoom(whole, 2, 400, 300, 5, 18, &cx, &cy) == 5, "fit: never further out than zMin");
    Check(FitZoom(whole, 0, 400, 300, 5, 18, &cx, &cy) == -1, "fit: no places - none");
    double three[6] = { 100, 50, 100 - 200.0 / 32768, 50 + 300.0 / 32768, 100 + 200.0 / 32768, 50 - 2.0 / 32768 };
    Check(FitZoom(three, 3, 400, 302, 5, 18, &cx, &cy) == 15 && Near(cx, 100) && Near(cy, 50 + 149.0 / 32768),
          "fit: three, the edges not the first - their box (just fits at z15)");
    Check(FitZoom(three, 3, 400, 301, 5, 18, &cx, &cy) == 14, "fit: the box a px taller than the area - one out");
    Check(FitZoom(three, 3, 400, 302, 16, 18, &cx, &cy) == 16, "fit: zMin above what fits - zMin");
}

// The route behind the car cut off (the user 2026-11-03: a long tail stayed): where the car shown is on it
static bool Deg(double a, double b)   // degrees alike to a centimetre
{
    return fabs(a - b) < 1e-7;
}

static void RouteCutChecks()
{
    double ll[6] = { 37.0, 55.0, 37.0, 55.001, 37.001, 55.001 }, cut[2];   // north 111 m, then east 64 m
    Check(RouteCut(ll, 3, 0, 1, 37.0, 55.0005, 50, cut) == 0 && Deg(cut[0], 37.0) && Deg(cut[1], 55.0005),
          "route cut: on the first segment - its point there");
    Check(RouteCut(ll, 3, 0, 1, 37.0001, 55.00101, 50, cut) == 1 && Deg(cut[0], 37.0001) && Deg(cut[1], 55.001),
          "route cut: past the turn, a little off - the second segment, the point on it");
    Check(RouteCut(ll, 3, 0, 0, 37.0001, 55.00101, 50, cut) == 0 && Deg(cut[1], 55.001),
          "route cut: only the segments asked (from..to) - the first one's end");
    Check(RouteCut(ll, 3, 0, 1, 37.0, 54.9998, 50, cut) == 0 && Deg(cut[1], 55.0),
          "route cut: before the start - at the start");
    Check(RouteCut(ll, 3, 0, 1, 37.001, 55.0, 50, cut) == -1 && RouteCut(ll, 3, 0, 5, 37.0, 55.0005, 50, cut) == 0 &&
          RouteCut(ll, 3, -3, 1, 37.0, 55.0005, 50, cut) == 0, "route cut: more than 50 m off - none; past the ends - "
          "the segments there");
    Check(RouteCut(ll, 1, 0, 1, 37.0, 55.0, 50, cut) == -1, "route cut: one point - none");
    Check(RouteCut(ll, 3, 0, 9, 37.0005, 55.001, 50, cut) == 1 && Deg(cut[0], 37.0005),
          "route cut: to past the end - the last segment still looked at");
}

// The car led on along the route with no fix (the user 2026-11-14: in a tunnel the mark left the route)
static bool InBand(const double* p, void* band)   // (RouteStretch's test: "a tunnel" - a band of latitudes)
{
    const double* b = (const double*)band;
    return p[1] >= b[0] && p[1] <= b[1];
}

static void RouteAheadChecks()
{
    double ll[6] = { 37.0, 55.0, 37.0, 55.001, 37.001, 55.001 }, at[2] = { 37.0, 55.0005 }, out[3];   // north 110.5 m, east 63.9 m
    Check(RouteAhead(ll, 3, 0, at, 20, out) == 0 && Deg(out[0], 37.0) && fabs((out[1] - 55.0005) * 110540 - 20) < 0.01 &&
          fabs(out[2]) < 1e-6, "route ahead: 20 m on the same segment - north of where it was, its course");
    Check(RouteAhead(ll, 3, 0, at, 55.27 + 30, out) == 1 && Deg(out[1], 55.001) &&
          fabs((out[0] - 37.0) * 111320 * cos(55.001 * M_PI / 180) - 30) < 0.05 && fabs(out[2] - 90) < 1e-6,
          "route ahead: past the turn - on the next segment, 30 m east of it, heading east");
    Check(RouteAhead(ll, 3, 0, at, 5000, out) == 1 && Deg(out[0], 37.001) && Deg(out[1], 55.001),
          "route ahead: past the end - at the end");
    Check(RouteAhead(ll, 3, 0, at, 0, out) == 0 && Deg(out[0], 37.0) && Deg(out[1], 55.0005) &&
          RouteAhead(ll, 3, 0, at, -10, out) == 0 && Deg(out[1], 55.0005), "route ahead: none (or back) - where it was");
    Check(RouteAhead(ll, 1, 0, at, 10, out) == -1, "route ahead: one point - no line");
    Check(RouteAhead(ll, 3, 7, ll + 4, 10, out) == 1 && Deg(out[0], 37.001), "route ahead: a segment past the end - the last");
    double two[4] = { 37.0, 55.0, 37.001, 55.0 }, ea[6] = { 37.0, 55.0, 37.001, 55.0, 37.001, 55.001 };   // east first
    Check(RouteAhead(two, 2, 0, two, 30, out) == 0 && fabs(out[2] - 90) < 1e-6 &&
          fabs((out[0] - 37.0) * 111320 * cos(55.0 * M_PI / 180) - 30) < 0.05, "route ahead: a line of two points - on it, east");
    Check(RouteAhead(ea, 3, -5, ea, 10, out) == 0 && fabs(out[2] - 90) < 1e-6 && Deg(out[1], 55.0),
          "route ahead: a segment before the start - the first");
    Check(RouteAhead(ea, 3, 1, ea + 2, 10, out) == 1 && fabs(out[2]) < 1e-6 && Deg(out[0], 37.001) &&
          fabs((out[1] - 55.0) * 110540 - 10) < 0.01 && RouteAhead(ea, 3, 2, ea + 2, 10, out) == 1 && Deg(out[0], 37.001),
          "route ahead: from the last segment - north on it; one past it - the last one still");
    double sq[8] ={ 37.0, 55.0, 37.0, 55.0, 37.0, 55.001, 37.0, 55.002 }, p0[2] = { 37.0, 55.0 };   // a point twice
    Check(RouteAhead(sq, 4, 0, p0, 150, out) == 2 && fabs((out[1] - 55.0) * 110540 - 150) < 0.05,
          "route ahead: a segment of no length - passed");
    // a fix too far from the last one for the speed (the drift before a tunnel): not trusted
    Check(!FixJumps(37.0, 55.0, 60, 1000, 37.0, 55.0 + 50 / 110540.0, 60) &&
          FixJumps(37.0, 55.0, 60, 1000, 37.0, 55.0 + 56 / 110540.0, 60),
          "fix jumps: at 60 km/h in a second - 55 m allowed (1.5 times the way + 30 m), not more");
    Check(!FixJumps(37.0, 55.0, 0, 1000, 37.0, 55.0 + 29 / 110540.0, 0) && FixJumps(37.0, 55.0, 0, 1000, 37.0, 55.0 + 31 / 110540.0, 0),
          "fix jumps: standing - 30 m of noise");
    Check(!FixJumps(37.0, 55.0, 0, 10000, 37.0, 55.0 + 440 / 110540.0, 100), "fix jumps: the faster of the two speeds, the time between");
    Check(!FixJumps(37.0, 55.0, 100, 10000, 37.0, 55.0 + 446.5 / 110540.0, 100) &&
          FixJumps(37.0, 55.0, 100, 10000, 37.0, 55.0 + 446.8 / 110540.0, 100), "fix jumps: 10 s at 100 km/h - 446.7 m allowed");
    // the city's traffic lights over the server's free-flow time (the user 2026-11-24: Balashikha - Egerskaya 13.5 km,
    // "16 min", really 25 at least): a step slower than 65 km/h - 40 s a km more
    Check(fabs(UrbanDelayS(1000, 72) - 40) < 1e-9, "urban delay: 1 km at 50 km/h - 40 s");
    Check(fabs(UrbanDelayS(2500, 180) - 100) < 1e-9, "urban delay: by the length");
    Check(UrbanDelayS(1000, 1000 / (65 / 3.6)) == 0 && UrbanDelayS(1000, 36) == 0, "urban delay: 65 km/h and faster - none");
    Check(UrbanDelayS(1000, 1000 / (64.9 / 3.6)) > 0, "urban delay: just under 65 km/h - counted");
    Check(UrbanDelayS(0, 10) == 0 && UrbanDelayS(100, 0) == 0, "urban delay: no length or no time - none");
    // a far fix trusted only when the fixes after it agree with each other for kFixTrustMs (HU 2026-11-24: in Moscow
    // the fixes leapt 7 km to Novokosino, then 20 km south - the 4th far fix was trusted; the speed was right)
    FixTrack t;
    memset(&t, 0, sizeof(t));
    const double gLon = 37.0, gLat = 55.0, km7 = 7000 / 110540.0;
    Check(FixTrust(&t, gLon, gLat, 60, 0, 37.0, 55.0 + 10 / 110540.0, 60, 1000), "fix trust: near the last trusted - trusted");
    bool any = false;
    for (DWORD ms = 1000; ms < kFixTrustMs; ms += 1000)   // a far track going north at 36 km/h: 10 m a second
        any = FixTrust(&t, gLon, gLat, 60, 0, 37.0, 55.0 + km7 + ms / 100 / 110540.0, 36, ms) || any;
    Check(!any, "fix trust: a far track - not trusted before kFixTrustMs");
    Check(FixTrust(&t, gLon, gLat, 60, 0, 37.0, 55.0 + km7 + kFixTrustMs / 100 / 110540.0, 36, kFixTrustMs + 1000),
          "fix trust: the far track agreed for kFixTrustMs - trusted (the car is there)");
    memset(&t, 0, sizeof(t));
    any = false;
    for (DWORD ms = 1000; ms < 4 * kFixTrustMs; ms += 1000)   // leaping: 7 km off, then 20 km off, again and again
        any = FixTrust(&t, gLon, gLat, 60, 0, 37.0, 55.0 + (ms / 1000 % 2 ? km7 : -20000 / 110540.0), 97, ms) || any;
    Check(!any, "fix trust: far fixes leaping about - never trusted");
    Check(FixTrust(&t, gLon, gLat, 60, 0, 37.0, 55.0 + 30 / 110540.0, 60, 4 * kFixTrustMs), "fix trust: back near - trusted");
    // the last trusted one late (its tick counts: the time since it), the far track's clock started over by a near fix
    memset(&t, 0, sizeof(t));
    const DWORD g = 100000;
    Check(!FixTrust(&t, gLon, gLat, 0, g, 37.0, 55.0 + 100 / 110540.0, 0, g + 1000), "fix trust: 100 m in a second standing - far");
    memset(&t, 0, sizeof(t));
    Check(!FixTrust(&t, gLon, gLat, 36, g, 37.0, 55.0 + 300 / 110540.0, 36, g + 1000),
          "fix trust: 300 m a second after the last trusted at 36 km/h - far (the time since it, not its tick)");
    for (DWORD ms = 2000; ms < 6000; ms += 1000)   // 5 s of a far track
        FixTrust(&t, gLon, gLat, 0, g, 37.0, 55.0 + km7, 0, g + ms);
    Check(FixTrust(&t, gLon, gLat, 0, g, 37.0, 55.0, 0, g + 6000), "fix trust: near again - trusted");
    any = false;
    for (DWORD ms = 7000; ms < 7000 + kFixTrustMs - 1000; ms += 1000)
        any = FixTrust(&t, gLon, gLat, 0, g, 37.0, 55.0 + km7, 0, g + ms) || any;
    Check(!any, "fix trust: a far track after a near fix - its own kFixTrustMs from the start");
    // trusted by agreeing: the next far leap from there waits its own kFixTrustMs too
    memset(&t, 0, sizeof(t));
    for (DWORD ms = 1000; ms <= kFixTrustMs + 1000; ms += 1000)
        FixTrust(&t, gLon, gLat, 0, g, 37.0, 55.0 + km7, 0, g + ms);
    Check(!FixTrust(&t, 37.0, 55.0 + km7, 0, g + kFixTrustMs + 1000, 37.0, 55.0 - km7, 0, g + kFixTrustMs + 2000),
          "fix trust: after a far track was trusted, the next leap is far again");
    // far fixes 300 m apart every second at 36 km/h (45 m allowed): no agreeing track
    memset(&t, 0, sizeof(t));
    any = false;
    for (DWORD ms = 1000; ms < 3 * kFixTrustMs; ms += 1000)
        any = FixTrust(&t, gLon, gLat, 36, g, 37.0, 55.0 + km7 + (ms / 1000) * 300 / 110540.0, 36, g + ms) || any;
    Check(!any, "fix trust: far fixes 300 m apart each second - not a track, never trusted");
    // the tunnel on the route ahead (the user 2026-11-14: the dead reckoning only in tunnels): a straight road north
    // 995 m, "the tunnel" between 55.002 and 55.004 (221..442 m), sampled every 25 m
    double north[4] = { 37.0, 55.0, 37.0, 55.009 }, start[2] = { 37.0, 55.0 };
    double band[2] = { 55.002, 55.004 };
    double s = RouteStretch(north, 2, 0, start, 300, 5000, 25, 100, InBand, band);
    Check(fabs(s - 425) < 0.01, "stretch: the tunnel from 225 m, its last sample at 425 m (a gap of 100 m ends it)");
    double here[2] = { 54.9, 55.0005 };
    Check(fabs(RouteStretch(north, 2, 0, start, 300, 5000, 25, 100, InBand, here) - 50) < 0.01,
          "stretch: in the tunnel already at the start - to its last sample, 50 m");
    Check(RouteStretch(north, 2, 0, start, 200, 5000, 25, 100, InBand, band) == -1,
          "stretch: none within the first 200 m - none");
    double end[2] = { 55.008, 56 }, all[2] = { 54, 56 };
    s = RouteStretch(north, 2, 0, start, 1000, 5000, 25, 100, InBand, end);
    Check(s > 970 && s < 996, "stretch: a tunnel to the route's end - to its last point");
    Check(fabs(RouteStretch(north, 2, 0, start, 300, 500, 25, 100, InBand, all) - 500) < 0.01, "stretch: at most maxM");
}

// The route kept for the next start (the user 2026-11-14: closed with a route on - "Продолжить маршрут?")
static void ResumeChecks()
{
    const wchar_t* path = L"obj\\vtest\\route.txt";
    RoutePlan p, q;
    memset(&p, 0, sizeof(p));
    p.from.kind = PL_PLACE;   // (a planned start: the next start goes from the car)
    p.to.kind = PL_PLACE;
    wcscpy(p.to.name, L"Дом, Ленина 5");
    p.to.lon = 37.123456;
    p.to.lat = 55.654321;
    p.nvia = 2;
    p.via[0].kind = p.via[1].kind = PL_PLACE;
    wcscpy(p.via[0].name, L"Заправка");
    p.via[0].lon = 37.2;
    p.via[0].lat = 55.7;
    p.via[1].lon = 37.3;
    p.via[1].lat = 55.8;
    SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);   // (a mutant's run may have left it read-only)
    DeleteFileW(path);
    Check(!ResumeLoad(&q, path), "resume: no file - none");
    Check(ResumeSave(&p, path) && ResumeSave(&p, path) && ResumeLoad(&q, path) && q.to.kind == PL_PLACE &&
          !wcscmp(q.to.name, L"Дом, Ленина 5") && fabs(q.to.lon - 37.123456) < 1e-7 && fabs(q.to.lat - 55.654321) < 1e-7 &&
          q.nvia == 2 && !wcscmp(q.via[0].name, L"Заправка") && q.via[0].kind == PL_PLACE && fabs(q.via[1].lat - 55.8) < 1e-7 &&
          !q.via[1].name[0] && q.from.kind == PL_GPS, "resume: saved, read back - the stops in order, from the car");
    p.via[0].kind = PL_NONE;   // (an empty stop: left out)
    Check(ResumeSave(&p, path) && ResumeLoad(&q, path) && q.nvia == 1 && fabs(q.via[0].lat - 55.8) < 1e-7 &&
          !wcscmp(q.to.name, L"Дом, Ленина 5"), "resume: a stop not a place - left out, the rest as they were");
    p.nvia = 0;
    Check(ResumeSave(&p, path) && ResumeLoad(&q, path) && q.nvia == 0, "resume: no stops");
    p.to.kind = PL_NONE;
    Check(!ResumeSave(&p, path) && !ResumeLoad(&q, path), "resume: no destination - nothing kept");
    FILE* t = _wfopen(path, L"wb");
    fputs("via\t1\t2\tA\nvia\t1\t2\tB\nvia\t1\t2\tC\nvia\t1\t2\tD\nbad\t1\t2\tX\nto\t1\nto\t55.5\t37.5\t\xD0\x94\r\n", t);
    fclose(t);
    Check(ResumeLoad(&q, path) && q.nvia == kMaxVia && !wcscmp(q.via[2].name, L"C") && !wcscmp(q.to.name, L"Д") &&
          fabs(q.to.lon - 37.5) < 1e-9, "resume: three stops at most, the bad lines left out");
    ResumeDrop(path);
    Check(GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES && !ResumeLoad(&q, path), "resume: dropped - none");
}

// The images' cap by the device's memory (the user 2026-11-03: black squares in 3D at night - the near and the far
// ring's 61 tiles never fit 6 MB, the tiles pushed each other out; the unit has 275 MB free, Shturmann little)
static void CacheCapChecks()
{
    Check(CacheCapFor(96 * 1024) == 12 * 1024 * 1024 && CacheCapFor(275000) == 12 * 1024 * 1024,
          "cache cap: 96 MB free and more - 12 MB (the 3D view's rings and the traffic fit)");
    Check(CacheCapFor(96 * 1024 - 1) == 6 * 1024 * 1024 && CacheCapFor(0) == 6 * 1024 * 1024,
          "cache cap: less - 6 MB as before");
}

// The memory's cap (the user 2026-11-02: in 3D the traffic came again and again - the rings' tiles pushed it out)
static void CacheVictimChecks()
{
    CacheEntry e[4];
    memset(e, 0, sizeof(e));
    e[0].req.src = SRC_YANDEX;
    e[0].useTick = 1000;
    e[1].req.src = SRC_OSM;
    e[1].useTick = 5000;
    e[2].req.src = SRC_OSM;
    e[2].useTick = 4000;
    Check(CacheVictim(e, 3, -1, 6000) == 2, "cache: a base tile goes before the traffic used lately (older as it is)");
    Check(CacheVictim(e, 3, 2, 6000) == 1, "cache: never the one kept");
    Check(CacheVictim(e, 3, -1, 31000) == 0 && CacheVictim(e, 3, -1, 30999) == 2,
          "cache: the traffic not used for 30 s - by its age as any");
    e[1].useTick = 4000;
    Check(CacheVictim(e, 3, -1, 6000) == 1, "cache: used at the same time - the first");
    e[1].useTick = 5000;
    CacheEntry f[2];
    memset(f, 0, sizeof(f));
    f[0].req.src = SRC_OSM;
    f[0].useTick = 5000;
    f[1].req.src = SRC_2GIS;
    f[1].useTick = 1000;
    Check(CacheVictim(f, 2, -1, 6000) == 0, "cache: the first a base tile, an older traffic after it - the tile");
    e[1].req.src = SRC_2GIS;
    e[2].req.src = SRC_YANDEX;
    Check(CacheVictim(e, 3, -1, 6000) == 0 && CacheVictim(e, 3, 0, 6000) == 2,
          "cache: only the traffic used lately - the least recently used of it");
    Check(CacheVictim(e, 1, 0, 6000) == -1 && CacheVictim(e, 0, -1, 6000) == -1, "cache: nothing but the kept - none");
}

// The frame as TiltWarp made it before 2026-11-12 (a pixel each, every pixel through every ring's check): the pin of
// its faster walk (Shturmann 2026-11-12: the 3D frame 80-158 ms)
static unsigned short RefPixel(const RingView* rings, int n, int x, int y, unsigned short fog)
{
    for (int i = 0; i < n; i++) {
        const RingView& r = rings[i];
        if (x >= r.x0 && x < r.x1 && y >= r.y0 && y < r.y1)
            return r.top[((y >> r.shift) % r.size) * r.stride + (x >> r.shift) % r.size];
    }
    return fog;
}

static void RefWarp(const RingView* rings, int n, const Tilt& t, int w, int h, double vx, double vy, double angleDeg,
                    bool night, unsigned short* dst, int dstride)
{
    double a = angleDeg * M_PI / 180, ca = cos(a), sa = sin(a);
    int bx = (int)floor(vx), by = (int)floor(vy);
    for (int y = 0; y < h; y++) {
        double sy = y - h / 2.0, fy, k, fade;
        unsigned char c[3];
        TiltFog(t, sy, night, c);
        unsigned short fog = RGB565(c[0], c[1], c[2]);
        unsigned short* d = dst + y * dstride;
        if (!TiltRow(t, sy, &fy, &k, &fade)) {
            for (int x = 0; x < w; x++)
                d[x] = fog;
            continue;
        }
        double fx = -w / 2.0 * k;
        long ox = (long)floor((fx * ca - fy * sa + vx - bx) * 65536.0), oy = (long)floor((fx * sa + fy * ca + vy - by) * 65536.0);
        long dx = (long)(k * ca * 65536.0), dy = (long)(k * sa * 65536.0);
        int alpha = (int)(fade * 32 + 0.5);
        for (int x = 0; x < w; x++, ox += dx, oy += dy) {
            unsigned short p = RefPixel(rings, n, bx + (int)(ox >> 16), by + (int)(oy >> 16), fog);
            d[x] = alpha ? Blend565(p, fog, alpha) : p;
        }
    }
}

// Many views as the app's (the fog 900+ px ahead, 45-65 degrees): the faster walk gives the very same frame
static void TiltWarpSameChecks()
{
    static unsigned short nearBits[64 * 64], farBits[64 * 64], bigBits[256 * 256], got[120 * 240], ref[120 * 240];
    for (int i = 0; i < 64 * 64; i++) {
        nearBits[i] = (unsigned short)((i * 2654435761u) >> 17);
        farBits[i] = (unsigned short)(0x8000 | (i * 40503u));
    }
    for (int i = 0; i < 256 * 256; i++)
        bigBits[i] = (unsigned short)(0x4000 | ((i * 97u) & 0x3FFF));
    int bad = 0;
    for (int v = 0; v < 48; v++) {
        double vx = 1000.5 + v * 3.3, vy = 2000.25 - v * 1.7, angle = v * 37.5;
        RingView rings[2] = { { nearBits, 64, 64, 0, (int)vx - 20 - v % 5, (int)vy - 21, (int)vx + 22, (int)vy + 19 + v % 3 },
                              { farBits, 64, 64, 2, (int)vx - 120, (int)vy - 130, (int)vx + 125, (int)vy + 110 } };
        if (v % 4 == 3) {   // a near ring over a part of the rows - one side, the other past it
            RingView big = { bigBits, 256, 256, 0, (int)vx - 200, (int)vy - 150 + v, (int)vx + 10 - v % 7, (int)vy + 90 };
            rings[0] = big;
        }
        if (v % 4 == 1) {   // the first ring a coarser one over the rows, the fog's too (its loaded part wraps), to
            // one side of the car's column
            RingView coarse = { farBits, 64, 64, 2, (int)vx - 900 + v, (int)vy - 1900, (int)vx + 10 - v % 5, (int)vy + 1900 - v };
            rings[0] = coarse;
        }
        Tilt t;
        TiltMake(&t, 60 + v % 7, 60, 900 + v * 10, 45 + v % 3 * 10);
        if (v % 8 == 2) {   // a near fog: the ring of the view's zoom (no wrap twice) over the rows fading in it
            RingView fogged = { bigBits, 256, 256, 0, (int)vx - 127, (int)vy - 127, (int)vx + 128, (int)vy + 128 };
            rings[0] = fogged;
            TiltMake(&t, 30, 60, 100, 45 + v % 3 * 10);
        }
        int n = 1 + v % 2, w = 120 - v % 4, h = 240;
        TiltWarp(rings, n, t, w, h, vx, vy, angle, v % 3 == 0, got, w);
        RefWarp(rings, n, t, w, h, vx, vy, angle, v % 3 == 0, ref, w);
        for (int i = 0; i < w * h; i++)
            bad += got[i] != ref[i];
    }
    if (bad)
        printf("  tilt frame vs before: %d pixels differ\n", bad);
    Check(!bad, "tilt frame: the same frame as each pixel's own walk");
}

static void TiltWarpChecks()
{
    Check(Blend565(RGB565(0, 0, 0), RGB565(248, 252, 248), 0) == RGB565(0, 0, 0) &&
          Blend565(RGB565(0, 0, 0), RGB565(248, 252, 248), 32) == RGB565(248, 252, 248) &&
          Blend565(RGB565(0, 0, 0), RGB565(248, 252, 248), 16) == RGB565(120, 124, 120), "the 565 blend by 32nds");
    unsigned short ba = RGB565(200, 100, 40), bb = RGB565(40, 200, 160), bm = Blend565(ba, bb, 8);   // each channel its own
    Check((bm >> 11) == 25 + (5 - 25) * 8 / 32 && ((bm >> 5) & 63) == 25 + (50 - 25) * 8 / 32 &&
          (bm & 31) == 5 + (20 - 5) * 8 / 32, "the 565 blend: red, green, blue apart");
    static unsigned short nearBits[64 * 64], farBits[64 * 64], frame[60 * 40 + 1], up[60 * 40 + 1], sky[400 * 40];
    for (int i = 0; i < 64 * 64; i++) {
        nearBits[i] = (unsigned short)(i & 0x7FFF);
        farBits[i] = (unsigned short)(0x8000 | i);
    }
    const double vx = 1000.5, vy = 2000.5;
    RingView rings[2] = { { nearBits, 64, 64, 0, 980, 1980, 1021, 2021 }, { farBits, 64, 64, 2, 800, 1800, 1200, 2200 } };
    Tilt t;
    TiltMake(&t, 10, 10, 100, 60);   // the car 10 px below the centre, the fog 100 px ahead
    TiltWarp(rings, 2, t, 40, 60, vx, vy, 0, false, frame, 40);
    Check(frame[40 * 40 + 20] == RingPx(rings[0], vx, vy + 10) && frame[40 * 40 + 35] == RingPx(rings[0], vx + 15, vy + 10),
          "tilt frame: the car's row from the near ring, the map's own size");
    double fy, k, fade;
    int row = 0;
    for (int y = 0; y < 60 && !row; y++)   // the first row seen past the near ring (more than 20 px ahead)
        if (TiltRow(t, y - 30, &fy, &k, &fade) && fy < -20 && fade == 0)
            row = y;
    TiltRow(t, row - 30, &fy, &k, &fade);
    Check(row && frame[row * 40 + 20] == RingPx(rings[1], vx, vy + fy) &&
          frame[row * 40 + 30] == RingPx(rings[1], vx + 10 * k, vy + fy), "tilt frame: past the near ring the far one");
    unsigned char c[3];
    TiltFog(t, -30, false, c);
    Check(frame[20] == RGB565(c[0], c[1], c[2]) && frame[39] == RGB565(c[0], c[1], c[2]), "tilt frame: above the fog its colour");
    int fr = -1;
    for (int y = 0; y < 60 && fr < 0; y++)
        if (TiltRow(t, y - 30, &fy, &k, &fade) && fade > 0.2 && fade < 0.8)
            fr = y;
    TiltRow(t, fr - 30, &fy, &k, &fade);
    TiltFog(t, fr - 30, false, c);
    Check(fr >= 0 && frame[fr * 40 + 20] == Blend565(RingPx(rings[1], vx, vy + fy), RGB565(c[0], c[1], c[2]),
                                                     (int)(fade * 32 + 0.5)), "tilt frame: the fog fading in");
    TiltWarp(rings, 2, t, 40, 60, vx, vy, 90, true, frame, 40);   // course east: the screen's right is the south
    Check(frame[40 * 40 + 25] == RingPx(rings[0], vx - 10, vy + 5) && frame[20] == 0,
          "tilt frame: turned by the course; at night the fog black");
    RingView narrow = { nearBits, 64, 64, 0, 990, 1990, 1011, 2011 };   // only the near ring, loaded 10 px round
    TiltWarp(&narrow, 1, t, 40, 60, vx, vy, 0, false, frame, 40);
    TiltFog(t, 10, false, c);
    Check(frame[40 * 40 + 35] == RGB565(c[0], c[1], c[2]) && frame[40 * 40 + 25] == RingPx(narrow, vx + 5, vy + 10),
          "tilt frame: nothing loaded there - the fog's colour");
    frame[60 * 40] = up[60 * 40] = 0x1234;                              // a DIB's bottom-up rows: the same frame
    TiltWarp(rings, 2, t, 40, 60, vx, vy, 0, false, up + 59 * 40, -40);
    TiltWarp(rings, 2, t, 40, 60, vx, vy, 0, false, frame, 40);
    bool same = frame[60 * 40] == 0x1234 && up[60 * 40] == 0x1234;     // (and nothing past the rows written)
    for (int y = 0; y < 60; y++)
        same = same && !memcmp(up + (59 - y) * 40, frame + y * 40, 80);
    Check(same, "tilt frame: bottom-up rows too, each row its width only");
    RingView edge[2] = { { nearBits, 64, 64, 0, 990, 1990, 1011, 2010 }, { nearBits, 64, 64, 0, 990, 2010, 1011, 2030 } };
    TiltWarp(edge, 1, t, 40, 60, vx, vy, 0, false, frame, 40);          // the car's row at y 2010: the ring's end
    TiltFog(t, 10, false, c);
    unsigned short f10 = RGB565(c[0], c[1], c[2]);
    Check(frame[40 * 40 + 10] == f10 && frame[40 * 40 + 30] == f10 && frame[40 * 40 + 31] == f10,
          "tilt frame: a ring's last row and column not past it");
    TiltWarp(edge + 1, 1, t, 40, 60, vx, vy, 0, false, frame, 40);      // its first row 2010, its columns 990..1010
    Check(frame[40 * 40 + 10] == RingPx(edge[1], vx - 10, vy + 10) && frame[40 * 40 + 9] == f10 &&
          frame[40 * 40 + 30] == RingPx(edge[1], vx + 10, vy + 10) && frame[40 * 40 + 31] == f10,
          "tilt frame: a ring's first row and column in it, from x0 to x1 - 1");
    TiltWarp(rings, 2, t, 40, 60, vx, vy, 90, false, frame, 40);       // far, turned: the course exact
    TiltRow(t, row - 30, &fy, &k, &fade);
    Check(frame[row * 40 + 39] == RingPx(rings[1], vx - fy, vy + 19 * k), "tilt frame: far pixels turned exactly");
    static unsigned short wide[60 * 400];                               // a wide frame: the course exact 200 px aside
    RingView all = { farBits, 64, 64, 2, 0, 0, 4000, 4000 };
    TiltWarp(&all, 1, t, 400, 60, vx, vy, 90, false, wide, 400);
    Check(wide[row * 400 + 399] == RingPx(all, vx - fy, vy + 199 * k), "tilt frame: far pixels turned exactly, far aside");
    TiltWarp(rings, 2, t, 40, 400, vx, vy, 0, false, sky, 40);          // a tall frame: the sky's blue at its top
    Check(sky[0] == RGB565(170, 205, 238), "tilt frame: the sky's blue high up");
}

// The small zooms (the user 2026-10-30): a region's pack holds its region only - its z8 tile is empty round it; the
// cache's tile (OpenFreeMap: whole) first, else the overview pack's (the CIS whole), the region's pack's last; deeper
// than the overview the region's pack first, as before. tile: water in the top left quarter; houses: land there.
static void OverviewChecks(const unsigned char* tile, int tileLen, const unsigned char* houses, int housesLen)
{
    const unsigned short water = RGB565(168, 204, 226);
    Image im = { 0 };
    s_ovZ = 8;
    s_ovData = tile;
    s_ovLen = tileLen;
    MapRequest a = { SRC_OSM, 8, 1, 1 }, da = { SRC_OSM, VEC_ZBASE + 8, 1, 1 };
    s_packKey[0] = da;
    s_packData[0] = houses;
    s_packLen[0] = housesLen;
    s_nPack = 1;
    Check(VTileLocal(a, &im) && Px(im, 64, 64) == water, "overview: z8 - the overview's, not the region's");
    ImageFree(&im);
    MapRequest b = { SRC_OSM, 8, 2, 1 }, db = { SRC_OSM, VEC_ZBASE + 8, 2, 1 };
    CachePath(s_file, db);
    s_fileData = houses;
    s_fileLen = housesLen;
    Check(VTileLocal(b, &im) && Px(im, 64, 64) != water, "overview: the cache's tile before it");
    ImageFree(&im);
    s_file[0] = 0;
    MapRequest c = { SRC_OSM, 9, 3, 1 }, dc = { SRC_OSM, VEC_ZBASE + 9, 3, 1 };
    s_packKey[0] = dc;
    Check(VTileLocal(c, &im) && Px(im, 64, 64) != water, "overview: deeper than it - the region's pack");
    ImageFree(&im);
    s_ovZ = -1;
    MapRequest e = { SRC_OSM, 8, 4, 1 }, de = { SRC_OSM, VEC_ZBASE + 8, 4, 1 };
    s_packKey[0] = de;
    Check(VTileLocal(e, &im) && Px(im, 64, 64) != water, "overview: none - the region's pack as before");
    ImageFree(&im);
    s_ovZ = 8;
    MapRequest f = { SRC_OSM, 8, 5, 1 }, df = { SRC_OSM, VEC_ZBASE + 8, 5, 1 };
    s_packKey[0] = df;
    s_ovData = NULL;   // (the overview without this tile: outside its box)
    Check(VTileLocal(f, &im) && Px(im, 64, 64) != water, "overview: not in it - the region's pack");
    ImageFree(&im);
    s_ovZ = -1;
    s_nPack = 0;
    s_reads = 0;
}

// VTileLocal: a shown tile from the data at hand - the parsed tile without reading, the z14 one (the pack's, the cache's
// file), a pack's z15 read for its labels only (2026-11-11: its house numbers - no map there any more); none: false (to
// download). z14 data tile (40, 20): MakeTile (water in its top left quarter); its top left z15 child: the quarter's
// houses (no water) - a z16 tile drawn from the z14 one is water.
static void LocalChecks(const unsigned char* tile, int tileLen, const unsigned char* houses, int housesLen)
{
    const unsigned short water = RGB565(168, 204, 226), land = RGB565(243, 240, 235);
    MapRequest d = { SRC_OSM, VEC_ZBASE + 14, 40, 20 }, p = { SRC_OSM, VEC_ZBASE + 15, 80, 40 };
    MapRequest r16 = { SRC_OSM, 16, 160, 80 }, r16b = { SRC_OSM, 16, 161, 81 }, r14 = { SRC_OSM, 14, 40, 20 };
    Image im = { 0 };
    Check(!VTileLocal(r14, &im) && !im.bmp && s_reads == 0, "local: no data - nothing drawn, nothing read");
    CachePath(s_file, d);
    s_fileData = tile;
    s_fileLen = tileLen;
    Check(VTileLocal(r14, &im) && s_reads == 1 && Px(im, 64, 64) == water, "local: the cache's file");
    ImageFree(&im);
    Check(VTileLocal(r16, &im) && s_reads == 1 && Px(im, 128, 128) == water,
          "local: z16 from the parsed z14 tile, nothing read again");
    ImageFree(&im);
    s_packKey[0] = p;
    s_packData[0] = houses;
    s_packLen[0] = housesLen;
    s_nPack = 1;
    Check(VTileLocal(r16, &im) && s_reads == 2 && Px(im, 128, 128) == water,
          "local: z16 drawn from the z14 tile, the pack's z15 read (for its labels)");
    ImageFree(&im);
    Check(VTileLocal(r16b, &im) && s_reads == 2 && Px(im, 128, 128) == water && land != water,
          "local: the z15 tile parsed once, nothing read again");
    ImageFree(&im);
    s_file[0] = 0;
    s_packKey[1] = d;
    s_packData[1] = tile;
    s_packLen[1] = tileLen;
    s_nPack = 2;
    MapRequest r15 = { SRC_OSM, 15, 81, 41 };
    Check(VTileLocal(r15, &im) && Px(im, 128, 128) != water, "local: z15 with no pack z15 tile - the z14 one");
    ImageFree(&im);
    // a pack's tile not a vector tile (the user's card 2026-10-29: blobs 512 bytes off - a layer's middle first):
    // as none, the z14 one drawn
    static const unsigned char broken[] = { 0x82, 0xD0, 0xBE, 0xD0, 0xB2, 0x22, 0x21, 0x0A, 0x1F, 0xD0 };
    MapRequest pb = { SRC_OSM, VEC_ZBASE + 15, 82, 40 }, db = { SRC_OSM, VEC_ZBASE + 14, 41, 20 };
    s_packKey[0] = pb;
    s_packData[0] = broken;
    s_packLen[0] = sizeof(broken);
    s_packKey[1] = db;
    MapRequest r16c = { SRC_OSM, 16, 164, 80 };
    Check(VTileLocal(r16c, &im) && Px(im, 128, 128) == water, "local: a broken pack tile - the z14 one instead");
    ImageFree(&im);
    s_packData[1] = broken;
    s_packLen[1] = sizeof(broken);
    MapRequest r14b = { SRC_OSM, 14, 42, 20 }, db2 = { SRC_OSM, VEC_ZBASE + 14, 42, 20 };
    s_packKey[1] = db2;
    Check(!VTileLocal(r14b, &im) && !im.bmp, "local: only a broken tile - none (to download)");
    s_nPack = 0;
    s_reads = 0;
    OverviewChecks(tile, tileLen, houses, housesLen);
}

// MagnetSnap's line: 1 km north along lon 37, then 1 km east (lat 55)
static const double kM = 1000 / 110540.0, kMagE = 1000 / (111320 * 0.573576436);
static const double kMagLine[6] = { 37.0, 55.0, 37.0, 55.0 + kM, 37.0 + kMagE, 55.0 + kM };

static bool Mag(double eastM, double northM, double kmh, double course, bool was, double* lon, double* lat, double* c)
{
    *lon = 37.0 + eastM / (111320 * 0.573576436);
    *lat = 55.0 + northM / 110540.0;
    *c = course;
    return MagnetSnap(kMagLine, 3, 0, lon, lat, kmh, c, was);
}

static double s_magLong[2 * 300];   // north, 10 m a segment

static bool MagAt(int np, int seg, double index, double kmh, double* lat)
{
    double lon = 37.0, c = 0;
    *lat = 55.0 + index * 10 / 110540.0;
    return MagnetSnap(s_magLong, np, seg, &lon, lat, kmh, &c, false);
}

static double LongLat(int i)
{
    return 55.0 + i * 10 / 110540.0;
}

static void TestMagnetEdges()
{
    double lon, lat, c;
    Check(Mag(19.8, 500, 60, 0, false, &lon, &lat, &c), "magnet: 19.8 m - still caught");
    Check(Mag(10, 500, 10, 180, false, &lon, &lat, &c), "magnet: exactly 10 km/h - the course still not counted");
    Check(!Mag(10, 500, 10.5, 180, false, &lon, &lat, &c), "magnet: above 10 km/h - counted");
    Check(Mag(10, 500, 60, 60, false, &lon, &lat, &c), "magnet: 60 degrees right - its way");
    Check(Mag(10, 500, 60, 300, false, &lon, &lat, &c), "magnet: 60 degrees left - its way");
    Check(!Mag(10, 500, 60, 60.5, false, &lon, &lat, &c), "magnet: over 60 right - not");
    Check(!Mag(10, 500, 60, 299.5, false, &lon, &lat, &c), "magnet: over 60 left - not");
    // going west: the course stays in 0..360
    const double west[4] = { 37.01, 55.0, 37.0, 55.0 };
    lon = 37.005, lat = 55.0, c = 270;
    Check(MagnetSnap(west, 2, 0, &lon, &lat, 60, &c, false) && fabs(c - 270) < 1e-6, "magnet: west - 270");
    // a short piece counts, a piece of no length does not
    const double piece[8] = { 37.0, 55.0, 37.0, 55.0, 37.0, 55.0 + 0.5 / 110540.0, 37.0, 55.0 + 0.5 / 110540.0 };
    lon = 37.0, lat = 55.0 + 0.2 / 110540.0, c = 0;
    Check(MagnetSnap(piece, 4, 0, &lon, &lat, 5, &c, false) && fabs(lat - (55.0 + 0.2 / 110540.0)) < 1e-9 && fabs(c) < 1e-6,
          "magnet: half a metre's piece - on it, its course");
    // past the line's end: its end, not the line going on
    double e;
    Check(Mag(-1000 + 1000, 1010, 5, 0, false, &lon, &e, &c), "magnet: past the corner, near its line");
    const double two[4] = { 37.0, 55.0, 37.0, 55.0 + kM };
    lon = 37.0, lat = 55.0 + kM + 10 / 110540.0, c = 0;
    Check(MagnetSnap(two, 2, 0, &lon, &lat, 5, &c, false) && fabs(lat - (55.0 + kM)) < 1e-7, "magnet: past the end - the end");
    // the points after np are not the line's
    const double more[8] = { 37.0, 55.0, 37.0, 55.0 + kM, 40.0, 55.0, 37.5, 55.5 };
    lon = 37.5, lat = 55.5, c = 0;
    Check(!MagnetSnap(more, 2, 0, &lon, &lat, 5, &c, false), "magnet: only np points");
    // the window: 10 segments back, 200 ahead of the car's
    for (int i = 0; i < 300; i++) {
        s_magLong[i * 2] = 37.0;
        s_magLong[i * 2 + 1] = LongLat(i);
    }
    Check(MagAt(300, 0, 201, 5, &lat) && fabs(lat - LongLat(200)) < 1e-7, "magnet: 200 segments ahead at most");
    Check(MagAt(300, 20, 9, 5, &lat) && fabs(lat - LongLat(10)) < 1e-7, "magnet: 10 segments back at most");
    Check(MagAt(300, 5, 2, 5, &lat) && fabs(lat - LongLat(2)) < 1e-7, "magnet: near the start - from its first segment");
    Check(MagAt(150, 0, 148.5, 5, &lat) && fabs(lat - LongLat(148) - 0.5 * 10 / 110540.0) < 1e-7, "magnet: to the last segment");
    Check(MagAt(150, 0, 149.5, 5, &lat) && fabs(lat - LongLat(149)) < 1e-7, "magnet: not past np");
}

static void TestMagnet()
{
    double lon, lat, c;
    Check(Mag(20, 500, 60, 0, false, &lon, &lat, &c) && fabs(lon - 37.0) < 1e-7 && fabs(lat - (55.0 + 500 / 110540.0)) < 1e-7 &&
          fabs(c) < 1e-6, "magnet: 20 m beside the line, going its way - on the line, its course");
    Check(Mag(20, 500, 60, 355, false, &lon, &lat, &c), "magnet: the course's difference over north counts the short way");
    Check(!Mag(31, 500, 60, 0, false, &lon, &lat, &c) && fabs(lon - (37.0 + 31 / (111320 * 0.573576436))) < 1e-9 && c == 0,
          "magnet: more than 30 m off - the fix untouched");
    Check(!Mag(21, 500, 60, 0, false, &lon, &lat, &c), "magnet: more than 20 m off - not caught");
    Check(Mag(29, 500, 60, 0, true, &lon, &lat, &c), "magnet: on the line it holds to 30 m");
    Check(!Mag(31, 500, 60, 0, true, &lon, &lat, &c), "magnet: over 30 m it lets go");
    Check(Mag(12, 500, 8, 0, false, &lon, &lat, &c) && !Mag(13, 500, 8, 0, false, &lon, &lat, &c),
          "magnet: slow (a fuel station, a car park) - caught within 12 m only");
    Check(Mag(15, 500, 8, 0, true, &lon, &lat, &c) && !Mag(16, 500, 8, 0, true, &lon, &lat, &c),
          "magnet: slow - held to 15 m");
    Check(MagnetReach(false, 60) == 20 && MagnetReach(true, 60) == 30 && MagnetReach(false, 10) == 12 &&
          MagnetReach(true, 10) == 15, "magnet: the reach (HU 2026-11-24: a fuel station 100 m off stayed on the road)");
    Check(MagnetReach(false, 10.5) == 20, "magnet: above 10 km/h - moving");
    Check(!Mag(10, 500, 60, 90, false, &lon, &lat, &c) && c == 90, "magnet: across the line - a side road, not snapped");
    Check(!Mag(10, 500, 60, 180, false, &lon, &lat, &c), "magnet: against the line");
    Check(Mag(10, 500, 8, 180, false, &lon, &lat, &c) && fabs(c) < 1e-6, "magnet: slow - the course means nothing, snapped");
    Check(Mag(500, 1010, 60, 90, false, &lon, &lat, &c) && fabs(c - 90) < 0.5 && fabs(lat - (55.0 + kM)) < 1e-6,
          "magnet: the second segment found, its course");
    Check(Mag(-5, -8, 8, 0, false, &lon, &lat, &c) && fabs(lat - 55.0) < 1e-7 && fabs(lon - 37.0) < 1e-7,
          "magnet: before the line's start - its first point");
    lon = 37.0, lat = 55.0, c = 7;
    Check(!MagnetSnap(kMagLine, 1, 0, &lon, &lat, 60, &c, false) && c == 7, "magnet: no segment - nothing");
    lon = 37.0 + 500 / (111320 * 0.573576436), lat = 55.0 + kM + 10 / 110540.0, c = 90;
    Check(MagnetSnap(kMagLine, 3, 1, &lon, &lat, 60, &c, false) && fabs(lat - (55.0 + kM)) < 1e-6, "magnet: from the car's segment");
    TestMagnetEdges();
}

static void TestRgb565To32()
{
    unsigned short s[5] = { 0xFFFF, 0x0000, 0xF800, 0x07E0, 0x001F };
    unsigned long d[6] = { 1, 1, 1, 1, 1, 0xABCDEF };
    Rgb565To32(s, d, 5);
    Check(d[0] == 0xFFFFFF, "565 -> 32: white stays white");
    Check(d[1] == 0x000000, "565 -> 32: black");
    Check(d[2] == 0xFF0000, "565 -> 32: red 31 -> 255");
    Check(d[3] == 0x00FF00, "565 -> 32: green 63 -> 255");
    Check(d[4] == 0x0000FF, "565 -> 32: blue 31 -> 255");
    Check(d[5] == 0xABCDEF, "565 -> 32: only n pixels written");
    unsigned short m = (unsigned short)(16 << 11 | 32 << 5 | 1);   // the middle and one step
    Rgb565To32(&m, d, 1);
    Check(d[0] == ((16 << 3 | 16 >> 2) << 16 | (32 << 2 | 32 >> 4) << 8 | (1 << 3 | 1 >> 2)),
          "565 -> 32: each channel's top bits below it (16 -> 132, 32 -> 130, 1 -> 8)");
    unsigned short g = (unsigned short)(0x15 << 11 | 0x2A << 5 | 0x0A);
    Rgb565To32(&g, d, 1);
    Check(d[0] == 0xADAA52, "565 -> 32: the channels not mixed");
}

// The car's own way (the user 2026-12-10, after Yandex Compass's article: "on the full CAN - the exact distance; GPS
// jammed or spoofed - a leap of kilometres while driving is not trusted till it comes back")
static void TestCarWay()
{
    CarWay w;
    memset(&w, 0, sizeof(w));
    CarWayFeed(&w, 36, 0, 1000);
    Check(!w.on, "car way: no speed ever - off");
    CarWayFeed(&w, 36, 1000, 1000);
    Check(w.on && w.gen == 1 && w.m == 0, "car way: the first speed - on, a new way at 0");
    CarWayFeed(&w, 36, 2000, 2000);
    Check(fabs(w.m - 10) < 1e-9, "car way: 36 km/h for a second - 10 m");
    CarWayFeed(&w, 72, 3000, 3000);
    Check(fabs(w.m - 25) < 1e-9, "car way: 36 -> 72 km/h - their mean, 15 m");
    CarWay then = w;
    CarWayFeed(&w, 72, 3000, 6000);
    Check(w.on && fabs(w.m - 85) < 1e-9, "car way: the speed 3000 ms old - still fresh");
    double m = 0;
    Check(CarWaySince(w, then, &m) && fabs(m - 60) < 1e-9, "car way since: the metres between");
    CarWayFeed(&w, 72, 3000, 6001);
    Check(!w.on && !CarWaySince(w, then, &m), "car way: the speed older than kCarFreshMs - off, none since");
    CarWayFeed(&w, 72, 7000, 7000);
    Check(w.on && w.gen == 2 && fabs(w.m - 85) < 1e-9, "car way: fresh again - a new way, the metres kept");
    Check(!CarWaySince(w, then, &m), "car way since: across a gap - not known");
    then = w;
    CarWayFeed(&w, 72, 11001, 11001);
    Check(w.on && w.gen == 3 && fabs(w.m - 85) < 1e-9, "car way: not fed for more than kCarFreshMs - a new way");
    CarWay off;
    memset(&off, 0, sizeof(off));
    Check(!CarWaySince(off, off, &m), "car way since: never on - not known");

    // the car's metres against GPS's (the article's comments: speedometers show 5-10 % more on purpose; tyres too)
    CarScale sc;
    memset(&sc, 0, sizeof(sc));
    Check(CarScaleK(&sc) == 1, "car scale: none yet - 1");
    for (int i = 0; i < 99; i++)
        CarScaleAdd(&sc, 9.5, 10);
    Check(CarScaleK(&sc) == 1, "car scale: under kCarScaleM of the car's - not yet");
    CarScaleAdd(&sc, 9.5, 10);
    Check(fabs(CarScaleK(&sc) - (0.7 + 0.3 * 0.95)) < 1e-9, "car scale: 1000 m - GPS's share, eased");
    double k = CarScaleK(&sc);
    CarScaleAdd(&sc, 40, 4.9);
    CarScaleAdd(&sc, 2000, 100.1);
    for (int i = 0; i < 10; i++)
        CarScaleAdd(&sc, 130, 100);
    Check(CarScaleK(&sc) == k, "car scale: steps under 5 m or over 100 m not taken; GPS 30 % more - thrown away");
    for (int i = 0; i < 10; i++)
        CarScaleAdd(&sc, 105, 100);
    Check(fabs(CarScaleK(&sc) - (0.7 * k + 0.3 * 1.05)) < 1e-9, "car scale: after a thrown stretch - counted anew");
    memset(&sc, 0, sizeof(sc));
    for (int i = 0; i < 10; i++)
        CarScaleAdd(&sc, 115, 100);
    Check(CarScaleK(&sc) > 1, "car scale: 15 % more - still taken");
    memset(&sc, 0, sizeof(sc));
    for (int i = 0; i < 10; i++)
        CarScaleAdd(&sc, 85, 100);
    Check(CarScaleK(&sc) < 1, "car scale: 15 % less - still taken");
    memset(&sc, 0, sizeof(sc));
    for (int i = 0; i < 200; i++)
        CarScaleAdd(&sc, 5.25, 5);
    Check(fabs(CarScaleK(&sc) - (0.7 + 0.3 * 1.05)) < 1e-9, "car scale: steps of 5 m taken");

    // the fix against the way the car could have gone since the last trusted one: kCarSlack x it + kCarNoiseM
    FixTrack t;
    memset(&t, 0, sizeof(t));
    const double M = 1 / 110540.0;
    double c = 0;
    Check(FixTrustCar(&t, 37.0, 55.0, 100, 37.0, 55.0 + 164.9 * M, 0), "fix trust car: within the car's way - trusted");
    Check(!FixTrustCar(&t, 37.0, 55.0, 100, 37.0, 55.0 + 165.1 * M, 0), "fix trust car: past it - not");
    Check(!FixTrustCar(&t, 37.0, 55.0, 0, 37.0, 55.0 + 51 * M, 0), "fix trust car: standing - 50 m of noise");
    // spoofed: a place 7 km off standing still while the car drives 10 m a second - never, however long
    memset(&t, 0, sizeof(t));
    bool any = false;
    for (int s = 1; s <= 1200; s++)
        any = FixTrustCar(&t, 37.0, 55.0, 10.0 * s, 37.0, 55.0 + 7000 * M, 10.0 * s) || any;
    Check(!any, "fix trust car: a standing far place while driving - never trusted (though within the way at last)");
    // back: within the way and going with the car for kCarBackM
    any = false;
    for (c = 0; c < kCarBackM; c += 10)
        any = FixTrustCar(&t, 37.0, 55.0, 12010 + c, 37.0, 55.0 + (9000 + c) * M, 12010 + c) || any;
    Check(!any, "fix trust car: back within the way - not before kCarBackM going with the car");
    Check(FixTrustCar(&t, 37.0, 55.0, 12010 + c, 37.0, 55.0 + (9000 + c) * M, 12010 + c), "fix trust car: back - trusted");
    Check(!t.on, "fix trust car: back - the far track over");
    Check(FixTrustCar(&t, 37.0, 55.0, 0, 37.0, 55.0, 0), "fix trust car: then near - at once again");
    // the far fixes going the car's way (the last trusted one wrong): trusted after kCarTrustM of it, not before
    memset(&t, 0, sizeof(t));
    any = false;
    for (c = 0; c < kCarTrustM; c += 10)
        any = FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + (20000 + c) * M, 1000 + c) || any;
    Check(!any, "fix trust car: a far track going the car's way - not before kCarTrustM");
    Check(FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + (20000 + c) * M, 1000 + c), "fix trust car: at kCarTrustM - trusted");
    // a far track leaping: starts over
    memset(&t, 0, sizeof(t));
    for (c = 0; c < kCarTrustM - 100; c += 10)
        FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + (20000 + c) * M, 1000 + c);
    FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + 30000 * M, 1000 + c);
    any = false;
    for (c += 10; c < 2 * kCarTrustM - 200; c += 10)
        any = FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + (30000 + c) * M, 1000 + c) || any;
    Check(!any, "fix trust car: a leap in the far track - its kCarTrustM from there");
    // the far track's path within kCarSlack of the car's way and kCarNoiseM
    memset(&t, 0, sizeof(t));
    FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + 20000 * M, 0);
    FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + 21199 * M, 1000);
    Check(t.path > 1100, "fix trust car: 1199 m for the car's 1000 - kept");
    FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + 22400 * M, 2000);
    Check(t.path == 0, "fix trust car: 2400 m for the car's 2000 - over 15 % and 50 m, started over");
    const double Mm = M * 1000 / FixDist(37.0, 55.0, 37.0, 55.0 + 1000 * M);   // (exact metres north)
    memset(&t, 0, sizeof(t));
    FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + 20000 * Mm, 0);
    FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + 21199.9 * Mm, 1000);
    Check(t.path > 1100, "fix trust car: 199.9 m over the car's 1000 - kept (150 + 50)");
    FixTrustCar(&t, 37.0, 55.0, 50, 37.0, 55.0 + 22350.5 * Mm, 2000);
    Check(t.path == 0, "fix trust car: 350.5 m over the car's 2000 - started over (300 + 50)");
    Check(fabs(FixDist(37.0, 55.0, 37.0, 55.0 + 1000 * M) - 1000) < 5, "fix dist: 1 km north");
    Check(kCarTrustM == 3000 && kCarBackM == 200 && kCarFreshMs == 3000 && kCarScaleM == 1000, "car way: the limits");
}

// The name drawn in the interface's language (VTileNameLang; the user 2026-12-13): a z10 city of a tile with these
// names (keys[0] "class") in that language, drawn at data tile column col, equals one named want (column col + 8: out
// of the first view; as its name:ru and name:en: drawn as it is).
static bool NameDrawn(const char* lang, const char* const* keys, const char* const* vals, int n, const char* want,
                      int col)
{
    static const char* kPlain[] = { "class", "name:ru", "name:en" };
    const char* plain[] = { "city", want, want };
    VTileNameLang(lang);
    RECT whole = { 0, 0, 800, 480 };
    Frame f[2];
    for (int k = 0; k < 2; k++) {
        Open(f[k]);
        Pbw tile = { { 0 }, 0 };
        Keyed l;
        BeginKeys(l, "place", k ? kPlain : keys, k ? 3 : n);
        unsigned int g[3];
        Point(g, 128, 128);
        AddVals(l, k ? plain : vals, 1, g, 3);
        Bytes(tile, 3, l.w.b, l.w.n);
        int x = col + k * 8;
        MapRequest q = { SRC_OSM, 10, x, 300 };
        Image ti = { 0 };
        VTileRender(q, tile.b, tile.n, &ti);
        ImageFree(&ti);
        VLabelsDraw(f[k].dc, whole, 400, 240, x * 256.0 + 128, 300 * 256.0 + 128, 0, 10, NULL, 0);
        GdiFlush();
    }
    bool same = Count(f[0], 360, 228, 440, 252, RGB565(255, 255, 255)) > 10 &&
                !memcmp(f[0].bits, f[1].bits, 800 * 480 * 2);
    Close(f[0]);
    Close(f[1]);
    return same;
}

static void NameChecks()
{
    static const char* kAll[] = { "class", "name", "name:ru", "name:en", "name:latin" };
    static const char* kAllV[] = { "city", "Lokal", "Ruski", "Engl", "Latn" };
    static const char* kNoRu[] = { "city", "Lokal", NULL, "Engl", "Latn" };
    static const char* kNoEn[] = { "city", "Lokal", "Ruski", NULL, "Latn" };
    static const char* kLocal[] = { "city", "Lokal", "Ruski", NULL, NULL };
    Check(NameDrawn("", kAll, kAllV, 5, "Ruski", 600), "names, Russian: name:ru");
    static const char* kGe[] = { "city", "\xE1\x83\x97\xE1\x83\x91\xE1\x83\x98", NULL, NULL, NULL };   // (თბი)
    static const char* kJpEn[] = { "city", "\xE6\x9D\xB1\xE4\xBA\xAC", NULL, "Osaka", NULL };   // (東京)
    static const char* kJpLatn[] = { "city", "\xE6\x9D\xB1\xE4\xBA\xAC", NULL, NULL, "Osaka" };
    static const char* kJp[] = { "city", "\xE6\x9D\xB1\xE4\xBA\xAC", NULL, NULL, NULL };
    Check(NameDrawn("", kAll, kNoRu, 5, "\xD0\x9B\xD0\xBE\xD0\xBA\xD0\xB0\xD0\xBB", 620),
          "names, Russian: no name:ru - the local one in Russian letters (Локал), not en / latin");
    Check(NameDrawn("ru", kAll, kAllV, 5, "Ruski", 640), "names, \"ru\" as Russian");
    Check(NameDrawn("en", kAll, kAllV, 5, "Engl", 660), "names, English: name:en");
    Check(NameDrawn("en", kAll, kNoEn, 5, "Latn", 680), "names, English: no name:en - name:latin");
    Check(NameDrawn("en", kAll, kLocal, 5, "Lokal", 700), "names, English: neither - the local one, not name:ru");
    Check(NameDrawn("en", kAll, kAllV, 5, "Engl", 600), "names, the language changed: the tile named anew");
    Check(NameDrawn("", kAll, kAllV, 5, "Ruski", 660), "names, back to Russian: the tile named anew");
    Check(NameDrawn("", kAll, kGe, 5, "\xD0\xA2\xD0\xB1\xD0\xB8", 720), "names, Russian: Georgian in Russian letters");
    Check(NameDrawn("", kAll, kJpEn, 5, "\xD0\x9E\xD1\x81\xD0\xB0\xD0\xBA\xD0\xB0", 740),
          "names, Russian: no table for the script - name:en in Russian letters");
    Check(NameDrawn("", kAll, kJpLatn, 5, "\xD0\x9E\xD1\x81\xD0\xB0\xD0\xBA\xD0\xB0", 760),
          "names, Russian: no table for the script - name:latin in Russian letters");
    Check(NameDrawn("", kAll, kJp, 5, "\xE6\x9D\xB1\xE4\xBA\xAC", 780), "names, Russian: neither - the local one");
    Check(NameDrawn("en", kAll, kGe, 5, "\xE1\x83\x97\xE1\x83\x91\xE1\x83\x98", 800),
          "names, English: Georgian as it is");
}

int main()
{
    TestRgb565To32();
    TestCarWay();
    TestMagnet();
    VTileInit();
    TiltChecks();
    unsigned char data[4096];
    int len = MakeTile(data);
    static unsigned char quarter[4096];
    LocalChecks(data, len, quarter, MakeHouses(quarter));
    const unsigned short water = RGB565(168, 204, 226), road = RGB565(255, 228, 176), land = RGB565(243, 240, 235);

    // z14: the data tile itself
    MapRequest r = { SRC_OSM, 14, 9907, 5118 };
    Image im = { 0 };
    Check(VTileRender(r, data, len, &im), "z14 drawn");
    Check(Px(im, 64, 64) == water, "z14: water in the top left quarter");
    Check(Px(im, 200, 40) == land, "z14: land elsewhere");
    Check(Px(im, 128, 192) == road, "z14: the road across at 3/4");
    ImageFree(&im);

    // z15: the quarters of it, larger
    MapRequest tl = { SRC_OSM, 15, 9907 * 2, 5118 * 2 }, br = { SRC_OSM, 15, 9907 * 2 + 1, 5118 * 2 + 1 };
    Check(VTileRender(tl, data, len, &im) && Px(im, 250, 250) == water, "z15 top left: all water");
    ImageFree(&im);
    Check(VTileRender(br, data, len, &im) && Px(im, 10, 128) == road && Px(im, 10, 60) == land,
          "z15 bottom right: the road at its middle");
    ImageFree(&im);

    // night: its own palette
    g_cfg.night = 1;
    Check(VTileRender(r, data, len, &im) && Px(im, 64, 64) == RGB565(13, 34, 50), "night: dark water");
    ImageFree(&im);
    g_cfg.night = 0;

    // the town's name over the frame: the view's centre on the tile's centre, north up
    Image frame = { 0 };
    unsigned short* bits = ImageCreate(800, 480, &frame);
    for (int i = 0; i < 800 * 480; i++)
        bits[i] = 0;
    HDC dc = CreateCompatibleDC(NULL);
    HGDIOBJ old = SelectObject(dc, frame.bmp);
    RECT mr = { 0, 0, 800, 480 };
    VLabelsDraw(dc, mr, 400, 240, 9907 * 256.0 + 128, 5118 * 256.0 + 128, 0, 14, NULL, 0);
    GdiFlush();
    int lit = 0;   // the name's halo (white) around the point: the screen's (336, 336)
    for (int y = 320; y < 352; y++)
        for (int x = 300; x < 372; x++)
            lit += bits[(479 - y) * 800 + x] == RGB565(255, 255, 255);
    Check(lit > 20, "the town's name at its point");
    int stray = 0;
    for (int y = 0; y < 200; y++)
        for (int x = 0; x < 800; x++)
            stray += bits[(479 - y) * 800 + x] != 0;
    Check(stray == 0, "nothing else drawn");
    SelectObject(dc, old);
    DeleteDC(dc);
    ImageFree(&frame);

    // the town's tile: every kind of area and road in the day palette
    static unsigned char city[8192], city2[8192];
    int clen = MakeCity(city, true), clen2 = MakeCity(city2, false);
    MapRequest c = { SRC_OSM, 14, 9000, 5000 };
    Check(VTileRender(c, city, clen, &im), "town z14 drawn");
    Check(Px(im, 48, 48) == land, "z14: no buildings yet");
    Check(Px(im, 160, 48) == RGB565(206, 232, 196), "z14: the park");
    Check(Px(im, 224, 48) == land, "z14: the wood not drawn (the user 2026-10-28: no greenery, Skoda Flow's map)");
    Check(Px(im, 32, 112) == RGB565(236, 232, 226), "z14: the residential area");
    Check(Px(im, 96, 112) == RGB565(234, 228, 232), "z14: the shops' area");
    Check(Px(im, 160, 112) == land, "z14: the grass not drawn");
    Check(Px(im, 224, 112) == land, "z14: farmland not drawn");
    Check(Px(im, 96, 48) == land, "z14: farmland's landcover not drawn");
    Check(Px(im, 128, 144) == RGB565(255, 206, 150), "z14: the trunk road");
    Check(Px(im, 128, 164) == RGB565(255, 247, 214), "z14: the tertiary road");
    Check(Px(im, 128, 184) == RGB565(255, 255, 255), "z14: the minor road");
    int casing = 0;
    for (int y = 176; y < 192; y++)
        casing += Px(im, 128, y) == RGB565(214, 208, 200);
    Check(casing >= 2, "z14: the minor road's casing");
    Check(Px(im, 128, 204) == RGB565(184, 180, 174), "z14: the railway");
    Check(Px(im, 128, 220) == water, "z14: the river");
    Check(Px(im, 128, 236) == land, "z14: no service roads yet");
    Check(Px(im, 128, 250) == land, "z14: the ferry not drawn");
    ImageFree(&im);
    MapRequest ctl = { SRC_OSM, 15, 18000, 10000 }, cbl = { SRC_OSM, 15, 18000, 10001 };
    Check(VTileRender(ctl, NULL, 0, &im) && Px(im, 96, 96) == RGB565(224, 217, 208), "z15: the building");
    ImageFree(&im);
    Check(VTileRender(cbl, NULL, 0, &im) && Px(im, 128, 216) == RGB565(255, 255, 255), "z15: the service road");
    ImageFree(&im);

    // the detail (the user 2026-10-30: as Shturmann, less on a slow device): medium - no casings, buildings from z16;
    // fast - the main roads, water, rails only (the minor streets from z15)
    VTileSetDetail(1);
    Check(VTileDetail() == 1, "detail: set medium");
    Check(VTileRender(c, NULL, 0, &im) && Px(im, 128, 184) == RGB565(255, 255, 255), "medium: the minor road");
    casing = 0;
    for (int y = 176; y < 192; y++)
        casing += Px(im, 128, y) == RGB565(214, 208, 200);
    Check(casing == 0, "medium: no casings");
    ImageFree(&im);
    Check(VTileRender(ctl, NULL, 0, &im) && Px(im, 96, 96) == land, "medium: z15 - no buildings yet");
    ImageFree(&im);
    VTileSetDetail(2);
    Check(VTileRender(c, NULL, 0, &im) && Px(im, 128, 184) == land && Px(im, 32, 112) == land &&
          Px(im, 128, 164) == RGB565(255, 247, 214) && Px(im, 128, 204) == RGB565(184, 180, 174) &&
          Px(im, 128, 220) == water, "fast: z14 - no minor road, no residential area; the tertiary, rails, river");
    ImageFree(&im);
    Check(VTileRender(cbl, NULL, 0, &im) && Px(im, 128, 216) != RGB565(255, 255, 255), "fast: z15 - no service road");
    ImageFree(&im);
    // a draft (the user 2026-10-30, as Shturmann: the fast style at once, the chosen one when idle): drawn as fast
    // whatever the detail, the detail kept, not timed for auto
    VTileSetDetail(0);
    Check(VTileRenderFrom(c, VTileData(c), NULL, 0, &im, true) && Px(im, 128, 184) == land && Px(im, 32, 112) == land,
          "draft: as fast - no minor road, no residential area");
    ImageFree(&im);
    Check(VTileDetail() == 0, "draft: the detail kept");
    Check(VTileRender(c, NULL, 0, &im) && Px(im, 128, 184) == RGB565(255, 255, 255), "draft: the next one full again");
    ImageFree(&im);
    VTileAutoReset();
    VTileSetDetail(-1);
    for (int i = 0; i < 12; i++) {
        VTileRenderFrom(cbl, VTileData(cbl), NULL, 0, &im, true);
        ImageFree(&im);
    }
    Check(VTileDetail() == 1, "draft: not timed for auto");
    VTileAutoReset();
    VTileSetDetail(2);
    // auto: the tiles' time decides (full under 80 ms, medium under 200, fast above) - medium till 12 of z10+ are timed
    // (the user's Shturmann 2026-10-30: "auto" showed full - each switch to it timed anew, full meanwhile; z5-z8 tiles,
    // all but empty, had made the average small)
    Check(VTileDetailFor(79) == 0 && VTileDetailFor(80) == 1 && VTileDetailFor(199) == 1 && VTileDetailFor(200) == 2,
          "auto: by the tiles' average time");
    VTileAutoReset();
    VTileSetDetail(-1);
    Check(VTileDetail() == 1, "auto: medium till timed");
    for (int i = 0; i < 5; i++)
        VTileNoteMs(900, 9);
    for (int i = 0; i < 11; i++)
        VTileNoteMs(40, 12);
    Check(VTileDetail() == 1, "auto: medium till 12 tiles of z10+ are timed (the small zooms' not counted)");
    VTileNoteMs(40, 12);
    Check(VTileDetail() == 0, "auto: 12 tiles of 40 ms - full");
    VTileSetDetail(2);
    VTileSetDetail(-1);
    Check(VTileDetail() == 0, "auto: the time kept through a switch");
    VTileAutoReset();
    VTileSetDetail(2);
    for (int i = 0; i < 12; i++)
        VTileNoteMs(60, 12);
    VTileSetDetail(-1);
    Check(VTileDetail() == 1, "auto: fast's times counted as full's (x2: 120 ms - medium)");
    VTileAutoReset();
    VTileSetDetail(1);
    for (int i = 0; i < 12; i++)
        VTileNoteMs(66, 12);
    VTileSetDetail(-1);
    Check(VTileDetail() == 1, "auto: medium's times as full's (x4/3: 88 ms - medium)");
    VTileAutoReset();   // (the user 2026-12-18: auto went medium - one tile waiting 1 s had made the average 125 ms)
    VTileSetDetail(-1);
    for (int i = 0; i < 12; i++)
        VTileNoteMs(i == 3 ? 1100 : 40, 12);
    Check(VTileDetail() == 0, "auto: by the middle time - one slow tile does not decide");
    VTileAutoReset();
    VTileSetDetail(0);
    for (int i = 0; i < 12; i++)
        VTileNoteMs(i < 7 ? 90 : 10, 12);
    VTileSetDetail(-1);
    Check(VTileDetail() == 1, "auto: most tiles slow - medium");
    VTileAutoReset();
    VTileSetDetail(0);
    for (int i = 0; i < 12; i++)
        VTileNoteMs(i % 2 ? 10 : 300, 12);
    VTileSetDetail(-1);
    Check(VTileDetail() == 1, "auto: half fast, half slow - their middle (155 ms: medium)");
    VTileSetDetail(0);

    // the town's names: the view's centre on the tile's centre
    MapRequest c2 = { SRC_OSM, 14, 9100, 5000 };
    Check(VTileRender(c2, city2, clen2, &im), "town without the village drawn");
    ImageFree(&im);
    const unsigned short white = RGB565(255, 255, 255), blue = RGB565(46, 110, 190);
    Frame f, g;
    Open(f);
    Open(g);
    Labels(f, 9000, 5000, 128, 128, 14, 0, mr, NULL, 0);
    Check(Count(f, 380, 268, 436, 284, white) > 20, "z14: the street's name along it");
    Check(Lit(f, 370, 314, 430, 330) == 0, "z14: the same street close by not named again");
    Check(Count(f, 370, 344, 430, 360, white) > 20, "z14: the other street's name");
    Check(Count(f, 326, 246, 347, 267, blue) > 100, "z14: the filling station's sign");
    Check(Lit(f, 306, 268, 366, 284) == 0, "z14: no station's name under its sign yet");
    Check(Lit(f, 454, 246, 475, 267) == 0, "z14: no car park signs yet");
    Check(Count(f, 370, 166, 430, 186, white) > 20, "z14: the city's name");
    Tilt tNear, tFar;                  // the third person's view: the city's name 64 px ahead of the view's centre
    TiltMake(&tFar, 0, 0, 200, 60);   // the fog 200 px ahead: the name seen, tNearer the centre (the depth shortened)
    TiltMake(&tNear, 0, 0, 100, 60);  // the fog 100 px ahead: 64 px is where it thickens - no name
    double nx, ny;
    TiltPoint(tFar, 0, -64, &nx, &ny);
    g_tilt = &tFar;
    Labels(f, 9000, 5000, 128, 128, 14, 0, mr, NULL, 0);
    int at = (int)(240 + ny);
    Check(Count(f, 370, at - 10, 430, at + 10, white) > 20 && Lit(f, 370, 166, 430, 186) == 0,
          "tilted: the city's name at its tilted place");
    TiltPoint(tFar, 0, 36, &nx, &ny);   // the street 36 px below the centre: its name along it, still level
    at = (int)(240 + ny);
    Check(Count(f, 370, at - 8, 436, at + 8, white) > 200, "tilted: the street's name along it, level");
    g_tilt = &tNear;
    Labels(f, 9000, 5000, 128, 128, 14, 0, mr, NULL, 0);
    Check(Lit(f, 300, 100, 500, 240) == 0, "tilted: no names where the fog thickens");
    g_tilt = NULL;
    Labels(f, 9000, 5000, 128, 128, 14, 0, mr, NULL, 0);   // (the flat frame back: the next check compares it)
    Labels(g, 9100, 5000, 128, 128, 14, 0, mr, NULL, 0);
    Check(!memcmp(f.bits, g.bits, 800 * 480 * 2), "z14: the village under the city not drawn");
    RECT all = { 0, 0, 800, 480 };
    Labels(f, 9000, 5000, 128, 128, 14, 0, mr, &all, 1);
    Check(Lit(f, 0, 0, 800, 480) == 0, "nothing over the controls");
    RECT left = { 0, 0, 400, 480 };
    Labels(f, 9000, 5000, 128, 128, 14, 0, left, NULL, 0);
    Check(Lit(f, 400, 0, 800, 480) == 0 && Count(f, 326, 246, 347, 267, blue) > 100, "only names whole on the map");
    Labels(f, 9000, 5000, 128, 128, 14, 90, mr, NULL, 0);
    Check(Count(f, 428, 200, 446, 264, white) > 20 && Lit(f, 380, 268, 436, 284) == 0,
          "turned 90 degrees: the street's name turned with it");
    Labels(f, 9000, 5000, 64, 144, 16, 0, mr, NULL, 0);
    Check(Count(f, 370, 252, 430, 268, white) > 10, "z16: the station's name under its sign");
    Labels(f, 9000, 5000, 192, 144, 17, 0, mr, NULL, 0);
    Check(Count(f, 390, 231, 411, 251, blue) > 100, "z17: the car park's sign");
    Check(Count(f, 255, 230, 290, 250, RGB565(120, 112, 104)) > 3, "z17: the house number");
    Labels(f, 9000, 5000, 176, 144, 16, 0, mr, NULL, 0);   // (the user 2026-10-29: from z16)
    Check(Count(f, 0, 0, 800, 480, RGB565(120, 112, 104)) > 3, "z16: the house number");
    Labels(f, 9000, 5000, 176, 144, 15, 0, mr, NULL, 0);
    Check(Count(f, 0, 0, 800, 480, RGB565(120, 112, 104)) == 0, "z15: no house numbers");
    static unsigned char houses[4096];
    MapRequest hq = { SRC_OSM, 14, 9200, 5000 };
    Check(VTileRender(hq, houses, MakeHouses(houses), &im), "the quarter's tile drawn");
    ImageFree(&im);
    Labels(f, 9200, 5000, 128, 128, 16, 0, mr, NULL, 0);   // the last row: the 161st to 176th house numbers
    Check(Count(f, 0, 426, 800, 454, RGB565(120, 112, 104)) > 3 * kHouseCols, "z16: 176 house numbers all drawn");
    Close(f);
    Close(g);

    unsigned char country[4096], pmCountry[4096];
    int nc = MakeCountry(country), npc = MakePmCountry(pmCountry);
    PlacesByZoom(country, nc, 0, "OpenMapTiles");
    PlacesByZoom(pmCountry, npc, 3, "Protomaps");
    Twins();
    Deep();
    Levels();
    Floors();
    Joints();
    JunctionChecks();
    WheelChecks();
    GlideChecks();
    YoChecks();
    TiltWarpChecks();
    TiltWarpSameChecks();
    FarRingChecks();
    CacheVictimChecks();
    CacheCapChecks();
    FitZoomChecks();
    LabelPassChecks();
    RouteCutChecks();
    RouteAheadChecks();
    ResumeChecks();
    NameChecks();

    NumberChecks();
    HeightChecks();   // (last: its tiles parsed would push the others' out)
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}
