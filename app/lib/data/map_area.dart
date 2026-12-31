// An area picked on the map, as the tiles of a map file for a Recon's SD card (map_maker.dart makes
// it): which tiles, in the order the file holds them, how many, about how big and how long. And where
// the pictures come from: who gives them, where they cover, how close in they go.
import 'dart:math' as math;

/// A box on the map, in degrees.
class MapArea {
  const MapArea(this.south, this.west, this.north, this.east);
  MapArea.fromJson(Map<String, dynamic> j)
    : south = (j['s'] as num).toDouble(),
      west = (j['w'] as num).toDouble(),
      north = (j['n'] as num).toDouble(),
      east = (j['e'] as num).toDouble();
  final double south, west, north, east;

  Map<String, double> toJson() => {'s': south, 'w': west, 'n': north, 'e': east};

  bool get valid => north > south && east > west;

  bool overlaps(MapArea o) => south < o.north && o.south < north && west < o.east && o.west < east;

  MapArea _meet(MapArea o) => MapArea(math.max(south, o.south), math.max(west, o.west), math.min(north, o.north), math.min(east, o.east));
  MapArea _join(MapArea o) => MapArea(math.min(south, o.south), math.min(west, o.west), math.max(north, o.north), math.max(east, o.east));

  static const _mileDeg = 69.055; // miles in a degree of latitude

  /// How far it goes across (along its middle) and down, in miles.
  double get milesAcross => (east - west) * _mileDeg * math.cos((north + south) / 2 * math.pi / 180);
  double get milesDown => (north - south) * _mileDeg;

  /// "24 x 18 miles"; under ten with a decimal.
  String get sizeText {
    String m(double v) => v < 10 ? v.toStringAsFixed(1) : '${v.round()}';
    return '${m(milesAcross)} x ${m(milesDown)} miles';
  }
}

/// Where the pictures come from. Only who lets anyone keep the pictures offline belongs here:
/// look for the terms before adding one ([terms] says what was read, and when).
class Imagery {
  const Imagery({
    required this.layer,
    required this.name,
    required this.maxZoom,
    required this.wideZoom,
    required this.covers,
    required this.coversText,
    required this.maxTiles,
    required this.terms,
  });

  /// Its map layer in the app (tiles.dart), whose tiles these are.
  final String layer;
  final String name;

  /// How close in it goes, and the zoom down to which it has the whole world.
  final int maxZoom, wideZoom;

  /// The boxes it has pictures in, closer than [wideZoom]; apart from each other.
  final List<MapArea> covers;

  /// Where that is, in words: "They cover ...".
  final String coversText;

  /// The most tiles in one map: what its server lets one export take.
  final int maxTiles;
  final String terms;

  bool has(MapArea a) => covers.any(a.overlaps);

  /// The part of [a] round what it has pictures of there; [a] itself when it has none.
  MapArea within(MapArea a) {
    MapArea? out;
    for (final b in covers) {
      if (!a.overlaps(b)) continue;
      final m = a._meet(b);
      out = out == null ? m : out._join(m);
    }
    return out ?? a;
  }
}

/// The National Map's imagery (USGS), in the public domain: "Map services and data downloaded from
/// The National Map are free and in the public domain" (usgs.gov FAQ, read 2026-12-12); its service
/// says tiles may be exported, 100,000 at a time. The United States only, down to zoom 16; the zooms
/// out to 8 are the whole world. Not Alaska: the service's own words are that its Alaska pictures are
/// there to look at, their licence not letting them be downloaded, so no tile of them is asked for.
const usgsImagery = Imagery(
  layer: 'usgs-sat',
  name: 'USGS The National Map',
  maxZoom: 16,
  wideZoom: 8,
  maxTiles: 100000,
  covers: [
    MapArea(24.4, -125.0, 49.5, -66.9), // the lower 48
    MapArea(18.8, -160.6, 22.4, -154.7), // Hawaii
    MapArea(17.6, -68.0, 18.6, -64.5), // Puerto Rico, the US Virgin Islands
    MapArea(13.1, 144.5, 20.6, 146.2), // Guam, the Northern Marianas
    MapArea(-14.7, -171.2, -10.9, -168.0), // American Samoa
  ],
  coversText: 'the lower 48 states, Hawaii, Puerto Rico and the US islands, not Alaska',
  terms: 'Map services and data available from U.S. Geological Survey, National Geospatial Program. In the public domain: free to keep and use.',
);

/// The zooms a map can go in to, the closest ones each with what shows there.
const closest = <(int, String)>[
  (10, 'Cities and lakes'),
  (11, 'Towns'),
  (12, 'Main roads'),
  (13, 'Roads'),
  (14, 'Streets'),
  (15, 'Buildings'),
  (16, 'Houses'),
];

String closeName(int zoom) => closest.firstWhere((c) => c.$1 == zoom, orElse: () => (zoom, 'Zoom $zoom')).$2;

/// Feet on the ground to a dot of the picture, at [zoom] where [lat] is.
double feetPerDot(double lat, int zoom) => 156543.03392 * math.cos(lat * math.pi / 180) / (1 << zoom) * 3.28084;

/// The tile a place is in at [z], as every slippy map counts them.
(int, int) tileAt(double lat, double lon, int z) {
  final n = 1 << z;
  final r = lat.clamp(-85.05112878, 85.05112878) * math.pi / 180;
  final x = ((lon + 180) / 360 * n).floor(), y = ((1 - math.log(math.tan(r) + 1 / math.cos(r)) / math.pi) / 2 * n).floor();
  return (x.clamp(0, n - 1), y.clamp(0, n - 1));
}

/// The tiles of one zoom: [x0]..[x1] across, [y0]..[y1] down. [from]: its first one's place in the plan.
class TileSpan {
  const TileSpan(this.z, this.x0, this.y0, this.x1, this.y1, [this.from = 0]);

  static TileSpan of(MapArea a, int z, [int from = 0]) {
    final (x0, y0) = tileAt(a.north, a.west, z);
    final (x1, y1) = tileAt(a.south, a.east, z);
    return TileSpan(z, x0, y0, x1, y1, from);
  }

  final int z, x0, y0, x1, y1, from;
  int get wide => x1 - x0 + 1;
  int get high => y1 - y0 + 1;
  int get count => wide * high;
  bool holds(int x, int y) => x >= x0 && x <= x1 && y >= y0 && y <= y1;

  /// How many of its tiles are in [o] too.
  int shared(TileSpan o) {
    final w = math.min<int>(x1, o.x1) - math.max<int>(x0, o.x0) + 1, h = math.min<int>(y1, o.y1) - math.max<int>(y0, o.y0) + 1;
    return w <= 0 || h <= 0 ? 0 : w * h;
  }
}

/// Every tile of an area down to a zoom, in the order a map file holds them: by zoom, then x, then
/// y. The first few zooms are the whole world, so the Recon's map has something round the area when
/// it is zoomed out, and not one lit square in the dark.
class TilePlan {
  TilePlan(this.area, this.zoom, {this.imagery = usgsImagery}) {
    final box = imagery.within(area);
    var at = 0;
    for (var z = 0; z <= zoom; z++) {
      final n = 1 << z;
      final s = z <= worldZoom ? TileSpan(z, 0, 0, n - 1, n - 1, at) : TileSpan.of(box, z, at);
      spans.add(s);
      _covers.add(z <= imagery.wideZoom ? const [] : [for (final b in imagery.covers) TileSpan.of(b, z)]);
      at += s.count;
    }
    length = at;
    wanted = [
      for (var z = 0; z <= zoom; z++) z <= imagery.wideZoom ? spans[z].count : _covers[z].fold(0, (n, c) => n + spans[z].shared(c)),
    ];
  }

  /// The zooms out to here are the whole world (85 tiles in all).
  static const worldZoom = 3;

  final MapArea area;
  final int zoom;
  final Imagery imagery;
  final spans = <TileSpan>[];
  final _covers = <List<TileSpan>>[];

  /// Every place in the plan, and how many of them the imagery may have, by zoom.
  late final int length;
  late final List<int> wanted;

  /// The tiles there are to ask for.
  late final int tiles = wanted.fold(0, (a, b) => a + b);

  /// The tile at place [i]: zoom, x, y.
  (int, int, int) tile(int i) {
    var z = zoom;
    while (spans[z].from > i) {
      z--;
    }
    final s = spans[z], k = i - s.from;
    return (z, s.x0 + k ~/ s.high, s.y0 + k % s.high);
  }

  /// The place of a tile, or -1 when it is not in the plan.
  int placeOf(int z, int x, int y) {
    if (z < 0 || z > zoom || !spans[z].holds(x, y)) return -1;
    final s = spans[z];
    return s.from + (x - s.x0) * s.high + (y - s.y0);
  }

  /// Whether the imagery may have this tile.
  bool covered(int z, int x, int y) => z <= imagery.wideZoom || _covers[z].any((c) => c.holds(x, y));

  /// About how big the map file comes out, in bytes.
  late final int bytes = [for (final (z, n) in wanted.indexed) n * (tileKb(z) * 1000 + 16)].fold(0.0, (a, b) => a + b).round();

  /// About how long it takes, in seconds: getting the tiles, then writing the card.
  late final double seconds = tiles / tilesPerS + bytes / cardBytesPerS;
}

/// A tile's size at [z] on average, in kB, measured over 480 of the USGS's across the country
/// (2026-12-12; a place's own run 16 to 30 at the closest zooms, by what is there).
double tileKb(int z) => switch (z) {
  < 8 => 12,
  8 => 15,
  9 => 20,
  10 => 24.5,
  11 || 12 => 18.5,
  13 => 19.5,
  14 => 22.5,
  _ => 25,
};

/// What getting the tiles and writing the card go at, for the guess before it starts: the first as
/// measured over four connections, the second a plain card in a USB reader. Once it runs the time
/// left is worked out from how it is going.
const tilesPerS = 22.0, cardBytesPerS = 12e6;

/// The closest zoom [a] can go in to and stay within what one map may take, at most [want]; null when
/// even the widest is too much.
int? deepestZoom(MapArea a, int want, {Imagery imagery = usgsImagery}) {
  for (var z = math.min(want, imagery.maxZoom); z >= closest.first.$1; z--) {
    if (TilePlan(a, z, imagery: imagery).tiles <= imagery.maxTiles) return z;
  }
  return null;
}

/// A size as a card's is printed: "812 MB", "2.4 GB".
String sizeText(num bytes) => bytes >= 999.5e6
    ? '${(bytes / 1e9).toStringAsFixed(bytes < 99.5e9 ? 1 : 0)} GB'
    : (bytes >= 1e6 ? '${(bytes / 1e6).round()} MB' : '${math.max(1, (bytes / 1e3).round())} kB');

/// A time to wait, roughly: "under a minute", "12 min", "1 h 10 min".
String waitText(num seconds) {
  if (seconds < 50) return 'under a minute';
  final m = (seconds / 60).ceil();
  if (m < 60) return '$m min';
  final five = (m / 5).round() * 5;
  return five % 60 == 0 ? '${five ~/ 60} h' : '${five ~/ 60} h ${five % 60} min';
}

/// A count with its thousands apart: 12,340.
String countText(int n) => '$n'.replaceAllMapped(RegExp(r'(\d)(?=(\d{3})+$)'), (m) => '${m[1]},');

/// A map's name as its file's on the card: plain small letters, digits and dashes, short.
String fileBase(String name) {
  final s = name.toLowerCase().replaceAll(RegExp('[^a-z0-9]+'), '-').replaceAll(RegExp(r'^-+|-+$'), '');
  final cut = s.length > 24 ? s.substring(0, 24).replaceAll(RegExp(r'-+$'), '') : s;
  return cut.isEmpty ? 'map' : cut;
}
