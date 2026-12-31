// A node's detections (the user: "if we click on a node in fleet, we hsould be able to look at its
// detections per node, like if our back porch solar, we click on it in fleet or on map, somehwere
// in its info it shows everyhthing it has detected"). Every node, device and address here is
// made up.
//
// The list (data/node_dets.dart): each device once, with this node's own first and last time, how
// many times and the signal it heard, from the store's history, the device records, the dashboard
// and what is in memory, no sighting counted twice; another node's catches left out; its drones,
// wardrive finds and FPV finds in it. The store keeping each node's own times on a device ('at')
// and reading one node's history from the database (index mesh_det_node, schema 4). The pages: the
// Fleet's node page shows the newest few and opens all of it; the map's node card opens the same;
// the list searches and narrows by kind; a row opens its device's page.
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/export.dart' show clearDetections;
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/node_dets.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart' show clock;
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/drones_view.dart' show DroneDetail;
import 'package:ouispy_mesh/views/fleet_view.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show NodeBadge;
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:ouispy_mesh/views/node_dets_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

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

// the nodes: a solar node on a porch, one in a shed, the Recon on the phone (the home)
const _porch = '5A1A70', _shed = 'B0A7ED', _recon = 'C0DE01';

// what they heard
const _axon = '00:25:DF:3C:41:7A'; // a maker prefix catch
const _tag = 'F2:2C:9A:33:0D:5E'; // an AirTag away from its owner (a random address)
const _mesh = 'D6:4A:11:0B:7C:22'; // a Meshtastic node
const _drone = '60:60:1F:44:12:9B'; // a Remote ID drone
const _shedOnly = '0C:11:22:33:44:55'; // heard by the shed alone
const _wd = '0A:1B:2C:3D:4E:5F'; // a wardriven network a rule flags

/// A database of the test's own, in memory, closed when the test ends.
Future<MacDb> _freshDb() async {
  final d = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi);
  addTearDown(() async {
    try {
      await d.db.close();
    } catch (_) {}
  });
  return d;
}

/// The app as a test runs it: the board's link (not up) on a store of its own.
(Model, MeshStore) _app({MeshStore? store}) {
  final m = Model();
  final st = Settings();
  final s = store ?? MeshStore.test(null, false);
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = LocalMesh(m, FakeLink(), store: s);
  return (m, s);
}

/// The fleet: the Recon at home, the porch and the shed, the porch placed at [lat], [lon].
void _fleet(Model m, {double? lat, double? lon}) => m.ingestFleet({
  'home': {'id': _recon},
  'nodes': [
    {'id': _recon, 'alias': 'Recon', 'is_home': true, 'role': 'home', 'online': true, 'age': 1},
    {'id': _porch, 'alias': 'Porch solar', 'role': 'remote', 'online': true, 'age': 2, 'rssi': -64, 'color': 140, 'lat': ?lat, 'lon': ?lon},
    {'id': _shed, 'alias': 'Shed', 'role': 'remote', 'online': true, 'age': 2},
  ],
}, src: 'ble');

/// A detection as a board link keeps it: the device's record (every sighting) and its row.
void _caught(MeshStore st, String mac, String node, double ts, int rssi, String type, String match, String descr, {String dom = 'ble', bool row = true}) {
  st.intel(mac, ts, dom: dom, type: type, descr: descr, name: '', node: node, rssi: rssi);
  if (row) st.addDet({'id': 0, 'ts': ts, 'node': node, 'mac': mac, 'rssi': rssi, 'type': type, 'match': match, 'descr': descr, 'dom': dom, 'source': 'ble'}, ts);
}

Det _det(String mac, String node, double ts, int rssi, String type, String match, String descr, {String dom = 'ble'}) =>
    Det.fromJson({'ts': ts, 'node': node, 'mac': mac, 'rssi': rssi, 'type': type, 'match': match, 'descr': descr, 'dom': dom, 'source': 'ble'});

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();
  SharedPreferences.setMockInitialValues({});
  setUpAll(() => Lookup.I.load());

  group('the list', () {
    const now = 1764000000.0;

    test("each device once, with this node's own times, count and signal; another node's catches left out", () {
      final h = NodeHistory(
        groups: [
          {
            'mac': _axon,
            'first': now - 3000,
            'last': now - 1000,
            'n': 3,
            'best': -50,
            'row': {'mac': _axon, 'node': _porch, 'rssi': -61, 'descr': 'Axon body camera', 'type': 'OUI', 'match': '0025DF', 'dom': 'ble'},
          },
        ],
        records: {
          _axon: {
            'first': now - 5000,
            'last': now - 10,
            'hits': 14,
            'best': -40,
            'nodes': {_porch: 10, _shed: 4},
            'at': {
              _porch: [now - 3000, now - 500, -58],
              _shed: [now - 5000, now - 10, -40],
            },
            'descr': 'Axon body camera',
            'dom': 'ble',
          },
          _shedOnly: {
            'first': now - 100,
            'last': now - 50,
            'hits': 2,
            'nodes': {_shed: 2},
            'descr': 'Flipper Zero',
            'dom': 'ble',
          },
        },
        read: true,
      );
      final m = Model();
      // the feed: a newer catch of it by the porch, and the shed's of the Flipper
      m.dets.insert(0, _det(_axon, _porch, now - 200, -55, 'OUI', '0025DF', 'Axon body camera'));
      m.dets.insert(0, _det(_shedOnly, _shed, now - 40, -70, 'NAME', 'Flipper', 'Flipper Zero'));
      // an AirTag in view now: the shed's report of it, with the porch's reading 3 s older
      m.targets[_tag] = Target(_tag)
        ..last = now - 5
        ..descr = 'AirTag'
        ..type = 'MFR'
        ..match = '004C:121910'
        ..dom = 'ble'
        ..seen = [Seen(_shed, -70, 0), Seen(_porch, -66, 3)];
      final l = NodeDets.build({_porch}, h, m: m).list;
      expect(l.map((c) => c.key), [_tag, _axon], reason: 'newest first; the shed alone heard the Flipper');
      final a = l[1];
      expect(a.first, now - 3000, reason: "the porch's first, not the shed's");
      expect(a.last, now - 200, reason: 'its newest catch, in the feed');
      expect(a.rssi, -55, reason: 'the signal of its newest reading');
      expect(a.best, -50, reason: "the porch's strongest, not the shed's -40");
      expect(a.times, 10, reason: "every sighting the porch made, as its record counts them, not added to the detections'");
      expect([a.descr, a.type, a.match, a.dom], ['Axon body camera', 'OUI', '0025DF', 'ble']);
      final t = l[0];
      expect(t.last, now - 8);
      expect(t.rssi, -66, reason: "the porch's reading, not the shed's");
      expect(t.times, 1);
      expect(t.det(_porch).type, 'MFR');
      // the shed's list: the Flipper and the Axon with its own times
      final s = NodeDets.build({_shed}, h, m: m);
      expect(s.keys.toSet(), {_axon, _shedOnly, _tag});
      expect(s[_axon]!.first, now - 5000);
      expect(s[_axon]!.last, now - 10);
      expect(s[_axon]!.rssi, -40);
      expect(s[_axon]!.times, 4);
    });

    test('a detection newer than the history read is one more time; an older one is not counted again', () {
      final h = NodeHistory(
        groups: [
          {'mac': _mesh, 'first': now - 900, 'last': now - 300, 'n': 4, 'best': -75, 'row': {'rssi': -80, 'descr': 'Meshtastic node', 'type': 'UUID', 'match': '6BA1B21815A8461F9'}},
        ],
        read: true,
      );
      final m = Model();
      m.dets.insert(0, _det(_mesh, _porch, now - 600, -81, 'UUID', '6BA1B21815A8461F9', 'Meshtastic node')); // in the history already
      m.dets.insert(0, _det(_mesh, _porch, now - 100, -79, 'UUID', '6BA1B21815A8461F9', 'Meshtastic node')); // since
      final c = NodeDets.build({_porch}, h, m: m)[_mesh]!;
      expect(c.times, 5);
      expect(c.last, now - 100);
      expect(c.rssi, -79);
      // with no history read yet, the feed's are all it has
      expect(NodeDets.build({_porch}, const NodeHistory(), m: m)[_mesh]!.times, 2);
    });

    test('its drones, wardrive finds and FPV finds are in it, each marked as what it is', () {
      final m = Model();
      // the porch's Remote ID detection of a drone; the drone's record has its later report
      m.dets.insert(0, _det(_drone, _porch, now - 90, -80, 'RID', '', 'DRONE Test quad', dom: 'wifi'));
      m.ingestDrone({'mac': _drone, 'node': _porch, 'last': now - 30, 'rssi': -72, 'alias': 'Test quad', 'src': 'wifi'}, notify: false);
      // a drone it has no detection of (they were cleared, or another node's): not listed
      m.ingestDrone({'mac': '60:60:1F:00:00:01', 'node': _porch, 'last': now - 25, 'rssi': -75}, notify: false);
      m.ingestDrone({'mac': '60:60:1F:00:00:02', 'node': _shed, 'last': now - 20, 'rssi': -70}, notify: false);
      final w = WdDevice(_wd, 'wifi')
        ..name = 'cam-net'
        ..first = now - 4000
        ..last = now - 3000
        ..seen = 7
        ..rssi = -68
        ..by = {_porch};
      final other = WdDevice('0A:1B:2C:3D:4E:60', 'wifi')
        ..last = now - 10
        ..by = {_shed};
      final r1 = fpvChannelIndex('R1');
      final fpvs = [
        FpvDet(ts: now - 90, mhz: 5658, channel: r1, level: 0.55, node: _porch),
        FpvDet(ts: now - 60, mhz: 5658, channel: r1, level: 0.63, node: _porch),
        FpvDet(ts: now - 50, mhz: 5695, channel: fpvChannelIndex('R2'), level: 0.4, node: _shed),
      ];
      final l = NodeDets.build({_porch}, const NodeHistory(), m: m, flagged: [(w, 'Axon (hidden network)'), (other, 'Flock camera')], fpvs: fpvs);
      expect(l.keys.toSet(), {_drone, _wd, 'FPV R1'});
      final d = l[_drone]!;
      expect(d.det(_porch).type, 'RID');
      expect(d.descr, 'DRONE Test quad');
      expect([d.first, d.last, d.rssi], [now - 90, now - 30, -72], reason: "the drone's later report from the porch moves its last time and signal");
      expect(d.source, '');
      final f = l['FPV R1']!;
      expect([f.dom, f.source, f.times, f.rssi], ['fpv', 'fpv', 2, 63]);
      expect(f.last, now - 60);
      final n = l[_wd]!;
      expect([n.source, n.dom, n.descr, n.times], ['wardrive', 'wifi', 'Axon (hidden network)', 7]);
      expect([n.first, n.last, n.rssi], [now - 4000, now - 3000, -68]);
    });

    test("the board on the phone: its catches from before its id came are its own", () {
      final m = Model();
      m.dets.insert(0, _det(_axon, 'HOME', now - 500, -60, 'OUI', '0025DF', 'Axon body camera'));
      m.dets.insert(0, _det(_axon, _recon, now - 100, -58, 'OUI', '0025DF', 'Axon body camera'));
      final fpvs = [FpvDet(ts: now - 40, mhz: 5658, channel: fpvChannelIndex('R1'), level: 0.5)]; // its own receiver: no node
      // its wardriver's sighting before its id came ('LOCAL'); one no wardriver is named on
      final local = WdDevice(_wd, 'wifi')
        ..node = 'LOCAL'
        ..last = now - 300;
      final nobody = WdDevice('0A:1B:2C:3D:4E:60', 'wifi')..last = now - 200;
      final l = NodeDets.build({_recon, 'HOME', 'LOCAL', ''}, const NodeHistory(), m: m, fpvs: fpvs, flagged: [(local, 'Flock camera'), (nobody, 'Flock camera')]);
      expect(l[_axon]!.times, 2);
      expect(l[_axon]!.first, now - 500);
      expect(l['FPV R1'], isNotNull);
      expect(l[_wd], isNotNull);
      expect(l['0A:1B:2C:3D:4E:60'], isNull, reason: "a sighting no wardriver is named on is nobody's");
      // the porch has none of them
      expect(NodeDets.build({_porch}, const NodeHistory(), m: m, fpvs: fpvs).keys, isEmpty);
    });

    test("the dashboard: its devices and detections for the node, each counted once", () {
      final h = NodeHistory(
        groups: [
          // the phone's own copy of the same nine (mirror.dart)
          {'mac': _axon, 'first': now - 7000, 'last': now - 700, 'n': 9, 'row': {'rssi': -66, 'descr': 'Axon body camera', 'type': 'OUI'}},
        ],
        dashDevices: [
          {'mac': _axon, 'first': now - 9000, 'last': now - 700, 'hits': 9, 'best': -48, 'descr': 'Axon body camera', 'type': 'OUI', 'dom': 'ble'},
          {'mac': _tag, 'first': now - 400, 'last': now - 300, 'hits': 2, 'best': -60, 'descr': 'AirTag', 'type': 'MFR', 'dom': 'ble'},
        ],
        dashRows: [
          {'mac': _axon, 'node': _porch, 'ts': now - 700, 'rssi': -63, 'type': 'OUI', 'match': '0025DF', 'descr': 'Axon body camera', 'dom': 'ble'},
          {'mac': _axon, 'node': _shed, 'ts': now - 650, 'rssi': -90, 'type': 'OUI', 'match': '0025DF', 'descr': 'Axon body camera', 'dom': 'ble'},
        ],
        read: true,
      );
      final l = NodeDets.build({_porch}, h);
      final a = l[_axon]!;
      expect(a.times, 9, reason: 'the same nine on the dashboard and on the phone');
      expect(a.first, now - 9000);
      expect(a.last, now - 700);
      expect(a.rssi, -63, reason: "the porch's row, not the shed's later one");
      expect(a.match, '0025DF');
      expect(a.best, -48);
      expect(l[_tag]!.times, 2);
    });
  });

  group('the store', () {
    const now = 1764000000.0;

    test("each node's own first and last time and last signal on a device; a node's history read from the database; cleared with the node's detections", () async {
      final db = await _freshDb();
      final st = MeshStore.test(db, false);
      await st.load();
      _caught(st, _axon, _porch, now - 300, -70, 'OUI', '0025DF', 'Axon body camera');
      _caught(st, _axon, _shed, now - 200, -80, 'OUI', '0025DF', 'Axon body camera');
      _caught(st, _axon, _porch, now - 100, -60, 'OUI', '0025DF', 'Axon body camera', row: false); // an update: a sighting, no row
      _caught(st, _shedOnly, _shed, now - 50, -75, 'NAME', 'Flipper', 'Flipper Zero');
      await st.flush();
      final rec = (await st.deviceOf(_axon))!;
      expect((rec['at'] as Map)[_porch], [now - 300, now - 100, -60]);
      expect((rec['at'] as Map)[_shed], [now - 200, now - 200, -80]);

      // read by another store on the same database: nothing in its memory, all from the database
      final st2 = MeshStore.test(db, false);
      await st2.load();
      final h = await st2.nodeHistory({_porch});
      expect([for (final g in h.groups) g['mac']], [_axon]);
      expect(h.groups.single['n'], 1);
      expect(h.groups.single['first'], now - 300);
      expect((h.groups.single['row'] as Map)['rssi'], -70);
      expect(h.records.keys, [_axon]);
      final l = NodeDets.build({_porch}, NodeHistory(groups: h.groups, records: h.records, read: true)).list;
      expect(l.map((c) => c.key), [_axon]);
      expect([l.single.first, l.single.last, l.single.rssi, l.single.times], [now - 300, now - 100, -60, 2]);
      final sh = await st2.nodeHistory({_shed});
      expect({for (final g in sh.groups) g['mac']}, {_axon, _shedOnly});

      // the porch's detections cleared: its times go off the record, the shed's stay
      await st.clearDetsEverywhere(node: _porch);
      await st.flush();
      final after = (await st.deviceOf(_axon))!;
      expect((after['at'] as Map).containsKey(_porch), isFalse);
      expect((after['at'] as Map).containsKey(_shed), isTrue);
      expect((await st.nodeHistory({_porch})).groups, isEmpty);
    });

    test("without a database the store's memory gives the same", () async {
      final st = MeshStore.test(null, false);
      await st.load();
      _caught(st, _axon, _porch, now - 300, -70, 'OUI', '0025DF', 'Axon body camera');
      _caught(st, _axon, _porch, now - 100, -64, 'OUI', '0025DF', 'Axon body camera');
      _caught(st, _shedOnly, _shed, now - 50, -75, 'NAME', 'Flipper', 'Flipper Zero');
      final h = await st.nodeHistory({_porch});
      expect([for (final g in h.groups) g['mac']], [_axon]);
      expect([h.groups.single['first'], h.groups.single['last'], h.groups.single['n'], h.groups.single['best']], [now - 300, now - 100, 2, -64]);
      expect(h.records.keys, [_axon]);
      st.clearDets(node: _porch);
      expect((st.devices[_axon]?['at'] as Map?)?.containsKey(_porch) ?? false, isFalse);
      await st.flush();
    });

    test('a database from before (version 3) gets the detections-by-node index', () async {
      final tmp = Directory.systemTemp.createTempSync('nodedets');
      addTearDown(() => tmp.deleteSync(recursive: true));
      final p = '${tmp.path}/ouispy.db';
      final old = await databaseFactoryFfi.openDatabase(
        p,
        options: OpenDatabaseOptions(
          version: 3,
          onCreate: (db, v) async {
            for (final s in MacDb.schema.where((s) => !s.contains('mesh_det_node'))) {
              await db.execute(s);
            }
          },
        ),
      );
      expect([for (final r in await old.rawQuery("PRAGMA index_list('mesh_det')")) r['name']], isNot(contains('mesh_det_node')));
      await old.close();
      final d = await MacDb.openAt(p, with_: databaseFactoryFfi);
      expect([for (final r in await d.db.rawQuery("PRAGMA index_list('mesh_det')")) r['name']], contains('mesh_det_node'));
      expect(await d.db.getVersion(), MacDb.schemaVersion);
      await d.db.close();
    });
  });

  test('from a board link: two nodes catch the same device, one hears it again, one hears a drone; each node lists its own', () async {
    final m = Model();
    final link = FakeLink();
    final st = MeshStore.test(null, false);
    final mesh = LocalMesh(m, link, store: st);
    await mesh.start();
    Future<void> wait() => Future<void>.delayed(const Duration(milliseconds: 30));
    link.feed(
      'TLM {"v":1,"id":"$_recon","role":"home","mode":"scan","mesh":1,"ch":6,"n":2,"rate":"lr250k","enc":1,'
      '"nodes":[{"id":"$_porch","role":"remote","last":1,"pkts":4,"rssi":-61},{"id":"$_shed","role":"remote","last":1,"pkts":4,"rssi":-70}]}',
    );
    await wait();
    link.feed('{"mac":"00:25:df:3c:41:7a","rssi":-71,"type":"OUI","match":"0025DF","desc":"Axon body camera","node":"$_porch","dom":"ble"}');
    link.feed('{"mac":"00:25:DF:3C:41:7A","rssi":-80,"type":"OUI","match":"0025DF","desc":"Axon body camera","node":"$_shed","dom":"ble"}');
    await wait();
    // the porch hears it again a moment later: an update, a sighting with no row
    link.feed('{"mac":"00:25:DF:3C:41:7A","rssi":-62,"type":"OUI","match":"0025DF","desc":"Axon body camera","node":"$_porch","dom":"ble","upd":1}');
    link.feed(
      'RID {"mac":"60:60:1f:44:12:9b","node":"$_porch","rssi":-77,"src":"wifi","id":"TESTQUAD0001","idt":1,"uat":2,'
      '"lat":10.0,"lon":-140.0,"alt":120,"hagl":40,"spd":3,"hdg":90,"st":2}',
    );
    await wait();
    final rec = st.devices[_axon]!;
    expect(((rec['at'] as Map)[_porch] as List)[2], -62, reason: "the porch's last signal");
    expect(((rec['at'] as Map)[_shed] as List)[2], -80);
    NodeDets list(String node) => NodeDets.build({node}, const NodeHistory(), m: m, resident: st.devices);

    final h = await st.nodeHistory({_porch});
    final porch = NodeDets.build({_porch}, NodeHistory(groups: h.groups, records: h.records, read: true), m: m, resident: st.devices);
    expect(porch.keys.toSet(), {_axon, _drone});
    expect(porch[_axon]!.rssi, -62, reason: 'its newest reading, the update');
    expect(porch[_axon]!.times, 2, reason: 'the detection and the update');
    expect(porch[_axon]!.descr, 'Axon body camera');
    expect(porch[_drone]!.det(_porch).type, 'RID');
    // the shed: the Axon alone, at its own signal
    final shed = list(_shed);
    expect(shed.keys.toSet(), {_axon});
    expect(shed[_axon]!.rssi, -80);
    expect(shed[_axon]!.times, 1);
    await mesh.stop();
  });

  test("Clear this node's detections: its page's list reads its history again and is empty; the shed's untouched", () async {
    final (m, st) = _app();
    _fleet(m);
    final now = m.now;
    _caught(st, _axon, _porch, now - 600, -70, 'OUI', '0025DF', 'Axon body camera');
    _caught(st, _tag, _porch, now - 300, -66, 'MFR', '004C:121910', 'AirTag');
    _caught(st, _shedOnly, _shed, now - 60, -58, 'NAME', 'Flipper', 'Flipper Zero');
    final porch = NodeDetsFeed(_porch), shed = NodeDetsFeed(_shed);
    addTearDown(porch.dispose);
    addTearDown(shed.dispose);
    await porch.load();
    await shed.load();
    expect(porch.list.map((c) => c.key), [_tag, _axon]);
    expect(await clearDetections(App.I.link, m, node: _porch), 2);
    // the model's tick, the page's (a few hundred ms), then its history read again; the shed's list
    // reads its own again too (every open list does when the store's count drops), so it is waited
    // for as well: until that read is in, it lists what is in memory
    for (var i = 0; i < 40 && (porch.list.isNotEmpty || shed.list.isEmpty); i++) {
      await Future<void>.delayed(const Duration(milliseconds: 50));
    }
    expect(porch.list, isEmpty);
    expect(shed.list.map((c) => c.key), [_shedOnly]);
    await st.flush();
  });

  test('why it was caught, in words, each kind its own way, nothing said twice', () {
    const now = 1764000000.0;
    NodeCatch one(Det d) => (NodeDets({_porch})..row(d))[d.mac]!;
    // a tracker you named: its filter's words, then what matched (the tag says tracker)
    final named = one(_det(_tag, _porch, now, -60, 'MFR', '004C:121910', 'AirTag'));
    final apple = Lookup.I.companyName(0x004C);
    final mfr = 'Matched company data 004C:121910${apple == null ? '' : ' ($apple)'}';
    expect(whyCaught(named, "Neighbor's keys"), 'AirTag  ·  $mfr');
    // one whose filter calls it something else: the kind it really is said too
    final other = one(_det(_tag, _porch, now, -60, 'MFR', '004C:121910', 'Find My, separated'));
    expect(whyCaught(other, 'Find My, separated'), 'Tracker: AirTag  ·  $mfr');
    // a Meshtastic node: its title says it
    final mesh = one(_det(_mesh, _porch, now, -80, 'UUID', '6BA1B21815A8461F9', 'Meshtastic node'));
    expect(whyCaught(mesh, 'Meshtastic node'), 'Matched 128-bit service UUID 6BA1B21815A8461F9');
    // a maker prefix
    expect(whyCaught(one(_det(_axon, _porch, now, -60, 'OUI', '0025DF', 'Axon body camera')), 'Axon body camera'), 'Matched maker prefix 00:25:DF');
    // a drone, by its radio
    expect(whyCaught(one(_det(_drone, _porch, now, -70, 'RID', '', 'DRONE Test quad', dom: 'ble')), 'Test quad'), 'Remote ID broadcast over Bluetooth');
    // a filter type the app has no words for, with nothing matched: caught, no more said
    expect(whyCaught(one(_det(_shedOnly, _porch, now, -70, 'BLE', '', '')), 'Unknown'), 'Caught by its signatures');
    // an FPV find and a wardrive sighting
    final ds = NodeDets({_porch})
      ..fpv(FpvDet(ts: now, mhz: 5658, channel: fpvChannelIndex('R1'), level: 0.5, node: _porch))
      ..wardrive(
        WdDevice(_wd, 'wifi')
          ..last = now
          ..by = {_porch},
        'Axon (hidden network)',
      );
    expect(whyCaught(ds['FPV R1']!, 'FPV video R1 5658 MHz'), 'Analog video found on its channel');
    expect(whyCaught(ds[_wd]!, 'Axon (hidden network)'), 'Heard wardriving, flagged as Axon (hidden network)');
    // how many and when
    final c = (NodeDets({_porch})
          ..row(_det(_axon, _porch, now - 7200, -70, 'OUI', '0025DF', 'Axon body camera'))
          ..row(_det(_axon, _porch, now, -75, 'OUI', '0025DF', 'Axon body camera')))[_axon]!;
    expect(timesText(c), 'Heard 2 times  ·  first ${clock(now - 7200, date: true)}  ·  last ${clock(now, date: true)}  ·  best -70 dBm');
    expect(timesText(named), 'Heard once  ·  at ${clock(now, date: true)}');
  });

  test("a node's names: its own, and the home's catches from before its id came", () {
    final (m, _) = _app();
    _fleet(m);
    expect(nodeDetIds(_porch), {_porch});
    expect(nodeDetIds(_recon), {_recon, 'HOME', 'LOCAL', ''});
  });

  group('the pages', () {
    late Model m;
    late MeshStore st;
    late double now;

    setUp(() {
      (m, st) = _app();
      now = m.now;
    });

    /// The porch's history: an Axon caught twice, an AirTag, a Meshtastic node, a drone and five
    /// cameras over three days; the shed's Flipper; the newest, the Axon again, in the feed.
    void history() {
      _caught(st, _axon, _porch, now - 3 * 86400, -71, 'OUI', '0025DF', 'Axon body camera');
      _caught(st, _axon, _porch, now - 86400, -64, 'OUI', '0025DF', 'Axon body camera');
      _caught(st, _tag, _porch, now - 7200, -66, 'MFR', '004C:121910', 'AirTag');
      _caught(st, _mesh, _porch, now - 3600, -80, 'UUID', '6BA1B21815A8461F9', 'Meshtastic node');
      _caught(st, _drone, _porch, now - 600, -77, 'RID', '', 'DRONE Test quad', dom: 'wifi');
      for (var i = 0; i < 5; i++) {
        _caught(st, '0A:00:00:00:00:0$i', _porch, now - 2 * 86400 - i * 60, -82, 'BEACON', 'B41E52', 'Flock camera', dom: 'wifi');
      }
      _caught(st, _shedOnly, _shed, now - 60, -58, 'NAME', 'Flipper', 'Flipper Zero');
      m.dets.insert(0, _det(_axon, _porch, now - 30, -59, 'OUI', '0025DF', 'Axon body camera'));
      m.ingestDrone({'mac': _drone, 'node': _porch, 'last': now - 600, 'rssi': -77, 'alias': 'Test quad', 'src': 'wifi'}, notify: false);
    }

    Future<void> settle(WidgetTester t, [int n = 4]) async {
      for (var i = 0; i < n; i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
        await t.pump(const Duration(milliseconds: 450));
      }
    }

    Future<void> done(WidgetTester t) async {
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 6)); // the store's save and the model's tick
    }

    testWidgets("Fleet: a node's page shows what it detected, and opens all of it: newest first, searchable, by kind; a row opens its device", (t) async {
      t.view.physicalSize = const Size(412 * 3, 1400 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      final onError = FlutterError.onError;
      FlutterError.onError = (d) {
        if (d.library == 'image resource service') return; // no map tiles in a test
        onError?.call(d);
      };
      addTearDown(() => FlutterError.onError = onError);
      _fleet(m);
      history();
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: FleetView())));
      await t.pump();
      await t.tap(find.text('Porch solar'));
      await settle(t);
      expect(find.byType(NodeDetail), findsOneWidget);

      // the node's page: its Detections, the newest three, the shed's Flipper not among them
      expect(find.text('DETECTIONS'), findsOneWidget);
      expect(find.text('9 devices'), findsOneWidget);
      for (final k in [_axon, _drone, _mesh]) {
        expect(find.byKey(ValueKey('nodeDet:$k')), findsOneWidget, reason: k);
      }
      expect(find.byKey(const ValueKey('nodeDet:$_tag')), findsNothing, reason: 'the fourth newest: on the whole list');
      expect(find.byKey(const ValueKey('nodeDet:$_shedOnly')), findsNothing);
      expect(find.text('Flipper Zero'), findsNothing);
      expect(find.text('Unknown device'), findsNothing);
      // what it is, its MAC and maker, why it was caught, how often and when, the signal heard
      final axon = find.byKey(const ValueKey('nodeDet:$_axon'));
      Finder inAxon(Finder f) => find.descendant(of: axon, matching: f);
      expect(inAxon(find.text('Axon body camera')), findsOneWidget);
      expect(inAxon(find.text(_axon)), findsOneWidget);
      expect(inAxon(find.text(Lookup.I.vendor(_axon) ?? 'not registered')), findsOneWidget);
      expect(inAxon(find.text('Matched maker prefix 00:25:DF')), findsOneWidget);
      expect(inAxon(find.textContaining('Heard 3 times')), findsOneWidget);
      expect(inAxon(find.textContaining('first ')), findsOneWidget);
      expect(inAxon(find.text('-59')), findsOneWidget);
      final drone = find.byKey(const ValueKey('nodeDet:$_drone'));
      expect(find.descendant(of: drone, matching: find.text('Test quad')), findsOneWidget);
      expect(find.descendant(of: drone, matching: find.text('Remote ID broadcast over Wi-Fi')), findsOneWidget);
      expect(find.descendant(of: drone, matching: find.byIcon(Ph.drone)), findsOneWidget, reason: 'marked a drone, as every list marks one');

      // all of it
      await t.tap(find.byKey(const ValueKey('nodeDetsAll')));
      await settle(t);
      expect(find.byType(NodeDetsView), findsOneWidget);
      final ys = [for (final k in [_axon, _drone, _mesh, _tag, '0A:00:00:00:00:00']) t.getTopLeft(find.byKey(ValueKey('nodeDet:$k'))).dy];
      expect(ys, orderedEquals([...ys]..sort()), reason: 'newest first');
      expect(find.byKey(const ValueKey('nodeDet:$_shedOnly')), findsNothing);
      // the AirTag: a tracker, marked as the lists mark one, with what matched and the company the
      // table names for it; "Tracker: AirTag" not said again under a title and tag that say it
      final tag = find.byKey(const ValueKey('nodeDet:$_tag'));
      expect(find.descendant(of: tag, matching: find.text('TRACKER')), findsOneWidget);
      expect(find.descendant(of: tag, matching: find.textContaining('Matched company data 004C:121910')), findsOneWidget);
      expect(find.descendant(of: tag, matching: find.textContaining('Tracker: AirTag')), findsNothing);
      expect(find.descendant(of: tag, matching: find.text('random address')), findsOneWidget, reason: 'no maker for a random address');

      // search
      await t.enterText(find.byKey(const ValueKey('nodeDetsSearch')), 'airtag');
      await t.pump();
      expect(find.byKey(const ValueKey('nodeDet:$_tag')), findsOneWidget);
      expect(find.byKey(const ValueKey('nodeDet:$_axon')), findsNothing);
      expect(find.text('1 of 9 devices'), findsOneWidget);
      await t.enterText(find.byKey(const ValueKey('nodeDetsSearch')), '00:25:df');
      await t.pump();
      expect(find.byKey(const ValueKey('nodeDet:$_axon')), findsOneWidget, reason: 'by its MAC');
      expect(find.byKey(const ValueKey('nodeDet:$_tag')), findsNothing);
      await t.enterText(find.byKey(const ValueKey('nodeDetsSearch')), '');
      await t.pump();
      // by kind: the drones, then the trackers
      await t.tap(find.text('DRONES'));
      await t.pump();
      expect(find.byKey(const ValueKey('nodeDet:$_drone')), findsOneWidget);
      expect(find.byKey(const ValueKey('nodeDet:$_axon')), findsNothing);
      await t.tap(find.text('ALL'));
      await t.pump();
      await t.tap(find.text('TRACKERS'));
      await t.pump();
      expect(find.byKey(const ValueKey('nodeDet:$_tag')), findsOneWidget);
      expect(find.byKey(const ValueKey('nodeDet:$_mesh')), findsNothing);
      await t.tap(find.text('TRACKERS'));
      await t.pump();

      // a row opens its device's page; a drone's its drone page
      await t.tap(find.byKey(const ValueKey('nodeDet:$_tag')));
      await settle(t, 2);
      expect(find.byType(DeviceDetail), findsOneWidget);
      final nav = Navigator.of(t.element(find.byType(DeviceDetail)));
      nav.pop();
      for (var i = 0; i < 6 && find.byType(DeviceDetail).evaluate().isNotEmpty; i++) {
        await settle(t, 1);
      }
      expect(find.byType(DeviceDetail), findsNothing);
      await t.tap(find.byKey(const ValueKey('nodeDet:$_drone')));
      await settle(t, 2);
      expect(find.byType(DroneDetail), findsOneWidget);
      await done(t);
    });

    testWidgets("its detections cleared, its list is empty at once (the drone it heard stays in Drones, not here)", (t) async {
      _fleet(m);
      history();
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const NodeDetsView(id: _porch)));
      await settle(t);
      expect(find.byKey(const ValueKey('nodeDet:$_axon')), findsOneWidget);
      expect(find.byKey(const ValueKey('nodeDet:$_drone')), findsOneWidget);
      // what Clear this node's detections does on a board link with the store in memory (its
      // save, a future of the real clock, is left out here: the clear itself is the test below)
      final n = st.clearDets(node: _porch);
      m.ingestCleared({'node': _porch, 'mac': ''});
      expect(n, 10, reason: 'the rows the store kept of it: the Axon twice, the AirTag, the Meshtastic node, the drone, five cameras');
      await settle(t);
      expect(find.byKey(const ValueKey('nodeDet:$_axon')), findsNothing);
      expect(find.byKey(const ValueKey('nodeDet:$_drone')), findsNothing);
      expect(find.textContaining('Nothing detected yet'), findsOneWidget);
      expect(m.drones.containsKey(_drone), isTrue, reason: 'drones stay when detections are cleared');
      // the shed's are its own
      await t.pumpWidget(const SizedBox());
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const NodeDetsView(id: _shed)));
      await settle(t);
      expect(find.byKey(const ValueKey('nodeDet:$_shedOnly')), findsOneWidget);
      await done(t);
    });

    testWidgets("a node that detected nothing says so", (t) async {
      _fleet(m);
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const NodeDetail(id: _shed)));
      await settle(t);
      expect(find.text('DETECTIONS'), findsOneWidget);
      expect(find.textContaining('Nothing detected yet'), findsOneWidget);
      await done(t);
    });

    testWidgets("MAP: a node's card opens the same list of what it detected", (t) async {
      final tmp = Directory.systemTemp.createTempSync('nodedetsmap');
      addTearDown(() => tmp.deleteSync(recursive: true));
      PathProviderPlatform.instance = _Paths(tmp);
      FlutterSecureStorage.setMockInitialValues({});
      final onError = FlutterError.onError;
      FlutterError.onError = (d) {
        if (d.library == 'image resource service') return; // no tiles in a test
        onError?.call(d);
      };
      addTearDown(() => FlutterError.onError = onError);
      t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
      t.view.devicePixelRatio = 2.625;
      addTearDown(t.view.reset);
      _fleet(m, lat: 10.0, lon: -140.0);
      history();
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
      await settle(t, 6);
      await t.tap(find.byType(NodeBadge).first);
      await settle(t);
      final btn = find.byKey(const ValueKey('nodeCardDets'));
      expect(btn, findsOneWidget);
      expect(find.descendant(of: btn, matching: find.text('Detections  ·  9 devices')), findsOneWidget);
      await t.tap(btn);
      await settle(t);
      expect(find.byType(NodeDetsView), findsOneWidget);
      expect(find.text('Porch solar'), findsWidgets);
      for (final k in [_axon, _drone, _mesh, _tag]) {
        expect(find.byKey(ValueKey('nodeDet:$k')), findsOneWidget, reason: k);
      }
      expect(find.byKey(const ValueKey('nodeDet:$_shedOnly')), findsNothing);
      await done(t);
    });
  });
}
