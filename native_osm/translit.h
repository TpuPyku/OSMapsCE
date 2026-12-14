// translit.h - a place's name in Russian letters where it has no name:ru (the user 2026-12-13: with the Russian
// interface the map fully Russian, abroad too): Latin, Georgian, Armenian, Greek letters by offline/translit.py's
// table (translit.inc, generated); Cyrillic as it is; any other script - the place's Latin name transliterated.
// The same cases as translit.py: offline/test/translit_cases.txt.
#ifndef TRANSLIT_H
#define TRANSLIT_H

// A letter's small form (by ranges: Latin, Latin-1, Latin Extended-A, Greek, Armenian, Georgian Mtavruli, Cyrillic)
int TrFold(int c);
// s in Russian letters: out (cut to cap, always ended); its length
int Translit(const wchar_t* s, wchar_t* out, int cap);
// The Russian name: local transliterated when its script has a table (or is Cyrillic), else latin (name:latin,
// name:en; NULL or "" none) transliterated, else local as it is
int RuName(const wchar_t* local, const wchar_t* latin, wchar_t* out, int cap);

#endif
