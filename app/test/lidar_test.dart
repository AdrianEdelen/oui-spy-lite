// The LD06 / LD19 parser and the detector (lib/data/lidar.dart), from recorded bytes.
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/lidar.dart';
import 'package:ouispy_mesh/views/lidar_view.dart' show ringStep;

List<int> hex(String s) => [for (var i = 0; i < s.length; i += 2) int.parse(s.substring(i, i + 2), radix: 16)];

// the sample packet in LDROBOT's LD06 development manual
final sample = hex('542C6808AB7EE000E4DC00E2D900E5D500E3D300E4D000E9CD00E4CA00E2C700E9C500E5C200E5C000E5BE823A1A50');

// 40 packets recorded from the user's LDROBOT unit (CP2102 adapter, 230400 baud), as they came
final recorded = hex(
    '542cfc0d53161006f20c06f10806f00406f00106f0fe05f1fb05f3f805f4f505f5f105f5ed05f7e905fa5f19fd3e6d542cfc0daa19e605fde405ffe905fffd05ff3806ff3906ff3b06ff4206ff4406ff4b06ffc705e9c505baba1cff3e1a'
    '542cfc0dfe1cc30592ec0377ed03bef403b9fc03915b06ce6006f86706facf032186036c6d03b25903d55220013f8c542cfc0d9a204903dc3d03d83303da2803d61e03d81503d70903b2f902abed02c5e502d6db02a5cf02a8b123043f70'
    '542cfc0df923c602b6be02c2b702c2b002c5aa02c9a502c8a002cb9e02c49b02c09802b89602b29502961e27063f28542cfc0d662794028993028c91028a8f028c8c028d89028e8302907a02926e02946302995c029c5a02a2672a093f7d'
    '542cfc0daf2a5602a55402a85402a85602a36102a66d029274028f75028d7802897a02887b02857c0283bf2d0b3f46542cfc0d0a2e7b02817a02807402826a028458028e4e02a24d02b04d02af5002ad5302a75702a05f029729310d3f2d'
    '542cfc0d703166028d7302838a02786006606906af7406ac8006b08906b28e06b48f06b69006b79106b68434103f08542cfc0dcb349106b59106b59006b58e06b58c06b58906b68606b67e06b77806b67106b56906b36006b3db37123fef'
    '542cfc0d23385806b44f06b54606b53d06b63306b12606ad1706a40406a8c0059cbf05b1bd05c0be05b8333b153f3d542cfc0db03bc105a5cb0571d7054de3052176002375003c74006074007c75007975005a76003d78002ac43e173f6e'
    '542cfc0d083f80001ae3054fe30589a30023a4003da60055a6005fa40066a3006ea20075a1007ca000853142193f93542cfc0d79429f008c9e00929d009897009c8b008a77004c70004f6f00636d00856d009b6f009377008889451c3fea'
    '542cfc0dcd458900bb9300e79400f39700f99b00e89b00949200528a002f9d015e9c01969a019b9b013ec7481e3fe8542cfc0d1249da065ce306b9d8067be9066cab0162ab012707041f06041efc0320ec0320dc0320230214264c213fdc'
    '542cfc0d6e4c23023d19023a3c013f3b016239016b33016e3101732a01762401822401a82a017b2c0173934f233ffc542cfc0dd74f2f017033016c3a01683b016335013c0b03300303850403c206035b8f012a79014167015aeb52253f55'
    '542cfc0d1d5360018769018f7601507d01548301559001509c015d9d01709d01849c01889e018da201923056283f68542cfc0d7f563503be3303df2c03c0ef01bfe60198e40192e30191e50193ef0190f901a00502b015029d44592a3fe5'
    '542cfc0d8f5920029c28029f3002a5f502cff702ecce02e4820299ed02b0f602e5fc02f2fd02f30403d29f5c2d3f3b542cfc0dea5c28014628016328016727016c26017123017a2101831f018a20019123018026017a2701ba09602f3ffa'
    '542cfc0d4d602601df2601ec2901f22c01f52f01f63101f53201f03201e83001dd2e01cd2e01be2f01b06463313f22542cfc0dab633001a332019733018c34018535017e36017837017438017038016b3901653b01603d0156ad66343f77'
    '542cfc0df86641014b45014048013c4b01384c01374e01375001385201375501355801325b012f5f012d0c6a363f39542cfc0d536a6201296401296701276a01246c01256a011e69012173012074011b71011b69011c72022a596d393ffc'
    '542cfc0da06d7a01617901216a0112150211e70119a50128c9012ab4012df8012eef0124f00120f2011ff8703b3fb7542cfc0d4371f1011feb011fe90121e60123e40129e40136e401a1e101ddd701f7d501ffd201ffd101fa57743d3f66'
    '542cfc0d9e74d401d2dd014de8013df4017dff01dd0902f11402ec1c02c92302d42b02de3502e34002e68b77403fc2542cfc0dd2774b02e85602e86202e87002e77f02e68e02e39e02e1b102dec102dbd202d7e402d2f902cdfb7a423f17'
    '542cfc0d437b0f03c82603c53f03c45903c37303c59003c5af03c0ec0371190b61bd0352bc0362b9037b127e453fe4542cfc0d5a7eb60385b50385e00a4ce00aa4e00ab2da0ab2d40ab4ce0ab4c80ab5c20ab7bd0ab67708457581473fe0'
    '542cfc0db9818808a28908ba8908bae60693e706ade806b6e7067e1f0988890a9a9e0ac3e50acfea0acacc84493fb1542cf60d1485ec0ac8ef0ac5f10ac0f30abbf60ab7fa0ab2fe0aaf050bad0a0bac100bab150bab1a0bac24884c3f64'
    '542cf60d6f88210bac280bab300bab380bab3f0bac440bae440bb0440bb5180bb41a0bac240ba4300b9d7d8b4e3f93542cf60dc58b3e0b994b0b965a0b94690b92780b92870b93980b94a80b94b90b96cc0b96df0b90120b760402513ff5'
    '542cf60d4802140b73130c85f00b92b20b83750b81380b86060b8acf0a8d9d0a916a0a953f0a97170a985705533f9b542cf60da205ef099ca109a69409b79209c19309c49609cb9009c9820983b30528b90529d0051117061e0909553fce'
    '542cf60d540917061fa2085a9c08a67e08b76908d0250645410760a307c89907d88e07d97707ba18074a660c583ff1542cf60dcd0c25073c4407a23907d32c07dc1d07e00f07e30107e5f406e6e706e6db06e6cf06e8c306eae60f5a3fcb',
);

/// A packet as the LD06 sends it: 12 points from [start] to [end] degrees, every one at [mm] unless
/// [at] gives the distance for an angle.
List<int> packet(double start, double end, {int mm = 2000, int ts = 0, int speed = 3600, int Function(double)? at}) {
  final b = <int>[0x54, 0x2C, speed & 0xFF, speed >> 8];
  final s = (start * 100).round() % 36000, e = (end * 100).round() % 36000;
  b.addAll([s & 0xFF, s >> 8]);
  var span = end - start;
  if (span < 0) span += 360;
  for (var k = 0; k < 12; k++) {
    final a = (start + span * k / 11) % 360;
    final d = at?.call(a) ?? mm;
    b.addAll([d & 0xFF, d >> 8, 200]);
  }
  b.addAll([e & 0xFF, e >> 8, ts & 0xFF, ts >> 8]);
  b.add(ld06Crc(b));
  return b;
}

/// One turn of packets, 0.8 degrees apart, as at 10 Hz, at [t] ms.
List<int> sweep(int t, int Function(double) at) {
  final out = <int>[];
  for (var p = 0; p < 36; p++) {
    final s = p * 10.0;
    out.addAll(packet(s, s + 9.6, ts: (t + p * 2) % 30000, at: at));
  }
  return out;
}

void main() {
  test('the manual\'s sample packet: CRC, speed, angles, distances', () {
    expect(ld06Crc(sample, 0, 46), 0x50);
    final p = Ld06Parser();
    final pts = p.feed(sample);
    expect(p.good, 1);
    expect(p.bad, 0);
    expect(p.speed, 2152);
    expect(pts.length, 12);
    expect(pts.first.angle, closeTo(324.27, 1e-9));
    expect(pts.last.angle, closeTo(334.70, 1e-9));
    expect(pts[1].angle, closeTo(324.27 + (334.70 - 324.27) / 11, 1e-9));
    expect(pts.first.mm, 224);
    expect(pts.first.q, 228);
    expect(pts[1].mm, 220);
    expect(pts.last.mm, 192);
    expect(pts.first.t, 6714);
  });

  test('the real unit\'s bytes: every packet good, about 10 turns a second, a full circle', () {
    final p = Ld06Parser();
    final pts = p.feed(recorded);
    expect(p.good, 40);
    expect(p.bad, 0);
    expect(p.speed, inInclusiveRange(3000, 4400)); // 8.3 to 12 Hz
    expect(pts.length, greaterThan(300));
    for (final x in pts) {
      expect(x.angle >= 0 && x.angle < 360, isTrue);
      expect(x.mm, inInclusiveRange(1, 30000));
    }
    // 40 packets of 12 at about 0.8 degrees apart: well over 300 degrees of the turn
    final angles = pts.map((x) => x.angle).toList()..sort();
    var gap = 360 - angles.last + angles.first;
    for (var i = 1; i < angles.length; i++) {
      gap = math.max(gap, angles[i] - angles[i - 1]);
    }
    expect(gap, lessThan(60));
  });

  test('split anywhere, with junk before and a corrupt packet between', () {
    final bytes = [0x00, 0x54, 0x13, ...sample, ...List.of(sample)..[10] ^= 0xFF, ...sample];
    for (final cut in [1, 5, 46, 47, 48, 93, 100]) {
      final p = Ld06Parser();
      final pts = [...p.feed(bytes.sublist(0, cut)), ...p.feed(bytes.sublist(cut))];
      expect(p.good, 2, reason: 'cut at $cut');
      expect(pts.length, 24);
      expect(p.bad, greaterThanOrEqualTo(1));
    }
  });

  test('a step back in the clock is not a wrap; a real wrap is', () {
    final p = Ld06Parser();
    final a = p.feed([...packet(0, 9.6, ts: 5000), ...packet(10, 19.6, ts: 4998), ...packet(20, 29.6, ts: 29999), ...packet(30, 39.6, ts: 3)]);
    expect(a.map((x) => x.t).toSet().toList(), [5000, 4998, 29999, 30003]);
  });

  test('angles across 360, no-return points dropped, the clock unwrapped', () {
    final p = Ld06Parser();
    final pts = p.feed([...packet(355, 5.0, ts: 29990, at: (a) => a > 359 && a < 360 ? 0 : 1500), ...packet(5.8, 15.4, ts: 10)]);
    final first = pts.takeWhile((x) => x.t == 29990).toList();
    expect(first.length, lessThan(12)); // the zero distance is not a point
    expect(first.first.angle, closeTo(355, 1e-6));
    expect(first.last.angle, closeTo(5, 1e-6));
    for (final x in first) {
      expect(x.angle >= 0 && x.angle < 360, isTrue);
    }
    expect(pts.last.t, 30010);
  });

  test('a point\'s place: 0 forward, 90 to the right', () {
    const f = LidarPoint(0, 2000, 0, 0), r = LidarPoint(90, 1000, 0, 0), b = LidarPoint(225, 1000, 0, 0);
    expect(f.y, closeTo(2, 1e-9));
    expect(f.x, closeTo(0, 1e-9));
    expect(r.x, closeTo(1, 1e-9));
    expect(r.y, closeTo(0, 1e-9));
    expect(b.x, closeTo(-math.sqrt1_2, 1e-9));
    expect(b.y, closeTo(-math.sqrt1_2, 1e-9));
  });

  test('a room learned, then something walks in front and is found where it is', () {
    final l = Lidar.I;
    int room(double a) => 3000; // a round room 3 m away
    var t = 0;
    for (var i = 0; i < LidarDetector.warmSweeps + 3; i++) {
      l.take(sweep(t, room));
      t += 100;
    }
    expect(l.detector.learning, isFalse);
    expect(l.detector.tracks, isEmpty);
    // a person 0.4 m wide at 1.5 m, bearing 60 degrees, walking toward the right
    for (var i = 0; i < 10; i++) {
      final bearing = 60 + i * 1.0;
      l.take(sweep(t, (a) => (a - bearing).abs() < 7 ? 1500 : 3000));
      t += 100;
    }
    expect(l.detector.found.length, 1);
    final d = l.detector.found.single;
    expect(d.bearing, closeTo(68, 2.5));
    expect(d.distance, closeTo(1.5, 0.1));
    expect(d.moving, isTrue);
    expect(l.points, isNotEmpty);
    // gone: dropped within 1.5 s
    for (var i = 0; i < 20; i++) {
      l.take(sweep(t, room));
      t += 100;
    }
    expect(l.detector.tracks, isEmpty);
  });

  test('masks and limits drop points; pause holds the picture; a whole turn is kept to save', () {
    final s = LidarSettings()
      ..minMm = 300
      ..maxM = 2
      ..minQ = 50;
    expect(s.keeps(const LidarPoint(0, 299, 200, 0)), isFalse);
    expect(s.keeps(const LidarPoint(0, 300, 200, 0)), isTrue);
    expect(s.keeps(const LidarPoint(0, 2001, 200, 0)), isFalse);
    expect(s.keeps(const LidarPoint(0, 1500, 49, 0)), isFalse);
    expect((LidarSettings()..maxM = 0).keeps(const LidarPoint(0, 25000, 0, 0)), isTrue);

    final l = Lidar.I;
    l.settings.minMm = 0;
    var t = 20000;
    for (var i = 0; i < 3; i++) {
      l.take(sweep(t, (a) => 2500));
      t += 100;
    }
    expect(l.lastTurn.length, 36 * 12);
    expect(l.meanQ, 200);
    final held = l.points.length, at = l.now;
    l.setPaused(true);
    l.take(sweep(t, (a) => 1000));
    expect(l.points.length, held);
    expect(l.now, at);
    l.setPaused(false);
    l.settings.minMm = 1500; // a mask: the near points never land
    l.take(sweep(t + 100, (a) => 1000));
    expect(l.points.where((p) => p.mm == 1000), isEmpty);
    l.settings.minMm = 0;

    final csv = lidarCsv(const [LidarPoint(90, 1000, 77, 5)]).trim().split('\n');
    expect(csv.first, 'angle_deg,distance_mm,intensity,lidar_ms,x_m,y_m');
    expect(csv.last, '90.00,1000,77,5,1.000,0.000');
  });

  test('no-return points are counted for the unit\'s health', () {
    final p = Ld06Parser();
    p.feed(packet(0, 9.6, at: (a) => a < 5 ? 0 : 1000));
    expect(p.returns, 12);
    expect(p.none, greaterThan(0));
    expect(p.none + 12 - p.none, 12);
  });

  test('a wall seen edge-on, flickering a bin each turn, is never found', () {
    final det = LidarDetector();
    var t = 0;
    // a wall slanting away: distance grows fast with angle, and each turn the points land a
    // quarter of a degree on either side
    List<LidarPoint> turn(int t, double jitter) => [
      for (var a = 0.0; a < 360; a += 0.8) LidarPoint((a + jitter) % 360, a > 40 && a < 80 ? (1000 + (a - 40) * 120).round() : 3000, 200, t),
    ];
    for (var i = 0; i < 60; i++) {
      det.add(turn(t, i.isEven ? 0 : 0.25));
      t += 100;
    }
    expect(det.found, isEmpty);
  });

  test('range rings: four to six round steps', () {
    expect(ringStep(1), 0.2);
    expect(ringStep(6), 1);
    expect(ringStep(12), 2);
    expect(ringStep(25), 5);
    for (final r in [0.5, 2.0, 4.0, 8.0, 12.0, 40.0]) {
      expect(r / ringStep(r), lessThanOrEqualTo(6));
    }
  });
}
