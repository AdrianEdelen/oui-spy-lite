// The probe database ranked (data/probe_ranks.dart): Most asked for's networks and devices,
// their tie-breaks, what an opened row lists, and the shared search.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/probe_ranks.dart';
import 'package:ouispy_mesh/data/probes.dart';

const a = '00:11:22:33:44:01', b = '00:11:22:33:44:02', c = '00:11:22:33:44:03';
const d = 'DA:00:00:00:00:04'; // randomised
const e = '00:11:22:33:44:05', f = '00:11:22:33:44:06', g = '00:11:22:33:44:08', h = '00:11:22:33:44:07';

/// A database from (MAC, name asked for or '' for any, time) probes.
Probes db(List<(String, String, double)> probes) {
  final p = Probes(persist: false);
  for (final (mac, ssid, ts) in probes) {
    p.add(mac, ssid, -60, ts);
  }
  return p;
}

final probes = [
  (a, 'Alpha', 10.0), (b, 'Alpha', 11.0), (c, 'Alpha', 12.0), // 3 devices
  (a, 'Bravo', 13.0), (a, 'Bravo', 14.0), (a, 'Bravo', 15.0), (b, 'Bravo', 16.0), (b, 'Bravo', 17.0), // 2 devices, 5 times
  (c, 'Charlie', 20.0), (c, 'Charlie', 21.0), (d, 'Charlie', 22.0), // 2 devices, 3 times, last 22
  (d, 'Delta', 30.0), (e, 'Delta', 31.0), (e, 'Delta', 32.0), // 2 devices, 3 times, last 32
  (h, 'Golf', 70.0), (g, 'Golf', 70.0), // 2 devices, 2 times
  (e, 'Echo', 50.0), (a, 'Foxtrot', 50.0), // 1 device, 1 time, at 50 both
  (f, '', 60.0), // asks for any network: no name
];

void main() {
  test('networks: most devices first, then most times asked, then asked last, then by name', () {
    final r = rankNetworks(db(probes).devices.values);
    expect([for (final n in r.list) n.ssid], ['Alpha', 'Bravo', 'Delta', 'Charlie', 'Golf', 'Echo', 'Foxtrot']);
    expect(r.total, 7);
    final bravo = r.list[1];
    expect(bravo.devices, 2);
    expect(bravo.times, 5);
    expect(bravo.last, 17);
    expect(r.list.first.devices, 3);
  });

  test('devices: most networks first, then most probes, then heard last, then by MAC; no name, no place', () {
    final r = rankDevices(db(probes).devices.values);
    // a: 3 names. e, c, b: 2 names and 3 probes each, heard last at 50, 21, 17. d: 2 names, 2 probes.
    // h and g: 1 name, 1 probe, both at 70: by MAC. f asked for no name.
    expect([for (final x in r.list) x.mac], [a, e, c, b, d, h, g]);
    expect(r.total, 7);
    expect(r.list.any((x) => x.mac == f), isFalse);
  });

  test('an opened network lists its askers by times asked, then asked last, then by MAC', () {
    final nets = {for (final n in rankNetworks(db(probes).devices.values).list) n.ssid: n};
    expect([for (final x in askersOf(nets['Bravo']!)) x.mac], [a, b]); // 3 times, 2 times
    expect([for (final x in askersOf(nets['Alpha']!)) x.mac], [c, b, a]); // once each: the latest first
    expect([for (final x in askersOf(nets['Golf']!)) x.mac], [h, g]); // once each, together: by MAC
    expect(askersOf(nets['Charlie']!).first.ssids['Charlie'], 2);
    expect(askersOf(nets['Charlie']!).last.random, isTrue);
  });

  test('an opened device lists its names by times asked, then asked last, then by name', () {
    final p = db([...probes, (h, 'Zulu', 80.0), (h, 'Yankee', 80.0)]);
    expect(namesOf(p.devices[a]!), [('Bravo', 3), ('Foxtrot', 1), ('Alpha', 1)]);
    expect(namesOf(p.devices[e]!), [('Delta', 2), ('Echo', 1)]);
    expect(namesOf(p.devices[h]!), [('Yankee', 1), ('Zulu', 1), ('Golf', 1)]);
    expect(namesOf(p.devices[f]!), isEmpty);
  });

  test('the search: networks by name or an asking MAC, counts still every device', () {
    final devs = db(probes).devices.values;
    // by name, in any case (the search comes in lower case)
    var r = rankNetworks(devs, 'ha');
    expect([for (final n in r.list) n.ssid], ['Alpha', 'Charlie']);
    expect(r.total, 7);
    // by the MAC of a device asking: what that device asks for, counted over everyone
    r = rankNetworks(devs, 'da:00');
    expect([for (final n in r.list) n.ssid], ['Delta', 'Charlie']);
    expect(r.list.first.devices, 2);
    expect(rankNetworks(devs, 'nothing like it').list, isEmpty);
    expect(rankNetworks(devs, '').list.length, 7);
  });

  test('the search: devices as the list under the board shows them, by MAC or a name', () {
    final devs = db(probes).devices.values;
    var r = rankDevices(devs, 'golf');
    expect([for (final x in r.list) x.mac], [h, g]);
    expect(r.total, 7);
    r = rankDevices(devs, '44:05');
    expect([for (final x in r.list) x.mac], [e]);
    // a device with no name is not on the board even when its MAC matches
    expect(rankDevices(devs, '44:06').list, isEmpty);
    for (final x in devs) {
      expect(x.matches('alpha'), x.ssids.containsKey('Alpha'));
    }
  });

  test('every change moves the rev on', () {
    final p = Probes(persist: false);
    final r0 = p.rev;
    p.add(a, 'Alpha', -50, 1);
    expect(p.rev, greaterThan(r0));
    final r1 = p.rev;
    p.clear();
    expect(p.rev, greaterThan(r1));
    expect(rankNetworks(p.devices.values).list, isEmpty);
    expect(rankDevices(p.devices.values).total, 0);
  });

  test('networks sorted: asked for last, asked the most times, or A to Z (each tie as by devices)', () {
    final all = db(probes).devices.values;
    expect([for (final n in rankNetworks(all, '', NetSort.recent).list) n.ssid], ['Golf', 'Echo', 'Foxtrot', 'Delta', 'Charlie', 'Bravo', 'Alpha']);
    expect([for (final n in rankNetworks(all, '', NetSort.asked).list) n.ssid].take(3), ['Bravo', 'Alpha', 'Delta']);
    expect([for (final n in rankNetworks(all, '', NetSort.name).list) n.ssid], ['Alpha', 'Bravo', 'Charlie', 'Delta', 'Echo', 'Foxtrot', 'Golf']);
  });

  test('devices sorted: every device that asked (with all), heard last, strongest, most probes', () {
    final p = Probes(persist: false)
      ..add(a, 'Alpha', -70, 10)
      ..add(a, 'Bravo', -70, 11)
      ..add(b, 'Alpha', -40, 12)
      ..add(c, '', -55, 30)
      ..add(c, '', -55, 31)
      ..add(c, '', -55, 32);
    final all = p.devices.values;
    expect([for (final x in rankDevices(all).list) x.mac], [a, b], reason: 'by name only, by default');
    expect(rankDevices(all, '', DevSort.networks, true).total, 3);
    expect([for (final x in rankDevices(all, '', DevSort.networks, true).list) x.mac], [a, b, c]);
    expect([for (final x in rankDevices(all, '', DevSort.recent, true).list) x.mac], [c, b, a]);
    expect([for (final x in rankDevices(all, '', DevSort.signal, true).list) x.mac], [b, c, a]);
    expect([for (final x in rankDevices(all, '', DevSort.probes, true).list) x.mac], [c, a, b]);
    // by maker: random addresses last, whatever their networks
    final m = Probes(persist: false)
      ..add(d, 'Alpha', -50, 1)
      ..add(d, 'Bravo', -50, 2)
      ..add(a, 'Alpha', -50, 3);
    expect(rankDevices(m.devices.values, '', DevSort.maker, true).list.last.mac, d);
  });

  test("a network's summary: random addresses, bands, makers", () {
    final p = Probes(persist: false)
      ..add(d, 'Alpha', -50, 1, band: ProbeDev.band24)
      ..add(a, 'Alpha', -50, 2, band: ProbeDev.band5)
      ..add(b, 'Alpha', -50, 3);
    final s = NetSummary(rankNetworks(p.devices.values).list.single);
    expect(s.random, 1);
    expect(s.bands, ProbeDev.band24 | ProbeDev.band5);
  });
}
