#include "yamaps.h"
#include "layers.h"
#include "lang.h"
#include "stb_image.h"   // (its zlib: the zips' deflated files; the implementation is image.cpp's)

// The regions' maps downloaded on the unit (the user 2026-10-29: "пусть хотя бы графы будут", from OSMapsCE itself,
// not only the PC app): the release "maps"'s catalog, the regions the card has (their region.txt's dates), a
// region's zip unpacked (route.grf, search.idx, region.txt last - a region half written never looks whole), URLs.

static void Copy(char* out, int cap, const char* p)   // a JSON string into out ("" when not one)
{
    char s[256];
    JStr(p, s, sizeof(s));
    strncpy(out, s, cap - 1);
    out[cap - 1] = 0;
}

static bool JTrue(const char* p)   // a JSON true
{
    return p && !strncmp(Ws(p), "true", 4);
}

// catalog.json's regions into out (at most cap); their count, 0 from a bad one
int MapsCatalog(const char* json, MapRegion* out, int cap)
{
    int n = 0;
    for (const char* r = JFirst(JKey(json, "regions")); r && n < cap; r = JNext(r)) {
        MapRegion& m = out[n];
        memset(&m, 0, sizeof(m));
        Copy(m.name, sizeof(m.name), JKey(r, "name"));
        Copy(m.title, sizeof(m.title), JKey(r, "title"));
        Copy(m.date, sizeof(m.date), JKey(r, "date"));
        Copy(m.zip, sizeof(m.zip), JKey(r, "zip"));
        m.sizeKb = (int)(JNum(JKey(r, "size"), 0) / 1024);
        m.fullKb = (int)(JNum(JKey(JKey(r, "full"), "size"), 0) / 1024);
        m.files = JTrue(JKey(JKey(r, "full"), "files"));
        m.diskKb = (int)(JNum(JKey(JKey(r, "disk"), "size"), 0) / 1024);
        Copy(m.diskDate, sizeof(m.diskDate), JKey(JKey(r, "disk"), "date"));
        m.foreign = JTrue(JKey(r, "far"));
        if (m.name[0] && m.zip[0])
            n++;
    }
    return n;
}

static bool RegionDate(const wchar_t* path, char* date, int cap)   // region.txt's "date=" line
{
    HANDLE f = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    char buf[512];
    DWORD got = 0;
    ReadFile(f, buf, sizeof(buf) - 1, &got, NULL);
    CloseHandle(f);
    buf[got] = 0;
    const char* d = strstr(buf, "date=");
    if (!d)
        return false;
    int k = 0;
    for (d += 5; *d && *d != '\r' && *d != '\n' && k < cap - 1; d++)
        date[k++] = *d;
    date[k] = 0;
    return true;
}

struct HaveCtx { const char* name; char* date; };

static bool HaveName(const wchar_t* path, void* ctx)   // OffRegion's test: the region of that name, its date
{
    const HaveCtx* h = (const HaveCtx*)ctx;
    wchar_t want[64];
    MultiByteToWideChar(CP_ACP, 0, h->name, -1, want, 64);
    const wchar_t* dir = wcsrchr(path, L'\\');   // ...\<name>\region.txt
    int n = (int)wcslen(want);
    return dir && dir - path > n && !_wcsnicmp(dir - n, want, n) && dir[-n - 1] == L'\\' &&
           RegionDate(path, h->date, 12);
}

void MapsHave(MapRegion* r, int n)   // each one's region.txt date on the card (any data folder), "" none
{
    for (int i = 0; i < n; i++) {
        HaveCtx h = { r[i].name, r[i].have };
        wchar_t dir[MAX_PATH];
        r[i].have[0] = 0;
        OffRegion(L"region.txt", HaveName, &h, dir);
    }
}

int MapState(const MapRegion& r)
{
    return !r.have[0] ? MAP_NEW : strcmp(r.have, r.date) ? MAP_UPDATE : MAP_OK;
}

// "https://host/path?..." into host and path (in url); false - not http(s), no path
bool UrlSplit(const char* url, char* host, int cap, bool* https, const char** path)
{
    int skip = !strncmp(url, "https://", 8) ? 8 : !strncmp(url, "http://", 7) ? 7 : 0;
    const char* slash = skip ? strchr(url + skip, '/') : NULL;
    if (!slash || slash - url - skip >= cap)
        return false;
    memcpy(host, url + skip, slash - url - skip);
    host[slash - url - skip] = 0;
    *https = skip == 8;
    *path = slash;
    return true;
}

// ---------------------------------------------------------------- the zip

static DWORD U32(const BYTE* p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (DWORD)p[3] << 24;
}

static WORD U16(const BYTE* p)
{
    return (WORD)(p[0] | p[1] << 8);
}

struct ZipEntry { DWORD method, packed, size, local; };

// The central directory: where it is and how long (the end record: in the last 64 KB + 22 bytes, no zip64)
static bool ZipDir(HANDLE f, DWORD* off, DWORD* size)
{
    static BYTE tail[65536 + 22];
    DWORD fsize = GetFileSize(f, NULL), n = fsize < sizeof(tail) ? fsize : sizeof(tail);
    if (!OffRead(f, fsize - n, tail, n))
        return false;
    int end = (int)n - 22;
    while (end >= 0 && U32(tail + end) != 0x06054b50)
        end--;
    if (end < 0)
        return false;
    *size = U32(tail + end + 12);
    *off = U32(tail + end + 16);
    return true;
}

// The central directory's entry of that name
static bool ZipFind(HANDLE f, const char* name, ZipEntry* e)
{
    DWORD off, size;
    BYTE* cd = ZipDir(f, &off, &size) ? (BYTE*)malloc(size + 1) : NULL;
    bool found = false;
    if (cd && OffRead(f, off, cd, size))
        for (DWORD p = 0; p + 46 <= size && U32(cd + p) == 0x02014b50 && !found;
             p += 46 + U16(cd + p + 28) + U16(cd + p + 30) + U16(cd + p + 32)) {
            WORD nl = U16(cd + p + 28);
            found = nl == strlen(name) && !memcmp(cd + p + 46, name, nl);
            e->method = U16(cd + p + 10);
            e->packed = U32(cd + p + 20);
            e->size = U32(cd + p + 24);
            e->local = U32(cd + p + 42);
        }
    free(cd);
    return found;
}

static char* ZipPacked(HANDLE f, const ZipEntry& e)   // the entry's bytes as stored (malloc; NULL - cannot)
{
    BYTE lh[30];
    char* packed = OffRead(f, e.local, lh, 30) && U32(lh) == 0x04034b50 ? (char*)malloc(e.packed + 1) : NULL;
    if (packed && !OffRead(f, e.local + 30 + U16(lh + 26) + U16(lh + 28), packed, e.packed)) {
        free(packed);
        packed = NULL;
    }
    return packed;
}

static char* ZipData(HANDLE f, const ZipEntry& e)   // the entry's bytes, unpacked (stored or deflated; malloc)
{
    char* packed = e.method == 0 || e.method == 8 ? ZipPacked(f, e) : NULL;
    if (!packed || e.method == 0)
        return packed;
    int out = 0;
    char* data = stbi_zlib_decode_malloc_guesssize_headerflag(packed, (int)e.packed, (int)e.size + 1, &out, 0);
    free(packed);
    if (data && (DWORD)out != e.size) {
        free(data);
        data = NULL;
    }
    return data;
}

static bool Put(const wchar_t* path, const void* data, DWORD n, bool append)   // a new file, or onto its end
{
    HANDLE f = CreateFile(path, GENERIC_WRITE, 0, NULL, append ? OPEN_ALWAYS : CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD put = 0;
    SetFilePointer(f, 0, NULL, FILE_END);
    bool ok = WriteFile(f, data, n, &put, NULL) && put == n;
    CloseHandle(f);
    return ok;
}

// A stored entry into path piece by piece (the region whole: tiles.vtp's hundreds of MB - no memory for them whole)
static bool CopyStored(HANDLE f, const ZipEntry& e, const wchar_t* path)
{
    enum { kPiece = 64 * 1024 };
    BYTE lh[30];
    if (!OffRead(f, e.local, lh, 30) || U32(lh) != 0x04034b50)
        return false;
    DWORD off = e.local + 30 + U16(lh + 26) + U16(lh + 28), left = e.size;
    char* buf = (char*)malloc(kPiece);
    bool ok = buf && Put(path, "", 0, false);
    while (ok && left) {
        DWORD n = left < kPiece ? left : kPiece;
        ok = OffRead(f, off, buf, n) && Put(path, buf, n, true);
        off += n;
        left -= n;
    }
    free(buf);
    return ok;
}

static bool ZipFile(HANDLE f, const wchar_t* dir, const char* name)   // one entry into dir\name; "?name": it may be missing
{
    ZipEntry e;
    wchar_t path[MAX_PATH];
    bool optional = name[0] == '?';
    name += optional;
    _snwprintf(path, MAX_PATH, L"%s\\%S", dir, name);
    path[MAX_PATH - 1] = 0;
    if (!ZipFind(f, name, &e))
        return optional;
    if (e.method == 0)
        return CopyStored(f, e, path);
    char* data = ZipData(f, e);
    bool ok = data && Put(path, data, e.size, false);
    free(data);
    return ok;
}

// The zip's files (in that order) into dir (made when missing); false - the zip, a file not there, the card full
bool ZipExtract(const wchar_t* zip, const wchar_t* dir, const char* const* files, int n)
{
    HANDLE f = CreateFile(zip, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    CreateDirectory(dir, NULL);
    bool ok = true;
    for (int i = 0; i < n && ok; i++)
        ok = ZipFile(f, dir, files[i]);
    CloseHandle(f);
    return ok;
}

// ---------------------------------------------------------------- the download

// In ranges of kChunk (HttpGet keeps a body in memory, at most 2 MB) appended to a .part file: a lost link resumes
// where it stopped (the car's Wi-Fi, the modem); each range asked through github.com again - its storage's signed
// URL lives minutes, a region's zip may take longer
enum { kChunk = 1024 * 1024, kFails = 3 };

static int RealGet(const char* host, bool https, const char* path, unsigned char** body, int* len, int* status,
                   const HttpExtra* x)
{
    return HttpGet(host, https, path, body, len, status, NULL, NULL, 0, x);
}

static MapsGetFn     s_get = RealGet;
static int           s_retryMs = 3000;
static volatile LONG s_got;   // the bytes of the file being downloaded (for the screen)
static volatile LONG s_cancel;   // "ОТМЕНА" pressed: the download stops before its next piece

void MapsSetGet(MapsGetFn fn, int retryMs)   // tests: a made-up server; NULL - the real one
{
    s_get = fn ? fn : RealGet;
    s_retryMs = fn ? retryMs : 3000;
}

static bool Redirected(int err, int status, const char* loc)   // a hop's answer: on to loc
{
    return err == NET_OK && status >= 300 && status < 400 && loc[0];
}

// GET url following the redirects (GitHub's release files: github.com -> its storage); range "a-b" or NULL; last (2048,
// may be url itself): the link asked last - the storage's after the redirects
static int GetUrl(const char* url, const char* range, unsigned char** body, int* len, int* status, char* last = NULL)
{
    char cur[2048], loc[2048], hdr[64];
    _snprintf(hdr, sizeof(hdr), "Range: bytes=%s\r\n", range ? range : "");
    strncpy(cur, url, sizeof(cur) - 1);
    cur[sizeof(cur) - 1] = 0;
    for (int hop = 0; hop < 4; hop++) {
        char host[128];
        bool https;
        const char* path;
        if (!UrlSplit(cur, host, sizeof(host), &https, &path))
            return NET_HTTP;
        HttpExtra x = { range ? hdr : NULL, loc, sizeof(loc) };
        loc[0] = 0;
        *body = NULL;
        *len = 0;
        int err = s_get(host, https, path, body, len, status, &x);
        if (!Redirected(err, *status, loc)) {
            if (last)
                strcpy(last, cur);
            return err;
        }
        free(*body);
        *body = NULL;
        strcpy(cur, loc);
    }
    return NET_HTTP;
}

// GET with a lost link asked again, kFails tries s_retryMs apart (GitHub's storage over our TLS: one in five lost,
// 2026-10-31 - the catalog then "not got")
static int GetAgain(const char* url, unsigned char** body, int* len, int* status)
{
    int err = NET_CONNECT;
    for (int i = 0; i < kFails && err != NET_OK; i++) {
        if (i)
            Sleep(s_retryMs);
        free(*body);
        *body = NULL;
        err = GetUrl(url, NULL, body, len, status);
    }
    return err;
}

static DWORD SizeOf(const wchar_t* path)   // a file's size, 0 none
{
    HANDLE f = CreateFile(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    DWORD n = GetFileSize(f, NULL);
    CloseHandle(f);
    return n;
}

// The next range onto the file from at (the link after the redirects into it): 1 a piece, 0 the end (past it: 416),
// -1 failed
static int Piece(char* at, const wchar_t* file, DWORD have, int chunk, int* len)
{
    char range[48];
    _snprintf(range, sizeof(range), "%lu-%lu", have, have + chunk - 1);
    unsigned char* body = NULL;
    int status = 0;
    int err = GetUrl(at, range, &body, len, &status, at);
    int r = err == NET_OK && status == 416 ? 0 :
            err == NET_OK && status == 206 && *len > 0 && Put(file, body, *len, true) ? 1 : -1;
    free(body);
    return r;
}

// url into file (a .part), from what it has on, in ranges of chunk; false - the link lost kFails times running
bool MapsFetch(const char* url, const wchar_t* file, int chunk)
{
    char at[2048];   // the storage's link once redirected there, kept for the next ranges (the user's Yandex Disk
    DWORD have = SizeOf(file);   // 2026-10-31: a redirect a piece took a quarter of the time); expired - url again
    strncpy(at, url, sizeof(at) - 1);
    at[sizeof(at) - 1] = 0;
    for (int fails = 0; fails <= kFails && !s_cancel;) {
        bool kept = strcmp(at, url) != 0;
        int len = 0, r = Piece(at, file, have, chunk, &len);
        if (r == 0)
            return have > 0;
        if (r < 0) {
            strcpy(at, url);
            if (!kept)   // (a kept link failed: asked through url at once)
                Sleep(s_retryMs * ++fails);
            continue;
        }
        have += len;
        InterlockedExchange((LONG*)&s_got, (LONG)have);
        fails = 0;
        if (len < chunk)
            return true;
    }
    return false;
}

// A zip (url) into data\<name>\ - kind MAPS_*: a region's graph and search, a region whole (its tiles too), the overview's
// pack (its map and the trunk roads) - through data\<name>.zip, removed after; region.txt last
bool MapsInstall(const char* url, const wchar_t* data, const char* name, int kind)
{
    static const char* const kFiles[3][6] = { { "route.grf", "search.idx", "?layers.lay", "?parking.lay", "region.txt" },   // (a region not
                                              { "route.grf", "search.idx", "?layers.lay", "?parking.lay", "tiles.vtp", "region.txt" },   // rebuilt: no
                                              { "overview.vtp", "trunk.grf", "region.txt" } };   // layers; parking.lay: Moscow's alone)
    static const int kCount[3] = { 5, 6, 3 };
    wchar_t zip[MAX_PATH], part[MAX_PATH], dir[MAX_PATH];
    CreateDirectory(data, NULL);
    _snwprintf(zip, MAX_PATH, L"%s\\%S.zip", data, name);
    _snwprintf(part, MAX_PATH, L"%s\\%S.zip.part", data, name);
    _snwprintf(dir, MAX_PATH, L"%s\\%S", data, name);
    zip[MAX_PATH - 1] = part[MAX_PATH - 1] = dir[MAX_PATH - 1] = 0;
    InterlockedExchange((LONG*)&s_got, (LONG)SizeOf(part));
    DeleteFile(zip);
    bool ok = MapsFetch(url, part, kChunk) && !s_cancel && MoveFile(part, zip);
    if (ok) {   // (a route, the search let go of the files written over - and wait meanwhile: CE, Windows refuse them)
        OffUseScope use;
        OfflineDrop();
        LayersPause(true);
        ok = ZipExtract(zip, dir, kFiles[kind], kCount[kind]);
        LayersPause(false);
    }
    if (ok)
        DeleteFile(zip);
    return ok;
}

// ---------------------------------------------------------------- the job: one at a time, on its own thread

// The settings' "Карты" screen asks: the catalog (MapsList), a region (MapsGetRegion) - the trunk roads after it when
// the card has none. The regions go where OffWriteDir says (the volume with \OSMapsData already, else the
// removable one with the most room, else the program's folder).
static const char kAssets[] = "https://github.com/TpuPyku/OSMapsCE/releases/download/maps/";
// The catalog first from the maps' own server (the user 2026-11-22: GitHub's storage, some of its addresses, out of
// reach by TLS 1.2 - "the catalog not got"); asked once (through a modem the server's address is closed: no waits)
static const char kServerCatalog[] = "http://osmapsce.duckdns.org/maps/catalog.json";
// ... and before it the bucket in Yandex Object Storage (the user 2026-12-16: reachable with the mobile internet's
// white lists, the server and GitHub not; TLS 1.2, GlobalSign's root - in trust_anchors.inc)
static const char kBucketCatalog[] = "https://storage.yandexcloud.net/osmapsce-maps/maps/catalog.json";
enum { kMaxRegions = 200 };

static MapRegion        s_reg[kMaxRegions];
static int              s_nReg;
static CRITICAL_SECTION s_cs;
static volatile LONG    s_csDone, s_busy;
static volatile LONG    s_busyRegion = -1;   // the region GetThread downloads
static wchar_t          s_text[128];   // what goes on / the last result
static int              s_totalKb;     // the file being downloaded
static char             s_disk[256];   // the catalog's Yandex Disk folder (public link): the regions whole; "" none
static char             s_files[256];  // the catalog's maps' own server, its folder ("http://.../maps/"; the user
                                       // 2026-11-09: the disk's upload limit ran out) - before the disk; "" none
static char             s_trunkDate[16];   // the catalog's trunk roads' build in the overview's pack ("" not told: an old
                                           // catalog, its pack holds no graph)
static int              s_ovKb;        // ... its overview's size
static int              s_ovDiskKb;    // ... its copy on the disk (0 none)
static volatile LONG    s_busySrc;     // MAPS_SRC_* of the region downloaded
static bool             s_ovFiles;     // ... on the own server (else the disk's)

static void Lock()
{
    if (!InterlockedExchange((LONG*)&s_csDone, 1))
        InitializeCriticalSection(&s_cs);
    EnterCriticalSection(&s_cs);
}

static void Say(const wchar_t* fmt, const char* utf8)   // the job's line (a region's title in it)
{
    wchar_t w[96];
    if (!MultiByteToWideChar(CP_UTF8, 0, utf8 ? utf8 : "", -1, w, 96))
        w[0] = 0;
    w[95] = 0;
    Lock();
    _snwprintf(s_text, 128, fmt, w);
    s_text[127] = 0;
    LeaveCriticalSection(&s_cs);
}

static bool Exists(const wchar_t* path, void*)   // OffRegion's test: the file is there
{
    return GetFileAttributes(path) != 0xFFFFFFFF;
}

int MapsOrder(const void* a, const void* b)   // (UTF-8's bytes: the Cyrillic alphabet's order, ё aside)
{
    const MapRegion* x = (const MapRegion*)a;
    const MapRegion* y = (const MapRegion*)b;
    if (x->foreign != y->foreign)   // (the user 2026-11-12: outside the former USSR - at the list's end)
        return x->foreign ? 1 : -1;
    return strcmp(x->title, y->title);
}

bool MapsDiskOld(const MapRegion& r)   // (the dates "YYYY-MM-DD": compared as text)
{
    return r.diskDate[0] && r.date[0] && strcmp(r.diskDate, r.date) < 0;
}

// The catalog's overview entry: its pack's size on the server and on the disk, there on the server, its build's date
struct Overview { int kb, diskKb; bool files; char date[16]; };

static void OverviewOf(const char* body, Overview* o)
{
    const char* ov = JKey(body, "overview");
    o->kb = (int)(JNum(JKey(ov, "size"), 0) / 1024);
    o->diskKb = (int)(JNum(JKey(JKey(ov, "disk"), "size"), 0) / 1024);
    o->files = JTrue(JKey(ov, "files"));
    Copy(o->date, sizeof(o->date), JKey(ov, "date"));
}

// The catalog: the bucket, then our server (each once: no waits), then GitHub with its waits
static bool CatalogGet(unsigned char** body, int* len, int* status, int* err)
{
    char url[256];
    _snprintf(url, sizeof(url), "%scatalog.json", kAssets);
    static const char* const kFirst[] = { kBucketCatalog, kServerCatalog };
    for (int i = 0; i < 3; i++) {
        free(*body);
        *body = NULL;
        *err = i < 2 ? GetUrl(kFirst[i], NULL, body, len, status) : GetAgain(url, body, len, status);
        if (*err == NET_OK && *status == 200 && *body)
            return true;
    }
    return false;
}

static DWORD WINAPI ListThread(LPVOID)
{
    unsigned char* body = NULL;
    int len = 0, status = 0, err = NET_OK;
    bool ok = CatalogGet(&body, &len, &status, &err);
    static MapRegion got[kMaxRegions];
    int n = ok ? MapsCatalog((const char*)body, got, kMaxRegions) : 0;
    char disk[256] = "", files[256] = "";
    Overview ov = { 0, 0, false, "" };
    if (n) {
        Copy(disk, sizeof(disk), JKey((const char*)body, "disk"));
        Copy(files, sizeof(files), JKey((const char*)body, "files"));
        OverviewOf((const char*)body, &ov);
    }
    free(body);
    qsort(got, n, sizeof(MapRegion), MapsOrder);
    MapsHave(got, n);
    Lock();
    memcpy(s_reg, got, n * sizeof(MapRegion));
    s_nReg = n;
    strcpy(s_disk, disk);
    strcpy(s_files, files);
    s_ovKb = ov.kb;
    s_ovFiles = ov.files;
    s_ovDiskKb = ov.diskKb;
    strcpy(s_trunkDate, ov.date);
    _snwprintf(s_text, 128, n ? Tr(L"Областей: %d") : Tr(L"Каталог не получен (нет связи с GitHub?)"), n);
    LeaveCriticalSection(&s_cs);
    Log("maps: catalog %d regions (HTTP %d, error %d)", n, status, err);
    InterlockedExchange((LONG*)&s_busy, 0);
    return 0;
}

// The trunk roads on a card, of the catalog's build (the user 2026-10-30: an old graph took the toll road; none told:
// as they are)
static bool TrunkCurrent()
{
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    char date[16] = "";
    if (!OffRegion(L"trunk.grf", Exists, NULL, dir))
        return false;
    _snwprintf(path, MAX_PATH, L"%s\\region.txt", dir);
    path[MAX_PATH - 1] = 0;
    return RegionDate(path, date, sizeof(date)) && !strcmp(date, s_trunkDate);
}

// A public file of the catalog's Yandex Disk folder: its download link, asked of the disk's API (no token); false -
// none (no link)
static bool DiskHref(const char* name, char* href, int cap)
{
    char key[512], path[96], file[128], url[1024];
    UrlEncode(s_disk, key, sizeof(key));
    _snprintf(file, sizeof(file), "/%s", name);
    file[sizeof(file) - 1] = 0;
    UrlEncode(file, path, sizeof(path));
    _snprintf(url, sizeof(url), "https://cloud-api.yandex.net/v1/disk/public/resources/download?public_key=%s&path=%s",
              key, path);
    url[sizeof(url) - 1] = 0;
    unsigned char* body = NULL;
    int len = 0, status = 0;
    bool ok = GetAgain(url, &body, &len, &status) == NET_OK && status == 200 && body;
    href[0] = 0;
    if (ok)
        JStr(JKey((const char*)body, "href"), href, cap);
    free(body);
    return href[0] != 0;
}

// An archive whole there: on the maps' own server (files: its entry says so) or on the disk
static bool WholeThere(bool files)
{
    return (files && s_files[0]) || s_disk[0];
}

// An archive whole: its link on the maps' own server (straight) when put there, else on the disk (asked of its API);
// false - none
static bool WholeHref(const char* name, bool files, char* href, int cap)
{
    if (!files || !s_files[0])
        return s_disk[0] && DiskHref(name, href, cap);
    _snprintf(href, cap, "%s%s", s_files, name);
    href[cap - 1] = 0;
    return true;
}

// The region: whole from the server or the disk when the catalog has it there (the user 2026-10-30: GitHub's
// downloads slow), else its graph and search from the release; src disk (the user 2026-11-12: the server out of
// reach through a modem) - the disk's copy
static bool GetRegion(const MapRegion& r, const wchar_t* data, int src)
{
    char url[2048];
    if (src == MAPS_SRC_DISK) {
        s_totalKb = r.diskKb;
        return s_disk[0] && r.diskKb && DiskHref(r.zip, url, sizeof(url)) && MapsInstall(url, data, r.name, MAPS_FULL);
    }
    if (WholeThere(r.files) && r.fullKb) {
        s_totalKb = r.fullKb;
        return WholeHref(r.zip, r.files, url, sizeof(url)) && MapsInstall(url, data, r.name, MAPS_FULL);
    }
    _snprintf(url, sizeof(url), "%s%s", kAssets, r.zip);
    return MapsInstall(url, data, r.name, MAPS_GRAPH);
}

// After a region: the overview's pack - its map and the trunk roads, one archive on the disk (GitHub, where the trunk roads
// were, is blocked on the unit): when its map is missing or its graph is another build. None where the region went.
// The overview's pack in that source (from where the region came: the disk's copy, if it has one)
static bool OverviewThere(int src)
{
    return src == MAPS_SRC_DISK ? s_disk[0] && s_ovDiskKb : WholeThere(s_ovFiles) && s_ovKb;
}

static bool OverviewHref(int src, char* url, int cap)
{
    return src == MAPS_SRC_DISK ? DiskHref("overview.zip", url, cap) : WholeHref("overview.zip", s_ovFiles, url, cap);
}

static void DropOldTrunk(const wchar_t* data);

static void GetExtras(const wchar_t* data, int src)
{
    wchar_t ov[MAX_PATH];
    char url[2048];
    _snwprintf(ov, MAX_PATH, L"%s\\overview\\overview.vtp", data);
    ov[MAX_PATH - 1] = 0;
    if (!OverviewThere(src) || !s_trunkDate[0] || s_cancel || (Exists(ov, NULL) && TrunkCurrent()))
        return;
    Say(Tr(L"Обзорная карта и магистрали…"), NULL);
    s_totalKb = src == MAPS_SRC_DISK ? s_ovDiskKb : s_ovKb;
    if (OverviewHref(src, url, sizeof(url)) && MapsInstall(url, data, "overview", MAPS_OVERVIEW))
        DropOldTrunk(data);
}

// A card from before: the trunk roads' own folder goes (the first trunk.grf found is the one taken)
static void DropOldTrunk(const wchar_t* data)
{
    wchar_t old[MAX_PATH];
    _snwprintf(old, MAX_PATH, L"%s\\trunk\\trunk.grf", data);
    old[MAX_PATH - 1] = 0;
    DeleteFile(old);
    _snwprintf(old, MAX_PATH, L"%s\\trunk\\region.txt", data);
    old[MAX_PATH - 1] = 0;
    DeleteFile(old);
    _snwprintf(old, MAX_PATH, L"%s\\trunk", data);
    old[MAX_PATH - 1] = 0;
    RemoveDirectory(old);
}

static int s_queue[kMaxRegions], s_queueN;   // the regions GetThread downloads in turn (MapsGetRegions)

// One region of the queue: downloaded, the catalog's states anew, told
static bool GetQueued(int i, const wchar_t* data, int src)
{
    MapRegion r;
    Lock();
    r = s_reg[i];
    s_totalKb = r.sizeKb;
    LeaveCriticalSection(&s_cs);
    InterlockedExchange((LONG*)&s_busyRegion, i);
    InterlockedExchange((LONG*)&s_got, 0);
    Say(L"«%s»…", r.title);
    bool ok = GetRegion(r, data, src);
    Lock();
    MapsHave(s_reg, s_nReg);
    LeaveCriticalSection(&s_cs);
    Say(ok ? Tr(L"«%s» записана") : s_cancel ? Tr(L"«%s»: загрузка остановлена") :
             Tr(L"«%s» не скачана: нет связи или нет места"), r.title);
    Log("maps: %s %s", r.name, ok ? "downloaded" : s_cancel ? "cancelled" : "failed");
    return ok;
}

static DWORD WINAPI GetThread(LPVOID p)
{
    int src = (int)p;
    wchar_t data[MAX_PATH];
    if (s_get == RealGet)
        OffWriteDir(data);
    else
        PathInDir(data, L"OSMapsData");   // (the tests' made-up server: never onto a disk of the PC's)
    bool any = false;
    for (int q = 0; q < s_queueN && !s_cancel; q++)
        any = GetQueued(s_queue[q], data, src) || any;
    if (any)   // (the overview's pack once, after them)
        GetExtras(data, src);
    InterlockedExchange((LONG*)&s_busyRegion, -1);
    InterlockedExchange((LONG*)&s_busy, 0);
    return 0;
}

static bool Start(LPTHREAD_START_ROUTINE fn, LPVOID arg)
{
    if (InterlockedExchange((LONG*)&s_busy, 1))
        return false;
    InterlockedExchange((LONG*)&s_cancel, 0);
    HANDLE t = CreateThread(NULL, 0, fn, arg, 0, NULL);
    if (!t) {
        InterlockedExchange((LONG*)&s_busy, 0);
        return false;
    }
    CloseHandle(t);
    return true;
}

bool MapsList()   // the catalog, on its thread; false - busy
{
    Say(Tr(L"Каталог областей…"), NULL);
    return Start(ListThread, NULL);
}

bool MapsGetRegion(int i)   // region i of the catalog, on its thread; false - none, busy
{
    return MapsGetRegionFrom(i, MAPS_SRC_SERVER);
}

bool MapsGetRegions(const int* list, int n, int src)
{
    Lock();
    bool there = n > 0 && n <= kMaxRegions;
    for (int k = 0; k < n && there; k++)
        there = list[k] >= 0 && list[k] < s_nReg;
    LeaveCriticalSection(&s_cs);
    if (!there || s_busy)
        return false;
    memcpy(s_queue, list, n * sizeof(int));
    s_queueN = n;
    InterlockedExchange((LONG*)&s_busyRegion, list[0]);   // (before the thread: it may be done at once)
    InterlockedExchange((LONG*)&s_busySrc, src);
    if (!Start(GetThread, (LPVOID)(src == MAPS_SRC_DISK ? MAPS_SRC_DISK : MAPS_SRC_SERVER))) {
        InterlockedExchange((LONG*)&s_busyRegion, -1);
        return false;
    }
    return true;
}

int MapsBusySource()
{
    return s_busySrc;
}

bool MapsGetRegionFrom(int i, int src)
{
    return MapsGetRegions(&i, 1, src);
}

int MapsBusyRegion()
{
    return s_busyRegion;
}

void MapsCancel()
{
    InterlockedExchange((LONG*)&s_cancel, 1);
}

int MapsCount()
{
    return s_nReg;
}

bool MapsAt(int i, MapRegion* out)
{
    Lock();
    bool ok = i >= 0 && i < s_nReg;
    if (ok)
        *out = s_reg[i];
    LeaveCriticalSection(&s_cs);
    return ok;
}

// MAPS_BUSY / MAPS_IDLE, its line, the file's KB so far and in all
int MapsJob(wchar_t* text, int cap, int* gotKb, int* totalKb)
{
    Lock();
    wcsncpy(text, s_text, cap - 1);
    text[cap - 1] = 0;
    *totalKb = s_totalKb;
    LeaveCriticalSection(&s_cs);
    *gotKb = (int)(s_got / 1024);
    return s_busy ? MAPS_BUSY : MAPS_IDLE;
}
