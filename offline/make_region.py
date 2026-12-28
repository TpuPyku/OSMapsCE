"""OSMapsCE's offline data of regions: one command per update.

    python make_region.py samara_oblast [ulyanovsk_oblast ...] [--card E:] [--list]

For each region (openstreetmap.fr's extract name, Russia's regions: --list) it downloads the OSM extract (only when
the server has a newer one), builds route.grf (make_graph.py) and search.idx (make_search.py) into
..\\OSMapsData\\<region>\\ with region.txt (its name, the data's date), and with --card copies the region's folder to
<card>\\OSMapsData\\ (the SD card for the unit: \\SDMemory\\OSMapsData). The extracts and the tools' work: offline\\work.
Repeatable: a run after an interrupted one finishes it; nothing is rebuilt that is up to date.
"""
import datetime
import email.utils
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.parse
import urllib.request

import osmium

import make_graph
import make_layers
import make_search
import make_tiles

HERE = os.path.dirname(os.path.abspath(__file__))
WORK = os.path.join(HERE, 'work')
DATA = os.path.join(HERE, '..', 'OSMapsData')
BASE = 'http://download.openstreetmap.fr/extracts/russia/'
# The disputed lands (the user 2026-10-27: apart, so no one is offended): neutral names, openstreetmap.fr's whole
# extracts (russia/'s crimea_republic, sevastopol are nearly empty, 258 KB and 94 KB; no Donetsk, Luhansk there).
# Sevastopol in Crimea: one region, as a city in its oblast (INSIDE).
UKRAINE_DIR = 'http://download.openstreetmap.fr/extracts/europe/ukraine/'
UKRAINE = UKRAINE_DIR + '%s-latest.osm.pbf'
APART = {'crimea': [UKRAINE % 'crimea', UKRAINE % 'sevastopol'], 'donetsk': UKRAINE % 'donetsk_oblast',
         'luhansk': UKRAINE % 'luhansk_oblast'}
# A city in its oblast's hole (moscow_oblast's extract has holes where Moscow is; the unit routes within one
# region): built with the oblast, no region of its own (the user 2026-10-27: the card's room is short)
INSIDE = {'moscow': 'moscow_oblast'}
# Gone: russia/'s nearly empty copies (APART has them whole); Saint Petersburg - leningrad_oblast's extract has it
# all (its .poly one ring around the city too), a region of its own only doubled it
GONE = ('crimea_republic', 'sevastopol', 'saint_petersburg')
# The CIS (the user 2026-10-29): Ukraine by its oblasts (openstreetmap.fr's folder; its Crimea, Sevastopol, Donetsk,
# Luhansk are APART's; Kyiv a hole in its oblast, as Moscow), the other countries whole - openstreetmap.fr has no
# parts of them, Geofabrik has each (the biggest, Belarus, 335 MB of OSM: as Moscow's oblast)
UKRAINE_APART = ('crimea', 'sevastopol', 'donetsk_oblast', 'luhansk_oblast')
INSIDE_UA = {'kiev': 'kiev_oblast'}
GEOFABRIK = 'https://download.geofabrik.de/%s-latest.osm.pbf'
# The load spread (the user 2026-11-16: Geofabrik refuses some runners, maybe for the volume): what openstreetmap.fr
# has comes from there - Georgia, Armenia, Czechia, Slovakia, Poland's voivodeships; Geofabrik keeps the rest
OSMFR = 'https://download.openstreetmap.fr/extracts/%s-latest.osm.pbf'
COUNTRIES = dict({n: GEOFABRIK % (part + '/' + n) for part, names in (
    ('europe', ('belarus', 'moldova', 'lithuania', 'latvia', 'estonia')),   # (the Baltic ones: the user 2026-11-12)
    ('asia', ('kazakhstan', 'uzbekistan', 'kyrgyzstan', 'tajikistan', 'turkmenistan', 'azerbaijan')))
    for n in names}, georgia=OSMFR % 'asia/georgia', armenia=OSMFR % 'asia/armenia')
# Outside the former USSR (the users 2026-11-07, the user 2026-11-12: "far" - the lists' end, an icon): whole countries,
# Poland by its voivodeships (the user 2026-11-12: ~1.9 GB whole), Germany by its states (Geofabrik's); the German city
# states inside the states round them (FAR_INSIDE, as Moscow)
POLAND = ('dolnoslaskie', 'kujawsko-pomorskie', 'lodzkie', 'lubelskie', 'lubuskie', 'malopolskie', 'mazowieckie',
          'opolskie', 'podkarpackie', 'podlaskie', 'pomorskie', 'slaskie', 'swietokrzyskie', 'warminsko-mazurskie',
          'wielkopolskie', 'zachodniopomorskie')
FAR = dict(slovakia=OSMFR % 'europe/slovakia', czech_republic=OSMFR % 'europe/czech_republic',
    hungary=GEOFABRIK % 'europe/hungary',
    **{n.replace('-', '_'): OSMFR % ('europe/poland/' + n.replace('-', '_')) for n in POLAND},
    **{n.replace('-', '_'): GEOFABRIK % ('europe/germany/' + n) for n in (
        'baden-wuerttemberg', 'bayern', 'berlin', 'brandenburg', 'bremen', 'hamburg', 'hessen',
        'mecklenburg-vorpommern', 'niedersachsen', 'nordrhein-westfalen', 'rheinland-pfalz', 'saarland', 'sachsen',
        'sachsen-anhalt', 'schleswig-holstein', 'thueringen')})
FAR_INSIDE = {'berlin': 'brandenburg', 'bremen': 'niedersachsen', 'hamburg': 'schleswig_holstein'}
for _city in FAR_INSIDE:
    FAR.pop(_city)
UA = {'User-Agent': 'OSMapsCE-make_region (+https://github.com/TpuPyku/OSMapsCE)'}
# Moscow's paid street parking, kept in the repo (make_parklines.py: data.mos.ru, its key not needed here)
PARKING = {'moscow_oblast': os.path.join(HERE, 'data', 'moscow_parking.lay')}


def get(url):   # (tries: below)
    return tries(lambda: urllib.request.urlopen(urllib.request.Request(url, headers=UA), timeout=60).read().decode(), url)


def district_links(html):
    return sorted(set(re.findall(r'href="([a-z_]+_federal_district)/"', html)))


def region_links(html, base):
    """{name: url} of the extracts on a district's page."""
    return {f: base + f + '-latest.osm.pbf' for f in re.findall(r'href="([a-z_]+)-latest\.osm\.pbf"', html)}


def merged(out, inside):   # a city into its oblast's region
    for city, region in inside.items():
        if city in out and region in out:
            out[region] = [out[region], out.pop(city)]


def regions(get=get):
    """{name: url or [urls] (a region of several extracts)} of Russia's regions (the federal districts' folders),
    the disputed lands (APART), Ukraine's oblasts and the CIS countries."""
    out = {}
    for d in district_links(get(BASE)):
        out.update(region_links(get(BASE + d + '/'), BASE + d + '/'))
    for gone in GONE:
        out.pop(gone, None)
    merged(out, INSIDE)
    ua = region_links(get(UKRAINE_DIR) or '', UKRAINE_DIR)
    for gone in UKRAINE_APART:
        ua.pop(gone, None)
    merged(ua, INSIDE_UA)
    out.update(ua)
    out.update(APART)
    out.update(COUNTRIES)
    far = dict(FAR, **{c: GEOFABRIK % ('europe/germany/' + c) for c in FAR_INSIDE})
    merged(far, FAR_INSIDE)
    out.update(far)
    return out


# A source not reached: tried again after a pause growing 1, 2, 4 min, then 5 min each - about 27 minutes in all
# (2026-11-16: Geofabrik refused some runners; 2026-11-30: four runners did not reach it for the old 4 minutes)
kTries, kPause, kPauseMax = int(os.environ.get('MAPS_TRIES', 8)), 60, 300   # (the workflow's first pass: fewer)


def pause(n):
    """The wait before try n + 2 (n: the tries failed so far, less one)."""
    return min(kPause << n, kPauseMax)


_getaddrinfo = socket.getaddrinfo


def getaddrinfo_v4_first(*args, **kwargs):
    """socket.getaddrinfo with the IPv4 addresses first (2026-11-30: "Network is unreachable" - a runner with no IPv6
    route given the source's IPv6 address first); the IPv6 ones kept after them."""
    found = _getaddrinfo(*args, **kwargs)
    return [a for a in found if a[0] == socket.AF_INET] + [a for a in found if a[0] != socket.AF_INET]


socket.getaddrinfo = getaddrinfo_v4_first   # (this process's downloads: urllib's connections ask it)


kDatedDays = 7   # Geofabrik's dated extracts tried when its "latest" is missing


def dated_urls(url, today):
    """Geofabrik's dated extracts of a "latest" one, newest first (its region's folder: <dir>/<name>/<name>-YYMMDD;
    2026-11-23 its "latest" led to a dated file not there yet - 404 for hours); other sources: none."""
    if 'download.geofabrik.de/' not in url or not url.endswith('-latest.osm.pbf'):
        return []
    head, name = url[:-len('-latest.osm.pbf')].rsplit('/', 1)
    days = [today - datetime.timedelta(days=d) for d in range(kDatedDays)]
    return ['%s/%s/%s-%s.osm.pbf' % (head, name, name, d.strftime('%y%m%d')) for d in days]


def fetch(url, path):
    """fetch_tries; Geofabrik's "latest" missing (404) - its dated extracts of the last days, newest first. (No
    mirror when Geofabrik is not reached: openstreetmap.fr has none of its 28 extracts taken here, checked 2026-12-07.)"""
    try:
        return fetch_tries(url, path)
    except urllib.error.HTTPError as e:
        alts = dated_urls(url, datetime.datetime.utcnow().date()) if e.code == 404 else []
        if not alts:
            raise
        for i, alt in enumerate(alts):
            try:
                got = fetch_tries(alt, path)
                print('%s: 404 - took %s' % (url, alt), flush=True)
                return got
            except urllib.error.HTTPError as e2:
                if e2.code != 404 or i == len(alts) - 1:
                    raise


def tries(do, url):
    """do() tried again when the source was not reached, broke off or its server failed (5xx: 2026-12-02,
    openstreetmap.fr's 502 for its pages); a missing file or a refusal (4xx) not."""
    for n in range(kTries):
        try:
            return do()
        except OSError as e:   # (HTTPError, URLError, a reset, a timeout)
            if (isinstance(e, urllib.error.HTTPError) and e.code < 500) or n == kTries - 1:
                raise
            print('%s: %s - again in %d s' % (url, e, pause(n)), file=sys.stderr, flush=True)   # (stdout: the workflow's list)
            time.sleep(pause(n))


def fetch_tries(url, path):
    return tries(lambda: fetch_once(url, path), url)


def fetch_once(url, path):
    """Downloads when the source's copy is newer than ours (its Last-Modified against our file's time, which is set to
    the source's); True = a new file. The .part file never replaces a good one half written."""
    req = urllib.request.Request(url, headers=UA)
    have = os.path.getmtime(path) if os.path.exists(path) else None
    if have is not None:
        req.add_header('If-Modified-Since', email.utils.formatdate(have, usegmt=True))
    try:
        r = urllib.request.urlopen(req, timeout=120)
    except urllib.error.HTTPError as e:
        if e.code == 304:
            return False
        raise
    with r:
        stamp = email.utils.parsedate_to_datetime(r.headers['Last-Modified']).timestamp() if r.headers['Last-Modified'] else time.time()
        if have is not None and stamp <= have:
            return False
        with open(path + '.part', 'wb') as f:
            shutil.copyfileobj(r, f)
    os.replace(path + '.part', path)
    os.utime(path, (stamp, stamp))
    return True


# planetiler's own sources (OpenMapTiles' water, lakes, small-scale layers): fetched here, once - its downloader's
# size check timed out on these servers (2026-10-27) while plain requests went through
SOURCES = {
    'lake_centerline.shp.zip': 'https://github.com/acalcutt/osm-lakelines/releases/download/v12/lake_centerline.shp.zip',
    'natural_earth_vector.sqlite.zip': 'https://naciscdn.org/naturalearth/packages/natural_earth_vector.sqlite.zip',
    'water-polygons-split-3857.zip': 'https://osmdata.openstreetmap.de/download/water-polygons-split-3857.zip',
}


def tile_builder(work, run=subprocess.check_call):
    """The tiles' step when planetiler.jar is in the work folder (else None: the region goes without tiles - the
    unit then asks OpenFreeMap): planetiler's MBTiles (OpenMapTiles, z0-14) -> make_tiles' tiles.vtp."""
    jar = os.path.join(work, 'planetiler.jar')
    if not os.path.exists(jar):
        return None

    def build_tiles(pbf, target):
        sources = os.path.join(work, 'data', 'sources')
        os.makedirs(sources, exist_ok=True)
        for name, url in SOURCES.items():
            if not os.path.exists(os.path.join(sources, name)):
                fetch(url, os.path.join(sources, name))
        mbtiles = os.path.splitext(target)[0] + '.mbtiles'
        run(['java', '-Xmx6g', '-jar', jar, '--osm-path=' + pbf, '--output=' + mbtiles, '--force', '--maxzoom=14',
             '--download_dir=' + sources])
        make_tiles.build(mbtiles, target)
        os.remove(mbtiles)
    return build_tiles


def source_file(work, name, url):
    # (the extract's own suffix: .osm.pbf, or .osm for a plain XML one - pyosmium reads by it)
    return os.path.join(work, name + ''.join(pathlib.PurePosixPath(urllib.parse.urlparse(url).path).suffixes[-2:]))


def merge(parts, out, new):
    """One extract of several (what they share, the border's objects, once); made again when a part is new."""
    if new or not os.path.exists(out):
        part = out[:-len('.osm.pbf')] + '.part.osm.pbf'
        reader = osmium.MergeInputReader()
        for p in parts:
            reader.add_file(p)
        with osmium.SimpleWriter(part, overwrite=True) as w:
            reader.apply(w)
        os.replace(part, out)
    return out


def extract(name, urls, work):
    """The region's extract up to date: (its file - the parts merged when several, the parts, a part new)."""
    parts = [source_file(work, name + ('.%d' % i if i else ''), u) for i, u in enumerate(urls)]
    new = any([fetch(u, p) for u, p in zip(urls, parts)])   # (a list: every part fetched)
    pbf = parts[0] if len(parts) == 1 else merge(parts, os.path.join(work, name + '.merged.osm.pbf'), new)
    return pbf, parts, new


def build(name, url, work=WORK, data=DATA, run=subprocess.check_call):
    """The region's folder up to date: its extract (or extracts: url a list, merged), graph, index, tiles (with
    planetiler) and region.txt. Returns the folder."""
    os.makedirs(work, exist_ok=True)
    out = os.path.join(data, name)
    os.makedirs(out, exist_ok=True)
    urls = [url] if isinstance(url, str) else url
    pbf, parts, new = extract(name, urls, work)
    steps = [(make_graph.build, 'route.grf'), (make_search.build, 'search.idx'), (make_layers.build, 'layers.lay')]
    tiles = tile_builder(work, run)
    if tiles:
        steps.append((tiles, 'tiles.vtp'))
    for step, file in steps:
        target = os.path.join(out, file)
        if new or not os.path.exists(target):
            step(pbf, target + '.part')   # (a half-built file never takes the place of a good one)
            os.replace(target + '.part', target)
    if name in PARKING:
        shutil.copy2(PARKING[name], os.path.join(out, 'parking.lay'))
    day = time.strftime('%Y-%m-%d', time.gmtime(min(os.path.getmtime(p) for p in parts)))   # (the oldest part's)
    with open(os.path.join(out, 'region.txt'), 'w', encoding='utf-8') as f:
        f.write('name=%s\ndate=%s\nsource=%s\n' % (name, day, ' '.join(urls)))
    return out


def copy_to(folder, card, name):
    dst = os.path.join(card + os.sep, 'OSMapsData', name)
    os.makedirs(dst, exist_ok=True)
    for f in os.listdir(folder):
        shutil.copy2(os.path.join(folder, f), os.path.join(dst, f))
    return dst


def update(names, known, card=None, work=WORK, data=DATA):
    """The regions built (and copied to the card); an unknown name stops it before any work."""
    unknown = [n for n in names if n not in known]
    if unknown:
        raise SystemExit('unknown region: %s (--list)' % ', '.join(unknown))
    for name in names:
        folder = build(name, known[name], work, data)
        print('%s: %s' % (name, copy_to(folder, card, name) if card else folder))


def args(argv):
    """The command line: (the region names, the card or None, the list of regions asked or no name given)."""
    card = argv[argv.index('--card') + 1] if '--card' in argv else None
    names = [a for a in argv if a not in ('--card', card, '--list')]
    return names, card, '--list' in argv or not names


def main(argv):
    names, card, listing = args(argv)
    known = regions()
    if listing:
        print('\n'.join(sorted(known)))
    else:
        update(names, known, card)


if __name__ == '__main__':
    main(sys.argv[1:])
