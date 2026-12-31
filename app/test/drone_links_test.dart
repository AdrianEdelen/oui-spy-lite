// One drone heard on several radios: its Bluetooth Remote ID, its Wi-Fi beacon, a Wi-Fi network
// named RID-(serial) (the Recon's C5). Reports with the same ID under another address are one
// drone, kept under the address heard first, its page listing the other addresses (drone_links.dart,
// local_mesh.dart droneHomeFor). Matched only by an ID that names one aircraft: never a CAA
// registration, never a made-up number.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/drone_links.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/rid_facts.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;

const self = '49709C';
const ble = '60:60:1F:14:97:AE', wifi = '60:60:1F:14:97:AF', ssidAp = '60:60:1F:14:97:B0';
const serial = '1581F5BKD229H00D376F';

/// A RID line as the Recon prints it (rb_detlog.cpp).
String rid(String mac, String src, {String id = serial, int idt = 1, double? lat, double? plat, String node = self}) =>
    'RID {"mac":"${mac.toLowerCase()}","node":"$node","rssi":-70,"src":"$src"'
    '${id.isEmpty ? '' : ',"id":"$id","idt":$idt'},"uat":2'
    '${lat == null ? '' : ',"lat":${lat.toStringAsFixed(7)},"lon":-74.0000000,"alt":120,"hagl":40,"spd":5.00,"hdg":90.0,"st":2'}'
    '${plat == null ? '' : ',"plat":${plat.toStringAsFixed(7)},"plon":-74.0010000'}}';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});

  group('the rule', () {
    test('a CTA-2063-A serial, a UTM UUID or a session ID names one aircraft; a CAA registration never', () {
      expect(idNamesOne(serial, 1), isTrue);
      expect(idNamesOne(serial, null), isTrue, reason: 'no type said, a serial by its form');
      expect(idNamesOne('1581F5FKD229400Z', 1), isFalse, reason: "its length character says 15, it has 11");
      expect(idNamesOne('0000000000', 1), isFalse, reason: 'a made-up number every unit sends');
      expect(idNamesOne('FA3XXXXXXX', 2), isFalse, reason: "a CAA registration is the operator's");
      expect(idNamesOne('3f2504e0-4f89', 3), isTrue);
      expect(idNamesOne('S3SS10N', 4), isTrue);
      expect(idNamesOne('', 1), isFalse);
      expect(sameAircraft(serial, 1, '$serial  ', 1), isTrue, reason: 'a field padded with spaces');
      expect(sameAircraft(serial, 1, '1581F5BKD229H00D3770', 1), isFalse);
      expect(sameAircraft('FA3XXXXXXX', 2, 'FA3XXXXXXX', 2), isFalse);
    });

    test('two tracks of one drone: in time order, the same fix from both radios once', () {
      final a = [
        [1.0, 40.0, -74.0],
        [3.0, 40.1, -74.0],
      ];
      final b = [
        [2.0, 40.05, -74.0],
        [3.1, 40.1, -74.0], // the fix the other radio sent at 3.0
        [4.0, 40.2, -74.0],
      ];
      expect([for (final p in mergeTracks(a, b)) p[0]], [1.0, 2.0, 3.0, 4.0]);
    });
  });

  group('the app', () {
    late Model m;
    late FakeLink link;
    late LocalMesh mesh;
    late MeshStore store;
    var t = 1800000000.0;

    Future<void> feed(String l, {double after = 1}) async {
      t += after;
      link.feed(l);
      await Future<void>.delayed(Duration.zero);
    }

    Future<void> boot() async {
      m = Model();
      link = FakeLink();
      mesh = LocalMesh(m, link, store: store);
      await mesh.start();
      mesh.selfId = self;
    }

    setUp(() async {
      store = MeshStore.test(null, false);
      t += 100000;
      localMeshNow = () => t;
      await boot();
    });
    tearDown(() async {
      localMeshNow = null;
      await mesh.stop();
    });

    test('a RID-(serial) network under another address is the same drone', () async {
      await feed(rid(ble, 'ble', lat: 40.0, plat: 40.001));
      await feed(rid(ssidAp, 'wifi')); // the C5's network named RID-<serial>: the serial alone
      expect(m.drones.keys, [ble]);
      final d = m.drones[ble]!;
      expect(d.links, [(ssidAp, 'wifi')]);
      expect(d.src, 'ble', reason: 'the drone keeps the radio its own address is heard on');
      expect(d.lat, 40.0, reason: 'its position stays: the network has none');
      expect(m.droneOf(ssidAp), same(d));
      expect(droneFacts(d, m).where((f) => f.$1 == 'Also as').map((f) => f.$2), ['$ssidAp  Wi-Fi beacon']);
      expect(store.droneReports.keys, [ble], reason: "its reports are the drone's");
      expect(m.dets.map((x) => x.mac).toSet(), {ble, ssidAp}, reason: 'the Feed has each address heard');
    });

    test('a report from a linked address, with or without its ID, lands on the drone', () async {
      await feed(rid(ble, 'ble', lat: 40.0));
      await feed(rid(wifi, 'wifi', lat: 40.0002));
      expect(m.drones.keys, [ble]);
      await feed(rid(wifi, 'wifi', id: '', lat: 40.0004));
      expect(m.drones.keys, [ble]);
      final d = m.drones[ble]!;
      expect(d.lat, closeTo(40.0004, 1e-9));
      expect(d.track.length, 3, reason: 'one path from both radios');
      expect(d.reports, 3);
    });

    test('an address heard before its ID folds in: its track, the first place it was heard from', () async {
      for (var i = 0; i < 3; i++) {
        await feed(rid(wifi, 'wifi', id: '', lat: 41.0 + i * 0.0002));
      }
      await feed(rid(ble, 'ble', lat: 41.0006, plat: 41.001));
      expect(m.drones.keys.toSet(), {wifi, ble}, reason: 'no ID on the Wi-Fi yet: two');
      await feed(rid(wifi, 'wifi', lat: 41.0008));
      expect(m.drones.keys, [wifi], reason: 'one drone, under the address heard first');
      final d = m.drones[wifi]!;
      expect(d.links, [(ble, 'ble')]);
      expect(d.serial, serial);
      expect(d.hasPilot, isTrue, reason: "the pilot only Bluetooth sent");
      expect([for (final p in d.track) p[0]], [41.0, 41.0002, 41.0004, 41.0006, 41.0008]);
      expect(store.droneReports.keys, [wifi]);
      expect(store.droneLast.keys, [wifi]);
      expect(store.droneHome(ble), wifi);
      final f = await mesh.flights(ble);
      expect(f.single.reports, 5, reason: "a page opened on the Bluetooth address shows the drone's flights");
      expect(m.droneOf(ble)?.mac, wifi);
      expect(m.dets.where((x) => x.mac == ble).map((x) => x.dom).toSet(), {'ble'}, reason: 'the Feed row of the Bluetooth address is Bluetooth');
    });

    test("a drone from the phone's log keeps its own radio when an address heard live today folds into it", () async {
      await mesh.stop();
      store = MeshStore.test(null, false);
      store.addDroneReport(ble, t - 5000, {'id': serial, 'idt': 1, 'src': 'ble', 'lat': 42.0, 'lon': -74.0});
      await boot();
      await feed(rid(wifi, 'wifi', id: '', lat: 42.001)); // today: its Wi-Fi, no ID yet
      await feed(rid(wifi, 'wifi', lat: 42.0012));
      expect(m.drones.keys, [ble], reason: 'heard first (yesterday) on Bluetooth');
      expect(m.drones[ble]!.src, 'ble');
      expect(m.drones[ble]!.links, [(wifi, 'wifi')]);
      expect(m.drones[ble]!.lat, closeTo(42.0012, 1e-9));
    });

    test('two serials stay two drones; one CAA registration on two addresses stays two', () async {
      await feed(rid(ble, 'ble', lat: 40.0));
      await feed(rid(wifi, 'wifi', id: '1581F5BKD229H00D3770', lat: 40.1));
      expect(m.drones.keys.toSet(), {ble, wifi});
      await feed(rid('AA:00:00:00:00:01', 'ble', id: 'FA3XXXXXXX', idt: 2));
      await feed(rid('AA:00:00:00:00:02', 'ble', id: 'FA3XXXXXXX', idt: 2));
      expect(m.drones.length, 4);
      expect(store.droneLinks, isEmpty);
    });

    test("the drone's name, tag and notes stay with it; a rename on a linked address is the drone's", () async {
      await feed(rid(ble, 'ble', lat: 40.0));
      await mesh.droneMeta(ble, {'alias': 'Porch quad'});
      await feed(rid(wifi, 'wifi'));
      await mesh.droneMeta(wifi, {'notes': 'flies at dusk'});
      final d = m.drones[ble]!;
      expect(d.alias, 'Porch quad');
      expect(store.droneMeta.keys, [ble]);
      expect(store.droneMeta[ble]!['notes'], 'flies at dusk');
    });

    test('the drone log from before: one aircraft kept apart is folded on start', () async {
      await mesh.stop();
      store = MeshStore.test(null, false);
      store.addDroneReport(ble, t - 50, {'id': serial, 'idt': 1, 'src': 'ble', 'lat': 42.0, 'lon': -74.0});
      store.addDroneReport(wifi, t - 40, {'id': serial, 'src': 'wifi'});
      store.addDroneReport(ble, t - 30, {'id': serial, 'idt': 1, 'src': 'ble', 'lat': 42.0002, 'lon': -74.0});
      store.droneMeta[wifi] = {'alias': 'Wi-Fi name'};
      await boot();
      await mesh.fetchDroneWindow();
      expect(m.drones.keys, [ble]);
      expect(store.droneLinksOf(ble), [(wifi, 'wifi')]);
      expect(store.droneReports[ble]!.length, 3);
      expect(store.droneMeta[ble]!['alias'], 'Wi-Fi name', reason: 'the name given to either is kept');
      expect(m.drones[ble]!.links, [(wifi, 'wifi')]);
    });
  });

  group('the model', () {
    test("a drone found to be another on another radio: one entry, the other's address found too", () {
      final m = Model();
      m.ingestDrone({'mac': ble, 'id': serial, 'last': 1.0}, notify: false);
      m.ingestDrone({'mac': wifi, 'id': serial, 'last': 2.0}, notify: false);
      m.droneGone(wifi, ble);
      expect(m.drones.keys, [ble]);
      expect(m.droneOf(wifi)?.mac, ble);
      // a report under the linked address (the dashboard's feed) is the drone's
      m.ingestDrone({'mac': wifi, 'rssi': -40, 'src': 'wifi', 'last': 3.0}, notify: false);
      expect(m.drones.keys, [ble]);
      expect(m.drones[ble]!.rssi, -40);
      expect(m.drones[ble]!.isAt(wifi), isFalse, reason: 'links come from the store: none given here');
    });
  });
}
