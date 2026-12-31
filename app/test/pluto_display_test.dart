import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/pluto_display.dart';
import 'package:ouispy_mesh/views/map_layers.dart';

void main() {
  test('S3 mesh frame preserves both edges and all 72 peak pairs', () {
    for (final n in [256, 512, 1024, 2048]) {
      final bins = Uint8List.fromList(List.generate(n, (i) => (i * 29) % 230))
        ..first = 255
        ..last = 255;
      const meta = [6000000000, 61440000];
      final direct = plutoDisplayLine(meta, bins).split(' ').last;
      final mesh = plutoBridgeLine(meta, bins);
      expect(mesh, startsWith('cpzplot 6000000 61440 '));
      final data = mesh.split(' ').last;
      expect(data.length, 72);
      for (var i = 0; i < 72; i++) {
        final a = direct[2 * i], b = direct[2 * i + 1];
        expect(data[i], a.compareTo(b) > 0 ? a : b);
      }
    }
  });
  test(
    'phone display packets preserve edge peaks and fit the local console',
    () {
      for (final n in [256, 512, 1024, 2048]) {
        final bins = Uint8List(n)
          ..[0] = 255
          ..[n - 1] = 255;
        final line = plutoDisplayLine([6000000000, 61440000], bins);
        expect(line.length, lessThan(180));
        expect(line, 'plutoview 6000000 61440 z${'0' * 142}z');
      }
    },
  );
  test(
    'a long segment through the view survives culling and an appended turn',
    () {
      final xy = <double>[
        for (var i = 0; i < 40; i++) ...[i < 16 ? -2.0 : 2.0, 0.0],
      ];
      final runs = LineRuns()..sync(xy);
      expect(runs.outside(0, -1, -1, 1, 1), isFalse);
      expect(runs.outside(16, -1, -1, 1, 1), isTrue);
      expect(runs.outside(32, -1, -1, 1, 1), isTrue);
      xy.addAll([0, 0]);
      runs.sync(xy);
      expect(runs.outside(32, -1, -1, 1, 1), isFalse);
    },
  );
}
