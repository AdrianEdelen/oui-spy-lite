import 'dart:typed_data';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/pluto_air.dart';

void main() {
  Uint8List packet(String hex) => Uint8List.fromList([
    for (int i = 0; i < hex.length; i += 2)
      int.parse(hex.substring(i, i + 2), radix: 16),
  ]);
  test('ADS-B category and emergency status follow received bits', () {
    final a = AirTraffic();
    final frame = packet('8D4840D6202CC371C32CE0576098');
    frame[4] = 4 * 8 + 7;
    a.ingest(frame, 1);
    final p = a.contacts.values.single;
    expect(p.category, 'Helicopter');
    frame[4] = 28 * 8 + 1;
    frame[5] = 5 << 5;
    a.ingest(frame, 2);
    expect(p.emergency, contains('Unlawful interference'));
    frame[5] = 0;
    a.ingest(frame, 3);
    expect(p.emergency, isEmpty);
  });
  test(
    'DF17 identification, barometric altitude, global CPR pair and velocity',
    () {
      final a = AirTraffic();
      a.ingest(packet('8D4840D6202CC371C32CE0576098'), 0);
      expect(a.contacts['4840D6']!.callsign, 'KLM1023');
      a.ingest(packet('8D40621D58C386435CC412692AD6'), 100);
      a.ingest(packet('8D40621D58C382D690C8AC2863A7'), 500);
      final c = a.contacts['40621D']!;
      expect(c.altitude, 38000);
      expect(c.latitude, closeTo(52.2572, .0001));
      expect(c.longitude, closeTo(3.91937, .0001));
      a.ingest(packet('8D485020994409940838175B284F'), 600);
      expect(a.contacts['485020']!.speed, 159);
      expect(a.contacts['485020']!.track, 183);
      expect(a.contacts['485020']!.vertical, -832);
      a.ingest(Uint8List(0), 61000);
      expect(a.contacts, isEmpty);
    },
  );
}
