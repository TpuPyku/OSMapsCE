// The trip's track (track.cpp): its rows chosen from a year's file, read a piece at a time, and the view fitted to it.
#include "yamaps.h"
#include "track.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

static int s_checks, s_failed;

static void Check(bool ok, const char* what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAIL: %s\n", what);
    }
}

static bool Near(double a, double b)
{
    return fabs(a - b) < 1e-9;
}

static void TestRow()
{
    double lon = 0, lat = 0;
    Check(TrackRow("20261207-184012;2026-12-07 18:40:12;55,751244;37,618423;54", "20261207-184012", &lon, &lat) &&
          Near(lat, 55.751244) && Near(lon, 37.618423), "row: its trip - the latitude, the longitude, decimal comma");
    Check(!TrackRow("20261207-184012;2026-12-07 18:40:12;55,75;37,61;54", "20261207-18401", &lon, &lat),
          "row: another trip (the id a prefix of it) - not taken");
    Check(!TrackRow("20261207-18401;2026-12-07 18:40:12;55,75;37,61;54", "20261207-184012", &lon, &lat),
          "row: another trip (its id a prefix of ours) - not taken");
    Check(!TrackRow("id;время;широта;долгота;скорость_кмч", "id", &lon, &lat), "row: the header - no numbers");
    Check(TrackRow("a;t;-33,5;-70.25;0", "a", &lon, &lat) && Near(lat, -33.5) && Near(lon, -70.25),
          "row: south and west, a decimal point too");
    Check(TrackRow("a;t;55;37", "a", &lon, &lat) && Near(lat, 55) && Near(lon, 37), "row: no speed, whole degrees");
    Check(!TrackRow("a;t;55,1;", "a", &lon, &lat), "row: no longitude");
    Check(!TrackRow("a;t;55,1", "a", &lon, &lat), "row: cut short");
    Check(!TrackRow("a;t;;37,1;0", "a", &lon, &lat), "row: no latitude");
    Check(!TrackRow("a;t;55,1x;37,1;0", "a", &lon, &lat), "row: a letter in the number");
    Check(!TrackRow("a;t;90,5;37,1;0", "a", &lon, &lat), "row: past the pole");
    Check(!TrackRow("a;t;55;180,5;0", "a", &lon, &lat), "row: past 180 degrees");
    Check(TrackRow("a;t;-90;-180;0", "a", &lon, &lat) && Near(lat, -90) && Near(lon, -180), "row: the very limits taken");
    Check(TrackRow("a;t;90;180;0", "a", &lon, &lat) && Near(lat, 90) && Near(lon, 180), "row: the other limits taken");
    Check(!TrackRow("a;t;55,1;37,1;0", "", &lon, &lat), "row: no id asked - nothing");
    Check(!TrackRow("", "a", &lon, &lat), "row: an empty line");
    Check(!TrackRow("a", "a", &lon, &lat), "row: the id alone");
    Check(!TrackRow("a;t;1234567890123456789012345678901234567890;37;0", "a", &lon, &lat), "row: a number too long");
    Check(TrackRow("a;t;55,0000000000000000000000000001;37;0", "a", &lon, &lat) && Near(lat, 55),
          "row: a number of 31 characters still read");
    Check(!TrackRow("a;t;55,00000000000000000000000000001;37;0", "a", &lon, &lat), "row: 32 characters - too long");
    Check(TrackRow("a;;55,1;37,1;0", "a", &lon, &lat) && Near(lat, 55.1), "row: no time - the point still");
    Check(TrackRow("a;t;5;7;0", "a", &lon, &lat) && Near(lat, 5) && Near(lon, 7), "row: one digit each");
}

static const char kFile[] =
    "\xEF\xBB\xBFid;время;широта;долгота;скорость_кмч\r\n"
    "A;2026-12-07 18:40:12;55,1;37,1;0\r\n"
    "B;2026-12-07 19:00:00;60,0;30,0;10\r\n"
    "A;2026-12-07 18:45:12;55,2;37,2;54\r\n"
    "A;2026-12-07 18:50:12;55,3;37,3;0";   // (the last line without its end)

static int Scan(const char* text, int len, int piece, const char* id, double* ll, int cap)
{
    TrackScan s;
    TrackScanInit(&s, id, ll, cap);
    for (int at = 0; at < len; at += piece)
        TrackFeed(&s, text + at, len - at < piece ? len - at : piece);
    TrackScanEnd(&s);
    return s.n;
}

static void TestScan()
{
    double ll[16];
    int len = (int)strlen(kFile);
    for (int piece = 1; piece <= len; piece += piece < 8 ? 1 : 17) {
        memset(ll, 0, sizeof(ll));
        int n = Scan(kFile, len, piece, "A", ll, 8);
        if (!(n == 3 && Near(ll[0], 37.1) && Near(ll[1], 55.1) && Near(ll[2], 37.2) && Near(ll[3], 55.2) &&
              Near(ll[4], 37.3) && Near(ll[5], 55.3))) {
            Check(false, "scan: trip A's three rows in order, however the file comes in pieces");
            break;
        }
    }
    Check(Scan(kFile, len, 7, "B", ll, 8) == 1 && Near(ll[0], 30) && Near(ll[1], 60), "scan: trip B's row only");
    Check(Scan(kFile, len, 7, "C", ll, 8) == 0, "scan: no such trip - no points");
    Check(Scan(kFile, len, 7, "A", ll, 2) == 2 && Near(ll[2], 37.3) && Near(ll[3], 55.3),
          "scan: more rows than room - the last one still the trip's end");
    Check(Scan(kFile, len - 25, 7, "A", ll, 8) == 2, "scan: a last line cut short - left out");

    char longLine[600];
    memset(longLine, 'x', sizeof(longLine));
    memcpy(longLine, "A;t;1;", 6);   // the id at its start: a line too long for the reader, not read as A's
    memcpy(longLine + sizeof(longLine) - 12, ";1;2;0\nA;t;3", 12);
    char text[700];
    memcpy(text, longLine, sizeof(longLine));
    memcpy(text + sizeof(longLine), ";4;0\n", 5);
    Check(Scan(text, sizeof(longLine) + 5, 64, "A", ll, 8) == 1 && Near(ll[0], 4) && Near(ll[1], 3),
          "scan: a line too long left out whole, the next one read");
    Check(Scan("A;t;1;2;0\n\nA;t;3;4", 18, 5, "A", ll, 8) == 2, "scan: an empty line between");
    Check(Scan("A;t;1;2\r\n", 9, 4, "A", ll, 8) == 1 && Near(ll[0], 2), "scan: CRLF after the longitude - its CR left out");

    // the reader keeps 255 characters of a line: one of 255 read, one of 256 left out whole (not cut, not restarted)
    char edge[300];
    memset(edge, 'x', sizeof(edge));
    memcpy(edge, "A;t;1;2;", 8);
    edge[255] = '\n';
    Check(Scan(edge, 256, 64, "A", ll, 8) == 1 && Near(ll[0], 2), "scan: a line of 255 characters read");
    edge[255] = 'x';
    edge[256] = '\n';
    Check(Scan(edge, 257, 64, "A", ll, 8) == 0, "scan: a row of 256 characters left out");
    memcpy(edge + 256, ";t;3;4\n", 7);   // (256 characters, then what would be a row of A after its first letter)
    Check(Scan(edge, 263, 64, "A", ll, 8) == 0, "scan: a line of 256 characters left out whole");
}

static void TestLoad()
{
    char dir[MAX_PATH];
    GetTempPathA(MAX_PATH, dir);
    wchar_t path[MAX_PATH];
    _snwprintf(path, MAX_PATH, L"%Strack_test_%lu.csv", dir, GetCurrentProcessId());
    FILE* f = _wfopen(path, L"wb");
    for (int i = 0; i < 3000; i++)   // ~150 KB: read in pieces
        fprintf(f, "%s;2026-12-07 18:40:12;55,%06d;37,%06d;0\r\n", i % 3 ? "other" : "trip", i, i);
    fclose(f);
    double ll[kTrackMax * 2];
    int n = TrackLoad(path, "trip", ll, kTrackMax);
    Check(n == 1000 && Near(ll[1], 55.0) && Near(ll[999 * 2], 37.002997), "load: the trip's rows of a big file");
    Check(TrackLoad(path, "none", ll, kTrackMax) == 0, "load: none of the trip");
    DeleteFileW(path);
    Check(TrackLoad(path, "trip", ll, kTrackMax) == -1, "load: no file");
}

static void TestFit()
{
    double lon, lat;
    double one[2] = { 37.6, 55.75 };
    Check(TrackFit(one, 1, 600, 300, 5, 17, &lon, &lat) == 17 && Near(lon, 37.6) && fabs(lat - 55.75) < 1e-9,
          "fit: one point - the closest zoom, on it");
    Check(TrackFit(one, 0, 600, 300, 5, 17, &lon, &lat) == -1, "fit: no points - none");
    // two points: the box's middle (x, y on the world at z0), the zoom where it fits
    double two[4] = { 37.0, 55.0, 38.0, 56.0 };
    int z = TrackFit(two, 2, 600, 300, 5, 17, &lon, &lat);
    double x0, y0, x1, y1;
    GeoToWorld(37.0, 56.0, 0, &x0, &y0);
    GeoToWorld(38.0, 55.0, 0, &x1, &y1);
    double w = x1 - x0, h = y1 - y0;
    Check(z == 7 && w * 128 <= 600 && h * 128 <= 300 && (w * 256 > 600 || h * 256 > 300),
          "fit: the closest zoom the box fits at");
    double cx, cy;
    GeoToWorld(lon, lat, 0, &cx, &cy);
    Check(Near(cx, (x0 + x1) / 2) && Near(cy, (y0 + y1) / 2) && Near(lon, 37.5), "fit: centred on the box");
    double swap[4] = { 38.0, 56.0, 37.0, 55.0 };
    double lon2, lat2;
    Check(TrackFit(swap, 2, 600, 300, 5, 17, &lon2, &lat2) == z && Near(lon2, lon) && Near(lat2, lat),
          "fit: the points' order does not matter");
    double wide[4] = { -170.0, -80.0, 170.0, 80.0 };
    Check(TrackFit(wide, 2, 600, 300, 5, 17, &lon, &lat) == 5, "fit: never further out than zMin");
    double three[6] = { 37.0, 56.0, 38.0, 55.0, 39.0, 57.0 }, box[4] = { 37.0, 55.0, 39.0, 57.0 };
    Check(TrackFit(three, 3, 600, 300, 5, 17, &lon, &lat) == TrackFit(box, 2, 600, 300, 5, 17, &lon2, &lat2) &&
          Near(lon, lon2) && Near(lat, lat2), "fit: the box of all the points, the middle one's too");
}

int main()
{
    TestRow();
    TestScan();
    TestLoad();
    TestFit();
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}
