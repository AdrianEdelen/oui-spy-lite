// What a wardrive map draws, kept in runs of devices (wd_map_layer.dart WdDrawing): after every change it is what going
// through every device gives (wdDrawn), and with tens of thousands of finds a few new ones are a few runs' work.
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';
import 'package:ouispy_mesh/views/wd_map_layer.dart';
import 'package:shared_preferences/shared_preferences.dart';

const t0 = 1762250000.0;

String macOf(int n) {
  final b = [0x02, 0x00, (n >> 24) & 0xFF, (n >> 16) & 0xFF, (n >> 8) & 0xFF, n & 0xFF];
  return b.map((x) => x.toRadixString(16).padLeft(2, '0').toUpperCase()).join(':');
}

Map<String, dynamic> line(int n, double lat, double lon, {int rssi = -70}) => {
  't': n % 3 == 0 ? 'ble' : 'wifi',
  'mac': macOf(n),
  'rssi': rssi,
  if (n % 3 != 0) 'ssid': 'net$n',
  if (n % 3 != 0) 'sec': n % 5 == 0 ? 'open' : 'WPA2',
  'lat': lat,
  'lon': lon,
};

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  Future<void> taken(WdMapSet s, int v) async {
    for (var i = 0; i < 100 && s.version == v; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 20));
    }
  }

  test('after every change the same as going through every device: new ones, ones heard again, toggles, targets', () async {
    SharedPreferences.setMockInitialValues({});
    final m = Model(), st = Settings();
    await st.load();
    App.I = App.forTest(m, st, Dashboard(m, st));
    final r = math.Random(8);
    final w = Wardrive(persist: false);
    await w.load();
    await w.startSession(at: t0);
    var n = 0, t = t0;
    void hear(int which, {int rssi = -70}) => w.ingest(line(which, 40 + r.nextDouble() * 0.02, -100 + r.nextDouble() * 0.02, rssi: rssi), ts: t += 0.2);
    for (; n < 2000; n++) {
      hear(n);
    }
    final set = WdMapSet(w);
    addTearDown(set.dispose);
    for (var i = 0; i < 200 && set.loading; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 10));
    }
    expect(set.length, 2000);

    final kept = WdDrawing();
    var open = true, ble = true;
    bool keep(WdDevice d) => d.isWifi ? (!d.open || open) : ble;
    void same(String why) {
      final a = kept.of(set, keep, (open, ble)), b = wdDrawn(set.devices, keep);
      expect([for (final d in a.shown) d.key], [for (final d in b.shown) d.key], reason: why);
      for (final width in [0.0001, 0.003, 0.02]) {
        final want = b.shown.reversed.where((d) => d.lon! >= -100 && d.lon! <= -100 + width && d.lat! >= 40 && d.lat! <= 40 + width);
        expect(wdVisibleNames(a.shown, -100, 40, -100 + width, 40 + width).take(250), orderedEquals(want.take(250)), reason: why);
      }
      // (the runs' lists read as one: by place as one after another)
      expect([for (var i = 0; i < a.shown.length; i++) a.shown[i].key], [for (final d in b.shown) d.key], reason: why);
      if (b.shown.isNotEmpty) expect(identical(a.shown.last, b.shown.last) && identical(a.shown.first, b.shown.first), isTrue, reason: why);
      expect(() => a.shown[b.shown.length], throwsRangeError);
      expect([for (final (d, f) in a.flagged) '${d.key} $f'], [for (final (d, f) in b.flagged) '${d.key} $f'], reason: why);
      expect(a.dots.colors, b.dots.colors, reason: why);
      expect(a.dots.count, b.dots.count, reason: why);
      for (var i = 0; i < a.dots.pts.length; i++) {
        expect(a.dots.pts[i], b.dots.pts[i], reason: '$why, colour $i');
      }
    }

    same('as read');
    for (var round = 0; round < 24; round++) {
      final what = round % 6;
      var v = set.version;
      switch (what) {
        case 0: // new ones
          for (var k = 0; k < 300; k++) {
            hear(n++);
          }
        case 1: // a few heard again, nearer (they move)
          for (var k = 0; k < 9; k++) {
            hear(r.nextInt(n), rssi: -40 - round);
          }
        case 2: // a target the mesh caught: one of them is a detection now
          final id = r.nextInt(n);
          m.targets[macOf(id)] = Target(macOf(id))..descr = 'Axon body cam';
          v = -1;
        case 3: // and one gone again
          if (m.targets.isNotEmpty) m.targets.remove(m.targets.keys.first);
          v = -1;
        case 4:
          open = !open;
          v = -1;
        case 5:
          ble = !ble;
          v = -1;
      }
      if (v >= 0) await taken(set, v);
      same('round $round');
    }
    m.targets[macOf(7)] = Target(macOf(7))..descr = 'Axon body cam';
    same('one more caught');
    expect(kept.of(set, keep, (open, ble)).flagged, hasLength(1));
    // one deleted from a long press: none until it is heard again
    final (d, _) = kept.of(set, keep, (open, ble)).flagged.first;
    m.targets.remove(d.mac);
    wdForget(d);
    same('one forgotten');
    // the set read again, another set, none
    final other = WdMapSet(w, run: w.currentId);
    addTearDown(other.dispose);
    for (var i = 0; i < 200 && other.loading; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 10));
    }
    final a = kept.of(other, keep, (open, ble)), b = wdDrawn(other.devices, keep);
    expect(a.shown.length, b.shown.length);
    expect(kept.of(null, keep, null).shown, isEmpty);
    expect(kept.of(null, keep, null).dots.count, 0);
  });

  test('heard again and drawn as it was: the very same dots (nothing to draw anew); moved: its run only', () async {
    SharedPreferences.setMockInitialValues({});
    final m = Model(), st = Settings();
    await st.load();
    App.I = App.forTest(m, st, Dashboard(m, st));
    final w = Wardrive(persist: false);
    await w.load();
    await w.startSession(at: t0);
    for (var i = 0; i < 1500; i++) {
      w.ingest(line(i, 40 + i * 1e-5, -100 + (i % 40) * 1e-5, rssi: -60), ts: t0 + i * 0.1);
    }
    final set = WdMapSet(w);
    addTearDown(set.dispose);
    for (var i = 0; i < 200 && set.loading; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 10));
    }
    final kept = WdDrawing();
    bool keep(WdDevice d) => true;
    final a = kept.of(set, keep, 0).dots;
    // weaker than before: it stays where it was heard best
    var v = set.version;
    for (var i = 0; i < 30; i++) {
      w.ingest(line(i * 40, 33.32, -112.84, rssi: -90), ts: t0 + 200 + i);
    }
    await taken(set, v);
    expect(set.version, greaterThan(v));
    expect(identical(kept.of(set, keep, 0).dots, a), isTrue);
    // stronger: moved there, and the other runs' dots are the ones they were
    v = set.version;
    w.ingest(line(300, 33.32, -112.84, rssi: -40), ts: t0 + 300);
    await taken(set, v);
    final b = kept.of(set, keep, 0).dots;
    expect(identical(a, b), isFalse);
    final was = {for (final c in a.runs) ...c}, now = {for (final c in b.runs) ...c};
    expect(now.length, was.length);
    expect(now.difference(was), hasLength(1), reason: 'one colour of one run');
  });

  test('fifty thousand finds: what a few new ones cost', () async {
    final m = Model(), st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    final r = math.Random(9);
    final w = Wardrive(persist: false);
    await w.load();
    await w.startSession(at: t0);
    for (var i = 0; i < 50000; i++) {
      w.ingest(line(i, 40 + r.nextDouble() * 0.1, -100 + r.nextDouble() * 0.1), ts: t0 + i * 0.01);
    }
    final set = WdMapSet(w);
    addTearDown(set.dispose);
    for (var i = 0; i < 1000 && set.loading; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 10));
    }
    expect(set.length, 50000);
    final kept = WdDrawing();
    bool keep(WdDevice d) => true;
    kept.of(set, keep, 0);
    wdDrawn(set.devices, keep);
    double ms(void Function() f) {
      var best = double.infinity;
      for (var k = 0; k < 12; k++) {
        final sw = Stopwatch()..start();
        f();
        best = math.min(best, sw.elapsedMicroseconds / 1000);
      }
      return best;
    }

    final all = ms(() => wdDrawn(set.devices, keep));
    final few = <double>[];
    for (var k = 0; k < 5; k++) {
      final v = set.version;
      for (var i = 0; i < 6; i++) {
        w.ingest(line(60000 + k * 10 + i, 33.17, -112.59), ts: t0 + 600 + k + i * 0.1);
      }
      await taken(set, v);
      final sw = Stopwatch()..start();
      kept.of(set, keep, 0);
      few.add(sw.elapsedMicroseconds / 1000);
    }
    few.sort();
    // ignore: avoid_print
    print('50,000 finds, a few new: all of them ${all.toStringAsFixed(2)} ms, the runs that changed ${few[2].toStringAsFixed(2)} ms');
  });
}
