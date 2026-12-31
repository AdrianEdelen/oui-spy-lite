import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fpv.dart';

void main() {
  // a picture: a left-to-right ramp with a sharp vertical bar and a horizontal edge
  Uint8List picture() {
    final p = Uint8List(fpvW * fpvH);
    for (var y = 0; y < fpvH; y++) {
      for (var x = 0; x < fpvW; x++) {
        var v = 40 + x * 150 ~/ fpvW;
        if (x >= 100 && x < 104) v = 250;
        if (y >= 120) v ~/= 2;
        p[y * fpvW + x] = v;
      }
    }
    return p;
  }

  test('a clean picture comes through untouched', () {
    final src = picture();
    expect(fpvClean(src, Uint8List(src.length)), src);
  });

  test('a click (a short streak on one row) is removed', () {
    final src = picture(), want = picture();
    for (var x = 30; x < 42; x++) {
      src[50 * fpvW + x] = 255;
    }
    final out = fpvClean(src, Uint8List(src.length));
    for (var x = 30; x < 42; x++) {
      expect((out[50 * fpvW + x] - want[50 * fpvW + x]).abs(), lessThan(3));
    }
  });

  test('a row off sync (shifted sideways) is replaced', () {
    final src = picture(), want = picture();
    for (var x = 0; x < fpvW; x++) {
      src[70 * fpvW + x] = want[70 * fpvW + (x + 60) % fpvW];
    }
    final out = fpvClean(src, Uint8List(src.length));
    var err = 0;
    for (var x = 0; x < fpvW; x++) {
      err += (out[70 * fpvW + x] - want[70 * fpvW + x]).abs();
    }
    expect(err / fpvW, lessThan(3));
  });
}
