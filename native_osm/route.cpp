#include "yamaps.h"
#include "lang.h"
#include "voice.h"
#include "segpick.h"
#include "vroute.h"   // VestaCore: the line shared (GpsSim)

// Search and route over OSM data on public servers (2026-10-26): Photon (komoot, HTTPS) finds places by text
// (Russian abroad also Nominatim: geocode.h),
// OSRM of FOSSGIS (routing.openstreetmap.de, plain HTTP) lays the car route. The user's choice was Valhalla, but
// FOSSGIS's Valhalla and both OSRM servers speak TLS 1.3 only, BearSSL has 1.2 at most; FOSSGIS's OSRM answers
// plain HTTP too. OSRM has no Russian text: the instructions are made here from the maneuver and the street.
// One request at a time through the download thread (NetApi), counted in g_cfg.apiCount against apiLimit a day.
// The guidance: each GPS fix is put on the route line - the next maneuver and the distance to it; off the line
// for a while - a new route from here (not more often than kRerouteMs).

static const char* kPhoton   = "photon.komoot.io";
static const char* kNominatim = "nominatim.openstreetmap.org";   // Russian names abroad (geocode.h)
static const char* kOsrm     = "routing.openstreetmap.de";   // its car profile: /routed-car
static const int    kMaxHits      = 7;
static const double kOffM         = 50;     // farther from the line than this ...
static const int    kOffFixes     = 4;      // ... this many fixes in a row: off the route
enum { kWinBack = 10, kWinAhead = 200 };    // the car looked for on these pieces of the line around where it was
static const double kTieM         = 8;      // pieces this much farther than the nearest: still "as near" (SegPick)
static const DWORD  kRerouteMs    = 15000;  // a new route not more often
static const double kArriveM      = 30;     // the destination this close: arrived
static const DWORD  kArrivedMs    = 10000;  // "Вы приехали" this long, then the route gone (the user 2026-11-03)
static DWORD        s_arriveTick;
static int          s_serial;       // the router's answers taken (RouteInfo::serial)


// ---------------------------------------------------------------- requests

static bool Budget()
{
    if (g_cfg.apiCount >= g_cfg.apiLimit) {
        Log("route: the day's limit of search / route requests (%d) is reached", g_cfg.apiLimit);
        return false;
    }
    g_cfg.apiCount++;
    return true;
}

// ---------------------------------------------------------------- search

static int       s_searchState;
static DWORD     s_searchSeq;
static SearchHit s_hits[kMaxHits];
static int       s_hitCount;
static char      s_searchQ[600];           // the query asked (URL-encoded): Nominatim asked it again
static double    s_searchLon, s_searchLat;  // near this

void SearchStart(const wchar_t* q, double lon, double lat)
{
    char u[256], path[900];
    if (!WideCharToMultiByte(CP_UTF8, 0, q, -1, u, sizeof(u), NULL, NULL) || !u[0])
        return;
    if (!Budget()) {
        s_searchState = SEARCH_FAIL;
        return;
    }
    UrlEncode(u, s_searchQ, sizeof(s_searchQ));
    s_searchLon = lon;
    s_searchLat = lat;
    // near the car first (the bias), in the interface's language (geocode.h)
    GeoSearchPath(GEO_PHOTON, s_searchQ, kMaxHits, lon, lat, LangCode(), path, sizeof(path));
    s_searchSeq = NetApi(API_SEARCH, kPhoton, true, path);
    s_searchState = SEARCH_BUSY;
    s_hitCount = 0;
}

int SearchState() { return s_searchState; }
int SearchCount() { return s_hitCount; }
const SearchHit* SearchGet(int i) { return i >= 0 && i < s_hitCount ? &s_hits[i] : NULL; }

static void NominatimSearchPath(char* path, int cap)   // the search asked in Russian (the last query, its place)
{
    GeoSearchPath(GEO_NOMINATIM, s_searchQ, kMaxHits, s_searchLon, s_searchLat, "", path, cap);
}

// Nominatim's hits in place of Photon's; none: Photon's answer stays
static void UseRu(const SearchHit* ru, int n)
{
    if (n) {
        memcpy(s_hits, ru, n * sizeof(SearchHit));
        s_hitCount = n;
    }
    s_searchState = SEARCH_DONE;
}

// Photon's answer (or the offline index's); Russian with no Russian name near: Nominatim asked too (its answer to the
// same question kept: geocode.h, its usage policy)
static void OnSearch(const char* body)
{
    s_hitCount = GeoParse(body, s_hits, kMaxHits);
    s_searchState = SEARCH_DONE;
    if (!GeoAskNominatim(LangCode(), s_hits, s_hitCount, s_searchLon, s_searchLat))
        return;
    char path[900];
    NominatimSearchPath(path, sizeof(path));
    SearchHit ru[kMaxHits];
    int n;
    if (GeoCacheGet(path, ru, kMaxHits, &n))
        UseRu(ru, n);
    else if (Budget()) {
        s_searchSeq = NetApi(API_SEARCH_RU, kNominatim, true, path);
        s_searchState = SEARCH_BUSY;
    }
}

static void OnSearchRu(const char* body)   // Nominatim's answer (NULL: it failed)
{
    SearchHit ru[kMaxHits];
    int n = body ? GeoParse(body, ru, kMaxHits) : 0;
    if (body) {
        char path[900];
        NominatimSearchPath(path, sizeof(path));
        GeoCachePut(path, ru, n);
    }
    UseRu(ru, n);
}

// ---------------------------------------------------------------- route

// The plan (the route editor's fields): from (the car or a place), up to kMaxVia stops on the way, to. Stops the
// car has passed leave the plan, so a new route (off the line) goes only through the ones ahead.
static RoutePlan s_plan;

struct Maneuver {
    int     shape;          // its point on the line
    int     turn;           // RouteInfo::turn
    bool    complex;        // a fork, a ramp, a roundabout, a merge (JunctionComplex: the junction card)
    LaneSet lanes;          // the lanes before it (lanes.h)
    int     act;            // what to say (VA_*)
    wchar_t text[112];
};

static int       s_state;
static DWORD     s_routeSeq;
static double*   s_pts;          // lon, lat pairs
static float*    s_cum;          // metres from the start to each point
static int       s_np;
static Maneuver* s_man;
static int       s_nm;
static int       s_viaShape[kMaxVia];   // the plan's stops on the line (at the time of the route)
static int       s_nViaShape;
static double    s_timeS;        // the route's time, s (the rest: in proportion to the distance)
static int       s_seg;          // the line's segment the car is on
static double    s_along;        // metres from the start to the car
static int       s_offFixes;
static bool      s_off;
static DWORD     s_reqTick;
static DWORD     s_sig;
static wchar_t   s_stateText[64];
static double    s_gpsLon, s_gpsLat;   // the last fix (a new route from the car)
static bool      s_gpsHave;
// Alternatives (the user's wish 2026-10-26): a route without stops is asked with up to two more; while the driver
// chooses, the answer is kept (the chosen one is read from it again) with each one's line, time and length.
static bool      s_wantAlts;
// The preview (the user 2026-11-24: offline there was no "ПОЕХАЛИ", the route at once and its view too far): the
// answer to a route the driver started is kept for the preview even with one route (offline, or with stops); a new
// route off the line goes on at once.
static bool      s_preview;
static char*     s_altBody;
static int       s_nalt, s_cur;
static double*   s_altPts[3];
static int       s_altNp[3];
static double    s_altTime[3], s_altDist[3];

RoutePlan* RoutePlanGet() { return &s_plan; }

void RouteAltsDone()
{
    free(s_altBody);
    s_altBody = NULL;
    for (int i = 0; i < 3; i++) {
        free(s_altPts[i]);
        s_altPts[i] = NULL;
    }
    if (s_nalt)
        s_sig++;
    s_nalt = 0;
}

int RouteAlts() { return s_nalt; }
int RouteAltCur() { return s_cur; }

bool RouteAltGet(int k, const double** ll, int* np, double* timeS, double* distM)
{
    if (k < 0 || k >= s_nalt)
        return false;
    *ll = s_altPts[k];
    *np = s_altNp[k];
    *timeS = s_altTime[k];
    *distM = s_altDist[k];
    return true;
}

static void FreeRoute()
{
    free(s_pts);
    free(s_cum);
    free(s_man);
    s_pts = NULL;
    s_cum = NULL;
    s_man = NULL;
    s_np = s_nm = s_nViaShape = 0;
}

// The request for the plan: from the car (fromLon / fromLat) or the plan's place, its stops, its end.
static void Ask(double fromLon, double fromLat, double course)
{
    if (!Budget()) {
        s_state = s_np ? s_state : ROUTE_FAIL;
        wcscpy(s_stateText, Tr(L"Лимит запросов на сегодня"));
        s_sig++;
        return;
    }
    char head[48] = "", path[600];
    int n = _snprintf(path, sizeof(path), "/routed-car/route/v1/driving/%.6f,%.6f", fromLon, fromLat);
    for (int i = 0; i < s_plan.nvia && n > 0; i++)
        n += _snprintf(path + n, sizeof(path) - n, ";%.6f,%.6f", s_plan.via[i].lon, s_plan.via[i].lat);
    if (n > 0)
        n += _snprintf(path + n, sizeof(path) - n, ";%.6f,%.6f?overview=full&geometries=polyline6&steps=true",
                       s_plan.to.lon, s_plan.to.lat);
    if (n > 0 && s_wantAlts && !s_plan.nvia)
        n += _snprintf(path + n, sizeof(path) - n, "&alternatives=2");
    if (n > 0 && course >= 0) {   // the way the car goes: no route starting with a U-turn; the rest - any
        n += _snprintf(path + n, sizeof(path) - n, "&bearings=%d,60", (int)course);
        for (int i = 0; i <= s_plan.nvia && n > 0; i++)
            n += _snprintf(path + n, sizeof(path) - n, ";");
    }
    if (n > 0 && g_cfg.noToll)   // (the unit's graphs keep off them; OSRM's servers cannot: net.cpp)
        n += _snprintf(path + n, sizeof(path) - n, "&exclude=toll");
    (void)head;
    path[sizeof(path) - 1] = 0;
    s_wantAlts = false;   // (asked once: a new route off the line takes the best one)
    s_routeSeq = NetApi(API_ROUTE, kOsrm, false, path);
    s_reqTick = GetTickCount();
    if (!s_np)
        s_state = ROUTE_BUSY;
    s_sig++;
}

// The plan kept for the next start (resume.cpp): written as a route starts or changes, gone as it ends
void RouteKeep(bool on)
{
    wchar_t path[MAX_PATH];
    PathInDir(path, L"route.txt");
    if (on)
        ResumeSave(&s_plan, path);
    else
        ResumeDrop(path);
}

bool RouteKept(RoutePlan* p)
{
    wchar_t path[MAX_PATH];
    PathInDir(path, L"route.txt");
    return ResumeLoad(p, path);
}

static void FromPlan(double gpsLon, double gpsLat, double course, bool gpsValid)
{
    RouteKeep(true);
    if (s_plan.from.kind == PL_GPS)
        Ask(gpsLon, gpsLat, gpsValid ? course : -1);
    else
        Ask(s_plan.from.lon, s_plan.from.lat, -1);
}

bool RouteStart(double gpsLon, double gpsLat, double course, bool gpsValid)
{
    if (s_plan.to.kind != PL_PLACE || s_plan.from.kind == PL_NONE || (s_plan.from.kind == PL_GPS && !gpsValid))
        return false;
    FreeRoute();
    RouteAltsDone();
    s_wantAlts = s_preview = true;
    s_off = false;
    s_offFixes = 0;
    s_stateText[0] = 0;
    Log("route: to %.5f,%.5f, %d stops, from %s", s_plan.to.lat, s_plan.to.lon, s_plan.nvia,
        s_plan.from.kind == PL_GPS ? "the car" : "a place");
    FromPlan(gpsLon, gpsLat, course, gpsValid);
    return true;
}

void RouteTo(const SearchHit* to, double fromLon, double fromLat, double course)
{
    memset(&s_plan, 0, sizeof(s_plan));
    s_plan.to.kind = PL_PLACE;
    wcscpy(s_plan.to.name, to->name);
    s_plan.to.lon = to->lon;
    s_plan.to.lat = to->lat;
    // the search's own start: the car when it has a fix, the map's center otherwise
    s_plan.from.kind = course == -2 ? PL_PLACE : PL_GPS;
    s_plan.from.lon = fromLon;
    s_plan.from.lat = fromLat;
    wcscpy(s_plan.from.name, Tr(L"Центр карты"));
    RouteStart(fromLon, fromLat, course < 0 ? -1 : course, true);
}

// A stop added while a route is on: put where it lengthens the way least (straight lines: the car - the stops -
// the end), then a new route.
static double Dist(double lon0, double lat0, double lon1, double lat1)
{
    double kx = 111320 * cos(lat0 * M_PI / 180), dx = (lon1 - lon0) * kx, dy = (lat1 - lat0) * 110540;
    return sqrt(dx * dx + dy * dy);
}

void RouteAddVia(const RoutePlace& p, double gpsLon, double gpsLat, double course, bool gpsValid)
{
    if (s_plan.nvia >= kMaxVia)
        return;
    double sx = s_plan.from.kind == PL_GPS && gpsValid ? gpsLon : s_plan.from.lon;
    double sy = s_plan.from.kind == PL_GPS && gpsValid ? gpsLat : s_plan.from.lat;
    int best = 0;
    double bestAdd = 1e18;
    for (int i = 0; i <= s_plan.nvia; i++) {   // between point i-1 (or the start) and point i (or the end)
        const RoutePlace& a = i ? s_plan.via[i - 1] : s_plan.from;
        const RoutePlace& b = i < s_plan.nvia ? s_plan.via[i] : s_plan.to;
        double ax = i ? a.lon : sx, ay = i ? a.lat : sy;
        double add = Dist(ax, ay, p.lon, p.lat) + Dist(p.lon, p.lat, b.lon, b.lat) - Dist(ax, ay, b.lon, b.lat);
        if (add < bestAdd) {
            bestAdd = add;
            best = i;
        }
    }
    for (int i = s_plan.nvia; i > best; i--)
        s_plan.via[i] = s_plan.via[i - 1];
    s_plan.via[best] = p;
    s_plan.nvia++;
    Log("route: a stop added as %d of %d", best + 1, s_plan.nvia);
    RouteAltsDone();
    s_off = false;
    s_offFixes = 0;
    FromPlan(gpsLon, gpsLat, course, gpsValid);
}

void RouteClear()   // (the user's: the route off)
{
    RouteKeep(false);
    FreeRoute();
    RouteAltsDone();
    s_state = ROUTE_NONE;
    s_routeSeq = 0;
    s_sig++;
}

// ---- a place's name by its point (Photon's reverse; Russian abroad: Nominatim's): the editor shows an address, not
// the coordinates
struct Lookup { DWORD seq; double lon, lat; };
static Lookup s_rev[4];   // the lookups under way, by their sequence numbers
static int    s_revNext;

void PlaceLookup(const RoutePlace& p)
{
    if (!Budget())
        return;
    char path[160];
    GeoReversePath(GEO_PHOTON, p.lon, p.lat, LangCode(), path, sizeof(path));
    Lookup& l = s_rev[s_revNext];
    s_revNext = (s_revNext + 1) % 4;
    l.lon = p.lon;
    l.lat = p.lat;
    l.seq = NetApi(API_REVERSE, kPhoton, true, path);
}

static SearchHit s_revHit;   // the last place named, at the point asked (the long press's card: PlaceNamed)
static bool      s_revGot;

bool PlaceNamed(double lon, double lat, SearchHit* h)
{
    if (!s_revGot || s_revHit.lon != lon || s_revHit.lat != lat)
        return false;
    *h = s_revHit;
    return true;
}

static void NamedAt(const SearchHit& h, double lon, double lat)   // the point's address found
{
    s_revHit = h;
    s_revHit.lon = lon;
    s_revHit.lat = lat;
    s_revGot = true;
    RoutePlace* all[kMaxVia + 2] = { &s_plan.from, &s_plan.to, &s_plan.via[0], &s_plan.via[1], &s_plan.via[2] };
    for (int i = 0; i < kMaxVia + 2; i++)
        if (all[i]->kind == PL_PLACE && all[i]->lon == lon && all[i]->lat == lat) {
            wcsncpy(all[i]->name, h.name, 79);
            all[i]->name[79] = 0;
        }
    s_sig++;
}

// An address's answer: Photon's (or the offline index's) - Russian with no Russian name there: Nominatim's asked,
// the lookup waits for it; Nominatim's (ru)
static void OnReverse(const char* body, Lookup& l, bool ru)
{
    SearchHit h;
    int n = GeoParse(body, &h, 1);
    char path[160];
    GeoReversePath(GEO_NOMINATIM, l.lon, l.lat, "", path, sizeof(path));
    if (ru)
        GeoCachePut(path, &h, n);
    SearchHit kept;
    int nk;
    if (!ru && GeoAskNominatim(LangCode(), &h, n, l.lon, l.lat)) {
        if (!GeoCacheGet(path, &kept, 1, &nk)) {
            if (Budget())
                l.seq = NetApi(API_REVERSE_RU, kNominatim, true, path);
        } else if (nk) {   // (asked before)
            h = kept;
            n = 1;
        }
    }
    if (n)
        NamedAt(h, l.lon, l.lat);
}

// Local metres around a latitude (the route's scale: an equirectangular plane is enough).
static double s_kx = 111320, s_ky = 110540;

static void Plane(double lat)
{
    s_kx = 111320 * cos(lat * M_PI / 180);
}

// OSRM's line (geometries=polyline6): Google's polyline encoding with 6 digits.
static int Decode(const char* s, double* out, int max)
{
    int n = 0;
    long lat = 0, lon = 0;
    while (*s && n < max) {
        long v[2];
        for (int k = 0; k < 2; k++) {
            long r = 0;
            int shift = 0, b;
            do {
                b = *s ? *s++ - 63 : 0;
                r |= (long)(b & 0x1f) << shift;
                shift += 5;
            } while (b >= 0x20);
            v[k] = r & 1 ? ~(r >> 1) : r >> 1;
        }
        lat += v[0];
        lon += v[1];
        out[n * 2] = lon / 1e6;
        out[n * 2 + 1] = lat / 1e6;
        n++;
    }
    return n;
}

// OSRM's maneuver (step.maneuver) -> RouteInfo::turn
static int Turn(const char* m, const char* type, const char* mod, bool stop)
{
    if (!strcmp(type, "arrive"))
        return stop ? 997 : 999;
    if (!strcmp(type, "roundabout") || !strcmp(type, "rotary") || !strcmp(type, "roundabout turn"))
        return 998;
    if (!strcmp(mod, "uturn"))
        return strcmp(type, "turn") ? 180 : -180;
    double a = JNum(JKey(m, "bearing_before"), -1), b = JNum(JKey(m, "bearing_after"), -1);
    if (a < 0 || b < 0)
        return 0;
    int t = (int)(b - a);
    while (t > 180)
        t -= 360;
    while (t < -180)
        t += 360;
    return t;
}

static const wchar_t* Side(const char* mod)   // "направо" / "налево" ... by OSRM's modifier
{
    if (!strcmp(mod, "right"))        return Tr(L"направо");
    if (!strcmp(mod, "left"))         return Tr(L"налево");
    if (!strcmp(mod, "slight right")) return Tr(L"плавно направо");
    if (!strcmp(mod, "slight left"))  return Tr(L"плавно налево");
    if (!strcmp(mod, "sharp right"))  return Tr(L"резко направо");
    if (!strcmp(mod, "sharp left"))   return Tr(L"резко налево");
    if (!strcmp(mod, "uturn"))        return Tr(L"на разворот");
    return Tr(L"прямо");
}

static const wchar_t* Keep(const char* mod)   // "правее" / "левее" for forks and lanes
{
    return strstr(mod, "right") ? Tr(L"правее") : strstr(mod, "left") ? Tr(L"левее") : Tr(L"прямо");
}

// The instruction of a step, as a driver says it: what to do, then onto which road.
static void Instruction(const char* step, const char* m, const char* type, const char* mod, bool stop, wchar_t* out,
                        int cap)
{
    wchar_t name[80], ref[32], road[120] = L"";
    JWide(JKey(step, "name"), name, 80);
    JWide(JKey(step, "ref"), ref, 32);
    if (name[0] && ref[0])
        _snwprintf(road, 120, L"%s (%s)", name, ref);
    else
        wcscpy(road, name[0] ? name : ref);
    road[119] = 0;
    wchar_t act[64];
    if (!strcmp(type, "depart"))
        wcscpy(act, Tr(L"Начало маршрута"));
    else if (!strcmp(type, "arrive"))
        wcscpy(act, stop ? Tr(L"Промежуточная точка") : Tr(L"Вы у цели"));
    else if (!strcmp(type, "roundabout") || !strcmp(type, "rotary")) {
        int exit = (int)JNum(JKey(m, "exit"), 0);
        if (exit > 0)
            _snwprintf(act, 64, Tr(L"На кольце %d-й съезд"), exit);
        else
            wcscpy(act, Tr(L"Въезд на кольцо"));
    } else if (!strcmp(type, "exit roundabout") || !strcmp(type, "exit rotary"))
        wcscpy(act, Tr(L"Съезд с кольца"));
    else if (!strcmp(type, "fork") || !strcmp(type, "use lane"))
        _snwprintf(act, 64, Tr(L"Держитесь %s"), Keep(mod));
    else if (!strcmp(type, "merge"))
        _snwprintf(act, 64, Tr(L"Перестройтесь %s"), Keep(mod));
    else if (!strcmp(type, "on ramp"))
        _snwprintf(act, 64, Tr(L"Въезд %s"), Side(mod));
    else if (!strcmp(type, "off ramp"))
        _snwprintf(act, 64, Tr(L"Съезд %s"), Side(mod));
    else if (!strcmp(type, "end of road"))
        _snwprintf(act, 64, Tr(L"В конце дороги %s"), Side(mod));
    else if (!strcmp(mod, "uturn"))
        wcscpy(act, Tr(L"Развернитесь"));
    else if (!strcmp(mod, "straight") || !mod[0] || !strcmp(type, "new name"))
        wcscpy(act, !strcmp(type, "new name") ? Tr(L"Продолжайте") : Tr(L"Прямо"));
    else
        _snwprintf(act, 64, Tr(L"Поверните %s"), Side(mod));
    act[63] = 0;
    if (road[0] && strcmp(type, "arrive"))
        _snwprintf(out, cap, L"%s: %s", act, road);
    else
        _snwprintf(out, cap, L"%s", act);
    out[cap - 1] = 0;
}

// A route's line (its encoded length is a bound of the point count: each point >= 2 characters); 0 = none.
static int Line(const char* route, double** out)
{
    *out = NULL;
    const char* geom = JKey(route, "geometry");
    if (!geom || *geom != '"')
        return 0;
    const char* end = JSkip(geom);
    int cap = (int)(end - geom) / 2 + 2;
    char* enc = (char*)malloc(end - geom + 1);
    double* pts = (double*)malloc(cap * 2 * sizeof(double));
    if (!enc || !pts) {
        free(enc);
        free(pts);
        return 0;
    }
    JStr(geom, enc, (int)(end - geom) + 1);
    int np = Decode(enc, pts, cap);
    free(enc);
    *out = pts;
    return np;
}

static const char* RouteN(const char* body, int k)
{
    const char* r = JFirst(JKey(body, "routes"));
    for (int i = 0; i < k && r; i++)
        r = JNext(r);
    return r;
}

// A route's time: the server's (OSRM or the region's graph), the city's traffic lights added - UrbanDelayS of each
// step (OSRM's); the region's graph gives the steps no times - then of the whole route by its average speed
static double RouteTime(const char* route)
{
    double t = JNum(JKey(route, "duration"), 0), add = 0;
    bool timed = false;
    for (const char* lg = JFirst(JKey(route, "legs")); lg; lg = JNext(lg))
        for (const char* st = JFirst(JKey(lg, "steps")); st; st = JNext(st)) {
            double ds = JNum(JKey(st, "duration"), 0);
            timed = timed || ds > 0;
            add += UrbanDelayS(JNum(JKey(st, "distance"), 0), ds);
        }
    return t + (timed ? add : UrbanDelayS(JNum(JKey(route, "distance"), 0), t));
}

static void OnRoute(const char* body, int k)
{
    char code[32];
    JStr(JKey(body, "code"), code, sizeof(code));
    const char* route = RouteN(body, k);
    double* pts;
    int np = strcmp(code, "Ok") ? 0 : Line(route, &pts);
    if (!np) {
        Log("route: no route: %s", code);
        if (!s_np)
            s_state = ROUTE_FAIL;
        wcscpy(s_stateText, Tr(L"Маршрут не найден"));
        return;
    }
    const char* legs = JKey(route, "legs");
    int nm = 0;
    for (const char* lg = JFirst(legs); lg; lg = JNext(lg))
        for (const char* st = JFirst(JKey(lg, "steps")); st; st = JNext(st))
            nm++;
    float* cum = (float*)malloc((np > 0 ? np : 1) * sizeof(float));
    Maneuver* man = (Maneuver*)malloc((nm ? nm : 1) * sizeof(Maneuver));
    if (np < 2 || !cum || !man) {
        free(pts);
        free(cum);
        free(man);
        return;
    }
    FreeRoute();
    s_cur = k;
    s_pts = pts;
    s_np = np;
    s_cum = cum;
    s_man = man;
    Plane(pts[1]);
    cum[0] = 0;
    for (int i = 1; i < np; i++) {
        double dx = (pts[i * 2] - pts[i * 2 - 2]) * s_kx, dy = (pts[i * 2 + 1] - pts[i * 2 - 1]) * s_ky;
        cum[i] = cum[i - 1] + (float)sqrt(dx * dx + dy * dy);
    }
    // each step's maneuver point on the line: the nearest point from the previous step's on; a leg (one per stop)
    // ends with "arrive" - the stop - and the next one starts with "depart" (left out)
    int from = 0, leg = 0, nlegs = 0;
    for (const char* lg = JFirst(legs); lg; lg = JNext(lg))
        nlegs++;
    for (const char* lg = JFirst(legs); lg; lg = JNext(lg), leg++) {
        bool stop = leg < nlegs - 1;
        for (const char *st = JFirst(JKey(lg, "steps")), *prev = NULL; st && s_nm < nm; prev = st, st = JNext(st)) {
            const char* m = JKey(st, "maneuver");
            char type[24], mod[24];
            JStr(JKey(m, "type"), type, sizeof(type));
            JStr(JKey(m, "modifier"), mod, sizeof(mod));
            if (!strcmp(type, "notification") || (leg > 0 && !strcmp(type, "depart")))
                continue;
            const char* loc = JFirst(JKey(m, "location"));
            double mx = JNum(loc, 0) * s_kx, my = JNum(loc ? JNext(loc) : NULL, 0) * s_ky, best = 1e18;
            int at = from;
            for (int i = from; i < np; i++) {
                double dx = pts[i * 2] * s_kx - mx, dy = pts[i * 2 + 1] * s_ky - my, d = dx * dx + dy * dy;
                if (d < best) {
                    best = d;
                    at = i;
                }
                if (best < 1 && d > 1e6)   // found it and gone 1 km past: the line may come back later
                    break;
            }
            from = at;
            Maneuver& d = man[s_nm++];
            d.shape = at;
            d.turn = Turn(m, type, mod, stop);
            d.complex = JunctionComplex(type);
            LanesOfStep(st, prev, &d.lanes);
            d.act = VoiceAct(type, mod, (int)JNum(JKey(m, "exit"), 0), stop);
            Instruction(st, m, type, mod, stop, d.text, 112);
            if (stop && !strcmp(type, "arrive") && s_nViaShape < kMaxVia)
                s_viaShape[s_nViaShape++] = at;
        }
    }
    s_timeS = RouteTime(route);
    s_seg = 0;
    s_along = 0;
    s_off = false;
    s_offFixes = 0;
    s_state = ROUTE_ON;
    s_stateText[0] = 0;
    Log("route: %d points, %d maneuvers, %d stops, %.1f km, %d min", np, s_nm, s_nViaShape, cum[np - 1] / 1000,
        (int)(s_timeS / 60));
    VRoutePublish(pts, np);   // (VestaCore: GpsSim drives along it)
}

bool OnApiResult(ApiResult* r)
{
    bool redraw = false;
    bool ok = r->err == NET_OK && r->httpStatus == 200 && r->body;
    if (r->kind == API_SEARCH && r->seq == s_searchSeq) {
        if (ok)
            OnSearch(r->body);
        else
            s_searchState = SEARCH_FAIL;
        redraw = true;
    } else if (r->kind == API_SEARCH_RU && r->seq == s_searchSeq) {
        OnSearchRu(ok ? r->body : NULL);
        redraw = true;
    } else if (r->kind == API_REVERSE || r->kind == API_REVERSE_RU) {
        for (int i = 0; i < 4; i++)
            if (s_rev[i].seq == r->seq) {
                s_rev[i].seq = 0;
                if (ok)
                    OnReverse(r->body, s_rev[i], r->kind == API_REVERSE_RU);
                redraw = true;
            }
    } else if (r->kind == API_ROUTE && r->seq == s_routeSeq && s_state != ROUTE_NONE) {
        if (r->body && (r->httpStatus == 200 || r->httpStatus == 400)) {   // 400: OSRM's "NoRoute" with its code
            RouteAltsDone();
            int n = 0;
            for (const char* rt = RouteN(r->body, 0); rt && n < 3; rt = JNext(rt)) {
                s_altNp[n] = Line(rt, &s_altPts[n]);
                s_altTime[n] = RouteTime(rt);
                s_altDist[n] = JNum(JKey(rt, "distance"), 0);
                n++;
            }
            if (n >= 2 || (n == 1 && s_preview)) {   // the driver looks (and chooses): the answer is kept
                s_nalt = n;
                s_altBody = r->body;
                r->body = NULL;
                Log("route: the preview, %d alternatives", n);
            } else {
                RouteAltsDone();
            }
            s_preview = false;
            OnRoute(s_altBody ? s_altBody : r->body, 0);
            s_serial++;   // (not for an alternative chosen: the same answer)
        }
        else {
            if (!s_np)
                s_state = ROUTE_FAIL;
            // (the user 2026-10-29: Moscow - Samara, both regions on the card, no trunk roads: "no connection")
            _snwprintf(s_stateText, 64, r->err == NET_OK ? Tr(L"Ошибка сервера %d") : OfflineHasTrunk() ?
                       Tr(L"Нет связи с сервером") : Tr(L"Нет сети, а между областями нужны магистрали (КАРТЫ)"),
                       r->httpStatus);
            s_stateText[63] = 0;
        }
        s_sig++;
        redraw = true;
    }
    ApiFree(r);
    return redraw;
}

// Distance from (x, y) to segment a-b in the plane, t = where on it (0..1).
static double SegDist(double x, double y, int a, double* t)
{
    double ax = s_pts[a * 2] * s_kx, ay = s_pts[a * 2 + 1] * s_ky;
    double bx = s_pts[a * 2 + 2] * s_kx, by = s_pts[a * 2 + 3] * s_ky;
    double dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
    double k = l2 > 0 ? ((x - ax) * dx + (y - ay) * dy) / l2 : 0;
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    *t = k;
    double ex = ax + k * dx - x, ey = ay + k * dy - y;
    return sqrt(ex * ex + ey * ey);
}

void RouteAltChoose(int k)
{
    if (k < 0 || k >= s_nalt || !s_altBody)
        return;
    OnRoute(s_altBody, k);
    s_sig++;
}

bool RouteMagnet(double* lon, double* lat, double kmh, double* course)
{
    static bool on;
    on = s_state == ROUTE_ON && s_np && MagnetSnap(s_pts, s_np, s_seg, lon, lat, kmh, course, on);
    return on;
}

void RouteGps(double lon, double lat, double kmh, double course)
{
    s_gpsLon = lon;
    s_gpsLat = lat;
    s_gpsHave = true;
    if (s_state != ROUTE_ON || !s_np)
        return;
    double x = lon * s_kx, y = lat * s_ky;
    // near where the car was first (the line may pass the same place twice), the whole line if far from it
    double best = 1e18, bestT = 0;
    int seg = s_seg;
    {   // near where it was: of pieces nearly as near, the earliest not behind it (segpick.h: a jog of two turns)
        static double d[kWinBack + kWinAhead];
        int a = s_seg > kWinBack ? s_seg - kWinBack : 0, b = s_seg + kWinAhead;
        if (b > s_np - 1)
            b = s_np - 1;
        double t;
        for (int i = a; i < b; i++)
            d[i - a] = SegDist(x, y, i, &t);
        if (b > a) {
            seg = a + SegPick(d, b - a, s_seg - a, kTieM);
            best = SegDist(x, y, seg, &bestT);
        }
    }
    if (best > kOffM)   // far from it there: the whole line (it may pass the same place twice)
        for (int i = 0; i < s_np - 1; i++) {
            double t, d = SegDist(x, y, i, &t);
            if (d < best) {
                best = d;
                bestT = t;
                seg = i;
            }
        }
    s_seg = seg;
    s_along = s_cum[seg] + bestT * (s_cum[seg + 1] - s_cum[seg]);
    // stops passed: out of the plan (the line keeps them, the next new route goes without them)
    while (s_nViaShape && s_plan.nvia && best < kOffM && s_along > s_cum[s_viaShape[0]] - kArriveM) {
        Log("route: stop passed");
        for (int i = 1; i < s_plan.nvia; i++)
            s_plan.via[i - 1] = s_plan.via[i];
        s_plan.nvia--;
        for (int i = 1; i < s_nViaShape; i++)
            s_viaShape[i - 1] = s_viaShape[i];
        s_nViaShape--;
        s_sig++;
        RouteKeep(true);
    }
    double dx = (s_plan.to.lon - lon) * s_kx, dy = (s_plan.to.lat - lat) * s_ky;
    if (sqrt(dx * dx + dy * dy) < kArriveM || (s_cum[s_np - 1] - s_along < kArriveM && best < kOffM)) {
        FreeRoute();
        s_state = ROUTE_ARRIVED;
        s_arriveTick = GetTickCount();
        RouteKeep(false);
        Log("route: arrived");
        s_sig++;
        return;
    }
    // off the line: a new route from here - only when the route goes from the car (a planned one from elsewhere
    // stays as it is)
    s_offFixes = best > kOffM && kmh > 5 ? s_offFixes + 1 : 0;
    bool off = s_offFixes >= kOffFixes && s_plan.from.kind == PL_GPS;
    if (off && GetTickCount() - s_reqTick > kRerouteMs) {
        Log("route: off by %d m, a new route", (int)best);
        RouteAltsDone();
        Ask(lon, lat, kmh > 10 ? course : -1);
    }
    if (off != s_off)
        s_sig++;
    s_off = off;
}

void RouteGet(RouteInfo* o)
{
    if (s_state == ROUTE_ARRIVED && GetTickCount() - s_arriveTick >= kArrivedMs) {
        RouteClear();
        Log("route: arrived %lu s ago - gone", kArrivedMs / 1000);
    }
    memset(o, 0, sizeof(*o));
    o->state = s_state;
    o->text = s_stateText;
    o->serial = s_serial;
    o->vias = s_plan.nvia;
    if (s_state == ROUTE_BUSY && !s_stateText[0])
        o->text = Tr(L"Расчёт маршрута…");
    else if (s_state == ROUTE_ARRIVED)
        o->text = Tr(L"Вы приехали");
    else if (s_state == ROUTE_FAIL && !s_stateText[0])
        o->text = Tr(L"Маршрут не построен");
    if (s_state != ROUTE_ON || !s_np)
        return;
    o->off = s_off;
    o->seg = s_seg;
    double total = s_cum[s_np - 1];
    o->leftM = (int)(total - s_along);
    o->leftS = total > 0 ? (int)(s_timeS * (total - s_along) / total) : 0;
    for (int i = 0; i < s_nm; i++)
        if (s_cum[s_man[i].shape] > s_along + 5 || i == s_nm - 1) {
            o->text = s_man[i].text;
            o->turn = s_man[i].turn;
            o->complex = s_man[i].complex;
            o->lanes = s_man[i].lanes;
            o->shape = s_man[i].shape;
            o->nextM = (int)(s_cum[s_man[i].shape] - s_along);
            if (o->nextM < 0)
                o->nextM = 0;
            if (i + 1 < s_nm)
                o->thenText = s_man[i + 1].text;
            if (i + 1 < s_nm && s_cum[s_man[i + 1].shape] - s_cum[s_man[i].shape] <= kThenM)
                o->thenAct = s_man[i + 1].act;   // (the voice's turn prompt: "..., then ...")
            o->man = i;
            o->act = s_man[i].act;
            break;
        }
    if (s_off)
        o->text = Tr(L"Вне маршрута, перестраиваю…");
}

int RoutePoints(const double** lonLat)
{
    *lonLat = s_pts;
    return s_state == ROUTE_ON ? s_np : 0;
}

bool RouteDest(double* lon, double* lat)
{
    if (s_state != ROUTE_ON && s_state != ROUTE_BUSY)
        return false;
    *lon = s_plan.to.lon;
    *lat = s_plan.to.lat;
    return true;
}

DWORD RouteSig()
{
    RouteInfo i;
    RouteGet(&i);
    return s_sig * 7919 + s_state * 31 + i.nextM / 10 + (DWORD)i.leftM / 100 * 131 + s_nalt * 17 + s_cur * 3;
}
