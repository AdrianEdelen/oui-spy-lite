// The SDR over a long run (it "can get laggy over time"): a seeded Recon prints an hour of its
// lines at 10 spectra a second through a board, and ten minutes of them through the view, a frame
// each. Nothing the app keeps may grow without bound (the waterfall's rows, every list and map of
// the SDR's state, the board's console, the view's row images and laid-out labels), and a line,
// and a frame, must cost at the end what they cost at the start. The numbers are printed (SOAK).
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/fpv.dart' show fpvBands, fpvMhz;
import 'package:ouispy_mesh/data/sdr.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/sdr_view.dart';

class _Fake implements Backend {
  @override
  final console = Console();
  int sent = 0;
  @override
  String get label => 'fake';
  @override
  Future<bool> sendLine(String line) async {
    sent++;
    return true;
  }

  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

/// One of the views the hour goes through: a band's, a sweep's, a scroll's (retuned every
/// spectrum, across the gap and on), or one retuned at random every 5 s; the flags it can bring
/// (kind, MHz, label, width), each coming and going.
class _View {
  const _View(this.band, this.name, this.f, this.sr, {this.sw = false, this.fx = const [], this.scroll = false, this.hop = false});
  final String band, name;
  final int f, sr;
  final bool sw, scroll, hop;
  final List<(String, int, String, int)> fx;
}

final _views = <_View>[
  const _View('wifi24', 'WI-FI 2.4', 2442, 80000000, fx: [('wifi', 2412, '1', 20), ('wifi', 2437, '6', 20), ('wifi', 2462, '11', 20), ('ble', 2402, '37', 2), ('ble', 2426, '38', 2), ('ble', 2480, '39', 2)]),
  const _View('manual', 'MANUAL', 2650, 40000000, scroll: true, fx: [('cell', 2660, 'n41', 20), ('wifi', 5180, '36', 20)]),
  const _View('fpvr', 'FPV R', 5732, 40000000, fx: [('fpv', 5732, 'R3', 16), ('fpv', 5725, 'A8', 12)]),
  _View('mon58', '5.8 FPV SCAN', 5795, 310000000, sw: true, fx: [
    for (final b in fpvBands)
      for (var i = 0; i < 8; i++)
        if (fpvMhz[fpvBands.indexOf(b) * 8 + i] >= 5640) ('fpv', fpvMhz[fpvBands.indexOf(b) * 8 + i], '$b${i + 1}', 14),
  ]),
  const _View('cell25', 'CELL 2.5 N41', 2593, 194000000, sw: true, fx: [('cell', 2510, 'n41', 10), ('cell', 2550, 'n41', 20), ('cell', 2650, 'n41', 20)]),
  const _View('all5', 'ALL 5 GHZ', 5365, 1270000000, sw: true, fx: [('cell', 4800, 'n79', 40), ('fpv', 5732, 'R3', 16), ('fpv', 5843, 'R6', 16), ('wifi', 5745, '149', 20), ('wifi', 5180, '36', 20)]),
  const _View('all24', 'ALL 2.4 GHZ', 2405, 620000000, sw: true, fx: [('cell', 2140, 'B1/66', 10), ('cell', 2350, 'B40', 20), ('cell', 2355, 'B30', 10), ('cell', 2600, 'n41', 20), ('wifi', 2437, '6', 20), ('ble', 2402, '37', 2)]),
  const _View('manual', 'MANUAL', 2442, 20000000, hop: true),
  const _View('unii4', 'UNII-4 V2X', 5885, 80000000, fx: [('wifi', 5845, '169', 20), ('wifi', 5865, '173', 20), ('wifi', 5885, '177', 20)]),
  const _View('wifi6e', '6E LOW', 5975, 80000000, fx: [('wifi', 5955, '6E1', 20), ('wifi', 5975, '6E5', 20), ('wifi', 5995, '6E9', 20)]),
  _View('ble', 'BLE', 2440, 80000000, fx: [for (var c = 0; c < 37; c++) ('ble', 2404 + 2 * c + (c > 10 ? 2 : 0), '$c', 2)]),
  const _View('cell21', 'CELL 2.1 B1/66', 2155, 90000000, sw: true, fx: [('cell', 2120, 'B1/66', 10), ('cell', 2140, 'B1/66', 20), ('cell', 2160, 'B1/66', 10)]),
];

/// The Recon's 26 bands as `sdr bands` lists them (their channels where the app ticks them).
List<Map<String, Object>> _bandList() {
  List<List<Object>> ch(List<(String, int)> l) => [for (final (n, f) in l) [n, f]];
  Map<String, Object> band(String id, String name, int f, {List<List<Object>> c = const [], int lo = 0, int hi = 0}) =>
      {'id': id, 'name': name, 'f': f, 'rc': 0, 'ch': c, 'sw': hi > lo ? 1 : 0, 'lo': lo, 'hi': hi};
  return [
    band('wifi24', 'WI-FI 2.4', 2442, c: ch([for (var c = 1; c <= 13; c++) ('$c', 2407 + 5 * c), ('14', 2484)])),
    band('ble', 'BLE', 2440, c: ch([('37', 2402), for (var c = 0; c <= 10; c++) ('$c', 2404 + 2 * c), ('38', 2426), for (var c = 11; c <= 36; c++) ('$c', 2428 + 2 * (c - 11)), ('39', 2480)])),
    band('unii1', 'UNII-1', 5210, c: ch([for (final c in [36, 40, 44, 48]) ('$c', 5000 + 5 * c)])),
    band('unii2a', 'UNII-2A', 5290, c: ch([for (final c in [52, 56, 60, 64]) ('$c', 5000 + 5 * c)])),
    band('unii2c', 'UNII-2C', 5610, c: ch([for (var c = 100; c <= 144; c += 4) ('$c', 5000 + 5 * c)])),
    band('unii3', 'UNII-3', 5785, c: ch([for (final c in [149, 153, 157, 161, 165]) ('$c', 5000 + 5 * c)])),
    band('wifi5', '5G WI-FI', 5500, lo: 5150, hi: 5850),
    band('mon58', '5.8 FPV SCAN', 5795, lo: 5640, hi: 5950),
    for (final b in ['R', 'A', 'B', 'E', 'F', 'L'])
      band('fpv${b.toLowerCase()}', 'FPV $b', 5795, c: ch([for (var i = 0; i < 8; i++) ('$b${i + 1}', fpvMhz[fpvBands.indexOf(b) * 8 + i])])),
    band('elrs24', 'ELRS 2.4', 2440, c: ch([('LO', 2420), ('HI', 2460)])),
    band('dji24', 'DJI 2.4', 2442, c: ch([('LO', 2422), ('HI', 2462)])),
    band('dji58', 'DJI 5.8', 5785, c: ch([('LO', 5745), ('MID', 5785), ('HI', 5825)])),
    band('unii4', 'UNII-4 V2X', 5885, c: ch([('169', 5845), ('173', 5865), ('177', 5885), ('V2X', 5910)])),
    band('wifi6e', '6E LOW', 5975, c: ch([('6E1', 5955), ('6E5', 5975), ('6E9', 5995)])),
    band('cell21', 'CELL 2.1 B1/66', 2155, lo: 2110, hi: 2200),
    band('cell23', 'CELL 2.3 B40', 2350, lo: 2300, hi: 2400),
    band('cell25', 'CELL 2.5 N41', 2593, lo: 2496, hi: 2690),
    band('ps49', '4.9 PUBLIC SAFETY', 4965),
    band('all24', 'ALL 2.4 GHZ', 2405, lo: 2095, hi: 2715),
    band('all5', 'ALL 5 GHZ', 5365, lo: 4730, hi: 6000),
    band('manual', 'MANUAL', 2442),
  ];
}

/// A seeded Recon with the phone's SDR on, a tenth of a second at a time ([tick]): a spectrum
/// each (128 codes, its flags), a state line a second, and now and then a retune's OK, a band
/// listing (one with its OK lost, one with its first line lost), C5USE lines, and FPV flags on
/// labels outside the 48 channels (a torn line's, a later firmware's: the alert maps must be seen
/// to be pruned, not merely small).
class _Recon {
  _Recon(int seed) : r = math.Random(seed);
  final math.Random r;
  double t = 1.7e9;
  int k = 0, seq = 0, odd = 0;
  int _f = 0, _sr = 0;
  _View? _was;

  List<String> bandLines({bool ok = true, bool first = true}) {
    final l = _bandList();
    return [
      for (final (i, b) in l.indexed)
        if (first || i > 0) 'SDRBAND ${jsonEncode({...b, 'i': i})}',
      if (ok) 'OK sdr bands ${l.length}',
    ];
  }

  List<String> tick() {
    final out = <String>[];
    final v = _views[(k ~/ 300) % _views.length]; // a view each 30 s
    final start = !identical(v, _was);
    if (start) {
      _was = v;
      _f = v.f;
      _sr = v.sr;
    }
    if (v.scroll) {
      // a drag along the axis: 3 MHz a spectrum, over the gap at 2715 and on into 5 GHz
      _f = SdrRecv.c5.fromAxis(SdrRecv.c5.axis(_f.toDouble()) + 3).round();
      out.add('OK sdr freq $_f');
    } else if (v.hop && k % 50 == 0) {
      _f = r.nextBool() ? sdr24Lo + r.nextInt(sdr24Hi - sdr24Lo + 1) : sdr5Lo + r.nextInt(sdr5Hi - sdr5Lo + 1);
      _sr = sdrSpans[r.nextInt(sdrSpans.length)] * 1000000;
      out.add('OK sdr freq $_f');
    }
    final fx = <Map<String, Object>>[
      for (final (kind, f, l, w) in v.fx)
        if (r.nextDouble() < (kind == 'fpv' ? 0.5 : 0.7)) {'k': kind, 'f': f, 'l': l, 'db': 8 + r.nextInt(25), 'w': w},
    ];
    if (fx.length > 8) fx.removeRange(8, fx.length); // the Recon sends 8 at most
    if (k % 300 < 20) fx.add({'k': 'fpv', 'f': 5650 + r.nextInt(300), 'l': 'X${k ~/ 300}', 'db': 20, 'w': 14});
    if (start || k % 10 == 0) out.add(_state(v, fx.length));
    out.add(_spectrum(v, fx));
    // the bands asked for again every 10 minutes; at 25 minutes the OK lost, at 26 the first line
    if (k % 6000 == 3) out.addAll(bandLines());
    if (k == 15003) out.addAll(bandLines(ok: false));
    if (k == 15603) out.addAll(bandLines(first: false));
    if (k == 27000) out.add('C5USE {"use":"fpv","off":"sdr"}');
    if (k == 27010) out.add('C5USE {"use":"sdr","off":"fpv"}');
    k++;
    t += 0.1;
    return out;
  }

  String _state(_View v, int fx) => 'SDR ${jsonEncode({
    'r': 'c5', 'wch': '', 'st': 'run', 'on': 1, 'by': 2, 'band': v.band, 'bname': v.name, 'ch': 'ALL', 'chi': 0, 'nch': 0, //
    'f': _f, 'rc': sdrSpans.indexOf(_sr ~/ 1000000).clamp(0, 5), 'rate': v.sw ? 80000000 : _sr, 'bins': 1024, 'gain': -1, 'gmax': 84,
    'det': v.sw ? 'mean' : 'max', 'hold': 1, 'bw': 0, 'lock': 1, 'slot': 0, 'card': 2, 'fps': 200, 'bad': 0, 'usb': 0, 'stream': 10,
    'inst': -1, 'span': _sr ~/ 1000000, 'sw': v.sw ? 1 : 0, 'fx': fx, 'pass': 900, 'dus': 0, 'pus': 0, 'err': '',
  })}';

  String _spectrum(_View v, List<Map<String, Object>> fx) {
    final fl = 58 + r.nextInt(5);
    final lo = _f - _sr / 2e6, bw = _sr / 1e6 / 128;
    final d = List<int>.generate(128, (i) {
      final mhz = lo + (i + 0.5) * bw;
      var c = fl + 2 + r.nextInt(5);
      for (final x in fx) {
        if ((mhz - (x['f'] as int)).abs() <= (x['w'] as int) / 2) c = math.max(c, fl + 2 * (x['db'] as int));
      }
      return c.clamp(0, 255);
    });
    return 'SDRS {"r":"c5","seq":${++seq},"f":$_f,"sr":$_sr,"n":128,"det":${v.sw ? 0 : 1},"fl":$fl,"d":"${base64.encode(d)}"'
        '${fx.isEmpty ? '' : ',"fx":${jsonEncode(fx)}'}${v.sw ? ',"sw":1' : ''}}';
  }
}

/// The app's own fonts, so the view lays out and costs what it does on the phone.
Future<void> _fonts() async {
  final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

double _mean(Iterable<num> v) => v.isEmpty ? 0 : v.fold<double>(0, (a, b) => a + b) / v.length;

double _median(List<int> v) {
  final s = [...v]..sort();
  return s.isEmpty ? 0 : s[s.length ~/ 2].toDouble();
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);

  test('an hour of the Recon\'s lines at 10 spectra a second: the waterfall stays at its 600 rows, no list or map of the SDR\'s grows, and the last 1000 lines cost what the first 1000 did', () {
    // the hot paths compiled first, on a board of their own
    final warm = _Recon(3), wb = Board(clock: () => warm.t);
    for (var i = 0; i < 3000; i++) {
      for (final l in warm.tick()) {
        wb.feed(l);
      }
    }
    final sim = _Recon(7);
    final b = Board(clock: () => sim.t);
    final s = b.ctl.sdr;
    const windows = 36, per = 1000; // 36 000 spectra: an hour
    final us = <double>[];
    final most = <String, int>{};
    var fed = 0;
    for (var w = 0; w < windows; w++) {
      var took = 0, count = 0;
      for (var c = 0; c < per ~/ 100; c++) {
        final lines = [for (var i = 0; i < 100; i++) ...sim.tick()];
        final sw = Stopwatch()..start();
        for (final l in lines) {
          b.feed(l);
        }
        sw.stop();
        took += sw.elapsedMicroseconds;
        count += lines.length;
        // every 10 s of the Recon's, untimed: how big everything is
        final sizes = {...s.debugSizes, 'console': b.lines.length};
        for (final e in sizes.entries) {
          most[e.key] = math.max(most[e.key] ?? 0, e.value);
        }
        expect(sizes['rows'], lessThanOrEqualTo(SdrState.maxRows));
        expect(sizes['console'], lessThanOrEqualTo(200));
        expect(sizes['flagSeen'], lessThanOrEqualTo(48 + 4), reason: 'the channels of the last 10 s');
        expect(sizes['flagAlerted'], lessThanOrEqualTo(48 + 8), reason: 'the channels of the last minute');
        expect(sizes['bandBuf'], lessThanOrEqualTo(2 * 26), reason: 'two listings at most, one cut short');
        expect(sizes['flags'], lessThanOrEqualTo(9));
        expect(sizes['peak'], lessThanOrEqualTo(128));
        expect(sizes['state'], lessThanOrEqualTo(40));
      }
      expect(s.rows.length, SdrState.maxRows, reason: 'window $w'); // 100 s each: full, and no more
      fed += count;
      us.add(took / count);
    }
    expect(s.bands.length, 26, reason: 'each band once, whatever was lost on the way');
    expect({for (final x in s.bands) x.i}.length, 26);
    expect(s.rowCount, windows * per);
    final first = us.first, last = us.last;
    final head = _mean(us.take(3)), tail = _mean(us.skip(windows - 3));
    // ignore: avoid_print
    print('SOAK data: $fed lines (${windows * per} spectra, an hour at 10 a second); per line ${first.toStringAsFixed(1)} us for the first 1000 spectra\'s, ${last.toStringAsFixed(1)} us for the last\'s '
        '(first three windows ${head.toStringAsFixed(1)} us, last three ${tail.toStringAsFixed(1)} us); every window: ${[for (final x in us) x.toStringAsFixed(1)].join(' ')}; largest: $most');
    expect(tail, lessThanOrEqualTo(head * 1.5 + 3), reason: 'a line costs at the end what it did at the start');
  });

  testWidgets('the view through twelve minutes of the stream, a frame a spectrum, with scrolls: its row images stay within the waterfall\'s rows, the labels within their 600, and each view\'s frames cost the second time what they did the first', (t) async {
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;
    addTearDown(t.view.reset);
    final sim = _Recon(11);
    final b = Board(clock: () => sim.t);
    final fake = _Fake();
    b.attach(fake);
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: Scaffold(
          body: ColoredBox(color: C.bg, child: SdrView(board: b)),
        ),
      ),
    );
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in sim.bandLines()) {
      b.feed(l);
    }
    SdrRowImages images() => (t.widget<CustomPaint>(find.descendant(of: find.byKey(const ValueKey('sdr-waterfall')), matching: find.byType(CustomPaint))).painter! as SdrWaterfallPainter).images;
    final s = b.ctl.sdr;
    const cycle = 300 * 12; // each of the 12 views for 30 s: 6 minutes
    const frames = 2 * cycle; // every view twice
    final us = <int>[];
    var mostImages = 0, mostLaid = 0, scrolls = 0;
    for (var k = 0; k < frames; k++) {
      for (final l in sim.tick()) {
        b.feed(l);
      }
      final sw = Stopwatch()..start();
      await t.pump(const Duration(milliseconds: 100));
      sw.stop();
      us.add(sw.elapsedMicroseconds);
      if (k % 50 == 0 && find.byKey(const ValueKey('sdr-waterfall')).evaluate().isNotEmpty) {
        final n = images().length;
        mostImages = math.max(mostImages, n);
        mostLaid = math.max(mostLaid, sdrLaidCount);
        expect(n, lessThanOrEqualTo(s.rows.length + SdrRowImages.slack), reason: 'frame $k');
        expect(sdrLaidCount, lessThanOrEqualTo(600));
        expect(s.rows.length, lessThanOrEqualTo(SdrState.maxRows));
      }
      // twice a minute something by hand, untimed: a drag along the spectrum (where the view can
      // be scrolled), and a look back up the waterfall and LIVE again
      if (k % 300 == 150) {
        final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
        final g = await t.startGesture(spec.center);
        for (var i = 0; i < 8; i++) {
          await g.moveBy(Offset(i < 4 ? -25 : 25, 0));
          await t.pump(const Duration(milliseconds: 16));
        }
        await g.up();
        await t.pump(const Duration(milliseconds: 200));
        final wf = t.getRect(find.byKey(const ValueKey('sdr-waterfall')));
        final w = await t.startGesture(wf.center);
        for (var i = 0; i < 4; i++) {
          await w.moveBy(const Offset(0, -40));
          await t.pump(const Duration(milliseconds: 16));
        }
        await w.up();
        await t.pump(const Duration(milliseconds: 200));
        if (find.text('LIVE').evaluate().isNotEmpty) await t.tap(find.text('LIVE'));
        await t.pump(const Duration(milliseconds: 100));
        scrolls++;
      }
    }
    expect(s.rows.length, SdrState.maxRows);
    expect(mostImages, lessThanOrEqualTo(SdrState.maxRows + SdrRowImages.slack));
    expect(mostImages, greaterThan(SdrState.maxRows ~/ 4), reason: 'the rows on screen were drawn as images');
    // each view the first time and the second, 6 minutes on, but for its first 5 s (the change of
    // view), from the third view on (the waterfall full by then): a frame of the same view must
    // not cost more the second time
    final first = <int>[], second = <int>[];
    final worst = <String>[];
    for (var v = 2; v < _views.length; v++) {
      final a = us.sublist(v * 300 + 50, (v + 1) * 300), z = us.sublist(cycle + v * 300 + 50, cycle + (v + 1) * 300);
      first.addAll(a);
      second.addAll(z);
      worst.add('${_views[v].band} ${(_median(a) / 1000).toStringAsFixed(2)}/${(_median(z) / 1000).toStringAsFixed(2)}');
    }
    final e = _median(first), l = _median(second);
    // ignore: avoid_print
    print('SOAK view: $frames frames (12 minutes at 10 spectra a second, each view twice), $scrolls scrolls; a frame (build, layout, paint) median ${(e / 1000).toStringAsFixed(2)} ms '
        'the first time, ${(l / 1000).toStringAsFixed(2)} ms the second (means ${(_mean(first) / 1000).toStringAsFixed(2)} and ${(_mean(second) / 1000).toStringAsFixed(2)} ms; '
        'by view, ms first/second: ${worst.join(', ')}); row images at most $mostImages for ${SdrState.maxRows} rows, labels laid out at most $mostLaid');
    expect(l, lessThanOrEqualTo(e * 1.5 + 1000), reason: 'a frame of a view costs the second time what it did the first');
    // gone: every image let go
    final last = images();
    await t.pumpWidget(const SizedBox());
    expect(last.length, 0);
    await t.pump(const Duration(seconds: 4));
  });
}
