// The pictures (image.cpp, readfile.cpp) from a damaged card: a broken tile costs no more memory than a sound one
// (the tester 2026-11-29: a broken raster cache hung the program), it is dropped from the cache, the rest decodes.
#include <winsock2.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static size_t s_big;   // the biggest allocation the decoder asked for
static void* CountMalloc(size_t n)
{
    s_big = n > s_big ? n : s_big;
    return malloc(n);
}
static void* CountRealloc(void* p, size_t n)
{
    s_big = n > s_big ? n : s_big;
    return realloc(p, n);
}
#define STBI_MALLOC  CountMalloc
#define STBI_REALLOC CountRealloc
#define STBI_FREE    free
#include "image.cpp"

void Log(const char* f, ...) { if (getenv("TLOG")) { va_list a; va_start(a, f); vprintf(f, a); va_end(a); printf("\n"); } }
static int s_savedNew = -1, s_savedOld = -1;
void CacheCountSaved(int newBytes, int oldBytes)
{
    s_savedNew = newBytes;
    s_savedOld = oldBytes;
}

static int s_checks, s_failed;

static void Check(bool ok, const char* what)
{
    s_checks++;
    if (!ok) {
        s_failed++;
        printf("FAIL: %s\n", what);
    }
}

static unsigned char s_png[4 << 20];

static void Be32(unsigned char* p, unsigned v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

// A w x h PNG (chans 3: RGB, 4: RGBA) of a grey gradient in s_png, its deflate in stored blocks; returns its length.
// The IDAT chunk starts at 33.
static int Png(int w, int h, int chans)
{
    static const unsigned char sig[8] = { 137, 'P', 'N', 'G', 13, 10, 26, 10 };
    memcpy(s_png, sig, 8);
    Be32(s_png + 8, 13);
    memcpy(s_png + 12, "IHDR", 4);
    Be32(s_png + 16, w);
    Be32(s_png + 20, h);
    unsigned char ihdr[5] = { 8, (unsigned char)(chans == 4 ? 6 : 2), 0, 0, 0 };
    memcpy(s_png + 24, ihdr, 5);
    int raw = h * (1 + w * chans), pos = 43;   // past IDAT's length, its type, the zlib header
    s_png[41] = 0x78;
    s_png[42] = 0x01;
    unsigned a = 1, b = 0;
    for (int done = 0; done < raw;) {
        int n = raw - done < 65535 ? raw - done : 65535;
        s_png[pos] = (unsigned char)(done + n == raw);
        s_png[pos + 1] = (unsigned char)n;
        s_png[pos + 2] = (unsigned char)(n >> 8);
        s_png[pos + 3] = (unsigned char)~n;
        s_png[pos + 4] = (unsigned char)(~n >> 8);
        pos += 5;
        for (int i = 0; i < n; i++, done++) {
            int x = done % (1 + w * chans);
            unsigned char v = (unsigned char)(x ? x * 7 : 0);   // (0: the row's filter, none)
            if (chans == 4 && x && x % 4 == 0 && ((x - 1) / 4 / 37 + done / (1 + w * chans)) % 3 == 1)
                v = 0;   // the overlay's alpha: see-through stripes, shifted row by row
            s_png[pos++] = v;
            a = (a + v) % 65521;
            b = (b + a) % 65521;
        }
    }
    Be32(s_png + pos, b << 16 | a);
    pos += 4;
    Be32(s_png + 33, pos - 41);
    memcpy(s_png + 37, "IDAT", 4);
    pos += 4;   // (its CRC: not checked)
    Be32(s_png + pos, 0);
    memcpy(s_png + pos + 4, "IEND", 4);
    return pos + 12;
}

static bool Decodes(int len, int* w = NULL)
{
    Image im = { 0 };
    s_big = 0;
    bool ok = ImageFromMemory(s_png, len, &im);
    if (w)
        *w = im.w;
    ImageFree(&im);
    return ok;
}

// The decoded tile's pixels: the grey gradient's (the top row is the DIB's last; byte x of a row: x * 7)
static bool PixelsRight(int len)
{
    Image im = { 0 };
    if (!ImageFromMemory(s_png, len, &im))
        return false;
    DIBSECTION ds;
    GetObject(im.bmp, sizeof(ds), &ds);
    const unsigned short* top = (const unsigned short*)ds.dsBm.bmBits + (im.h - 1) * (ds.dsBm.bmWidthBytes / 2);
    bool right = true;
    for (int x = 0; x < im.w; x++) {
        int b = 1 + x * 3;
        right = right && top[x] == RGB565(b * 7 & 255, (b + 1) * 7 & 255, (b + 2) * 7 & 255);
    }
    ImageFree(&im);
    return right;
}

static unsigned char s_back[600 * 450 * 4];

// The overlay drawn back into RGBA in s_back (runs: u16 skip, u16 count, then the pixels), the see-through zeroed;
// false: its runs not right - each row's within its width, ending where the next row starts (the block's end)
static bool Unpack(const Overlay* ov)
{
    memset(s_back, 0, sizeof(s_back));
    bool fits = true;
    for (int y = 0; y < ov->h; y++) {
        const unsigned char* p = (const unsigned char*)ov + ov->rowOfs[y];
        int runs = *(const unsigned short*)p, x = 0;
        p += 4;
        for (int r = 0; r < runs && fits; r++) {
            const unsigned short* run = (const unsigned short*)p;
            x += run[0];
            fits = run[1] > 0 && x + run[1] <= ov->w;
            if (fits)
                memcpy(s_back + (y * ov->w + x) * 4, p + 4, run[1] * 4);
            x += run[1];
            p += 4 + run[1] * 4;
        }
        unsigned end = y + 1 < ov->h ? ov->rowOfs[y + 1] : (unsigned)ov->bytes;
        fits = fits && p == (const unsigned char*)ov + end;
    }
    return fits;
}

// The overlay drawn back equals the picture with its see-through pixels zeroed
static bool SameAsPicture(const Overlay* ov, int len)
{
    int w, h, comp;
    unsigned char* px = stbi_load_from_memory(s_png, len, &w, &h, &comp, 4);
    if (!Unpack(ov)) {
        stbi_image_free(px);
        return false;
    }
    for (int i = 0; i < w * h; i++)
        if (!px[i * 4 + 3])
            memset(px + i * 4, 0, 4);
    bool same = !memcmp(s_back, px, w * h * 4);
    stbi_image_free(px);
    return same;
}

static void TestSound()
{
    int w;
    Check(Decodes(Png(256, 256, 3), &w) && w == 256, "a sound 256x256 tile decodes");
    Check(PixelsRight(Png(256, 256, 3)), "its pixels as drawn (RGB565)");
    Check(Decodes(Png(800, 480, 3), &w) && w == 800, "the background, 800x480, decodes");
    Check(Decodes(Png(1024, 1, 3)), "1024 points wide: decodes (the biggest side let in)");
    Check(!Decodes(Png(1025, 1, 3)), "1025 points wide: refused");
    int n = Png(600, 450, 4);
    Overlay* ov = OverlayFromMemory(s_png, n);
    Check(ov && ov->w == 600 && ov->h == 450, "a traffic overlay, 600x450 RGBA, decodes");
    Check(ov && SameAsPicture(ov, n), "the overlay's runs give back the picture, the see-through left out");
    Check(ov && ov->bytes < 600 * 450 * 4 * 3 / 4, "the see-through pixels not stored");
    free(ov);
}

// The picture's pixel at x.f of row y (f of 256) mixed with the next, weighed by their alpha: its channel c (3: alpha)
static double Between(const unsigned char* px, int w, int y, int x, int f, int c)
{
    const unsigned char* a = px + (y * w + x) * 4, *b = a + 4;
    double wa = (256 - f) / 256.0, wb = f / 256.0, al = a[3] * wa + b[3] * wb;
    if (c == 3)
        return al;
    return al > 0 ? (a[c] * a[3] * wa + b[c] * b[3] * wb) / al : 0;
}

// A button's picture for the unit (asp): 0.904 as wide, as tall; each new pixel the two under its middle mixed by
// their alpha (a see-through one's colour weighs nothing: no dark edges), the see-through ones not stored
static void TestNarrowSign()
{
    int n = Png(600, 450, 4);
    Overlay* ov = OverlayFromMemory(s_png, n, true);
    Check(ov && ov->w == 542 && ov->h == 450, "a sign narrowed: 600 -> 542 wide (0.904), as tall");
    if (!ov || !Unpack(ov)) {
        Check(false, "a sign narrowed: its runs right");
        free(ov);
        return;
    }
    int w, h, comp, bad = 0, clear = 0;
    unsigned char* px = stbi_load_from_memory(s_png, n, &w, &h, &comp, 4);
    for (int y = 0; y < h; y += 7)
        for (int x = 0; x < ov->w; x++) {
            int pos = (2 * x + 1) * w * 128 / ov->w - 128;   // (the middle in the old row, in 1/256)
            const unsigned char* got = s_back + (y * ov->w + x) * 4;
            double al = Between(px, w, y, pos >> 8, pos & 255, 3);
            bad += fabs(got[3] - al) > 2;
            for (int c = 0; c < 3 && al >= 8; c++)
                bad += fabs(got[c] - Between(px, w, y, pos >> 8, pos & 255, c)) > 0.5 + 1.5 * 255 / al;   // (1.5 steps of 8 bits times alpha)
            clear += al < 1 && got[3] == 0;
        }
    Check(!bad, "a sign narrowed: each pixel the two under it, mixed by their alpha");
    Check(clear > 1000, "a sign narrowed: its see-through stripes still see-through");
    stbi_image_free(px);
    free(ov);
    ov = OverlayFromMemory(s_png, Png(1, 3, 4), true);
    Check(ov && ov->w == 1 && ov->h == 3, "a sign 1 px wide: stays 1");
    free(ov);
}

static void TestBroken()
{
    int n = Png(256, 256, 3);
    Be32(s_png + 16, 16384);   // a sector's damage in the header: the tile says 16384 x 16384
    Be32(s_png + 20, 16384);
    Check(!Decodes(n) && s_big < (1 << 20), "a header saying 16384x16384: refused, no big memory asked for");
    n = Png(256, 256, 3);
    Be32(s_png + 33, 0x3FFFFFFF);   // IDAT's length a gigabyte
    Check(!Decodes(n) && s_big < (1 << 20), "an IDAT said to be 1 GB: refused, no big memory asked for");
    n = Png(256, 256, 3);
    Be32(s_png + 33, n - 57 + 1);   // one byte more than the file holds
    Check(!Decodes(n), "an IDAT one byte longer than the file: refused");
    n = Png(256, 256, 3);
    Be32(s_png + 8, n);   // the header chunk past the end
    Check(!Decodes(n) && s_big < (1 << 20), "a header chunk past the end: refused");
    n = Png(600, 450, 4);
    Be32(s_png + 33, 0x3FFFFFFF);
    s_big = 0;
    Check(!OverlayFromMemory(s_png, n) && s_big < (1 << 20), "a broken overlay: refused, no big memory asked for");
    memset(s_png, 0xFF, 64);
    Check(!Decodes(64), "not a picture: refused");
    Check(!Decodes(Png(256, 256, 3) / 2), "cut in half: refused");
}

static void TestPngFits()   // the check at the door, its edges
{
    int n = Png(4, 4, 3);
    Check(PngFits(s_png, n), "fits: a sound PNG");
    Be32(s_png + 33, n - 57 + 1);
    Check(!PngFits(s_png, n), "fits: IDAT one byte past the end - no");
    n = Png(4, 4, 3);
    Check(!PngFits(s_png, n - 12), "fits: no IEND (cut after the data) - no");
    Check(!PngFits(s_png, n - 1), "fits: IEND cut by a byte - no");
    Be32(s_png + n - 12, 1);
    Check(!PngFits(s_png, n), "fits: IEND a byte longer than the file - no");
    Be32(s_png + n - 12, 0x80000000);
    Check(!PngFits(s_png, n), "fits: IEND said to be 2 GB long - no");
    Check(!PngFits(s_png, 8), "fits: the signature alone - no");
    static const unsigned char jpeg[16] = { 0xFF, 0xD8, 0xFF, 0xE0 };
    Check(PngFits(jpeg, 16) && PngFits(jpeg, 4), "fits: not a PNG (a JPEG) - left to the decoder");
}

static void Write(const wchar_t* path, int len)
{
    HANDLE h = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    DWORD w;
    WriteFile(h, s_png, len, &w, NULL);
    CloseHandle(h);
}

static bool Exists(const wchar_t* path)
{
    return GetFileAttributes(path) != 0xFFFFFFFF;
}

static void TestTileFile()
{
    const wchar_t* tile = L"obj\\image\\t.img";
    Image im = { 0 };
    int n = Png(256, 256, 3);
    Write(tile, n);
    s_savedNew = s_savedOld = -1;
    Check(TileFromFile(tile, &im) && im.w == 256 && Exists(tile) && s_savedOld == -1, "a sound tile: read, kept");
    ImageFree(&im);
    Write(tile, n / 2);
    Check(!TileFromFile(tile, &im) && !Exists(tile), "a broken tile: deleted (downloaded again)");
    Check(s_savedNew == 0 && s_savedOld == n / 2, "a broken tile deleted: the cache's size down by it");
    s_savedNew = s_savedOld = -1;
    Check(!TileFromFile(tile, &im) && s_savedOld == -1, "no tile: nothing deleted, the size as it was");
    const wchar_t* bg = L"obj\\image\\bg.png";
    Write(bg, n / 2);
    Check(!ImageFromFile(bg, &im) && Exists(bg), "a broken picture of the program's own: not deleted");
    DeleteFile(bg);
}

static void TestBigFile()   // a damaged card's file system: a tile's size said to be huge
{
    const wchar_t* path = L"obj\\image\\big.bin";
    HANDLE h = CreateFile(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    SetFilePointer(h, 8 << 20, NULL, FILE_BEGIN);
    SetEndOfFile(h);
    CloseHandle(h);
    unsigned char* d = NULL;
    int len = 0;
    Check(ReadWholeFile(path, &d, &len) && len == 8 << 20, "8 MB: read (the biggest let in)");
    Check(d && !d[len], "read: a zero after the data (the ini's parser stops there)");
    free(d);
    h = CreateFile(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    SetFilePointer(h, (8 << 20) + 1, NULL, FILE_BEGIN);
    SetEndOfFile(h);
    CloseHandle(h);
    Check(!ReadWholeFile(path, &d, &len), "8 MB and a byte: not read");
    Check(!ReadWholeFile(L"obj\\image\\none.bin", &d, &len), "no file: not read");
    DeleteFile(path);
}

int main()
{
    CreateDirectory(L"obj", NULL);
    CreateDirectory(L"obj\\image", NULL);
    TestSound();
    TestNarrowSign();
    TestBroken();
    TestPngFits();
    TestTileFile();
    TestBigFile();
    printf("test_image: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed;
}
