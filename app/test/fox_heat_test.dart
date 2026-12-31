// The hunt's heat as small hexagons (views/fox_heat.dart) with the yagi's spins as fans
// (data/fox_spin.dart). The user: "Heat map needs to be better. Square is way too big think about
// when we spin with a yagi we get heatmap and smaller hexagons that fill in", and "So the idea is
// we spin then walk. Can be kind of hybrid". The axial grid and its size against the zoom; a walk
// filling in a band; a spin pointing north lighting the hexagons north of it and none south; two
// spins' fans meeting where their bearings cross, the newest strongest; no fan without true
// north; the newest spin's own headings turned to true; the walk's hexagons standing out where the
// spins agree; the cap; no grid worked out again each frame; the way to walk after a spin; one
// best guess from the walk and the spins. Then (the user: "The hexagons should be individual
// heatmapped as we spin and walk, builds as we go too", and "Based on rssi"): each hexagon its own
// readings' RSSI on the ramp, absolute, neighbours with their own colours; the band only filling
// in, lighter, never over a hexagon heard in; a new second patched into its hexagon and its band
// alone, at once, no grid worked out again; the spin under way lighting only its headings so far;
// many seconds patched in, each cheap. Made-up places throughout.
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart' show LatLng;
import 'package:ouispy_mesh/data/blue_modes.dart' show FoxGeo, FoxSweep;
import 'package:ouispy_mesh/data/fox_hunt.dart';
import 'package:ouispy_mesh/data/fox_spin.dart';
import 'package:ouispy_mesh/data/fox_track.dart';
import 'package:ouispy_mesh/views/fox_heat.dart';
import 'package:ouispy_mesh/theme.dart' show C;
import 'package:ouispy_mesh/views/fox_map.dart';

const _lat0 = 10.0, _lon0 = 20.0, _ky = 110540.0;
final _kx = 111320 * math.cos(_lat0 * math.pi / 180);

/// A second of the walk [x], [y] metres east and north of (_lat0, _lon0).
FoxPt _at(double x, double y, double rssi, {int n = 1, double ts = 1000}) => FoxPt(ts: ts, lat: _lat0 + y / _ky, lon: _lon0 + x / _kx, rssi: rssi, n: n);

/// (x, y) metres east and north of (_lat0, _lon0) for a place.
(double, double) _xy(double lat, double lon) => ((lon - _lon0) * _kx, (lat - _lat0) * _ky);

/// A spin at [x], [y] metres from (_lat0, _lon0) with its strongest bearing [brg] (true).
FoxSpin _spin(double x, double y, double brg, {double weight = 1, int width = 30}) =>
    FoxSpin(lat: _lat0 + y / _ky, lon: _lon0 + x / _kx, brg: brg, lobe: foxLineLobe(brg, width), weight: weight);

/// FOXGEO with [lines] ((x, y, brg or null)), north known or not.
FoxGeo _geo(List<(double, double, double?)> lines, {bool north = true, double? trueBearing}) => FoxGeo({
  'pos': true,
  'lat': _lat0,
  'lon': _lon0,
  'north': north,
  'how': 'walk',
  'north_age': 10,
  'true_bearing': ?trueBearing,
  'lines': [
    for (final (x, y, b) in lines) {'lat': _lat0 + y / _ky, 'lon': _lon0 + x / _kx, 'brg': b, 'width': 30, 'q': 'GOOD', 'ago': 5},
  ],
}, 0);

void main() {
  group('the grid: axial hexagons, small zoomed in, never under 8 px', () {
    test('a point in its hexagon, the hexagon\'s middle back where it is, its six round it a hexagon away', () {
      const a = 4.0;
      for (final (q, r) in [(0, 0), (3, -2), (-5, 7), (12, 1)]) {
        final (x, y) = foxHexMid(q, r, a);
        expect(foxHexOf(x, y, a), (q, r), reason: 'the middle of ($q, $r)');
        // anywhere within its inner circle
        for (var k = 0; k < 12; k++) {
          final t = k * math.pi / 6;
          expect(foxHexOf(x + 1.9 * math.cos(t), y + 1.9 * math.sin(t), a), (q, r));
        }
        for (final (dq, dr) in foxHexRound) {
          final (nx, ny) = foxHexMid(q + dq, r + dr, a);
          expect(math.sqrt((nx - x) * (nx - x) + (ny - y) * (ny - y)), closeTo(a, 1e-9), reason: 'next door: one across away');
        }
      }
    });

    test('1 m across zoomed in close, coarser zoomed out, never under 3 px on the screen at any zoom', () {
      expect(foxHexM, 1.0);
      expect(foxHexMinPx, 3.0);
      expect(foxHexAcross(21, _lat0), foxHexM);
      expect(foxHexAcross(19, _lat0), foxHexM);
      // past that the 3 px floor: about 1.8 m at zoom 18, 3.5 m at 17, 7 m at 16, 14 m at 15
      expect(foxHexAcross(18, _lat0), closeTo(3 / foxPxPerM(18, _lat0), 1e-9));
      expect(foxHexAcross(18, _lat0), inInclusiveRange(1.6, 2.0));
      expect(foxHexAcross(17, _lat0), inInclusiveRange(3.3, 3.7));
      double last = 0;
      for (var z = foxHeatMaxZoom; z >= foxHeatMinZoom; z--) {
        final a = foxHexAcross(z, _lat0);
        expect(a, greaterThanOrEqualTo(last), reason: 'zoom $z: no finer than a deeper zoom');
        last = a;
        // a map anywhere from this zoom to the next draws this grid: never under 8 px
        expect(a * foxPxPerM(z.toDouble(), _lat0), greaterThanOrEqualTo(foxHexMinPx - 1e-9), reason: 'zoom $z');
      }
      expect(foxHexAcross(15, _lat0), greaterThan(10), reason: 'zoomed out: tens of metres');
      final heat = FoxHeat.of([_at(0, 0, -60)]);
      expect(heat.at(17.9).zoom, 17, reason: 'a fraction of a zoom: the whole zoom under it');
      expect(heat.at(17.9).across, foxHexAcross(17, _lat0));
      expect(heat.at(30).zoom, foxHeatMaxZoom);
      expect(heat.at(1).zoom, foxHeatMinZoom);
    });
  });

  group('the walk: each hexagon its own readings, its band filled in round it, lighter', () {
    test('one second: its own hexagon measured, the rings round it out to its band filled in, lighter, each its RSSI on the ramp', () {
      final lv = FoxHeat.of([_at(0, 0, -60, n: 2)]).at(21);
      expect(foxHexBandRings(foxHexM), 2, reason: '2 m either side on 1 m hexagons');
      expect(lv.measured, hasLength(1), reason: 'the one it was heard in');
      expect(lv.fills, hasLength(6 + 12), reason: 'its band, filled in');
      expect(lv.fans, isEmpty);
      final m = lv.measured.single;
      expect((m.q, m.r, m.across), (0, 0, foxHexM));
      expect(m.rssi, closeTo(-60, 1e-9));
      expect(m.color.toARGB32(), foxRssiColor(-60).withValues(alpha: foxHeatAlpha).toARGB32(), reason: 'its RSSI on the ramp');
      for (final h in lv.fills) {
        expect(h.rssi, closeTo(-60, 1e-9));
        expect(h.color.toARGB32(), foxRssiColor(-60).withValues(alpha: foxFillAlpha).toARGB32(), reason: 'the same colour, lighter: secondary');
      }
      expect(foxFillAlpha, lessThan(foxHeatAlpha));
    });

    test('two seconds a hexagon apart: each hexagon its own reading, the one between them filled in with their mean in mW', () {
      // east along the first row of the grid: (0, 0) and (2, 0); (1, 0) between, round both
      final (x2, y2) = foxHexMid(2, 0, foxHexM);
      final lv = FoxHeat.of([_at(0, 0, -50), _at(x2, y2, -80)]).at(21);
      final mid = lv.fills.firstWhere((h) => (h.q, h.r) == (1, 0));
      double mw(double d) => math.pow(10, d / 10).toDouble();
      expect(mid.rssi, closeTo(10 * math.log((mw(-50) + mw(-80)) / 2) / math.ln10, 1e-6), reason: 'each a ring away: their weights the same');
      expect(lv.measured.firstWhere((h) => (h.q, h.r) == (0, 0)).rssi, closeTo(-50, 1e-9), reason: 'its own alone, never averaged flat');
      expect(lv.measured.firstWhere((h) => (h.q, h.r) == (2, 0)).rssi, closeTo(-80, 1e-9));
    });

    test('a straight walk fills in a band along its path, three hexagons wide, not single dots', () {
      final pts = [for (var i = 0; i <= 50; i++) _at(i * 1.3, 0, -70)];
      final lv = FoxHeat.of(pts).at(21);
      // every hexagon within a few metres of the path heated, none far off it
      final walk = [...lv.measured, ...lv.fills];
      final near = walk.where((h) => _xy(h.lat, h.lon).$2.abs() < 4).length;
      expect(near, greaterThan(16 * 2), reason: 'a band');
      for (final h in walk) {
        expect(_xy(h.lat, h.lon).$2.abs(), lessThan(foxHexBandM + foxHexM), reason: 'nothing far off the walk');
      }
      expect(lv.measured.length, greaterThan(40), reason: 'the path itself heard, hexagon by hexagon');
    });
  });

  group('the spins, inferred: each a fan out from where it was taken', () {
    test('a spin pointing north lights the hexagons north of it, none south of it', () {
      final lv = FoxHeat.of(const [], spins: [_spin(0, 0, 0)]).at(17);
      expect(lv.inferred, isNotEmpty);
      expect(lv.measured, isEmpty);
      for (final h in lv.inferred) {
        final (x, y) = _xy(h.lat, h.lon);
        expect(y, greaterThan(-lv.fanAcross), reason: 'north of the spin, never south ($x, $y)');
        expect(h.kind, FoxHexKind.fan, reason: 'inferred, not measured');
        expect(h.rssi, isNotNull, reason: 'what its headings heard');
      }
      final best = lv.inferred.reduce((a, b) => a.fan >= b.fan ? a : b);
      final (bx, by) = _xy(best.lat, best.lon);
      expect(by, greaterThan(0));
      expect(bx.abs(), lessThan(by * math.tan(foxBeamDeg * math.pi / 180) + lv.fanAcross), reason: 'within its beam');
      // out to its reach, fading at its end
      final far = lv.inferred.map((h) => _xy(h.lat, h.lon).$2).reduce(math.max);
      expect(far, lessThan(foxFanM + lv.fanAcross));
      expect(far, greaterThan(foxFanM * 0.8));
    });

    test('lighter than the walk, the same ramp: one family, the spins\' under the walk\'s', () {
      final lv = FoxHeat.of([_at(0, 0, -60)], spins: [_spin(0, 0, 0)]).at(17);
      for (final h in lv.fans) {
        expect(h.color.a, lessThanOrEqualTo(foxFanAlpha1 + 1e-6), reason: 'see-through more than the walk\'s');
        expect(h.color.withValues(alpha: 1).toARGB32(), foxRssiColor(h.rssi!).withValues(alpha: 1).toARGB32(), reason: 'what its headings heard, on the walk\'s ramp');
      }
      for (final h in lv.measured) {
        expect(h.color.a, greaterThanOrEqualTo(foxHeatAlpha - 1e-6));
      }
      // drawn first: under the walk's in the one batch
      final firstWalk = lv.hexes.indexWhere((h) => h.measured);
      expect(lv.hexes.sublist(0, firstWalk).every((h) => !h.measured), isTrue);
    });

    test('two spins: their fans meet where their bearings cross, brightest there; the newest counts most', () {
      // one 200 m west pointing east, the newer 200 m south pointing north: they cross at (0, 0)
      final older = _spin(-200, 0, 90, weight: 0.5), newer = _spin(0, -200, 0);
      final lv = FoxHeat.of(const [], spins: [newer, older]).at(16);
      final best = lv.inferred.reduce((a, b) => a.fan >= b.fan ? a : b);
      final (bx, by) = _xy(best.lat, best.lon);
      expect(math.sqrt(bx * bx + by * by), lessThan(60), reason: 'where the two meet: ($bx, $by)');
      expect(best.fan, closeTo(1, 1e-9));
      // each alone: the newer reads stronger than the older
      double along(double x, double y) => lv.inferred.where((h) {
        final (hx, hy) = _xy(h.lat, h.lon);
        return (hx - x).abs() < lv.fanAcross && (hy - y).abs() < lv.fanAcross;
      }).fold(0.0, (m, h) => math.max(m, h.fan));
      expect(along(0, -120), greaterThan(along(-120, 0)), reason: 'the newest spin, the one being walked, strongest');
      expect(along(-120, 0), greaterThan(0), reason: 'the older one still there, lighter');
    });

    test('no true north: no fan, never one pointing the wrong way', () {
      expect(foxSpins(_geo([(0, 0, null), (50, 0, null)], north: false), null), isEmpty);
      final scene = FoxScene(geo: _geo([(0, 0, null)], north: false), spins: foxSpins(_geo([(0, 0, null)], north: false), null));
      expect(scene.spins, isEmpty);
      expect(foxHeatOf(scene).isEmpty, isTrue);
      // with north, the newest first, each older one half as strong (never under the floor)
      final spins = foxSpins(_geo([(0, 0, 10), (30, 0, null), (60, 0, 20), (90, 0, 30)]), null);
      expect([for (final s in spins) s.brg], [30, 20, 10], reason: 'the one with no north left out');
      expect([for (final s in spins) s.weight], [1, 0.5, 0.25]);
      expect(foxSpins(_geo([for (var i = 0; i < 6; i++) (i * 10.0, 0, 0)]), null).last.weight, foxSpinMinW);
    });

    test('the newest spin\'s own headings, turned to true by its bearing', () {
      // the Recon faced north-ish as it started; its best heading 90 deg from there was 10 deg true
      final bins = List<int?>.generate(72, (i) => -90 + (30 * math.exp(-0.5 * math.pow((((i + 0.5) * 5 - 90) / 12), 2))).round());
      final sweep = FoxSweep({'state': 'done', 'fix': true, 'bearing': 90, 'bins': bins}, 0);
      final geo = _geo([(0, 0, 10)], trueBearing: 10);
      final s = foxSpins(geo, sweep).single;
      expect(s.bins, isTrue, reason: 'its own headings');
      final top = s.lobe.reduce((a, b) => a.$2 >= b.$2 ? a : b);
      expect(foxTurn(10, top.$1).abs(), lessThan(5), reason: 'its strongest heading, true');
      expect(s.toward(10), greaterThan(0.85));
      expect(s.toward(190), lessThan(0.1), reason: 'the way behind it: next to nothing');
      // north not known: its line's lobe alone, or none at all
      expect(foxSweepLobe(_geo([(0, 0, 10)], north: false, trueBearing: 10), sweep, 10), isNull);
    });

    test('a walk\'s hexagon the spins agree with stands out: more opaque than one they do not', () {
      final lv = FoxHeat.of([_at(0, 80, -50), _at(80, -80, -50)], spins: [_spin(0, 0, 0)]).at(19);
      FoxHex walkAt(double x, double y) => lv.measured.reduce((a, b) {
        final (ax, ay) = _xy(a.lat, a.lon);
        final (bx, by) = _xy(b.lat, b.lon);
        return (ax - x).abs() + (ay - y).abs() <= (bx - x).abs() + (by - y).abs() ? a : b;
      });
      final inFan = walkAt(0, 80), outside = walkAt(80, -80);
      expect(inFan.color.a, greaterThan(outside.color.a + 0.15), reason: 'strong here and in the fan');
      expect(outside.color.a, closeTo(foxHeatAlpha, 1e-6));
    });
  });

  group('fast: a cap, and nothing worked out again each frame', () {
    testWidgets('tens of thousands of fine hexagons: a long walk on 1 m hexagons, worked out and drawn in one batch, timed', (t) async {
      // a 7 km walk zig-zagging, a second every 1.3 m: on 1 m hexagons, a band five wide
      final pts = [for (var i = 0; i < 5400; i++) _at((i % 600) * 1.3, (i ~/ 600) * 30.0, -70 + (i % 37) / 3)];
      final sw = Stopwatch()..start();
      final lv = FoxHeat.of(pts).at(21);
      final built = sw.elapsedMilliseconds;
      final n = lv.cells;
      expect(lv.across, foxHexM, reason: 'no coarser for a long walk');
      expect(lv.measured.length + lv.fills.length, n);
      expect(n, greaterThan(20000));
      expect(n, lessThanOrEqualTo(foxHexCap));
      // drawn as a frame draws it: one drawVertices, then rasterised
      final heat = FoxHeat.of(pts);
      final level = heat.at(21);
      final s = 256.0 * (1 << 21);
      sw.reset();
      final rec = ui.PictureRecorder();
      final canvas = Canvas(rec);
      canvas.translate(-heat.ox * s + 500, -heat.oy * s + 500);
      canvas.scale(s / (256.0 * (1 << 22)));
      canvas.drawVertices(level.vertices!, BlendMode.dst, Paint());
      final pic = rec.endRecording();
      final recorded = sw.elapsedMicroseconds;
      sw.reset();
      final img = await t.runAsync(() => pic.toImage(1000, 1000));
      final raster = sw.elapsedMilliseconds;
      img!.dispose();
      pic.dispose();
      debugPrint('fox heat: $n hexagons ${lv.across} m across, worked out in $built ms, a frame records them in $recorded us, rasterised (1000 x 1000, software) in $raster ms');
      expect(built, lessThan(4000), reason: 'worked out once, off the frame');
    });

    test('a walk too long for its hexagons goes on coarser ones, never more than the cap', () {
      // a 10 km zig-zag, a second every 2 m
      final pts = [for (var i = 0; i < 5000; i++) _at((i % 250) * 2.0 + (i ~/ 250) * 40.0, (i ~/ 250) * 25.0, -70)];
      final lv = FoxHeat.of(pts).at(21);
      expect(lv.measured.length, lessThanOrEqualTo(foxHexCap));
      expect(lv.across, greaterThan(foxHexM), reason: 'coarser hexagons');
      // fans too: many spins far apart
      final spins = [for (var i = 0; i < 8; i++) _spin(i * 400.0, 0, i * 45.0, weight: i == 0 ? 1 : 0.2)];
      final fl = FoxHeat.of(const [], spins: spins).at(21);
      expect(fl.inferred.length, lessThanOrEqualTo(foxHexCap));
      expect(fl.fanAcross, greaterThan(foxHexM));
    });

    testWidgets('on the map: the grid worked out once for its zoom, the same batch drawn frame after frame while it pans', (t) async {
      final pts = [for (var i = 0; i < 60; i++) _at(i * 1.3, math.sin(i / 8) * 20, -60 - i / 3)];
      final scene = FoxScene(pts: pts, spins: [_spin(-30, -30, 45)]);
      final heat = foxHeatOf(scene);
      expect(identical(foxHeatOf(scene), heat), isTrue, reason: 'kept with the walk');
      final ctl = MapController();
      await t.pumpWidget(
        MaterialApp(
          home: SizedBox(
            width: 400,
            height: 600,
            child: FlutterMap(
              mapController: ctl,
              options: const MapOptions(initialCenter: LatLng(_lat0, _lon0), initialZoom: 18.4),
              children: [FoxHeatLayer(scene)],
            ),
          ),
        ),
      );
      await t.pump();
      await t.pump(const Duration(milliseconds: 1));
      expect(heat.builds, 1, reason: 'one grid for the zoom on view, worked out after the frame that wanted it');
      final v = heat.at(18.4).vertices;
      expect(v, isNotNull);
      for (var i = 0; i < 20; i++) {
        ctl.move(LatLng(_lat0 + i * 0.00001, _lon0), 18.4 + i * 0.02);
        await t.pump(const Duration(milliseconds: 16));
      }
      expect(heat.builds, 1, reason: 'panned and zoomed within the zoom: nothing worked out again');
      expect(identical(heat.at(18.7).vertices, v), isTrue);
      ctl.move(const LatLng(_lat0, _lon0), 16.2);
      await t.pump();
      expect(heat.builds, 1, reason: 'not in the frame: the nearest grid drawn meanwhile');
      await t.pump(const Duration(milliseconds: 1));
      expect(heat.builds, 2, reason: 'a zoom further out: its own grid, once, just after');
      ctl.move(const LatLng(_lat0, _lon0), 18.1);
      await t.pump();
      expect(heat.builds, 2, reason: 'back: the one it had');
      // the same walk's heat is kept; new spins work its grids out again
      expect(identical(foxHeatOf(FoxScene(pts: pts, spins: [_spin(-30, -30, 45)])), heat), isTrue);
      final b = heat.builds;
      expect(identical(foxHeatOf(FoxScene(pts: pts, spins: [_spin(-30, -30, 90)])), heat), isTrue, reason: 'the same walk');
      heat.at(18.4);
      expect(heat.builds, greaterThan(b), reason: 'a new spin: worked out again');
      await t.pump(const Duration(milliseconds: 1)); // (its patch's own turn, after the frame)
    });
  });

  group('each hexagon its own RSSI, built as it goes', () {
    test('neighbouring hexagons with different readings: different colours, each its own RSSI on the ramp', () {
      final (x1, y1) = foxHexMid(1, 0, foxHexM);
      final lv = FoxHeat.of([_at(0, 0, -45), _at(x1, y1, -85)]).at(21);
      final a = lv.measured.firstWhere((h) => (h.q, h.r) == (0, 0)), b = lv.measured.firstWhere((h) => (h.q, h.r) == (1, 0));
      expect(a.rssi, closeTo(-45, 1e-9));
      expect(b.rssi, closeTo(-85, 1e-9), reason: 'next door, its own');
      expect(a.color.toARGB32(), isNot(b.color.toARGB32()), reason: 'a real gradient, not one even blob');
      expect(a.color.toARGB32(), foxRssiColor(-45).withValues(alpha: foxHeatAlpha).toARGB32());
      expect(b.color.toARGB32(), foxRssiColor(-85).withValues(alpha: foxHeatAlpha).toARGB32());
    });

    test('the same RSSI, the same colour, whatever else is on the map: absolute, never stretched to the walk', () {
      final alone = FoxHeat.of([_at(0, 0, -60)]).at(21).measured.single;
      final crowd = FoxHeat.of([_at(0, 0, -60), _at(30, 0, -40), _at(-30, 0, -95), _at(0, 30, -75)]).at(21).measured.firstWhere((h) => (h.q, h.r) == (0, 0));
      expect(crowd.color.toARGB32(), alone.color.toARGB32(), reason: '-60 reads as -60');
      // a walk all weak stays in the weak colours
      final weak = FoxHeat.of([for (var i = 0; i < 20; i++) _at(i * 1.3, 0, -93.0 - i % 3)]).at(21);
      for (final h in weak.measured) {
        expect(h.rssi, lessThan(-92));
        expect(h.color.withValues(alpha: 1).toARGB32(), foxRssiColor(h.rssi!).withValues(alpha: 1).toARGB32());
        expect(h.color.withValues(alpha: 1).toARGB32(), C.red.toARGB32(), reason: 'weak: the weak colour, not stretched to look strong');
      }
      // a fan the same: what a heading heard, whatever other spins say elsewhere
      FoxSpin flat(double x, double brg, double dbm, {double w = 1}) => FoxSpin(lat: _lat0, lon: _lon0 + x / _kx, brg: brg, lobe: [(brg, 1.0)], dbms: [dbm], weight: w);
      final one = FoxHeat.of(const [], spins: [flat(0, 0, -60)]).at(16);
      final two = FoxHeat.of(const [], spins: [flat(0, 0, -60), flat(5000, 180, -40, w: 0.5)]).at(16);
      final near1 = one.fans.firstWhere((h) => _xy(h.lat, h.lon).$2 > 40), near2 = two.fans.firstWhere((h) => (h.q, h.r) == (near1.q, near1.r));
      expect(near1.rssi, closeTo(-60, 1e-6));
      expect(near2.color.withValues(alpha: 1).toARGB32(), near1.color.withValues(alpha: 1).toARGB32());
    });

    test('fills never overwrite a measured hexagon: one heard weak among strong neighbours keeps its own', () {
      final pts = [
        _at(0, 0, -85),
        for (final (dq, dr) in foxHexRound) _at(foxHexMid(dq, dr, foxHexM).$1, foxHexMid(dq, dr, foxHexM).$2, -40),
      ];
      final lv = FoxHeat.of(pts).at(21);
      final mid = lv.measured.firstWhere((h) => (h.q, h.r) == (0, 0));
      expect(mid.rssi, closeTo(-85, 1e-9), reason: 'its own, never averaged with the band round it');
      expect(mid.color.toARGB32(), foxRssiColor(-85).withValues(alpha: foxHeatAlpha).toARGB32());
      final heard = {for (final m in lv.measured) (m.q, m.r)};
      expect(heard, hasLength(7));
      for (final f in lv.fills) {
        expect(heard.contains((f.q, f.r)), isFalse, reason: 'a fill only where none was heard');
        expect(f.color.a, closeTo(foxFillAlpha, 0.01), reason: 'lighter');
      }
    });

    testWidgets('one new reading: its hexagon and its band patched at once, slot by slot, no grid worked out again', (t) async {
      final pts = [for (var i = 0; i < 40; i++) _at(i * 1.3, 0, -70)];
      final heat = foxHeatOf(FoxScene(pts: pts));
      final lv = heat.at(21);
      final b0 = heat.builds, p0 = heat.patches, v0 = lv.vertices;
      final (x, y) = foxHexMid(10, 10, foxHexM); // off the walk so far
      expect(identical(foxHeatOf(FoxScene(pts: [...pts, _at(x, y, -50, ts: 1001)])), heat), isTrue, reason: 'the same walk, the same heat');
      await t.pump(const Duration(milliseconds: 1)); // just after the frame that asked
      expect(heat.builds, b0, reason: 'no grid worked out again');
      expect(heat.patches, p0 + 1);
      expect(heat.lastTouched[21]!.toSet(), {(10, 10), for (final (dq, dr, _) in foxHexRings(foxHexBandRings(foxHexM))) (10 + dq, 10 + dr)}, reason: 'its hexagon and its band alone');
      expect(identical(heat.at(21), lv), isTrue, reason: 'the same grid, patched');
      expect(identical(lv.vertices, v0), isFalse, reason: 'its batch made again from the patched slots');
      expect(lv.measured.firstWhere((h) => (h.q, h.r) == (10, 10)).rssi, closeTo(-50, 1e-9), reason: 'lit at once');
      // a second gone (the board's own for it came): its hexagon and band patched back out
      final p1 = heat.patches;
      foxHeatOf(FoxScene(pts: pts));
      await t.pump(const Duration(milliseconds: 1));
      expect(heat.patches, p1 + 1);
      expect(lv.measured.where((h) => (h.q, h.r) == (10, 10)), isEmpty);
      expect(lv.fills.where((h) => (h.q, h.r) == (10, 10)), isEmpty);
      expect(heat.builds, b0);
    });

    testWidgets('the spin under way lights only the headings done so far, filling in round you as it turns; done, it settles into the fans', (t) async {
      // facing north as it began; after a quarter turn its headings 0 to 90 true heard
      List<int?> bins(int upTo) => [for (var i = 0; i < 72; i++) i * 5 < upTo ? -60 - (i % 6) : null];
      FoxSweep sweep(int upTo) => FoxSweep({'state': 'sweeping', 'rel': upTo.toDouble(), 'turned': upTo, 'bins': bins(upTo)}, 0);
      final geo = _geo(const []);
      final quarter = foxSpinLive(geo, sweep(90), 90)!;
      expect(quarter.live, isTrue);
      double brgOf(FoxHex h) {
        final (x, y) = _xy(h.lat, h.lon);
        return (math.atan2(x, y) * 180 / math.pi + 360) % 360;
      }

      final heat = foxHeatOf(FoxScene(spinning: quarter));
      final lv = heat.at(17);
      expect(lv.fans, isNotEmpty);
      for (final h in lv.fans) {
        final b = brgOf(h);
        expect(b <= 90 + foxBeamDeg + 4 || b >= 360 - foxBeamDeg - 4, isTrue, reason: 'only the headings heard so far: $b');
        expect(h.color.withValues(alpha: 1).toARGB32(), foxRssiColor(h.rssi!).withValues(alpha: 1).toARGB32(), reason: 'what they heard, on the ramp');
      }
      final b0 = heat.builds, n0 = lv.fans.length;
      // turned on to 270: the west lit too, at once, nothing worked out again
      expect(identical(foxHeatOf(FoxScene(spinning: foxSpinLive(geo, sweep(270), 270))), heat), isTrue);
      await t.pump(const Duration(milliseconds: 1));
      expect(heat.builds, b0);
      expect(lv.fans.length, greaterThan(n0 * 2));
      expect(lv.fans.where((h) => (brgOf(h) - 225).abs() < 10), isNotEmpty, reason: 'south west now');
      // no north, or not under way: none
      expect(foxSpinLive(_geo(const [], north: false), sweep(90), 90), isNull);
      expect(foxSpinLive(geo, FoxSweep({'state': 'done', 'bins': bins(360)}, 0), 0), isNull);
      // done: the spin with the others, its fan settled into theirs (worked out again)
      final done = foxSpins(_geo([(0, 0, 45)], trueBearing: 45), FoxSweep({'state': 'done', 'fix': true, 'bearing': 45, 'bins': bins(360)}, 0));
      foxHeatOf(FoxScene(spins: done));
      final settled = heat.at(17);
      expect(heat.builds, greaterThan(b0));
      expect(identical(settled, lv), isFalse, reason: 'its grid worked out again');
      expect(settled.fans, isNotEmpty);
      expect(heat.live, isNull, reason: 'no spin under way');
      await t.pump(const Duration(milliseconds: 1));
    });

    testWidgets('many seconds patched in one after another: each cheap, no grid worked out again, still one batch', (t) async {
      final pts = [for (var i = 0; i < 3000; i++) _at((i % 300) * 1.3, (i ~/ 300) * 10.0, -70 + (i % 23) / 2)];
      final heat = foxHeatOf(FoxScene(pts: pts));
      final lv = heat.at(21);
      final b0 = heat.builds, p0 = heat.patches;
      var walk = pts;
      final sw = Stopwatch()..start();
      for (var k = 0; k < 120; k++) {
        walk = [...walk, _at(390 + k * 1.3, 100, -60.0 + k % 10, ts: 2000.0 + k)];
        foxHeatOf(FoxScene(pts: walk));
        heat.at(21); // (as the frame after it takes it)
      }
      final each = sw.elapsedMicroseconds / 120;
      expect(heat.builds, b0, reason: 'never worked out whole');
      expect(heat.patches, p0 + 120);
      // a frame: one drawVertices of the one batch
      final s = 256.0 * (1 << 21);
      sw.reset();
      final rec = ui.PictureRecorder();
      final canvas = Canvas(rec)
        ..translate(-heat.ox * s + 500, -heat.oy * s + 500)
        ..scale(s / (256.0 * (1 << 22)))
        ..drawVertices(lv.vertices!, BlendMode.dst, Paint());
      rec.endRecording().dispose();
      final frame = sw.elapsedMicroseconds;
      debugPrint('fox heat: a second patched in ${each.round()} us (3,000 seconds walked, ${lv.cells} hexagons), a frame records them in $frame us');
      expect(each, lessThan(20000), reason: 'each well inside a second, off the frame (JIT)');
      expect(frame, lessThan(20000));
      expect(canvas, isNotNull);
      await t.pump(const Duration(milliseconds: 1));
    });
  });

  group('spin, then walk: which way to go, and one best guess', () {
    test('the way to walk: the newest spin\'s bearing, while the hunt runs and the spin is fresh', () {
      final s = FoxScene(spins: [_spin(0, 0, 135), _spin(50, 0, 10, weight: 0.5)]);
      expect(foxGoBearing(s), 135);
      expect(foxGoBearing(s.asEnded), isNull, reason: 'the hunt over: no arrow');
      expect(foxGoBearing(FoxScene(spins: [FoxSpin(lat: _lat0, lon: _lon0, brg: 135, lobe: foxLineLobe(135, 30), weight: 1, agoS: 1200)])), isNull, reason: 'an old spin');
      expect(foxGoBearing(const FoxScene()), isNull);
      expect(foxWords(s), contains('The last spin points 135° true (south east): walk that way from where it was taken.'));
      // its arrow from you, about 110 px long at the zoom
      final cam = MapCamera(crs: const Epsg3857(), center: const LatLng(_lat0, _lon0), zoom: 18, rotation: 0, nonRotatedSize: const Size(400, 600));
      final arrow = foxGoArrow(const LatLng(_lat0, _lon0), 135, cam);
      final (tx, ty) = _xy(arrow.first.points.last.latitude, arrow.first.points.last.longitude);
      expect(math.sqrt(tx * tx + ty * ty) * foxPxPerM(18, _lat0), closeTo(110, 1));
      expect(tx, greaterThan(0));
      expect(ty, lessThan(0), reason: 'south east');
    });

    test('the walk and the spins together: one best guess where they agree, each as it was where they do not', () {
      FoxScene scene(double cx, double cy, {double cerr = 30}) => FoxScene(
        pts: [_at(-10, 0, -60), _at(10, 0, -55)],
        est: FoxEstimate(fix: FoxFix(_lat0, _lon0, 20)),
        geo: FoxGeo({
          'pos': true,
          'north': true,
          'est': {'lat': _lat0 + cy / _ky, 'lon': _lon0 + cx / _kx, 'err': cerr},
          'lines': const [],
        }, 0),
      );
      final near = scene(30, 0);
      final b = near.together!;
      final (bx, by) = _xy(b.lat, b.lon);
      // weighed by how close each says it is: 1/20^2 against 1/30^2
      expect(bx, closeTo(30 * (1 / 900) / (1 / 400 + 1 / 900), 0.01));
      expect(by.abs(), lessThan(0.01));
      expect(b.err, closeTo(math.max(1 / math.sqrt(1 / 400 + 1 / 900), 15), 0.01));
      // one raccoon for it, not the walk's and the crossing's
      final marks = foxMarks(near);
      expect(marks.where((m) => m.key == const ValueKey('foxTogether')), hasLength(1));
      expect(marks.where((m) => m.width == 28), hasLength(1), reason: 'one big raccoon');
      expect(marks.where((m) => m.width == 22), isEmpty, reason: 'no crossing raccoon of its own');
      expect(foxWords(near), contains('the walk and the spins together'));
      // far apart: they disagree, each stays as it is
      final far = scene(300, 0);
      expect(far.together, isNull);
      expect(foxMarks(far).where((m) => m.key == const ValueKey('foxTogether')), isEmpty);
      expect(foxMarks(far).where((m) => m.width == 28 || m.width == 22), hasLength(2));
    });
  });

}
