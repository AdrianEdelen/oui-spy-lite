// A probe hunt (data/fox_probe.dart, views/probe_hunt.dart): Foxhunter hunting the device that
// asks for a Wi-Fi network by name, whatever MAC it asks from. The start command (plain, as hex
// for a name a console line cannot carry, the 32-byte limit), Foxhunter's state line with its
// probe, pmac and pago, the FOXPROBE lines (the MACs heard asking: the newest first, a few, never
// cut; the meter's readings), the meter holding its last reading between bursts with its age (Buzz
// beating only on a fresh one), a board's refusal greying the actions (never hiding them), HUNT on
// a live probe row starting the hunt and opening FIND IT on it, and the foxhunt tabs' picks (a
// network heard asked for, one typed by hand), and a device named, or named again, from wherever
// the hunt shows it (as its page names it). Made-up network names, names and places throughout.
import 'dart:async';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fox_hunt.dart';
import 'package:ouispy_mesh/data/fox_meter.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/tri.dart' show triModel;
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/board_view.dart' show BoardBody;
import 'package:ouispy_mesh/views/common.dart' show RenamePencil;
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/fox_strip.dart';
import 'package:ouispy_mesh/views/foxhunt_view.dart';
import 'package:ouispy_mesh/views/hunt_stop.dart';
import 'package:ouispy_mesh/views/probe_hunt.dart';
import 'package:ouispy_mesh/views/probes_live_view.dart';
import 'package:ouispy_mesh/views/proximity_view.dart';
import 'package:ouispy_mesh/views/recon_ctl_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'recon_ctl_test.dart' show FakeBackend, pump;

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

/// A link that goes nowhere (the device page's phone-side mesh).
class _Link implements LineLink {
  final _l = StreamController<String>.broadcast();
  final _s = StreamController<bool>.broadcast();
  @override
  String get name => 'fake';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async {}
}

const _net = 'Joe Home Net', _mac1 = 'DA:11:22:33:44:55', _mac2 = '6E:0B:7C:21:9A:03';

/// Foxhunter's state line: hunting the device asking for [probe] ('' none), its last probe from
/// [pmac] [pago] ms before; or a MAC [target].
String _fox({String probe = '', String pmac = '', int pago = -1, String target = '', int rssi = 0, int ago = 0, bool tracking = false}) =>
    'FOX {"target":"$target","rssi":$rssi,"ago":$ago,"tracking":$tracking,"buzzer":true,"led":true,"sweep":"continuous","probe":"$probe","pmac":"$pmac","pago":$pago}';

String _probe(String mac, int rssi, {String ssid = _net, int ch = 6}) => 'FOXPROBE {"ssid":"$ssid","mac":"$mac","rssi":$rssi,"ch":$ch}';

// an OUI SPY on the Blue firmware, and a Recon: their TLM and their build stamps
const _spyTlm = 'TLM {"v":1,"id":"C0FFEE","role":"solo","mode":"scan","mesh":0,"ch":6,"kind":"ouispyblue","app":"foxhunter","nodes":[]}';
const _spyRst = 'RST {"node":"C0FFEE","fw":"Nov29 06:09:35U","role":"solo","ch":6}';
const _reconTlm = 'TLM {"v":1,"id":"49709C","role":"home","mode":"scan","mesh":1,"ch":6,"kind":"reconblue","app":"foxhunter","mstate":"on","nodes":[]}';
const _reconRst = 'RST {"node":"49709C","fw":"Nov29 06:09:12R","role":"home","ch":6}';

double get _wall => DateTime.now().millisecondsSinceEpoch / 1000;

/// The app as the tests draw it (its settings, its toasts, no tiles), on a phone's screen.
Model _app(WidgetTester t) {
  final m = Model();
  final st = Settings();
  App.I = App.forTest(m, st, Dashboard(m, st));
  final tmp = Directory.systemTemp.createTempSync('probehunt');
  addTearDown(() => tmp.deleteSync(recursive: true));
  PathProviderPlatform.instance = _Paths(tmp);
  final onError = FlutterError.onError;
  FlutterError.onError = (d) {
    if (d.library == 'image resource service') return; // no tiles in a test
    onError?.call(d);
  };
  addTearDown(() => FlutterError.onError = onError);
  t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
  return m;
}

Widget _page(Widget body) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  home: Scaffold(backgroundColor: C.bg, body: SafeArea(child: body)),
);

/// A route, a sheet or a dialog in or out: its animation run through, frame by frame (FIND IT's
/// timers never let it settle by itself).
Future<void> _frames(WidgetTester t, [int n = 10]) async {
  for (var i = 0; i < n; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

/// Gone, with every timer run out (FIND IT's poll and pulse, the lists' ticks, the store's save
/// of a name given).
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 6));
}

String _macN(int i) => 'DA:00:00:00:00:${i.toRadixString(16).padLeft(2, '0').toUpperCase()}';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  setUpAll(Lookup.I.load);

  group('the start command', () {
    test('a plain name goes as it is: spaces inside, capitals and marks kept', () {
      expect(ReconCmd.foxTargetProbe('HomeNet'), 'fox target probe HomeNet');
      expect(ReconCmd.foxTargetProbe(_net), 'fox target probe Joe Home Net');
      expect(ReconCmd.foxTargetProbe('lab-NET_2 "B" \\ x'), 'fox target probe lab-NET_2 "B" \\ x');
      expect(ReconCmd.foxTargetProbe('A' * 32), 'fox target probe ${'A' * 32}', reason: '32 bytes: the most a network name has');
      expect(probePlain('Joe Home Net'), isTrue);
    });

    test('a name a console line cannot carry goes as the hex of its UTF-8 bytes', () {
      expect(ReconCmd.foxTargetProbe('Caf\u00e9 Wi-Fi'), 'fox target probehex 436166C3A92057692D4669', reason: 'a letter outside ASCII');
      expect(ReconCmd.foxTargetProbe(' Home'), 'fox target probehex 20486F6D65', reason: 'a space at the start');
      expect(ReconCmd.foxTargetProbe('Home '), 'fox target probehex 486F6D6520', reason: 'a space at the end');
      expect(ReconCmd.foxTargetProbe('Lab\tNet'), 'fox target probehex 4C6162094E6574', reason: 'a control byte');
      for (final n in ['Caf\u00e9', ' Home', 'Home ', 'Lab\tNet', 'a\u0000b']) {
        expect(probePlain(n), isFalse, reason: n);
      }
      expect(probeHex('\u00e9'), 'C3A9');
    });

    test('the 32-byte limit counts bytes, not letters; an empty name is no line', () {
      expect(ReconCmd.foxTargetProbe('A' * 33), isNull);
      expect(ReconCmd.foxTargetProbe(''), isNull);
      final euros = '${'\u20ac' * 10}ab'; // three bytes a euro sign: 32
      expect(probeBytes(euros), 32);
      expect(ReconCmd.foxTargetProbe(euros), 'fox target probehex ${'E282AC' * 10}6162');
      expect(ReconCmd.foxTargetProbe('\u20ac' * 11), isNull, reason: '33 bytes in 11 letters');
      expect((probeNameOk(euros), probeNameOk('\u20ac' * 11), probeNameOk('')), (true, false, false));
    });

    test('the board is sent it, plain or as hex; a name it cannot take sends nothing', () async {
      final b = Board(clock: () => 1000);
      final fake = FakeBackend();
      b.attach(fake);
      expect(await b.foxSetProbe(_net), isTrue);
      expect(b.ctl.probeAsked, _net);
      expect(await b.foxSetProbe('Caf\u00e9'), isTrue);
      expect(await b.foxSetProbe('A' * 33), isFalse);
      expect(await b.foxSetProbe(''), isFalse);
      expect(await b.foxHuntProbe('A' * 33), isFalse);
      expect([for (final l in fake.sent) if (l.startsWith('fox target')) l], ['fox target probe Joe Home Net', 'fox target probehex 436166C3A9']);
      expect(b.ctl.probeAsked, 'Caf\u00e9');
      b.detach();
    });

    test('picked while another mode runs: Foxhunter first, the network once it is up (as a device\'s hunt)', () async {
      final b = Board();
      final fake = FakeBackend();
      b.attach(fake);
      fake.feed('DET {"filters":0,"devices":0,"live":0,"prev":false,"prev_bytes":0,"presets":{}}');
      await pump();
      expect(b.modeId, 'detector');
      await b.foxHuntProbe(_net);
      expect(fake.sent.last, 'blue foxhunter');
      expect(b.ctl.foxPendingProbe, _net);
      fake.feed(_fox());
      await pump();
      expect(b.modeId, 'foxhunter');
      await Future<void>.delayed(const Duration(milliseconds: 900));
      expect(fake.sent.last, 'fox target probe Joe Home Net');
      expect(b.ctl.foxPendingProbe, isEmpty);
      // a device's hunt picked next drops a probe pick still waiting
      b.ctl.foxPendingProbe = 'Other Net';
      await b.foxHunt('aa:bb:cc:dd:ee:ff');
      expect(b.ctl.foxPendingProbe, isEmpty);
      b.detach();
    });
  });

  group('Foxhunter\'s state line: probe, pmac and pago', () {
    test('a probe hunt\'s network, exactly as printed, its last probe\'s MAC whole and its age', () {
      final b = Board(clock: () => 1000);
      b.feed(_fox(probe: _net, pmac: 'da:11:22:33:44:55', pago: 2500), ts: 1000);
      final c = b.ctl;
      expect(b.modeId, 'foxhunter');
      expect((c.foxTarget, c.foxProbe, c.foxPmac, c.foxPagoMs), ('', _net, _mac1, 2500));
      expect(c.foxProbeName, _net);
      final p = c.probeHunt;
      expect(p.ssid, _net);
      expect(p.macs.single.mac, _mac1, reason: 'its MAC on the list (its FOXPROBE line not had)');
      expect(p.macs.single.rssi, isNull, reason: 'the state line names it, with no reading');
      expect(p.macs.single.ts, closeTo(997.5, 1e-9));
      expect(p.reads, isEmpty);
      // a hunt like any other: its key the network, its walk a Wi-Fi one
      final h = FoxHunt(board: b, clock: () => 1000, where: (_) => null);
      expect((h.target, h.probe, h.huntKey, h.source, h.running), ('', _net, 'probe:Joe Home Net', 'probe', true));
      expect(h.scene.probe, _net);
      expect(h.model.p0, triModel.p0Wifi, reason: 'probe requests are Wi-Fi');
      expect(h.holdS, foxProbeHoldS);
    });

    test('case kept; no probe from older firmware, a MAC target, or "pago" -1', () {
      final b = Board(clock: () => 1000);
      b.feed(_fox(probe: 'joe HOME net', pmac: _mac1, pago: -1), ts: 1000);
      expect(b.ctl.foxProbe, 'joe HOME net');
      expect(probeSame(b.ctl.foxProbe, _net), isFalse, reason: 'case-sensitive, as the board matches it');
      expect(b.ctl.probeHunt.macs, isEmpty, reason: 'never heard: no MAC yet');
      b.feed('FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":true,"led":true}', ts: 1001);
      expect((b.ctl.foxProbe, b.ctl.foxPmac, b.ctl.foxPagoMs), ('', '', -1), reason: 'firmware from before probe hunts');
      b.feed(_fox(target: 'aa:bb:cc:dd:ee:ff', probe: _net, pmac: _mac1, pago: 10), ts: 1002);
      expect((b.ctl.foxTarget, b.ctl.foxProbe), ('AA:BB:CC:DD:EE:FF', ''), reason: 'a MAC target is no probe hunt');
      final h = FoxHunt(board: b, clock: () => 1002, where: (_) => null);
      expect((h.huntKey, h.source, h.holdS), ('AA:BB:CC:DD:EE:FF', 'fox', foxLiveS));
    });

    test('the same hunt through a new link carries on; once it ends, the next starts afresh', () {
      final b = Board(clock: () => 1000);
      b.feed(_fox(probe: _net), ts: 1000);
      b.feed(_probe(_mac1, -60), ts: 1001);
      b.reset(); // (the link went)
      expect(b.ctl.foxProbe, isEmpty);
      b.feed(_fox(probe: _net, pmac: _mac1, pago: 3000), ts: 1004);
      expect(b.ctl.probeHunt.macs.single.rssi, -60, reason: 'the same hunt: what it heard stays');
      b.feed(_fox(), ts: 1005); // let go
      expect(b.ctl.probeHunt.ended, isTrue);
      expect(b.ctl.probeHunt.macs, hasLength(1), reason: 'kept to show, till a new hunt');
      b.feed(_fox(probe: _net), ts: 1006);
      expect(b.ctl.probeHunt.macs, isEmpty, reason: 'hunted again: its own list');
      b.feed(_probe(_mac2, -70), ts: 1007);
      b.feed(_fox(probe: 'Other Net'), ts: 1008);
      expect((b.ctl.probeHunt.ssid, b.ctl.probeHunt.macs.length), ('Other Net', 0), reason: 'another network: afresh');
    });

    test('a target\'s usage line, a probe hunt\'s too, is never taken for the walk\'s answer', () async {
      final b = Board(clock: () => 1000);
      final fake = FakeBackend();
      b.attach(fake);
      fake.feed(_fox(probe: _net));
      await pump();
      await b.foxTrackAsk();
      fake.feed('ERR usage: fox target <mac> | probe <ssid> | probehex <hex> (- clears)');
      await pump();
      expect(b.ctl.foxTrack.kept, isNull, reason: 'the walk\'s ask still waits for its own answer');
      expect(b.ctl.foxTrack.out, isTrue);
      expect(b.probeRefusal, isEmpty, reason: 'a usage line refuses nothing');
      b.detach();
    });

    test('a name with letters the board cannot print reads as the app asked for it', () async {
      final b = Board(clock: () => 1000);
      final fake = FakeBackend();
      b.attach(fake);
      await b.foxSetProbe('Caf\u00e9');
      b.feed(_fox(probe: 'Caf??'), ts: 1000); // (each byte of the e acute a question mark)
      expect(b.ctl.foxProbe, 'Caf??');
      expect(b.ctl.foxProbeName, 'Caf\u00e9');
      b.feed(_probe(_mac1, -61, ssid: 'Caf..'), ts: 1001);
      expect(b.ctl.probeHunt.macs.single.mac, _mac1, reason: 'its probes, printed with dots, the same hunt\'s');
      b.feed(_fox(probe: 'Cafe'), ts: 1002);
      expect(b.ctl.foxProbeName, 'Cafe', reason: 'another name: the board\'s');
      expect((probeSame('Caf\u00e9', 'Caf??'), probeSame('Caf\u00e9', 'Caf.'), probeSame('Home.Net', 'Home?Net'), probeSame('HomeNet', 'Homenet')), (true, false, true, false));
      b.detach();
    });
  });

  group('FOXPROBE: each probe for it', () {
    test('its MAC whole and in capitals, its signal and channel, a reading for the meter', () {
      final b = Board(clock: () => 1000);
      b.feed(_fox(probe: _net), ts: 999);
      b.feed('FOXPROBE {"ssid":"Joe Home Net","mac":"da:11:22:33:44:55","rssi":-63,"ch":6}', ts: 1000);
      final p = b.ctl.probeHunt;
      final m = p.macs.single;
      expect((m.mac, m.rssi, m.ch, m.ts, m.n), (_mac1, -63, 6, 1000.0, 1));
      expect(p.reads, [(1000.0, -63)]);
      expect(p.last, 1000);
      expect(p.total, 1);
      expect(b.lines.oldestFirst.any((l) => l.line.startsWith('FOXPROBE')), isTrue, reason: 'in the console, as RSSI lines are');
      // no signal said: on the list, no reading; no MAC: nothing
      b.feed('FOXPROBE {"ssid":"Joe Home Net","mac":"6e:0b:7c:21:9a:03","rssi":0,"ch":1}', ts: 1001);
      b.feed('FOXPROBE {"ssid":"Joe Home Net","mac":"not-a-mac","rssi":-50,"ch":1}', ts: 1002);
      expect(p.macs.map((m) => m.mac), [_mac2, _mac1]);
      expect(p.macs.first.rssi, isNull);
      expect(p.reads, hasLength(1));
    });

    test('the list: the newest first, one heard again back on top, the newest 8 kept and every one counted', () {
      final p = FoxProbes()..start(_net);
      for (var i = 0; i < 10; i++) {
        p.heard(_net, _macN(i), -60 - i, 1, 100.0 + i);
      }
      expect(p.macs.map((m) => m.mac), [for (var i = 9; i >= 2; i--) _macN(i)]);
      expect(p.macs, hasLength(foxProbeMacs));
      expect(p.total, 10, reason: 'how many asked, the list\'s and the rest');
      expect(p.macs.every((m) => m.mac.length == 17), isTrue, reason: 'never cut short');
      p.heard(_net, _macN(5), -50, 11, 120);
      expect(p.macs.first.mac, _macN(5));
      expect((p.macs.first.rssi, p.macs.first.ch, p.macs.first.n), (-50, 11, 2));
      expect(p.macs, hasLength(8));
      // one gone off the list heard again: on top, the oldest goes
      p.heard(_net, _macN(0), -70, 1, 121);
      expect(p.macs.first.mac, _macN(0));
      expect(p.macs.map((m) => m.mac), isNot(contains(_macN(2))));
      expect(p.macs, hasLength(8));
      expect(p.total, 10, reason: 'the same MACs');
      expect(p.reads.map((r) => r.$2), [-60, -61, -62, -63, -64, -65, -66, -67, -68, -69, -50, -70]);
    });

    test('the state line\'s MAC: put on the list when its probe was missed, never over a reading had', () {
      final p = FoxProbes();
      p.fox(_net, _mac1, 1000, 100); // its last probe at 99, its line missed
      expect((p.macs.single.mac, p.macs.single.rssi, p.macs.single.ts), (_mac1, null, 99.0));
      p.heard(_net, _mac1, -64, 6, 104);
      p.fox(_net, _mac1, 500, 104.5); // the same probe the line had
      expect((p.macs.single.rssi, p.macs.single.ts), (-64, 104.0));
      p.heard(_net, _mac2, -70, 6, 106);
      p.fox(_net, _mac1, 0, 110); // a newer probe of it, its line missed: on top, no signal known
      expect(p.macs.map((m) => m.mac), [_mac1, _mac2]);
      expect(p.macs.first.rssi, isNull);
      expect(p.macs.first.n, 1, reason: 'a probe counted only from its own line');
    });

    test('a probe for another network (its state line missed) starts that hunt\'s list', () {
      final p = FoxProbes()..start(_net);
      p.heard(_net, _mac1, -60, 1, 10);
      p.heard('Other Net', _mac2, -70, 1, 11);
      expect((p.ssid, p.macs.single.mac, p.reads.single.$2), ('Other Net', _mac2, -70));
    });
  });

  group('the meter: a probe hunt\'s last reading held between bursts', () {
    test('held with its age, Buzz only on a fresh one, till the hold runs out', () {
      var now = 1000.0;
      final b = Board(clock: () => now);
      final h = FoxHunt(board: b, clock: () => now, where: (_) => null)..fitInline = true;
      b.feed(_fox(probe: _net), ts: now);
      // a burst: three probes in a second
      for (final (dt, r) in [(0.0, -66), (0.3, -63), (0.7, -64)]) {
        b.feed(_probe(_mac1, r), ts: now + dt);
      }
      now += 1;
      var m = h.meter;
      expect((m.dbm, m.fresh, m.held, m.live), (-64.0, true, false, -64.0));
      expect(m.best, -63);
      // 20 s on, nothing since: the last reading, its age said; nothing to beat with
      now += 20;
      m = h.meter;
      expect(m.dbm, -64, reason: 'held, never dropped to nothing between bursts');
      expect((m.held, m.fresh, m.live), (true, false, null), reason: 'Buzz waits for the next burst');
      expect(m.ago, closeTo(20.3, 1e-6));
      expect(foxAgeText(m.ago), '20s');
      expect(h.meter.sameAs(m), isTrue);
      now += 1;
      expect(h.meter.sameAs(m), isFalse, reason: 'its age moved on: the strip draws it again');
      // the next burst: fresh again, the strongest so far
      b.feed(_probe(_mac2, -58), ts: now);
      m = h.meter;
      expect((m.dbm, m.fresh, m.best), (-58.0, true, -58.0));
      // held to the end of the hold, then nothing
      now += foxProbeHoldS - 1;
      expect(h.meter.dbm, -58);
      expect(foxAgeText(h.meter.ago), '9m');
      now += 2;
      expect(h.meter.dbm, isNull);
      expect(h.meter.best, -58, reason: 'the strongest of the hunt stays');
    });

    test('a device\'s hunt (a MAC) still drops to nothing once its reading is stale', () {
      expect(foxMeter(const [(10.0, -70.0)], now: 10 + foxLiveS).dbm, isNull);
      final held = foxMeter(const [(10.0, -70.0)], now: 10 + foxLiveS, holdS: foxProbeHoldS);
      expect((held.dbm, held.held, held.live), (-70.0, true, null));
      expect(foxMeter(const [(10.0, -70.0)], now: 12, holdS: foxProbeHoldS).fresh, isTrue);
      expect((foxAgeText(5), foxAgeText(59.9), foxAgeText(61), foxAgeText(7200), foxAgeText(200000)), ('5s', '59s', '1m', '2h', '2d'));
    });

    testWidgets('the foxhunt map\'s strip: the held reading, its age, the bar see-through; the Wi-Fi mark', (t) async {
      _app(t);
      var now = _wall;
      final b = Board(clock: () => now);
      final h = FoxHunt(board: b, clock: () => now, where: (_) => null)..fitInline = true;
      b.feed(_fox(probe: _net), ts: now);
      b.feed(_probe(_mac1, -62), ts: now);
      await t.pumpWidget(_page(Align(alignment: Alignment.topLeft, child: FoxHuntStrip(hunt: h, buzz: true, heat: true, onBuzz: () {}, onHeat: () {}))));
      await t.pump();
      final strip = find.byType(FoxHuntStrip);
      expect(find.descendant(of: strip, matching: find.text('-62')), findsOneWidget);
      expect(find.byKey(const ValueKey('huntMeterAge')), findsNothing, reason: 'fresh: no age');
      expect(find.byIcon(Ph.wifiHigh), findsOneWidget, reason: 'a probe hunt\'s mark');
      now += 25;
      await t.pump(const Duration(seconds: 1));
      expect(find.descendant(of: strip, matching: find.text('-62')), findsOneWidget, reason: 'held');
      expect(t.widget<Text>(find.byKey(const ValueKey('huntMeterAge'))).data, '25S AGO');
      final bar = find.byWidgetPredicate((w) => w is CustomPaint && w.painter is FoxMeterBar);
      expect((t.widget<CustomPaint>(bar).painter as FoxMeterBar).held, isTrue);
      expect(t.takeException(), isNull);
      await _done(t);
    });
  });

  group('a board that refuses probe hunts', () {
    late FakeBackend fake;
    setUp(() {
      Board.forgetProbeRefusals();
      Board.I.ctl.probeHunt.clear();
      fake = FakeBackend();
      Board.I.attach(fake);
    });
    tearDown(() {
      Board.I.detach();
      Board.I.reset();
      Board.forgetProbeRefusals();
    });

    test('an OUI SPY: its ERR said plainly, and kept for that board and firmware while the app runs', () async {
      final b = Board.I;
      fake.feed(_spyTlm);
      fake.feed(_spyRst);
      fake.feed(_fox());
      await pump();
      expect((b.family, b.unified, b.named), (BoardFamily.ouispy, true, 'OUI SPY'));
      expect(b.probeRefusal, isEmpty, reason: 'asked first: nothing greyed before it says no');
      await b.foxSetProbe(_net);
      fake.feed('ERR fox target: probe hunts need a Recon (its C5 hears the probes)');
      await pump();
      expect(b.probeRefusal, 'probe hunts need a Recon (its C5 hears the probes)');
      expect(probeRefusalText(), "The OUI SPY can't hunt by network: probe hunts need a Recon (its C5 hears the probes).");
      expect(b.ctl.lastReply, 'ERR fox target: probe hunts need a Recon (its C5 hears the probes)', reason: 'under the panel\'s controls too');
      // the link goes and comes back: the same board, the same firmware: still greyed
      b.reset();
      fake.feed(_spyTlm);
      fake.feed(_spyRst);
      await pump();
      expect(b.ctl.probeRefused, isEmpty, reason: 'a new link');
      expect(b.probeRefusal, isNotEmpty, reason: 'it said no before');
      // new firmware on it: asked afresh
      b.reset();
      fake.feed(_spyTlm);
      fake.feed(_spyRst.replaceFirst('06:09:35U', '18:40:02U'));
      await pump();
      expect(b.probeRefusal, isEmpty);
    });

    test('firmware from before probe hunts takes the name for a MAC: refused too; a MAC typed wrong is not', () async {
      final b = Board.I;
      fake.feed(_reconTlm);
      fake.feed(_reconRst);
      fake.feed(_fox());
      await pump();
      await b.foxSetTarget('zz:zz');
      fake.feed('ERR fox target: not a MAC (aa:bb:cc:dd:ee:ff)');
      await pump();
      expect(b.probeRefusal, isEmpty, reason: 'a MAC hunt\'s answer');
      await b.foxSetProbe(_net);
      fake.feed('ERR fox target: not a MAC (aa:bb:cc:dd:ee:ff)');
      await pump();
      expect(probeRefusalText(), "The Recon can't hunt by network: its firmware hunts a MAC only (an update hunts by network).");
    });

    test('a board that takes one: what it said before goes; another ERR of its own is shown, not kept', () async {
      final b = Board.I;
      fake.feed(_reconTlm);
      fake.feed(_reconRst);
      fake.feed(_fox());
      await pump();
      await b.foxSetProbe(_net);
      fake.feed('ERR fox target: probe: 1 to 32 bytes');
      await pump();
      expect(b.probeRefusal, isEmpty, reason: 'not a refusal of probe hunts');
      expect(b.ctl.probeErr, 'probe: 1 to 32 bytes');
      b.ctl.probeRefused = 'probe hunts need a Recon (its C5 hears the probes)';
      await b.foxSetProbe(_net);
      fake.feed('OK fox target probe Joe Home Net');
      fake.feed(_fox(probe: _net));
      await pump();
      expect((b.probeRefusal, b.ctl.probeErr), ('', ''));
      expect(reconHuntsProbe(_net), isTrue);
      expect(reconHuntsProbe('joe home net'), isFalse, reason: 'case counts');
    });

    testWidgets('greyed, never hidden: Probes\' ANY DEVICE PROBING FOR A NETWORK, FIND IT\'s Hunt it, the panel\'s Hunt a network; a row\'s hunt of its own device is not', (t) async {
      _app(t);
      final b = Board.I;
      await t.runAsync(() async {
        fake.feed(_spyTlm);
        fake.feed(_spyRst);
        fake.feed(_fox());
        await b.foxSetProbe(_net);
        fake.feed('ERR fox target: probe hunts need a Recon (its C5 hears the probes)');
        await pump();
      });
      fake.sent.clear();
      Probes.I.live.add(ProbeHeard(_mac1, _net, -61, 6, ProbeDev.band24, _wall - 2));
      addTearDown(Probes.I.live.clear);
      await t.pumpWidget(_page(const FoxhuntView()));
      await t.pump(const Duration(milliseconds: 300));
      await t.tap(find.text('PROBES 1'));
      await _frames(t);
      final any = find.ancestor(of: find.byKey(const ValueKey('probeAny')), matching: find.byType(Opacity));
      expect(t.widget<Opacity>(any.first).opacity, lessThan(0.5), reason: 'shown, greyed');
      await t.tap(find.byKey(const ValueKey('probeAny')), warnIfMissed: false);
      await _frames(t);
      expect(find.text('HUNT A NETWORK'), findsNothing, reason: 'it takes no taps');
      expect(find.byKey(const ValueKey('probeRefused')), findsOneWidget);
      expect(find.textContaining("can't hunt by network: probe hunts need a Recon"), findsOneWidget);
      // a row's HUNT is its own device, by its MAC: that, the board still hunts (the foxhunt map
      // on it)
      await t.tap(find.byKey(const ValueKey('rowHunt')));
      await _frames(t);
      expect(fake.sent, contains('fox target DA:11:22:33:44:55'));
      expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _mac1);
      // FIND IT on the network (a fresh app: no page left over it): Hunt it greyed, and why
      await t.pumpWidget(const SizedBox());
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const ProximityView(probe: _net, title: _net)));
      await t.pump(const Duration(milliseconds: 300));
      final hunt = find.ancestor(of: find.text('Hunt it on the OUI SPY'), matching: find.byType(Btn));
      expect(t.widget<Btn>(hunt).onTap, isNull);
      expect(find.byKey(const ValueKey('probeRefused')), findsOneWidget);
      // the Foxhunter panel: Hunt a network greyed
      await t.pumpWidget(_page(ListView(children: [ReconFoxCtl(b)])));
      await t.pump();
      final net = find.ancestor(of: find.text('Hunt a network'), matching: find.byType(Btn));
      expect(t.widget<Btn>(net).onTap, isNull);
      expect(find.byKey(const ValueKey('probeRefused')), findsOneWidget);
      await _done(t);
    });
  });

  group('HUNT on a live probe row, and the foxhunt tabs', () {
    late FakeBackend fake;
    setUp(() {
      Board.forgetProbeRefusals();
      Board.I.ctl.probeHunt.clear();
      fake = FakeBackend();
      Board.I.attach(fake);
    });

    /// The app's own live list (FIND IT reads it): a probe for each of two networks, one for any.
    void heardLive() {
      final now = _wall;
      Probes.I.live.add(ProbeHeard(_mac1, _net, -61, 6, ProbeDev.band24, now - 30));
      Probes.I.live.add(ProbeHeard('F0:18:98:3C:11:A2', '', -70, 149, ProbeDev.band5, now - 20));
      Probes.I.live.add(ProbeHeard(_mac2, 'Cafe Corner Free', -75, 1, ProbeDev.band24, now - 10));
      addTearDown(Probes.I.live.clear);
    }

    void back(WidgetTester t) => t.state<NavigatorState>(find.byType(Navigator).first).pop();
    tearDown(() {
      Board.I.detach();
      Board.I.reset();
    });

    Probes heard() {
      final p = Probes(persist: false);
      final now = _wall;
      p.line('PROBE {"mac":"DA:11:22:33:44:55","rssi":-61,"ch":6,"band":"2g","ssid":"Joe Home Net"}', ts: now - 30);
      p.line('PROBE {"mac":"F0:18:98:3C:11:A2","rssi":-70,"ch":149,"band":"5g"}', ts: now - 20);
      p.line('PROBE {"mac":"6E:0B:7C:21:9A:03","rssi":-75,"ch":1,"band":"2g","ssid":"Cafe Corner Free"}', ts: now - 10);
      return p;
    }

    testWidgets('a live probe row: HUNT hunts that device, by its MAC, and opens the foxhunt map on it; HUNTING on its newest row alone; its network is no button', (t) async {
      _app(t);
      await t.runAsync(() async {
        fake.feed(_reconTlm);
        fake.feed(_fox());
        await pump();
      });
      heardLive();
      // the same device asking for the network again: a second row of it, the newest
      Probes.I.live.add(ProbeHeard(_mac1, _net, -58, 6, ProbeDev.band24, _wall - 5));
      await t.pumpWidget(_page(ProbesLiveView(know: (_) => (alias: '', detected: ''))));
      await t.pump(const Duration(milliseconds: 200));
      expect(find.byKey(const ValueKey('rowHunt')), findsNWidgets(4), reason: 'every row, ANY NETWORK\'s too: each its own device');
      expect(find.text('HUNTING'), findsNothing);
      fake.sent.clear();
      final newest = find.ancestor(of: find.text('-58 dBm'), matching: find.byType(HeardRow));
      await t.tap(find.descendant(of: newest, matching: find.byKey(const ValueKey('rowHunt'))));
      await _frames(t);
      expect(find.byType(AlertDialog), findsNothing, reason: 'Foxhunter runs, hunting nothing: no question');
      expect(fake.sent, contains('fox target DA:11:22:33:44:55'), reason: 'that device, by its MAC');
      expect(fake.sent.where((l) => l.startsWith('fox target probe')), isEmpty, reason: 'never by the network it asked for');
      expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _mac1, reason: 'the foxhunt map on it');
      expect(find.text('ANY DEVICE PROBING FOR'), findsNothing);
      // the board takes it: back on the list, HUNTING on one row alone (its newest), though it
      // has two and another row asked for a network too
      await t.runAsync(() async {
        fake.feed(_fox(target: _mac1, rssi: -58, ago: 300, tracking: true));
        await pump();
      });
      back(t);
      await _frames(t);
      await t.pump(const Duration(seconds: 1));
      expect(find.text('HUNTING'), findsOneWidget);
      expect(find.descendant(of: newest, matching: find.text('HUNTING')), findsOneWidget);
      // another device's HUNT while one is hunted: never asked, it takes over (one hunt at a time)
      final other = find.ancestor(of: find.text(_mac2), matching: find.byType(HeardRow));
      fake.sent.clear();
      await t.tap(find.descendant(of: other, matching: find.byKey(const ValueKey('rowHunt'))));
      await _frames(t);
      expect(find.byType(AlertDialog), findsNothing, reason: 'no question');
      expect(fake.sent, contains('fox target $_mac2'));
      expect(App.I.m.toastedLately('Stopped hunting $_mac1; hunting $_mac2'), isTrue, reason: 'said in a toast');
      expect(t.takeException(), isNull);
      await _done(t);
    });

    testWidgets('FIND IT on a network: the live list\'s newest ask its signal, held with its age; the board\'s probes once it hunts', (t) async {
      _app(t);
      await t.runAsync(() async {
        fake.feed(_reconTlm);
        fake.feed(_fox());
        await pump();
      });
      heardLive();
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const ProximityView(probe: _net, title: _net)));
      await _frames(t, 4);
      expect(find.text('ANY DEVICE PROBING FOR'), findsOneWidget);
      expect(find.descendant(of: find.byType(ProximityView), matching: find.text(_net)), findsOneWidget);
      expect(find.text('Hunt it on the Recon'), findsOneWidget, reason: 'till the board says it hunts it');
      expect(t.widget<Text>(find.byKey(const ValueKey('probeHint'))).data, contains('bursts'));
      expect(find.text('-61'), findsOneWidget);
      expect(find.textContaining('AGO'), findsOneWidget);
      expect(find.text('PROBE REQUESTS'), findsOneWidget, reason: 'where the signal comes from');
      fake.sent.clear();
      await t.tap(find.text('Hunt it on the Recon'));
      await _frames(t);
      expect(fake.sent, contains('fox target probe Joe Home Net'));
      await t.runAsync(() async {
        fake.feed('OK fox target probe Joe Home Net');
        fake.feed(_fox(probe: _net, pmac: _mac1, pago: 0));
        fake.feed('FOXPROBE {"ssid":"Joe Home Net","mac":"da:11:22:33:44:55","rssi":-57,"ch":6}');
        await pump();
      });
      await _frames(t, 6);
      expect(find.textContaining('is hunting any device probing for it'), findsOneWidget);
      expect(find.text('-57'), findsOneWidget);
      expect(find.text('DBM'), findsOneWidget, reason: 'fresh: no age');
      expect(find.text('RECON FOXHUNTER'), findsOneWidget);
      await t.scrollUntilVisible(find.text(_mac1), 200);
      expect(find.text('1 MAC'), findsOneWidget, reason: 'the MACs heard probing for it, each whole');
      expect(t.takeException(), isNull);
      await _done(t);
    });
    testWidgets('another mode running: switched to Foxhunter at once, never asked, as a device\'s hunt is; a toast says the mode stopped', (t) async {
      _app(t);
      await t.runAsync(() async {
        fake.feed(_reconTlm.replaceFirst('"app":"foxhunter"', '"app":"detector"'));
        await pump();
      });
      expect(Board.I.modeId, 'detector');
      final p = heard();
      await t.pumpWidget(_page(ProbesLiveView(live: p.live, know: (_) => (alias: '', detected: ''))));
      await t.pump();
      // the oldest row (newest first): the device asking for Joe Home Net
      fake.sent.clear();
      await t.tap(find.byKey(const ValueKey('rowHunt')).last);
      await _frames(t);
      expect(find.byType(AlertDialog), findsNothing, reason: 'no question');
      expect(fake.sent, contains('blue foxhunter'));
      expect(App.I.m.toastedLately('Detector stopped; hunting $_mac1'), isTrue);
      expect(Board.I.ctl.foxPending, _mac1, reason: 'its MAC, once Foxhunter is up');
      expect(Board.I.ctl.foxPendingProbe, isEmpty);
      // the foxhunt map on it, the hunt starting till Foxhunter is up and hunts it
      expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _mac1);
      expect(t.widget<Text>(find.byKey(const ValueKey('foxMapStarting'))).data, 'Starting the hunt of $_mac1: the Recon takes it in a moment.');
      await _done(t);
    });

    testWidgets('Hunt > Probes: two devices probing the same network; HUNT on one row hunts that device by its MAC and marks its row alone; a network hunt from its own entry marks no row', (t) async {
      _app(t);
      await t.runAsync(() async {
        fake.feed(_reconTlm);
        fake.feed(_fox());
        await pump();
      });
      // two devices, one network: a plug and a phone both asking for it
      final now = _wall;
      Probes.I.live.add(ProbeHeard(_mac1, _net, -61, 6, ProbeDev.band24, now - 30));
      Probes.I.live.add(ProbeHeard(_mac2, _net, -75, 1, ProbeDev.band24, now - 10));
      addTearDown(Probes.I.live.clear);
      final p = heard();
      await t.pumpWidget(_page(FoxhuntView(probes: p)));
      await t.pump(const Duration(milliseconds: 300));
      await t.tap(find.text('PROBES 2'));
      await _frames(t);
      Finder row(String mac) => find.ancestor(of: find.text(mac), matching: find.byType(HeardRow));
      expect(find.byKey(const ValueKey('rowHunt')), findsNWidgets(2), reason: 'one HUNT a row: its device');
      expect(find.descendant(of: row(_mac1), matching: find.text(_net)), findsOneWidget, reason: 'the network it asked for, to read');
      expect(find.byKey(const ValueKey('probeAny')), findsOneWidget, reason: 'the network\'s hunt: its own entry');
      fake.sent.clear();
      await t.tap(find.descendant(of: row(_mac1), matching: find.byKey(const ValueKey('rowHunt'))));
      await _frames(t);
      expect(fake.sent, contains('fox target DA:11:22:33:44:55'), reason: 'that device, by its MAC');
      expect(fake.sent.where((l) => l.startsWith('fox target probe')), isEmpty);
      expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _mac1, reason: 'the foxhunt map on it');
      await t.runAsync(() async {
        fake.feed(_fox(target: _mac1, rssi: -61, ago: 300, tracking: true));
        await pump();
      });
      back(t);
      await _frames(t);
      expect(find.text('HUNTING'), findsOneWidget, reason: 'one row: the device hunted');
      expect(find.descendant(of: row(_mac1), matching: find.text('HUNTING')), findsOneWidget);
      expect(find.descendant(of: row(_mac2), matching: find.text('HUNTING')), findsNothing, reason: 'the same network, another device');
      // a tap on the other device itself hunts it too (its foxhunt map), never asked: it takes over
      fake.sent.clear();
      await t.tap(find.text(_mac2));
      await _frames(t);
      expect(find.byType(AlertDialog), findsNothing, reason: 'no question');
      expect(fake.sent, contains('fox target $_mac2'));
      expect(App.I.m.toastedLately('Stopped hunting $_mac1; hunting $_mac2'), isTrue, reason: 'said in a toast');
      expect(find.byType(ProximityView), findsNothing, reason: 'never FIND IT from a row');
      back(t);
      await _frames(t);
      // a network hunt, from its own entry alone: the networks heard asked for, the most recent first
      await t.tap(find.byKey(const ValueKey('probeAny')));
      await _frames(t);
      expect(find.text('HUNT A NETWORK'), findsOneWidget);
      expect([for (final e in find.byType(ProbeNetTile).evaluate()) (e.widget as ProbeNetTile).n.name], ['Cafe Corner Free', _net]);
      fake.sent.clear();
      await t.tap(find.descendant(of: find.byType(ProbeNetTile), matching: find.text(_net)));
      await _frames(t);
      expect(find.byType(AlertDialog), findsNothing, reason: 'no question: it takes the running hunt\'s place');
      expect(fake.sent, contains('fox target probe Joe Home Net'));
      expect(App.I.m.toastedLately('; hunting any device probing for $_net'), isTrue, reason: 'the hunt it took the place of, said');
      expect(find.byType(FoxHuntMapPage), findsOneWidget, reason: 'the foxhunt map, not FIND IT');
      expect(find.byType(ProximityView), findsNothing);
      await t.runAsync(() async {
        fake.feed('OK fox target probe Joe Home Net');
        fake.feed(_fox(probe: _net));
        await pump();
      });
      back(t);
      await _frames(t);
      expect(find.text('HUNTING'), findsNothing, reason: 'no device row while a network is hunted, though both ask for it');
      expect(find.textContaining('HUNTING ANY DEVICE PROBING FOR'), findsOneWidget, reason: 'its entry says it');
      expect(find.text('STOP'), findsNWidgets(2), reason: 'the entry\'s, and the line over the tabs');
      expect(find.textContaining('hunting any device probing for $_net'), findsOneWidget);
      expect(t.takeException(), isNull);
      await _done(t);
    });
    testWidgets('a name over 32 bytes cannot be sent: Hunt is off, and why', (t) async {
      _app(t);
      await t.pumpWidget(_page(Builder(builder: (c) => TextButton(onPressed: () => askProbeName(c), child: const Text('ask')))));
      await t.tap(find.text('ask'));
      await _frames(t);
      await t.enterText(find.byKey(const ValueKey('probeName')), 'A' * 33);
      await t.pump();
      expect(find.textContaining('33 of 32 bytes'), findsOneWidget);
      expect(find.textContaining('longer than a network name can be'), findsOneWidget);
      final hunt = t.widget<TextButton>(find.ancestor(of: find.text('Hunt'), matching: find.byType(TextButton)));
      expect(hunt.onPressed, isNull);
      await _done(t);
    });

    testWidgets('the Foxhunter panel: any device probing for its network, the MACs heard probing, Hunt a network (heard, or typed by hand, exact); the Board screen\'s target too', (t) async {
      _app(t);
      final now = _wall;
      await t.runAsync(() async {
        fake.feed(_reconTlm);
        fake.feed(_fox(probe: _net, pmac: _mac2, pago: 4000));
        Board.I.feed(_probe(_mac1, -59), ts: now - 2);
        await pump();
      });
      final p = heard();
      await t.pumpWidget(_page(ListView(children: [ReconFoxCtl(Board.I)])));
      await t.pump();
      expect(find.text('Any device probing for Joe Home Net'), findsOneWidget);
      expect(find.textContaining('-59 dBm'), findsWidgets);
      expect(find.text(_mac1), findsOneWidget);
      expect(find.text(_mac2), findsWidgets, reason: 'its last probe, as its state line says');
      expect(find.text('HEARD'), findsOneWidget, reason: 'a probe heard lately');
      expect(find.text('Stop hunting'), findsOneWidget);
      // Hunt a network: the networks heard asked for; a pick sets the target here (no FIND IT)
      await t.pumpWidget(_page(Builder(builder: (c) => TextButton(onPressed: () => pickProbeHunt(c, open: false, probes: p), child: const Text('pick')))));
      await t.tap(find.text('pick'));
      await _frames(t);
      expect(find.text('HUNT A NETWORK'), findsOneWidget);
      expect([for (final e in find.byType(ProbeNetTile).evaluate()) (e.widget as ProbeNetTile).n.name], ['Cafe Corner Free', _net]);
      fake.sent.clear();
      await t.tap(find.text('Cafe Corner Free'));
      await _frames(t);
      expect(find.byType(AlertDialog), findsNothing, reason: 'it hunts another now: no question, the new one takes over');
      expect(fake.sent, contains('fox target probe Cafe Corner Free'));
      expect(App.I.m.toastedLately('Stopped hunting any device probing for $_net; hunting any device probing for Cafe Corner Free'), isTrue);
      expect(find.byType(ProximityView), findsNothing, reason: 'the panel sets it, as its MAC picks do');
      // typed by hand: a space at its start kept, so it goes as hex
      await t.runAsync(() async {
        fake.feed(_fox());
        await pump();
      });
      fake.sent.clear();
      await t.tap(find.text('pick'));
      await _frames(t);
      await t.tap(find.text('Type a network name'));
      await _frames(t);
      await t.enterText(find.byKey(const ValueKey('probeName')), ' Joe Net');
      await t.pump();
      expect(find.textContaining('8 of 32 bytes'), findsOneWidget);
      expect(find.textContaining('the space at its start or end is kept'), findsOneWidget);
      expect(find.textContaining('it goes to the board as hex'), findsOneWidget);
      await t.tap(find.text('Hunt'));
      await _frames(t);
      expect(fake.sent, contains('fox target probehex 204A6F65204E6574'));
      await t.runAsync(() async {
        fake.feed(_fox(probe: _net));
        await pump();
      });
      // the Board screen: its Foxhunter panel's target is the network too (a tall screen: all of it built)
      await _done(t);
      t.view.physicalSize = const Size(412 * 3, 5000 * 3);
      t.view.devicePixelRatio = 3;
      await t.pumpWidget(_page(const BoardBody()));
      await t.pump(const Duration(milliseconds: 300));
      expect(find.text('Any device probing for Joe Home Net'), findsNWidgets(2), reason: 'Hunt setup\'s target and the Foxhunter panel\'s');
      expect(t.takeException(), isNull);
      await _done(t);
    });

    testWidgets('the foxhunt map, reached from the hunt: MAP over the tabs, FIND IT\'s FULL and Open the foxhunt map, the Foxhunter panel\'s Foxhunt map', (t) async {
      _app(t);
      await t.runAsync(() async {
        fake.feed(_reconTlm);
        fake.feed(_fox(target: _mac1, rssi: -61, ago: 300, tracking: true));
        await pump();
      });
      Future<void> onMap() async {
        await _frames(t);
        expect(find.byType(FoxHuntMapPage), findsOneWidget);
        expect(find.text('FOXHUNT MAP'), findsOneWidget, reason: 'its title');
        expect(t.widget<Text>(find.byKey(const ValueKey('huntMeterName'))).data, _mac1, reason: 'what is hunted, on its strip');
        expect(find.byKey(const ValueKey('foxMapStop')), findsOneWidget);
        back(t);
        await _frames(t);
        expect(find.byType(FoxHuntMapPage), findsNothing);
      }

      // Devices > Hunt: MAP on the line over the tabs, beside STOP
      await t.pumpWidget(_page(FoxhuntView(probes: heard())));
      await t.pump(const Duration(milliseconds: 300));
      final open = find.byKey(const ValueKey('foxMapOpen'));
      expect(find.descendant(of: open, matching: find.text('MAP')), findsOneWidget);
      await t.tap(open);
      await onMap();
      // FIND IT on the device hunted (a tall phone: all of it built): Open the foxhunt map under
      // its Hunt map, and the map's own FULL
      await t.pumpWidget(const SizedBox());
      t.view.physicalSize = const Size(412 * 3, 1900 * 3);
      t.view.devicePixelRatio = 3;
      await t.pumpWidget(_page(const ProximityView(mac: _mac1, title: _mac1)));
      await _frames(t, 4);
      await t.tap(find.byKey(const ValueKey('openFoxMap')));
      await onMap();
      await t.tap(find.descendant(of: find.byKey(const ValueKey('foxRow')), matching: find.text('FULL')));
      await onMap();
      // the Foxhunter panel: Foxhunt map
      await t.pumpWidget(const SizedBox());
      await t.pumpWidget(_page(ListView(children: [ReconFoxCtl(Board.I)])));
      await t.pump();
      await t.tap(find.text('Foxhunt map'));
      await onMap();
      expect(t.takeException(), isNull);
      await _done(t);
    });

    testWidgets('a device\'s page hunts that device: its probe requests say what it asked for, no network to hunt from there; HUNT IT hunts it by its MAC on the foxhunt map', (t) async {
      final m = _app(t);
      App.I.ble = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
      t.view.physicalSize = const Size(412 * 3, 4000 * 3);
      t.view.devicePixelRatio = 3;
      await t.runAsync(() async {
        fake.feed(_reconTlm);
        fake.feed(_fox());
        await pump();
      });
      const mac = 'DA:A1:19:5E:22:01';
      final now = _wall;
      Probes.I.devices[mac] = ProbeDev.fromJson({
        'mac': mac,
        'first': now - 3600,
        'last': now - 5,
        'count': 5,
        'rssi': -61,
        'ssids': {'Cafe Corner Free': 1, _net: 4},
        'ssidLast': {_net: now - 5, 'Cafe Corner Free': now - 600},
      });
      addTearDown(Probes.I.devices.clear);
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: mac)));
      await t.pump(const Duration(milliseconds: 300));
      expect(find.text('PROBE REQUESTS'), findsOneWidget);
      expect(find.text('Joe Home Net  4x\nCafe Corner Free'), findsOneWidget, reason: 'what it asked for, to read');
      expect(find.text('HUNT BY NETWORK'), findsNothing);
      // a phone again (the page was all built on a tall one), its hunt at the top
      t.view.physicalSize = const Size(412 * 3, 915 * 3);
      await t.pump();
      await t.ensureVisible(find.byKey(const ValueKey('deviceHunt')));
      await t.pump();
      fake.sent.clear();
      await t.tap(find.byKey(const ValueKey('deviceHunt')));
      await _frames(t);
      expect(fake.sent, contains('fox target $mac'), reason: 'the device itself, by its MAC');
      expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, mac);
      expect(fake.sent.where((l) => l.startsWith('fox target probe')), isEmpty);
      expect(t.takeException(), isNull);
      await _done(t);
    });
    test('stopHunt on a probe hunt: fox target -, and the toast names the network and hunts it again', () async {
      final m = Model();
      final st = Settings();
      App.I = App.forTest(m, st, Dashboard(m, st));
      fake.feed(_reconTlm);
      fake.feed(_fox(probe: _net));
      await pump();
      final toasts = <(String, String, void Function())>[];
      final sub = m.actionToasts.listen(toasts.add);
      List<String> fox() => [for (final l in fake.sent) if (l.startsWith('fox')) l];
      fake.sent.clear();
      await stopHunt();
      await pump();
      expect(fox(), ['fox target -']);
      expect(toasts.single.$1, 'Stopped hunting any device probing for Joe Home Net');
      expect(toasts.single.$2, 'Hunt again');
      toasts.single.$3();
      await pump();
      expect(fox().last, 'fox target probe Joe Home Net');
      await sub.cancel();
    });
  });

  group('the probe database: the networks asked for, exact', () {
    test('the most recently asked first, with how many devices; a space at either end kept for the hunt', () {
      final p = Probes(persist: false);
      p.line('PROBE {"mac":"DA:11:22:33:44:55","rssi":-61,"ch":6,"band":"2g","ssid":"Joe Home Net"}', ts: 10);
      p.line('PROBE {"mac":"6E:0B:7C:21:9A:03","rssi":-75,"ch":1,"band":"2g","ssid":"Cafe Corner Free"}', ts: 20);
      p.line('PROBE {"mac":"6E:0B:7C:21:9A:04","rssi":-75,"ch":1,"band":"2g","ssid":"Joe Home Net"}', ts: 30);
      p.line('PROBE {"mac":"6E:0B:7C:21:9A:05","rssi":-80,"ch":1,"band":"2g","ssid":"Lab Net "}', ts: 25);
      final r = p.recentNetworks();
      expect([for (final n in r) (n.name, n.last, n.devices)], [(_net, 30.0, 2), ('Lab Net ', 25.0, 1), ('Cafe Corner Free', 20.0, 1)]);
      expect(identical(p.recentNetworks(), r), isTrue, reason: 'worked out again only when the database moves');
      expect(p.live.all.last.ssid, 'Lab Net', reason: 'the list shows it trimmed');
      expect(p.live.all.last.name, 'Lab Net ', reason: 'the hunt takes it as heard');
      expect(p.spelling('Lab Net'), 'Lab Net ');
      expect(p.live.lastAsk(_net)?.mac, '6E:0B:7C:21:9A:04');
      expect(p.live.lastAsk(_net, since: 31), isNull);
      p.clear();
      expect(p.recentNetworks(), isEmpty);
    });
  });

  group('a device named, or named again, from the hunt (the device page\'s flow: common.dart askRenameDevice)', () {
    late FakeBackend fake;
    late Model m;
    setUp(() {
      Board.forgetProbeRefusals();
      Board.I.ctl.probeHunt.clear();
      fake = FakeBackend();
      Board.I.attach(fake);
    });
    tearDown(() {
      Board.I.detach();
      Board.I.reset();
    });

    /// The app with the board on its link (names land in its store, and go to the Recon).
    Future<void> app(WidgetTester t, {String fox = ''}) async {
      m = _app(t);
      App.I.ble = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
      await t.runAsync(() async {
        fake.feed(_reconTlm);
        fake.feed(fox.isEmpty ? _fox() : fox);
        await pump();
      });
      fake.sent.clear();
    }

    void heardLive() {
      final now = _wall;
      Probes.I.live.add(ProbeHeard(_mac1, _net, -61, 6, ProbeDev.band24, now - 30));
      Probes.I.live.add(ProbeHeard(_mac2, 'Cafe Corner Free', -75, 1, ProbeDev.band24, now - 10));
      addTearDown(Probes.I.live.clear);
    }

    /// [mac] given [alias] as the app gives it (in the test's own time: the model's redraw is its
    /// timer), drawn.
    Future<void> nameIt(WidgetTester t, String mac, String alias) async {
      await renameDevice(mac, alias);
      await t.pump(const Duration(milliseconds: 300));
    }

    /// The name dialog up: [name] typed in its place, saved.
    Future<void> rename(WidgetTester t, String name, {String was = ''}) async {
      await _frames(t);
      expect(find.text('Name this device'), findsOneWidget);
      final field = find.descendant(of: find.byType(AlertDialog), matching: find.byType(TextField));
      expect(t.widget<TextField>(field).controller!.text, was, reason: 'the name it has, to change');
      await t.enterText(field, name);
      await t.tap(find.text('Save'));
      await _frames(t);
    }

    testWidgets('Hunt > Probes: a device heard probing tagged "eli" renamed from its row, at once and on the Recon; blank clears it', (t) async {
      await app(t);
      await nameIt(t, _mac1, 'eli');
      heardLive();
      await t.pumpWidget(_page(const FoxhuntView()));
      await t.pump(const Duration(milliseconds: 300));
      await t.tap(find.text('PROBES 2'));
      await _frames(t);
      Finder row() => find.ancestor(of: find.text(_mac1), matching: find.byType(HeardRow));
      expect(find.descendant(of: row(), matching: find.text('eli')), findsOneWidget, reason: 'its tag on its row');
      // a pencil on every row, there to see
      expect(find.descendant(of: find.byType(HeardRow), matching: find.byIcon(Ph.pencilSimple)), findsNWidgets(2));
      await t.tap(find.descendant(of: row(), matching: find.byIcon(Ph.pencilSimple)));
      await rename(t, 'eli phone', was: 'eli');
      expect(m.aliasOf(_mac1), 'eli phone');
      expect(fake.sent, contains('alias DA:11:22:33:44:55 eli phone'), reason: 'the Recon names it too (its screen)');
      await _frames(t, 4);
      expect(find.descendant(of: row(), matching: find.text('eli phone')), findsOneWidget, reason: 'its row has it at once');
      expect(find.byType(ProximityView), findsNothing, reason: 'naming it is not hunting it');
      // the name itself is a tap to change it too; blank clears it, here and on the Recon
      fake.sent.clear();
      await t.tap(find.descendant(of: row(), matching: find.text('eli phone')));
      await rename(t, '', was: 'eli phone');
      expect(m.aliasOf(_mac1), isEmpty);
      expect(fake.sent, contains('alias DA:11:22:33:44:55 -'));
      await _frames(t, 4);
      expect(find.text('eli phone'), findsNothing);
      // the row's own tap hunts it by its MAC on its foxhunt map, by the name it has now
      await nameIt(t, _mac2, 'Bea');
      fake.sent.clear();
      await t.tap(find.text(_mac2));
      await _frames(t);
      expect(fake.sent, contains('fox target $_mac2'));
      expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _mac2);
      expect(t.widget<Text>(find.byKey(const ValueKey('foxMapStarting'))).data, contains('Bea ($_mac2)'));
      expect(t.takeException(), isNull);
      await _done(t);
    });

    testWidgets('FIND IT: the device hunted by its MAC renamed from its name, at once and on the Recon; blank goes back to its MAC', (t) async {
      await app(t, fox: _fox(target: _mac1, rssi: -60, ago: 500, tracking: true));
      await nameIt(t, _mac1, 'eli');
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const ProximityView(mac: _mac1, title: 'eli')));
      await _frames(t, 4);
      final name = find.byKey(const ValueKey('findItName'));
      expect(find.descendant(of: name, matching: find.text('eli')), findsOneWidget);
      // its pencil, beside its name
      await t.tap(find.ancestor(of: find.byIcon(Ph.pencilSimple), matching: find.byType(RenamePencil)).first);
      await rename(t, 'Bob', was: 'eli');
      expect(find.descendant(of: name, matching: find.text('Bob')), findsOneWidget, reason: 'at once');
      expect(fake.sent, contains('alias DA:11:22:33:44:55 Bob'));
      // a tap on the name: blank clears it, and FIND IT calls it by its MAC again
      fake.sent.clear();
      await t.tap(name);
      await rename(t, '', was: 'Bob');
      expect(m.aliasOf(_mac1), isEmpty);
      expect(fake.sent, contains('alias DA:11:22:33:44:55 -'));
      expect(find.descendant(of: name, matching: find.text(_mac1)), findsOneWidget, reason: 'never the old name');
      expect(find.text('eli'), findsNothing);
      expect(t.takeException(), isNull);
      await _done(t);
    });

    testWidgets('the foxhunt map\'s strip calls the hunt by its name (its MAC while it has none), its pencil names it, a rename shows at once', (t) async {
      await app(t, fox: _fox(target: _mac1, rssi: -60, ago: 500, tracking: true));
      final h = FoxHunt(board: Board.I, where: (_) => null)..fitInline = true;
      await t.pumpWidget(_page(Align(alignment: Alignment.topLeft, child: FoxHuntStrip(hunt: h, buzz: false, heat: true, onBuzz: () {}, onHeat: () {}))));
      await t.pump();
      String? name() => t.widget<Text>(find.byKey(const ValueKey('huntMeterName'))).data;
      expect(name(), _mac1, reason: 'a device with no name: its MAC, whole');
      await renameDevice(_mac1, 'eli');
      await t.pump(const Duration(seconds: 1));
      expect(name(), 'eli');
      // its pencil, beside its name: named again from the strip, at once and on the Recon
      await t.tap(find.descendant(of: find.byType(FoxHuntStrip), matching: find.byType(RenamePencil)));
      await rename(t, 'Bob', was: 'eli');
      expect(name(), 'Bob', reason: 'at once');
      expect(fake.sent, contains('alias DA:11:22:33:44:55 Bob'));
      await renameDevice(_mac1, '');
      await t.pump(const Duration(seconds: 1));
      expect(name(), _mac1, reason: 'never the old name');
      expect(find.text('Bob'), findsNothing);
      await _done(t);
    });

    testWidgets('a hunt first looked at by a page while that is being built: what shows the hunt already is told once that is done', (t) async {
      await app(t, fox: _fox(target: _mac1, rssi: -60, ago: 500, tracking: true));
      final h = FoxHunt(board: Board.I, where: (_) => null)..fitInline = true;
      var told = 0;
      h.addListener(() => told++);
      await t.pumpWidget(_page(Align(alignment: Alignment.topLeft, child: FoxHuntStrip(hunt: h, buzz: false, heat: true, onBuzz: () {}, onHeat: () {}))));
      expect(told, 0);
      final nav = t.state<NavigatorState>(find.byType(Navigator).first);
      unawaited(nav.push(MaterialPageRoute<void>(builder: (_) => _Watches(h))));
      await t.pump();
      expect(t.takeException(), isNull);
      expect((h.watchers, told), (1, 1));
      await t.pump(const Duration(seconds: 1));
      nav.pop();
      await t.pump();
      await t.pump(const Duration(seconds: 1));
      expect((t.takeException(), h.watchers), (null, 0));
      await t.pumpWidget(const SizedBox());
    });

    testWidgets('a probe hunt on the strip: any device probing for its network, with no pencil (no one device to name)', (t) async {
      await app(t, fox: _fox(probe: _net));
      final h = FoxHunt(board: Board.I, where: (_) => null)..fitInline = true;
      await t.pumpWidget(_page(Align(alignment: Alignment.topLeft, child: FoxHuntStrip(hunt: h, buzz: false, heat: true, onBuzz: () {}, onHeat: () {}))));
      await t.pump();
      expect(t.widget<Text>(find.byKey(const ValueKey('huntMeterName'))).data, 'Any device probing for $_net');
      expect(find.descendant(of: find.byType(FoxHuntStrip), matching: find.byType(RenamePencil)), findsNothing);
      await _done(t);
    });

    testWidgets('a probe hunt\'s MACs heard probing for it: each named from its row, the name shown at once', (t) async {
      await app(t, fox: _fox(probe: _net));
      await t.runAsync(() async {
        fake.feed(_probe(_mac1, -58));
        await pump();
      });
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const ProximityView(probe: _net, title: _net)));
      await _frames(t, 4);
      await t.scrollUntilVisible(find.text(_mac1), 200);
      final row = find.ancestor(of: find.text(_mac1), matching: find.byType(InkWell)).first;
      final pencil = find.descendant(of: row, matching: find.byIcon(Ph.pencilSimple));
      await t.ensureVisible(pencil);
      await t.pump();
      await t.tap(pencil);
      await rename(t, 'eli');
      expect(fake.sent, contains('alias DA:11:22:33:44:55 eli'));
      expect(find.descendant(of: row, matching: find.text('eli')), findsOneWidget);
      expect(find.byKey(const ValueKey('findItName')), findsNothing, reason: 'a probe hunt\'s title is its network');
      await _done(t);
    });

    testWidgets('the Foxhunter panel: its target named (Name it, then Rename), its name in its rows; the live list\'s rows too', (t) async {
      await app(t, fox: _fox(target: _mac1, rssi: -60, ago: 500, tracking: true));
      await t.runAsync(() async {
        fake.feed('FOXNEAR {"mac":"da:11:22:33:44:55","rssi":-60,"ago":500,"name":""}');
        fake.feed('OK fox near 1');
        await pump();
      });
      await t.pumpWidget(_page(ListView(children: [ReconFoxCtl(Board.I)])));
      await t.pump();
      await t.tap(find.text('Name it'));
      await rename(t, 'eli');
      expect(fake.sent, contains('alias DA:11:22:33:44:55 eli'));
      expect(find.text('Rename'), findsOneWidget);
      expect(find.text('eli'), findsWidgets, reason: 'its Name, and its row in Heard nearby');
      await _done(t);
      // the live probe list: a pencil on each row; the name it gets shows on it at once
      heardLive();
      await t.pumpWidget(_page(const ProbesLiveView()));
      await t.pump(const Duration(milliseconds: 200));
      final row = find.ancestor(of: find.text(_mac2), matching: find.byType(HeardRow));
      await t.tap(find.descendant(of: row, matching: find.byIcon(Ph.pencilSimple)));
      await rename(t, 'Bea');
      expect(fake.sent, contains('alias 6E:0B:7C:21:9A:03 Bea'));
      expect(find.descendant(of: row, matching: find.text('Bea')), findsOneWidget);
      await _done(t);
    });
  });
}

/// A page that has the hunt watched from the moment it is built, as the foxhunt map does.
class _Watches extends StatefulWidget {
  const _Watches(this.h);
  final FoxHunt h;
  @override
  State<_Watches> createState() => _WatchesState();
}

class _WatchesState extends State<_Watches> {
  @override
  void initState() {
    super.initState();
    widget.h.watch(true);
  }

  @override
  void dispose() {
    widget.h.watch(false);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => const SizedBox();
}
