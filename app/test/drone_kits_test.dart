// A drone's kit (drone_kits.dart): the parts a person adds (its controller, goggles, dock...), and
// the devices the app suggests with its reasons: heard with the drone's flights and seldom
// otherwise, of the drone's maker, near its pilot. Time alone (a busy street) suggests nothing;
// nothing is ever added without a person.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/drone_kits.dart';
import 'package:ouispy_mesh/data/store.dart';

const drone = '60:60:1F:14:97:AE';

void main() {
  group('suggestions', () {
    // two flights, ten minutes each
    const flights = [(10000.0, 10600.0), (50000.0, 50600.0)];
    final pilot = [(10010.0, 40.0, -74.0), (50010.0, 40.0, -74.0)];

    KitDevice dji(String mac, {int hits = 3}) => KitDevice(mac, hits: hits, vendor: 'SZ DJI TECHNOLOGY CO.,LTD', dom: 'ble');

    test('a DJI device heard with both flights, switched on before take-off, and nowhere else', () {
      const rc = '4C:43:F6:00:00:01';
      final l = kitSuggest(
        sessions: flights,
        sightings: const [KitSighting(rc, 9800, node: 'AAAAAA'), KitSighting(rc, 10300, node: 'AAAAAA'), KitSighting(rc, 49800, node: 'AAAAAA')],
        devices: {rc: dji(rc)},
        maker: 'DJI',
        droneNodes: const {'AAAAAA'},
        pilot: pilot,
      );
      expect(l.map((s) => s.mac), [rc]);
      expect(l.single.why, [
        'a DJI device, like the drone',
        'heard in 2 of its 2 flights',
        'heard almost only around its flights',
        'first heard 3 min before take-off',
        'heard by the node that heard the drone',
      ]);
      expect(l.single.role, isNull, reason: 'nothing it broadcast names what it is: the person picks');
      expect(l.single.score, greaterThan(0.8));
    });

    test('heard at the same time and nothing more (a busy street): not suggested', () {
      const phone = 'A0:00:00:00:00:01';
      final l = kitSuggest(
        sessions: flights,
        sightings: const [KitSighting(phone, 10100)],
        devices: {phone: KitDevice(phone, hits: 400, vendor: 'Apple, Inc.')},
        maker: 'DJI',
        pilot: pilot,
      );
      expect(l, isEmpty);
    });

    test('another maker, but with every flight and never otherwise: suggested, without the maker', () {
      const g = 'B0:00:00:00:00:01';
      final l = kitSuggest(sessions: flights, sightings: const [KitSighting(g, 10030), KitSighting(g, 50030)], devices: {g: KitDevice(g, hits: 2)}, maker: 'DJI');
      expect(l.map((s) => s.mac), [g]);
      expect(l.single.why, ['heard in 2 of its 2 flights', 'heard almost only around its flights', 'first heard as it took off']);
    });

    test('heard once, from right where its pilot was: suggested with the distance', () {
      const g = 'C0:00:00:00:00:01';
      final l = kitSuggest(
        sessions: flights,
        sightings: const [KitSighting(g, 10050, lat: 40.0003, lon: -74.0)],
        devices: {g: KitDevice(g, hits: 1)},
        pilot: pilot,
      );
      expect(l.map((s) => s.mac), [g]);
      expect(l.single.why.last, 'heard within 33 m of its pilot');
    });

    test('no pilot position: where the flight began', () {
      const g = 'C0:00:00:00:00:02';
      final l = kitSuggest(
        sessions: flights,
        sightings: const [KitSighting(g, 10050, lat: 40.0, lon: -74.0003)],
        devices: {g: KitDevice(g, hits: 1)},
        starts: const [(10000.0, 40.0, -74.0)],
      );
      expect(l.single.why.last, 'heard within 26 m of where it took off');
    });

    test('far from the pilot, once, another maker: not suggested', () {
      const g = 'C0:00:00:00:00:03';
      final l = kitSuggest(
        sessions: flights,
        sightings: const [KitSighting(g, 10050, lat: 40.05, lon: -74.0)],
        devices: {g: KitDevice(g, hits: 1)},
        pilot: pilot,
      );
      expect(l, isEmpty);
    });

    test('a DJI device heard only outside its flights: not suggested', () {
      const g = '4C:43:F6:00:00:02';
      final l = kitSuggest(sessions: flights, sightings: const [KitSighting(g, 30000)], devices: {g: dji(g)}, maker: 'DJI');
      expect(l, isEmpty);
    });

    test('a wardriven DJI device placed near the pilot, heard only then', () {
      const g = '4C:43:F6:00:00:03';
      final l = kitSuggest(
        sessions: flights,
        sightings: const [KitSighting(g, 10100), KitSighting(g, 10500)],
        devices: {g: KitDevice(g, hits: 30, first: 10100, last: 10500, vendor: 'SZ DJI TECHNOLOGY CO.,LTD', lat: 40.0001, lon: -74.0, wardriven: true)},
        maker: 'DJI',
        pilot: pilot,
      );
      expect(l.map((s) => s.mac), [g]);
      expect(l.single.why, ['a DJI device, like the drone', 'heard in 1 of its 2 flights', 'the wardrive heard it only around its flights', 'heard within 11 m of its pilot']);
    });

    test('best first, at most the asked number', () {
      final sightings = <KitSighting>[];
      final devices = <String, KitDevice>{};
      for (var i = 0; i < 10; i++) {
        final mac = '4C:43:F6:00:01:${i.toString().padLeft(2, '0')}';
        sightings.add(KitSighting(mac, 10100));
        if (i.isEven) sightings.add(KitSighting(mac, 50100));
        devices[mac] = dji(mac, hits: 2);
      }
      final l = kitSuggest(sessions: flights, sightings: sightings, devices: devices, maker: 'DJI', max: 4);
      expect(l.length, 4);
      expect(l.every((s) => s.why.contains('heard in 2 of its 2 flights')), isTrue, reason: 'the ones heard with both flights first');
    });

    test("a drone's flights from its reports: a pause of 5 min starts the next", () {
      final r = [for (final ts in [100.0, 101.0, 200.0, 600.0, 601.0, 1000.0]) {'ts': ts}];
      expect(droneSessions(r), [(100.0, 200.0), (600.0, 601.0), (1000.0, 1000.0)]);
    });

    test('makers by name', () {
      expect(makerIn('SZ DJI TECHNOLOGY CO.,LTD'), 'DJI');
      expect(makerIn('Autel Robotics USA LLC'), 'Autel');
      expect(makerIn('Autel lntelligent Technology Corp.,Ltd'), '', reason: 'car diagnostics, not drones');
      expect(makerIn('Beijing Autelan Technology Inc.'), '', reason: 'Wi-Fi access points');
      expect(makerIn('PARROT SA'), 'Parrot');
      expect(makerIn('PARROT AUTOMOTIVE SAS'), '', reason: 'car kits (Bluetooth company 0x0043)');
      expect(makerIn('DJI Osmo Technology Co., Ltd.'), 'DJI', reason: 'a DJI device, whatever it is');
      expect(makerIn('Skydio, Inc.'), 'Skydio');
      expect(makerIn('Djibouti Telecom'), '', reason: 'a word, not letters inside one');
      expect(KitDevice('X', names: const ['DJI-RC-PRO']).maker, 'DJI');
    });
  });

  group('what a device is, by its own broadcast (documented signatures only)', () {
    KitRole? role({List<String> names = const [], List<String> ssids = const []}) => kitSignature(KitDevice('X', names: names, ssids: ssids))?.role;
    bool notPart({List<String> names = const [], List<String> ssids = const []}) => kitSignature(KitDevice('X', names: names, ssids: ssids))?.notPart ?? false;

    test('controllers that run a network of their own', () {
      expect(role(ssids: ['Spark-RC-1A2B3C']), KitRole.controller);
      expect(role(ssids: ['PHANTOM3_0a1b2c']), KitRole.controller);
      expect(role(ssids: ['SkyController2-123456']), KitRole.controller);
      expect(kitSignature(KitDevice('X', ssids: const ['SkyController2-123456']))!.why, 'its network "SkyController2-123456" is a Parrot SkyController');
    });

    test('Remote ID modules: DroneBeacon by name or network, ArduRemoteID by its setup network or name', () {
      expect(role(names: ['DroneBeacon_A1B2']), KitRole.ridModule);
      expect(role(ssids: ['DroneBeacon_A1B2']), KitRole.ridModule);
      expect(role(ssids: ['RID_a1b2c3d4e5f6']), KitRole.ridModule);
      expect(role(names: ['ArduRemoteID_7F3A']), KitRole.ridModule);
      expect(role(ssids: ['RID-1581F5BKD229H00D376F']), isNull, reason: "a DJI drone's Remote ID beacon: the drone, not a part");
      expect(role(ssids: ['RID_HOME']), isNull);
    });

    test("a Parrot drone's own Wi-Fi", () {
      for (final n in ['Anafi-123456', 'ANAFI Ai-1234', 'AnafiUSA-X123456', 'BebopDrone-A123', 'Bebop2-B456', 'ardrone2_789']) {
        expect(role(ssids: [n]), KitRole.droneWifi, reason: n);
      }
      expect(role(ssids: ['MyAnafi']), isNull, reason: 'anchored at the start');
    });

    test('a DJI Osmo camera is no part of a kit', () {
      expect(notPart(names: ['Osmo Pocket 3']), isTrue);
      expect(notPart(ssids: ['OSMO_123456']), isTrue);
    });

    test('nothing named from a single source, or from the maker alone', () {
      expect(kitSignature(KitDevice('X', ssids: const ['Spark-1A2B3C'])), isNull, reason: "Kismet alone says a Spark's own network is named so");
      expect(kitSignature(KitDevice('X', ssids: const ['DJI-MINI3-Pro-1A2B'])), isNull);
      expect(kitSignature(KitDevice('X', names: const ['DJI RC 2'], vendor: 'SZ DJI TECHNOLOGY CO.,LTD', cids: const [0x08AA])), isNull, reason: 'what DJI devices advertise is published nowhere');
    });

    test('suggestions: a SkyController named and suggested as one; an Osmo never', () {
      const flights = [(10000.0, 10600.0), (50000.0, 50600.0)];
      const sc = '90:03:B7:00:00:01', osmo = '60:60:1F:00:00:09';
      final l = kitSuggest(
        sessions: flights,
        sightings: const [KitSighting(sc, 10100), KitSighting(osmo, 10100), KitSighting(osmo, 50100)],
        devices: {
          sc: KitDevice(sc, hits: 1, ssids: const ['SkyController2-123456']),
          osmo: KitDevice(osmo, hits: 2, vendor: 'SZ DJI TECHNOLOGY CO.,LTD', names: const ['Osmo Pocket 3']),
        },
        maker: 'DJI',
      );
      expect(l.map((x) => x.mac), [sc]);
      expect(l.single.role, KitRole.controller);
      expect(l.single.why.first, 'its network "SkyController2-123456" is a Parrot SkyController');
    });
  });

  group('the kit in the store', () {
    test('parts with their roles; the drone and its own radios are never parts', () {
      final st = MeshStore.test(null, false);
      st.droneLink(drone, '60:60:1F:14:97:AF', 'wifi', 1);
      st.kitAdd(drone, '4c:43:f6:00:00:01', 'controller');
      st.kitAdd(drone, drone, 'other');
      st.kitAdd(drone, '60:60:1F:14:97:AF', 'other');
      expect(st.kitParts(drone).map((p) => (p['mac'], p['role'])), [('4C:43:F6:00:00:01', 'controller')]);
      expect(st.kitsOf('4C:43:F6:00:00:01'), [(drone, 'controller')]);
      // its role changed in place
      st.kitAdd(drone, '4C:43:F6:00:00:01', 'goggles');
      expect(st.kitParts(drone).single['role'], 'goggles');
      // found by the drone's other address too
      expect(st.kitParts('60:60:1F:14:97:AF').single['mac'], '4C:43:F6:00:00:01');
    });

    test('not part of it: out, and never suggested again until added by hand', () {
      final st = MeshStore.test(null, false);
      st.kitAdd(drone, 'B0:00:00:00:00:01', 'other', by: 'suggested');
      st.kitNo(drone, 'B0:00:00:00:00:01');
      expect(st.kitParts(drone), isEmpty);
      expect(st.kitNos(drone), {'B0:00:00:00:00:01'});
      st.kitAdd(drone, 'B0:00:00:00:00:01', 'dock');
      expect(st.kitNos(drone), isEmpty);
      st.kitRemove(drone, 'B0:00:00:00:00:01');
      expect(st.kitParts(drone), isEmpty);
    });

    test('a drone folded into another (the same aircraft): its kit goes with it', () {
      final st = MeshStore.test(null, false);
      const other = '60:60:1F:14:97:AF';
      st.addDroneReport(drone, 1, {'id': '1581F5BKD229H00D376F', 'idt': 1, 'src': 'ble'});
      st.addDroneReport(other, 2, {'id': '1581F5BKD229H00D376F', 'idt': 1, 'src': 'wifi'});
      st.kitAdd(other, '4C:43:F6:00:00:01', 'controller');
      st.kitNo(other, 'B0:00:00:00:00:01');
      expect(st.foldDronesByID(), [(drone, other)]);
      expect(st.kitParts(drone).single['role'], 'controller');
      expect(st.kitNos(drone), {'B0:00:00:00:00:01'});
      expect(st.kits.keys, [drone]);
    });
  });
}
