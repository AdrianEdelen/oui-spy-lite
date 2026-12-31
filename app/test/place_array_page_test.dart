// PLACE ARRAY (views/place_array_page.dart): pick the radar in each of the mount's three 120 degree
// sections, put the mount under the cross, turn its front with a finger; SAVE keeps the array and places
// and aims each radar from it. Radars and arrays placed already show the whole way. And the sums: an
// array's place and front from its radars' own (radar_array.dart arrayPlace), each radar's aim, a merged
// person put on the map. Made-up radars at a made-up place. PLACE_ARRAY_PNG_DIR: its pictures.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/radar_array.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/data/mesh_sensors.dart';
import 'package:ouispy_mesh/views/place_array_page.dart';
import 'package:ouispy_mesh/views/place_node_page.dart' show nodeAt;
import 'package:shared_preferences/shared_preferences.dart';

final _shot = GlobalKey();
final _pngDir = Platform.environment['PLACE_ARRAY_PNG_DIR'];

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

/// The user's three radars on the fleet, the mount's front and right ones both placing one person, the
/// back one another; the arrays on a store of the test's own.
Future<(Model, MeshStore)> _seed(WidgetTester t, {bool arrays = true}) async {
  SharedPreferences.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  await t.runAsync(s.load);
  final st = MeshStore.test(null, false);
  RadarArrays.I = RadarArrays(store: st);
  m.ingestFleet({
    'nodes': [
      {'id': '6BF500', 'cfg': {'fw': 'Nov30 18:50:43N'}, 'alias': 'Porch front', 'online': true, 'age': 1},
      {'id': '770904', 'cfg': {'fw': 'Nov30 18:50:43N'}, 'alias': 'Porch right', 'online': true, 'age': 1},
      {'id': '6BBC88', 'cfg': {'fw': 'Nov30 18:50:43N'}, 'alias': 'Porch back', 'online': true, 'age': 1},
      // a radar placed on its own already, and an array placed already, elsewhere in the yard
      {'id': '5E2A01', 'alias': 'Gate radar', 'cfg': {'fw': 'Nov30 18:50:43N'}, 'online': true, 'age': 1, 'lat': 40.0001, 'lon': -75.0001, 'aim': 200},
      {'id': '5E2A02', 'alias': 'Shed radar', 'cfg': {'fw': 'Nov30 18:50:43N'}, 'online': true, 'age': 1, 'lat': 39.9999, 'lon': -74.9999, 'aim': 45},
    ],
  });
  final now = m.now;
  m.ingestTrack({'node': '6BF500', 'seq': 1, 'pres': 1, 'n': 1, 'tg': [[0.8, 2.2, 0.1]]}, now);
  m.ingestTrack({'node': '770904', 'seq': 1, 'pres': 1, 'n': 1, 'tg': [[-2.2, 0.82, 0.1]]}, now);
  m.ingestTrack({'node': '6BBC88', 'seq': 1, 'pres': 1, 'n': 1, 'tg': [[0.3, 3.1, 0.0]]}, now);
  if (arrays) {
    st.radarArrays = [
      const RadarArray(name: 'Shed mount', radars: [ArrayRadar('5E2A02', 0)]).toJson(),
    ];
    st.radarArraysMine = true;
  }
  return (m, st);
}


Widget _app(Widget home) => MaterialApp(theme: buildTheme(), home: RepaintBoundary(key: _shot, child: home));

void _size(WidgetTester t, double w, double h) {
  t.view.physicalSize = Size(w * 2, h * 2);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
}

double _off(double a, double b) => ((a - b + 540) % 360 - 180).abs();

void main() {
  setUpAll(_fonts);
  final keep = RadarArrays.I;
  tearDown(() => RadarArrays.I = keep);

  test('an array placed: each radar faces the front plus its section; the place and front read back from them', () {
    const a = RadarArray(name: 'Porch', radars: [ArrayRadar('6BF500', 0), ArrayRadar('770904', 120), ArrayRadar('6BBC88', 240)]);
    final aims = arrayAims(a, 300);
    expect(aims, {'6BF500': 300.0, '770904': 60.0, '6BBC88': 180.0}, reason: 'round past north');
    final got = {for (final e in aims.entries) e.key: (40.0, -75.0, e.value)};
    final p = arrayPlace(a, (n) => got[n])!;
    expect(p.lat, 40.0);
    expect(p.lon, -75.0);
    expect(p.front, closeTo(300, 1e-9));
    expect(arrayPlace(a, (_) => null), isNull, reason: 'none placed');
    expect(arrayPlace(a, (n) => (40.0, -75.0, null)), isNull, reason: 'placed, none aimed: no front');
    // only the back one aimed: the front still follows from it
    expect(arrayPlace(a, (n) => n == '6BBC88' ? (40.0, -75.0, 10.0) : null)!.front, closeTo(130, 1e-9));
  });

  test('a person the array places goes on the map the way its front faces, as far out', () {
    const p = ArrayPlace(40, -75, 90); // its front east
    // straight ahead of the front, 3 m
    var (la, lo) = arrayDotSpot(p, const ArrayDot(0, 3, {0}, 1));
    var (d, b) = metresTo(40, -75, la, lo);
    expect(d, closeTo(3, 1e-6));
    expect(_off(b, 90), lessThan(1e-6));
    // 2 m to the right of the front: south
    (la, lo) = arrayDotSpot(p, const ArrayDot(2, 0, {0}, 1));
    (d, b) = metresTo(40, -75, la, lo);
    expect(d, closeTo(2, 1e-6));
    expect(_off(b, 180), lessThan(1e-6));
  });

  testWidgets('placing an array: a radar for each section, the cross, a finger turns its front; SAVE places and aims all three', (t) async {
    final (m, st) = await _seed(t);
    _size(t, 412, 915);
    await t.pumpWidget(_app(const PlaceArrayPage()));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('Place an array'), findsOneWidget);
    expect(find.text('STEP 1 OF 3  ·  RADARS'), findsOneWidget);
    expect(find.text('SECTION 1'), findsOneWidget);
    expect(find.text('SECTION 2'), findsOneWidget);
    expect(find.text('SECTION 3'), findsOneWidget);
    expect(find.text('the front'), findsOneWidget);
    expect(find.text('120° round'), findsOneWidget);
    expect(find.text('240° round'), findsOneWidget);
    await _snap(t, 'radars-empty');

    // not all picked: it says so, and stays
    await t.tap(find.text('Next: place it'));
    await t.pump();
    expect(find.text('Pick a radar for each section'), findsOneWidget);

    Future<void> pick(int i, String name) async {
      await t.tap(find.byKey(ValueKey('section-$i')));
      await t.pumpAndSettle();
      await t.tap(find.text(name).last);
      await t.pumpAndSettle();
    }

    await pick(0, 'Porch front');
    await pick(1, 'Porch right');
    // a radar picked for one section is not offered for another
    await t.tap(find.byKey(const ValueKey('section-2')));
    await t.pumpAndSettle();
    expect(find.text('Porch front'), findsOneWidget, reason: 'only where it is picked, not in the list');
    await t.tap(find.text('Porch back').last);
    await t.pumpAndSettle();
    await t.enterText(find.byKey(const ValueKey('array-name')), 'Back porch mount');
    await t.pump();
    await _snap(t, 'radars-picked');

    await t.tap(find.text('Next: place it'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 300)); // the map says it is ready a frame after it is laid out
    expect(find.text('STEP 2 OF 3  ·  PLACE'), findsOneWidget);
    expect(find.text('Place Back porch mount'), findsOneWidget);
    expect(find.text('Shed mount'), findsOneWidget, reason: 'an array placed already shows, named, while placing a new one');
    await _snap(t, 'place');

    await t.tap(find.text('Place here'));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('STEP 3 OF 3  ·  AIM'), findsOneWidget);
    expect(find.text('FRONT 0°  NORTH'), findsOneWidget);
    expect(find.text('FRONT'), findsOneWidget);
    for (final n in ['Porch front', 'Porch right', 'Porch back']) {
      expect(find.text(n), findsWidgets, reason: '$n named in its section');
    }
    final pad = find.byKey(const ValueKey('array-aim-pad'));
    await t.drag(pad, const Offset(140, 0)); // from the mount out to the right
    await t.pump();
    expect(find.text('FRONT 90°  EAST'), findsOneWidget);
    await _snap(t, 'aim');
    expect(m.nodes['6BF500']!.hasPos, isFalse, reason: 'nothing kept until SAVE');

    // back steps back, not out
    await t.binding.handlePopRoute();
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('STEP 2 OF 3  ·  PLACE'), findsOneWidget);
    await t.pump();
    await t.tap(find.text('Place here'));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('FRONT 90°  EAST'), findsOneWidget, reason: 'the front it was turned to, kept');

    await t.tap(find.text('Save'));
    await t.pump();
    final a = RadarArrays.I.all.firstWhere((a) => a.name == 'Back porch mount');
    expect(a.radars, const [ArrayRadar('6BF500', 0), ArrayRadar('770904', 120), ArrayRadar('6BBC88', 240)]);
    expect(m.nodes['6BF500']!.aim, 90);
    expect(m.nodes['770904']!.aim, 210);
    expect(m.nodes['6BBC88']!.aim, 330);
    final p = arrayPlace(a, nodeAt)!;
    expect(p.front, closeTo(90, 1e-9));
    for (final n in ['6BF500', '770904', '6BBC88']) {
      expect(m.nodes[n]!.lat, p.lat);
      expect(m.nodes[n]!.lon, p.lon);
    }
    expect(st.radarArrays.length, 2);
    await t.pump(const Duration(seconds: 6)); // the store's save and the toasts run out
  });
}
