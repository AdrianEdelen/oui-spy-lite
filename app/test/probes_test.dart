// Probe requests into the probe database, from both of the Recon's sources and an OUI SPY's own
// radio (PROBE lines); the bands they were heard on, kept with the rest; and what the phone can
// say of a device from its MAC (its maker, offline) and its networks (the other MACs asking for
// exactly the same ones). Every
// device is kept, however many, and saved as a full save plus a log of what changed.
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/probe_intel.dart';
import 'package:ouispy_mesh/data/probes.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(Lookup.I.load);

  test('C5 survey probes and capture probe-reqs both land, names counted per device', () {
    final p = Probes(persist: false);
    expect(p.line('C5DEV {"t":"wifi","mac":"54:67:e6:7f:c4:68","rssi":-65,"ch":2,"band":"2g","kind":"probe"}', ts: 10), isTrue);
    expect(p.line('C5DEV {"t":"wifi","mac":"54:67:e6:7f:c4:68","rssi":-60,"ch":6,"band":"2g","kind":"probe","ssid":"HomeNet"}', ts: 20), isTrue);
    expect(p.line('PKT {"r":"w2","ch":1,"rssi":-70,"t":"probe-req","da":"FF:FF:FF:FF:FF:FF","sa":"54:67:E6:7F:C4:68","ssid":"HomeNet","len":80}', ts: 30), isTrue);
    expect(p.line('PKT {"r":"w5","ch":36,"rssi":-50,"t":"probe-req","sa":"DA:11:22:33:44:55","ssid":"Starbucks WiFi","len":90}', ts: 40), isTrue);

    final d = p.devices['54:67:E6:7F:C4:68']!;
    expect(d.count, 3);
    expect(d.ssids['HomeNet'], 2);
    expect(d.rssi, -60);
    expect(d.first, 10);
    expect(d.last, 30);
    expect(d.random, isFalse);
    expect(p.devices['DA:11:22:33:44:55']!.random, isTrue);
    expect(p.ssidDevices(), {'HomeNet': 1, 'Starbucks WiFi': 1});
  });

  test('an OUI SPY\'s own probes (PROBE lines, no capture running) land like the rest, with their band', () {
    final p = Probes(persist: false);
    expect(p.line('PROBE {"mac":"54:67:e6:7f:c4:68","rssi":-61,"ch":6,"band":"2g","ssid":"HomeNet"}', ts: 10), isTrue);
    expect(p.line('PROBE {"mac":"54:67:E6:7F:C4:68","rssi":-55,"ch":1,"band":"2g","ssid":"Starbucks WiFi"}', ts: 11), isTrue);
    expect(p.line('PROBE {"mac":"DA:11:22:33:44:55","rssi":-70,"ch":11,"band":"2g"}', ts: 12), isTrue, reason: 'a wildcard probe: no network');
    expect(p.line('PROBE {"mac":"bad","rssi":-70,"ch":11,"band":"2g"}', ts: 13), isFalse);
    expect(p.line('PROBE {"mac":"54:67:E6', ts: 14), isFalse, reason: 'a torn line');
    final d = p.devices['54:67:E6:7F:C4:68']!;
    expect(d.count, 2);
    expect(d.ssids.keys, unorderedEquals(['HomeNet', 'Starbucks WiFi']));
    expect(d.rssi, -55);
    expect(d.bands, ProbeDev.band24);
    expect(p.devices['DA:11:22:33:44:55']!.ssids, isEmpty);
    expect(p.ssidDevices(), {'HomeNet': 1, 'Starbucks WiFi': 1});
  });

  test('other lines are not probes', () {
    final p = Probes(persist: false);
    expect(p.line('C5DEV {"t":"wifi","mac":"54:67:e6:7f:c4:68","rssi":-65,"ch":2,"band":"2g","kind":"beacon"}'), isFalse);
    expect(p.line('PKT {"r":"w2","t":"beacon","sa":"CA:C9:A3:5C:06:B3","ssid":"probe-req"}'), isFalse);
    expect(p.line('WD {"t":"wifi"}'), isFalse);
    expect(p.devices, isEmpty);
  });

  test('the bands a device was heard asking on: the line says, or its channel does; kept with the rest', () {
    final p = Probes(persist: false);
    p.line('C5DEV {"t":"wifi","mac":"54:67:e6:7f:c4:68","rssi":-65,"ch":6,"band":"2g","kind":"probe","ssid":"HomeNet"}', ts: 1);
    expect(p.devices['54:67:E6:7F:C4:68']!.bands, ProbeDev.band24);
    p.line('PKT {"r":"w5","ch":36,"rssi":-50,"t":"probe-req","sa":"54:67:E6:7F:C4:68","ssid":"HomeNet"}', ts: 2);
    final d = p.devices['54:67:E6:7F:C4:68']!;
    expect(d.bands, ProbeDev.band24 | ProbeDev.band5);
    expect(bandsOf(d), '2.4 + 5 GHz');
    p.line('PKT {"ch":149,"rssi":-50,"t":"probe-req","sa":"DA:11:22:33:44:55","ssid":"X"}', ts: 3);
    expect(bandsOf(p.devices['DA:11:22:33:44:55']!), '5 GHz', reason: 'no band, its channel says');
    final back = ProbeDev.fromJson(d.toJson());
    expect(back.bands, d.bands);
    expect(ProbeDev.fromJson({'mac': 'AA:BB:CC:DD:EE:FF'}).bands, 0, reason: 'a saved device from before has none');
  });

  test('a maker from the MAC, offline: a registered prefix, a random address, or none', () {
    expect(makerOf('F0:18:98:3C:11:A2').toLowerCase(), contains('apple'));
    expect(makerOf('DA:11:22:33:44:55'), 'Random address, maker hidden');
    expect(shortMaker('Apple, Inc.'), 'Apple');
    expect(shortMaker('Samsung Electronics Co.,Ltd'), 'Samsung Electronics');
    expect(shortMaker('Raspberry Pi Trading Ltd'), 'Raspberry Pi Trading');
    expect(shortMaker('Intel Corporate'), 'Intel Corporate', reason: 'only a legal form goes');
    // the search finds a device by its maker
    final p = Probes(persist: false)..add('F0:18:98:3C:11:A2', 'HomeNet', -50, 1);
    expect(p.devices.values.single.matches('apple'), isTrue);
  });

  test('the same networks as other MACs: exactly the same two or more, whatever the order', () {
    final p = Probes(persist: false)
      ..add('DA:00:00:00:00:01', 'HomeNet', -50, 1)
      ..add('DA:00:00:00:00:01', 'Office', -50, 2)
      ..add('DA:00:00:00:00:02', 'Office', -50, 3)
      ..add('DA:00:00:00:00:02', 'HomeNet', -50, 4)
      ..add('DA:00:00:00:00:03', 'HomeNet', -50, 5) // one of them only
      ..add('DA:00:00:00:00:04', 'HomeNet', -50, 6)
      ..add('DA:00:00:00:00:04', 'Office', -50, 7)
      ..add('DA:00:00:00:00:04', 'Cafe', -50, 8); // one more
    final tw = ProbeTwins.of(p);
    expect(tw.count(p.devices['DA:00:00:00:00:01']!), 1);
    expect(tw.count(p.devices['DA:00:00:00:00:02']!), 1);
    expect(tw.count(p.devices['DA:00:00:00:00:03']!), 0, reason: 'a single network links nothing');
    expect(tw.count(p.devices['DA:00:00:00:00:04']!), 0);
    p.add('DA:00:00:00:00:03', 'Office', -50, 9);
    expect(ProbeTwins.of(p).count(p.devices['DA:00:00:00:00:01']!), 2, reason: 'worked out again when the database moves on');
  });

  String mac(int i) => '02:00:00:${[i >> 16 & 255, i >> 8 & 255, i & 255].map((b) => b.toRadixString(16).padLeft(2, '0')).join(':')}'.toUpperCase();

  test('no cap: every device is kept, however many, and the counts keep up', () {
    final p = Probes(persist: false);
    for (var i = 0; i < 25000; i++) {
      p.add(mac(i), i % 10 == 0 ? 'Net${i % 7}' : '', -70, i.toDouble());
    }
    expect(p.devices, hasLength(25000));
    expect(p.named, 2500);
    expect(p.networks, 7);
    expect(p.ssidDevices().values.fold<int>(0, (a, b) => a + b), 2500);
    p.add(mac(0), 'Net0', -60, 30000); // asked again: no new device, no new network
    p.add(mac(0), 'Cafe', -60, 30001); // a new name for a named device
    expect(p.named, 2500);
    expect(p.networks, 8);
    p.clear();
    expect([p.devices.length, p.named, p.networks], [0, 0, 0]);
  });

  test('saved as a full save, then only what changed in the log; read back whole, whatever was cut short', () async {
    final dir = await Directory.systemTemp.createTemp('probes');
    addTearDown(() => dir.delete(recursive: true));
    final full = File('${dir.path}/probes.json'), log = File('${dir.path}/probes.log');
    final p = Probes(dir: dir)
      ..add('54:67:E6:7F:C4:68', 'HomeNet', -60, 10, band: ProbeDev.band24)
      ..add('DA:11:22:33:44:55', '', -70, 11);
    await p.flush();
    expect(full.existsSync(), isTrue, reason: 'the first save is a full one');
    expect(log.existsSync(), isFalse);

    p.add('54:67:E6:7F:C4:68', 'Office', -55, 20);
    await p.flush();
    expect(log.readAsLinesSync(), hasLength(1), reason: 'only the device that changed');
    final before = full.readAsStringSync();
    await p.flush();
    expect(full.readAsStringSync(), before, reason: 'nothing changed, nothing written');
    expect(log.readAsLinesSync(), hasLength(1));

    // a line older than what is saved (fewer probes), then one cut short by a stop mid-save
    log.writeAsStringSync('${jsonEncode((ProbeDev('54:67:E6:7F:C4:68')..count = 1).toJson())}\n{"mac":"AA:BB', mode: FileMode.append);
    final q = Probes(dir: dir);
    await q.load();
    final d = q.devices['54:67:E6:7F:C4:68']!;
    expect(d.count, 2);
    expect(d.ssids, {'HomeNet': 1, 'Office': 1});
    expect(d.ssidLast, {'HomeNet': 10, 'Office': 20});
    expect(d.bands, ProbeDev.band24);
    expect(q.devices, hasLength(2));
    expect([q.named, q.networks], [1, 2]);
    final quiet = q.devices['DA:11:22:33:44:55']!;
    expect(quiet.ssids, isEmpty);
    expect(quiet.toJson().containsKey('ssids'), isFalse, reason: 'a device that never named a network saves no empty lists');
  });

  test('the log goes into the full save once it outgrows it; a clear empties both', () async {
    final dir = await Directory.systemTemp.createTemp('probes');
    addTearDown(() => dir.delete(recursive: true));
    final floor = Probes.logFloor;
    Probes.logFloor = 0;
    addTearDown(() => Probes.logFloor = floor);
    final log = File('${dir.path}/probes.log');
    final p = Probes(dir: dir);
    for (var i = 0; i < 50; i++) {
      p.add(mac(i), '', -60, i.toDouble());
    }
    await p.flush(); // the full save
    for (var i = 0; i < 50; i++) {
      p.add(mac(i), 'a network with a long name $i', -60, 100.0 + i);
    }
    await p.flush(); // the log, longer than the full save
    expect(log.readAsLinesSync(), hasLength(50));
    p.add(mac(0), '', -60, 200);
    await p.flush(); // everything again, and the log starts over
    expect(log.existsSync(), isFalse);

    final q = Probes(dir: dir);
    await q.load();
    expect(q.devices, hasLength(50));
    expect(q.devices[mac(0)]!.count, 3);
    expect(q.devices[mac(49)]!.ssids, {'a network with a long name 49': 1});
    expect([q.named, q.networks], [50, 50]);

    p.clear();
    await p.flush();
    expect(log.existsSync(), isFalse);
    final r = Probes(dir: dir);
    await r.load();
    expect(r.devices, isEmpty, reason: 'cleared on the phone too');
  });
}
