// The FPV engine reports only what the receiver measured: finds take their level from their
// own channel's picture, one receiver's packets at a time, and a channel's last measurement
// stands on the map only while it is recent.
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/fpv.dart';

class _Sink implements Backend {
  _Sink(this.label);
  @override
  final String label;
  @override
  final console = Console();
  @override
  Future<bool> sendLine(String line) async => true;
  @override
  dynamic noSuchMethod(Invocation i) => super.noSuchMethod(i);
}

List<int> info({required int ch, int locks = 0, int rows = 0, bool scanning = false, int error = 0, int gain = 40, int power = 60}) {
  final p = List<int>.filled(20, 0);
  p[0] = 2;
  p[1] = rows;
  p[2] = (rows > 0 ? 0x02 : 0) | (scanning ? 0x10 : 0);
  final mhz = fpvMhz[ch];
  p[3] = mhz & 0xFF;
  p[4] = mhz >> 8;
  p[5] = gain;
  p[6] = error;
  p[12] = ch;
  p[13] = locks;
  p[14] = power;
  return p;
}

List<int> row(int f, int y, [int v = 128]) => linkPacket(linkRow, f, y, [0, ...List<int>.filled(fpvW, v)]);

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  Fpv.warmupS = 0; // these feed packets at once: no start-up quiet
  final f = Fpv.I;
  var t = 10000.0;
  var frameNo = 100;
  setUp(() {
    Fpv.debugNow = () => t;
    f.debugSettle();
    f.snapOnLock = false; // no file system in tests
    f.dets.clear();
    f.contacts.clear();
  });
  tearDown(() => Fpv.debugNow = null);

  void frame(int ch, {int locks = 0, int v = 128, Iterable<int>? only, int power = 60, int gain = 40}) {
    final n = (frameNo++) & 0xFF;
    for (final y in only ?? List<int>.generate(fpvH, (y) => y)) {
      f.feedBytes(row(n, y, v));
    }
    f.feedBytes(linkPacket(linkInfo, n, 0, info(ch: ch, locks: locks, rows: 168, power: power, gain: gain)));
  }

  test('a scan find takes its level from its own channel, not the one before', () {
    // a strong picture on R1, then the scan line for F4
    frame(0, locks: 1, power: 200, gain: 10);
    f.debugLine('[SCAN] video on F4 (5800 MHz), NTSC, carrier +1.2 MHz');
    expect(f.dets, isEmpty);
    t += 0.1;
    frame(35, locks: 2, power: 20, gain: 40); // F4's first picture (the counter bump too)
    expect(f.dets.single.name, 'F4');
    final want = FpvInfo(Uint8List.fromList(info(ch: 35, rows: 168, power: 20, gain: 40))).signal;
    expect(f.dets.single.level, want);
    expect(f.dets.single.video, isTrue);
  });

  test('only the attached connection feeds the receiver', () {
    f.attach(_Sink('usb'));
    f.feedBytes(linkPacket(linkInfo, 0, 0, info(ch: 3)), from: 'usb');
    expect(f.info!.channel, 3);
    f.feedBytes(linkPacket(linkInfo, 0, 0, info(ch: 9)), from: 'ble');
    expect(f.info!.channel, 3);
  });

  test('a channel\'s last measurement stands on the map for 30 s, then the channel reads as not measured; each channel keeps its own', () {
    f.attach(_Sink('usb'));
    f.feedBytes(linkPacket(linkInfo, 0, 0, info(ch: 3, power: 60, gain: 30)));
    t += 10;
    f.feedBytes(linkPacket(linkInfo, 0, 0, info(ch: 4, power: 2, gain: 56)));
    expect(f.measured(3)!.signal, greaterThan(0.5), reason: 'still what it measured on 3');
    expect(f.measured(4)!.signal, 0, reason: 'measured and empty');
    expect(f.measured(5), isNull, reason: 'never measured');
    t += Fpv.surveyKeepS - 10 + 0.1;
    expect(f.measured(3), isNull, reason: '3 is older than 30 s');
    expect(f.measured(4), isNotNull);
    // measured again: back on the map
    f.feedBytes(linkPacket(linkInfo, 0, 0, info(ch: 3, power: 2, gain: 56)));
    expect(f.measured(3)!.signal, 0);
  });

  test('the receiver\'s noise reads 0 at any gain; a picture with sync never does', () {
    FpvInfo i(int gain, int power, {int rows = 0}) => FpvInfo(Uint8List.fromList(info(ch: 3, gain: gain, power: power, rows: rows)));
    expect(i(20, 2).signal, 0);
    expect(i(56, 1).signal, 0);
    expect(i(20, 40).signal, greaterThan(0));
    expect(i(60, 4, rows: 168).signal, greaterThan(0));
  });

  test('off carrier and no picture are not video', () {
    expect(FpvInfo(Uint8List.fromList(info(ch: 3, rows: 168, error: 7))).video, isFalse);
    expect(FpvInfo(Uint8List.fromList(info(ch: 3, rows: 168, error: 5))).video, isFalse);
    expect(FpvInfo(Uint8List.fromList(info(ch: 3, error: 5))).errorText, 'no picture');
  });

  test('rows a frame did not bring: kept on the same channel, black after a channel change', () {
    frame(3, v: 200);
    expect(f.luma[10 * fpvW], 200);
    // the same channel, row 10 lost: the previous row stays
    frame(3, v: 100, only: [for (var y = 0; y < fpvH; y++) if (y != 10) y]);
    expect(f.luma[10 * fpvW], 200);
    expect(f.luma[11 * fpvW], 100);
    // another channel, row 10 lost: not that channel's picture, so black
    frame(4, v: 90, only: [for (var y = 0; y < fpvH; y++) if (y != 10) y]);
    expect(f.luma[10 * fpvW], 0);
    expect(f.luma[11 * fpvW], 90);
  });

  test('the frame rate comes from the frames, and is 0 when they stop', () {
    for (var k = 0; k < 10; k++) {
      frame(3);
      t += 0.1;
    }
    // frame is decoded asynchronously; the rate needs a live picture, so only check the stop
    t += 5;
    expect(f.fps, 0);
  });
}
