// The USB console carries the C5 VRX's binary link packets between text lines: each goes
// to the FPV engine whole, and the lines around it stay intact.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/data/usb_link.dart';

void main() {
  test('packets are split out of the text stream', () {
    final lines = <String>[], pkts = <List<int>>[];
    final d = ConsoleDemux(lines.add, pkts.add);
    // newlines and the magic inside the payload must not break it
    final pkt = linkPacket(linkInfo, 1, 2, List<int>.generate(20, (i) => i == 5 ? 10 : 0xA5));
    final all = [...'TLM {"a":1}\n'.codeUnits, ...pkt, ...'OK done\n'.codeUnits, ...pkt];
    // in odd chunks, as USB delivers it
    for (var i = 0; i < all.length; i += 7) {
      d.feed(all.sublist(i, i + 7 > all.length ? all.length : i + 7));
    }
    expect(lines, ['TLM {"a":1}', 'OK done']);
    expect(pkts.length, 2);
    expect(pkts.first, pkt);
    // and the FPV parser takes them
    var got = 0;
    final p = LinkParser((t, a, b, payload) => got++);
    for (final x in pkts) {
      p.feed(x);
    }
    expect(got, 2);
  });

  test('0xA5 in UTF-8 text (å = C3 A5) stays text, and a packet right after one still parses', () {
    final lines = <String>[], pkts = <List<int>>[];
    final d = ConsoleDemux(lines.add, pkts.add);
    final pkt = linkPacket(linkInfo, 1, 2, List<int>.filled(4, 7));
    d.feed([...'OK Malm'.codeUnits, 0xC3, 0xA5, ...'\n'.codeUnits]);
    // an 0xA5 straight before a packet's own A5 5A
    d.feed([...'x'.codeUnits, 0xC3, 0xA5, ...pkt, ...'y\n'.codeUnits]);
    // an 0xA5 straight before a newline
    d.feed([...'z'.codeUnits, 0xC3, 0xA5, 10]);
    expect(lines, ['OK Malmå', 'xåy', 'zå']);
    expect(pkts, [pkt]);
  });
}
