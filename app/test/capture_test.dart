// The Recon's all-radio capture lines (rb_capture.cpp), as the Recon printed them.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/capture.dart';
import 'package:ouispy_mesh/data/lookup.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(Lookup.I.load);

  test('PKT lines become packets, newest first; PKTSTAT sets the counts and the file', () {
    final c = Capture();
    expect(c.line('PKT {"r":"w2","ch":1,"rssi":-39,"t":"beacon","da":"FF:FF:FF:FF:FF:FF","sa":"CA:C9:A3:5C:06:B3","bss":"CA:C9:A3:5C:06:B3","ssid":"WLED-AP","len":115}', ts: 1), isTrue);
    expect(c.line('PKT {"r":"ble","ch":37,"rssi":-53,"t":"adv","sa":"D4:2A:E7:E7:2A:D4","ssid":"AM-243Z-BT-9742","len":38}', ts: 2), isTrue);
    expect(c.pkts.length, 2);
    expect(c.pkts.first.radio, 'ble');
    expect(c.pkts.first.name, 'AM-243Z-BT-9742');
    expect(c.pkts.last.type, 'beacon');
    expect(c.pkts.last.ch, 1);
    expect(c.on, isTrue);

    expect(c.line('PKTSTAT {"on":1,"w2":5,"w5":50,"zb":1,"ble":29,"shown":19,"drop":66,"rate":20,"file":"cap-0003.pcapng","fbytes":4096}', ts: 3), isTrue);
    expect(c.perSec['w5'], 50);
    expect(c.total['ble'], 29);
    expect(c.file, 'cap-0003.pcapng');
    expect(c.dropSec, 66);
    expect(c.noCard, isFalse);

    expect(c.line('PKTSTAT {"on":1,"w2":0,"w5":0,"zb":0,"ble":3,"shown":3,"drop":0,"rate":20,"file":"","fbytes":0,"card":0}', ts: 4), isTrue);
    expect(c.noCard, isTrue);
    expect(c.total['ble'], 32);
  });

  test('paused keeps counting but adds no rows; cap off and torn lines', () {
    final c = Capture()..setPaused(true);
    c.line('PKT {"r":"zb","ch":15,"rssi":-70,"t":"data","seq":4,"len":40}');
    expect(c.pkts, isEmpty);
    expect(c.line('PKT {"r":"zb","ch":'), isFalse);
    expect(c.line('OK cap off'), isTrue);
    expect(c.on, isFalse);
    expect(c.line('WD {"t":"ble"}'), isFalse);
  });

  test('PKTSTAT: the capture\'s copy in the board\'s memory, and when it keeps no more', () {
    final c = Capture();
    expect(c.ramBytes, 0);
    expect(c.ramFull, isFalse);
    c.line('PKTSTAT {"on":1,"w2":40,"w5":0,"zb":0,"ble":12,"shown":20,"drop":32,"rate":20,"file":"","fbytes":0,"ram":1572864,"card":0}', ts: 1);
    expect(c.ramBytes, 1572864);
    expect(c.ramFull, isFalse);
    c.line('PKTSTAT {"on":1,"w2":38,"w5":0,"zb":0,"ble":9,"shown":20,"drop":27,"rate":20,"file":"","fbytes":0,"ram":4193792,"ramfull":1,"card":0}', ts: 2);
    expect(c.ramBytes, 4193792);
    expect(c.ramFull, isTrue);
    c.line('PKTSTAT {"on":1,"w2":3,"w5":0,"zb":0,"ble":1,"shown":4,"drop":0,"rate":20,"file":"","fbytes":0,"card":0}', ts: 3);
    expect(c.ramBytes, 0, reason: 'a line with no copy: none');
    expect(c.ramFull, isFalse);
  });

  test('a Bluetooth line\'s advert bytes; one sender\'s packets summed up, its newest advert read out', () {
    final c = Capture();
    const mac = '7F:47:00:1F:67:FF';
    const cdp = '1EFF06000109200228F38D7BA0C2E4F6A8B1C3D5E7F90A1B2C3D4E5F607182';
    c.line('PKT {"r":"ble","ch":37,"rssi":-90,"t":"adv","sa":"$mac","rnd":1,"adv":"$cdp","len":31}', ts: 10);
    c.line('PKT {"r":"ble","ch":37,"rssi":-53,"t":"adv","sa":"D4:2A:E7:E7:2A:D4","ssid":"AM-243Z-BT-9742","len":38}', ts: 11);
    c.line('PKT {"r":"ble","ch":37,"rssi":-83,"t":"adv","sa":"$mac","rnd":1,"adv":"$cdp","len":31}', ts: 12);
    expect(c.pkts.first.adv, cdp);
    expect(c.pkts[1].adv, '', reason: 'a board that sends no bytes');
    expect(CapSeen.of('7f:47:00:1f:67:ff', c.pkts), isNotNull, reason: 'any case');
    final s = CapSeen.of(mac, c.pkts)!;
    expect(s.pkts, hasLength(2));
    expect(s.dom, 'ble');
    expect(s.rssi, -83, reason: 'the newest');
    expect(s.best, -83);
    expect(s.first, 10);
    expect(s.last, 12);
    expect(s.random, isTrue);
    expect(s.kinds, {'adv': 2});
    expect(s.chans, isEmpty, reason: 'the Bluetooth scan does not say the channel');
    expect(s.minLen, 31);
    expect(s.maxLen, 31);
    expect(s.adv!.what, 'Windows desktop');
    expect(s.advPkt!.ts, 12);
    final named = CapSeen.of('D4:2A:E7:E7:2A:D4', c.pkts)!;
    expect(named.adv, isNull);
    expect(named.names, ['AM-243Z-BT-9742']);
    expect(named.random, isFalse);
    expect(CapSeen.of('00:11:22:33:44:55', c.pkts), isNull);
  });

  test('an advert and its scan response, packets of their own: the device read out of both', () {
    final c = Capture();
    const mac = 'C0:11:22:33:44:55';
    String pkt(String t, String adv, {String name = ''}) =>
        'PKT {"r":"ble","ch":37,"rssi":-60,"t":"$t","sa":"$mac","rnd":1,${name.isEmpty ? '' : '"ssid":"$name",'}"adv":"$adv","len":${adv.length ~/ 2}}';
    // flags and the battery service in the advert; the name in the scan response
    c.line(pkt('adv', '02010603030F18'), ts: 1);
    expect(CapSeen.of(mac, c.pkts)!.adv!.names, isEmpty);
    c.line(pkt('scan-rsp', '0709544553544E52', name: 'TESTNR'), ts: 2);
    c.line(pkt('adv', '02010603030F18', name: 'TESTNR'), ts: 3);
    var s = CapSeen.of(mac, c.pkts)!;
    expect(s.adv!.names, ['TESTNR']);
    expect(s.adv!.uuids, ['180F']);
    expect(s.adv!.flags, 6);
    expect(s.advPkt!.ts, 3);
    expect(s.names, ['TESTNR'], reason: 'once, whichever packet had it');
    expect(s.kinds, {'adv': 2, 'scan-rsp': 1});
    expect(s.pkts.first.scanRsp, isFalse);
    // the newest of each is read: a new advert takes the old one's place, the response stays
    c.line(pkt('adv', '02010603030D18', name: 'TESTNR'), ts: 4);
    s = CapSeen.of(mac, c.pkts)!;
    expect(s.adv!.uuids, ['180D']);
    expect(s.adv!.names, ['TESTNR']);
    // a response alone is read out too; an empty packet takes nothing away
    final d = Capture()..line(pkt('scan-rsp', '0709544553544E52', name: 'TESTNR'), ts: 1);
    d.line(pkt('adv', ''), ts: 2);
    expect(CapSeen.of(mac, d.pkts)!.adv!.names, ['TESTNR']);
    expect(CapSeen.of(mac, d.pkts)!.advPkt!.ts, 1);
    // a board before 0.2.332: the response after the advert, in one packet
    final o = Capture()..line(pkt('adv', '02010603030F180709544553544E52', name: 'TESTNR'), ts: 1);
    expect(CapSeen.of(mac, o.pkts)!.adv!.names, ['TESTNR']);
    expect(CapSeen.of(mac, o.pkts)!.adv!.uuids, ['180F']);
  });

  test('a Wi-Fi sender: its own networks, the ones it asks for, whom it talks to, its channels', () {
    final c = Capture();
    const ap = 'CA:C9:A3:5C:06:B3', phone = 'DA:A1:19:5E:22:01';
    c.line('PKT {"r":"w2","ch":1,"rssi":-39,"t":"beacon","da":"FF:FF:FF:FF:FF:FF","sa":"$ap","bss":"$ap","ssid":"WLED-AP","len":115}', ts: 1);
    c.line('PKT {"r":"w5","ch":36,"rssi":-61,"t":"probe-resp","da":"$phone","sa":"$ap","bss":"$ap","ssid":"WLED-AP","len":120}', ts: 2);
    c.line('PKT {"r":"w2","ch":6,"rssi":-70,"t":"probe-req","da":"FF:FF:FF:FF:FF:FF","sa":"$phone","bss":"FF:FF:FF:FF:FF:FF","ssid":"HomeNet","len":80}', ts: 3);
    c.line('PKT {"r":"w2","ch":6,"rssi":-66,"t":"probe-req","da":"FF:FF:FF:FF:FF:FF","sa":"$phone","bss":"FF:FF:FF:FF:FF:FF","len":60}', ts: 4);
    c.line('PKT {"r":"w2","ch":11,"rssi":-64,"t":"probe-req","da":"FF:FF:FF:FF:FF:FF","sa":"$phone","bss":"FF:FF:FF:FF:FF:FF","ssid":"HomeNet","len":80}', ts: 5);
    c.line('PKT {"r":"w2","ch":11,"rssi":-58,"t":"qos-data","da":"$ap","sa":"$phone","bss":"$ap","len":1500}', ts: 6);
    final a = CapSeen.of(ap, c.pkts)!;
    expect(a.dom, 'wifi');
    expect(a.names, ['WLED-AP'], reason: 'its own network, once');
    expect(a.talksTo, {phone: 1}, reason: 'a broadcast or itself is no one');
    expect(a.chans, {1, 36});
    expect(a.bands, {'2.4 GHz', '5 GHz'});
    final p = CapSeen.of(phone, c.pkts)!;
    expect(p.names, isEmpty, reason: 'a network it asks for is not its name');
    expect(p.asks, {'HomeNet': 2, '': 1});
    expect(p.talksTo, {ap: 1});
    expect(p.kinds.keys.first, 'probe-req', reason: 'the most first');
    expect(p.kinds, {'probe-req': 3, 'qos-data': 1});
    expect(p.chans, {6, 11});
    expect(p.minLen, 60);
    expect(p.maxLen, 1500);
    expect(p.rssi, -58);
    expect(p.best, -58);
  });
}
