// Drones > Rotor mic on a phone-sized screen: the panel (Listen with the Recon's mic, its level,
// the mark while a rotor holds, the note) and a rotor's row fit a 360 px phone, nothing cut; a
// hold on the row deletes the detection. With ROTOR_PNG_DIR set, it is saved there as a PNG in the app's fonts.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/rotor_mic.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/rotor_mic_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'mcp_fixtures.dart';

final _shot = GlobalKey();
final _pngDir = Platform.environment['ROTOR_PNG_DIR'];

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

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);

  testWidgets("the live view: the Recon's waveform, scale and waterfall in a 360 px phone, the rotor marked", (t) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    t.view.physicalSize = const Size(360 * 3, 900 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    Board.I.attach(LocalMesh(m, FakeLink()));
    Board.I.feed('TLM {"v":1,"id":"49709C","role":"solo","kind":"reconblue","nodes":[]}');
    final r = RotorMic.I
      ..ask = ((l) async => true)
      ..listening = true
      ..level = -38
      ..mark = const RotorMark(on: true, hz: 182, harmonics: 7, rise: 21);
    addTearDown(() {
      r
        ..listening = false
        ..mark = RotorMark.none;
      Board.I.detach();
      Board.I.reset();
    });
    // 90 rows over 6 kHz (37.5 Hz a column): noise, a rotor's comb at 182 Hz, a voice-like smear
    var seed = 7;
    int rnd(int n) => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) % n;
    for (var row = 0; row < 90; row++) {
      final codes = List<int>.generate(160, (i) => 78 + rnd(10) + (i < 8 ? 20 - 2 * i : 0));
      for (var h = 1; h <= 12; h++) {
        final c = (h * 182 / 37.5).round();
        if (c < 160) codes[c] = 80 + 44 - 2 * h + rnd(6);
      }
      if (row % 30 < 12) codes[60 + row % 30] = 112;
      final wave = <int>[];
      for (var i = 0; i < 128; i++) {
        final v = (90 * math.sin(i / 128 * 2 * math.pi * 6)).round(), n = rnd(16);
        wave
          ..add((v - n) & 0xff)
          ..add((v + n) & 0xff);
      }
      Board.I.feed('MICW ${jsonEncode({'seq': row, 'span': 6000, 'n': 160, 'fl': 80, 'lv': -38.0, 'd': base64Encode(codes), if (row.isOdd) 'w': base64Encode(wave), 'rot': 182.0, 'hm': 0x7f})}');
    }
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: RepaintBoundary(
          key: _shot,
          child: Scaffold(backgroundColor: C.bg, body: ListView(children: const [RotorMicPanel()])),
        ),
      ),
    );
    await t.pump(const Duration(milliseconds: 300));
    expect(t.takeException(), isNull, reason: 'nothing overflows');
    expect(find.byType(RotorMicLive), findsOneWidget);
    expect(find.text('6K'), findsOneWidget, reason: "the Recon's spans");
    final dir = _pngDir;
    if (dir != null) {
      await t.runAsync(() async {
        final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
        final img = await b.toImage(pixelRatio: 2);
        final png = await img.toByteData(format: ui.ImageByteFormat.png);
        Directory(dir).createSync(recursive: true);
        File('$dir/rotor-mic-live.png').writeAsBytesSync(png!.buffer.asUint8List());
      });
    }
    Seg<int> seg() => t.widget<Seg<int>>(find.byKey(const ValueKey('rotor-span')));
    expect(seg().value, 6000);
    await t.tap(find.text('3K'));
    await t.pump();
    expect(r.span, 3000);
    expect(seg().value, 3000, reason: 'the picked span is the one lit');
    await t.tap(find.text('12K'));
    await t.pump();
    expect(seg().value, 12000);
    r.setSpan(6000);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets('the waterfall glides: a burst of rows scrolls in a little each frame, never in a jump', (t) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    t.view.physicalSize = const Size(360 * 3, 900 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    Board.I.attach(LocalMesh(m, FakeLink()));
    Board.I.feed('TLM {"v":1,"id":"49709C","role":"solo","kind":"reconblue","nodes":[]}');
    final r = RotorMic.I
      ..ask = ((l) async => true)
      ..listening = true;
    addTearDown(() {
      r.listening = false;
      Board.I.detach();
      Board.I.reset();
    });
    final live = Board.I.ctl.micLive;
    var now = 1000.0;
    live.clock = () => now;
    addTearDown(() => live.clock = () => DateTime.now().microsecondsSinceEpoch / 1e6);
    void rows(int n) {
      for (var i = 0; i < n; i++) {
        now += 0.064;
        Board.I.feed('MICW ${jsonEncode({'seq': i, 'span': 6000, 'n': 160, 'fl': 80, 'lv': -40.0, 'd': base64Encode(List<int>.filled(160, 90))})}');
      }
    }
    rows(20); // a rate learnt: about 16 a second
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: ListView(children: const [RotorMicPanel()]))));
    await t.pump();
    double pos() => (t.widget<CustomPaint>(find.byWidgetPredicate((w) => w is CustomPaint && w.painter is MicWaterfallPainter)).painter as MicWaterfallPainter).pos!.value;
    final start = pos(), target = live.received.toDouble();
    expect(start, target, reason: 'opened on the newest row');
    rows(4); // a burst, as Bluetooth hands them over
    final steps = <double>[];
    var last = pos();
    for (var f = 0; f < 40; f++) {
      await t.pump(const Duration(milliseconds: 16));
      steps.add(pos() - last);
      last = pos();
    }
    expect(steps.reduce(math.max), lessThan(0.75), reason: 'a fraction of a row a frame: it glides');
    expect(steps.where((x) => x > 0).length, greaterThan(8), reason: 'over many frames, not one');
    expect(pos(), closeTo(live.received.toDouble(), 0.01), reason: 'and catches up');
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets('the panel and a rotor row fit a 360 px phone; a hold deletes the detection', (t) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    t.view.physicalSize = const Size(360 * 3, 800 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    final r = RotorMic.I
      ..listening = true
      ..level = -38
      ..mark = const RotorMark(on: true, hz: 182, harmonics: 7, rise: 21);
    final now = DateTime.now().millisecondsSinceEpoch / 1000;
    final d = RotorDet(now - 300, now - 290, 214, 6, 18, lat: 1, lon: 2);
    r.dets
      ..clear()
      ..add(d);
    addTearDown(() {
      r
        ..listening = false
        ..mark = RotorMark.none
        ..dets.clear();
    });
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: RepaintBoundary(
          key: _shot,
          child: Scaffold(
            backgroundColor: C.bg,
            body: ListView(
              children: [
                const RotorMicPanel(),
                Panel(padding: EdgeInsets.zero, child: RotorDetRow(d)),
              ],
            ),
          ),
        ),
      ),
    );
    await t.pump(const Duration(milliseconds: 300));
    expect(t.takeException(), isNull, reason: 'nothing overflows');
    expect(find.text("Listen with the Recon's mic"), findsOneWidget);
    expect(find.text('ROTOR? 214 Hz'), findsOneWidget);
    expect(find.textContaining('6 harmonics'), findsOneWidget);
    final dir = _pngDir;
    if (dir != null) {
      await t.runAsync(() async {
        final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
        final img = await b.toImage(pixelRatio: 2);
        final png = await img.toByteData(format: ui.ImageByteFormat.png);
        Directory(dir).createSync(recursive: true);
        File('$dir/rotor-mic.png').writeAsBytesSync(png!.buffer.asUint8List());
      });
    }
    // a hold: delete it
    await t.longPress(find.text('ROTOR? 214 Hz'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(find.byKey(const ValueKey('rotor-delete')));
    await t.runAsync(() => Future.delayed(const Duration(milliseconds: 100)));
    await t.pump();
    expect(r.dets, isEmpty);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });
}
