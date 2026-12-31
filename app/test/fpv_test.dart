// The FPV link protocol port against the receiver's own encoder rules (link_proto.h):
// packets with their CRC, RAW rows, NL rows round-tripped through a port of
// link_row_encode, and INFO.
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fpv.dart';

/// link_row_encode, ported for the test: what the receiver sends.
Uint8List nlEncode(Uint8List px, int delta, int k) {
  final q = 2 * delta + 1;
  final bits = <int>[];
  void put(int v, int n) {
    for (var i = n - 1; i >= 0; i--) {
      bits.add((v >> i) & 1);
    }
  }

  var r = px[0];
  for (var x = 1; x < fpvW; x++) {
    final d = px[x] - r;
    final qe = d >= 0 ? (d + delta) ~/ q : -((-d + delta) ~/ q);
    r = (r + qe * q).clamp(0, 255);
    final u = qe >= 0 ? 2 * qe : -2 * qe - 1;
    final h = u >> k;
    if (h < 12) {
      put(0, h);
      put(1, 1);
      put(u & ((1 << k) - 1), k);
    } else {
      put(0, 12);
      put(u, 9);
    }
  }
  while (bits.length % 8 != 0) {
    bits.add(0);
  }
  final out = [1, delta | (k << 4), px[0]];
  for (var i = 0; i < bits.length; i += 8) {
    var b = 0;
    for (var j = 0; j < 8; j++) {
      b = (b << 1) | bits[i + j];
    }
    out.add(b);
  }
  return Uint8List.fromList(out);
}

void main() {
  Fpv.warmupS = 0; // these feed lines at once: no start-up quiet
  test('channels', () {
    expect(fpvChannelName(5), 'R6');
    expect(fpvMhz[fpvChannelIndex('R6')], 5843);
    expect(fpvChannelIndex('5865'), 8); // A1
  });

  test('packets: CRC, parse, resync after junk and a bad packet', () {
    final got = <List<int>>[];
    final p = LinkParser((t, a, b, pl) => got.add([t, a, b, pl.length]));
    final good = linkPacket(linkCmd, cmdChannelSet, 5);
    final bad = linkPacket(linkCmd, 1, 2)..[6] ^= 0xFF;
    p.feed([0x00, 0x13, ...bad, ...good.sublist(0, 3)]);
    p.feed(good.sublist(3));
    expect(got, [
      [linkCmd, cmdChannelSet, 5, 0],
    ]);
    expect(p.crcErrors, 1);
  });

  test('RAW and NL rows decode to the reconstruction', () {
    final px = Uint8List.fromList([for (var x = 0; x < fpvW; x++) (128 + 90 * ((x * 37) % 17 - 8) / 8).round().clamp(0, 255)]);
    final out = Uint8List(fpvW);
    expect(linkRowDecode(Uint8List.fromList([0, ...px]), out), true);
    expect(out, px);
    for (final (delta, k) in [(0, 3), (1, 2), (3, 1), (15, 0)]) {
      expect(linkRowDecode(nlEncode(px, delta, k), out), true, reason: 'delta $delta k $k');
      for (var x = 0; x < fpvW; x++) {
        expect((out[x] - px[x]).abs() <= delta, true, reason: 'delta $delta pixel $x');
      }
    }
  });

  test('Bluetooth half rows (codecs 2 and 3) decode and widen to 224 pixels', () {
    // encoded by the Recon's halfEncode (fpv_service.cpp) on the host: (delta, pixels, payload)
    final cases = <(int, List<int>, List<int>)>[
    (0, [78, 81, 79, 76, 78, 82, 80, 82, 82, 75, 74, 82, 80, 82, 74, 76, 81, 81, 81, 75, 180, 175, 174, 176, 178, 180, 180, 174, 182, 181, 181, 176, 179, 175, 182, 174, 175, 175, 174, 177, 75, 76, 75, 74, 76, 76, 76, 78, 80, 78, 82, 76, 81, 75, 75, 79, 77, 82, 77, 78, 181, 181, 174, 182, 182, 175, 174, 174, 180, 181, 178, 181, 181, 181, 180, 178, 179, 174, 179, 176, 80, 81, 74, 78, 76, 79, 80, 82, 74, 80, 77, 82, 79, 81, 80, 82, 81, 80, 76, 74, 177, 174, 176, 179, 176, 182, 175, 174, 177, 177, 179, 176], [2, 32, 78, 110, 168, 78, 144, 90, 19, 160, 232, 105, 14, 0, 13, 34, 212, 68, 135, 9, 97, 89, 198, 31, 74, 192, 0, 203, 214, 164, 136, 156, 135, 49, 225, 57, 139, 128, 1, 157, 5, 9, 5, 176, 76, 173, 37, 248, 166, 80, 0, 95, 225, 73, 219, 32, 226, 41, 149, 42, 90, 252, 0, 25, 202, 140, 162, 11, 90, 34, 128]),
    (5, [79, 80, 77, 79, 81, 81, 82, 82, 74, 75, 80, 75, 81, 74, 79, 81, 75, 80, 81, 81, 178, 175, 175, 174, 174, 181, 180, 176, 182, 180, 179, 180, 175, 176, 179, 178, 182, 181, 182, 175, 80, 77, 77, 76, 81, 79, 75, 80, 74, 76, 76, 82, 74, 75, 80, 76, 81, 81, 82, 80, 181, 174, 175, 181, 182, 174, 181, 180, 178, 175, 182, 174, 176, 174, 175, 178, 178, 181, 179, 176, 75, 77, 80, 76, 81, 79, 80, 77, 77, 81, 82, 76, 80, 74, 81, 79, 79, 75, 77, 78, 182, 182, 182, 177, 174, 181, 181, 174, 178, 176, 179, 174], [2, 69, 79, 132, 33, 8, 66, 16, 132, 33, 8, 66, 16, 132, 32, 148, 33, 8, 66, 16, 132, 33, 8, 66, 16, 132, 33, 4, 97, 8, 66, 16, 132, 33, 8, 66, 16, 132, 33, 8, 37, 8, 66, 16, 132, 33, 8, 66, 16, 132, 33, 8, 65, 24, 66, 16, 132, 33, 8, 66, 16, 132, 33, 8, 66, 9, 66, 16, 132, 33, 8, 66, 16]),
    (10, [77, 75, 78, 74, 77, 81, 78, 82, 79, 78, 82, 80, 75, 74, 75, 82, 79, 75, 77, 77, 174, 175, 179, 178, 174, 180, 180, 179, 180, 179, 174, 174, 174, 179, 177, 175, 179, 178, 176, 177, 81, 78, 75, 75, 80, 77, 77, 77, 82, 79, 79, 80, 77, 80, 82, 80, 81, 82, 78, 80, 179, 179, 178, 174, 179, 182, 177, 178, 177, 178, 179, 174, 176, 176, 180, 174, 182, 178, 181, 182, 80, 77, 76, 74, 81, 76, 80, 80, 76, 79, 76, 77, 79, 75, 79, 74, 80, 74, 76, 82, 178, 175, 178, 179, 174, 179, 180, 177, 174, 175, 174, 177], [2, 10, 77, 255, 255, 224, 7, 255, 255, 128, 63, 255, 252, 0, 255, 255, 240, 7, 255, 255, 128, 31, 254]),
    ];
    final half = Uint8List(fpvHalfW), out = Uint8List(fpvW);
    for (final (delta, px, pay) in cases) {
      final p = Uint8List.fromList(pay);
      expect(linkRowIsHalf(p), true);
      expect(linkHalfRowDecode(p, half, out), true, reason: 'delta $delta');
      for (var x = 0; x < fpvHalfW; x++) {
        expect((half[x] - px[x]).abs() <= delta, true, reason: 'delta $delta x $x');
        expect(out[2 * x], half[x]);
      }
    }
    final raw = Uint8List.fromList([linkCodecHalfRaw, ...List.generate(fpvHalfW, (i) => i * 2)]);
    expect(linkHalfRowDecode(raw, half, out), true);
    expect(out[0], 0);
    expect(out[1], 1);
    expect(out[223], 222);
    expect(linkRowIsHalf(Uint8List.fromList([1, 0, 0])), false);
  });

  test('INFO', () {
    final b = Uint8List(20);
    b[1] = 168;
    b[2] = 0x02;
    b[3] = 5843 & 0xFF;
    b[4] = 5843 >> 8;
    b[5] = 30;
    b[12] = 5;
    b[14] = 80;
    final i = FpvInfo(b);
    expect(i.video, true);
    expect(i.mhz, 5843);
    expect(i.channelName, 'R6');
    expect(i.level > 0.5, true);
  });

  test('a contact joins runs closer than the gap and counts its time on the air', () {
    final c = FpvContact(16, 5843, 100);
    c.see(100, 0.4);
    c.see(105, 0.7, video: true);
    c.see(108, 0.5);
    expect(c.onAir, 8);
    expect(c.runs, 1);
    c.see(140, 0.2); // 32 s later: a second run, not on-air time
    expect(c.runs, 2);
    expect(c.onAir, 8);
    expect(c.peak, 0.7);
    expect(c.video, isTrue);
    expect(c.last, 140);
  });

  test('FPV lines from the Recon: a locked one is a find, an unlocked one is not', () {
    final f = Fpv.I;
    f.dets.clear();
    f.contacts.clear();
    f.debugLine('FPV {"mhz":5843,"ch":"R6","idx":13,"lock":0,"power":12,"gain":30,"clip":0,"video":0,"level":0.2,"locks":3,"node":"ABCDEF"}');
    expect(f.dets, isEmpty);
    f.debugLine('FPV {"mhz":5843,"ch":"R6","idx":13,"lock":1,"power":40,"gain":30,"clip":0,"video":1,"level":0.7,"locks":4,"node":"ABCDEF"}');
    expect(f.dets.length, 1);
    expect(f.dets.first.channel, fpvChannelIndex('R6'));
    expect(f.contacts.first.node, 'ABCDEF');
  });
}
