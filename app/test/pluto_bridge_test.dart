import 'dart:typed_data';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/views/pluto_direct.dart';

class TestBoard extends Fake implements Board {
  @override
  bool local = true;
  @override
  BoardFamily family = BoardFamily.ouispy;
  @override
  String fwKind = ouispyBlueKind;
  @override
  String nodeId = 'ABC123';
  final sent = <String>[];
  @override
  Future<bool> sendQuiet(String line) async {
    sent.add(line);
    return true;
  }
}

void main() {
  test(
    'selected S3 gets live peaks, never other nodes or background aircraft',
    () async {
      final board = TestBoard();
      final rx = PlutoRx(board)..bridgeId = 'ABC123';
      final frame = (
        meta: <int>[100000000, 4000000],
        bins: Uint8List(1024)..[512] = 255,
        requested: rx.tuning,
      );
      await rx.forward(frame);
      expect(board.sent.single, 'cpzplot 100000 4000 ${'0' * 36}z${'0' * 35}');
      await rx.forward(frame);
      expect(board.sent.length, 1);
      rx.nextFrame = 0;
      rx.aircraft = true;
      await rx.forward(frame);
      rx.aircraft = false;
      board.nodeId = 'ABC124';
      await rx.forward(frame);
      board.nodeId = 'ABC123';
      rx.shareOverride = false;
      await rx.forward(frame);
      expect(board.sent.length, 1);
      rx.shareOverride = true;
      board.local = false;
      await rx.forward(frame);
      expect(board.sent.length, 1);
      board.local = true;
      board.family = BoardFamily.recon;
      await rx.forward(frame);
      expect(board.sent.last, startsWith('plutomesh 100000 4000 '));
      rx.shareOverride = false;
      rx.nextFrame = 0;
      await rx.forward(frame);
      expect(board.sent.last, startsWith('plutoview 100000 4000 '));
    },
  );
}
