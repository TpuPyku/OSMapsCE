// test_ui.cpp - the route's start (startpt.h), the languages (lang.cpp), the search's paths and answers (geocode.cpp) on the PC. Exit code: the failed checks.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "lang.h"
#include "startpt.h"
#include "segpick.h"
#include "recent.h"
#include "lanes.h"
#include "geocode.h"
#include "translit.h"
#include "aspect.h"

static int s_failed, s_checks;

static void Check(bool ok, const char* what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAILED: %s\n", what);
    }
}

static void TestStart()
{
    StartPoint s = StartFrom(true, 37.5, 55.5, 50.1, 53.2, 10, 20);
    Check(s.source == START_CAR && s.lon == 37.5 && s.lat == 55.5, "a fix: the car");
    s = StartFrom(false, 37.5, 55.5, 50.1, 53.2, 10, 20);
    Check(s.source == START_LAST && s.lon == 50.1 && s.lat == 53.2, "no fix: the last place the GPS told");
    s = StartFrom(false, 0, 0, 0, 0, 10, 20);
    Check(s.source == START_CENTER && s.lon == 10 && s.lat == 20, "the GPS never told one: the map's centre");
    s = StartFrom(true, 37.5, 55.5, 0, 0, 10, 20);
    Check(s.source == START_CAR, "a first fix with nothing kept: the car");
    s = StartFrom(false, 0, 0, 0.5, 0, 10, 20);
    Check(s.source == START_LAST, "a place on the equator is a place");
}

static void TestSegPick()
{
    double one[4] = { 30, 20, 2, 25 };
    Check(SegPick(one, 4, 0, 8) == 2, "seg: the nearest when no other is near it");
    double jog[4] = { 3.5, 20, 3.4, 40 };   // before a jog of two turns: the piece after it as near as ours
    Check(SegPick(jog, 4, 0, 8) == 0, "seg: of two as near, the earlier one");
    Check(SegPick(jog, 4, 1, 8) == 2, "seg: not back before where it was");
    double past[3] = { 21, 15, 0.5 };   // gone on past the jog: the old piece far behind
    Check(SegPick(past, 3, 0, 8) == 2, "seg: past it - the piece it is on");
    double edge[3] = { 8.6, 50, 0.5 };
    Check(SegPick(edge, 3, 0, 8) == 2 && SegPick(edge, 3, 0, 8.1) == 0, "seg: within the tie only (its edge in)");
    Check(SegPick(one, 0, 0, 8) == 0, "seg: no pieces - 0");
}

static int Load(const char* text)
{
    return LangFromBytes(text, (int)strlen(text));
}

static void TestLang()
{
    const wchar_t* key = L"Карта";
    Check(Tr(key) == key, "Russian on: the same pointer back");
    int n = Load("\xEF\xBB\xBF#name English\r\n"
                 "# a comment\r\n"
                 "\xD0\x9A\xD0\xB0\xD1\x80\xD1\x82\xD0\xB0\tMap\r\n"
                 "%d \xD0\xBC\xD0\xB8\xD0\xBD\t%d min\n"
                 "\n"
                 "no tab here\n");
    Check(n == 2, "the two lines kept, the BOM, the comment, the blank and the broken one passed over");
    Check(!wcscmp(Tr(L"Карта"), L"Map"), "a translated string");
    Check(!wcscmp(Tr(L"%d мин"), L"%d min"), "a format, the last line without its CR");
    const wchar_t* other = L"Нет такой";
    Check(Tr(other) == other, "not in the file: stays Russian");
    Check(!wcscmp(LangName(), L"English"), "its name");

    // a wrong format in someone's file would crash the program: such a line is dropped
    n = Load("#name X\n"
             "%d a\t%s a\n"
             "%d b\t%d %d b\n"
             "%s c\tc\n"
             "%02d d\t%d d\n"
             "e\t%s e\n"
             "%d%% f\t%d%% f ok\n"
             "%s %d g\t%d %s g\n"
             "%.5f h\t%.5f h ok\n"
             "%lu i\t%lu i ok\n");
    Check(n == 3, "only the lines whose formats are the same kept");
    const wchar_t* a = L"%d a";
    Check(Tr(a) == a, "%d into %s: dropped, the original stays");
    const wchar_t* g = L"%s %d g";
    Check(Tr(g) == g, "the order changed: dropped");
    Check(!wcscmp(Tr(L"%d%% f"), L"%d%% f ok"), "%% is no argument");

    // a format ends at its letter (a-z, A-Z; l, h a length): what follows it is text
    n = Load("%zA a\t%zB a\n"
             "%aX b\t%aY b\n"
             "%ZA c\t%ZB c\n"
             "%Az d\t%Ay d\n"
             "%%d e\t%%s e\n"
             "%5d f\t%5s f\n"
             "%ld g\t%lu g\n"
             "%hd h\t%hu h\n"
             "#x\tcomment\n"
             "a#\tb#\n");
    Check(n == 6, "formats: the letters' ends, %% passed over, the lengths l, h, digits; a comment with a tab");
    Check(!wcscmp(Tr(L"a#"), L"b#"), "a # inside a line: a pair");
    Check(!wcscmp(Tr(L"%%d e"), L"%%s e"), "%%d: no format");
    const wchar_t* ld = L"%ld g";
    Check(Tr(ld) == ld, "%ld into %lu: dropped");
    n = Load("#name A name longer than its room\nk\tv\n");
    Check(n == 1 && !wcscmp(LangName(), L"A name longer than its "), "a long name: cut to its room");

    // many lines: a table that holds them all, or stops without harm
    enum { kLines = 3000 };
    static char big[kLines * 24];
    int at = 0;
    for (int i = 0; i < kLines; i++)
        at += sprintf(big + at, "k%d\tv%d\n", i, i);
    n = LangFromBytes(big, at);
    Check(n == 900, "too many lines: the first 900 (kMaxKept) kept");
    Check(!wcscmp(Tr(L"k1"), L"v1"), "the first ones found");
    Check(n == 0 || Load("#name Y\nk\tv\n") == 1, "loaded again");
    LangOff();
    Check(Tr(key) == key, "off: Russian again");
    Check(LangFromBytes("", 0) == 0, "an empty file");
    LangOff();
}

// A file of Lang\ beside the exe (LangInit's folder); NULL text: deleted.
static void LangFile(const char* name, const char* text)
{
    char path[MAX_PATH];
    GetModuleFileNameA(NULL, path, MAX_PATH);
    strcpy(strrchr(path, '\\') + 1, "Lang");
    CreateDirectoryA(path, NULL);
    strcat(path, "\\");
    strcat(path, name);
    if (!text) {
        DeleteFileA(path);
        return;
    }
    FILE* f = fopen(path, "wb");
    fputs(text, f);
    fclose(f);
}

// The languages' files (LangInit, LangStep): the one of the ini on, the others read when chosen, Russian among them;
// a code of 1-7 letters.
static void TestLangFiles()
{
    const char* map = "\xD0\x9A\xD0\xB0\xD1\x80\xD1\x82\xD0\xB0";   // Карта
    char text[64];
    sprintf(text, "#name Seven\n%s\tS\n", map);
    LangFile("abcdefg.txt", text);
    LangFile("abcdefgh.txt", text);
    LangFile(".txt", text);
    sprintf(text, "%s\tKarte\n", map);   // no name: the file's
    LangFile("de.txt", text);
    sprintf(text, "\xEF\xBB\xBF#name English\r\n%s\tMap\r\n", map);
    LangFile("en.txt", text);
    LangFile("xx.txt", "");
    sprintf(text, "# Zed\n#name Zed\n%s\tZ\n", map);
    LangFile("z.txt", text);
    LangInit("en");
    const wchar_t* key = L"Карта";
    Check(!strcmp(LangCode(), "en") && !wcscmp(LangName(), L"English") && !wcscmp(Tr(key), L"Map"),
          "lang files: the ini's one on");
    LangStep(-1);
    Check(!strcmp(LangCode(), "de") && !wcscmp(LangName(), L"de") && !wcscmp(Tr(key), L"Karte"),
          "lang files: no name in the file - its file's");
    LangStep(-1);
    Check(!strcmp(LangCode(), "abcdefg") && !wcscmp(LangName(), L"Seven") && !wcscmp(Tr(key), L"S"),
          "lang files: the first, a code of 7 (8 and none: no language)");
    LangStep(-1);
    Check(!strcmp(LangCode(), "") && !wcscmp(LangName(), L"Русский") && Tr(key) == key, "lang files: before the first - Russian");
    LangStep(-1);
    Check(!strcmp(LangCode(), "z") && !wcscmp(LangName(), L"Zed") && !wcscmp(Tr(key), L"Z"),
          "lang files: back from Russian - the last, a code of 1");
    LangStep(-1);
    Check(!strcmp(LangCode(), ""), "lang files: an empty file - Russian");
    LangStep(1);
    Check(!strcmp(LangCode(), "abcdefg"), "lang files: on from Russian - the first");
    LangStep(1);
    LangStep(1);
    Check(!strcmp(LangCode(), "en") && !wcscmp(Tr(key), L"Map"), "lang files: one read before - kept");
    LangFile("xx.txt", NULL);
    LangStep(1);
    Check(!strcmp(LangCode(), ""), "lang files: its file gone - Russian");
    LangOff();
    const char* files[] = { "abcdefg.txt", "abcdefgh.txt", ".txt", "de.txt", "en.txt", "z.txt" };
    for (int i = 0; i < 6; i++)
        LangFile(files[i], NULL);
}

// The recent addresses of "Куда едем?" (the user 2026-11-21): the newest first, at most kRecentMax, the same place
// (150 m) or the same name once - moved up; the file's lines "name<TAB>lat<TAB>lon".
static void TestRecent()
{
    Recents r;
    RecentClear(&r);
    RecentAdd(&r, L"Ленина, 1", 55.7500, 37.6000);
    RecentAdd(&r, L"Мира, 5", 55.8000, 37.6500);
    Check(r.n == 2 && !wcscmp(r.it[0].name, L"Мира, 5") && !wcscmp(r.it[1].name, L"Ленина, 1"), "recent: the newest first");
    RecentAdd(&r, L"Ленина, 1 (подъезд)", 55.7505, 37.6005);
    Check(r.n == 2 && !wcscmp(r.it[0].name, L"Ленина, 1 (подъезд)") && !wcscmp(r.it[1].name, L"Мира, 5"),
          "recent: the same place (70 m) - moved up with its new name, not twice");
    RecentAdd(&r, L"Мира, 5", 55.9000, 37.9000);
    Check(r.n == 2 && !wcscmp(r.it[0].name, L"Мира, 5") && r.it[0].lat == 55.9, "recent: the same name - moved up, its new place");
    RecentAdd(&r, L"Вокзал", 55.7600, 37.6000);
    Check(r.n == 3 && !wcscmp(r.it[0].name, L"Вокзал"), "recent: 1.1 km away - another place");
    for (int i = 0; i < 10; i++) {
        wchar_t n[16];
        swprintf(n, 16, L"Место %d", i);
        RecentAdd(&r, n, 50 + i, 30);
    }
    Check(r.n == kRecentMax && !wcscmp(r.it[0].name, L"Место 9") && !wcscmp(r.it[kRecentMax - 1].name, L"Место 5"),
          "recent: no more than kRecentMax, the oldest out");
    RecentAdd(&r, L"", 1, 1);
    Check(r.n == kRecentMax && !wcscmp(r.it[0].name, L"Место 9"), "recent: no name - not kept");

    wchar_t text[1024];
    RecentClear(&r);
    RecentAdd(&r, L"Ленина, 1", 55.75, 37.6);
    RecentAdd(&r, L"Мира, 5", 55.8, 37.65);
    RecentFormat(&r, text, 1024);
    Check(!wcscmp(text, L"Мира, 5\t55.800000\t37.650000\nЛенина, 1\t55.750000\t37.600000\n"), "recent: the file's text");
    Recents g;
    Check(RecentParse(text, &g) == 2 && !wcscmp(g.it[0].name, L"Мира, 5") && g.it[1].lat == 55.75 && g.it[1].lon == 37.6,
          "recent: read back as written");
    Check(RecentParse(L"bad line\nA\t1\t2\r\n\t3\t4\nB\t5\n", &g) == 1 && !wcscmp(g.it[0].name, L"A") &&
          g.it[0].lat == 1 && g.it[0].lon == 2, "recent: lines without both numbers or a name left out, CRLF too");
    wchar_t room[30];
    RecentFormat(&r, room, 30);
    Check(!wcscmp(room, L"Мира, 5\t55.800000\t37.650000\n"), "recent: whole lines only - the room for one");
    RecentFormat(&r, room, 20);
    Check(!room[0], "recent: no room for a line - nothing");
}

// The lanes before a maneuver (lanes.cpp): a trimmed real OSRM answer (Moscow, 2026-11-22), ' for " here.
// A: driving on, its intersections: the maneuver's own, one with lanes 2.4 km before B, one 162 m before B;
// B: a right turn with its own lanes; C: a left turn 86 m on, no lanes of its own.
static const char* kStepA =
    "{'maneuver':{'type':'turn','modifier':'straight','location':[37.820168,55.81165]},'intersections':["
    "{'location':[37.820168,55.81165],'lanes':[{'valid':true,'indications':['left']}]},"
    "{'lanes':[{'valid':true,'indications':['straight']},{'valid':true,'indications':['straight']},"
    "{'valid':true,'indications':['straight']},{'valid':true,'indications':['straight']},"
    "{'valid':false,'indications':['right']}],'location':[37.83422,55.813309]},"
    "{'lanes':[{'valid':false,'indications':['straight']},{'valid':true,'indications':['straight']},"
    "{'valid':false,'indications':['right']}],'location':[37.86989,55.822288]},"
    "{'location':[37.8711,55.8225]}]}";
static const char* kStepB =
    "{'maneuver':{'type':'turn','modifier':'right','location':[37.872379,55.82268]},'intersections':["
    "{'lanes':[{'valid':false,'indications':['straight']},{'valid':false,'indications':['straight']},"
    "{'valid':true,'indications':['straight','right']}],'location':[37.872379,55.82268]}]}";
static const char* kStepBBare =   // B without its own lanes
    "{'maneuver':{'type':'turn','modifier':'right','location':[37.872379,55.82268]},'intersections':["
    "{'location':[37.872379,55.82268]}]}";
static const char* kStepAFar =    // A without the near one
    "{'maneuver':{'type':'turn','location':[37.820168,55.81165]},'intersections':[{'location':[37.820168,55.81165]},"
    "{'lanes':[{'valid':true,'indications':['straight']}],'location':[37.83422,55.813309]}]}";
static const char* kStepC =
    "{'maneuver':{'type':'turn','modifier':'left','location':[37.872784,55.821941]},'intersections':["
    "{'location':[37.872784,55.821941]}]}";
static const char* kStepOdd =     // the other arrows; then nine lanes
    "{'maneuver':{'location':[37,55]},'intersections':[{'location':[37,55],'lanes':["
    "{'valid':true,'indications':['uturn','sharp left','left','slight left']},"
    "{'valid':false,'indications':['none']},{'valid':true,'indications':['sharp right','slight right']},"
    "{'valid':false,'indications':[]}]}]}";
static const char* kStepNine =
    "{'maneuver':{'location':[37,55]},'intersections':[{'location':[37,55],'lanes':["
    "{'valid':true,'indications':['straight']},{'valid':true,'indications':['straight']},"
    "{'valid':true,'indications':['straight']},{'valid':true,'indications':['straight']},"
    "{'valid':true,'indications':['straight']},{'valid':true,'indications':['straight']},"
    "{'valid':true,'indications':['straight']},{'valid':true,'indications':['straight']},"
    "{'valid':true,'indications':['straight']}]}]}";

static const char* Quoted(const char* s, char* buf)   // ' -> "
{
    int i = 0;
    for (; s[i]; i++)
        buf[i] = s[i] == '\'' ? '"' : s[i];
    buf[i] = 0;
    return buf;
}

static LaneSet Lanes(const char* step, const char* prev)
{
    static char a[2048], b[2048];
    LaneSet o;
    memset(&o, 0x55, sizeof(o));
    LanesOfStep(Quoted(step, a), prev ? Quoted(prev, b) : NULL, &o);
    return o;
}

static void TestLanes()
{
    LaneSet o = Lanes(kStepB, kStepA);
    Check(o.n == 3 && o.valid == 4 && o.ind[0] == LANE_STRAIGHT && o.ind[1] == LANE_STRAIGHT &&
          o.ind[2] == (LANE_STRAIGHT | LANE_RIGHT), "lanes: the maneuver's own, left to right, the valid one");
    o = Lanes(kStepBBare, kStepA);
    Check(o.n == 3 && o.valid == 2 && o.ind[0] == LANE_STRAIGHT && o.ind[2] == LANE_RIGHT,
          "lanes: none of its own - the step before's last ones, 162 m before");
    o = Lanes(kStepBBare, kStepAFar);
    Check(o.n == 0, "lanes: the step before's ones 2.4 km before - none");
    o = Lanes(kStepC, kStepB);
    Check(o.n == 0, "lanes: the step before's first intersection is its own maneuver's - not taken");
    o = Lanes(kStepC, NULL);
    Check(o.n == 0, "lanes: none and no step before");
    o = Lanes(kStepOdd, NULL);
    Check(o.n == 4 && o.valid == 5 && o.ind[0] == (LANE_UTURN | LANE_SHARP_LEFT | LANE_LEFT | LANE_SLIGHT_LEFT) &&
          o.ind[1] == LANE_NONE && o.ind[2] == (LANE_SHARP_RIGHT | LANE_SLIGHT_RIGHT) && o.ind[3] == 0,
          "lanes: every arrow's name, none, an empty list");
    o = Lanes(kStepNine, NULL);
    Check(o.n == 0, "lanes: more than kMaxLanes - none");

    int t[LANE_KINDS];
    Check(LaneTurns(LANE_STRAIGHT | LANE_RIGHT, t) == 2 && t[0] == 90 && t[1] == 0, "lane turns: right, straight");
    Check(LaneTurns(LANE_UTURN | LANE_SHARP_LEFT | LANE_LEFT | LANE_SLIGHT_LEFT, t) == 4 && t[0] == -180 &&
          t[1] == -45 && t[2] == -90 && t[3] == -135, "lane turns: the left ones, a U-turn to the left");
    Check(LaneTurns(LANE_SHARP_RIGHT | LANE_SLIGHT_RIGHT, t) == 2 && t[0] == 135 && t[1] == 45, "lane turns: sharp, slight");
    Check(LaneTurns(LANE_NONE, t) == 1 && t[0] == 0, "lane turns: none - straight");
    Check(LaneTurns(0, t) == 1 && t[0] == 0, "lane turns: nothing - straight");
    Check(LaneTurns(LANE_NONE | LANE_STRAIGHT, t) == 1 && t[0] == 0, "lane turns: none and straight - one arrow");
}

static bool PathIs(const char* got, const char* want, const char* what)
{
    bool ok = !strcmp(got, want);
    if (!ok)
        printf("  %s: %s\n", what, got);
    return ok;
}

static void TestGeoPaths()
{
    char p[400];
    GeoSearchPath(GEO_PHOTON, "Lenina%205", 7, 50.1, 53.2, "", p, sizeof(p));
    Check(PathIs(p, "/api/?q=Lenina%205&limit=7&lat=53.20000&lon=50.10000", "ru"), "geo: Photon, Russian - no lang");
    GeoSearchPath(GEO_PHOTON, "Main", 5, -0.5, 51.25, "en", p, sizeof(p));
    Check(PathIs(p, "/api/?q=Main&limit=5&lat=51.25000&lon=-0.50000&lang=en", "en"), "geo: Photon, English - lang=en");
    GeoSearchPath(GEO_PHOTON, "a", 7, 1, 2, "fr", p, sizeof(p));
    Check(strstr(p, "&lang=fr") != NULL, "geo: Photon, French - its own");
    GeoSearchPath(GEO_PHOTON, "a", 7, 1, 2, "de", p, sizeof(p));
    Check(strstr(p, "&lang=de") != NULL, "geo: Photon, German - its own");
    GeoSearchPath(GEO_PHOTON, "a", 7, 1, 2, "uk", p, sizeof(p));
    Check(!strstr(p, "lang"), "geo: Photon, a language it does not know - none (it would answer 400)");
    GeoSearchPath(GEO_NOMINATIM, "Rustaveli", 7, 44.8, 41.7, "", p, sizeof(p));
    Check(PathIs(p, "/search?q=Rustaveli&format=geojson&addressdetails=1&limit=7&accept-language=ru"
                    "&viewbox=44.30000,42.20000,45.30000,41.20000", "nom"),
          "geo: Nominatim - in Russian, the box round the point preferred");
    GeoReversePath(GEO_PHOTON, 50.1, 53.2, "", p, sizeof(p));
    Check(PathIs(p, "/reverse?lon=50.100000&lat=53.200000&limit=1", "rev"), "geo: Photon's address, Russian");
    GeoReversePath(GEO_PHOTON, 50.1, 53.2, "en", p, sizeof(p));
    Check(PathIs(p, "/reverse?lon=50.100000&lat=53.200000&limit=1&lang=en", "rev en"), "geo: Photon's address, English");
    GeoReversePath(GEO_NOMINATIM, 44.8, 41.7, "", p, sizeof(p));
    Check(PathIs(p, "/reverse?lat=41.700000&lon=44.800000&format=geojson&addressdetails=1&zoom=18&accept-language=ru",
                 "rev nom"), "geo: Nominatim's address, in Russian");
    GeoSearchPath(GEO_PHOTON, "Lenina", 7, 50.1, 53.2, "en", p, 20);
    Check(strlen(p) == 19, "geo: the path cut to its room");
    GeoReversePath(GEO_NOMINATIM, 44.8, 41.7, "", p, 20);
    Check(strlen(p) == 19, "geo: the address's path cut to its room");
}

static const char kPhotonHits[] =
    "{\"type\":\"FeatureCollection\",\"features\":["
    "{\"geometry\":{\"coordinates\":[44.79,41.70]},\"properties\":{\"name\":\"Rustaveli\",\"street\":\"Zandukeli\","
    "\"housenumber\":\"2\",\"city\":\"Tbilisi\",\"state\":\"Tbilisi\"}},"
    "{\"geometry\":{\"coordinates\":[50.1,53.2]},\"properties\":{\"street\":\"Lenina\",\"housenumber\":\"5\","
    "\"city\":\"Samara\",\"state\":\"Samara Oblast\"}},"
    "{\"geometry\":{\"coordinates\":[50.2,53.3]},\"properties\":{\"housenumber\":\"7\",\"state\":\"S\"}},"
    "{\"geometry\":{\"coordinates\":[50.3,53.4]},\"properties\":{\"city\":\"Syzran\",\"state\":\"Samara Oblast\"}},"
    "{\"properties\":{\"name\":\"no point\"}},"
    "{\"geometry\":{\"coordinates\":[1,2]},\"properties\":{}}]}";

static const char kNominatimHits[] =
    "{\"type\":\"FeatureCollection\",\"features\":["
    "{\"type\":\"Feature\",\"properties\":{\"name\":\"\",\"address\":{\"road\":\"Rustaveli\",\"house_number\":\"25\","
    "\"town\":\"Rustavi\",\"state\":\"Kvemo\"}},\"geometry\":{\"type\":\"Point\",\"coordinates\":[44.99,41.55]}},"
    "{\"type\":\"Feature\",\"properties\":{\"name\":\"Theatre\",\"address\":{\"road\":\"Rustaveli\","
    "\"village\":\"V\",\"city\":\"Tbilisi\"}},\"geometry\":{\"type\":\"Point\",\"coordinates\":[44.79,41.70]}},"
    "{\"type\":\"Feature\",\"properties\":{\"name\":\"Hut\",\"address\":{\"village\":\"Vil\",\"hamlet\":\"H\"}},"
    "\"geometry\":{\"type\":\"Point\",\"coordinates\":[44.5,41.5]}},"
    "{\"type\":\"Feature\",\"properties\":{\"name\":\"Farm\",\"address\":{\"hamlet\":\"Ham\"}},"
    "\"geometry\":{\"type\":\"Point\",\"coordinates\":[44.5,41.5]}}]}";

static void TestGeoParse()
{
    SearchHit h[8];
    int n = GeoParse(kPhotonHits, h, 8);
    Check(n == 4, "geo: Photon's hits - the ones with a point and a name");
    Check(!wcscmp(h[0].name, L"Rustaveli") && !wcscmp(h[0].sub, L"Zandukeli, 2, Tbilisi") && h[0].lon == 44.79 &&
          h[0].lat == 41.70, "geo: Photon - a named place, its address and city under it (the state as the city: once)");
    Check(!wcscmp(h[1].name, L"Lenina, 5") && !wcscmp(h[1].sub, L"Samara, Samara Oblast"),
          "geo: Photon - no name: the address, the city and the state under it");
    Check(!wcscmp(h[2].name, L"7") && !wcscmp(h[2].sub, L"S"), "geo: Photon - a house number alone");
    Check(!wcscmp(h[3].name, L"Syzran") && !wcscmp(h[3].sub, L"Samara Oblast"), "geo: Photon - a city alone");
    Check(GeoParse(kPhotonHits, h, 2) == 2, "geo: no more than max");
    n = GeoParse(kNominatimHits, h, 8);
    Check(n == 4, "geo: Nominatim's hits");
    Check(!wcscmp(h[0].name, L"Rustaveli, 25") && !wcscmp(h[0].sub, L"Rustavi, Kvemo") && h[0].lon == 44.99 &&
          h[0].lat == 41.55, "geo: Nominatim - an address: the road, the house, the town and the state under it");
    Check(!wcscmp(h[1].name, L"Theatre") && !wcscmp(h[1].sub, L"Rustaveli, Tbilisi"),
          "geo: Nominatim - a named place: the city before the village");
    Check(!wcscmp(h[2].sub, L"Vil"), "geo: Nominatim - a village, not its hamlet");
    Check(!wcscmp(h[3].sub, L"Ham"), "geo: Nominatim - a hamlet");
    Check(GeoParse("{}", h, 8) == 0 && GeoParse("", h, 8) == 0, "geo: no features - none");
    n = GeoParse("{\"features\":[{\"geometry\":{\"coordinates\":[5]},\"properties\":{\"name\":\"A\",\"city\":\"B\"}}]}",
                 h, 8);
    Check(n == 1 && !wcscmp(h[0].name, L"A") && !wcscmp(h[0].sub, L"B") && h[0].lon == 5 && h[0].lat == 0,
          "geo: a one letter name and city; no latitude - 0");
    // the longest: the name cut to 79, the line under it to 95 - nothing past them (the point after them intact)
    char body[1200];
    sprintf(body, "{\"features\":[{\"geometry\":{\"coordinates\":[7,8]},\"properties\":{\"street\":\"%s\","
                  "\"housenumber\":\"%s\",\"city\":\"%s\",\"state\":\"%s\"}},"
                  "{\"geometry\":{\"coordinates\":[7,8]},\"properties\":{\"name\":\"N\",\"street\":\"%s\","
                  "\"housenumber\":\"%s\"}}]}",
            "SSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS", "99999999999999999999999",
            "CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC",
            "TTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTTT",
            "SSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS", "99999999999999999999999");
    n = GeoParse(body, h, 8);
    Check(n == 2 && wcslen(h[0].name) == 79 && wcslen(h[0].sub) == 95 && h[0].sub[65] == L'T' && h[0].lon == 7 &&
          h[0].lat == 8, "geo: a long address - its name and the line under it cut to their room");
    Check(wcslen(h[1].sub) == 95 && h[1].sub[94] == L'9' && h[1].lon == 7 && h[1].lat == 8,
          "geo: a long address under a name - cut to its room");
}

static SearchHit Hit(const wchar_t* name, double lon, double lat)
{
    SearchHit h;
    wcscpy(h.name, name);
    h.sub[0] = 0;
    h.lon = lon;
    h.lat = lat;
    return h;
}

// Nominatim's usage policy: at most a request a second; the same question not asked again (its answer kept)
static void TestGeoPolicy()
{
    Check(GeoPaceMs(5000, 0, false) == 0, "geo pace: none sent yet - now");
    Check(GeoPaceMs(5000, 4600, true) == 600, "geo pace: 400 ms after the last - 600 ms more");
    Check(GeoPaceMs(5000, 4000, true) == 0 && GeoPaceMs(5000, 3000, true) == 0, "geo pace: a second or more after - now");
    Check(GeoPaceMs(5000, 4999, true) == 999 && GeoPaceMs(5000, 5000, true) == 1000, "geo pace: just sent - a second");
    Check(GeoPaceMs(100, 0xFFFFFF00u, true) == 644, "geo pace: the tick count wrapped");
    Check(kGeoPaceMs == 1000, "geo pace: a second");
    GeoCacheClear();
    SearchHit h[7], got[7];
    int n = -1;
    Check(!GeoCacheGet("/search?q=a", got, 7, &n), "geo cache: empty - none");
    h[0] = Hit(L"A", 1, 2);
    h[1] = Hit(L"B", 3, 4);
    GeoCachePut("/search?q=a", h, 2);
    Check(GeoCacheGet("/search?q=a", got, 7, &n) && n == 2 && !wcscmp(got[1].name, L"B") && got[1].lat == 4,
          "geo cache: the same question - its hits");
    Check(GeoCacheGet("/search?q=a", got, 1, &n) && n == 1 && !wcscmp(got[0].name, L"A"), "geo cache: no more than max");
    Check(!GeoCacheGet("/search?q=b", got, 7, &n), "geo cache: another question - none");
    GeoCachePut("/search?q=none", h, 0);
    Check(GeoCacheGet("/search?q=none", got, 7, &n) && n == 0, "geo cache: \"nothing found\" kept too");
    char path[16];
    for (int i = 0; i < kGeoCache; i++) {
        sprintf(path, "/q=%d", i);
        GeoCachePut(path, h, 1);
    }
    Check(!GeoCacheGet("/search?q=a", got, 7, &n) && GeoCacheGet("/q=0", got, 7, &n) &&
          GeoCacheGet("/q=7", got, 7, &n), "geo cache: the oldest gives way");
    GeoCachePut("/q=0", h + 1, 1);
    Check(GeoCacheGet("/q=0", got, 7, &n) && n == 1 && !wcscmp(got[0].name, L"B"), "geo cache: asked again - renewed");
    Check(kGeoCache == 8, "geo cache: 8 questions");
    char longPath[400];
    memset(longPath, 'x', 399);
    longPath[399] = 0;
    GeoCachePut(longPath, h, 1);
    Check(!GeoCacheGet(longPath, got, 7, &n), "geo cache: a path past its room - not kept");
    longPath[300] = 0;
    GeoCachePut(longPath, h, 1);
    Check(!GeoCacheGet(longPath, got, 7, &n), "geo cache: a path of 300 - not kept (its room 299 and the end)");
    longPath[299] = 0;
    GeoCachePut(longPath, h, 1);
    Check(GeoCacheGet(longPath, got, 7, &n) && n == 1, "geo cache: a path of 299 - kept");
    GeoCacheClear();
    Check(!GeoCacheGet("/q=0", got, 7, &n), "geo cache: cleared");
}

static void TestGeoAsk()
{
    SearchHit away[2] = { Hit(L"Руставели", 42.0, 44.0), Hit(L"Rustaveli", 44.8, 41.7) };
    Check(GeoAskNominatim("", away, 2, 44.8, 41.7), "geo: Russian, the Russian name far, the near one not - ask");
    Check(!GeoAskNominatim("en", away, 2, 44.8, 41.7), "geo: English - never");
    SearchHit nearRu = Hit(L"улица Ленина", 50.1, 53.2);
    Check(!GeoAskNominatim("", &nearRu, 1, 50.1, 53.2), "geo: a Russian name near - Photon's answer kept");
    Check(GeoAskNominatim("", &nearRu, 0, 50.1, 53.2), "geo: no hits - ask");
    SearchHit kart = Hit(L"\x10E0\x10E3\x10E1", 44.8, 41.7);   // (Georgian letters)
    Check(GeoAskNominatim("", &kart, 1, 44.8, 41.7), "geo: a Georgian name at the point - ask");
    SearchHit yo = Hit(L"\x0451", 44.8, 41.7), last = Hit(L"\x04FF", 44.8, 41.7), past = Hit(L"\x0500", 44.8, 41.7);
    SearchHit before = Hit(L"\x03FF", 44.8, 41.7), first = Hit(L"\x0400", 44.8, 41.7);
    Check(!GeoAskNominatim("", &first, 1, 44.8, 41.7), "geo: Cyrillic from U+0400");
    Check(!GeoAskNominatim("", &yo, 1, 44.8, 41.7) && !GeoAskNominatim("", &last, 1, 44.8, 41.7),
          "geo: Cyrillic - U+0400..U+04FF");
    Check(GeoAskNominatim("", &past, 1, 44.8, 41.7) && GeoAskNominatim("", &before, 1, 44.8, 41.7),
          "geo: not Cyrillic - out of U+0400..U+04FF");
    // kGeoNearM north and east (the east's degree shorter by cos(lat): at 60 degrees half)
    SearchHit n49 = Hit(L"Ж", 30.0, 60.0 + 49800 / 111195.0), n51 = Hit(L"Ж", 30.0, 60.0 + 50200 / 111195.0);
    Check(!GeoAskNominatim("", &n49, 1, 30.0, 60.0) && GeoAskNominatim("", &n51, 1, 30.0, 60.0),
          "geo: 49.8 km north near, 50.2 km far");
    SearchHit e49 = Hit(L"Ж", 30.0 + 49800 / 55597.0, 60.0), e51 = Hit(L"Ж", 30.0 + 50200 / 55597.0, 60.0);
    Check(!GeoAskNominatim("", &e49, 1, 30.0, 60.0) && GeoAskNominatim("", &e51, 1, 30.0, 60.0),
          "geo: 49.8 km east near, 50.2 km far (at 60 degrees)");
    SearchHit w51 = Hit(L"Ж", 30.0 - 51000 / 55597.0, 60.0), s51 = Hit(L"Ж", 30.0, 60.0 - 51000 / 111195.0);
    Check(GeoAskNominatim("", &w51, 1, 30.0, 60.0) && GeoAskNominatim("", &s51, 1, 30.0, 60.0),
          "geo: 51 km west, south - far");
    Check(kGeoNearM == 50000, "geo: near is 50 km");
}

// The cases translit.py checks too (offline/test/translit_cases.txt: local<TAB>latin<TAB>the Russian name)
static void TestTranslitCases()
{
    FILE* f = fopen("..\\offline\\test\\translit_cases.txt", "rb");
    Check(f != NULL, "translit: the cases' file");
    if (!f)
        return;
    char line[512];
    int n = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n')
            continue;
        wchar_t w[512], out[128];
        w[MultiByteToWideChar(CP_UTF8, 0, line, -1, w, 511)] = 0;
        wchar_t* latin = wcschr(w, L'\t');
        wchar_t* want = latin ? wcschr(latin + 1, L'\t') : NULL;
        Check(want != NULL, "translit: a case's three columns");
        if (!want)
            break;
        *latin++ = 0;
        *want++ = 0;
        want[wcscspn(want, L"\r\n")] = 0;
        RuName(w, latin, out, 128);
        char what[600];
        _snprintf(what, sizeof(what), "translit: %s", line);
        what[sizeof(what) - 1] = 0;
        Check(!wcscmp(out, want), what);
        n++;
    }
    fclose(f);
    Check(n > 30, "translit: all the cases read");
}

static void TestTranslit()
{
    static const int kFold[][2] = { { 'A', 'a' }, { 'Z', 'z' }, { 0xC0, 0xE0 }, { 0xDE, 0xFE }, { 0xD7, 0xD7 },
        { 0x100, 0x101 }, { 0x137, 0x137 }, { 0x139, 0x13A }, { 0x148, 0x148 }, { 0x14A, 0x14B }, { 0x179, 0x17A },
        { 0x17D, 0x17E }, { 0x218, 0x219 }, { 0x21A, 0x21B }, { 0x130, 'i' }, { 0x178, 0xFF }, { 0x391, 0x3B1 },
        { 0x3A9, 0x3C9 }, { 0x3A2, 0x3A2 }, { 0x3AB, 0x3CB }, { 0x386, 0x3AC }, { 0x38F, 0x3CE }, { 0x531, 0x561 },
        { 0x556, 0x586 }, { 0x1C90, 0x10D0 }, { 0x1CBA, 0x10FA }, { 0x400, 0x450 }, { 0x40F, 0x45F },
        { 0x410, 0x430 }, { 0x42F, 0x44F }, { 'a', 'a' }, { '@', '@' }, { 0x40, 0x40 }, { 0x5B, 0x5B },
        { 0xBF, 0xBF }, { 0xDF, 0xDF }, { 0xFF, 0xFF }, { 0x138, 0x138 }, { 0x149, 0x149 }, { 0x17F, 0x17F },
        { 0x217, 0x217 }, { 0x21C, 0x21C }, { 0x390, 0x390 }, { 0x3AC, 0x3AC }, { 0x530, 0x530 }, { 0x557, 0x557 },
        { 0x1C8F, 0x1C8F }, { 0x1CBB, 0x1CBB }, { 0x3FF, 0x3FF }, { 0x430, 0x430 }, { 0 } };
    for (int i = 0; kFold[i][0]; i++) {
        char what[64];
        _snprintf(what, sizeof(what), "translit: the small form of U+%04X", kFold[i][0]);
        what[sizeof(what) - 1] = 0;
        Check(TrFold(kFold[i][0]) == kFold[i][1], what);
    }
    wchar_t out[16];
    Check(Translit(L"Shchukina", out, 4) == 3 && !wcscmp(out, L"\x0429\x0443\x043A"), "translit: cut to its room");
    Check(Translit(L"x", out, 2) == 1 && out[0] == 0x043A, "translit: a piece cut to its room");
    Check(Translit(L"", out, 16) == 0 && !out[0], "translit: nothing");
    Check(Translit(L"12345", out, 3) == 2 && !wcscmp(out, L"12"), "translit: as it is, cut to its room");
    Check(Translit(L"\x0451\x045F\x0430", out, 16) == 3 && !wcscmp(out, L"\x0451\x045F\x0430"), "translit: Cyrillic as it is");
    Check(Translit(L"Meri meri", out, 16) == 9 && !wcscmp(out, L"\x041C\x0435\x0440\x0438 \x043C\x0435\x0440\x0438"),
          "translit: a capital's piece capital, a small one small");
    Check(Translit(L"\x0401" L"e", out, 16) == 2 && out[1] == 0x0435, "translit: after a Cyrillic letter not a word's start");
    Check(Translit(L"\x10D0\x10D0 \x10D0", out, 16) == 4 && !wcscmp(out, L"\x0410\x0430 \x0410"),
          "translit: Georgian capital at a word's start");
    Check(RuName(L"\x5317\x4EAC", NULL, out, 16) == 2 && !wcscmp(out, L"\x5317\x4EAC"), "translit: no Latin name: as it is");
    Check(RuName(L"\x5317\x4EAC", L"", out, 16) == 2 && !wcscmp(out, L"\x5317\x4EAC"), "translit: an empty Latin name: as it is");
    Check(RuName(L"\x5317\x4EAC", NULL, out, 2) == 1 && out[0] == 0x5317 && !out[1], "translit: as it is, cut to its room");
    Check(RuName(L"\x2014\x0250", L"b", out, 16) == 1, "translit: U+0250 not a script with a table");
    Check(RuName(L"\x2014\x024F", L"b", out, 16) == 2, "translit: U+024F a Latin letter, U+2014 a sign");
    Check(RuName(L"\x036F\x0590\x10A0\x1C8F\x1CC0\x1FFF\x2070", L"b", out, 16) == 1, "translit: past the tables' scripts");
    Check(RuName(L"\x0370\x058F\x10FF\x1C90\x1CBF\x2000\x206F", L"b", out, 16) == 7, "translit: the tables' scripts' ends");
    TestTranslitCases();
}

// ---- aspect.h: the unit's pixels wider than tall - round and square things drawn narrower about their middle

static void TestAspectPure()
{
    Check(AspAround(110, 100, true) == 109 && AspAround(90, 100, true) == 91, "aspect: 10 px off the centre: 9");
    Check(AspAround(100, 100, true) == 100, "aspect: the centre stays");
    Check(AspAround(160, 100, true) == 154 && AspAround(40, 100, true) == 46, "aspect: 60 px: 54 either side");
    Check(AspAround(160, 100, false) == 160, "aspect off: as it was");
    RECT r = { 100, 5, 160, 65 }, n = AspRect(r, true), o = AspRect(r, false);
    Check(n.left == 103 && n.right == 157 && n.top == 5 && n.bottom == 65, "aspect: a 60 px box 54 wide, centred, as tall");
    Check(o.left == 100 && o.right == 160, "aspect off: the box as it was");
    Check(AspDisc(60, 60, 60, true) && AspDisc(58, 58, 60, true), "a square, its corners meeting: a disc");
    Check(!AspDisc(60, 60, 59, true), "corners short of meeting: a rounded square");
    Check(!AspDisc(60, 58, 60, true) && !AspDisc(58, 60, 60, true), "not square: no disc");
    Check(!AspDisc(60, 60, 60, false), "aspect off: no disc to narrow");
}

static int Drawn(const unsigned short* row, int w, unsigned short c, int* first)
{
    int n = 0;
    *first = -1;
    for (int x = 0; x < w; x++)
        if (row[x] == c) {
            if (*first < 0)
                *first = x;
            n++;
        }
    return n;
}

static void TestAspectRow()
{
    enum { W = 41 };
    unsigned short under[W], row[W];
    for (int x = 0; x < W; x++)
        under[x] = (unsigned short)(0x0841 * (x % 3));   // a back of three greys
    memcpy(row, under, sizeof(row));
    for (int x = 10; x < 31; x++)
        row[x] = 0xF800;   // 21 px of red over it
    AspNarrowRow(row, under, W, true);
    int first, n = Drawn(row, W, 0xF800, &first);
    Check(n == 19 && first == 11, "a row: 21 px drawn narrowed to 19, about the row's middle");
    Check(!memcmp(row, under, 11 * 2) && !memcmp(row + 30, under + 30, 11 * 2), "a row: the back where nothing is now");
    unsigned short edge[W];
    memcpy(edge, under, sizeof(edge));
    edge[0] = edge[W - 1] = 0xFFFF;   // a pixel at each end
    AspNarrowRow(edge, under, W, true);
    Check(edge[0] == under[0] && edge[W - 1] == under[W - 1] && edge[2] != under[2] && edge[W - 3] != under[W - 3],
          "a row: a pixel at each end - moved in to the narrowed row's ends");
    memcpy(row, under, sizeof(row));
    row[20] = 0xF800;
    row[21] = 0xF800;
    AspNarrowRow(row, under, W, false);
    Check(Drawn(row, W, 0xF800, &first) == 2 && first == 20, "aspect off: the row as drawn");
    unsigned short wide[257], back[257];
    memset(back, 0, sizeof(back));
    for (int x = 0; x < 257; x++)
        wide[x] = 0x001F;
    AspNarrowRow(wide, back, 257, true);
    Check(Drawn(wide, 257, 0x001F, &first) == 257, "a row of 257 px (past kAspRowMax): as drawn");
    unsigned short most[256];
    for (int x = 0; x < 256; x++)
        most[x] = 0x001F;
    AspNarrowRow(most, back, 256, true);
    Check(Drawn(most, 256, 0x001F, &first) == 231, "a row of 256 px (kAspRowMax): narrowed to 231");
}

// A frame 50 x 40, its rows bottom-up 52 px apart: a box of it grabbed, drawn into, narrowed
static void TestAspectBox()
{
    enum { CW = 50, CH = 40, S = 52 };
    static unsigned short f[S * CH], was[S * CH];
    for (int i = 0; i < S * CH; i++)
        f[i] = (unsigned short)(i * 37);
    memcpy(was, f, sizeof(f));
    RECT r = { 10, 5, 31, 9 };
    unsigned short* under = AspGrab(f, S, CW, CH, r, true);
    Check(under && under[0] == f[(CH - 1 - 5) * S + 10] && under[4 * 21 - 1] == f[(CH - 1 - 8) * S + 30],
          "a box grabbed: its rows top-down, packed");
    for (int y = 5; y < 9; y++)
        for (int x = 10; x < 31; x++)
            f[(CH - 1 - y) * S + x] = 0xF800;   // drawn: the box red
    AspNarrowBox(f, S, CH, r, under);
    int first, ok = 0;
    for (int y = 5; y < 9; y++)
        ok += Drawn(f + (CH - 1 - y) * S + 10, 21, 0xF800, &first) == 19 && first == 1;
    Check(ok == 4, "a box narrowed: each of its rows 19 of 21, about the middle");
    bool kept = true;
    for (int i = 0; i < S * CH; i++) {
        int y = CH - 1 - i / S, x = i % S;
        if (!(y >= 5 && y < 9 && x >= 10 && x < 31))
            kept = kept && f[i] == was[i];
    }
    Check(kept, "a box narrowed: the frame outside it as it was");
    bool sides = true;
    for (int y = 5; y < 9; y++)
        for (int x = 10; x < 31; x++)
            if (x < 11 || x >= 30)
                sides = sides && f[(CH - 1 - y) * S + x] == was[(CH - 1 - y) * S + x];
    Check(sides, "a box narrowed: its sides the frame as it was before the drawing");
    AspNarrowBox(f, S, CH, r, NULL);   // (nothing grabbed: nothing done)
    RECT out = { 40, 5, 51, 9 }, high = { 10, -1, 20, 9 }, empty = { 10, 5, 10, 9 }, low = { 10, 35, 20, 41 };
    RECT left = { -1, 5, 20, 9 }, flat = { 10, 5, 20, 5 };
    Check(!AspGrab(f, S, CW, CH, r, false), "aspect off: nothing grabbed");
    Check(!AspGrab(NULL, S, CW, CH, r, true), "no frame: nothing grabbed");
    Check(!AspGrab(f, S, CW, CH, out, true) && !AspGrab(f, S, CW, CH, high, true) && !AspGrab(f, S, CW, CH, low, true) &&
          !AspGrab(f, S, CW, CH, left, true), "a box past the frame's edge: nothing grabbed");
    Check(!AspGrab(f, S, CW, CH, empty, true) && !AspGrab(f, S, CW, CH, flat, true), "an empty box: nothing grabbed");
    RECT all = { 0, 0, CW, CH };
    unsigned short* whole = AspGrab(f, S, CW, CH, all, true);
    Check(whole && whole[0] == f[(CH - 1) * S] && whole[CW * CH - 1] == f[CW - 1], "the whole frame: grabbed");
    free(whole);
}

// The GDI's shapes narrowed (aspect.cpp): drawn black on white into a DIB, the box of what was drawn
struct Canvas {
    HDC dc;
    HBITMAP bmp;
    HGDIOBJ old;
    unsigned long* px;
    enum { N = 120 };
    Canvas()
    {
        BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), N, -N, 1, 32, BI_RGB } };
        dc = CreateCompatibleDC(NULL);
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&px, NULL, 0);
        old = SelectObject(dc, bmp);
        memset(px, 0xFF, N * N * 4);
        SelectObject(dc, GetStockObject(BLACK_BRUSH));
        SelectObject(dc, GetStockObject(BLACK_PEN));
    }
    ~Canvas()
    {
        SelectObject(dc, old);
        DeleteObject(bmp);
        DeleteDC(dc);
    }
    RECT Box()   // what was drawn: its left, top, right and bottom (past it); all 0: nothing
    {
        GdiFlush();
        RECT b = { N, N, 0, 0 };
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++)
                if ((px[y * N + x] & 0xFFFFFF) != 0xFFFFFF) {
                    b.left = x < b.left ? x : b.left;
                    b.top = y < b.top ? y : b.top;
                    b.right = x + 1 > b.right ? x + 1 : b.right;
                    b.bottom = y + 1 > b.bottom ? y + 1 : b.bottom;
                }
        if (b.right == 0)
            SetRect(&b, 0, 0, 0, 0);
        return b;
    }
};

static bool BoxIs(const RECT& b, int l, int t, int r, int bt)
{
    if (b.left == l && b.top == t && b.right == r && b.bottom == bt)
        return true;
    printf("  the box drawn: %d %d %d %d, wanted %d %d %d %d\n", b.left, b.top, b.right, b.bottom, l, t, r, bt);
    return false;
}

static void TestAspectGdi()
{
    bool was = g_asp;
    g_asp = true;
    {
        Canvas c;
        ABox(c.dc, Ellipse, 60, 39, 20, 82, 63);   // 43 x 43 about 60: 19 left, 20 right of it
        Check(BoxIs(c.Box(), 41, 20, 80, 63), "ABox, Ellipse: a 43 px disc 39 wide, centred, as tall");
    }
    {
        Canvas c;
        ARoundRect(c.dc, 60, 30, 30, 90, 90, 60);
        Check(BoxIs(c.Box(), 33, 30, 87, 90), "ARoundRect: a 60 px round box 54 wide");
    }
    {
        Canvas c;
        ABox(c.dc, Rectangle, 50, 40, 10, 61, 30);
        Check(BoxIs(c.Box(), 41, 10, 60, 30), "ABox, Rectangle: 21 px about 50 (10 left, 11 right): 19");
    }
    {
        Canvas c;
        RECT r = { 20, 5, 80, 15 };
        AFillRect(c.dc, 50, r, (HBRUSH)GetStockObject(BLACK_BRUSH));
        Check(BoxIs(c.Box(), 23, 5, 77, 15), "AFillRect: 60 px about its middle: 54");
    }
    {
        Canvas c;
        POINT tri[3] = { { 60, 10 }, { 80, 50 }, { 40, 50 } };
        APoly(c.dc, Polygon, 60, tri, 3);
        Check(BoxIs(c.Box(), 42, 10, 79, 51), "APoly, Polygon: 40 px across: 36, the tip where it was");
        Check(tri[1].x == 80, "APoly, Polygon: the caller's points left as they were");
    }
    {
        Canvas c;
        POINT l[2] = { { 30, 60 }, { 90, 60 } };
        APoly(c.dc, Polyline, 60, l, 2);
        Check(BoxIs(c.Box(), 33, 60, 87, 61), "APoly, Polyline: a 60 px line 54 long");
    }
    g_asp = false;
    {
        Canvas c;
        ABox(c.dc, Ellipse, 60, 39, 20, 82, 63);
        Check(BoxIs(c.Box(), 39, 20, 82, 63), "aspect off: ABox as Ellipse");
    }
    {
        Canvas c;
        POINT many[17];
        for (int i = 0; i < 17; i++) {
            many[i].x = 10 + i * 5;
            many[i].y = i & 1 ? 20 : 40;
        }
        APoly(c.dc, Polyline, 60, many, 17);
        Check(BoxIs(c.Box(), 0, 0, 0, 0), "APoly, Polyline: more than 16 points - none drawn");
        APoly(c.dc, Polyline, 60, many, 16);
        Check(BoxIs(c.Box(), 10, 20, 86, 41), "APoly, Polyline: 16 points drawn (off: as they are)");
    }
    g_asp = was;
}

int main()
{
    TestGeoPaths();
    TestGeoParse();
    TestGeoAsk();
    TestGeoPolicy();
    TestTranslit();
    TestRecent();
    TestStart();
    TestSegPick();
    TestLang();
    TestLangFiles();
    TestLanes();
    TestAspectPure();
    TestAspectRow();
    TestAspectBox();
    TestAspectGdi();
    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}
