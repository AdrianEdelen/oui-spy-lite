// A mesh sensor's own page (views/mesh_sensor_page.dart): what its radar reads now, big, with the
// last minutes of each reading; where each person is in its cone; its place on the map and its
// facing; the people it caught with their alerts, export and clear; the kit and its node. A
// sensed detection opens this page wherever it is tapped, the device page included, and nothing
// offers to hunt, find, watch or calibrate a person (they have no radio). Made-up node 5E2A01 at
// a made-up place. SENSE_PNG_DIR=<dir> writes a picture of the page (the app's own fonts).
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/alerts.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/mesh_sensors.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/node_dets.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/mesh_sensor_page.dart';
import 'package:ouispy_mesh/views/node_dets_view.dart';
import 'package:ouispy_mesh/views/row_hunt.dart';
import 'package:shared_preferences/shared_preferences.dart';

const node = '5E2A01', person = '02:53:4E:5E:2A:01';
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

/// A radar on the fleet: [placed] (and aimed), its last minutes of readings, two people in its
/// cone, and its catch.
Model _seed({bool placed = true}) {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  final t0 = m.now;
  m.ingestFleet({
    'nodes': [
      {
        'id': node,
        'alias': 'Hall radar',
        'online': true,
        'color': 60,
        'age': 1,
        'rssi': -61,
        'cfg': {'fw': 'Nov30 14:02:11N'},
        if (placed) ...{'lat': 40.0, 'lon': -75.0, 'aim': 30},
      },
    ],
  });
  // its catch: the first live detection the app hears sets its clock (Model._clock), so its readings
  // are stamped after it, on the clock the app reads them by (as its own are)
  m.ingestDet({'mac': person, 'ts': t0 - 30, 'node': node, 'type': 'SENSE', 'match': 'radar', 'descr': 'PERSON 0.8m HR72 BR14 x2', 'dom': 'sense', 'rssi': null, 'source': 'mesh'});
  final now = m.now;
  // five minutes of it, a report every 15 s, someone there for the last three
  for (var i = 20; i >= 0; i--) {
    final there = i <= 12;
    m.ingestSense({
      'node': node,
      'seq': 100 - i,
      'ev': 0,
      'kind': 'radar',
      'pres': there ? 1 : 0,
      if (there) ...{'hr': 70 + (i % 5), 'br': 13 + (i % 3), 'dist': 0.8 + i * 0.01, 'n': 2, 'tg': [[0.12, 0.85, 0.0], [-1.2, 2.4, 0.3]]} else 'n': 0,
      'lux': 40 + i,
      'fov': 120,
      'rng': 6.0,
      'vr': 1.5,
    }, now - i * 15);
  }
  m.ingestSense({'node': node, 'seq': 101, 'ev': 0, 'kind': 'radar', 'cfg': 1, 'pres': 1, 'fov': 120, 'rng': 6.0, 'vr': 1.5, 'txp': 20.0, 'rate': 'lr250k', 'rst': 'power-on', 'gm': 4.0, 'gs': 3.0}, now);
  return m;
}

void _size(WidgetTester t, double w, double h) {
  t.view.physicalSize = Size(w * 2, h * 2);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
}

Widget _app(Widget home) => MaterialApp(theme: buildTheme(), home: RepaintBoundary(key: _shot, child: home));

void main() {
  setUpAll(() async {
    TestWidgetsFlutterBinding.ensureInitialized();
    await _fonts();
  });

  testWidgets('a radar\'s page: who is there, their vitals and the last minutes of them, where each one is', (t) async {
    _seed();
    _size(t, 430, 3000);
    await t.pumpWidget(_app(const MeshSensorPage(node: node)));
    await t.pump(const Duration(milliseconds: 300));

    expect(find.text('Hall radar'), findsWidgets); // its title, and its mark on the map
    expect(find.textContaining('60 GHz mmWave radar'), findsOneWidget);
    expect(find.text('2 PEOPLE THERE'), findsOneWidget);
    expect(find.textContaining('for 3 min'), findsOneWidget);
    expect(find.text('HEART RATE'), findsOneWidget);
    expect(find.text('70'), findsOneWidget); // its newest report
    expect(find.text('BREATHING'), findsOneWidget);
    expect(find.textContaining('in 3 min'), findsWidgets, reason: 'the low and high over the minutes it has');
    // each person in the cone, numbered as the cone numbers them
    expect(find.textContaining('0.9 m away'), findsOneWidget);
    expect(find.textContaining('2.7 m away'), findsOneWidget);
    expect(find.textContaining('to its left'), findsOneWidget);
    expect(find.textContaining('moving 0.3 m/s away'), findsOneWidget);
    // on the map, aimed
    expect(find.text('FACING 30° NORTH EAST'), findsOneWidget);
    expect(find.text('NODE 5E2A01'), findsOneWidget, reason: 'its id among its tags');
    // its catches and what can be done with them
    expect(find.text('ALERTS ON'), findsOneWidget);
    expect(find.text('EXPORT'), findsOneWidget);
    expect(find.text('CLEAR'), findsOneWidget);
    expect(find.textContaining('0.8 m  ·  72 bpm  ·  14 breaths/min  ·  2 people'), findsOneWidget);
    // the kit, its node
    expect(find.text('VITALS 1.5 M'), findsOneWidget); // the kit's reach, as chips
    expect(find.text('PRESENCE 6 M'), findsOneWidget);
    expect(find.text('HOW TO MOUNT IT'), findsOneWidget, reason: 'folded under one line');
    // someone there's gate, as the radar says it, set here for its spot
    expect(find.text('SOMEONE THERE'), findsOneWidget);
    expect(find.text('WITHIN'), findsOneWidget);
    expect(find.text('4 M'), findsOneWidget);
    expect(find.text('AFTER'), findsOneWidget);
    expect(find.text('3 S'), findsOneWidget);
    expect(find.text('Nov30 14:02:11N'), findsOneWidget);
    expect(find.text('Node page'), findsOneWidget);
    // its radio, from its cfg frame
    expect(find.text('20.0 dBm'), findsOneWidget);
    expect(find.text('LR 250 kbps'), findsOneWidget);
    expect(find.text('power-on'), findsOneWidget);
    // nothing a person cannot have: no hunt, no finding them by signal, no watch rule, no calibration
    for (final s in ['Hunt it', 'HUNT IT', 'FIND IT', 'WATCH', 'CALIBRATE', 'Random MAC', 'RANDOM MAC']) {
      expect(find.text(s), findsNothing, reason: s);
    }
    await _snap(t, 'sensor-page-430');
  });

  testWidgets('not on the map yet: how to place and aim it', (t) async {
    _seed(placed: false);
    _size(t, 430, 3000);
    await t.pumpWidget(_app(const MeshSensorPage(node: node)));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('NOT PLACED'), findsOneWidget);
    expect(find.textContaining('PLACE it: slide the map under the cross'), findsOneWidget);
    expect(find.text('Place on the map'), findsOneWidget);
  });

  testWidgets('alerts off and on for its people, from its page', (t) async {
    final m = _seed();
    await t.runAsync(App.I.s.load); // as the app does at start (its saves need it)
    _size(t, 430, 3000);
    await t.pumpWidget(_app(const MeshSensorPage(node: node)));
    await t.pump(const Duration(milliseconds: 300));
    await t.tap(find.text('ALERTS ON'));
    await t.pump(const Duration(milliseconds: 300));
    expect(m.muted, contains(person));
    expect(find.text('ALERTS OFF'), findsNWidgets(2), reason: 'the strip, and the tag under its name');
    await t.tap(find.text('ALERTS OFF').last);
    await t.pump(const Duration(milliseconds: 300));
    expect(m.muted, isNot(contains(person)));
  });

  testWidgets('a wide window: the same page, capped and centred', (t) async {
    _seed();
    _size(t, 1284, 2400);
    await t.pumpWidget(_app(const MeshSensorPage(node: node)));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('2 PEOPLE THERE'), findsOneWidget);
    expect(t.takeException(), isNull);
    await _snap(t, 'sensor-page-1284');
  });

  testWidgets('a person\'s device page is their radar\'s page; no hunt on their row', (t) async {
    _seed();
    _size(t, 430, 3000);
    await t.pumpWidget(_app(const DeviceDetail(mac: person)));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.byType(MeshSensorPage), findsOneWidget);
    expect(find.text('Hunt it'), findsNothing);

    await t.pumpWidget(_app(const Scaffold(body: Center(child: RowHunt(person)))));
    await t.pump();
    expect(find.byKey(const ValueKey('rowHunt')), findsNothing, reason: 'a person has no radio to hunt');
    await t.pumpWidget(_app(const Scaffold(body: Center(child: RowHunt('AC:8F:A9:5D:68:54')))));
    await t.pump();
    expect(find.byKey(const ValueKey('rowHunt')), findsOneWidget, reason: 'a device does');
  });

  test('a catch\'s readings: its description in words, never the light', () {
    expect(senseDesc('PERSON 0.8m HR72 BR14 x2 38lx').lux, 38, reason: 'an older radar\'s light, still read');
    expect(senseFacts('PERSON 0.8m HR72 BR14 x2 38lx'), ['72 bpm', '14 breaths/min', '0.8 m away', '2 people']);
    expect(senseFacts('PERSON 0.8m HR72 BR14 x2 38lx', dist: false), ['72 bpm', '14 breaths/min', '2 people']);
    // the radars from 2026-12-01: presence, not a person, and no light
    expect(senseFacts('PRESENCE 0.8m HR72 BR14 x2'), ['72 bpm', '14 breaths/min', '0.8 m away', '2 people']);
    expect(senseFacts('PERSON'), isEmpty);
    expect(senseFacts('PRESENCE'), isEmpty);
    expect(senseDesc('PERSON 0.8m HR72 BR14').lux, isNull, reason: 'kits before the light was in it');
  });

  testWidgets('in every detection list a person is their readings, never an address or a maker', (t) async {
    final m = _seed();
    _size(t, 430, 1200);
    final d = Det.fromJson({'mac': person, 'ts': m.now, 'node': node, 'type': 'SENSE', 'match': 'radar', 'descr': 'PERSON 0.8m HR72 BR14 38lx', 'dom': 'ble'});
    final c = NodeCatch(person)
      ..descr = d.descr
      ..type = 'SENSE'
      ..match = 'radar'
      ..dom = 'ble'
      ..last = m.now;
    await t.pumpWidget(_app(Scaffold(body: Column(children: [DetRow(d), NodeDetRow(c, node: node)]))));
    await t.pump();
    expect(find.text('72 bpm  ·  14 breaths/min'), findsNWidgets(2), reason: 'Detect and Alerts (DetRow), a node\'s page (NodeDetRow): no light (the user: "no lx in the pink notification")');
    expect(find.textContaining('lx'), findsNothing);
    expect(find.text('0.8 m'), findsNWidgets(2), reason: 'how far, where a signal would be');
    expect(find.text(person), findsNothing);
    expect(find.textContaining('random'), findsNothing);
    expect(find.textContaining('dBm'), findsNothing);
    expect(find.text('Someone in its radar\'s cone'), findsOneWidget);
    await t.pumpWidget(const SizedBox()); // (a row's timers run out)
    await t.pump(const Duration(seconds: 2));
  });

  test('Detect lists a person under their sensor, live by the same 5 minutes as any device', () {
    _seed();
    final m = Model();
    final now = m.now;
    m.ingestSighting({'mac': person, 'ts': now - 200, 'descr': 'PERSON 0.8m HR72', 'type': 'SENSE', 'match': 'radar', 'dom': 'ble', 'seen_by': []});
    m.ingestSighting({'mac': 'AC:8F:A9:5D:68:54', 'ts': now - 200, 'descr': 'Axon', 'type': 'OUI', 'dom': 'ble', 'seen_by': [[node, -60, 1]]});
    final all = allDetections(m);
    final p = all.firstWhere((d) => d.mac == person), dev = all.firstWhere((d) => d.mac == 'AC:8F:A9:5D:68:54');
    expect(p.node, node, reason: 'its sensor, not nobody');
    expect(p.dom, 'sense');
    expect(p.ts, dev.ts, reason: 'one clock for both');
    expect(now - p.ts < detLiveS, isTrue);
  });

  test('a sensor\'s people go under one MAC: 02:53:4E and its node', () {
    expect(senseMacOf('5e2a01'), person);
  });

  test('a radar\'s alert: presence detected, the sensor, how far, their pulse; no signal', () {
    final m = _seed();
    final a = Alert(Det.fromJson({'mac': person, 'ts': m.now, 'node': node, 'type': 'SENSE', 'match': 'radar', 'descr': 'PERSON 0.8m HR72 BR14 x2', 'dom': 'ble'}));
    expect(a.det.dom, 'sense', reason: 'the sensor\'s, whatever radio the line says');
    expect(alertHead(a), 'Presence detected');
    expect(AlertOut.titleOf(a), 'PRESENCE DETECTED');
    expect(alertLine(a, m), 'Hall radar  ·  0.8 m  ·  72 bpm  ·  14 breaths/min  ·  2 people');
    expect(alertLine(a, m), isNot(contains('dBm')));
    // the room's light: never in an alert or its notification (the radar's page keeps it)
    final lit = Alert(Det.fromJson({'mac': person, 'ts': m.now, 'node': node, 'type': 'SENSE', 'match': 'radar', 'descr': 'PERSON 0.8m HR72 BR14 38lx', 'dom': 'sense'}));
    expect(alertLine(lit, m), 'Hall radar  ·  0.8 m  ·  72 bpm  ·  14 breaths/min');
    expect(alertLine(lit, m), isNot(contains('lx')));
    expect(senseFacts('PERSON 0.8m HR72 BR14 38lx'), isNot(contains('38 lx')), reason: 'in no detection: the radar\'s page has it, from its readings');
    // several at once: what they are, never "signature hits" for people
    final hit = Alert(Det.fromJson({'mac': 'AC:8F:A9:5D:68:54', 'ts': m.now, 'node': node, 'type': 'OUI', 'descr': 'Axon', 'dom': 'ble', 'rssi': -60}));
    expect(alertsHead([a, a], 2), 'Presence detected, 2 times');
    expect(alertsHead([a, hit], 2), '2 alerts');
    expect(alertsHead([hit, hit], 2), '2 signature hits');
    expect(alertsHead([a], 1), 'Presence detected');
  });
}
