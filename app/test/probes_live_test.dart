// The wardrive's live probe requests (data/probes.dart ProbeLive, views/probes_live_view.dart):
// every probe request heard, as it came, from every source (a board's PROBE lines, a capture's
// PKT lines, an older Recon's C5DEV survey lines, never one counted twice once a board sends
// PROBE lines); never cut; newest first on a phone-sized screen, each row the device (its MAC
// whole, RANDOM, its maker, your name for it, a detector's match), the network asked for or ANY
// NETWORK, the signal, the band and channel, and when; By name and Any network apart; held still
// while scrolled down, the new ones waiting above; and the wardrive settings' way in. With
// PROBES_PNG_DIR set, each state is saved there as a PNG in the app's own fonts.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/probes_live_view.dart';
import 'package:ouispy_mesh/views/probes_view.dart' show ProbeKnown;
import 'package:ouispy_mesh/views/wardrive_view.dart' show wdRecordingSettings;
import 'package:shared_preferences/shared_preferences.dart';

final _shot = GlobalKey();
final _pngDir = Platform.environment['PROBES_PNG_DIR'];

/// The app's fonts (Inter, JetBrains Mono, Phosphor), so text is drawn as on the phone.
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

Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  await t.pump(const Duration(milliseconds: 200));
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

Future<void> _phone(WidgetTester t, {double w = 412, double h = 915}) async {
  t.view.physicalSize = Size(w * 2.625, h * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
  ProbesLiveView.reset();
  addTearDown(ProbesLiveView.reset);
}

/// Gone, with every timer run out (the list's, the ages', the scrollbar's).
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 2));
}

Widget _page(ProbeLive live, {ProbeKnown Function(String mac)? know, double text = 1}) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  builder: (context, child) => MediaQuery(data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(text)), child: child!),
  home: RepaintBoundary(
    key: _shot,
    child: Scaffold(
      backgroundColor: C.bg,
      body: SafeArea(
        child: ProbesLiveView(live: live, know: know ?? (_) => (alias: '', detected: '')),
      ),
    ),
  ),
);

double get _now => DateTime.now().millisecondsSinceEpoch / 1000;

/// [f] inside the rows (the choice above them says some of the same words).
Finder _inRows(Finder f) => find.descendant(of: find.byType(HeardRow), matching: f);

/// The rows' MACs top to bottom, as drawn.
List<String> _macsShown(WidgetTester t) {
  final rows = find.byType(HeardRow).evaluate().map((e) => e.widget as HeardRow).toList();
  return [for (final r in rows) r.h.mac];
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  setUpAll(() async {
    await _fonts();
    await Lookup.I.load();
    final m = Model(), st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
  });

  test('every probe request heard goes on the live list as it came, from every source, the named and the wildcard apart', () {
    final p = Probes(persist: false);
    final l = p.live;
    expect(p.line('PROBE {"mac":"54:67:e6:7f:c4:68","rssi":-61,"ch":6,"band":"2g","ssid":"HomeNet"}', ts: 10), isTrue);
    expect(p.line('PROBE {"mac":"DA:11:22:33:44:55","rssi":-70,"ch":149,"band":"5g"}', ts: 11), isTrue);
    expect(p.line('PKT {"r":"w2","ch":1,"rssi":-72,"t":"probe-req","sa":"54:67:E6:7F:C4:68","ssid":"Starbucks WiFi","len":80}', ts: 12), isTrue);
    expect(p.line('PROBE {"mac":"54:67:E6:7F:C4:68","rssi":-58,"ch":11,"band":"2g","ssid":"HomeNet"}', ts: 70), isTrue);
    expect(p.line('WD {"t":"wifi","mac":"54:67:E6:7F:C4:68"}', ts: 71), isFalse);

    expect(l.all.length, 4);
    expect([for (final h in l.all) h.ts], [10, 11, 12, 70], reason: 'as they came, the newest last');
    final first = l.all.first;
    expect(first.mac, '54:67:E6:7F:C4:68', reason: 'the database\'s key, upper case');
    expect((first.ssid, first.rssi, first.ch, first.band), ('HomeNet', -61, 6, ProbeDev.band24));
    final wild = l.all[1];
    expect(wild.wildcard, isTrue);
    expect((wild.ch, wild.band), (149, ProbeDev.band5));
    expect(l.all[2].ssid, 'Starbucks WiFi', reason: 'a capture\'s probe request too');
    expect(l.named.length, 3);
    expect(l.wildcard.length, 1);
    expect(l.devices, 2);
    expect(l.networks, 2, reason: 'HomeNet and Starbucks WiFi: a wildcard ask names none');
    expect(l.within(75), 1, reason: 'one in the last minute');
    expect(l.within(75, 70), 4);
    expect(identical(l.all.first.mac, p.devices['54:67:E6:7F:C4:68']!.mac), isTrue, reason: 'one copy of a MAC however many rows');

    p.clear();
    expect(l.all, isEmpty);
    expect((l.devices, l.networks, l.named.length, l.wildcard.length), (0, 0, 0, 0));
  });

  test('never cut: a crowd\'s every probe request stays on the list', () {
    final p = Probes(persist: false);
    for (var i = 0; i < 60000; i++) {
      final mac = 'DA:00:00:${(i >> 16 & 255).toRadixString(16).padLeft(2, '0')}:${(i >> 8 & 255).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}'.toUpperCase();
      p.add(mac, i % 3 == 0 ? '' : 'net-${i % 500}', -40 - i % 50, 1000 + i * 0.01, band: ProbeDev.band24, ch: 1 + i % 11);
    }
    expect(p.live.all.length, 60000);
    expect(p.live.devices, 60000);
    expect(p.live.wildcard.length, 20000);
    expect(p.live.networks, 500);
  });

  test('a board with the probe gate: its C5 survey\'s C5DEV lines (the raw copy on USB) are never counted twice', () async {
    final p = Probes(persist: false);
    const dev = 'C5DEV {"t":"wifi","mac":"54:67:e6:7f:c4:68","rssi":-60,"ch":6,"band":"2g","kind":"probe","ssid":"HomeNet"}';
    // a Recon before the gate: its survey's lines are its probe requests
    expect(p.line(dev, ts: 1), isTrue);
    expect(p.devices['54:67:E6:7F:C4:68']!.count, 1);
    // one with it: the PROBE line, then the same probe request's copy for the tools on USB
    expect(p.line('PROBE {"mac":"54:67:E6:7F:C4:68","rssi":-60,"ch":6,"band":"2g","ssid":"HomeNet"}', ts: 2), isTrue);
    expect(p.line(dev, ts: 2), isFalse);
    expect(p.line(dev.replaceFirst('HomeNet', 'Office'), ts: 3), isFalse);
    expect(p.devices['54:67:E6:7F:C4:68']!.count, 2);
    expect(p.live.all.length, 2);
    // capture lines still count: they come only from a capture
    expect(p.line('PKT {"r":"w2","ch":1,"rssi":-70,"t":"probe-req","sa":"54:67:E6:7F:C4:68","ssid":"HomeNet","len":80}', ts: 4), isTrue);
    // another board on the phone: what it sends is learned again
    final c = Console();
    p.attach(c);
    await pumpEventQueue();
    c.add(dev, ts: 5);
    await pumpEventQueue();
    expect(p.devices['54:67:E6:7F:C4:68']!.count, 4);
    p.attach(null);
  });

  testWidgets('newest first, each row the device, the network asked for, the signal, the band and channel, and when', (t) async {
    await _phone(t);
    final p = Probes(persist: false);
    final now = _now;
    p.line('PROBE {"mac":"F0:18:98:3C:11:A2","rssi":-52,"ch":6,"band":"2g","ssid":"Home Network 5G Extended Guest Access"}', ts: now - 300);
    p.line('PROBE {"mac":"DA:11:22:33:44:55","rssi":-71,"ch":149,"band":"5g"}', ts: now - 40);
    p.line('PROBE {"mac":"3A:9C:42:10:BE:07","rssi":-88,"ch":11,"band":"2g","ssid":"Starbucks WiFi"}', ts: now - 3);
    ProbeKnown know(String mac) => switch (mac) {
      'F0:18:98:3C:11:A2' => (alias: 'My laptop', detected: ''),
      '3A:9C:42:10:BE:07' => (alias: '', detected: 'Watched: coffee shop phone'),
      _ => (alias: '', detected: ''),
    };
    await t.pumpWidget(_page(p.live, know: know));
    await t.pump();

    expect(_macsShown(t), ['3A:9C:42:10:BE:07', 'DA:11:22:33:44:55', 'F0:18:98:3C:11:A2'], reason: 'the newest first');
    // the counts
    expect(find.text('3'), findsWidgets);
    expect(find.text('HEARD'), findsOneWidget);
    expect(find.text('LAST MIN'), findsOneWidget);
    // the device: its MAC whole, RANDOM for a random address, its maker or that it is hidden
    for (final mac in ['3A:9C:42:10:BE:07', 'DA:11:22:33:44:55', 'F0:18:98:3C:11:A2']) {
      expect(find.text(mac), findsOneWidget);
    }
    expect(find.text('RANDOM'), findsNWidgets(2));
    expect(find.text('Random address, maker hidden'), findsNWidgets(2));
    expect(find.textContaining(RegExp('apple', caseSensitive: false)), findsOneWidget);
    // what the app knows of it
    expect(find.text('My laptop'), findsOneWidget);
    expect(find.text('Watched: coffee shop phone'), findsOneWidget);
    // the network asked for, whole, or any
    expect(find.text('Home Network 5G Extended Guest Access'), findsOneWidget);
    expect(find.text('Starbucks WiFi'), findsOneWidget);
    expect(_inRows(find.text('ANY NETWORK')), findsOneWidget);
    // the signal, the band and channel
    expect(find.text('-52 dBm'), findsOneWidget);
    expect(find.text('-88 dBm'), findsOneWidget);
    expect(find.text('2.4 GHz  \u00b7  CH 6'), findsOneWidget);
    expect(find.text('5 GHz  \u00b7  CH 149'), findsOneWidget);
    // when: the time and how long ago
    expect(find.text('5m'), findsOneWidget);
    expect(find.textContaining(RegExp(r'^4\ds$')), findsOneWidget, reason: '40 s ago');
    expect(find.text('now'), findsOneWidget);
    // nothing cut short: no row's text ends in an ellipsis, fades or is clipped to a line; the
    // one kept to one line (the MAC) shrinks to fit instead
    for (final e in find.descendant(of: find.byType(HeardRow), matching: find.byType(Text)).evaluate()) {
      final w = e.widget as Text;
      expect(const [TextOverflow.ellipsis, TextOverflow.clip, TextOverflow.fade].contains(w.overflow), isFalse, reason: '"${w.data}"');
      if (w.maxLines != null) expect(e.findAncestorWidgetOfExactType<FittedBox>(), isNotNull, reason: '"${w.data}"');
    }
    expect(t.takeException(), isNull);
    await _snap(t, 'live-rows');

    // they come in: on the top within a moment
    p.line('PROBE {"mac":"62:00:00:00:00:01","rssi":-60,"ch":1,"band":"2g","ssid":"Airport Free"}', ts: _now);
    await t.pump(const Duration(milliseconds: 150));
    expect(_macsShown(t).first, '62:00:00:00:00:01');
    await _done(t);
  });

  testWidgets('By name and Any network apart; an empty list says who hears them', (t) async {
    await _phone(t);
    final p = Probes(persist: false);
    await t.pumpWidget(_page(p.live));
    await t.pump();
    expect(find.text('No probe request heard yet'), findsOneWidget);
    expect(find.textContaining('Connect a Recon or an OUI SPY'), findsOneWidget, reason: 'no board on the phone');
    await _snap(t, 'live-empty');

    final now = _now;
    p.line('PROBE {"mac":"DA:11:22:33:44:55","rssi":-70,"ch":149,"band":"5g"}', ts: now - 5);
    p.line('PROBE {"mac":"54:67:E6:7F:C4:68","rssi":-61,"ch":6,"band":"2g","ssid":"HomeNet"}', ts: now - 2);
    await t.pump(const Duration(milliseconds: 150));
    expect(_macsShown(t), ['54:67:E6:7F:C4:68', 'DA:11:22:33:44:55']);
    await t.tap(find.text('BY NAME'));
    await t.pump();
    expect(_macsShown(t), ['54:67:E6:7F:C4:68']);
    await t.tap(find.text('ANY NETWORK').first);
    await t.pump();
    expect(_macsShown(t), ['DA:11:22:33:44:55']);
    await t.tap(find.text('ALL'));
    await t.pump();
    expect(_macsShown(t).length, 2);
    await _done(t);
  });

  testWidgets('scrolled down the rows hold still while new ones wait above; a tap on the tag goes back up to them', (t) async {
    await _phone(t);
    final p = Probes(persist: false);
    final now = _now;
    for (var i = 0; i < 400; i++) {
      p.add('DA:00:00:00:${(i >> 8).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}'.toUpperCase(), i.isEven ? 'net-$i' : '', -50 - i % 40, now - 400 + i, band: ProbeDev.band24, ch: 6);
    }
    await t.pumpWidget(_page(p.live));
    await t.pump(const Duration(milliseconds: 150));
    expect(_macsShown(t).first, 'DA:00:00:00:01:8F', reason: 'the 400th, the newest');

    await t.drag(find.byType(ListView), const Offset(0, -900));
    await t.pumpAndSettle();
    final before = _macsShown(t);
    for (var i = 0; i < 7; i++) {
      p.add('62:00:00:00:00:${i.toRadixString(16).padLeft(2, '0')}'.toUpperCase(), 'fresh-$i', -45, _now, ch: 1);
    }
    await t.pump(const Duration(milliseconds: 150));
    expect(_macsShown(t), before, reason: 'held still under the finger');
    expect(find.textContaining('+7 NEW'), findsOneWidget);
    await _snap(t, 'live-held');

    await t.tap(find.textContaining('+7 NEW'));
    await t.pumpAndSettle();
    expect(find.textContaining('NEW  \u00b7'), findsNothing);
    expect(_macsShown(t).first, '62:00:00:00:00:06', reason: 'back at the top, the newest first');

    // held, then the database cleared (PCAP > Probes' trash): the next ones show as they come
    await t.drag(find.byType(ListView), const Offset(0, -900));
    await t.pumpAndSettle();
    p.clear();
    await t.pump(const Duration(milliseconds: 150));
    expect(find.text('No probe request heard yet'), findsOneWidget);
    for (var i = 0; i < 3; i++) {
      p.add('62:00:00:00:01:${i.toRadixString(16).padLeft(2, '0')}'.toUpperCase(), '', -45, _now, ch: 1);
    }
    await t.pump(const Duration(milliseconds: 150));
    expect(_macsShown(t), ['62:00:00:00:01:02', '62:00:00:00:01:01', '62:00:00:00:01:00']);
    expect(find.textContaining('NEW  \u00b7'), findsNothing);
    await _done(t);
  });

  testWidgets('a hundred thousand rows: only the ones on screen are built, at once', (t) async {
    await _phone(t);
    final p = Probes(persist: false);
    final now = _now;
    for (var i = 0; i < 100000; i++) {
      p.add('DA:00:00:${(i >> 16).toRadixString(16).padLeft(2, '0')}:${(i >> 8 & 255).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}'.toUpperCase(), i % 4 == 0 ? '' : 'net-${i % 900}', -60, now - 100000 + i, ch: 6);
    }
    final sw = Stopwatch()..start();
    await t.pumpWidget(_page(p.live));
    await t.pump();
    sw.stop();
    expect(find.byType(HeardRow).evaluate().length, lessThan(40));
    expect(find.text('100000'), findsNWidgets(2), reason: 'heard, and as many devices');
    expect(sw.elapsedMilliseconds, lessThan(3000));
    await _done(t);
  });

  testWidgets('large text: every MAC and network still whole, nothing runs off', (t) async {
    await _phone(t, w: 360, h: 760);
    final p = Probes(persist: false);
    final now = _now;
    p.line('PROBE {"mac":"DA:11:22:33:44:55","rssi":-100,"ch":165,"band":"5g","ssid":"A very long network name, 32 by"}', ts: now - 3);
    p.line('PROBE {"mac":"F0:18:98:3C:11:A2","rssi":-52,"ch":6,"band":"2g"}', ts: now - 1);
    await t.pumpWidget(_page(p.live, text: 1.6, know: (_) => (alias: 'The phone left on the bus seat', detected: 'Watched: a tracker of some sort')));
    await t.pump();
    expect(t.takeException(), isNull, reason: 'no overflow');
    expect(find.text('DA:11:22:33:44:55'), findsOneWidget);
    // each MAC on one line, whole (shrunk to fit), never broken between its bytes
    for (final mac in ['DA:11:22:33:44:55', 'F0:18:98:3C:11:A2']) {
      final r = t.renderObject<RenderParagraph>(find.text(mac));
      expect(r.getBoxesForSelection(TextSelection(baseOffset: 0, extentOffset: mac.length)).map((b) => b.top).toSet().length, 1, reason: mac);
      expect(r.didExceedMaxLines, isFalse, reason: mac);
    }
    expect(find.text('A very long network name, 32 by'), findsOneWidget);
    await _snap(t, 'live-large-text');
    await _done(t);
  });

  testWidgets('the wardrive settings: Watch probe requests live, with how many were heard, opens the page', (t) async {
    await _phone(t);
    final now = _now;
    Probes.I.live.add(ProbeHeard('54:67:E6:7F:C4:68', 'HomeNet', -61, 6, ProbeDev.band24, now - 2));
    addTearDown(Probes.I.live.clear);
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: Scaffold(
          body: Builder(
            builder: (context) => Center(
              child: TextButton(onPressed: () => wdRecordingSettings(context), child: const Text('gear')),
            ),
          ),
        ),
      ),
    );
    await t.tap(find.text('gear'));
    await t.pumpAndSettle();
    expect(find.text('PROBE REQUESTS'), findsOneWidget);
    expect(find.textContaining('1 heard since the app opened, from 1 device.'), findsOneWidget);
    await t.tap(find.byKey(const ValueKey('wd-probes-live')));
    // the page's frame keeps a light going: pumped a while, not to a standstill
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 200));
    }
    expect(find.byType(ProbesLiveView), findsOneWidget);
    expect(find.text('PROBES LIVE'), findsOneWidget);
    expect(find.text('54:67:E6:7F:C4:68'), findsOneWidget);
    expect(find.text('PROBE REQUESTS'), findsNothing, reason: 'the sheet closed behind it');
    await _done(t);
  });
}
