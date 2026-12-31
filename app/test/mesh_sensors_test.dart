// The fleet's mesh sensors (data/mesh_sensors.dart): SENSE lines as the boards print them (firmware
// lib/oui_mesh/src/sense_core.c, the sensor node's radar text sensor-node/src/mr60_core.c) read into
// each sensor's readings and history; someone coming and going; frames missed on the way; a person
// placed from the radar's place and facing; the sensed detection's MAC and description; its kind (a
// person) and its title. Then through a board's link (local_mesh.dart): the SENSE line and the
// detection line a Recon prints for the radar's catch (type SENSE, its MAC the node's own), kept as
// a detection with no signal and no triangulation; and the Sensors tab's MESH view showing them.
import 'dart:async';
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/det_kinds.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/mesh_sensors.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/mesh_sensors_view.dart';
import 'package:ouispy_mesh/views/sense_cone.dart';
import 'package:shared_preferences/shared_preferences.dart';

// What the sensor node prints (sense_test's lines, the radar's own text)
const _live =
    '{"node":"5E2A01","seq":2,"ev":1,"kind":"radar","pres":1,"hr":71.5,"br":14.2,"dist":0.84,"n":2,'
    '"tg":[[0.12,0.80,0.00],[-1.20,2.40,0.17]],"lux":38,"fov":120,"rng":6.0,"vr":1.5}';
const _nobody = '{"node":"5E2A01","seq":5,"ev":1,"kind":"radar","pres":0,"n":0,"lux":5,"fov":120,"rng":6.0,"vr":1.5}';
// what a Recon prints for the radar's catch (rb_mesh.cpp meshReport: the mesh tag on its desc)
const _caught =
    '{"mac":"02:53:4E:5E:2A:01","alias":"","rssi":0,"type":"SENSE","match":"radar",'
    '"desc":"PERSON 0.8m HR72 BR14 [mesh 5E2A01]","node":"5E2A01","dom":"ble"}';

Map<String, dynamic> _j(String s) => (jsonDecode(s) as Map).cast<String, dynamic>();

class _Link implements LineLink {
  final _l = StreamController<String>.broadcast();
  final _s = StreamController<bool>.broadcast();
  @override
  String get name => 'fake';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async {}
  void feed(String l) => _l.add(l);
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});

  group('readings', () {
    test('a SENSE line read into its sensor', () {
      final s = <String, MeshSensor>{};
      final r = senseIngest(s, _j(_live), 1000)!;
      final m = r.s;
      expect(r.came, isTrue);
      expect(m.node, '5E2A01');
      expect(m.radar, isTrue);
      expect(m.present, isTrue);
      expect(m.heartRate, 71.5);
      expect(m.breathRate, 14.2);
      expect(m.distance, 0.84);
      expect(m.people, 2);
      expect(m.lux, 38);
      expect(m.fov, 120);
      expect(m.range, 6);
      expect(m.vitalsRange, 1.5);
      expect(m.persons.length, 2);
      expect(m.persons[1].x, -1.2);
      expect(m.persons[1].y, 2.4);
      expect(m.persons[1].v, 0.17);
      expect(m.v.containsKey('node'), isFalse);
      expect(m.v.containsKey('seq'), isFalse);
      expect(m.live(1000 + senseLiveS - 1), isTrue);
      expect(m.live(1000 + senseLiveS + 1), isFalse);
      expect(m.series('hr'), [(1000.0, 71.5)]);
    });

    test('nobody: the rates and people go, the light stays; frames missed are counted', () {
      final s = <String, MeshSensor>{};
      senseIngest(s, _j(_live), 1000);
      final r = senseIngest(s, _j(_nobody), 1010)!;
      expect(r.went, isTrue);
      expect(r.s.present, isFalse);
      expect(r.s.heartRate, isNull);
      expect(r.s.people, 0);
      expect(r.s.persons, isEmpty);
      expect(r.s.lux, 5);
      expect(r.s.missed, 2, reason: 'seq 2 then 5: 3 and 4 were lost');
      expect(r.s.goneSince, 1010);
      expect(r.s.presentSince, 1000);
      expect(r.s.series('lux'), [(1000.0, 38.0), (1010.0, 5.0)]);
    });

    test('a late line (a copy overtaken, the LoRa bridge\'s, a second board\'s) is let go: nobody back after they went', () {
      final s = <String, MeshSensor>{};
      senseIngest(s, _j(_live), 1000);
      expect(senseIngest(s, _j(_nobody), 1001)!.went, isTrue);
      final m = s['5E2A01']!;
      // someone there again 0.4 s on, the LoRa bridge's 8 s on, the gone line again, one just inside the hold: each let go
      for (final (line, at) in [(_live, 1001.4), (_live, 1009.0), (_nobody, 1009.5), (_live, 1001 + senseSeqHoldS - 0.1)]) {
        expect(senseIngest(s, _j(line), at), isNull);
        expect(m.present, isFalse);
        expect(m.persons, isEmpty);
        expect(m.peopleAt(at), isFalse);
        expect(m.last, 1001);
        expect(m.goneSince, 1001);
      }
      expect(m.senseLate, 4);
      expect(m.frames, 2);
      expect(m.seq, 5);
      Map<String, dynamic> line(int seq, int pres) => {'node': '5E2A01', 'seq': seq, 'kind': 'radar', 'pres': pres};
      // none taken for the hold: any (the radar may have started again, from 1)
      expect(senseIngest(s, line(1, 0), 1001 + senseSeqHoldS), isNotNull);
      for (var q = 2; q <= 100; q++) {
        expect(senseIngest(s, line(q, 0), 1100.0 + q), isNotNull);
      }
      // started again after 99: far behind, taken at once; 63 behind late, 64 behind started again
      expect(senseIngest(s, line(1, 0), 1202), isNotNull);
      expect(senseIngest(s, line(64, 0), 1203), isNotNull);
      expect(senseIngest(s, line(1, 1), 1204), isNull);
      expect(m.present, isFalse);
      expect(senseIngest(s, line(0, 0), 1205), isNotNull);
      // through the count's wrap: 65535, then 0 and 1 newer, 65535 again late
      expect(senseIngest(s, line(65535, 0), 1205 + senseSeqHoldS), isNotNull);
      expect(senseIngest(s, line(0, 1), 1206 + senseSeqHoldS)!.came, isTrue);
      expect(senseIngest(s, line(1, 0), 1207 + senseSeqHoldS)!.went, isTrue);
      expect(senseIngest(s, line(65535, 1), 1208 + senseSeqHoldS), isNull);
      expect(m.present, isFalse);
      expect(m.senseLate, 6);
      // a line with no number: taken as before
      expect(senseIngest(s, {'node': '5E2A01', 'kind': 'radar', 'pres': 0}, 1209 + senseSeqHoldS), isNotNull);
      // another sensor's numbers are its own
      expect(senseIngest(s, {'node': 'AABBCC', 'seq': 1, 'kind': 'radar', 'pres': 1}, 1210 + senseSeqHoldS)!.came, isTrue);
    });

    test('its history keeps ten minutes', () {
      final s = <String, MeshSensor>{};
      for (var i = 0; i < 900; i++) {
        senseIngest(s, {'node': 'AABBCC', 'seq': i, 'kind': 'radar', 'pres': 1, 'hr': 60 + i % 10}, 1000.0 + i);
      }
      final m = s['AABBCC']!;
      expect(m.hist.first.$1, greaterThanOrEqualTo(1899 - senseHistS));
      expect(m.hist.length, lessThanOrEqualTo(senseHistS + 1));
    });

    test('lines naming no node, or a malformed one, are not a sensor', () {
      final s = <String, MeshSensor>{};
      expect(senseIngest(s, {'kind': 'radar'}, 1), isNull);
      expect(senseIngest(s, {'node': 'nothex', 'kind': 'radar'}, 1), isNull);
      expect(s, isEmpty);
    });

    test('another kind of sensor: its own readings, no radar parts', () {
      final s = <String, MeshSensor>{};
      final m = senseIngest(s, {'node': '112233', 'seq': 1, 'kind': 'air', 't': 21.5, 'co2': 640}, 5)!.s;
      expect(m.radar, isFalse);
      expect(m.present, isFalse);
      expect(m.persons, isEmpty);
      expect(m.n('co2'), 640);
      expect(senseLabels['co2']!.$1, 'CO2');
    });
  });

  group('places and names', () {
    test('a person placed from the radar: its facing, then across and out', () {
      const d = Distance(roundResult: false);
      final at = const LatLng(40.0, -75.0);
      // straight out, facing north: north of it
      var (la, lo) = senseSpot(at.latitude, at.longitude, 0, const SensePerson(0, 5, 0));
      expect(d.distance(at, LatLng(la, lo)), closeTo(5, 0.05));
      expect(d.bearing(at, LatLng(la, lo)), closeTo(0, 0.5));
      // facing east: east of it
      (la, lo) = senseSpot(at.latitude, at.longitude, 90, const SensePerson(0, 5, 0));
      expect(d.bearing(at, LatLng(la, lo)), closeTo(90, 0.5));
      // facing north, a metre to its right at 3 m: a little east of north
      (la, lo) = senseSpot(at.latitude, at.longitude, 0, const SensePerson(1, 3, 0));
      expect(d.distance(at, LatLng(la, lo)), closeTo(3.162, 0.05));
      expect(d.bearing(at, LatLng(la, lo)), closeTo(18.43, 0.6));
    });

    test('the cone on the map: aimed, a fan; not aimed, the whole circle', () {
      const d = Distance(roundResult: false);
      const at = LatLng(40.0, -75.0);
      final fan = senseConeOutline(at, 45, 120, 6);
      expect(fan.first, at);
      expect(d.bearing(at, fan[1]) % 360, closeTo(345, 0.6)); // 45 - 60
      expect(d.bearing(at, fan.last) % 360, closeTo(105, 0.6)); // 45 + 60
      for (final p in fan.skip(1)) {
        expect(d.distance(at, p), closeTo(6, 0.05));
      }
      final ring = senseConeOutline(at, null, 120, 6);
      expect(ring.contains(at), isFalse);
      for (final p in ring) {
        expect(d.distance(at, p), closeTo(6, 0.05));
      }
    });

    test('a sensed MAC names its node; the description says what it saw', () {
      expect(senseNodeOf('02:53:4E:5E:2A:01'), '5E2A01');
      expect(senseNodeOf('02:53:4e:5e:2a:01'), '5E2A01');
      expect(senseNodeOf('AA:BB:CC:5E:2A:01'), isNull);
      expect(senseNodeOf('02:53:4E:19:B0'), isNull);
      final s = senseDesc('PERSON 0.8m HR72 BR14 x2');
      expect(s.dist, 0.8);
      expect(s.hr, 72);
      expect(s.br, 14);
      expect(s.people, 2);
      final bare = senseDesc('PERSON');
      expect(bare.dist, isNull);
      expect(bare.hr, isNull);
    });

    test('its kind: presence detected; another sensor its own', () {
      expect(kindOf('SENSE', 'radar')?.kind, DetKind.person);
      expect(kindOf('SENSE', 'radar')?.what, 'Presence detected', reason: 'the user: "presence detected instead of person detected across the board"');
      expect(kindOf('SENSE', 'radar')!.sensed, isTrue);
      expect(kindOf('SENSE', 'air')?.kind, DetKind.sensor);
      expect(kindOf('SENSE', 'air')?.what, 'Air sensor');
      expect(isSensed('SENSE'), isTrue);
      expect(isSensed('OUI'), isFalse);
    });

    test('a sensor node by its build stamp', () {
      final n = FleetNode({'id': '5E2A01', 'cfg': {'fw': 'Nov30 15:45:19N'}, 'aim': 450.0});
      expect(n.kind, 'sensor');
      expect(n.isSensor, isTrue);
      expect(n.aim, 90);
      expect(FleetNode({'id': '1', 'cfg': {'fw': 'Nov30 15:45:19U'}}).isSensor, isFalse);
    });

    test('a sensor node by its frames, before any status says what it runs (it sends that to a home only)', () {
      final m = Model();
      m.ingestFleet({
        'nodes': [
          {'id': '5E2A01', 'online': true, 'age': 1},
        ],
      });
      expect(m.nodes['5E2A01']!.kind, 'detector');
      m.ingestSense(_j(_live), 1000);
      expect(m.nodes['5E2A01']!.kind, 'sensor');
      // and on the fleet's next word
      m.ingestFleet({
        'nodes': [
          {'id': '5E2A01', 'online': true, 'age': 2},
        ],
      });
      expect(m.nodes['5E2A01']!.isSensor, isTrue);
    });
  });

  testWidgets('through a board: SENSE lines and the radar\'s catch, then the MESH view', (t) async {
    t.view.physicalSize = const Size(412 * 3, 2400 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    final m = Model();
    final st = Settings();
    final link = _Link();
    final mesh = LocalMesh(m, link, store: MeshStore.test(null, false));
    App.I = App.forTest(m, st, Dashboard(m, st))..ble = mesh;
    await t.runAsync(() async {
      await mesh.start();
      link.feed('SENSE $_live');
      link.feed(_caught);
      await Future<void>.delayed(const Duration(milliseconds: 50));
    });
    expect(m.sensors['5E2A01']?.present, isTrue);
    final det = m.dets.firstWhere((d) => d.mac == '02:53:4E:5E:2A:01');
    expect(det.type, 'SENSE');
    expect(det.dom, 'sense');
    expect(det.rssi, isNull, reason: 'a radar has no signal of the person');
    expect(det.node, '5E2A01');
    expect(det.descr, 'PERSON 0.8m HR72 BR14', reason: 'the mesh tag off');
    expect(det.seen, isEmpty, reason: 'nothing for the triangulation');
    expect(detKind(det)?.kind, DetKind.person);

    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: MeshSensorsPane())));
    await t.pump(const Duration(milliseconds: 300));
    // the list: its row, with what it reads now (71.5 bpm rounded), not the radar's view
    expect(find.byType(MeshSensorRow), findsOneWidget);
    expect(find.text('2 people there · 72\u00a0bpm · 14\u00a0breaths/min · 0.8\u00a0m'), findsOneWidget);
    expect(find.text('2 PEOPLE THERE'), findsNothing);
    expect(find.text('Presence detected · 5E2A01'), findsOneWidget); // the catch's row, titled by its sensor
    // no address, no signal: what the radar read of them under their name, how far on the right
    expect(find.text('72 bpm  ·  14 breaths/min'), findsOneWidget);
    expect(find.text('0.8 m'), findsOneWidget);
    expect(find.text('02:53:4E:5E:2A:01'), findsNothing);

    // its row opens its page: the readings big
    await t.tap(find.byType(MeshSensorRow));
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.text('2 PEOPLE THERE'), findsOneWidget);
    expect(find.text('72'), findsWidgets);
    expect(find.text('14'), findsWidgets);
    expect(find.text('0.84'), findsOneWidget);
    expect(find.textContaining('PLACE it'), findsOneWidget, reason: 'not on the map yet');

    // nobody, then: its page says so, and its row
    await t.runAsync(() async {
      link.feed('SENSE $_nobody');
      await Future<void>.delayed(const Duration(milliseconds: 50));
    });
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('NOBODY THERE'), findsOneWidget);
    await t.tap(find.byIcon(Ph.arrowLeft));
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.text('Nobody there'), findsOneWidget);

    await t.pumpWidget(const SizedBox());
    unawaited(mesh.stop());
    await t.pump(const Duration(seconds: 1));
  });
}
