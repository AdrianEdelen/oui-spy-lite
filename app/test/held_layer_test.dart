// What lies still on the ground is drawn once on a car's screen and moved along with the map (held_layer.dart): at
// every place, turn and zoom it looks as the same layers drawn anew, and no frame of a drive draws it again.
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/held_layer.dart';
import 'package:ouispy_mesh/views/wd_map_layer.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _lat = 33.12, _lon = -112.64;

/// Counts how often it is painted: as every layer, when the map it is given has moved.
class _Count extends CustomPainter {
  _Count(this.of, this.cam);
  final List<int> of;
  final MapCamera cam;
  @override
  void paint(Canvas canvas, Size size) => of[0]++;
  @override
  bool shouldRepaint(_Count old) => old.cam != cam;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('the same picture, wherever the map is and however it is turned; drawn once while it goes along', (t) async {
    SharedPreferences.setMockInitialValues({});
    final m = Model(), st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    final r = math.Random(3);
    final dots = WdDots([
      for (var i = 0; i < 900; i++)
        WdDevice('02:12:00:00:${(i >> 8).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}', i.isEven ? 'wifi' : 'ble')
          ..lat = _lat + (r.nextDouble() - 0.5) * 0.01
          ..lon = _lon + (r.nextDouble() - 0.5) * 0.012,
    ]);
    final way = [for (var i = 0; i < 400; i++) WdFix(_lat - 0.005 + i * 0.000025, _lon + math.sin(i / 25) * 0.002)];
    final line = [for (var i = 0; i < 300; i++) LatLng(_lat + math.cos(i / 30) * 0.003, _lon - 0.004 + i * 0.00003)];
    final painted = [0];

    Future<(MapController, Future<ui.Image> Function())> map(bool held) async {
      final ctl = MapController(), key = GlobalKey();
      await t.pumpWidget(
        MaterialApp(
          key: UniqueKey(),
          home: Center(
            child: RepaintBoundary(
              key: key,
              child: SizedBox(
                width: 400,
                height: 420,
                child: FlutterMap(
                  mapController: ctl,
                  options: const MapOptions(initialCenter: LatLng(_lat, _lon), initialZoom: 16),
                  children: [
                    HeldLayer(on: held, child: WdLayer(dots: dots, live: way)),
                    HeldLayer(
                      on: held,
                      child: PolylineLayer(
                        polylines: [
                          Polyline(points: line, color: Colors.orange, strokeWidth: 4),
                          Polyline(points: [line.first, line.last], color: Colors.pink, strokeWidth: 2, pattern: StrokePattern.dashed(segments: const [6, 5])),
                        ],
                      ),
                    ),
                    HeldLayer(
                      on: held,
                      child: Builder(builder: (c) => CustomPaint(size: Size.infinite, painter: _Count(painted, MapCamera.of(c)))),
                    ),
                  ],
                ),
              ),
            ),
          ),
        ),
      );
      await t.pump();
      return (ctl, () async => (key.currentContext!.findRenderObject()! as RenderRepaintBoundary).toImage());
    }

    // places along a drive, each with its turn; then closer and wider
    final at = <(LatLng, double, double)>[
      for (var i = 0; i < 12; i++) (LatLng(_lat - 0.002 + i * 0.0003, _lon + i * 0.00021), 16, i * 37.0 % 360 - 180),
      (const LatLng(_lat, _lon), 17, 0),
      (const LatLng(_lat + 0.0001, _lon), 17, 45),
      (const LatLng(_lat + 0.0001, _lon), 14.4, 45),
      (const LatLng(_lat + 0.0001, _lon), 18.7, -160),
    ];
    Future<List<List<int>>> shots(bool held) async {
      final (ctl, shot) = await map(held);
      final out = <List<int>>[];
      for (final (p, z, rot) in at) {
        ctl.moveAndRotate(p, z, rot);
        await t.pump(const Duration(milliseconds: 16));
        await t.runAsync(() async {
          final im = await shot();
          out.add((await im.toByteData(format: ui.ImageByteFormat.rawRgba))!.buffer.asUint8List());
          im.dispose();
        });
      }
      return out;
    }

    final plain = await shots(false), held = await shots(true);
    for (var i = 0; i < at.length; i++) {
      final a = plain[i], b = held[i];
      expect(a.length, b.length);
      var off = 0, drawn = 0;
      for (var k = 0; k < a.length; k += 4) {
        if (a[k] + a[k + 1] + a[k + 2] > 60) drawn++;
        if ((a[k] - b[k]).abs() > 90 || (a[k + 1] - b[k + 1]).abs() > 90 || (a[k + 2] - b[k + 2]).abs() > 90) off++;
      }
      expect(drawn, greaterThan(3000), reason: 'something to see at ${at[i]}');
      // (an edge falls a fraction of a pixel elsewhere)
      expect(off / drawn, lessThan(0.02), reason: '${at[i]}: $off of $drawn pixels differ');
    }

    // a drive: 300 frames on and turning, its picture drawn anew only as the view comes to its edge
    final (ctl, _) = await map(true);
    painted[0] = 0;
    for (var i = 1; i <= 300; i++) {
      ctl.moveAndRotate(LatLng(_lat + i * 0.00002, _lon), 16, i * 0.3);
      await t.pump(const Duration(milliseconds: 16));
    }
    Offset world(LatLng p) => ctl.camera.crs.latLngToOffset(p, 16);
    final px = (world(ctl.camera.center) - world(const LatLng(_lat, _lon))).distance;
    expect(px, greaterThan(300));
    expect(painted[0], greaterThan(1));
    expect(painted[0], lessThanOrEqualTo(px ~/ HeldLayer.reach + 1), reason: '300 frames, ${px.round()} pixels on');

    // The ground should be redrawn less than once per cache margin at zoom 21.
    ctl.move(const LatLng(_lat, _lon), 21);
    await t.pump();
    painted[0] = 0;
    for (var i = 1; i <= 120; i++) {
      ctl.moveAndRotate(LatLng(_lat + i * 0.000005, _lon), 21, 90 + i * 0.25);
      await t.pump(const Duration(milliseconds: 16));
    }
    final crs = ctl.camera.crs;
    final travel = (crs.latLngToOffset(ctl.camera.center, 21) - crs.latLngToOffset(const LatLng(_lat, _lon), 21)).distance;
    expect(ctl.camera.zoom, 21);
    expect(painted[0], greaterThan(0));
    expect(painted[0], lessThan(travel / HeldLayer.reach * 0.75));
  });

  testWidgets('a phone has the layer itself', (t) async {
    final child = Container(key: const ValueKey('layer'));
    await t.pumpWidget(Directionality(textDirection: TextDirection.ltr, child: HeldLayer(child: child)));
    expect(find.byKey(const ValueKey('layer')), findsOneWidget);
    expect(find.byType(OverflowBox), findsNothing);
  });
}
