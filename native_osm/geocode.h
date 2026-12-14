// geocode.h - the places' search and a point's address in the interface's language (the user 2026-12-13: abroad the
// names came local, a Russian search there found nothing). Photon (komoot) knows the languages default, en, de, fr
// only: those ask it in their own (lang=); Russian asks it as before (its names as OSM's: Russian in Russia) and, when
// no Russian name near came, OSM's Nominatim with accept-language=ru (it searches the name:ru names too). The paths
// and the answers here; the requests in route.cpp. Nominatim's hits, when it has some, replace Photon's (far, or
// not Russian: they would only pull the map's view away).
#ifndef GEOCODE_H
#define GEOCODE_H

struct SearchHit { wchar_t name[80], sub[96]; double lon, lat; };

enum { GEO_PHOTON, GEO_NOMINATIM };
enum { kGeoNearM = 50000 };   // a Russian name this near the car (or the map's centre): Nominatim not asked

// The search's path for q (URL-encoded), limit hits, near (lon, lat); lang: LangCode's ("" Russian)
void GeoSearchPath(int svc, const char* q, int limit, double lon, double lat, const char* lang, char* out, int cap);
// The address's path of a point
void GeoReversePath(int svc, double lon, double lat, const char* lang, char* out, int cap);
// The hits of Photon's or Nominatim's GeoJSON answer (both: features, properties; Nominatim's address in its own
// object), at most max; their count
int  GeoParse(const char* body, SearchHit* hits, int max);
// Nominatim to be asked after Photon's n hits: Russian on and none of them a Cyrillic name within kGeoNearM
bool GeoAskNominatim(const char* lang, const SearchHit* hits, int n, double lon, double lat);

// Nominatim's usage policy (operations.osmfoundation.org/policies/nominatim): at most a request a second - the
// download thread waits GeoPaceMs before one (now, the last one's tick, sent: one was); the app's own User-Agent
// (HTTP_USER_AGENT); the same question not asked again - its hits kept (kGeoCache questions, the oldest gives way)
enum { kGeoPaceMs = 1000, kGeoCache = 8, kGeoCacheHits = 7 };
DWORD GeoPaceMs(DWORD now, DWORD last, bool sent);
void  GeoCachePut(const char* path, const SearchHit* hits, int n);
bool  GeoCacheGet(const char* path, SearchHit* hits, int max, int* n);
void  GeoCacheClear();

#endif
