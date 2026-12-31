// The hunt's Probes (views/foxhunt_view.dart, data/probes.dart ProbeLive.askers): beside
// Detections and Wardrive, every device heard probing since the app opened, each once at its
// newest probe request, newest first, never cut; each row the live page's (its MAC whole,
// RANDOM or its maker, every network it asked for or ANY NETWORK, the signal, the band and
// channel, and when); the search finds a device by a network it asked for or its maker; a tap
// hunts it (FIND IT), where a probe request it sent lately is a signal too. With
// PROBES_PNG_DIR set, each state is saved there as a PNG in the app's own fonts.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/fox_app_hunt.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/foxhunt_view.dart';
import 'package:ouispy_mesh/views/probes_live_view.dart' show HeardRow;
import 'package:ouispy_mesh/views/proximity_view.dart';
import 'package:ouispy_mesh/views/search_view.dart' show searchQuery;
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
  addTearDown(Probes.I.live.clear);
  addTearDown(() => searchQuery.value = '');
}

/// Gone, with every timer run out (the list's, the page's, FIND IT's pulse).
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 3));
}

/// A while: the page draws at most four times a second.
Future<void> _settle(WidgetTester t) async {
  for (var i = 0; i < 3; i++) {
    await t.pump(const Duration(milliseconds: 150));
  }
}

// (the shot is of the whole app: FIND IT is a page over the hunt's)
Widget _page({double text = 1}) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  builder: (context, child) => RepaintBoundary(
    key: _shot,
    child: MediaQuery(data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(text)), child: child!),
  ),
  home: const Scaffold(backgroundColor: C.bg, body: SafeArea(child: FoxhuntView())),
);

double get _now => DateTime.now().millisecondsSinceEpoch / 1000;

/// A made-up MAC, a different one for each [i].
String _mac(int i) => '6A:${[for (var s = 16; s >= 0; s -= 8) ((i >> s) & 0xff).toRadixString(16).padLeft(2, '0').toUpperCase()].join(':')}:5E:01';

/// The rows' MACs top to bottom, as drawn.
List<String> _macsShown(WidgetTester t) => [for (final e in find.byType(HeardRow).evaluate()) (e.widget as HeardRow).h.mac];

/// [f] inside the rows (the choice above them says some of the same words).
Finder _inRows(Finder f) => find.descendant(of: find.byType(HeardRow), matching: f);

/// No row's text ends in an ellipsis, fades or is clipped to a line; the one kept to one line
/// (the MAC) shrinks to fit instead.
void _nothingCut() {
  for (final e in find.descendant(of: find.byType(HeardRow), matching: find.byType(Text)).evaluate()) {
    final w = e.widget as Text;
    expect(const [TextOverflow.ellipsis, TextOverflow.clip, TextOverflow.fade].contains(w.overflow), isFalse, reason: '"${w.data}"');
    if (w.maxLines != null) expect(e.findAncestorWidgetOfExactType<FittedBox>(), isNotNull, reason: '"${w.data}"');
  }
}

/// The four devices of the tests: a laptop that asked for two networks (newest the airport's),
/// a phone on a random address that asked for one, and one that only ever asked for any network.
void _four(double now) {
  final l = Probes.I.live;
  l.add(ProbeHeard('F0:18:98:3C:11:A2', 'Home Network 5G Extended Guest Access', -52, 6, ProbeDev.band24, now - 300));
  l.add(ProbeHeard('DA:11:22:33:44:55', '', -71, 149, ProbeDev.band5, now - 40));
  l.add(ProbeHeard('3A:9C:42:10:BE:07', 'Starbucks WiFi', -88, 11, ProbeDev.band24, now - 2));
  l.add(ProbeHeard('F0:18:98:3C:11:A2', 'Airport Free', -58, 1, ProbeDev.band24, now - 1));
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

  test('each device heard probing once, at its newest, newest first, with every network it asked for; never cut', () {
    final l = ProbeLive();
    l.add(const ProbeHeard('AA:00:00:00:00:01', 'Home', -70, 6, ProbeDev.band24, 100));
    l.add(const ProbeHeard('AA:00:00:00:00:02', '', -60, 1, ProbeDev.band24, 101));
    l.add(const ProbeHeard('AA:00:00:00:00:01', 'Work', -65, 11, ProbeDev.band24, 102));
    l.add(const ProbeHeard('AA:00:00:00:00:01', 'Home', -50, 36, ProbeDev.band5, 103));
    l.add(const ProbeHeard('AA:00:00:00:00:01', '', -55, 1, ProbeDev.band24, 104));
    var a = l.askers();
    expect([for (final x in a) x.mac], ['AA:00:00:00:00:01', 'AA:00:00:00:00:02']);
    expect(a.first.nets, ['Home', 'Work'], reason: 'each network once, the newest ask first');
    expect(a.first.last.rssi, -55, reason: 'its newest probe request');
    expect(a.first.last.ts, 104);
    expect(a.first.count, 4);
    expect(a.last.nets, isEmpty, reason: 'only ever any network');
    expect(l.devices, 2);
    expect(l.networks, 2);

    // heard again: back on top
    l.add(const ProbeHeard('AA:00:00:00:00:02', '', -61, 1, ProbeDev.band24, 105));
    a = l.askers();
    expect([for (final x in a) x.mac], ['AA:00:00:00:00:02', 'AA:00:00:00:00:01']);
    expect(a.first.count, 2);
    expect(l.asker('aa:00:00:00:00:01')?.count, 4, reason: 'looked up whatever the case');
    expect(l.asker('AA:00:00:00:00:09'), isNull);

    final rev = l.rev;
    l.clear();
    expect(l.askers(), isEmpty);
    expect(l.devices, 0);
    expect(l.rev, greaterThan(rev), reason: 'what is worked out from it is worked out again');

    // a crowd: every one kept, each once
    for (var i = 0; i < 20000; i++) {
      l.add(ProbeHeard(_mac(i), i.isEven ? 'Net ${i % 7}' : '', -70, 6, ProbeDev.band24, 200.0 + i));
    }
    for (var i = 0; i < 20000; i += 3) {
      l.add(ProbeHeard(_mac(i), 'Again', -60, 6, ProbeDev.band24, 30000.0 + i));
    }
    a = l.askers();
    expect(a.length, 20000);
    expect(a.map((x) => x.mac).toSet().length, 20000);
    expect(a.first.mac, _mac(19998), reason: 'the last heard again');
    expect(a.first.nets.first, 'Again');
  });

  testWidgets('PROBES beside DETECTIONS and WARDRIVE: its count, each device once at its newest, newest first, the live page\'s rows', (t) async {
    await _phone(t);
    _four(_now);
    await t.pumpWidget(_page());
    await _settle(t);
    expect(find.text('PROBES 3'), findsOneWidget, reason: 'three devices');
    expect(find.text('DETECTIONS 0'), findsOneWidget);
    expect(find.textContaining(RegExp(r'^WARDRIVE \d+$')), findsOneWidget);
    expect(find.byType(HeardRow), findsNothing, reason: 'Detections first, as before');

    await t.tap(find.text('PROBES 3'));
    await _settle(t);
    expect(_macsShown(t), ['F0:18:98:3C:11:A2', '3A:9C:42:10:BE:07', 'DA:11:22:33:44:55'], reason: 'newest first');
    expect(find.byType(FoxhuntView), findsOneWidget);
    // the device: its MAC whole, RANDOM for a random address, its maker or that it is hidden
    for (final mac in ['F0:18:98:3C:11:A2', '3A:9C:42:10:BE:07', 'DA:11:22:33:44:55']) {
      expect(find.text(mac), findsOneWidget);
    }
    expect(_inRows(find.text('RANDOM')), findsNWidgets(2));
    expect(find.text('Random address, maker hidden'), findsNWidgets(2));
    expect(find.textContaining(RegExp('apple', caseSensitive: false)), findsOneWidget);
    // every network it asked for, the newest first; ANY NETWORK for the one that named none
    final laptop = find.ancestor(of: find.text('F0:18:98:3C:11:A2'), matching: find.byType(HeardRow));
    final nets = [
      for (final e in find.descendant(of: laptop, matching: find.byType(Text)).evaluate())
        if (const ['Airport Free', 'Home Network 5G Extended Guest Access'].contains((e.widget as Text).data)) (e.widget as Text).data,
    ];
    expect(nets, ['Airport Free', 'Home Network 5G Extended Guest Access']);
    expect(find.text('Starbucks WiFi'), findsOneWidget);
    expect(_inRows(find.text('ANY NETWORK')), findsOneWidget);
    // its newest probe request's signal, band and channel, and when
    expect(find.text('-58 dBm'), findsOneWidget);
    expect(find.text('-52 dBm'), findsNothing, reason: 'an older one of its own');
    expect(find.text('2.4 GHz  \u00b7  CH 1'), findsOneWidget);
    expect(find.text('5 GHz  \u00b7  CH 149'), findsOneWidget);
    expect(find.textContaining(RegExp(r'^4\ds$')), findsOneWidget, reason: '40 s ago');
    _nothingCut();
    expect(t.takeException(), isNull);
    await _snap(t, 'hunt-probes');

    // a new device comes: on the top within a moment, and counted
    Probes.I.live.add(ProbeHeard('62:00:00:00:00:01', 'Hotel Lobby', -60, 6, ProbeDev.band24, _now));
    await _settle(t);
    expect(_macsShown(t).first, '62:00:00:00:00:01');
    expect(find.text('PROBES 4'), findsOneWidget);
    await _done(t);
  });

  testWidgets('a tap hunts the device: the foxhunt map on its MAC (no board here: the app hunts it), the signal its probe requests while nothing else hears it', (t) async {
    addTearDown(FoxAppHunt.I.reset);
    await _phone(t);
    _four(_now);
    App.I.m.aliases['F0:18:98:3C:11:A2'] = {'alias': 'The red laptop'};
    addTearDown(() => App.I.m.aliases.remove('F0:18:98:3C:11:A2'));
    await t.pumpWidget(_page());
    await _settle(t);
    await t.tap(find.text('PROBES 3'));
    await _settle(t);
    expect(find.text('The red laptop'), findsOneWidget, reason: 'your name for it on its row');

    await t.tap(find.text('3A:9C:42:10:BE:07'));
    for (var i = 0; i < 4; i++) {
      await t.pump(const Duration(milliseconds: 200));
    }
    final map = t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage));
    expect(map.mac, '3A:9C:42:10:BE:07', reason: 'the foxhunt map on it, not FIND IT');
    expect(find.byType(ProximityView), findsNothing);
    expect(find.byKey(const ValueKey('foxMapAppLine')), findsOneWidget, reason: 'no board here: the app hunts it');
    String dbm() => t.widget<Text>(find.byKey(const ValueKey('huntMeterDbm'))).data!;
    expect(dbm(), '-88', reason: 'its newest probe request, 2 s ago');
    await _snap(t, 'hunt-probes-find-it');

    // a newer one: the reading follows it
    Probes.I.live.add(ProbeHeard('3A:9C:42:10:BE:07', 'Starbucks WiFi', -61, 11, ProbeDev.band24, _now));
    for (var i = 0; i < 8; i++) {
      await t.pump(const Duration(milliseconds: 250));
    }
    expect(dbm(), '-61');

    // back, and the named one: the foxhunt map under your name for it
    Navigator.of(t.element(find.byType(FoxHuntMapPage))).pop();
    await _settle(t);
    await t.tap(find.text('F0:18:98:3C:11:A2'));
    for (var i = 0; i < 4; i++) {
      await t.pump(const Duration(milliseconds: 200));
    }
    expect(t.widget<Text>(find.byKey(const ValueKey('huntMeterName'))).data, 'The red laptop');
    await _done(t);
  });

  testWidgets('FIND IT: a probe request over 20 s old is no signal', (t) async {
    await _phone(t);
    Probes.I.live.add(ProbeHeard('3A:9C:42:10:BE:07', 'Starbucks WiFi', -70, 11, ProbeDev.band24, _now - 25));
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const ProximityView(mac: '3A:9C:42:10:BE:07', title: '3A:9C:42:10:BE:07')));
    await _settle(t);
    expect(find.text('--'), findsOneWidget);
    expect(find.text('NOT HEARD FOR 20 S'), findsOneWidget);
    expect(find.text('PROBE REQUESTS'), findsNothing);
    Probes.I.live.add(ProbeHeard('3A:9C:42:10:BE:07', '', -66, 1, ProbeDev.band24, _now));
    await _settle(t);
    expect(find.text('-66'), findsOneWidget);
    expect(find.text('PROBE REQUESTS'), findsOneWidget);
    await _done(t);
  });

  testWidgets('the search finds a device by a network it asked for, its maker or its MAC; the count follows it', (t) async {
    await _phone(t);
    _four(_now);
    await t.pumpWidget(_page());
    await _settle(t);
    await t.tap(find.text('PROBES 3'));
    await _settle(t);

    searchQuery.value = 'starbucks';
    await _settle(t);
    expect(_macsShown(t), ['3A:9C:42:10:BE:07']);
    expect(find.text('PROBES 1'), findsOneWidget);

    searchQuery.value = 'home network'; // an older ask of its own
    await _settle(t);
    expect(_macsShown(t), ['F0:18:98:3C:11:A2']);

    searchQuery.value = 'apple';
    await _settle(t);
    expect(_macsShown(t), ['F0:18:98:3C:11:A2']);

    searchQuery.value = 'da1122';
    await _settle(t);
    expect(_macsShown(t), ['DA:11:22:33:44:55']);

    searchQuery.value = 'nowhere at all';
    await _settle(t);
    expect(find.byType(HeardRow), findsNothing);
    expect(find.text('PROBES 0'), findsOneWidget);
    expect(find.text('No device heard probing matches "nowhere at all".'), findsOneWidget);

    searchQuery.value = '';
    await _settle(t);
    expect(find.text('PROBES 3'), findsOneWidget);
    expect(find.byType(HeardRow), findsNWidgets(3));
    await _done(t);
  });

  testWidgets('none heard yet: the tab says so, and what hears them', (t) async {
    await _phone(t);
    await t.pumpWidget(_page());
    await _settle(t);
    await t.tap(find.text('PROBES 0'));
    await _settle(t);
    expect(find.textContaining('No probe requests heard yet.'), findsOneWidget);
    expect(find.textContaining('Connect a Recon or an OUI SPY'), findsOneWidget);
    await _done(t);
  });

  testWidgets('a crowd: every device listed, only the rows on screen built; held still while scrolled down, the new ones waiting above', (t) async {
    await _phone(t);
    final now = _now;
    for (var i = 0; i < 1500; i++) {
      Probes.I.live.add(ProbeHeard(_mac(i), i.isEven ? 'Net ${i % 11}' : '', -50 - i % 40, 6, ProbeDev.band24, now - 1500 + i));
    }
    final built = Stopwatch()..start();
    await t.pumpWidget(_page());
    await _settle(t);
    await t.tap(find.text('PROBES 1500'));
    await _settle(t);
    built.stop();
    expect(_macsShown(t).first, _mac(1499));
    expect(find.byType(HeardRow).evaluate().length, lessThan(30), reason: 'only what is on screen');
    expect(built.elapsedMilliseconds, lessThan(5000));

    // scrolled down: the rows hold still, the new one waits above
    final list = find.byType(Scrollable).first;
    await t.drag(list, const Offset(0, -80));
    await _settle(t);
    final before = _macsShown(t);
    Probes.I.live.add(ProbeHeard('62:00:00:00:00:02', 'Hotel Lobby', -60, 6, ProbeDev.band24, _now));
    await _settle(t);
    // the same rows in the same order (the tag above them takes a line: the last built may go)
    final after = _macsShown(t);
    expect(after, isNot(contains('62:00:00:00:00:02')), reason: 'the new one waits above');
    expect(after.length, greaterThan(before.length - 3));
    expect(after, before.sublist(0, after.length), reason: 'nothing moves under the finger');
    expect(find.text('+1 NEW  \u00b7  TAP FOR THE TOP'), findsOneWidget);
    await t.tap(find.text('+1 NEW  \u00b7  TAP FOR THE TOP'));
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(_macsShown(t).first, '62:00:00:00:00:02');
    expect(find.text('PROBES 1501'), findsOneWidget);

    // the far end: the first one heard, the list never cut
    final pos = t.state<ScrollableState>(list).position;
    for (var i = 0; i < 40 && !find.text(_mac(0)).evaluate().isNotEmpty; i++) {
      pos.jumpTo(pos.maxScrollExtent);
      await t.pump();
    }
    expect(find.text(_mac(0)), findsOneWidget, reason: 'the oldest, at the bottom');
    await _done(t);
  });

  testWidgets('a narrow phone, large text: the three sources and every MAC and network whole, nothing runs off', (t) async {
    await _phone(t, w: 360, h: 780);
    _four(_now);
    await t.pumpWidget(_page(text: 1.6));
    await _settle(t);
    await t.tap(find.text('PROBES 3'));
    await _settle(t);
    expect(t.takeException(), isNull, reason: 'no overflow');
    for (final label in ['DETECTIONS 0', 'PROBES 3']) {
      expect(find.text(label), findsOneWidget);
    }
    for (final mac in ['F0:18:98:3C:11:A2', '3A:9C:42:10:BE:07']) {
      final f = find.text(mac);
      // (the line to hunt any device probing for a network sits over the rows: scrolled to)
      await t.scrollUntilVisible(f, 120);
      expect(f, findsOneWidget);
      // whole on one line: as tall as one line of it
      final style = (t.widget<Text>(f)).style!;
      expect(t.getSize(f).height, lessThan(style.fontSize! * 1.6 * (style.height ?? 1.2) * 1.5), reason: '$mac on one line');
    }
    _nothingCut();
    await _snap(t, 'hunt-probes-narrow-large-text');
    await _done(t);
  });
}
