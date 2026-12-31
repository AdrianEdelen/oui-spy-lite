// The SDR's second receiver, a PlutoSDR on the Recon's display USB-C (views/sdr_view.dart,
// data/sdr.dart): SOURCE, what each receiver hears, the spans, the places, SWEEP, and the states
// it can be in with nothing plugged in, another thing plugged in, or one that does not work. Its
// lines are the Recon's own (test/sdr_pluto_console.txt: sdr_link.cpp run on a computer against a
// made-up PlutoSDR), the spectra in the pictures made up here. With SDR_PNG_DIR set, each state
// is saved there as a PNG in the app's own frame, at phone size (412 x 915), small phone size
// (360 x 640) and desktop size (1440 x 900).
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/sdr.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/fpv_view.dart';
import 'package:ouispy_mesh/views/sdr_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'mcp_fixtures.dart' show FakeLink;

class FakeBackend implements Backend {
  @override
  final console = Console();
  final sent = <String>[];
  @override
  String get label => 'fake';
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    return true;
  }

  /// What was sent since the last look.
  List<String> take() {
    final l = [...sent];
    sent.clear();
    return l;
  }

  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

// ------------------------------------------------------------------ the Recon's own lines

/// The recorded session, by its notes: what was printed at each step.
final Map<String, List<String>> _steps = () {
  final out = <String, List<String>>{};
  var at = '';
  for (final l in File('test/sdr_pluto_console.txt').readAsLinesSync()) {
    if (l.startsWith('# ')) {
      out[at = l.substring(2)] = [];
    } else if (l.isNotEmpty) {
      out[at]!.add(l);
    }
  }
  return out;
}();
List<String> _step(String head) => _steps.entries.firstWhere((e) => e.key.startsWith(head)).value;

Map<String, dynamic> _json(String line) => jsonDecode(line.substring(line.indexOf('{'))) as Map<String, dynamic>;

/// The state line of a step that says [st], with [more] in place of what it said.
String _said(String step, String st, [Map<String, Object> more = const {}]) {
  final l = _step(step).firstWhere((l) => l.startsWith('SDR {') && _json(l)['st'] == st);
  return 'SDR ${jsonEncode({..._json(l), ...more})}';
}

/// The Pluto receiving free at [mhz], [span] MHz wide.
String _run(int mhz, int span, {Map<String, Object> more = const {}}) =>
    _said('plugged in', 'run', {'f': mhz, 'rate': span * 1000000, 'rc': const [56, 40, 20, 10, 5, 3].indexOf(span), 'span': span, 'stream': 4, ...more});

/// One of its sweeps ([band] as the Recon lists it).
String _sweeping(String band) {
  final b = _json(_step('plugged in').firstWhere((l) => l.startsWith('SDRBAND ') && _json(l)['id'] == band));
  final lo = b['lo'] as int, hi = b['hi'] as int;
  return _run((lo + hi) ~/ 2, 56, more: {'band': band, 'bname': b['name'] as String, 'span': hi - lo, 'sw': 1, 'pass': 149});
}

List<String> get _plutoBands => [for (final l in _step('plugged in')) if (l.startsWith('SDRBAND ') || l.startsWith('OK sdr bands')) l];
List<String> get _c5Bands => [for (final l in _step('the C5, off')) if (l.startsWith('SDRBAND ') || l.startsWith('OK sdr bands')) l];

/// A made-up place on the air: [sig]nals (centre MHz, width MHz, level code, how much of the time)
/// over ragged noise, a spectrum each [next]; seeded, so the same every run.
class _Air {
  _Air(this.f, this.mhz, this.sig, {this.sweep = false, int seed = 7}) : r = math.Random(seed);
  final int f, mhz;
  final List<(double, double, int, double)> sig;
  final bool sweep;
  final math.Random r;
  int seq = 0;

  String next({bool all = false}) {
    const fl = 62;
    final on = [for (final s in sig) all || r.nextDouble() < s.$4];
    final bin = mhz / 128;
    final d = List<int>.generate(128, (i) {
      final at = f - mhz / 2 + (i + 0.5) * bin;
      var v = fl + 2 + r.nextInt(7);
      for (final (k, (c, w, lvl, _)) in sig.indexed) {
        if (!on[k]) continue;
        final dd = (at - c).abs(), half = math.max(w / 2, bin / 2);
        if (dd <= half) {
          v = math.max(v, lvl - r.nextInt(7));
        } else if (dd <= half + bin * 1.2) {
          v = math.max(v, lvl - 30 - r.nextInt(6));
        }
      }
      return v.clamp(0, 255);
    });
    return 'SDRS {"r":"pluto","seq":${seq++},"f":$f,"sr":${mhz * 1000000},"n":128,"det":1,"fl":$fl,"d":"${base64.encode(d)}"'
        '${sweep ? ',"sw":1,"at":${f - mhz ~/ 2 + 20 + 40 * (seq * 5 % math.max(1, mhz ~/ 40))},"pms":149' : ''}}';
  }
}

_Air _fm() => _Air(98, 20, [
  for (final (i, f) in const [88.5, 89.3, 90.7, 91.5, 92.3, 93.1, 94.1, 94.9, 96.5, 97.3, 98.5, 99.7, 100.3, 101.1, 102.7, 103.5, 104.3, 105.7, 106.5, 107.3].indexed)
    (f, 0.16, 108 + (i * 37) % 62, 1.0),
]);
_Air _ism433() => _Air(434, 5, const [(433.92, 0.06, 150, 0.35), (433.42, 0.05, 118, 0.12), (434.42, 0.12, 128, 0.2), (432.8, 0.03, 104, 1.0)]);
_Air _adsb() => _Air(1090, 5, const [(1090, 1.6, 152, 0.6), (1090, 0.5, 168, 0.45)]);
_Air _low() => _Air(535, 930, const [
  (98, 20, 150, 1), (162, 8, 112, 0.7), (196, 14, 104, 1), (315, 8, 100, 0.15), (434, 8, 128, 0.3), (482, 8, 110, 0.6), //
  (575, 60, 98, 1), (634, 34, 132, 1), (737, 20, 146, 1), (751, 12, 150, 1), (763, 10, 120, 1), (860, 12, 136, 0.9), (881, 26, 154, 1), (915, 20, 112, 0.5), (942, 30, 106, 1),
], sweep: true);

// ------------------------------------------------------------------ the frame and the pictures

final _shot = GlobalKey();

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

final _pngDir = Platform.environment['SDR_PNG_DIR'];

Future<void> _snap(WidgetTester t, String name, {double ratio = 2}) async {
  final dir = _pngDir;
  if (dir == null) return;
  await t.pump(const Duration(milliseconds: 300));
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: ratio);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

void _size(WidgetTester t, Size s, {double ratio = 1}) {
  t.view.physicalSize = s * ratio;
  t.view.devicePixelRatio = ratio;
  addTearDown(t.view.reset);
}

const _phone = Size(412, 915), _small = Size(360, 640), _desk = Size(1440, 900);

/// The view alone, as the Devices tab gives it the screen.
Widget _app(Board b) => RepaintBoundary(
  key: _shot,
  child: MaterialApp(
    theme: buildTheme(),
    debugShowCheckedModeBanner: false,
    home: Scaffold(
      body: ColoredBox(color: C.bg, child: SdrView(board: b)),
    ),
  ),
);

Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 4));
}

/// The app with a Recon linked over Bluetooth (a fake link), for the pictures.
class _Rig {
  late final FakeLink link;
  late final LocalMesh mesh;

  Future<void> up() async {
    SharedPreferences.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    link = FakeLink();
    mesh = LocalMesh(m, link);
    App.I.ble = mesh;
    mesh.c
      ..device = 'recon'
      ..link = Link.up;
    Board.I.attach(mesh);
  }

  void feed(Iterable<String> lines) {
    for (final l in lines) {
      Board.I.feed(l);
    }
  }

  void down() {
    Board.I.detach();
    Board.I.reset();
  }
}

class _Devices extends StatelessWidget {
  const _Devices();
  @override
  Widget build(BuildContext context) => Column(
    children: [
      Padding(
        padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
        child: Seg<int>(
          stacked: true,
          items: const [(0, 'Feed'), (1, 'Detect'), (2, 'Wardrive'), (3, 'Hunt'), (6, 'SDR'), (5, 'Sensors'), (4, 'PCAP')],
          value: 6,
          onChanged: (_) {},
        ),
      ),
      const Expanded(child: SdrView()),
    ],
  );
}

Widget _shell() => RepaintBoundary(
  key: _shot,
  child: MaterialApp(
    debugShowCheckedModeBanner: false,
    theme: buildTheme(),
    home: Shell(pages: [const _Devices(), for (final n in ['Map', 'Drones', 'FPV', 'Fleet']) Center(child: Text('$n page', style: T.meta))]),
  ),
);

Future<void> _art(WidgetTester t) async {
  if (_pngDir == null) return;
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    for (final a in ['header', 'title', 'moon', 'mtns', 'mtns-land', 'topo', 'marker-mavic', 'fpv', 'marker-crow', 'marker-marmot', 'marker-spider', 'marker-squirrel', 'marker-raccoon', 'marker-jar']) {
      await precacheImage(AssetImage('assets/art/$a.png'), ctx);
    }
  });
  await t.pump();
}

/// A sheet's way up, without settling (the header's pulse never does).
Future<void> _sheet(WidgetTester t) async {
  for (var i = 0; i < 6; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

/// How far the sheet keyed [key] scrolls, px: 0, all of it shows.
double _scrolls(WidgetTester t, String key) =>
    t.state<ScrollableState>(find.descendant(of: find.byKey(ValueKey(key)), matching: find.byType(Scrollable)).first).position.maxScrollExtent;

/// The open sheet closed.
Future<void> _close(WidgetTester t) async {
  t.state<NavigatorState>(find.byType(Navigator).last).pop();
  await _sheet(t);
}

String _text(WidgetTester t, String key) => t.widget<Text>(find.byKey(ValueKey(key))).data!;
List<int> _freqs(List<String> sent) => [for (final l in sent) if (l.startsWith('sdr freq ')) int.parse(l.substring(9))];

/// The lines of a recorded step fed to [s] as the app's router does.
void _into(SdrState s, Iterable<String> lines, {double t = 10}) {
  for (final l in lines) {
    if (l.startsWith('OK sdr bands ')) {
      s.bandsDone(int.parse(l.split(' ').last));
    } else if (l.startsWith('SDR')) {
      s.line(l.substring(0, l.indexOf(' ')), _json(l), t);
    }
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);
  tearDown(() {
    SdrState.onFpvAlert = null;
    SdrSession.onToast = null;
  });

  // ---------------------------------------------------------------- what each receiver hears

  test('a receiver from the state\'s line: the C5 (and a firmware with no r) its two ranges, the Pluto what the unit says of itself, and all it may be while it has said nothing', () {
    expect(SdrRecv.of(const {}), SdrRecv.c5);
    expect(SdrRecv.of(const {'r': 'c5', 'srcs': ['c5', 'pluto']}), SdrRecv.c5);
    final open = SdrRecv.of(const {'r': 'pluto', 'rx': [70, 6000], 'sps': [56, 40, 20, 10, 5, 3]});
    expect([open.pluto, open.lo, open.hi, open.spans], [true, 70, 6000, [56, 40, 20, 10, 5, 3]]);
    expect(open.words, '70 to 6000 MHz');
    final sold = SdrRecv.of(const {'r': 'pluto', 'rx': [325, 3800], 'sps': [20, 10, 5, 3]});
    expect([sold.lo, sold.hi, sold.spans], [325, 3800, [20, 10, 5, 3]]);
    for (final j in const <Map<String, dynamic>>[
      {'r': 'pluto'},
      {'r': 'pluto', 'rx': [0, 0], 'sps': <int>[]},
      {'r': 'pluto', 'rx': 'x', 'sps': 'y'},
    ]) {
      final r = SdrRecv.of(j);
      expect([r.pluto, r.lo, r.hi, r.spans], [true, 70, 6000, [56, 40, 20, 10, 5, 3]], reason: '$j');
    }
    expect(SdrRecv.c5.words, '2095 to 2715 and 4730 to 6000 MHz');
  });

  test('the Pluto\'s axis is its range, with no gap: every MHz there and back, the ends held; a frequency outside goes to the nearer end; its spans step one by one and stop at either end', () {
    const r = SdrRecv.anyPluto;
    for (final f in [70.0, 98.0, 2715.0, 3000.0, 4730.0, 6000.0]) {
      expect(r.axis(f), f);
      expect(r.fromAxis(f), f);
    }
    expect((r.axisLo, r.axisHi), (70.0, 6000.0));
    expect([r.axis(10), r.axis(7000), r.fromAxis(10), r.fromAxis(7000)], [70.0, 6000.0, 70.0, 6000.0]);
    expect([r.clamp(12), r.clamp(3000), r.clamp(9000)], [70, 3000, 6000]);
    expect([r.step(56, true), r.step(56, false), r.step(5, true), r.step(3, true), r.step(3, false)], [40, null, 3, null, 5]);
    expect([r.spanNear(80), r.spanNear(8), r.spanNear(4)], [56, 10, 5], reason: 'the C5\'s spans: the nearest it has');
    const sold = SdrRecv([(325, 3800)], [20, 10, 5, 3], pluto: true);
    expect([sold.hears(324), sold.hears(325), sold.hears(3800), sold.hears(3801)], [false, true, true, false]);
    // a drag across what would be the C5's gap: straight through it
    expect(sdrDragMhz(2700, 56000000, -100, 100, recv: r), 2756);
    expect(sdrDragMhz(2700, 80000000, -100, 100), 4795, reason: 'the C5\'s jumps it: 15 to 2715, 65 on from 4730');
  });

  test('the Recon\'s own lines: which receiver, what is on the USB-C, the range and spans of two units, its gain in dB, the band lists (26 of the C5\'s, 42 of the Pluto\'s, 23 of a narrower unit\'s), and each state in words', () {
    final s = SdrState();
    expect((s.pluto, s.canPluto, s.usbc), (false, false, ''), reason: 'nothing heard yet');
    _into(s, _step('the C5, off'));
    expect((s.pluto, s.canPluto, s.st, s.bands.length), (false, true, 'off', 26));
    expect(s.recv, SdrRecv.c5);
    _into(s, [_said('its receiver', 'off')]);
    expect((s.pluto, s.usbc, s.st, s.gain, s.gainMax), (true, 'off', 'off', -1, 71));
    expect(s.bands, isEmpty, reason: 'the C5\'s bands are not its');
    _into(s, [_said('its receiver', 'plug')]);
    expect((s.phaseText, s.usbc), ('No Pluto yet', 'none'));
    _into(s, [_said('plugged in', 'start')]);
    expect((s.phaseText, s.usbc), ('Setting up the Pluto', 'pluto'));
    _into(s, _step('plugged in'));
    expect((s.phaseText, s.mhz, s.tuneSpan, s.spanMhz, s.bands.length), ('Receiving', 2437, 56, 56, 42));
    expect([s.specMhz, s.specRate, s.spec!.length, s.flags], [2437, 56000000, 128, isEmpty]);
    expect(s.bands.first.id, 'fm');
    expect([for (final b in s.bands) if (b.sweep) b.id], ['uhf', 'fpv13', 'fpv33', 'cell6', 'cell18', 'cell35', 'low', 'mid', 'high', 'wifi5', 'cell21', 'cell23', 'cell25']);
    expect(s.bandById(sdrFpvScan), isNull, reason: 'the FPV scan is the C5\'s');
    _into(s, _step('FM'));
    expect((s.mhz, s.tuneSpan, s.specMhz, s.specRate), (98, 20, 98, 20000000));
    _into(s, _step('433'));
    expect((s.mhz, s.tuneSpan, s.gain, s.gainMax), (434, 5, 40, 73));
    _into(s, _step('a sweep'));
    expect((s.sweepBand, s.band, s.spanMhz, s.tuneSpan, s.specRate, s.sweep), (true, 'low', 930, 56, 930000000, true));
    expect(s.scanAt, inInclusiveRange(70, 1000));
    _into(s, _step('one that ends'));
    expect([s.recv.lo, s.recv.hi, s.recv.spans, s.bands.length], [325, 3800, [20, 10, 5, 3], 23]);
    expect([for (final b in s.bands) if (b.mhz < 325 || b.mhz > 3800 || (b.sweep && (b.lo < 325 || b.hi > 3800))) b.id], isEmpty);
    _into(s, _step('one without'));
    expect((s.phaseText, s.err), ('Failed', 'no AD936x radio in it'));
    _into(s, _step('back to the C5'));
    expect((s.pluto, s.recv, s.running, s.specMhz), (false, SdrRecv.c5, true, 2437));
  });

  test('a spectrum wider than 2147 MHz (OVER 3 GHZ: 3000) reads as any other', () {
    final s = SdrState();
    _into(s, [_run(4500, 56, more: {'band': 'high', 'bname': 'OVER 3 GHZ', 'span': 3000, 'sw': 1}), _Air(4500, 3000, const [(5790, 60, 150, 1)], sweep: true).next(all: true)]);
    expect((s.specRate, s.rows.single.lo, s.rows.single.hi), (3000000000, 3000.0, 6000.0));
  });

  test('another receiver: the last one\'s bands, marks and spectrum go and the bands are asked for again, once; the waterfall keeps its rows, each where it was tuned; the same receiver\'s next line changes nothing', () {
    final s = SdrState();
    var asked = 0;
    s.onReceiver = () => asked++;
    _into(s, _step('the C5, off'));
    _into(s, [
      'SDRS {"r":"c5","seq":1,"f":5732,"sr":40000000,"n":4,"det":1,"fl":60,"d":"${base64.encode([60, 62, 150, 61])}","fx":[{"k":"fpv","f":5732,"l":"R3","db":30,"w":16}]}',
    ]);
    expect((asked, s.flags.length, s.rows.length), (0, 1, 1), reason: 'its first line is no change');
    _into(s, [_said('its receiver', 'off')]);
    expect(asked, 1);
    expect([s.bands, s.flags, s.spec, s.peak, s.specMhz], [isEmpty, isEmpty, null, null, 0]);
    expect((s.rows.length, s.rows.single.mhz), (1, 5732));
    _into(s, [..._step('plugged in'), ..._step('FM')]);
    expect((asked, s.bands.length), (1, 42));
    _into(s, _step('back to the C5'));
    expect((asked, s.bands.length), (2, 0));
    // another board: nothing of the last one is known
    s.clear();
    expect((s.recv, s.canPluto, s.usbc), (SdrRecv.c5, false, ''));
  });

  test('the Pluto\'s verbs as the Recon reads them', () {
    expect([SdrCmd.source(true), SdrCmd.source(false), SdrCmd.goTo(98, 20), SdrCmd.goTo(1300, 0)], ['sdr source pluto', 'sdr source c5', 'sdr goto 98 20', 'sdr goto 1300']);
  });

  // ---------------------------------------------------------------- the places

  test('SHORTCUTS\' places by receiver: the C5\'s as they were, at 80 MHz; the Pluto\'s in three pages where its sweeps turn, only what the unit hears, each at a span it has', () {
    expect([for (final (section, places) in sdrPlacesOf(SdrRecv.c5).single) (section, [for (final p in places) (p.$1, p.$2)])].toString(), sdrPlaces.toString());
    expect({for (final (_, places) in sdrPlacesOf(SdrRecv.c5).single) for (final p in places) p.$3}, {80});
    final pages = sdrPlacesOf(SdrRecv.anyPluto);
    expect(pages.length, sdrPlacePages.length);
    List<String> names(int page, String section) => [for (final (s, places) in pages[page]) if (s == section) for (final p in places) p.$1];
    expect([for (final (s, _) in pages[0]) s], ['RADIO', 'SAFETY', 'REMOTES', 'CELL']);
    expect([for (final (s, _) in pages[1]) s], ['SKY', 'CELL', 'FPV', 'BLUETOOTH', 'WI-FI 2.4']);
    expect([for (final (s, _) in pages[2]) s], ['CELL', 'FPV', 'WI-FI 5', 'OTHER']);
    expect(names(0, 'REMOTES'), ['KEYFOBS', 'ISM 433', 'ISM 868', 'ISM 915']);
    expect(names(1, 'CELL'), ['CELL 1.8', 'CELL 1.9', 'B1 / B66', 'B40', 'n41 LOW', 'n41 HIGH'], reason: 'its own and the C5\'s together, by frequency');
    expect(names(2, 'FPV'), ['FPV 3.3', 'FPV L', 'FPV LOW', 'FPV 5.8', 'FPV HIGH']);
    final all = {for (final page in pages) for (final (_, places) in page) for (final p in places) p.$1};
    expect(all.length, 21 + 23, reason: 'every place once, its own and the C5\'s');
    expect(all, isNot(contains('2.4 RANGE')), reason: 'the C5\'s ranges are not places on a Pluto');
    // one that ends at 3800 and starts at 325: no FM, no 5 GHz; its pages may be shorter, none has a section with nothing in it
    const sold = SdrRecv([(325, 3800)], [20, 10, 5, 3], pluto: true);
    final some = sdrPlacesOf(sold);
    for (final page in some) {
      for (final (section, places) in page) {
        expect(places, isNotEmpty, reason: section);
        for (final (name, mhz, _) in places) {
          expect(sold.hears(mhz), isTrue, reason: name);
        }
      }
    }
    expect([for (final (_, places) in some[0]) for (final p in places) p.$1], isNot(contains('FM RADIO')));
    expect([for (final (_, places) in some[2]) for (final p in places) p.$1], ['CELL 3.5', 'CELL 3.7', 'FPV 3.3']);
  });

  test('the place the view is on: the nearest whose span holds it; on the C5 80 MHz of it, as before', () {
    const r = SdrRecv.anyPluto;
    expect([for (final f in [98.0, 106.0, 110.0, 434.0, 437.0, 1090.0, 1300.0, 2437.0, 4200.0]) sdrPlaceAt(f, recv: r)], ['FM RADIO', 'FM RADIO', null, 'ISM 433', null, 'ADS-B', 'FPV 1.3', 'WI-FI 6', null]);
    expect([for (final f in [2437.0, 2405.0, 98.0, 4000.0]) sdrPlaceAt(f)], ['WI-FI 6', '2.4 RANGE', null, null]);
    expect([for (final f in [70, 999, 1000, 2999, 3000, 6000]) sdrPlacePage(f)], [0, 0, 1, 1, 2, 2]);
  });

  test('SWEEP\'s range for where the view is; on a unit that lacks one, the nearest it has; none before its bands are known', () {
    SdrBand b(String id) => SdrBand(0, id, id, 0, const [], sweep: true);
    final all = [b('fm'), b('low'), b('mid'), b('high')];
    expect([for (final f in [98.0, 999.0, 1000.0, 2437.0, 3000.0, 5800.0]) sdrSweepAt(f, all)], ['low', 'low', 'mid', 'mid', 'high', 'high']);
    expect(sdrSweepAt(5800, [b('low'), b('mid')]), 'mid');
    expect(sdrSweepAt(98, const []), isNull);
  });

  // ---------------------------------------------------------------- the session

  test('the receiver changed: sdr source, and the spectra again while on view; FPV stays on beside the Pluto and goes off first when the C5 is taken back', () async {
    final sent = <String>[];
    final s = SdrState();
    final link = FakeBackend();
    final x = SdrSession(s, send: (l) async { sent.add(l); return true; }, link: () => link);
    addTearDown(x.dispose);
    Fpv.I.attach(link);
    final toasts = <String>[];
    SdrSession.onToast = toasts.add;
    List<String> took() { final l = [...sent]; sent.clear(); return l; }
    _into(s, _step('the C5, off'));
    final view = Object();
    x.show(view, true);
    // off: the receiver alone
    await x.setSource(true);
    expect(took(), ['sdr source pluto']);
    await x.setSource(false);
    expect(took(), isEmpty, reason: 'it is the C5 still: the Recon has not said another');
    _into(s, [_said('its receiver', 'off')]);
    expect(took(), ['sdr bands'], reason: 'the other receiver\'s bands');
    await x.setSource(true);
    expect(took(), isEmpty, reason: 'already');
    // on, with FPV on the same Recon: both
    Fpv.I.setEnabled(true);
    expect(Fpv.I.enabled, isTrue);
    await x.setOn(true);
    expect(took(), ['sdr on 30', 'sdr stream 4', 'sdr bands']);
    expect([Fpv.I.enabled, toasts], [true, isEmpty], reason: 'the C5 is not the Pluto\'s');
    Fpv.I.setEnabled(false);
    Fpv.I.setEnabled(true);
    expect([x.on, toasts], [true, isEmpty], reason: 'nor does FPV switch it off');
    // back to the C5: FPV off first
    await x.setSource(false);
    expect(Fpv.I.enabled, isFalse);
    expect(toasts, [fpvOffForSdr]);
    expect(took(), ['sdr source c5', 'sdr stream 4']);
    _into(s, _step('back to the C5'));
    expect(took(), ['sdr bands']);
    // on the C5 again the two contend as before
    Fpv.I.setEnabled(true);
    expect((x.on, toasts.last), (false, sdrOffForFpv));
    Fpv.I.setEnabled(false);
    x.show(view, false);
  });

  // ---------------------------------------------------------------- the view

  /// The view alone on a phone with a Recon that has both receivers, the C5 in use and off.
  Future<(Board, FakeBackend)> open(WidgetTester t, {Size size = _phone}) async {
    _size(t, size, ratio: 2);
    var now = 1000.0;
    final b = Board(clock: () => now += 0.01);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    for (final l in _step('the C5, off')) {
      b.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    fake.take();
    return (b, fake);
  }

  Future<void> feed(WidgetTester t, Board b, Iterable<String> lines) async {
    for (final l in lines) {
      b.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
  }

  testWidgets('a Recon with no second receiver has no SOURCE, on the OFF card or in OPTIONS, and says SDR', (t) async {
    final (b, _) = await open(t);
    final old = _json(_said('the C5, off', 'off'))..remove('srcs')..remove('r');
    await feed(t, b, ['SDR ${jsonEncode(old)}']);
    expect(find.byKey(const ValueKey('sdr-source')), findsNothing);
    expect(_text(t, 'sdr-who'), 'SDR');
    await t.tap(find.text('OPTIONS'));
    await t.pumpAndSettle();
    expect(find.byKey(const ValueKey('sdr-options')), findsOneWidget);
    expect(find.byKey(const ValueKey('sdr-source')), findsNothing);
    expect(find.text('SOURCE'), findsNothing);
    await _done(t);
  });

  testWidgets('the OFF card\'s SOURCE: Pluto asks the Recon for it, the card says what it hears and that scanning goes on, its bands are asked for; Turn on holds it like the C5', (t) async {
    final (b, fake) = await open(t);
    expect(find.textContaining('Wi-Fi scanning pauses while it is on'), findsOneWidget);
    expect(t.widget<Seg<bool>>(find.byKey(const ValueKey('sdr-source'))).value, isFalse);
    await t.tap(find.text('PLUTO'));
    await t.pump();
    expect(fake.take(), ['sdr source pluto']);
    expect(t.widget<Seg<bool>>(find.byKey(const ValueKey('sdr-source'))).value, isFalse, reason: 'the C5 until the Recon says the Pluto');
    await feed(t, b, [_said('its receiver', 'off')]);
    expect(fake.take(), ['sdr bands']);
    expect(t.widget<Seg<bool>>(find.byKey(const ValueKey('sdr-source'))).value, isTrue);
    expect(_text(t, 'sdr-who'), 'PLUTO');
    expect(find.text('70 to 6000 MHz, from a PlutoSDR on the Recon\'s display USB-C. Scanning and FPV go on while it is on.'), findsOneWidget);
    await feed(t, b, _plutoBands);
    await t.tap(find.text('Turn on'));
    await t.pump();
    expect(fake.take(), ['sdr on 30', 'sdr stream 4']);
    await t.pump(const Duration(seconds: 10));
    expect(fake.take(), ['sdr on 30'], reason: 'held as the C5 is');
    await _done(t);
    expect(fake.take(), ['sdr stream off', 'sdr off']);
  });

  testWidgets('nothing to hear with: what is on the USB-C and what to do, the C5 one tap away; while it is set up an empty pane with no words; one that does not work says why; plugged in again, its spectrum', (t) async {
    final (b, fake) = await open(t);
    await feed(t, b, [_said('its receiver', 'off'), ..._plutoBands]);
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final (what, head, words) in const [
      ('none', 'NO PLUTO YET', 'Its data port (SLAVE) goes to the Recon\'s display USB-C, a 5 V charger to its other port. It takes about 30 seconds to start.'),
      ('pc', 'A COMPUTER IS ON THE USB-C', 'Unplug it from the Recon\'s display: the Pluto goes there.'),
      ('dfu', 'THE PLUTO WAITS FOR AN UPDATE', 'Unplug it, then plug it in again without holding its button.'),
      ('node', 'A MESH DETECT IS ON THE USB-C', 'Unplug it, then plug the Pluto in.'),
      ('other', 'NOT A PLUTO ON THE USB-C', 'Unplug it, then plug the Pluto in.'),
      ('a word from a newer Recon', 'NO PLUTO YET', 'Its data port (SLAVE) goes to the Recon\'s display USB-C, a 5 V charger to its other port. It takes about 30 seconds to start.'),
    ]) {
      await feed(t, b, [_said('its receiver', 'plug', {'usbc': what})]);
      expect(find.text(head), findsOneWidget, reason: what);
      expect(find.text(words), findsOneWidget, reason: what);
      expect(_text(t, 'sdr-phase'), 'NO PLUTO');
      expect(find.text('Use the C5'), findsOneWidget);
    }
    await feed(t, b, [_said('plugged in', 'start')]);
    expect(find.byKey(const ValueKey('sdr-coming')), findsOneWidget);
    expect(find.byKey(const ValueKey('sdr-state-card')), findsNothing, reason: 'no words while it is set up');
    expect(_text(t, 'sdr-phase'), 'ON');
    await feed(t, b, [_said('one without', 'fail')]);
    expect(find.text('THE PLUTO DOES NOT WORK'), findsOneWidget);
    expect(find.text('No AD936x radio in it. The Recon keeps trying.'), findsOneWidget);
    expect(find.text('Try again'), findsNothing, reason: 'the Recon tries again by itself');
    await feed(t, b, _step('plugged in'));
    expect(find.byKey(const ValueKey('sdr-state-card')), findsNothing);
    expect(find.byKey(const ValueKey('sdr-spectrum')), findsOneWidget);
    expect(_text(t, 'sdr-phase'), 'RECEIVING');
    // pulled out: its last spectrum gives way to the card; the C5 from there
    await feed(t, b, _step('pulled out'));
    fake.take();
    await t.tap(find.text('Use the C5'));
    await t.pump();
    expect(fake.take(), ['sdr source c5', 'sdr stream 4']);
    await feed(t, b, _step('back to the C5'));
    expect(fake.take(), ['sdr bands']);
    expect((_text(t, 'sdr-who'), _text(t, 'sdr-phase')), ('SDR', 'RECEIVING'));
    expect(find.text('SCAN FPV'), findsOneWidget);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('receiving: PLUTO in the title, its spans and its gain in dB in OPTIONS, the receiver on their top row, its panel with the range; no WATCH and no SCAN FPV, its bands known or not', (t) async {
    final (b, fake) = await open(t);
    await feed(t, b, [_said('its receiver', 'off')]);
    await t.tap(find.text('Turn on'));
    await t.pump();
    await feed(t, b, [_run(2437, 56), _Air(2437, 56, const [(2437, 18, 150, 1)]).next()]);
    expect((_text(t, 'sdr-who'), _text(t, 'sdr-title')), ('PLUTO', 'MANUAL'));
    expect(find.text('SCAN FPV'), findsNothing, reason: 'its bands not known yet');
    expect(find.text('WATCH'), findsNothing);
    await feed(t, b, _plutoBands);
    expect(find.text('SCAN FPV'), findsNothing);
    expect(find.text('SWEEP'), findsOneWidget);
    fake.take();
    await t.tap(find.text('OPTIONS'));
    await t.pumpAndSettle();
    final sheet = find.byKey(const ValueKey('sdr-options'));
    final rows = [for (final w in t.widgetList<Text>(find.descendant(of: sheet, matching: find.byType(Text)))) w.data];
    expect(rows.indexOf('SOURCE'), lessThan(rows.indexOf('SPAN  MHZ')));
    expect(rows, containsAll(['GAIN  DB', 'PLUTOSDR', '70 - 6000 MHZ']));
    expect(rows, isNot(contains('HOP SPEED')));
    expect(find.textContaining('its transmitter is switched off'), findsOneWidget);
    final span = t.widget<Seg<int>>(find.descendant(of: sheet, matching: find.byType(Seg<int>)).first);
    expect([[for (final i in span.items) i.$1], span.value], [[56, 40, 20, 10, 5, 3], 56]);
    await t.tap(find.descendant(of: sheet, matching: find.text('10')));
    await t.pump();
    expect(fake.take(), ['sdr rate 10']);
    await t.tap(find.descendant(of: sheet, matching: find.text('C5')));
    await t.pump();
    expect(fake.take(), ['sdr source c5', 'sdr stream 4']);
    await feed(t, b, _step('back to the C5'));
    await t.pumpAndSettle();
    expect(find.descendant(of: sheet, matching: find.text('ESP-SDR')), findsOneWidget, reason: 'the open sheet is the C5\'s now');
    expect(find.descendant(of: sheet, matching: find.text('80')), findsOneWidget);
    await _done(t);
  });

  testWidgets('a unit that hears 325 to 3800 MHz, 20 at once: its spans, its places, and TUNE says so', (t) async {
    final (b, fake) = await open(t);
    await feed(t, b, [_said('its receiver', 'off')]);
    await t.tap(find.text('Turn on'));
    await feed(t, b, _step('one that ends'));
    fake.take();
    await t.tap(find.text('TUNE'));
    await t.pumpAndSettle();
    expect(find.text('The Pluto receives 325 to 3800 MHz. A frequency outside that is tuned to the nearest edge.'), findsOneWidget);
    await t.enterText(find.byType(TextField), '98');
    await t.tap(find.widgetWithText(TextButton, 'Tune'));
    await t.pumpAndSettle();
    expect(fake.take(), ['sdr freq 325']);
    await t.tap(find.text('SHORTCUTS'));
    await t.pumpAndSettle();
    await t.tap(find.text('UNDER 1 GHZ'));
    await t.pumpAndSettle();
    expect(find.text('FM RADIO'), findsNothing);
    await t.tap(find.text('ISM 915'));
    await t.pumpAndSettle();
    expect(fake.take(), ['sdr goto 915 20', 'sdr stream 4'], reason: '40 MHz wanted: the widest this one has');
    await _done(t);
  });

  testWidgets('SHORTCUTS on the Pluto: opened on the page the view is in, the place it is on lit; a tap goes there in one verb at the place\'s span and the sheet closes; the Recon\'s OK moves the view at once', (t) async {
    final (b, fake) = await open(t);
    await feed(t, b, [_said('its receiver', 'off'), ..._plutoBands]);
    await t.tap(find.text('Turn on'));
    await feed(t, b, [_run(2437, 56), _Air(2437, 56, const [(2437, 18, 150, 1)]).next()]);
    fake.take();
    await t.tap(find.text('SHORTCUTS'));
    await t.pumpAndSettle();
    expect(t.widget<Seg<int>>(find.byKey(const ValueKey('sdr-places-page'))).value, 1);
    Color chip(String name) => t.widget<Material>(find.byKey(ValueKey('sdr-place-$name'))).color!;
    expect(chip('WI-FI 6'), isNot(C.bg), reason: 'lit: where it is');
    expect(chip('WI-FI 1'), C.bg);
    await t.tap(find.text('UNDER 1 GHZ'));
    await t.pumpAndSettle();
    await t.tap(find.text('FM RADIO'));
    await t.pumpAndSettle();
    expect(fake.take(), ['sdr goto 98 20', 'sdr stream 4']);
    expect(find.byKey(const ValueKey('sdr-shortcuts')), findsNothing);
    await feed(t, b, ['OK sdr goto 98']);
    expect(b.ctl.sdr.mhz, 98);
    await feed(t, b, _step('FM').where((l) => l.startsWith('SDR')));
    expect(_text(t, 'sdr-freq'), '98');
    await t.tap(find.text('SHORTCUTS'));
    await t.pumpAndSettle();
    expect(chip('FM RADIO'), isNot(C.bg));
    await t.tap(find.text('1 TO 3 GHZ'));
    await t.pumpAndSettle();
    await t.tap(find.text('FPV 1.3'));
    await t.pumpAndSettle();
    expect(fake.take(), ['sdr goto 1300', 'sdr stream 4'], reason: 'as wide as it goes');
    await _done(t);
  });

  testWidgets('a drag scrolls the Pluto straight across its range: through what the C5 has no ears for, to its two ends and no further; a pinch steps its spans; TUNE takes any MHz it hears', (t) async {
    final (b, fake) = await open(t);
    await feed(t, b, [_said('its receiver', 'off'), ..._plutoBands]);
    await t.tap(find.text('Turn on'));
    Future<void> at(int f, [int span = 56]) => feed(t, b, [_run(f, span), _Air(f, span, const []).next()]);
    await at(2700);
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final ppm = (spec.width - SdrPlot.left - SdrPlot.right) / 56;
    Future<void> drag(int steps, double mhz) async {
      fake.take();
      final g = await t.startGesture(spec.center);
      for (var k = 0; k < steps; k++) {
        await g.moveBy(Offset(-mhz * ppm, 0));
        await t.pump(const Duration(milliseconds: 50));
      }
      await g.up();
      await t.pump(const Duration(milliseconds: 300));
    }

    await drag(30, 2);
    final up = _freqs(fake.take());
    expect(up.where((f) => f > 2715), isNotEmpty);
    expect(up.last, 2760, reason: '60 MHz on from 2700, no gap');
    await at(90);
    await drag(20, -2);
    expect(_freqs(fake.take()).reduce(math.min), 70);
    expect(_text(t, 'sdr-freq'), '70');
    await at(5990);
    await drag(20, 2);
    expect(_freqs(fake.take()).reduce(math.max), 6000);
    // two fingers apart: the next span down, from what the Recon has
    Future<List<String>> pinch(double by) async {
      fake.take();
      final g1 = await t.startGesture(spec.center - const Offset(40, 0), pointer: 11), g2 = await t.startGesture(spec.center + const Offset(40, 0), pointer: 12);
      await g1.moveBy(Offset(-by, 0));
      await g2.moveBy(Offset(by, 0));
      await t.pump();
      await g1.up();
      await g2.up();
      await t.pump(const Duration(milliseconds: 300));
      return [for (final l in fake.take()) if (l.startsWith('sdr rate')) l];
    }

    await at(434);
    expect(await pinch(40), ['sdr rate 40']);
    await at(434, 5);
    expect(await pinch(40), ['sdr rate 3']);
    await at(434, 3);
    expect(await pinch(40), isEmpty, reason: 'its narrowest');
    expect(await pinch(-30), ['sdr rate 5']);
    await t.tap(find.text('TUNE'));
    await t.pumpAndSettle();
    expect(find.text('The Pluto receives 70 to 6000 MHz. A frequency outside that is tuned to the nearest edge.'), findsOneWidget);
    await t.enterText(find.byType(TextField), '88');
    await t.tap(find.widgetWithText(TextButton, 'Tune'));
    await t.pumpAndSettle();
    expect(fake.take(), ['sdr freq 88'], reason: 'under 100 MHz too');
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('SWEEP, the strip\'s last action on the Pluto: the widest there is of where the view is, lit while the Recon says a sweep; Prev and Next to the range under and over it; off, back to where it was', (t) async {
    final (b, fake) = await open(t);
    await feed(t, b, [_said('its receiver', 'off')]);
    await t.tap(find.text('Turn on'));
    await feed(t, b, [_run(434, 5), _ism433().next()]);
    fake.take();
    Future<List<String>> tap(String label) async {
      await t.tap(find.text(label), warnIfMissed: false);
      await t.pump();
      return fake.take();
    }

    Color colour() => t.widget<Icon>(find.byIcon(Ph.arrowsOutLineHorizontal)).color!;
    expect(await tap('SWEEP'), isEmpty, reason: 'its bands are not known yet');
    await feed(t, b, _plutoBands);
    expect(colour(), C.text);
    expect(await tap('SWEEP'), ['sdr band low', 'sdr stream 4']);
    expect(colour(), C.text, reason: 'off until the Recon says the sweep');
    await feed(t, b, [_sweeping('low'), _low().next()]);
    expect(colour(), C.cyan);
    expect(_text(t, 'sdr-title'), 'UNDER 1 GHZ');
    expect(find.text('70 - 1000'), findsOneWidget);
    expect(await tap('PREV'), isEmpty, reason: 'the lowest');
    expect(await tap('NEXT'), ['sdr band mid', 'sdr stream 4']);
    await feed(t, b, [_sweeping('mid'), _Air(2000, 2000, const [], sweep: true).next()]);
    expect(await tap('NEXT'), ['sdr band high', 'sdr stream 4']);
    await feed(t, b, [_sweeping('high'), _Air(4500, 3000, const [], sweep: true).next()]);
    expect(await tap('NEXT'), isEmpty, reason: 'the highest');
    expect(await tap('PREV'), ['sdr band mid', 'sdr stream 4']);
    // off: where it was, its span and bins
    expect(await tap('SWEEP'), ['sdr freq 434', 'sdr rate 5', 'sdr bins 1024', 'sdr stream 4']);
    await feed(t, b, [_run(434, 5), _ism433().next()]);
    expect(colour(), C.text);
    // a sweep started on the Recon's own screen: nothing to go back to, Wi-Fi 2.4 as wide as it goes
    await feed(t, b, [_sweeping('cell18')]);
    expect(colour(), C.cyan);
    expect([await tap('PREV'), await tap('NEXT')], [isEmpty, isEmpty], reason: 'not one of the three');
    expect(await tap('SWEEP'), ['sdr freq 2437', 'sdr rate 56', 'sdr stream 4']);
    // a band's channels step as they do on the C5
    await feed(t, b, [_run(2442, 56, more: {'band': 'wifi24', 'bname': 'WI-FI 2.4', 'nch': 14})]);
    expect(await tap('NEXT'), ['sdr ch +']);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('FPV\'s page off: with the Pluto as the SDR it says nothing of the SDR going off', (t) async {
    _size(t, _phone, ratio: 2);
    final rig = _Rig();
    await t.runAsync(rig.up);
    addTearDown(rig.down);
    Widget page() => MaterialApp(theme: buildTheme(), home: const Scaffold(body: FpvView()));
    rig.feed(_step('the C5, off'));
    await t.pumpWidget(page());
    await t.pump();
    Fpv.I.setEnabled(false);
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('FPV is off: the C5 scans Wi-Fi. On, it runs the 5.8 GHz receiver instead, and the SDR goes off.'), findsOneWidget);
    rig.feed([_said('its receiver', 'off')]);
    await t.pumpWidget(const SizedBox());
    await t.pumpWidget(page());
    await t.pump();
    Fpv.I.setEnabled(false);
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('FPV is off: the C5 scans Wi-Fi. On, it runs the 5.8 GHz receiver instead.'), findsOneWidget);
    await _done(t);
  });

  for (final (size, name) in const [(_phone, 'phone'), (_small, 'small'), (_desk, 'desktop')]) {
    testWidgets('pictures, $name (${size.width.round()} x ${size.height.round()}): the Pluto\'s states in the app\'s own frame', (t) async {
      _size(t, size, ratio: size == _desk ? 1 : 2);
      final rig = _Rig();
      await t.runAsync(rig.up);
      addTearDown(rig.down);
      Future<void> shot(String what) => _snap(t, 'pluto-$name-$what', ratio: size == _desk ? 1 : 2);

      rig.feed([..._step('the C5, off')]);
      await t.pumpWidget(_shell());
      await t.pump();
      await _art(t);
      await shot('01-off-c5');
      rig.feed([_said('its receiver', 'off'), ..._plutoBands]);
      await t.pump(const Duration(milliseconds: 300));
      await shot('02-off-pluto');
      await t.tap(find.text('Turn on'));
      await t.pump(const Duration(milliseconds: 300));
      for (final what in ['none', 'pc', 'dfu', 'node', 'other']) {
        rig.feed([_said('its receiver', 'plug', {'usbc': what})]);
        await t.pump(const Duration(milliseconds: 300));
        if (what == 'none' || size != _desk) await shot('03-plug-$what');
      }
      rig.feed([_said('one without', 'fail')]);
      await t.pump(const Duration(milliseconds: 300));
      await shot('04-fail');
      rig.feed([_said('plugged in', 'start')]);
      await t.pump(const Duration(milliseconds: 300));
      await shot('05-start');

      Future<void> air(_Air a, String state, {int rows = 260}) async {
        rig.feed([state]);
        for (var k = 0; k < rows; k++) {
          rig.feed([a.next()]);
          if (k % 40 == 39) await t.pump(const Duration(milliseconds: 250));
        }
        rig.feed([a.next(all: true)]);
        await t.pump(const Duration(milliseconds: 300));
      }

      await air(_ism433(), _run(434, 5), rows: 60);
      await shot('06-433');
      await air(_adsb(), _run(1090, 5), rows: 60);
      await shot('07-adsb');
      await air(_fm(), _run(98, 20));
      await shot('08-fm');
      if (size != _desk) {
        await t.tap(find.text('SHORTCUTS'));
        await _sheet(t);
        for (final (k, page) in const ['UNDER 1 GHZ', '1 TO 3 GHZ', 'OVER 3 GHZ'].indexed) {
          await t.tap(find.text(page));
          await _sheet(t);
          expect(_scrolls(t, 'sdr-shortcuts'), 0, reason: '$page is whole on the sheet');
          await shot('09-shortcuts-${k + 1}');
        }
        await _close(t);
        await t.tap(find.text('OPTIONS'));
        await _sheet(t);
        if (size == _phone) expect(_scrolls(t, 'sdr-options'), 0, reason: 'OPTIONS is whole on a phone');
        await shot('11-options');
        await _close(t);
      }
      await air(_low(), _sweeping('low'), rows: 120);
      await shot('12-sweep');
      rig.feed([..._step('back to the C5'), ..._c5Bands]);
      await t.pump(const Duration(milliseconds: 300));
      await shot('13-c5');
      if (size != _desk) {
        await t.tap(find.text('OPTIONS'));
        await _sheet(t);
        if (size == _phone) expect(_scrolls(t, 'sdr-options'), 0, reason: 'nor the C5\'s, with the receiver to pick');
        await shot('14-c5-options');
        await _close(t);
      }
      expect(t.takeException(), isNull);
      await _done(t);
    });
  }
}
