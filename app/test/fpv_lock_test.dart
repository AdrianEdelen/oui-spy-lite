import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fpv.dart';

/// An INFO payload as link_tx builds it.
List<int> info({required int ch, required int locks, int rows = 0, bool scanning = false, int error = 0}) {
  final p = List<int>.filled(20, 0);
  p[0] = 2;
  p[1] = rows;
  p[2] = (rows > 0 ? 0x02 : 0) | (scanning ? 0x10 : 0);
  final mhz = fpvMhz[ch];
  p[3] = mhz & 0xFF;
  p[4] = mhz >> 8;
  p[5] = 40;
  p[6] = error;
  p[12] = ch;
  p[13] = locks;
  p[14] = 60;
  return p;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  Fpv.warmupS = 0; // these feed packets at once: no start-up quiet
  final f = Fpv.I;
  final found = <FpvDet>[];
  Fpv.onFound = found.add;
  setUp(() {
    f.debugSettle();
    f.snapOnLock = false; // no file system in tests
    f.dets.clear();
    f.contacts.clear();
    found.clear();
  });

  test('a scan lock (INFO with no rows, the counter bumped) is a find', () {
    f.feedBytes(linkPacket(linkInfo, 0, 0, info(ch: 3, locks: 7, scanning: true)));
    f.feedBytes(linkPacket(linkInfo, 1, 0, info(ch: 4, locks: 8)));
    // the find waits for its first picture: that gives its level
    expect(f.dets, isEmpty);
    for (var y = 0; y < fpvH; y++) {
      f.feedBytes(row(40, y));
    }
    final lock = info(ch: 4, locks: 8, rows: 168);
    f.feedBytes(linkPacket(linkInfo, 40, 0, lock));
    expect(f.dets.map((d) => d.name), ['R5']);
    expect(f.dets.single.level, FpvInfo(Uint8List.fromList(lock)).signal);
    expect(found.map((d) => d.name), ['R5']);
    expect(f.contacts.single.name, 'R5');
  });

  test('a receiver restart (counter jumps) is not a find', () {
    f.feedBytes(linkPacket(linkInfo, 0, 0, info(ch: 3, locks: 200)));
    f.feedBytes(linkPacket(linkInfo, 1, 0, info(ch: 3, locks: 0)));
    expect(f.dets, isEmpty);
  });

  test('the receiver\'s lock text lines are finds, folded with the counter', () {
    f.debugLine('[SCAN] video on F4 (5800 MHz), NTSC, carrier +1.2 MHz');
    f.debugLine('[HOP] video on R1 (5658 MHz), power 60 clip 2%, start gain 46');
    f.debugLine('[SURVEY] done, strongest video on R1 (5658 MHz), probe power 80 clip 1%, start gain 46');
    f.debugLine('[SCAN] 5800 MHz: sync, but the carrier is +14.0 MHz off; scanning on');
    f.debugSettle();
    // no picture came, so nothing says there is a transmitter: not a find at all
    expect(f.dets, isEmpty);
    expect(found, isEmpty);
  });

  test('a lock line from the receiver is a find', () {
    f.debugLine('FPV {"lock":1,"ch":"E2","idx":25,"mhz":5685,"level":0.40,"video":1,"std":"NTSC","gain":40}');
    expect(f.dets.single.name, 'E2');
  });

  test('a frame whose INFO was lost is still shown when the next one starts', () async {
    final before = f.debugFramesShown;
    for (var y = 0; y < fpvH; y++) {
      f.feedBytes(row(10, y));
    }
    // INFO for frame 10 lost; frame 11 begins
    f.feedBytes(row(11, 0));
    expect(f.debugFramesShown, before + 1);
    for (var y = 1; y < fpvH; y++) {
      f.feedBytes(row(11, y));
    }
    f.feedBytes(linkPacket(linkInfo, 11, 0, info(ch: 3, locks: f.info?.locks ?? 0, rows: 168)));
    expect(f.debugFramesShown, before + 2);
    // an INFO with no new rows (a skipped frame) does not show the old picture again
    f.feedBytes(linkPacket(linkInfo, 12, 0, info(ch: 3, locks: f.info?.locks ?? 0, rows: 168)));
    expect(f.debugFramesShown, before + 2);
  });

  test('tuning by hand parks the hunt, scanning resumes it', () {
    expect(f.hunt, isTrue);
    f.tune(5);
    expect(f.hunt, isFalse);
    f.scan();
    expect(f.hunt, isTrue);
    // a hand-tuned channel holds the hunt 30 s, then it goes on by itself
    var t = 5000.0;
    Fpv.debugNow = () => t;
    f.tune(5);
    expect(f.hunt, isFalse);
    t += 31;
    f.feedBytes(linkPacket(linkInfo, 0, 0, info(ch: 5, locks: f.info?.locks ?? 0)));
    expect(f.hunt, isTrue);
    // the switch parks it for good
    f.setHunt(false);
    t += 100;
    f.feedBytes(linkPacket(linkInfo, 0, 0, info(ch: 5, locks: f.info?.locks ?? 0)));
    expect(f.hunt, isFalse);
    f.setHunt(true);
    Fpv.debugNow = null;
  });
}

/// A RAW row packet for frame [f], row [y].
List<int> row(int f, int y) => linkPacket(linkRow, f, y, [0, ...List<int>.filled(fpvW, 128)]);

