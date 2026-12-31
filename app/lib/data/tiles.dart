// Map tiles: free, keyless layers (mapLayers below), straight from the provider. Only when
// the dashboard is set as the offline map supply (Settings, Map: tilesFromDash) do they come
// through its tile endpoint (/tiles/<layer>/<z>/<x>/<y>, cached on the Mac) when it has the
// layer. Every tile is kept on the phone, so the map works with no link at all. On the satellite
// layers a map saved for the app (saved_maps.dart) stands in for what does not come.
//
// No layer may need a key, a token or an account: a provider that starts asking for one
// leaves the list (retiredLayers), with whoever had it picked moved to the keyless layer
// that does the same job.
import 'dart:async';
import 'dart:collection';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:flutter/painting.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:http/http.dart' as http;
import 'package:path_provider/path_provider.dart';

import 'macdb.dart' show MacDb;
import 'saved_maps.dart';
import 'tiles_again.dart';
import 'updater.dart' show appVersion;

class MapLayer {
  const MapLayer(this.id, this.name, this.url, {this.maxZoom = 19, this.bulk = true, this.labels, this.credit = '', this.links = const [], this.placeholderUnder = 0});
  final String id, name, url;
  final int maxZoom;

  /// A tile smaller than this (bytes) is the server's "no data here" placeholder, not a
  /// tile. 0 for every layer now: real tiles can be tiny (an OSM ocean PNG is ~100 B,
  /// an Esri water JPEG 1.6-2.6 KB), and Esri's "Map data not yet available" placeholder is
  /// one fixed image, recognised by its content instead (isEsriPlaceholder).
  final int placeholderUnder;

  /// The provider allows saving an area for offline use (OSM's and OpenTopoMap's policies don't).
  final bool bulk;

  /// A reference layer drawn on top (names and roads over imagery).
  final String? labels;

  /// Who the map's pictures come from, in the provider's own words (an Esri service's
  /// copyright text, OpenStreetMap's and OpenTopoMap's attribution lines). Every map shows
  /// it (MapCredit); the providers ask for it on the map itself.
  final String credit;

  /// Where the provider's terms and licence are, for the credit's sheet.
  final List<String> links;

  /// An Esri service: Esri's terms want "Powered by Esri" on the map too.
  bool get esri => url.startsWith(_esri);

  String tile(int z, int x, int y) => url.replaceAll('{z}', '$z').replaceAll('{x}', '$x').replaceAll('{y}', '$y');
}

// The URL templates, each from the provider's own documentation:
// - Esri: the service URL its ArcGIS Online item gives (services.arcgisonline.com; Esri's
//   Basemaps Life Cycle Support Status lists server.arcgisonline.com as the same services),
//   plus the REST API's map tile request, /tile/<level>/<row>/<column>.
// - USGS: The National Map's base map services (usgs.gov FAQ "What are the base map
//   services or URLs used in The National Map?"), the same map tile request.
// - OpenStreetMap: the tile usage policy (operations.osmfoundation.org/policies/tiles).
// - OpenTopoMap: opentopomap.org/about, {a|b|c}.tile.opentopomap.org.
// The credits are the services' own copyright text (checked 2026-11-12, the "Source:"
// in front of some left off: the line is the sources); Esri asks for them to be looked at
// again now and then, as they change.
const _esri = 'https://server.arcgisonline.com/ArcGIS/rest/services';
const _usgs = 'https://basemap.nationalmap.gov/arcgis/rest/services';

const _esriImagery = 'Esri, Vantor, Earthstar Geographics, and the GIS User Community';
const _esriCanvas = 'Esri, HERE, Garmin, © OpenStreetMap contributors, and the GIS User Community';
const _osm = '© OpenStreetMap contributors';
const _osmLinks = ['https://www.openstreetmap.org/copyright', 'https://www.openstreetmap.org/fixthemap'];
const _usgsLinks = ['https://www.usgs.gov/information-policies-and-instructions/copyrights-and-credits'];
const _esriLink = 'https://www.esri.com';

/// Free map layers, no keys and no accounts.
const mapLayers = <MapLayer>[
  MapLayer(
    'esri-sat',
    'Satellite',
    '$_esri/World_Imagery/MapServer/tile/{z}/{y}/{x}',
    credit: _esriImagery,
    links: [_esriLink, 'https://goto.arcgisonline.com/maps/World_Imagery'],
  ),
  MapLayer(
    'esri-hybrid',
    'Satellite + labels',
    '$_esri/World_Imagery/MapServer/tile/{z}/{y}/{x}',
    labels: 'esri-labels',
    credit: _esriImagery,
    links: [_esriLink, 'https://goto.arcgisonline.com/maps/World_Imagery'],
  ),
  MapLayer(
    'esri-dark',
    'Dark',
    '$_esri/Canvas/World_Dark_Gray_Base/MapServer/tile/{z}/{y}/{x}',
    maxZoom: 16,
    labels: 'esri-dark-labels',
    credit: _esriCanvas,
    links: [_esriLink, 'https://goto.arcgisonline.com/maps/World_Dark_Gray_Base'],
  ),
  MapLayer(
    'esri-darkgray',
    'Dark, no labels',
    '$_esri/Canvas/World_Dark_Gray_Base/MapServer/tile/{z}/{y}/{x}',
    maxZoom: 16,
    credit: _esriCanvas,
    links: [_esriLink, 'https://goto.arcgisonline.com/maps/World_Dark_Gray_Base'],
  ),
  // the light grey canvas: what CARTO's light map was for, without a key
  MapLayer(
    'esri-light',
    'Light',
    '$_esri/Canvas/World_Light_Gray_Base/MapServer/tile/{z}/{y}/{x}',
    maxZoom: 16,
    labels: 'esri-light-labels',
    credit: _esriCanvas,
    links: [_esriLink, 'https://goto.arcgisonline.com/maps/World_Light_Gray_Base'],
  ),
  MapLayer(
    'esri-topo',
    'Topographic',
    '$_esri/World_Topo_Map/MapServer/tile/{z}/{y}/{x}',
    credit:
        'Esri, HERE, Garmin, Intermap, increment P Corp., GEBCO, USGS, FAO, NPS, NRCAN, GeoBase, IGN, Kadaster NL, '
        'Ordnance Survey, Esri Japan, METI, Esri China (Hong Kong), © OpenStreetMap contributors, and the GIS User Community',
    links: [_esriLink, 'https://goto.arcgisonline.com/maps/World_Topo_Map'],
  ),
  MapLayer(
    'esri-street',
    'Streets',
    '$_esri/World_Street_Map/MapServer/tile/{z}/{y}/{x}',
    credit:
        'Esri, HERE, Garmin, USGS, Intermap, INCREMENT P, NRCan, Esri Japan, METI, Esri China (Hong Kong), Esri Korea, '
        'Esri (Thailand), NGCC, © OpenStreetMap contributors, and the GIS User Community',
    links: [_esriLink, 'https://goto.arcgisonline.com/maps/World_Street_Map'],
  ),
  MapLayer(
    'usgs-sat',
    'USGS imagery (US)',
    '$_usgs/USGSImageryOnly/MapServer/tile/{z}/{y}/{x}',
    maxZoom: 16,
    credit: 'USDA, USGS The National Map: Orthoimagery',
    links: _usgsLinks,
  ),
  MapLayer(
    'usgs-topo',
    'USGS topo (US)',
    '$_usgs/USGSTopo/MapServer/tile/{z}/{y}/{x}',
    maxZoom: 16,
    credit:
        'USGS The National Map: National Boundaries Dataset, 3DEP Elevation Program, Geographic Names Information System, '
        'National Hydrography Dataset, National Land Cover Database, National Structures Dataset, and National Transportation '
        'Dataset; USGS Global Ecosystems; U.S. Census Bureau TIGER/Line data; USFS Road data; Natural Earth Data; '
        'U.S. Department of State HIU; NOAA National Centers for Environmental Information',
    links: _usgsLinks,
  ),
  MapLayer('osm', 'OpenStreetMap', 'https://tile.openstreetmap.org/{z}/{x}/{y}.png', bulk: false, credit: _osm, links: _osmLinks),
  MapLayer(
    'opentopo',
    'OpenTopoMap',
    'https://a.tile.opentopomap.org/{z}/{x}/{y}.png',
    maxZoom: 17,
    bulk: false,
    // OpenTopoMap's licence line, short enough for a small map's corner ("© OpenStreetMap" is
    // a form OpenStreetMap's attribution guidelines accept)
    credit: '© OpenStreetMap, SRTM | © OpenTopoMap (CC-BY-SA)',
    links: ['https://opentopomap.org/about', ..._osmLinks, 'https://creativecommons.org/licenses/by-sa/3.0/'],
  ),
];

/// Overlays drawn over a base layer (never picked on their own).
const _overlays = <MapLayer>[
  MapLayer(
    'esri-labels',
    'Labels',
    '$_esri/Reference/World_Boundaries_and_Places/MapServer/tile/{z}/{y}/{x}',
    credit: _esriCanvas,
    links: ['https://goto.arcgisonline.com/maps/Reference/World_Boundaries_and_Places'],
  ),
  MapLayer('esri-dark-labels', 'Labels', '$_esri/Canvas/World_Dark_Gray_Reference/MapServer/tile/{z}/{y}/{x}', maxZoom: 16, credit: _esriCanvas),
  MapLayer('esri-light-labels', 'Labels', '$_esri/Canvas/World_Light_Gray_Reference/MapServer/tile/{z}/{y}/{x}', maxZoom: 16, credit: _esriCanvas),
];

/// Layers that are gone, and the keyless layer that does their job. CARTO's basemaps
/// answer every tile with an "API KEY REQUIRED" picture now (seen 2026-11-12), so its two
/// went: dark to Esri's dark grey canvas, light to the light grey one.
const retiredLayers = {'carto-dark': 'esri-dark', 'carto-light': 'esri-light'};

/// [id], or the layer that took its place when it was retired.
String currentLayerId(String id) => retiredLayers[id] ?? id;

/// What a base layer puts on the map: itself and its labels.
List<MapLayer> shownLayers(MapLayer base) => [base, if (base.labels != null) layerById(base.labels!)];

/// The layers a saved map's pictures show on (saved_maps.dart): the satellite ones.
const savedOn = {'esri-sat', 'esri-hybrid', 'usgs-sat'};

/// Who a map's pictures may be from: the layer and its labels, and where the saved maps' come from when
/// there are any for it.
List<MapLayer> creditedLayers(MapLayer base) => [...shownLayers(base), if (savedOn.contains(base.id) && SavedMaps.I.kept.isNotEmpty) layerById('usgs-sat')];

/// The map's credit line: each provider's words once (a dark map and its labels are the
/// same providers).
String creditLine(MapLayer base) => {for (final l in creditedLayers(base)) if (l.credit.isNotEmpty) l.credit}.join('; ');

/// Esri's "Map data not yet available" tile: the same 2521-byte JPEG from every Esri
/// service (World_Imagery, Topo, Street, Dark Gray) for a gap or an over-deep zoom,
/// fetched 2026-11-07. Matched by length and FNV-1a 32 of the bytes, so a real water
/// tile of a similar size is kept.
const _esriPlaceholders = <(int, int)>{(2521, 0x92d9118f)};

int _fnv1a(List<int> b) {
  var h = 0x811c9dc5;
  for (final v in b) {
    h = ((h ^ v) * 0x01000193) & 0xffffffff;
  }
  return h;
}

bool isEsriPlaceholder(List<int> b) => _esriPlaceholders.contains((b.length, _fnv1a(b)));

MapLayer layerById(String id) {
  final want = currentLayerId(id);
  return [...mapLayers, ..._overlays].firstWhere((l) => l.id == want, orElse: () => mapLayers.first);
}

/// The app by name, version and platform, with where to reach its maker: OpenStreetMap's
/// tile policy wants every app to say who it is (and blocks a library's default).
final _ua = {'User-Agent': 'OUI-SPY-Recon/$appVersion (${Platform.operatingSystem}; +https://github.com/colonelpanichacks)'};

/// The same, for a map that is saved (map_maker.dart).
Map<String, String> get tileHeaders => _ua;

/// [most] things at a time, the others in line behind them. One that is not done within its time is a
/// [TimeoutException], in line as on its way: with no link, what nobody waits for any more is not asked
/// for once there is one.
class Turns {
  Turns(this.most);
  final int most;
  int _going = 0;
  final _line = ListQueue<Completer<void>>();

  Future<T> take<T>(Duration within, Future<T> Function() f) async {
    final w = Stopwatch()..start();
    if (_going < most) {
      _going++;
    } else {
      final turn = Completer<void>();
      _line.add(turn);
      try {
        await turn.future.timeout(within); // (whoever ends hands over its place: [_going] stays)
      } on TimeoutException {
        if (!_line.remove(turn)) _next(); // its turn came in that very moment: on to the one behind it
        rethrow;
      }
    }
    try {
      return await f().timeout(within - w.elapsed);
    } finally {
      _next();
    }
  }

  void _next() => _line.isEmpty ? _going-- : _line.removeFirst().complete();
}

class TileCache {
  TileCache._();
  static final TileCache I = TileCache._();
  Directory? _dir;

  @visibleForTesting
  http.Client client = http.Client();

  // Six at a time from each server, as a browser asks. A map opens with dozens of tiles to get, and a
  // connection of its own for every one of them, all begun at once, takes far longer than waiting for
  // a free one: a first map of 40 was whole after 10 s on a Mac and 17 s on Linux, now after 2 to 4.
  final _turns = <String, Turns>{};

  Future<Directory> dir() async {
    if (_dir != null) return _dir!;
    final base = await getApplicationSupportDirectory();
    final d = Directory('${base.path}/tiles');
    await d.create(recursive: true);
    _dropRetired(d);
    return _dir = d;
  }

  /// The app's tiles for a map in an engine beside the app's own, which has no way to ask where they are
  /// (auto_map.dart): [d]. What it writes there meanwhile goes by a name of its own till it is whole.
  void beside(Directory d) {
    _dir = d;
    _tmp = 'tmp2';
  }

  String _tmp = 'tmp';

  bool _swept = false;

  // A retired layer's saved tiles: no map shows them now, and CARTO's are mostly its "API
  // KEY REQUIRED" picture. Once a run, in the background (there can be thousands).
  void _dropRetired(Directory d) {
    if (_swept) return;
    _swept = true;
    for (final id in retiredLayers.keys) {
      unawaited(() async {
        try {
          final old = Directory('${d.path}/$id');
          if (await old.exists()) await old.delete(recursive: true);
        } catch (_) {}
      }());
    }
  }

  Future<File> file(String layer, int z, int x, int y) async => File('${(await dir()).path}/$layer/$z/$x/$y.img');

  /// The cached tile, else (when allowed) one from the dashboard, stored for later.
  /// Tiles the server had nothing for, this session (a 404/204 or the "no data"
  /// placeholder): not asked again (the parent is enlarged instead), so a deep zoom over a
  /// gap costs one request per tile, once. A timeout or server error is not "nothing
  /// here": that tile is asked again next time.
  final _missing = <String>{};

  /// As at the app's start: the folder and the gaps asked for anew.
  @visibleForTesting
  void forget() {
    _dir = null;
    _missing.clear();
  }

  /// [keep]: asked for to be had later (an area saved): kept as long as there is any room.
  Future<Uint8List?> get(String base, Map<String, String> headers, String layer, int z, int x, int y, {required bool online, bool keep = false}) async {
    final f = await file(layer, z, x, y);
    Uint8List? torn;
    if (await f.exists()) {
      final b = await f.readAsBytes();
      if (wholePicture(b)) return b;
      torn = b.isEmpty ? null : b; // (the power went while it was written: had anew, shown as it is till then)
    }
    if (!online) return torn;
    final key = '$layer/$z/$x/$y';
    if (_missing.contains(key)) return null;
    // the dashboard only when it is the offline map supply (callers pass its base only
    // then: Settings tilesFromDash), else the provider itself
    final l = layerById(layer);
    final viaDash = base.isNotEmpty && dashLayers.contains(layer) ? await _fetch(Uri.parse('$base/tiles/$layer/$z/$x/$y'), headers, l.placeholderUnder) : null;
    final r = viaDash?.$1 != null ? viaDash! : await _fetch(Uri.parse(l.tile(z, x, y)), _ua, l.placeholderUnder);
    final b = r.$1;
    if (b == null) {
      if (r.$2) {
        if (_missing.length > 20000) _missing.clear();
        _missing.add(key);
      }
      return torn;
    }
    if (!keep && !await MacDb.spare.roomy()) return b; // (a car's radio with little room left)
    final t = File('${f.path}.$_tmp');
    try {
      await f.parent.create(recursive: true);
      await t.writeAsBytes(b);
      await t.rename(f.path);
    } catch (_) {
      unawaited(t.delete().then((_) {}, onError: (_) {})); // (no half of one left behind on a full disk)
    }
    return b;
  }

  /// The server has nothing for this one ([_missing]): a wider picture is all there is.
  bool none(String layer, int z, int x, int y) => _missing.contains('$layer/$z/$x/$y');

  /// The layers the connected dashboard serves (/api/tiles).
  Set<String> dashLayers = {};

  /// (tile, none): the tile, else null with none = true when the server says it has
  /// nothing there (404, 204, an empty body or the "no data" placeholder), false for a
  /// failure worth retrying (timeout, no link, 5xx, 429).
  Future<(Uint8List?, bool)> _fetch(Uri u, Map<String, String> headers, int placeholderUnder) async {
    try {
      final turns = _turns[u.authority] ??= Turns(6);
      final r = await turns.take(const Duration(seconds: 15), () => client.get(u, headers: headers));
      final first = silent;
      silent = false;
      if (first) onHeard?.call();
      return tileResponse(r.statusCode, r.bodyBytes, placeholderUnder);
    } catch (_) {
      silent = true;
      return (null, false);
    }
  }

  /// Nothing came when a tile was last asked for, or not in the time there is for it: no internet, or
  /// hardly any. A saved map is not kept waiting then.
  bool silent = false;

  /// Something came again after nothing had (tiles_again.dart: a car's map asks for what it is missing).
  void Function()? onHeard;

  /// Whether [b] is a picture to its end, by the mark its kind ends with (near the end: some write a
  /// little behind it). A kind not known here is taken as it is.
  @visibleForTesting
  static bool wholePicture(Uint8List b) {
    final n = b.length;
    if (n < 16) return false;
    bool ends(List<int> mark) {
      for (var i = n - mark.length; i >= 0 && i >= n - 64; i--) {
        var k = 0;
        while (k < mark.length && b[i + k] == mark[k]) {
          k++;
        }
        if (k == mark.length) return true;
      }
      return false;
    }

    return switch ((b[0], b[1])) {
      (0xFF, 0xD8) => ends(const [0xFF, 0xD9]), // JPEG
      (0x89, 0x50) => ends(const [0x49, 0x45, 0x4E, 0x44]), // PNG
      (0x52, 0x49) => n >= 8 + (b[4] | b[5] << 8 | b[6] << 16 | b[7] << 24), // RIFF: WebP
      (0, 0) => false, // (a file as long as it was to be, with nothing in it)
      _ => true,
    };
  }

  /// What a tile response means; see _fetch. A placeholder is not a tile: never cached,
  /// the parent is enlarged instead.
  @visibleForTesting
  static (Uint8List?, bool) tileResponse(int status, Uint8List body, int placeholderUnder) {
    if (status == 404 || status == 204) return (null, true);
    if (status != 200) return (null, false);
    if (body.isEmpty || body.length < placeholderUnder || isEsriPlaceholder(body)) return (null, true);
    return (body, false);
  }

  Future<(int files, int bytes)> usage() async {
    var n = 0, b = 0;
    try {
      await for (final e in (await dir()).list(recursive: true)) {
        if (e is File) {
          n++;
          b += await e.length();
        }
      }
    } catch (_) {}
    return (n, b);
  }

  Future<void> clear() async {
    final d = await dir();
    if (await d.exists()) await d.delete(recursive: true);
    _dir = null;
  }

  /// Stores every tile of [bounds] from [zMin] to [zMax] (capped at [cap] tiles), for a
  /// map that works away from home. [progress] gets (done, total).
  Future<int> prefetch(
    String base,
    Map<String, String> headers,
    String layer,
    LatLngBoundsLike bounds,
    int zMin,
    int zMax, {
    int cap = 4000,
    void Function(int, int)? progress,
    bool Function()? cancelled,
  }) async {
    final jobs = prefetchJobs(layer, bounds, zMin, zMax, cap: cap);
    var done = 0, got = 0;
    for (var i = 0; i < jobs.length; i += 4) {
      if (cancelled?.call() == true) break;
      final batch = jobs.sublist(i, math.min(i + 4, jobs.length));
      await Future.wait(
        batch.map((j) async {
          final b = await get(base, headers, layer, j.$1, j.$2, j.$3, online: true, keep: true);
          if (b != null && await (await file(layer, j.$1, j.$2, j.$3)).exists()) got++; // (a full disk keeps none)
        }),
      );
      done += batch.length;
      progress?.call(done, jobs.length);
    }
    return got;
  }

  /// The tiles [prefetch] fetches: [zMin]..[zMax] clamped to the layer's deepest zoom (a
  /// view zoomed past it still saves the deepest tiles), at most [cap] in all.
  static List<(int, int, int)> prefetchJobs(String layer, LatLngBoundsLike bounds, int zMin, int zMax, {int cap = 4000}) {
    final top = layerById(layer).maxZoom;
    final z1 = math.min(zMax, top), z0 = math.min(zMin, z1);
    final jobs = <(int, int, int)>[];
    outer:
    for (var z = z0; z <= z1; z++) {
      final a = _xy(bounds.north, bounds.west, z), b = _xy(bounds.south, bounds.east, z);
      for (var x = a.$1; x <= b.$1; x++) {
        for (var y = a.$2; y <= b.$2; y++) {
          if (jobs.length >= cap) break outer;
          jobs.add((z, x, y));
        }
      }
    }
    return jobs;
  }

  static (int, int) _xy(double lat, double lon, int z) {
    final n = 1 << z;
    final x = ((lon + 180) / 360 * n).floor().clamp(0, n - 1);
    final r = lat * math.pi / 180;
    final y = ((1 - math.log(math.tan(r) + 1 / math.cos(r)) / math.pi) / 2 * n).floor().clamp(0, n - 1);
    return (x, y);
  }
}

class LatLngBoundsLike {
  const LatLngBoundsLike(this.north, this.south, this.east, this.west);
  final double north, south, east, west;
}

class DashboardTileProvider extends TileProvider {
  DashboardTileProvider({required this.base, required this.authHeaders, required this.layer, required this.online, this.again});
  final String base;
  final Map<String, String> authHeaders;
  final String layer;
  final bool online;

  /// Who asks again for what is only shown by a wider picture, for want of internet; null: nobody does.
  final TilesAgain? again;

  @override
  ImageProvider getImage(TileCoordinates coordinates, TileLayer options) => _TileImage(this, coordinates.z, coordinates.x, coordinates.y);
}

class _TileImage extends ImageProvider<_TileImage> {
  const _TileImage(this.p, this.z, this.x, this.y);
  final DashboardTileProvider p;
  final int z, x, y;

  @override
  Future<_TileImage> obtainKey(ImageConfiguration configuration) => SynchronousFuture(this);

  @override
  ImageStreamCompleter loadImage(_TileImage key, ImageDecoderCallback decode) => p.again != null && p.online
      ? _Sharpens(key, decode, p.again!)
      : MultiFrameImageStreamCompleter(codec: _load(decode).then((c) => c.$1), scale: 1);

  /// The picture, and whether it is a wider one's that this tile's own may still come for.
  Future<(ui.Codec, bool)> _load(ImageDecoderCallback decode) async {
    try {
      final (b, k) = await _find() ?? (throw StateError('no tile'));
      return k == 0 ? (await decode(await ui.ImmutableBuffer.fromUint8List(b)), false) : (await _enlarge(b, k), !TileCache.I.none(p.layer, z, x, y));
    } catch (_) {
      // asked for again the next time it comes on the map, not blank until the app is closed (the cache of
      // pictures keeps one that failed as one that is on its way; after this, as it may not have it yet)
      scheduleMicrotask(() => PaintingBinding.instance.imageCache.evict(this));
      rethrow;
    }
  }

  static const _ancestors = 6;

  /// How long a saved map waits for the layer's own picture before it shows its own: of this very tile,
  /// of a wider one, and with nothing heard from the internet (time to look at what is kept).
  static const _wait = Duration(milliseconds: 2500), _longer = Duration(seconds: 6), _hardly = Duration(milliseconds: 250);

  /// The picture of this tile, or of the nearest one over it, and how many zooms out that is: the
  /// layer's own, or a saved map's where that does not come, or only a wider one would.
  Future<(Uint8List, int)?> _find() async {
    final s = savedOn.contains(p.layer) ? await SavedMaps.I.find(z, x, y, up: _ancestors) : null;
    if (s == null) return _own(_ancestors);
    final (k, read) = s;
    if (k == 0 && p.layer == 'usgs-sat') {
      if (await read() case final b?) return (b, 0); // the very same picture
    }
    final c = TileCache.I;
    var own = _own(k);
    if (p.online) {
      final all = own;
      own = all.timeout(
        c.silent ? _hardly : (k == 0 ? _wait : _longer),
        onTimeout: () {
          c.silent = true;
          // it may still come: kept then, and shown the next time this tile is
          unawaited(all.then((b) => b == null ? null : PaintingBinding.instance.imageCache.evict(this, includeLive: false), onError: (_) => null));
          return null;
        },
      );
    }
    if (await own case final b?) return b;
    final b = await read();
    return b == null ? await _own(_ancestors) : (b, k);
  }

  // The layer's own picture. With none here (deeper than the imagery goes, a gap, or offline and not
  // stored): the nearest ancestor that exists, its matching corner enlarged, so zooming in keeps a
  // picture instead of going blank.
  Future<(Uint8List, int)?> _own(int up) async {
    for (var k = 0; k <= up && k <= z; k++) {
      final b = await TileCache.I.get(p.base, p.authHeaders, p.layer, z - k, x >> k, y >> k, online: p.online);
      if (b != null) return (b, k);
    }
    return null;
  }

  // The (x, y) corner of [bytes] at 2^k times, drawn smooth into a 256 px tile.
  Future<ui.Codec> _enlarge(Uint8List bytes, int k) async {
    final src = await (await ui.instantiateImageCodec(bytes)).getNextFrame();
    final img = src.image;
    final n = 1 << k;
    final w = img.width / n, h = img.height / n;
    final ox = (x % n) * w, oy = (y % n) * h;
    final rec = ui.PictureRecorder();
    ui.Canvas(rec).drawImageRect(
      img,
      ui.Rect.fromLTWH(ox, oy, w, h),
      const ui.Rect.fromLTWH(0, 0, 256, 256),
      ui.Paint()..filterQuality = ui.FilterQuality.high,
    );
    final out = await rec.endRecording().toImage(256, 256);
    final png = await out.toByteData(format: ui.ImageByteFormat.png);
    img.dispose();
    out.dispose();
    return ui.instantiateImageCodec(png!.buffer.asUint8List());
  }

  @override
  bool operator ==(Object other) => other is _TileImage && other.p.layer == p.layer && other.z == z && other.x == x && other.y == y;

  @override
  int get hashCode => Object.hash(p.layer, z, x, y);
}

/// A tile's picture on a map that asks again: shown by a wider one for want of internet, it is put right in
/// its place as soon as its own can be had.
class _Sharpens extends ImageStreamCompleter implements TileWide {
  _Sharpens(this.tile, this._decode, this._again) {
    addOnLastListenerRemovedCallback(() {
      _off = true;
      if (_again.gone(this)) _forget();
    });
    unawaited(_first());
  }

  final _TileImage tile;
  final ImageDecoderCallback _decode;
  final TilesAgain _again;
  bool _off = false; // the map

  // not kept as it is, blurred: had anew the next time it is on the map (the cache lets go of one no longer
  // on the screen by itself; told to as well it would do so twice)
  void _forget() => PaintingBinding.instance.imageCache.evict(tile, includeLive: false);

  Future<void> _first() async {
    try {
      final (codec, wide) = await tile._load(_decode);
      await _show(codec);
      if (wide) _off ? _forget() : _again.wide(this);
    } catch (e, s) {
      reportError(context: ErrorDescription('loading a map tile'), exception: e, stack: s, silent: true);
    }
  }

  Future<void> _show(ui.Codec codec) async {
    final f = await codec.getNextFrame();
    codec.dispose();
    _off ? f.image.dispose() : setImage(ImageInfo(image: f.image));
  }

  @override
  Future<bool> ask() async {
    final p = tile.p;
    try {
      final b = await TileCache.I.get(p.base, p.authHeaders, p.layer, tile.z, tile.x, tile.y, online: true);
      if (b == null) return TileCache.I.none(p.layer, tile.z, tile.x, tile.y);
      if (!_off) await _show(await _decode(await ui.ImmutableBuffer.fromUint8List(b)));
      return true;
    } catch (_) {
      return false;
    }
  }
}
