// The offline router and search (offline.cpp, offsearch.cpp) on the test map (offline/test/tiny.osm, built by
// test_offline.bat into obj\test\OSMapsData\tiny): asked as OSMapsCE's download thread asks them, checked as the
// driver would see the answer. Exit code: the number of failed checks.
#include "yamaps.h"
#include <stdio.h>
#include "fling.h"
#include "zoomanim.h"
#include "trafshade.h"
#include "layers.h"

Config  g_cfg;
wchar_t g_dir[MAX_PATH];

void PathInDir(wchar_t* out, const wchar_t* name)
{
    _snwprintf(out, MAX_PATH, L"%s%s", g_dir, name);
    out[MAX_PATH - 1] = 0;
}

void Log(const char*, ...)
{
}

bool ReadWholeFile(const wchar_t*, unsigned char**, int*) { return false; }   // (image.cpp's: its zlib is used here)
void CacheCountSaved(int, int) {}   // (image.cpp's broken tiles)

int LaneValid(const WORD* lanes, int n, const char* mod);   // offline.cpp's (the lanes' JSON only uses it)

int HttpGet(const char*, bool, const char*, unsigned char**, int*, int* status, const char*, char*, int,
            const HttpExtra*)   // (no network here: the downloads are asked of FakeGet)
{
    *status = 0;
    return NET_CONNECT;
}

static int s_failed, s_checks;

static void Check(bool ok, const char* what, const char* body)
{
    s_checks++;
    if (ok)
        return;
    s_failed++;
    printf("FAIL: %s\n  %.400s\n", what, body ? body : "(no answer)");
}

static char* Route(const char* lonLat, const char* extra = "")
{
    char path[300], *body = NULL;
    int len = 0;
    _snprintf(path, sizeof(path), "/routed-car/route/v1/driving/%s?overview=full&geometries=polyline6&steps=true%s",
              lonLat, extra);
    return OfflineRoute(path, &body, &len) ? body : NULL;
}

static char* TrunkRoute(const char* lonLat, const char* extra = "")   // as asked when OSRM did not answer (no internet)
{
    char path[300], *body = NULL;
    int len = 0;
    _snprintf(path, sizeof(path), "/routed-car/route/v1/driving/%s?overview=full&geometries=polyline6&steps=true%s",
              lonLat, extra);
    return OfflineTrunkRoute(path, &body, &len) ? body : NULL;
}

// The line as route.cpp reads it: the JSON string unescaped, then Google's polyline (1e-6 degrees, lat first)
static int Line(const char* body, int* out, int max)
{
    const char* g = body ? strstr(body, "\"geometry\":\"") : NULL;
    if (!g)
        return 0;
    char enc[8192];
    int n = 0;
    for (g += 12; *g && *g != '"' && n < (int)sizeof(enc) - 1; g++)
        enc[n++] = *g == '\\' ? *++g : *g;
    enc[n] = 0;
    int pts = 0, v[2] = { 0, 0 };
    for (const char* p = enc; *p && pts < max;) {
        for (int k = 0; k < 2; k++) {
            int shift = 0, r = 0, c;
            do {
                c = *p++ - 63;
                r |= (c & 0x1f) << shift;
                shift += 5;
            } while (c >= 0x20 && *p);
            v[k] += (r & 1) ? ~(r >> 1) : (r >> 1);
        }
        out[pts * 2] = v[0];
        out[pts * 2 + 1] = v[1];
        pts++;
    }
    return pts;
}

static bool First(const char* body, int lat, int lon)   // the line starts there (within 2e-6 degrees)
{
    int p[2];
    return Line(body, p, 1) == 1 && abs(p[0] - lat) <= 2 && abs(p[1] - lon) <= 2;
}

static int Points(const char* body)
{
    static int p[4096 * 2];
    return Line(body, p, 4096);
}

static bool Last(const char* body, int lat, int lon)   // the line ends there (within 2e-6 degrees)
{
    static int p[4096 * 2];
    int n = Line(body, p, 4096);
    return n > 0 && abs(p[n * 2 - 2] - lat) <= 2 && abs(p[n * 2 - 1] - lon) <= 2;
}

static char* Ask(const char* photonPath)
{
    char* body = NULL;
    int len = 0;
    return OfflineSearch(photonPath, &body, &len) ? body : NULL;
}

static double Num(const char* body, const char* key)
{
    const char* p = body ? strstr(body, key) : NULL;
    return p ? atof(p + strlen(key)) : -1;
}

// Where the answer (UTF-8) holds the text (the source's Cyrillic: wide literals - VS2005 recodes narrow ones)
static const char* Find(const char* body, const wchar_t* text)
{
    char u[300];
    WideCharToMultiByte(CP_UTF8, 0, text, -1, u, sizeof(u), NULL, NULL);
    return body ? strstr(body, u) : NULL;
}

static bool Has(const char* body, const wchar_t* text)
{
    return Find(body, text) != NULL;
}

static int Count(const char* body, const char* s)
{
    int n = 0;
    for (const char* p = body; p && (p = strstr(p, s)) != NULL; p++)
        n++;
    return n;
}

static bool FileIs(const wchar_t* name, const char* want, int n)   // a file under the test folder holds want
{
    wchar_t path[MAX_PATH];
    PathInDir(path, name);
    HANDLE f = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    static char buf[100000];
    DWORD got = 0;
    ReadFile(f, buf, sizeof(buf), &got, NULL);
    CloseHandle(f);
    return (int)got == n && !memcmp(buf, want, n);
}

// A made-up GitHub for the download (offmaps.cpp): github.com redirects to the storage, which answers ranges of the
// test zip (206); s_failOnce - the next range request times out (a lost link); s_cancelNow - the screen's "ОТМЕНА"
// pressed meanwhile; s_seen - the region the job said it downloads
static char* s_zip;
static int   s_zipLen, s_asked, s_failOnce, s_cancelNow, s_seen;
// the storage's signed links: s_expireAt - after that many range answers every link given so far expires (403)
static int   s_stored, s_expireAt, s_sigFloor;
// Yandex Disk (the user 2026-10-30: the regions whole there): s_withDisk - the catalog tells its folder, zz whole and
// the overview; its API answers a public file's link (dl.example), which serves full.zip / overview.zip in ranges
static char* s_full;
static char* s_ov;
static int   s_fullLen, s_ovLen, s_withDisk, s_apiFail, s_ovAsks, s_catFails;
static char  s_apiQuery[512];
// the catalog on the maps' own server first (the user 2026-11-22: GitHub's storage out of reach by TLS 1.2 at some of
// its addresses): s_srvCat 0 - no answer, 1 - a catalog of three regions, 2 - 404 (not put there yet); s_ghCat - GitHub
// asked for the catalog
static int   s_srvCat, s_ghCat;
static int   s_bucketCat, s_srvAsked;   // the bucket in Yandex Object Storage before both (2026-12-16): 1 - four regions;
                                        // s_srvAsked - the own server asked for the catalog
static char  s_filesAsked[1024];   // the own server's paths asked (s_withDisk 2: the catalog tells it, 2026-11-09)

static char* FileBytes(const wchar_t* name, int* len)   // a file of obj\test (malloc)
{
    wchar_t path[MAX_PATH];
    PathInDir(path, name);
    HANDLE f = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    *len = 0;
    if (f == INVALID_HANDLE_VALUE)
        return NULL;
    *len = (int)GetFileSize(f, NULL);
    char* b = (char*)malloc(*len);
    DWORD got;
    ReadFile(f, b, *len, &got, NULL);
    CloseHandle(f);
    return b;
}

static int Body(const char* s, unsigned char** body, int* len, int* status)   // a JSON answer, 200
{
    free(*body);
    *body = (unsigned char*)_strdup(s);
    *len = (int)strlen(s);
    *status = 200;
    return NET_OK;
}

static int Ranged(const char* data, int n, const HttpExtra* x, unsigned char** body, int* len, int* status)
{
    int a = 0, b = 0;
    sscanf(x->headers, "Range: bytes=%d-%d", &a, &b);
    if (a >= n) {
        *status = 416;
        return NET_OK;
    }
    b = b < n ? b : n - 1;
    free(*body);
    *body = (unsigned char*)malloc(b - a + 2);
    memcpy(*body, data + a, b - a + 1);
    *len = b - a + 1;
    *status = 206;
    return NET_OK;
}

static int DiskGet(const char* host, const char* path, unsigned char** body, int* len, int* status,
                   const HttpExtra* x)
{
    if (!strcmp(host, "cloud-api.yandex.net")) {
        strncpy(s_apiQuery, path, sizeof(s_apiQuery) - 1);
        s_ovAsks += strstr(path, "overview.zip") != NULL;
        if (s_apiFail || strstr(path, "yy.zip")) {   // (yy: not there whole)
            *status = 404;
            return NET_OK;
        }
        return Body(strstr(path, "overview.zip") ? "{\"href\":\"https:\\/\\/dl.example\\/ov?sig=1\"}"
                                                 : "{\"href\":\"https:\\/\\/dl.example\\/full?sig=1\"}", body, len, status);
    }
    if (!x->headers)
        return NET_TIMEOUT;
    return strstr(path, "/ov") ? Ranged(s_ov, s_ovLen, x, body, len, status)
                               : Ranged(s_full, s_fullLen, x, body, len, status);
}

static int FakeGet(const char* host, bool, const char* path, unsigned char** body, int* len, int* status,
                   const HttpExtra* x)
{
    s_asked++;
    *body = (unsigned char*)malloc(1);
    *len = 0;
    if (!strcmp(host, "storage.yandexcloud.net") && !strcmp(path, "/osmapsce-maps/maps/catalog.json") && s_bucketCat)
        return Body("{\"regions\":[{\"name\":\"a1\",\"zip\":\"a1.zip\"},{\"name\":\"a2\",\"zip\":\"a2.zip\"},"
                    "{\"name\":\"a3\",\"zip\":\"a3.zip\"},{\"name\":\"a4\",\"zip\":\"a4.zip\"}]}", body, len, status);
    s_srvAsked += !strcmp(host, "osmapsce.duckdns.org") && !strcmp(path, "/maps/catalog.json");
    if (!strcmp(host, "osmapsce.duckdns.org") && !strcmp(path, "/maps/catalog.json") && s_srvCat) {
        if (s_srvCat == 2) {
            *status = 404;
            return NET_OK;
        }
        return Body("{\"regions\":[{\"name\":\"aa\",\"zip\":\"aa.zip\"},{\"name\":\"bb\",\"zip\":\"bb.zip\"},"
                    "{\"name\":\"cc\",\"zip\":\"cc.zip\"}]}", body, len, status);
    }
    s_ghCat += !strcmp(host, "github.com") && strstr(path, "catalog.json") != NULL;
    if (!strcmp(host, "github.com") && strstr(path, "catalog.json") && s_catFails-- > 0) {
        *status = 0;   // (the link lost: GitHub's storage over our TLS, 2026-10-31 - one in five)
        return NET_TIMEOUT;
    }
    if (!strcmp(host, "github.com") && strstr(path, "catalog.json")) {   // the catalog: two regions, zz's zip ours
        static const char* kCat = "{\"regions\":[{\"name\":\"tiny\",\"title\":\"T\",\"date\":\"2026-10-20\",\"zip\":"
                                  "\"tiny.zip\",\"size\":10},{\"name\":\"zz\",\"title\":\"Z\",\"date\":\"2026-10-29\","
                                  "\"zip\":\"zz.zip\",\"size\":2048}]}";
        static const char* kDiskCat = "{\"disk\":\"https://disk.example/d/x y\",\"overview\":{\"zip\":\"overview.zip\","
                                      "\"size\":2048,\"date\":\"2026-10-30\"},\"regions\":[{\"name\":\"yy\",\"title\":\"Y\",\"date\":\"2026-10-29\","
                                      "\"zip\":\"yy.zip\",\"size\":2048},{\"name\":\"zz\",\"title\":\"Z\",\"date\":\"2026-10-30\","
                                      "\"zip\":\"zz.zip\",\"size\":2048,\"full\":{\"zip\":\"zz.zip\",\"size\":300000}}]}";
        static const char* kFilesCat = "{\"files\":\"http://files.example/maps/\",\"disk\":\"https://disk.example/d/x\","
                                       "\"overview\":{\"zip\":\"overview.zip\",\"size\":2048,\"date\":\"2026-10-30\",\"files\":true},"
                                       "\"regions\":[{\"name\":\"yy\",\"title\":\"Y\",\"date\":\"2026-10-29\",\"zip\":\"yy.zip\","
                                       "\"size\":2048,\"full\":{\"zip\":\"yy.zip\",\"size\":300000}},{\"name\":\"zz\",\"title\":"
                                       "\"Z\",\"date\":\"2026-11-09\",\"zip\":\"zz.zip\",\"size\":2048,\"full\":{\"zip\":"
                                       "\"zz.zip\",\"size\":300000,\"files\": true}}]}";
        static char noDisk[1024];   // s_withDisk 3: the own server alone, no disk's link
        strcpy(noDisk, kFilesCat);
        memcpy(strstr(noDisk, "\"disk\""), "\"xxxx\"", 6);
        // 4: the disk's copies of zz and of the overview (the scheduled run's); 5: of zz only; 6: the server's overview
        // without its size
        static const char* kCopies = "{\"disk\":\"https://disk.example/d/x y\",\"overview\":{\"zip\":\"overview.zip\","
                                     "\"size\":2048,\"date\":\"2026-10-30\",\"disk\":{\"size\":2048,\"date\":\"2026-10-30\"}},"
                                     "\"regions\":[{\"name\":\"yy\",\"title\":\"Y\",\"date\":\"2026-10-29\",\"zip\":\"yy.zip\","
                                     "\"size\":2048},{\"name\":\"zz\",\"title\":\"Z\",\"date\":\"2026-10-30\",\"zip\":\"zz.zip\","
                                     "\"size\":2048,\"full\":{\"zip\":\"zz.zip\",\"size\":300000},\"disk\":{\"size\":300000,"
                                     "\"date\":\"2026-10-30\"}}]}";
        static char zzOnly[1024], noSize[1024];
        strcpy(zzOnly, kCopies);
        memcpy(strstr(zzOnly, "\"disk\":{\"size\":2048"), "\"dosk\"", 6);
        strcpy(noSize, kFilesCat);
        memcpy(strstr(noSize, "\"size\":2048,\"date\":\"2026-10-30\",\"files\""), "\"sizz\"", 6);
        const char* cats[] = { kCat, kDiskCat, kFilesCat, noDisk, kCopies, zzOnly, noSize };
        return Body(cats[s_withDisk], body, len, status);
    }
    if (s_withDisk >= 2 && !strcmp(host, "files.example")) {   // the own server: its files straight, in ranges
        strncpy(s_filesAsked + strlen(s_filesAsked), path, sizeof(s_filesAsked) - strlen(s_filesAsked) - 1);
        return !x->headers ? NET_TIMEOUT : strstr(path, "/maps/overview.zip") ? Ranged(s_ov, s_ovLen, x, body, len, status)
               : strstr(path, "/maps/zz.zip") ? Ranged(s_full, s_fullLen, x, body, len, status) : (*status = 404, NET_OK);
    }
    if (s_withDisk && (!strcmp(host, "cloud-api.yandex.net") || !strcmp(host, "dl.example")))
        return DiskGet(host, path, body, len, status, x);
    if (!strcmp(host, "github.com")) {
        *status = 302;
        _snprintf(x->location, x->locCap, "https://store.example/f%s?sig=%d", strrchr(path, '/'), s_asked);
        return NET_OK;
    }
    if (strcmp(host, "store.example") || !x->headers || s_failOnce-- > 0) {
        *status = 0;
        return NET_TIMEOUT;
    }
    const char* sig = strstr(path, "sig=");
    if (sig && atoi(sig + 4) < s_sigFloor) {
        *status = 403;   // (a link expired)
        return NET_OK;
    }
    if (s_expireAt && ++s_stored == s_expireAt)
        s_sigFloor = s_asked + 1;   // (this answer still given; the links given so far expire after it)
    s_seen = MapsBusyRegion();
    if (s_cancelNow)
        MapsCancel();
    int a = 0, b = 0;
    sscanf(x->headers, "Range: bytes=%d-%d", &a, &b);
    if (a >= s_zipLen) {
        *status = 416;
        return NET_OK;
    }
    b = b < s_zipLen ? b : s_zipLen - 1;
    free(*body);
    *body = (unsigned char*)malloc(b - a + 2);
    memcpy(*body, s_zip + a, b - a + 1);
    *len = b - a + 1;
    *status = 206;
    return NET_OK;
}

// offdata.cpp's file: mapped (the user 2026-10-29: Moscow's 99 MB graph read into memory failed on a Shturmann) -
// an aligned part straight from the view, an unaligned one copied, one past the end refused
static void* NoAlloc(size_t)   // the unit's malloc refusing a big part
{
    return NULL;
}

static void OffFileChecks()
{
    wchar_t path[MAX_PATH];
    PathInDir(path, L"..\\region.zip");
    OffFile f;
    char head[4];
    // mapped when the memory is short (Shturmann), read into memory when it is plenty (the head unit: 350 MB free -
    // HU 2026-10-31, a way across Moscow took 7.8 min paging the mapped 96 MB graph in from the card)
    Check(OffMapWanted(96 << 20, 62 << 20) && !OffMapWanted(96 << 20, 350 << 20) && OffMapWanted(100, 299) &&
          !OffMapWanted(100, 300), "file: mapped unless three times its size is free", NULL);
    g_offFreeMem = 1 << 20;
    bool read = OffOpen(&f, path, head, 4) && !f.view && OffPart(&f, 4, 8) && f.nparts == 1;
    OffClose(&f);
    Check(read, "file: memory plenty - not mapped, its parts read", NULL);
    g_offAlloc = NoAlloc;   // (HU 2026-11-13: 363 MB free, the 105 MB graph's part not given - no route, no frame)
    read = OffOpen(&f, path, head, 4) && !f.view;
    const char* m = (const char*)OffPart(&f, 4, 8);
    Check(read && f.view && m == (const char*)f.view + 4 && !f.bad && !f.nparts,
          "file: no memory for a part - mapped after all, the part from the view", NULL);
    Check(!OffPart(&f, 1, 8) && f.bad, "file: no memory, mapped, an unaligned part (copied) - refused, marked", NULL);
    OffClose(&f);
    g_offAlloc = malloc;
    g_offFreeMem = 1;
    Check(OffOpen(&f, path, head, 4) && f.view && !memcmp(head, "PK\x03\x04", 4), "file: opened, mapped", NULL);
    const char* a = (const char*)OffPart(&f, 4, 8);
    Check(a == (const char*)f.view + 4 && f.nparts == 0, "file: an aligned part - the view itself", NULL);
    const char* u = (const char*)OffPart(&f, 1, 8);
    Check(u && u != (const char*)f.view + 1 && !memcmp(u, (const char*)f.view + 1, 8) && f.nparts == 1,
          "file: an unaligned part - copied", NULL);
    Check(!OffPart(&f, f.size, 4) && f.bad, "file: past the end - refused, marked", NULL);
    OffClose(&f);
    Check(!f.view && !f.file && !f.nparts, "file: closed, all zero", NULL);
}

static bool WaitMaps()   // the job's thread done (5 s at most)
{
    wchar_t t[128];
    int got, total;
    for (int i = 0; i < 100 && MapsJob(t, 128, &got, &total) == MAPS_BUSY; i++)
        Sleep(50);
    return MapsJob(t, 128, &got, &total) == MAPS_IDLE;
}

// A file or a folder of the test's last run, whole: every file in it, read-only ones too (a mutant of Put's CreateFile,
// 2026-11-29, made its files read-only - every run after it failed to write them: 27 checks "(no answer)")
static void Remove(const wchar_t* path)
{
    SetFileAttributes(path, FILE_ATTRIBUTE_NORMAL);
    if (DeleteFile(path))
        return;
    wchar_t sub[MAX_PATH];
    _snwprintf(sub, MAX_PATH, L"%s\\*", path);
    sub[MAX_PATH - 1] = 0;
    WIN32_FIND_DATA fd;
    HANDLE h = FindFirstFile(sub, &fd);
    for (BOOL more = h != INVALID_HANDLE_VALUE; more; more = FindNextFile(h, &fd))
        if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) {
            _snwprintf(sub, MAX_PATH, L"%s\\%s", path, fd.cFileName);
            sub[MAX_PATH - 1] = 0;
            Remove(sub);
        }
    if (h != INVALID_HANDLE_VALUE)
        FindClose(h);
    RemoveDirectory(path);
}

static void RemoveLastRun()   // what the checks write (the zip's and the download's folders, the program's OSMapsData)
{
    static const wchar_t* kOut[4] = { L"OSMapsData", L"..\\unzip", L"..\\dldata", L"..\\dl.zip.part" };
    wchar_t path[MAX_PATH];
    for (int i = 0; i < 4; i++) {
        PathInDir(path, kOut[i]);
        Remove(path);
    }
}

// The maps' own server (the user 2026-11-09: Yandex Disk's upload limit ran out): the catalog's "files" folder - the
// archives put there ("files" in their entry) by their links straight, the overview too; one not rebuilt since: the
// disk's still
static void FilesChecks(const wchar_t* zz, const wchar_t* yy, const wchar_t* ov)
{
    s_withDisk = 2;
    s_apiQuery[0] = s_filesAsked[0] = 0;
    s_ovAsks = 0;
    Check(MapsList() && WaitMaps() && MapsCount() == 2, "files: the catalog", NULL);
    Check(MapsGetRegion(1) && WaitMaps() && FileIs(L"OSMapsData\\zz\\search.idx", "IDXIDXIDXIDXIDXIDXIDXIDXIDXIDX", 30)
          && strstr(s_filesAsked, "/maps/zz.zip") && strstr(s_filesAsked, "/maps/overview.zip") && !s_ovAsks,
          "files: the region whole and the overview straight from the server, not the disk", s_filesAsked);
    Remove(zz);
    Remove(ov);
    MapsGetRegion(0);
    WaitMaps();
    Check(strstr(s_apiQuery, "yy.zip") && !strstr(s_filesAsked, "yy.zip"),
          "files: a region not put there - asked of the disk", s_apiQuery);
    Remove(yy);
    Remove(ov);
    s_withDisk = 3;
    s_apiQuery[0] = 0;
    Check(MapsList() && WaitMaps() && MapsGetRegion(0) && WaitMaps() && !s_apiQuery[0] &&
          FileIs(L"OSMapsData\\yy\\search.idx", "IDXIDXIDXIDXIDXIDXIDXIDXIDXIDX", 30),
          "files: a region not put there, no disk - its graph and search from the release", s_apiQuery);
    Remove(yy);
    Remove(ov);
}

// The overview with a region from the disk (the user 2026-11-12: two sources) - only from where it has a copy; from the
// server - only with its size
static void OverviewSourceChecks(const wchar_t* zz, const wchar_t* ov)
{
    for (int k = 4; k <= 5; k++) {
        s_withDisk = k;
        s_ovAsks = 0;
        Remove(zz);
        Remove(ov);
        Check(MapsList() && WaitMaps() && MapsGetRegionFrom(1, MAPS_SRC_DISK) && WaitMaps() &&
              FileIs(L"OSMapsData\\zz\\search.idx", "IDXIDXIDXIDXIDXIDXIDXIDXIDXIDX", 30) && s_ovAsks == (k == 4 ? 1 : 0),
              k == 4 ? "overview: a region from the disk - its overview too, from there"
                     : "overview: no copy of it on the disk - not asked there", NULL);
    }
    s_withDisk = 6;
    s_filesAsked[0] = 0;
    Remove(zz);
    Remove(ov);
    Check(MapsList() && WaitMaps() && MapsGetRegion(1) && WaitMaps() && strstr(s_filesAsked, "/maps/zz.zip") &&
          !strstr(s_filesAsked, "/maps/overview.zip"), "overview: on the server, its size not told - not asked", s_filesAsked);
    Remove(zz);
    Remove(ov);
}

// The region whole from Yandex Disk (the user 2026-10-30: GitHub's downloads slow): the catalog's folder - a public
// file's link asked of the disk's API (public_key and path encoded), the zip in ranges, its big files stored - unpacked
// piece by piece (tiles.vtp over a few pieces); the overview after it when the card has none
static void DiskChecks()
{
    s_full = FileBytes(L"..\\full.zip", &s_fullLen);
    s_ov = FileBytes(L"..\\overview.zip", &s_ovLen);
    s_withDisk = 1;
    MapRegion m;
    Check(MapsList() && WaitMaps() && MapsCount() == 2 && MapsAt(1, &m) && m.fullKb == 292,
          "disk: the catalog's region whole, its size", NULL);
    wchar_t zz[MAX_PATH], ov[MAX_PATH], yy[MAX_PATH];
    PathInDir(zz, L"OSMapsData\\zz");
    Remove(zz);
    wchar_t oldTrunk[MAX_PATH], oldGraph[MAX_PATH];   // a card from before: the trunk roads' own folder
    PathInDir(oldTrunk, L"OSMapsData\\trunk");
    CreateDirectory(oldTrunk, NULL);
    PathInDir(oldGraph, L"OSMapsData\\trunk\\trunk.grf");
    HANDLE og = CreateFile(oldGraph, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    CloseHandle(og);
    Check(MapsGetRegion(1) && WaitMaps() && MapsAt(1, &m) && MapState(m) == MAP_OK, "disk: the region downloaded", NULL);
    Check(strstr(s_apiQuery, "/v1/disk/public/resources/download?public_key=https%3A%2F%2Fdisk.example%2Fd%2Fx%20y") &&
          strstr(s_apiQuery, "&path=%2Foverview.zip"), "disk: the link asked of its API, encoded", s_apiQuery);
    int n = 0;
    char* tiles = FileBytes(L"OSMapsData\\zz\\tiles.vtp", &n);
    bool same = n == 251000;
    for (int i = 0; same && i < n; i++)
        same = (unsigned char)tiles[i] == i % 251;
    free(tiles);
    Check(same && FileIs(L"OSMapsData\\zz\\search.idx", "IDXIDXIDXIDXIDXIDXIDXIDXIDXIDX", 30),
          "disk: the region whole - its tiles too, unpacked piece by piece", NULL);
    Check(FileIs(L"OSMapsData\\zz\\parking.lay", "PARKPARKPARK", 12), "disk: Moscow's park lines come with its region", NULL);
    char* ovb = FileBytes(L"OSMapsData\\overview\\overview.vtp", &n);
    Check(n == 800 && !memcmp(ovb, "OVERVIEW", 8), "disk: the overview after it", NULL);
    free(ovb);
    char* grf = FileBytes(L"OSMapsData\\overview\\trunk.grf", &n);
    Check(n == 400 && !memcmp(grf, "OSMG", 4), "disk: the trunk roads in the same pack", NULL);
    free(grf);
    Check(GetFileAttributes(oldTrunk) == 0xFFFFFFFF, "disk: the trunk roads' old folder gone", NULL);
    Check(s_ovAsks == 1, "disk: one archive for both", NULL);
    wchar_t tdate[MAX_PATH];
    PathInDir(tdate, L"..\\OSMapsData\\trunk\\region.txt");   // (the test's own graph found first: of that build too)
    HANDLE h = CreateFile(tdate, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD put;
    WriteFile(h, "name=trunk\ndate=2026-10-30\n", 27, &put, NULL);
    CloseHandle(h);
    Remove(zz);
    Check(MapsGetRegion(1) && WaitMaps() && s_ovAsks == 1, "disk: the pack there, of the catalog's build - not asked again", NULL);
    h = CreateFile(tdate, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    WriteFile(h, "name=trunk\ndate=2026-10-01\n", 27, &put, NULL);
    CloseHandle(h);
    wchar_t odate[MAX_PATH];
    PathInDir(odate, L"OSMapsData\\overview\\region.txt");
    h = CreateFile(odate, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    WriteFile(h, "name=overview\ndate=2026-10-01\n", 30, &put, NULL);
    CloseHandle(h);
    Remove(zz);
    Check(MapsGetRegion(1) && WaitMaps() && s_ovAsks == 2, "disk: the graph of another build - the pack downloaded again", NULL);
    DeleteFile(tdate);
    PathInDir(yy, L"OSMapsData\\yy");
    Remove(yy);
    Check(MapsGetRegion(0) && WaitMaps() && FileIs(L"OSMapsData\\yy\\search.idx", "IDXIDXIDXIDXIDXIDXIDXIDXIDXIDX", 30),
          "disk: a region not there whole - its graph and search from the release", NULL);
    Remove(yy);
    Remove(zz);
    s_apiFail = 1;
    MapsAt(1, &m);
    Check(MapsGetRegion(1) && WaitMaps() && MapsAt(1, &m) && MapState(m) == MAP_NEW,
          "disk: no link from its API - not written", NULL);
    s_apiFail = 0;
    Remove(zz);
    PathInDir(ov, L"OSMapsData\\overview");
    Remove(ov);
    FilesChecks(zz, yy, ov);
    OverviewSourceChecks(zz, ov);
    s_withDisk = 0;
    free(s_full);
    free(s_ov);
    Check(MapsList() && WaitMaps() && MapsCount() == 2, "disk: (the catalog as before)", NULL);
}

static void DownloadChecks()
{
    wchar_t zip[MAX_PATH], part[MAX_PATH], dir[MAX_PATH];
    PathInDir(zip, L"..\\region.zip");
    HANDLE f = CreateFile(zip, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    s_zipLen = (int)GetFileSize(f, NULL);
    s_zip = (char*)malloc(s_zipLen);
    DWORD got;
    ReadFile(f, s_zip, s_zipLen, &got, NULL);
    CloseHandle(f);
    MapsSetGet(FakeGet, 1);

    PathInDir(part, L"..\\dl.zip.part");
    DeleteFile(part);
    s_asked = 0;
    Check(MapsFetch("https://github.com/x/releases/download/maps/tiny.zip", part, 100) &&
          FileIs(L"..\\dl.zip.part", s_zip, s_zipLen), "download: in 100-byte ranges, through the redirect", NULL);
    Check(s_asked <= s_zipLen / 100 + 3, "download: the storage's link kept for the next ranges (the user's Yandex Disk "
          "2026-10-31: a redirect a piece - a quarter of the time)", NULL);
    DeleteFile(part);
    s_asked = 0;
    s_stored = 0;
    s_expireAt = 3;
    Check(MapsFetch("https://github.com/x/releases/download/maps/tiny.zip", part, 100) &&
          FileIs(L"..\\dl.zip.part", s_zip, s_zipLen), "download: the kept link expired - asked again, the file whole", NULL);
    s_expireAt = 0;
    s_sigFloor = 0;

    HANDLE h = CreateFile(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);   // a half: resumed from there
    DWORD put;
    WriteFile(h, s_zip, 150, &put, NULL);
    CloseHandle(h);
    s_failOnce = 1;
    Check(MapsFetch("https://github.com/x/releases/download/maps/tiny.zip", part, 100) &&
          FileIs(L"..\\dl.zip.part", s_zip, s_zipLen), "download: resumed after 150 bytes, past a lost link", NULL);
    s_failOnce = 9;
    DeleteFile(part);
    Check(!MapsFetch("https://github.com/x/releases/download/maps/tiny.zip", part, 100),
          "download: the link lost for good - false", NULL);
    s_failOnce = 0;

    PathInDir(dir, L"..\\dldata");
    Check(MapsInstall("https://github.com/x/releases/download/maps/tiny.zip", dir, "zipped", MAPS_GRAPH) &&
          FileIs(L"..\\dldata\\zipped\\region.txt", "name=zipped\ndate=2026-10-29\n", 28) &&
          FileIs(L"..\\dldata\\zipped\\search.idx", "IDXIDXIDXIDXIDXIDXIDXIDXIDXIDX", 30),
          "download: a region installed into its folder", NULL);
    wchar_t left[MAX_PATH];
    PathInDir(left, L"..\\dldata\\zipped.zip");
    Check(GetFileAttributes(left) == 0xFFFFFFFF, "download: the zip removed after", NULL);

    // the job, as the screen starts it: the catalog, then a region (into the program's OSMapsData here - no card),
    // no pack after it: this catalog has no disk
    Check(MapsBusyRegion() == -1, "job: no region downloaded before any", NULL);
    s_catFails = 2;
    Check(MapsList() && WaitMaps() && MapsCount() == 2, "job: the catalog loaded (the link lost twice: asked again)", NULL);
    s_catFails = 3;
    Check(MapsList() && WaitMaps() && MapsCount() == 0, "job: the link lost for good - no catalog", NULL);
    s_catFails = 0;
    Check(MapsList() && WaitMaps() && MapsCount() == 2, "job: the catalog again", NULL);
    s_srvCat = 1;
    s_ghCat = 0;
    Check(MapsList() && WaitMaps() && MapsCount() == 3 && !s_ghCat, "job: the catalog from the own server, GitHub not asked",
          NULL);
    s_bucketCat = 1;
    s_srvAsked = 0;
    s_ghCat = 0;
    Check(MapsList() && WaitMaps() && MapsCount() == 4 && !s_srvAsked && !s_ghCat,
          "job: the catalog from the bucket first, the server and GitHub not asked", NULL);
    s_bucketCat = 0;
    s_srvCat = 2;
    s_ghCat = 0;
    Check(MapsList() && WaitMaps() && MapsCount() == 2 && s_ghCat == 1, "job: not on the server (404) - GitHub's", NULL);
    s_srvCat = 0;
    Check(MapsList() && WaitMaps() && MapsCount() == 2, "job: the server out of reach - GitHub's", NULL);
    MapRegion m;
    Check(MapsAt(0, &m) && !strcmp(m.name, "tiny") && MapState(m) == MAP_OK && MapsAt(1, &m) && MapState(m) == MAP_NEW
          && !MapsAt(2, &m), "job: the card's states", NULL);
    s_asked = 0;
    Check(MapsGetRegion(1) && WaitMaps() && MapsAt(1, &m) && !strcmp(m.have, "2026-10-29") && MapState(m) == MAP_OK,
          "job: a region downloaded, the card's state after", NULL);
    Check(FileIs(L"OSMapsData\\zz\\search.idx", "IDXIDXIDXIDXIDXIDXIDXIDXIDXIDX", 30), "job: into the program's folder",
          NULL);
    Check(s_seen == 1 && MapsBusyRegion() == -1, "job: the region being downloaded told (its row's ОТМЕНА), none after",
          NULL);
    wchar_t text[128];
    int gotKb = 0, total = 0;
    Check(MapsJob(text, 128, &gotKb, &total) == MAPS_IDLE && total == 2 && wcsstr(text, L"Z"), "job: its result told",
          NULL);
    Check(!MapsGetRegion(5), "job: no such region", NULL);
    // several at once (the user 2026-11-12: ticked, one button): in turn, each one's state after
    wchar_t zzDir[MAX_PATH];
    PathInDir(zzDir, L"OSMapsData\\zz");
    Remove(zzDir);
    int both[2] = { 1, 1 }, bad[2] = { 1, 5 };   // (tiny: the card's own - its download would change the next checks)
    Check(!MapsGetRegions(bad, 2, MAPS_SRC_SERVER) && !MapsGetRegions(both, 0, MAPS_SRC_SERVER),
          "job: a list with no such region, an empty one - not started", NULL);
    Check(MapsGetRegions(both, 2, MAPS_SRC_SERVER) && WaitMaps() && MapsAt(1, &m) && MapState(m) == MAP_OK &&
          MapsBusyRegion() == -1, "job: two in turn, there after",
          NULL);

    // cancelled (the user 2026-10-30): stopped, nothing installed, the part kept for the next time; not sticking
    wchar_t zz[MAX_PATH], zzPart[MAX_PATH];
    PathInDir(zz, L"OSMapsData\\zz");
    Remove(zz);
    PathInDir(zzPart, L"OSMapsData\\zz.zip.part");
    s_cancelNow = 1;
    Check(MapsGetRegion(1) && WaitMaps() && MapsAt(1, &m) && MapState(m) == MAP_NEW &&
          GetFileAttributes(zzPart) != 0xFFFFFFFF, "cancel: stopped, not installed, the part kept", NULL);
    Check(MapsJob(text, 128, &gotKb, &total) == MAPS_IDLE && wcsstr(text, L"остановлена"), "cancel: told", NULL);
    s_cancelNow = 0;
    Check(MapsGetRegion(1) && WaitMaps() && MapsAt(1, &m) && MapState(m) == MAP_OK, "cancel: the next one goes on",
          NULL);
    DiskChecks();
    MapsSetGet(NULL, 0);
    free(s_zip);

    // the real one's target (this PC's: a drive with \OSMapsData, a removable one, or the program's folder)
    wchar_t target[MAX_PATH], prog[MAX_PATH];
    OffWriteDir(target);
    PathInDir(prog, L"OSMapsData");
    size_t tl = wcslen(target);
    Check(tl > 11 && !wcscmp(target + tl - 11, L"\\OSMapsData") &&
          (!wcscmp(target, prog) || (target[1] == L':' && tl == 13)), "download: its folder - a drive's or ours", NULL);
}

// json.cpp (shared now: the catalog read with it): escapes, nesting, a string cut short
// The roads' levels (the user 2026-11-02: a way across Moscow never ended - other navigators take seconds): near the
// ends every road, farther from 5 km the tertiary and up, past 20 km the main roads only; a search with none found
// asks again with fewer limits (level 1: the tertiary and up past 5 km; 0: every road)
static void LevelChecks()
{
    Check(RoadTier(0) == 0 && RoadTier(1) == 0 && RoadTier(2) == 0 && RoadTier(9) == 0 && RoadTier(11) == 0,
          "levels: motorway, trunk, primary and their links - the main roads", NULL);
    Check(RoadTier(3) == 1 && RoadTier(4) == 1 && RoadTier(12) == 1 && RoadTier(13) == 1,
          "levels: secondary, tertiary and their links", NULL);
    Check(RoadTier(5) == 2 && RoadTier(6) == 2 && RoadTier(8) == 2 && RoadTier(14) == 2 && RoadTier(15) == 2,
          "levels: unclassified, residential, service, road, track - the minor", NULL);
    Check(HierAllows(2, 4999, 2) && !HierAllows(2, 5000, 2) && HierAllows(1, 19999, 2) && !HierAllows(1, 20000, 2) &&
          HierAllows(0, 1000000, 2), "levels: every road near the ends, the tertiary to 20 km, then the main", NULL);
    Check(HierAllows(1, 50000, 1) && !HierAllows(2, 5000, 1) && HierAllows(2, 4999, 1) && HierAllows(2, 1000000, 0),
          "levels: asked again - the tertiary and up, at last every road", NULL);
    // a turn's cost by its sharpness (east, then: x east, y north; OSRM's car profile in steps), tenths of a second
    Check(TurnCostDs(100, 0, 100, 0) == 0 && TurnCostDs(100, 0, 100, 50) == 0 && TurnCostDs(100, 0, 100, -50) == 0,
          "turn cost: straight on and up to 30 degrees - none", NULL);
    Check(TurnCostDs(100, 0, 100, 60) == 5 && TurnCostDs(100, 0, 100, -170) == 5, "turn cost: 31-60 degrees - 0.5 s",
          NULL);
    Check(TurnCostDs(100, 0, 100, 175) == 20 && TurnCostDs(100, 0, 0, 100) == 20 && TurnCostDs(100, 0, 0, -100) == 20,
          "turn cost: 61-90 degrees - 2 s", NULL);
    Check(TurnCostDs(100, 0, -50, 100) == 45 && TurnCostDs(100, 0, -50, -100) == 45, "turn cost: 91-120 degrees - 4.5 s",
          NULL);
    Check(TurnCostDs(100, 0, -100, 80) == 65 && TurnCostDs(100, 0, -100, -60) == 65, "turn cost: 121-150 degrees - 6.5 s",
          NULL);
    Check(TurnCostDs(100, 0, -100, 10) == 200 && TurnCostDs(100, 0, -100, 0) == 200, "turn cost: back the way - 20 s",
          NULL);
    Check(TurnCostDs(0, 0, 100, 0) == 0 && TurnCostDs(100, 0, 0, 0) == 0, "turn cost: a move of no length - none", NULL);
    Check(TurnCostDs(60, 80, 80, 60) == 0 && TurnCostDs(60, 80, 80, -60) == 20 && TurnCostDs(-60, 80, 80, 60) == 20,
          "turn cost: moves off the axes (16, 90, 90 degrees)", NULL);
    Check(TurnCostDs(0, 100000, 100000, 0) == 20, "turn cost: 100 km moves, no overflow", NULL);
    // the classes' edges (tangents 0.577, 1.732 x 1000): an edge in the sharper class
    Check(TurnCostDs(10000, 0, 10000, 5769) == 0 && TurnCostDs(1000, 0, 1000, 577) == 5 &&
          TurnCostDs(10000, 0, 10000, 17319) == 5 && TurnCostDs(1000, 0, 1000, 1732) == 20 && TurnCostDs(1, 0, 1, 1000) == 20,
          "turn cost: the edges ahead (30, 60 degrees; nearly 90)", NULL);
    Check(TurnCostDs(10000, 0, -10000, 17321) == 45 && TurnCostDs(10000, 0, -10000, 17319) == 65 &&
          TurnCostDs(1000, 0, -1000, 1732) == 65 && TurnCostDs(10000, 0, -10000, 5771) == 65 &&
          TurnCostDs(10000, 0, -10000, 5769) == 200 && TurnCostDs(1000, 0, -1000, 577) == 200,
          "turn cost: the edges back (120, 150 degrees)", NULL);
    // off a road that goes on (the user 2026-11-14: Щёлковское шоссе -> its дублёр and back for a light less): 6 s
    Check(LeaveCostDs(5, 9, true) == 60, "leave: off a named road that goes on, onto another - 6 s", NULL);
    Check(LeaveCostDs(5, 0, true) == 60, "leave: off it onto an unnamed one (a link) - 6 s", NULL);
    Check(LeaveCostDs(5, 5, true) == 0, "leave: on along it - none", NULL);
    Check(LeaveCostDs(5, 9, false) == 0, "leave: the road ends here (or only renames) - none", NULL);
    Check(LeaveCostDs(0, 9, true) == 0, "leave: from an unnamed road - none", NULL);
    // by the graph's bearings (256 a circle): 21 = 29.5 degrees, 22 = 30.9, 42 = 59, 43 = 60.5, 64 = 90, 65 = 91.4,
    // 85 = 119.5, 86 = 120.9, 106 = 149, 107 = 150.5
    Check(TurnCostB(64, 64) == 0 && TurnCostB(64, 85) == 0 && TurnCostB(64, 43) == 0 && TurnCostB(250, 15) == 0,
          "turn cost by bearings: up to 30 degrees, either way, across north - none", NULL);
    Check(TurnCostB(0, 22) == 5 && TurnCostB(0, 42) == 5 && TurnCostB(0, 234) == 5, "turn cost by bearings: 31-60 - 0.5 s",
          NULL);
    Check(TurnCostB(0, 43) == 20 && TurnCostB(0, 64) == 20 && TurnCostB(0, 192) == 20, "turn cost by bearings: 61-90 - 2 s",
          NULL);
    Check(TurnCostB(0, 65) == 45 && TurnCostB(0, 85) == 45, "turn cost by bearings: 91-120 - 4.5 s", NULL);
    Check(TurnCostB(0, 86) == 65 && TurnCostB(0, 106) == 65 && TurnCostB(0, 150) == 65,
          "turn cost by bearings: 121-150 - 6.5 s", NULL);
    Check(TurnCostB(0, 107) == 200 && TurnCostB(0, 128) == 200 && TurnCostB(200, 72) == 200,
          "turn cost by bearings: back the way - 20 s", NULL);
}

// The lanes one may take for a maneuver (the user 2026-11-22: the lanes as OSRM shows them): each lane's indications'
// bits in OSRM's order (none 1, uturn 2, sharp right 4, right 8, slight right 16, straight 32, slight left 64, left 128,
// sharp left 256), left to right -> the lanes' mask (lane 0 = bit 0); 0 = no lane fits (none shown)
static void LaneChecks()
{
    const WORD cross[] = { 128, 32, 32 | 8 };   // left | through | through;right
    Check(LaneValid(cross, 3, "right") == 4 && LaneValid(cross, 3, "left") == 1 && LaneValid(cross, 3, "straight") == 6,
          "lanes: a crossing - the lanes of the turn's arrow", NULL);
    const WORD exit[] = { 32, 32, 32 | 16 };    // through | through | through;slight_right
    Check(LaneValid(exit, 3, "slight right") == 4 && LaneValid(exit, 3, "right") == 4 &&
          LaneValid(exit, 3, "sharp right") == 4, "lanes: no arrow of the turn's own - its side's", NULL);
    Check(LaneValid(exit, 3, "slight left") == 1 && LaneValid(exit, 3, "left") == 0,
          "lanes: none to that side - a fork keeps to the outer straight lane, a turn none", NULL);
    const WORD blank[] = { 128, 1, 1 };         // left | none | none
    Check(LaneValid(blank, 3, "straight") == 6 && LaneValid(blank, 3, "right") == 4 &&
          LaneValid(blank, 3, "slight right") == 4, "lanes: an unmarked lane - straight, the outer one also the turn", NULL);
    const WORD back[] = { 2 | 128, 32 }, left[] = { 128, 32 }, right[] = { 32, 8 };
    Check(LaneValid(back, 2, "uturn") == 1 && LaneValid(left, 2, "uturn") == 1 && LaneValid(right, 2, "uturn") == 0,
          "lanes: a U-turn - its arrow, else the left lanes", NULL);
    Check(LaneValid(right, 2, "sharp left") == 0 && LaneValid(right, 2, "slight left") == 1,
          "lanes: left of straight lanes only - a fork the leftmost, a turn none", NULL);
    const WORD bend[] = { 64, 16 };
    Check(LaneValid(bend, 2, "straight") == 0 && LaneValid(bend, 2, "none") == 0 && LaneValid(bend, 2, "x") == 0,
          "lanes: straight with no straight lane, an unknown modifier - none", NULL);
    WORD many[17];
    for (int i = 0; i < 17; i++)
        many[i] = 32;
    Check(LaneValid(many, 16, "straight") == 0xFFFF && LaneValid(many, 17, "straight") == 0,
          "lanes: up to 16 (the mask)", NULL);
}

static void JsonChecks()
{
    char s[64];
    JStr("\"a\\nb\\t\\\"c\\\\\\/\\u0410\\u00e9z\\r\\b\\f\"", s, sizeof(s));
    Check(!strcmp(s, "a b \"c\\/\xD0\x90\xC3\xA9z"), "json: the escapes (\\u to UTF-8, 2 and 1 bytes)", s);
    JStr("\"\\u20ac\"", s, sizeof(s));
    Check(!strcmp(s, "\xE2\x82\xAC"), "json: a 3-byte \\u", s);
    JStr("\"ab\\", s, sizeof(s));
    Check(!strcmp(s, "ab"), "json: cut after a backslash", s);
    Check(JNum(JKey("{\"a\":[1,{\"b\":\"x]}\\\"\"}],\"c\":2}", "c"), 0) == 2, "json: past nested values and strings",
          NULL);
    Check(!JKey("{\"a\":1}", "b") && !JKey("[1]", "a") && !JFirst("[]") && !JFirst("{}"), "json: none where none",
          NULL);
}

// The regions' maps on the unit (offmaps.cpp, the user 2026-10-29): the release's catalog, what the card has, a
// region's zip unpacked, the download's URLs
static void MapsChecks()
{
    wchar_t app[MAX_PATH];
    PathInDir(app, L".");
    CreateDirectory(app, NULL);   // the program's folder (obj\test\app: as the unit's, there before)
    PathInDir(app, L"OSMapsData\\zz");
    Remove(app);                  // the last run's download
    static const char* kCat = "{\"version\":1,\"made\":\"x\",\"regions\":[{\"name\":\"tiny\",\"title\":\"\xD0\xA2\xD0\xB5"
                              "\xD1\x81\xD1\x82\",\"date\":\"2026-10-27\",\"zip\":\"tiny.zip\",\"size\":2048000,"
                              "\"bbox\":[1,2,3,4]},{\"name\":\"zz\",\"title\":\"Z\",\"date\":\"2026-10-28\","
                              "\"zip\":\"zz.zip\",\"size\":100}]}";
    MapRegion r[4];
    int n = MapsCatalog(kCat, r, 4);
    Check(n == 2 && !strcmp(r[0].name, "tiny") && !strcmp(r[0].title, "\xD0\xA2\xD0\xB5\xD1\x81\xD1\x82") &&
          !strcmp(r[0].date, "2026-10-27") && !strcmp(r[0].zip, "tiny.zip") && r[0].sizeKb == 2000 &&
          !strcmp(r[1].name, "zz") && r[1].sizeKb == 0, "maps: the catalog read", NULL);
    Check(MapsCatalog(kCat, r, 1) == 1 && MapsCatalog("{}", r, 4) == 0 && MapsCatalog("garbage", r, 4) == 0,
          "maps: the catalog bounded, nothing from a bad one", NULL);
    Check(!r[0].diskKb && !r[0].diskDate[0] && !r[0].foreign, "maps: no disk copy, not far - as an old catalog", NULL);
    static const char* kFar = "{\"regions\":[{\"name\":\"bayern\",\"zip\":\"bayern.zip\",\"far\":true,"
                              "\"disk\":{\"size\":3072,\"date\":\"2026-11-05\"}}]}";
    Check(MapsCatalog(kFar, r, 4) == 1 && r[0].foreign && r[0].diskKb == 3 && !strcmp(r[0].diskDate, "2026-11-05"),
          "maps: a far region, its disk copy's size and date", NULL);
    MapRegion a, b;
    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    strcpy(a.title, "B");
    strcpy(b.title, "A");
    b.foreign = true;
    Check(MapsOrder(&a, &b) < 0 && MapsOrder(&b, &a) > 0, "maps: the far ones last", NULL);
    b.foreign = false;
    Check(MapsOrder(&a, &b) > 0, "maps: by the title otherwise", NULL);
    strcpy(a.date, "2026-11-11");
    strcpy(a.diskDate, "2026-11-05");
    Check(MapsDiskOld(a), "maps: the disk's copy older than the region's build - told old", NULL);
    strcpy(a.diskDate, "2026-11-11");
    Check(!MapsDiskOld(a), "maps: the same day - not old", NULL);
    a.diskDate[0] = 0;
    Check(!MapsDiskOld(a), "maps: no disk copy - not old", NULL);
    n = MapsCatalog(kCat, r, 4);
    MapsHave(r, n);   // tiny on the card (region.txt 2026-10-20), zz not
    Check(!strcmp(r[0].have, "2026-10-20") && !r[1].have[0], "maps: the card's dates", NULL);
    Check(MapState(r[0]) == MAP_UPDATE && MapState(r[1]) == MAP_NEW, "maps: newer in the catalog, not on the card", NULL);
    strcpy(r[0].date, "2026-10-20");
    Check(MapState(r[0]) == MAP_OK, "maps: the same date - up to date", NULL);

    char host[64];
    bool https = false;
    const char* path = NULL;
    Check(UrlSplit("https://release-assets.githubusercontent.com/a/b?x=1", host, 64, &https, &path) &&
          !strcmp(host, "release-assets.githubusercontent.com") && https && !strcmp(path, "/a/b?x=1"),
          "maps: an https URL split", NULL);
    Check(UrlSplit("http://h.org/p", host, 64, &https, &path) && !https && !strcmp(path, "/p") &&
          !UrlSplit("ftp://x/y", host, 64, &https, &path) && !UrlSplit("https://h.org", host, 64, &https, &path),
          "maps: http too, nothing else", NULL);

    static const char* kFiles[3] = { "route.grf", "search.idx", "region.txt" };
    wchar_t zip[MAX_PATH], dir[MAX_PATH];
    PathInDir(zip, L"..\\region.zip");
    PathInDir(dir, L"..\\unzip");
    Check(ZipExtract(zip, dir, kFiles, 3), "maps: a region's zip unpacked", NULL);
    static char grf[256 * 300];
    for (int i = 0; i < (int)sizeof(grf); i++)
        grf[i] = (char)(i % 256);
    Check(FileIs(L"..\\unzip\\route.grf", grf, sizeof(grf)), "maps: a deflated file whole", NULL);
    Check(FileIs(L"..\\unzip\\search.idx", "IDXIDXIDXIDXIDXIDXIDXIDXIDXIDX", 30), "maps: a stored file whole", NULL);
    Check(FileIs(L"..\\unzip\\region.txt", "name=zipped\ndate=2026-10-29\n", 28), "maps: region.txt", NULL);
    static const char* kMissing[1] = { "nope.bin" };
    Check(!ZipExtract(zip, dir, kMissing, 1), "maps: a file the zip has not - false", NULL);
    static const char* kMaybe[2] = { "?nope.bin", "region.txt" };
    Check(ZipExtract(zip, dir, kMaybe, 2), "maps: \"?\" - it may be missing, the rest goes on", NULL);
    static const char* kLayers[1] = { "?layers.lay" };
    wchar_t full[MAX_PATH];
    PathInDir(full, L"..\\full.zip");
    Check(ZipExtract(full, dir, kLayers, 1) && FileIs(L"..\\unzip\\layers.lay", "LAYLAYLAYLAY", 12), "maps: \"?\" - there: unpacked", NULL);
}

static bool Writable(const wchar_t* name)   // the data folder's file can be opened for writing (nothing holds it)
{
    wchar_t path[MAX_PATH];
    PathInDir(path, name);
    HANDLE f = CreateFile(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    CloseHandle(f);
    return true;
}

// A region downloaded again while its graph and index are in use (the user 2026-10-30: Moscow's oblast "failed" -
// its route.grf held by the route just made, the zip not unpacked over it): OfflineDrop lets them go
// The map's inertia (fling.cpp; the user 2026-11-04: "rubber" scrolling - the map goes on after the finger, by its
// speed at the release (VestaCore vtouch), and slows down)
static double Glide(Fling* f, int stepMs, int steps, double* dy)
{
    double sx = 0, sy = 0, x, y;
    for (int i = 0; i < steps && FlingStep(f, stepMs, &x, &y); i++) {
        sx += x;
        sy += y;
    }
    *dy = sy;
    return sx;
}

static void FlingChecks()
{
    Fling f;
    double dy;
    Check(FlingStart(&f, 1, 0), "fling: a quick swipe (1 px/ms) goes on", NULL);
    double sx = Glide(&f, 20, 200, &dy);
    Check(sx > 250 && sx < 325 && fabs(dy) < 0.5, "fling: ~ speed x 325 ms on, the finger's way only", NULL);
    Check(!FlingStep(&f, 20, &sx, &dy), "fling: then it stops", NULL);

    Check(!FlingStart(&f, 0.1, 0), "fling: a slow drag - none", NULL);
    Check(!FlingStart(&f, 0, 0), "fling: no speed (the finger stood) - none", NULL);
    Check(FlingStart(&f, 0, -0.31), "fling: just past 0.3 px/ms - on", NULL);
    double x1, y1;
    FlingStart(&f, 20, 0);
    FlingStep(&f, 1, &x1, &y1);
    Check(x1 > 3.5 && x1 <= 4.0, "fling: its speed capped (4 px/ms)", NULL);

    Fling a, b;   // the same way whatever the frames
    FlingStart(&a, 1, 0);
    b = a;
    double ya, yb, xa = Glide(&a, 10, 400, &ya), xb = Glide(&b, 80, 50, &yb);
    Check(fabs(xa - xb) < 3, "fling: short frames and long ones - the same way", NULL);

    FlingStart(&f, 0.1, 0);
    Check(!FlingStep(&f, 20, &x1, &y1) && x1 == 0 && y1 == 0, "fling: not started - nothing moves", NULL);

    Check(FlingStart(&f, 3, 3), "fling: a quick diagonal goes on", NULL);   // 4.24 px/ms: capped to 4 by its length
    FlingStep(&f, 1, &x1, &y1);
    Check(x1 > 2.6 && x1 < 2.9 && y1 > 2.6 && y1 < 2.9, "fling: a diagonal capped by its length", NULL);

    FlingStart(&f, -1, -0.5);   // to the west, and up
    sx = Glide(&f, 20, 200, &dy);
    Check(sx < -250 && dy < -120 && dy > -170, "fling: west and up, both ways", NULL);
}

static bool Near(double a, double b)
{
    return a > b - 0.02 && a < b + 0.02;
}

static void ZoomChecks()   // the zoom's change shown smoothly (zoomanim.cpp)
{
    ZoomAnim a = { false, 0, 0, 0 };
    double s = 0;
    ZoomAnimStart(&a, 1000, 1);
    Check(ZoomAnimScale(&a, 1000, &s) && Near(s, 1), "zoom: closer - the frame as it was at first", NULL);
    Check(ZoomAnimScale(&a, 1000 + kZoomMs / 2, &s) && Near(s, 1.414), "zoom: halfway in time - halfway in scale", NULL);
    double s1, s2;
    ZoomAnimScale(&a, 1010, &s1);
    ZoomAnimScale(&a, 1020, &s2);
    Check(s2 - s1 < 0.01 && s1 >= 1, "zoom: eased at the start", NULL);
    ZoomAnimScale(&a, 1000 + kZoomMs - 1, &s);
    Check(s > 1.98 && s <= 2, "zoom: about twice at the end", NULL);
    Check(!ZoomAnimScale(&a, 1000 + kZoomMs, &s) && !a.on && Near(s, 2), "zoom: then over - the new zoom's frame", NULL);
    ZoomAnimStart(&a, 2000, -1);
    Check(ZoomAnimScale(&a, 2000 + kZoomMs / 2, &s) && Near(s, 0.707), "zoom: farther - the frame shrinks (over again)",
          NULL);
    ZoomAnimStart(&a, 3000, -1);   // another level meanwhile: from where it is, on to a quarter
    ZoomAnimScale(&a, 3000 + kZoomMs / 2, &s1);
    ZoomAnimStart(&a, 3000 + kZoomMs / 2, -1);
    ZoomAnimScale(&a, 3000 + kZoomMs / 2, &s2);
    Check(Near(s1, s2), "zoom: a level more meanwhile - no jump", NULL);
    Check(ZoomAnimScale(&a, 3000 + kZoomMs / 2 + kZoomMs - 1, &s) && s > 0.24 && s < 0.26,
          "zoom: ... and on to both levels", NULL);
    ZoomAnimStart(&a, 6000, 1);   // the last one over by the clock, never asked: a new one from the frame as it is
    ZoomAnimStart(&a, 6000 + kZoomMs * 3, 1);
    Check(ZoomAnimScale(&a, 6000 + kZoomMs * 3, &s) && Near(s, 1), "zoom: after a finished one - anew", NULL);
    ZoomAnimStart(&a, 7000, 1);   // the new zoom's points (the car) onto the frame shown: half as far at first, then as is
    ZoomAnimScale(&a, 7000, &s);
    Check(Near(ZoomAnimNew(&a, s), 0.5), "zoom: the new frame's points - half way out at first", NULL);
    ZoomAnimScale(&a, 7000 + kZoomMs - 1, &s);
    Check(ZoomAnimNew(&a, s) > 0.99 && ZoomAnimNew(&a, s) <= 1.0, "zoom: ... where they are at the end", NULL);
    ZoomAnimStart(&a, 8000, 1);   // asked late: the end's scale, not further
    Check(!ZoomAnimScale(&a, 8000 + kZoomMs * 3 / 2, &s) && Near(s, 2), "zoom: asked late - the end's scale", NULL);
    ZoomAnimStart(&a, 9000, 1);   // the next one just as this one ends: anew
    ZoomAnimStart(&a, 9000 + kZoomMs, 1);
    Check(ZoomAnimScale(&a, 9000 + kZoomMs, &s) && Near(s, 1), "zoom: one more just at the end - anew", NULL);
    ZoomAnim off = { false, 0, 0, 0 };
    Check(!ZoomAnimScale(&off, 5000, &s) && Near(s, 1), "zoom: not started - none", NULL);

    RECT map = { 0, 0, 800, 480 }, r;
    ZoomAnimRect(2, 400, 240, map, &r);
    Check(r.left == -400 && r.top == -240 && r.right == 1200 && r.bottom == 720, "zoom: twice around the center", NULL);
    ZoomAnimRect(2, 400, 400, map, &r);   // the car near the bottom: it stays where it is
    Check(r.left == -400 && r.top == -400 && r.right == 1200 && r.bottom == 560, "zoom: twice around the car", NULL);
    ZoomAnimRect(0.5, 400, 400, map, &r);
    Check(r.left == 200 && r.top == 200 && r.right == 600 && r.bottom == 440, "zoom: half around the car", NULL);
    RECT part = { 100, 50, 700, 450 };
    ZoomAnimRect(1, 300, 200, part, &r);
    Check(r.left == 100 && r.top == 50 && r.right == 700 && r.bottom == 450, "zoom: scale 1 - the map's own rect", NULL);
}

// The map moved by the finger or the fling (the user 2026-11-23: "the map jumps under the finger"): the last full frame
// shifted (zoomanim.cpp FrameShift, FrameUncovered)
static bool SameRect(const RECT& r, int l, int t, int rr, int bb)
{
    return r.left == l && r.top == t && r.right == rr && r.bottom == bb;
}

static void ShiftChecks()
{
    int ox = 9, oy = 9;
    Check(FrameShift(1000, 2000, 1000, 2000, 800, 480, &ox, &oy) && ox == 0 && oy == 0, "shift: the same view - none",
          NULL);
    Check(FrameShift(1000, 2000, 1010.4, 1989.4, 800, 480, &ox, &oy) && ox == -10 && oy == 11,
          "shift: the view east and north - the frame west and south, rounded", NULL);
    Check(FrameShift(1000, 2000, 1200, 1880, 800, 480, &ox, &oy) && ox == -200 && oy == 120,
          "shift: a quarter of the map's width and height - still shifted", NULL);
    Check(!FrameShift(1000, 2000, 1201, 2000, 800, 480, &ox, &oy), "shift: past a quarter of its width - drawn anew",
          NULL);
    Check(!FrameShift(1000, 2000, 1000, 2121, 800, 480, &ox, &oy), "shift: past a quarter of its height - drawn anew",
          NULL);

    RECT map = { 0, 40, 800, 520 }, u[2];
    Check(FrameUncovered(map, 0, 0, u) == 0, "shift: none - nothing uncovered", NULL);
    Check(FrameUncovered(map, 10, 0, u) == 1 && SameRect(u[0], 0, 40, 10, 520), "shift: east - the left strip", NULL);
    Check(FrameUncovered(map, -10, 0, u) == 1 && SameRect(u[0], 790, 40, 800, 520), "shift: west - the right strip",
          NULL);
    Check(FrameUncovered(map, 0, 5, u) == 1 && SameRect(u[0], 0, 40, 800, 45), "shift: south - the top strip", NULL);
    Check(FrameUncovered(map, -10, -5, u) == 2 && SameRect(u[0], 790, 40, 800, 520) && SameRect(u[1], 0, 515, 790, 520),
          "shift: north-west - the right strip, the bottom one beside it", NULL);
    Check(FrameUncovered(map, 1, 1, u) == 2 && SameRect(u[0], 0, 40, 1, 520) && SameRect(u[1], 1, 40, 800, 41),
          "shift: 1 px east and south - the 1 px strips", NULL);
}

static bool PutFile(const wchar_t* path, const char* a, DWORD na, const char* b, DWORD nb)   // a, then b
{
    HANDLE f = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD wa = 0, wb = 0;
    WriteFile(f, a, na, &wa, NULL);
    WriteFile(f, b, nb, &wb, NULL);
    CloseHandle(f);
    return wa == na && wb == nb;
}

// An index made before the Russian names (no 'OSMR' part after the grid) or with a part this build does not know
// there: searched as before, without the Russian names (the user 2026-12-13: the old regions keep working)
static void OldIndexChecks()
{
    wchar_t path[MAX_PATH];
    PathInDir(path, L"..\\OSMapsData\\tiny\\search.idx");
    static char idx[200000];
    DWORD len = 0;
    OfflineSearchDrop();
    HANDLE f = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) {
        ReadFile(f, idx, sizeof(idx), &len, NULL);
        CloseHandle(f);
    }
    DWORD ru = len;   // where the 'OSMR' part begins
    for (DWORD i = 0; i + 16 <= len; i++)
        if (!memcmp(idx + i, "OSMR", 4))
            ru = i;
    Check(len && len < sizeof(idx) && ru < len, "old index: the test's index has the Russian names", NULL);
    static const char kOther[16] = { 'O', 'S', 'M', 'X', (char)0xFF, (char)0xFF };   // (65535 rows: past the file)
    static const char* const kWhat[2] = { "old index", "another part after the grid" };
    for (int k = 0; k < 2; k++) {
        char what[100];
        Check(PutFile(path, idx, ru, kOther, k ? 16 : 0), "old index: written", NULL);
        char* b = Ask("/api/?q=%D0%A2%D0%B5%D1%81%D1%82%D0%BE%D0%B2%D1%81%D0%BA&limit=7&lat=53.0&lon=50.0");   // Тестовск
        _snprintf(what, sizeof(what), "%s: searched as before", kWhat[k]);
        Check(Has(b, L"\"name\":\"Тестовск\""), what, b);
        free(b);
        b = Ask("/api/?q=%D0%BB%D0%B8%D0%BA%D0%B0&limit=7&lat=53.0&lon=50.0");   // лика: Līkā iela in Russian letters
        _snprintf(what, sizeof(what), "%s: no Russian names", kWhat[k]);
        Check(!Has(b, L"\"name\":\"Лика иела\",\"street\":\"\",\"housenumber\":\"\",\"city\":\"Тестовск\""), what, b);
        free(b);
        OfflineSearchDrop();
    }
    Check(PutFile(path, idx, len, "", 0), "old index: the test's index put back", NULL);
}

static void DropChecks()
{
    char* r = Route("50.000,53.000;50.006,53.000");
    char* a = Ask("/api/?q=%D0%A2%D0%B5%D1%81%D1%82%D0%BE%D0%B2%D1%81%D0%BA&limit=7&lat=53.0&lon=50.0");   // Тестовск
    Check(r && a && !Writable(L"..\\OSMapsData\\tiny\\route.grf") && !Writable(L"..\\OSMapsData\\tiny\\search.idx"),
          "drop: the graph and the index held while loaded", r);
    free(r);
    free(a);
    OfflineDrop();
    Check(Writable(L"..\\OSMapsData\\tiny\\route.grf") && Writable(L"..\\OSMapsData\\tiny\\search.idx"),
          "drop: free to be written over", NULL);
    r = Route("50.000,53.000;50.006,53.000");
    Check(r != NULL, "drop: loaded again when asked", r);
    free(r);
    free(Ask("/api/?q=%D0%A2%D0%B5%D1%81%D1%82%D0%BE%D0%B2%D1%81%D0%BA&limit=7&lat=53.0&lon=50.0"));
    r = Route("50.000,53.000;50.006,53.000");   // (the user's Shturmann 2026-10-31: a long way ran out of memory)
    Check(r && Writable(L"..\\OSMapsData\\tiny\\search.idx") && !Writable(L"..\\OSMapsData\\tiny\\route.grf"),
          "drop: a route lets the search's index go first", r);
    free(r);
}

static void PutFile(const wchar_t* name, const void* data, DWORD n)
{
    wchar_t path[MAX_PATH];
    PathInDir(path, name);
    HANDLE f = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD wr;
    WriteFile(f, data, n, &wr, NULL);
    CloseHandle(f);
}

static int ReadBad(const void* data, DWORD n)
{
    wchar_t path[MAX_PATH];
    PathInDir(path, L"..\\bad.lay");
    PutFile(L"..\\bad.lay", data, n);
    int box[4] = { 53000000, 50000000, 53001000, 50001000 };
    LayerPoint p[4];
    int got = LayersRead(path, box, p, 4);
    DeleteFile(path);
    return got;
}

static void LayerFileChecks()   // layers.lay as make_layers.py writes it
{
    wchar_t path[MAX_PATH];
    PathInDir(path, L"..\\OSMapsData\\tiny\\layers.lay");
    LayerPoint p[8];
    int west[4] = { 53000000, 50000000, 53002000, 50004000 }, both[4] = { 53000000, 50000000, 53002000, 50015000 };
    int n = LayersRead(path, west, p, 8);
    Check(sizeof(LayerPoint) == 12, "layers: a point is 12 bytes", NULL);
    Check(n == 3, "layers: the box's cells whole, the next cell not", NULL);
    Check(LayersRead(path, both, p, 8) == 4, "layers: two cells", NULL);
    int kinds = 0, paid = 0;
    for (int i = 0; i < 4; i++) {
        kinds |= 1 << p[i].kind;
        if (p[i].fee == FEE_PAID)
            paid = p[i].places;
    }
    Check(kinds == (1 << LAY_SIGNAL | 1 << LAY_BUMP | 1 << LAY_PARKING), "layers: the kinds", NULL);
    Check(paid == 40, "layers: a paid car park's places", NULL);
    Check(LayersRead(path, both, p, 2) == 2, "layers: no more than asked", NULL);
    int north[4] = { 53030000, 50000000, 53040000, 50015000 }, east[4] = { 53000000, 50020000, 53002000, 50030000 };
    Check(LayersRead(path, north, p, 8) == 0 && LayersRead(path, east, p, 8) == 0, "layers: no cells there - none", NULL);
    int cellEnd[4] = { 53000000, 50000000, 53009999, 50009999 };
    Check(LayersRead(path, cellEnd, p, 8) == 3, "layers: a box up to a cell's last - not the next rows, not the next cell", NULL);
    int rows[4] = { 53000000, 50000000, 53015000, 50009999 };
    Check(LayersRead(path, rows, p, 8) == 4 && p[0].lat == 53000000 && p[3].lat == 53010500, "layers: a second row after the first, the right points", NULL);
    int later[4] = { 53010000, 50000000, 53025000, 50009999 };
    p[2].lat = -1;
    Check(LayersRead(path, later, p, 2) == 2 && p[1].lat == 53020500 && p[2].lat == -1, "layers: the second row - only what room is left", NULL);
    int last[4] = { 53020000, 50000000, 53025000, 50009999 };
    Check(LayersRead(path, last, p, 8) == 2, "layers: the file's last cell - up to its last point", NULL);
    Check(LayersRead(L"nope\\layers.lay", both, p, 8) == -1, "layers: no file", NULL);
    unsigned head[6] = { 0x4C4D534F, 1, 1, 0, 0, 0 };   // 'OSML', version, cells, points; a cell
    Check(ReadBad("OSM", 3) == -1, "layers: cut short", NULL);
    Check(ReadBad(head, 20) == -1, "layers: a cell's bytes past what it tells", NULL);
    Check(ReadBad(head, 24) == 0, "layers: exactly the cells' bytes read", NULL);
    head[2] = 0;
    Check(ReadBad(head, 16) == 0, "layers: an empty region's file", NULL);
    head[1] = 2;
    Check(ReadBad(head, 16) == -1, "layers: another version", NULL);
    head[1] = 1;
    head[0] = 0;
    Check(ReadBad(head, 16) == -1, "layers: another file", NULL);
    head[0] = 0x4C4D534F;
    head[3] = 1;
    Check(ReadBad(head, 16) == -1, "layers: points told, none there", NULL);
}

static void LayerBoxChecks()   // any side of the box to another cell: read anew
{
    int n = -1;
    int both[4] = { 53000000, 50000000, 53002000, 50015000 }, eastOnly[4] = { 53000000, 50010000, 53002000, 50015000 };
    LayersIn(both, &n);
    LayersIn(eastOnly, &n);
    Check(n == 1, "layers: its west side moved", NULL);
    int low[4] = { 52990000, 50000000, 53009999, 50015000 }, high[4] = { 52990000, 50000000, 53010500, 50015000 };
    LayersIn(low, &n);
    Check(n == 4, "layers: a box wider than the points", NULL);
    LayersIn(high, &n);
    Check(n == 5, "layers: its north side moved", NULL);
    int south[4] = { 53010000, 50000000, 53010500, 50015000 };
    LayersIn(south, &n);
    Check(n < 5, "layers: its south side moved", NULL);
}

static void LayerRegionChecks()   // the region's under the box, kept
{
    LayersDrop();
    int n = -1;
    int west[4] = { 53000000, 50000000, 53002000, 50004000 }, both[4] = { 53000000, 50000000, 53002000, 50015000 };
    const LayerPoint* p = LayersIn(west, &n);
    Check(p && n == 3, "layers: the region's under the box", NULL);
    int same[4] = { 53001000, 50001000, 53003000, 50005000 };
    wchar_t path[MAX_PATH], kept[MAX_PATH];
    PathInDir(path, L"..\\OSMapsData\\tiny\\layers.lay");
    PathInDir(kept, L"..\\OSMapsData\\tiny\\layers.keep");
    Check(MoveFile(path, kept) != 0, "layers: nothing held open between the calls (a download can write over it)", NULL);
    LayersIn(same, &n);
    Check(n == 3, "layers: the same cells - kept, not read", NULL);
    LayersIn(both, &n);
    Check(n == 0, "layers: the file gone, other cells - none", NULL);
    MoveFile(kept, path);
    LayersDrop();
    LayersIn(both, &n);
    Check(n == 4, "layers: dropped - read anew", NULL);
    LayersPause(true);
    LayersIn(west, &n);
    Check(n == 4, "layers: a region being written - the points in hand stay", NULL);
    LayersPause(false);
    LayersIn(both, &n);
    Check(n == 4, "layers: after it", NULL);
    LayersIn(west, &n);
    Check(n == 3, "layers: after it, other cells read", NULL);
    int nowhere[4] = { 10000000, 10000000, 10001000, 10001000 };
    LayersIn(nowhere, &n);
    Check(n == 0, "layers: no region there - none", NULL);
    LayersIn(west, &n);
    Check(n == 3, "layers: back in the region, not held off by the failed try", NULL);
    LayersPause(true);
    LayersIn(west, &n);
    MoveFile(path, kept);
    LayersPause(false);
    LayersIn(west, &n);
    Check(n == 0, "layers: after a region was written - the same cells read anew", NULL);
    MoveFile(kept, path);
    LayersPause(true);
    LayersDrop();
    LayersIn(west, &n);
    Check(n == 0, "layers: dropped while a region is written - none in hand", NULL);
    LayersPause(false);
    LayerBoxChecks();
    LayersDrop();
}

static int KindCount(const LayerPoint* p, int n, int kind)
{
    int k = 0;
    for (int i = 0; i < n; i++)
        k += p[i].kind == kind ? 1 : 0;
    return k;
}

// A region's .lay file as make_layers.py writes it (the PC loader's danger.lay too): the points given in their cells' order
static void PutLay(const wchar_t* name, const LayerPoint* p, int n)
{
    char* buf = (char*)malloc(16 + n * 20);
    DWORD* cells = (DWORD*)(buf + 16), nc = 0;
    for (int i = 0; i < n; i++) {
        DWORD key = (DWORD)((p[i].lat + 90000000) / 10000) << 16 | (DWORD)((p[i].lon + 180000000) / 10000);
        if (!nc || cells[2 * nc - 2] != key) {
            cells[2 * nc] = key;
            cells[2 * nc++ + 1] = i;
        }
    }
    DWORD head[4] = { 0x4C4D534F, 1, nc, (DWORD)n };
    memcpy(buf, head, 16);
    memcpy(buf + 16 + nc * 8, p, n * sizeof(LayerPoint));
    PutFile(name, buf, 16 + nc * 8 + n * sizeof(LayerPoint));
    free(buf);
}

// The region's danger.lay (the PC loader, New Navitel; the user 2026-11-22) with its layers.lay: tiny's west cell
// has a light, a bump (53.000, 50.005) and a car park
static void DangerRegionChecks()
{
    static const wchar_t kDanger[] = L"..\\OSMapsData\\tiny\\danger.lay";
    LayerPoint d[5] = { { 53000000, 50005000, LAY_DANGER, DANGER_BAD_ROAD, 0 },   // (at the bump)
                        { 53000150, 50005000, LAY_BUMP, 0, 0 },                     // (17 m from it)
                        { 53000100, 50005000, LAY_DANGER, DANGER_TURN, 0 },
                        { 53000200, 50005000, LAY_DANGER, DANGER_BAD_ROAD, 0 },     // (22 m from the other)
                        { 53001500, 50002000, LAY_DANGER, DANGER_CROSSING, 0 } };
    PutLay(kDanger, d, 5);
    LayersDrop();
    int n = 0, west[4] = { 53000000, 50000000, 53002000, 50004000 };
    const LayerPoint* p = LayersIn(west, &n);
    Check(n == 6 && KindCount(p, n, LAY_BUMP) == 1 && KindCount(p, n, LAY_DANGER) == 3 && KindCount(p, n, LAY_SIGNAL) == 1 &&
          KindCount(p, n, LAY_PARKING) == 1, "dangers: with layers.lay's points; the bumps one, the bad roads one, apart from the bump", NULL);
    wchar_t path[MAX_PATH], kept[MAX_PATH];
    PathInDir(path, L"..\\OSMapsData\\tiny\\layers.lay");
    PathInDir(kept, L"..\\OSMapsData\\tiny\\layers.keep");
    MoveFile(path, kept);
    LayersDrop();
    LayersIn(west, &n);
    Check(n == 4, "dangers: a region without layers.lay - danger.lay's alone", NULL);
    MoveFile(kept, path);
    // danger.lay's room its own: its points (car parks here: never merged) cannot push out layers.lay's
    LayerPoint* many = (LayerPoint*)malloc((LAYERS_MAX_DANGERS + 50) * sizeof(LayerPoint));
    for (int i = 0; i < LAYERS_MAX_DANGERS + 50; i++) {
        LayerPoint q = { 53000000, 50001000, LAY_PARKING, 0, 0 };
        many[i] = q;
    }
    PutLay(kDanger, many, LAYERS_MAX_DANGERS + 50);
    free(many);
    LayersDrop();
    p = LayersIn(west, &n);
    Check(n == 3 + LAYERS_MAX_DANGERS && KindCount(p, n, LAY_SIGNAL) == 1 && KindCount(p, n, LAY_BUMP) == 1,
          "dangers: danger.lay's points up to its own room, layers.lay's all there", NULL);
    PathInDir(path, kDanger);
    DeleteFile(path);
    LayersDrop();
    LayersIn(west, &n);
    Check(n == 3, "dangers: no danger.lay - as before", NULL);
    // the cameras (the PC loader's cams.lay, the user 2026-11-28): their type in fee, the limit in places; never merged
    // (two near each other: either way of a road)
    static const wchar_t kCams[] = L"..\\OSMapsData\\tiny\\cams.lay";
    LayerPoint c[3] = { { 53000500, 50001000, LAY_CAMERA, 1, 60 }, { 53000550, 50001000, LAY_CAMERA, 3, 0 },
                        { 53000500, 50015000, LAY_CAMERA, 1, 90 } };   // (the east cell: not in the box)
    PutLay(kCams, c, 3);
    LayersDrop();
    p = LayersIn(west, &n);
    int at = -1;
    for (int i = 0; i < n; i++)
        if (p[i].kind == LAY_CAMERA && p[i].places == 60)
            at = i;
    Check(n == 5 && KindCount(p, n, LAY_CAMERA) == 2 && at >= 0 && p[at].fee == 1,
          "cameras: cams.lay's in the box, both kept, the type and the limit", NULL);
    Check(LayerWanted(p[at], LayersWanted(0, 0, DANGERS_OFF, 1)) && !LayerWanted(p[at], LayersWanted(1, 1, DANGERS_ALL)),
          "cameras: by their own switch alone", NULL);
    LayerPoint* lots = (LayerPoint*)malloc((LAYERS_MAX_CAMS + 50) * sizeof(LayerPoint));
    for (int i = 0; i < LAYERS_MAX_CAMS + 50; i++) {
        LayerPoint q = { 53000500, 50001000, LAY_CAMERA, 1, 60 };
        lots[i] = q;
    }
    PutLay(kCams, lots, LAYERS_MAX_CAMS + 50);
    free(lots);
    LayersDrop();
    p = LayersIn(west, &n);
    Check(n == 3 + LAYERS_MAX_CAMS && KindCount(p, n, LAY_SIGNAL) == 1, "cameras: their own room, layers.lay's all there",
          NULL);
    PathInDir(path, kCams);
    DeleteFile(path);
    LayersDrop();
}

static void ParkLineChecks()   // Moscow's paid street parking as make_parklines.py writes it (parking.lay)
{
    wchar_t path[MAX_PATH], kept[MAX_PATH], other[MAX_PATH];
    PathInDir(path, L"..\\OSMapsData\\tiny\\parking.lay");
    PathInDir(kept, L"..\\OSMapsData\\tiny\\parking.keep");
    PathInDir(other, L"..\\OSMapsData\\tiny\\layers.lay");
    ParkLine l[8];
    LayerPoint p[8];
    int west[4] = { 53000000, 50000000, 53002000, 50004000 }, both[4] = { 53000000, 50000000, 53002000, 50015000 };
    Check(sizeof(ParkLine) == 20, "park lines: a piece is 20 bytes", NULL);
    Check(ParkLinesRead(path, west, l, 8) == 1 && l[0].lat == 53000500 && l[0].lon == 50001000 && l[0].dLat == 0 && l[0].dLon == 1000, "park lines: a cell's piece, where", NULL);
    Check(l[0].price[0] == 4 && l[0].price[1] == 4 && l[0].price[3] == 0, "park lines: its prices", NULL);
    Check(ParkLinesRead(path, both, l, 8) == 3 && l[2].dLat == 200 && l[2].dLon == 500 && l[2].price[1] == 38 && l[2].price[4] == 45, "park lines: two cells, in the file's order", NULL);
    Check(ParkLinesRead(other, both, l, 8) == -1 && LayersRead(path, both, p, 8) == -1, "park lines and layers: the one's reader refuses the other's file", NULL);
    LayersDrop();
    int n = -1;
    const ParkLine* in = ParkLinesIn(both, &n);
    Check(in && n == 3 && in[0].lat == 53000500, "park lines: the region's under the box", NULL);
    MoveFile(path, kept);
    ParkLinesIn(both, &n);
    Check(n == 3, "park lines: the same cells - kept, the file not held", NULL);
    ParkLinesIn(west, &n);
    Check(n == 0, "park lines: a region without them (all but Moscow's) - none", NULL);
    MoveFile(kept, path);
    LayersDrop();
    ParkLinesIn(west, &n);
    Check(n == 1, "park lines: dropped - read anew", NULL);
    LayersPause(true);
    ParkLinesIn(both, &n);
    Check(n == 1, "park lines: a region being written - those in hand stay", NULL);
    MoveFile(path, kept);
    LayersPause(false);
    ParkLinesIn(west, &n);
    Check(n == 0, "park lines: after a region was written - read anew", NULL);
    MoveFile(kept, path);
    LayersDrop();
}

static void ParkPriceChecks()   // Sunday 0: as GetLocalTime tells
{
    ParkLine l = { 0, 0, 0, 0, { 6, 8, 7, 1, 2, 3 } };
    Check(ParkPrice(l, 1, 0) == 60 && ParkPrice(l, 1, 7) == 60, "park price: a weekday before 8", NULL);
    Check(ParkPrice(l, 1, 8) == 80 && ParkPrice(l, 5, 20) == 80, "park price: Monday to Friday, 8 to 21", NULL);
    Check(ParkPrice(l, 1, 21) == 70 && ParkPrice(l, 5, 23) == 70, "park price: a weekday from 21", NULL);
    Check(ParkPrice(l, 6, 7) == 10 && ParkPrice(l, 0, 0) == 10, "park price: the weekend before 8", NULL);
    Check(ParkPrice(l, 6, 8) == 20 && ParkPrice(l, 0, 20) == 20, "park price: Saturday, Sunday, 8 to 21", NULL);
    Check(ParkPrice(l, 6, 21) == 30 && ParkPrice(l, 0, 23) == 30, "park price: the weekend from 21", NULL);
    ParkLine top = { 0, 0, 0, 0, { 255, 0, 0, 0, 0, 0 } };
    Check(ParkPrice(top, 1, 0) == 2550, "park price: up to the byte's whole", NULL);
}


// One icon for one thing (the user 2026-11-12): a bump of each direction, the lights of each approach of a crossing.
// (At 53 degrees: 1 m - 9 units of latitude, 15 of longitude.)
static void LayerMergeChecks()
{
    LayerPoint two[2] = { { 53000000, 50000000, LAY_BUMP, 0, 0 }, { 53000108, 50000000, LAY_BUMP, 0, 0 } };
    Check(LayersMerge(two, 2) == 1 && two[0].lat == 53000054 && two[0].lon == 50000000 && two[0].kind == LAY_BUMP,
          "merge: a bump each way (12 m) - one, between them", NULL);
    LayerPoint apart[2] = { { 53000000, 50000000, LAY_BUMP, 0, 0 }, { 53000270, 50000000, LAY_BUMP, 0, 0 } };
    Check(LayersMerge(apart, 2) == 1, "merge: bumps 30 m apart along a road - one (the user 2026-11-16: 40 m)", NULL);
    LayerPoint far50[2] = { { 53000000, 50000000, LAY_BUMP, 0, 0 }, { 53000450, 50000000, LAY_BUMP, 0, 0 } };
    Check(LayersMerge(far50, 2) == 2, "merge: bumps 50 m apart - both", NULL);
    LayerPoint east18[2] = { { 53000000, 50000000, LAY_BUMP, 0, 0 }, { 53000000, 50000270, LAY_BUMP, 0, 0 } };
    Check(LayersMerge(east18, 2) == 1, "merge: east of each other, 18 m - one (longitude's metres)", NULL);
    LayerPoint cross[5] = { { 53001180, 50001000, LAY_SIGNAL, 0, 0 }, { 53000820, 50001000, LAY_SIGNAL, 0, 0 },
                            { 53001000, 50001300, LAY_SIGNAL, 0, 0 }, { 53001000, 50000700, LAY_SIGNAL, 0, 0 },
                            { 53002350, 50001000, LAY_SIGNAL, 0, 0 } };   // (a crossing's four approaches; the next, 150 m on)
    Check(LayersMerge(cross, 5) == 2, "merge: a crossing's lights - one; the next crossing's - its own", NULL);
    Check((cross[0].lat == 53001000 && cross[0].lon == 50001000) || (cross[1].lat == 53001000 && cross[1].lon == 50001000),
          "merge: the crossing's one in its middle", NULL);
    LayerPoint mixed[4] = { { 53000000, 50000000, LAY_SIGNAL, 0, 0 }, { 53000000, 50000000, LAY_BUMP, 0, 0 },
                            { 53000000, 50000000, LAY_PARKING, 0, 0 }, { 53000000, 50000000, LAY_PARKING, 0, 0 } };
    int m = LayersMerge(mixed, 4);
    Check(m == 4 && KindCount(mixed, m, LAY_SIGNAL) == 1 && KindCount(mixed, m, LAY_BUMP) == 1 && KindCount(mixed, m, LAY_PARKING) == 2,
          "merge: other kinds at one place - each kept; car parks never merged", NULL);
    LayerPoint shuffled[3] = { { 53000000, 50000000, LAY_BUMP, 0, 0 }, { 53005000, 50000000, LAY_SIGNAL, 0, 0 },
                               { 53000100, 50000000, LAY_BUMP, 0, 0 } };
    m = LayersMerge(shuffled, 3);
    Check(m == 2 && KindCount(shuffled, m, LAY_BUMP) == 1 && KindCount(shuffled, m, LAY_SIGNAL) == 1,
          "merge: in any order", NULL);
    LayerPoint chain[3] = { { 53000000, 50000000, LAY_SIGNAL, 0, 0 }, { 53000300, 50000000, LAY_SIGNAL, 0, 0 },
                            { 53000600, 50000000, LAY_SIGNAL, 0, 0 } };   // (33 m steps: a wide crossing's approaches)
    Check(LayersMerge(chain, 3) == 1 && chain[0].lat == 53000300, "merge: near one another in a row - one, the middle", NULL);
    Check(LayersMerge(two, 0) == 0, "merge: none", NULL);
    // the edges (360 units of latitude: 40.03 m, 359: 39.92 m)
    LayerPoint edge[2] = { { 53000000, 50000000, LAY_BUMP, 0, 0 }, { 53000360, 50000000, LAY_BUMP, 0, 0 } };
    Check(LayersMerge(edge, 2) == 2, "merge: bumps just over 40 m - both", NULL);
    edge[0].lat = 53000000;
    edge[1].lat = 53000359;
    Check(LayersMerge(edge, 2) == 1, "merge: bumps just under 40 m - one", NULL);
    edge[0].kind = edge[1].kind = LAY_SIGNAL;
    edge[0].lat = 53000000;
    edge[0].lat = 53000000;
    edge[1].lat = 53000360;
    Check(LayersMerge(edge, 2) == 2, "merge: lights just over 40 m - both", NULL);
    edge[0].lat = 53000000;
    edge[1].lat = 53000359;
    Check(LayersMerge(edge, 2) == 1, "merge: lights just under 40 m - one", NULL);
    LayerPoint diag[2] = { { 53000000, 50000000, LAY_BUMP, 0, 0 }, { 53000270, 50000450, LAY_BUMP, 0, 0 } };
    Check(LayersMerge(diag, 2) == 2, "merge: 30 m north and 30 m east (42 m) - both", NULL);
    LayerPoint half[2] = { { 53000000, 50000000, LAY_BUMP, 0, 0 }, { 53000101, 50000001, LAY_BUMP, 0, 0 } };
    Check(LayersMerge(half, 2) == 1 && half[0].lat == 53000051 && half[0].lon == 50000001,
          "merge: the middle rounded (half up)", NULL);
    // dangers (the user 2026-11-22): one type within 40 m - one; another type, a bump - each its own
    LayerPoint turns[2] = { { 53000000, 50000000, LAY_DANGER, DANGER_TURN, 0 }, { 53000300, 50000000, LAY_DANGER, DANGER_TURN, 0 } };
    Check(LayersMerge(turns, 2) == 1 && turns[0].lat == 53000150 && turns[0].kind == LAY_DANGER && turns[0].fee == DANGER_TURN,
          "merge: two dangerous turns 33 m apart - one, between them, still a turn", NULL);
    LayerPoint turns50[2] = { { 53000000, 50000000, LAY_DANGER, DANGER_TURN, 0 }, { 53000450, 50000000, LAY_DANGER, DANGER_TURN, 0 } };
    Check(LayersMerge(turns50, 2) == 2, "merge: dangers 50 m apart - both", NULL);
    LayerPoint types[4] = { { 53000000, 50000000, LAY_DANGER, DANGER_TURN, 0 }, { 53000010, 50000000, LAY_DANGER, DANGER_CROSSING, 0 },
                            { 53000020, 50000000, LAY_DANGER, DANGER_TURN, 0 }, { 53000005, 50000000, LAY_BUMP, 0, 0 } };
    m = LayersMerge(types, 4);
    int crossings = 0, dturns = 0;
    for (int i = 0; i < m; i++) {
        crossings += types[i].kind == LAY_DANGER && types[i].fee == DANGER_CROSSING;
        dturns += types[i].kind == LAY_DANGER && types[i].fee == DANGER_TURN;
    }
    Check(m == 3 && crossings == 1 && dturns == 1 && KindCount(types, m, LAY_BUMP) == 1,
          "merge: a crossing between two turns, a bump - the turns one; the crossing, the bump apart", NULL);
    LayerPoint dark[2] = { { 53000000, 50000000, LAY_DANGER, DANGER_OTHER, 0 }, { 53000000, 50000000, 7, 0, 0 } };
    Check(LayersMerge(dark, 2) == 2, "merge: a kind not known - never with the dangers (nor aliased to one)", NULL);
    LayerPoint past[2] = { { 53000000, 50000000, LAY_KINDS, 0, 0 }, { 53000000, 50000000, LAY_KINDS, 0, 0 } };
    Check(LayersMerge(past, 2) == 2, "merge: the first kind past the known ones - never merged", NULL);
}

// Signs over one another on the screen (the user 2026-11-16): car parks and bumps - one at the middle of the ones around
// (lat, lon: the screen's y, x; 24 px - a sign's width)
static void LayerScreenChecks()
{
    LayerPoint two[2] = { { 100, 200, LAY_PARKING, FEE_PAID, 0 }, { 110, 220, LAY_PARKING, FEE_FREE, 0 } };
    Check(LayersMergeOnScreen(two, 2, 24) == 1 && two[0].lat == 105 && two[0].lon == 210 && two[0].fee == FEE_PAID,
          "screen: two car parks over each other - one between them; paid and free - paid", NULL);
    LayerPoint free2[2] = { { 100, 200, LAY_PARKING, FEE_FREE, 0 }, { 100, 210, LAY_PARKING, FEE_FREE, 0 } };
    Check(LayersMergeOnScreen(free2, 2, 24) == 1 && free2[0].fee == FEE_FREE, "screen: free and free - free", NULL);
    LayerPoint told[2] = { { 100, 200, LAY_PARKING, FEE_UNKNOWN, 0 }, { 100, 210, LAY_PARKING, FEE_FREE, 0 } };
    Check(LayersMergeOnScreen(told, 2, 24) == 1 && told[0].fee == FEE_UNKNOWN, "screen: not told and free - not told (never free)", NULL);
    LayerPoint side[2] = { { 100, 200, LAY_PARKING, 0, 0 }, { 100, 225, LAY_PARKING, 0, 0 } };
    Check(LayersMergeOnScreen(side, 2, 24) == 2, "screen: 25 px apart, side by side - both", NULL);
    side[0].lon = 200;   // (both set again: the merge sorts them in place)
    side[1].lon = 224;
    Check(LayersMergeOnScreen(side, 2, 24) == 1, "screen: 24 px apart - one", NULL);
    LayerPoint above[2] = { { 100, 200, LAY_BUMP, 0, 0 }, { 125, 200, LAY_BUMP, 0, 0 } };
    Check(LayersMergeOnScreen(above, 2, 24) == 2, "screen: 25 px one above the other - both", NULL);
    above[0].lat = 100;
    above[1].lat = 124;
    Check(LayersMergeOnScreen(above, 2, 24) == 1, "screen: 24 px one above the other - one", NULL);
    LayerPoint row[3] = { { 100, 200, LAY_BUMP, 0, 0 }, { 100, 220, LAY_BUMP, 0, 0 }, { 100, 240, LAY_BUMP, 0, 0 } };
    Check(LayersMergeOnScreen(row, 3, 24) == 1 && row[0].lon == 220, "screen: bumps in a row - one, the middle", NULL);
    LayerPoint kinds[4] = { { 100, 200, LAY_BUMP, 0, 0 }, { 100, 200, LAY_PARKING, 0, 0 },
                            { 100, 200, LAY_SIGNAL, 0, 0 }, { 100, 200, LAY_SIGNAL, 0, 0 } };
    int m = LayersMergeOnScreen(kinds, 4, 24);
    Check(m == 4, "screen: a bump and a car park at one place - each; lights never merged here", NULL);
    LayerPoint dangers[4] = { { 100, 200, LAY_DANGER, DANGER_TURN, 0 }, { 100, 220, LAY_DANGER, DANGER_TURN, 0 },
                              { 100, 210, LAY_DANGER, DANGER_CROSSING, 0 }, { 100, 210, LAY_BUMP, 0, 0 } };
    m = LayersMergeOnScreen(dangers, 4, 24);
    Check(m == 3 && KindCount(dangers, m, LAY_DANGER) == 2 && KindCount(dangers, m, LAY_BUMP) == 1,
          "screen: dangers of one type - one; another type, a bump - each", NULL);
}

static bool Ahead(const LayerPoint* p, int n, int kind, int lat, int lon, double course, int maxM, int* dist)   // one kind
{
    return LayerAhead(p, n, LayersWanted(kind == LAY_SIGNAL, kind == LAY_BUMP, 0), lat, lon, course, maxM, dist) >= 0;
}

// The dangers (danger.lay; the user 2026-11-22: as the bumps): their setting - off, the main ones, all
static void DangerWantedChecks()
{
    LayerPoint bump = { 0, 0, LAY_BUMP, 0, 0 }, light = { 0, 0, LAY_SIGNAL, 0, 0 }, park = { 0, 0, LAY_PARKING, 0, 0 };
    LayerPoint d = { 0, 0, LAY_DANGER, DANGER_BAD_ROAD, 0 };
    Check(LayerWanted(bump, LayersWanted(0, 1, 0)) && !LayerWanted(bump, LayersWanted(1, 0, 2)), "wanted: bumps by their own switch", NULL);
    Check(LayerWanted(light, LayersWanted(1, 0, 0)) && !LayerWanted(light, LayersWanted(0, 1, 2)), "wanted: lights by theirs", NULL);
    Check(!LayerWanted(park, LayersWanted(1, 1, 2)), "wanted: car parks not of these switches", NULL);
    static const int kMain[3] = { DANGER_BAD_ROAD, DANGER_TURN, DANGER_CROSSROADS }, kRest[2] = { DANGER_CROSSING, DANGER_OTHER };
    bool off = false, main1 = true, all = true, rest1 = false;
    for (int i = 0; i < 3; i++) {
        d.fee = (unsigned char)kMain[i];
        off = off || LayerWanted(d, LayersWanted(1, 1, DANGERS_OFF));
        main1 = main1 && LayerWanted(d, LayersWanted(0, 0, DANGERS_MAIN));
        all = all && LayerWanted(d, LayersWanted(0, 0, DANGERS_ALL));
    }
    for (int i = 0; i < 2; i++) {
        d.fee = (unsigned char)kRest[i];
        off = off || LayerWanted(d, LayersWanted(1, 1, DANGERS_OFF));
        rest1 = rest1 || LayerWanted(d, LayersWanted(1, 1, DANGERS_MAIN));
        all = all && LayerWanted(d, LayersWanted(0, 0, DANGERS_ALL));
    }
    Check(!off, "wanted: dangers off - none", NULL);
    Check(main1 && !rest1, "wanted: the main ones - bad road, dangerous turn and crossroads; no crossings, no other", NULL);
    Check(all, "wanted: all - every type", NULL);
    Check(!LayerWanted(d, LayersWanted(1, 1, DANGERS_OFF)) && !LayerWanted(bump, LayersWanted(0, 0, DANGERS_ALL)),
          "wanted: dangers and bumps apart", NULL);
    LayerPoint odd = { 0, 0, 9, 0, 0 }, odd8 = { 0, 0, 8, 0, 0 }, oddType = { 0, 0, LAY_DANGER, 200, 0 };
    Check(!LayerWanted(odd, LayersWanted(1, 1, 2)) && !LayerWanted(odd8, LayersWanted(1, 1, 2)) &&
          !LayerWanted(oddType, LayersWanted(1, 1, 2)),
          "wanted: a kind or type not known - none", NULL);
    // ahead: the nearest of the wanted, bump or danger
    LayerPoint p[3] = { { 53000000, 50005000, LAY_BUMP, 0, 0 }, { 53000000, 50004000, LAY_DANGER, DANGER_TURN, 0 },
                        { 53000000, 50004500, LAY_DANGER, DANGER_CROSSING, 0 } };
    int dist = 0;
    Check(LayerAhead(p, 3, LayersWanted(0, 1, DANGERS_MAIN), 53000000, 50003000, 90, 200, &dist) == 1 && dist > 60 && dist < 75,
          "ahead: a danger nearer than the bump - the danger", NULL);
    Check(LayerAhead(p, 3, LayersWanted(0, 1, DANGERS_ALL), 53000000, 50004200, 90, 200, &dist) == 2,
          "ahead: all - the crossing, the nearest", NULL);
    Check(LayerAhead(p, 3, LayersWanted(0, 1, DANGERS_MAIN), 53000000, 50004200, 90, 200, &dist) == 0,
          "ahead: the main ones - the crossing passed over, the bump", NULL);
    Check(LayerAhead(p, 3, LayersWanted(0, 0, DANGERS_OFF), 53000000, 50003000, 90, 200, &dist) == -1, "ahead: none wanted - none", NULL);
}

static void LayerAheadChecks()
{
    LayerPoint p[3] = { { 53000000, 50005000, LAY_BUMP, 0, 0 }, { 53000000, 50004000, LAY_SIGNAL, 0, 0 }, { 53000000, 50007000, LAY_BUMP, 0, 0 } };
    int d = 0;
    Check(Ahead(p, 3, LAY_BUMP, 53000000, 50003000, 90, 200, &d) && d > 125 && d < 142, "ahead: east, the nearest of its kind", NULL);
    Check(Ahead(p, 3, LAY_SIGNAL, 53000000, 50003000, 90, 200, &d) && d > 60 && d < 75, "ahead: another kind", NULL);
    Check(!Ahead(p, 3, LAY_BUMP, 53000000, 50003000, 90, 100, &d), "ahead: too far yet", NULL);
    Check(!Ahead(p, 3, LAY_BUMP, 53000000, 50003000, 270, 200, &d), "ahead: behind", NULL);
    Check(!Ahead(p, 3, LAY_BUMP, 53000000, 50003000, 0, 200, &d), "ahead: to the side", NULL);
    Check(!Ahead(p, 3, LAY_BUMP, 53000400, 50003000, 90, 200, &d), "ahead: on the next street (44 m off the line)", NULL);
    Check(Ahead(p, 3, LAY_BUMP, 53000100, 50003000, 90, 200, &d), "ahead: a little off the line (GPS)", NULL);
    Check(Ahead(p, 3, LAY_BUMP, 53000000, 50006000, 90, 200, &d) && d > 60 && d < 75, "ahead: the one passed no more", NULL);
    Check(Ahead(p, 3, LAY_BUMP, 53000000, 50006000, 270, 200, &d) && d > 60 && d < 75, "ahead: the other way - the other one", NULL);
    Check(!Ahead(p, 0, LAY_BUMP, 53000000, 50003000, 90, 200, &d), "ahead: no points", NULL);
    Check(Ahead(p, 3, LAY_BUMP, 53000000, 50005000, 90, 200, &d) && d == 0, "ahead: right on it", NULL);
    LayerPoint distant = { 52999784, 50014944, LAY_BUMP, 0, 0 };   // (1000 m east, 24 m south: the degrees' metres at this latitude)
    Check(Ahead(&distant, 1, LAY_BUMP, 53000000, 50000000, 90, 2000, &d) && d >= 999 && d <= 1001, "ahead: far on, the line's edge, the distance exact", NULL);
    LayerPoint ne = { 53000636, 50001057, LAY_BUMP, 0, 0 };    // (100 m north-east)
    Check(Ahead(&ne, 1, LAY_BUMP, 53000000, 50000000, 45, 200, &d) && d >= 99 && d <= 101, "ahead: a diagonal course", NULL);
    // the layers' window (the user 2026-11-28): a switch a row
    LayerSet s;
    memset(&s, 0, sizeof(s));
    for (int r = 0; r < LYR_COUNT; r++)
        Check(!LayersOn(&s, r), "layers: all off", NULL);
    LayersToggle(&s, LYR_TRAFFIC);
    Check(s.traffic == 1 && LayersOn(&s, LYR_TRAFFIC), "layers: traffic on", NULL);
    LayersToggle(&s, LYR_PARKING);
    Check(s.parking == 1 && !s.traffic, "layers: car parks on - traffic off (Moscow's car parks are lines)", NULL);
    LayersToggle(&s, LYR_TRAFFIC);
    Check(s.traffic == 1 && !s.parking, "layers: traffic on - car parks off", NULL);
    LayersToggle(&s, LYR_TRAFFIC);
    Check(!s.traffic && !s.parking, "layers: traffic off - car parks stay off", NULL);
    LayersToggle(&s, LYR_CAMS);
    LayersToggle(&s, LYR_BUMPS);
    LayersToggle(&s, LYR_SIGNALS);
    Check(s.cams == 1 && s.bumps == 1 && s.signals == 1 && !s.traffic, "layers: cameras, bumps, lights - each its own", NULL);
    LayersToggle(&s, LYR_DANGERS);
    Check(s.dangers == DANGERS_MAIN && LayersOn(&s, LYR_DANGERS), "layers: dangers on - the main ones", NULL);
    s.dangers = DANGERS_ALL;
    Check(LayersOn(&s, LYR_DANGERS), "layers: all dangers (the settings') - on", NULL);
    LayersToggle(&s, LYR_DANGERS);
    Check(s.dangers == DANGERS_OFF && !LayersOn(&s, LYR_DANGERS), "layers: dangers off", NULL);
    LayersToggle(&s, LYR_CAMS);
    Check(!s.cams && s.bumps == 1, "layers: cameras off, the rest kept", NULL);
    LayersToggle(&s, LYR_COUNT);
    Check(!s.cams && s.bumps == 1 && s.signals == 1 && !s.traffic && !s.parking && !s.dangers, "layers: no such row - nothing", NULL);
    Check(!LayersOn(&s, LYR_COUNT), "layers: no such row - off", NULL);
}

static DWORD WINAPI TryUseThread(LPVOID)   // another thread's look at the data: free?
{
    if (!OffTryUse())
        return 0;
    OffUse(false);
    return 1;
}

static HANDLE s_holdGo, s_holdDone;

static DWORD WINAPI HoldUseThread(LPVOID)   // a route's thread holding the data until told
{
    OffUse(true);
    SetEvent(s_holdGo);
    WaitForSingleObject(s_holdDone, 5000);
    OffUse(false);
    return 0;
}

static bool Snapped(int lat, int lon, double course, double maxM, double tol, int wantLat, int wantLon, double wantC)
{
    int la = lat, lo = lon;
    double c = course;
    return OfflineSnapFix(&la, &lo, &c, maxM, tol) == 1 && abs(la - wantLat) <= 1 && abs(lo - wantLon) <= 1 &&
           fabs(c - wantC) < 0.5;
}

static void MagnetChecks()   // the magnet with no route, on tiny's main street (lat 53.000, west - east)
{
    Check(Snapped(53000090, 50001000, 90, 30, 60, 53000000, 50001000, 90), "magnet: 10 m north of the street going east - "
          "onto it, east", NULL);
    Check(Snapped(53000090, 50001000, 265, 30, 60, 53000000, 50001000, 270), "magnet: going west - onto it, the road's "
          "west", NULL);
    Check(Snapped(53000090, 50001000, 120, 30, 60, 53000000, 50001000, 90), "magnet: 30 degrees off the road - its way",
          NULL);
    Check(Snapped(53000090, 50001000, 179.5, 30, 90, 53000000, 50001000, 90) &&
          Snapped(53000090, 50001000, 180.5, 30, 90, 53000000, 50001000, 270) &&
          Snapped(53000090, 50001000, 0.5, 30, 90, 53000000, 50001000, 90) &&
          Snapped(53000090, 50001000, 359.5, 30, 90, 53000000, 50001000, 270) &&
          Snapped(53000090, 50001000, 180, 30, 90, 53000000, 50001000, 90) &&
          Snapped(53000090, 50001000, 0, 30, 90, 53000000, 50001000, 90),
          "magnet: across it (90 degrees' slack) - the road's way within 90 degrees of the course", NULL);
    int la = 53000090, lo = 50001000;
    double c = 0;
    Check(OfflineSnapFix(&la, &lo, &c, 30, 60) == 0 && la == 53000090 && lo == 50001000 && c == 0,
          "magnet: going north across it - no road that way near, the fix as it was", NULL);
    Check(Snapped(53000090, 50001000, 0, 30, -1, 53000000, 50001000, 0), "magnet: slow (any way) - onto the nearest, the "
          "course kept", NULL);
    la = 53000090;
    Check(OfflineSnapFix(&la, &lo, &c, 30, 0) == 0 && la == 53000090, "magnet: no slack (0 degrees) going north - "
          "only that way's roads, none", NULL);
    la = 53000320;
    Check(OfflineSnapFix(&la, &lo, &c, 30, 60) == 0 && la == 53000320, "magnet: 35 m off - not on the road", NULL);
    free(Route("50.000,60.000;50.010,60.000", "&exclude=toll"));   // (a route kept off the tolls just made)
    Check(Snapped(60000090, 50005000, 90, 30, 60, 60000000, 50005000, 90), "magnet: onto a toll road too", NULL);
    s_holdGo = CreateEvent(NULL, FALSE, FALSE, NULL);
    s_holdDone = CreateEvent(NULL, FALSE, FALSE, NULL);
    HANDLE t = CreateThread(NULL, 0, HoldUseThread, NULL, 0, NULL);
    WaitForSingleObject(s_holdGo, 5000);
    la = 53000090;
    c = 90;
    Check(OfflineSnapFix(&la, &lo, &c, 30, 60) == -1 && la == 53000090, "magnet: the data busy - -1, as it was", NULL);
    SetEvent(s_holdDone);
    WaitForSingleObject(t, 5000);
    CloseHandle(t);
    CloseHandle(s_holdGo);
    CloseHandle(s_holdDone);
    char name[64] = "";
    Check(OfflineRoadAt(53000000, 50001000, 400, name, sizeof(name)) && (BYTE)name[1] == 0x93,
          "magnet: then the routes' snapping any way again", name);
}

static void LimitChecks()   // the speed limit sign: tiny's main street maxspeed=60, the side one RU:urban
{
    Check(OfflineLimitAt(53000000, 50001000, 90, 30) == 60, "limit: on the main street going east - 60", NULL);
    Check(OfflineLimitAt(53000000, 50001000, 270, 30) == 60, "limit: going west, the same road - 60", NULL);
    Check(OfflineLimitAt(53000000, 50001000, -1, 30) == 60, "limit: no course - the nearest road's", NULL);
    Check(OfflineLimitAt(53001000, 50002000, 0, 30) == 60, "limit: the side street (RU:urban) - 60", NULL);
    Check(OfflineLimitAt(53001000, 50004000, 0, 30) == 0, "limit: the one-way street, none posted - 0", NULL);
    Check(OfflineLimitAt(53000000, 50001000, 0, 30) == 0, "limit: across the main street, no road that way near - 0",
          NULL);
    Check(OfflineLimitAt(53000050, 50004030, 90, 30) == 60,
          "limit: at a junction going east - the main street, not the nearer one-way street", NULL);
    Check(OfflineLimitAt(53000050, 50004030, 0, 30) == 0, "limit: there going north - the one-way street's (none)",
          NULL);
    Check(OfflineLimitAt(53000400, 50001000, 90, 30) == 0, "limit: 44 m off the road - not on it", NULL);
    Check(OfflineLimitAt(53050000, 50000000, 90, 30) == 0, "limit: far from any road - 0", NULL);
    Check(OfflineLimitAt(60000000, 50005000, 90, 30) == 90, "limit: on a toll road too (maxspeed=90)", NULL);
    // after it: the routes' snapping any way again (not kept to the last course), the data free for another thread
    char name[64] = "";
    OfflineLimitAt(53001000, 50002000, 0, 30);
    Check(OfflineRoadAt(53000000, 50001000, 400, name, sizeof(name)) && (BYTE)name[1] == 0x93,
          "limit: then the nearest road any way (the main street, Г...), not the course's", name);
    DWORD ok = 0;
    HANDLE t = CreateThread(NULL, 0, TryUseThread, NULL, 0, NULL);
    WaitForSingleObject(t, 5000);
    GetExitCodeThread(t, &ok);
    CloseHandle(t);
    Check(ok == 1, "limit: the data let go after (a route's thread not kept waiting)", NULL);
    Check(OfflineLimitAt(58000000, 50001000, 90, 30) == 0,
          "limit: a region's graph made before the limits (twin: no OSMS) - 0, nothing read", NULL);
    s_holdGo = CreateEvent(NULL, FALSE, FALSE, NULL);
    s_holdDone = CreateEvent(NULL, FALSE, FALSE, NULL);
    t = CreateThread(NULL, 0, HoldUseThread, NULL, 0, NULL);
    WaitForSingleObject(s_holdGo, 5000);
    Check(OfflineLimitAt(53000000, 50001000, 90, 30) == -1, "limit: the data busy (a route) - -1, not waited for", NULL);
    SetEvent(s_holdDone);
    WaitForSingleObject(t, 5000);
    CloseHandle(t);
    CloseHandle(s_holdGo);
    CloseHandle(s_holdDone);
    Check(OfflineLimitAt(53000000, 50001000, 90, 30) == 60, "limit: free again - read", NULL);
}

static void TrafficLookChecks()   // how the traffic is shown (trafshade.cpp)
{
    TrafficLook t = TrafficLookOf(true, false, false, true);
    Check(t.onMap && !t.mapDim && !t.routeDim, "traffic: by day - on the map, bright", NULL);
    t = TrafficLookOf(true, false, true, true);
    Check(t.onMap && t.mapDim && !t.routeDim, "traffic: at night - the map's dimmed, the route's bright", NULL);
    t = TrafficLookOf(true, false, true, false);
    Check(t.onMap && !t.mapDim, "traffic: the raster's night - its own dimming, not twice", NULL);
    t = TrafficLookOf(true, true, false, true);
    Check(!t.onMap && !t.routeDim, "traffic: on the route alone - not on the map", NULL);
    t = TrafficLookOf(true, true, true, false);
    Check(!t.onMap && t.routeDim, "traffic: on the route alone at night - the route's dimmed", NULL);
    t = TrafficLookOf(false, false, true, true);
    Check(!t.onMap && !t.mapDim && !t.routeDim, "traffic: off - nowhere", NULL);
    Check(TrafficShade(RGB(200, 100, 20), false) == RGB(200, 100, 20), "traffic: a colour kept", NULL);
    Check(TrafficShade(RGB(200, 100, 20), true) == RGB(200 * kTrafficNightPct / 100, 100 * kTrafficNightPct / 100,
                                                        20 * kTrafficNightPct / 100), "traffic: a colour dimmed", NULL);
}

int main()
{
    GetModuleFileName(NULL, g_dir, MAX_PATH);
    wchar_t* s = wcsrchr(g_dir, L'\\');
    if (s)   // as from the program's folder obj\test\app\: its ..\OSMapsData is obj\test\OSMapsData
        wcscpy(s + 1, L"app\\");
    RemoveLastRun();   // each run (each mutant's) from nothing: no file of an earlier one decides a check

    OffVolumes(false);   // (this PC's own disks' maps - a card in its reader - left out)
    OffFileChecks();
    LevelChecks();
    LaneChecks();
    JsonChecks();
    MapsChecks();
    DownloadChecks();
    DropChecks();
    FlingChecks();
    ShiftChecks();
    ZoomChecks();
    TrafficLookChecks();
    LayerFileChecks();
    LayerRegionChecks();
    DangerRegionChecks();
    DangerWantedChecks();
    ParkLineChecks();
    ParkPriceChecks();
    LayerAheadChecks();
    LayerMergeChecks();
    LayerScreenChecks();
    LimitChecks();
    MagnetChecks();

    // along the main street, west to east: ~400 m, no turn on the way
    char* b = Route("50.000,53.000;50.006,53.000");
    Check(b && Num(b, "\"distance\":") > 380 && Num(b, "\"distance\":") < 420, "main street: ~400 m", b);
    Check(b && Count(b, "\"type\":\"turn\"") == 0 && Count(b, "\"type\":\"depart\"") == 1 &&
          Count(b, "\"type\":\"arrive\"") == 1, "main street: depart, arrive, no turns", b);
    free(b);

    // a point by a road joined to no other (the user's log 2026-10-29: the Kremlin - "2 nodes settled", or the whole
    // region searched for 67 s): the nearest road of the network instead
    b = Route("50.006,53.000;50.003,52.9988");
    Check(b && !Has(b, L"Островная улица") && Num(b, "\"distance\":") > 150,
          "a road joined to no other: the way to the network's nearest road", b);
    free(b);

    // toll roads (the toll region, 60 N: A - B on a toll road ~555 m, round it ~1.7 km): taken; kept off when asked
    b = Route("50.000,60.000;50.010,60.000");
    Check(b && Num(b, "\"distance\":") < 600 && Has(b, L"Платная дорога"), "toll: the toll road, the shortest", b);
    free(b);
    b = Route("50.000,60.000;50.010,60.000", "&exclude=toll");
    Check(b && Num(b, "\"distance\":") > 1500 && !Has(b, L"Платная дорога"), "toll: kept off when asked - round it", b);
    free(b);
    b = Route("50.010,60.000;50.000,60.000", "&exclude=toll");
    Check(b && Num(b, "\"distance\":") > 1500 && !Has(b, L"Платная дорога"), "toll: kept off the other way too", b);
    free(b);
    b = Route("50.105,60.000;50.115,60.000", "&exclude=toll");   // by the far toll road alone: on it all the same
    Check(b && Num(b, "\"distance\":") > 500 && Num(b, "\"distance\":") < 600, "toll: no free road near - the toll one", b);
    free(b);

    // a turn costs time (the hook region, 64 N; the user 2026-11-09, Khodynka): W -> T straight on the service road
    // (~402 m from 150 m west of A), not by the loop curving into B as for a U-turn (~463 m, 10.6 s quicker with no
    // cost for turns) - seen by the roads' bearings ('OSMB': 20.5 s), not by the nodes' chords (9 s)
    b = Route("49.996923,64.000000;50.005129,63.999811");   // (inside the region: its ends round off it)
    Check(b && Num(b, "\"distance\":") < 430 && !Has(b, L"\"location\":[49.999897,64.000288]"),
          "turn cost: straight on, not the loop's U-turn", b);
    // every fork of roads alike told (the user 2026-11-10): the loop beside ours at A, a service road too - keep right
    Check(b && Has(b, L"\"type\":\"fork\",\"modifier\":\"slight right\",\"bearing_before\":90") &&
          Has(b, L"\"location\":[50.000000,64.000000]"), "a fork of roads alike, ours the straighter: told", b);
    free(b);
    // a graph made before the bearings (hookold: the same, 66 N, its 'OSMB' cut off): by the chords - the loop
    b = Route("49.996683,66.000000;50.005528,65.999811");
    Check(b && Num(b, "\"distance\":") > 430, "turn cost, an old graph: by the nodes - the loop's U-turn unseen", b);
    free(b);
    // a turn restriction (from the loop at B not onto Улица Ветка): from the loop to T by M (without it: Ветка)
    b = Route("50.000226,64.000121;50.005129,63.999811");
    Check(b && !Has(b, L"Улица Ветка") && Has(b, L"Улица Крюк"), "a turn restriction: kept", b);
    free(b);
    // along the street M through B: a branch as good (Улица Ветка, ~20 degrees off) - M goes on by its name, not told
    b = Route("49.998923,64.000414;50.001180,64.000162");
    Check(b && !Has(b, L"\"location\":[49.999897,64.000288]") && Count(b, "\"maneuver\"") == 2,
          "a fork, our street going on by its name: not told", b);
    free(b);
    // W -> N: the loop it is; at A it bends away within metres - told as a fork, left
    b = Route("49.996923,64.000000;50.000146,64.001799");
    Check(b && Has(b, L"\"type\":\"turn\",\"modifier\":\"left\",\"bearing_before\":90") &&
          Has(b, L"\"location\":[50.000000,64.000000]"), "a fork bending away within metres: told (the hairpin 250 m on: a turn)", b);
    free(b);
    // the ramp region (68 N; the user 2026-11-22, MKAD's exit 105A to Щёлковское шоссе): an exit leaving the ring 14
    // degrees off it, to the right - "off ramp" right, never "straight" (the ring goes on straight beside it)
    b = Route("50.000000,67.997000;50.009000,68.003058");
    // (the user 2026-11-22: a junction with gentle ramps whose way turns off 250 m on - a turn, its side the ramp's)
    Check(b && Has(b, L"\"type\":\"turn\",\"modifier\":\"right\"") &&
          Has(b, L"\"location\":[50.000000,68.001799]"), "an exit nearly straight off the ring, east 250 m on: turn right", b);
    Check(b && Has(b, L"\"name\":\"Шоссе Восток\",\"ref\":\"\",\"maneuver\":{\"type\":\"turn\""),
          "an unnamed exit: named after the road it leads onto", b);
    Check(b && !Has(b, L"\"exit\""), "a ramp's steps: no roundabout exit number", b);
    // the lanes (the user 2026-11-22, as OSRM's): the ring's way to the exit through|through|through;slight_right
    Check(b && Has(b, L"\"location\":[50.000000,68.001799]},\"intersections\":[{\"location\":[50.000000,68.001799],"
                      L"\"lanes\":[{\"valid\":false,\"indications\":[\"straight\"]},{\"valid\":false,\"indications\":"
                      L"[\"straight\"]},{\"valid\":true,\"indications\":[\"slight right\",\"straight\"]}]}]}") &&
          Count(b, "\"lanes\"") == 1, "lanes: the exit's step, its lane valid (the other steps' roads have none)", b);
    free(b);
    b = Route("50.000000,69.997000;50.008000,70.003058");   // rampold: the same, 70 N, its 'OSML' renamed (a part unknown)
    Check(b && Has(b, L"\"type\":\"turn\",\"modifier\":\"right\"") && Has(b, L"\"location\":[50.000000,70.001799]") &&
          !Has(b, L"\"intersections\""), "lanes: a part after the limits not theirs - the steps as before, no lanes", b);
    free(b);
    b = Route("50.000000,67.997000;50.000840,68.002518");   // the way ends on the exit: its heading changes little
    Check(b && Has(b, L"\"type\":\"fork\",\"modifier\":\"slight right\"") &&
          Has(b, L"\"location\":[50.000000,68.001799]"), "an exit going on nearly as the ring: keep right (a fork)", b);
    free(b);
    // an entry joining the ring from the right (it turns 11 degrees right onto it): the driver moves left - merge left
    b = Route("50.006800,67.998201;50.000000,68.005000");
    Check(b && Has(b, L"\"type\":\"merge\",\"modifier\":\"slight left\"") &&
          Has(b, L"\"location\":[50.000000,68.000000]"), "an entry from the right onto the ring: merge, slight left", b);
    Check(b && !Has(b, L"\"lanes\""), "lanes: a two-way street's turn:lanes (no direction) - none", b);
    free(b);
    b = Route("49.995199,67.998201;49.987996,68.001259");
    Check(b && Has(b, L"\"type\":\"turn\",\"modifier\":\"left\"") &&
          Has(b, L"\"location\":[49.995199,68.000000]"), "a link off a service road, west 250 m on: turn left", b);
    Check(b && Has(b, L"\"lanes\":[{\"valid\":true,\"indications\":[\"left\"]},{\"valid\":false,\"indications\":"
                      L"[\"none\"]}]"), "lanes: a one-way's turn:lanes (left|), the left one valid", b);
    free(b);

    // from the east end to the upper corner: right onto the one-way street (east -> west, then north)
    b = Route("50.006,53.000;50.004,53.002");
    Check(b && Num(b, "\"distance\":") > 330 && Num(b, "\"distance\":") < 380, "to the one-way: ~356 m", b);
    Check(Has(b, L"\"name\":\"Односторонняя улица\",\"ref\":\"\",\"maneuver\":{\"type\":\"turn\",\"modifier\":\"right\""),
          "to the one-way: turn right onto it", b);
    free(b);

    // back: not against the one-way - round by the upper and the side streets (~624 m)
    b = Route("50.004,53.002;50.006,53.000");
    Check(b && Num(b, "\"distance\":") > 590 && Num(b, "\"distance\":") < 660, "back: round the one-way, ~624 m", b);
    free(b);

    // a point outside every region: not answered (OSRM is asked)
    b = Route("37.6,55.7;37.7,55.8");
    Check(!b, "outside the regions: no answer", b);
    free(b);

    // 4b: the trunk roads (obj\test\OSMapsData\trunk: tiny's primary street alone) - a start south of every region
    // (no region's answer), from the trunk road nearest it: along the main street, ~400 m from its west end
    b = Route("50.000,52.995;50.006,53.000");
    Check(!b, "trunk: no region holds the start", b);
    free(b);
    wchar_t trunk[MAX_PATH], hidden[MAX_PATH];
    PathInDir(trunk, L"..\\OSMapsData\\trunk\\trunk.grf");
    PathInDir(hidden, L"..\\OSMapsData\\trunk\\trunk.hidden");
    Check(OfflineHasTrunk(), "trunk: the card has the trunk roads", NULL);
    MoveFile(trunk, hidden);
    OffVolumes(false);   // (the folders listed again)
    Check(!OfflineHasTrunk() && !TrunkRoute("50.000,52.995;50.006,53.000"), "trunk: none on the card - no way", NULL);
    MoveFile(hidden, trunk);
    OffVolumes(false);
    b = TrunkRoute("50.000,52.995;50.006,53.000");
    Check(b && Num(b, "\"distance\":") > 380 && Num(b, "\"distance\":") < 420 && First(b, 53000000, 50000000),
          "trunk: from the nearest trunk road, ~400 m", b);
    Check(b && Count(b, "\"type\":\"depart\"") == 1 && Count(b, "\"type\":\"arrive\"") == 1,
          "trunk: an OSRM answer (depart, arrive)", b);
    free(b);
    // joined: from the upper street (a residential one - the region's, not a trunk road) to a point south of every
    // region: the region's roads to the trunk, then the trunk - one leg, its line from the start's own street
    b = Route("50.003,53.002;50.012,52.996");
    Check(!b, "joined: no region holds the end", b);
    free(b);
    b = TrunkRoute("50.003,53.002;50.012,52.996");
    Check(b && First(b, 53002000, 50003000), "joined: the line from the start's own street (the region's part)", b);
    Check(b && Count(b, "\"steps\":") == 1 && Count(b, "\"type\":\"depart\"") == 1 &&
          Count(b, "\"type\":\"arrive\"") == 1, "joined: one leg, one depart, one arrive", b);
    // west 67 m, the side street 222, the main 267, the curve 393, the turn 67, the roundabout ~100, the south 155
    Check(b && Num(b, "\"distance\":") > 1230 && Num(b, "\"distance\":") < 1310, "joined: ~1270 m, as walked", b);
    free(b);
    // joined the other way: the trunk from the south, the region's roads to the upper street at the end
    b = TrunkRoute("50.012,52.996;50.003,53.002");
    Check(b && Last(b, 53002000, 50003000) && Count(b, "\"steps\":") == 1 && Count(b, "\"type\":\"depart\"") == 1 &&
          Count(b, "\"type\":\"arrive\"") == 1, "joined backwards: the end on its own street, one leg", b);
    // the south 155, the roundabout one way round 3/4 ~285, the turn 67, the curve 393, the main 133, up the one-way
    // 222 (north: allowed), the upper 67
    Check(b && Num(b, "\"distance\":") > 1290 && Num(b, "\"distance\":") < 1350, "joined backwards: ~1322 m", b);
    free(b);
    // both ends in the region: its roads at both, the trunk between (the upper street to the north street's end)
    b = TrunkRoute("50.003,53.002;50.012,53.002");
    Check(b && First(b, 53002000, 50003000) && Last(b, 53002000, 50012000) && Count(b, "\"steps\":") == 1 &&
          Count(b, "\"type\":\"arrive\"") == 1, "joined both ends: from its street to its street, one leg", b);
    char* whole = Route("50.003,53.002;50.012,53.002");   // the region alone: the same way, the same time and length
    Check(b && whole && fabs(Num(b, "\"distance\":") - Num(whole, "\"distance\":")) < 2 &&
          fabs(Num(b, "\"duration\":") - Num(whole, "\"duration\":")) < 1.0, "joined both ends: as the region's own", b);
    free(whole);
    free(b);
    // the car's course east (the region's part starts its way): to the upper street's corner and back, 2 x 67 m more
    b = TrunkRoute("50.003,53.002;50.012,52.996", "&bearings=90,60;");
    Check(b && Num(b, "\"distance\":") > 1370 && Num(b, "\"distance\":") < 1430 && First(b, 53002000, 50003000),
          "joined, course east: the start's way kept, ~1401 m", b);
    free(b);
    // a stop on the way: not joined - the trunk alone, two legs (from the trunk roads nearest the points)
    b = TrunkRoute("50.000,53.000;50.006,53.000;50.010,53.000");
    Check(b && Count(b, "\"steps\":") == 2 && First(b, 53000000, 50000000), "trunk with a stop: two legs", b);
    free(b);
    // far from every trunk road: no answer
    b = TrunkRoute("37.6,55.7;37.7,55.8");
    Check(!b, "trunk: nothing near - no answer", b);
    free(b);
    b = Route("50.000,53.000;50.006,53.000");   // and the region again after it (the graphs swapped back)
    Check(b && Num(b, "\"distance\":") > 380 && Num(b, "\"distance\":") < 420, "trunk: the region after it", b);
    free(b);

    // off the road: the ends snapped onto it (the line starts at the start's projection)
    b = Route("50.001,53.0003;50.005,53.0003");
    Check(b && Num(b, "\"distance\":") > 262 && Num(b, "\"distance\":") < 273, "off the road: ~268 m along it", b);
    Check(b && First(b, 53000000, 50001000), "off the road: the line starts on the road", b);
    free(b);

    // the curved street: its inner points in the line, both ways
    b = Route("50.006,53.000;50.010,53.000");
    Check(b && Num(b, "\"distance\":") > 388 && Num(b, "\"distance\":") < 398, "curve: ~393 m", b);
    Check(b && Points(b) == 4, "curve: 4 points", b);
    free(b);
    b = Route("50.010,53.000;50.006,53.000");
    Check(b && Num(b, "\"distance\":") > 388 && Num(b, "\"distance\":") < 398 && First(b, 53000000, 50010000),
          "curve backwards: ~393 m from its east end", b);
    free(b);

    // on one piece of road: just along it
    b = Route("50.0075,53.0012;50.0085,53.0012");
    Check(b && Num(b, "\"distance\":") > 62 && Num(b, "\"distance\":") < 72 && Count(b, "\"maneuver\"") == 2,
          "one piece: ~67 m, depart and arrive only", b);
    free(b);

    // the car's course: going west it starts west (and turns back), without one - the shortest
    b = Route("50.003,53.000;50.006,53.000");
    Check(b && Num(b, "\"distance\":") > 195 && Num(b, "\"distance\":") < 207, "no course: ~201 m", b);
    free(b);
    b = Route("50.003,53.000;50.006,53.000", "&bearings=270,60;");
    Check(b && Num(b, "\"distance\":") > 300, "course west: starts west, longer", b);
    free(b);

    // a left turn; the roundabout's exit by its number
    b = Route("50.000,53.000;50.002,53.002");
    Check(Has(b, L"\"name\":\"Боковая улица\",\"ref\":\"\",\"maneuver\":{\"type\":\"turn\",\"modifier\":\"left\""),
          "left onto the side street", b);
    free(b);
    b = Route("50.010,53.000;50.015,53.000");
    Check(Has(b, L"\"name\":\"Восточная улица\",\"ref\":\"\",\"maneuver\":{\"type\":\"roundabout\"") &&
          Has(b, L"\"exit\":2"), "roundabout: the 2nd exit onto the east street", b);
    free(b);
    // the south street off it twice (r4, r5) - one exit; then the east, the north: the 3rd
    b = Route("50.010,53.000;50.012,53.002");
    Check(Has(b, L"\"name\":\"Северная улица\",\"ref\":\"\",\"maneuver\":{\"type\":\"roundabout\"") &&
          Has(b, L"\"exit\":3"), "roundabout: one road off it twice - one exit (the north street: the 3rd)", b);
    free(b);
    // a T where the road goes on as itself to one side: a turn all the same; then a sharp one with no other way
    b = Route("50.012,53.0015;50.014,53.0028");
    Check(Has(b, L"\"name\":\"Северная улица\",\"ref\":\"\",\"maneuver\":{\"type\":\"turn\",\"modifier\":\"right\""),
          "a T: right, though the street goes on that way", b);
    Check(Has(b, L"\"name\":\"Дальняя улица\",\"ref\":\"\",\"maneuver\":{\"type\":\"turn\",\"modifier\":\"left\""),
          "a sharp bend onto another street, no other way: told", b);
    free(b);

    // the search: the town first, a house by street and number, the station by its kind
    b = Ask("/api/?q=%D0%A2%D0%B5%D1%81%D1%82%D0%BE%D0%B2%D1%81%D0%BA&limit=7&lat=53.0&lon=50.0");   // Тестовск
    Check(Has(b, L"{\"features\":[{\"geometry\":{\"coordinates\":[50.003000,53.001000]},\"properties\":{\"name\":\"Тестовск\""),
          "search: the town first", b);
    free(b);
    b = Ask("/api/?q=%D1%83%D0%BB+%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F+5&limit=7&lat=53.0&lon=50.0");   // ул главная 5
    Check(Has(b, L"\"street\":\"Главная улица\",\"housenumber\":\"5\""), "search: the house", b);
    free(b);
    b = Ask("/api/?q=%D0%B0%D0%B7%D1%81&limit=7&lat=53.0&lon=50.0");   // азс
    Check(Has(b, L"Тест-АЗС (АЗС)"), "search: the station by its kind", b);
    free(b);
    b = Ask("/api/?q=%D0%BD%D0%B5%D1%82%D1%82%D0%B0%D0%BA%D0%BE%D0%B9&limit=7&lat=53.0&lon=50.0");   // неттакой
    Check(!b, "search: nothing found - no answer (Photon is asked)", b);
    free(b);

    b = Ask("/api/?q=%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F+7%D0%BA2&limit=7&lat=53.0&lon=50.0");   // главная 7к2
    Check(Has(b, L"\"street\":\"Главная улица\",\"housenumber\":\"7к2\""), "search: a house with a letter", b);
    free(b);
    // the town's name in the query too (the user 2026-10-29: "Жигулёвск Ткачёва 71" - nothing; "Ткачёва 71" found)
    b = Ask("/api/?q=%D1%82%D0%B5%D1%81%D1%82%D0%BE%D0%B2%D1%81%D0%BA%20%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F%207"
            "%D0%BA2&limit=7&lat=53.0&lon=50.0");   // тестовск главная 7к2
    Check(Has(b, L"\"street\":\"Главная улица\",\"housenumber\":\"7к2\""), "search: the town, the street, the house", b);
    free(b);
    b = Ask("/api/?q=%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F%20%D1%82%D0%B5%D1%81%D1%82%D0%BE%D0%B2%D1%81%D0%BA"
            "&limit=7&lat=53.0&lon=50.0");   // главная тестовск
    Check(Has(b, L"\"name\":\"Главная улица\""), "search: the street, then its town", b);
    free(b);
    b = Ask("/api/?q=%D0%B4%D1%80%D1%83%D0%B3%D0%BE%D0%B3%D1%80%D0%B0%D0%B4%20%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F"
            "&limit=7&lat=53.0&lon=50.0");   // другоград главная: another town's name - not this one's street
    Check(!Has(b, L"\"name\":\"Главная улица\",\"street\":\"\",\"housenumber\":\"\",\"city\":\"Тестовск\""),
          "search: another town's name - not this town's street", b);
    free(b);
    b = Ask("/api/?q=%D1%83%D0%BB%D0%B8%D1%86%D0%B0&limit=7&lat=53.0&lon=50.0");   // улица: a kind word only
    Check(!b, "search: the kind word alone - no answer", b);
    free(b);
    b = Ask("/api/?q=%D1%82%D0%B5%D1%81%D1%82&limit=7&lat=53.0&lon=50.0");   // тест: the town and the station
    const char* town = Find(b, L"\"name\":\"Тестовск\""), *fuel = Find(b, L"\"name\":\"Тест-АЗС (АЗС)\"");
    Check(town && fuel && town < fuel, "search: both found, the town before the station", b);
    free(b);

    // the Russian names (the user 2026-12-13: abroad a Russian search found nothing): matched, and answered in Russian
    // when asked in Russian (no lang=); the local ones else
    b = Ask("/api/?q=%D0%BB%D0%B8%D0%BA%D0%B0&limit=7&lat=53.0&lon=50.0");   // лика: Līkā iela in Russian letters
    Check(Has(b, L"\"name\":\"Лика иела\",\"street\":\"\",\"housenumber\":\"\",\"city\":\"Тестовск\""),
          "search: a name in Russian letters", b);
    free(b);
    b = Ask("/api/?q=%D0%BB%D0%B8%D0%BA%D0%B0&limit=7&lat=53.0&lon=50.0&lang=en");
    Check(Has(b, L"\"name\":\"Līkā iela\""), "search: a name in Russian letters - in English the local one", b);
    free(b);
    b = Ask("/api/?q=%D0%BF%D0%BE%D0%B4%D1%8A%D0%B5%D0%B7%D0%B4&limit=7&lat=53.0&lon=50.0");   // подъезд: its name:ru
    Check(Has(b, L"\"name\":\"Подъезд\"") && !Has(b, L"Pievedceļš"), "search: name:ru", b);
    free(b);
    b = Ask("/api/?q=%D0%BF%D0%B8%D0%B5%D0%B2&limit=7&lat=53.0&lon=50.0");   // пиев: not its Russian name
    Check(!b, "search: name:ru - not the local one in Russian letters", b);
    free(b);
    b = Ask("/reverse?lon=50.0105&lat=53.000&limit=1");
    Check(Has(b, L"\"name\":\"Подъезд\",\"street\":\"\""), "reverse: the street's Russian name", b);
    free(b);
    b = Ask("/reverse?lon=50.0105&lat=53.000&limit=1&lang=en");
    Check(Has(b, L"\"name\":\"Pievedceļš\",\"street\":\"\""), "reverse: in English the local name", b);
    free(b);
    OldIndexChecks();

    // the address of a point: the house within 80 m
    b = Ask("/reverse?lon=50.00212&lat=53.00012&limit=1");
    Check(Has(b, L"\"street\":\"Главная улица\",\"housenumber\":\"5\""), "reverse: the house", b);
    free(b);

    b = Ask("/reverse?lon=50.0005&lat=53.0002&limit=1");   // no house within 80 m: the street
    Check(Has(b, L"\"name\":\"Главная улица\",\"street\":\"\""), "reverse: the street", b);
    free(b);
    b = Ask("/reverse?lon=50.012&lat=53.000&limit=1");     // in the roundabout: the road nearest has no name
    Check(Has(b, L"\"name\":\"Тестовск\",\"street\":\"\",\"housenumber\":\"\",\"city\":\"\""),
          "reverse: no house, no named road - the town", b);
    free(b);
    b = Ask("/reverse?lon=50.0&lat=53.05&limit=1");        // 5.5 km off: nothing
    Check(!b, "reverse: nothing near - no answer", b);
    free(b);

    // the other regions on the card (the user 2026-10-29: a town of Samara's region asked from Moscow - "no network")
    b = Ask("/api/?q=%D0%B4%D1%80%D1%83%D0%B3%D0%BE%D0%B3%D1%80%D0%B0%D0%B4&limit=7&lat=53.0&lon=50.0");   // другоград
    Check(Has(b, L"\"name\":\"Другоград\"") && Num(b, "\"coordinates\":[50.") > 0 && Has(b, L",58."),
          "search: a town of another region (twin, 5 degrees north) when this one has none", b);
    free(b);
    b = Ask("/api/?q=%D0%A2%D0%B5%D1%81%D1%82%D0%BE%D0%B2%D1%81%D0%BA&limit=7&lat=10.0&lon=10.0");   // Тестовск
    Check(Has(b, L"\"name\":\"Тестовск\""), "search: from where no region is - the regions on the card", b);
    free(b);
    b = Ask("/api/?q=%D0%A2%D0%B5%D1%81%D1%82%D0%BE%D0%B2%D1%81%D0%BA&limit=7&lat=53.0&lon=50.0");   // Тестовск again
    Check(Has(b, L"\"name\":\"Тестовск\"") && !Has(b, L"Другоград") && !Has(b, L"Главная улица"),
          "search: this region's first, the others not mixed in (the town's name alone: the town, not its streets)", b);
    free(b);
    // here only a street of that name, there the town itself (the user 2026-10-29: "Жигулёвск" from Moscow - Moscow's
    // Жигулёвская streets, not the town): the regions' answers together, the town first
    b = Ask("/api/?q=%D0%A2%D0%B5%D1%81%D1%82%D0%BE%D0%B2%D1%81%D0%BA&limit=7&lat=58.0&lon=50.0");   // Тестовск
    const char* there = Find(b, L"\"name\":\"Тестовск\""), *here = Find(b, L"\"name\":\"Тестовская улица\"");
    Check(there && here && there < here && Num(b, "\"coordinates\":[") > 0,
          "search: no exact match here - the other regions too, the exact one first", b);
    free(b);
    // a place's name in the query: near it, the streets not its own (the user 2026-10-29: "балашиха кольцевая 5" -
    // that Кольцевая is the next settlement's in OSM)
    b = Ask("/api/?q=%D0%B4%D0%B0%D0%BB%D1%8C%D0%BD%D0%B5%D0%B5%20%D0%B3%D0%BB%D0%B0%D0%B2%D0%BD%D0%B0%D1%8F"
            "&limit=7&lat=58.0&lon=50.0");   // дальнее главная
    Check(Has(b, L"\"name\":\"Главная улица\"") && Has(b, L"\"city\":\"Другоград\""),
          "search: a village named - the street near it, its own town's", b);
    free(b);
    b = Ask("/reverse?lon=10.0&lat=10.0&limit=1");
    Check(!b, "reverse: only the point's own region", b);
    free(b);
    b = Ask("/api/?q=%D0%BD%D0%B5%D1%82%D1%82%D0%B0%D0%BA%D0%BE%D0%B9&limit=7&lat=10.0&lon=10.0");   // неттакой
    Check(!b, "search: nothing in any region - no answer (then the network)", b);
    free(b);
    char* nb = NULL;
    int nl = 0;
    Check(!OfflineSearch("/api/?q=%D0%BD%D0%B5%D1%82%D1%82%D0%B0%D0%BA%D0%BE%D0%B9&limit=7&lat=10.0&lon=10.0", &nb, &nl),
          "search: nothing in any region - not answered (the network asked)", nb);

    // the region's vector tiles (offline/test/make_test_tiles.py: the town's z14 tile, its z13 parent, a z15 child)
    int tx = (int)((50.003 + 180) / 360 * 16384);
    double la = 53.001 * M_PI / 180;
    int ty = (int)((1 - log(tan(la) + 1 / cos(la)) / M_PI) / 2 * 16384);
    MapRequest t14 = { SRC_OSM, VEC_ZBASE + 14, tx, ty }, t13 = { SRC_OSM, VEC_ZBASE + 13, tx >> 1, ty >> 1 };
    MapRequest next = { SRC_OSM, VEC_ZBASE + 14, tx + 1, ty }, moscow = { SRC_OSM, VEC_ZBASE + 14, 9907, 5118 };
    unsigned char* data = NULL;
    int len = 0;
    Check(VPackTile(t14, &data, &len) && len == 7 && !memcmp(data, "tile 14", 7), "pack: the town's z14 tile", NULL);
    free(data);
    data = NULL;
    Check(VPackTile(t13, &data, &len) && len == 7 && !memcmp(data, "tile 13", 7), "pack: its z13 parent", NULL);
    free(data);
    data = NULL;
    MapRequest t15 = { SRC_OSM, VEC_ZBASE + 15, 2 * tx, 2 * ty };
    Check(VPackTile(t15, &data, &len) && len == 7 && !memcmp(data, "tile 15", 7), "pack: its z15 child", NULL);
    free(data);
    data = NULL;
    Check(!VPackTile(next, &data, &len), "pack: a tile not in it - no answer (OpenFreeMap is asked)", NULL);
    Check(!VPackTile(moscow, &data, &len), "pack: outside every region's pack (an old pack's not read) - no answer",
          NULL);

    // the overview pack (the PC app's, 2026-10-30: the CIS's small zooms whole): its depth, its tiles; the regions' not
    // mistaken for it, nor it for a region's
    MapRequest o8 = { SRC_OSM, VEC_ZBASE + 8, 154, 79 }, o0 = { SRC_OSM, VEC_ZBASE + 0, 0, 0 };
    MapRequest o9 = { SRC_OSM, VEC_ZBASE + 9, 308, 158 };
    Check(VOverviewZ() == 8, "overview: its deepest zoom", NULL);
    Check(VOverviewTile(o8, &data, &len) && len == 4 && !memcmp(data, "ov 8", 4), "overview: Moscow's z8 tile", NULL);
    free(data);
    data = NULL;
    Check(VOverviewTile(o0, &data, &len) && len == 4 && !memcmp(data, "ov 0", 4), "overview: the z0 tile", NULL);
    free(data);
    data = NULL;
    Check(!VOverviewTile(o9, &data, &len), "overview: deeper than it - none", NULL);
    Check(!VPackTile(o8, &data, &len) && VPackTile(t14, &data, &len) && !memcmp(data, "tile 14", 7),
          "overview: not a region's pack; the region's still found", NULL);
    free(data);
    data = NULL;

    printf("%d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}
