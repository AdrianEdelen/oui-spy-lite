// Open Drone ID decoded on the phone or computer itself (data/odid.dart) as the boards decode it,
// and what a DroneScout bridge adds (data/dronescout.dart): its note on each drone it relays, and
// its own ping. Made-up drones.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dronescout.dart';
import 'package:ouispy_mesh/data/odid.dart';

import 'odid_encode.dart';

const serial = '1581F5BKD229H00D376F';

void main() {
  group('a message', () {
    test('Basic ID: the ID, its type, the aircraft', () {
      final d = OdidDrone();
      expect(d.add(basicId(serial, idType: 1, uaType: 2)), isTrue);
      expect(d.line(), {'id': serial, 'idt': 1, 'uat': 2});
      expect(d.add(basicId(serial, idType: 1, uaType: 2)), isFalse, reason: 'the same again is no news');
    });

    test('Location: where, how high, how fast, which way; units and roundings as the boards print them', () {
      final d = OdidDrone()
        ..add(
          location(
            lat: 40.1234567,
            lon: -74.7654321,
            altGeo: 152.5,
            altBaro: 150,
            height: 41,
            speed: 12.5,
            vspeed: -2.5,
            dir: 270,
            status: 2,
            heightRef: 1,
            hAcc: 10,
            vAcc: 4,
            bAcc: 3,
            sAcc: 2,
            ts: 1234.5,
            tsAcc: 1,
          ),
        );
      expect(d.line(), {
        'lat': 40.1234567,
        'lon': -74.7654321,
        'alt': 153, // 152.5 m: whole metres, as the wire carries it
        'altb': 150,
        'hagl': 41,
        'spd': 12.5,
        'vspd': -2.5,
        'hdg': 270.0,
        'st': 2,
        'href': 1,
        'hacc': 10,
        'vacc': 4,
        'bacc': 3,
        'sacc': 2,
        'fts': 1234.5,
        'tsacc': 1,
      });
      // fast: the other multiplier
      d.add(location(lat: 40.1234567, lon: -74.7654321, speed: 80));
      expect(d.speed, closeTo(80.25, 1e-9), reason: 'the nearest step of 0.75 m/s past 63.75');
    });

    test('Location with nothing known: the unknowns as sent, no accuracies, no time', () {
      final l = (OdidDrone()..add(location())).line();
      expect(l['spd'], 255.0);
      expect(l['vspd'], 63.0);
      expect(l['hdg'], 361.0);
      expect(l['alt'], -1000);
      expect(l['hagl'], -1000);
      for (final k in ['hacc', 'vacc', 'bacc', 'sacc', 'fts', 'tsacc']) {
        expect(l.containsKey(k), isFalse, reason: k);
      }
    });

    test('System: the pilot, the area, the class, the time', () {
      final d = OdidDrone()
        ..add(
          system(
            plat: 40.001,
            plon: -74.001,
            palt: 12,
            opLocType: 1,
            cls: 1,
            catEU: 1,
            classEU: 2,
            areaCount: 3,
            areaRadius: 250,
            areaCeil: 120,
            areaFloor: 10,
            at: 1796500000,
          ),
        );
      expect(d.line(), {
        'plat': 40.001,
        'plon': -74.001,
        'palt': 12,
        'ploc': 1,
        'cls': 1,
        'cat': 1,
        'ecls': 2,
        'acnt': 3,
        'arad': 250,
        'aceil': 120,
        'aflr': 10,
        'sts': 1796500000,
      });
      // no EU class, one aircraft, no area, no time: none of those said
      final l = (OdidDrone()..add(system(plat: 40.001, plon: -74.001))).line();
      expect(l.keys.toSet(), {'plat', 'plon', 'palt', 'ploc', 'cls'});
    });

    test('Self ID, Operator ID, Authentication', () {
      final d = OdidDrone();
      expect(d.add(selfId('Survey flight')), isTrue);
      expect(d.add(selfId('Survey flight')), isFalse);
      expect(d.add(selfId('Survey flight 2')), isTrue);
      expect(d.add(operatorId('FIN87astrdge12k8', type: 0)), isTrue);
      d.add(auth(type: 2, page: 0));
      d.add(auth(type: 5, page: 1)); // a later page says no type
      expect(d.line(), {'op': 'FIN87astrdge12k8', 'opt': 0, 'desc': 'Survey flight 2', 'auth': 2});
    });

    test('news: a new fix, height or pilot; the same again none', () {
      final d = OdidDrone();
      expect(d.add(location(lat: 40, lon: -74, altGeo: 100)), isTrue);
      expect(d.add(location(lat: 40, lon: -74, altGeo: 100, speed: 3)), isFalse, reason: 'the same fix, another speed');
      expect(d.add(location(lat: 40, lon: -74, altGeo: 101)), isTrue, reason: 'higher');
      expect(d.add(location(lat: 40.0001, lon: -74, altGeo: 101)), isTrue);
      expect(d.add(system(plat: 40.001, plon: -74.001)), isTrue);
      expect(d.add(system(plat: 40.001, plon: -74.001, at: 1796500000)), isFalse);
      expect(d.add(system(plat: 40.002, plon: -74.001)), isTrue, reason: 'the pilot moved');
    });

    test('two IDs: a serial is the main one, the other beside it, whichever came first', () {
      final a = OdidDrone()
        ..add(basicId('FIN87ASTRDGE12K8', idType: 2))
        ..add(basicId(serial, idType: 1));
      expect((a.id, a.idType, a.id2, a.idType2), (serial, 1, 'FIN87ASTRDGE12K8', 2));
      final b = OdidDrone()
        ..add(basicId(serial, idType: 1))
        ..add(basicId('FIN87ASTRDGE12K8', idType: 2));
      expect((b.id, b.idType, b.id2, b.idType2), (serial, 1, 'FIN87ASTRDGE12K8', 2));
      expect(b.line()['id2'], 'FIN87ASTRDGE12K8');
      expect(b.add(basicId('FIN87ASTRDGE12K8', idType: 2)), isFalse);
    });

    test('a pack: each message in it taken in', () {
      final d = OdidDrone();
      expect(d.add(pack([basicId(serial), location(lat: 40, lon: -74), selfId('Survey')])), isTrue);
      expect((d.id, d.lat, d.desc), (serial, 40.0, 'Survey'));
    });

    test('text fields: to the first NUL, odd bytes a ?, padding gone', () {
      expect(odidText([0x41, 0x42, 0x20, 0x20, 0, 0x43]), 'AB');
      expect(odidText([0x41, 0x07, 0xC3, 0x42]), 'A??B');
      expect(odidSelfIdText(selfId('Hello')), 'Hello');
      expect(odidSelfIdText(basicId(serial)), isNull);
      expect(odidBasicIdText(basicId(serial)), serial);
    });

    test('the advert: app code 0x0D, a counter, then the message; nothing else', () {
      expect(odidInServiceData(serviceData(basicId(serial))), basicId(serial));
      expect(odidInServiceData([0x0E, 0, ...basicId(serial)]), isNull, reason: 'another app code');
      expect(odidInServiceData([0x0D, 0, 1, 2, 3]), isNull, reason: 'too short');
      expect(OdidDrone().add([0x12, 0, 0]), isFalse, reason: 'cut short');
    });
  });

  group('the DroneScout bridge', () {
    test("its note on a drone it relays: how it heard it, how loud, what it is, its checks' errors", () {
      DsNote n(String s) => DsNote.parse(s)!;
      expect((n('DS WIFI B -67 dBm drone').radio, n('DS WIFI B -67 dBm drone').rssi, n('DS WIFI B -67 dBm drone').kind), ('wifi', -67, 'drone'));
      expect((n('DS BT5 -80 dBm addon').radio, n('DS BT5 -80 dBm addon').kind), ('ble5', 'addon'));
      expect(n('DS WIFI B -80 dBm add-on').kind, 'addon', reason: 'as the manual also writes it');
      expect((n('DS WIFI B -71 grounded').rssi, n('DS WIFI B -71 grounded').kind), (-71, 'grounded'));
      final nc = n('non-compl 2 DS WIB -67');
      expect((nc.radio, nc.rssi, nc.errors, nc.kind), ('wifi', -67, 2, ''));
      expect(n('DS WIFI B -101 dBm dron').kind, 'drone', reason: '23 characters cut the last word');
      expect(n('DS WIFI N -60 dBm drone').radio, 'nan');
      expect(n('DS BT4 -60 dBm drone').radio, 'ble');
      expect(n('DS WIFI B -67 dBm drone').errors, isNull);
      for (final s in ['Survey flight', 'DS', 'DSWIFI -67', 'Mapping DS -5 dBm', '']) {
        expect(DsNote.parse(s), isNull, reason: s);
      }
    });

    test('its own Remote ID: the bridge by name, in its ID or its text; titled as the bridge', () {
      expect(dsPing('DroneScout Bridge'), isTrue);
      expect(dsPing('dronescout-bridge'), isTrue);
      expect(dsPing('Drone Scout'), isTrue);
      expect(dsPing('DRONE DroneScout Bridge'), isTrue, reason: 'a Feed row an app from before made of it');
      expect(dsPing('Survey flight'), isFalse);
      expect(dsPing('DRONE $serial'), isFalse);
      expect(dsBridge('DroneScout Bridge', ''), isTrue);
      expect(dsBridge(serial, 'DroneScout Bridge'), isTrue);
      expect(dsBridge(serial, 'Survey flight'), isFalse);
      expect(dsBridgeTitle(), 'DroneScout Bridge');
      expect(dsBridgeTitle('DroneScout Bridge'), 'DroneScout Bridge');
      expect(dsBridgeTitle(' Porch '), 'DroneScout Bridge · Porch', reason: 'its Relay ping label');
    });

    test("the drones it relays from its one address: each under an address made from its ID, as the boards make it", () {
      expect(dsRelayAddr('1581F5FKD229400S'), '02:2B:C1:1B:DC:F1');
      expect(dsRelayAddr('1581F5FKD229400T'), '02:2A:C1:1A:49:E5');
      expect(dsRelayAddr('ZZZZA0000000010'), '02:B8:D3:27:75:85');
      expect(dsRelayAddr('1581F5FKD229400T  '), dsRelayAddr('1581F5FKD229400T'), reason: 'its padding aside');
    });

    test('the Basic ID a message or a pack carries: a serial before another ID type', () {
      expect(odidBasicIdIn(basicId(serial)), serial);
      expect(odidBasicIdIn(location(lat: 40, lon: -74)), isNull);
      expect(odidBasicIdIn(basicId('')), isNull);
      expect(odidBasicIdIn(pack([basicId('FIN87ASTRDGE12K8', idType: 2), location(lat: 40, lon: -74), basicId(serial)])), serial);
      expect(odidBasicIdIn(pack([basicId('FIN87ASTRDGE12K8', idType: 2), location(lat: 40, lon: -74)])), 'FIN87ASTRDGE12K8');
      expect(odidBasicIdIn(pack([location(lat: 40, lon: -74)])), isNull);
    });
  });
}
