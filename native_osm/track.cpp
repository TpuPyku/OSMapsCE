// track.cpp - see track.h
#include "yamaps.h"
#include "track.h"

// The field from s up to ';' or the end: its end
static const char* FieldEnd(const char* s)
{
    while (*s && *s != ';')
        s++;
    return s;
}

// A number of the field s..e ("55,751244" or "55.751244") within -lim..lim
static bool Degrees(const char* s, const char* e, double lim, double* v)
{
    char buf[32];
    int n = (int)(e - s);
    if (n < 1 || n >= (int)sizeof(buf))
        return false;
    for (int i = 0; i < n; i++)
        buf[i] = s[i] == ',' ? '.' : s[i];
    buf[n] = 0;
    char* end;
    *v = strtod(buf, &end);
    return end == buf + n && *v >= -lim && *v <= lim;
}

bool TrackRow(const char* line, const char* id, double* lon, double* lat)
{
    const char* e = FieldEnd(line);
    size_t idLen = strlen(id);
    if (!idLen || (size_t)(e - line) != idLen || strncmp(line, id, idLen) || !*e)
        return false;
    const char* la = FieldEnd(e + 1);   // (the time passed over)
    if (!*la)
        return false;
    const char* lo = FieldEnd(la + 1);
    if (!*lo)
        return false;
    const char* end = FieldEnd(lo + 1);
    return Degrees(la + 1, lo, 90, lat) && Degrees(lo + 1, end, 180, lon);
}

void TrackScanInit(TrackScan* s, const char* id, double* ll, int cap)
{
    s->id = id;
    s->ll = ll;
    s->cap = cap;
    s->n = 0;
    s->len = 0;
}

static void LineDone(TrackScan* s)
{
    if (s->len > 0 && s->line[s->len - 1] == '\r')
        s->len--;
    if (s->len > 0) {
        s->line[s->len] = 0;
        double lon, lat;
        if (TrackRow(s->line, s->id, &lon, &lat)) {
            if (s->n == s->cap)
                s->n--;   // (full: the last point replaced - the trip's end kept)
            s->ll[s->n * 2] = lon;
            s->ll[s->n * 2 + 1] = lat;
            s->n++;
        }
    }
    s->len = 0;
}

void TrackFeed(TrackScan* s, const char* buf, int n)
{
    for (int i = 0; i < n; i++) {
        char c = buf[i];
        if (c == '\n')
            LineDone(s);
        else if (s->len >= 0 && s->len < kTrackLine - 1)
            s->line[s->len++] = c;
        else
            s->len = -1;
    }
}

void TrackScanEnd(TrackScan* s)
{
    LineDone(s);
}

int TrackLoad(const wchar_t* path, const char* id, double* ll, int cap)
{
    HANDLE h = CreateFile(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return -1;
    TrackScan s;
    TrackScanInit(&s, id, ll, cap);
    char buf[4096];
    DWORD got;
    while (ReadFile(h, buf, sizeof(buf), &got, NULL) && got)
        TrackFeed(&s, buf, (int)got);
    CloseHandle(h);
    TrackScanEnd(&s);
    return s.n;
}

int TrackFit(const double* ll, int n, double w, double h, int zMin, int zMax, double* lon, double* lat)
{
    if (n < 1)
        return -1;
    double lon0 = ll[0], lon1 = lon0, lat0 = ll[1], lat1 = lat0;   // (the box on the globe: Mercator keeps it a box)
    for (int i = 1; i < n; i++) {
        lon0 = ll[i * 2] < lon0 ? ll[i * 2] : lon0;
        lon1 = ll[i * 2] > lon1 ? ll[i * 2] : lon1;
        lat0 = ll[i * 2 + 1] < lat0 ? ll[i * 2 + 1] : lat0;
        lat1 = ll[i * 2 + 1] > lat1 ? ll[i * 2 + 1] : lat1;
    }
    double xy[4], cx, cy;
    GeoToWorld(lon0, lat0, 0, &xy[0], &xy[1]);
    GeoToWorld(lon1, lat1, 0, &xy[2], &xy[3]);
    int z = FitZoom(xy, 2, w, h, zMin, zMax, &cx, &cy);
    WorldToGeo(cx, cy, 0, lon, lat);
    return z;
}
