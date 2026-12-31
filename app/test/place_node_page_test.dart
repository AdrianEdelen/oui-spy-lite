// Placing a node and aiming a mesh radar (views/place_node_page.dart): the map slides under a cross,
// PLACE HERE, then a radar's cone, to scale, swings round to a finger dragged on the map. And the
// cone itself (views/sense_cone.dart): each point of its arc exactly its range out, measured on the
// WGS84 ellipsoid by a measure of its own (Vincenty), its edges exactly its field of view apart.
// Made-up node 5E2A01 at a made-up place. SENSE_PNG_DIR=<dir> writes pictures of the page.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/mesh_sensors.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/place_node_page.dart';
import 'package:ouispy_mesh/views/sense_cone.dart';
import 'package:shared_preferences/shared_preferences.dart';

const node = '5E2A01';
final _shot = GlobalKey();
final _pngDir = Platform.environment['SENSE_PNG_DIR'];

Future<void> _fonts() async {
  final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// A radar on the fleet, [placed] at a made-up spot facing 30°, and its cone as it reports it.
Model _seed({bool placed = true}) {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  m.ingestFleet({
    'nodes': [
      {
        'id': node,
        'alias': 'Hall radar',
        'online': true,
        'color': 60,
        'age': 1,
        'cfg': {'fw': 'Nov30 18:50:43N'},
        if (placed) ...{'lat': 40.0, 'lon': -75.0, 'aim': 30},
      },
    ],
  });
  m.ingestSense({'node': node, 'seq': 1, 'ev': 0, 'kind': 'radar', 'pres': 0, 'n': 0, 'fov': 120, 'rng': 6.0, 'vr': 1.5}, m.now);
  return m;
}

void _size(WidgetTester t, double w, double h) {
  t.view.physicalSize = Size(w * 2, h * 2);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
}

Widget _app(Widget home) => MaterialApp(theme: buildTheme(), home: RepaintBoundary(key: _shot, child: home));

/// Which way [p] is from [at], degrees from true north: its way north and its way east each
/// measured by Vincenty, not by the code under test.
double _measuredBearing(LatLng at, LatLng p) {
  const v = Distance(roundResult: false);
  final north = v.distance(at, LatLng(p.latitude, at.longitude)) * (p.latitude >= at.latitude ? 1 : -1);
  final east = v.distance(LatLng(p.latitude, at.longitude), p) * (p.longitude >= at.longitude ? 1 : -1);
  return (math.atan2(east, north) * 180 / math.pi + 360) % 360;
}

double _off(double a, double b) => ((a - b + 540) % 360 - 180).abs();

void main() {
  setUpAll(() async {
    TestWidgetsFlutterBinding.ensureInitialized();
    await _fonts();
  });

  test('a radar\'s cone on the map: its range to a tenth of a millimetre, its field of view to the hundredth of a degree', () {
    const v = Distance(roundResult: false); // Vincenty, on the WGS84 ellipsoid
    for (final at in const [LatLng(40, -75), LatLng(0.5, 10), LatLng(64, 20), LatLng(-33.9, 151.2)]) {
      for (final aim in const [0.0, 30.0, 135.0, 270.0, 359.0]) {
        final pts = senseConeOutline(at, aim, 120, 6);
        expect(pts.first, at, reason: 'its point is the radar');
        for (final p in pts.skip(1)) {
          expect(v.distance(at, p), closeTo(6.0, 0.0001));
        }
        expect(_off(_measuredBearing(at, pts[1]), aim - 60), lessThan(0.01), reason: 'its left edge');
        expect(_off(_measuredBearing(at, pts.last), aim + 60), lessThan(0.01), reason: 'its right edge');
        expect(_off(_measuredBearing(at, pts[(pts.length - 1) ~/ 2 + 1]), aim), lessThan(0.01), reason: 'its middle, the way it faces');
        // heart and breathing: the arc 1.5 m out, the same width
        final vitals = senseArc(at, aim, 120, 1.5);
        for (final p in vitals) {
          expect(v.distance(at, p), closeTo(1.5, 0.0001));
        }
        expect(_off(_measuredBearing(at, vitals.first), aim - 60), lessThan(0.01));
      }
    }
    // not aimed yet: the whole circle, its range all round
    for (final p in senseConeOutline(const LatLng(40, -75), null, 120, 6)) {
      expect(v.distance(const LatLng(40, -75), p), closeTo(6.0, 0.0001));
    }
    // a person the radar puts 0.86 m out, a little to its right, is that far on the map
    const pp = SensePerson(0.12, 0.85, 0);
    final (la, lo) = senseSpot(40, -75, 30, pp);
    expect(v.distance(const LatLng(40, -75), LatLng(la, lo)), closeTo(pp.range, 0.0001));
    expect(_off(_measuredBearing(const LatLng(40, -75), LatLng(la, lo)), 30 + pp.bearing), lessThan(0.01));
  });

  test('the way a finger points from the radar is the way its cone then faces; what is in the cone', () {
    const at = LatLng(40, -75);
    for (final deg in const [0.0, 45.0, 90.0, 179.0, 181.0, 270.0, 359.0]) {
      final (la, lo) = metresFrom(40, -75, deg, 4);
      final (d, b) = metresTo(40, -75, la, lo);
      expect(d, closeTo(4, 1e-6));
      expect(_off(b, deg), lessThan(1e-6));
      expect(inSenseCone(at, deg, 120, 6, LatLng(la, lo)), isTrue);
      expect(inSenseCone(at, (deg + 180) % 360, 120, 6, LatLng(la, lo)), isFalse, reason: 'behind it');
      expect(inSenseCone(at, (deg + 61) % 360, 120, 6, LatLng(la, lo)), isFalse, reason: 'just outside its edge');
      expect(inSenseCone(at, (deg + 59) % 360, 120, 6, LatLng(la, lo)), isTrue, reason: 'just inside its edge');
    }
    final (la, lo) = metresFrom(40, -75, 10, 6.5);
    expect(inSenseCone(at, 10, 120, 6, LatLng(la, lo)), isFalse, reason: 'past its range');
    expect(inSenseCone(at, null, 120, 7, LatLng(la, lo)), isTrue, reason: 'not aimed: all round it');
  });

  testWidgets('aiming a radar: a finger dragged on the map is the way it faces, to the degree', (t) async {
    final m = _seed();
    _size(t, 430, 900);
    await t.pumpWidget(_app(const PlaceNodePage(node: node, aim: true)));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('Aim Hall radar'), findsOneWidget);
    expect(find.text('STEP 2 OF 2  ·  AIM'), findsOneWidget);
    expect(find.text('FACING 30°  NORTH EAST'), findsOneWidget);
    expect(find.text('6 m'), findsOneWidget, reason: 'the handle at the end of its cone: how far it reaches');
    expect(find.textContaining('120° across, out to 6 m'), findsOneWidget);
    expect(find.textContaining('heart and breathing inside 1.5 m'), findsOneWidget);
    await _snap(t, 'aim-430');

    final pad = find.byKey(const ValueKey('aim-pad'));
    await t.drag(pad, const Offset(140, 0)); // from the radar out to the right
    await t.pump();
    expect(find.text('FACING 90°  EAST'), findsOneWidget);
    await t.drag(pad, const Offset(-100, 100)); // down and to the left
    await t.pump();
    expect(find.text('FACING 225°  SOUTH WEST'), findsOneWidget);
    await t.tap(find.byIcon(Ph.arrowClockwise));
    await t.pump();
    expect(find.text('FACING 230°  SOUTH WEST'), findsOneWidget);
    await t.tap(find.byIcon(Ph.arrowCounterClockwise));
    await t.tap(find.byIcon(Ph.arrowCounterClockwise));
    await t.pump();
    expect(find.text('FACING 220°  SOUTH WEST'), findsOneWidget);
    await _snap(t, 'aim-430-turned');
    expect(m.nodes[node]!.aim, 30, reason: 'nothing kept until SAVE');
  });

  testWidgets('placing a radar: the map slides under a cross, its name over it, then straight on to aim it', (t) async {
    _seed(placed: false);
    _size(t, 430, 900);
    await t.pumpWidget(_app(const PlaceNodePage(node: node)));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('Place Hall radar'), findsOneWidget);
    expect(find.text('STEP 1 OF 2  ·  PLACE'), findsOneWidget);
    expect(find.text('Hall radar'), findsOneWidget, reason: 'its name over the cross');
    expect(find.textContaining('Drag the map until the cross is where Hall radar stands'), findsOneWidget);
    await _snap(t, 'place-430');
    await t.tap(find.text('Place here'));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('Aim Hall radar'), findsOneWidget);
    expect(find.text('STEP 2 OF 2  ·  AIM'), findsOneWidget);
    expect(find.text('NOT AIMED YET'), findsOneWidget);
    await t.tap(find.text('Move it'));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('STEP 1 OF 2  ·  PLACE'), findsOneWidget, reason: 'back to where it stands');
  });
}
