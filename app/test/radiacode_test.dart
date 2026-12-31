// The Radiacode protocol and link (data/radiacode.dart), against a made-up detector that answers as
// cdump/radiacode says one does. No real detector has been heard by these.
import 'dart:async';
import 'dart:typed_data';

import 'package:flutter/material.dart';
import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_io.dart';
import 'package:ouispy_mesh/data/radiacode.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/radiacode_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

List<int> _u16(int v) => [v & 0xFF, v >> 8 & 0xFF];
List<int> _u32(int v) => [..._u16(v & 0xFFFF), ..._u16(v >> 16 & 0xFFFF)];
List<int> _f32(double v) => (ByteData(4)..setFloat32(0, v, Endian.little)).buffer.asUint8List();

/// A real-time record and a status record, as DATA_BUF holds them.
final _records = <int>[
  7, 0, 0, ..._u32(0), ..._f32(12.5), ..._f32(0.000012), ..._u16(105), ..._u16(150), ..._u16(0), 0,
  8, 0, 7, ..._u32(1), 5, 0, ..._u16(0), // an event, passed over
  9, 0, 3, ..._u32(2), ..._u32(3600), ..._f32(0.00025), ..._u16(4350), ..._u16(8700), ..._u16(0),
];

/// A detector: its answers come back in pieces of 20 bytes.
class _Fake implements BleIo {
  final asked = <int>[];
  final _notify = StreamController<List<int>>.broadcast();
  final _in = <int>[];
  var conn = StreamController<ConnectionStateUpdate>();
  final writes = <(int, int)>[];
  var _args = <int>[];
  var spectrumReads = 0;
  var there = true; // false: not advertising, a link to it is never answered
  var links = 0;

  @override
  Stream<ConnectionStateUpdate> connectToDevice({required String id, Map<Uuid, List<Uuid>>? servicesWithCharacteristicsToDiscover, Duration? connectionTimeout}) {
    conn = StreamController<ConnectionStateUpdate>();
    links++;
    if (there) conn.add(ConnectionStateUpdate(deviceId: id, connectionState: DeviceConnectionState.connected, failure: null));
    return conn.stream;
  }

  @override
  Stream<List<int>> subscribeToCharacteristic(QualifiedCharacteristic c) => _notify.stream;

  @override
  Future<void> writeCharacteristicWithoutResponse(QualifiedCharacteristic c, {required List<int> value}) async {
    if (value.length > 18) throw StateError('a piece over 18 bytes');
    _in.addAll(value);
    if (_in.length < 4 || _in.length < 4 + _in[0]) return;
    final header = _in.sublist(4, 8);
    final command = header[0] | header[1] << 8;
    asked.add(command);
    _args = _in.sublist(8);
    _in.clear();
    int arg(int at) => _args[at] | _args[at + 1] << 8 | _args[at + 2] << 16 | _args[at + 3] << 24;
    List<int> string(List<int> d) => [..._u32(1), ..._u32(d.length), ...d];
    if (command == rcWriteRegister) writes.add((arg(0), _args.length >= 8 ? arg(4) : -1));
    if (command == rcReadString && arg(0) == rcSpectrum) spectrumReads++;
    final body = switch (command) {
      rcReadString when arg(0) == rcDataBuf => [..._u32(1), ..._u32(_records.length), ..._records, 0],
      rcReadString when arg(0) == rcConfiguration => string('SpecFormatVersion=0\n'.codeUnits),
      rcReadString => string([..._u32(60), ..._f32(0), ..._f32(3), ..._f32(0), for (var i = 0; i < 1024; i++) ..._u32(i == 220 ? 50 : 1)]),
      rcReadBatch => [..._u32(0x1F), ..._u32(0x01000000), ..._u32(0), ..._u32(0x06000000), ..._u32(100), ..._u32(500)],
      rcWriteRegister || rcWriteString => _u32(1),
      _ => <int>[],
    };
    final out = [..._u32(4 + body.length), ...header, ...body];
    scheduleMicrotask(() {
      for (var i = 0; i < out.length; i += 20) {
        _notify.add(out.sublist(i, i + 20 > out.length ? out.length : i + 20));
      }
    });
  }

  @override
  Stream<BleStatus> get statusStream => Stream.value(BleStatus.ready);

  @override
  dynamic noSuchMethod(Invocation i) => super.noSuchMethod(i);
}

void main() {
  test('a request: length, command, sequence, arguments', () {
    expect(rcRequest(rcSetExchange, 0, const [0x01, 0xFF, 0x12, 0xFF]), [8, 0, 0, 0, 7, 0, 0, 0x80, 1, 0xFF, 0x12, 0xFF]);
    expect(rcRequest(rcReadString, 33, _u32(rcDataBuf)), [8, 0, 0, 0, 0x26, 0x08, 0, 0x81, 0, 1, 0, 0]);
    expect(rcTimeBytes(DateTime(2026, 12, 4, 17, 5, 9)), [4, 12, 26, 0, 9, 5, 17, 0]);
  });

  test('an answer in pieces; a stray piece dropped', () {
    final a = RcAssembler();
    expect(a.add([0xFF, 0xFF, 0xFF, 0xFF]), isNull);
    expect(a.add([6, 0, 0, 0, 1, 2]), isNull);
    expect(a.add([3, 4, 5, 6]), [1, 2, 3, 4, 5, 6]);
  });

  test('records: counts, dose rate, dose, temperature, battery; a cut one ends the reading', () {
    final d = rcDecode(Uint8List.fromList(_records));
    expect(d.cps, 12.5);
    expect(d.rate, closeTo(0.12, 1e-6));
    expect(d.cpsErr, 10.5);
    expect(d.rateErr, 15);
    expect(d.dose, closeTo(2.5, 1e-5));
    expect(d.seconds, 3600);
    expect(d.temp, 23.5);
    expect(d.battery, 87);
    final cut = rcDecode(Uint8List.fromList(_records.sublist(0, _records.length - 3)));
    expect(cut.cps, 12.5);
    expect(cut.battery, isNull);
    expect(rcDecode(Uint8List(3)).cps, isNull);
    expect(rcString(Uint8List.fromList([..._u32(0), ..._u32(0)])), isNull);
  });

  testWidgets('linked: the opening exchange, readings on view, a drop retried, forgotten', (t) async {
    SharedPreferences.setMockInitialValues({});
    final fake = _Fake();
    BleIo.debugIo = fake;
    Radiacode.reset();
    radiacodeScreen.value = 0;
    addTearDown(() {
      Radiacode.reset();
      BleIo.debugIo = null;
    });
    t.view.physicalSize = const Size(412, 3200);
    t.view.devicePixelRatio = 1;
    addTearDown(t.view.reset);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: RadiacodePane())));
    unawaited(Radiacode.I.use(const RcFound('AA:BB', 'RadiaCode-110#1', -50)));
    for (var i = 0; i < 10; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(Radiacode.I.error, '');
    expect(fake.asked.take(5), [rcSetExchange, rcSetTime, rcWriteRegister, rcReadString, rcReadBatch]);
    expect(find.text('LIVE'), findsWidgets);
    expect(find.text('NORMAL'), findsOneWidget);
    expect(find.text('0.120'), findsOneWidget);
    expect(find.text('12.5'), findsOneWidget);

    fake.conn.add(const ConnectionStateUpdate(deviceId: 'AA:BB', connectionState: DeviceConnectionState.disconnected, failure: null));
    await t.pump();
    await t.pump();
    expect(find.text('RETRYING'), findsOneWidget);
    await t.pump(Radiacode.retry);
    for (var i = 0; i < 10; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.text('LIVE'), findsWidgets);

    Future<void> frames(int n) async {
      for (var i = 0; i < n; i++) {
        await t.pump(const Duration(milliseconds: 100));
      }
    }

    // off the spectrum screen it is not read at all
    await frames(30);
    expect(fake.spectrumReads, 0);
    await t.tap(find.text('SPECTRUM'));
    await frames(40);
    // on it, with every poll (one a second)
    expect(fake.spectrumReads, inInclusiveRange(3, 5));
    expect(Radiacode.I.spectrum!.counts.length, 1024);
    expect(find.text('EXPORT CSV'), findsOneWidget);

    await t.tap(find.text('SETTINGS'));
    await t.pump();
    final read = fake.spectrumReads;
    await frames(30);
    expect(fake.spectrumReads, read);
    expect(find.text('ALARM 1'), findsOneWidget);
    expect(Radiacode.I.settings!.brightness, 6);
    expect(Radiacode.I.settings!.vibro, isFalse);
    fake.writes.clear();
    await t.tap(find.text('Beep'));
    await t.tap(find.text('ALARM 1'));
    await frames(10);
    expect(fake.writes, containsAll([(rcPlaySignal, 1), (rcDoseAlarm1, 250)]));

    await t.runAsync(Radiacode.I.forget);
    await t.pump();
    expect(find.text('Find my Radiacode'), findsOneWidget);
  });

  test('LIVE: everything since the first read, until restarted or the detector is reset', () {
    Radiacode.reset();
    addTearDown(Radiacode.reset);
    final r = Radiacode.I, t0 = DateTime(2026, 1, 1, 12);
    void take(int at, int a, int b) => r.tookSpectrum(RcSpectrum(1000 + at, 0, 3, 0, [a, b, 0]), t0.add(Duration(seconds: at)));
    expect(r.liveSpectrum, isNull);
    take(0, 100, 10);
    expect((r.liveSpectrum!.total, r.liveSpectrum!.seconds), (0, 0));
    take(1, 102, 11);
    // a long while on, past any window and any gap in the reads
    take(600, 900, 500);
    expect(r.liveSpectrum!.counts, [800, 490, 0]);
    expect(r.liveSpectrum!.seconds, 600);
    // the all-time spectrum on view neither shows as LIVE nor moves its start
    r.showAllTime(true);
    take(601, 5000, 5000);
    expect(r.liveSpectrum, isNull);
    r.showAllTime(false);
    take(602, 903, 500);
    expect(r.liveSpectrum!.counts, [803, 490, 0]);
    r.restartLive();
    expect((r.liveSpectrum!.total, r.liveSpectrum!.seconds), (0, 0));
    expect(r.spectrum!.counts, [903, 500, 0], reason: 'the detector\'s own is as it was');
    take(605, 905, 501);
    expect(r.liveSpectrum!.counts, [2, 1, 0]);
    // one channel lower than at the start: reset, started over there
    take(610, 2000, 3);
    expect((r.liveSpectrum!.total, r.liveSpectrum!.seconds), (0, 0));
    take(611, 2001, 3);
    expect(r.liveSpectrum!.total, 1);
    r.disconnect();
    take(700, 3000, 100);
    expect(r.liveSpectrum!.total, 0, reason: 'a new link starts over');
  });

  testWidgets('a saved detector that is not there: said so after a while, looked for still', (t) async {
    SharedPreferences.setMockInitialValues({'radiacode': ['AA:BB', 'RadiaCode-110#RC-110-000001']});
    final fake = _Fake()..there = false;
    BleIo.debugIo = fake;
    Radiacode.reset();
    radiacodeScreen.value = 0;
    addTearDown(() {
      Radiacode.reset();
      BleIo.debugIo = null;
    });
    t.view.physicalSize = const Size(412, 800);
    t.view.devicePixelRatio = 1;
    addTearDown(t.view.reset);
    Future<void> seconds(int n) async {
      for (var i = 0; i < n * 2; i++) {
        await t.pump(const Duration(milliseconds: 500));
      }
    }

    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: RadiacodePane())));
    await seconds(5);
    expect(find.text('LINKING'), findsOneWidget);
    await seconds(15);
    expect(Radiacode.I.unheard, isTrue);
    expect(find.text('NOT HEARD'), findsOneWidget);
    expect(find.text(Radiacode.notHeard), findsOneWidget);
    // tried again and again, saying so all the while, never Linking
    await seconds(45);
    expect(fake.links, greaterThanOrEqualTo(3));
    expect(find.text('LINKING'), findsNothing);
    radiacodeScreen.value = 1;
    await seconds(1);
    expect(find.text(Radiacode.notHeard), findsOneWidget);
    radiacodeScreen.value = 0;
    // switched on: the next try finds it
    fake.there = true;
    await seconds(30);
    expect(Radiacode.I.unheard, isFalse);
    expect(Radiacode.I.state, RcState.up);
    expect(find.text(Radiacode.notHeard), findsNothing);
    Radiacode.I.disconnect();
    await t.pumpWidget(const SizedBox());
    await seconds(15);
  });
}
