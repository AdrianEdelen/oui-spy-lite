// A car's map draws its lines as triangles (car_lines.dart): each kind the app has must look as flutter_map's own
// layer draws it, whatever the zoom, the map's turn and the screen's pixels.
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart' show RenderRepaintBoundary;
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/views/car_lines.dart';

const _size = Size(400, 300);
const _ground = Color(0xFF6E7F6A), _edge = Color(0xFF07090C);

/// The picture a map with [layer] on it makes, its pixels in RGBA.
Future<(Uint8List, int)> _shot(WidgetTester t, Widget layer, {required LatLng at, required double zoom, required double turn, required double dpr}) async {
  t.view
    ..devicePixelRatio = dpr
    ..physicalSize = _size * dpr;
  addTearDown(t.view.reset);
  final key = GlobalKey();
  await t.pumpWidget(
    MaterialApp(
      home: RepaintBoundary(
        key: key,
        child: FlutterMap(
          key: UniqueKey(),
          options: MapOptions(initialCenter: at, initialZoom: zoom, initialRotation: turn, backgroundColor: _ground),
          children: [layer],
        ),
      ),
    ),
  );
  await t.pump();
  final b = key.currentContext!.findRenderObject()! as RenderRepaintBoundary;
  return (await t.runAsync(() async {
    final img = await b.toImage(pixelRatio: dpr);
    final data = await img.toByteData(format: ui.ImageByteFormat.rawRgba);
    final w = img.width;
    img.dispose();
    return (data!.buffer.asUint8List(), w);
  }))!;
}

/// How much of what [a] has drawn [b] has not, or the other way round: each pixel by how far it is from the ground,
/// the two compared with a pixel's play (an edge may fall half a pixel off).
double _off((Uint8List, int) a, (Uint8List, int) b) {
  final (pa, w) = a;
  final (pb, wb) = b;
  expect(wb, w);
  expect(pb.length, pa.length);
  final g = [_ground.r * 255, _ground.g * 255, _ground.b * 255];
  double far(Uint8List p, int i) => math.sqrt(math.pow(p[i] - g[0], 2) + math.pow(p[i + 1] - g[1], 2) + math.pow(p[i + 2] - g[2], 2));
  double diff(int i, int j) => math.sqrt(math.pow(pa[i] - pb[j], 2) + math.pow(pa[i + 1] - pb[j + 1], 2) + math.pow(pa[i + 2] - pb[j + 2], 2));
  var drawn = 0, wrong = 0;
  final h = pa.length ~/ 4 ~/ w;
  for (var y = 1; y < h - 1; y++) {
    for (var x = 1; x < w - 1; x++) {
      final i = (y * w + x) * 4;
      if (far(pa, i) < 24 && far(pb, i) < 24) continue;
      drawn++;
      var least = double.infinity;
      for (final j in [i, i - 4, i + 4, i - 4 * w, i + 4 * w]) {
        least = math.min(least, math.min(diff(i, j), diff(j, i)));
      }
      if (least > 60) wrong++;
    }
  }
  expect(drawn, greaterThan(100), reason: 'nothing is drawn');
  return wrong / drawn;
}

/// flutter_map's own. (Left to itself it cuts a line off at the screen's edge first, and its dots and dashes begin
/// there: they creep along it as the map moves. Ours begin where the line does.)
Widget _theirs(List<Polyline> ls) => PolylineLayer(polylines: ls, cullingMargin: null);

/// A point so many metres east and north of [o].
LatLng _m(LatLng o, double e, double n) {
  final lon = o.longitude + e / (111320 * math.cos(o.latitude * math.pi / 180));
  return LatLng(o.latitude + n / 111320, lon > 180 ? lon - 360 : lon);
}

void main() {
  const here = LatLng(40, -100);
  List<LatLng> loop(LatLng o, {double r = 120, int n = 200, double turns = 1}) => [
    for (var i = 0; i <= n; i++) _m(o, r * math.cos(i * 2 * math.pi * turns / n) * (1 + i / n / 3), r * math.sin(i * 2 * math.pi * turns / n)),
  ];
  List<LatLng> zigzag(LatLng o) => [
    for (final (e, n) in [(-180.0, -90.0), (-120.0, 80.0), (-110.0, -60.0), (-40.0, 20.0), (-40.0, 90.0), (-40.0, -20.0), (30.0, -25.0), (31.0, 60.0), (90.0, 58.0), (160.0, -100.0)]) _m(o, e, n),
  ];

  // each kind of line the maps have: a track with its edge, a faded one's dashes, the dots to a pilot, the dashes to a
  // detection, a range's thin arc
  final kinds = <String, List<Polyline> Function(LatLng)>{
    'a track': (o) => [Polyline(points: loop(o), color: const Color(0xFFFFB84D), strokeWidth: 3.5, borderColor: _edge, borderStrokeWidth: 1)],
    'sharp bends': (o) => [Polyline(points: zigzag(o), color: const Color(0xFF4DD0E1), strokeWidth: 5, borderColor: _edge, borderStrokeWidth: 3)],
    'two that cross': (o) => [
      for (final k in [-1.0, 1.0]) Polyline(points: [_m(o, -150, -80 * k), _m(o, 150, 80 * k)], color: const Color(0xFFFF4D9D), strokeWidth: 4, borderColor: _edge, borderStrokeWidth: 2),
    ],
    'dots': (o) => [Polyline(points: zigzag(o), color: const Color(0xFFFFB84D).withValues(alpha: 0.6), strokeWidth: 3, pattern: const StrokePattern.dotted(spacingFactor: 2))],
    'dashes': (o) => [Polyline(points: loop(o), color: const Color(0xFFFF9D4D).withValues(alpha: 0.85), strokeWidth: 2.5, pattern: StrokePattern.dashed(segments: const [6, 5]))],
    'long dashes round bends': (o) => [Polyline(points: zigzag(o), color: const Color(0xFFFF4D9D), strokeWidth: 3, pattern: StrokePattern.dashed(segments: const [24, 9, 4, 9]))],
    'a thin arc': (o) => [Polyline(points: loop(o, n: 40, turns: 0.4), color: const Color(0xFFFFFFFF).withValues(alpha: 0.8), strokeWidth: 1.2)],
  };
  for (final MapEntry(key: name, value: make) in kinds.entries) {
    testWidgets('$name: as flutter_map draws it', (t) async {
      for (final (at, zoom, turn, dpr) in [
        (here, 17.0, 0.0, 1.0),
        (here, 17.0, 37.0, 1.0),
        (_m(here, 130, 70), 18.4, 200.0, 1.6), // (part of it off the screen)
        (const LatLng(-17, 179.9999), 17.0, 0.0, 1.0), // (on both sides of where the day begins)
      ]) {
        final ls = make(at == _m(here, 130, 70) ? here : at);
        final a = await _shot(t, _theirs(ls), at: at, zoom: zoom, turn: turn, dpr: dpr);
        final b = await _shot(t, CarLines(polylines: ls), at: at, zoom: zoom, turn: turn, dpr: dpr);
        expect(_off(a, b), lessThan(0.02), reason: 'at zoom $zoom, turned $turn, $dpr pixels to a point, $at');
      }
    });
  }

  testWidgets('a line to a place a continent away', (t) async {
    for (final turn in [0.0, 75.0]) {
      final ls = [Polyline(points: [_m(here, -2.1e6, -1.4e6), _m(here, 20, 10), _m(here, 1.9e6, -3.1e6)], color: const Color(0xFF4DD0E1), strokeWidth: 4)];
      final a = await _shot(t, _theirs(ls), at: here, zoom: 17, turn: turn, dpr: 1);
      final b = await _shot(t, CarLines(polylines: ls), at: here, zoom: 17, turn: turn, dpr: 1);
      expect(_off(a, b), lessThan(0.02));
    }
  });

  testWidgets('a track more than the corners of one lot', (t) async {
    final r = math.Random(4);
    var e = 0.0, n = 0.0;
    final pts = [
      for (var i = 0; i < 40000; i++) _m(here, e = (e + r.nextDouble() * 12 - 6).clamp(-220, 220), n = (n + r.nextDouble() * 12 - 6).clamp(-160, 160)),
    ];
    final ls = [Polyline(points: pts, color: const Color(0xFFFFB84D), strokeWidth: 1.5)];
    final a = await _shot(t, _theirs(ls), at: here, zoom: 17, turn: 0, dpr: 1);
    final b = await _shot(t, CarLines(polylines: ls), at: here, zoom: 17, turn: 0, dpr: 1);
    expect(_off(a, b), lessThan(0.02));
  });

  testWidgets('a faded track with an edge is one line where it crosses itself', (t) async {
    final ls = [
      Polyline(points: [_m(here, -100, -60), _m(here, 100, 60), _m(here, 100, -60), _m(here, -100, 60)], color: const Color(0xFFFFB84D).withValues(alpha: 0.6), strokeWidth: 8, borderColor: _edge, borderStrokeWidth: 3),
    ];
    final (p, w) = await _shot(t, CarLines(polylines: ls), at: here, zoom: 17, turn: 0, dpr: 1);
    final i = (150 * w + 200) * 4, c = Color.alphaBlend(const Color(0xFFFFB84D).withValues(alpha: 0.6), _edge);
    for (final (k, v) in [(0, c.r), (1, c.g), (2, c.b)]) {
      expect(p[i + k], closeTo(v * 255, 3));
    }
  });

  testWidgets('nothing to draw, a single point, points on one spot', (t) async {
    Polyline l(List<LatLng> pts, [StrokePattern pattern = const StrokePattern.solid()]) => Polyline(points: pts, color: const Color(0xFFFFB84D), strokeWidth: 20, pattern: pattern);
    for (final pattern in [const StrokePattern.solid(), const StrokePattern.dotted(), StrokePattern.dashed(segments: const [6, 5])]) {
      final (none, _) = await _shot(t, CarLines(polylines: [l([], pattern)]), at: here, zoom: 17, turn: 0, dpr: 1);
      expect(t.takeException(), isNull);
      for (final pts in [
        [here],
        [here, here, here],
      ]) {
        final (p, w) = await _shot(t, CarLines(polylines: [l(pts, pattern)]), at: here, zoom: 17, turn: 0, dpr: 1);
        expect(t.takeException(), isNull);
        final i = (150 * w + 200) * 4;
        expect((p[i], p[i + 1], p[i + 2]), (0xFF, 0xB8, 0x4D), reason: '$pattern');
        expect((none[i], none[i + 1], none[i + 2]), (0x6E, 0x7F, 0x6A));
      }
    }
  });

  test('a see-through line is no darker at a slight bend, its edge fades over one pixel', () async {
    final rec = ui.PictureRecorder(), c = Canvas(rec);
    final p = Float32List.fromList([10, 30, 60, 32, 110, 40, 160, 54, 190, 66]);
    LineMesh(1)
      ..line(p, 0, 5, 6, const Color(0x80FFFFFF))
      ..draw(c);
    final img = await rec.endRecording().toImage(200, 80), d = (await img.toByteData(format: ui.ImageByteFormat.rawRgba))!;
    var most = 0;
    for (var i = 3; i < d.lengthInBytes; i += 4) {
      most = math.max(most, d.getUint8(i));
    }
    expect(most, inInclusiveRange(0x7F, 0x81));
    // down through it, where it lies level: none, part, whole ..., part, none
    final down = [for (var y = 24; y < 40; y++) d.getUint8((y * 200 + 30) * 4 + 3)].where((a) => a > 0).toList();
    expect(down.length, inInclusiveRange(6, 8));
    expect(down.first, lessThan(0x80));
    expect(down.last, lessThan(0x80));
  });
}
