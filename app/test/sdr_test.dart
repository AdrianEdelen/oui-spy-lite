// SDR (views/sdr_view.dart, data/sdr.dart): ESP-SDR on the Recon's C5 as its firmware prints it
// (test/sdr_console.txt: lines its own SDR code printed, run on a computer against a simulated
// ESP-SDR) and as the newer lines add to it (flags, the 5.8 monitor's sweep, the BLE band, WATCH;
// synthetic lines in the same formats), the verbs the view sends, and the view on a phone and on
// a desktop: the smooth scroll along the spectrum (live retunes, the glide, the waterfall's
// history moving with the frequency), pinch for the span, the flags and their WATCH in the label
// lane over the plot, the alert's minute a channel, SHORTCUTS and OPTIONS (HOP SPEED on the FPV
// scan, the SDR off at its end), SCAN FPV, the scan line, ESP-SDR missing, the receiver on USB, a
// failure, the full screen (the session streaming on through it). With SDR_PNG_DIR set, each
// state is saved there as a PNG in the app's own fonts, at phone size (412 x 915) and desktop
// size (1440 x 900), in the app's own frame; the full screen upright and on its side at the
// phone's own pixels (2.625 a point).
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/app_front.dart';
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
  FakeBackend({this.now});
  @override
  final console = Console();
  final sent = <String>[];

  /// When each line went (the test's clock), when [now] is given.
  final at = <DateTime>[];
  final DateTime Function()? now;
  @override
  String get label => 'fake';
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    if (now != null) at.add(now!());
    return true;
  }

  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

/// The firmware's lines, in order.
List<String> _console() => File('test/sdr_console.txt').readAsLinesSync().where((l) => l.isNotEmpty && !l.startsWith('#')).toList();

/// The lines up to the FPV R1 state (the Wi-Fi band view), and from it on.
(List<String>, List<String>) _split(List<String> all) {
  final i = all.indexWhere((l) => l.startsWith('SDR {') && l.contains('"band":"fpvr"'));
  return (all.sublist(0, i), all.sublist(i));
}

// ------------------------------------------------------------------ synthetic lines

/// The band list as the newer firmware prints it: the console's bands, with BLE (its 40
/// channels in frequency order) after Wi-Fi 2.4 and the 5.8 monitor (a sweep) after the FPV
/// bands ([mon58]), a 5 GHz Wi-Fi sweep ([wifi5]) when asked, then `OK sdr bands n`.
List<String> _bands({bool mon58 = true, bool wifi5 = false}) {
  final old = [for (final l in _console()) if (l.startsWith('SDRBAND ')) jsonDecode(l.substring(8)) as Map<String, dynamic>];
  final ble = <List<Object>>[
    ['37', 2402],
    for (var c = 0; c <= 10; c++) ['$c', 2404 + 2 * c],
    ['38', 2426],
    for (var c = 11; c <= 36; c++) ['$c', 2428 + 2 * (c - 11)],
    ['39', 2480],
  ];
  final list = <Map<String, dynamic>>[
    old[0],
    {'id': 'ble', 'name': 'BLE', 'f': 2441, 'rc': 0, 'ch': ble},
    ...old.sublist(1, 5),
    if (wifi5) {'id': 'wifi5', 'name': 'WI-FI 5', 'f': 5525, 'rc': 0, 'ch': <Object>[], 'sw': 1, 'lo': 5150, 'hi': 5900},
    ...old.sublist(5, 11),
    if (mon58) {'id': 'mon58', 'name': '5.8 MONITOR', 'f': 5795, 'rc': 0, 'ch': <Object>[], 'sw': 1, 'lo': 5640, 'hi': 5950},
    ...old.sublist(11),
  ];
  return [
    for (final (i, b) in list.indexed) 'SDRBAND ${jsonEncode({...b, 'i': i})}',
    'OK sdr bands ${list.length}',
  ];
}

/// An SDR state line; [span], [sw], [fx], [wch] and [r] only when given, as the firmware adds them.
String _state({
  String st = 'run',
  String band = 'wifi24',
  String bname = 'WI-FI 2.4',
  String ch = 'ALL',
  int chi = 0,
  int nch = 14,
  int f = 2442,
  int rc = 0,
  int rate = 80000000,
  int? span,
  bool sw = false,
  int fx = 0,
  String wch = '',
  int stream = 4,
  int slot = 0,
  int card = 2,
  int usb = 0,
  String err = '',
  String? r,
  int? hop,
  int? fpvscan,
  int? pass,
}) =>
    'SDR {${r == null ? '' : '"r":"$r",'}"st":"$st","on":1,"by":2,"band":"$band","bname":"$bname","ch":"$ch","chi":$chi,"nch":$nch,'
    '"f":$f,"rc":$rc,"rate":$rate,"bins":1024,"gain":-1,"gmax":84,"det":"max","hold":1,"bw":0,"lock":1,"slot":$slot,"card":$card,'
    '"fps":200,"bad":0,"usb":$usb,"stream":$stream,"inst":-1,"err":"$err"${span == null ? '' : ',"span":$span'}${sw ? ',"sw":1' : ''}'
    '${fx == 0 ? '' : ',"fx":$fx'}${wch.isEmpty ? '' : ',"wch":"$wch"'}${pass == null ? '' : ',"pass":$pass'}'
    '${hop == null ? '' : ',"hop":$hop'}${fpvscan == null ? '' : ',"fpvscan":$fpvscan'}}';

/// The 5.8 FPV scan's state as the newer Recon firmware says it: its hop (frames a step), fpvscan,
/// its pass (ms).
String _scanState({int hop = 8, int pass = 1500, int fx = 2}) =>
    _state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: fx, hop: hop, fpvscan: 1, pass: pass);

/// A spectrum as the Recon sends it: 128 bins of [sr] Hz around [f] MHz, noise a little over
/// the floor [fl], and signals (centre MHz, width MHz, level code) on it; [fx] its flags; [part]:
/// a sweep's pass still filling in; [at] and [pms] (a sweep, the newer firmware): where its scan
/// is and how long a pass takes.
String _sdrs(int seq, {int f = 2442, int sr = 80000000, int fl = 60, List<(double, double, int)> sig = const [], List<Object> fx = const [], bool sw = false, bool part = false, int? at, int? pms, String? r}) {
  final d = List<int>.generate(128, (i) {
    final mhz = f - sr / 2e6 + (i + 0.5) * sr / 1e6 / 128;
    var v = fl + 2 + (i * 7 + seq * 13) % 5;
    for (final (c, w, lvl) in sig) {
      final dd = (mhz - c).abs();
      if (dd <= w / 2) {
        v = math.max(v, lvl - (i * 3 + seq) % 6);
      } else if (dd <= w / 2 + sr / 1e6 / 128 * 2) {
        v = math.max(v, lvl - 34);
      }
    }
    return v.clamp(0, 255);
  });
  return 'SDRS {${r == null ? '' : '"r":"$r",'}"seq":$seq,"f":$f,"sr":$sr,"n":128,"det":1,"fl":$fl,"d":"${base64.encode(d)}"'
      '${sw ? ',"sw":1' : ''}${part ? ',"part":1' : ''}${at == null ? '' : ',"at":$at'}${pms == null ? '' : ',"pms":$pms'}'
      '${fx.isEmpty ? '' : ',"fx":${jsonEncode(fx)}'}}';
}

// Wi-Fi 2.4 busy on 1, 6 and 11, a BLE advertiser on 37; flagged: Wi-Fi 6, BLE 37
const _wifiSig = [(2412.0, 18.0, 128), (2437.0, 18.0, 150), (2462.0, 18.0, 120), (2402.0, 1.5, 136)];
const _wifiFx = [
  {'k': 'wifi', 'f': 2437, 'l': '6', 'db': 30, 'w': 20},
  {'k': 'ble', 'f': 2402, 'l': '37', 'db': 18, 'w': 2},
];
// FPV R zoomed in on R3 (40 MHz): an analog video transmitter on R3 (no "k": an FPV mark) and
// a weaker mark on A8 beside it, 7 MHz off: R3's spill, not flagged
const _fpvSig = [(5732.0, 14.0, 168), (5725.0, 10.0, 136), (5745.0, 8.0, 100)];
const _fpvFx = [
  {'f': 5732, 'l': 'R3', 'db': 24, 'w': 16},
  {'k': 'fpv', 'f': 5725, 'l': 'A8', 'db': 15, 'w': 12},
];
String _fpvState({String st = 'run', String wch = ''}) =>
    _state(st: st, band: 'fpvr', bname: 'FPV R', ch: 'R3', chi: 3, nch: 8, f: 5732, rc: 1, rate: 40000000, fx: 2, wch: wch);
String _fpvSpec(int seq) => _sdrs(seq, f: 5732, sr: 40000000, sig: _fpvSig, fx: _fpvFx);
// the 5.8 monitor's sweep: R3 and E2 flagged
const _sweepSig = [(5732.0, 14.0, 166), (5685.0, 12.0, 140), (5765.0, 18.0, 112), (5785.0, 18.0, 104)];
const _sweepFx = [
  {'k': 'fpv', 'f': 5732, 'l': 'R3', 'db': 26, 'w': 16},
  {'k': 'fpv', 'f': 5685, 'l': 'E2', 'db': 17, 'w': 13},
];

/// Wi-Fi 2.4 on a busy street, as the Recon sends it (128 codes of 80 MHz round 2442, 2 a dB), a
/// spectrum each [next] (4 a second): an access point on 6 on all the time and mostly busy, one on
/// 1 and one on 11 each in bursts of its own length, a microwave oven over 2448 to 2462 for ten to
/// twenty seconds now and then, BLE advertising in blips on 37, 38 and 39, the noise ragged a
/// little over the floor (seeded: the same every run). Flagged: Wi-Fi 6 and 11 while busy, BLE 37
/// while heard.
class _Street {
  _Street(int seed) : r = math.Random(seed);
  final math.Random r;
  int seq = 0, oven = 0;
  bool on1 = true, on11 = false;

  /// The next spectrum; [all]: everything on at once, the oven off (the last one, for the picture).
  String next({bool all = false}) {
    const f = 2442, sr = 80000000, fl = 62;
    if (r.nextDouble() < (on1 ? 0.025 : 0.07)) on1 = !on1;
    if (r.nextDouble() < (on11 ? 0.06 : 0.035)) on11 = !on11;
    oven = oven > 0 ? oven - 1 : (r.nextDouble() < 0.008 ? 40 + r.nextInt(40) : 0);
    final busy6 = all || r.nextDouble() < 0.86, one = all || on1, eleven = all || on11;
    final adv = [for (final m in const [2402.0, 2426.0, 2480.0]) (all && m == 2402) || r.nextDouble() < 0.28];
    final sig = <(double, double, int)>[
      (2437.0, 17.0, busy6 ? 146 + r.nextInt(10) : 116 + r.nextInt(6)),
      if (one) (2412.0, 17.0, 124 + r.nextInt(10)),
      if (eleven) (2462.0, 17.0, 132 + r.nextInt(8)),
      if (oven > 0 && !all) (2455.0, 14.0, 108 + r.nextInt(16)),
      for (final (i, m) in const [2402.0, 2426.0, 2480.0].indexed)
        if (adv[i]) (m, 1.2, 126 + r.nextInt(16)),
    ];
    final d = List<int>.generate(128, (i) {
      final mhz = f - sr / 2e6 + (i + 0.5) * sr / 1e6 / 128;
      var v = fl + 2 + r.nextInt(7);
      for (final (c, w, lvl) in sig) {
        final dd = (mhz - c).abs();
        if (dd <= w / 2) {
          v = math.max(v, lvl - r.nextInt(7));
        } else if (dd <= w / 2 + 1.3) {
          v = math.max(v, lvl - 26 - r.nextInt(6)); // the channel's shoulders
        } else if (dd <= w / 2 + 2.6) {
          v = math.max(v, lvl - 42 - r.nextInt(5));
        }
      }
      return v.clamp(0, 255);
    });
    final fx = [
      if (busy6) {'k': 'wifi', 'f': 2437, 'l': '6', 'db': 40 + r.nextInt(5), 'w': 20},
      if (eleven) {'k': 'wifi', 'f': 2462, 'l': '11', 'db': 33 + r.nextInt(4), 'w': 20},
      if (adv[0]) {'k': 'ble', 'f': 2402, 'l': '37', 'db': 30 + r.nextInt(6), 'w': 2},
    ];
    return 'SDRS {"seq":${seq++},"f":$f,"sr":$sr,"n":128,"det":1,"fl":$fl,"d":"${base64.encode(d)}"'
        '${fx.isEmpty ? '' : ',"fx":${jsonEncode(fx)}'}}';
  }
}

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

Future<void> _phone(WidgetTester t) async {
  t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
}

Future<void> _desktop(WidgetTester t) async {
  t.view.physicalSize = const Size(1440, 900);
  t.view.devicePixelRatio = 1;
  addTearDown(t.view.reset);
}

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

/// Gone, with every timer run out (the keepalive, the board's repaint coalescing).
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 4));
}

/// The app with a Recon linked over Bluetooth (a fake link), so the renders are the app's own
/// frame: its header, the Devices tab's modules with SDR picked, the tab bar (or, on a desktop,
/// the rail down the side).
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

  /// The phone's sdr verbs, as they reached the link.
  List<String> get sent => [for (final l in link.sent) if (l.startsWith('sdr')) l];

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

/// The Devices tab as the app has it, its modules in a row and SDR picked.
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

/// The app's frame with the Devices tab's SDR; [fpv] on the FPV tab (the app's own FPV page), a
/// stand-in when null.
Widget _shell({Widget? fpv}) => RepaintBoundary(
  key: _shot,
  child: MaterialApp(
    debugShowCheckedModeBanner: false,
    theme: buildTheme(),
    home: Shell(pages: [const _Devices(), for (final n in ['Map', 'Drones', 'FPV', 'Fleet']) n == 'FPV' && fpv != null ? fpv : Center(child: Text('$n page', style: T.meta))]),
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

/// The button at the end of OPTIONS (Turn the SDR off, or on when it is off), as a person taps
/// it: OPTIONS, down to its end, the button; the sheet closes.
Future<void> _power(WidgetTester t, String label) async {
  await t.tap(find.text('OPTIONS'));
  await t.pumpAndSettle();
  final power = find.byKey(const ValueKey('sdr-power'));
  await t.ensureVisible(power);
  await t.pumpAndSettle();
  expect(find.descendant(of: power, matching: find.text(label)), findsOneWidget);
  await t.tap(power);
  await t.pumpAndSettle();
  expect(find.byKey(const ValueKey('sdr-options')), findsNothing, reason: 'the sheet closed');
}

Color? _freqColor(WidgetTester t) => t.widget<Text>(find.byKey(const ValueKey('sdr-freq'))).style?.color;
String _freq(WidgetTester t) => t.widget<Text>(find.byKey(const ValueKey('sdr-freq'))).data!;
List<int> _freqs(List<String> sent) => [for (final l in sent) if (l.startsWith('sdr freq ')) int.parse(l.substring(9))];

/// What [painter] draws on a canvas of [size], call by call.
List<Invocation> _drawn(CustomPainter painter, Size size) {
  final c = TestRecordingCanvas();
  painter.paint(c, size);
  return [for (final i in c.invocations) i.invocation];
}

/// The painter of the plot keyed [key] ('sdr-spectrum', 'sdr-waterfall').
/// Two colours alike as 32 bits (a paint keeps its colour as floats).
bool _same(Color a, Color b) => a.toARGB32() == b.toARGB32();

/// A recorded draw's paint (its last argument), if it has one.
Paint? _paintOf(Invocation i) => i.positionalArguments.isNotEmpty && i.positionalArguments.last is Paint ? i.positionalArguments.last as Paint : null;

CustomPainter _painter(WidgetTester t, String key) =>
    t.widget<CustomPaint>(find.descendant(of: find.byKey(ValueKey(key)), matching: find.byType(CustomPaint))).painter!;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);
  tearDown(() {
    SdrState.onFpvAlert = null;
    SdrSession.onToast = null;
  });

  test('the firmware\'s lines: state, 15 bands, spectra in RF order with the phone\'s peak hold and waterfall', () {
    final b = Board(clock: () => 1000);
    for (final l in _console()) {
      b.feed(l);
    }
    final s = b.ctl.sdr;
    expect(s.bands.length, 15);
    expect(s.bands.first.id, 'wifi24');
    expect(s.bands.first.channels.length, 14);
    expect(s.bands.first.channels[5], ('6', 2437));
    expect(s.bandById('fpvr')!.channels.first, ('R1', 5658));
    expect(s.bandById('manual')!.channels, isEmpty);
    // the last state: FPV R1 at 40 MS/s
    expect(s.st, 'run');
    expect(s.running, isTrue);
    expect(s.band, 'fpvr');
    expect(s.ch, 'R1');
    expect(s.mhz, 5658);
    expect(s.rateHz, 40000000);
    expect(s.spanMhz, 40); // no "span": what the rate covers
    expect(s.slot, 0);
    expect(s.card, 2);
    expect(s.streamHz, 4);
    expect(s.flags, isEmpty);
    expect(s.sweep, isFalse);
    // the spectra: 128 bins; the waterfall keeps the Wi-Fi rows under R1's, each where it was tuned
    expect(s.spec!.length, 128);
    expect(s.specMhz, 5658);
    expect(s.specRate, 40000000);
    expect(s.rows.length, 16);
    expect(s.rows.first.mhz, 5658);
    expect(s.rows.first.rate, 40000000);
    expect(s.rows.last.mhz, 2442);
    expect(s.rows.last.rate, 80000000);
    // the video carrier on 5658 MHz sits in the middle of the span, the strongest bin
    final spec = s.spec!;
    var best = 0;
    for (var i = 0; i < spec.length; i++) {
      if (spec[i] > spec[best]) best = i;
    }
    expect(sdrColMhz(s.specMhz, s.specRate, spec.length, best + 0.5), closeTo(5658, 0.5));
    // the audio subcarrier 6.5 MHz above it shows too
    final sub = ((5664.5 - (5658 - 20)) / 40 * 128).floor();
    expect(spec[sub], greaterThan(s.specFloor + 20));
    // the phone's peak hold is never under the newest line
    for (var i = 0; i < spec.length; i++) {
      expect(s.peak![i], greaterThanOrEqualTo(spec[i]));
    }
    // the console keeps the state lines but not the spectra
    expect(b.lines.items.where((c) => c.line.startsWith('SDRS ')), isEmpty);
    expect(b.lines.items.where((c) => c.line.startsWith('SDR {')), isNotEmpty);
  });

  test('a retune slides the peak hold (here past its end) and keeps the waterfall, each row where it was tuned; a bad line is skipped', () {
    final s = SdrState();
    Map<String, dynamic> sp(int f, List<int> d, {int sr = 20000000}) => {'seq': 1, 'f': f, 'sr': sr, 'n': d.length, 'det': 1, 'fl': 60, 'd': base64.encode(d)};
    s.line('SDRS', sp(2437, [60, 70, 90, 60]), 1);
    s.line('SDRS', sp(2437, [60, 95, 80, 60]), 2);
    expect(s.peak, Uint8List.fromList([60, 95, 90, 60]));
    expect(s.rows.length, 2);
    // retuned 25 MHz on, past the whole 20 MHz: nothing of the hold is left in view, the
    // waterfall keeps its rows
    s.line('SDRS', sp(2462, [61, 62, 63, 64]), 3);
    expect(s.peak, Uint8List.fromList([61, 62, 63, 64]));
    expect(s.rows.length, 3);
    expect([for (final r in s.rows) r.mhz], [2462, 2437, 2437]);
    expect(s.rows.first.lo, 2452);
    expect(s.rows.first.hi, 2472);
    expect(s.rows.first.floor, 60);
    // another span too
    s.line('SDRS', sp(2462, [61, 62, 63, 64], sr: 40000000), 4);
    expect(s.rows.length, 4);
    expect(s.rows.first.rate, 40000000);
    expect(s.line('SDRS', {'f': 2462, 'sr': 20000000, 'd': '***'}, 5), isTrue);
    expect(s.rows.length, 4);
    s.clearHold();
    expect(s.peak, s.spec);
    expect([for (final r in s.rows) r.t], [4.0, 3.0, 2.0, 1.0]);
    expect(s.rowCount, 4);
    final epoch = s.rowEpoch;
    for (var k = 0; k < SdrState.maxRows + 20; k++) {
      s.line('SDRS', sp(2462 + k % 7, [61, 62, 63, 64]), 10.0 + k);
    }
    expect(s.rows.length, SdrState.maxRows);
    expect(s.rows.first.t, 10.0 + SdrState.maxRows + 19);
    expect(s.rowCount, SdrState.maxRows + 24);
    expect(s.rowEpoch, epoch); // never started over by a retune
    s.clear(); // another board: over
    expect(s.rowEpoch, epoch + 1);
    expect(s.rows, isEmpty);
    // pinch steps and drags
    expect(SdrRecv.c5.step(40, true), 20);
    expect(SdrRecv.c5.step(40, false), 80);
    expect(SdrRecv.c5.step(80, false), isNull);
    expect(SdrRecv.c5.step(4, true), isNull);
    expect(sdrDragMhz(5658, 40000000, 43, 344), 5653);
    expect(sdrDragMhz(2437, 20000000, -72, 288), 2442);
    expect(sdrScaleBottom(Uint8List.fromList([60, 64, 62]), 60), 54, reason: '3 dB under the floor: no empty band under the noise');
    expect(sdrScaleBottom(Uint8List.fromList([60, 230, 62]), 60), 110);
  });

  test('what the C5 really receives, 2095 to 2715 and 4730 to 6000 MHz, on one axis as the Recon scrolls: the gap skipped as if the two met, the ends held; a frequency outside goes to the nearest edge', () {
    expect(sdrCover, [(2095, 2715), (4730, 6000)]);
    expect([for (final m in [2000.0, 2095.0, 2437.0, 2715.0, 3000.0, 4730.0, 4731.0, 5800.0, 6000.0, 7000.0]) SdrRecv.c5.axis(m)], [2095, 2095, 2437, 2715, 2715, 2715, 2716, 3785, 3985, 3985]);
    expect([for (final v in [1000.0, 2095.0, 2715.0, 2715.5, 2716.0, 3985.0, 5000.0]) SdrRecv.c5.fromAxis(v)], [2095, 2095, 2715, 4730.5, 4731, 6000, 6000]);
    expect((SdrRecv.c5.axisLo, SdrRecv.c5.axisHi), (2095.0, 3985.0));
    // every frequency the C5 receives has its place on the axis, and comes back from it (4730
    // is the same place as 2715)
    for (var m = 2095; m <= 6000; m++) {
      if (m > 2715 && m < 4730) continue;
      expect(SdrRecv.c5.fromAxis(SdrRecv.c5.axis(m.toDouble())), m == 4730 ? 2715 : m);
    }
    expect([for (final m in [100, 2000, 2437, 2800, 3722, 3723, 4000, 6100]) SdrRecv.c5.clamp(m)], [2095, 2095, 2437, 2715, 2715, 4730, 4730, 6000]);
    // a drag of 4 px a MHz: up past 2715 it goes on at 4730, back down the same way, and no
    // further than either end
    const w = 320.0, rate = 80000000;
    expect(sdrDragMhz(2700, rate, -30 * 4, w), 4745);
    expect(sdrDragMhz(4745, rate, 30 * 4, w), 2700);
    expect(sdrDragMhz(2715, rate, -4, w), 4731);
    expect(sdrDragMhz(4731, rate, 4, w), 2715);
    expect(sdrDragMhz(2110, rate, 100 * 4, w), 2095);
    expect(sdrDragMhz(5990, rate, -100 * 4, w), 6000);
  });

  test('the retune\'s OK says where the C5 went; a band listing is each band once, whatever was lost on the way', () {
    final b = Board(clock: () => 1000);
    final s = b.ctl.sdr;
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 2442));
    b.feed('OK sdr freq 2715'); // asked for 2800: the nearest edge
    expect(s.mhz, 2715);
    b.feed('OK sdr step 4731');
    expect(s.mhz, 4731);
    // a listing whose OK was lost, then one whose first line was lost: each band once
    final listing = _bands();
    for (final l in listing.where((l) => !l.startsWith('OK'))) {
      b.feed(l);
    }
    expect(s.bands, isEmpty);
    for (final l in listing.skip(1)) {
      b.feed(l);
    }
    expect(s.bands.length, listing.length - 1);
    expect({for (final x in s.bands) x.i}.length, s.bands.length);
    expect(s.debugSizes['bandBuf'], 0);
    // and again from the top, as asked: the same list
    for (final l in listing) {
      b.feed(l);
    }
    expect([for (final x in s.bands) x.id], [for (final l in listing.where((l) => l.startsWith('SDRBAND'))) (jsonDecode(l.substring(8)) as Map)['id']]);
  });

  test('a scroll\'s retune keeps every held peak on the frequency it was heard on', () {
    final s = SdrState();
    // 8 bins of 2.5 MHz at 20 MS/s
    Map<String, dynamic> sp(int f, List<int> d) => {'seq': 1, 'f': f, 'sr': 20000000, 'n': d.length, 'det': 1, 'fl': 60, 'd': base64.encode(d)};
    s.line('SDRS', sp(2437, [60, 60, 60, 60, 60, 95, 60, 60]), 1);
    // 5 MHz up (2 bins): the peak heard at 2437 + 3.75 MHz is two bins lower in the new line
    s.line('SDRS', sp(2442, [61, 61, 61, 61, 61, 61, 61, 61]), 2);
    expect(s.peak, Uint8List.fromList([61, 61, 61, 95, 61, 61, 61, 61]));
    // 5 MHz back down: where it was
    s.line('SDRS', sp(2437, [60, 60, 60, 60, 60, 60, 60, 60]), 3);
    expect(s.peak![5], 95);
    expect(s.peak![7], 61, reason: 'the bins the retune brought back in hold what came since');
    // another span: it starts over
    s.line('SDRS', {'seq': 1, 'f': 2437, 'sr': 40000000, 'n': 8, 'det': 1, 'fl': 60, 'd': base64.encode([62, 62, 62, 62, 62, 62, 62, 62])}, 4);
    expect(s.peak, Uint8List.fromList([62, 62, 62, 62, 62, 62, 62, 62]));
  });

  test('the plot\'s scale stays still: a stronger signal, a lower floor or a scroll never move the grid; a gain change does', () {
    final s = SdrState();
    s.line('SDR', {'st': 'on', 'f': 2437, 'rate': 20000000, 'gain': 50, 'band': 'wifi24', 'span': 20}, 0);
    Map<String, dynamic> sp(int f, int fl, int top) =>
        {'seq': 1, 'f': f, 'sr': 20000000, 'n': 8, 'det': 1, 'fl': fl, 'd': base64.encode([fl, fl, fl, top, fl, fl, fl, fl])};
    var t = 1.0;
    for (var i = 0; i < 3; i++) {
      s.line('SDRS', sp(2437, 60, 90), t++);
      s.scaleBottom(140);
    }
    final b = s.scaleBottom(140);
    expect(b, 60 - sdrFloorRoom, reason: '3 dB under the floor, so the noise sits just over the plot\'s foot');
    expect(sdrFloorRoom, 6);
    for (final (f, fl, top) in [(2437, 60, 200), (2437, 40, 90), (2462, 60, 90), (2412, 75, 150)]) {
      s.line('SDRS', sp(f, fl, top), t++);
      expect(s.scaleBottom(140), b, reason: 'still at $f MHz, floor $fl, peak $top');
    }
    // the gain changes: the levels move, so the scale is worked out again
    s.line('SDR', {'st': 'on', 'f': 2412, 'rate': 20000000, 'gain': 30, 'band': 'wifi24', 'span': 20}, t++);
    for (var i = 0; i < 3; i++) {
      s.line('SDRS', sp(2412, 40, 200), t++);
      s.scaleBottom(140);
    }
    expect(s.scaleBottom(140), 80, reason: 'the strongest (200) fits under the top with 10 dB to spare');
  });

  test('the verbs, as the Recon reads them', () {
    expect(SdrCmd.on(), 'sdr on 30');
    expect(SdrCmd.stream(4), 'sdr stream 4');
    expect(SdrCmd.stream(0), 'sdr stream off');
    expect(SdrCmd.stream(40), 'sdr stream 10');
    expect(SdrCmd.band('fpvr'), 'sdr band fpvr');
    expect(SdrCmd.ch('R1'), 'sdr ch R1');
    expect(SdrCmd.freq(5800), 'sdr freq 5800');
    expect(SdrCmd.rate(20), 'sdr rate 20');
    expect(SdrCmd.bins(1024), 'sdr bins 1024');
    expect(SdrCmd.gain(-1), 'sdr gain auto');
    expect(SdrCmd.gain(36), 'sdr gain 36');
    expect(SdrCmd.det(false), 'sdr det mean');
    expect(SdrCmd.hold(true), 'sdr hold on');
    expect(SdrCmd.usb(true), 'sdr usb on');
    expect(SdrCmd.retry, 'sdr retry');
    expect(SdrCmd.watch('R3'), 'sdr watch R3');
    expect(SdrCmd.watchOff, 'sdr watch off');
    expect(SdrCmd.resume, 'sdr on');
  });

  test('flags: FPV (with no "k" too; A8 beside R3, its spill, not flagged), Wi-Fi and BLE; the state\'s span, sweep, flag count and WATCH', () {
    final b = Board(clock: () => 1000);
    b.feed(_state(band: 'fpvr', bname: 'FPV R', ch: 'R3', chi: 3, nch: 8, f: 5732, rc: 2, rate: 20000000, span: 20, fx: 3));
    b.feed(
      _sdrs(
        1,
        f: 5732,
        sr: 20000000,
        fx: [
          ..._fpvFx,
          {'k': 'wifi', 'f': 5745, 'l': '149', 'db': 12, 'w': 20},
          {'k': 'ble', 'f': 2402, 'l': '37'},
          {'k': 'lora', 'f': 915, 'l': 'x'}, // a kind it does not know: dropped
          {'l': 'R9'}, // no frequency: dropped
          'junk',
        ],
      ),
    );
    final s = b.ctl.sdr;
    expect(s.spanMhz, 20);
    expect(s.flagCount, 3);
    expect([for (final f in s.flags) f.kind], [SdrFlagKind.fpv, SdrFlagKind.wifi, SdrFlagKind.ble]);
    expect([for (final f in s.flags) f.text], ['FPV R3 5732', 'WIFI 149', 'BLE 37']);
    final r3 = s.flags.first;
    expect(r3.mhz, 5732);
    expect(r3.db, 24);
    expect(r3.width, 16);
    expect(r3.channelMhz, 16);
    expect(s.flags[1].channelMhz, 20); // a Wi-Fi channel's 20 MHz, whatever was measured
    expect(s.flags[2].channelMhz, 2); // a BLE channel's 2
    expect(s.flags[2].db, 0);
    // a spectrum with none: no flags
    b.feed(_sdrs(2, f: 5732, sr: 20000000));
    expect(s.flags, isEmpty);
    // the 5.8 monitor
    b.feed(_state(band: 'mon58', bname: '5.8 MONITOR', nch: 0, f: 5795, span: 310, sw: true));
    expect(s.sweepBand, isTrue);
    expect(s.spanMhz, 310);
    // WATCH: the C5 on its FPV receiver
    b.feed(_state(st: 'watch', band: 'fpvr', bname: 'FPV R', wch: 'R3'));
    expect(s.watching, isTrue);
    expect(s.watchCh, 'R3');
    expect(s.phaseText, 'Watching FPV R3');
    expect(s.running, isFalse);
  });

  test('one FPV flag a transmitter: the marks it spills onto round its channel (closer than 15 MHz) not flagged, so when a sweep finds its own, stronger, the flags before it go and one lands there; transmitters further apart flagged each; of equals the Recon\'s first; Wi-Fi, BLE and cell as ever', () {
    final b = Board(clock: () => 1000);
    final s = b.ctl.sdr;
    b.feed(_scanState());
    List<String> flagged() => [for (final f in s.flags) f.label];
    void pass(int seq, List<Map<String, Object>> fx) => b.feed(_sdrs(seq, f: 5795, sr: 310000000, sw: true, fx: fx));
    // a transmitter on R3 (5732): its spill marked on A8 (7 MHz under it) and A7 (13 over it),
    // 20 MHz apart from each other; another transmitter on R6 (5843), 111 MHz off
    const a8 = {'k': 'fpv', 'f': 5725, 'l': 'A8', 'db': 15, 'w': 10};
    const a7 = {'k': 'fpv', 'f': 5745, 'l': 'A7', 'db': 14, 'w': 10};
    const r3 = {'k': 'fpv', 'f': 5732, 'l': 'R3', 'db': 30, 'w': 16};
    const r6 = {'k': 'fpv', 'f': 5843, 'l': 'R6', 'db': 18, 'w': 14};
    // before the sweep reaches R3: two flags, its spill on either side
    pass(1, [a8, a7]);
    expect(flagged(), ['A8', 'A7']);
    // the sweep finds R3, stronger: the two go, the flag lands on R3
    pass(2, [r3, a8, a7]);
    expect(flagged(), ['R3']);
    // a second transmitter far off: its own flag, and the spill round R3 still none
    pass(3, [r3, r6, a8, a7]);
    expect(flagged(), ['R3', 'R6']);
    // R3 gone from the Recon's marks (not named again for a while): what is left round it shows
    pass(4, [r6, a8]);
    expect(flagged(), ['R6', 'A8']);
    // equals closer than 15 MHz (A7 and F1, 5 apart): the first, in the Recon's order
    pass(5, [{...a7, 'db': 15}, {...a7, 'f': 5740, 'l': 'F1', 'db': 15}, r6]);
    expect(flagged(), ['A7', 'R6']);
    // no marks: no flag
    pass(6, []);
    expect(s.flags, isEmpty);
    // another view: every Wi-Fi, BLE and cell mark, and an FPV flag a transmitter
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 5760, fx: 5));
    b.feed(_sdrs(7, f: 5760, fx: [a8, {'k': 'wifi', 'f': 5765, 'l': '153', 'db': 40, 'w': 20}, r3, {'k': 'ble', 'f': 5800, 'l': '37', 'db': 10, 'w': 2}, r6]));
    expect(flagged(), ['153', 'R3', '37', 'R6']);
    expect(sdrFpvFlagged(const []), isEmpty);
    expect(sdrFpvFlagged(const [SdrFlag(SdrFlagKind.wifi, 5745, '149', db: 40)]), isEmpty, reason: 'FPV marks only');
  });

  testWidgets('cell carriers: CELL and their band, a lime bracket over their own measured width (FPV is red, Wi-Fi sky, BLE violet), never an FPV alert; the cellular bands barred on the ruler, lit when a carrier in one is flagged, an inner band a row under its outer one', (t) async {
    await _phone(t);
    final alerts = <String>[];
    SdrState.onFpvAlert = (f) => alerts.add(f.label);
    var now = 1000.0;
    final b = Board(clock: () => now);
    b.attach(FakeBackend());
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    // 2110 to 2190 MHz: a B1/66 downlink at 2140, 10 MHz wide, and an FPV-less, Wi-Fi-less view
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 2150, fx: 1));
    for (var k = 0; k < 8; k++) {
      now += 0.25;
      b.feed(_sdrs(k, f: 2150, sig: const [(2140.0, 10.0, 150)], fx: const [
        {'k': 'cell', 'f': 2140, 'l': 'B1/66', 'db': 24, 'w': 10},
      ]));
    }
    await t.pump(const Duration(milliseconds: 400));
    final s = b.ctl.sdr;
    final f = s.flags.single;
    expect((f.kind, f.mhz, f.label, f.db, f.width), (SdrFlagKind.cell, 2140.0, 'B1/66', 24, 10.0));
    expect((f.text, f.channelMhz, f.fpv, f.bracketed), ('CELL B1/66', 10.0, false, true));
    expect(SdrFlag.fromJson({'k': 'cell', 'f': 2600, 'l': 'n41'})!.channelMhz, 10, reason: 'no width said: 10 MHz, as the Recon draws it');
    expect(alerts, isEmpty);
    expect(find.text('CELL 1'), findsOneWidget); // the strip's count, in the flag's colour
    expect(t.widget<Text>(find.text('CELL 1')).style?.color, C.lime);
    expect(find.byType(SdrFlagLabel), findsNothing); // no WATCH: it is no FPV
    expect(sdrFlagColor(SdrFlagKind.cell), C.lime);
    expect([for (final k in [SdrFlagKind.fpv, SdrFlagKind.wifi, SdrFlagKind.ble]) sdrFlagColor(k)], isNot(contains(C.lime)));
    // drawn: its bracket over 2135 to 2145, the only lime path; B1/66's bar along the ruler from
    // the plot's left (2110) to its right edge (the band goes on to 2200), lit
    final size = t.getSize(find.byKey(const ValueKey('sdr-spectrum')));
    final calls = _drawn(_painter(t, 'sdr-spectrum'), size);
    final plotW = size.width - SdrPlot.left - SdrPlot.right;
    double x(double mhz) => SdrPlot.left + (mhz - 2110) * plotW / 80;
    // (as 32 bits: a paint keeps its colour as floats)
    int colour(Invocation i) => (i.positionalArguments.last as Paint).color.toARGB32();
    final lime = C.lime.toARGB32(), red = C.red.toARGB32();
    final paths = [for (final i in calls) if (i.memberName == #drawPath && colour(i) == lime) (i.positionalArguments.first as Path).getBounds()];
    expect(paths, hasLength(1));
    expect(paths.single.left, closeTo(x(2135), 0.5));
    expect(paths.single.right, closeTo(x(2145), 0.5));
    final bars = [
      for (final i in calls)
        if (i.memberName == #drawLine && colour(i) == lime) (i.positionalArguments[0] as Offset, i.positionalArguments[1] as Offset),
    ];
    expect(bars.where((l) => l.$1.dy == l.$2.dy && (l.$1.dx - x(2110)).abs() < 0.5 && (l.$2.dx - (SdrPlot.left + plotW)).abs() < 0.5), hasLength(1));
    expect(calls.where((i) => (i.memberName == #drawPath || i.memberName == #drawLine) && colour(i) == red), isEmpty, reason: 'no FPV line');
    // the bands on the ruler: B40 and B30 inside it a row under it, n79 and 4.9 GHz public safety
    // inside it likewise; none of them where there is no cellular band
    String rows(double lo, double hi) => [for (final c in sdrMarked(lo, hi)) if (c.kind == SdrChanKind.cell) '${c.name}@${c.row}'].join(' ');
    expect(rows(2290, 2410), 'B40@2 B30@3');
    expect(rows(4900, 5000), 'n79@2 PS4.9@3');
    expect(rows(2100, 2700), 'B1/66@2 B40@2 B30@3 n41@2');
    expect(rows(2402, 2482), '');
    expect(rows(5150, 5900), '');
    expect(sdrRulerRows(sdrMarked(2290, 2410)).length, 3); // BLE 37 at 2402, B40, B30
    // Wi-Fi's 6E channels, as the Recon labels its flags there
    expect([for (final c in sdrMarked(5940, 6000)) if (c.kind == SdrChanKind.wifi) c.name], ['6E1', '6E5', '6E9']);
    await _done(t);
  });

  testWidgets('the title fits on a phone whatever the view\'s name and the phase (the new bands\' names run to 4.9 PUBLIC SAFETY): a long name fades, nothing overflows', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    b.attach(FakeBackend());
    await t.pumpWidget(_app(b));
    await t.pump();
    for (final (band, name) in [('ps49', '4.9 PUBLIC SAFETY'), ('cell21', 'CELL 2.1 B1/66'), ('unii4', 'UNII-4 V2X')]) {
      for (final st in ['run', 'noimage', 'leave', 'watch']) {
        b.feed(_state(st: st, band: band, bname: name, nch: 0, f: 4965, wch: st == 'watch' ? 'R3' : ''));
        await t.pump(const Duration(milliseconds: 300));
        expect(t.takeException(), isNull, reason: '$name, $st');
        final title = t.getRect(find.byKey(const ValueKey('sdr-title'))), phase = t.getRect(find.byKey(const ValueKey('sdr-phase')));
        expect(title.right, lessThan(phase.left), reason: '$name, $st: the name clear of the phase');
      }
    }
    await _done(t);
  });

  test('a sweep\'s lines while its pass fills in ("part":1): each one the trace and its marks at once (and the peak hold), but no waterfall row; the pass\'s own line, without part, its one row; a firmware without part as ever', () {
    final b = Board(clock: () => 1000);
    final s = b.ctl.sdr;
    b.feed(_state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: 2));
    List<int> codes(String line) => base64.decode((jsonDecode(line.substring(5)) as Map)['d'] as String);
    // a pass: one row
    final pass1 = _sdrs(1, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: _sweepFx);
    b.feed(pass1);
    expect((s.rows.length, s.rowCount), (1, 1));
    // the next pass filling in, left to right: E2 heard first, then R3, then a third signal
    const steps = [
      [(5685.0, 12.0, 150)],
      [(5685.0, 12.0, 150), (5732.0, 14.0, 170)],
      [(5685.0, 12.0, 150), (5732.0, 14.0, 170), (5785.0, 18.0, 118)],
    ];
    const marks = [
      [{'k': 'fpv', 'f': 5685, 'l': 'E2', 'db': 22, 'w': 13}],
      [{'k': 'fpv', 'f': 5685, 'l': 'E2', 'db': 22, 'w': 13}, {'k': 'fpv', 'f': 5732, 'l': 'R3', 'db': 30, 'w': 16}],
      [{'k': 'fpv', 'f': 5685, 'l': 'E2', 'db': 22, 'w': 13}, {'k': 'fpv', 'f': 5732, 'l': 'R3', 'db': 30, 'w': 16}],
    ];
    for (var k = 0; k < steps.length; k++) {
      final line = _sdrs(2 + k, f: 5795, sr: 310000000, sw: true, part: true, sig: steps[k], fx: marks[k]);
      b.feed(line);
      expect(s.specSeq, 2 + k, reason: 'the trace follows each part line');
      expect(s.spec, codes(line), reason: 'part $k: its codes are the trace');
      expect([for (final f in s.flags) f.label], [for (final m in marks[k]) m['l']], reason: 'part $k: its marks');
      expect(s.sweep, isTrue);
      expect((s.rows.length, s.rowCount), (1, 1), reason: 'part $k: no row while the pass fills in');
    }
    // the R3 the parts brought is in the peak hold
    final r3 = ((5732 - (5795 - 155)) / 310 * 128).floor();
    expect(s.peak![r3], greaterThanOrEqualTo(164));
    // the pass done: its own line, one row more, the trace and the row its codes
    final pass2 = _sdrs(5, f: 5795, sr: 310000000, sw: true, sig: steps.last, fx: marks.last);
    b.feed(pass2);
    expect((s.rows.length, s.rowCount), (2, 2));
    expect(s.spec, codes(pass2));
    expect(s.rows.first.d, codes(pass2));
    expect(s.rows.first.sweep, isTrue);
    expect(s.rows[1].d, codes(pass1));
    // "part" as true too; and a live view (no sweep) as ever, a row a line
    b.feed(_sdrs(6, f: 5795, sr: 310000000, sw: true, sig: steps.first).replaceFirst('"sw":1', '"sw":1,"part":true'));
    expect((s.rows.length, s.specSeq), (2, 6));
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 5795));
    for (var k = 0; k < 3; k++) {
      b.feed(_sdrs(10 + k, f: 5795));
    }
    expect((s.rows.length, s.rowCount), (5, 5));
  });

  test('lines from the S3 ("r":"s3") are not the SDR\'s: dropped; "r":"c5" and no "r" are', () {
    final b = Board(clock: () => 1000);
    b.feed(_state(f: 2442));
    b.feed(_sdrs(1, f: 2442));
    final s = b.ctl.sdr;
    b.feed(_state(f: 2412, band: 'wifi24', r: 's3', st: 'fail', err: 'not mine'));
    b.feed(_sdrs(2, f: 2412, r: 's3'));
    b.feed('SDRBAND {"r":"s3","i":0,"id":"s3only","name":"S3","f":2442,"rc":0,"ch":[]}');
    b.feed('OK sdr bands 1');
    expect(s.mhz, 2442);
    expect(s.st, 'run');
    expect(s.specMhz, 2442);
    expect(s.rows.length, 1);
    expect(s.bands, isEmpty);
    b.feed(_state(f: 2462, r: 'c5'));
    b.feed(_sdrs(3, f: 2462, r: 'c5'));
    expect(s.mhz, 2462);
    expect(s.rows.length, 2);
  });

  test('the 5.8 monitor and BLE: the bands, the sweep\'s spectrum, the channels marked on each view', () {
    final b = Board(clock: () => 1000);
    for (final l in _bands()) {
      b.feed(l);
    }
    final s = b.ctl.sdr;
    expect(s.bands.length, 17);
    final mon = s.bandById('mon58')!;
    expect(mon.sweep, isTrue);
    expect((mon.lo, mon.hi), (5640, 5950));
    expect(mon.channels, isEmpty);
    final ble = s.bandById('ble')!;
    expect(ble.isBle, isTrue);
    expect(ble.channels.length, 40);
    expect(ble.channels.first, ('37', 2402));
    expect(ble.channels[11], ('10', 2424));
    expect(ble.channels[12], ('38', 2426));
    expect(ble.channels.last, ('39', 2480));
    expect([for (final (n, _) in ble.channels) if (sdrBleAdv(n)) n], ['37', '38', '39']);
    // its frequency order
    for (var i = 1; i < ble.channels.length; i++) {
      expect(ble.channels[i].$2, greaterThan(ble.channels[i - 1].$2));
    }
    // the sweep: f its centre, sr its whole span
    b.feed(_state(band: 'mon58', bname: '5.8 MONITOR', nch: 0, f: 5795, span: 310, sw: true));
    b.feed(_sdrs(1, f: 5795, sr: 310000000, sw: true, fx: _sweepFx));
    expect(s.sweep, isTrue);
    expect(s.rows.first.sweep, isTrue);
    expect((s.rows.first.lo, s.rows.first.hi), (5640.0, 5950.0));
    // its ticks: every FPV channel of R F A B E in its range (L is under it), Raceband named
    // alone on a span this wide
    final marks = sdrMarked(5640, 5950, band: mon, sweep: true);
    expect(marks.length, 40);
    expect(marks.every((c) => c.kind == SdrChanKind.fpv && c.row == 1), isTrue);
    expect([for (final c in marks) if (c.named) c.name], [for (var i = 1; i <= 8; i++) 'R$i']);
    expect(sdrRulerRows(marks).length, 1);
    // 120 MHz or narrower: every FPV band named, Raceband first where they would collide
    final near = sdrMarked(5700, 5800);
    expect(near.where((c) => c.row == 1).every((c) => c.named), isTrue);
    expect(near.firstWhere((c) => c.name == 'R3').rank, lessThan(near.firstWhere((c) => c.name == 'F1').rank));
    // LowBand too, whenever 5300 to 5960 MHz is in view; none outside it
    expect([for (final c in sdrMarked(5340, 5420)) if (c.row == 1) c.name], ['L1', 'L2']);
    expect(sdrMarked(5100, 5290).where((c) => c.kind == SdrChanKind.fpv), isEmpty);
    expect(sdrMarked(2402, 2482).where((c) => c.kind == SdrChanKind.fpv), isEmpty);
    // Wi-Fi 2.4's view: the band's own channels in view, 1 to 13
    final w = sdrMarked(2402, 2482, band: s.bandById('wifi24'));
    expect([for (final c in w) c.name], [for (var c = 1; c <= 13; c++) '$c']);
    expect(w.firstWhere((c) => c.name == '6').rank, 0);
    expect(sdrRulerRows(w).length, 1);
    // MANUAL (no channels of its own): Wi-Fi's numbers and BLE's advertising channels in view
    final m = sdrMarked(2402, 2482, band: s.bandById('manual'));
    expect([for (final c in m) if (c.kind == SdrChanKind.wifi) c.name], [for (var c = 1; c <= 13; c++) '$c']);
    expect([for (final c in m) if (c.kind == SdrChanKind.ble) c.name], ['37', '38', '39']);
    // BLE's view: all 40 of its channels
    final bm = sdrMarked(2400.5, 2481.5, band: ble);
    expect([for (final c in bm) if (c.kind == SdrChanKind.ble) c.name].length, 40);
    // a 5 GHz view: its Wi-Fi channels, and on their own row the FPV channels in it, all named
    final u = sdrMarked(5745, 5825, band: s.bandById('unii3'));
    expect([for (final c in u) if (c.row == 0) c.name], ['149', '153', '157', '161', '165']);
    expect(u.where((c) => c.row == 1).map((c) => c.name), containsAll(['R4', 'R5', 'A3', 'F4']));
    expect(u.where((c) => c.row == 1).every((c) => c.named), isTrue);
    // an FPV band's view: its channels on the first row, the other bands' on the second
    final r = sdrMarked(5748, 5828, band: s.bandById('fpvr'));
    expect([for (final c in r) if (c.row == 0) c.name], ['R4', 'R5']);
    expect(r.where((c) => c.row == 1).any((c) => c.name.startsWith('R')), isFalse);
  });

  test('the labels: fewer where they would collide, the ones that matter kept; FPV\'s chips in the lane\'s one row, each over its own line (the strongest first: whole where they fit, else compact, one with no room over its line left out)', () {
    // Wi-Fi 2.4 at 80 MHz across 200 px: 1, 6 and 11 always, never two touching
    final chans = [for (final c in sdrPlainChannels) if (c.kind == SdrChanKind.wifi && c.mhz < 2483) c];
    const lo = 2402.0, ppm = 200 / 80;
    final xs = [for (final c in chans) 30 + (c.mhz - lo) * ppm];
    final ws = [for (final c in chans) c.name.length * 7.0 + 4];
    final keep = sdrPlaceLabels(xs, ws, [for (final c in chans) c.rank], lo: 30, hi: 230);
    final kept = [for (final (i, c) in chans.indexed) if (keep[i]) c.name];
    expect(kept, containsAll(['1', '6', '11']));
    expect(kept.length, lessThan(chans.length));
    for (var i = 0; i < chans.length; i++) {
      for (var j = i + 1; j < chans.length; j++) {
        if (!keep[i] || !keep[j]) continue;
        expect((xs[i] - xs[j]).abs(), greaterThanOrEqualTo((ws[i] + ws[j]) / 2 + 3));
      }
    }
    // with room, every label
    expect(sdrPlaceLabels([10, 40, 70], [10, 10, 10], [1, 1, 1]), [true, true, true]);
    // outside the plot, none
    expect(sdrPlaceLabels([2, 50], [10, 10], [0, 0], lo: 5, hi: 100), [false, true]);
    // FPV's chips: one row, none overlapping, all inside it
    SdrFlag fpv(String l, double mhz, int db) => SdrFlag(SdrFlagKind.fpv, mhz, l, db: db);
    final r3 = fpv('R3', 5732, 24), a8 = fpv('A8', 5725, 15), e2 = fpv('E2', 5685, 18), f8 = fpv('F8', 5880, 12);
    final full = SdrFlagLabel.widthOf(r3), small = SdrFlagLabel.widthOf(r3, compact: true);
    expect(small, lessThan(full / 2));
    void clear(List<SdrFlag> fs, List<(double, bool)?> at, double left, double right, List<double> lines) {
      for (final (i, a) in at.indexed) {
        if (a == null) continue;
        // over its own line
        expect(lines[i], inInclusiveRange(a.$1 - 1e-6, a.$1 + SdrFlagLabel.widthOf(fs[i], compact: a.$2) + 1e-6), reason: fs[i].label);
      }
      final spans = [
        for (final (i, a) in at.indexed)
          if (a != null) (a.$1, a.$1 + SdrFlagLabel.widthOf(fs[i], compact: a.$2)),
      ]..sort((a, b) => a.$1.compareTo(b.$1));
      for (final (i, (a, b)) in spans.indexed) {
        expect(a, greaterThanOrEqualTo(left - 1e-6));
        expect(b, lessThanOrEqualTo(right + 1e-6));
        if (i > 0) expect(a, greaterThanOrEqualTo(spans[i - 1].$2 + 4 - 1e-6));
      }
    }

    // room for both whole: the stronger (R3) right of its line, A8 (its line under R3's chip) slid
    // left of it, its own line still under it
    var fs = [a8, r3];
    var lines = [190.0, 200.0];
    var at = SdrFlagLabel.place(fs, lines, 30, 400);
    expect(at[1], (200.0, false));
    expect(at[0]!.$2, isFalse);
    clear(fs, at, 30, 400, lines);
    // no room for A8 whole over its line beside R3's: A8 compact over its line, R3 whole on its own
    lines = [100.0, 160.0];
    at = SdrFlagLabel.place(fs, lines, 30, 400);
    expect(at[1], (160.0, false));
    expect(at[0], (100.0, true));
    clear(fs, at, 30, 400, lines);
    // near the right edge: left of its line
    at = SdrFlagLabel.place([r3], [390], 30, 400);
    expect(at.single, (390 - full, false));
    // crowded: compact where whole ones would not each sit over their lines, the strongest whole
    // again where there is room, one with no room over its line (A8, between E2's and R3's) out
    fs = [r3, a8, e2, f8];
    lines = [200.0, 150.0, 100.0, 300.0];
    at = SdrFlagLabel.place(fs, lines, 30, 400);
    expect([for (final a in at) a?.$2], [false, null, true, true]);
    clear(fs, at, 30, 400, lines);
    // very little room: the strongest only, compact
    final narrow = 30 + small * 2 + 30;
    lines = [60.0, 70.0, 80.0, 90.0];
    at = SdrFlagLabel.place(fs, lines, 30, narrow);
    expect([for (final a in at) a?.$2], [true, null, null, null]);
    clear(fs, at, 30, narrow, lines);
    // out of view: none
    expect(SdrFlagLabel.place([r3], [10], 30, 400).single, isNull);
  });

  test('an FPV flag alerts once a channel a minute at most, when it is new; a transmitter\'s spill (not flagged), Wi-Fi and BLE never; the model\'s alert is the drone sound and notification, with no WATCH popup (each flag has its own WATCH)', () async {
    final got = <(double, String)>[];
    var now = 0.0;
    SdrState.onFpvAlert = (f) => got.add((now, f.label));
    final s = SdrState();
    void at(double t, List<Map<String, Object>> fx) {
      now = t;
      s.line('SDRS', jsonDecode(_sdrs(1, f: 5795, sr: 310000000, sw: true, fx: fx).substring(5)) as Map<String, dynamic>, t);
    }

    const r3 = {'f': 5732, 'l': 'R3', 'db': 24, 'w': 16};
    const f2 = {'k': 'fpv', 'f': 5760, 'l': 'F2', 'db': 12, 'w': 14};
    const wifi = {'k': 'wifi', 'f': 5745, 'l': '149', 'db': 30, 'w': 20};
    const ble = {'k': 'ble', 'f': 2402, 'l': '37', 'db': 20, 'w': 2};
    at(0, [r3, wifi]);
    expect(got, [(0.0, 'R3')]);
    for (var t = 1.0; t <= 5; t++) {
      at(t, [r3, wifi, ble]); // still there: not new
    }
    // R3's spill marked on A8 (7 MHz off): not flagged, so never an alert
    at(5.2, [r3, {'k': 'fpv', 'f': 5725, 'l': 'A8', 'db': 15, 'w': 10}]);
    expect(got, [(0.0, 'R3')]);
    at(5.5, [r3, f2]); // another transmitter (28 MHz off): its own alert
    expect(got, [(0.0, 'R3'), (5.5, 'F2')]);
    at(6, [f2]); // R3 gone ...
    at(30, [r3, f2]); // ... and back 24 s later: new, but R3 alerted 30 s ago
    expect(got.length, 2);
    at(31, [f2]);
    at(36, [f2]); // R3 gone a while: a flicker is not new, a gap of 10 s is
    at(75, [r3]); // back, and a minute since its alert
    expect(got, [(0.0, 'R3'), (5.5, 'F2'), (75.0, 'R3')]);
    at(76, [r3]);
    s.clear(); // the link dropped and came back: no second alert for the same minute
    at(90, [r3]);
    expect(got.length, 3);
    at(200, [wifi, ble]);
    expect(got.length, 3); // Wi-Fi and BLE never alert

    // the app's alert: the drone sound and notification; no popup with WATCH at the bottom of the
    // screen (the user: each detection has its own WATCH already)
    final m = Model();
    final events = <MeshEvent>[];
    final toasts = <(String, String, void Function())>[];
    final plain = <String>[];
    final subs = [m.meshEvents.listen(events.add), m.actionToasts.listen(toasts.add), m.toasts.listen(plain.add)];
    var watched = 0;
    m.sdrFpvFound('R3', 5732, 24, () => watched++);
    await Future<void>.delayed(const Duration(milliseconds: 600));
    expect(events.single.kind, MeshEventKind.drone);
    expect(events.single.id, 'sdr-fpv-R3');
    expect(events.single.title, 'FPV  R3  5732 MHz');
    expect(events.single.body, contains('24 dB over the noise'));
    expect(toasts, isEmpty, reason: 'no WATCH popup');
    expect(plain, isEmpty);
    expect(watched, 0);
    for (final x in subs) {
      await x.cancel();
    }
  });

  testWidgets('Devices: SDR is the seventh tab, its label and mark (the yagis crossed) fit beside the others', (t) async {
    await _phone(t);
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: Scaffold(
          body: ColoredBox(
            color: C.bg,
            child: Padding(
              padding: const EdgeInsets.fromLTRB(16, 10, 16, 1300),
              child: Seg<int>(
                stacked: true,
                items: const [(0, 'Feed'), (1, 'Detect'), (2, 'Wardrive'), (3, 'Hunt'), (6, 'SDR'), (5, 'Sensors'), (4, 'PCAP')],
                value: 6,
                onChanged: (_) {},
              ),
            ),
          ),
        ),
      ),
    );
    expect(find.text('SDR'), findsOneWidget);
    // its mark the two yagis crossed, as its tile on the Recon (assets/art/yagis.png)
    expect(find.byWidgetPredicate((w) => w is Image && w.image is AssetImage && (w.image as AssetImage).assetName == 'assets/art/yagis.png'), findsOneWidget);
    expect(find.byIcon(Ph.waveform), findsNothing);
    expect(t.takeException(), isNull); // nothing overflows
  });

  testWidgets('the SDR view wears the yagis crossed, SDR\'s mark everywhere, not the waveform', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    b.attach(FakeBackend());
    await t.pumpWidget(_app(b));
    await t.pump();
    bool yagis(Widget w) => w is Image && w.image is AssetImage && (w.image as AssetImage).assetName == 'assets/art/yagis.png';
    expect(find.byWidgetPredicate(yagis), findsWidgets, reason: 'beside SDR in the header');
    expect(find.byIcon(Ph.waveform), findsNothing);
  });

  testWidgets('switched on: the session and the spectra are asked for, kept alive, let go on leaving', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    expect(fake.sent, containsAll(['sdr', 'sdr bands']));
    // one radio, full size: the C5's
    expect(find.byKey(const ValueKey('sdr-pane')), findsOneWidget);
    expect(find.textContaining('S3'), findsNothing);
    expect(find.text('Turn on'), findsOneWidget);
    fake.sent.clear();
    await t.tap(find.text('Turn on'));
    await t.pump();
    expect(fake.sent, ['sdr on 30', 'sdr stream 4', 'sdr bands']);
    fake.sent.clear();
    await t.pump(const Duration(seconds: 11));
    expect(fake.sent, ['sdr on 30']);
    fake.sent.clear();
    await _done(t);
    expect(fake.sent, ['sdr stream off', 'sdr off']);
  });

  testWidgets('its switch up top, as FPV\'s: on asks for the session and its spectra, off lets them go, the OFF card and the switch the same', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    final sw = find.byKey(const ValueKey('sdr-switch'));
    expect(sw, findsOneWidget, reason: 'the switch in the title');
    expect(t.widget<Switch>(sw).value, isFalse, reason: 'off until switched on');
    expect(t.getRect(sw).top, lessThan(t.getRect(find.byKey(const ValueKey('sdr-pane'))).top), reason: 'up top, over the picture');
    fake.sent.clear();
    await t.tap(sw);
    await t.pump();
    expect(fake.sent, ['sdr on 30', 'sdr stream 4', 'sdr bands']);
    expect(t.widget<Switch>(sw).value, isTrue);
    expect(find.text('Turn on'), findsNothing, reason: 'on: no OFF card');
    fake.sent.clear();
    await t.tap(sw);
    await t.pump();
    expect(fake.sent, ['sdr stream off', 'sdr off']);
    expect(t.widget<Switch>(sw).value, isFalse);
    expect(find.text('Turn on'), findsOneWidget, reason: 'off: the OFF card again');
    // the OFF card's Turn on lights the switch too
    await t.tap(find.text('Turn on'));
    await t.pump();
    expect(t.widget<Switch>(sw).value, isTrue);
    await _done(t);
  });

  testWidgets('a sideways drag scrolls along the spectrum: the picture follows, retunes go out as it moves (40 ms apart at most, 1 MHz or more), a flick glides on, the waterfall keeps its history', (t) async {
    await _phone(t);
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend(now: () => t.binding.clock.now());
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    final (wifi, _) = _split(_console());
    for (final l in wifi) {
      b.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(_freq(t), '2442');
    expect(find.byKey(const ValueKey('sdr-title')), findsOneWidget);
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-title'))).data, 'WI-FI 2.4');
    final s = b.ctl.sdr;
    final rows0 = s.rows.length;
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final plotW = spec.width - SdrPlot.left - SdrPlot.right;
    final ppm = plotW / 80; // px a MHz

    // a long press puts a marker
    await t.longPressAt(Offset(spec.left + SdrPlot.left + plotW * 0.5, spec.top + 60));
    await t.pump();

    // a slow drag to the right: lower frequencies come into view. Its first move, 4 px, moves the
    // picture at once (no slop to wait out) but sends nothing: a tap or a long press may move
    // that much; past 8 px it is a drag, from where the finger went down
    fake.sent.clear();
    fake.at.clear();
    final g = await t.startGesture(spec.center);
    await g.moveBy(const Offset(4, 0));
    await t.pump(const Duration(milliseconds: 16));
    expect(_freqColor(t), C.amber, reason: 'the picture moved: the phone leads');
    expect((_painter(t, 'sdr-spectrum') as SdrSpectrumPainter).view.value, closeTo(2442 - 4 / ppm, 1e-6));
    expect(_freqs(fake.sent), isEmpty);
    await g.moveBy(const Offset(16, 0));
    await t.pump(const Duration(milliseconds: 16));
    expect(_freqs(fake.sent), [(2442 - 20 / ppm).round()], reason: 'a drag now: retuned at once');
    for (var k = 0; k < 20; k++) {
      await g.moveBy(const Offset(6, 0));
      await t.pump(const Duration(milliseconds: 16));
    }
    // sent while the finger is still down, 40 ms apart or more, each a 1 MHz move or more
    final live = _freqs(fake.sent);
    final times = [for (final (i, l) in fake.sent.indexed) if (l.startsWith('sdr freq ')) fake.at[i]];
    expect(live.length, inInclusiveRange(7, 11));
    for (var i = 1; i < live.length; i++) {
      expect(live[i - 1] - live[i], greaterThanOrEqualTo(1));
      expect(times[i].difference(times[i - 1]).inMilliseconds, greaterThanOrEqualTo(40));
    }
    final want = (2442 - 140 / ppm).round();
    expect(_freq(t), '$want');
    expect(_freqColor(t), C.amber); // the phone leads
    // a spectrum from the first retune: it lands where it was tuned; the waterfall keeps the rest
    now += 0.25;
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: live.first));
    b.feed(_sdrs(40, f: live.first));
    await t.pump(const Duration(milliseconds: 300));
    expect(s.rows.length, rows0 + 1);
    expect(s.rows[1].mhz, 2442);
    expect(_freq(t), '$want'); // the view stays under the finger
    await _snap(t, 'phone_t_scroll_live');
    await g.up(); // let go slowly: it settles on a whole MHz, sent
    await t.pump(const Duration(milliseconds: 200));
    await t.pump(const Duration(milliseconds: 200));
    expect(_freqs(fake.sent).last, want);
    // the Recon's spectra come from there: the view is the Recon's again
    now += 0.25;
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: want));
    b.feed(_sdrs(41, f: want));
    await t.pump(const Duration(milliseconds: 300));
    expect(_freq(t), '$want');
    expect(_freqColor(t), isNot(C.amber));
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-title'))).data, 'MANUAL');

    // a fast drag to the left goes on by itself, easing out, still retuning
    fake.sent.clear();
    final f0 = want;
    final fl = await t.startGesture(spec.center);
    var ts = 0;
    for (var k = 0; k < 6; k++) {
      ts += 16;
      await fl.moveBy(const Offset(-30, 0), timeStamp: Duration(milliseconds: ts));
      await t.pump(const Duration(milliseconds: 16));
    }
    await fl.up(timeStamp: Duration(milliseconds: ts + 8));
    final atLift = _freqs(fake.sent).length;
    final seen = <int>[];
    for (var k = 0; k < 8; k++) {
      await t.pump(const Duration(milliseconds: 100));
      seen.add(int.parse(_freq(t)));
    }
    final after = _freqs(fake.sent);
    expect(after.length, greaterThan(atLift + 1)); // retunes after the finger lifted
    for (var i = 1; i < after.length; i++) {
      expect(after[i], greaterThan(after[i - 1]));
    }
    // it eased out: moving on after the lift, then still
    expect(seen.first, greaterThan(f0 + (150 / ppm).floor()));
    expect(seen[seen.length - 1], seen[seen.length - 2]);
    expect(after.last, seen.last);
    expect(after.last - f0, greaterThan((150 / ppm).round()));

    // two fingers spread: a narrower span; pinched: a wider one
    fake.sent.clear();
    var g1 = await t.startGesture(spec.center - const Offset(30, 0), pointer: 11);
    var g2 = await t.startGesture(spec.center + const Offset(30, 0), pointer: 12);
    await g1.moveBy(const Offset(-30, 0));
    await g2.moveBy(const Offset(30, 0));
    await t.pump();
    await g1.up();
    await g2.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(fake.sent.where((l) => l.startsWith('sdr rate')), ['sdr rate 40']);
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: after.last, rc: 1, rate: 40000000));
    await t.pump(const Duration(milliseconds: 300));
    fake.sent.clear();
    g1 = await t.startGesture(spec.center - const Offset(60, 0), pointer: 13);
    g2 = await t.startGesture(spec.center + const Offset(60, 0), pointer: 14);
    await g1.moveBy(const Offset(30, 0));
    await g2.moveBy(const Offset(-30, 0));
    await t.pump();
    await g1.up();
    await g2.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(fake.sent.where((l) => l.startsWith('sdr rate')), ['sdr rate 80']);
    expect(_freqs(fake.sent), isEmpty); // a pinch never scrolls

    // minutes of spectra; drag the waterfall up to go back through them
    for (var k = 0; k < 300; k++) {
      now += 0.25;
      b.feed(_sdrs(100 + k, f: after.last, sig: _wifiSig));
    }
    await t.pump(const Duration(milliseconds: 400));
    final wf = t.getRect(find.byKey(const ValueKey('sdr-waterfall')));
    final w = await t.startGesture(wf.center);
    for (var k = 1; k <= 5; k++) {
      await w.moveBy(const Offset(0, -30));
      await t.pump();
    }
    await w.up();
    await t.pump();
    expect(find.text('LIVE'), findsOneWidget);
    for (var k = 0; k < 5; k++) {
      now += 0.25;
      b.feed(_sdrs(400 + k, f: after.last));
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('LIVE'), findsOneWidget); // still back where it was
    await t.tap(find.text('LIVE'));
    await t.pump();
    expect(find.text('LIVE'), findsNothing);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('a drag goes straight across the gap between the C5\'s ranges, as the Recon\'s scroll does (never a retune inside it), and stops at 6000 and 2095, coming off the end as soon as the finger turns', (t) async {
    await _phone(t);
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    // the Recon's spectra from [f] MHz, the view its own again
    Future<void> at(int f) async {
      now += 0.25;
      b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: f));
      b.feed(_sdrs(1, f: f));
      await t.pump(const Duration(milliseconds: 400));
      expect(_freq(t), '$f');
    }

    // up from 2690: 25 MHz to the top of 2.4 GHz, and on from 4730
    await at(2690);
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final ppm = (spec.width - SdrPlot.left - SdrPlot.right) / 80; // px a MHz at 80 MS/s
    // a slow drag of [steps] moves of [mhz] each from where the finger went down (the first, 2 MHz,
    // already past the 8 px a tap may move); the finger left down
    Future<TestGesture> drag(int steps, double mhz) async {
      final g = await t.startGesture(spec.center);
      for (var k = 0; k < steps; k++) {
        await g.moveBy(Offset(-mhz * ppm, 0));
        await t.pump(const Duration(milliseconds: 50));
      }
      return g;
    }

    fake.sent.clear();
    var g = await drag(30, 2);
    await g.up();
    await t.pump(const Duration(milliseconds: 300));
    final up = _freqs(fake.sent);
    expect(up.where((f) => f > 2715 && f < 4730), isEmpty, reason: 'never inside the gap: $up');
    expect(up.where((f) => f <= 2715), isNotEmpty);
    expect(up.where((f) => f > 4730), isNotEmpty);
    for (var i = 1; i < up.length; i++) {
      expect(SdrRecv.c5.axis(up[i].toDouble()), greaterThan(SdrRecv.c5.axis(up[i - 1].toDouble())));
    }
    expect(up.last, 4765, reason: '60 MHz along the axis from 2690');
    expect(_freq(t), '4765');
    // and back down across it the same way
    await at(4765);
    fake.sent.clear();
    g = await drag(30, -2);
    await g.up();
    await t.pump(const Duration(milliseconds: 300));
    final down = _freqs(fake.sent);
    expect(down.where((f) => f > 2715 && f < 4730), isEmpty, reason: 'never inside the gap: $down');
    expect(down.last, 2690);
    // the top: held at 6000 however far the finger goes, and off it at once when the finger turns
    await at(5980);
    fake.sent.clear();
    g = await drag(20, 2);
    expect(_freq(t), '6000');
    await g.moveBy(Offset(5 * ppm, 0));
    await t.pump(const Duration(milliseconds: 50));
    expect(_freq(t), '5995');
    await g.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(_freqs(fake.sent).reduce(math.max), 6000);
    // the bottom: 2095
    await at(2110);
    fake.sent.clear();
    g = await drag(20, -2);
    expect(_freq(t), '2095');
    await g.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(_freqs(fake.sent).reduce(math.min), 2095);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('FPV flags: a red line down the spectrum and the waterfall and a chip with WATCH in the lane along the spectrum\'s top; R3\'s spill on A8 beside it none of them; WATCH sends sdr watch and opens the FPV view; the paused SDR and RESUME', (t) async {
    await _phone(t);
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in _bands()) {
      b.feed(l);
    }
    b.feed(_fpvState());
    for (var k = 0; k < 40; k++) {
      now += 0.25;
      b.feed(_fpvSpec(k));
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-title'))).data, 'FPV R3');
    // R3 flagged; A8 beside it (7 MHz off, the Recon's weaker mark) is its spill, not flagged
    expect(find.byKey(const ValueKey('sdr-flag-R3')), findsOneWidget);
    expect(find.byKey(const ValueKey('sdr-flag-A8')), findsNothing);
    expect(find.text('FPV R3 5732'), findsOneWidget);
    expect(find.text('FPV 1'), findsOneWidget); // the strip's count
    // its chip in the lane on its line, whole in the plot's width, with WATCH
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final plotW = spec.width - SdrPlot.left - SdrPlot.right;
    final lineX = SdrPlot.left + (5732 - (5732 - 20)) * plotW / 40;
    final r3 = t.getRect(find.byKey(const ValueKey('sdr-flag-R3')));
    expect(r3.left, closeTo(spec.left + lineX, 1.5));
    expect(r3.top, greaterThanOrEqualTo(spec.top));
    expect(r3.bottom, lessThanOrEqualTo(spec.top + SdrPlot.lane));
    expect(r3.left, greaterThanOrEqualTo(spec.left + SdrPlot.left - 0.01));
    expect(r3.right, lessThanOrEqualTo(spec.left + SdrPlot.left + plotW + 0.01));
    expect(find.text('WATCH'), findsOneWidget);
    // red at R3 only: its line down the spectrum and its tick on the ruler (A8's in its family's
    // colour), its line down the waterfall
    List<double> reds(String key, Color c) => [
      for (final i in _drawn(_painter(t, key), t.getSize(find.byKey(ValueKey(key)))))
        if (i.memberName == #drawLine && _same(_paintOf(i)!.color, c)) (i.positionalArguments[0] as Offset).dx,
    ];
    expect(reds('sdr-spectrum', C.red), [closeTo(lineX, 0.5), closeTo(lineX, 0.5)]);
    expect(reds('sdr-waterfall', C.red.withValues(alpha: 0.85)), [closeTo(lineX, 0.5)]);
    fake.sent.clear();
    sdrWatchOpen.value = null;
    await t.tap(find.byKey(const ValueKey('sdr-watch-R3')));
    await t.pump();
    expect(fake.sent, ['sdr watch R3']);
    expect(sdrWatchOpen.value?.label, 'R3'); // the shell opens the FPV view
    sdrWatchOpen.value = null;
    // the Recon: watching
    b.feed(_fpvState(st: 'watch', wch: 'R3'));
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('WATCHING FPV R3'), findsOneWidget); // the card
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-phase'))).data, 'WATCHING R3');
    expect(find.byKey(const ValueKey('sdr-watching')), findsOneWidget);
    expect(find.text('5732 MHZ'), findsOneWidget);
    // kept alive without being resumed: the status, not sdr on
    fake.sent.clear();
    await t.pump(const Duration(seconds: 10));
    expect(fake.sent, ['sdr']);
    // VIDEO: the FPV view again
    await t.tap(find.byKey(const ValueKey('sdr-video')));
    await t.pump();
    expect(sdrWatchOpen.value?.label, 'R3');
    sdrWatchOpen.value = null;
    fake.sent.clear();
    await t.tap(find.byKey(const ValueKey('sdr-resume')));
    await t.pump();
    expect(fake.sent, ['sdr watch off', 'sdr on', 'sdr stream 4']);
    b.feed(_fpvState());
    await t.pump(const Duration(milliseconds: 400));
    expect(find.byKey(const ValueKey('sdr-watching')), findsNothing);
    fake.sent.clear();
    await t.pump(const Duration(seconds: 10));
    expect(fake.sent, ['sdr on 30']);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('OPTIONS (its button): span, gain, detector, peak hold, FFT bins, waterfall speed, no bands or channels (SHORTCUTS has the places, SCAN FPV the scan, Prev and Next the channels), the C5\'s side, and at its end Turn the SDR off (on, when it is off)', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in [..._bands(), _state(), _sdrs(1, sig: _wifiSig, fx: _wifiFx)]) {
      b.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('WIFI 1'), findsOneWidget); // the strip's count
    expect(find.text('BLE 1'), findsOneWidget);
    await t.tap(find.text('OPTIONS'));
    await t.pumpAndSettle();
    final sheet = find.byKey(const ValueKey('sdr-options'));
    expect(sheet, findsOneWidget);
    for (final l in ['SPAN  MHZ', 'GAIN', 'DETECTOR', 'PEAK HOLD', 'FFT BINS', 'WATERFALL  ROWS A SECOND']) {
      expect(find.text(l), findsOneWidget, reason: l);
    }
    // no bands, no channels (the user: SHORTCUTS has the places now), no hop off the FPV scan
    expect(find.text('BAND'), findsNothing);
    expect(find.textContaining('CHANNELS'), findsNothing);
    expect(find.byWidgetPredicate((w) => w.key is ValueKey<String> && RegExp(r'^sdr-(band|ch)-').hasMatch((w.key! as ValueKey<String>).value)), findsNothing);
    expect(find.textContaining('HOP SPEED'), findsNothing);
    fake.sent.clear();
    Future<void> tapIn(Finder f) async {
      await t.ensureVisible(f);
      await t.pumpAndSettle();
      await t.tap(f);
      await t.pumpAndSettle();
    }

    await tapIn(find.descendant(of: sheet, matching: find.text('20')));
    await tapIn(find.byKey(const ValueKey('sdr-gain-24')));
    await tapIn(find.byKey(const ValueKey('sdr-gain--1')));
    await tapIn(find.descendant(of: sheet, matching: find.text('MEAN')));
    await tapIn(find.descendant(of: sheet, matching: find.text('OFF')));
    await tapIn(find.byKey(const ValueKey('sdr-hold-clear')));
    await tapIn(find.descendant(of: sheet, matching: find.text('2048')));
    await tapIn(find.descendant(of: sheet, matching: find.text('8/S')));
    expect(fake.sent, ['sdr rate 20', 'sdr gain 24', 'sdr gain auto', 'sdr det mean', 'sdr hold off', 'sdr hold clear', 'sdr bins 2048', 'sdr stream 8']);
    // its end, after the C5's side: Turn the SDR off, a ghost button
    final power = find.byKey(const ValueKey('sdr-power'));
    await t.ensureVisible(power);
    await t.pumpAndSettle();
    expect(t.getRect(power).top, greaterThan(t.getRect(find.text('ESP-SDR')).top), reason: 'at the end');
    final btn = t.widget<Btn>(find.ancestor(of: find.text('Turn the SDR off'), matching: find.byType(Btn)));
    expect(btn.kind, BtnKind.ghost);
    Navigator.of(t.element(sheet)).pop();
    await t.pumpAndSettle();
    // Prev and Next stay, in the strip
    fake.sent.clear();
    await t.tap(find.text('NEXT'));
    await t.tap(find.text('PREV'));
    await t.pump();
    expect(fake.sent, ['sdr ch +', 'sdr ch -']);
    // the SDR off from there: the spectra and the session let go, the sheet closed, the OFF card
    fake.sent.clear();
    await _power(t, 'Turn the SDR off');
    expect(fake.sent, ['sdr stream off', 'sdr off']);
    expect(b.sdrSession.on, isFalse);
    b.feed(_state(st: 'off', stream: 0));
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('Turn on'), findsOneWidget);
    expect(find.byKey(const ValueKey('sdr-off-why')), findsNothing, reason: 'off by hand: no why');
    // off, its end turns it on (as the OFF card's Turn on does)
    fake.sent.clear();
    await _power(t, 'Turn the SDR on');
    expect(fake.sent, ['sdr on 30', 'sdr stream 8']);
    expect(b.sdrSession.on, isTrue);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('HOP SPEED in OPTIONS while the 5.8 FPV scan runs (the newer firmware): FAST, NORMAL and SLOW, lit from the state\'s hop, sdr hop fast|normal|slow, lit at once by the Recon\'s OK; the pass it takes now in its name; none off the scan, none from a Recon that has no hop; on a desktop\'s side panel too', (t) async {
    for (final desk in [false, true]) {
      desk ? await _desktop(t) : await _phone(t);
      final b = Board(clock: () => 1000);
      final fake = FakeBackend();
      b.attach(fake);
      await t.pumpWidget(_app(b));
      await t.pump();
      await t.tap(find.text('Turn on'));
      await t.pump();
      for (final l in _bands()) {
        b.feed(l);
      }
      final hop = find.byKey(const ValueKey('sdr-hop'));
      Future<void> options() async {
        if (desk) return;
        await t.tap(find.text('OPTIONS'));
        await t.pumpAndSettle();
      }

      Future<void> close() async {
        if (desk) return;
        Navigator.of(t.element(find.byKey(const ValueKey('sdr-options')))).pop();
        await t.pumpAndSettle();
      }

      Color? lit(String l) => t.widget<Text>(find.descendant(of: hop, matching: find.text(l))).style?.color;
      List<String> litNow() => [for (final l in ['FAST', 'NORMAL', 'SLOW']) if (lit(l) == C.orange) l];
      Future<void> state(String l) async {
        b.feed(l);
        b.feed(_sdrs(1, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: _sweepFx));
        await t.pump(const Duration(milliseconds: 400));
      }

      // the scan, its hop normal (8 frames a step), a pass 1.5 s
      await state(_scanState(hop: 8, pass: 1500));
      await options();
      await t.ensureVisible(hop);
      await t.pumpAndSettle();
      expect(hop, findsOneWidget, reason: desk ? 'desktop' : 'phone');
      expect(find.text('HOP SPEED  PASS 1.5 S'), findsOneWidget);
      expect(litNow(), ['NORMAL']);
      final where = desk ? find.byKey(const ValueKey('sdr-side')) : find.byKey(const ValueKey('sdr-options'));
      expect(find.descendant(of: where, matching: find.text('BAND')), findsNothing);
      // SLOW: sdr hop slow; the Recon's OK lights it before its next state line
      fake.sent.clear();
      await t.tap(find.descendant(of: hop, matching: find.text('SLOW')));
      await t.pump();
      expect(fake.sent, ['sdr hop slow']);
      b.feed('OK sdr hop 16');
      await t.pump(const Duration(milliseconds: 400));
      expect(b.ctl.sdr.hop, 16);
      expect(litNow(), ['SLOW']);
      fake.sent.clear();
      await t.tap(find.descendant(of: hop, matching: find.text('FAST')));
      await t.pump();
      expect(fake.sent, ['sdr hop fast']);
      // the state's hop: 4 lights FAST; one set by number off the three lights none
      await state(_scanState(hop: 4, pass: 900));
      expect(litNow(), ['FAST']);
      expect(find.text('HOP SPEED  PASS 0.9 S'), findsOneWidget);
      await state(_scanState(hop: 12, pass: 2100));
      expect(litNow(), isEmpty);
      // a sweep line's pass (pms) is the newer one
      b.feed(_sdrs(2, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, at: 5700, pms: 2400));
      await t.pump(const Duration(milliseconds: 400));
      expect(find.text('HOP SPEED  PASS 2.4 S'), findsOneWidget);
      // no pass yet: just its name
      await state(_scanState(hop: 8, pass: 0));
      expect(find.text('HOP SPEED'), findsOneWidget);
      await close();
      // a Recon whose firmware has no hop: the scan, but no HOP SPEED
      await state(_state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: 2));
      await options();
      expect(hop, findsNothing);
      expect(find.textContaining('HOP SPEED'), findsNothing);
      await close();
      // off the scan (its hop still said): none
      b.feed(_state(hop: 8, fpvscan: 0));
      b.feed(_sdrs(3, sig: _wifiSig));
      await t.pump(const Duration(milliseconds: 400));
      await options();
      expect(hop, findsNothing);
      await close();
      expect(t.takeException(), isNull);
      await _done(t);
    }
  });

  testWidgets('SHORTCUTS (its button): a sheet from the bottom as OPTIONS is (its title and the view\'s name), each section a row as OPTIONS has them (the small silk name, then a wrap of chips), each place a chip as a band\'s channels had them (its name over its MHz, lit in the accent); places on the spectrum only, never a mode: a tap tunes the Recon there by hand at 80 MHz (sdr freq, sdr rate 80, the spectra again) and closes the sheet, from a band\'s view, a channel and a sweep alike; the place whose 80 MHz holds the tuning is lit (none on a sweep); on a desktop the side panel\'s button opens it', (t) async {
    await _phone(t);
    t.view.padding = const FakeViewPadding(top: 24 * 2.625, bottom: 24 * 2.625); // the status bar, the gesture bar
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in [..._bands(), _state(), _sdrs(1, sig: _wifiSig, fx: _wifiFx)]) {
      b.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    final sheet = find.byKey(const ValueKey('sdr-shortcuts')), options = find.byKey(const ValueKey('sdr-options'));
    Finder place(String name) => find.byKey(ValueKey('sdr-place-$name'));
    Future<void> open() async {
      await t.tap(find.text('SHORTCUTS'));
      await t.pumpAndSettle();
      expect(sheet, findsOneWidget);
    }

    Future<void> go(String name) async {
      await t.ensureVisible(place(name));
      await t.pumpAndSettle();
      fake.sent.clear();
      await t.tap(place(name));
      await t.pumpAndSettle();
      expect(sheet, findsNothing, reason: 'a place picked closes the sheet');
    }

    // a chip's look: its fill, its corners and edge, its two lines' styles
    (Color?, ShapeBorder?, TextStyle?, TextStyle?) look(Finder chip) {
      final m = t.widget<Material>(chip);
      final lines = t.widgetList<Text>(find.descendant(of: chip, matching: find.byType(Text))).toList();
      expect(lines, hasLength(2));
      return (m.color, m.shape, lines[0].style, lines[1].style);
    }

    final lit = C.accent.withValues(alpha: 0.14);
    List<String> litNow() => [
      for (final (_, places) in sdrPlaces)
        for (final (name, _) in places)
          if (t.widget<Material>(place(name)).color == lit) name,
    ];

    // OPTIONS first: how it names a row
    await t.tap(find.text('OPTIONS'));
    await t.pumpAndSettle();
    final rowLabel = t.widget<Text>(find.descendant(of: options, matching: find.text('GAIN'))).style;
    Navigator.of(t.element(options)).pop();
    await t.pumpAndSettle();
    expect(options, findsNothing);
    // the chip, off and lit, as a band's channels had it: the ground or the accent's tint, 3 px
    // corners with a silk or an accent edge, its name in bold mono over its MHz in small silk
    final chOff = (
      C.bg,
      const RoundedRectangleBorder(borderRadius: BorderRadius.all(Radius.circular(3)), side: BorderSide(color: C.silkLine)),
      const TextStyle(fontFamily: mono, fontSize: 13, fontWeight: FontWeight.w700, color: C.text),
      const TextStyle(fontFamily: mono, fontSize: 8.5, fontWeight: FontWeight.w600, letterSpacing: 0.6, color: C.silk),
    );
    final chOn = (
      C.accent.withValues(alpha: 0.14),
      RoundedRectangleBorder(borderRadius: const BorderRadius.all(Radius.circular(3)), side: BorderSide(color: C.accent.withValues(alpha: 0.9))),
      TextStyle(fontFamily: mono, fontSize: 13, fontWeight: FontWeight.w700, color: C.accent),
      TextStyle(fontFamily: mono, fontSize: 8.5, fontWeight: FontWeight.w600, letterSpacing: 0.6, color: C.accent),
    );

    // SHORTCUTS: a sheet from the bottom, as OPTIONS is, with its title and the view's name
    await open();
    expect(find.ancestor(of: sheet, matching: find.byType(BottomSheet)), findsOneWidget);
    expect(find.descendant(of: sheet, matching: find.text('SHORTCUTS')), findsOneWidget);
    expect(t.widget<Text>(find.descendant(of: sheet, matching: find.text('WI-FI 2.4')).first).style?.color, C.accent, reason: 'the view\'s name on the title\'s right');
    expect(find.descendant(of: sheet, matching: find.byType(Icon)), findsNothing, reason: 'no icons: names and chips');
    // each section a row as OPTIONS has them, its places a wrap of chips as a band's channels'
    for (final (section, places) in sdrPlaces) {
      final labels = t.widgetList<Text>(find.descendant(of: sheet, matching: find.text(section)));
      expect(labels.where((w) => w.style == rowLabel), hasLength(1), reason: '$section: its name as OPTIONS names a row');
      final wrap = t.widget<Wrap>(find.ancestor(of: place(places.first.$1), matching: find.byType(Wrap)));
      expect((wrap.spacing, wrap.runSpacing), (6.0, 6.0), reason: section);
      for (final (name, mhz) in places) {
        expect(find.descendant(of: place(name), matching: find.text(name)), findsOneWidget, reason: name);
        expect(find.descendant(of: place(name), matching: find.text('$mhz')), findsOneWidget, reason: name);
      }
    }
    expect(find.descendant(of: sheet, matching: find.text('FREE')), findsNothing, reason: 'places only');
    // the chips: BLE 39 off, BLUETOOTH (2441, lit at 2442) on
    expect(litNow(), ['BLUETOOTH']);
    expect(look(place('BLE 39')), chOff);
    expect(look(place('BLUETOOTH')), chOn);
    // a tap: there by hand at 80 MHz, the spectra again; no band, no mode
    await go('BLE 37+38');
    expect(fake.sent, ['sdr freq 2414', 'sdr rate 80', 'sdr stream 4']);
    // from a channel's view (Wi-Fi 6 zoomed in, 20 MHz): WI-FI 6 lit; another place
    b.feed(_state(ch: '6', chi: 6, f: 2437, rc: 2, rate: 20000000, span: 20));
    b.feed(_sdrs(2, f: 2437, sr: 20000000));
    await t.pump(const Duration(milliseconds: 400));
    await open();
    expect(litNow(), ['WI-FI 6']);
    await _snap(t, 'phone_19_shortcuts', ratio: 2.625);
    await go('UNII-3');
    expect(fake.sent, ['sdr freq 5775', 'sdr rate 80', 'sdr stream 4']);
    // from a sweep (the 5.8 FPV scan): nothing lit (a sweep is no place); a place down the sheet
    b.feed(_state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: 2));
    for (var k = 0; k < 3; k++) {
      now += 1;
      b.feed(_sdrs(10 + k, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: _sweepFx));
    }
    await t.pump(const Duration(milliseconds: 400));
    await open();
    expect(litNow(), isEmpty);
    await go('n41 HIGH');
    expect(fake.sent, ['sdr freq 2640', 'sdr rate 80', 'sdr stream 4']);
    await open();
    await go('5 RANGE');
    expect(fake.sent, ['sdr freq 5365', 'sdr rate 80', 'sdr stream 4']);
    expect(fake.sent.where((l) => l.startsWith('sdr band')), isEmpty);
    // the Recon there (MANUAL, 80 MHz): that place lit; the barrier closes the sheet
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 5365));
    b.feed(_sdrs(20, f: 5365));
    await t.pump(const Duration(milliseconds: 400));
    await open();
    expect(litNow(), ['5 RANGE']);
    await t.tapAt(const Offset(200, 40));
    await t.pumpAndSettle();
    expect(sheet, findsNothing);
    expect(t.takeException(), isNull);
    await _done(t);

    // a desktop window: the side panel's button opens the same sheet
    await _desktop(t);
    final d = Board(clock: () => 1000);
    final dfake = FakeBackend();
    d.attach(dfake);
    await t.pumpWidget(_app(d));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in [..._bands(), _state(), _sdrs(1, sig: _wifiSig, fx: _wifiFx)]) {
      d.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(find.byKey(const ValueKey('sdr-actions')), findsNothing);
    await t.tap(find.byKey(const ValueKey('sdr-side-shortcuts')));
    await t.pumpAndSettle();
    expect(find.ancestor(of: sheet, matching: find.byType(BottomSheet)), findsOneWidget);
    expect(t.getRect(place('WI-FI 6E')).top, t.getRect(place('UNII-1')).top, reason: 'Wi-Fi 5\'s six in a row');
    dfake.sent.clear();
    await t.tap(place('FPV 5.8'));
    await t.pumpAndSettle();
    expect(dfake.sent, ['sdr freq 5800', 'sdr rate 80', 'sdr stream 4']);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('a drag moves the picture from its very first move and retunes left and right in every kind of view (a band\'s, a channel\'s, MANUAL, a sweep, which it leaves), in the tab and in full screen; short of 8 px it may still be a tap (the picture goes back, nothing sent) or a long press (the marker)', (t) async {
    await _phone(t);
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in _bands()) {
      b.feed(l);
    }
    var seq = 0;
    // each view: its name, its state line, its spectra's centre and span, whether a sweep
    final views = <(String, String, int, int, bool)>[
      ('WI-FI 2.4', _state(), 2442, 80000000, false),
      ('BLE CH 37', _state(band: 'ble', bname: 'BLE', ch: '37', chi: 1, nch: 40, f: 2402, rc: 5, rate: 4000000, span: 4), 2402, 4000000, false),
      ('MANUAL', _state(band: 'manual', bname: 'MANUAL', nch: 0, f: 5200), 5200, 80000000, false),
      ('5.8 FPV SCAN', _state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true), 5795, 310000000, true),
    ];
    SdrSpectrumPainter painter() => _painter(t, 'sdr-spectrum') as SdrSpectrumPainter;
    for (final full in [false, true]) {
      if (full) {
        await t.tap(find.byTooltip('Full screen'));
        await _sheet(t);
      }
      for (final (what, state, f, sr, sw) in views) {
        final where = '$what${full ? ', full screen' : ''}';
        b.feed(state);
        for (var k = 0; k < 6; k++) {
          now += 0.25;
          b.feed(_sdrs(seq++, f: f, sr: sr, sw: sw));
        }
        await t.pump(const Duration(seconds: 4)); // the last view's drag let go of
        expect(painter().view.value, isNull, reason: '$where: the Recon\'s view');
        final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
        final plotW = spec.width - SdrPlot.left - SdrPlot.right;
        final ppm = plotW / (sr / 1e6), ppmLive = plotW / ((sw ? 80000000 : sr) / 1e6);
        // the first move, 3 px to the left: the picture follows at once; nothing sent yet
        fake.sent.clear();
        final g = await t.startGesture(spec.center);
        await g.moveBy(const Offset(-3, 0));
        await t.pump();
        expect(painter().view.value, closeTo(f + 3 / ppm, 1e-6), reason: '$where: moved on the first move');
        expect(fake.sent, isEmpty, reason: '$where: not a drag yet');
        // past 8 px a drag, from where the finger went down (a sweep left for the live span, from
        // its centre): then 2 MHz moves of the live span, each retuned as it goes
        await g.moveBy(const Offset(-9, 0));
        await t.pump(const Duration(milliseconds: 50));
        expect(painter().view.value, closeTo(f + 12 / ppmLive, 1e-6), reason: where);
        for (var k = 0; k < 3; k++) {
          await g.moveBy(Offset(-2 * ppmLive, 0));
          await t.pump(const Duration(milliseconds: 50));
        }
        final to = (f + 12 / ppmLive + 6).round();
        expect(_freq(t), '$to', reason: where);
        expect(_freqs(fake.sent).last, to, reason: '$where: retuned where the finger took it');
        if (sw) expect(_freqs(fake.sent).first, (f + 12 / ppmLive).round(), reason: '$where: off the sweep at once');
        // and back the other way, right: lower
        for (var k = 0; k < 4; k++) {
          await g.moveBy(Offset(2 * ppmLive, 0));
          await t.pump(const Duration(milliseconds: 50));
        }
        expect(_freqs(fake.sent).last, to - 8, reason: '$where: left and right');
        await g.up();
        await t.pump(const Duration(milliseconds: 300));
      }
    }
    // a tap that wobbles 3 px: back where it was, nothing sent
    b.feed(views.first.$2);
    b.feed(_sdrs(seq++));
    await t.pump(const Duration(seconds: 4));
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    fake.sent.clear();
    final tap = await t.startGesture(spec.center);
    await tap.moveBy(const Offset(3, 1));
    await t.pump();
    expect(painter().view.value, isNotNull);
    await tap.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(painter().view.value, isNull, reason: 'a tap: the picture back');
    expect(fake.sent, isEmpty);
    // a long press that wobbles 3 px: the marker, nothing sent, the picture back
    final press = await t.startGesture(spec.center);
    await press.moveBy(const Offset(-3, 0));
    await t.pump(const Duration(milliseconds: 600));
    // (where the finger went down: the plot starts SdrPlot.left in)
    expect(painter().marker, closeTo(2442 - 40 + (spec.width / 2 - SdrPlot.left) * 80 / (spec.width - SdrPlot.left - SdrPlot.right), 0.01));
    expect(painter().view.value, isNull);
    await press.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(fake.sent, isEmpty);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('no swipe opens a panel: up or down the spectrum nothing opens (no SHORTCUTS, no OPTIONS), nothing is sent and the picture stays, nor on the SDR switched off; up the waterfall goes back through its history; SHORTCUTS and OPTIONS open from their buttons', (t) async {
    await _phone(t);
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in [..._bands(), _state(fx: 2)]) {
      b.feed(l);
    }
    for (var k = 0; k < 300; k++) {
      now += 0.25;
      b.feed(_sdrs(k, sig: _wifiSig, fx: _wifiFx));
    }
    await t.pump(const Duration(milliseconds: 400));
    final shortcuts = find.byKey(const ValueKey('sdr-shortcuts')), options = find.byKey(const ValueKey('sdr-options'));
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    fake.sent.clear();
    for (final dy in [90.0, -90.0, 160.0, -160.0]) {
      await t.dragFrom(spec.center - Offset(0, dy / 2), Offset(0, dy));
      await t.pumpAndSettle();
      expect(shortcuts, findsNothing, reason: 'a swipe of $dy');
      expect(options, findsNothing, reason: 'a swipe of $dy');
    }
    await t.flingFrom(spec.center, const Offset(0, 140), 1500);
    await t.pumpAndSettle();
    await t.flingFrom(spec.center, const Offset(0, -140), 1500);
    await t.pumpAndSettle();
    expect(shortcuts, findsNothing);
    expect(options, findsNothing);
    expect(fake.sent, isEmpty, reason: 'nothing sent');
    expect(_freqColor(t), isNot(C.amber), reason: 'the picture stayed');
    // up the waterfall: back through its history
    final wf = t.getRect(find.byKey(const ValueKey('sdr-waterfall')));
    await t.dragFrom(wf.center, const Offset(0, -120));
    await t.pump();
    expect(find.text('LIVE'), findsOneWidget);
    expect(fake.sent, isEmpty);
    await t.tap(find.text('LIVE'));
    await t.pump();
    // the SDR switched off (OPTIONS, Turn the SDR off): its card takes no swipe either
    await _power(t, 'Turn the SDR off');
    b.feed(_state(st: 'off', stream: 0));
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('Turn on'), findsOneWidget);
    final card = t.getRect(find.byKey(const ValueKey('sdr-pane')));
    for (final dy in [140.0, -140.0]) {
      await t.flingFrom(card.center, Offset(0, dy), 1500);
      await t.pumpAndSettle();
      expect(shortcuts, findsNothing);
      expect(options, findsNothing);
    }
    // the buttons do
    await t.tap(find.text('SHORTCUTS'));
    await t.pumpAndSettle();
    expect(shortcuts, findsOneWidget);
    await t.tapAt(const Offset(200, 40)); // the barrier, over the sheet
    await t.pumpAndSettle();
    expect(shortcuts, findsNothing);
    await t.tap(find.text('OPTIONS'));
    await t.pumpAndSettle();
    expect(options, findsOneWidget);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('SCAN FPV, the strip\'s last action: the 5.8 FPV scan (sdr band mon58, as the band picker starts it), lit while the Recon\'s state says it; all seven actions whole at 412 and 360 px, in the tab, in full screen and on its side; the scan\'s FPV marks still open the FPV watch', (t) async {
    // each action whole: its icon and label at full size, inside its cell
    void whole(Finder actions, String where) {
      final boxes = find.descendant(of: actions, matching: find.byType(FittedBox)).evaluate().toList();
      expect(boxes, hasLength(7), reason: where);
      for (final e in boxes) {
        final box = e.renderObject! as RenderBox;
        final child = (e.renderObject! as RenderObjectWithChildMixin<RenderBox>).child!;
        expect(child.size.width, lessThanOrEqualTo(box.size.width + 0.01), reason: 'whole, not shrunk ($where)');
        expect(child.size.height, lessThanOrEqualTo(box.size.height + 0.01), reason: 'whole, not shrunk ($where)');
      }
    }

    final strip = find.byKey(const ValueKey('sdr-actions')), side = find.byKey(const ValueKey('sdr-actions-side'));
    Color scanColour() => t.widget<Icon>(find.byIcon(Ph.drone)).color!;
    for (final w in [412.0, 360.0]) {
      t.view.physicalSize = Size(w * 2.625, 915 * 2.625);
      t.view.devicePixelRatio = 2.625;
      addTearDown(t.view.reset);
      var now = 1000.0;
      final b = Board(clock: () => now);
      final fake = FakeBackend();
      b.attach(fake);
      sdrWatchOpen.value = null;
      await t.pumpWidget(_app(b));
      await t.pump();
      await t.tap(find.text('Turn on'));
      await t.pump();
      for (final l in [..._bands(), _state(), _sdrs(1, sig: _wifiSig)]) {
        b.feed(l);
      }
      await t.pump(const Duration(milliseconds: 400));
      whole(strip, 'the tab, $w px');
      expect(find.descendant(of: strip, matching: find.text('SCAN FPV')), findsOneWidget);
      expect(scanColour(), C.text, reason: 'not lit: no scan');
      // a tap: the scan, as the band picker starts it
      fake.sent.clear();
      await t.tap(find.text('SCAN FPV'));
      await t.pump();
      expect(fake.sent, ['sdr band mon58', 'sdr stream 4']);
      // the Recon scanning: lit
      b.feed(_state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: 2));
      for (var k = 0; k < 10; k++) {
        now += 1;
        b.feed(_sdrs(10 + k, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: _sweepFx));
      }
      await t.pump(const Duration(seconds: 4));
      expect(scanColour(), C.orange, reason: 'lit while it runs ($w px)');
      // the scan's FPV marks: WATCH opens the FPV watch
      fake.sent.clear();
      await t.tap(find.byKey(const ValueKey('sdr-watch-R3')));
      await t.pump();
      expect(fake.sent, ['sdr watch R3']);
      expect(sdrWatchOpen.value?.label, 'R3');
      sdrWatchOpen.value = null;
      // full screen, upright and on its side
      await t.tap(find.byTooltip('Full screen'));
      await _sheet(t);
      whole(strip, 'full screen, $w px');
      expect(scanColour(), C.orange);
      t.view.physicalSize = Size(915 * 2.625, w * 2.625);
      await t.pump();
      await t.pump(const Duration(milliseconds: 300));
      whole(side, 'on its side, $w px');
      expect(find.descendant(of: side, matching: find.text('SCAN FPV')), findsOneWidget);
      t.view.physicalSize = Size(w * 2.625, 915 * 2.625);
      await t.pump();
      await t.tap(find.byTooltip('Close'));
      await _sheet(t);
      expect(t.takeException(), isNull);
      await _done(t);
    }
  });

  testWidgets('SCAN FPV is a toggle, on exactly while the Recon\'s state says the 5.8 FPV scan. Off, a tap remembers where the SDR is and starts the scan; on, a tap goes back there: free tuning (sdr freq, sdr rate, sdr bins), a band and its channel (sdr band, sdr ch), another sweep (its band), in the tab or its full screen alike; with nothing to go back to (the scan started on the Recon\'s own screen, or left and started again since) to Wi-Fi 2.4 at 80 MHz; left any other way, it shows off. With SDR_PNG_DIR set, the strip off and on', (t) async {
    await _phone(t);
    t.view.padding = const FakeViewPadding(top: 24 * 2.625, bottom: 24 * 2.625);
    if (_pngDir != null) debugDisableShadows = false;
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in _bands()) {
      b.feed(l);
    }
    var seq = 0;
    // the Recon's state [state], then [n] spectra from there
    Future<void> at(String state, {int f = 2442, int sr = 80000000, bool sw = false, int n = 4}) async {
      b.feed(state);
      for (var k = 0; k < n; k++) {
        now += sw ? 1 : 0.25;
        b.feed(_sdrs(seq++, f: f, sr: sr, sw: sw, sig: sw ? _sweepSig : _wifiSig, fx: sw ? _sweepFx : _wifiFx));
      }
      await t.pump(const Duration(milliseconds: 400));
    }

    final scan = _state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: 2);
    Future<void> scanning({int n = 4}) => at(scan, f: 5795, sr: 310000000, sw: true, n: n);
    Color colour() => t.widget<Icon>(find.byIcon(Ph.drone)).color!;
    Future<List<String>> tap() async {
      fake.sent.clear();
      await t.tap(find.text('SCAN FPV'));
      await t.pump();
      return [...fake.sent];
    }

    // free tuning, 2450 at 20 MHz and 2048 bins: off; a tap starts the scan; on; a tap goes back
    await at(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 2450, rc: 2, rate: 20000000).replaceFirst('"bins":1024', '"bins":2048'), f: 2450, sr: 20000000);
    expect(colour(), C.text, reason: 'off');
    expect(await tap(), ['sdr band mon58', 'sdr stream 4']);
    expect(colour(), C.text, reason: 'off until the Recon says the scan');
    await scanning();
    expect(colour(), C.orange, reason: 'on: the state says the scan');
    expect(await tap(), ['sdr freq 2450', 'sdr rate 20', 'sdr bins 2048', 'sdr stream 4']);
    // a band and the channel picked: Wi-Fi 2.4, channel 6 (the strip off, then on: the pictures)
    await at(_state(ch: '6', chi: 6, f: 2437, rc: 2, rate: 20000000, span: 20), f: 2437, sr: 20000000, n: 120);
    expect(colour(), C.text);
    await _snap(t, 'phone_20_scan_off', ratio: 2.625);
    expect(await tap(), ['sdr band mon58', 'sdr stream 4']);
    await scanning(n: 40);
    expect(colour(), C.orange);
    await _snap(t, 'phone_21_scan_on', ratio: 2.625);
    expect(await tap(), ['sdr band wifi24', 'sdr ch 6', 'sdr stream 4']);
    // another sweep: ALL 2.4 GHZ
    await at(_state(band: 'all24', bname: 'ALL 2.4 GHZ', nch: 0, f: 2405, span: 620, sw: true), f: 2405, sr: 620000000, sw: true);
    expect(await tap(), ['sdr band mon58', 'sdr stream 4']);
    await scanning();
    expect(await tap(), ['sdr band all24', 'sdr stream 4']);
    // nothing remembered: the scan started on the Recon's own screen
    await at(_state());
    await scanning();
    expect(colour(), C.orange);
    expect(await tap(), ['sdr freq 2437', 'sdr rate 80', 'sdr stream 4']);
    // left any other way (a drag, a shortcut, a band picked): off; started again on the Recon:
    // nothing to go back to, Wi-Fi 2.4 at 80 MHz
    await at(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 5800), f: 5800);
    expect(await tap(), ['sdr band mon58', 'sdr stream 4']);
    await scanning();
    expect(colour(), C.orange);
    await at(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 5820), f: 5820);
    expect(colour(), C.text, reason: 'the scan left another way: off');
    await scanning();
    expect(await tap(), ['sdr freq 2437', 'sdr rate 80', 'sdr stream 4']);
    // the tab's view and its full screen share it: started in the tab, back from the full screen
    await at(_state(ch: '11', chi: 11, f: 2462, rc: 2, rate: 20000000, span: 20), f: 2462, sr: 20000000);
    expect(await tap(), ['sdr band mon58', 'sdr stream 4']);
    await scanning();
    await t.tap(find.byTooltip('Full screen'));
    await _sheet(t);
    expect(colour(), C.orange, reason: 'on in full screen too');
    expect(await tap(), ['sdr band wifi24', 'sdr ch 11', 'sdr stream 4']);
    await t.tap(find.byTooltip('Close'));
    await _sheet(t);
    expect(t.takeException(), isNull);
    debugDisableShadows = true;
    await _done(t);
  });

  testWidgets('the 5.8 monitor: the sweep\'s wide axis, its name, the FPV ruler; Prev and Next have nothing to step through; a drag leaves it (the drags on a sweep, below)', (t) async {
    await _phone(t);
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in _bands()) {
      b.feed(l);
    }
    b.feed(_state(band: 'mon58', bname: '5.8 MONITOR', nch: 0, f: 5795, span: 310, sw: true, fx: 2));
    for (var k = 0; k < 30; k++) {
      now += 1;
      b.feed(_sdrs(k, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: _sweepFx));
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-title'))).data, '5.8 MONITOR');
    expect(find.text('5640 - 5950'), findsOneWidget);
    expect(find.textContaining('SPAN 310 MHZ'), findsOneWidget);
    expect(find.byKey(const ValueKey('sdr-flag-R3')), findsOneWidget);
    expect(find.byKey(const ValueKey('sdr-flag-E2')), findsOneWidget);
    // the Prev and Next channel steps have nothing to step through
    fake.sent.clear();
    await t.tap(find.text('PREV'));
    await t.tap(find.text('NEXT'));
    await t.pump();
    expect(fake.sent, isEmpty);
    // a drag leaves the sweep for a live view that follows the finger: its first retune where
    // the drag took the view from the sweep's centre, at the live span (80 MHz)
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final ppm = (spec.width - SdrPlot.left - SdrPlot.right) / 80;
    final g = await t.startGesture(spec.center + const Offset(0, 30));
    for (var k = 0; k < 10; k++) {
      await g.moveBy(const Offset(12, 0));
      await t.pump(const Duration(milliseconds: 16));
    }
    await g.up();
    await t.pump(const Duration(milliseconds: 400));
    expect(_freqs(fake.sent).first, (5795 - 12 / ppm).round());
    expect(_freqs(fake.sent).last, lessThan(5795 - 25));
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('a drag on a sweep (the 5.8 FPV scan), as on the Recon\'s own screen: off the sweep from its centre, sdr freq there at once (tuning by hand ends a sweep); then the view follows the finger at the live span the Recon tunes at (its state\'s rate, not the sweep\'s range: no jump in scale, before or after the live spectra come), retuned as it goes; a flick glides on; the Recon\'s live spectra take over where it went; Prev and Next once it is off the sweep band; the wheel and a trackpad sideways leave a sweep the same way', (t) async {
    await _phone(t);
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    var seq = 0;
    void sweep() {
      b.feed(_state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: 2));
      for (var k = 0; k < 20; k++) {
        now += 1;
        b.feed(_sdrs(seq++, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: _sweepFx));
      }
    }

    void live(int f, {int n = 4}) {
      b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: f, fx: 2));
      for (var k = 0; k < n; k++) {
        now += 0.25;
        b.feed(_sdrs(seq++, f: f, sig: _sweepSig, fx: _fpvFx));
      }
    }

    for (final l in _bands()) {
      b.feed(l);
    }
    sweep();
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('5640 - 5950'), findsOneWidget, reason: 'the sweep\'s range');
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final plotW = spec.width - SdrPlot.left - SdrPlot.right;
    final ppm = plotW / 80; // the live span's pixels a MHz: 80 MS/s, the state's rate

    // a first move short of 8 px: the sweep's picture follows the finger, nothing sent (a tap
    // or a long press may move that much)
    fake.sent.clear();
    final g = await t.startGesture(spec.center);
    await g.moveBy(const Offset(4, 0));
    await t.pump(const Duration(milliseconds: 16));
    expect(fake.sent, isEmpty);
    expect(find.text('5640 - 5950'), findsOneWidget, reason: 'still the sweep');
    // past 8 px, 2 MHz of the live span from where the finger went down: off the sweep at once,
    // from its centre, retuned where the drag took it
    await g.moveBy(Offset(2 * ppm - 4, 0));
    await t.pump(const Duration(milliseconds: 50));
    expect(fake.sent, ['sdr freq 5793']);
    expect(_freq(t), '5793');
    expect(_freqColor(t), C.amber, reason: 'the phone leads');
    expect(find.text('5640 - 5950'), findsNothing, reason: 'drawn as the live view it is becoming');
    expect(find.textContaining('SPAN 80 MHZ'), findsOneWidget);
    expect(find.textContaining('SWEEP'), findsNothing);
    // the plots drawn at the live span round the centre: the FPV flags' red lines (R3 5732, E2
    // 5685) where 80 MHz round 5795 puts them, past its left edge, not where the sweep had them
    List<double> reds(String key, Color c) => [
      for (final i in _drawn(_painter(t, key), t.getSize(find.byKey(ValueKey(key)))))
        if (i.memberName == #drawLine && (i.positionalArguments.last as Paint).color.toARGB32() == c.toARGB32()) (i.positionalArguments[0] as Offset).dx,
    ];
    final at = [for (final f in [5732, 5685]) closeTo(SdrPlot.left + (f - 5753) * ppm, 0.5)];
    expect(reds('sdr-spectrum', C.red), at);
    expect(reds('sdr-waterfall', C.red.withValues(alpha: 0.85)), at);
    // 8 MHz more of the live span to the right: 8 MHz down (at the sweep's 310 it would be 31)
    for (var k = 0; k < 4; k++) {
      await g.moveBy(Offset(2 * ppm, 0));
      await t.pump(const Duration(milliseconds: 50));
    }
    expect(_freq(t), '5785');
    expect(_freqs(fake.sent), [5793, 5791, 5789, 5787, 5785]);
    // the Recon off the sweep: where it went, MANUAL, its live spectra; the view stays under the
    // finger, and goes on at the same pixels a MHz
    b.feed('OK sdr freq 5785');
    live(5785);
    await t.pump(const Duration(milliseconds: 300));
    expect(_freq(t), '5785');
    for (var k = 0; k < 5; k++) {
      await g.moveBy(Offset(2 * ppm, 0));
      await t.pump(const Duration(milliseconds: 50));
    }
    expect(_freq(t), '5775');
    expect(_freqs(fake.sent).last, 5775);
    // let go slowly: it settles there; the Recon's spectra from there, the view is the Recon's
    await t.pump(const Duration(milliseconds: 200));
    await g.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(_freqs(fake.sent).last, 5775);
    live(5775);
    await t.pump(const Duration(milliseconds: 300));
    expect(_freq(t), '5775');
    expect(_freqColor(t), isNot(C.amber));
    expect(find.textContaining('SPAN 80 MHZ'), findsOneWidget);
    // a flick to the left: it goes on by itself, retuning, and eases out
    fake.sent.clear();
    final fl = await t.startGesture(spec.center);
    var ts = 0;
    for (var k = 0; k < 6; k++) {
      ts += 16;
      await fl.moveBy(const Offset(-30, 0), timeStamp: Duration(milliseconds: ts));
      await t.pump(const Duration(milliseconds: 16));
    }
    await fl.up(timeStamp: Duration(milliseconds: ts + 8));
    final atLift = _freqs(fake.sent).length;
    for (var k = 0; k < 8; k++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    final glided = _freqs(fake.sent);
    expect(glided.length, greaterThan(atLift + 1), reason: 'retunes after the finger lifted');
    expect(glided.last, greaterThan(5775 + (150 / ppm).floor()));
    // off the sweep band, Prev and Next step again
    live(glided.last);
    await t.pump(const Duration(milliseconds: 300));
    fake.sent.clear();
    await t.tap(find.text('NEXT'));
    await t.pump();
    expect(fake.sent, ['sdr ch +']);

    // the wheel sideways on a sweep: off it at once, where the wheel took the view at the live span
    sweep();
    await t.pump(const Duration(seconds: 4));
    expect(find.text('5640 - 5950'), findsOneWidget);
    fake.sent.clear();
    final mouse = TestPointer(1, PointerDeviceKind.mouse);
    t.binding.handlePointerEvent(mouse.hover(spec.center));
    t.binding.handlePointerEvent(mouse.scroll(const Offset(60, 0)));
    await t.pump(const Duration(milliseconds: 400));
    expect(_freqs(fake.sent).first, (5795 + 60 / ppm).round());
    // a trackpad's two fingers sideways: off it at once from its centre, then at the live span
    sweep();
    await t.pump(const Duration(seconds: 4));
    expect(find.text('5640 - 5950'), findsOneWidget);
    fake.sent.clear();
    final pad = TestPointer(2, PointerDeviceKind.trackpad);
    t.binding.handlePointerEvent(pad.panZoomStart(spec.center));
    t.binding.handlePointerEvent(pad.panZoomUpdate(spec.center, pan: const Offset(-30, 0)));
    await t.pump(const Duration(milliseconds: 50));
    t.binding.handlePointerEvent(pad.panZoomUpdate(spec.center, pan: Offset(-30 - 10 * ppm, 0)));
    await t.pump(const Duration(milliseconds: 50));
    t.binding.handlePointerEvent(pad.panZoomEnd());
    await t.pump(const Duration(milliseconds: 400));
    expect(_freqs(fake.sent), [5795, 5805]);
    // a drag that ends where it began, the sweep's centre: still off the sweep (its centre is no
    // tuning) until the Recon's live spectra come from there
    sweep();
    await t.pump(const Duration(seconds: 4));
    fake.sent.clear();
    final back = await t.startGesture(spec.center);
    await back.moveBy(Offset(2 * ppm, 0));
    await t.pump(const Duration(milliseconds: 50));
    await back.moveBy(Offset(-2 * ppm, 0));
    await t.pump(const Duration(milliseconds: 250));
    await back.up();
    await t.pump(const Duration(milliseconds: 400));
    expect(_freqs(fake.sent), [5793, 5795]);
    expect(find.text('5640 - 5950'), findsNothing);
    expect(find.textContaining('SPAN 80 MHZ'), findsOneWidget);
    live(5795);
    await t.pump(const Duration(milliseconds: 300));
    expect(_freqColor(t), isNot(C.amber), reason: 'there: the Recon\'s view');
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('a drag on a sweep in full screen (ALL 2.4 GHZ): off it at once from its centre, then the view follows the finger at the live span, a flick glides on; on view all along (no sdr stream off), and Close brings the tab\'s view back as the Recon has it', (t) async {
    await _phone(t);
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in _bands()) {
      b.feed(l);
    }
    b.feed(_state(band: 'all24', bname: 'ALL 2.4 GHZ', nch: 0, f: 2405, span: 620, sw: true, fx: 1));
    for (var k = 0; k < 20; k++) {
      now += 1;
      b.feed(_sdrs(k, f: 2405, sr: 620000000, sw: true, sig: const [(2140.0, 10.0, 150), (2437.0, 18.0, 130)], fx: const [
        {'k': 'cell', 'f': 2140, 'l': 'B1/66', 'db': 24, 'w': 10},
      ]));
    }
    await t.pump(const Duration(milliseconds: 400));
    await t.tap(find.byTooltip('Full screen'));
    await _sheet(t);
    expect(find.byWidgetPredicate((w) => w is SdrView && w.full), findsOneWidget);
    expect(find.text('2095 - 2715'), findsOneWidget, reason: 'the sweep\'s range, full screen');
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final ppm = (spec.width - SdrPlot.left - SdrPlot.right) / 80;
    fake.sent.clear();
    final g = await t.startGesture(spec.center);
    await g.moveBy(Offset(-3 * ppm, 0));
    await t.pump(const Duration(milliseconds: 50));
    expect(fake.sent, ['sdr freq 2408'], reason: 'off the sweep at once, from its centre, where the drag took it');
    for (var k = 0; k < 3; k++) {
      await g.moveBy(Offset(-3 * ppm, 0));
      await t.pump(const Duration(milliseconds: 50));
    }
    expect(_freq(t), '2417', reason: '12 MHz of the live span to the left: 12 MHz up');
    b.feed('OK sdr freq 2417');
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 2417, fx: 1));
    for (var k = 0; k < 4; k++) {
      now += 0.25;
      b.feed(_sdrs(100 + k, f: 2417, sig: const [(2437.0, 18.0, 130)]));
    }
    await t.pump(const Duration(milliseconds: 300));
    expect(_freq(t), '2417');
    // let go with a flick: it glides on, retuning
    await g.moveBy(Offset(-3 * ppm, 0), timeStamp: const Duration(milliseconds: 1000));
    await g.moveBy(Offset(-3 * ppm, 0), timeStamp: const Duration(milliseconds: 1016));
    await g.moveBy(const Offset(-40, 0), timeStamp: const Duration(milliseconds: 1032));
    await g.up(timeStamp: const Duration(milliseconds: 1040));
    final atLift = _freqs(fake.sent).length;
    for (var k = 0; k < 8; k++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(_freqs(fake.sent).length, greaterThan(atLift + 1), reason: 'retunes after the finger lifted');
    final to = _freqs(fake.sent).last;
    expect(to, greaterThan(2417 + 6));
    expect(fake.sent.where((l) => l.startsWith('sdr stream')), isEmpty, reason: 'on view all along');
    // the Recon there; Close: the tab's view, the Recon's, nothing sent
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: to, fx: 1));
    for (var k = 0; k < 4; k++) {
      now += 0.25;
      b.feed(_sdrs(200 + k, f: to, sig: const [(2437.0, 18.0, 130)]));
    }
    await t.pump(const Duration(milliseconds: 300));
    fake.sent.clear();
    await t.tap(find.byTooltip('Close'));
    await _sheet(t);
    expect(find.byWidgetPredicate((w) => w is SdrView && w.full), findsNothing);
    expect(_freq(t), '$to');
    expect(_freqColor(t), isNot(C.amber));
    expect(fake.sent, isEmpty);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('ESP-SDR not on the C5: install from the card; the receiver on the C5\'s USB; a failure', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in _bands()) {
      b.feed(l);
    }
    b.feed(_state(st: 'noimage', slot: -1, stream: 4));
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('ESP-SDR IS NOT INSTALLED'), findsOneWidget);
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-phase'))).data, 'NOT INSTALLED');
    fake.sent.clear();
    await t.tap(find.text('Install ESP-SDR from the card'));
    await t.pump();
    expect(fake.sent, ['sdr install']);

    b.feed(_state(st: 'usb', usb: 1));
    await t.pump(const Duration(milliseconds: 400));
    expect(find.textContaining('talks to ESP-SDR directly'), findsOneWidget);
    fake.sent.clear();
    await t.tap(find.text('Take it back'));
    await t.pump();
    expect(fake.sent, ['sdr usb off']);

    b.feed(_state(st: 'fail', err: 'ESP-SDR does not answer on the link'));
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('ESP-SDR does not answer on the link'), findsOneWidget);
    fake.sent.clear();
    await t.tap(find.text('Try again'));
    await t.pump();
    expect(fake.sent, ['sdr retry']);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('a desktop window: the controls beside the plots (Prev, Next and SCAN FPV, the shortcuts, flags with WATCH, the options with no bands or channels and Turn the SDR off at their end, the receiver); a sideways wheel scrolls', (t) async {
    await _desktop(t);
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in _bands()) {
      b.feed(l);
    }
    b.feed(_fpvState());
    for (var k = 0; k < 30; k++) {
      now += 0.25;
      b.feed(_fpvSpec(k));
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(find.byKey(const ValueKey('sdr-side')), findsOneWidget);
    expect(find.byKey(const ValueKey('sdr-actions')), findsNothing);
    final pane = t.getRect(find.byKey(const ValueKey('sdr-pane')));
    expect(pane.width, greaterThan(900));
    expect(t.getRect(find.byKey(const ValueKey('sdr-waterfall'))).height, greaterThan(400));
    // the side panel's options: no bands, no channels
    final side = find.byKey(const ValueKey('sdr-side'));
    expect(find.descendant(of: side, matching: find.text('BAND')), findsNothing);
    expect(find.descendant(of: side, matching: find.textContaining('CHANNELS')), findsNothing);
    expect(find.byWidgetPredicate((w) => w.key is ValueKey<String> && RegExp(r'^sdr-(band|ch)-').hasMatch((w.key! as ValueKey<String>).value)), findsNothing);
    // its own Prev, Next and SCAN FPV at the top (the bands and channels it had are gone)
    final acts = find.byKey(const ValueKey('sdr-side-actions'));
    expect(t.getRect(acts).top, lessThan(t.getRect(find.text('SHORTCUTS').first).top));
    fake.sent.clear();
    await t.tap(find.descendant(of: acts, matching: find.text('NEXT')));
    await t.tap(find.descendant(of: acts, matching: find.text('PREV')));
    await t.pump();
    expect(fake.sent, ['sdr ch +', 'sdr ch -']);
    fake.sent.clear();
    await t.tap(find.descendant(of: acts, matching: find.text('SCAN FPV')));
    await t.pump();
    expect(fake.sent, ['sdr band mon58', 'sdr stream 4']);
    // a flag's WATCH
    fake.sent.clear();
    await t.ensureVisible(find.byKey(const ValueKey('sdr-side-watch-R3')));
    await t.pump();
    await t.tap(find.byKey(const ValueKey('sdr-side-watch-R3')));
    await t.pump();
    expect(fake.sent, ['sdr watch R3']);
    sdrWatchOpen.value = null;
    // Turn the SDR off at the end of its options, after Tune
    await t.ensureVisible(find.byKey(const ValueKey('sdr-power')));
    await t.pump();
    expect(find.descendant(of: find.byKey(const ValueKey('sdr-power')), matching: find.text('Turn the SDR off')), findsOneWidget);
    expect(t.getRect(find.byKey(const ValueKey('sdr-power'))).top, greaterThan(t.getRect(find.text('Tune to a frequency')).top));
    // a trackpad's sideways scroll: along the spectrum
    fake.sent.clear();
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final mouse = TestPointer(1, PointerDeviceKind.mouse);
    t.binding.handlePointerEvent(mouse.hover(spec.center));
    for (var k = 0; k < 4; k++) {
      t.binding.handlePointerEvent(mouse.scroll(const Offset(60, 0)));
      await t.pump(const Duration(milliseconds: 40));
    }
    await t.pump(const Duration(milliseconds: 600));
    final f = _freqs(fake.sent);
    expect(f, isNotEmpty);
    expect(f.last, greaterThan(5732));
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('over the link: the view\'s verbs reach the Recon\'s connection and its lines come back through the console; WATCH opens the app\'s FPV view', (t) async {
    await _phone(t);
    final rig = _Rig();
    await rig.up();
    await t.pumpWidget(_shell());
    await t.pump();
    expect(rig.sent, containsAll(['sdr', 'sdr bands']));
    for (final l in [..._bands(), _state()]) {
      rig.mesh.console.add(l); // as the link's lines arrive (local_mesh.dart)
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(Board.I.ctl.sdr.bands.length, 17);
    expect(find.byKey(const ValueKey('sdr-title')), findsOneWidget);
    rig.link.sent.clear();
    // the Recon's state says it runs and streams, with no session here: no OFF card, so the end of
    // OPTIONS turns it on
    expect(find.text('Turn on'), findsNothing);
    await _power(t, 'Turn the SDR on');
    expect(rig.sent, ['sdr on 30', 'sdr stream 4']);
    // an FPV flag's WATCH: the verb over the link, and the shell opens the FPV view, FPV on while
    // it is open (the SDR's own: the session stays on); the SDR view under it is out of sight,
    // so its spectra stop until it is back
    for (final l in [_fpvState(), for (var k = 0; k < 4; k++) _fpvSpec(k)]) {
      rig.mesh.console.add(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(Fpv.I.enabled, isFalse);
    rig.link.sent.clear();
    await t.tap(find.byKey(const ValueKey('sdr-watch-R3')));
    await t.pump();
    await t.pump(const Duration(milliseconds: 600));
    expect(rig.sent, ['sdr watch R3', 'sdr stream off']);
    expect(find.byType(FpvView), findsOneWidget);
    expect(Fpv.I.enabled, isTrue);
    expect(Board.I.sdrSession.on, isTrue);
    rig.link.sent.clear();
    Navigator.of(t.element(find.byType(FpvView))).pop();
    await t.pump();
    await t.pump(const Duration(milliseconds: 600));
    expect(find.byType(FpvView), findsNothing);
    expect(Fpv.I.enabled, isFalse);
    expect(rig.sent, ['sdr stream 4']);
    expect(t.takeException(), isNull);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 6));
    rig.down();
  });

  testWidgets('one C5 for the SDR and FPV, in the app\'s frame: out of sight the SDR\'s spectra stop at once and the C5 is let go 5 s later (sdr off: back to scanning, the wardrive finds things), the session staying on; back on screen the C5 is taken again by itself and the spectra come; FPV switched on (the SDR\'s page out of sight) turns the SDR off first; the SDR switched on turns FPV off', (t) async {
    await _phone(t);
    final rig = _Rig();
    await rig.up();
    Fpv.I.attach(rig.mesh); // FPV over the same Recon: the same C5
    final toasts = <String>[];
    SdrSession.onToast = toasts.add;
    await t.pumpWidget(_shell(fpv: const FpvBody()));
    await t.pump();
    for (final l in [..._bands(), _state()]) {
      rig.mesh.console.add(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    Future<void> tab(String name) async {
      await t.tap(find.text(name));
      await t.pump();
      await t.pump(const Duration(milliseconds: 300));
    }

    final session = Board.I.sdrSession;
    rig.link.sent.clear();
    expect(t.widget<Switch>(find.byKey(const ValueKey('sdr-switch'))).value, isFalse, reason: "the SDR's switch up top, off");
    await _power(t, 'Turn the SDR on');
    expect(rig.sent, ['sdr on 30', 'sdr stream 4']);
    // another tab: the spectra stop at once; a quick look away keeps the C5 (its keepalive, sdr on
    // 30 every 10 s, may fall in the 5 s: left out here)
    addTearDown(() => AppFront.I.value = true);
    List<String> sent() => [for (final l in rig.sent) if (l != 'sdr on 30') l];
    rig.link.sent.clear();
    await tab('MAP');
    expect(sent(), ['sdr stream off']);
    await t.pump(const Duration(seconds: 3));
    expect(sent(), ['sdr stream off'], reason: 'under 5 s away: the C5 kept');
    // away 5 s: the C5 let go (it goes back to scanning), no keepalive takes it back; the session
    // stays on
    await t.pump(const Duration(seconds: 3));
    expect(sent(), ['sdr stream off', 'sdr off']);
    rig.link.sent.clear();
    await t.pump(const Duration(seconds: 12));
    expect(rig.sent, isEmpty, reason: 'no keepalive while away');
    expect(session.on, isTrue);
    expect(session.gripped, isFalse);
    // back on screen: the C5 taken again by itself, the spectra at the waterfall's speed
    rig.link.sent.clear();
    await tab('DEVICES');
    expect(rig.sent, ['sdr on 30', 'sdr stream 4']);
    expect(session.gripped, isTrue);
    // a quick look away and back: the C5 never let go
    rig.link.sent.clear();
    await tab('MAP');
    await tab('DEVICES');
    await t.pump(const Duration(seconds: 6));
    expect(sent(), ['sdr stream off', 'sdr stream 4']);
    // the app in the background (the tab still on view, in a pocket): the same as away
    rig.link.sent.clear();
    AppFront.I.value = false;
    await t.pump(const Duration(seconds: 6));
    expect(sent(), ['sdr stream off', 'sdr off']);
    rig.link.sent.clear();
    AppFront.I.value = true;
    await t.pump();
    expect(rig.sent, ['sdr on 30', 'sdr stream 4']);
    // FPV switched on, the SDR's page out of sight: the SDR off first, then the video
    rig.link.sent.clear();
    await tab('FPV');
    expect(rig.link.sent, containsAllInOrder(['sdr stream off', 'sdr off', 'fpv stream 1 $fpvLeaseS']));
    expect(session.on, isFalse);
    expect(Fpv.I.enabled, isTrue);
    expect(toasts, [sdrOffForFpv]);
    rig.link.sent.clear();
    await t.pump(const Duration(seconds: 11));
    expect(rig.sent, isEmpty, reason: 'no keepalive to take the C5 back');
    // the SDR's page again: off (the Recon's state says so), its card saying why; Turn on, FPV goes
    // off (its screen gone, nothing to stop), and the card's why with it
    await tab('DEVICES');
    rig.feed([_state(st: 'off', stream: 0)]);
    await t.pump(const Duration(milliseconds: 400));
    expect(session.on, isFalse);
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-off-why'))).data, sdrOffForFpv);
    rig.link.sent.clear();
    await t.tap(find.text('Turn on'));
    await t.pump();
    expect(Fpv.I.enabled, isFalse);
    expect(rig.link.sent, ['sdr on 30', 'sdr stream 4']);
    expect(toasts, [sdrOffForFpv, fpvOffForSdr]);
    expect(session.offWhy, isNull);
    expect(find.byKey(const ValueKey('sdr-off-why')), findsNothing);
    // Returning to FPV requests it again without a second switch tap.
    rig.link.sent.clear();
    await tab('FPV');
    expect(rig.link.sent, containsAllInOrder(['sdr off', 'fpv stream 1 $fpvLeaseS']));
    expect(session.on, isFalse);
    Fpv.I.setEnabled(false);
    await tab('DEVICES');
    expect(t.takeException(), isNull);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 6));
    rig.down();
  });

  testWidgets("TX picked on the SDR's screen (SIGGEN): the spectra stop and the C5 is let go at once, no keepalive while TX shows (its sdr on 30 would take the C5 back from SIGGEN), the session left on; RX: a view on screen takes the C5 back; with the session off, TX and RX send nothing", (t) async {
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    final session = b.sdrSession;
    final view = Object(); // an SDR view on screen
    session.show(view, true);
    await session.setOn(true);
    expect(fake.sent, ['sdr on 30', 'sdr stream 4', 'sdr bands']);
    fake.sent.clear();
    session.setTx(true);
    expect(session.tx, isTrue);
    expect(fake.sent, ['sdr stream off', 'sdr off']);
    expect(session.on, isTrue);
    expect(session.gripped, isFalse);
    await t.pump(const Duration(seconds: 25));
    expect(fake.sent, ['sdr stream off', 'sdr off'], reason: 'no keepalive, no second let-go');
    fake.sent.clear();
    session.setTx(false);
    expect(fake.sent, ['sdr on 30', 'sdr stream 4']);
    expect(session.gripped, isTrue);
    // TX a moment after the view went (its spectra stopped, the C5 still held for the 5 s): let go now
    session.show(view, false);
    expect(fake.sent.last, 'sdr stream off');
    fake.sent.clear();
    session.setTx(true);
    expect(fake.sent, ['sdr off']);
    session.setTx(false);
    // the session off: nothing either way
    session.show(view, true);
    await session.setOn(false);
    fake.sent.clear();
    session.setTx(true);
    session.setTx(false);
    expect(fake.sent, isEmpty);
    session.show(view, false);
    await t.pump(const Duration(seconds: 6));
    b.detach();
  });

  testWidgets('the SDR switched on while FPV streams: FPV off first (fpv stream 0), its 5 s re-ask over; FPV switched on while the SDR is on: the SDR off first; a WATCH (the SDR\'s own) leaves the SDR on', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    Fpv.I.attach(fake);
    final toasts = <String>[];
    SdrSession.onToast = toasts.add;
    await t.pumpWidget(_app(b));
    await t.pump();
    for (final l in [..._bands(), _state(st: 'off', stream: 0)]) {
      b.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    final screen = Object(); // an FPV screen on view
    Fpv.I.watch(screen, true);
    Fpv.I.setEnabled(true);
    expect(fake.sent.last, 'fpv stream 1 $fpvLeaseS');
    fake.sent.clear();
    await t.tap(find.text('Turn on'));
    await t.pump();
    expect(fake.sent, ['fpv stream 0', 'sdr on 30', 'sdr stream 4']);
    expect(Fpv.I.enabled, isFalse);
    expect(toasts, [fpvOffForSdr]);
    fake.sent.clear();
    await t.pump(const Duration(seconds: 6));
    expect(fake.sent.where((l) => l.startsWith('fpv')), isEmpty, reason: 'no fpv stream 1 again');
    // FPV on by hand: the SDR off first, then the video
    fake.sent.clear();
    Fpv.I.setEnabled(true);
    await t.pump();
    expect(fake.sent, ['sdr stream off', 'sdr off', 'fpv stream 1 $fpvLeaseS']);
    expect(b.sdrSession.on, isFalse);
    expect(b.sdrSession.offWhy, sdrOffForFpv);
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-off-why'))).data, sdrOffForFpv, reason: 'the OFF card says why');
    Fpv.I.setEnabled(false);
    // a WATCH: FPV on for the SDR's own picture of a mark, the SDR stays on
    await t.tap(find.text('Turn on'));
    await t.pump();
    fake.sent.clear();
    Fpv.I.setEnabled(true, watch: true);
    await t.pump();
    expect(fake.sent, ['fpv stream 1 $fpvLeaseS']);
    expect(b.sdrSession.on, isTrue);
    Fpv.I.setEnabled(false);
    Fpv.I.watch(screen, false);
    // FPV on a receiver of its own (a C5 VRX on USB, the Recon over Bluetooth): another radio,
    // the SDR is not touched
    final usb = FakeBackend();
    Fpv.I.attach(usb);
    fake.sent.clear();
    Fpv.I.setEnabled(true);
    expect(b.sdrSession.on, isTrue);
    expect(fake.sent, isEmpty);
    Fpv.I.setEnabled(false);
    await _done(t);
  });

  testWidgets('C5USE: the Recon gave its C5 to one and switched the other off; that one goes off here to match, with a toast and nothing sent (the SDR\'s OFF card saying why, as text); FPV stops asking for the video, the SDR keeps no keepalive', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    Fpv.I.attach(fake);
    final toasts = <String>[];
    SdrSession.onToast = toasts.add;
    await t.pumpWidget(_app(b));
    await t.pump();
    for (final l in [..._bands(), _state(st: 'off', stream: 0)]) {
      b.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(find.byKey(const ValueKey('sdr-off-why')), findsNothing, reason: 'off, but not for FPV');
    await t.tap(find.text('Turn on'));
    b.feed(_state());
    await t.pump(const Duration(milliseconds: 400));
    expect(b.sdrSession.on, isTrue);
    // FPV switched on after the SDR (the Recon's own FPV screen): the SDR ended for everyone; the
    // toast says so, and the OFF card (no switch to flip) says why, as text
    fake.sent.clear();
    b.feed('C5USE {"use":"fpv","off":"sdr"}');
    b.feed(_state(st: 'off', stream: 0));
    await t.pump(const Duration(milliseconds: 400));
    expect(b.sdrSession.on, isFalse);
    expect(toasts, [sdrOffForFpv]);
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-off-why'))).data, sdrOffForFpv);
    expect(find.text('Turn on'), findsOneWidget);
    expect(t.widget<Switch>(find.byKey(const ValueKey('sdr-switch'))).value, isFalse, reason: 'the switch off to match');
    await t.pump(const Duration(seconds: 11));
    expect(fake.sent, isEmpty, reason: 'nothing sent, and no sdr on 30 to take the C5 back');
    // FPV on here, its screen on view, asking for the video (and again every 5 s: the Recon keeps
    // it 15 s after each ask)
    final screen = Object();
    Fpv.I.watch(screen, true);
    Fpv.I.setEnabled(true);
    await t.pump(const Duration(seconds: 6));
    expect(fake.sent.where((l) => l == 'fpv stream 1 $fpvLeaseS').length, 2);
    // the SDR switched on after it (on the Recon): the phone's video stopped there; FPV's switch
    // flips off and it asks no more, or the two would fight over the C5
    fake.sent.clear();
    b.feed('C5USE {"use":"sdr","off":"fpv"}');
    expect(Fpv.I.enabled, isFalse);
    expect(toasts, [sdrOffForFpv, fpvOffForSdr]);
    await t.pump(const Duration(seconds: 12));
    expect(fake.sent, isEmpty);
    Fpv.I.watch(screen, false);
    // a line it cannot read, or about something else: nothing
    b.feed('C5USE {"use":"sdr"}');
    b.feed('C5USE junk');
    expect(toasts.length, 2);
    // FPV on a receiver of its own: the Recon's line is not about it
    Fpv.I.attach(FakeBackend());
    Fpv.I.setEnabled(true);
    b.feed('C5USE {"use":"sdr","off":"fpv"}');
    expect(Fpv.I.enabled, isTrue);
    Fpv.I.setEnabled(false);
    await _done(t);
  });

  testWidgets('full screen, as the wardrive map\'s (Full screen, then Close, its icons): the view pushed over the app, the status and navigation bars kept clear; on view, so the session streams on and is kept alive with nothing sent; every control works there (a drag, the marker, a pinch, the waterfall\'s history, Shortcuts, Next, Tune, Hold, Options and the speed, the C5 given to FPV and Turn on again); closed, the view under it is up to date and the session still on, and it lets the session go as ever', (t) async {
    await _phone(t);
    t.view.padding = const FakeViewPadding(top: 24 * 2.625, bottom: 24 * 2.625); // the status bar, the gesture bar
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    final toasts = <String>[];
    SdrSession.onToast = toasts.add;
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    var seq = 0;
    void spectra(int n, {int f = 2442}) {
      for (var k = 0; k < n; k++) {
        now += 0.25;
        b.feed(_sdrs(seq++, f: f, sig: _wifiSig, fx: _wifiFx));
      }
    }

    for (final l in [..._bands(), _state(fx: 2)]) {
      b.feed(l);
    }
    spectra(40);
    await t.pump(const Duration(milliseconds: 400));
    final session = b.sdrSession;
    final full = find.byWidgetPredicate((w) => w is SdrView && w.full);
    IconData? icon(String tip) => t.widget<Icon>(find.descendant(of: find.byTooltip(tip), matching: find.byType(Icon))).icon;
    expect(icon('Full screen'), Ph.arrowsOut);
    expect(find.byTooltip('Close'), findsNothing);
    expect(full, findsNothing);

    // pushed over the app: the one view on screen, the one under it covered
    fake.sent.clear();
    await t.tap(find.byTooltip('Full screen'));
    await _sheet(t);
    expect(full, findsOneWidget);
    expect(find.byType(SdrView), findsOneWidget, reason: 'the view under it out of sight');
    expect(find.byTooltip('Full screen'), findsNothing);
    expect(icon('Close'), Ph.arrowsIn);
    expect(t.getRect(find.byTooltip('Close')).top, greaterThanOrEqualTo(24), reason: 'under the status bar');
    expect(t.getRect(find.byKey(const ValueKey('sdr-phase'))).top, greaterThan(24));
    expect(t.getRect(find.byKey(const ValueKey('sdr-actions'))).bottom, lessThanOrEqualTo(915 - 24), reason: 'over the gesture bar');
    // on view: the session on and its spectra still asked for; nothing sent (no sdr stream off)
    expect(session.on, isTrue);
    expect(session.shown, isTrue);
    expect(fake.sent, isEmpty);
    // the spectra drawn here as they come, and the session kept alive
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 2450, fx: 2));
    spectra(4, f: 2450);
    await t.pump(const Duration(milliseconds: 400));
    expect(_freq(t), '2450');
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-title'))).data, 'MANUAL');
    await t.pump(const Duration(seconds: 10));
    expect(fake.sent, ['sdr on 30']);

    // a sideways drag retunes as it goes, and settles
    fake.sent.clear();
    var spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final plotW = spec.width - SdrPlot.left - SdrPlot.right;
    final g = await t.startGesture(spec.center);
    await g.moveBy(const Offset(20, 0));
    for (var k = 0; k < 10; k++) {
      await g.moveBy(const Offset(8, 0));
      await t.pump(const Duration(milliseconds: 50));
    }
    await g.up();
    await t.pump(const Duration(milliseconds: 400));
    final to = _freqs(fake.sent).last;
    expect(to, lessThan(2450));
    expect(_freq(t), '$to');
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: to, fx: 2));
    spectra(4, f: to);
    await t.pump(const Duration(milliseconds: 400));
    // a long press puts the marker
    await t.longPressAt(Offset(spec.left + SdrPlot.left + plotW * 0.5, spec.top + 60));
    await t.pump();
    expect((_painter(t, 'sdr-spectrum') as SdrSpectrumPainter).marker, closeTo(to, 1));
    // two fingers spread: a narrower span
    fake.sent.clear();
    final g1 = await t.startGesture(spec.center - const Offset(30, 0), pointer: 11);
    final g2 = await t.startGesture(spec.center + const Offset(30, 0), pointer: 12);
    await g1.moveBy(const Offset(-30, 0));
    await g2.moveBy(const Offset(30, 0));
    await t.pump();
    await g1.up();
    await g2.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(fake.sent, ['sdr rate 40']);
    // the waterfall: dragged up, back through its history; LIVE brings the newest back
    spectra(300, f: to);
    await t.pump(const Duration(milliseconds: 400));
    final wf = t.getRect(find.byKey(const ValueKey('sdr-waterfall')));
    final w = await t.startGesture(wf.center);
    for (var k = 0; k < 5; k++) {
      await w.moveBy(const Offset(0, -30));
      await t.pump();
    }
    await w.up();
    await t.pump();
    expect(find.text('LIVE'), findsOneWidget);
    await t.tap(find.text('LIVE'));
    await t.pump();
    expect(find.text('LIVE'), findsNothing);

    // the actions: Next, Hold, Tune
    fake.sent.clear();
    await t.tap(find.text('NEXT'));
    await t.tap(find.text('HOLD'));
    await t.pump();
    expect(fake.sent, ['sdr ch +', 'sdr hold off']);
    fake.sent.clear();
    await t.tap(find.text('TUNE'));
    await _sheet(t);
    await t.enterText(find.byType(TextField), '2462');
    await t.tap(find.widgetWithText(TextButton, 'Tune'));
    await _sheet(t);
    expect(fake.sent, ['sdr freq 2462']);
    // OPTIONS (its button): the waterfall's speed, asked for at once (on view)
    await t.tap(find.text('OPTIONS'));
    await _sheet(t);
    final options = find.byKey(const ValueKey('sdr-options'));
    expect(options, findsOneWidget);
    fake.sent.clear();
    final eight = find.descendant(of: options, matching: find.text('8/S'));
    await t.ensureVisible(eight);
    await t.pump();
    await t.tap(eight);
    await t.pump();
    expect(fake.sent, ['sdr stream 8']);
    Navigator.of(t.element(options)).pop();
    await _sheet(t);
    // SHORTCUTS (its button): a place, tuned there by hand at 80 MHz
    await t.tap(find.text('SHORTCUTS'));
    await _sheet(t);
    expect(find.byKey(const ValueKey('sdr-shortcuts')), findsOneWidget);
    fake.sent.clear();
    await t.tap(find.byKey(const ValueKey('sdr-place-BLUETOOTH')));
    await _sheet(t);
    expect(fake.sent, ['sdr freq 2441', 'sdr rate 80', 'sdr stream 8']);
    expect(find.byKey(const ValueKey('sdr-shortcuts')), findsNothing);

    // one C5 for the SDR and FPV: the Recon gave it to FPV, so the session here goes off, the OFF
    // card saying why; Turn on there, the session and its spectra (on view) are asked for
    fake.sent.clear();
    b.feed('C5USE {"use":"fpv","off":"sdr"}');
    b.feed(_state(st: 'off', stream: 0));
    await t.pump(const Duration(milliseconds: 400));
    expect(session.on, isFalse);
    expect(toasts, [sdrOffForFpv]);
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-off-why'))).data, sdrOffForFpv);
    await t.tap(find.text('Turn on'));
    await t.pump();
    expect(fake.sent, ['sdr on 30', 'sdr stream 8']);

    // Close: the view under it, up to date, on view again; nothing sent, the session still on
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 2462, fx: 2, stream: 8));
    spectra(4, f: 2462);
    await t.pump(const Duration(milliseconds: 400));
    fake.sent.clear();
    await t.tap(find.byTooltip('Close'));
    await _sheet(t);
    expect(full, findsNothing);
    expect(icon('Full screen'), Ph.arrowsOut);
    expect(_freq(t), '2462');
    expect(session.on, isTrue);
    expect(session.shown, isTrue);
    expect(fake.sent, isEmpty);
    expect(t.takeException(), isNull);
    // gone: the session with it, as ever
    await _done(t);
    expect(fake.sent, ['sdr stream off', 'sdr off']);
  });

  testWidgets('full screen in the app\'s frame: the header, the search, the modules and the tab bar give way to the plots; the Devices tab under it is covered and the session streams on with nothing sent, for a minute and more; Close or the back button, the tab\'s view again with nothing sent; then another tab: the spectra stop as ever, and come back with the SDR', (t) async {
    await _phone(t);
    final rig = _Rig();
    await rig.up();
    await t.pumpWidget(_shell());
    await t.pump();
    for (final l in [..._bands(), _state(st: 'off', stream: 0)]) {
      rig.mesh.console.add(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    final session = Board.I.sdrSession;
    rig.link.sent.clear();
    await t.tap(find.text('Turn on'));
    await t.pump();
    expect(rig.sent, ['sdr on 30', 'sdr stream 4']);
    final small = t.getRect(find.byKey(const ValueKey('sdr-pane')));

    rig.link.sent.clear();
    await t.tap(find.byTooltip('Full screen'));
    await _sheet(t);
    expect(find.byWidgetPredicate((w) => w is SdrView && w.full), findsOneWidget);
    expect(find.text('MAP'), findsNothing, reason: 'the tab bar under it');
    final big = t.getRect(find.byKey(const ValueKey('sdr-pane')));
    expect(big.height, greaterThan(small.height * 1.5));
    expect(big.width, small.width, reason: 'the same view, as wide');
    expect(session.shown, isTrue);
    expect(rig.sent, isEmpty);
    for (var k = 0; k < 7; k++) {
      await t.pump(const Duration(seconds: 10));
    }
    expect(rig.sent, List.filled(7, 'sdr on 30'), reason: 'kept alive, the spectra never stopped');

    rig.link.sent.clear();
    await t.tap(find.byTooltip('Close'));
    await _sheet(t);
    expect(find.byWidgetPredicate((w) => w is SdrView && w.full), findsNothing);
    expect(t.getRect(find.byKey(const ValueKey('sdr-pane'))), small);
    expect(rig.sent, isEmpty);
    // the back button closes it too
    await t.tap(find.byTooltip('Full screen'));
    await _sheet(t);
    await t.binding.handlePopRoute();
    await _sheet(t);
    expect(find.byWidgetPredicate((w) => w is SdrView && w.full), findsNothing);
    expect(find.byTooltip('Full screen'), findsOneWidget);
    expect(rig.sent, isEmpty);
    expect(session.on, isTrue);

    // then another tab: the spectra stop, the session stays; back, they come again
    await t.tap(find.text('MAP'));
    await _sheet(t);
    expect(rig.sent, ['sdr stream off']);
    expect(session.on, isTrue);
    rig.link.sent.clear();
    await t.tap(find.text('DEVICES'));
    await _sheet(t);
    expect(rig.sent, ['sdr stream 4']);
    expect(t.takeException(), isNull);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 6));
    rig.down();
  });

  testWidgets('full screen upright and on its side (rotated while open): the status bar, the gesture bar and a cutout kept clear; the actions under the plots upright, down their right on its side so the plots have the height, each whole; nothing overflows. With SDR_PNG_DIR set, both saved at the phone\'s own pixels, a busy street\'s 2.4 GHz on them', (t) async {
    await _phone(t);
    const dpr = 2.625;
    t.view.padding = const FakeViewPadding(top: 24 * dpr, bottom: 24 * dpr);
    if (_pngDir != null) debugDisableShadows = false; // as on the phone
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in [..._bands(), _state(fx: 3)]) {
      b.feed(l);
    }
    // 75 s of a busy street, at 4 a second
    final street = _Street(7);
    for (var k = 0; k < 300; k++) {
      now += 0.25;
      b.feed(street.next(all: k == 299));
    }
    await t.pump(const Duration(milliseconds: 400));
    await t.tap(find.byTooltip('Full screen'));
    await _sheet(t);
    // a marker on Wi-Fi 11
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final plotW = spec.width - SdrPlot.left - SdrPlot.right;
    await t.longPressAt(Offset(spec.left + SdrPlot.left + plotW * (2462 - 2402) / 80, spec.top + 60));
    await t.pump();

    // each action's cell whole: its icon and label at full size, inside the cell
    void whole(Finder actions, String where) {
      for (final e in find.descendant(of: actions, matching: find.byType(FittedBox)).evaluate()) {
        final box = e.renderObject! as RenderBox;
        final child = (e.renderObject! as RenderObjectWithChildMixin<RenderBox>).child!;
        expect(child.size.width, lessThanOrEqualTo(box.size.width + 0.01), reason: 'whole, not shrunk ($where)');
        expect(child.size.height, lessThanOrEqualTo(box.size.height + 0.01), reason: 'whole, not shrunk ($where)');
      }
    }

    // upright: the plots on the whole screen between the title and the actions
    var pane = t.getRect(find.byKey(const ValueKey('sdr-pane')));
    expect(find.byKey(const ValueKey('sdr-actions')), findsOneWidget);
    expect(find.byKey(const ValueKey('sdr-actions-side')), findsNothing);
    expect(t.getRect(find.byTooltip('Close')).top, greaterThanOrEqualTo(24));
    expect(t.getRect(find.byKey(const ValueKey('sdr-actions'))).bottom, lessThanOrEqualTo(915 - 24));
    expect((pane.left, pane.right), (16.0, 412 - 16.0));
    expect(pane.height, greaterThan(680));
    expect(t.getRect(find.byKey(const ValueKey('sdr-waterfall'))).height, greaterThan(300));
    expect(t.takeException(), isNull);
    await _snap(t, 'phone_17_full', ratio: dpr);

    // on its side: the status bar along the top, the cutout on the left, the gesture bar under it
    t.view.physicalSize = const Size(915 * dpr, 412 * dpr);
    t.view.padding = const FakeViewPadding(left: 30 * dpr, top: 24 * dpr, bottom: 16 * dpr);
    await t.pump();
    await t.pump(const Duration(milliseconds: 300));
    final side = find.byKey(const ValueKey('sdr-actions-side'));
    expect(side, findsOneWidget);
    expect(find.byKey(const ValueKey('sdr-actions')), findsNothing);
    for (final l in ['SHORTCUTS', 'PREV', 'NEXT', 'TUNE', 'HOLD', 'OPTIONS', 'SCAN FPV']) {
      expect(find.descendant(of: side, matching: find.text(l)), findsOneWidget, reason: l);
    }
    whole(side, 'on its side');
    pane = t.getRect(find.byKey(const ValueKey('sdr-pane')));
    final col = t.getRect(side);
    expect(pane.left, greaterThanOrEqualTo(30 + 16), reason: 'clear of the cutout');
    expect(col.left, greaterThan(pane.right));
    expect(col.right, lessThanOrEqualTo(915 - 16));
    expect(col.top, pane.top);
    expect(col.bottom, pane.bottom);
    expect(pane.bottom, lessThanOrEqualTo(412 - 16), reason: 'over the gesture bar');
    expect(t.getRect(find.byTooltip('Close')).top, greaterThanOrEqualTo(24), reason: 'under the status bar');
    expect(pane.width, greaterThan(700), reason: 'the plots have the width');
    expect(t.getRect(find.byKey(const ValueKey('sdr-waterfall'))).height, greaterThan(100), reason: 'and the height');
    expect((_painter(t, 'sdr-spectrum') as SdrSpectrumPainter).marker, isNotNull, reason: 'the marker where it was');
    expect(t.takeException(), isNull);
    await _snap(t, 'phone_18_full_side', ratio: dpr);
    // its actions work as the strip's do
    fake.sent.clear();
    await t.tap(find.descendant(of: side, matching: find.text('NEXT')));
    await t.pump();
    expect(fake.sent, ['sdr ch +']);

    // upright again: the strip under the plots; Close
    t.view.physicalSize = const Size(412 * dpr, 915 * dpr);
    t.view.padding = const FakeViewPadding(top: 24 * dpr, bottom: 24 * dpr);
    await t.pump();
    await t.pump(const Duration(milliseconds: 300));
    expect(find.byKey(const ValueKey('sdr-actions')), findsOneWidget);
    expect(side, findsNothing);
    fake.sent.clear();
    await t.tap(find.byTooltip('Close'));
    await _sheet(t);
    expect(fake.sent, isEmpty);
    expect(t.takeException(), isNull);
    debugDisableShadows = true;
    await _done(t);
  });

  testWidgets('full screen opened while a flick still glides: the flick lands where it was going at once, and nothing of it runs on, then or when the full screen closes, over where the full screen tuned the C5', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in [..._bands(), _state(band: 'manual', bname: 'MANUAL', nch: 0, f: 2442), _sdrs(1)]) {
      b.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    // a fast flick to the left (higher), let go; Full screen while it glides on
    fake.sent.clear();
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
    final fl = await t.startGesture(spec.center);
    var ts = 0;
    for (var k = 0; k < 6; k++) {
      ts += 16;
      await fl.moveBy(const Offset(-30, 0), timeStamp: Duration(milliseconds: ts));
      await t.pump(const Duration(milliseconds: 16));
    }
    await fl.up(timeStamp: Duration(milliseconds: ts + 8));
    await t.pump(const Duration(milliseconds: 50));
    final gliding = _freqs(fake.sent).last;
    await t.tap(find.byTooltip('Full screen'));
    await t.pump(const Duration(milliseconds: 50));
    final landed = _freqs(fake.sent);
    expect(landed.last, greaterThan(gliding), reason: 'the rest of the flick in one go');
    await _sheet(t);
    expect(_freqs(fake.sent), landed, reason: 'nothing more of it while the full screen opens');
    // in the full screen: tuned elsewhere, the Recon there; a few seconds on it, then Close
    fake.sent.clear();
    await t.tap(find.text('TUNE'));
    await _sheet(t);
    await t.enterText(find.byType(TextField), '5800');
    await t.tap(find.widgetWithText(TextButton, 'Tune'));
    await _sheet(t);
    expect(fake.sent, ['sdr freq 5800']);
    b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 5800));
    b.feed(_sdrs(2, f: 5800));
    await t.pump(const Duration(seconds: 4));
    fake.sent.clear();
    await t.tap(find.byTooltip('Close'));
    await _sheet(t);
    await t.pump(const Duration(seconds: 4));
    expect(_freqs(fake.sent), isEmpty, reason: 'the C5 stays where the full screen tuned it');
    expect(_freq(t), '5800');
    expect(_freqColor(t), isNot(C.amber), reason: 'the view under it is the Recon\'s, not a scroll\'s');
    expect(t.takeException(), isNull);
    await _done(t);
  });

  test('the newer firmware\'s lines: a sweep\'s at and pms (where its scan is, how long a pass takes), the state\'s hop, fpvscan and pass, OK sdr hop; the older firmware\'s lines without them as ever; on the FPV scan its FPV marks only (an older firmware\'s Wi-Fi, BLE and cell marks there dropped), elsewhere every mark', () {
    final b = Board(clock: () => 1000);
    final s = b.ctl.sdr;
    const mixed = [
      {'k': 'fpv', 'f': 5732, 'l': 'R3', 'db': 26, 'w': 16},
      {'k': 'wifi', 'f': 5745, 'l': '149', 'db': 30, 'w': 20},
      {'k': 'ble', 'f': 5800, 'l': '37', 'db': 10, 'w': 2},
      {'k': 'cell', 'f': 5900, 'l': 'n79', 'db': 20, 'w': 10},
      {'f': 5685, 'l': 'E2', 'db': 17, 'w': 13},
    ];
    // an older firmware: the scan with no hop, fpvscan, at or pms; its marks of every kind
    b.feed(_state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: 5));
    expect((s.hop, s.fpvScan, s.passMs), (0, true, 0));
    b.feed(_sdrs(1, f: 5795, sr: 310000000, sw: true, fx: mixed));
    expect((s.scanAt, s.scanPassMs), (0, 0));
    expect([for (final f in s.flags) f.label], ['R3', 'E2'], reason: 'FPV only on the FPV scan');
    // the newer: the state's hop, fpvscan and pass; the lines' at and pms, part or not
    b.feed(_scanState(hop: 16, pass: 2400));
    expect((s.hop, s.fpvScan, s.passMs), (16, true, 2400));
    final n = s.specCount;
    b.feed(_sdrs(2, f: 5795, sr: 310000000, sw: true, part: true, fx: mixed, at: 5700, pms: 2400));
    expect((s.scanAt, s.scanPassMs, s.specCount), (5700, 2400, n + 1));
    expect([for (final f in s.flags) f.label], ['R3', 'E2']);
    b.feed(_sdrs(3, f: 5795, sr: 310000000, sw: true, at: 5660, pms: 2410));
    expect((s.scanAt, s.scanPassMs, s.specCount), (5660, 2410, n + 2));
    // its first pass not done: at, pms 0
    b.feed(_sdrs(4, f: 5795, sr: 310000000, sw: true, at: 5680, pms: 0));
    expect((s.scanAt, s.scanPassMs), (5680, 0));
    // OK sdr hop: the hop now, before the state says it; a reply it cannot read changes nothing
    b.feed('OK sdr hop 4');
    expect(s.hop, 4);
    b.feed('OK sdr hop junk');
    expect(s.hop, 4);
    // another sweep (5 GHz Wi-Fi): every mark, and its at
    b.feed(_state(band: 'wifi5', bname: '5G WI-FI', nch: 0, f: 5500, span: 700, sw: true, fx: 5, hop: 4, fpvscan: 0));
    expect(s.fpvScan, isFalse);
    b.feed(_sdrs(5, f: 5500, sr: 700000000, sw: true, fx: mixed, at: 5170, pms: 900));
    expect(s.flags.length, 5);
    expect(s.scanAt, 5170);
    // a live view: no at (a sweep's), every mark
    b.feed(_state(fx: 5));
    b.feed(_sdrs(6, fx: mixed, at: 2440, pms: 900));
    expect((s.scanAt, s.scanPassMs), (0, 0));
    expect(s.flags.length, 5);
    // fpvscan says the scan whatever its band's name, and its end counts (SCAN FPV's memory)
    final ends = s.fpvScanEnds;
    b.feed(_state(band: 'mon58x', bname: 'FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fpvscan: 1));
    expect(s.fpvScan, isTrue);
    b.feed(_state());
    expect(s.fpvScanEnds, ends + 1);
    // the verb and the three hops
    expect([for (final (_, w) in sdrHops) SdrCmd.hop(w)], ['sdr hop fast', 'sdr hop normal', 'sdr hop slow']);
    expect([for (final (f, _) in sdrHops) f], [4, 8, 16]);
    // another board: let go
    b.feed(_sdrs(7, f: 5795, sr: 310000000, sw: true, at: 5660, pms: 2400));
    s.clear();
    expect((s.scanAt, s.scanPassMs), (0, 0));
  });

  testWidgets('the scan line on a sweep (the newer firmware\'s at): one crisp white line straight down the spectrum, under its label lane, and on down the waterfall at the same x; at each line where it says, moved on between them at (hi - lo) / pms MHz a ms and back to lo at the end of the range, held where the last line said a pass on with none; still with pms 0; none with no at (an older firmware), none off a sweep, none on the way off one; in full screen too. With SDR_PNG_DIR set, the line mid-pass', (t) async {
    await _phone(t);
    t.view.padding = const FakeViewPadding(top: 24 * 2.625, bottom: 24 * 2.625);
    if (_pngDir != null) debugDisableShadows = false;
    var now = 1000.0;
    final b = Board(clock: () => now);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in _bands()) {
      b.feed(l);
    }
    final scan = find.byKey(const ValueKey('sdr-scan'));
    SdrScanLinePainter painter() => t.widget<CustomPaint>(scan).painter! as SdrScanLinePainter;
    double? lineX() => painter().lineX(t.getSize(scan).width);
    double x(double mhz) => SdrPlot.left + (mhz - 5640) * (t.getSize(scan).width - SdrPlot.left - SdrPlot.right) / 310;
    var seq = 0;
    Future<void> line({int? at, int? pms, bool part = true, List<(double, double, int)> sig = _sweepSig}) async {
      now += 0.25;
      b.feed(_sdrs(seq++, f: 5795, sr: 310000000, sw: true, sig: sig, fx: _sweepFx, part: part, at: at, pms: pms));
      await t.pump();
    }

    // an older firmware: the scan, no at: no line, nothing moving
    b.feed(_state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: 2));
    for (var k = 0; k < 4; k++) {
      await line(part: false);
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(lineX(), isNull);
    expect(_drawn(painter(), t.getSize(scan)), isEmpty);
    expect(t.binding.hasScheduledFrame, isFalse);
    // the newer: at 5700, a pass 1550 ms: (5950 - 5640) / 1550 = 0.2 MHz a ms
    b.feed(_scanState(pass: 1550));
    await line(at: 5700, pms: 1550);
    expect(lineX(), closeTo(x(5700), 0.01));
    await t.pump(const Duration(milliseconds: 250));
    expect(lineX(), closeTo(x(5750), 0.01));
    // drawn: one rect the line's width from the overlay's top to its bottom, lime, crisp; then its channel's label
    // (a dark box and the words)
    final size = t.getSize(scan);
    final calls = _drawn(painter(), size);
    expect(calls, hasLength(3));
    final r = calls.first.positionalArguments[0] as Rect, p = calls.first.positionalArguments[1] as Paint;
    expect(calls.first.memberName, #drawRect);
    expect(r.center.dx, closeTo(x(5750), 0.01));
    expect((r.width, r.top, r.bottom), (sdrScanLineW, 0.0, size.height));
    expect(sdrScanLineW, inInclusiveRange(1, 2));
    expect(_same(p.color, sdrScanLineColor), isTrue);
    expect(p.isAntiAlias, isFalse, reason: 'crisp: no glow, no soft edge');
    expect(p.maskFilter, isNull);
    for (final c in [C.accent, C.hot, C.red, C.amber, C.cyan]) {
      expect(sdrScanLineColor, isNot(c), reason: 'it stands out from the trace, the hold, the FPV lines, the marker, the sweep');
    }
    // the overlay: from the foot of the spectrum's lane down to the waterfall's foot, as wide as
    // both, so it is one line at the same x through both
    final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum'))), wf = t.getRect(find.byKey(const ValueKey('sdr-waterfall')));
    final over = t.getRect(scan);
    expect(over.top, spec.top + SdrPlot.lane);
    expect(over.bottom, wf.bottom);
    expect((over.left, over.right), (spec.left, spec.right));
    expect((wf.left, wf.right), (spec.left, spec.right));
    // the spectrum's own painter draws no line of its own (the overlay is the one line)
    expect(_drawn(_painter(t, 'sdr-spectrum'), spec.size).where((i) => i.memberName == #drawRect && _same(_paintOf(i)!.color, sdrScanLineColor)), isEmpty);
    // on past 5950, back from 5640: 1300 ms on, 5650
    await t.pump(const Duration(milliseconds: 1050));
    expect(lineX(), closeTo(x(5650), 0.01));
    // a pass on with no line: where the last one said, and nothing moving
    await t.pump(const Duration(milliseconds: 300));
    expect(lineX(), closeTo(x(5700), 0.01));
    await t.pump();
    expect(t.binding.hasScheduledFrame, isFalse);
    // the next line: there at once, and on from it
    await line(at: 5760, pms: 1550);
    expect(lineX(), closeTo(x(5760), 0.01));
    await t.pump(const Duration(milliseconds: 100));
    expect(lineX(), closeTo(x(5780), 0.01));
    // the first pass not done (pms 0): where it says, still
    await line(at: 5680, pms: 0);
    await t.pump(const Duration(milliseconds: 500));
    expect(lineX(), closeTo(x(5680), 0.01));
    expect(t.binding.hasScheduledFrame, isFalse);
    // mid-pass with passes behind it (the picture: the line through both)
    for (var k = 0; k < 110; k++) {
      now += 1.5;
      b.feed(_sdrs(seq++, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: _sweepFx, at: 5660, pms: 1550));
    }
    for (var k = 0; k < 10; k++) {
      await line(at: 5660 + k * 20, pms: 1550);
    }
    await line(at: 5740, pms: 1550);
    await t.pump(const Duration(milliseconds: 60));
    await _snap(t, 'phone_23_scan_line', ratio: 2.625);
    // full screen: the same line there, moving
    await t.tap(find.byTooltip('Full screen'));
    await _sheet(t);
    await line(at: 5720, pms: 1550);
    expect(lineX(), closeTo(x(5720), 0.01));
    await t.pump(const Duration(milliseconds: 200));
    expect(lineX(), closeTo(x(5760), 0.01));
    expect(t.getRect(scan).top, t.getRect(find.byKey(const ValueKey('sdr-spectrum'))).top + SdrPlot.lane);
    expect(t.getRect(scan).bottom, t.getRect(find.byKey(const ValueKey('sdr-waterfall'))).bottom);
    // a drag off the sweep: no line on the way off it
    final g = await t.startGesture(t.getRect(find.byKey(const ValueKey('sdr-spectrum'))).center + const Offset(0, 30));
    for (var k = 0; k < 4; k++) {
      await g.moveBy(const Offset(12, 0));
      await t.pump(const Duration(milliseconds: 16));
    }
    expect(lineX(), isNull, reason: 'on the way off the sweep');
    await g.up();
    await t.pump(const Duration(milliseconds: 700));
    await t.tap(find.byTooltip('Close'));
    await _sheet(t);
    // off a sweep (a live view): none, whatever its lines say
    b.feed(_state());
    for (var k = 0; k < 3; k++) {
      now += 0.25;
      b.feed(_sdrs(seq++, sig: _wifiSig, at: 2440, pms: 900));
    }
    await t.pump(const Duration(milliseconds: 400));
    expect(lineX(), isNull);
    expect(t.takeException(), isNull);
    debugDisableShadows = true;
    await _done(t);
  });

  testWidgets('the label lane along the spectrum\'s top: the marks\' labels live there (FPV\'s chips with WATCH; the other marks\' names, brackets and ticks), the plot\'s levels map under it, so no path, line or pixel of the trace, its fill, the peak hold, the flags\' lines, the grid or the marker enters it however strong a peak; in the tab, full screen, on its side and on a desktop. With SDR_PNG_DIR set, the FPV scan with a strong peak at the top', (t) async {
    const lane = SdrPlot.lane;
    // the paths and lines of the plot: none of them in the lane; the trace reaching its top
    Future<void> paths(String where, {bool busy = false, bool atTop = true}) async {
      final size = t.getSize(find.byKey(const ValueKey('sdr-spectrum')));
      final calls = _drawn(_painter(t, 'sdr-spectrum'), size);
      final plot = calls.firstWhere((i) => i.memberName == #clipRect).positionalArguments[0] as Rect;
      expect(plot.top, lane, reason: '$where: the plot under the lane');
      var trace = false;
      for (final i in calls) {
        final p = _paintOf(i);
        if (p == null) continue;
        final colour = p.color;
        final Rect? r = switch (i.memberName) {
          #drawPath => (i.positionalArguments[0] as Path).getBounds(),
          #drawLine => Rect.fromPoints(i.positionalArguments[0] as Offset, i.positionalArguments[1] as Offset),
          #drawRect => i.positionalArguments[0] as Rect,
          _ => null,
        };
        if (r == null) continue;
        // the ground, and the lane's own marks (the other marks' brackets and ticks, in their colours)
        if (i.memberName == #drawRect && r.topLeft == Offset.zero && _same(colour, sdrBg)) continue;
        final laneMark = [SdrFlagKind.wifi, SdrFlagKind.cell, SdrFlagKind.ble].any((k) => _same(colour, sdrFlagColor(k))) && p.style == PaintingStyle.stroke && r.bottom <= lane + 1e-6;
        if (laneMark) continue;
        // the ruler and the axis under the plot
        if (r.top >= plot.bottom) continue;
        expect(r.top, greaterThanOrEqualTo(lane - 1e-6), reason: '$where: ${i.memberName} $colour at $r');
        if (i.memberName == #drawPath && _same(colour, C.accent) && p.style == PaintingStyle.stroke) {
          trace = true;
          if (atTop) expect(r.top, closeTo(lane, 1e-6), reason: '$where: the strong peak reaches the plot\'s top, and stops there');
        }
      }
      expect(trace, isTrue);
      if (busy) {
        // the other marks' names: in the lane, over the plot
        final names = [
          for (final i in calls)
            if (i.memberName == #drawParagraph && (i.positionalArguments[1] as Offset).dy < lane && (i.positionalArguments[1] as Offset).dx >= SdrPlot.left) i,
        ];
        expect(names, isNotEmpty, reason: '$where: a busy channel named in the lane');
      }
      // FPV's chips: in the lane, whole
      final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
      for (final e in find.byType(SdrFlagLabel).evaluate()) {
        final c = t.getRect(find.byWidget(e.widget));
        expect(c.top, greaterThanOrEqualTo(spec.top), reason: where);
        expect(c.bottom, lessThanOrEqualTo(spec.top + lane), reason: where);
      }
    }

    // the pixels: the spectrum's picture, the lane's rows the ground only (FPV's chips are their
    // own widgets over it)
    Future<void> pixels(String where) async {
      final box = t.renderObject<RenderRepaintBoundary>(find.descendant(of: find.byKey(const ValueKey('sdr-spectrum')), matching: find.byType(RepaintBoundary)));
      final rows = await t.runAsync(() async {
        final img = await box.toImage(pixelRatio: 1);
        final data = (await img.toByteData(format: ui.ImageByteFormat.rawRgba))!;
        final w = img.width, bad = <String>[];
        for (var y = 0; y < lane.floor(); y++) {
          for (var x = 0; x < w; x++) {
            final o = (y * w + x) * 4;
            final c = Color.fromARGB(data.getUint8(o + 3), data.getUint8(o), data.getUint8(o + 1), data.getUint8(o + 2));
            if ((c.r - sdrBg.r).abs() > 0.02 || (c.g - sdrBg.g).abs() > 0.02 || (c.b - sdrBg.b).abs() > 0.02) bad.add('($x, $y) $c');
          }
        }
        img.dispose();
        return bad;
      });
      expect(rows, isEmpty, reason: '$where: nothing in the lane but the ground (${rows?.take(4)})');
    }

    // a strong FPV peak, far over the scale the first spectra set (a drone coming closer)
    const strong = [(5732.0, 14.0, 250), (5685.0, 12.0, 150)];
    for (final layout in ['tab', 'full', 'side', 'desk']) {
      layout == 'desk' ? await _desktop(t) : await _phone(t);
      t.view.padding = const FakeViewPadding(top: 24 * 2.625, bottom: 24 * 2.625);
      if (_pngDir != null) debugDisableShadows = false;
      var now = 1000.0;
      final b = Board(clock: () => now);
      b.attach(FakeBackend());
      await t.pumpWidget(_app(b));
      await t.pump();
      await t.tap(find.text('Turn on'));
      await t.pump();
      for (final l in [..._bands(), _scanState()]) {
        b.feed(l);
      }
      // the scale set by the first spectra drawn, then the strong peak past its top
      for (var k = 0; k < 40; k++) {
        now += 0.25;
        b.feed(_sdrs(k, f: 5795, sr: 310000000, sw: true, sig: k < 3 ? _sweepSig : strong, fx: _sweepFx, part: k % 15 != 14));
        if (k < 3) await t.pump(const Duration(milliseconds: 50));
      }
      await t.pump(const Duration(milliseconds: 400));
      if (layout != 'tab' && layout != 'desk') {
        await t.tap(find.byTooltip('Full screen'));
        await _sheet(t);
      }
      if (layout == 'side') {
        t.view.physicalSize = const Size(915 * 2.625, 412 * 2.625);
        await t.pump();
        await t.pump(const Duration(milliseconds: 300));
        expect(find.byKey(const ValueKey('sdr-actions-side')), findsOneWidget);
      }
      await paths(layout);
      await pixels(layout);
      if (layout == 'tab') await _snap(t, 'phone_25_lane_fpv_scan', ratio: 2.625);
      // a live view with Wi-Fi and BLE named in the lane over a strong busy channel, an FPV mark too
      b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 5760, fx: 3));
      for (var k = 0; k < 6; k++) {
        now += 0.25;
        b.feed(_sdrs(100 + k, f: 5760, sig: const [(5745.0, 18.0, 255), (5732.0, 14.0, 240)], fx: const [
          {'k': 'wifi', 'f': 5745, 'l': '149', 'db': 40, 'w': 20},
          {'k': 'fpv', 'f': 5732, 'l': 'R3', 'db': 26, 'w': 16},
          {'k': 'wifi', 'f': 5785, 'l': '157', 'db': 20, 'w': 20},
        ]));
      }
      await t.pump(const Duration(milliseconds: 400));
      await paths('$layout, live', busy: true, atTop: false);
      expect(t.takeException(), isNull);
      debugDisableShadows = true;
      await _done(t);
    }
  });

  testWidgets('no empty band under the trace: the plot\'s foot 3 dB under the noise floor (it was 8 dB, an eighth of the plot empty under the noise), the waterfall right under the spectrum, the scale as fixed as ever; in the tab, full screen, on its side and on a desktop', (t) async {
    for (final layout in ['tab', 'full', 'side', 'desk']) {
      layout == 'desk' ? await _desktop(t) : await _phone(t);
      var now = 1000.0;
      final b = Board(clock: () => now);
      b.attach(FakeBackend());
      await t.pumpWidget(_app(b));
      await t.pump();
      await t.tap(find.text('Turn on'));
      await t.pump();
      for (final l in [..._bands(), _state()]) {
        b.feed(l);
      }
      for (var k = 0; k < 12; k++) {
        now += 0.25;
        b.feed(_sdrs(k, fl: 60)); // the noise only: 62 to 66 over a floor of 60
      }
      await t.pump(const Duration(milliseconds: 400));
      if (layout != 'tab' && layout != 'desk') {
        await t.tap(find.byTooltip('Full screen'));
        await _sheet(t);
      }
      if (layout == 'side') {
        t.view.physicalSize = const Size(915 * 2.625, 412 * 2.625);
        await t.pump();
        await t.pump(const Duration(milliseconds: 300));
      }
      final size = t.getSize(find.byKey(const ValueKey('sdr-spectrum')));
      final calls = _drawn(_painter(t, 'sdr-spectrum'), size);
      final plot = calls.firstWhere((i) => i.memberName == #clipRect).positionalArguments[0] as Rect;
      final floorDash = C.accent.withValues(alpha: 0.28);
      final floorY = calls.firstWhere((i) => i.memberName == #drawLine && _same((i.positionalArguments[2] as Paint).color, floorDash)).positionalArguments[0] as Offset;
      // 70 dB over the plot's height: the floor 3 dB over its foot
      final db = (plot.bottom - floorY.dy) / plot.height * 70;
      expect(db, closeTo(3, 0.01), reason: '$layout: the floor ${db.toStringAsFixed(1)} dB over the plot\'s foot');
      expect(b.ctl.sdr.scaleBottom(140), 60 - sdrFloorRoom);
      // the trace's lowest point: just over the foot, not an eighth of the plot up
      final trace = calls.firstWhere((i) => i.memberName == #drawPath && _same((i.positionalArguments[1] as Paint).color, C.accent) && (i.positionalArguments[1] as Paint).style == PaintingStyle.stroke);
      final lowest = (trace.positionalArguments[0] as Path).getBounds().bottom;
      expect((plot.bottom - lowest) / plot.height * 70, lessThanOrEqualTo(4 + 0.01), reason: '$layout: the noise at most 4 dB over the foot');
      // the waterfall right under the spectrum (the line between them, 1 px)
      final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum'))), wf = t.getRect(find.byKey(const ValueKey('sdr-waterfall')));
      expect(wf.top, spec.bottom + 1, reason: layout);
      // the scale stays where the first spectra set it: a stronger signal does not move it
      for (var k = 0; k < 3; k++) {
        now += 0.25;
        b.feed(_sdrs(50 + k, fl: 60, sig: const [(2437.0, 18.0, 160)]));
      }
      await t.pump(const Duration(milliseconds: 400));
      expect(b.ctl.sdr.scaleBottom(140), 60 - sdrFloorRoom, reason: '$layout: the grid stays still');
      expect(t.takeException(), isNull);
      await _done(t);
    }
  });

  testWidgets('the title: SDR, the view\'s name, the dot and what it is doing, its switch as FPV\'s, full screen (SCAN FPV at the bottom right is the FPV toggle; the OFF card and OPTIONS turn the SDR on and off too), in the tab, full screen and on its side; the C5 given to FPV says so on the OFF card, as text', (t) async {
    await _phone(t);
    t.view.padding = const FakeViewPadding(top: 24 * 2.625, bottom: 24 * 2.625);
    if (_pngDir != null) debugDisableShadows = false;
    var now = 1000.0;
    final b = Board(clock: () => now);
    b.attach(FakeBackend());
    await t.pumpWidget(_app(b));
    await t.pump();
    expect(t.widget<Switch>(find.byKey(const ValueKey('sdr-switch'))).value, isFalse, reason: 'off: its switch off, and the OFF card');
    expect(find.text('Turn on'), findsOneWidget);
    await t.tap(find.text('Turn on'));
    await t.pump();
    for (final l in [..._bands(), _scanState()]) {
      b.feed(l);
    }
    for (var k = 0; k < 40; k++) {
      now += 0.25;
      b.feed(_sdrs(k, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: _sweepFx, part: k % 15 != 14, at: 5660 + (k % 15) * 20, pms: 1500));
    }
    await t.pump();
    await t.pump(const Duration(milliseconds: 400));
    void title(String where) {
      final sw = find.byKey(const ValueKey('sdr-switch'));
      expect(t.widget<Switch>(sw).value, isTrue, reason: 'on, its switch lit ($where)');
      expect(t.getRect(sw).center.dy, closeTo(t.getRect(find.byKey(const ValueKey('sdr-phase'))).center.dy, 2), reason: 'in the title, level with the phase ($where)');
      expect(t.widget<Text>(find.byKey(const ValueKey('sdr-title'))).data, '5.8 FPV SCAN', reason: where);
      expect(t.widget<Text>(find.byKey(const ValueKey('sdr-phase'))).data, 'RECEIVING', reason: where);
      expect(find.byType(Dot), findsOneWidget, reason: where);
      expect(find.byKey(const ValueKey('sdr-full')), findsOneWidget, reason: where);
    }

    title('the tab');
    await _snap(t, 'phone_24_title', ratio: 2.625);
    await t.tap(find.byTooltip('Full screen'));
    await _sheet(t);
    title('full screen');
    t.view.physicalSize = const Size(915 * 2.625, 412 * 2.625);
    await t.pump();
    await t.pump(const Duration(milliseconds: 300));
    title('on its side');
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    await t.pump();
    await t.tap(find.byTooltip('Close'));
    await _sheet(t);
    // the C5 given to FPV: off, the card saying why as text, Turn on, and the switch off to match
    b.feed('C5USE {"use":"fpv","off":"sdr"}');
    b.feed(_state(st: 'off', stream: 0));
    await t.pump(const Duration(milliseconds: 400));
    expect(t.widget<Text>(find.byKey(const ValueKey('sdr-off-why'))).data, sdrOffForFpv);
    expect(t.widget<Switch>(find.byKey(const ValueKey('sdr-switch'))).value, isFalse, reason: 'the switch off to match');
    expect(t.takeException(), isNull);
    debugDisableShadows = true;
    await _done(t);
  });

  testWidgets('SCAN FPV with the SDR off: sdr on first, then sdr band mon58 (the order every Recon firmware takes), the session on; lit with the SDR off (the scan the Recon is on), it goes back with no sdr on', (t) async {
    await _phone(t);
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    await t.pumpWidget(_app(b));
    await t.pump();
    // no bands yet: sdr on, the spectra, the bands, then the scan
    fake.sent.clear();
    await t.tap(find.text('SCAN FPV'));
    await t.pump();
    expect(fake.sent, ['sdr on 30', 'sdr stream 4', 'sdr bands', 'sdr band mon58', 'sdr stream 4']);
    expect(b.sdrSession.on, isTrue);
    await _power(t, 'Turn the SDR off');
    // the bands known, the Recon off on Wi-Fi 2.4
    for (final l in [..._bands(), _state(st: 'off', stream: 0)]) {
      b.feed(l);
    }
    await t.pump(const Duration(milliseconds: 400));
    fake.sent.clear();
    await t.tap(find.text('SCAN FPV'));
    await t.pump();
    expect(fake.sent, ['sdr on 30', 'sdr stream 4', 'sdr band mon58', 'sdr stream 4']);
    expect(fake.sent.indexOf('sdr on 30'), lessThan(fake.sent.indexOf('sdr band mon58')));
    // off again, the Recon's state still on the scan: lit; a tap goes back, the SDR left off
    await _power(t, 'Turn the SDR off');
    b.feed(_scanState().replaceFirst('"st":"run"', '"st":"off"').replaceFirst('"stream":4', '"stream":0'));
    await t.pump(const Duration(milliseconds: 400));
    expect(t.widget<Icon>(find.byIcon(Ph.drone)).color, C.orange);
    fake.sent.clear();
    await t.tap(find.text('SCAN FPV'));
    await t.pump();
    expect(fake.sent, ['sdr band wifi24']);
    expect(b.sdrSession.on, isFalse);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('on the 5.8 FPV scan its FPV marks only, from an older firmware too (no Wi-Fi, BLE or cell marks cluttering it): the strip counts FPV only, nothing else is drawn or named in the lane, a desktop lists FPV only; another view keeps every kind', (t) async {
    for (final desk in [false, true]) {
      desk ? await _desktop(t) : await _phone(t);
      var now = 1000.0;
      final b = Board(clock: () => now);
      b.attach(FakeBackend());
      await t.pumpWidget(_app(b));
      await t.pump();
      await t.tap(find.text('Turn on'));
      await t.pump();
      const mixed = [
        {'k': 'fpv', 'f': 5732, 'l': 'R3', 'db': 26, 'w': 16},
        {'k': 'wifi', 'f': 5745, 'l': '149', 'db': 30, 'w': 20},
        {'k': 'wifi', 'f': 5785, 'l': '157', 'db': 30, 'w': 20},
        {'k': 'ble', 'f': 5800, 'l': '37', 'db': 10, 'w': 2},
        {'k': 'cell', 'f': 5900, 'l': 'n79', 'db': 20, 'w': 10},
      ];
      // an older firmware's scan: no fpvscan, every kind of mark in its lines
      for (final l in [..._bands(), _state(band: 'mon58', bname: '5.8 FPV SCAN', nch: 0, f: 5795, span: 310, sw: true, fx: 5)]) {
        b.feed(l);
      }
      for (var k = 0; k < 6; k++) {
        now += 1;
        b.feed(_sdrs(k, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: mixed));
      }
      await t.pump(const Duration(milliseconds: 400));
      expect(find.text('FPV 1'), findsOneWidget);
      for (final x in ['WIFI', 'BLE', 'CELL']) {
        expect(find.textContaining(RegExp('^$x \\d')), findsNothing, reason: '$x counted on the scan');
      }
      final calls = _drawn(_painter(t, 'sdr-spectrum'), t.getSize(find.byKey(const ValueKey('sdr-spectrum'))));
      final busy = [
        for (final i in calls)
          if ((i.memberName == #drawPath || i.memberName == #drawLine) && [SdrFlagKind.wifi, SdrFlagKind.cell, SdrFlagKind.ble].any((k) => _same(_paintOf(i)!.color, sdrFlagColor(k)))) i,
      ];
      expect(busy, isEmpty, reason: 'no Wi-Fi, BLE or cell mark drawn on the scan');
      if (desk) {
        expect(find.byKey(const ValueKey('sdr-side-watch-R3')), findsOneWidget);
        expect(find.textContaining('WIFI 149'), findsNothing);
      }
      // another view (by hand at 5760): every kind
      b.feed(_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 5760, fx: 5));
      b.feed(_sdrs(50, f: 5760, sig: _sweepSig, fx: mixed));
      await t.pump(const Duration(milliseconds: 400));
      expect(find.text('WIFI 2'), findsOneWidget);
      expect(find.text('BLE 1'), findsOneWidget);
      expect(t.takeException(), isNull);
      await _done(t);
    }
  });

  testWidgets('the OFF card is whole in its pane, with no scroll: on a small phone (360 x 640) at a large text size, with the why line; Turn on works there', (t) async {
    t.view.physicalSize = const Size(360 * 3, 640 * 3);
    t.view.devicePixelRatio = 3;
    t.platformDispatcher.textScaleFactorTestValue = 1.3;
    addTearDown(() {
      t.view.reset();
      t.platformDispatcher.clearTextScaleFactorTestValue();
    });
    final rig = _Rig();
    await rig.up();
    await t.pumpWidget(_shell());
    await t.pump();
    rig.feed(_bands());
    rig.feed([_state(st: 'off', stream: 0)]);
    await t.pump(const Duration(milliseconds: 400));
    await _snap(t, 'small_01_off_large_text');
    final card = find.byKey(const ValueKey('sdr-state-card'));
    expect(card, findsOneWidget);
    expect(find.descendant(of: card, matching: find.byType(Scrollable)), findsNothing, reason: 'no scroll in it');
    expect(find.ancestor(of: card, matching: find.byType(SingleChildScrollView)), findsNothing, reason: 'nor around it');
    final pane = t.getRect(card), btn = t.getRect(find.text('Turn on'));
    expect(pane.top >= 0 && pane.bottom <= 640, isTrue, reason: 'on the screen: $pane');
    expect(btn.top >= pane.top - 0.5 && btn.bottom <= pane.bottom + 0.5, isTrue, reason: 'Turn on inside the card: $btn in $pane');
    expect(t.takeException(), isNull, reason: 'nothing overflows');
    rig.link.sent.clear();
    await t.tap(find.text('Turn on'));
    await t.pump();
    expect(rig.sent.first, 'sdr on 30');
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 6));
    rig.down();
  });

  for (final desk in [false, true]) {
    testWidgets('renders, ${desk ? 'desktop (1440 x 900)' : 'phone (412 x 915)'}: every state in the app\'s own frame', (t) async {
      desk ? await _desktop(t) : await _phone(t);
      if (_pngDir != null) debugDisableShadows = false; // the glows, as on the phone
      final rig = _Rig();
      await rig.up();
      await t.pumpWidget(_shell());
      await t.pump();
      await _art(t);
      final p = desk ? 'desktop' : 'phone';
      var seq = 0;
      void spectra(int n, String Function(int k) line) {
        for (var k = 0; k < n; k++) {
          rig.feed([line(seq++)]);
        }
      }

      // off
      rig.feed(_bands());
      rig.feed([_state(st: 'off', stream: 0)]);
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_01_off');
      await t.tap(find.text('Turn on'));
      await t.pump();

      // Wi-Fi 2.4: the channels ruled under it, Wi-Fi 6 and BLE 37 flagged, a marker
      rig.feed([_state(fx: 2)]);
      spectra(160, (k) => _sdrs(k, sig: _wifiSig, fx: _wifiFx));
      await t.pump(const Duration(milliseconds: 400));
      final spec = t.getRect(find.byKey(const ValueKey('sdr-spectrum')));
      final plotW = spec.width - SdrPlot.left - SdrPlot.right;
      await t.longPressAt(Offset(spec.left + SdrPlot.left + plotW * (2462 - 2402) / 80, spec.top + 50));
      await t.pump();
      await _snap(t, '${p}_02_wifi24_flags');

      // a scroll under way: the picture and the axis follow the finger, retunes going out
      final g = await t.startGesture(spec.center);
      await g.moveBy(const Offset(-20, 0));
      for (var k = 0; k < 10; k++) {
        await g.moveBy(Offset(-plotW / 40, 0));
        await t.pump(const Duration(milliseconds: 16));
      }
      final to = _freqs(rig.sent).last;
      rig.feed([_state(band: 'manual', bname: 'MANUAL', nch: 0, f: to)]);
      spectra(6, (k) => _sdrs(k, f: to, sig: _wifiSig));
      await t.pump(const Duration(milliseconds: 200));
      await _snap(t, '${p}_03_scrolling');
      await g.up();
      await t.pump(const Duration(milliseconds: 500));

      // FPV R3: R3 flagged (A8 beside it, its spill, not), WATCH on its label
      rig.feed([_fpvState()]);
      spectra(170, _fpvSpec);
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_04_fpv_flags');

      // the 5.8 FPV scan (the newer firmware: its scan line, its hop in OPTIONS)
      rig.feed([_scanState()]);
      spectra(90, (k) => _sdrs(k, f: 5795, sr: 310000000, sw: true, sig: _sweepSig, fx: _sweepFx, at: 5660 + (k % 15) * 20, pms: 1500));
      await t.pump();
      await t.pump(const Duration(milliseconds: 300));
      await _snap(t, '${p}_05_monitor58');
      if (!desk) {
        // OPTIONS on the FPV scan: HOP SPEED, no bands
        await t.tap(find.text('OPTIONS'));
        await _sheet(t);
        await t.drag(find.byKey(const ValueKey('sdr-options')), const Offset(0, -900));
        await _sheet(t);
        await _snap(t, '${p}_07_options_fpv_scan');
        await t.tapAt(const Offset(200, 40));
        await _sheet(t);
      }

      // BLE: the band's view, then channel 37 zoomed in on
      rig.feed([_state(band: 'ble', bname: 'BLE', nch: 40, f: 2441, fx: 1)]);
      spectra(120, (k) => _sdrs(k, f: 2441, sig: const [(2402.0, 1.5, 140), (2426.0, 1.5, 128), (2480.0, 1.5, 134), (2437.0, 18.0, 110)], fx: const [
        {'k': 'ble', 'f': 2402, 'l': '37', 'db': 22, 'w': 2},
      ]));
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_06_ble_band');
      rig.feed([_state(band: 'ble', bname: 'BLE', ch: '37', chi: 1, nch: 40, f: 2402, rc: 5, rate: 4000000, span: 4, fx: 1)]);
      spectra(120, (k) => _sdrs(k, f: 2402, sr: 4000000, sig: const [(2402.0, 1.3, 146)], fx: const [
        {'k': 'ble', 'f': 2402, 'l': '37', 'db': 24, 'w': 2},
      ]));
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_08_ble37_zoom');

      // the whole 2.4 GHz range swept: cell carriers flagged in their bands, which are barred on
      // the ruler (B30 a row under B40), a busy Wi-Fi channel among them
      rig.feed([_state(band: 'all24', bname: 'ALL 2.4 GHZ', nch: 0, f: 2405, span: 620, sw: true, fx: 4)]);
      spectra(60, (k) => _sdrs(k, f: 2405, sr: 620000000, sw: true, sig: const [(2140.0, 10.0, 150), (2350.0, 20.0, 140), (2600.0, 20.0, 146), (2437.0, 18.0, 130)], fx: const [
        {'k': 'cell', 'f': 2140, 'l': 'B1/66', 'db': 24, 'w': 10},
        {'k': 'cell', 'f': 2350, 'l': 'B40', 'db': 20, 'w': 20},
        {'k': 'cell', 'f': 2600, 'l': 'n41', 'db': 22, 'w': 20},
        {'k': 'wifi', 'f': 2437, 'l': '6', 'db': 18, 'w': 20},
      ]));
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_08b_cell_bands');
      // the 2.1 GHz downlink up close: a B1/66 carrier's bracket over its own 10 MHz
      rig.feed([_state(band: 'manual', bname: 'MANUAL', nch: 0, f: 2150, fx: 1)]);
      spectra(80, (k) => _sdrs(k, f: 2150, sig: const [(2140.0, 10.0, 150)], fx: const [
        {'k': 'cell', 'f': 2140, 'l': 'B1/66', 'db': 24, 'w': 10},
      ]));
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_08c_cell_close');

      if (!desk) {
        // SHORTCUTS: the places
        await t.tap(find.text('SHORTCUTS'));
        await _sheet(t);
        await _snap(t, '${p}_09_shortcuts');
        await t.tapAt(const Offset(200, 40)); // the barrier, over the sheet
        await _sheet(t);
        // OPTIONS again: the top of it
        await t.tap(find.text('OPTIONS'));
        await _sheet(t);
        await _snap(t, '${p}_10_options');
        await t.tapAt(const Offset(200, 40));
        await _sheet(t);
      }

      // FPV R3 watched: the SDR paused under it
      rig.feed([_fpvState()]);
      spectra(60, _fpvSpec);
      await t.pump(const Duration(milliseconds: 400));
      rig.feed([_fpvState(st: 'watch', wch: 'R3')]);
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_12_watching');

      // the waterfall scrolled back
      rig.feed([_fpvState()]);
      spectra(20, _fpvSpec);
      await t.pump(const Duration(milliseconds: 400));
      final wf = t.getRect(find.byKey(const ValueKey('sdr-waterfall')));
      final w = await t.startGesture(wf.center);
      for (var k = 0; k < 6; k++) {
        await w.moveBy(const Offset(0, -40));
        await t.pump();
      }
      await w.up();
      await t.pump(const Duration(milliseconds: 300));
      await _snap(t, '${p}_13_waterfall_back');

      // ESP-SDR missing, the receiver on USB, a failure
      rig.feed([_state(st: 'noimage', slot: -1)]);
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_14_noimage');
      rig.feed([_state(st: 'usb', usb: 1)]);
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_15_usb');
      rig.feed([_state(st: 'fail', err: 'ESP-SDR does not answer on the link')]);
      await t.pump(const Duration(milliseconds: 400));
      await _snap(t, '${p}_16_failed');

      expect(t.takeException(), isNull);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 6));
      rig.down();
      debugDisableShadows = true;
    });
  }
}
