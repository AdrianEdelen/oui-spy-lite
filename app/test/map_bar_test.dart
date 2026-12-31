// The MAP tab (views/map_view.dart) in the app's own frame, on a 412 x 915 phone and a small
// 360 x 640 one: its buttons (drop a pin, draw an area, lock on you, the view round you, save
// offline) in one row along the bottom of the map, in the order they ran down its right side,
// just above the tab bar and clear of the map's credit, each as big as it was. Over the map,
// nothing over anything else: the toggles and what it is locked on at the top; the tiles'
// notes (saved tiles only, saving tiles) and what the next tap does (a pin, an area) above the
// row. The lock-on-you button lit while the map is locked on this phone's Recon, and still the
// one that lets go. A window too narrow for the row scrolls it sideways (never wrapped or
// shrunk), and a map that reaches the screen's bottom inset keeps its row and its credit above
// it. With MAPBAR_PNG_DIR set, each state is saved there as a PNG in the app's fonts.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// The app's folders (the map's tile cache) in a temporary one.
class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

final _shot = GlobalKey();
final _pngDir = Platform.environment['MAPBAR_PNG_DIR'];

/// The app's fonts (Inter, JetBrains Mono, Phosphor), so text is laid out as on the phone.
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
  for (var i = 0; i < 10; i++) {
    await t.pump(const Duration(milliseconds: 100)); // a tapped button's ink gone
  }
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2.625);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// The header's, the tab bar's and the map's art, loaded before a snapshot.
Future<void> _art(WidgetTester t) async {
  if (_pngDir == null) return;
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    for (final a in [
      'header', 'title', 'moon', 'mtns', 'mtns-land', 'topo', 'fpv', 'fpv-halo', 'marker-crow',
      for (final k in ['hawk', 'skull', 'quad', 'spider', 'marmot', 'raccoon', 'squirrel', 'jar', 'bear', 'mavic', 'car']) ...['marker-$k', 'marker-$k-halo'],
    ]) {
      await precacheImage(AssetImage('assets/art/$a.png'), ctx);
    }
  });
  await t.pump();
}

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

const _lat0 = 35.5950, _lon0 = -82.5510;
final _tmp = Directory.systemTemp.createTempSync('mapbar');

/// A Recon on this phone over Bluetooth (the header live), the mesh round it: the home and a
/// node up the ridge, each hearing the others; three detections between them and a drone in
/// the air with its pilot.
void _scene() {
  PathProviderPlatform.instance = _Paths(_tmp);
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  m.conn('ble')
    ..device = 'recon'
    ..link = Link.up;
  Board.I.nodeId = '49709C';
  m.ingestFleet({
    'nodes': [
      {
        'id': '49709C', 'alias': 'Recon', 'lat': _lat0, 'lon': _lon0, 'online': true, 'age': 1, 'color': 190,
        'cfg': {'nbr': [['A1B2C3', -63, 1], ['5D1E00', -77, 3]]},
      },
      {
        'id': 'A1B2C3', 'alias': 'Home', 'is_home': true, 'lat': _lat0 + 0.0042, 'lon': _lon0 - 0.0051, 'online': true, 'age': 2, 'color': 300,
        'cfg': {'nbr': [['49709C', -65, 1], ['5D1E00', -82, 4]]},
      },
      {
        'id': '5D1E00', 'alias': 'Ridge', 'lat': _lat0 - 0.0033, 'lon': _lon0 + 0.0056, 'online': true, 'age': 3, 'color': 40,
        'cfg': {'nbr': [['49709C', -76, 2], ['A1B2C3', -84, 5]]},
      },
    ],
  }, src: 'ble');
  final now = m.now;
  void target(String mac, String descr, String type, String dom, List<Seen> seen) => m.targets[mac] = Target(mac)
    ..descr = descr
    ..type = type
    ..dom = dom
    ..first = now - 600
    ..last = now - 2
    ..hits = 12
    ..seen = seen;
  target('00:25:DF:11:22:33', 'Flock camera', 'WIFI', 'wifi', [Seen('49709C', -58, 1), Seen('5D1E00', -70, 2)]);
  target('58:7A:62:0C:44:19', 'Axon body camera', 'BLE', 'ble', [Seen('49709C', -66, 2), Seen('A1B2C3', -73, 3)]);
  target('E0:4E:7A:9B:10:02', 'Tracker', 'BLE', 'ble', [Seen('A1B2C3', -61, 1), Seen('5D1E00', -79, 4)]);
  m.drones['60:60:1F:AA:BB:CC'] = Drone({
    'mac': '60:60:1F:AA:BB:CC',
    'alias': 'Mavic 3',
    'lat': _lat0 + 0.0019,
    'lon': _lon0 + 0.0021,
    'plat': _lat0 + 0.0002,
    'plon': _lon0 + 0.0037,
    'hdg': 40,
    'first': now - 240,
    'last': now - 1,
    'pilot_dist_m': 260,
    'track': [
      [_lat0 + 0.0004, _lon0 + 0.0030],
      [_lat0 + 0.0011, _lon0 + 0.0027],
      [_lat0 + 0.0019, _lon0 + 0.0021],
    ],
  });
}

/// The app's frame (the header, the search, the tab bar) with the real MAP tab.
Widget _shell() => RepaintBoundary(
  key: _shot,
  child: MaterialApp(
    debugShowCheckedModeBanner: false,
    theme: buildTheme(),
    home: Shell(pages: [for (final n in ['Devices', 'Map', 'Drones', 'FPV', 'Fleet']) n == 'Map' ? const MapView() : Center(child: Text('$n page', style: T.meta))]),
  ),
);

/// The map's buttons, left to right.
List<Finder> _buttons() {
  final row = find.byKey(const ValueKey('map-buttons'));
  expect(row, findsOneWidget, reason: 'the buttons in one row');
  final ms = find.descendant(of: row, matching: find.byType(Material));
  return [for (var i = 0; i < ms.evaluate().length; i++) ms.at(i)];
}

Finder _box(Finder text) => find.ancestor(of: text, matching: find.byType(Container)).first;

/// What is drawn over the map, by name: the toggles' strips, the banners and notes, what the
/// next tap does, the credit, and each button.
Map<String, Rect> _overlays(WidgetTester t) {
  final strip = find.ancestor(of: find.text('MORE'), matching: find.byType(IntrinsicHeight));
  final more = find.ancestor(of: find.text('LAYER'), matching: find.byType(IntrinsicHeight));
  final lock = find.byKey(const ValueKey('mapRow:lock'));
  final out = <String, Rect>{
    'the toggles': t.getRect(strip.first),
    if (lock.evaluate().isNotEmpty) 'the lock': t.getRect(lock),
    if (more.evaluate().isNotEmpty) 'More': t.getRect(more.first),
    'the credit': t.getRect(find.descendant(of: find.byType(MapCredit), matching: find.byType(Container)).first),
  };
  for (final (name, text) in [
    ('saved tiles only', find.text('Saved tiles only')),
    ('saving tiles', find.textContaining('Saving tiles')),
    ('the pin bar', find.text('Tap where the pin goes')),
    ('the area bar', find.textContaining('corner')),
    ('the ruler bar', find.text('POINT TO POINT')),
  ]) {
    if (text.evaluate().isNotEmpty) out[name] = t.getRect(_box(text));
  }
  for (final (i, b) in _buttons().indexed) {
    out['button ${i + 1}'] = t.getRect(b);
  }
  return out;
}

/// The buttons in one row along the bottom of the map: as big as they were (46 square), the
/// same height, side by side left to right (none over another), all inside the map, just above
/// its credit and so above the tab bar; and nothing drawn over the map over anything else.
void _rowChecks(WidgetTester t, String where) {
  final map = t.getRect(find.byType(FlutterMap));
  final credit = t.getRect(find.descendant(of: find.byType(MapCredit), matching: find.byType(Container)).first);
  final bs = [for (final b in _buttons()) t.getRect(b)];
  expect(bs, hasLength(6), reason: 'six buttons ($where)');
  for (final (i, r) in bs.indexed) {
    final what = 'button ${i + 1} ($where)';
    expect(r.size, const Size(46, 46), reason: 'as big as it was: $what');
    expect(r.top, closeTo(bs.first.top, 0.01), reason: 'in the one row: $what');
    expect(r.left, greaterThanOrEqualTo(map.left), reason: 'inside the map: $what');
    expect(r.right, lessThanOrEqualTo(map.right), reason: 'inside the map: $what');
    expect(r.bottom, lessThanOrEqualTo(credit.top), reason: 'clear of the credit: $what');
    expect(credit.top - r.bottom, lessThan(8), reason: 'just over the credit, along the bottom: $what');
    if (i > 0) expect(r.left, greaterThan(bs[i - 1].right), reason: 'beside the one before it, not over it: $what');
  }
  expect(map.bottom - bs.first.bottom, lessThan(MapCredit.height + 8), reason: 'along the bottom of the map, just above the tab bar ($where)');
  final all = _overlays(t);
  final names = all.keys.toList();
  for (var i = 0; i < names.length; i++) {
    final a = all[names[i]]!;
    expect(a.top, greaterThanOrEqualTo(map.top - 0.01), reason: '${names[i]} inside the map ($where)');
    expect(a.bottom, lessThanOrEqualTo(map.bottom + 0.01), reason: '${names[i]} inside the map ($where)');
    for (var j = i + 1; j < names.length; j++) {
      expect(a.overlaps(all[names[j]]!), isFalse, reason: '${names[i]} clear of ${names[j]} ($where)');
    }
  }
}

/// Spots on the map with nothing on them (no marker, name, bar or button within a finger's
/// width), the nearest to each of [near] (fractions of the map's width and height) and well
/// apart: where a tap lands on the map itself.
List<Offset> _freeSpots(WidgetTester t, List<Offset> near) {
  final map = t.getRect(find.byType(FlutterMap));
  final taken = <Rect>[
    ..._overlays(t).values,
    // everything on the map that takes a tap (its markers and names), but the map itself
    for (final e in find.descendant(of: find.byType(FlutterMap), matching: find.byType(GestureDetector)).evaluate())
      if (e.renderObject case final RenderBox b when b.hasSize) b.localToGlobal(Offset.zero) & b.size,
  ].where((r) => r.width < map.width - 1 || r.height < map.height - 1).map((r) => r.inflate(24)).toList();
  final free = [
    for (var y = map.top + 30; y < map.bottom - 30; y += 10)
      for (var x = map.left + 30; x < map.right - 30; x += 10)
        if (!taken.any((r) => r.contains(Offset(x, y)))) Offset(x, y),
  ];
  final out = <Offset>[];
  for (final f in near) {
    final want = Offset(map.left + f.dx * map.width, map.top + f.dy * map.height);
    final ok = free.where((p) => out.every((q) => (q - p).distance >= 50)).toList()..sort((a, b) => (a - want).distance.compareTo((b - want).distance));
    expect(ok, isNotEmpty, reason: 'room on the map for a tap');
    out.add(ok.first);
  }
  return out;
}

/// The lock-on-you button: lit in your color (a heavier frame, the filled arrow) while locked
/// on you, plain when not.
void _lockLit(WidgetTester t, bool on, String where) {
  final b = _buttons()[3];
  final side = (t.widget<Material>(b).shape! as RoundedRectangleBorder).side;
  final icon = t.widget<Icon>(find.descendant(of: b, matching: find.byType(Icon)));
  expect(icon.icon, on ? PhF.navigationArrow : Ph.navigationArrow, reason: where);
  expect(icon.color, on ? C.me : C.text, reason: where);
  expect(side.color, on ? C.me : C.silkLine, reason: where);
  expect(side.width, on ? 2 : 1, reason: where);
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  tearDownAll(() {
    try {
      _tmp.deleteSync(recursive: true);
    } catch (_) {}
  });

  testWidgets('the MAP tab\'s buttons: one row along the bottom of the map, nothing over anything else, on a phone and a small one', (t) async {
    await t.runAsync(_fonts);
    if (_pngDir != null) debugDisableShadows = false; // the glows, as on the phone
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    for (final (w, h, name) in [(412.0, 915.0, 'phone'), (360.0, 640.0, 'small')]) {
      _scene();
      t.view.physicalSize = Size(w * 2.625, h * 2.625);
      t.view.devicePixelRatio = 2.625;
      await t.pumpWidget(_shell());
      await t.pump();
      await _art(t);
      await t.tap(find.text('MAP'));
      await _settle(t);
      final where = 'the $name ($w x $h)';

      // locked on this phone's Recon by default, its button lit; the detections, the drone
      // and its pilot round it
      expect(find.byTooltip('Locked on Recon'), findsOneWidget, reason: where);
      await _snap(t, '${name}_1_locked');
      // the buttons as they were, left to right as they were top to bottom
      expect([for (final b in _buttons()) t.widget<Icon>(find.descendant(of: b, matching: find.byType(Icon))).icon], [Ph.mapPin, Ph.selection, Ph.ruler, PhF.navigationArrow, Ph.crosshair, Ph.downloadSimple], reason: where);
      _lockLit(t, true, where);
      _rowChecks(t, where);

      // the lock's own button goes three steps: Drive (its wheel, the map turned the way you go,
      // still locked), then it lets go, then it takes hold again
      await t.tap(_buttons()[3]);
      await _settle(t, 2);
      expect(find.byTooltip('Driving: turns as you move'), findsOneWidget, reason: 'Drive ($where)');
      expect(t.widget<Icon>(find.descendant(of: _buttons()[3], matching: find.byType(Icon))).icon, PhF.steeringWheel, reason: 'the wheel ($where)');
      _rowChecks(t, '$where, driving');
      await t.tap(_buttons()[3]);
      await _settle(t, 2);
      expect(find.byTooltip(RegExp('^Locked on')), findsNothing, reason: 'let go ($where)');
      expect(find.textContaining('Driving'), findsNothing, reason: 'Drive ends with the lock ($where)');
      _lockLit(t, false, where);
      await t.tap(_buttons()[3]);
      await _settle(t, 2);
      expect(find.byTooltip('Locked on Recon'), findsOneWidget, reason: 'locked again ($where)');
      _lockLit(t, true, where);

      // everything at once: More open, a pin to drop, saved tiles only, and this view's tiles
      // being saved (the save button now its cancel)
      await t.tap(_buttons()[0]);
      await t.tap(find.text('MORE'));
      App.I.s.tilesOnline = false;
      App.I.m.changed();
      await _settle(t, 3);
      await t.tap(_buttons()[5]);
      await t.pump();
      await t.pump(const Duration(milliseconds: 400));
      await t.tap(find.byKey(const ValueKey('save-here')));
      await t.pump();
      await t.pump(const Duration(milliseconds: 400));
      expect(find.text('Tap where the pin goes'), findsOneWidget, reason: where);
      expect(find.text('Saved tiles only'), findsOneWidget, reason: where);
      expect(find.textContaining('Saving tiles'), findsOneWidget, reason: where);
      expect(t.widget<Icon>(find.descendant(of: _buttons()[5], matching: find.byType(Icon))).icon, Ph.x, reason: 'the save button cancels it now ($where)');
      await _snap(t, '${name}_2_everything');
      _rowChecks(t, '$where, More open, a pin to drop, saved tiles only, saving tiles');
      // cancelled: the note goes (and its toast with it)
      await t.tap(_buttons()[5]);
      for (var i = 0; i < 40 && find.textContaining('Saving tiles').evaluate().isNotEmpty; i++) {
        await _settle(t, 1);
      }
      expect(find.textContaining('Saving tiles'), findsNothing, reason: where);
      await t.pump();
      for (var i = 0; i < 80 && find.byType(SnackBar).evaluate().isNotEmpty; i++) {
        await t.pump(const Duration(milliseconds: 100));
      }
      expect(find.byType(SnackBar), findsNothing, reason: 'the toast gone ($where)');

      // an area being drawn round the Recon (More closed, tiles fetched again): its bar, with
      // undo and Done, above the row too
      await t.tap(find.text('MORE'));
      App.I.s.tilesOnline = true;
      App.I.m.changed();
      await t.tap(_buttons()[1]);
      await _settle(t, 2);
      expect(find.text('Saved tiles only'), findsNothing, reason: where);
      for (final p in _freeSpots(t, const [Offset(0.1, 0.5), Offset(0.9, 0.45), Offset(0.5, 0.7)])) {
        await t.tapAt(p);
        await t.pump(const Duration(milliseconds: 400)); // past a double tap: a tap
      }
      await _settle(t, 2);
      expect(find.text('3 corners'), findsOneWidget, reason: where);
      await _snap(t, '${name}_3_area');
      _rowChecks(t, '$where, an area being drawn');
      await t.tap(find.descendant(of: _box(find.text('3 corners')), matching: find.byIcon(Ph.x)));
      await _settle(t, 2);
      expect(find.textContaining('corner'), findsNothing);

      // the ruler out, A and B placed: its bar above the row too, over nothing else
      await t.tap(_buttons()[2]);
      await _settle(t, 2);
      for (final p in _freeSpots(t, const [Offset(0.15, 0.5), Offset(0.85, 0.45)])) {
        await t.tapAt(p);
        await t.pump(const Duration(milliseconds: 400)); // past a double tap: a tap
      }
      await _settle(t, 2);
      expect(find.text('POINT TO POINT'), findsOneWidget, reason: where);
      expect(find.textContaining(' from A'), findsOneWidget, reason: 'the range taken ($where)');
      await _snap(t, '${name}_4_ruler');
      _rowChecks(t, '$where, the ruler out');
      await t.tap(_buttons()[2]);
      await _settle(t, 2);
      expect(find.text('POINT TO POINT'), findsNothing, reason: 'its button puts it away ($where)');

      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 2));
    }
    FlutterError.onError = onError;
    debugDisableShadows = true;
    t.view.reset();
    Board.I.nodeId = '';
  });

  testWidgets('a window too narrow for the row: it scrolls sideways, the buttons never wrapped or shrunk; a map down to the screen\'s inset keeps the row and its credit above it', (t) async {
    await t.runAsync(_fonts);
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return;
      onError?.call(d);
    };
    _scene();
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;

    // 250 wide: less than the six buttons need
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: const Scaffold(
          backgroundColor: C.bg,
          body: Row(crossAxisAlignment: CrossAxisAlignment.stretch, children: [SizedBox(width: 250, child: MapView())]),
        ),
      ),
    );
    await _settle(t);
    final map = t.getRect(find.byType(FlutterMap));
    var bs = [for (final b in _buttons()) t.getRect(b)];
    expect(bs, hasLength(6));
    for (final r in bs) {
      expect(r.size, const Size(46, 46), reason: 'never shrunk');
      expect(r.top, closeTo(bs.first.top, 0.01), reason: 'never wrapped');
    }
    final row = find.byKey(const ValueKey('map-buttons'));
    final pos = t.state<ScrollableState>(find.descendant(of: row, matching: find.byType(Scrollable))).position;
    expect(pos.maxScrollExtent, greaterThan(0), reason: 'it scrolls');
    expect(bs.last.right, greaterThan(map.right), reason: 'the last one past the edge, a scroll away');
    await t.drag(_buttons()[3], const Offset(-200, 0));
    await _settle(t, 3);
    bs = [for (final b in _buttons()) t.getRect(b)];
    expect(bs.last.right, lessThanOrEqualTo(map.right + 0.01), reason: 'scrolled to the last one');
    expect(t.takeException(), isNull);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));

    // the whole screen, down to a 34 px inset at its foot (no tab bar under it): the row and
    // the credit above the inset
    _scene();
    t.view.padding = const FakeViewPadding(bottom: 34 * 2.625);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t);
    final full = t.getRect(find.byType(FlutterMap));
    final credit = t.getRect(find.descendant(of: find.byType(MapCredit), matching: find.byType(Container)).first);
    expect(full.bottom, closeTo(915, 0.01), reason: 'the map to the foot of the screen');
    expect(credit.bottom, closeTo(915 - 34, 0.01), reason: 'the credit above the inset');
    for (final b in _buttons()) {
      expect(t.getRect(b).bottom, lessThanOrEqualTo(credit.top), reason: 'the row above the credit, and so the inset');
    }
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
  });
}
