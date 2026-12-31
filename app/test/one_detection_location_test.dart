// One drone, one detection location: one mark and one box on every map. The user: "note that
// you put two separate boxes for drone detection location, come on dude has to be clean". The
// drone's own record of where the car first heard it (LiveDrones, History, the drone page), a
// wardrive flag of it (the MAP tab, the wardrive map), a detection map pin of it, a detection
// with no fix yet: whichever the map draws, it draws one, the others leaving that drone to it;
// a drone's radios (drone_links) and its sightings are one drone.
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/detect_map.dart';
import 'package:ouispy_mesh/views/heard_here.dart';
import 'package:ouispy_mesh/views/live_drones.dart';
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;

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

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

const _lat0 = 35.5950, _lon0 = -82.5510;
const _ble = '60:60:1F:AA:BB:CC'; // the drone's Bluetooth Remote ID: the address it is kept under
const _wifi = '60:60:1F:AA:BB:CD'; // the same drone's Wi-Fi Remote ID, linked to it

late Model m;

void _app(WidgetTester t, Directory tmp, {bool placed = true}) {
  PathProviderPlatform.instance = _Paths(tmp);
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
  t.view.devicePixelRatio = 2.625;
  m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  m.conn('ble')
    ..device = 'recon'
    ..link = Link.up;
  // the board connected an hour ago, as on a drive: the map's Detections SESSION (since then)
  // has the detections the test makes, a minute or two old
  m.boardSince = m.now - 3600;
  Board.I.nodeId = '49709C';
  m.ingestFleet({
    'nodes': [
      {'id': '49709C', 'alias': 'Recon', if (placed) 'lat': _lat0, if (placed) 'lon': _lon0, 'online': true, 'age': 1, 'color': 190},
    ],
  }, src: 'ble');
}

/// The drone in the air now, its flight first heard by the car down the road.
void _drone() {
  final now = m.now;
  m.drones[_ble] = Drone({
    'mac': _ble,
    'alias': 'Mavic 3',
    'lat': _lat0 + 0.0004,
    'lon': _lon0 + 0.0005,
    'first': now - 120,
    'last': now - 1,
    'track': [
      [now - 60, _lat0 + 0.0002, _lon0 + 0.0004],
      [now - 1, _lat0 + 0.0004, _lon0 + 0.0005],
    ],
    'heard': [now - 60, _lat0 - 0.0007, _lon0 - 0.0006, _lat0 + 0.0002, _lon0 + 0.0004],
  });
  _target(_ble);
}

/// The Recon's detection of [mac] (a Remote ID): a target.
void _target(String mac) {
  final now = m.now;
  {
    m.targets[mac] = Target(mac)
      ..descr = 'DRONE Mavic 3'
      ..type = 'RID'
      ..dom = mac == _ble ? 'ble' : 'wifi'
      ..first = now - 120
      ..last = now - 2
      ..seen = [Seen('49709C', -62, 1)];
  }
}

/// A wardrive sighting of [mac] at the spot given, heard [ago] seconds ago.
WdDevice _wd(String mac, double lat, double lon, {double ago = 5}) {
  final d = WdDevice(mac, mac == _ble ? 'ble' : 'wifi')
    ..lat = lat
    ..lon = lon
    ..first = DateTime.now().millisecondsSinceEpoch / 1000 - 300
    ..last = DateTime.now().millisecondsSinceEpoch / 1000 - ago;
  Wardrive.I.devices['t|${d.kind}|$mac'] = d;
  return d;
}

/// The drone detection locations on the screen: their marks and their boxes.
(int, List<String>) _shown(WidgetTester t) => (
  find.byType(HeardHere).evaluate().length,
  [for (final e in find.textContaining('detection location').evaluate()) (e.widget as Text).data ?? ''],
);

Future<void> _done(WidgetTester t, void Function(FlutterErrorDetails)? onError) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 2));
  Wardrive.I.devices.removeWhere((k, _) => k.startsWith('t|'));
  FlutterError.onError = onError;
  t.view.reset();
  Board.I.nodeId = '';
}

void Function(FlutterErrorDetails)? _quietTiles() {
  final onError = FlutterError.onError;
  FlutterError.onError = (d) {
    if (d.library == 'image resource service') return; // no tiles in a test
    onError?.call(d);
  };
  return onError;
}

/// Every hot pink detection line on the screen ends on something drawn: a drone's marker or a
/// last-seen end mark (within 3 px). Returns how many lines and end marks there were.
(int, int) _linesEndOnMarks(WidgetTester t) {
  final cam = t.widget<FlutterMap>(find.byType(FlutterMap)).mapController?.camera ?? MapCamera.of(t.element(find.byType(PolylineLayer).first));
  final mapAt = t.getTopLeft(find.byType(FlutterMap));
  Offset on(LatLng p) => mapAt + cam.latLngToScreenOffset(p);
  final ends = [
    for (final l in t.widgetList<PolylineLayer>(find.byType(PolylineLayer)))
      for (final p in l.polylines)
        if (p.points.length == 2 && p.color.withValues(alpha: 1) == detPink) on(p.points.last),
  ];
  // the drones' markers (their picture) and the end marks' rings
  final drones = [for (final e in find.byWidgetPredicate((w) => w is ArtPin && w.art == ArtPin.mavic).evaluate()) t.getCenter(find.byWidget(e.widget))];
  final rings = [
    for (final e in find.byType(DetEndRing).evaluate())
      if (e.renderObject case final RenderBox b) b.localToGlobal(b.size.center(Offset.zero)),
  ];
  for (final e in ends) {
    final near = [...drones, ...rings].any((c) => (c - e).distance < 3);
    expect(near, isTrue, reason: 'a detection line ends at $e with no drone or end mark there (drones $drones, end marks $rings)');
  }
  return (ends.length, rings.length);
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('the MAP tab: the drone heard by the car and wardriven, one mark and one box', (t) async {
    final tmp = Directory.systemTemp.createTempSync('onedet');
    addTearDown(() => tmp.deleteSync(recursive: true));
    final onError = _quietTiles();
    _app(t, tmp);
    _drone();
    // the wardriver caught its Bluetooth as well, a little further on: the same detection
    _wd(_ble, _lat0 - 0.0005, _lon0 - 0.0004);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t);
    final (marks, boxes) = _shown(t);
    expect(marks, 1, reason: 'one mark for one detection location');
    expect(boxes, hasLength(1), reason: 'one box: $boxes');
    expect(boxes.single, startsWith('Mavic 3 · detection location\n'));

    // its Wi-Fi Remote ID detected and wardriven too, linked to it: still one
    m.droneLinks[_wifi] = _ble;
    _target(_wifi);
    _wd(_wifi, _lat0 - 0.0006, _lon0 - 0.0002, ago: 3);
    m.changed();
    await _settle(t, 4);
    final (marks2, boxes2) = _shown(t);
    expect(marks2, 1, reason: 'its two radios are one drone');
    expect(boxes2, hasLength(1), reason: 'one box: $boxes2');
    await _done(t, onError);
  });

  testWidgets('the MAP tab: heard by the car only, its own mark and box (nothing else draws it)', (t) async {
    final tmp = Directory.systemTemp.createTempSync('onedet');
    addTearDown(() => tmp.deleteSync(recursive: true));
    final onError = _quietTiles();
    _app(t, tmp);
    _drone();
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t);
    final (marks, boxes) = _shown(t);
    expect(marks, 1);
    expect(boxes, hasLength(1), reason: '$boxes');
    await _done(t, onError);
  });

  testWidgets('the detection map: the drone pinned where the car heard it and in the air, one mark and one box', (t) async {
    final tmp = Directory.systemTemp.createTempSync('onedet');
    addTearDown(() => tmp.deleteSync(recursive: true));
    final onError = _quietTiles();
    _app(t, tmp, placed: false); // the phone carries the Recon: its hits go where the phone was
    _drone();
    final mesh = LocalMesh(m, FakeLink(), store: MeshStore.test(null, false))..selfId = '49709C';
    App.I.ble = mesh;
    final now = m.now;
    Wardrive.I.gotFixAt(const WdFix(_lat0 - 0.0007, _lon0 - 0.0006, 5), now - 30);
    Wardrive.I.gotFixAt(const WdFix(_lat0 - 0.0006, _lon0 - 0.0005, 5), now - 20);
    // the Recon's catches of both its radios, the newest last
    final hits = [
      Det.fromJson({'mac': _ble, 'descr': 'DRONE Mavic 3', 'type': 'RID', 'ts': now - 30, 'node': '49709C', 'dom': 'ble'}),
      Det.fromJson({'mac': _wifi, 'descr': 'DRONE Mavic 3', 'type': 'RID', 'ts': now - 20, 'node': '49709C', 'dom': 'wifi'}),
    ];
    m.droneLinks[_wifi] = _ble;
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: DetectMap(hits: hits))));
    await _settle(t, 4);
    final (marks, boxes) = _shown(t);
    expect(marks, 1, reason: 'one mark: its pin, not the live drone\'s again, its two radios one');
    expect(boxes, hasLength(1), reason: '$boxes');
    await _done(t, onError);
  });

  testWidgets("the wardrive map: a drone its flags mark has no second mark from the live drones", (t) async {
    final tmp = Directory.systemTemp.createTempSync('onedet');
    addTearDown(() => tmp.deleteSync(recursive: true));
    final onError = _quietTiles();
    _app(t, tmp);
    _drone();
    Widget map(Map<String, LatLng> marked) => MaterialApp(
      theme: buildTheme(),
      home: SizedBox(
        width: 412,
        height: 700,
        child: FlutterMap(
          options: const MapOptions(initialCenter: LatLng(_lat0, _lon0), initialZoom: 16),
          children: [LiveDroneOverlay(marked: marked)],
        ),
      ),
    );
    await t.pumpWidget(map(const {}));
    await _settle(t, 3);
    expect(_shown(t).$1, 1, reason: 'drawn by the live drones when nothing else does');
    final flags = wdOneEach(m, [(_wd(_ble, _lat0 - 0.0005, _lon0 - 0.0004), 'DRONE Mavic 3')]);
    await t.pumpWidget(map(wdDroneSpots(m, flags)));
    await _settle(t, 3);
    expect(_shown(t).$1, 0, reason: 'left to its flag');
    expect(_shown(t).$2, isEmpty);
    // its line is still the live layer's: from the flag's spot to the drone's marker where it is now
    List<Polyline> pink() => [
      for (final l in t.widgetList<PolylineLayer>(find.byType(PolylineLayer)))
        for (final p in l.polylines)
          if (p.color.withValues(alpha: 1) == detPink) p,
    ];
    expect(pink(), hasLength(1));
    expect(pink().single.points, [const LatLng(_lat0 - 0.0005, _lon0 - 0.0004), const LatLng(_lat0 + 0.0004, _lon0 + 0.0005)]);
    // the drone moves: its line follows it (the map's own layers are not built again for that)
    m.drones[_ble]!.raw
      ..['lat'] = _lat0 + 0.0009
      ..['lon'] = _lon0 + 0.0010
      ..['last'] = m.now;
    m.changed();
    await _settle(t, 3);
    await t.runAsync(() => Future<void>.delayed(Duration(milliseconds: (glideS * 1000).round() + 100)));
    await _settle(t, 3);
    expect(pink().single.points.last, const LatLng(_lat0 + 0.0009, _lon0 + 0.0010), reason: 'the line ends at the drone where it is now');
    await _done(t, onError);
  });

  test('wdOneEach: a drone once (its radios, its sightings: the newest), the rest as they come', () {
    final mm = Model();
    final s = Settings();
    App.I = App.forTest(mm, s, Dashboard(mm, s));
    mm.drones[_ble] = Drone({'mac': _ble, 'last': mm.now});
    mm.droneLinks[_wifi] = _ble;
    WdDevice wd(String mac, double last) => WdDevice(mac, 'ble')
      ..lat = 35.6
      ..lon = -82.56
      ..last = last;
    final older = wd(_ble, 100), newer = wd(_wifi, 200), flock = wd('B4:E3:F9:01:02:03', 150), oui = wd('4C:43:F6:11:22:33', 120);
    final one = wdOneEach(mm, [(older, 'DRONE Mavic 3'), (flock, 'Flock camera'), (newer, 'DRONE Mavic 3'), (oui, 'DJI OUI')]);
    expect([for (final (d, _) in one) d.mac], [_wifi, 'B4:E3:F9:01:02:03', '4C:43:F6:11:22:33']);
    expect(wdDroneKeys(mm, one), {_ble, '4C:43:F6:11:22:33'});
  });

  testWidgets('the line always ends at something: the drone live, then gone (its last-seen spot, marked)', (t) async {
    final tmp = Directory.systemTemp.createTempSync('onedet');
    addTearDown(() => tmp.deleteSync(recursive: true));
    final onError = _quietTiles();
    _app(t, tmp);
    _drone();
    _wd(_ble, _lat0 - 0.0005, _lon0 - 0.0004); // wardriven: its flag stays when the drone is gone
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t);
    // live: the line ends at the drone's marker, no end mark
    final (lines, marks) = _linesEndOnMarks(t);
    expect(lines, 1);
    expect(marks, 0);
    // quiet two minutes (past its stale-out, inside its hold): still on the map, its line to it
    m.drones[_ble]!.raw['last'] = m.now - 120;
    m.changed();
    await _settle(t, 4);
    expect(find.byWidgetPredicate((w) => w is ArtPin && w.art == ArtPin.mavic), findsOneWidget, reason: 'a gap in its reports does not take it off');
    final (linesQ, marksQ) = _linesEndOnMarks(t);
    expect((linesQ, marksQ), (1, 0));
    // gone (heard more than its hold ago): the line ends at its last-seen spot, marked with the time
    m.drones[_ble]!.raw['last'] = m.now - 400;
    m.changed();
    await _settle(t, 4);
    expect(find.byWidgetPredicate((w) => w is ArtPin && w.art == ArtPin.mavic), findsNothing, reason: 'the drone itself is off the map');
    final (lines2, marks2) = _linesEndOnMarks(t);
    expect(lines2, 1);
    expect(marks2, 1, reason: 'its last-seen spot marked');
    expect(find.textContaining(' · last seen '), findsOneWidget);
    // the one box still says where it was detected and the range to that spot
    final (_, boxes) = _shown(t);
    expect(boxes, hasLength(1));
    expect(boxes.single, contains('to drone'));
    await _done(t, onError);
  });

  testWidgets('a hold that runs out with nothing heard meanwhile: the map is drawn again, the line to its end mark', (t) async {
    final tmp = Directory.systemTemp.createTempSync('onedet');
    addTearDown(() => tmp.deleteSync(recursive: true));
    final onError = _quietTiles();
    _app(t, tmp);
    _drone();
    _wd(_ble, _lat0 - 0.0005, _lon0 - 0.0004);
    // last heard just short of its hold: on the map, its line to it
    m.drones[_ble]!.raw['last'] = m.now - droneShownS + 1.5;
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t);
    expect(find.byWidgetPredicate((w) => w is ArtPin && w.art == ArtPin.mavic), findsOneWidget);
    expect(_linesEndOnMarks(t), (1, 0));
    // its hold runs out; nothing is heard, nothing else changes
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 2500)));
    await _settle(t, 6);
    expect(find.byWidgetPredicate((w) => w is ArtPin && w.art == ArtPin.mavic), findsNothing, reason: 'off the map');
    expect(_linesEndOnMarks(t), (1, 1), reason: 'its line ends at its last-seen spot, marked, not at the empty place it was');
    expect(find.textContaining(' · last seen '), findsOneWidget);
    await _done(t, onError);
  });

  testWidgets('the detection map: a pinned drone gone, its line ends at its marked last-seen spot', (t) async {
    final tmp = Directory.systemTemp.createTempSync('onedet');
    addTearDown(() => tmp.deleteSync(recursive: true));
    final onError = _quietTiles();
    _app(t, tmp, placed: false);
    _drone();
    m.drones[_ble]!.raw['last'] = m.now - 400;
    final mesh = LocalMesh(m, FakeLink(), store: MeshStore.test(null, false))..selfId = '49709C';
    App.I.ble = mesh;
    final now = m.now;
    Wardrive.I.gotFixAt(const WdFix(_lat0 - 0.0007, _lon0 - 0.0006, 5), now - 450);
    final hits = [Det.fromJson({'mac': _ble, 'descr': 'DRONE Mavic 3', 'type': 'RID', 'ts': now - 450, 'node': '49709C', 'dom': 'ble'})];
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: DetectMap(hits: hits))));
    await _settle(t, 4);
    final (lines, marks) = _linesEndOnMarks(t);
    expect(lines, 1);
    expect(marks, 1);
    await _done(t, onError);
  });

  testWidgets('a drone that goes quiet stays, faded with how long ago it was heard, then goes (no flapping)', (t) async {
    final tmp = Directory.systemTemp.createTempSync('onedet');
    addTearDown(() => tmp.deleteSync(recursive: true));
    final onError = _quietTiles();
    _app(t, tmp);
    _drone();
    Widget map() => MaterialApp(
      theme: buildTheme(),
      home: SizedBox(
        width: 412,
        height: 700,
        child: FlutterMap(options: const MapOptions(initialCenter: LatLng(_lat0, _lon0), initialZoom: 16), children: const [LiveDroneOverlay()]),
      ),
    );
    final drone = find.byWidgetPredicate((w) => w is ArtPin && w.art == ArtPin.mavic);
    // live: its green ring
    await t.pumpWidget(map());
    await _settle(t, 3);
    expect(drone, findsOneWidget);
    expect(find.ancestor(of: drone, matching: find.byType(LiveRing)), findsOneWidget);
    // two minutes quiet (past its stale-out): still there, no ring, its tag says how long
    m.drones[_ble]!.raw['last'] = m.now - 120;
    m.changed();
    await _settle(t, 3);
    expect(drone, findsOneWidget, reason: 'a gap in its reports does not take it off');
    expect(find.ancestor(of: drone, matching: find.byType(LiveRing)), findsNothing);
    expect(find.textContaining('Mavic 3 · 2m'), findsOneWidget);
    // heard again: live again, the same marker
    m.drones[_ble]!.raw['last'] = m.now - 1;
    m.changed();
    await _settle(t, 3);
    expect(find.ancestor(of: drone, matching: find.byType(LiveRing)), findsOneWidget);
    // quiet past its hold: gone
    m.drones[_ble]!.raw['last'] = m.now - 400;
    m.changed();
    await _settle(t, 3);
    expect(drone, findsNothing);
    await _done(t, onError);
  });

  test('wdHeardLines and wdHeardEnds: to the drone while drawn, else to its last-seen spot with its mark', () {
    final mm = Model();
    final s = Settings();
    App.I = App.forTest(mm, s, Dashboard(mm, s));
    mm.drones[_ble] = Drone({'mac': _ble, 'lat': 35.61, 'lon': -82.55, 'last': mm.now - 10});
    final f = WdDevice(_ble, 'ble')
      ..lat = 35.6
      ..lon = -82.56
      ..last = mm.now;
    final fs = [(f, 'DRONE Mavic 3')];
    expect(wdHeardLines(fs, {_ble}).single.points, [const LatLng(35.6, -82.56), const LatLng(35.61, -82.55)]);
    expect(wdHeardEnds(fs, {_ble}), isEmpty, reason: 'the drone\'s own marker ends it');
    expect(wdHeardLines(fs, const {}).single.points.last, const LatLng(35.61, -82.55));
    expect([for (final e in wdHeardEnds(fs, const {})) e.point], [const LatLng(35.61, -82.55)], reason: 'its last-seen spot marked');
    // no position from the drone (a maker caught by its OUI): no line, no end
    final oui = WdDevice('4C:43:F6:11:22:33', 'ble')
      ..lat = 35.6
      ..lon = -82.56;
    expect(wdHeardLines([(oui, 'DJI OUI')], const {}), isEmpty);
    expect(wdHeardEnds([(oui, 'DJI OUI')], const {}), isEmpty);
  });
}
