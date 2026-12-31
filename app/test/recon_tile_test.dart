// A map picture made ready for a Recon (lib/data/recon_tile.dart): a JPEG its decoder takes is left as
// it came, anything else is made into one, the see-through part of a coast's tile showing the map one
// step further out, and a tile with nothing in it is none.
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:image/image.dart' as img;
import 'package:ouispy_mesh/data/recon_tile.dart';

/// A made-up picture: waves of colour, [seed] its own. [alpha] a channel, 0 past [clearFrom] across.
img.Image picture(int seed, {int size = 256, int? clearFrom, double noise = 0}) {
  final im = img.Image(width: size, height: size, numChannels: clearFrom == null ? 3 : 4);
  final r = math.Random(seed);
  for (final p in im) {
    final v = 120 + 80 * math.sin((p.x + seed * 7) / 19) * math.cos((p.y - seed * 3) / 23) + noise * (r.nextDouble() - 0.5);
    p.setRgb(v.clamp(0, 255), (v * 0.8 + 20).clamp(0, 255), (255 - v).clamp(0, 255));
    if (clearFrom != null) p.a = p.x >= clearFrom ? 0 : 255;
  }
  return im;
}

Uint8List flat(int r, int g, int b) => img.encodeJpg(img.fill(img.Image(width: 256, height: 256), color: img.ColorRgb8(r, g, b)), quality: 85);

void main() {
  test('a JPEG the Recon draws is left as it came', () {
    final j = img.encodeJpg(picture(1), quality: 85);
    expect(reconDraws(j), isTrue);
    expect(lookAt(j), TileBody.ready);
    expect(reconDraws(img.encodeJpg(picture(1), quality: 85, chroma: img.JpegChroma.yuv420)), isTrue);
  });

  test('what it does not draw is seen: another size, progressive, one colour part, a cut-short one, a page', () {
    final j = img.encodeJpg(picture(2), quality: 85);
    final small = img.encodeJpg(picture(2, size: 128), quality: 85);
    expect(reconDraws(small), isFalse);
    expect(lookAt(small), TileBody.make);
    // the frame's marker changed as a progressive one has it; its colour parts as a grey one has
    final at = [for (var i = 0; i + 1 < j.length; i++) if (j[i] == 0xFF && j[i + 1] == 0xC0) i].first;
    expect(reconDraws(Uint8List.fromList(j)..[at + 1] = 0xC2), isFalse);
    expect(reconDraws(Uint8List.fromList(j)..[at + 9] = 1), isFalse);
    expect(reconDraws(Uint8List.fromList(j)..[at + 11] = 0x12), isFalse, reason: 'twice as tall only: TJpgDec has none of it');
    expect(lookAt(Uint8List.sublistView(j, 0, j.length - 40)), TileBody.junk, reason: 'asked for again');
    expect(lookAt(Uint8List.fromList('<html>Error: no tile</html>'.codeUnits)), TileBody.junk);
    expect(lookAt(Uint8List.fromList('{"error":{"code":500}}'.codeUnits)), TileBody.junk);
    expect(lookAt(Uint8List(0)), TileBody.junk);
  });

  test('a small one is looked into: one flat colour is no picture, a quiet lake is', () {
    final white = flat(255, 255, 255);
    expect(white.length, lessThan(4096));
    expect(lookAt(white), TileBody.make);
    expect(makeTile(TileWork(white)), isNull);
    expect(makeTile(TileWork(flat(20, 40, 60))), isNull);
    final lake = img.Image(width: 256, height: 256);
    for (final p in lake) {
      final v = 30 + p.y ~/ 16;
      p.setRgb(v, v + 10, v + 30);
    }
    final j = img.encodeJpg(lake, quality: 85);
    expect(j.length, lessThan(4096));
    expect(lookAt(j), TileBody.make);
    expect(makeTile(TileWork(j)), same(j), reason: 'as it came');
  });

  test('a PNG comes out a JPEG it draws, a see-through one over the map one step out', () {
    final whole = img.encodePng(picture(4, clearFrom: 256));
    expect(lookAt(whole), TileBody.make);
    final out = makeTile(TileWork(whole))!;
    expect(reconDraws(out), isTrue);
    void near(img.Pixel a, img.Pixel b, String why) {
      for (final (x, y) in [(a.r, b.r), (a.g, b.g), (a.b, b.b)]) {
        expect(x, closeTo(y, 12), reason: why);
      }
    }

    final was = picture(4), got = img.decodeJpg(out)!;
    for (final (x, y) in const [(10, 10), (128, 200), (250, 40)]) {
      near(got.getPixel(x, y), was.getPixel(x, y), 'the picture itself');
    }
    // the right half see-through: there the tile over it shows, the quarter of it this one is, twice as big
    final coast = img.encodePng(picture(5, clearFrom: 128)), over = picture(9);
    final mixed = img.decodeJpg(makeTile(TileWork(coast, under: img.encodeJpg(over, quality: 95), up: 1, ux: 2001, uy: 3000))!)!;
    near(mixed.getPixel(60, 100), picture(5).getPixel(60, 100), 'its own part');
    near(mixed.getPixel(200, 100), over.getPixel(128 + 100, 50), 'x odd: the right half; y even: the top');
    // two zooms over it: a sixteenth of that one
    final deep = img.decodeJpg(makeTile(TileWork(coast, under: img.encodeJpg(over, quality: 95), up: 2, ux: 2002, uy: 3003))!)!;
    near(deep.getPixel(200, 100), over.getPixel(128 + 50, 192 + 25), 'a quarter across');
    // nothing over it: as dark as the Recon's map without a tile
    final dark = img.decodeJpg(makeTile(TileWork(coast))!)!.getPixel(220, 100);
    for (final (v, want) in [(dark.r, 12), (dark.g, 16), (dark.b, 26)]) {
      expect(v, closeTo(want, 4));
    }
    // see-through all over: none
    expect(makeTile(TileWork(img.encodePng(picture(5, clearFrom: 0)))), isNull);
  });

  test('another size, and a picture too big for the Recon, come out 256 by 256 and small enough', () {
    expect(reconDraws(makeTile(TileWork(img.encodePng(picture(6, size: 512))))!), isTrue);
    final loud = img.encodeJpg(picture(7, noise: 500), quality: 100);
    expect(loud.length, greaterThan(reconTileMax));
    expect(lookAt(loud), TileBody.make);
    final out = makeTile(TileWork(loud))!;
    expect(out.length, lessThan(reconTileMax));
    expect(reconDraws(out), isTrue);
    expect(() => makeTile(TileWork(Uint8List.fromList([0x89, 0x50, 0x4E, 0x47, 1, 2, 3, 4, 5, 6]))), throwsA(isA<Exception>()));
  });
}
