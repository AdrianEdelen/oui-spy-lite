// The area picked for a Recon's SD card map (lib/data/map_area.dart): its tiles and their order, how
// many, how big and how long it says it will be, how close in it can go, and where there are pictures.
// Made-up areas round 40 N, 100 W, in the middle of nowhere in particular.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/map_area.dart';
import 'package:ouispy_mesh/data/tile_pack.dart';
import 'package:ouispy_mesh/data/tiles.dart';

const field = MapArea(39.9, -100.2, 40.1, -99.9);

void main() {
  test('a place is in the tile tilepack.py puts it in', () {
    // (tilepack.py tile_xy's own answers)
    for (final (lat, lon, z, x, y) in const [
      (40.0, -100.0, 3, 1, 3), (40.0, -100.0, 10, 227, 387), (40.0, -100.0, 16, 14563, 24810), //
      (40.2, -99.7, 16, 14618, 24762), (21.3, -157.8, 16, 4041, 28797), (13.5, 144.8, 16, 59128, 30287), //
      (-14.3, -170.7, 16, 1693, 35398), (0.0, 0.0, 10, 512, 512),
    ]) {
      expect(tileAt(lat, lon, z), (x, y), reason: '$lat, $lon at $z');
    }
    expect(tileAt(89, 200, 4), (15, 0), reason: 'off the map: its edge');
  });

  test('the plan: every tile once, in the order of the file\'s keys', () {
    final p = TilePlan(field, 13);
    var last = -1;
    for (var i = 0; i < p.length; i++) {
      final (z, x, y) = p.tile(i);
      expect(p.placeOf(z, x, y), i);
      final k = tileKey(z, x, y);
      expect(k, greaterThan(last));
      last = k;
      expect(p.covered(z, x, y), isTrue);
    }
    expect(p.tiles, p.length, reason: 'all of it where there are pictures');
    // the first zooms are the whole world, then only the area
    expect([for (final s in p.spans.take(4)) s.count], [1, 4, 16, 64]);
    final (x0, y0) = tileAt(field.north, field.west, 13);
    final (x1, y1) = tileAt(field.south, field.east, 13);
    expect(p.spans.last.count, (x1 - x0 + 1) * (y1 - y0 + 1));
    expect(p.placeOf(13, x0 - 1, y0), -1);
    expect(p.placeOf(14, 0, 0), -1);
    // a tile's parent is always in the plan (what goes under a see-through one, what the Recon enlarges)
    for (var i = 1; i < p.length; i++) {
      final (z, x, y) = p.tile(i);
      expect(p.placeOf(z - 1, x >> 1, y >> 1), inInclusiveRange(0, i - 1));
    }
  });

  test('only where the imagery is: a frame over the coast, the border, half the world', () {
    // a frame over the lower 48's east edge (66.9 W): the part past it is not asked for
    final p = TilePlan(const MapArea(39, -68, 41, -60), 11);
    for (var i = 0; i < p.length; i++) {
      final (z, x, _) = p.tile(i);
      if (z > 8) expect(x, lessThanOrEqualTo(tileAt(40, -66.9, z).$1));
    }
    // two of the places at once, the sea between them left out
    final two = TilePlan(const MapArea(15, -90, 30, -60), 10);
    expect(two.tiles, lessThan(two.length));
    var n = 0;
    for (var i = 0; i < two.length; i++) {
      final (z, x, y) = two.tile(i);
      if (two.covered(z, x, y)) n++;
    }
    expect(n, two.tiles, reason: 'the count shown is the count asked for');
    expect(usgsImagery.has(field), isTrue);
    expect(usgsImagery.has(const MapArea(50, 0, 51, 1)), isFalse);
    // Alaska: pictures there are for looking at only
    expect(usgsImagery.has(const MapArea(61, -150, 62, -149)), isFalse);
    expect(TilePlan(const MapArea(45, -135, 62, -120), 10).spans.last.y0, greaterThanOrEqualTo(tileAt(49.5, 0, 10).$2));
  });

  test('its layer is the app\'s own, saved only as its terms allow', () {
    final l = layerById(usgsImagery.layer);
    expect(l.id, usgsImagery.layer);
    expect(l.url, startsWith('https://basemap.nationalmap.gov/'));
    expect(l.maxZoom, usgsImagery.maxZoom);
    expect(closest.last.$1, usgsImagery.maxZoom);
    expect(usgsImagery.terms, contains('U.S. Geological Survey'));
  });

  test('how big and how long: what was measured of the server, by zoom', () {
    final p = TilePlan(field, 16);
    // 480 tiles off six kinds of country, 2026-12-12: kB a tile at each zoom
    const measured = {8: 14.9, 10: 24.3, 11: 18.7, 12: 18.4, 13: 19.4, 14: 22.3, 15: 24.7, 16: 24.7};
    measured.forEach((z, kb) => expect(tileKb(z), closeTo(kb, 0.5)));
    final want = [for (final (z, s) in p.spans.indexed) s.count * (tileKb(z) * 1000 + 16)].reduce((a, b) => a + b);
    expect(p.bytes, closeTo(want, 1));
    expect(p.bytes / p.tiles, inInclusiveRange(20000, 26000));
    expect(p.seconds, closeTo(p.tiles / tilesPerS + p.bytes / cardBytesPerS, 0.001));
    // a zoom closer in is four times the tiles
    expect(TilePlan(field, 16).spans.last.count / TilePlan(field, 15).spans.last.count, closeTo(4, 0.3));
  });

  test('as close in as one map may go', () {
    expect(deepestZoom(field, 16), 16);
    expect(deepestZoom(field, 13), 13);
    const state = MapArea(37, -102, 40, -94.6);
    final z = deepestZoom(state, 16)!;
    expect(z, inInclusiveRange(12, 14));
    expect(TilePlan(state, z).tiles, lessThanOrEqualTo(usgsImagery.maxTiles));
    expect(TilePlan(state, z + 1).tiles, greaterThan(usgsImagery.maxTiles));
    // the whole country in one, and a frame round the whole world: still a map, and a small plan
    const all = MapArea(-80, -179.9, 80, 179.9);
    expect(deepestZoom(all, 16), inInclusiveRange(10, 11));
    expect(deepestZoom(const MapArea(24, -126, 50, -66), 16), 11);
  });

  test('said in plain words', () {
    expect(field.sizeText, '16 x 14 miles');
    expect(const MapArea(39.99, -100.01, 40.01, -99.99).sizeText, '1.1 x 1.4 miles');
    expect([for (final b in [900, 52000, 812e6, 999.6e6, 2.44e9, 128e9]) sizeText(b)], ['1 kB', '52 kB', '812 MB', '1.0 GB', '2.4 GB', '128 GB']);
    expect([for (final s in [3, 49, 61, 720, 3500, 4150, 7200]) waitText(s)], ['under a minute', 'under a minute', '2 min', '12 min', '59 min', '1 h 10 min', '2 h']);
    expect([for (final n in [7, 999, 1000, 45210, 1234567]) countText(n)], ['7', '999', '1,000', '45,210', '1,234,567']);
    expect(feetPerDot(40, 16), closeTo(6, 0.1));
    expect(closeName(16), 'Houses');
  });

  test('a name as a file\'s on any card', () {
    expect(fileBase('Home'), 'home');
    expect(fileBase('  Lake & the Hills, 2026! '), 'lake-the-hills-2026');
    expect(fileBase('a/b\\c:d*e?f"g<h>i|j'), 'a-b-c-d-e-f-g-h-i-j');
    expect(fileBase('..'), 'map');
    expect(fileBase('Ünïcode'), 'n-code');
    expect(fileBase('a name much too long for a small screen'), 'a-name-much-too-long-for');
    for (final n in ['Home', 'x' * 99, '???', '- -']) {
      expect(fileBase(n), matches(RegExp(r'^[a-z0-9][a-z0-9-]{0,23}$')));
    }
  });

  test('kept and read back', () {
    final a = MapArea.fromJson({...field.toJson()});
    expect((a.south, a.west, a.north, a.east), (field.south, field.west, field.north, field.east));
  });
}
