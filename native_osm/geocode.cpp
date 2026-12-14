// geocode.cpp - the search's and the address's paths and answers by the interface's language (geocode.h)
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "geocode.h"
#include "vjson.h"

// Photon's own lang= for the interface's language: "" none (Russian, one it does not know: the local names)
static const char* PhotonLang(const char* lang)
{
    static const char* kKnown[] = { "en", "de", "fr", NULL };
    for (const char* const* k = kKnown; *k; k++)
        if (!strcmp(lang, *k))
            return lang;
    return "";
}

void GeoSearchPath(int svc, const char* q, int limit, double lon, double lat, const char* lang, char* out, int cap)
{
    const char* pl = PhotonLang(lang);
    if (svc == GEO_NOMINATIM)
        _snprintf(out, cap, "/search?q=%s&format=geojson&addressdetails=1&limit=%d&accept-language=ru"
                  "&viewbox=%.5f,%.5f,%.5f,%.5f", q, limit, lon - 0.5, lat + 0.5, lon + 0.5, lat - 0.5);
    else
        _snprintf(out, cap, "/api/?q=%s&limit=%d&lat=%.5f&lon=%.5f%s%s", q, limit, lat, lon, *pl ? "&lang=" : "", pl);
    out[cap - 1] = 0;   // (_snprintf: cut to its room, not ended)
}

void GeoReversePath(int svc, double lon, double lat, const char* lang, char* out, int cap)
{
    const char* pl = PhotonLang(lang);
    if (svc == GEO_NOMINATIM)
        _snprintf(out, cap, "/reverse?lat=%.6f&lon=%.6f&format=geojson&addressdetails=1&zoom=18&accept-language=ru",
                  lat, lon);
    else
        _snprintf(out, cap, "/reverse?lon=%.6f&lat=%.6f&limit=1%s%s", lon, lat, *pl ? "&lang=" : "", pl);
    out[cap - 1] = 0;
}

static void Join(wchar_t* out, int cap, const wchar_t* s)
{
    if (!s[0])
        return;
    int n = (int)wcslen(out);
    if (n)
        _snwprintf(out + n, cap - n, L", %s", s);
    else
        _snwprintf(out, cap, L"%s", s);
    out[cap - 1] = 0;
}

// A hit's text: the place's name, or its address; under it the rest of the address (the city, the state: once)
static void HitText(SearchHit& h, const wchar_t* name, const wchar_t* street, const wchar_t* house,
                    const wchar_t* city, const wchar_t* state)
{
    wchar_t addr[112] = L"";
    if (street[0])
        _snwprintf(addr, 112, house[0] ? L"%s, %s" : L"%s", street, house);
    else if (house[0])
        _snwprintf(addr, 112, L"%s", house);
    addr[111] = 0;
    h.sub[0] = 0;
    if (name[0]) {
        wcscpy(h.name, name);
        Join(h.sub, 96, addr);
    } else {
        wcsncpy(h.name, addr[0] ? addr : city, 79);
        h.name[79] = 0;
    }
    if (wcscmp(h.name, city))
        Join(h.sub, 96, city);
    if (!city[0] || wcscmp(city, state))
        Join(h.sub, 96, state);
}

// Nominatim's settlement: the city, else the town, the village, the hamlet
static void Settlement(const char* addr, wchar_t* out, int cap)
{
    static const char* kKeys[] = { "city", "town", "village", "hamlet", NULL };
    const char* v = NULL;
    for (const char* const* k = kKeys; *k && !v; k++)
        v = JKey(addr, *k);
    JWide(v, out, cap);
}

// One feature's hit (Photon's properties, or Nominatim's with its address object); false: no name nor address
static bool HitOf(const char* pr, SearchHit& h)
{
    const char* a = JKey(pr, "address");
    wchar_t name[80], street[80], house[24], city[64], state[64];
    JWide(JKey(pr, "name"), name, 80);
    JWide(JKey(a ? a : pr, a ? "road" : "street"), street, 80);
    JWide(JKey(a ? a : pr, a ? "house_number" : "housenumber"), house, 24);
    if (a)
        Settlement(a, city, 64);
    else
        JWide(JKey(pr, "city"), city, 64);
    JWide(JKey(a ? a : pr, "state"), state, 64);
    HitText(h, name, street, house, city, state);
    return h.name[0] != 0;
}

int GeoParse(const char* body, SearchHit* hits, int max)
{
    int count = 0;
    for (const char* f = JFirst(JKey(body, "features")); f && count < max; f = JNext(f)) {
        const char* pr = JKey(f, "properties");
        const char* c = JFirst(JKey(JKey(f, "geometry"), "coordinates"));
        if (!pr || !c)
            continue;
        SearchHit& h = hits[count];
        h.lon = JNum(c, 0);
        h.lat = JNum(JNext(c), 0);
        if (HitOf(pr, h))
            count++;
    }
    return count;
}

static bool Cyrillic(const wchar_t* s)
{
    for (; *s; s++)
        if (*s >= 0x400 && *s <= 0x4FF)
            return true;
    return false;
}

static bool Near(const SearchHit& h, double lon, double lat)   // within kGeoNearM (a plane near the point)
{
    const double kM = 111195;   // a degree of the meridian
    double dx = (h.lon - lon) * kM * cos(lat * 3.14159265358979 / 180), dy = (h.lat - lat) * kM;
    return dx * dx + dy * dy <= (double)kGeoNearM * kGeoNearM;
}

DWORD GeoPaceMs(DWORD now, DWORD last, bool sent)
{
    DWORD gone = now - last;   // (the tick count's wrap: unsigned)
    return sent && gone < kGeoPaceMs ? kGeoPaceMs - gone : 0;
}

struct GeoCached { char path[300]; SearchHit hits[kGeoCacheHits]; int n; DWORD age; };
static GeoCached s_cache[kGeoCache];
static DWORD     s_cacheAge;   // the puts' count: the entry with the smallest the oldest

static GeoCached* Cached(const char* path)
{
    for (int i = 0; i < kGeoCache; i++)
        if (s_cache[i].age && !strcmp(s_cache[i].path, path))
            return &s_cache[i];
    return NULL;
}

static GeoCached* Oldest()
{
    GeoCached* e = &s_cache[0];
    for (int i = 1; i < kGeoCache; i++)
        if (s_cache[i].age < e->age)
            e = &s_cache[i];
    return e;
}

void GeoCachePut(const char* path, const SearchHit* hits, int n)
{
    if (strlen(path) >= sizeof(s_cache[0].path))
        return;
    GeoCached* e = Cached(path);
    if (!e)
        e = Oldest();
    strcpy(e->path, path);
    e->n = n < kGeoCacheHits ? n : kGeoCacheHits;
    memcpy(e->hits, hits, e->n * sizeof(SearchHit));
    e->age = ++s_cacheAge;
}

bool GeoCacheGet(const char* path, SearchHit* hits, int max, int* n)
{
    GeoCached* e = Cached(path);
    if (!e)
        return false;
    *n = e->n < max ? e->n : max;
    memcpy(hits, e->hits, *n * sizeof(SearchHit));
    return true;
}

void GeoCacheClear()
{
    memset(s_cache, 0, sizeof(s_cache));   // (the ages go on counting: only their order matters)
}

bool GeoAskNominatim(const char* lang, const SearchHit* hits, int n, double lon, double lat)
{
    if (*lang)
        return false;
    for (int i = 0; i < n; i++)
        if (Cyrillic(hits[i].name) && Near(hits[i], lon, lat))
            return false;
    return true;
}
