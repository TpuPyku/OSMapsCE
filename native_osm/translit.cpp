// translit.cpp - a name in Russian letters (translit.h); the table from offline/translit.py (translit.inc)
#include <windows.h>
#include <string.h>
#include "translit.h"

struct TrRule { const wchar_t* src; const wchar_t* dst; int start; };

// By the first letter, the longest first: the first one matching at a place wins
static const TrRule s_rules[] = {
#include "translit.inc"
};
enum { kRules = sizeof(s_rules) / sizeof(s_rules[0]) };

// The few letters whose small form is not by a range
static int FoldSpecial(int c)
{
    static const int kPairs[][2] = { { 0x130, 'i' }, { 0x178, 0xFF }, { 0x386, 0x3AC }, { 0x388, 0x3AD },
        { 0x389, 0x3AE }, { 0x38A, 0x3AF }, { 0x38C, 0x3CC }, { 0x38E, 0x3CD }, { 0x38F, 0x3CE }, { 0, 0 } };
    for (int i = 0; kPairs[i][0]; i++)
        if (kPairs[i][0] == c)
            return kPairs[i][1];
    return 0;
}

static bool In(int c, int lo, int hi) { return c >= lo && c <= hi; }

// Capitals 0x20 before their small letters: Latin, Latin-1, Greek, Russian
static bool Plus20(int c)
{
    return In(c, 0x41, 0x5A) || (In(c, 0xC0, 0xDE) && c != 0xD7) || (In(c, 0x391, 0x3AB) && c != 0x3A2) ||
           In(c, 0x410, 0x42F);
}

// Latin Extended-A, B: capitals the even ones, or the odd ones, each before its small letter
static int FoldPair(int c)
{
    if (In(c, 0x100, 0x137) || In(c, 0x14A, 0x177) || In(c, 0x218, 0x21B))
        return c | 1;
    if (In(c, 0x139, 0x148) || In(c, 0x179, 0x17E))
        return c + (c & 1);
    return 0;
}

int TrFold(int c)
{
    int f = FoldSpecial(c);
    if (!f)
        f = Plus20(c) ? c + 0x20 : FoldPair(c);
    if (!f && In(c, 0x531, 0x556))
        f = c + 0x30;
    if (!f && In(c, 0x1C90, 0x1CBA))   // (Georgian Mtavruli)
        f = c - 0x1C90 + 0x10D0;
    if (!f && In(c, 0x400, 0x40F))
        f = c + 0x50;
    return f ? f : c;
}

// The first rule for the letter c (folded): its index, kRules none
static int Block(int c)
{
    int lo = 0, hi = kRules;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (s_rules[mid].src[0] < c)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < kRules && s_rules[lo].src[0] == c ? lo : kRules;
}

static bool Cyrillic(int c) { return In(c, 0x400, 0x52F); }
static bool Georgian(int c) { return In(c, 0x10D0, 0x10FF) || In(c, 0x1C90, 0x1CBF); }
static bool Letter(int c) { return Block(TrFold(c)) < kRules || Cyrillic(c); }

// The rule matching s at its start (start: at a word's start), NULL none
static const TrRule* Match(const wchar_t* s, bool start)
{
    for (int r = Block(TrFold(*s)); r < kRules && s_rules[r].src[0] == TrFold(*s); r++) {
        const wchar_t* p = s_rules[r].src;
        int k = 0;
        while (p[k] && s[k] && TrFold(s[k]) == p[k])
            k++;
        if (!p[k] && (start || !s_rules[r].start))
            return &s_rules[r];
    }
    return NULL;
}

// A Russian small letter's capital
static wchar_t Upper(wchar_t c)
{
    if (In(c, 0x430, 0x44F))
        return (wchar_t)(c - 0x20);
    return In(c, 0x450, 0x45F) ? (wchar_t)(c - 0x50) : c;
}

int Translit(const wchar_t* s, wchar_t* out, int cap)
{
    int n = 0;
    for (int i = 0; s[i];) {
        bool start = !i || !Letter(s[i - 1]);
        const TrRule* r = Match(s + i, start);
        if (!r) {
            if (n < cap - 1)
                out[n++] = s[i];
            i++;
            continue;
        }
        bool cap1 = TrFold(s[i]) != s[i] || (start && Georgian(s[i]));
        for (const wchar_t* d = r->dst; *d && n < cap - 1; d++)
            out[n++] = d == r->dst && cap1 ? Upper(*d) : *d;
        i += (int)wcslen(r->src);
    }
    out[n] = 0;
    return n;
}

// Every letter of s in a script with a table (or Cyrillic): Latin, Greek, Armenian, Georgian; digits, signs
static bool Translatable(const wchar_t* s)
{
    for (; *s; s++) {
        int c = *s;
        if (c >= 0x250 && !In(c, 0x370, 0x58F) && !In(c, 0x10A0, 0x10FF) && !In(c, 0x1C90, 0x1CBF) &&
            !In(c, 0x2000, 0x206F))
            return false;
    }
    return true;
}

int RuName(const wchar_t* local, const wchar_t* latin, wchar_t* out, int cap)
{
    if (Translatable(local))
        return Translit(local, out, cap);
    if (latin && *latin)
        return Translit(latin, out, cap);
    int n = 0;
    for (; local[n] && n < cap - 1; n++)
        out[n] = local[n];
    out[n] = 0;
    return n;
}
