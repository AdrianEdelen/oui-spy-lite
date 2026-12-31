// The FPV screen as one layout, the same on a phone and in a Mac window: the switch and OPTIONS;
// the picture with its own buttons on it and the receiver's controls along its foot; the channel
// map (on a phone the picture the main event, edge to edge and as tall as that makes it, never
// giving way, and the map small under it); the lock snaps; the transmitters. No waterfall,
// waveform, power or readout panel, and the picture's settings in OPTIONS. Lock snaps: saved at each lock, first in their
// strip with their channel and time, large on a tap, listed again at the next start.
// FPV_PNG_DIR=<dir> saves the screen on a phone (its top, further down, OPTIONS, a snap large)
// and in a Mac window, in the app's own fonts.
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/fpv_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'fpv_fixtures.dart';

var _t = 80000.0;
late Directory _docs;
final _shot = GlobalKey();

Widget _body() => MaterialApp(
  theme: buildTheme(),
  debugShowCheckedModeBanner: false,
  home: const Scaffold(body: FpvBody()),
);

Finder _key(String k) => find.byKey(ValueKey(k));

/// Gone, with the receiver's silence timer run out.
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 4));
}

/// A whole picture on [ch] (every row, then its INFO), locked: a gradient, so it is not black.
void _frame(Fpv f, int ch, int n) {
  for (var y = 0; y < fpvH; y++) {
    f.feedBytes(linkPacket(linkRow, n, y, [0, for (var x = 0; x < fpvW; x++) (x + 2 * y) & 0xFF]));
  }
  f.feedBytes(linkPacket(linkInfo, n, 0, fpvInfoPayload(ch, gain: 34, power: 84, error: 0, scanning: false, rows: 168)));
}

/// The real C5 parked on R1 with nothing on the air (USB capture): 10 s of its snow and status,
/// fed as it came, with the pictures decoded; [at] (0..1 of the way) each calls back.
Future<void> _idle(WidgetTester t, Fpv f, {List<double> at = const [], Future<void> Function()? then}) async {
  final bytes = File('test/c5idle.bin').readAsBytesSync();
  await t.runAsync(() async {
    const chunk = 4096;
    final marks = [...at];
    for (var o = 0; o < bytes.length; o += chunk) {
      f.feedBytes(Uint8List.sublistView(bytes, o, o + chunk > bytes.length ? bytes.length : o + chunk));
      _t += 10.0 * chunk / bytes.length;
      await Future<void>.delayed(Duration.zero);
      if (marks.isNotEmpty && o / bytes.length >= marks.first) {
        marks.removeAt(0);
        await Future<void>.delayed(const Duration(milliseconds: 60)); // the last picture decoded
        await then?.call();
      }
    }
    await Future<void>.delayed(const Duration(milliseconds: 100));
  });
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  final f = Fpv.I;
  late FpvSink sink;
  setUpAll(() async {
    await loadAppFonts();
    _docs = Directory.systemTemp.createTempSync('fpv_screen_');
    PathProviderPlatform.instance = FpvPaths(_docs);
  });
  tearDownAll(() => _docs.deleteSync(recursive: true));
  setUp(() {
    Fpv.debugNow = () => _t;
    Fpv.warmupS = 0;
    f.survey.clear();
    f.surveyT.clear();
    f.snaps.clear();
    f.dets.clear();
    f.contacts.clear();
    f.snapOnLock = true;
    sink = FpvSink();
    f.attach(sink);
  });
  tearDown(() {
    Fpv.debugNow = null;
    f.setEnabled(false, watch: true);
  });

  testWidgets('one layout on a phone: the picture the main event, edge to edge and as tall as that makes it (never giving way), the controls right along its foot, the channel map small under them; no waterfall, waveform, power, readout panel or picture settings', (t) async {
    // the FPV tab's room on a 412 x 915 phone (under the header, over the tab bar), then on a
    // 360 x 780 one
    for (final (w, h) in [(412.0, 688.0), (360.0, 553.0)]) {
      fpvSize(t, w, h, 2.625);
      f.setEnabled(true, watch: true);
      fpvFeedPass(f, (s) => _t += s);
      await t.pumpWidget(_body());
      await t.pump();
      final picture = t.getRect(find.byType(AspectRatio).first);
      final down = t.getRect(_key('fpv-channel-down')), up = t.getRect(_key('fpv-channel-up'));
      final scan = t.getRect(_key('fpv-scan')), stop = t.getRect(_key('fpv-stop'));
      expect(picture.left, 0, reason: 'edge to edge');
      expect(picture.width, closeTo(w, 0.5), reason: 'as wide as the screen, on a short one too');
      expect(picture.height, closeTo(w * fpvH / fpvW, 0.5), reason: 'as tall as that makes it');
      // the controls one row right along its foot, as wide as the picture
      for (final c in [down, scan, stop, up]) {
        expect(c.top, closeTo(picture.bottom, 2), reason: 'along the foot of the picture');
      }
      expect(down.left, closeTo(0, 2));
      expect(up.right, closeTo(w, 2));
      expect(scan.width, greaterThan(down.width));
      // the map small under them: low cells, its title, the scale and the marks on a line each
      final r1 = t.getRect(_key('fpv-ch-R1')), l8 = t.getRect(_key('fpv-ch-L8'));
      expect(r1.top, greaterThan(scan.bottom));
      expect(r1.height, inInclusiveRange(15 + 3, 18 + 3), reason: 'a low cell (with its margin)');
      final mapH = t.getRect(find.text('COLD')).bottom - t.getRect(find.text('CHANNEL MAP')).top;
      expect(mapH, lessThan(175), reason: 'the whole map, title to scale (it was 240)');
      if (w == 412) expect(l8.bottom, lessThanOrEqualTo(h), reason: 'on a 412 x 915 phone the whole map on screen with it');
      for (final gone in ['WATERFALL', 'WAVEFORM', 'POWER', 'SIGNAL', 'PICTURE', 'AUTO: FASTEST', 'SMOOTH', 'RAW LINES', 'AUTO SCAN', 'SNAPSHOT', 'RECORD', 'NO SNAPS', 'ON', 'OFF']) {
        expect(find.text(gone), findsNothing, reason: '$gone is not on the screen');
      }
      expect(t.takeException(), isNull);
      await _done(t);
    }
  });

  testWidgets('the controls: SCAN, SWEEP and HOP lit for what the receiver is doing, STOP and a channel down or up; each sends its verb', (t) async {
    fpvSize(t, 412, 915, 2.625);
    f.setEnabled(true, watch: true);
    Color? litOf(String k) => t.widget<Text>(find.descendant(of: _key('fpv-$k'), matching: find.byType(Text))).style!.color;
    Future<void> doing({bool scanning = true, bool survey = false, bool hop = false}) async {
      f.feedBytes(linkPacket(linkInfo, 0, 0, fpvInfoPayload(5, scanning: scanning, survey: survey, hop: hop)));
      await t.pump();
    }

    await t.pumpWidget(_body());
    await doing();
    expect([for (final k in ['scan', 'sweep', 'hop', 'stop']) litOf(k)], [C.accent, C.silk, C.silk, C.silk]);
    await doing(survey: true);
    expect([for (final k in ['scan', 'sweep', 'hop', 'stop']) litOf(k)], [C.silk, C.accent, C.silk, C.silk]);
    await doing(hop: true);
    expect([for (final k in ['scan', 'sweep', 'hop', 'stop']) litOf(k)], [C.silk, C.silk, C.accent, C.silk]);
    await doing(scanning: false);
    expect([for (final k in ['scan', 'sweep', 'hop', 'stop']) litOf(k)], [C.silk, C.silk, C.silk, C.silk], reason: 'parked: none lit');
    sink.sent.clear();
    for (final k in ['scan', 'sweep', 'hop', 'stop', 'channel-down', 'channel-up']) {
      await t.tap(_key('fpv-$k'));
    }
    expect(sink.sent, ['fpv scan', 'fpv survey', 'fpv hop', 'fpv stop', 'fpv step -1', 'fpv step 1']);
    await _done(t);
  });

  testWidgets('OPTIONS holds the picture\'s settings, each doing what it says: its mode, auto scan, smoothing, clean lines, lock snaps; over Bluetooth the rate', (t) async {
    fpvSize(t, 412, 915, 2.625);
    f.setEnabled(true, watch: true);
    f.feedBytes(linkPacket(linkInfo, 0, 0, fpvInfoPayload(5, scanning: false) ..[2] |= 0x20)); // smoothing on
    await t.pumpWidget(_body());
    await t.tap(_key('fpv-options'));
    await t.pumpAndSettle();
    expect(_key('fpv-options-sheet'), findsOneWidget);
    Future<void> pick(String opt, String item) async {
      await t.tap(find.descendant(of: _key('fpv-opt-$opt'), matching: find.text(item)));
      await t.pump();
    }

    sink.sent.clear();
    await pick('mode', 'FINE: BEST');
    await pick('auto', 'OFF');
    await pick('smooth', 'OFF');
    await pick('clean', 'ON');
    await pick('snaps', 'OFF');
    expect(sink.sent, ['fpv mode fine', 'fpv auto 0', 'fpv smooth 0']);
    expect((f.hunt, f.clean, f.snapOnLock), (false, true, false));
    expect(_key('fpv-opt-ble'), findsNothing, reason: 'the Bluetooth rate only over Bluetooth');
    f.setHunt(true);
    f.setClean(false);
    await _done(t);
  });

  testWidgets('FPV off: one line of what that means and TURN ON in the picture\'s place, no controls; the map says to turn it on', (t) async {
    fpvSize(t, 412, 915, 2.625);
    await t.pumpWidget(_body());
    expect(find.textContaining('FPV is off'), findsOneWidget);
    expect(_key('fpv-scan'), findsNothing);
    expect(find.byType(AspectRatio), findsNothing);
    expect(find.text('Turn FPV on to measure the channels.'), findsOneWidget);
    await t.tap(find.text('TURN ON'));
    await t.pump();
    expect(f.enabled, isTrue);
    expect(_key('fpv-scan'), findsOneWidget);
    await _done(t);
  });

  testWidgets('a lock saves the picture: first in LOCK SNAPS with its channel and time; a tap shows it large with its frequency, time, signal and kind; at the next start the saved ones are listed again, newest first, each with its find', (t) async {
    fpvSize(t, 412, 1400, 2.625);
    f.setEnabled(true, watch: true);
    await t.runAsync(() async {
      _frame(f, fpvCh('A1'), 7); // the picture of A1, locked
      await Future<void>.delayed(const Duration(milliseconds: 100)); // decoded
      f.debugLine('FPV {"mhz":5865,"ch":"A1","lock":1,"video":1,"level":0.9}');
      for (var k = 0; k < 40 && f.snaps.isEmpty; k++) {
        await Future<void>.delayed(const Duration(milliseconds: 25));
      }
    });
    expect(f.snaps, hasLength(1));
    final s = f.snaps.first;
    expect((s.name, s.lock, s.find?.level), ('A1', true, 0.9));
    expect(File(s.path).existsSync(), isTrue);
    expect(fpvBaseName(s.path), startsWith('fpv-A1-'));
    expect(f.dets.first.snapshot, s.path, reason: 'the find keeps its picture');

    await t.pumpWidget(_body());
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 200))); // the picture read
    await t.pump();
    final strip = find.byKey(const ValueKey('fpv-snaps'));
    expect(strip, findsOneWidget);
    expect(find.descendant(of: strip, matching: find.textContaining('A1')), findsOneWidget);
    expect(find.descendant(of: strip, matching: find.byType(Image)), findsOneWidget);
    await t.tap(_key('fpv-snap-${fpvBaseName(s.path)}'));
    await t.pumpAndSettle();
    final words = t.widget<Text>(_key('fpv-snap-words')).data!;
    expect(words, allOf(contains('A1  5865 MHz'), contains('90%'), contains('lock snap')));
    await t.tap(find.byIcon(Ph.x));
    await t.pumpAndSettle();
    expect(_key('fpv-snap-words'), findsNothing);

    // the next start: the folder listed (with a snapshot taken by hand the day before, and a file
    // that is not a picture of ours), newest first, the lock snap matched to its find by name
    final dir = File(s.path).parent;
    File('${dir.path}/fpv-R2-2026-11-14T10-00-00.png').writeAsBytesSync(File(s.path).readAsBytesSync());
    File('${dir.path}/notes.txt').writeAsStringSync('not a picture');
    f.snaps.clear();
    await t.runAsync(f.load);
    expect([for (final x in f.snaps) (x.name, x.lock)], [('A1', true), ('R2', false)]);
    expect(f.snaps.last.at, DateTime(2026, 11, 14, 10));
    await _done(t);
  });

  testWidgets('the screen in the app\'s frame on a phone (its top, further down, OPTIONS, a snap large) and in a Mac window; saved with FPV_PNG_DIR set', (t) async {
    SharedPreferences.setMockInitialValues({});
    final m = Model();
    final st = Settings();
    await st.load();
    App.I = App.forTest(m, st, Dashboard(m, st));
    Widget shell() => RepaintBoundary(
      key: _shot,
      child: MaterialApp(
        debugShowCheckedModeBanner: false,
        theme: buildTheme(),
        home: Shell(pages: [for (final n in ['Devices', 'Map', 'Drones']) Center(child: Text('$n page', style: T.meta)), const FpvBody(), Center(child: Text('Fleet page', style: T.meta))]),
      ),
    );
    Future<void> art() async {
      if (fpvPngDir == null) return;
      final ctx = t.element(find.byType(Scaffold).first);
      await t.runAsync(() async {
        for (final a in ['header', 'title', 'moon', 'mtns', 'mtns-land', 'topo', 'marker-mavic', 'fpv', 'fpv-detail', 'marker-crow']) {
          await precacheImage(AssetImage('assets/art/$a.png'), ctx);
        }
      });
      await t.pump();
    }

    // the snaps read from their files before anything shows them: a file is read outside the
    // test's clock, so one started on it would never arrive
    Future<void> preload() async {
      await t.pumpWidget(const SizedBox());
      final ctx = t.element(find.byType(SizedBox));
      await t.runAsync(() async {
        for (final s in f.snaps) {
          await precacheImage(FileImage(File(s.path)), ctx);
        }
      });
    }

    Future<void> settle() async {
      await t.pump();
      await t.pump(const Duration(milliseconds: 400));
    }

    // a sheet or a page on its way up: its first frame, then the rest of its way
    Future<void> rise() async {
      await t.pump();
      await t.pump(const Duration(milliseconds: 600));
    }

    // what is on: a scan pass found a drone on A1 and one on R2 (a flag each); then the C5 was put
    // on R1, where nothing is on the air: its real snow, three snapshots of it taken a second apart
    f.setEnabled(true, watch: true);
    fpvFeedPass(f, (s) => _t += s);
    await _idle(
      t,
      f,
      at: const [0.3, 0.6, 0.9],
      then: () async {
        await f.snapshot();
        await Future<void>.delayed(const Duration(milliseconds: 1100)); // the next one's name a second on
      },
    );
    expect(f.snaps, hasLength(3));
    expect([for (final s in f.flagged()) s.channelName], ['A1', 'R2']);

    for (final desk in [false, true]) {
      if (desk) debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
      try {
        f.setEnabled(true, watch: true);
        desk ? fpvSize(t, 1440, 900, 2) : fpvSize(t, 412, 915, 2.625);
        await preload();
        await t.pumpWidget(shell());
        await art();
        await t.tap(find.text('FPV'));
        await settle();
        expect(t.takeException(), isNull);
        expect(t.getRect(find.byKey(const ValueKey('fpv-ch-L8'))).bottom, lessThan(desk ? 900 : t.getRect(find.text('FPV')).top), reason: 'the whole map on screen with the picture');
        if (!desk) {
          final picture = t.getRect(find.byType(AspectRatio).first);
          expect(picture.width, closeTo(412, 0.5), reason: 'in the app\'s frame too, the picture edge to edge');
          expect(t.getRect(find.byKey(const ValueKey('fpv-scan'))).top, closeTo(picture.bottom, 2), reason: 'its controls along its foot');
        }
        if (desk) {
          await fpvShot(t, _shot, 'fpv_mac_1440', ratio: 2);
        } else {
          await fpvShot(t, _shot, 'fpv_phone_top', ratio: 2.625);
          await t.tap(find.byKey(const ValueKey('fpv-options')));
          await rise();
          expect(find.byKey(const ValueKey('fpv-options-sheet')), findsOneWidget);
          await fpvShot(t, _shot, 'fpv_phone_options', ratio: 2.625);
          await t.tapAt(const Offset(200, 60)); // off the sheet: it closes
          await rise();
          expect(find.byKey(const ValueKey('fpv-options-sheet')), findsNothing);
          await t.scrollUntilVisible(find.byKey(const ValueKey('fpv-snaps')), 200, scrollable: find.descendant(of: find.byType(FpvBody), matching: find.byType(Scrollable)).first);
          await t.ensureVisible(find.text('CHANNEL MAP'));
          await settle();
          await fpvShot(t, _shot, 'fpv_phone_down', ratio: 2.625);
          await t.tap(find.byKey(ValueKey('fpv-snap-${fpvBaseName(f.snaps.first.path)}')));
          await rise();
          expect(find.byKey(const ValueKey('fpv-snap-words')), findsOneWidget);
          await fpvShot(t, _shot, 'fpv_phone_snap', ratio: 2.625);
          await t.tap(find.byIcon(Ph.x));
          await rise();
        }
        f.setEnabled(false, watch: true);
        await _done(t);
      } finally {
        debugDefaultTargetPlatformOverride = null;
      }
    }
  });

  testWidgets('a long press on a lock snap deletes it, in the strip and large: the file, its place, its find\'s camera mark; the find stays', (t) async {
    final m = Model(), st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    fpvSize(t, 412, 1400, 2.625);
    f.setEnabled(true, watch: true);
    // three lock snaps: A1, then B2, then F3
    for (final (ch, n) in [('A1', 7), ('B2', 8), ('F3', 9)]) {
      await t.runAsync(() async {
        final had = f.snaps.length;
        _frame(f, fpvCh(ch), n);
        await Future<void>.delayed(const Duration(milliseconds: 100)); // decoded
        f.debugLine('FPV {"mhz":${fpvMhz[fpvCh(ch)]},"ch":"$ch","lock":1,"video":1,"level":0.8}');
        for (var k = 0; k < 40 && f.snaps.length == had; k++) {
          await Future<void>.delayed(const Duration(milliseconds: 25));
        }
        f.debugLine('FPV {"mhz":${fpvMhz[fpvCh(ch)]},"ch":"$ch","lock":0,"video":0,"level":0.1}');
      });
      _t += 2;
    }
    expect(f.snaps, hasLength(3));
    final first = f.snaps.last; // the oldest: A1's
    final finds = f.dets.length;
    expect(f.dets.where((d) => d.snapshot == first.path), hasLength(1));

    await t.pumpWidget(_body());
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 200))); // the pictures read
    await t.pump();
    // the strip: a long press, the sheet says which one, Delete
    await t.ensureVisible(_key('fpv-snap-${fpvBaseName(first.path)}'));
    await t.longPress(_key('fpv-snap-${fpvBaseName(first.path)}'));
    await t.pumpAndSettle();
    expect(find.text('Lock snap  A1'), findsOneWidget);
    expect(find.textContaining('The find it was taken for stays'), findsOneWidget);
    await t.tap(find.text('Delete this picture'));
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100))); // the file deleted
    await t.pumpAndSettle();
    expect(f.snaps.map((s) => s.path), isNot(contains(first.path)));
    expect(File(first.path).existsSync(), isFalse);
    expect(_key('fpv-snap-${fpvBaseName(first.path)}'), findsNothing);
    expect(f.dets, hasLength(finds), reason: 'the finds stay');
    expect(f.dets.where((d) => d.snapshot == first.path), isEmpty, reason: 'no camera mark for a picture gone');

    // large: the newest of the two left, deleted there; the other takes its place, then it goes too
    final left = List.of(f.snaps);
    await t.tap(_key('fpv-snap-${fpvBaseName(left.first.path)}'));
    await t.pumpAndSettle();
    expect(t.widget<Text>(_key('fpv-snap-words')).data, contains(left.first.name));
    await t.longPress(_key('fpv-snap-large-0'));
    await t.pumpAndSettle();
    await t.tap(find.text('Delete this picture'));
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
    await t.pumpAndSettle();
    expect(File(left.first.path).existsSync(), isFalse);
    expect(_key('fpv-snap-words'), findsOneWidget, reason: 'the view stays open on the one left');
    expect(t.widget<Text>(_key('fpv-snap-words')).data, contains(left.last.name));
    await t.longPress(_key('fpv-snap-large-0'));
    await t.pumpAndSettle();
    await t.tap(find.text('Delete this picture'));
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 100)));
    await t.pumpAndSettle();
    expect(_key('fpv-snap-words'), findsNothing, reason: 'none left: the view closed');
    expect(f.snaps, isEmpty);
    expect(find.textContaining('newest first'), findsOneWidget); // the strip's empty line
    f.setEnabled(false, watch: true);
    await _done(t);
  });
}
