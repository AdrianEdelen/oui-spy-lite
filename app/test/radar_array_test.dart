// Radar arrays (data/radar_array.dart): each radar's placings turned by its facing into the array's
// frame; one person two radars place at the same time and place one dot, never two of one radar's
// people in one; only placings its lines say now (never the radar's word alone, never a distance);
// the arrays kept, checked, and brought in line with a Recon's (`rarray`), as the firmware's
// radar_array_core.c does them (test/host/radar_array_test.cpp).
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/mesh_sensors.dart';
import 'package:ouispy_mesh/data/radar_array.dart';
import 'package:ouispy_mesh/data/store.dart';

/// A person at array bearing [deg], [m] metres out, as a radar facing [f] places them (its own frame).
(double, double) placedBy(double f, double deg, double m) {
  final b = (deg - f) * math.pi / 180;
  return (m * math.sin(b), m * math.cos(b));
}

ArrayPt seen(int radar, double f, double deg, double m, double at, {double ex = 0, double ey = 0}) {
  final (x, y) = placedBy(f, deg, m);
  final (X, Y) = arrayRotate(f, x + ex, y + ey);
  return ArrayPt(X, Y, radar, at);
}

void main() {
  group('rotation', () {
    test('each side of a four-way mount', () {
      void at(double f, double x, double y, double wx, double wy) {
        final (X, Y) = arrayRotate(f, x, y);
        expect(X, closeTo(wx, 1e-9), reason: 'facing $f x');
        expect(Y, closeTo(wy, 1e-9), reason: 'facing $f y');
      }

      at(0, 0.4, 2, 0.4, 2);
      at(90, 0, 1, 1, 0); // facing right, straight out: the array's right
      at(180, 0, 1, 0, -1); // behind
      at(270, 0, 1, -1, 0); // its left
      at(90, 1, 0, 0, -1); // facing right, to the radar's right: behind the array
    });

    test('every facing keeps the range and turns the bearing by it', () {
      final r = math.Random(7);
      for (var i = 0; i < 5000; i++) {
        final f = r.nextInt(360).toDouble(), x = r.nextDouble() * 12 - 6, y = r.nextDouble() * 6;
        final (X, Y) = arrayRotate(f, x, y);
        expect(math.sqrt(X * X + Y * Y), closeTo(math.sqrt(x * x + y * y), 1e-9));
        if (x * x + y * y < 0.01) continue;
        final b0 = math.atan2(x, y) * 180 / math.pi, b1 = math.atan2(X, Y) * 180 / math.pi;
        expect((b1 - b0 - f + 720 + 180) % 360 - 180, closeTo(0, 1e-6));
      }
    });

    test('a person round the array lands where they are, whichever radar sees them', () {
      for (var f = 0; f < 360; f += 30) {
        for (var b = -60; b <= 60; b += 15) {
          final p = seen(0, f.toDouble(), (f + b).toDouble(), 3, 0);
          final want = (f + b) * math.pi / 180;
          expect(p.x, closeTo(3 * math.sin(want), 1e-9));
          expect(p.y, closeTo(3 * math.cos(want), 1e-9));
        }
      }
    });

    test('spread evenly', () {
      expect(spreadFacings(4), [0, 90, 180, 270]);
      expect(spreadFacings(3), [0, 120, 240]);
      expect(spreadFacings(1), [0]);
      expect(spreadFacings(6), [0, 60, 120, 180, 240, 300]);
    });
  });

  group('merge', () {
    test('one person two radars place: one dot where they are', () {
      final d = arrayMerge([seen(0, 0, 45, 3, 10, ex: 0.08, ey: -0.05), seen(1, 90, 45, 3, 10.08, ex: -0.1, ey: 0.12)]);
      expect(d, hasLength(1));
      expect(d.single.n, 2);
      expect(d.single.radars, {0, 1});
      expect(d.single.range, closeTo(3, 0.2));
      expect(d.single.bearing, closeTo(45, 4));
    });

    test('the same two placings 1.6 s apart: two moments, two dots', () {
      expect(arrayMerge([seen(0, 0, 45, 3, 10), seen(1, 90, 45, 3, 11.6)]), hasLength(2));
    });

    test('one radar\'s two people side by side are two', () {
      expect(arrayMerge([const ArrayPt(0, 2, 0, 0), const ArrayPt(0.3, 2, 0, 0)]), hasLength(2));
    });

    test('two people in the overlap, each placed by both radars: two dots of two, each its nearest pair', () {
      final d = arrayMerge(const [ArrayPt(0, 2, 0, 0), ArrayPt(0.3, 2, 0, 0), ArrayPt(0.32, 2.05, 1, 0.05), ArrayPt(-0.02, 1.97, 1, 0.05)]);
      expect(d, hasLength(2));
      expect(d.every((x) => x.n == 2 && x.radars.length == 2), isTrue);
      expect(d[0].x, closeTo(-0.01, 0.02));
      expect(d[1].x, closeTo(0.31, 0.02));
    });

    test('three radars on one person: one dot of three', () {
      final d = arrayMerge(const [ArrayPt(1, 1, 0, 0), ArrayPt(1.1, 0.95, 1, 0.1), ArrayPt(0.95, 1.1, 2, 0.2)]);
      expect(d, hasLength(1));
      expect(d.single.n, 3);
    });

    test('a chain 0.6 m apart from three radars never runs into one', () {
      expect(arrayMerge(const [ArrayPt(0, 2, 0, 0), ArrayPt(0.6, 2, 1, 0), ArrayPt(1.2, 2, 2, 0)]), hasLength(2));
    });

    test('0.75 m apart: two; a NaN placing alone', () {
      expect(arrayMerge(const [ArrayPt(0, 2, 0, 0), ArrayPt(0.75, 2, 1, 0)]), hasLength(2));
      expect(arrayMerge(const [ArrayPt(double.nan, 2, 0, 0), ArrayPt(0.1, 2, 1, 0)]), hasLength(2));
      expect(arrayMerge(const []), isEmpty);
    });

    test('one person walked round a four-radar mount: one dot all the way; two people: always two', () {
      final r = math.Random(3);
      const face = [0.0, 90.0, 180.0, 270.0];
      double e() => (r.nextInt(50) - 25) / 100 * 0.7;
      for (var b = 0.0; b < 360; b += 0.5) {
        for (var m = 0.8; m <= 5.5; m += 0.7) {
          final pts = <ArrayPt>[
            for (var k = 0; k < 4; k++)
              if (((b - face[k] + 540) % 360 - 180).abs() <= 60) seen(k, face[k], b, m, r.nextInt(500) / 1000, ex: e(), ey: e()),
          ];
          expect(arrayMerge(pts), hasLength(1), reason: 'bearing $b, $m m');
        }
      }
      for (var b = 0.0; b < 360; b += 1) {
        final pts = <ArrayPt>[
          for (final pb in [b, b + 40])
            for (var k = 0; k < 4; k++)
              if (((pb - face[k] + 540) % 360 - 180).abs() <= 60) seen(k, face[k], pb, 3, 0, ex: (r.nextInt(20) - 10) / 100, ey: (r.nextInt(20) - 10) / 100),
        ];
        expect(arrayMerge(pts), hasLength(2), reason: 'bearing $b');
      }
    });
  });

  group('an array now', () {
    const a = RadarArray(name: 'Back porch', radars: [ArrayRadar('6BF500', 0), ArrayRadar('770904', 90), ArrayRadar('6BBC88', 180)]);
    Map<String, MeshSensor> sensors() => {};
    Map<String, dynamic> track(String node, int seq, List<List<double>> tg) => {'node': node, 'seq': seq, 'pres': tg.isEmpty ? 0 : 1, 'n': tg.length, 'tg': tg};

    test('the person the front and right radars both place is one dot; the back one\'s another', () {
      final s = sensors();
      trackIngest(s, track('6BF500', 1, [[0.8, 2.2]]), 100);
      trackIngest(s, track('770904', 1, [[-2.2, 0.82]]), 100.1); // facing 90: the same person
      trackIngest(s, track('6BBC88', 1, [[0.3, 3.1]]), 100.2);
      final o = arrayNow(a, s, 100.5);
      expect(o.heard, 3);
      expect(o.dots, hasLength(2));
      expect(o.dots[0].n, 2);
      expect(o.dots[0].x, closeTo(0.8, 0.02));
      expect(o.dots[0].y, closeTo(2.21, 0.02));
      expect(o.dots[1].x, closeTo(-0.3, 1e-9));
      expect(o.dots[1].y, closeTo(-3.1, 1e-9));
      expect(o.nearest, closeTo(2.35, 0.02));
      expect(o.reach, 6);
    });

    test('the radar\'s word with nobody placed is no one', () {
      final s = sensors();
      // a SENSE line: someone there, a distance, but no placings
      senseIngest(s, {'node': '6BF500', 'seq': 5, 'ev': 0, 'kind': 'radar', 'pres': 1, 'n': 1, 'dist': 1.2}, 100);
      final o = arrayNow(a, s, 100.2);
      expect(o.heard, 1);
      expect(o.dots, isEmpty);
    });

    test('placings no line has said lately are gone, never shown old', () {
      final s = sensors();
      trackIngest(s, track('6BF500', 1, [[0.8, 2.2]]), 100);
      expect(arrayNow(a, s, 101).dots, hasLength(1));
      expect(arrayNow(a, s, 100 + sensePeopleS + 0.1).dots, isEmpty);
      trackIngest(s, track('6BF500', 2, []), 100.5); // they went
      expect(arrayNow(a, s, 100.6).dots, isEmpty);
    });

    test('a radar not heard yet: counted in, nothing from it, its reach the kit\'s', () {
      final o = arrayNow(a, sensors(), 100);
      expect(o.heard, 0);
      expect(o.dots, isEmpty);
      expect(o.nearest, isNull);
      expect(o.reach, 6);
    });

    test('placings from two radars more than a second apart stay two', () {
      final s = sensors();
      trackIngest(s, track('6BF500', 1, [[0.8, 2.2]]), 100);
      trackIngest(s, track('770904', 1, [[-2.2, 0.82]]), 101.5);
      expect(arrayNow(a, s, 101.6).dots, hasLength(2));
    });
  });

  group('kept and sent', () {
    test('an array\'s line and its JSON', () {
      const a = RadarArray(name: 'Back porch', radars: [ArrayRadar('6BF500', 0), ArrayRadar('770904', 120)]);
      expect(a.line, '6BF500:0,770904:120 Back porch');
      expect(RadarArray.fromJson(a.toJson()), a);
      expect(RadarArray.fromJson({'name': 'x', 'r': [['6bf500', 90]]})!.radars.single, const ArrayRadar('6BF500', 90));
    });

    test('what is not an array', () {
      String? e(String name, List<ArrayRadar> r) => arrayError(RadarArray(name: name, radars: r));
      const one = [ArrayRadar('6BF500', 0)];
      expect(e('Porch', one), isNull);
      expect(e('', one), isNotNull);
      expect(e('a' * 24, one), isNotNull);
      expect(e('a' * 23, one), isNull);
      expect(e('say "hi"', one), isNotNull);
      expect(e(r'back\slash', one), isNotNull);
      expect(e('café', one), isNotNull);
      expect(e('Porch', const []), isNotNull);
      expect(e('Porch', const [ArrayRadar('6BF500', 0), ArrayRadar('6BF500', 90)]), isNotNull);
      expect(e('Porch', const [ArrayRadar('6BF500', 360)]), isNotNull);
      expect(e('Porch', const [ArrayRadar('6BF50', 0)]), isNotNull);
      expect(e('Porch', [for (var i = 0; i < 9; i++) ArrayRadar('00000$i', 0)]), isNotNull);
      expect(RadarArray.fromJson({'name': 'x', 'r': [['6BF500', 400]]}), isNull);
      expect(RadarArray.fromJson('nope'), isNull);
    });

    test('the Recon\'s list read', () {
      final l = reconArrays('OK rarray {"arrays":[{"name":"Porch","r":[["6BF500",0],["770904",120]]},{"name":"Shed","r":[["6BBC88",0]]}]}');
      expect(l, hasLength(2));
      expect(l![0].radars[1], const ArrayRadar('770904', 120));
      expect(reconArrays('OK rarray {"arrays":[]}'), isEmpty);
      expect(reconArrays('OK rarray set 0 1'), isNull);
      expect(reconArrays('OK rarray {torn'), isNull);
    });

    test('the lines that bring the Recon in line: a change set, the rest left, the extra taken from the end', () {
      const p = RadarArray(name: 'Porch', radars: [ArrayRadar('6BF500', 0)]);
      const s = RadarArray(name: 'Shed', radars: [ArrayRadar('6BBC88', 0)]);
      const s2 = RadarArray(name: 'Shed', radars: [ArrayRadar('6BBC88', 90)]);
      expect(arraySyncLines([p, s], [p, s]), isEmpty);
      expect(arraySyncLines([], [p, s]), ['rarray set 0 6BF500:0 Porch', 'rarray set 1 6BBC88:0 Shed']);
      expect(arraySyncLines([p, s], [p, s2]), ['rarray set 1 6BBC88:90 Shed']);
      expect(arraySyncLines([p, s, s2], [s]), ['rarray set 0 6BBC88:0 Shed', 'rarray del 2', 'rarray del 1']);
      expect(arraySyncLines([p], []), ['rarray del 0']);
    });

    test('a Recon\'s arrays taken by an app that never made its own; an app\'s own sent to it', () async {
      final st = MeshStore.test(null, false);
      final ra = RadarArrays(store: st);
      final sent = <String>[];
      await ra.linked((l) async {
        sent.add(l);
        return true;
      }, () => false);
      expect(sent, ['rarray']);
      ra.reconLine('OK rarray {"arrays":[{"name":"Porch","r":[["6BF500",0],["770904",90]]}]}');
      expect(ra.all.single.name, 'Porch');
      expect(st.radarArraysMine, isFalse);
      // the user makes their own: the Recon is asked, then brought in line
      ra.put([const RadarArray(name: 'Mount', radars: [ArrayRadar('6BF500', 0), ArrayRadar('770904', 120), ArrayRadar('6BBC88', 240)])]);
      expect(st.radarArraysMine, isTrue);
      await Future<void>.delayed(Duration.zero);
      expect(sent.last, 'rarray');
      ra.reconLine('OK rarray {"arrays":[{"name":"Porch","r":[["6BF500",0],["770904",90]]}]}');
      await Future<void>.delayed(const Duration(milliseconds: 400));
      expect(sent.last, 'rarray set 0 6BF500:0,770904:120,6BBC88:240 Mount');
      // the Recon's list no longer taken over the app's own
      ra.reconLine('OK rarray {"arrays":[]}');
      expect(ra.all.single.name, 'Mount');
    });

    test('arrays made on the Recon\'s own screen: its newer list taken, unless the app changed its own since', () async {
      final st = MeshStore.test(null, false);
      final ra = RadarArrays(store: st);
      final sent = <String>[];
      await ra.linked((l) async {
        sent.add(l);
        return true;
      }, () => false);
      const mount = RadarArray(name: 'Mount', radars: [ArrayRadar('6BF500', 0), ArrayRadar('770904', 120)]);
      ra.put([mount]);
      await Future<void>.delayed(Duration.zero);
      // the first answer since: the app's own sent, the Recon's count kept
      ra.reconLine('OK rarray {"rev":3,"arrays":[]}');
      await Future<void>.delayed(const Duration(milliseconds: 300));
      expect(sent.last, 'rarray set 0 ${mount.line}');
      expect(st.radarArraysRev, 3);
      // the same count again: nothing changed on its screen, the app's kept and sent
      ra.reconLine('OK rarray {"rev":3,"arrays":[]}');
      expect(ra.all.single.name, 'Mount');
      await Future<void>.delayed(const Duration(milliseconds: 300));
      // its count moved on: made on its screen, the newer, taken (the app's own still the app's to change)
      ra.reconLine('OK rarray {"rev":4,"arrays":[{"name":"Shed","r":[["6BBC88",0]]}]}');
      expect(ra.all.single.name, 'Shed');
      expect(st.radarArraysRev, 4);
      expect(st.radarArraysMine, isTrue);
      // deleted on its screen: none here either
      ra.reconLine('OK rarray {"rev":5,"arrays":[]}');
      expect(ra.all, isEmpty);
      // changed here and on its screen before they spoke: the app's, the one changed last, wins
      ra.put([mount]);
      ra.reconLine('OK rarray {"rev":6,"arrays":[{"name":"Shed","r":[["6BBC88",0]]}]}');
      await Future<void>.delayed(const Duration(milliseconds: 300));
      expect(ra.all.single.name, 'Mount');
      expect(sent.last, 'rarray set 0 ${mount.line}');
      // older firmware says no count: as before
      expect(reconArraysRev('OK rarray {"arrays":[]}'), isNull);
    });
  });
}
