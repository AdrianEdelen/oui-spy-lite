// The DroneScout ds110 (BlueMark's DroneScout Bridge) and the app (data/dronescout.dart,
// local_mesh.dart _dsBridge): the drones it relays, heard by the phone or computer itself, are the
// app's drones (heard here, src 'phone'), the bridge's note on each beside them and never their
// description; one a board heard too is one drone, by its serial. The bridge's own Remote ID (its
// Relay ping, on as it ships) is the bridge, never a drone (the user: "it should not come up as a
// drone but a dronescout"): heard by the phone, it says the bridge is on; heard by a board, it is a
// detection titled as the bridge, and a drone made of it before (by an app from before this too) is
// gone. Listening is off until switched on, kept, and starts again after another scan ends it.
// Made-up drones, a fake Bluetooth.
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_reactive_ble/flutter_reactive_ble.dart' show DiscoveredDevice, Uuid;
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_io.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/desk.dart' show thisMachine;
import 'package:ouispy_mesh/data/dronescout.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/odid.dart' show dsRelayAddr;
import 'package:ouispy_mesh/data/rid_facts.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;
import 'odid_encode.dart';

const serial = '1581F5BKD229H00D376F';
const relay = 'D4:0A:11:22:33:01', ping = 'D4:0A:11:22:33:02', boardDrone = '60:60:1F:14:97:AE';

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  final d = Directory.systemTemp.createTempSync('dronescout');
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
}

Future<void> settle([int ms = 0]) => Future<void>.delayed(Duration(milliseconds: ms));

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  late Model m;
  late FakeScanBle ble;
  final st = MeshStore.I;

  setUp(() {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    DroneScout.reset();
    DroneScout.againAfter = const Duration(milliseconds: 40);
    BleIo.debugIo = ble = FakeScanBle();
    st
      ..droneLast.clear()
      ..droneReports.clear()
      ..droneLinks.clear()
      ..droneMeta.clear();
  });
  tearDown(() {
    DroneScout.reset();
    BleIo.debugIo = null;
  });

  group('the phone listening', () {
    test('off until switched on, kept; another scan ends it, it starts again; off stops it', () async {
      final ds = DroneScout.I;
      await ds.open();
      expect(ds.on, isFalse);
      expect(ble.scans, 0, reason: 'no Bluetooth asked for until it is switched on');
      await ds.setOn(true);
      expect((ds.listening, ble.scans), (true, 1));
      expect((await SharedPreferences.getInstance()).getBool('dronescout_on'), isTrue);
      // the board link looking for its board: this scan ends, and starts again after
      await ble.scan!.close();
      await settle();
      expect(ds.listening, isFalse);
      await settle(100);
      expect((ds.listening, ble.scans), (true, 2));
      expect(ble.scan!.hasListener, isTrue);
      await ds.setOn(false);
      expect(ds.listening, isFalse);
      expect(ble.scan!.hasListener, isFalse);
      await settle(100);
      expect(ble.scans, 2, reason: 'off stays off');
      // the app opened again: as it was left
      DroneScout.reset();
      await DroneScout.I.open();
      expect(DroneScout.I.on, isFalse);
    });

    test("a drone it relays: one of the app's drones, heard here, the bridge's note beside it", () async {
      final ds = DroneScout.I;
      await ds.setOn(true);
      // its ID over the scan (the UUID as CoreBluetooth gives it), then the bridge's note
      ble.scan!.add(ridAdvert(relay, basicId(serial), rssi: -58));
      await settle();
      expect(ds.heard.keys, [relay]);
      expect(m.drones, isEmpty, reason: 'its ID alone: not shown yet');
      var t = DateTime.now();
      ds.hear(relay, -58, selfId('DS WIFI B -67 dBm drone'), t);
      final d = m.drones[relay]!;
      expect(d.src, 'phone');
      expect(d.serial, serial);
      expect(d.rssi, -67, reason: 'as loud as the bridge heard the drone');
      expect(d.desc, isEmpty, reason: "the bridge's note is not the drone's description");
      expect([d.raw['via'], d.raw['vrssi'], d.raw['vkind'], d.raw['prssi']], ['wifi', -67, 'drone', -58]);
      expect((ds.bridgeOnAt(t), ds.bridgeRssi), (true, -58));
      expect(ds.dronesAt(t).single.home, relay);

      t = t.add(const Duration(milliseconds: 500));
      ds.hear(relay, -57, location(lat: 40.1, lon: -74.2, altGeo: 152, height: 41, speed: 12.5, dir: 90, ts: 1234.5), t);
      expect((d.lat, d.lon, d.hagl, d.spd, d.hdg), (40.1, -74.2, 41.0, 12.5, 90.0));
      expect(d.track, hasLength(1));
      t = t.add(const Duration(milliseconds: 500));
      ds.hear(relay, -57, system(plat: 40.101, plon: -74.2), t);
      expect(d.hasPilot, isTrue);
      expect(d.pilotDist, closeTo(111, 1));
      expect(st.droneReports[relay], isNotEmpty);
      expect(st.droneLast[relay]!['src'], 'phone');

      final f = {for (final x in droneFacts(d, m)) x.$1: x.$2};
      expect(f['Heard over'], 'Bluetooth, on $thisMachine');
      expect(f['Relayed by'], 'DroneScout bridge, heard over Wi-Fi beacon at -67 dBm');
      expect(f['Bridge says'], 'Remote ID built in');
      expect(f['Heard here'], '-57 dBm over Bluetooth');

      // the long UUID BlueZ gives is the same service
      ble.scan!.add(ridAdvert('D4:0A:11:22:33:03', basicId('1581F5BKD229H00D3770'), uuid: Uuid.parse('0000fffa-0000-1000-8000-00805f9b34fb')));
      await settle();
      expect(ds.heard.keys, contains('D4:0A:11:22:33:03'));
    });

    test("a real ds110's ping, its bytes as heard (2026-12-05): no service UUID listed, its service data alone; the bridge on", () async {
      final ds = DroneScout.I;
      await ds.setOn(true);
      await settle();
      // the app code, a counter, a Basic ID: the serial type, the aircraft "other", "DroneScout Bridge"
      const hex = '0dc1021f44726f6e6553636f757420427269646765000000000000';
      final sd = Uint8List.fromList([for (var i = 0; i < hex.length; i += 2) int.parse(hex.substring(i, i + 2), radix: 16)]);
      ble.scan!.add(
        DiscoveredDevice(id: ping, name: '', serviceData: {Uuid.parse('fffa'): sd}, manufacturerData: Uint8List(0), rssi: -54, serviceUuids: const []),
      );
      await settle();
      final t = DateTime.now();
      expect((ds.bridgeOnAt(t), ds.bridgeRssi), (true, -54));
      expect(m.drones, isEmpty);
      expect(ds.dronesAt(t), isEmpty);
      expect(ds.heard, isEmpty, reason: 'no drone kept for it');
    });

    test("one address, the bridge's: its ping as a real ds110 sends it, and the drones it relays, each its own", () async {
      final ds = DroneScout.I;
      var t = DateTime.now();
      const bridge = 'D4:0A:11:22:33:0A';
      // its ping as one was heard (2026-12-05): its Basic ID alone, the serial type, the aircraft "other"
      ds.hear(bridge, -52, basicId('DroneScout Bridge', idType: 1, uaType: 15), t);
      expect((ds.bridgeOnAt(t), ds.bridgeRssi, m.drones.isEmpty), (true, -52, true));
      final a = dsRelayAddr('1581F5FKD229400S'), b = dsRelayAddr('1581F5FKD229400T');
      expect((a, b), ('02:2B:C1:1B:DC:F1', '02:2A:C1:1A:49:E5'), reason: 'as the boards make them (rid_test.cpp)');
      for (var k = 0; k < 3; k++) {
        ds.hear(bridge, -52, basicId('DroneScout Bridge', idType: 1, uaType: 15), t);
        ds.hear(bridge, -52, location(lat: 0, lon: 0), t); // no fix of its own
        ds.hear(bridge, -52, basicId('1581F5FKD229400S'), t);
        ds.hear(bridge, -52, location(lat: 40.1 + k * 0.001, lon: -74.2), t);
        ds.hear(bridge, -52, selfId('DS WIFI B -67 dBm drone'), t);
        ds.hear(bridge, -52, basicId('1581F5FKD229400T'), t);
        ds.hear(bridge, -52, location(lat: 41.1 + k * 0.001, lon: -75.2), t);
        ds.hear(bridge, -52, selfId('DS BT5 -80 dBm addon'), t);
        t = t.add(const Duration(seconds: 1));
      }
      expect(m.drones.keys.toSet(), {a, b});
      expect((m.drones[a]!.serial, m.drones[a]!.raw['vkind']), ('1581F5FKD229400S', 'drone'));
      expect((m.drones[b]!.serial, m.drones[b]!.raw['vkind']), ('1581F5FKD229400T', 'addon'));
      expect(m.drones[a]!.lat, closeTo(40.102, 1e-9), reason: 'its own fixes, never the ping\'s none or the other\'s');
      expect(m.drones[b]!.lat, closeTo(41.102, 1e-9));
      expect(ds.dronesAt(t).map((d) => d.home).toSet(), {a, b});
      expect(ds.heard.containsKey(bridge), isFalse, reason: "the bridge's own address: no drone");
    });

    test("a drone heard without the bridge: its own Bluetooth, shown once it says more than its ID", () async {
      final ds = DroneScout.I;
      final t = DateTime.now();
      ds.hear(relay, -70, basicId(serial), t);
      ds.hear(relay, -70, location(lat: 40.1, lon: -74.2), t.add(const Duration(seconds: 1)));
      expect(m.drones, isEmpty, reason: 'an ID and one fix within 2 s');
      ds.hear(relay, -70, location(lat: 40.1001, lon: -74.2), t.add(const Duration(milliseconds: 2500)));
      final d = m.drones[relay]!;
      expect((d.rssi, d.raw['via']), (-70, null), reason: 'its own signal, no bridge said it');
      expect(ds.bridgeAt, isNull);
    });

    test("the bridge's own Remote ID: the bridge heard, never a drone; its label", () async {
      final ds = DroneScout.I;
      var t = DateTime.now();
      ds.hear(ping, -49, basicId('DroneScout Bridge', idType: 0, uaType: 0), t);
      ds.hear(ping, -49, selfId('Porch'), t);
      expect(m.drones, isEmpty);
      expect(ds.dronesAt(t), isEmpty);
      expect((ds.bridgeOnAt(t), ds.bridgeRssi, ds.bridgeLabel), (true, -49, 'Porch'));
      expect(st.droneLast, isEmpty);
      // its name in its text, its label in its ID, a fix first: a drone a moment, then not
      const other = 'D4:0A:11:22:33:04';
      t = t.add(const Duration(seconds: 1));
      ds.hear(other, -50, basicId('PORCHBRIDGE', idType: 3), t);
      ds.hear(other, -50, location(lat: 40.2, lon: -74.3), t.add(const Duration(seconds: 3)));
      expect(m.drones.keys, [other]);
      ds.hear(other, -50, selfId('DroneScout Bridge'), t.add(const Duration(seconds: 4)));
      expect(m.drones, isEmpty);
      expect(st.droneLast, isEmpty, reason: 'nor kept as one');
      expect(ds.dronesAt(t.add(const Duration(seconds: 4))), isEmpty);
    });

    test("a drone a board heard first: one drone, by its serial; the board's radio stays", () async {
      final ds = DroneScout.I;
      final now = m.now;
      m.ingestDrone({
        'mac': boardDrone,
        'id': serial,
        'idt': 1,
        'src': 'ble',
        'rssi': -80,
        'last': now,
        'lat': 40.0,
        'lon': -74.0,
        'track': [
          [now, 40.0, -74.0, 120.0, 40.0],
        ],
      });
      var t = DateTime.now();
      ds.hear(relay, -58, basicId(serial), t);
      ds.hear(relay, -58, selfId('DS BT5 -80 dBm addon'), t);
      expect(m.drones.keys, [boardDrone]);
      final d = m.drones[boardDrone]!;
      expect((d.src, d.rssi), ('ble', -80), reason: 'the radio and signal the board heard it by');
      expect(d.links, [(relay, 'phone')]);
      expect(m.droneOf(relay), same(d));
      expect(st.droneHome(relay), boardDrone);
      expect(ds.dronesAt(t).single.home, boardDrone);
      t = t.add(const Duration(milliseconds: 500));
      ds.hear(relay, -58, location(lat: 40.0005, lon: -74.0), t);
      expect(d.lat, closeTo(40.0005, 1e-9));
      expect(d.track, hasLength(2), reason: 'the fix goes on the end of its track');
      expect(d.raw['vkind'], 'addon');
    });
  });

  group('a board hearing the bridge', () {
    late FakeLink link;
    late LocalMesh mesh;
    late MeshStore store;

    String rid(String mac, {String id = '', String desc = '', double? lat}) =>
        'RID {"mac":"${mac.toLowerCase()}","node":"49709C","rssi":-52,"src":"ble"'
        '${id.isEmpty ? '' : ',"id":"$id","idt":0'},"uat":0'
        '${lat == null ? '' : ',"lat":${lat.toStringAsFixed(7)},"lon":-74.0000000,"alt":120,"hagl":0,"spd":0.00,"hdg":0.0,"st":1'}'
        '${desc.isEmpty ? '' : ',"desc":"$desc"'}}';

    setUp(() async {
      store = MeshStore.test(null, false);
      mesh = LocalMesh(m, link = FakeLink(), store: store);
      await mesh.start();
      mesh.selfId = '49709C';
    });
    tearDown(() => mesh.stop());

    test('a detection titled as the bridge, under its address; never a drone', () async {
      link.feed(rid(ping, id: 'DroneScout Bridge'));
      await settle(20);
      expect(m.drones, isEmpty);
      expect(store.droneLast, isEmpty);
      expect([for (final d in store.dets) (d['mac'], d['type'], d['match'], d['descr'], d['dom'])], [(ping, 'SVC', 'FFFA', 'DroneScout Bridge', 'ble')]);
      expect(m.targets[ping]?.descr, 'DroneScout Bridge');
      // its label: its text beside its name
      link.feed(rid('D4:0A:11:22:33:05', id: 'DroneScout Bridge', desc: 'Porch'));
      await settle(20);
      expect(store.dets.last['descr'], 'DroneScout Bridge · Porch');
      expect(m.drones, isEmpty);
    });

    test('a drone made of it before its name came: gone, the address the bridge from then on', () async {
      link.feed(rid(ping, lat: 40.0));
      await settle(20);
      expect(m.drones.keys, [ping], reason: 'nothing said it was the bridge yet');
      link.feed(rid(ping, id: 'DroneScout Bridge', lat: 40.0));
      await settle(20);
      expect(m.drones, isEmpty);
      expect(store.droneLast, isEmpty);
      expect(store.droneReports, isEmpty);
      link.feed(rid(ping, lat: 40.0)); // a line without its name, after
      await settle(20);
      expect(m.drones, isEmpty);
    });

    test("a board's firmware making a detection of it (0.2.319 on): the drone made of it before its name came goes", () async {
      link.feed(rid(ping, lat: 40.0));
      await settle(20);
      expect(m.drones.keys, [ping]);
      link.feed('{"mac":"${ping.toLowerCase()}","rssi":-49,"type":"SVC","match":"FFFA","desc":"DroneScout Bridge","dom":"ble","node":"49709C"}');
      await settle(20);
      expect(m.drones, isEmpty);
      expect(store.droneLast, isEmpty);
      expect([for (final d in store.dets.where((d) => d['type'] == 'SVC')) (d['mac'], d['descr'])], [(ping, 'DroneScout Bridge')]);
      link.feed(rid(ping, lat: 40.0)); // an older node's line of it, without its name
      await settle(20);
      expect(m.drones, isEmpty, reason: 'the address is the bridge\'s');
    });

    test("an older board's Detector naming it by the drone preset: the bridge once its address is known; a drone's own stays the preset's", () async {
      link.feed('{"mac":"${ping.toLowerCase()}","rssi":-49,"type":"SVC","match":"FFFA","desc":"DroneScout Bridge","dom":"ble","node":"49709C"}');
      await settle(20);
      // an older node's Detector: its drone preset on the same address, and on a drone's own
      link.feed('{"mac":"${ping.toLowerCase()}","rssi":-61,"type":"SVC","match":"FFFA","desc":"Remote ID broadcast (Bluetooth)","dom":"ble","node":"A1B2C3"}');
      await settle(20);
      link.feed('{"mac":"60:60:1f:7a:33:01","rssi":-70,"type":"SVC","match":"FFFA","desc":"Remote ID broadcast (Bluetooth)","dom":"ble","node":"A1B2C3"}');
      await settle(20);
      expect([for (final d in store.dets.where((d) => d['type'] == 'SVC')) (d['mac'], d['node'], d['descr'])], [
        (ping, '49709C', 'DroneScout Bridge'),
        (ping, 'A1B2C3', 'DroneScout Bridge'),
        ('60:60:1F:7A:33:01', 'A1B2C3', 'Remote ID broadcast (Bluetooth)'),
      ]);
      expect(m.drones, isEmpty);
    });

    test("an older board keeps the drones it relays under the bridge's address: each line the drone its ID names", () async {
      link.feed(rid(ping, id: 'DroneScoutBridge')); // as older boards print it
      await settle(20);
      link.feed(rid(ping, id: '1581F5FKD229400S', lat: 40.1));
      await settle(20);
      link.feed(rid(ping, id: '1581F5FKD229400T', lat: 41.1));
      await settle(20);
      link.feed(rid(ping, lat: 40.2)); // no ID: whose, no one can say
      await settle(20);
      final a = dsRelayAddr('1581F5FKD229400S'), b = dsRelayAddr('1581F5FKD229400T');
      expect(m.drones.keys.toSet(), {a, b});
      expect((m.drones[a]!.serial, m.drones[b]!.serial), ('1581F5FKD229400S', '1581F5FKD229400T'));
      expect(m.drones[a]!.lat, closeTo(40.1, 1e-9));
      expect(m.drones[b]!.lat, closeTo(41.1, 1e-9));
      expect([for (final d in store.dets.where((d) => d['type'] == 'SVC')) d['mac']], [ping]);
    });
  });

  test('one an app from before kept as a drone: not kept as one when the app opens', () async {
    final paths = _Paths();
    PathProviderPlatform.instance = paths;
    File('${paths.d.path}/mesh.json').writeAsStringSync(
      jsonEncode({
        'v': 1,
        'droneLast': {
          ping: {'id': 'DroneScout Bridge', 'first': 1.0, 'last': 2.0, 'reports': 3},
          boardDrone: {'id': serial, 'first': 1.0, 'last': 2.0, 'reports': 3},
        },
        'droneReports': {
          ping: [
            {'ts': 1.0},
          ],
          boardDrone: [
            {'ts': 1.0},
          ],
        },
      }),
    );
    final s = MeshStore.test();
    await s.load();
    expect(s.droneLast.keys, [boardDrone]);
    expect(s.droneReports.keys, [boardDrone]);
  });
}
