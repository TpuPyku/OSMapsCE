// track.h - a trip's track (VestaTrip, the user 2026-12-07: "where I drove"): its points from VestaTrip's year file
// track_YYYY.csv - UTF-8, ';' between the fields, a decimal comma, a line a point:
// "id;время;широта;долгота;скорость_кмч", the rows of many trips mixed. The file is read a piece at a time (a year's
// file may be big), only the rows of the trip asked for kept; the view fitted to the points.
#ifndef TRACK_H
#define TRACK_H

#include <windows.h>

enum { kTrackMax = 2000, kTrackLine = 256 };   // the points kept (more: the last one is still the trip's end); a line

// A row of the trip id: its point (true); another trip's, the header, a bad row - false
bool TrackRow(const char* line, const char* id, double* lon, double* lat);

// The reader: pieces of the file in, the trip's points (lon, lat pairs) into ll
struct TrackScan {
    const char* id;
    double*     ll;
    int         cap, n;
    char        line[kTrackLine];
    int         len;   // -1: a line too long, left out till its end
};
void TrackScanInit(TrackScan* s, const char* id, double* ll, int cap);
void TrackFeed(TrackScan* s, const char* buf, int n);
void TrackScanEnd(TrackScan* s);   // the last line, if it has no end

// The trip's points from the file: their count; -1: no file
int TrackLoad(const wchar_t* path, const char* id, double* ll, int cap);

// The view on the points: the closest zoom (zMin..zMax) their box fits w x h px at, its centre; -1: no points
int TrackFit(const double* ll, int n, double w, double h, int zMin, int zMax, double* lon, double* lat);

#endif
