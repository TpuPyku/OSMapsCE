#include "yamaps.h"

// Offline routing (2026-10-27, the user: a full offline mode; the data on the SD card, regions to choose): a region's
// road graph (OSMapsData\<region>\route.grf, made by offline/make_graph.py from OSM) and A* over it on the download
// thread. The answer is OSRM's JSON (geometry polyline6, legs, steps, maneuvers): route.cpp reads it as it reads
// OSRM's - the guidance, the line, the stops work unchanged. A route request (OSRM's URL) is answered here when a
// region holds all its points; else it goes to OSRM. Integer A* (the unit's ARM has no FPU): times in tenths of a
// second, the estimate a straight line at 110 km/h. Turn restrictions: not yet in the data.
// The file's parts: make_graph.py's docstring. Its optional ones after the grid ('OSMB' bearings, 'OSMS' speed limits,
// 'OSML' lanes - a graph made before them has not got them, its routes as before): the lanes (2026-11-22, OSRM's
// step "intersections" - route.cpp shows them) of the road into a maneuver, only the edges that have them, by edge.

#pragma pack(push, 1)
struct GHead {
    char  magic[4];
    DWORD version, nodes, edges, geomPts, nameBytes;
    int   minLat, minLon, maxLat, maxLon;   // 1e-6 degrees
    DWORD gw, gh;
    int   cell;
    DWORD items;
    DWORD off[6];   // nodes, first, edges, geom, names, grid
};
struct GEdge {
    DWORD to, lenDm, timeDs, geom;
    WORD  ngeom;
    BYTE  cls, flags;   // flags: 1 geometry read backwards, 2 roundabout, 4 link, 8 toll
    DWORD name;
};
#pragma pack(pop)

enum { C_MOTORWAY, C_TRUNK, C_PRIMARY };   // make_graph.py's kClasses (the first ones)
static const int kMaxV = 110;               // km/h: the estimate's speed (no road is faster)

struct Graph {
    wchar_t path[MAX_PATH];
    GHead   h;
    int*    nodes;     // lat, lon pairs
    DWORD*  first;
    GEdge*  edges;
    char*   names;
    BYTE*   bear;      // each edge's bearings out of its start and into its end (NULL: a graph made before them)
    BYTE*   limit;     // each edge's posted speed limit, km/h, 0 none (NULL: a graph made before them)
    DWORD   laneN;     // the edges with lanes (0: none, or a graph made before them)
    DWORD*  laneRec;   // laneN x (edge, its lanes' place in laneTab), by edge
    WORD*   laneTab;   // the lanes: n, then each lane's indications' bits (left to right)
    DWORD*  cstart;    // gw * gh + 1
    DWORD*  items;
    OffFile d;         // the parts above; the geometry is read from its file
    bool    region;    // a region's route.grf (not the trunk roads' graph: its box holds everything)
};

static Graph s_g;      // the region loaded (one at a time)

// ---------------------------------------------------------------- the data

static void Unload()
{
    OffClose(&s_g.d);
    memset(&s_g, 0, sizeof(s_g));
}

static bool ReadHead(const wchar_t* path, GHead* h)
{
    OffFile f;
    bool ok = OffOpen(&f, path, h, sizeof(*h)) && !memcmp(h->magic, "OSMG", 4) && h->version == 1;
    OffClose(&f);
    return ok;
}

// The lanes at off, if the graph was made with them: 'OSML', count, words, count x (edge, at), words x u16 (one part)
static void LoadLanes(OffFile* f, DWORD off)
{
    DWORD head[3];
    if (!OffRead(f->file, off, head, sizeof(head)) || memcmp(head, "OSML", 4))
        return;
    s_g.laneRec = (DWORD*)OffPart(f, off + 12, head[1] * 8 + head[2] * 2);
    s_g.laneTab = (WORD*)(s_g.laneRec + head[1] * 2);   // (no memory for them: f->bad, the graph not loaded)
    s_g.laneN = head[1];
}

static bool Load(const wchar_t* path)
{
    if (s_g.nodes && !wcscmp(s_g.path, path))
        return true;
    Unload();
    DWORD t0 = GetTickCount();
    GHead& h = s_g.h;
    if (!OffOpen(&s_g.d, path, &h, sizeof(h)))
        return false;
    OffFile* f = &s_g.d;
    s_g.nodes = (int*)OffPart(f, h.off[0], h.nodes * 8);
    s_g.first = (DWORD*)OffPart(f, h.off[1], (h.nodes + 1) * 4);
    s_g.edges = (GEdge*)OffPart(f, h.off[2], h.edges * sizeof(GEdge));
    s_g.names = (char*)OffPart(f, h.off[4], h.nameBytes);
    s_g.cstart = (DWORD*)OffPart(f, h.off[5], (h.gw * h.gh + 1) * 4);
    s_g.items = (DWORD*)OffPart(f, h.off[5] + (h.gw * h.gh + 1) * 4, h.items * 4);
    DWORD end = h.off[5] + (h.gw * h.gh + 1 + h.items) * 4;   // the bearings after the grid, if made with them
    char tag[4];
    if (OffRead(f->file, end, tag, 4) && !memcmp(tag, "OSMB", 4)) {
        s_g.bear = (BYTE*)OffPart(f, end + 4, h.edges * 2);
        DWORD lim = end + 4 + ((h.edges * 2 + 3) & ~3);   // the limits after them, 4-byte aligned
        if (OffRead(f->file, lim, tag, 4) && !memcmp(tag, "OSMS", 4)) {
            s_g.limit = (BYTE*)OffPart(f, lim + 4, h.edges);
            LoadLanes(f, lim + 4 + ((h.edges + 3) & ~3));   // the lanes after them, 4-byte aligned
        }
    }
    if (f->bad) {
        Log("offline: cannot load %S (memory?)", path);
        Unload();
        return false;
    }
    wcsncpy(s_g.path, path, MAX_PATH - 1);
    s_g.region = wcsstr(path, L"route.grf") != NULL;
    Log("offline: %S: %lu nodes, %lu edges, %lu ms", path, h.nodes, h.edges, GetTickCount() - t0);
    return true;
}

static bool HoldsAll(const GHead& h, const int* pts, int n)
{
    int i = 0;
    while (i < n && OffInside(&h.minLat, pts[i * 2], pts[i * 2 + 1]))
        i++;
    return i == n;
}

struct Points { const int* pts; int n; };

static bool GraphHolds(const wchar_t* path, void* ctx)   // OffRegion's test: the graph's bounds hold the points
{
    const Points* p = (const Points*)ctx;
    GHead h;
    return ReadHead(path, &h) && HoldsAll(h, p->pts, p->n);
}

// The folder of the region whose graph holds all the points (lat, lon pairs, 1e-6 degrees): dir = its folder, with
// route.grf (the graph), search.idx (offsearch.cpp); false = none.
bool OfflineDir(const int* pts, int n, wchar_t* dir)
{
    Points p = { pts, n };
    return OffRegion(L"route.grf", GraphHolds, &p, dir);
}

// The region whose graph holds all the points: loaded; false = none.
static bool Region(const int* pts, int n)
{
    if (s_g.nodes && s_g.region && HoldsAll(s_g.h, pts, n))
        return true;
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!OfflineDir(pts, n, dir))
        return false;
    _snwprintf(path, MAX_PATH, L"%s\\route.grf", dir);
    path[MAX_PATH - 1] = 0;
    return Load(path);
}

// ---------------------------------------------------------------- geometry

static double Bearing(int lat0, int lon0, int lat1, int lon1);

// How many of the n keys (each stride DWORDs on, sorted) are below key: binary search
static DWORD Below(const DWORD* keys, DWORD n, DWORD stride, DWORD key)
{
    DWORD lo = 0, hi = n;
    while (lo < hi) {
        DWORD m = (lo + hi) / 2;
        if (keys[m * stride] < key)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

static DWORD FromNode(DWORD e)   // the node an edge leaves: the last one whose first edge is e or before
{
    return Below(s_g.first, s_g.h.nodes, 1, e + 1) - 1;
}

// An edge's points (lat, lon pairs) from its start node to its end node; returns the count (<= cap).
static int EdgePts(DWORD from, DWORD e, int* out, int cap)
{
    const GEdge& g = s_g.edges[e];
    int n = 0;
    out[n * 2] = s_g.nodes[from * 2];
    out[n * 2 + 1] = s_g.nodes[from * 2 + 1];
    n++;
    int inner = g.ngeom;
    if (inner > cap - 2)
        inner = cap - 2;
    if (inner > 0 && OffRead(s_g.d.file, s_g.h.off[3] + g.geom * 8, out + 2, inner * 8)) {
        if (g.flags & 1)   // backwards
            for (int i = 0; i < inner / 2; i++)
                for (int k = 0; k < 2; k++) {
                    int t = out[2 + i * 2 + k];
                    out[2 + i * 2 + k] = out[2 + (inner - 1 - i) * 2 + k];
                    out[2 + (inner - 1 - i) * 2 + k] = t;
                }
        n += inner;
    }
    out[n * 2] = s_g.nodes[g.to * 2];
    out[n * 2 + 1] = s_g.nodes[g.to * 2 + 1];
    return n + 1;
}

// The bearing an edge leaves its start node with (its first inner point, or its end).
static double FirstBearing(DWORD from, DWORD e)
{
    const GEdge& g = s_g.edges[e];
    int p[2] = { s_g.nodes[g.to * 2], s_g.nodes[g.to * 2 + 1] };
    if (g.ngeom) {
        DWORD at = g.geom + ((g.flags & 1) ? g.ngeom - 1 : 0);
        if (!OffRead(s_g.d.file, s_g.h.off[3] + at * 8, p, 8)) {
            p[0] = s_g.nodes[g.to * 2];
            p[1] = s_g.nodes[g.to * 2 + 1];
        }
    }
    return Bearing(s_g.nodes[from * 2], s_g.nodes[from * 2 + 1], p[0], p[1]);
}

// The same road the other way (to -> from, the same geometry); -1 = one-way.
static int Twin(DWORD from, DWORD e)
{
    const GEdge& g = s_g.edges[e];
    for (DWORD k = s_g.first[g.to]; k < s_g.first[g.to + 1]; k++) {
        const GEdge& t = s_g.edges[k];
        if (t.to == from && t.geom == g.geom && t.ngeom == g.ngeom && ((t.flags ^ g.flags) & 1))
            return (int)k;
    }
    return -1;
}

static double s_kx;   // metres per 1e-6 degree of longitude here (latitude: 0.111195)

static double Bearing(int lat0, int lon0, int lat1, int lon1)   // degrees, 0 = north, clockwise
{
    double dx = (lon1 - lon0) * s_kx, dy = (lat1 - lat0) * 0.111195;
    double b = atan2(dx, dy) * 180 / M_PI;
    return b < 0 ? b + 360 : b;
}

// ---------------------------------------------------------------- snapping a point to a road

struct Snap {
    DWORD e, from;      // the edge (of the road, any direction) and its start node
    int   seg;          // the projection lies on its segment seg (points seg .. seg + 1)
    int   lat, lon;     // the projection
    double t;           // its share of the edge's length from the start
    double distM;
};

static const int kPtsCap = 4096;
static int s_pts[kPtsCap * 2];

static double SegM(const int* p)   // a segment's metres (p: its two points' lat, lon)
{
    double ax = p[1] * s_kx, ay = p[0] * 0.111195;
    double bx = p[3] * s_kx, by = p[2] * 0.111195;
    return sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
}

static bool s_noToll;   // the request's "exclude=toll" (the user 2026-10-29): the toll roads' edges not taken
static bool s_snapToll;   // SnapTo's pass: the toll roads too (none free near, or tolls allowed)
static double s_snapCourse = -1;   // SnapEdge: only the segments going this way (degrees, either direction; < 0 any)
static double s_snapTol;           // ... within this many degrees
enum { kLimitTolDeg = 35 };        // the speed limit's road: close to the course (not the crossing one at a junction)

static double SegBearing(const int* p)   // a segment's way, degrees from north clockwise (-180..180)
{
    return atan2((p[3] - p[1]) * s_kx, (p[2] - p[0]) * 0.111195) * 180 / M_PI;
}

// A segment (p: its two points) goes the course's way, either direction, within s_snapTol
static bool AlongCourse(const int* p, double course)
{
    if (p[0] == p[2] && p[1] == p[3])
        return false;
    double d = fmod(fabs(SegBearing(p) - course), 180.0);
    return (d < 90 ? d : 180 - d) <= s_snapTol;
}

// The point's projection onto a segment (p: its two points): u = its share of the segment; returns the distance, m.
static double Project(int lat, int lon, const int* p, double* u)
{
    double ax = p[1] * s_kx, ay = p[0] * 0.111195;
    double bx = p[3] * s_kx, by = p[2] * 0.111195;
    double px = lon * s_kx, py = lat * 0.111195;
    double vx = bx - ax, vy = by - ay, l2 = vx * vx + vy * vy;
    double t = l2 > 0 ? ((px - ax) * vx + (py - ay) * vy) / l2 : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    double qx = ax + vx * t, qy = ay + vy * t;
    *u = t;
    return sqrt((px - qx) * (px - qx) + (py - qy) * (py - qy));
}

// The point onto an edge's nearest segment: best replaced when nearer.
static void SnapEdge(int lat, int lon, DWORD e, Snap* best)
{
    if (!s_snapToll && (s_g.edges[e].flags & 8))
        return;
    DWORD from = FromNode(e);
    int n = EdgePts(from, e, s_pts, kPtsCap);
    double len = 0, total = 0;
    for (int k = 0; k + 1 < n; k++)
        total += SegM(s_pts + k * 2);
    for (int k = 0; k + 1 < n; k++) {
        const int* p = s_pts + k * 2;
        double u, d = Project(lat, lon, p, &u), sl = SegM(p);
        if (d < best->distM && (s_snapCourse < 0 || AlongCourse(p, s_snapCourse))) {
            best->distM = d;
            best->e = e;
            best->from = from;
            best->seg = k;
            best->lat = (int)(p[0] + (p[2] - p[0]) * u);
            best->lon = (int)(p[1] + (p[3] - p[1]) * u);
            best->t = total > 0 ? (len + sl * u) / total : 0;
        }
        len += sl;
    }
}

static void SnapCell(int lat, int lon, int x, int y, Snap* best)   // the grid cell's edges (outside the grid: none)
{
    const GHead& h = s_g.h;
    if (x < 0 || y < 0 || x >= (int)h.gw || y >= (int)h.gh)
        return;
    DWORD c = y * h.gw + x;
    for (DWORD i = s_g.cstart[c]; i < s_g.cstart[c + 1]; i++)
        SnapEdge(lat, lon, s_g.items[i], best);
}

static bool SnapNear(int lat, int lon, Snap* best)
{
    const GHead& h = s_g.h;
    best->distM = 1e18;
    int cy = (lat - h.minLat) / h.cell, cx = (lon - h.minLon) / h.cell;
    for (int r = 1; r <= 4 && best->distM > 1e17; r += 3)   // 3 x 3 cells, else 9 x 9
        for (int y = cy - r; y <= cy + r; y++)
            for (int x = cx - r; x <= cx + r; x++)
                SnapCell(lat, lon, x, y, best);
    return best->distM < 1e17;
}

// The point onto the nearest road: tolls kept off - a free one, unless none is near
static bool SnapTo(int lat, int lon, Snap* best)
{
    s_snapToll = !s_noToll;
    bool ok = SnapNear(lat, lon, best);
    if (!ok && !s_snapToll) {
        s_snapToll = true;
        ok = SnapNear(lat, lon, best);
    }
    return ok;
}

// The snap seen from the other direction of its road (twin edge): false = one-way.
static bool Flip(const Snap& s, Snap* o)
{
    int tw = Twin(s.from, s.e);
    if (tw < 0)
        return false;
    *o = s;
    o->e = (DWORD)tw;
    o->from = s_g.edges[s.e].to;
    o->seg = s_g.edges[s.e].ngeom - s.seg;   // (points: ngeom + 2, segments: ngeom + 1)
    o->t = 1 - s.t;
    return true;
}

// ---------------------------------------------------------------- A*

static DWORD* s_dist;
static DWORD* s_prevE;    // the edge that reached the node; 0xFFFFFFFF = from the start
static DWORD  s_seedFrom[2], s_seedE[2];   // the starts' edges and their first nodes (Seed): the way into the first
                                           // node, for its turn
static DWORD  s_distN;    // their size, nodes (a bigger graph loaded: made again - 2026-10-29, the trunk after a region)
static DWORD* s_heapK;
static DWORD* s_heapN;
static DWORD  s_heapCap, s_heapN0;
static int    s_tLat, s_tLon, s_kxInt;   // the target, metres per 1000 microdegrees of longitude

static int OctM(DWORD n, int lat, int lon)   // metres from node n to a point: the octagon's, at most 8 % over
{
    int dy = abs(s_g.nodes[n * 2] - lat) / 9, dx = (int)((__int64)abs(s_g.nodes[n * 2 + 1] - lon) * s_kxInt / 1000);
    int a = dx > dy ? dx : dy, b = dx > dy ? dy : dx;
    return a + b * 41 / 100;
}

static DWORD Est(DWORD n)   // tenths of a second to the target at kMaxV, never more than the truth
{
    return (DWORD)((__int64)OctM(n, s_tLat, s_tLon) * 92 / 100 * 36 / kMaxV);
}

// The roads' levels (the user 2026-11-02: a way across Moscow's oblast never ended, 951 649 nodes - the navigators
// take seconds, searching the minor roads only near the ends): near the start and the target every road, from
// kHierNearM the secondary / tertiary and up, past kHierMidM the main roads only. A search finding nothing asks
// again with fewer limits (hier 1: the secondary and up past kHierNearM; 0: every road).
enum { kHierNearM = 5000, kHierMidM = 20000 };
static int s_sLat, s_sLon, s_hier;   // the start; the levels' limits now

int RoadTier(int cls)
{
    if (cls <= C_PRIMARY || (cls >= 9 && cls <= 11))
        return 0;
    return cls <= 4 || cls == 12 || cls == 13 ? 1 : 2;
}

bool HierAllows(int tier, int nearM, int hier)
{
    if (!hier || nearM < kHierNearM)
        return true;
    return hier == 2 && nearM >= kHierMidM ? tier == 0 : tier <= 1;
}

// A turn's time by its sharpness, as OSRM's car profile (the user 2026-11-09, Khodynka: with turns free a service loop
// with a hairpin beat the straight road beside it): tenths of a second; the moves' integer vectors (no FPU on the unit),
// the angle's class by the tangents of 30 and 60 degrees (x 1000).
static int AngleCostDs(__int64 dot, __int64 cr)   // by the moves' dot and cross (|cr|) products
{
    if (dot > 0)
        return cr * 1000 < dot * 577 ? 0 : cr * 1000 < dot * 1732 ? 5 : 20;
    if (dot == 0)
        return 20;
    dot = -dot;   // from the way back: over 60 degrees off it - under 120 turned
    return cr * 1000 > dot * 1732 ? 45 : cr * 1000 > dot * 577 ? 65 : 200;
}

int TurnCostDs(int x1, int y1, int x2, int y2)
{
    if ((!x1 && !y1) || (!x2 && !y2))
        return 0;
    __int64 dot = (__int64)x1 * x2 + (__int64)y1 * y2, cr = (__int64)x1 * y2 - (__int64)y1 * x2;
    return AngleCostDs(dot, cr < 0 ? -cr : cr);
}

// Off a road that goes on, onto another (the user 2026-11-14: Щёлковское шоссе -> "Щёлковское шоссе (дублёр)" and back
// past Хабаровская - both "primary" in OSM, the дублёр a light the fewer; "the way often leaves a main road for a
// lesser one a few metres shorter"): 6 s - off and back on costs 12, more than a light. The road ending or only
// renamed (none of its name goes on), or an unnamed one left (a link): nothing. Names: the graph's offsets, 0 none.
enum { kLeaveDs = 60 };

int LeaveCostDs(DWORD inName, DWORD outName, bool goesOn)
{
    return inName && outName != inName && goesOn ? kLeaveDs : 0;
}

// By the roads' own bearings (0..255): their difference's angle class, the same costs.
int TurnCostB(int in, int out)
{
    int d = (out - in) & 255;
    int deg = (d > 128 ? 256 - d : d) * 45 / 32;
    return deg < 30 ? 0 : deg < 60 ? 5 : deg <= 90 ? 20 : deg < 120 ? 45 : deg < 150 ? 65 : 200;
}

static void MoveM(DWORD a, DWORD b, int* x, int* y)   // node a to node b in metres (east, north)
{
    *y = (s_g.nodes[b * 2] - s_g.nodes[a * 2]) / 9;
    *x = (int)((__int64)(s_g.nodes[b * 2 + 1] - s_g.nodes[a * 2 + 1]) * s_kxInt / 1000);
}

static int NearM(DWORD n)   // metres to the nearer end
{
    int a = OctM(n, s_sLat, s_sLon), b = OctM(n, s_tLat, s_tLon);
    return a < b ? a : b;
}

static bool Push(DWORD key, DWORD n)
{
    if (s_heapN0 == s_heapCap) {
        DWORD c = s_heapCap ? s_heapCap * 2 : 65536;
        DWORD* k = (DWORD*)realloc(s_heapK, c * 4);
        if (!k)
            return false;
        s_heapK = k;
        DWORD* nn = (DWORD*)realloc(s_heapN, c * 4);
        if (!nn)
            return false;
        s_heapN = nn;
        s_heapCap = c;
    }
    DWORD i = s_heapN0++;
    while (i > 0) {
        DWORD p = (i - 1) / 2;
        if (s_heapK[p] <= key)
            break;
        s_heapK[i] = s_heapK[p];
        s_heapN[i] = s_heapN[p];
        i = p;
    }
    s_heapK[i] = key;
    s_heapN[i] = n;
    return true;
}

static void Pop(DWORD* key, DWORD* n)
{
    *key = s_heapK[0];
    *n = s_heapN[0];
    DWORD k = s_heapK[--s_heapN0], v = s_heapN[s_heapN0], i = 0;
    for (;;) {
        DWORD c = i * 2 + 1;
        if (c >= s_heapN0)
            break;
        if (c + 1 < s_heapN0 && s_heapK[c + 1] < s_heapK[c])
            c++;
        if (s_heapK[c] >= k)
            break;
        s_heapK[i] = s_heapK[c];
        s_heapN[i] = s_heapN[c];
        i = c;
    }
    s_heapK[i] = k;
    s_heapN[i] = v;
}

struct Way {             // one leg's way: the start's edge (part), the whole edges, the end's edge (part)
    Snap   a, b;         // a: on its edge from a.t to the end; b: from the start to b.t
    DWORD* e;            // the whole edges between
    DWORD* from;
    int    n;
    bool   same;         // a and b on the same edge, a before b: only that part
    DWORD  timeDs;
};

static DWORD Part(const GEdge& g, double share)
{
    return (DWORD)(g.timeDs * share + 0.5);
}

struct Fastest {          // one search: its ends (each road side allowed), the best so far
    Snap  starts[2], ends[2];
    int   ns, ne;
    DWORD best;          // tenths of a second
    int   bestEnd;       // ends[] reached through the graph; -2 the start's own edge, -1 none yet
};

static int Sides(const Snap& s, bool both, Snap* out)   // the snap, and its other road side when allowed
{
    out[0] = s;
    return both && Flip(s, &out[1]) ? 2 : 1;
}

static bool Prepare(const Snap& target)   // the search's arrays (as big as the graph), the estimate's target
{
    DWORD N = s_g.h.nodes;
    if (N > s_distN || !s_dist || !s_prevE) {
        free(s_dist);
        free(s_prevE);
        s_dist = (DWORD*)malloc(N * 4);
        s_prevE = (DWORD*)malloc(N * 4);
        s_distN = s_dist && s_prevE ? N : 0;
    }
    if (!s_distN)
        return false;
    memset(s_dist, 0xFF, N * 4);
    s_heapN0 = 0;
    s_tLat = target.lat;
    s_tLon = target.lon;
    s_kxInt = (int)(s_kx * 1000);
    return true;
}

// Start i: an end ahead on its own edge (no search needed), and the edge's end node into the heap.
static void Seed(Fastest& f, int i, Way* w)
{
    const Snap& s = f.starts[i];
    const GEdge& g = s_g.edges[s.e];
    for (int j = 0; j < f.ne; j++) {
        if (f.ends[j].e != s.e || f.ends[j].t < s.t)
            continue;
        DWORD c = Part(g, f.ends[j].t - s.t);
        if (c < f.best) {
            f.best = c;
            w->a = s;
            w->b = f.ends[j];
            w->same = true;
            f.bestEnd = -2;
        }
    }
    DWORD c = Part(g, 1 - s.t);
    if (c < s_dist[g.to]) {
        s_dist[g.to] = c;
        s_prevE[g.to] = 0x80000000 | i;   // reached from start i
        s_seedFrom[i] = s.from;            // (its way in: the turn at that node)
        s_seedE[i] = s.e;
        Push(c + Est(g.to), g.to);
    }
}

static void ReachEnds(Fastest& f, DWORD n, DWORD d, Way* w)   // node n settled at d: an end's edge leaves it?
{
    for (int j = 0; j < f.ne; j++) {
        if (f.ends[j].from != n)
            continue;
        DWORD c = d + Part(s_g.edges[f.ends[j].e], f.ends[j].t);
        if (c < f.best) {
            f.best = c;
            f.bestEnd = j;
            w->same = false;
        }
    }
}

static bool RoadGoesOn(DWORD n, DWORD inE, DWORD from)   // a road of the way in's name leaves n, not back to from
{
    DWORD nm = s_g.edges[inE].name;
    for (DWORD e = s_g.first[n]; nm && e < s_g.first[n + 1]; e++)
        if (s_g.edges[e].name == nm && s_g.edges[e].to != from)
            return true;
    return false;
}

// The way into a node, for the turns out of it: its edge (a start's: its seed's), the node it came from, its end's
// bearing or (no bearings in the graph) its move in metres, its name, whether a road of that name goes on
struct WayIn { DWORD e, from; int bear, ix, iy; DWORD name; bool goesOn; };

static void WayInto(DWORD n, WayIn* w)
{
    DWORD in = s_prevE[n];
    bool seed = (in & 0x80000000) != 0;
    w->e = seed ? s_seedE[in & 1] : in;
    w->from = seed ? s_seedFrom[in & 1] : FromNode(in);
    w->ix = w->iy = 0;
    if (!s_g.bear)
        MoveM(w->from, n, &w->ix, &w->iy);
    w->bear = s_g.bear ? s_g.bear[w->e * 2 + 1] : 0;
    w->name = s_g.edges[w->e].name;
    w->goesOn = RoadGoesOn(n, w->e, w->from);
}

static int TurnOnto(const WayIn& w, DWORD n, DWORD e)   // the turn from the way in onto edge e, 0.1 s
{
    if (s_g.bear)
        return TurnCostB(w.bear, s_g.bear[e * 2]);
    int ox, oy;
    MoveM(n, s_g.edges[e].to, &ox, &oy);
    return TurnCostDs(w.ix, w.iy, ox, oy);
}

static bool Relax(DWORD n, DWORD d)   // node n's edges, each with the turn onto it; false = no memory
{
    int nearM = s_hier ? NearM(n) : 0;
    WayIn w;
    WayInto(n, &w);
    for (DWORD e = s_g.first[n]; e < s_g.first[n + 1]; e++) {
        const GEdge& g = s_g.edges[e];
        if ((s_noToll && (g.flags & 8)) || !HierAllows(RoadTier(g.cls), nearM, s_hier))
            continue;
        DWORD c = d + g.timeDs + TurnOnto(w, n, e) + LeaveCostDs(w.name, g.name, w.goesOn);
        if (c < s_dist[g.to]) {
            s_dist[g.to] = c;
            s_prevE[g.to] = e;
            if (!Push(c + Est(g.to), g.to))
                return false;
        }
    }
    return true;
}

static bool Settle(Fastest& f, Way* w)   // A* until nothing in the heap can beat the best; false = no memory
{
    DWORD pops = 0;
    while (s_heapN0) {
        DWORD k, n;
        Pop(&k, &n);
        if (k >= f.best)
            break;
        DWORD d = s_dist[n];
        if (k != d + Est(n))
            continue;   // a stale entry
        pops++;
        ReachEnds(f, n, d, w);
        if (!Relax(n, d))
            return false;
    }
    Log("offline: search: %lu nodes settled, %lu.%lu s", pops, f.best / 10, f.best % 10);
    return true;
}

static bool Reconstruct(const Fastest& f, Way* w)   // back from the end's node to a start: the whole edges between
{
    w->b = f.ends[f.bestEnd];
    int cnt = 0;
    DWORD n = w->b.from;
    while (!(s_prevE[n] & 0x80000000)) {
        n = FromNode(s_prevE[n]);
        cnt++;
    }
    w->a = f.starts[s_prevE[n] & 0x7FFFFFFF];
    int cap = cnt ? cnt : 1;
    w->e = (DWORD*)malloc(cap * 4);
    w->from = (DWORD*)malloc(cap * 4);
    if (!w->e || !w->from)
        return false;
    w->n = cnt;
    n = w->b.from;
    for (int i = cnt - 1; i >= 0; i--) {
        DWORD e = s_prevE[n];
        w->e[i] = e;
        w->from[i] = FromNode(e);
        n = w->from[i];
    }
    return true;
}

// The fastest way between two snaps at the levels' limits hier (none found: f.bestEnd -1); false = no memory
static bool SearchAt(const Snap& sb, Fastest& f, Way* w, int hier)
{
    if (!Prepare(sb))
        return false;
    s_hier = hier;
    f.best = 0xFFFFFFFF;
    f.bestEnd = -1;
    memset(w, 0, sizeof(*w));
    for (int i = 0; i < f.ns; i++)
        Seed(f, i, w);
    return Settle(f, w);
}

static DWORD WayDs(const Way& m);

// The fastest way between two snaps; anyStart: the start's other road side allowed too. The roads' levels first,
// fewer limits while none is found.
static bool Search(const Snap& sa, const Snap& sb, bool anyStart, Way* w)
{
    Fastest f;
    f.ns = Sides(sa, anyStart, f.starts);
    f.ne = Sides(sb, true, f.ends);
    s_sLat = sa.lat;
    s_sLon = sa.lon;
    for (int hier = 2; hier >= 0 && (hier == 2 || f.bestEnd == -1); hier--)
        if (!SearchAt(sb, f, w, hier))
            return false;
    s_hier = 0;
    if (f.bestEnd == -1 || (f.bestEnd != -2 && !Reconstruct(f, w)))
        return false;
    w->timeDs = WayDs(*w);   // the roads' time: the turns' costs choose the way only (the speeds match OSRM's times)
    return true;
}

// ---------------------------------------------------------------- the answer (OSRM's JSON)

static void PutName(JBuf& b, DWORD name)   // "name":..,"ref":..
{
    const char* s = s_g.names + name;
    const char* tab = strchr(s, '\t');
    int nl = tab ? (int)(tab - s) : (int)strlen(s);
    JPut(b, "\"name\":");
    JPutStr(b, s, nl);
    JPut(b, ",\"ref\":");
    const char* r = tab ? tab + 1 : "";
    JPutStr(b, r, (int)strlen(r));
}

// Google's polyline, one value, inside a JSON string: its characters (63..126) include the backslash, written "\\"
// as OSRM writes it (route.cpp's JSON reader takes a lone one for an escape)
static void PolyNum(JBuf& b, int v)
{
    unsigned int u = v < 0 ? ~((unsigned int)v << 1) : (unsigned int)v << 1;
    char t[16];
    int n = 0;
    for (;;) {
        char c = (char)((u >= 0x20 ? 0x20 | (u & 0x1f) : u) + 63);
        if (c == '\\')
            t[n++] = '\\';
        t[n++] = c;
        if (u < 0x20)
            break;
        u >>= 5;
    }
    JPut(b, t, n);
}

// The way's line (lat, lon pairs): growing array
struct Line { int* p; int n, cap; };

static void LineAdd(Line& l, int lat, int lon)
{
    if (l.n && l.p[l.n * 2 - 2] == lat && l.p[l.n * 2 - 1] == lon)
        return;
    if (l.n == l.cap) {
        int c = l.cap ? l.cap * 2 : 1024;
        int* p = (int*)realloc(l.p, c * 8);
        if (!p)
            return;
        l.p = p;
        l.cap = c;
    }
    l.p[l.n * 2] = lat;
    l.p[l.n * 2 + 1] = lon;
    l.n++;
}

// A whole or partial edge into the line; its first and last segment's bearings.
static void AddEdge(Line& l, DWORD from, DWORD e, const Snap* a, const Snap* b, double* b0, double* b1)
{
    int n = EdgePts(from, e, s_pts, kPtsCap);
    int k0 = 0, k1 = n - 1;   // the points used
    if (a) {
        LineAdd(l, a->lat, a->lon);
        k0 = a->seg + 1;
    }
    if (b)
        k1 = b->seg;
    for (int k = k0; k <= k1; k++)
        LineAdd(l, s_pts[k * 2], s_pts[k * 2 + 1]);
    if (b)
        LineAdd(l, b->lat, b->lon);
    *b0 = Bearing(s_pts[0], s_pts[1], s_pts[2], s_pts[3]);
    *b1 = Bearing(s_pts[(n - 2) * 2], s_pts[(n - 2) * 2 + 1], s_pts[(n - 1) * 2], s_pts[(n - 1) * 2 + 1]);
}

static const char* Modifier(double turn)   // right = positive
{
    double a = fabs(turn);
    if (a < 25)  return "straight";
    if (a > 165) return "uturn";
    if (turn > 0)
        return a < 60 ? "slight right" : a < 135 ? "right" : "sharp right";
    return a < 60 ? "slight left" : a < 135 ? "left" : "sharp left";
}

static double TurnOf(double before, double after)
{
    double t = after - before;
    while (t > 180) t -= 360;
    while (t < -180) t += 360;
    return t;
}

// The lanes (the user 2026-11-22: as OSRM shows them): each lane's indications as bits in OSRM's order (lanes.h's
// LANE_*, make_graph.py's kLaneBit), their names in the JSON
static const char* const kLaneInd[LANE_KINDS] = { "none", "uturn", "sharp right", "right", "slight right", "straight",
                                                  "slight left", "left", "sharp left" };
enum { kLaneRights = LANE_SHARP_RIGHT | LANE_RIGHT | LANE_SLIGHT_RIGHT,
       kLaneLefts = LANE_SLIGHT_LEFT | LANE_LEFT | LANE_SHARP_LEFT, kGraphLanes = 16 };   // (make_graph's kMaxLanes)

static const WORD* LanesOf(DWORD e)   // the edge's lanes in the table (n, then each lane's bits); NULL: none
{
    DWORD i = Below(s_g.laneRec, s_g.laneN, 2, e);
    return i < s_g.laneN && s_g.laneRec[i * 2] == e ? s_g.laneTab + s_g.laneRec[i * 2 + 1] : NULL;
}

static int LanesWith(const WORD* lanes, int n, int bits)   // the lanes with any of the bits (an unmarked one: straight)
{
    int m = 0;
    for (int i = 0; i < n; i++)
        if ((lanes[i] | (lanes[i] & LANE_NONE) * LANE_STRAIGHT) & bits)
            m |= 1 << i;
    return m;
}

static int LaneSide(int ind)   // the turn's side's indications (a U-turn: the left's); straight - none
{
    return (1 << ind) & kLaneRights ? kLaneRights : (1 << ind) == LANE_STRAIGHT ? 0 : kLaneLefts;
}

// No lane to the turn's side: the outer lane on it if unmarked, or straight for a slight one (a fork)
static int OuterLane(const WORD* lanes, int n, int ind)
{
    int side = LaneSide(ind);
    if (!side)
        return 0;
    int i = side == kLaneRights ? n - 1 : 0;
    bool slight = ((1 << ind) & (LANE_SLIGHT_RIGHT | LANE_SLIGHT_LEFT)) != 0;
    return (lanes[i] & LANE_NONE) || (slight && (lanes[i] & LANE_STRAIGHT)) ? 1 << i : 0;
}

// The lanes one may take for a maneuver of that modifier: the turn's own arrow, else its side's, else the outer lane
// (OuterLane); bit i = lane i from the left; 0 = none fits
int LaneValid(const WORD* lanes, int n, const char* mod)
{
    int ind = 1;
    while (ind < LANE_KINDS && strcmp(kLaneInd[ind], mod))
        ind++;
    if (ind == LANE_KINDS || n > kGraphLanes)
        return 0;
    int m = LanesWith(lanes, n, 1 << ind);
    if (!m)
        m = LanesWith(lanes, n, LaneSide(ind));
    return m ? m : OuterLane(lanes, n, ind);
}

static void PutIndications(JBuf& b, int bits)
{
    const char* sep = "";
    for (int k = 0; k < LANE_KINDS; k++)
        if (bits >> k & 1) {
            JPutf(b, "%s\"%s\"", sep, kLaneInd[k]);
            sep = ",";
        }
}

// The maneuver's intersection with the lanes of the road in (OSRM's "intersections"): only when a lane fits the turn
static void PutLanes(JBuf& b, const WORD* lanes, const char* mod, int lat, int lon)
{
    int valid = lanes ? LaneValid(lanes + 1, lanes[0], mod) : 0;
    if (!valid)
        return;
    JPutf(b, ",\"intersections\":[{\"location\":[%.6f,%.6f],\"lanes\":[", lon / 1e6, lat / 1e6);
    for (int i = 0; i < lanes[0]; i++) {
        JPutf(b, "%s{\"valid\":%s,\"indications\":[", i ? "," : "", valid >> i & 1 ? "true" : "false");
        PutIndications(b, lanes[1 + i]);
        JPut(b, "]}");
    }
    JPut(b, "]}]");
}

// A step; lanes: the road in's (LanesOf), NULL none
static void Step(JBuf& b, bool& firstStep, const char* type, const char* mod, double before, double after, int lat,
                 int lon, DWORD name, int exit, const WORD* lanes)
{
    if (!firstStep)
        JPut(b, ",");
    firstStep = false;
    JPut(b, "{");
    PutName(b, name);
    JPutf(b, ",\"maneuver\":{\"type\":\"%s\",\"modifier\":\"%s\",\"bearing_before\":%d,\"bearing_after\":%d,"
            "\"location\":[%.6f,%.6f]", type, mod, (int)before, (int)after, lon / 1e6, lat / 1e6);
    if (exit > 0)
        JPutf(b, ",\"exit\":%d", exit);
    JPut(b, "}");
    PutLanes(b, lanes, mod, lat, lon);
    JPut(b, "}");
}

// A road class's rank for the instructions (make_graph.py's kClasses): 0 motorway, trunk .. 5 service, track; the
// links as their roads.
static int Level(int cls)
{
    static const BYTE kLevel[16] = { 0, 0, 1, 2, 3, 4, 4, 5, 5, 0, 0, 1, 2, 3, 4, 5 };
    return cls < 16 ? kLevel[cls] : 5;
}

static DWORD EdgeAt(const Way& w, int i)   // the way's i-th edge (0: the start's, then the whole ones, the end's)
{
    if (w.same || i == 0)
        return w.a.e;
    return i - 1 < w.n ? w.e[i - 1] : w.b.e;
}

struct Piece {           // the way's edge with its start node, cut at the start's snap (a) / the end's (z) if it holds them
    DWORD       e, from;
    const Snap* a;
    const Snap* z;
};

static Piece PieceAt(const Way& w, int i, int cnt)
{
    Piece pc = { EdgeAt(w, i), 0, i == 0 ? &w.a : NULL, i == cnt - 1 ? &w.b : NULL };
    pc.from = pc.a ? w.a.from : pc.z ? w.b.from : w.from[i - 1];
    return pc;
}

struct Prev { DWORD e, from; double after; };   // the edge the way came by: its start node, its last bearing

static bool Named(const GEdge& g)
{
    return strcmp(s_g.names + g.name, "\t") != 0;
}

static bool BackWay(const GEdge& o, const Prev& prev)   // o: the edge we came by, the other way
{
    const GEdge& p = s_g.edges[prev.e];
    return o.to == prev.from && o.geom == p.geom && o.ngeom == p.ngeom;
}

struct Turn {            // a node between two of the way's edges
    const GEdge* p;      // the edge before
    const GEdge* g;      // the edge after
    double turn;         // degrees, right = positive
    int    alts;         // the other ways out (not back the way we came)
    int    rivals;       // of them: not of a lower class than ours
    double rivalMin;     // the straightest rival's turn (its size)
    double rivalTurn;
    DWORD  rivalName;    // the straightest rival's name
    int    stays;        // the other ways out at most a class below the edge before (the road we leave, going on)
    double stayMin;      // the straightest of them: its turn's size, its turn
    double stayTurn;
};

// The other ways out of the node (from, the way going on by e) and the rivals among them.
static void Rivals(DWORD from, DWORD e, const Prev& prev, Turn* t)
{
    t->alts = t->rivals = 0;
    t->rivalMin = 1e9;
    t->rivalTurn = 0;
    t->stays = 0;
    t->stayMin = 1e9;
    t->stayTurn = 0;
    for (DWORD k = s_g.first[from]; k < s_g.first[from + 1]; k++) {
        const GEdge& o = s_g.edges[k];
        if (k == e || BackWay(o, prev))
            continue;
        t->alts++;
        double ot = TurnOf(prev.after, FirstBearing(from, k));
        if (Level(o.cls) <= Level(t->p->cls) + 1) {
            t->stays++;
            if (fabs(ot) < t->stayMin) {
                t->stayMin = fabs(ot);
                t->stayTurn = ot;
            }
        }
        if (Level(o.cls) > Level(t->g->cls))
            continue;
        t->rivals++;
        if (fabs(ot) < t->rivalMin) {
            t->rivalMin = fabs(ot);
            t->rivalTurn = ot;
            t->rivalName = o.name;
        }
    }
}

static const GEdge* WayOff(DWORD node)   // a roundabout's node: the road off it (NULL - none)
{
    for (DWORD k = s_g.first[node]; k < s_g.first[node + 1]; k++)
        if (!(s_g.edges[k].flags & 2))
            return &s_g.edges[k];
    return NULL;
}

// Onto a roundabout by the way's edge i: the exit's number (its nodes with a way off it, up to ours); name = the road
// off it (kept when the way ends on the roundabout). One road off it twice in a row (Moscow's Летняя аллея at
// площадь Космонавта Комарова, the user 2026-11-08: "the 4th" was the 3rd) - one exit, as a driver counts.
static int RoundaboutExit(const Way& w, int i, int cnt, DWORD* name)
{
    int exitNo = 0;
    const GEdge* before = NULL;   // the exit before (one without a name: never the same road)
    for (int j = i; j < cnt; j++) {
        const GEdge& g = s_g.edges[EdgeAt(w, j)];
        if (!(g.flags & 2)) {   // off it: this road names the step
            *name = g.name;
            break;
        }
        if (j == cnt - 1)
            break;   // the way ends on the roundabout
        const GEdge* off = WayOff(g.to);
        if (off) {
            exitNo += !before || !off->name || off->name != before->name;
            before = off;
        }
    }
    return exitNo;
}

// Onto a link: off a big road, else onto one. Nearly straight off it (the user 2026-11-22, MKAD's exit 105A: 14 degrees,
// told "straight") - the side of the road we leave, going on beside it, maybe a class lower (Шоссе Энтузиастов's
// service road: primary, a link back to the big road off it, then secondary - not a rival, told "straight").
static const char* RampKind(const Turn& t, const char** mod)
{
    if (!(t.g->flags & 4) || (t.p->flags & 4))
        return NULL;
    *mod = Modifier(t.turn);
    if (!strcmp(*mod, "straight") && t.stays)
        *mod = t.turn >= t.stayTurn ? "slight right" : "slight left";
    return t.p->cls <= C_TRUNK ? "off ramp" : "on ramp";
}

// Off a link onto a big road, nearly straight: the driver moves towards the road - a link joining from the right turns
// right onto it, and moves left (the user 2026-11-22: "keep right" told there).
static const char* MergeKind(const Turn& t, const char** mod)
{
    if ((t.g->flags & 4) || !(t.p->flags & 4) || t.g->cls > C_TRUNK || fabs(t.turn) >= 45)
        return NULL;
    *mod = t.turn > 0 ? "slight left" : "slight right";
    return "merge";
}

// The road just goes on: no other way, or ours the obvious one (the straightest of the rivals and ours, 10 degrees'
// slack) and the same road or nearly straight.
// Nothing to tell: no other way, or the obvious one. A sharp turn (kSharpTurn+) never: a T where the road goes on as
// itself to one side, a bend onto another road with no other way (Moscow's улица Генерала Сандалова, the user
// 2026-11-08: its two rights were not told, the voice said the left after them); a bend of the same road still is.
// A fork - ours and a road as good (no lower class) both within kForkTurn (the user 2026-11-10: every fork of roads
// alike told, keep left / right, whichever is the straighter): told, unless our road goes on by its name and the other
// is another one.
enum { kSharpTurn = 60, kForkTurn = 35 };
static bool IsFork(const Turn& t)
{
    return t.rivals && t.rivalMin < kForkTurn && fabs(t.turn) < kForkTurn;
}

static bool GoesOn(const Turn& t)
{
    bool sameRoad = t.g->name == t.p->name && Named(*t.g);
    bool gentle = fabs(t.turn) < kSharpTurn;
    if (!t.alts)
        return gentle || sameRoad;
    if (IsFork(t))
        return sameRoad && t.rivalName != t.g->name;
    bool obvious = fabs(t.turn) <= t.rivalMin + 10;
    return obvious && gentle && (sameRoad || fabs(t.turn) < 35);
}

static const char* PlainKind(const Turn& t, const char** mod)   // not at a link's end
{
    if (GoesOn(t)) {   // told only when its name changes
        *mod = "straight";
        return t.alts && t.g->name != t.p->name && Named(*t.g) ? "new name" : NULL;
    }
    if (fabs(t.turn) < 35 && t.rivals) {   // two ways ahead: keep to our side of the other
        *mod = t.turn >= t.rivalTurn ? "slight right" : "slight left";
        return "fork";
    }
    *mod = Modifier(t.turn);
    return "turn";
}

// The maneuver at a node (not onto a roundabout): its type and modifier; NULL = nothing to tell.
static const char* Kind(const Turn& t, const char** mod)
{
    if (t.p->flags & 2)
        return NULL;   // on the roundabout, or off it: told at the entry
    const char* k = RampKind(t, mod);
    if (!k)
        k = MergeKind(t, mod);
    return k ? k : PlainKind(t, mod);
}

// A step's name: its edge's; onto unnamed links - the road they lead onto (the user 2026-11-22: "Съезд направо:
// Щёлковское шоссе", not a nameless exit). The way ends on the links: their own (none).
static DWORD StepName(const Way& w, int i, int cnt)
{
    for (int j = i; j < cnt; j++) {
        const GEdge& g = s_g.edges[EdgeAt(w, j)];
        if (!(g.flags & 4) || Named(g))
            return g.name;
    }
    return s_g.edges[EdgeAt(w, i)].name;
}

// The way's heading kAheadM past the node where its edge i begins (its last when it ends before): the bearing of its
// segment there. (s_pts reused: the edge i is in the line already.)
enum { kAheadM = 250, kAheadTurn = 40 };
static double AheadBearing(const Way& w, int i, int cnt)
{
    double left = kAheadM, b = 0;
    for (int j = i; j < cnt; j++) {
        Piece pc = PieceAt(w, j, cnt);
        int n = EdgePts(pc.from, pc.e, s_pts, kPtsCap);
        if (pc.z && pc.z->seg + 2 < n)
            n = pc.z->seg + 2;   // (the way ends on its segment seg)
        for (int k = 1; k < n; k++) {
            const int* p = s_pts + (k - 1) * 2;
            double dx = (p[3] - p[1]) * s_kx, dy = (p[2] - p[0]) * 0.111195;
            b = Bearing(p[0], p[1], p[2], p[3]);
            if ((left -= sqrt(dx * dx + dy * dy)) <= 0)
                return b;
        }
    }
    return b;
}

// A fork or a ramp whose way turns off kAheadTurn+ by kAheadM on is a turn, else a fork - keep to its side (the user
// 2026-11-22: "keep to a side" is a road that branches and still leads the same way; a crossing with gentle ramps is a
// turn). The side: the junction's.
static const char* AheadKind(const char* type, const char** mod, double ahead)
{
    bool junction = !strcmp(type, "fork") || !strcmp(type, "off ramp") || !strcmp(type, "on ramp");
    if (!junction || !strcmp(*mod, "straight"))
        return type;
    bool right = strstr(*mod, "right") != NULL;
    if (fabs(ahead) < kAheadTurn) {
        *mod = right ? "slight right" : "slight left";
        return "fork";
    }
    *mod = right ? "right" : "left";
    return "turn";
}

// The step at the node where the way's edge i (pc) begins, coming by prev; b0: the edge's first bearing.
static void Maneuver(JBuf& b, bool& first, const Way& w, int i, int cnt, const Piece& pc, const Prev& prev, double b0)
{
    Turn t;
    t.p = &s_g.edges[prev.e];
    t.g = &s_g.edges[pc.e];
    t.turn = TurnOf(prev.after, b0);
    Rivals(pc.from, pc.e, prev, &t);
    int la = s_g.nodes[pc.from * 2], lo = s_g.nodes[pc.from * 2 + 1];
    if ((t.g->flags & 2) && !(t.p->flags & 2)) {   // onto a roundabout
        DWORD name = t.g->name;
        int exitNo = RoundaboutExit(w, i, cnt, &name);
        Step(b, first, "roundabout", "right", prev.after, b0, la, lo, name, exitNo, NULL);
        return;
    }
    const char* mod;
    const char* type = Kind(t, &mod);
    if (type)
        type = AheadKind(type, &mod, TurnOf(prev.after, AheadBearing(w, i, cnt)));
    if (type)
        Step(b, first, type, mod, prev.after, b0, la, lo, StepName(w, i, cnt), 0, LanesOf(prev.e));
}

// One leg's steps: depart, the maneuvers at the nodes between its edges, arrive. The line grows.
// The way's steps (first: none written before them - no comma; depart / arrive: a route's start / end - a part of a
// route joined to another (4b) has neither at the joint)
static void Steps(JBuf& b, Line& line, const Way& w, bool& first, bool depart, bool arrive)
{
    int cnt = w.same ? 1 : w.n + 2;
    double b0, b1;
    Prev prev = { 0, 0, 0 };
    for (int i = 0; i < cnt; i++) {
        Piece pc = PieceAt(w, i, cnt);
        int before = line.n;
        AddEdge(line, pc.from, pc.e, pc.a, pc.z, &b0, &b1);
        if (i == 0 && depart)
            Step(b, first, "depart", "straight", 0, b0, line.p[before * 2], line.p[before * 2 + 1],
                 s_g.edges[pc.e].name, 0, NULL);
        else if (i > 0)
            Maneuver(b, first, w, i, cnt, pc, prev, b0);
        prev.e = pc.e;
        prev.from = pc.from;
        prev.after = b1;
    }
    if (arrive)
        Step(b, first, "arrive", "straight", prev.after, 0, line.p[(line.n - 1) * 2], line.p[(line.n - 1) * 2 + 1],
             s_g.edges[prev.e].name, 0, NULL);
}

static void FreeWay(Way& w)
{
    free(w.e);
    free(w.from);
    w.e = w.from = NULL;
}

// The name of the road nearest to a point within maxM (the region's graph, as a route's snapping): false = no
// region, no road that near, or a road without a name.
bool OfflineRoadAt(int lat, int lon, double maxM, char* name, int cap)
{
    OffUseScope use;
    int pt[2] = { lat, lon };
    if (!Region(pt, 1))
        return false;
    s_kx = 0.111195 * cos(lat / 1e6 * M_PI / 180);
    Snap s;
    if (!SnapTo(lat, lon, &s) || s.distM > maxM)
        return false;
    const char* n = s_g.names + s_g.edges[s.e].name;   // "name\tref"
    int len = (int)(strchr(n, '\t') ? strchr(n, '\t') - n : strlen(n));
    if (!len || len >= cap)
        return false;
    memcpy(name, n, len);
    name[len] = 0;
    return true;
}

// The course along the snapped road, the way of it the car's (within 90 degrees of its course)
static void AlongRoad(const Snap& s, double* course)
{
    if (EdgePts(s.from, s.e, s_pts, kPtsCap) <= s.seg + 1)
        return;
    double b = SegBearing(s_pts + s.seg * 2), d = fmod(*course - b + 540, 360) - 180;
    b = d > 90 || d < -90 ? b + 180 : b;
    *course = b < 0 ? b + 360 : b >= 360 ? b - 360 : b;
}

int OfflineSnapFix(int* lat, int* lon, double* course, double maxM, double tolDeg)
{
    if (!OffTryUse())
        return -1;
    int pt[2] = { *lat, *lon }, moved = 0;
    if (Region(pt, 1)) {
        s_kx = 0.111195 * cos(*lat / 1e6 * M_PI / 180);
        s_snapCourse = tolDeg < 0 ? -1 : *course;
        s_snapTol = tolDeg;
        s_snapToll = true;
        Snap s;
        if (SnapNear(*lat, *lon, &s) && s.distM <= maxM) {
            *lat = s.lat;
            *lon = s.lon;
            if (tolDeg >= 0)
                AlongRoad(s, course);
            moved = 1;
        }
        s_snapCourse = -1;
    }
    OffUse(false);
    return moved;
}

int OfflineLimitAt(int lat, int lon, double course, double maxM)
{
    if (!OffTryUse())
        return -1;
    int pt[2] = { lat, lon }, v = 0;
    if (Region(pt, 1) && s_g.limit) {
        s_kx = 0.111195 * cos(lat / 1e6 * M_PI / 180);
        s_snapCourse = course;
        s_snapTol = kLimitTolDeg;
        s_snapToll = true;
        Snap s;
        if (SnapNear(lat, lon, &s) && s.distM <= maxM)
            v = s_g.limit[s.e];
        s_snapCourse = -1;
    }
    OffUse(false);
    return v;
}

// ---------------------------------------------------------------- the request

struct Request {         // OSRM's route request, checked once
    int    pts[2 * (kMaxVia + 2)];   // the start, the stops, the end: lat, lon pairs (1e-6 degrees)
    int    n;
    double course;       // the car's course at the start, degrees; -1 none
};

// "lon,lat" at p into pt (lat, lon); returns the next point's text (past its ';'); NULL = no comma.
static const char* ParsePoint(const char* p, int* pt)
{
    double lon = atof(p);
    const char* c = strchr(p, ',');
    if (!c)
        return NULL;
    double lat = atof(c + 1);
    pt[0] = (int)(lat * 1e6);
    pt[1] = (int)(lon * 1e6);
    p = c + 1;
    while (*p && *p != ';' && *p != '?')
        p++;
    return *p == ';' ? p + 1 : p;
}

static double Course(const char* path)   // "bearings=deg,60;..": the first one; -1 none ("bearings=,;")
{
    const char* br = strstr(path, "bearings=");
    return br && br[9] != ',' && br[9] != ';' ? atof(br + 9) : -1;
}

// "/routed-car/route/v1/driving/lon,lat;lon,lat...?...&bearings=deg,60;..." into r; false = not a route of 2+ points.
static bool ParseRequest(const char* path, Request* r)
{
    const char* p = strstr(path, "/driving/");
    if (!p)
        return false;
    p += 9;
    r->n = 0;
    while (r->n < kMaxVia + 2 && *p && *p != '?') {
        p = ParsePoint(p, r->pts + r->n * 2);
        if (!p)
            return false;
        r->n++;
    }
    r->course = Course(path);
    s_noToll = strstr(path, "exclude=toll") != NULL;   // (this request's searches)
    return r->n >= 2;
}

// ---------------------------------------------------------------- a route

static bool SnapLeg(const Request& r, int leg, Snap* sa, Snap* sb)   // the leg's ends onto roads within 2 km
{
    const int* p = r.pts + leg * 2;
    if (SnapTo(p[0], p[1], sa) && SnapTo(p[2], p[3], sb) && sa->distM <= 2000 && sb->distM <= 2000)
        return true;
    Log("offline: no road near point %d", sa->distM > 2000 ? leg : leg + 1);
    return false;
}

// The start the way the car goes (within 90 degrees of its course): returns false = only that side; true = no
// course, either side.
static bool AnyStart(Snap* s, double course)
{
    if (course < 0)
        return true;
    int np = EdgePts(s->from, s->e, s_pts, kPtsCap);
    int k = s->seg < np - 1 ? s->seg : np - 2;
    double eb = Bearing(s_pts[k * 2], s_pts[k * 2 + 1], s_pts[k * 2 + 2], s_pts[k * 2 + 3]);
    Snap f;
    if (fabs(TurnOf(course, eb)) > 90 && Flip(*s, &f))
        *s = f;
    return false;
}

static double KxAt(int lat)   // metres per 1e-6 degree of longitude at that latitude
{
    return 0.111195 * cos(lat / 1e6 * M_PI / 180);
}

// The line's metres from its point from on - each segment at its own latitude (2026-10-29: Vladivostok - Moscow at
// the start's 43 degrees counted 10465 km for ~9200)
static double LineM(const Line& line, int from)
{
    double m = 0;
    for (int i = from + 1; i < line.n; i++) {
        double dx = (line.p[i * 2 + 1] - line.p[i * 2 - 1]) * KxAt(line.p[i * 2]);
        double dy = (line.p[i * 2] - line.p[i * 2 - 2]) * 0.111195;
        m += sqrt(dx * dx + dy * dy);
    }
    return m;
}

// One leg: found, its steps written, the line grown, its time and length added; false = no road near, no way.
static bool RouteLeg(const Request& r, int leg, JBuf& b, Line& line, DWORD* totalDs, double* totalM)
{
    Snap sa, sb;
    if (!SnapLeg(r, leg, &sa, &sb))
        return false;
    bool any = leg ? true : AnyStart(&sa, r.course);
    Way w;
    memset(&w, 0, sizeof(w));
    if (!Search(sa, sb, any, &w) && (any || !Search(sa, sb, true, &w))) {   // against the course: either side
        FreeWay(w);
        return false;
    }
    if (leg)
        JPut(b, ",");
    JPut(b, "{\"steps\":[");
    int lineFrom = line.n;
    bool first = true;
    Steps(b, line, w, first, true, true);
    JPut(b, "]}");
    *totalM += LineM(line, lineFrom);
    *totalDs += w.timeDs;
    FreeWay(w);
    return true;
}

static bool RouteLegs(const Request& r, JBuf& b, Line& line, DWORD* totalDs, double* totalM)
{
    bool ok = true;
    for (int leg = 0; leg + 1 < r.n && ok; leg++)
        ok = RouteLeg(r, leg, b, line, totalDs, totalM);
    return ok;
}

static void PutGeometry(JBuf& b, const Line& line)   // the line as polyline6
{
    int plat = 0, plon = 0;
    for (int i = 0; i < line.n; i++) {
        PolyNum(b, line.p[i * 2] - plat);
        PolyNum(b, line.p[i * 2 + 1] - plon);
        plat = line.p[i * 2];
        plon = line.p[i * 2 + 1];
    }
}

static bool Answer(const Request& r, char** body, int* len, DWORD t0);

// The request's metres per microdegree of longitude: at its point nearest a pole - the A*'s estimate never over the
// truth on a long way north (the start's latitude was taken: Vladivostok's 43 degrees for a way at 55)
static double KxFor(const Request& r)
{
    int top = 0;
    for (int i = 0; i < r.n; i++)
        top = abs(r.pts[i * 2]) > top ? abs(r.pts[i * 2]) : top;
    return KxAt(top);
}

// "/routed-car/route/v1/driving/lon,lat;lon,lat...?...&bearings=deg,60;..." -> an OSRM answer, or false (no region
// holds the points, no road near, no way): then OSRM is asked.
bool OfflineRoute(const char* path, char** body, int* len)
{
    OffUseScope use;
    Request r;
    if (!ParseRequest(path, &r))
        return false;
    DWORD t0 = GetTickCount();
    OfflineSearchDrop();   // (the search's index pages out of the graph's way - the user's Shturmann 2026-10-31: a
                           // 115 km way in Moscow's oblast ran out of memory)
    return Region(r.pts, r.n) && Answer(r, body, len, t0);
}

static bool AnyGraph(const wchar_t* path, void*)   // OffRegion's test: a graph there
{
    GHead h;
    return ReadHead(path, &h);
}

// ---------------------------------------------------------------- 4b: the regions' roads at the ends, the trunk between

// The trunk joined this far from an end (straight; a third of the whole way when shorter), inside that end's region:
// the region's roads take the car from its own street to the trunk, the trunk takes it on (a trunk road is in the
// region's graph too - their nodes at the same places).
enum { kJoinM = 25000 };

static bool RegionBox(const int* pt, int* box)   // the box of the region holding the point (its graph's head)
{
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    GHead h;
    if (!OfflineDir(pt, 1, dir))
        return false;
    _snwprintf(path, MAX_PATH, L"%s\\route.grf", dir);
    path[MAX_PATH - 1] = 0;
    if (!ReadHead(path, &h))
        return false;
    memcpy(box, &h.minLat, 4 * sizeof(int));
    return true;
}

static double StraightM(const int* a, const int* b)
{
    double dx = (b[1] - a[1]) * s_kx, dy = (b[0] - a[0]) * 0.111195;
    return sqrt(dx * dx + dy * dy);
}

static const int* NodeAfter(const Way& w, int i, int cnt)   // the node the way's piece i ends at
{
    return s_g.nodes + s_g.edges[PieceAt(w, i, cnt).e].to * 2;
}

// The joint for an end (pt, its region's box): the way's node after piece i, from the end inwards (dir +1 from the
// start, -1 from the end) - the first one joinM away, or the last one in the box before it; -1: none.
static int Joint(const Way& w, int cnt, const int* pt, const int* box, int dir, double joinM)
{
    int inside = -1;
    for (int k = 0; k < cnt - 1; k++) {
        int i = dir > 0 ? k : cnt - 2 - k;
        const int* n = NodeAfter(w, i, cnt);
        if (!OffInside(box, n[0], n[1]))
            return inside;
        inside = i;
        if (StraightM(pt, n) >= joinM)
            return i;
    }
    return -1;
}

static int JointOf(const Way& w, int cnt, const int* pt, int dir, double joinM)   // -1: no region there, no joint
{
    int box[4];
    return RegionBox(pt, box) ? Joint(w, cnt, pt, box, dir, joinM) : -1;
}

static Snap NodeSnap(const Way& w, int piece, int cnt, bool atStart)   // a piece's start (or end) node as a snap
{
    Piece pc = PieceAt(w, piece, cnt);
    const GEdge& g = s_g.edges[pc.e];
    Snap s;
    memset(&s, 0, sizeof(s));
    s.e = pc.e;
    s.from = pc.from;
    s.seg = atStart ? 0 : g.ngeom;
    s.t = atStart ? 0 : 1;
    const int* n = s_g.nodes + (atStart ? pc.from : g.to) * 2;
    s.lat = n[0];
    s.lon = n[1];
    return s;
}

static DWORD WayDs(const Way& m)   // a way's time, its end edges' parts and its whole ones
{
    if (m.same)
        return Part(s_g.edges[m.a.e], m.b.t - m.a.t);
    DWORD ds = Part(s_g.edges[m.a.e], 1 - m.a.t) + Part(s_g.edges[m.b.e], m.b.t);
    for (int i = 0; i < m.n; i++)
        ds += s_g.edges[m.e[i]].timeDs;
    return ds;
}

// The way between the joints (k1: after its piece k1, -1 its start; k2: after its piece k2, -1 its end): its pieces
// k1 + 1 .. k2 - its edges' arrays shared with w (not freed); false: nothing between.
static bool Between(const Way& w, int cnt, int k1, int k2, Way* m)
{
    int p0 = k1 < 0 ? 0 : k1 + 1, p1 = k2 < 0 ? cnt - 1 : k2;
    if (w.same || p0 > p1)
        return false;
    memset(m, 0, sizeof(*m));
    m->a = k1 < 0 ? w.a : NodeSnap(w, p0, cnt, true);
    m->b = k2 < 0 ? w.b : NodeSnap(w, p1, cnt, false);
    m->same = p0 == p1;
    m->n = m->same ? 0 : p1 - p0 - 1;
    m->e = w.e + p0;       // pieces p0 + 1 .. p1 - 1 = w.e[p0 .. p1 - 2]
    m->from = w.from + p0;
    m->timeDs = WayDs(*m);
    return true;
}

static bool RegionSnaps(const int* a, const int* b, Snap* sa, Snap* sb)   // a region holding both, within 2 km
{
    int pts[4] = { a[0], a[1], b[0], b[1] };
    return Region(pts, 2) && SnapTo(a[0], a[1], sa) && SnapTo(b[0], b[1], sb) && sa->distM <= 2000 &&
           sb->distM <= 2000;
}

// A region's part: from a to b on the region's roads, its steps after the others
static bool RegionPart(const int* a, const int* b, double course, JBuf& out, bool& first, Line& line, DWORD* ds,
                       bool depart, bool arrive)
{
    Snap sa, sb;
    if (!RegionSnaps(a, b, &sa, &sb))
        return false;
    bool any = depart ? AnyStart(&sa, course) : true;
    Way w;
    memset(&w, 0, sizeof(w));
    bool ok = Search(sa, sb, any, &w) || (!any && Search(sa, sb, true, &w));
    if (ok) {
        Steps(out, line, w, first, depart, arrive);
        *ds += w.timeDs;
    }
    FreeWay(w);
    return ok;
}

struct Joined {           // the trunk's part (written first: the joints come from it), then the regions' around it
    JBuf  steps;
    Line  line;
    DWORD ds;
    int   j1[2], j2[2];   // the joints
    bool  start, end;     // a region's part at the start / the end
};

static bool TrunkWay(const int* s, const int* e, Way* w)   // the trunk's way between the ends' nearest trunk roads
{
    Snap sa, sb;
    memset(w, 0, sizeof(*w));
    return SnapTo(s[0], s[1], &sa) && SnapTo(e[0], e[1], &sb) && Search(sa, sb, true, w);
}

// The way's joints at the start (k1) and the end (k2), -1 where none; false - they cross (a short way)
static bool Joints(const Way& w, const int* s, const int* e, int* cnt, int* k1, int* k2)
{
    *cnt = w.same ? 1 : w.n + 2;
    double joinM = StraightM(s, e) / 3 < kJoinM ? StraightM(s, e) / 3 : kJoinM;
    *k1 = JointOf(w, *cnt, s, 1, joinM);
    *k2 = JointOf(w, *cnt, e, -1, joinM);
    return *k1 < 0 || *k2 < 0 || *k1 < *k2;
}

// The trunk's way start - end (the trunk graph loaded), its joints, its part between them written
static bool TrunkPart(const Request& r, Joined* j)
{
    const int* s = r.pts, *e = r.pts + (r.n - 1) * 2;
    Way w, m;
    int cnt, k1, k2;
    bool ok = TrunkWay(s, e, &w) && Joints(w, s, e, &cnt, &k1, &k2) && Between(w, cnt, k1, k2, &m);
    if (ok) {
        bool first = true;
        j->start = k1 >= 0;
        j->end = k2 >= 0;
        j->j1[0] = m.a.lat, j->j1[1] = m.a.lon;
        j->j2[0] = m.b.lat, j->j2[1] = m.b.lon;
        Steps(j->steps, j->line, m, first, !j->start, !j->end);
        j->ds = m.timeDs;
    }
    FreeWay(w);
    return ok;
}

// The parts in order into one leg's steps and one line: the start's region, the trunk's, the end's region
static bool JoinParts(const Request& r, Joined& j, JBuf& b, Line& line, DWORD* ds)
{
    bool first = true, ok = !j.start || RegionPart(r.pts, j.j1, r.course, b, first, line, ds, true, false);
    if (ok && j.steps.n) {
        JPut(b, first ? "" : ",");
        JPut(b, j.steps.p, j.steps.n);
        first = false;
    }
    for (int i = 0; ok && i < j.line.n; i++)
        LineAdd(line, j.line.p[i * 2], j.line.p[i * 2 + 1]);
    return ok && (!j.end || RegionPart(j.j2, r.pts + 2, -1, b, first, line, ds, false, true));
}

// The answer's end (its legs written up to close): the duration, the length, the line; false - not found (freed)
static bool Finish(JBuf& b, Line& line, bool ok, const char* close, DWORD ds, char** body, int* len, DWORD t0)
{
    ok = ok && line.n >= 2 && b.p;
    double m = ok ? LineM(line, 0) : 0;
    if (ok) {
        JPutf(b, "%s,\"duration\":%.1f,\"distance\":%.1f,\"geometry\":\"", close, ds / 10.0, m);
        PutGeometry(b, line);
        JPut(b, "\"}]}");
        Log("offline: route %d points, %.1f km, %lu min, %lu ms", line.n, m / 1000, ds / 600, GetTickCount() - t0);
        *body = b.p;
        *len = b.n;
    } else {
        free(b.p);
        Log("offline: no route (%lu ms)", GetTickCount() - t0);
    }
    free(line.p);
    return ok;
}

// The route start - end: the start's region to the trunk, the trunk, the trunk to the end's region (each when there),
// one leg; false - no trunk way, a region's part not found (then the trunk alone).
static bool JoinedRoute(const Request& r, char** body, int* len, DWORD t0)
{
    Joined j;
    memset(&j, 0, sizeof(j));
    if (r.n != 2 || !TrunkPart(r, &j) || (!j.start && !j.end)) {
        free(j.steps.p);
        free(j.line.p);
        return false;
    }
    JBuf b = { NULL, 0, 0 };
    Line line = { NULL, 0, 0 };
    DWORD ds = j.ds;
    JPut(b, "{\"code\":\"Ok\",\"routes\":[{\"legs\":[{\"steps\":[");
    bool ok = JoinParts(r, j, b, line, &ds);
    free(j.steps.p);
    free(j.line.p);
    return Finish(b, line, ok, "]}]", ds, body, len, t0);
}

// 4b (the user 2026-10-29): a route no region holds, asked when OSRM did not answer (no internet) - over the trunk
// roads of Russia and the CIS (OSMapsData\trunk\trunk.grf: motorway / trunk / primary, offline/make_graph.py TRUNK),
// from the trunk road nearest the start to the one nearest the end (SnapTo: within 9 x 9 of its 0.2 degree cells),
// joined to the start's and the end's regions' roads when they are on the card (JoinedRoute), else the trunk alone.
void OfflineDrop()
{
    OffUseScope use;
    Unload();
    OfflineSearchDrop();
}

bool OfflineHasTrunk()   // the trunk roads' graph on a card (else no way between the regions without the internet)
{
    wchar_t dir[MAX_PATH];
    return OffRegion(L"trunk.grf", AnyGraph, NULL, dir);
}

bool OfflineTrunkRoute(const char* path, char** body, int* len)
{
    OffUseScope use;
    Request r;
    wchar_t dir[MAX_PATH], file[MAX_PATH];
    if (!ParseRequest(path, &r) || !OffRegion(L"trunk.grf", AnyGraph, NULL, dir))
        return false;
    DWORD t0 = GetTickCount();
    OfflineSearchDrop();
    _snwprintf(file, MAX_PATH, L"%s\\trunk.grf", dir);
    file[MAX_PATH - 1] = 0;
    if (!Load(file))
        return false;
    s_kx = KxFor(r);
    return JoinedRoute(r, body, len, t0) || (Load(file) && Answer(r, body, len, t0));
}

static bool Answer(const Request& r, char** body, int* len, DWORD t0)   // the route on the graph loaded
{
    s_kx = KxFor(r);
    JBuf b = { NULL, 0, 0 };
    Line line = { NULL, 0, 0 };
    JPut(b, "{\"code\":\"Ok\",\"routes\":[{\"legs\":[");
    DWORD totalDs = 0;
    double totalM = 0;
    bool ok = RouteLegs(r, b, line, &totalDs, &totalM);
    return Finish(b, line, ok, "]", totalDs, body, len, t0);
}
