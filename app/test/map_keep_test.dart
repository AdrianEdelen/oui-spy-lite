// What the names on a map keep off (map_layers.dart Keepout): the wardrive's dots and tracks and the drones' tracks
// are asked about one place at a time (KeepAsk) and not laid out whole at every frame. The answers are the ones
// looking at each dot and each line in turn gives, however the map is turned and zoomed.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart' show wdDotRadius;
import 'package:ouispy_mesh/views/wd_map_layer.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _lat = 33.12, _lon = -112.64;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(() {
    SharedPreferences.setMockInitialValues({});
    final m = Model(), st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
  });

  MapCamera cam(math.Random r, {Size size = const Size(566, 600)}) => MapCamera(
    crs: const Epsg3857(),
    center: LatLng(_lat + (r.nextDouble() - 0.5) * 0.01, _lon + (r.nextDouble() - 0.5) * 0.01),
    zoom: r.nextBool() ? 13.0 + r.nextInt(7) : 13 + r.nextDouble() * 6,
    rotation: r.nextInt(4) == 0 ? 0 : r.nextDouble() * 360 - 180,
    nonRotatedSize: size,
  );

  Rect box(math.Random r, Size s) => Rect.fromLTWH(r.nextDouble() * (s.width - 150), r.nextDouble() * (s.height - 40), 30 + r.nextDouble() * 120, 14 + r.nextDouble() * 26);

  // the segment from [a] to [b] on [r], by the library's own clipping
  bool on(Offset a, Offset b, Rect r) => segHitsRect(a, b, r);

  test('a point goes where the map library puts it, and a box back on the map has in it what lies in it', () {
    final r = math.Random(1);
    for (var i = 0; i < 300; i++) {
      final c = cam(r), p = ScreenPoints(c);
      final at = LatLng(_lat + (r.nextDouble() - 0.5) * 0.02, _lon + (r.nextDouble() - 0.5) * 0.02);
      final want = c.latLngToScreenOffset(at);
      final (mx, my) = mercator(at.latitude, at.longitude);
      final (x, y) = c.crs.projection.projectXY(at);
      for (final got in [p.of(at), p.mercator(mx, my), p.projected(x, y)]) {
        expect((got - want).distance, lessThan(1e-3), reason: '$got, not $want (zoom ${c.zoom}, turned ${c.rotation})');
      }
      final b = Rect.fromCenter(center: want, width: 8, height: 4);
      final (ax, ay, bx, by) = p.mercatorBox(b);
      expect(mx > ax && mx < bx && my > ay && my < by, isTrue);
      final (cx, cy, dx, dy) = p.projectedBox(b);
      expect(x > cx && x < dx && y > cy && y < dy, isTrue);
    }
  });

  test('the dots: each box as looking at every dot says, its own dot left out, few names or a map full of them', () {
    final r = math.Random(2);
    var hit = 0, free = 0;
    for (var round = 0; round < 14; round++) {
      final n = const [0, 1, 40, 700, 5000][round % 5];
      final at = [for (var i = 0; i < n; i++) LatLng(_lat + (r.nextDouble() - 0.5) * (r.nextBool() ? 0.004 : 0.03), _lon + (r.nextDouble() - 0.5) * (r.nextBool() ? 0.004 : 0.03))];
      final dots = WdDots([
        for (final (i, p) in at.indexed)
          WdDevice('02:10:00:00:${(i >> 8).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}', i % 3 == 0 ? 'ble' : 'wifi')
            ..lat = p.latitude
            ..lon = p.longitude,
      ]);
      expect(dots.count, n);
      for (var view = 0; view < 6; view++) {
        final c = cam(r), p = ScreenPoints(c), rad = wdDotRadius(c.zoom);
        final few = Keepout(Offset.zero & c.nonRotatedSize), many = Keepout(Offset.zero & c.nonRotatedSize);
        for (final k in [few, many]) {
          wdKeep(dots, const [], null)(p, k);
        }
        final near = [
          for (final q in at)
            if ((Offset.zero & c.nonRotatedSize).inflate(16).contains(p.of(q))) p.of(q),
        ];
        // (a crowd past a few thousand is not laid out whole)
        for (var i = 0; i <= Keepout.manyAsked && near.length < 4000; i++) {
          many.clear(const Rect.fromLTWH(0, 0, 1, 1));
        }
        for (var i = 0; i < 25; i++) {
          final b = box(r, c.nonRotatedSize), own = near.isNotEmpty && r.nextBool() ? near[r.nextInt(near.length)] : null;
          final want = near.any((q) {
            final dot = Rect.fromCircle(center: q, radius: rad);
            return dot.overlaps(b) && !(own != null && dot.contains(own));
          });
          want ? hit++ : free++;
          expect(few.clear(b, own: own), !want, reason: '$n dots, zoom ${c.zoom}, turned ${c.rotation}: $b');
          if (near.length < 4000) expect(many.clear(b, own: own), !want, reason: 'a map full of names: $n dots, $b');
          expect(few.clear(b, own: own, strict: false), isTrue, reason: 'where nothing else is left, on a dot');
        }
      }
    }
    expect(hit > 200 && free > 200, isTrue, reason: 'both were asked: $hit on a dot, $free clear');
  });

  // a way through the streets, a step each second
  List<LatLng> walk(math.Random r, int n) {
    var la = _lat + (r.nextDouble() - 0.5) * 0.006, lo = _lon + (r.nextDouble() - 0.5) * 0.006, way = r.nextDouble() * 2 * math.pi;
    return [
      for (var i = 0; i < n; i++)
        () {
          if (r.nextInt(12) == 0) way += r.nextBool() ? math.pi / 2 : -math.pi / 2;
          la += math.cos(way) * 0.00008;
          lo += math.sin(way) * 0.0001;
          return LatLng(la, lo);
        }(),
    ];
  }

  void same(Keepout few, Keepout many, Rect b, List<List<Offset>> lines) {
    bool any(Rect q) => lines.any((l) {
      for (var i = 1; i < l.length; i++) {
        if (on(l[i - 1], l[i], q)) return true;
      }
      return false;
    });
    final want = any(b.inflate(Keepout.lineClear));
    expect(few.clear(b), !want, reason: '$b');
    // (laid out whole, a line's points a pixel or two apart are one)
    if (!many.clear(b)) expect(any(b.inflate(Keepout.lineClear + 2.5)), isTrue, reason: 'a map full of names: $b');
    if (any(b.inflate(Keepout.lineClear).deflate(2.5))) expect(many.clear(b), isFalse, reason: 'a map full of names: $b');
  }

  test('a drive\'s tracks, the one still growing too: each box as looking at every step of them says', () {
    final r = math.Random(3);
    final saved = [for (final n in [2, 17, 400]) walk(r, n)];
    final tracks = [
      for (final w in saved) ...WdTrackSet.splitTrack('L1', [for (final p in w) (p.latitude, p.longitude)]),
    ];
    final live = walk(r, 900), trail = <WdFix>[];
    for (var round = 0; round < 20; round++) {
      trail.addAll([for (final p in live.sublist(round * 45, (round + 1) * 45)) WdFix(p.latitude, p.longitude)]);
      final c = cam(r), p = ScreenPoints(c);
      final few = Keepout(Offset.zero & c.nonRotatedSize), many = Keepout(Offset.zero & c.nonRotatedSize);
      for (final k in [few, many]) {
        wdKeep(WdDots.empty, tracks, trail)(p, k);
      }
      for (var i = 0; i <= Keepout.manyAsked; i++) {
        many.clear(const Rect.fromLTWH(0, 0, 1, 1));
      }
      final lines = [
        for (final w in saved) [for (final q in w) p.of(q)],
        [for (final f in trail) p.of(LatLng(f.lat, f.lon))],
      ];
      for (var i = 0; i < 25; i++) {
        same(few, many, box(r, c.nonRotatedSize), lines);
      }
    }
  });

  test('drones\' tracks (LinesAsk): the same, and a track nowhere near costs nothing', () {
    final r = math.Random(4);
    final ways = [for (final n in [2, 3, 60, 600]) walk(r, n), [const LatLng(50, 8), const LatLng(50.001, 8.001)]];
    final lines = [for (final w in ways) Polyline(points: w)];
    for (var round = 0; round < 25; round++) {
      final c = cam(r), p = ScreenPoints(c);
      final few = Keepout(Offset.zero & c.nonRotatedSize)..ask(LinesAsk(p, lines, Offset.zero & c.nonRotatedSize));
      final many = Keepout(Offset.zero & c.nonRotatedSize)..ask(LinesAsk(p, lines, Offset.zero & c.nonRotatedSize));
      for (var i = 0; i <= Keepout.manyAsked; i++) {
        many.clear(const Rect.fromLTWH(0, 0, 1, 1));
      }
      final at = [for (final w in ways) [for (final q in w) p.of(q)]];
      for (var i = 0; i < 25; i++) {
        same(few, many, box(r, c.nonRotatedSize), at);
      }
    }
  });

  test('how long a frame\'s names take with ten thousand finds on the map', () {
    final r = math.Random(5), way = walk(r, 3000);
    final dots = WdDots([
      for (var i = 0; i < 10000; i++)
        WdDevice('02:11:00:00:${(i >> 8).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}', 'wifi')
          ..lat = way[i * 3 ~/ 10].latitude + (r.nextDouble() - 0.5) * 0.0002
          ..lon = way[i * 3 ~/ 10].longitude + (r.nextDouble() - 0.5) * 0.0002,
    ]);
    final trail = [for (final p in way) WdFix(p.latitude, p.longitude)];
    double ms(int asks) {
      var best = double.infinity;
      for (var k = 0; k < 30; k++) {
        final at = way[k * 100], sw = Stopwatch()..start();
        final c = MapCamera(crs: const Epsg3857(), center: at, zoom: 17, rotation: 12.0 * k, nonRotatedSize: const Size(566, 600));
        final keep = Keepout(Offset.zero & c.nonRotatedSize);
        wdKeep(dots, const [], trail)(ScreenPoints(c), keep);
        for (var i = 0; i < asks; i++) {
          keep.clear(Rect.fromLTWH(20.0 + i * 7 % 380, 20.0 + i * 37 % 540, 130, 16));
        }
        best = math.min(best, sw.elapsedMicroseconds / 1000);
      }
      return best;
    }

    final few = ms(30), full = ms(Keepout.manyAsked + 30);
    // ignore: avoid_print
    print('a frame: a few names ${few.toStringAsFixed(3)} ms, a map full of them ${full.toStringAsFixed(3)} ms');
  });
}
