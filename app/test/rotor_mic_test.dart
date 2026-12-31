// Drones > Rotor mic on the Recon's microphone and its own detector (lib/data/rotor_mic.dart):
// Listen switches the Recon's microphone on (`mic on`) and asks how it is (`mic`); its answers
// (MIC {state, level, rotor}) through the Recon's own parser become the level, the mark and one
// detection per rotor the Recon marks, kept on the phone and deleted off it; Listen off switches
// the Recon's microphone off. An OUI SPY (no microphone) is asked nothing. The phone's own
// microphone is never used.
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/mic_live.dart';
import 'package:ouispy_mesh/data/usb_link.dart' show ConsoleDemux;
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/rotor_mic.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/rotor_mic_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'mcp_fixtures.dart';

/// The Recon's answer to `mic`, as mic.cpp prints it (the parts the app reads).
String mic({String state = 'run', double level = -42, Map<String, dynamic>? rotor}) =>
    'MIC ${jsonEncode({'state': state, 'who': 2, 'rate': 32000, 'level': level, 'peak': level + 10, 'rotor': rotor, 'err': ''})}';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  late List<String> asked;

  setUp(() async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    final mesh = LocalMesh(m, FakeLink());
    mesh.c
      ..device = 'recon'
      ..link = Link.up;
    Board.I.attach(mesh);
    Board.I.family = BoardFamily.recon;
    asked = [];
    final r = RotorMic.I;
    r.ask = (l) async {
      asked.add(l);
      return true;
    };
    await r.load();
    await r.listen(false);
    for (final d in [...r.dets]) {
      await r.forget(d);
    }
    asked.clear();
  });
  tearDown(() {
    Board.I.detach();
    Board.I.reset();
  });

  test("Listen: the Recon's microphone on, asked how it is; its mark becomes one detection, kept and deleted", () async {
    final r = RotorMic.I;
    final heard = <RotorDet>[];
    r.onNew = heard.add;
    expect(r.supported, isTrue);
    await r.listen(true);
    expect(asked, ['mic on', 'mic'], reason: 'its microphone on, then how it is');

    // listening, nothing marked
    Board.I.feed(mic(level: -48));
    expect(r.running, isTrue);
    expect(r.level, -48);
    expect(r.mark.on, isFalse);
    expect(r.dets, isEmpty);

    // the Recon marks a rotor: one detection, live
    Board.I.feed(mic(level: -31, rotor: {'hz': 182.4, 'harm': 7, 'rise': 21.5, 'for': 1500}));
    expect(r.mark.on, isTrue);
    expect(r.mark.hz, 182.4);
    expect(heard, hasLength(1));
    final d = r.dets.single;
    expect(d.hz, 182.4);
    expect(d.harmonics, 7);
    expect(r.isLive(d), isTrue);
    expect(d.end - d.start, closeTo(1.5, 0.05));

    // it holds on: the same detection, longer
    Board.I.feed(mic(level: -30, rotor: {'hz': 183.0, 'harm': 8, 'rise': 23.0, 'for': 3500}));
    expect(heard, hasLength(1), reason: 'the same rotor');
    expect(r.dets.single, same(d));
    expect(d.harmonics, 8);
    expect(d.end - d.start, closeTo(3.5, 0.2));

    // its mark goes: over, kept on the phone
    Board.I.feed(mic(level: -50));
    expect(r.mark.on, isFalse);
    expect(r.isLive(d), isFalse);
    await Future<void>.delayed(Duration.zero);
    final p = await SharedPreferences.getInstance();
    final kept = jsonDecode(p.getString('rotor.dets.v1')!) as List;
    expect(RotorDet.fromJson(kept.single)!.hz, closeTo(183.0, 0.1));

    // Listen off: the Recon's microphone off
    asked.clear();
    await r.listen(false);
    expect(asked, ['mic off']);
    expect(r.running, isFalse);

    // deleted off the phone
    await r.forget(d);
    expect(r.dets, isEmpty);
    expect(p.getString('rotor.dets.v1'), '[]');
  });

  test("a Recon that answers its microphone is off is switched on again (a reconnect, a restart)", () async {
    final r = RotorMic.I;
    await r.listen(true);
    Board.I.feed(mic(state: 'off'));
    expect(r.running, isFalse);
    expect(r.state, contains('starting'));
    asked.clear();
    // the next ask: on again first
    await r.listen(true);
    expect(asked.first, 'mic on');
  });

  test("Listen on before the Recon links: it is asked to listen the moment it links, before it is named", () async {
    final r = RotorMic.I;
    final mesh = LocalMesh(App.I.m, FakeLink());
    Board.I.detach();
    Board.I.reset();
    expect(r.supported, isFalse, reason: 'no board');
    await r.listen(true);
    expect(asked, isEmpty, reason: 'no board to ask');
    Board.I.attach(mesh); // its family not known yet: a Recon is named a moment after it links
    expect(Board.I.family, BoardFamily.unknown);
    expect(r.supported, isTrue, reason: 'never greyed out waiting for its name');
    expect(asked, ['mic on', 'mic']);
    // it goes: the mark and the level go with it, and Listen stays on for when it is back
    Board.I.feed(mic(rotor: {'hz': 180.0, 'harm': 6, 'rise': 20.0, 'for': 1600}));
    expect(r.mark.on, isTrue);
    Board.I.detach();
    Board.I.reset();
    expect(r.mark.on, isFalse);
    expect(r.running, isFalse);
    expect(r.listening, isTrue);
  });

  testWidgets('the switch follows the board: greyed with none, live the moment a board links, greyed for an OUI SPY', (t) async {
    final r = RotorMic.I;
    Board.I.detach();
    Board.I.reset();
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: SingleChildScrollView(child: RotorMicPanel()))));
    Switch sw() => t.widget<Switch>(find.byKey(const ValueKey('rotor-listen')));
    expect(sw().onChanged, isNull, reason: 'no board: greyed out');
    expect(find.text('Connect the Recon to listen'), findsOneWidget);
    Board.I.attach(LocalMesh(App.I.m, FakeLink()));
    await t.pump();
    expect(sw().onChanged, isNotNull, reason: 'a board linked: the switch works at once');
    Board.I.feed('TLM {"v":1,"id":"49709C","role":"solo","kind":"reconblue","nodes":[]}');
    await t.pump();
    expect(Board.I.family, BoardFamily.recon);
    expect(sw().onChanged, isNotNull);
    Board.I.detach();
    Board.I.reset();
    Board.I.attach(LocalMesh(App.I.m, FakeLink()));
    Board.I.feed('TLM {"v":1,"id":"A1B2C3","role":"solo","kind":"detector","nodes":[]}');
    await t.pump();
    expect(Board.I.family, BoardFamily.ouispy);
    expect(sw().onChanged, isNull, reason: 'an OUI SPY has no microphone');
    expect(find.textContaining('An OUI SPY has no microphone'), findsOneWidget);
    expect(r.listening, isFalse);
    Board.I.detach();
    Board.I.reset();
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 5));
  });

  test("the live view: the Recon streams while the panel shows and Listen is on; its rows land, out of the console", () async {
    final r = RotorMic.I;
    var now = 1000.0;
    r.clock = () => now;
    addTearDown(() => r.clock = () => DateTime.now().millisecondsSinceEpoch / 1000);
    r.view(true);
    expect(asked, isEmpty, reason: 'Listen off: nothing streams');
    await r.listen(true);
    expect(asked, containsAllInOrder(['mic on', 'mic', 'mic live ${RotorMic.leaseFor} 6000 bin']));
    asked.clear();
    now += 2;
    r.setSpan(3000);
    expect(asked, ['mic live ${RotorMic.leaseFor} 3000 bin'], reason: 'a new span asked at once');
    // its rows: a MICW line with a waveform and a rotor
    final live = Board.I.ctl.micLive;
    final codes = List<int>.generate(160, (i) => i == 24 ? 120 : 80);
    final wave = <int>[for (var i = 0; i < 128; i++) ...[(-60) & 0xff, 60]];
    final before = Board.I.lines.length;
    Board.I.feed('MICW ${jsonEncode({'seq': 1, 'span': 3000, 'n': 160, 'fl': 80, 'lv': -41.5, 'd': base64Encode(codes), 'w': base64Encode(wave), 'rot': 180.5, 'hm': 7})}');
    expect(live.rows, hasLength(1));
    expect(live.rows.first.d[24], 120);
    expect(live.rows.first.floor, 80);
    expect(live.span, 3000);
    expect(live.wave![0], -60);
    expect(live.wave![1], 60);
    expect(live.rotHz, 180.5);
    expect(live.rotMask, 7);
    expect(Board.I.lines.length, before, reason: 'live rows stay out of the console history');
    // asked again every few seconds while it shows
    asked.clear();
    now += RotorMic.leaseS + 0.1;
    await r.listen(true);
    expect(asked, contains('mic live ${RotorMic.leaseFor} 3000 bin'));
    // the panel goes: stopped
    asked.clear();
    r.view(false);
    expect(asked, ['mic live 0']);
    r.view(true);
    asked.clear();
    await r.listen(false);
    expect(asked, containsAllInOrder(['mic live 0', 'mic off']));
    r.view(false);
    r.setSpan(6000);
  });

  test('the binary live view: every row and the waveform off the link, checked; FPV never sees them', () async {
    expect(micCrc16('123456789'.codeUnits, 0, 9), 0x29B1, reason: 'CRC-16/CCITT-FALSE, as link_proto.h');
    final live = Board.I.ctl.micLive;
    var t = 100.0;
    live.clock = () => t;
    ConsoleDemux.onMic = live.packet;
    addTearDown(() => ConsoleDemux.onMic = null);
    final fpv = <List<int>>[], lines = <String>[];
    final demux = ConsoleDemux(lines.add, fpv.add);
    List<int> pkt(int a, int b, List<int> payload) {
      final p = [0xA5, 0x5A, 0x30, a, b, payload.length, ...payload];
      final c = micCrc16(p, 2, 4 + payload.length);
      return [...p, c & 0xff, c >> 8];
    }
    final before = live.received;
    // a row: span 6000, floor 70, -41 dBFS, a rotor at 182.5 Hz with harmonics 1-3, then 160 codes
    final codes = List<int>.generate(160, (i) => i == 5 ? 130 : 72);
    final row = pkt(1, 7, [1, 6000 & 0xff, 6000 >> 8, 70, (-41) & 0xff, 1825 & 0xff, 1825 >> 8, 7, 0, 0, ...codes]);
    final wave = pkt(2, 7, [1, for (var i = 0; i < 96; i++) ...[(-50) & 0xff, 50]]);
    // a text line, the row, a waveform and a text line again, in one burst as Bluetooth gives them
    demux.feed([...'MIC {"state":"run"}\n'.codeUnits, ...row, ...wave, ...'OK mic on\n'.codeUnits]);
    expect(lines, ['MIC {"state":"run"}', 'OK mic on'], reason: 'the text around them unharmed');
    expect(fpv, isEmpty, reason: "the mic's packets are not FPV's");
    expect(live.received, before + 1);
    expect(live.rows.first.d, codes);
    expect(live.rows.first.floor, 70);
    expect(live.span, 6000);
    expect(live.level, -41);
    expect(live.rotHz, 182.5);
    expect(live.rotMask, 7);
    expect(live.wave, hasLength(192));
    expect(live.wave![0], -50);
    expect(live.wave![1], 50);
    // rows at 16 a second: the rate follows
    for (var i = 0; i < 40; i++) {
      t += 0.064;
      demux.feed(row);
    }
    expect(live.rowRate, closeTo(15.6, 1.5));
    // a bad checksum: dropped, nothing else
    final bad = List<int>.of(row)..[20] ^= 0x55;
    final n = live.received;
    demux.feed(bad);
    expect(live.received, n);
    expect(fpv, isEmpty);
  });

  test('an OUI SPY has no microphone: asked nothing, greyed out', () async {
    Board.I.family = BoardFamily.ouispy;
    final r = RotorMic.I;
    expect(r.supported, isFalse);
    await r.listen(true);
    expect(asked, isEmpty);
    await r.listen(false);
    expect(asked, isEmpty, reason: 'nothing to switch off either');
  });
}
