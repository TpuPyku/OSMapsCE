"""The regions' offline data for GitHub Releases (the user 2026-10-27: the graph and the search there, built by
Actions - .github/workflows/maps.yml; the tiles are not ours: the PC app cuts them out of Protomaps' build).

    python release_regions.py list                 the regions' names, JSON (the workflow's matrix)
    python release_regions.py build <name> <dist>  <dist>/<name>.zip (route.grf, search.idx, region.txt) and
                                                   <dist>/<name>.json (its catalog entry)
    python release_regions.py catalog <dist> [previous.json]
                                                   <dist>/catalog.json of the entries there, the previous catalog's
                                                   regions not built this time kept (their zips stay in the release)
    python release_regions.py disk <dist>          the overview whole up, the disk's folder public: into the catalog
    python release_regions.py trunk <catalog.json> <trunk.zip>
                                                   the trunk roads' build into the catalog (trunk {zip, size, date})

With a store's secrets (store: the bucket, else the own server) "build" also cuts the region's tiles out of
Protomaps' build and puts the region whole (graph, search, tiles) there, <name>.zip - the big files stored, not
deflated (OSMapsCE unpacks them piece by piece: no memory for them whole); its entry's "full". With the bucket the own
server gets a copy too (mirror: the user 2026-12-18 - kept for the EU's users); Yandex Disk no more (the user
2026-12-18: the bucket instead).

A catalog entry: name, date (the OSM extract's), zip, size, bbox (minLon, minLat, maxLon, maxLat: the road graph's
bounds, for the tiles' cut). The release: the tag "maps" (a pre-release: never the program's latest), its assets
replaced on each run - the app reads ASSETS + "catalog.json".
"""
import json
import os
import shutil
import struct
import sys
import tempfile
import time
import zipfile

import make_graph
import make_outlines
import make_region
import pmextract
import s3store
import sftpstore

ASSETS = 'https://github.com/TpuPyku/OSMapsCE/releases/download/maps/'
FILES = ('route.grf', 'search.idx', 'layers.lay', 'parking.lay', 'region.txt')   # (parking.lay: Moscow's alone)
DISK = 'app:/maps'   # the regions whole on the owner's Yandex Disk - the app's folder (Приложения\<app>\maps: the
                     # token's only access, the user 2026-10-30), public
TILES_Z = 15                   # the tiles' deepest zoom (Protomaps': the house numbers)


# The regions' Russian names, for the app's list (the catalog's title; a region not here: its name)
TITLES = {
    'adygea_republic': 'Адыгея', 'altai_krai': 'Алтайский край', 'altai_republic': 'Республика Алтай',
    'amur_oblast': 'Амурская область', 'arkhangelsk_oblast': 'Архангельская область',
    'astrakhan_oblast': 'Астраханская область', 'bashkortostan_republic': 'Башкортостан',
    'belgorod_oblast': 'Белгородская область', 'bryansk_oblast': 'Брянская область', 'buryatia_republic': 'Бурятия',
    'chechen_republic': 'Чечня', 'chelyabinsk_oblast': 'Челябинская область',
    'chukotka_autonomous_okrug': 'Чукотский автономный округ', 'chuvash_republic': 'Чувашия',
    'crimea': 'Крым и Севастополь', 'dagestan_republic': 'Дагестан', 'donetsk': 'Донецк',
    'ingushetia_republic': 'Ингушетия', 'irkutsk_oblast': 'Иркутская область', 'ivanovo_oblast': 'Ивановская область',
    'jewish_autonomous_oblast': 'Еврейская автономная область', 'kabardino_balkar_republic': 'Кабардино-Балкария',
    'kaliningrad_oblast': 'Калининградская область', 'kalmykia_republic': 'Калмыкия',
    'kaluga_oblast': 'Калужская область', 'kamchatka_krai': 'Камчатский край',
    'karachay_cherkess_republic': 'Карачаево-Черкесия', 'karelia_republic': 'Карелия',
    'kemerovo_oblast': 'Кемеровская область', 'khabarovsk_krai': 'Хабаровский край', 'khakassia_republic': 'Хакасия',
    'khanty_mansi_autonomous_okrug': 'Ханты-Мансийский автономный округ', 'kirov_oblast': 'Кировская область',
    'komi_republic': 'Коми', 'kostroma_oblast': 'Костромская область', 'krasnodar_krai': 'Краснодарский край',
    'krasnoyarsk_krai': 'Красноярский край', 'kurgan_oblast': 'Курганская область', 'kursk_oblast': 'Курская область',
    'leningrad_oblast': 'Санкт-Петербург и Ленинградская область', 'lipetsk_oblast': 'Липецкая область',
    'luhansk': 'Луганск', 'magadan_oblast': 'Магаданская область', 'mari_el_republic': 'Марий Эл',
    'mordovia_republic': 'Мордовия', 'moscow_oblast': 'Москва и Московская область',
    'murmansk_oblast': 'Мурманская область', 'nenets_autonomous_okrug': 'Ненецкий автономный округ',
    'nizhny_novgorod_oblast': 'Нижегородская область', 'north_ossetia_alania_republic': 'Северная Осетия',
    'novgorod_oblast': 'Новгородская область', 'novosibirsk_oblast': 'Новосибирская область',
    'omsk_oblast': 'Омская область', 'orenburg_oblast': 'Оренбургская область', 'oryol_oblast': 'Орловская область',
    'penza_oblast': 'Пензенская область', 'perm_krai': 'Пермский край', 'primorsky_krai': 'Приморский край',
    'pskov_oblast': 'Псковская область', 'rostov_oblast': 'Ростовская область', 'ryazan_oblast': 'Рязанская область',
    'sakha_republic': 'Якутия', 'sakhalin_oblast': 'Сахалинская область', 'samara_oblast': 'Самарская область',
    'saratov_oblast': 'Саратовская область', 'smolensk_oblast': 'Смоленская область',
    'stavropol_krai': 'Ставропольский край', 'sverdlovsk_oblast': 'Свердловская область',
    'tambov_oblast': 'Тамбовская область', 'tatarstan_republic': 'Татарстан', 'tomsk_oblast': 'Томская область',
    'tula_oblast': 'Тульская область', 'tuva_republic': 'Тыва', 'tver_oblast': 'Тверская область',
    'tyumen_oblast': 'Тюменская область', 'udmurt_republic': 'Удмуртия', 'ulyanovsk_oblast': 'Ульяновская область',
    'vladimir_oblast': 'Владимирская область', 'volgograd_oblast': 'Волгоградская область',
    'vologda_oblast': 'Вологодская область', 'voronezh_oblast': 'Воронежская область',
    'yamalo_nenets_autonomous_okrug': 'Ямало-Ненецкий автономный округ', 'yaroslavl_oblast': 'Ярославская область',
    'zabaykalsky_krai': 'Забайкальский край',
    # Ukraine's oblasts (the disputed lands: crimea, donetsk, luhansk above) and the CIS countries (2026-10-29); a
    # country by its regions - the regions' own names (as Russia's), a whole country - its name (the user 2026-10-29)
    'cherkasy_oblast': 'Черкасская область', 'chernihiv_oblast': 'Черниговская область',
    'chernivtsi_oblast': 'Черновицкая область', 'dnipropetrovsk_oblast': 'Днепропетровская область',
    'kharkiv_oblast': 'Харьковская область', 'kherson_oblast': 'Херсонская область',
    'khmelnytskyi_oblast': 'Хмельницкая область', 'kiev_oblast': 'Киев и Киевская область',
    'kirovohrad_oblast': 'Кировоградская область', 'lviv_oblast': 'Львовская область',
    'mykolaiv_oblast': 'Николаевская область', 'odessa_oblast': 'Одесская область',
    'poltava_oblast': 'Полтавская область', 'rivne_oblast': 'Ровенская область',
    'sumy_oblast': 'Сумская область', 'ternopil_oblast': 'Тернопольская область',
    'vinnytsia_oblast': 'Винницкая область', 'volyn_oblast': 'Волынская область',
    'zakarpattia_oblast': 'Закарпатская область', 'zaporizhia_oblast': 'Запорожская область',
    'zhytomyr_oblast': 'Житомирская область',
    'belarus': 'Беларусь', 'moldova': 'Молдова', 'georgia': 'Грузия', 'kazakhstan': 'Казахстан',
    'uzbekistan': 'Узбекистан', 'kyrgyzstan': 'Киргизия', 'tajikistan': 'Таджикистан', 'turkmenistan': 'Туркмения',
    'azerbaijan': 'Азербайджан', 'armenia': 'Армения', 'lithuania': 'Литва', 'latvia': 'Латвия', 'estonia': 'Эстония',
    # outside the former USSR (make_region.FAR): a whole country - its name, a country's state - "Страна — область"
    'slovakia': 'Словакия', 'czech_republic': 'Чехия', 'hungary': 'Венгрия',
    'dolnoslaskie': 'Польша — Нижнесилезское воеводство', 'kujawsko_pomorskie': 'Польша — Куявско-Поморское воеводство',
    'lodzkie': 'Польша — Лодзинское воеводство', 'lubelskie': 'Польша — Люблинское воеводство',
    'lubuskie': 'Польша — Любушское воеводство', 'malopolskie': 'Польша — Малопольское воеводство',
    'mazowieckie': 'Польша — Мазовецкое воеводство', 'opolskie': 'Польша — Опольское воеводство',
    'podkarpackie': 'Польша — Подкарпатское воеводство', 'podlaskie': 'Польша — Подляское воеводство',
    'pomorskie': 'Польша — Поморское воеводство', 'slaskie': 'Польша — Силезское воеводство',
    'swietokrzyskie': 'Польша — Свентокшиское воеводство', 'warminsko_mazurskie': 'Польша — Варминьско-Мазурское воеводство',
    'wielkopolskie': 'Польша — Великопольское воеводство', 'zachodniopomorskie': 'Польша — Западно-Поморское воеводство',
    'baden_wuerttemberg': 'Германия — Баден-Вюртемберг', 'bayern': 'Германия — Бавария',
    'brandenburg': 'Германия — Берлин и Бранденбург', 'hessen': 'Германия — Гессен',
    'mecklenburg_vorpommern': 'Германия — Мекленбург — Передняя Померания',
    'niedersachsen': 'Германия — Нижняя Саксония и Бремен', 'nordrhein_westfalen': 'Германия — Северный Рейн — Вестфалия',
    'rheinland_pfalz': 'Германия — Рейнланд-Пфальц', 'saarland': 'Германия — Саар', 'sachsen': 'Германия — Саксония',
    'sachsen_anhalt': 'Германия — Саксония-Анхальт', 'schleswig_holstein': 'Германия — Шлезвиг-Гольштейн и Гамбург',
    'thueringen': 'Германия — Тюрингия',
}


def title(name):
    return TITLES.get(name, name)


def far(name):
    """Outside the former USSR (make_region.FAR): the apps' lists put it last, with an icon."""
    return name in make_region.FAR


def graph_bbox(path):
    """(minLon, minLat, maxLon, maxLat), degrees, from route.grf's header."""
    with open(path, 'rb') as f:
        h = struct.unpack(make_graph.HEADER, f.read(struct.calcsize(make_graph.HEADER)))
    min_lat, min_lon, max_lat, max_lon = h[6:10]
    return [min_lon / 1e6, min_lat / 1e6, max_lon / 1e6, max_lat / 1e6]


def region_info(path):
    """region.txt's fields: {name, date, source}."""
    with open(path, encoding='utf-8') as f:
        return dict(line.split('=', 1) for line in f.read().splitlines() if '=' in line)


def present(folder, files):
    return [f for f in files if os.path.exists(os.path.join(folder, f))]


def build_region(name, url, dist, work):
    """The region's zip and catalog entry in dist (its data built in work; no tiles: no planetiler there)."""
    folder = make_region.build(name, url, work, os.path.join(work, 'data'))
    os.makedirs(dist, exist_ok=True)
    zpath = os.path.join(dist, name + '.zip')
    with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_DEFLATED) as z:
        for f in present(folder, FILES):
            z.write(os.path.join(folder, f), f)
    entry = {'name': name, 'title': title(name), 'date': region_info(os.path.join(folder, 'region.txt'))['date'], 'zip': name + '.zip',
             'size': os.path.getsize(zpath), 'bbox': graph_bbox(os.path.join(folder, 'route.grf'))}
    if far(name):   # (outside the former USSR: the lists' end, an icon)
        entry['far'] = True
    with open(os.path.join(dist, name + '.json'), 'w', encoding='utf-8') as f:
        json.dump(entry, f)
    return entry


def build_day(build):
    """Protomaps' build's day: https://build.protomaps.com/20261030.pmtiles -> '20261030'."""
    return build.rsplit('/', 1)[1].split('.')[0]


def dist_rings(dist):
    """The regions' outlines beside the catalog (make_outlines.py, the job's step before), None: not there."""
    path = os.path.join(dist, 'outlines.json')
    if not os.path.exists(path):
        return None
    import maps_app
    with open(path, encoding='utf-8') as f:
        return maps_app.overview_rings(json.load(f))


def stored_zip(out, folder, files, info, packed=()):
    """The folder's files into out, stored (unpacked by the unit piece by piece) - packed ones compressed (the graph: a
    third of its size; tiles are compressed already); region.txt: info."""
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_STORED) as z:
        for f in files:
            z.write(os.path.join(folder, f), f, zipfile.ZIP_DEFLATED if f in packed else zipfile.ZIP_STORED)
        z.writestr('region.txt', info)


def upload_zip(disk, name, path):
    """path up as DISK/name, gone here after (not into the workflow's artifacts); its size."""
    disk.upload('%s/%s' % (DISK, name), path)
    size = os.path.getsize(path)
    os.remove(path)
    return size


def up_also(also, name, path):
    """The archive onto the mirror as well, kept here for the store after; there - True; a refusal told, not
    raised."""
    if not also:
        return False
    try:
        also.upload('%s/%s' % (DISK, name), path)
        return True
    except (OSError, sftpstore.StoreError) as e:
        print('%s: onto the mirror too - not taken (%s)' % (name, e))
        return False


def placed(whole, mirrored):
    """A whole archive's entry, told it is in the store ("files": True) and on the mirror ("mirror": True)."""
    whole['files'] = True
    if mirrored:
        whole['mirror'] = True
    return whole


def swapped(cat):
    """The catalog for the mirror itself: its "files" the mirror's and its "mirror" the store's, each entry's marks too
    (OSMapsCE before 2.4.261217 knows only "files": from the own server's catalog - the own server's zips)."""
    out = json.loads(json.dumps(cat))
    for e in [r.get('full', {}) for r in out.get('regions', [])] + [out.get('overview', {})]:
        e['files'], e['mirror'] = e.get('mirror'), e.get('files')
        for k in ('files', 'mirror'):
            if not e[k]:
                del e[k]
    out['files'], out['mirror'] = cat.get('mirror'), cat.get('files')
    return out


def one_side(rings):
    """Rings there, all on one side of 180 degrees (Chukotka's are not: -170 and 170)."""
    lons = [lon for r in rings for lon, _ in r]
    return bool(lons) and max(lons) - min(lons) < 180


def region_rings(urls, get=None):
    """The region's outline - its extracts' .poly's outer rings of (lon, lat) (the maps workflow 2026-11-03: its
    tiles cut by it, not by its box); None: none to be had, or across 180 degrees (Chukotka) - its box then."""
    get = get or make_region.get
    try:
        rings = [r for u in (urls if isinstance(urls, list) else [urls])
                 for r in make_outlines.parse_poly(get(make_outlines.poly_url(u)))]
    except OSError as e:
        print('outline: none (%s) - the box' % e)
        return None
    return rings if one_side(rings) else None


def build_full(entry, folder, dist, get_bytes, day, disk, rings=None, also=None):
    """The region whole up (its tiles cut now: its outline's, rings - else its box's), its entry told: full = {zip,
    size, tiles}; also - the mirror too (mirror), its refusal only told."""
    tiles = os.path.join(folder, 'tiles.vtp')
    t0 = time.time()
    # z15 whole for now (the user 2026-11-11): the released OSMapsCE draws z15+ from the z15 tile; with the release
    # that draws them from z14 - deepest=pmextract.numbers (z15: the house numbers only)
    pmextract.extract(get_bytes, entry['bbox'], TILES_Z, tiles + '.part', None, pmextract.slim, rings)
    os.replace(tiles + '.part', tiles)
    print('%s: tiles %.0f MB in %.0f s' % (entry['name'], os.path.getsize(tiles) / 1e6, time.time() - t0))   # (the
    t0 = time.time()                                               # workflow's log: which part takes the time)
    with open(os.path.join(folder, 'region.txt'), encoding='utf-8') as f:
        info = f.read() + 'tiles=%s\n' % day
    zpath = os.path.join(dist, entry['name'] + '.full.zip')
    stored_zip(zpath, folder, present(folder, ('route.grf', 'search.idx', 'layers.lay', 'parking.lay', 'tiles.vtp')), info)
    mirrored = up_also(also, entry['zip'], zpath)
    entry['full'] = placed({'zip': entry['zip'], 'size': upload_zip(disk, entry['zip'], zpath), 'tiles': day}, mirrored)
    print('%s: zip %.0f MB up in %.0f s' % (entry['name'], entry['full']['size'] / 1e6, time.time() - t0))
    with open(os.path.join(dist, entry['name'] + '.json'), 'w', encoding='utf-8') as f:
        json.dump(entry, f)
    return entry


def publish_disk(dist, disk, get_bytes, day, also=None):
    """The overview's pack up (maps_app's: z0-8 inside the regions' borders, and the trunk roads' graph); the catalog
    in dist told: files (the store's folder), mirror (the mirror's), overview = {zip, size, tiles, date}. The catalog
    and the outlines go up too (the user 2026-11-22: GitHub's storage, some of its addresses, out of reach by TLS 1.2;
    2026-12-18: the PC app with the white lists) - onto the mirror its own catalog (swapped)."""
    import maps_app   # (its overview: one cut for the app and the release)
    path = os.path.join(dist, 'catalog.json')
    with open(path, encoding='utf-8') as f:
        cat = json.load(f)
    work = tempfile.mkdtemp()
    try:
        maps_app.install_overview(cat, work, get_bytes, day, rings=dist_rings(dist))
        graph = maps_app.install_trunk(work, maps_app.download) == 'written'
        folder = os.path.join(work, 'OSMapsData', maps_app.OVERVIEW)
        with open(os.path.join(folder, 'region.txt'), encoding='utf-8') as f:
            info = f.read()
        zpath = os.path.join(dist, 'overview.zip')
        stored_zip(zpath, folder, ('overview.vtp', 'trunk.grf') if graph else ('overview.vtp',), info, ('trunk.grf',))
        mirrored = up_also(also, 'overview.zip', zpath)
        cat['overview'] = placed({'zip': 'overview.zip', 'size': upload_zip(disk, 'overview.zip', zpath),
                                  'tiles': day}, mirrored)
        if graph:
            cat['overview']['date'] = maps_app.trunk_date(work)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    cat['files'] = disk.publish(DISK)
    cat.pop('mirror', None)
    if also:
        cat['mirror'] = also.publish(DISK)
    with open(path, 'w', encoding='utf-8') as f:
        json.dump(cat, f, ensure_ascii=False)
    put_lists(dist, disk, also, cat)
    return cat


def put_lists(dist, disk, also, cat):
    """The catalog and the outlines (if made) into the store and onto the mirror - its catalog swapped."""
    outlines = os.path.join(dist, 'outlines.json')
    disk.upload('catalog.json', os.path.join(dist, 'catalog.json'))
    if os.path.exists(outlines):
        disk.upload('outlines.json', outlines)
    if not also:
        return
    mine = os.path.join(dist, 'mirror', 'catalog.json')
    os.makedirs(os.path.dirname(mine), exist_ok=True)
    with open(mine, 'w', encoding='utf-8') as f:
        json.dump(swapped(cat), f, ensure_ascii=False)
    for name, file in (('catalog.json', mine), ('outlines.json', outlines)):
        if os.path.exists(file):
            up_also(also, name, file)


def trunk_into(cat_path, zpath):
    """The trunk roads' build into the catalog (the user 2026-10-30: an old graph on the card took the toll road -
    nothing told it was old): trunk = {zip, size, date}."""
    with zipfile.ZipFile(zpath) as z:
        info = dict(line.split('=', 1) for line in z.read('region.txt').decode().splitlines() if '=' in line)
    with open(cat_path, encoding='utf-8') as f:
        cat = json.load(f)
    cat['trunk'] = {'zip': 'trunk.zip', 'size': os.path.getsize(zpath), 'date': info['date']}
    with open(cat_path, 'w', encoding='utf-8') as f:
        json.dump(cat, f, ensure_ascii=False)
    return cat


def kept(previous, built, known):
    """The previous catalog's entries not built now, still among the regions; with today's title (the user
    2026-10-29: "Украина:" off the oblasts - not only those rebuilt)."""
    out = [e for e in (previous or {'regions': []})['regions'] if e['name'] not in built and e['name'] in known]
    for e in out:
        e.pop('disk', None)   # (Yandex Disk's copies: no more, the user 2026-12-18)
        if 'title' in e:
            e['title'] = title(e['name'])
        if far(e['name']):
            e['far'] = True
    return out


def catalog(dist, previous=None, known=()):
    """catalog.json of the entries in dist and the previous catalog's others still among the regions (known), by
    name."""
    entries = []
    for f in sorted(os.listdir(dist)):
        if f.endswith('.json') and f != 'catalog.json':
            with open(os.path.join(dist, f), encoding='utf-8') as e:
                entries.append(json.load(e))
    built = {e['name'] for e in entries}
    entries += kept(previous, built, known)
    cat = {'version': 1, 'made': time.strftime('%Y-%m-%d', time.gmtime()),
           'regions': sorted(entries, key=lambda e: e['name'])}
    for k in ('files', 'mirror', 'overview', 'trunk'):   # (a run without the store / the trunk roads: the previous ones')
        if previous and k in previous:
            cat[k] = previous[k]
    with open(os.path.join(dist, 'catalog.json'), 'w', encoding='utf-8') as f:
        json.dump(cat, f, ensure_ascii=False)
    return cat


def store(env, folder):
    """Where the regions whole go: the bucket in Yandex Object Storage when its key is a secret (the user 2026-12-16:
    reachable with the mobile internet's white lists), else the maps' own server, else None (the release's graphs
    alone)."""
    return s3store.from_env(env) or sftpstore.from_env(env, folder)


def mirror(env, folder):
    """The own server as well as the bucket (the user 2026-12-18: kept for the EU's users), its catalog key "mirror";
    None without both."""
    if not env.get('YC_S3_BUCKET'):
        return None
    own = sftpstore.from_env(env, folder)
    if own:
        own.KEY = 'mirror'
    return own


def main(argv):
    if argv[0] == 'list':
        print(json.dumps(sorted(make_region.regions())))
    elif argv[0] == 'build':
        entry = build_region(argv[1], make_region.regions()[argv[1]], argv[2], make_region.WORK)
        up = store(os.environ, tempfile.mkdtemp())
        if up:
            build = pmextract.latest_build()
            entry = build_full(entry, os.path.join(make_region.WORK, 'data', argv[1]), argv[2],
                               pmextract.http_bytes(build), build_day(build), up,
                               region_rings(make_region.regions()[argv[1]]), mirror(os.environ, tempfile.mkdtemp()))
        print(entry)
    elif argv[0] == 'trunk':
        trunk_into(argv[1], argv[2])
    elif argv[0] == 'disk':
        build = pmextract.latest_build()
        publish_disk(argv[1], store(os.environ, tempfile.mkdtemp()), pmextract.http_bytes(build), build_day(build),
                     mirror(os.environ, tempfile.mkdtemp()))
    else:
        catalog(argv[1], json.load(open(argv[2], encoding='utf-8')) if len(argv) > 2 else None, make_region.regions())


if __name__ == '__main__':
    main(sys.argv[1:])
