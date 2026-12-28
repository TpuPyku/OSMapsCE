#include "yamaps.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_ASSERT(x) ((void)0)
#define STBI_MAX_DIMENSIONS 1024   // the biggest picture is the background, 800x480: a damaged header asks for no more
#include "stb_image.h"
#include "vaspect.h"

// 16bpp RGB565 bottom-up DIB section: the unit's screen format, so blits need no
// conversion, and a third less memory than 24bpp. Returns the pixels, NULL on failure.
unsigned short* ImageCreate(int w, int h, Image* out)
{
    struct { BITMAPINFOHEADER h; DWORD masks[3]; } bi;
    memset(&bi, 0, sizeof(bi));
    bi.h.biSize = sizeof(BITMAPINFOHEADER);
    bi.h.biWidth = w;
    bi.h.biHeight = h;          // bottom-up
    bi.h.biPlanes = 1;
    bi.h.biBitCount = 16;
    bi.h.biCompression = BI_BITFIELDS;
    bi.masks[0] = 0xF800;
    bi.masks[1] = 0x07E0;
    bi.masks[2] = 0x001F;

    void* bits = NULL;
    HDC screen = GetDC(NULL);
    out->bmp = CreateDIBSection(screen, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, screen);
    if (!out->bmp || !bits) {
        Log("image: CreateDIBSection %dx%d failed (%lu)", w, h, GetLastError());
        ImageFree(out);
        return NULL;
    }
    out->w = w;
    out->h = h;
    return (unsigned short*)bits;
}

// A PNG's chunks all within the data: stb_image takes IDAT's length on trust and asks for its memory first (the
// tester 2026-11-29: a broken raster cache hung the program - a damaged tile asked for up to 822 MB). Not a PNG: true.
static bool PngFits(const unsigned char* d, int len)
{
    static const unsigned char sig[8] = { 137, 'P', 'N', 'G', 13, 10, 26, 10 };
    if (len < 8 || memcmp(d, sig, 8))
        return true;
    for (int pos = 8; pos + 12 <= len;) {
        unsigned n = (unsigned)d[pos] << 24 | d[pos + 1] << 16 | d[pos + 2] << 8 | d[pos + 3];
        if (n > (unsigned)(len - pos - 12))
            return false;
        if (!memcmp(d + pos + 4, "IEND", 4))
            return true;
        pos += 12 + n;
    }
    return false;   // cut short before its end
}

static unsigned char* Decode(const unsigned char* data, int len, int* w, int* h, int chans)
{
    int comp;
    unsigned char* px = PngFits(data, len) ? stbi_load_from_memory(data, len, w, h, &comp, chans) : NULL;
    if (!px)
        Log("image: decode failed (%d bytes): %s", len, PngFits(data, len) ? stbi_failure_reason() : "a chunk past the end");
    return px;
}

// Decodes PNG/JPEG into a 16bpp DIB section (ImageCreate).
bool ImageFromMemory(const unsigned char* data, int len, Image* out)
{
    int w, h;
    unsigned char* rgb = Decode(data, len, &w, &h, 3);
    if (!rgb)
        return false;

    unsigned short* bits = ImageCreate(w, h, out);
    if (!bits) {
        stbi_image_free(rgb);
        return false;
    }

    int stride = ((w * 2 + 3) & ~3) / 2;
    for (int y = 0; y < h; y++) {
        const unsigned char* src = rgb + y * w * 3;
        unsigned short* dst = bits + (h - 1 - y) * stride;
        for (int x = 0; x < w; x++, src += 3)
            dst[x] = RGB565(src[0], src[1], src[2]);
    }
    stbi_image_free(rgb);
    return true;
}

// tile: a cache's tile - one that is there but does not decode (a write cut short, a card's damage) is deleted, to be
// downloaded again (it stayed: tried again each minute, and an ETag's 304 kept it broken for good)
static bool FromFile(const wchar_t* path, Image* out, bool tile)
{
    unsigned char* data = NULL;
    int len = 0;
    bool ok = ReadWholeFile(path, &data, &len) && ImageFromMemory(data, len, out);
    free(data);
    if (!ok && tile && GetFileAttributes(path) != 0xFFFFFFFF && DeleteFile(path)) {
        CacheCountSaved(0, len);
        Log("cache: a broken tile deleted (%d bytes): %S", len, path);
    }
    return ok;
}

bool ImageFromFile(const wchar_t* path, Image* out)
{
    return FromFile(path, out, false);
}

bool TileFromFile(const wchar_t* path, Image* out)
{
    return FromFile(path, out, true);
}

// One overlay row's runs from pos (written there when base is set, else only measured); returns the end
static int OverlayRow(const unsigned char* row, int w, unsigned char* base, int pos)
{
    int countAt = pos, runs = 0;
    pos += 4;   // u16 run count + padding: runs stay 4-byte aligned
    for (int x = 0; x < w; ) {
        int start = x;
        while (x < w && !row[x * 4 + 3])
            x++;
        if (x == w)
            break;
        int from = x;
        while (x < w && row[x * 4 + 3])
            x++;
        if (base) {
            unsigned short* r = (unsigned short*)(base + pos);
            r[0] = (unsigned short)(from - start);
            r[1] = (unsigned short)(x - from);
            memcpy(base + pos + 4, row + from * 4, (x - from) * 4);
        }
        pos += 4 + (x - from) * 4;
        runs++;
    }
    if (base)
        *(unsigned short*)(base + countAt) = (unsigned short)runs;
    return pos;
}

// A picture's pixel, R, G, B, A (in this order: a little-endian long), for vaspect.h's PxAspSqueeze: all four mixed
struct Rgba { unsigned long v; };

static Rgba PxAspMix(Rgba a, Rgba b, int f)
{
    Rgba m = { PxAspMix(a.v, b.v, f) | PxAspMix(a.v >> 24, b.v >> 24, f) << 24 };   // (R, G, B; A)
    return m;
}

// The n pixels' colour times their alpha, or (back) divided by it: a see-through pixel's colour then weighs nothing
// in a mix (no dark edge from its black)
static void Premultiply(unsigned char* p, int n, bool back)
{
    for (int i = 0; i < n; i++, p += 4)
        for (int c = 0; c < 3; c++)
            p[c] = (unsigned char)(back ? (p[3] ? (p[c] * 255 + p[3] / 2) / p[3] : 0) : (p[c] * p[3] + 127) / 255);
}

// A button's picture narrowed for the unit's pixels (aspect.h; asp: on), its rows then packed *w apart
static void Narrow(unsigned char* rgba, int* w, int h, bool asp)
{
    int dw = PxAspX(*w, asp);
    if (dw >= *w)
        return;
    Premultiply(rgba, *w * h, false);
    PxAspSqueeze((Rgba*)rgba, *w, h, dw);
    *w = dw;
    Premultiply(rgba, dw * h, true);
}

// Traffic overlays keep their alpha: they are blended over the base map by hand
// (AlphaBlend is not available on every CE build). Transparent pixels are not stored
// (see Overlay): a Yandex image takes ~1/3 of its 1 MB RGBA size.
Overlay* OverlayFromMemory(const unsigned char* data, int len, bool asp)
{
    int w, h;
    unsigned char* rgba = Decode(data, len, &w, &h, 4);
    if (!rgba)
        return NULL;
    Narrow(rgba, &w, h, asp);
    // pass 0 measures, pass 1 writes
    int head = (sizeof(Overlay) + (h - 1) * sizeof(unsigned int) + 3) & ~3;
    Overlay* ov = NULL;
    for (int pass = 0; pass < 2; pass++) {
        unsigned char* base = (unsigned char*)ov;
        int pos = head;
        for (int y = 0; y < h; y++) {
            if (base)
                ov->rowOfs[y] = pos;
            pos = OverlayRow(rgba + y * w * 4, w, base, pos);
        }
        if (!ov) {
            ov = (Overlay*)malloc(pos);
            if (!ov)
                break;
            ov->w = w;
            ov->h = h;
            ov->bytes = pos;
        }
    }
    stbi_image_free(rgba);
    return ov;
}

void ImageFree(Image* im)
{
    if (im->bmp)
        DeleteObject(im->bmp);
    im->bmp = NULL;
    im->w = im->h = 0;
}

void Rgb565To32(const unsigned short* s, unsigned long* d, int n)
{
    for (int i = 0; i < n; i++) {
        unsigned p = s[i], r = p >> 11, g = p >> 5 & 63, b = p & 31;
        d[i] = (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
    }
}
