// Radar arrays on screen (views/radar_array_view.dart): Sensors > MESH lists an array with who is there;
// its page draws one dot for the person two radars place together and fits the screen at phone and
// desktop sizes, large text too (nothing scrolls, nothing overflows, every word inside); the edit page
// ticks radars in, spreads them evenly, takes a facing on the number pad and keeps it. Made-up radars.
// RADAR_ARRAY_PNG_DIR: its pictures.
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
import 'package:ouispy_mesh/data/tracker_sound.dart';
import 'package:ouispy_mesh/views/array_tracker.dart';
import 'package:ouispy_mesh/views/mesh_sensor_page.dart';
import 'package:ouispy_mesh/views/mesh_sensors_view.dart';
import 'package:ouispy_mesh/views/radar_array_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

final _shot = GlobalKey();
final _pngDir = Platform.environment['RADAR_ARRAY_PNG_DIR'];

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
      {'id': '6BF500', 'alias': 'Porch front', 'online': true, 'age': 1},
      {'id': '770904', 'alias': 'Porch right', 'online': true, 'age': 1},
      {'id': '6BBC88', 'alias': 'Porch back', 'online': true, 'age': 1},
    ],
  });
  final now = m.now;
  m.ingestTrack({'node': '6BF500', 'seq': 1, 'pres': 1, 'n': 1, 'tg': [[0.8, 2.2, 0.1]]}, now);
  m.ingestTrack({'node': '770904', 'seq': 1, 'pres': 1, 'n': 1, 'tg': [[-2.2, 0.82, 0.1]]}, now);
  m.ingestTrack({'node': '6BBC88', 'seq': 1, 'pres': 1, 'n': 1, 'tg': [[0.3, 3.1, 0.0]]}, now);
  if (arrays) {
    st.radarArrays = [
      const RadarArray(name: 'Back porch mount', radars: [ArrayRadar('6BF500', 0), ArrayRadar('770904', 90), ArrayRadar('6BBC88', 180)]).toJson(),
    ];
    st.radarArraysMine = true;
  }
  return (m, st);
}

const _sizes = [(412.0, 915.0, 1.0), (412.0, 915.0, 1.3), (360.0, 640.0, 1.0), (320.0, 568.0, 1.3), (1440.0, 900.0, 1.0), (1000.0, 640.0, 1.0)];

Widget _app(Widget home, double scale, double w) => MaterialApp(
  theme: buildTheme(),
  builder: (c, child) => MediaQuery(
    data: MediaQuery.of(c).copyWith(textScaler: TextScaler.linear(scale), padding: w < 600 ? const EdgeInsets.only(top: 32, bottom: 24) : EdgeInsets.zero),
    child: child!,
  ),
  home: RepaintBoundary(key: _shot, child: home),
);

/// Nothing that scrolls, nothing that overflowed, every word inside the screen.
void _fits(WidgetTester t, String what) {
  expect(t.takeException(), isNull, reason: what);
  final page = find.byType(RadarArrayPage);
  expect(find.descendant(of: page, matching: find.byType(Scrollable)), findsNothing, reason: '$what scrolls');
  final box = t.getRect(page).inflate(0.5);
  for (final e in find.descendant(of: page, matching: find.byType(Text)).evaluate()) {
    final r = t.getRect(find.byElementPredicate((x) => x == e));
    expect(box.contains(r.topLeft) && box.contains(r.bottomRight), isTrue, reason: '$what: "${(e.widget as Text).data}" at $r outside $box');
  }
}

RadarArrayPainter _painter(WidgetTester t) =>
    t.widget<CustomPaint>(find.byKey(const ValueKey('radar-array-plot'))).painter! as RadarArrayPainter;

void main() {
  setUpAll(_fonts);
  final keep = RadarArrays.I;
  tearDown(() => RadarArrays.I = keep);

  for (final (w, h, scale) in _sizes) {
    testWidgets('$w x $h, text x$scale: the round view fits, the shared person one dot', (t) async {
      t.view.physicalSize = Size(w * 2, h * 2);
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      await _seed(t);
      await t.pumpWidget(_app(const RadarArrayPage(index: 0), scale, w));
      await t.pump(const Duration(milliseconds: 300));
      _fits(t, 'the round view');
      final p = _painter(t);
      expect(p.dots, hasLength(2), reason: 'the person the front and right radars both place is one dot, the back one\'s another');
      expect(p.facings, [0, 90, 180]);
      expect(find.text('Back porch mount'), findsOneWidget);
      expect(find.text('2 PEOPLE'), findsOneWidget);
      expect(find.textContaining(RegExp('3[ \u00a0]of[ \u00a0]3')), findsOneWidget);
      final plot = t.getRect(find.byKey(const ValueKey('radar-array-plot')));
      expect(plot.shortestSide, greaterThan(w < 400 ? 170 : (w < 600 ? 220 : 400)), reason: 'the circle as big as the screen lets it');
      await _snap(t, 'array-${w.round()}x${h.round()}-$scale');
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 2));
    });
  }

  testWidgets('their word with nobody placed is no one; gone silent, no one shown old', (t) async {
    t.view.physicalSize = const Size(412 * 2, 915 * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    final (m, _) = await _seed(t);
    // the three now say someone but place nobody
    for (final n in ['6BF500', '770904', '6BBC88']) {
      m.ingestTrack({'node': n, 'seq': 2, 'pres': 1, 'n': 1, 'dist': 1.4}, m.now);
    }
    await t.pumpWidget(_app(const RadarArrayPage(index: 0), 1, 412));
    await t.pump(const Duration(milliseconds: 300));
    expect(_painter(t).dots, isEmpty);
    expect(find.text('NOBODY'), findsOneWidget);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets('Sensors > MESH: the array a row with who is there; it opens the round view', (t) async {
    t.view.physicalSize = const Size(412 * 2, 915 * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await _seed(t);
    await t.pumpWidget(_app(const Scaffold(body: MeshSensorsPane()), 1, 412));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('Radar arrays'.toUpperCase()), findsWidgets);
    expect(find.text('Back porch mount'), findsOneWidget);
    expect(find.textContaining('3 heard · 2 people'), findsOneWidget);
    await _snap(t, 'mesh-list');
    await t.tap(find.text('Back porch mount'));
    await t.pump(); await t.pump(const Duration(seconds: 1));
    expect(find.byType(RadarArrayPage), findsOneWidget);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets('a new array: radars ticked in spread evenly, a facing typed on the number pad, kept', (t) async {
    t.view.physicalSize = const Size(412 * 2, 915 * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    final (_, st) = await _seed(t, arrays: false);
    await t.pumpWidget(_app(const RadarArrayEditPage(), 1, 412));
    await t.pump(const Duration(milliseconds: 300));
    await t.enterText(find.byType(TextField), 'Shed mount');
    await t.tap(find.text('Porch front'));
    await t.pump();
    await t.tap(find.text('Porch right'));
    await t.pump();
    await t.tap(find.text('Porch back'));
    await t.pump();
    expect(find.text('0°'), findsOneWidget);
    expect(find.text('120°'), findsOneWidget);
    expect(find.text('240°'), findsOneWidget);
    await t.pump(const Duration(milliseconds: 400));
    await _snap(t, 'edit');
    // the mount's back one faces 200 here
    await t.tap(find.text('240°'));
    await t.pump(); await t.pump(const Duration(seconds: 1));
    final field = t.widget<TextField>(find.descendant(of: find.byType(AlertDialog), matching: find.byType(TextField)));
    expect(field.keyboardType, TextInputType.number, reason: 'the number pad, never the full keyboard');
    await t.enterText(find.descendant(of: find.byType(AlertDialog), matching: find.byType(TextField)), '200');
    await t.tap(find.text('Set'));
    await t.pump(); await t.pump(const Duration(seconds: 1));
    expect(find.text('200°'), findsOneWidget);
    await t.tap(find.text('Save'));
    await t.pump(); await t.pump(const Duration(seconds: 1));
    final a = RadarArrays.I.all.single;
    expect(a.name, 'Shed mount');
    expect(a.radars, const [ArrayRadar('6BF500', 0), ArrayRadar('770904', 120), ArrayRadar('6BBC88', 200)]);
    expect(st.radarArraysMine, isTrue);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 6)); // the store's save timer
  });

  group('the alien look: the motion tracker, round', () {
    final allowed0 = TrackerSound.I.allowed;
    setUp(() => TrackerSound.I.allowed = () => false);
    tearDown(() => TrackerSound.I.allowed = allowed0);

    for (final (w, h, scale) in _sizes) {
      testWidgets('$w x $h, text x$scale: it fits; the shared person one contact, the back one\'s another', (t) async {
        t.view.physicalSize = Size(w * 2, h * 2);
        t.view.devicePixelRatio = 2;
        addTearDown(t.view.reset);
        await _seed(t);
        RadarArrays.I.alien = true;
        await t.pumpWidget(_app(const RadarArrayPage(index: 0), scale, w));
        for (var i = 0; i < 20; i++) {
          await t.pump(const Duration(milliseconds: 16));
        }
        _fits(t, 'the alien look');
        expect(find.byKey(const ValueKey('radar-array-plot')), findsNothing);
        final sc = ArrayTracker.debugScene!;
        expect(sc.contacts, hasLength(2));
        expect(sc.facings, [0, 90, 180]);
        expect(sc.wave, isNotNull, reason: 'a wave out on the knock');
        final r = t.getRect(find.byKey(const ValueKey('array-tracker')));
        expect(r.shortestSide, greaterThan(w < 400 ? 170 : (w < 600 ? 220 : 400)));
        await _snap(t, 'alien-${w.round()}x${h.round()}-$scale');
        // the plain view again from its button
        await t.tap(find.byTooltip('Plain round view'));
        await t.pump(const Duration(milliseconds: 100));
        expect(find.byKey(const ValueKey('radar-array-plot')), findsOneWidget);
        expect(RadarArrays.I.alien, isFalse);
        await t.pumpWidget(const SizedBox());
        await t.pump(const Duration(seconds: 6));
      });
    }

    testWidgets('their word with nobody placed: no contact, nothing lit', (t) async {
      t.view.physicalSize = const Size(412 * 2, 915 * 2);
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      final (m, _) = await _seed(t);
      for (final n in ['6BF500', '770904', '6BBC88']) {
        m.ingestTrack({'node': n, 'seq': 2, 'pres': 1, 'n': 1, 'dist': 0.5}, m.now);
      }
      RadarArrays.I.alien = true;
      await t.pumpWidget(_app(const RadarArrayPage(index: 0), 1, 412));
      for (var i = 0; i < 60; i++) {
        await t.pump(const Duration(milliseconds: 16));
      }
      final sc = ArrayTracker.debugScene!;
      expect(sc.contacts, isEmpty);
      expect(sc.dist, isNull, reason: 'no metres for a word alone (the 0.5 m it says is not a person placed)');
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 6));
    });

    test('where a contact sits and when the wave reaches it', () {
      const c = Offset(100, 100);
      expect(arraySpot(c, 50, const Offset(0, 3), 6), const Offset(100, 75));
      final s = arraySpot(c, 50, const Offset(9, 0), 6);
      expect(s.dx, closeTo(150, 1e-9), reason: 'past the reach: on the rim');
      final sw = ArraySweep();
      sw.step(0, [0.5, null]);
      expect(sw.lit(0), 0);
      sw.step(0.35, [0.5, null]);
      expect(sw.lit(0), greaterThan(0.9), reason: 'lit as the wave passes half way');
      sw.step(1.1, [0.5, null]);
      expect(sw.lit(1), 0);
    });
  });

  testWidgets('its radars one by one: each opens its own page', (t) async {
    t.view.physicalSize = const Size(412 * 2, 915 * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await _seed(t);
    await t.pumpWidget(_app(const RadarArrayPage(index: 0), 1, 412));
    await t.pump(const Duration(milliseconds: 300));
    await t.tap(find.byTooltip('Its radars, one by one'));
    await t.pump();
    await t.pump(const Duration(seconds: 1));
    expect(find.text('Porch front'), findsOneWidget);
    expect(find.text('Porch right'), findsOneWidget);
    expect(find.text('Porch back'), findsOneWidget);
    expect(find.textContaining('Faces 90'), findsOneWidget);
    expect(find.text('Place on the map'), findsOneWidget, reason: 'PLACE ARRAY for this array');
    await _snap(t, 'radars-sheet');
    await t.tap(find.text('Porch right'));
    await t.pump();
    await t.pump(const Duration(seconds: 1));
    expect(find.byType(MeshSensorPage), findsOneWidget);
    expect(t.widget<MeshSensorPage>(find.byType(MeshSensorPage)).node, '770904');
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });
}
