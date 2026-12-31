// SIGGEN from the phone (siggen.dart, siggen_view.dart): the frequency steps across the gap
// between the SDR's two ranges as the Recon's do, the channel grids and presets, the SIGGEN line
// as the Recon prints it, the verbs the page sends, its STOP on leaving, the MCP gate on START,
// the Devices tab's module bar fitting all eight, and SIGGEN as the SDR's TX (sdr_module.dart):
// the SDR's hold on the C5 let go at once for it, and taken back on RX.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/mcp_app_tools.dart';
import 'package:ouispy_mesh/data/sdr.dart';
import 'package:ouispy_mesh/data/siggen.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/devices_view.dart' show devicesTabs;
import 'package:ouispy_mesh/views/sdr_module.dart';
import 'package:ouispy_mesh/views/pluto_direct.dart';
import 'package:ouispy_mesh/views/siggen_view.dart';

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

  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

/// A SIGGEN line as the Recon prints it ([over] on top of a carrier at 2437, off).
String sgLine(Map<String, Object> over) {
  final j = <String, Object>{
    'ev': 'state',
    'why': '',
    'open': 1,
    'want': 0,
    'state': 'off',
    'kind': 'carrier',
    'ch': 6,
    'mhz': 2437,
    'att': 15,
    'attmax': 15,
    'rate': '',
    'gap': '',
    'wave': 'steady',
    'width': 20,
    'period': 1000,
    'duty': 50,
    'pattern': '',
    'lo': 2437,
    'hi': 2437,
    'seq': 3,
    'c5': {'tx': 0, 'seq': 0, 'kind': '', 'ch': -1, 'mhz': 0, 'att': 0, 'wave': '', 'lo': 0, 'hi': 0, 'rt': 0, 'off': 0, 'pw': 0, 'err': '', 'sg': 1},
    ...over,
  };
  String enc(Object v) => switch (v) {
    String s => '"$s"',
    Map m => '{${[for (final e in m.entries) '"${e.key}":${enc(e.value as Object)}'].join(',')}}',
    _ => '$v',
  };
  return 'SIGGEN ${enc(j)}';
}

void main() {
  group('where', () {
    test('steps go straight across the gap, as the Recon tunes, and stop at the ends', () {
      expect(siggenStep(2715, 1), 4730);
      expect(siggenStep(4730, -1), 2715);
      expect(siggenStep(2710, 10), 4734); // 5 to 2715, 1 across, 4 on
      expect(siggenStep(4734, -10), 2710);
      expect(siggenStep(2700, 100), 4814);
      expect(siggenStep(4800, -100), 2686);
      expect(siggenStep(2437, 1), 2438);
      expect(siggenStep(2095, -1), 2095);
      expect(siggenStep(2100, -100), 2095);
      expect(siggenStep(6000, 1), 6000);
      expect(siggenStep(5950, 100), 6000);
      // every step lands inside the ranges, and one back undoes one forward away from the ends
      for (var f = siggenLo24; f <= siggenHi5; f = f == siggenHi24 ? siggenLo5 : f + 1) {
        for (final d in const [1, 10, 100]) {
          final up = siggenStep(f, d);
          expect(siggenMhzOk(up), isTrue, reason: '$f + $d');
          if (up - f == d || (f <= siggenHi24 && up >= siggenLo5)) {
            if (siggenStep(up, -d) != f && up != siggenHi5) fail('$f + $d = $up, back ${siggenStep(up, -d)}');
          }
        }
      }
    });

    test('a frequency in the gap or past the ends is held at the nearest edge', () {
      expect(siggenClamp(3000), 2715);
      expect(siggenClamp(4500), 4730);
      expect(siggenClamp(100), 2095);
      expect(siggenClamp(7000), 6000);
      expect(siggenMhzOk(2716), isFalse);
      expect(siggenMhzOk(4729), isFalse);
      expect(siggenMhzOk(4730), isTrue);
    });

    test("Wi-Fi's and Bluetooth's channel grids", () {
      expect(siggenWifiMhz(1), 2412);
      expect(siggenWifiMhz(13), 2472);
      expect(siggenWifiMhz(14), 2484);
      expect(siggenWifiMhz(36), 5180);
      expect(siggenWifiMhz(177), 5885);
      expect(siggenWifiChAt(2437), 6);
      expect(siggenWifiChAt(2440), isNull);
      expect(siggenBleCh.length, 40);
      expect(siggenBleCh.toSet().length, 40);
      final f = [for (final n in siggenBleCh) siggenBleMhz(n)];
      expect(f.first, 2402);
      expect(f.last, 2480);
      for (var i = 1; i < f.length; i++) {
        expect(f[i] - f[i - 1], 2);
      }
      expect(siggenBleMhz(37), 2402);
      expect(siggenBleMhz(0), 2404);
      expect(siggenBleMhz(10), 2424);
      expect(siggenBleMhz(38), 2426);
      expect(siggenBleMhz(11), 2428);
      expect(siggenBleMhz(36), 2478);
      expect(siggenBleChAt(2440), 17);
      expect(siggenBleChAt(2441), isNull);
    });

    test('the presets: all inside the ranges; the Bluetooth kinds get those on a BLE channel', () {
      expect(siggenPresets.length, 24);
      for (final (n, m) in siggenPresets) {
        expect(siggenMhzOk(m), isTrue, reason: n);
      }
      expect(siggenPresetsFor('carrier').length, 24);
      expect(siggenPresetsFor('wifi').length, 24);
      expect([for (final (n, _) in siggenPresetsFor('ble')) n], ['BLE 37', 'BLE 38', 'BLE 39', 'WI-FI 1', 'WI-FI 11']);
      expect(siggenPresetsFor('btcarrier'), siggenPresetsFor('ble'));
    });

    test("Wi-Fi's rates where it sends: 802.11b on the 2.4 GHz path only, nothing else on channel 14", () {
      expect(siggenWifiRatesAt(2437, 6).length, 20);
      expect(siggenWifiRatesAt(2600, 0).length, 20);
      expect(siggenWifiRatesAt(5180, 36), isNot(contains('1M')));
      expect(siggenWifiRatesAt(5180, 36).length, 16);
      expect(siggenWifiRatesAt(4800, 0).first, '6M');
      expect(siggenWifiRatesAt(2484, 14), ['1M', '2M', '5.5M', '11M']);
    });
  });

  group('the Recon\'s lines', () {
    late Board b;
    setUp(() {
      b = Board(clock: () => 1000);
      b.attach(FakeBackend());
    });

    test('a SIGGEN line, read whole', () {
      b.feed(
        sgLine({
          'ev': 'onair',
          'want': 1,
          'state': 'on',
          'kind': 'carrier',
          'ch': 0,
          'mhz': 2440,
          'att': 6,
          'wave': 'sine',
          'width': 20,
          'period': 200,
          'duty': 50,
          'lo': 2430,
          'hi': 2450,
          'c5': {
            'tx': 1,
            'seq': 3,
            'kind': 'carrier',
            'ch': 0,
            'mhz': 2440,
            'att': 6,
            'wave': 'sine',
            'lo': 2430,
            'hi': 2450,
            'rt': 850,
            'off': -4,
            'pw': 24,
            'err': '',
            'sg': 1,
          },
        }),
      );
      final s = b.ctl.siggen;
      expect(s.heard, isTrue);
      expect(s.count, 1);
      expect(s.onAir, isTrue);
      expect(s.want, isTrue);
      expect(s.open, isTrue);
      expect(s.kind, 'carrier');
      expect(s.mhz, 2440);
      expect(s.att, 6);
      expect(s.attMax, 15);
      expect(s.wave, 'sine');
      expect((s.width, s.period, s.duty, s.lo, s.hi), (20, 200, 50, 2430, 2450));
      expect(s.c5Tx, isTrue);
      expect(s.c5Sg, 1);
      expect(s.c5Rt, 850);
      expect(s.onAirText, 'SINE 2430-2450 MHZ');
      // and it proves nothing about the board's mode
      expect(b.modeId, isEmpty);
    });

    test('what the ON AIR bar names', () {
      b.feed(
        sgLine({
          'state': 'on',
          'c5': {'tx': 1, 'kind': 'carrier', 'mhz': 2437, 'wave': 'steady', 'sg': 1},
        }),
      );
      expect(b.ctl.siggen.onAirText, 'CARRIER 2437 MHZ');
      b.feed(
        sgLine({
          'state': 'on',
          'kind': 'wifi',
          'rate': '6M',
          'gap': 'none',
          'c5': {'tx': 1, 'kind': 'wifi', 'mhz': 5180, 'sg': 1},
        }),
      );
      expect(b.ctl.siggen.onAirText, 'WI-FI PACKETS 5180 MHZ');
      expect(b.ctl.siggen.rateId, '6M');
      expect(b.ctl.siggen.gap, 'none');
      b.feed(
        sgLine({
          'state': 'on',
          'kind': 'carrier',
          'wave': 'pulse',
          'c5': {'tx': 1, 'kind': 'carrier', 'mhz': 5800, 'wave': 'pulse', 'sg': 1},
        }),
      );
      expect(b.ctl.siggen.onAirText, 'PULSE 5800 MHZ');
      // the moving waveforms name the band they cover
      for (final w in ['square', 'sine', 'sawtooth', 'triangle', 'hop']) {
        b.feed(
          sgLine({
            'state': 'on',
            'wave': w,
            'lo': 2427,
            'hi': 2447,
            'c5': {'tx': 1, 'kind': 'carrier', 'mhz': 2437, 'wave': w, 'lo': 2427, 'hi': 2447, 'sg': 1},
          }),
        );
        expect(b.ctl.siggen.onAirText, '${w.toUpperCase()} 2427-2447 MHZ');
      }
    });

    test('BT packets: the rate word from its name, the pattern', () {
      b.feed(sgLine({'kind': 'ble', 'ch': 37, 'mhz': 2402, 'att': 45, 'attmax': 45, 'rate': 'S8 125K', 'pattern': '00001111', 'wave': ''}));
      final s = b.ctl.siggen;
      expect(s.rateId, 's8');
      expect(s.pattern, '00001111');
      expect(s.ch, 37);
      expect(s.attMax, 45);
    });

    test('a firmware from before the waveforms: duty for the gap, the least power from the kind', () {
      b.feed(
        'SIGGEN {"ev":"state","why":"","open":1,"want":0,"state":"off","kind":"wifi","ch":6,"mhz":2437,"att":16,"rate":"6M","duty":"full","seq":2,'
        '"c5":{"tx":0,"seq":0,"kind":"","ch":-1,"mhz":0,"att":0,"off":0,"pw":0,"err":"","sg":1}}',
      );
      final s = b.ctl.siggen;
      expect(s.gap, 'none');
      expect(s.duty, 0); // Wi-Fi's old duty word is no pulse
      expect(s.attMax, 16);
      expect(s.wave, isEmpty);
    });

    test('a fail says why until the next start; the replies are kept', () {
      b.feed(sgLine({'ev': 'fail', 'why': 'SIGGEN OFF: FPV HAS THE C5'}));
      expect(b.ctl.siggen.failWhy, 'SIGGEN OFF: FPV HAS THE C5');
      b.feed(sgLine({'ev': 'state'}));
      expect(b.ctl.siggen.failWhy, 'SIGGEN OFF: FPV HAS THE C5');
      b.feed(sgLine({'ev': 'start', 'want': 1, 'state': 'starting'}));
      expect(b.ctl.siggen.failWhy, isEmpty);
      expect(b.ctl.siggen.starting, isTrue);

      b.feed('OK siggen mhz 2440');
      expect(b.ctl.siggen.reply, 'OK siggen mhz 2440');
      expect(b.ctl.siggen.replyErr, isFalse);
      b.feed('ERR siggen power: max, min or 0-15 dB under the most');
      expect(b.ctl.siggen.replyErr, isTrue);
      expect(b.ctl.siggen.replies, 2);
      b.feed('ERR usage: siggen [open|start|stop|kind ...]');
      expect(b.ctl.siggen.replies, 3);
      // another verb's reply is not SIGGEN's
      b.feed('OK sdr freq 2440');
      expect(b.ctl.siggen.replies, 3);
    });

    test('the verbs', () {
      expect(SiggenCmd.status, 'siggen');
      expect(SiggenCmd.mhz(4730), 'siggen mhz 4730');
      expect(SiggenCmd.preset('B1 / B66'), 'siggen preset b1/b66');
      expect(SiggenCmd.preset('4.9 SAFETY'), 'siggen preset 4.9safety');
      expect(SiggenCmd.power(0), 'siggen power max');
      expect(SiggenCmd.power(12), 'siggen power 12');
      expect(SiggenCmd.pattern('00001111'), 'siggen pattern 00001111');
      expect(SiggenCmd.gap('100ms'), 'siggen gap 100ms');
      expect(SiggenCmd.wave('sawtooth'), 'siggen wave sawtooth');
      expect(SiggenCmd.width(40), 'siggen width 40');
      expect(SiggenCmd.period(2000), 'siggen period 2000');
      expect(SiggenCmd.duty(25), 'siggen duty 25');
    });

    test('the waveforms, their numbers, and what each one does in a line', () {
      expect([for (final (_, l) in siggenWaves) l], ['Steady', 'Pulse', 'Square', 'Sine', 'Sawtooth', 'Triangle', 'Hop']);
      expect(
        [
          for (final (w, _) in siggenWaves)
            if (siggenWaveMoves(w)) w,
        ],
        ['square', 'sine', 'sawtooth', 'triangle', 'hop'],
      );
      expect(siggenWidths, [2, 4, 10, 20, 40, 80, 160]);
      expect(siggenPeriods, [20, 50, 100, 200, 500, 1000, 2000, 5000]);
      expect(siggenDuties, [10, 25, 50, 75, 90]);
      expect([for (final p in siggenPeriods) siggenPeriodText(p)], ['20 ms', '50 ms', '100 ms', '200 ms', '500 ms', '1 s', '2 s', '5 s']);
      String say(String w, {int period = 1000, int duty = 50}) => siggenWaveText(w, mhz: 2437, lo: 2427, hi: 2447, width: 20, period: period, duty: duty);
      expect(say('sine'), 'The frequency follows a sine between 2427 and 2447 MHz, once a second.');
      expect(say('sine', period: 200), 'The frequency follows a sine between 2427 and 2447 MHz, once every 200 ms.');
      expect(say('square', period: 2000), 'The frequency jumps between 2427 and 2447 MHz and back, once every 2 s.');
      expect(say('sawtooth'), 'The frequency ramps up from 2427 to 2447 MHz and drops back, once a second.');
      expect(say('triangle', period: 500), 'The frequency ramps up and down between 2427 and 2447 MHz, once every 500 ms.');
      expect(say('hop', period: 100), 'A random whole MHz between 2427 and 2447 MHz, a new one every 100 ms.');
      expect(say('hop'), 'A random whole MHz between 2427 and 2447 MHz, a new one every second.');
      expect(
        siggenWaveText('pulse', mhz: 2437, lo: 2437, hi: 2437, width: 20, period: 1000, duty: 25),
        'The carrier at 2437 MHz keyed on and off: on 250 ms, off 750 ms, 25% of the time.',
      );
      expect(siggenWaveText('steady', mhz: 2437, lo: 2437, hi: 2437, width: 20, period: 1000, duty: 50), 'One unmodulated carrier at 2437 MHz.');
      // a line without the band: said from the width
      expect(
        siggenWaveText('sine', mhz: 2437, lo: 0, hi: 0, width: 20, period: 1000, duty: 50),
        'The frequency follows a sine 20 MHz wide round 2437 MHz, once a second.',
      );
    });
  });

  test("over MCP, START needs IRREVERSIBLE as the Recon holds it; the state needs nothing", () {
    expect(reconCommandNeeds('siggen'), <String>{});
    expect(reconCommandNeeds('siggen start'), {'control', 'danger'});
    expect(reconCommandNeeds('SIGGEN  Start'), {'control', 'danger'});
    expect(reconCommandNeeds('siggen stop'), {'control'});
    expect(reconCommandNeeds('siggen mhz 2437'), {'control'});
    expect(reconCommandNeeds('siggen open'), {'control'});
  });

  group('the module bar', () {
    Widget bar(int value, double width, {ValueChanged<int>? tap}) => MaterialApp(
      theme: buildTheme(),
      home: Scaffold(
        backgroundColor: C.bg,
        body: Align(
          alignment: Alignment.topLeft,
          child: SizedBox(
            width: width,
            child: Seg<int>(stacked: true, items: devicesTabs, value: value, onChanged: tap ?? (_) {}),
          ),
        ),
      ),
    );

    testWidgets('no SigGen of its own: SIGGEN is the SDR\'s TX', (t) async {
      expect(devicesTabs.map((e) => e.$2).toList(), ['Feed', 'Detect', 'Wardrive', 'Hunt', 'SDR', 'Cell', 'Sensors', 'PCAP']);
      await t.pumpWidget(bar(6, 2000));
      expect(find.text('SIGGEN'), findsNothing);
      expect(find.text('SDR'), findsOneWidget);
    });

    testWidgets('all eight fit on a phone and on a wide window: no scrolling, the marks 20 px, nothing past its cell', (t) async {
      for (final w in [328.0, 343.0, 380.0, 900.0]) {
        await t.pumpWidget(bar(0, w));
        await t.pump();
        expect(find.byType(Scrollable), findsNothing, reason: '$w');
        final whole = t.getRect(find.byType(Seg<int>));
        for (final (_, l) in devicesTabs) {
          final cell = t.getRect(find.ancestor(of: find.text(l.toUpperCase()), matching: find.byType(GestureDetector)).first);
          expect(cell.left, greaterThanOrEqualTo(whole.left - 0.5), reason: '$w $l');
          expect(cell.right, lessThanOrEqualTo(whole.right + 0.5), reason: '$w $l');
          final text = t.getRect(find.text(l.toUpperCase()));
          expect(text.left, greaterThanOrEqualTo(cell.left - 0.5), reason: '$w $l: the label inside its cell');
          expect(text.right, lessThanOrEqualTo(cell.right + 0.5), reason: '$w $l: the label inside its cell');
        }
        // the marks at 20 (a creature a touch larger, icons.dart labelMark): the owl is Sensors'
        final owl = find.byWidgetPredicate((w) => w is Image && w.image is AssetImage && (w.image as AssetImage).assetName == 'assets/art/marker-owl.png');
        expect(t.getSize(owl), const Size(22, 22), reason: '$w: the marks at 20');
        expect(find.byIcon(Ph.thermometer), findsNothing, reason: '$w');
        expect(t.takeException(), isNull, reason: '$w: nothing overflows');
      }
    });

    testWidgets('a tap picks', (t) async {
      final picked = <int>[];
      await t.pumpWidget(bar(0, 343, tap: picked.add));
      await t.tap(find.text('SENSORS'));
      await t.tap(find.text('PCAP'));
      expect(picked, [5, 4]);
    });
  });

  group('the page', () {
    late Board b;
    late FakeBackend fake;

    Future<void> open(WidgetTester t) async {
      t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
      t.view.devicePixelRatio = 2.625;
      addTearDown(t.view.reset);
      b = Board(clock: () => 1000);
      fake = FakeBackend();
      b.attach(fake);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: Scaffold(body: SiggenView(board: b)),
        ),
      );
      await t.pump();
    }

    String? mhz(WidgetTester t) => t.widget<Text>(find.byKey(const ValueKey('siggen-mhz'))).data;

    /// The page gone, and the board's coalesced redraw run out.
    Future<void> close(WidgetTester t) async {
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(milliseconds: 300));
      b.detach();
    }

    Finder page() => find.descendant(of: find.byType(ListView), matching: find.byType(Scrollable)).first;

    testWidgets('asks for the state, shows the Recon\'s, steps the frequency as one retune', (t) async {
      await open(t);
      expect(fake.sent, ['siggen']);
      b.feed(sgLine({}));
      await t.pump();
      expect(mhz(t), '2437');
      expect(find.text('WI-FI CH 6'), findsOneWidget);
      expect(find.text('OFF'), findsOneWidget);
      expect(find.text('START'), findsOneWidget);
      // three +1 taps: one retune, to 2440
      for (var i = 0; i < 3; i++) {
        await t.tap(find.text('+1'));
        await t.pump(const Duration(milliseconds: 100));
      }
      expect(mhz(t), '2440'); // on the page at once
      expect(fake.sent.where((l) => l.startsWith('siggen mhz')), isEmpty);
      await t.pump(siggenStepWait);
      expect(fake.sent.where((l) => l.startsWith('siggen mhz')).toList(), ['siggen mhz 2440']);
      b.feed('OK siggen mhz 2440');
      b.feed(sgLine({'ch': 0, 'mhz': 2440, 'lo': 2440, 'hi': 2440}));
      await t.pump();
      expect(mhz(t), '2440');
      expect(find.text('BLE 17'), findsOneWidget);
      await close(t);
    });

    testWidgets('+100 from the top of 2.4 goes on at 4730 and up', (t) async {
      await open(t);
      b.feed(sgLine({'ch': 0, 'mhz': 2700}));
      await t.pump();
      await t.tap(find.text('+100'));
      await t.pump(siggenStepWait);
      expect(fake.sent.last, 'siggen mhz 4814');
      await close(t);
    });

    testWidgets('START sends at once, no popup; on the air the bar is red with STOP; leaving stops it', (t) async {
      await open(t);
      b.feed(sgLine({}));
      await t.pump();
      await t.tap(find.text('START'));
      await t.pump();
      expect(fake.sent.last, 'siggen start');
      expect(find.byType(AlertDialog), findsNothing, reason: 'no question first');
      b.feed(sgLine({'ev': 'start', 'want': 1, 'state': 'starting'}));
      await t.pump();
      expect(find.text('STARTING'), findsOneWidget);
      expect(find.text('STOP'), findsOneWidget);
      b.feed(
        sgLine({
          'ev': 'onair',
          'want': 1,
          'state': 'on',
          'c5': {'tx': 1, 'kind': 'carrier', 'mhz': 2437, 'sg': 1},
        }),
      );
      await t.pump();
      expect(find.text('ON AIR'), findsOneWidget);
      expect(find.text('CARRIER 2437'), findsOneWidget); // its MHz the readout's
      // STOP stops it
      await t.tap(find.text('STOP'));
      await t.pump();
      expect(fake.sent.last, 'siggen stop');
      // started again, then the page left: stopped
      b.feed(sgLine({'ev': 'stop', 'want': 0, 'state': 'off'}));
      await t.pump();
      await t.tap(find.text('START'));
      await t.pumpAndSettle();
      expect(find.byType(AlertDialog), findsNothing);
      expect(fake.sent.last, 'siggen start');
      b.feed(
        sgLine({
          'ev': 'onair',
          'want': 1,
          'state': 'on',
          'c5': {'tx': 1, 'kind': 'carrier', 'mhz': 2437, 'sg': 1},
        }),
      );
      await t.pump();
      fake.sent.clear();
      await close(t);
      expect(fake.sent, ['siggen stop']);
    });

    testWidgets('the kinds: Wi-Fi shows its rates and gaps; BT packets its rates, patterns and BLE steps', (t) async {
      await open(t);
      b.feed(sgLine({'kind': 'wifi', 'ch': 36, 'mhz': 5180, 'att': 16, 'attmax': 16, 'rate': '6M', 'gap': '1ms', 'wave': ''}));
      await t.pump();
      // the rate is a pick: at 5 GHz no 802.11b
      await t.tap(find.byKey(const ValueKey('siggen-rate')));
      await t.pumpAndSettle();
      expect(find.text('54M'), findsOneWidget);
      expect(find.text('1M'), findsNothing); // no 802.11b at 5 GHz
      await t.tap(find.text('54M'));
      await t.pumpAndSettle();
      expect(fake.sent.last, 'siggen rate 54M');
      await t.scrollUntilVisible(find.text('100 MS'), 200, scrollable: page());
      await t.tap(find.text('100 MS'));
      await t.pump();
      expect(fake.sent.last, 'siggen gap 100ms');
      b.feed(sgLine({'kind': 'ble', 'ch': 37, 'mhz': 2402, 'att': 45, 'attmax': 45, 'rate': '1M', 'pattern': 'prbs9', 'wave': ''}));
      await t.pump();
      await t.scrollUntilVisible(find.text('00001111'), 200, scrollable: page());
      await t.tap(find.text('00001111'));
      await t.pump();
      expect(fake.sent.last, 'siggen pattern 00001111');
      await t.scrollUntilVisible(find.text('CH +'), -200, scrollable: page());
      await t.tap(find.text('CH +'));
      await t.pump();
      expect(fake.sent.last, 'siggen ch 0'); // 37 (2402), then data channel 0 (2404)
      await close(t);
    });

    testWidgets('the carrier: WAVE and what it does; WIDTH for the moving ones, DUTY for pulse, PERIOD for all but steady', (t) async {
      await open(t);
      Finder label(String l) => find.text(l.toUpperCase());
      b.feed(sgLine({}));
      await t.pump();
      await t.scrollUntilVisible(find.text('SAWTOOTH'), 200, scrollable: page());
      expect(find.text('One unmodulated carrier at 2437 MHz.'), findsOneWidget);
      expect(label('Width, MHz'), findsNothing);
      expect(label('Duty, the part on'), findsNothing);
      expect(label('Period, a whole cycle'), findsNothing);
      await t.tap(find.text('SAWTOOTH'));
      await t.pump();
      expect(fake.sent.last, 'siggen wave sawtooth');

      // a sine, as the Recon then says: its width and period, and the line saying what it does
      b.feed(sgLine({'wave': 'sine', 'width': 20, 'period': 1000, 'lo': 2427, 'hi': 2447}));
      await t.pump();
      expect(find.text('The frequency follows a sine between 2427 and 2447 MHz, once a second.'), findsOneWidget);
      expect(label('Width, MHz'), findsOneWidget);
      expect(label('Duty, the part on'), findsNothing);
      await t.scrollUntilVisible(find.text('5 S'), 200, scrollable: page());
      expect(label('Period, a whole cycle'), findsOneWidget);
      await t.tap(find.text('40'));
      await t.pump();
      expect(fake.sent.last, 'siggen width 40');
      await t.tap(find.text('200 MS'));
      await t.pump();
      expect(fake.sent.last, 'siggen period 200');

      // a hop: the period is the time on each frequency
      b.feed(sgLine({'wave': 'hop', 'width': 40, 'period': 200, 'lo': 2417, 'hi': 2457}));
      await t.pump();
      expect(label('Period, on each frequency'), findsOneWidget);
      expect(find.text('A random whole MHz between 2417 and 2457 MHz, a new one every 200 ms.'), findsOneWidget);

      // a pulse: its duty, no width
      b.feed(sgLine({'wave': 'pulse', 'period': 1000, 'duty': 50}));
      await t.pump();
      await t.scrollUntilVisible(find.text('25%'), 200, scrollable: page());
      expect(label('Width, MHz'), findsNothing);
      expect(find.text('The carrier at 2437 MHz keyed on and off: on 500 ms, off 500 ms, 50% of the time.'), findsOneWidget);
      await t.tap(find.text('25%'));
      await t.pump();
      expect(fake.sent.last, 'siggen duty 25');
      // the chosen one is not sent again
      final n = fake.sent.length;
      await t.tap(find.text('50%'));
      await t.pump();
      expect(fake.sent.length, n);
      await close(t);
    });

    testWidgets("on a phone the carrier's page fits the SDR's module area with no scrolling, START small in the head", (t) async {
      await open(t);
      b.feed(sgLine({'wave': 'sine', 'width': 20, 'period': 1000, 'lo': 2427, 'hi': 2447}));
      await t.pump();
      // the Devices tab under the app's bars and RX | TX leave about 700 of the phone's 915
      for (final l in ['START', 'CARRIER', '+100', 'PRESETS', 'SAWTOOTH', '160', '5 S']) {
        expect(t.getRect(find.text(l)).bottom, lessThan(700), reason: l);
      }
      final go = t.getSize(find.ancestor(of: find.text('START'), matching: find.byType(Material)).first);
      expect(go.height, lessThanOrEqualTo(32));
      expect(go.width, lessThanOrEqualTo(120)); // the test font is wider than the app's
      expect(t.takeException(), isNull);
      await close(t);
    });

    testWidgets('on the air with a moving waveform: the band, and how long the retunes take', (t) async {
      await open(t);
      b.feed(
        sgLine({
          'ev': 'onair',
          'want': 1,
          'state': 'on',
          'wave': 'triangle',
          'lo': 2427,
          'hi': 2447,
          'c5': {'tx': 1, 'kind': 'carrier', 'mhz': 2437, 'wave': 'triangle', 'lo': 2427, 'hi': 2447, 'rt': 850, 'sg': 1},
        }),
      );
      await t.pump();
      expect(find.text('ON AIR'), findsOneWidget);
      expect(find.text('TRIANGLE 2427-2447'), findsOneWidget);
      expect(find.text('Retunes take up to 850 \u00b5s'), findsOneWidget);
      await close(t);
    });

    testWidgets('no SIGGEN line after asking: the board has no SIGGEN', (t) async {
      await open(t);
      await t.pump(siggenSilentAfter + const Duration(milliseconds: 100));
      expect(find.text('No SIGGEN on this board'), findsOneWidget);
      b.feed(sgLine({}));
      await t.pump();
      expect(find.text('No SIGGEN on this board'), findsNothing);
      await close(t);
    });
  });

  group("the SDR's RX and TX", () {
    late Board b;
    late FakeBackend fake;

    Future<void> open(WidgetTester t) async {
      t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
      t.view.devicePixelRatio = 2.625;
      addTearDown(t.view.reset);
      addTearDown(() => sdrTxPicked.value = false);
      b = Board(clock: () => 1000);
      fake = FakeBackend();
      b.attach(fake);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: Scaffold(body: SdrModule(board: b)),
        ),
      );
      await t.pump();
    }

    /// The module gone, and the session's and the board's timers run out.
    Future<void> close(WidgetTester t) async {
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 6));
      b.detach();
    }

    Future<void> pick(WidgetTester t, String side) async {
      await t.tap(find.descendant(of: find.byKey(const ValueKey('sdr-rxtx')), matching: find.text(side)));
      await t.pump();
      await t.pump(const Duration(milliseconds: 50));
    }

    Future<void> onAir(WidgetTester t) async {
      b.feed(sgLine({'ev': 'onair', 'want': 1, 'state': 'on', 'c5': {'tx': 1, 'kind': 'carrier', 'mhz': 2437, 'sg': 1}}));
      await t.pump();
      expect(find.text('ON AIR'), findsOneWidget);
    }

    testWidgets('Pluto never arms C5 TX and switching back restores C5 RX', (t) async {
      await open(t);
      await pick(t, 'TX');
      await onAir(t);
      await t.tap(find.descendant(of: find.byKey(const ValueKey('sdr-radio')), matching: find.text('PLUTO')));
      await t.pump();
      expect(find.text('PLUTO NANO'), findsOneWidget);
      expect(find.text('Show spectrum on Recon'), findsNothing);
      expect(sdrTxPicked.value, isFalse);
      await pick(t, 'TX');
      expect(find.text('PLUTO TX'), findsOneWidget);
      expect(find.byType(SiggenView), findsNothing);
      await pick(t, 'RX');
      expect(find.text('PLUTO NANO'), findsOneWidget);
      await t.tap(find.descendant(of: find.byKey(const ValueKey('sdr-radio')), matching: find.text('C5')));
      await t.pump();
      expect(find.byKey(const ValueKey('sdr-switch')), findsOneWidget);
      await close(t);
    }, skip: !directPlutoSupported);

    testWidgets("RX first; TX lets the SDR's C5 go at once and opens straight to its controls, with no keepalive while it shows; RX takes the C5 back", (t) async {
      await open(t);
      expect(find.byKey(const ValueKey('sdr-switch')), findsOneWidget, reason: 'the SDR on view');
      expect(find.text('START'), findsNothing);
      expect(fake.sent.where((l) => l.startsWith('siggen')), isEmpty, reason: 'TX hidden: SIGGEN asked nothing');
      // the SDR on (its Turn on) and on view: the C5 held
      await b.sdrSession.setOn(true);
      await t.pump();
      expect(b.sdrSession.gripped, isTrue);
      fake.sent.clear();
      // TX: the spectra stop and the C5 is let go now, not 5 s later; SIGGEN's state asked
      await pick(t, 'TX');
      expect(fake.sent, ['sdr stream off', 'sdr off', 'siggen']);
      expect(b.sdrSession.on, isTrue, reason: 'the session stays on, for RX');
      expect(b.sdrSession.gripped, isFalse);
      // straight to its controls: the Recon answers at once, while its C5 goes back to the scanner
      b.feed(sgLine({}));
      await t.pump();
      expect(find.text('OFF'), findsOneWidget);
      expect(find.text('START'), findsOneWidget);
      expect(find.byKey(const ValueKey('sdr-switch')), findsNothing, reason: 'the SDR hidden');
      // no keepalive while TX shows (its sdr on 30 would take the C5 back from SIGGEN), and no
      // word of the board having no SIGGEN or of an update
      fake.sent.clear();
      await t.pump(const Duration(seconds: 25));
      expect(fake.sent.where((l) => l.startsWith('sdr')), isEmpty);
      expect(find.text('No SIGGEN on this board'), findsNothing);
      expect(find.textContaining('update'), findsNothing);
      // RX: the SDR takes the C5 back, and its spectra come again
      await pick(t, 'RX');
      expect(fake.sent, ['sdr on 30', 'sdr stream 4']);
      expect(b.sdrSession.gripped, isTrue);
      expect(find.byKey(const ValueKey('sdr-switch')), findsOneWidget);
      await close(t);
    });

    testWidgets('RX while SIGGEN is on the air: its stop goes before the SDR takes the C5 back; TX again, START sends at once', (t) async {
      await open(t);
      await b.sdrSession.setOn(true);
      await t.pump();
      await pick(t, 'TX');
      b.feed(sgLine({}));
      await t.pump();
      await t.tap(find.text('START'));
      await t.pump();
      expect(fake.sent.last, 'siggen start');
      await onAir(t);
      fake.sent.clear();
      await pick(t, 'RX');
      expect(fake.sent.first, 'siggen stop');
      expect(fake.sent.where((l) => l == 'sdr on 30').length, 1);
      expect(fake.sent.indexOf('sdr on 30'), greaterThan(fake.sent.indexOf('siggen stop')));
      // TX again: START sends at once, no popup
      b.feed(sgLine({'ev': 'stop', 'want': 0, 'state': 'off'}));
      await pick(t, 'TX');
      await t.tap(find.text('START'));
      await t.pump();
      expect(fake.sent.last, 'siggen start');
      expect(find.byType(AlertDialog), findsNothing);
      await close(t);
    });

    testWidgets('the SDR left on TX with SIGGEN on the air: stopped; the next time the screen opens on TX, the C5 is not taken for the SDR', (t) async {
      await open(t);
      await pick(t, 'TX');
      b.feed(sgLine({}));
      await t.pump();
      await t.tap(find.text('START'));
      await t.pump();
      await onAir(t);
      fake.sent.clear();
      await t.pumpWidget(const SizedBox());
      expect(fake.sent, contains('siggen stop'));
      expect(b.sdrSession.tx, isFalse, reason: "the session's views its own again");
      await t.pump(const Duration(seconds: 6));
      // back: TX as it was left, SIGGEN asked, nothing for the SDR
      fake.sent.clear();
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: SdrModule(board: b))));
      await t.pump();
      expect(b.sdrSession.tx, isTrue);
      expect(fake.sent.where((l) => l == 'sdr on 30'), isEmpty);
      expect(fake.sent, contains('siggen'));
      await close(t);
    });

    testWidgets("SIGGEN started on the Recon's own screen while the SDR runs here: the SDR goes off, saying SIGGEN has the C5", (t) async {
      await open(t);
      final toasts = <String>[];
      SdrSession.onToast = toasts.add;
      addTearDown(() => SdrSession.onToast = null);
      await b.sdrSession.setOn(true);
      await t.pump();
      fake.sent.clear();
      b.feed('C5USE {"use":"siggen","off":"sdr"}');
      await t.pump();
      expect(b.sdrSession.on, isFalse);
      expect(b.sdrSession.offWhy, sdrOffForSiggen);
      expect(toasts, [sdrOffForSiggen]);
      await t.pump(const Duration(seconds: 12));
      expect(fake.sent.where((l) => l == 'sdr on 30'), isEmpty, reason: 'no keepalive to take the C5 back');
      await close(t);
    });
  });
}
