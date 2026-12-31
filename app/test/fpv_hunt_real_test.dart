import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/fpv.dart';

/// A connection that records what the app sends it.
class _Sink implements Backend {
  final sent = <String>[];
  @override
  final console = Console();
  @override
  String get label => 'usb';
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    return true;
  }

  @override
  dynamic noSuchMethod(Invocation i) => super.noSuchMethod(i);
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  test('a real C5 sitting on a channel with no signal is sent back to scanning', () {
    // 10 s of a C5 VRX on an OUI-SPY board, tuned to R1, nothing on the air (USB capture)
    final bytes = File('test/c5idle.bin').readAsBytesSync();
    final f = Fpv.I, b = _Sink();
    f.attach(b);
    f.setHunt(true);
    b.sent.clear();
    var t = 1000.0;
    Fpv.debugNow = () => t;
    // fed as it came: 10 s spread over the capture
    const chunk = 4096;
    for (var o = 0; o < bytes.length; o += chunk) {
      f.feedBytes(bytes.sublist(o, o + chunk > bytes.length ? bytes.length : o + chunk));
      t += 10.0 * chunk / bytes.length;
    }
    expect(f.info, isNotNull);
    expect(f.info!.video, isFalse, reason: 'flags ${f.info!.flags} rows ${f.info!.rows} error ${f.info!.error}');
    expect(f.info!.scanning, isFalse);
    expect(b.sent, contains('fpv scan'));
    // on the channel map the channel it sat on reads measured and cold: nothing on the air
    final sat = f.info!.channel;
    expect(f.measured(sat)!.signal, 0);
    // and once the packets stop, the receiver reads as gone, not as its last status
    t += 4;
    expect(f.info, isNull);
    // while its channel stays on the map as measured, until that is 30 s old
    expect(f.measured(sat), isNotNull);
    t += Fpv.surveyKeepS;
    expect(f.measured(sat), isNull);
    Fpv.debugNow = null;
  });

  test('a channel with something on it (power, no lock) is not left', () {
    final f = Fpv.I, b = _Sink();
    f.attach(b);
    f.setHunt(true);
    b.sent.clear();
    var t = 9000.0;
    Fpv.debugNow = () => t;
    for (var k = 0; k < 20; k++) {
      final p = List<int>.filled(20, 0)
        ..[0] = 2
        ..[1] = 168
        ..[2] = 0x02
        ..[3] = 5865 & 0xFF
        ..[4] = 5865 >> 8
        ..[6] = 1 // no sync: not locked
        ..[12] = 8
        ..[14] = 30; // but a drone's power
      f.feedBytes(linkPacket(linkInfo, k, 0, p));
      t += 1;
    }
    Fpv.debugNow = null;
    expect(b.sent, isNot(contains('fpv scan')));
  });
}
