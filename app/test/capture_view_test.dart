// PCAP > Packets (views/capture_view.dart) on a phone-sized screen, with a Recon on a fake link:
// a capture running on every radio with a few hundred packets in, stopped with files on the
// card, and nothing yet (no card); then an OUI SPY, whose capture stays in its memory. The files:
// each to download or share, a hold to rename or delete one (cap_files.dart).
// With CAPTURE_PNG_DIR set, each state is saved there as a PNG in the app's own fonts.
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
import 'package:ouispy_mesh/data/capture.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/cap_files.dart';
import 'package:ouispy_mesh/views/capture_view.dart';
import 'package:ouispy_mesh/views/search_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'mcp_fixtures.dart';
import 'ouispy_board_test.dart' show blueTlm;

final _shot = GlobalKey();
final _pngDir = Platform.environment['CAPTURE_PNG_DIR'];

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

/// A Recon on the phone's Bluetooth (a fake link).
Future<FakeLink> _recon() async {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  await s.load();
  App.I = App.forTest(m, s, Dashboard(m, s));
  final link = FakeLink();
  final mesh = LocalMesh(m, link);
  App.I.ble = mesh;
  mesh.c
    ..device = 'recon'
    ..link = Link.up;
  Board.I.attach(mesh);
  Capture.I
    ..clear()
    ..on = false
    ..paused = false
    ..rate = 20
    ..file = ''
    ..fileBytes = 0
    ..noCard = false
    ..ramBytes = 0
    ..ramFull = false
    ..statTs = 0;
  return link;
}

double get _now => DateTime.now().millisecondsSinceEpoch / 1000;

/// What the Recon's capture prints for a busy minute: beacons, probe requests and data on
/// 2.4 GHz, a few 5 GHz networks, a Zigbee mesh, and Bluetooth advertisements; newest last.
List<String> _air({int n = 260, int seed = 3}) {
  final rnd = math.Random(seed);
  String hex(int k) => List.generate(k, (_) => rnd.nextInt(16).toRadixString(16)).join().toUpperCase();
  String mac({bool random = false}) {
    final first = random ? ((rnd.nextInt(64) << 2) | 2) : rnd.nextInt(64) << 2;
    return '${first.toRadixString(16).padLeft(2, '0').toUpperCase()}:${List.generate(5, (_) => hex(2)).join(':')}';
  }

  final aps24 = [for (final s in ['NETGEAR57', 'xfinitywifi', 'WLED-AP', 'HOME-4F2A', 'TP-Link_9C1E', 'DIRECT-7E-HP OfficeJet 3830', '']) (mac(), s, [1, 6, 11][rnd.nextInt(3)])];
  final aps5 = [for (final s in ['eero', 'Orbi53-5G', 'HOME-4F2A-5G', 'Starlink']) (mac(), s, [36, 44, 149, 157][rnd.nextInt(4)])];
  final phones = [for (var i = 0; i < 14; i++) mac(random: true)];
  final ble = [for (final s in ['', '', 'AM-243Z-BT-9742', 'Pixel 9', '', 'LE-Bose QC45', 'Tile', '', 'Govee_H6008_3A1F', '']) (mac(random: rnd.nextBool()), s)];
  final asks = ['', '', '', 'attwifi', 'xfinitywifi', 'Starbucks WiFi', 'HOME-4F2A'];
  final out = <String>[];
  for (var i = 0; i < n; i++) {
    final roll = rnd.nextDouble();
    final m = <String, Object>{};
    if (roll < 0.34) {
      final (b, s, ch) = aps24[rnd.nextInt(aps24.length)];
      m.addAll({'r': 'w2', 'ch': ch, 'rssi': -40 - rnd.nextInt(50), 't': 'beacon', 'da': 'FF:FF:FF:FF:FF:FF', 'sa': b, 'bss': b, if (s.isNotEmpty) 'ssid': s, 'len': 180 + rnd.nextInt(160)});
    } else if (roll < 0.46) {
      final s = asks[rnd.nextInt(asks.length)];
      m.addAll({'r': 'w2', 'ch': 1 + rnd.nextInt(11), 'rssi': -45 - rnd.nextInt(45), 't': 'probe-req', 'da': 'FF:FF:FF:FF:FF:FF', 'sa': phones[rnd.nextInt(phones.length)], 'bss': 'FF:FF:FF:FF:FF:FF', 'ssid': s, 'len': 80 + rnd.nextInt(90)});
    } else if (roll < 0.58) {
      final (b, _, ch) = aps24[rnd.nextInt(aps24.length)];
      final t = ['qos-data', 'qos-data', 'data', 'null', 'ack', 'rts'][rnd.nextInt(6)];
      m.addAll({'r': 'w2', 'ch': ch, 'rssi': -50 - rnd.nextInt(40), 't': t, 'da': phones[rnd.nextInt(phones.length)], if (t != 'ack') 'sa': b, if (t != 'ack' && t != 'rts') 'bss': b, 'len': t == 'ack' ? 10 : t == 'rts' ? 16 : 60 + rnd.nextInt(1400)});
    } else if (roll < 0.70) {
      final (b, s, ch) = aps5[rnd.nextInt(aps5.length)];
      final beacon = rnd.nextDouble() < 0.6;
      m.addAll({'r': 'w5', 'ch': ch, 'rssi': -55 - rnd.nextInt(35), 't': beacon ? 'beacon' : 'qos-data', 'da': beacon ? 'FF:FF:FF:FF:FF:FF' : phones[rnd.nextInt(phones.length)], 'sa': b, 'bss': b, if (beacon) 'ssid': s, 'len': beacon ? 220 + rnd.nextInt(120) : 100 + rnd.nextInt(1300)});
    } else if (roll < 0.78) {
      final t = ['data', 'data', 'ack', 'beacon', 'cmd'][rnd.nextInt(5)];
      m.addAll({'r': 'zb', 'ch': 15, 'rssi': -60 - rnd.nextInt(30), 't': t, 'seq': rnd.nextInt(256), if (t != 'ack') 'pan': '1A62', if (t == 'data' || t == 'cmd') 'da': '0000', if (t != 'ack') 'sa': hex(4), 'len': t == 'ack' ? 5 : 20 + rnd.nextInt(80)});
    } else {
      final (a, s) = ble[rnd.nextInt(ble.length)];
      m.addAll({'r': 'ble', 'ch': [37, 38, 39][rnd.nextInt(3)], 'rssi': -45 - rnd.nextInt(50), 't': 'adv', 'sa': a, if ((int.parse(a.substring(0, 2), radix: 16) & 2) != 0) 'rnd': 1, if (s.isNotEmpty) 'ssid': s, 'len': 20 + rnd.nextInt(19)});
    }
    out.add('PKT ${jsonEncode(m)}');
  }
  return out;
}

void _stat({required bool on, int w2 = 0, int w5 = 0, int zb = 0, int ble = 0, int shown = 0, int drop = 0, int rate = 20, String file = '', int fbytes = 0, bool card = true, int ram = 0, bool ramFull = false}) =>
    Capture.I.line('PKTSTAT ${jsonEncode({'on': on ? 1 : 0, 'w2': w2, 'w5': w5, 'zb': zb, 'ble': ble, 'shown': shown, 'drop': drop, 'rate': rate, 'file': file, 'fbytes': fbytes, 'ram': ram, if (ramFull) 'ramfull': 1, if (!card) 'card': 0})}', ts: _now);

void _files(List<(String, int, bool)> files) {
  for (final (name, size, ring) in files) {
    Board.I.feed('CAPFILE ${jsonEncode({'name': name, 'size': size, if (ring) 'ring': true})}');
  }
  Board.I.feed('OK capfiles ${files.length}');
}

/// The PCAP tab as the app shows it: its Packets | Probes switch and the page under it.
/// [text]: the phone's text size.
Widget _page({double text = 1}) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  builder: (context, child) => MediaQuery(data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(text)), child: child!),
  home: RepaintBoundary(
    key: _shot,
    child: const Scaffold(backgroundColor: C.bg, body: CaptureView()),
  ),
);

/// The rows of packets on the page.
int _rows(WidgetTester t) => find.byWidgetPredicate((w) => w.runtimeType.toString() == '_PktRow').evaluate().length;

Future<void> _phone(WidgetTester t) async {
  t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
  searchQuery.value = '';
  addTearDown(() => searchQuery.value = '');
  if (_pngDir != null) debugDisableShadows = false; // the glows, as on the phone
}

/// The page (scrolled [down] logical pixels first) as a PNG in CAPTURE_PNG_DIR.
Future<void> _snap(WidgetTester t, String name, {double down = 0}) async {
  final dir = _pngDir;
  if (dir == null) return;
  if (down > 0) {
    await t.drag(find.byType(Scrollable).first, Offset(0, -down));
    await t.pump(const Duration(milliseconds: 400));
  }
  await t.pump(const Duration(milliseconds: 400));
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// Gone, with every timer run out.
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 2));
  debugDisableShadows = true;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);

  testWidgets('a capture running: the readouts, the controls, the packets newest first, the files', (t) async {
    await _phone(t);
    await _recon();
    for (final l in _air()) {
      Capture.I.line(l, ts: _now);
    }
    _stat(on: true, w2: 412, w5: 96, zb: 18, ble: 233, shown: 20, drop: 739, file: 'cap-0004.pcapng', fbytes: 3 << 20);
    _files([('ring:cap', 248 << 10, true), ('cap-0004.pcapng', 3 << 20, false), ('cap-0003.pcapng', 18 << 20, false), ('cap-0002.pcapng', 742 << 10, false)]);
    await t.pumpWidget(_page());
    await t.pump(const Duration(milliseconds: 400));
    expect(find.byType(CaptureView), findsOneWidget);
    // the controls, each once: running, so STOP in place of CAPTURE
    // (BLE is also a readout's and the rows' radio, PROBES the switch's: those cells by their
    // second line)
    for (final l in ['STOP', 'PAUSE LIST', 'CLEAR LIST', '2.4 GHZ', '5 GHZ', 'ZIGBEE', 'ONLY', 'TO PHONE', '10/S', '20/S', '50/S', '100/S']) {
      expect(find.text(l), findsOneWidget, reason: l);
    }
    expect(find.text('PROBES'), findsNWidgets(2));
    expect(find.text('CAPTURE'), findsNothing);
    // the line under them: the air's packets a second, and where they are kept
    expect(find.textContaining('IN THE AIR', findRichText: true), findsOneWidget);
    expect(find.textContaining('EVERY ONE KEPT ON THE CARD', findRichText: true), findsOneWidget);
    // whole addresses: a broadcast said as one, never cut
    expect(find.textContaining('BROADCAST', findRichText: true), findsWidgets);
    expect(find.textContaining('…', findRichText: true), findsNothing);
    await _snap(t, 'live');
    await _snap(t, 'live-list', down: 520);
    await _snap(t, 'live-files', down: 20000);
    await _done(t);
  });

  testWidgets('each control: the radios and probes filter the list, the rate and the capture go to the Recon, pause and clear', (t) async {
    await _phone(t);
    final link = await _recon();
    final air = _air(n: 120, seed: 5);
    for (final l in air) {
      Capture.I.line(l, ts: _now);
    }
    _stat(on: true, w2: 40, w5: 10, zb: 3, ble: 20, shown: 20, drop: 53, file: 'cap-0001.pcapng', fbytes: 1 << 20);
    await t.pumpWidget(_page());
    await t.pump(const Duration(milliseconds: 400));
    final all = Capture.I.pkts.length;
    expect(all, 120);
    final ble = Capture.I.pkts.where((p) => p.radio == 'ble').length;
    final probes = Capture.I.pkts.where((p) => p.type == 'probe-req').length;
    expect(ble, greaterThan(0));
    expect(probes, greaterThan(0));
    String head() => (t.widget<Text>(find.descendant(of: find.byType(SectionHead).first, matching: find.byType(Text)).last).data ?? '');
    expect(head(), '$all');

    // every radio but Bluetooth off: the list is Bluetooth's alone
    for (final r in ['2.4 GHZ', '5 GHZ', 'ZIGBEE']) {
      await t.tap(find.text(r));
    }
    await t.pump(const Duration(milliseconds: 300));
    expect(head(), '$ble');
    // and back on, then probe requests alone
    for (final r in ['2.4 GHZ', '5 GHZ', 'ZIGBEE']) {
      await t.tap(find.text(r));
    }
    await t.tap(find.text('ONLY'));
    await t.pump(const Duration(milliseconds: 300));
    expect(head(), '$probes');
    await t.tap(find.text('ONLY'));
    await t.pump(const Duration(milliseconds: 300));
    expect(head(), '$all');

    // the rate goes to the Recon
    link.sent.clear();
    await t.tap(find.text('50/S'));
    await t.pump(const Duration(milliseconds: 100));
    expect(link.sent.where((l) => l.contains('cap rate 50')), isNotEmpty, reason: '${link.sent}');

    // pause: the list holds (and says so), new packets only counted; resume takes them again
    await t.tap(find.text('PAUSE LIST'));
    await t.pump(const Duration(milliseconds: 300));
    expect(Capture.I.paused, isTrue);
    expect(find.text('RESUME LIST'), findsOneWidget);
    expect(head(), 'PAUSED  ·  $all');
    Capture.I.line(air.first, ts: _now);
    await t.pump(const Duration(milliseconds: 300));
    expect(Capture.I.pkts.length, all);
    await t.tap(find.text('RESUME LIST'));
    await t.pump(const Duration(milliseconds: 300));
    expect(Capture.I.paused, isFalse);

    // clear empties the phone's list
    await t.tap(find.text('CLEAR LIST'));
    await t.pump(const Duration(milliseconds: 300));
    expect(Capture.I.pkts, isEmpty);
    expect(_rows(t), 0);

    // stop: cap off to the Recon
    link.sent.clear();
    await t.tap(find.text('STOP'));
    await t.pump(const Duration(milliseconds: 100));
    expect(link.sent.where((l) => l.contains('cap off')), isNotEmpty, reason: '${link.sent}');
    await _done(t);
  });

  testWidgets('a large text size: everything fits, nothing cut', (t) async {
    await _phone(t);
    await _recon();
    for (final l in _air(n: 60, seed: 11)) {
      Capture.I.line(l, ts: _now);
    }
    _stat(on: true, w2: 1412, w5: 396, zb: 18, ble: 2233, shown: 100, drop: 3959, rate: 100, file: 'cap-0012.pcapng', fbytes: 123 << 20);
    _files([('ring:cap', 1 << 20, true), ('cap-0012.pcapng', 123 << 20, false)]);
    await t.pumpWidget(_page(text: 1.3));
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('STOP'), findsOneWidget);
    await _snap(t, 'large-text');
    await _snap(t, 'large-text-files', down: 20000);
    await _done(t);
  });

  testWidgets('stopped: files on the card, the last packets kept', (t) async {
    await _phone(t);
    await _recon();
    for (final l in _air(n: 40, seed: 9)) {
      Capture.I.line(l, ts: _now);
    }
    _stat(on: false, rate: 50);
    _files([('ring:cap', 248 << 10, true), ('cap-0004.pcapng', 3 << 20, false), ('cap-0003.pcapng', 18 << 20, false)]);
    await t.pumpWidget(_page());
    await t.pump(const Duration(milliseconds: 400));
    await _snap(t, 'stopped');
    await _done(t);
  });

  testWidgets('nothing yet, no card', (t) async {
    await _phone(t);
    await _recon();
    _stat(on: false, card: false);
    _files(const []);
    await t.pumpWidget(_page());
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('NO CARD'), findsOneWidget, reason: 'a Recon: a card keeps every packet');
    await _snap(t, 'empty');
    await _done(t);
  });

  testWidgets('an OUI SPY (no card slot): Kept is the capture in its memory, FULL once it keeps no more', (t) async {
    await _phone(t);
    await _recon();
    addTearDown(() {
      Board.I.detach();
      Board.I.reset();
    });
    Board.I.feed(blueTlm);
    await t.pump();
    expect(Board.I.ouiSpy, isTrue);
    for (final l in _air(n: 40, seed: 5)) {
      Capture.I.line(l, ts: _now);
    }
    _stat(on: true, w2: 60, ble: 30, shown: 20, drop: 70, card: false, ram: 1572864);
    await t.pumpWidget(_page());
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('1.5 MB'), findsOneWidget);
    expect(find.text('NO CARD'), findsNothing);
    _stat(on: true, w2: 60, ble: 30, shown: 20, drop: 70, card: false, ram: 4193792, ramFull: true);
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('FULL'), findsOneWidget);
    await _snap(t, 'ouispy-full');
    await _done(t);
  });

  testWidgets('files: Download and Share on each, a hold renames or deletes one, the copy in memory and the file being written wait', (t) async {
    await _phone(t);
    final link = await _recon();
    final tmp = Directory.systemTemp.createTempSync('cap-files');
    final (b0, d0, s0, h0) = (capBytes, capDir, capSave, capShare);
    addTearDown(() {
      capBytes = b0;
      capDir = d0;
      capSave = s0;
      capShare = h0;
      tmp.deleteSync(recursive: true);
    });
    final saved = <String>[], shared = <String>[];
    capBytes = (b, f) async => Uint8List.fromList([10, 13, 13, 10]);
    capDir = () async => tmp;
    capSave = (path, name) async {
      saved.add(name);
      return '/storage/emulated/0/Download/OUI-SPY Recon/Captures/$name';
    };
    capShare = (path, name) async => shared.add(name);
    // the file written on the real disk, a step at a time, each step's answer let in
    Future<void> settle() async {
      // (longer while the app says it is at it: a busy computer's disk takes its time)
      for (var i = 0; i < 12 || (capBusy.value != null && i < 400); i++) {
        await t.runAsync(() => Future.delayed(const Duration(milliseconds: 25)));
        await t.pump(const Duration(milliseconds: 50));
      }
      await t.pump(const Duration(milliseconds: 500));
    }

    _stat(on: false);
    _files([('ring:cap', 248 << 10, true), ('cap-0004.pcapng', 3 << 20, false), ('cap-0003.pcapng', 18 << 20, false)]);
    await t.pumpWidget(_page());
    await t.pump(const Duration(milliseconds: 400));
    await t.scrollUntilVisible(find.text('cap-0003.pcapng'), 300, scrollable: find.byType(Scrollable).first);
    await t.pump(const Duration(milliseconds: 400));

    // Download saves it to Downloads (the copy the app made gone), Share hands it on
    await t.tap(find.byKey(const ValueKey('cap-download-cap-0003.pcapng')));
    await settle();
    expect(saved, ['cap-0003.pcapng']);
    expect(tmp.listSync(), isEmpty, reason: 'the copy in Downloads is the one kept');
    await t.tap(find.byKey(const ValueKey('cap-share-cap-0003.pcapng')));
    await settle();
    expect(shared, ['cap-0003.pcapng']);

    // a hold: Rename, then the name is the one listed, saved and shared; the card's under it
    await t.longPress(find.text('cap-0003.pcapng'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    expect(find.text("Off ${Board.I.who}'s card for good."), findsOneWidget);
    await t.tap(find.byKey(const ValueKey('cap-rename')));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    expect(find.widgetWithText(TextField, 'cap-0003'), findsOneWidget, reason: "the card's name to start from");
    await t.enterText(find.byType(TextField), 'downtown/walk: 2');
    await t.tap(find.byType(TextButton).last);
    await settle();
    expect(find.text('downtown-walk- 2'), findsOneWidget, reason: 'no slash or colon in a file name');
    expect(find.text('cap-0003.pcapng  ·  18.0 MB'), findsOneWidget);
    expect(App.I.s.capNames, {'cap-0003.pcapng|${18 << 20}': 'downtown-walk- 2'});
    await _snap(t, 'files-named');
    await t.tap(find.byKey(const ValueKey('cap-download-cap-0003.pcapng')));
    await settle();
    expect(saved.last, 'downtown-walk- 2.pcapng');

    // a new capture that takes a deleted one's number is not the file that was named
    _files([('ring:cap', 248 << 10, true), ('cap-0004.pcapng', 3 << 20, false), ('cap-0003.pcapng', 51200, false)]);
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('downtown-walk- 2'), findsNothing);
    expect(find.text('cap-0003.pcapng'), findsOneWidget);

    // a hold: Delete takes it off the card (the sheet is the one step), its name with it
    _files([('ring:cap', 248 << 10, true), ('cap-0004.pcapng', 3 << 20, false), ('cap-0003.pcapng', 18 << 20, false)]);
    await t.pump(const Duration(milliseconds: 400));
    await t.longPress(find.text('downtown-walk- 2'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    link.sent.clear();
    await t.tap(find.byKey(const ValueKey('cap-delete')));
    await settle();
    expect(link.sent, containsAllInOrder(['capdel cap-0003.pcapng', 'capfiles']));
    expect(App.I.s.capNames, isEmpty);

    // the copy in memory: no name of its own, nothing to delete; greyed out, saying so
    await t.longPress(find.text(captureMemoryName()));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    for (final k in ['cap-rename', 'cap-delete']) {
      expect(t.widget<ListTile>(find.byKey(ValueKey(k))).enabled, isFalse, reason: k);
    }
    expect(find.textContaining('it has no name of its own'), findsNWidgets(2));
    await t.tapAt(const Offset(200, 40)); // the sheet away
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));

    // the file being written: its buttons wait for the stop
    _stat(on: true, w2: 10, shown: 10, file: 'cap-0004.pcapng', fbytes: 3 << 20);
    await t.pump(const Duration(milliseconds: 400));
    for (final k in ['cap-download-cap-0004.pcapng', 'cap-share-cap-0004.pcapng']) {
      expect(t.widget<IconButton>(find.byKey(ValueKey(k))).onPressed, isNull, reason: k);
    }
    expect(find.text('3.0 MB  \u00b7  RECORDING'), findsOneWidget);
    await _done(t);
  });

  // Delete all, from any file's hold: one `capdel *` to the board, then the names given its files
  // here and this phone's own copies; what was saved to Downloads, a copy's look-alike and the
  // capture being written stay.
  group('Delete all', () {
    late Directory tmp, copies, old;
    setUp(() {
      tmp = Directory.systemTemp.createTempSync('cap-delall');
      copies = Directory('${tmp.path}/captures')..createSync();
      old = Directory('${tmp.path}/documents')..createSync();
      final (d0, o0) = (capDir, capOldDirs);
      capDir = () async => copies;
      capOldDirs = () async => [old, Directory('${tmp.path}/not-there')];
      addTearDown(() {
        capDir = d0;
        capOldDirs = o0;
        capBusy.value = null;
        tmp.deleteSync(recursive: true);
      });
    });
    Future<void> settle(WidgetTester t) async {
      // (longer while the app says it is at it: a busy computer's disk takes its time)
      for (var i = 0; i < 12 || (capBusy.value != null && i < 400); i++) {
        await t.runAsync(() => Future.delayed(const Duration(milliseconds: 25)));
        await t.pump(const Duration(milliseconds: 50));
      }
      await t.pump(const Duration(milliseconds: 500));
    }

    Future<void> hold(WidgetTester t, String text) async {
      await t.scrollUntilVisible(find.text(text), 300, scrollable: find.byType(Scrollable).first);
      await t.pump(const Duration(milliseconds: 300));
      await t.longPress(find.text(text));
      await t.pump();
      await t.pump(const Duration(milliseconds: 500));
    }

    String sub(WidgetTester t) => (t.widget<ListTile>(find.byKey(const ValueKey('cap-delete-all'))).subtitle as Text).data ?? '';

    testWidgets('a Recon: every file on its card and its memory in one command, the names and copies here with them', (t) async {
      await _phone(t);
      final link = await _recon();
      _stat(on: false, ram: 248 << 10);
      _files([('ring:cap', 248 << 10, true), ('cap-0004.pcapng', 3 << 20, false), ('cap-0003.pcapng', 18 << 20, false), ('pcap-0001.pcap', 9000, false)]);
      App.I.s.capNames['cap-0003.pcapng|${18 << 20}'] = 'downtown';
      App.I.s.capNames['cap-0009.pcapng|100'] = 'another board';
      for (final n in ['downtown.pcapng', 'cap-0004.pcapng', 'notes']) {
        File('${copies.path}/$n').writeAsStringSync('x');
      }
      for (final n in ['cap-0002.pcapng', 'ouispy-capture-20261128-101010.PCAPNG', 'notes.txt', 'wardrive.csv']) {
        File('${old.path}/$n').writeAsStringSync('x');
      }
      await t.pumpWidget(_page());
      await t.pump(const Duration(milliseconds: 400));

      await hold(t, 'downtown');
      expect(find.text('Delete all'), findsOneWidget);
      expect(t.widget<ListTile>(find.byKey(const ValueKey('cap-delete-all'))).enabled, isTrue);
      expect(
        sub(t),
        'Every capture off ${Board.I.who} for good: all 3 capture files on its card, from every mode, and what its memory keeps. '
        "This phone's copies go too; what you saved to Downloads stays.",
      );
      await _snap(t, 'delete-all-sheet');
      link.sent.clear();
      await t.tap(find.byKey(const ValueKey('cap-delete-all')));
      await t.pump();
      await t.pump(const Duration(milliseconds: 100));
      expect(link.sent, ['capdel *'], reason: 'one command, nothing a file');
      // while it runs, every row's buttons wait
      for (final k in ['cap-download-cap-0004.pcapng', 'cap-share-cap-0004.pcapng']) {
        expect(t.widget<IconButton>(find.byKey(ValueKey(k))).onPressed, isNull, reason: k);
      }
      expect(capBusy.value, '*');
      Board.I.feed('CAPDEL {"deleted":2,"left":2}');
      await t.pump(const Duration(milliseconds: 100));
      Board.I.feed('CAPDEL {"deleted":4,"left":0,"failed":0,"kept":[],"done":true}');
      Board.I.feed('OK capdel * 4 deleted');
      await settle(t);
      expect(link.sent, ['capdel *', 'capfiles']);
      expect(App.I.m.toastedLately('Deleted 4 captures'), isTrue);
      expect(App.I.s.capNames, {'cap-0009.pcapng|100': 'another board'}, reason: "a file this board did not list keeps its name");
      expect(copies.listSync(), isEmpty, reason: 'every copy this app made to hand on');
      expect(old.listSync().map((e) => e.uri.pathSegments.last).toSet(), {'notes.txt', 'wardrive.csv'}, reason: 'only captures go from the old folders');
      expect(capBusy.value, isNull);
      _files(const []);
      await t.pump(const Duration(milliseconds: 400));
      expect(find.text('No capture files yet.'), findsOneWidget);
      await _done(t);
    });

    testWidgets('a capture running: its file and copy stay, and the sheet and the toast say so', (t) async {
      await _phone(t);
      await _recon();
      _stat(on: true, w2: 10, shown: 10, file: 'cap-0005.pcapng', fbytes: 2 << 20, ram: 1 << 20);
      _files([('ring:cap', 1 << 20, true), ('cap-0005.pcapng', 2 << 20, false), ('cap-0004.pcapng', 3 << 20, false)]);
      await t.pumpWidget(_page());
      await t.pump(const Duration(milliseconds: 400));
      await hold(t, 'cap-0004.pcapng');
      expect(sub(t), endsWith('The capture being written stays.'));
      await t.tap(find.byKey(const ValueKey('cap-delete-all')));
      await t.pump(const Duration(milliseconds: 100));
      Board.I.feed('CAPDEL {"deleted":1,"left":0,"failed":0,"kept":[{"name":"ring:cap","why":"recording"},{"name":"cap-0005.pcapng","why":"being written"}],"done":true}');
      await settle(t);
      expect(App.I.m.toastedLately('Deleted 1 capture; the capture being written stays'), isTrue);
      expect((Capture.I.file, Capture.I.ramBytes), ('cap-0005.pcapng', 1 << 20), reason: 'the running capture is still kept');
      await _done(t);
    });

    testWidgets('an OUI SPY: Delete all takes the capture in its memory, which Delete alone cannot', (t) async {
      await _phone(t);
      final link = await _recon();
      addTearDown(() {
        Board.I.detach();
        Board.I.reset();
      });
      Board.I.feed(blueTlm);
      await t.pump();
      expect(Board.I.ouiSpy, isTrue);
      _stat(on: false, card: false, ram: 1572864);
      _files([('ring:cap', 1572864, true)]);
      await t.pumpWidget(_page());
      await t.pump(const Duration(milliseconds: 400));
      expect(find.text('1.5 MB'), findsWidgets);
      await hold(t, captureMemoryName());
      expect(t.widget<ListTile>(find.byKey(const ValueKey('cap-delete'))).enabled, isFalse);
      expect(find.textContaining('or with Delete all'), findsNWidgets(2));
      expect(t.widget<ListTile>(find.byKey(const ValueKey('cap-delete-all'))).enabled, isTrue);
      expect(sub(t), "Every capture off the OUI SPY for good: what its memory keeps. This phone's copies go too; what you saved to Downloads stays.");
      link.sent.clear();
      await t.tap(find.byKey(const ValueKey('cap-delete-all')));
      await t.pump(const Duration(milliseconds: 100));
      expect(link.sent, ['capdel *']);
      Board.I.feed('CAPDEL {"deleted":1,"left":0,"failed":0,"kept":[],"done":true}');
      await settle(t);
      expect(App.I.m.toastedLately('Deleted 1 capture'), isTrue);
      expect((Capture.I.ramBytes, Capture.I.ramFull), (0, false), reason: 'Kept forgets the copy that went');
      _files(const []);
      await t.pump(const Duration(milliseconds: 400));
      expect(find.text('1.5 MB'), findsNothing);
      await _done(t);
    });

    testWidgets('firmware from before it: nothing deleted, here or there, and the toast says to update', (t) async {
      await _phone(t);
      final link = await _recon();
      _stat(on: false);
      _files([('cap-0003.pcapng', 18 << 20, false)]);
      App.I.s.capNames['cap-0003.pcapng|${18 << 20}'] = 'downtown';
      File('${copies.path}/downtown.pcapng').writeAsStringSync('x');
      await t.pumpWidget(_page());
      await t.pump(const Duration(milliseconds: 400));
      await hold(t, 'downtown');
      link.sent.clear();
      await t.tap(find.byKey(const ValueKey('cap-delete-all')));
      await t.pump(const Duration(milliseconds: 100));
      Board.I.feed('ERR usage: capdel <name>');
      await settle(t);
      expect(App.I.m.toastedLately("${Board.I.whoCap}'s firmware has no Delete all yet: update it (Fleet > Firmware)"), isTrue);
      expect(App.I.s.capNames, {'cap-0003.pcapng|${18 << 20}': 'downtown'});
      expect(copies.listSync(), hasLength(1));
      expect(link.sent.where((l) => l.startsWith('capdel ')), ['capdel *'], reason: 'no file by file after it');
      await _done(t);
    });

    testWidgets('a download running: Delete all waits for it, greyed and saying why', (t) async {
      await _phone(t);
      await _recon();
      _stat(on: false);
      _files([('cap-0003.pcapng', 18 << 20, false), ('cap-0002.pcapng', 1 << 20, false)]);
      await t.pumpWidget(_page());
      await t.pump(const Duration(milliseconds: 400));
      capBusy.value = 'cap-0002.pcapng';
      await t.pump(const Duration(milliseconds: 100));
      await hold(t, 'cap-0003.pcapng');
      expect(t.widget<ListTile>(find.byKey(const ValueKey('cap-delete-all'))).enabled, isFalse);
      expect(sub(t), 'A download is running: wait for it to finish.');
      capBusy.value = null;
      await t.tapAt(const Offset(200, 40)); // the sheet away
      await t.pump();
      await t.pump(const Duration(milliseconds: 500));
      await _done(t);
    });
  });
}
