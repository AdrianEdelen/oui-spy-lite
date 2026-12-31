// You and the networks on the wardrive map, on the Recon's own GPS: one place, both. The user, driving
// at about 22 m/s (2026-12-13): the car stood still 14 m beside the road while the networks went on landing up to
// 90 m ahead of it. The receiver loses sentences at 9600 baud; its satellites line (GGA) unheard for 3 s, a
// scanner from before 12-12 says HDOP 99 with a place that is as good as ever, the Recon makes 495 m of
// it, and the app threw that fix away for up to 10 s but placed each network by it. And the track was
// smoothed by a filter that went by the speed and heading far more than by the place: a heading half a second late
// put you beside the road for half a minute after each corner.
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/views/map_glide.dart';
import 'package:ouispy_mesh/views/you_feed.dart';

const _lat0 = 40.2, _lon0 = -74.3, _t0 = 1762250000.0; // made up
const _mLat = 111195.0;
final _mLon = _mLat * math.cos(_lat0 * math.pi / 180);

/// Where the car is (m east, m north) and its heading (degrees) at a time (s).
typedef Road = (double, double, double) Function(double s);

/// Straight north at [v] m/s.
Road _north(double v) => (s) => (0, v * s, 0);

/// North, a right-angle corner at 8 m/s from 20 s on (6 s long), then east at [v].
Road _corner(double v) {
  const r = 8 * 6 / (math.pi / 2); // the corner's radius
  return (s) {
    if (s <= 20) return (0, v * s, 0);
    if (s <= 26) {
      final a = (s - 20) / 6 * math.pi / 2;
      return (r * (1 - math.cos(a)), v * 20 + r * math.sin(a), a * 180 / math.pi);
    }
    return (r + v * (s - 26), v * 20 + r, 90);
  };
}

class Ride {
  double worst = 0, worstAside = 0; // you from the place the Recon has for itself (m), and beside it
  double sumAside = 0;
  double ahead = 0; // the newest network ahead of you (m)
  double still = 0; // the longest you stood on the map (s) with the car driving
  int n = 0;
  double get aside => sumAside / n;
  @override
  String toString() =>
      'you from the Recon\'s place at worst ${worst.toStringAsFixed(1)} m, beside it ${aside.toStringAsFixed(1)} (worst '
      '${worstAside.toStringAsFixed(1)}) m, the newest network ${ahead.toStringAsFixed(1)} m ahead of you, you stood '
      '${still.toStringAsFixed(1)} s';
}

/// [secs] of a drive as the Recon's lines tell it: a GPS line a second, 0.35 s old as it comes, its accuracy by [acc]
/// (null: the line is lost); a network every 0.23 s, each with the Recon's own place as it was heard and that
/// same accuracy. [late]: how old the heading is (s). [off]: how far beside the road the receiver has itself (m,
/// to the left), the networks with it.
Future<Ride> _ride(WidgetTester t, Road road0, double secs,
    {double? Function(int s)? acc, double late = 0, double Function(double s)? off}) async {
  (double, double, double) road(double s) {
    final p = road0(s), h = p.$3 * math.pi / 180, o = off?.call(s) ?? 0;
    return (p.$1 - o * math.cos(h), p.$2 + o * math.sin(h), p.$3);
  }

  var ms = 0;
  final w = Wardrive(persist: false), c = Console();
  w.attachConsole(c);
  await t.pump();
  final g = MapGlide(t, now: () => (_t0 * 1000).round() + ms);
  final you = YouFeed(g, of: w, ask: false)..start();
  String at((double, double, double) p) =>
      '"lat":${(_lat0 + p.$2 / _mLat).toStringAsFixed(7)},"lon":${(_lon0 + p.$1 / _mLon).toStringAsFixed(7)}';
  final r = Ride();
  var accNow = 5.0, nextGps = 0, nextNet = 0.1, n = 0, stillS = 0.0;
  (double, double, double)? newest;
  LatLng? last;
  while (ms < secs * 1000) {
    ms += 16;
    final s = ms / 1000;
    if (s >= nextGps + 0.35) {
      final a = acc == null ? 5.0 : acc(nextGps);
      if (a != null) {
        final p = road(nextGps.toDouble()), h = road(math.max(0, nextGps - late)).$3;
        final q = road0(nextGps + 0.01), p0 = road0(nextGps.toDouble()), v = math.sqrt(math.pow(q.$1 - p0.$1, 2) + math.pow(q.$2 - p0.$2, 2)) / 0.01;
        accNow = a;
        c.add('GPS {"fix":1,${at(p)},"acc":${a.toStringAsFixed(1)},"sats":${a > 400 ? 0 : 9},"src":"onboard","age":350,'
            '"spd":${v.toStringAsFixed(2)},"crs":${h.toStringAsFixed(1)}}', ts: _t0 + s);
      }
      nextGps++;
    }
    if (s >= nextNet && s > 0.5) {
      nextNet = s + 0.23;
      n++;
      newest = road(s);
      c.add('WD {"t":"wifi","mac":"02:10:00:00:${(n >> 8).toRadixString(16).padLeft(2, '0')}:${(n & 255).toRadixString(16).padLeft(2, '0')}",'
          '"ssid":"NET$n","ch":6,"rssi":-60,"sec":"wpa2","hidden":0,"wps":0,${at(newest)},"acc":${accNow.toStringAsFixed(1)},"gsrc":"onboard","new":1}',
          ts: _t0 + s);
    }
    await t.pump(const Duration(milliseconds: 16));
    final p = g.pos;
    if (p == null || s < 3) continue;
    final (x, y, h) = road(s);
    final ex = (p.longitude - _lon0) * _mLon - x, ey = (p.latitude - _lat0) * _mLat - y, a = h * math.pi / 180;
    final aside = (ex * math.cos(a) - ey * math.sin(a)).abs();
    r.n++;
    r.sumAside += aside;
    r.worstAside = math.max(r.worstAside, aside);
    r.worst = math.max(r.worst, math.sqrt(ex * ex + ey * ey));
    if (newest != null) {
      final nx = newest.$1 - x - ex, ny = newest.$2 - y - ey;
      r.ahead = math.max(r.ahead, nx * math.sin(a) + ny * math.cos(a));
    }
    stillS = last != null && (last.latitude - p.latitude).abs() * _mLat + (last.longitude - p.longitude).abs() * _mLon < 0.02 ? stillS + 0.016 : 0;
    r.still = math.max(r.still, stillS);
    last = p;
  }
  you.stop();
  g.dispose();
  await t.pump(const Duration(seconds: 1));
  return r;
}

void main() {
  testWidgets('a clock correction cannot freeze the marker on a future phone fix', (t) async {
    final w = Wardrive(persist: false);
    final g = MapGlide(t);
    final you = YouFeed(g, of: w, ask: false)..start();
    final now = DateTime.now().millisecondsSinceEpoch / 1000;
    w.phoneLiveTs = now + 600;
    w.phoneLive.value = const WdFix(40.2, -74.3, 4);
    expect(you.freshWithin(30), isFalse);
    w.gotFixAt(const WdFix(40.25, -74.3, 4), now);
    expect(you.fix?.lat, 40.25);
    you.stop();
    g.dispose();
  });

  setUp(() {
    Wardrive.boardFrame = () => true; // the Recon on its own GPS
    Wardrive.phoneAllowed = () => false;
  });
  tearDown(() {
    Wardrive.boardFrame = () => false;
    Wardrive.phoneAllowed = () => true;
  });

  testWidgets('a good GPS: you are where the Recon is, not a fix behind', (t) async {
    final r = await _ride(t, _north(22), 30);
    expect(r.worst, lessThan(1.5), reason: '$r');
    expect(r.ahead, lessThan(1.5), reason: '$r');
  });

  testWidgets('its satellites line lost for 8 s (the place said to be 495 m wide): you drive on', (t) async {
    final r = await _ride(t, _north(22), 40, acc: (s) => s >= 12 && s < 20 ? 495.0 : 5.0);
    expect(r.still, lessThan(0.2), reason: '$r'); // 7.5 s, the networks 169 m ahead, before
    expect(r.worst, lessThan(1.5), reason: '$r');
    expect(r.ahead, lessThan(1.5), reason: '$r');
  });

  testWidgets('GPS lines lost on the way for 5 s: you go on with the networks', (t) async {
    final r = await _ride(t, _north(22), 40, acc: (s) => s >= 12 && s < 17 ? null : 5.0);
    expect(r.still, lessThan(0.2), reason: '$r'); // 4.5 s, 106 m ahead, before
    expect(r.worst, lessThan(1.5), reason: '$r');
    expect(r.ahead, lessThan(1.5), reason: '$r');
  });

  testWidgets('the receiver 19 m beside the road, back on it within 5 s: so are you', (t) async {
    for (final a in [5.0, 12.0, 25.0]) {
      final r = await _ride(t, _north(22), 45, acc: (_) => a, off: (s) => 19 * (1 - ((s - 25) / 5).clamp(0.0, 1.0)));
      expect(r.worstAside, lessThan(7), reason: 'accuracy $a: $r'); // 18 m, and half a minute of it, before
      expect(r.aside, lessThan(0.8), reason: 'accuracy $a: $r'); // 4.5 to 6 m before
      expect(r.ahead, lessThan(1.5), reason: 'accuracy $a: $r');
    }
  });

  testWidgets('a corner, the heading half a second late', (t) async {
    final r = await _ride(t, _corner(15), 50, late: 0.5);
    expect(r.aside, lessThan(0.5), reason: '$r');
    expect(r.worst, lessThan(4), reason: '$r');
  });

  test('standing, the place holds still while the GPS wanders by a few metres; off it at once as the car goes', () {
    final w = Wardrive(persist: false);
    WdFix n(double m, double v) => WdFix(_lat0 + m / _mLat, _lon0, 5, v, 0);
    w.gotFixAt(n(0, 0), _t0);
    for (var k = 1; k <= 60; k++) {
      w.gotFixAt(n(3 * math.sin(k / 5), 0.1), _t0 + k);
      expect((w.fix!.lat - _lat0) * _mLat, closeTo(0, 0.01));
    }
    w.gotFixAt(n(9, 0.1), _t0 + 61); // moved by the GPS's own word, however slowly: there
    expect((w.fix!.lat - _lat0) * _mLat, closeTo(9, 0.01));
    w.gotFixAt(n(10.5, 3), _t0 + 62);
    expect((w.fix!.lat - _lat0) * _mLat, closeTo(10.5, 0.01));
  });
}
