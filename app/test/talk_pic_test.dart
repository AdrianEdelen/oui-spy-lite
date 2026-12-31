// Talk > Chat's pictures made small for the mesh (lib/data/talk_pic.dart): a phone's photo comes
// out a JPEG of a few hundred pixels, under the size a picture may be (128 pieces of 176 bytes,
// and the smaller size it aims for), turned the right way, and carrying nothing of the file it
// came from (no EXIF: not where it was taken, not the camera); a small picture is not made larger;
// what is not a picture is refused.
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:image/image.dart' as img;
import 'package:ouispy_mesh/data/talk_pic.dart';

/// A busy picture (a gradient under noise and shapes): what a photo costs to encode.
Uint8List _photo(int w, int h, {bool exif = false}) {
  final im = img.Image(width: w, height: h);
  var seed = 7;
  int rnd() => seed = (seed * 1103515245 + 12345) & 0x7FFFFFFF;
  for (var y = 0; y < h; y++) {
    for (var x = 0; x < w; x++) {
      final n = rnd() % 40;
      im.setPixelRgb(x, y, (x * 255 ~/ w + n) % 256, (y * 255 ~/ h + n) % 256, ((x + y) * 3 + n) % 256);
    }
  }
  for (var k = 0; k < 40; k++) {
    img.fillCircle(im, x: rnd() % w, y: rnd() % h, radius: 10 + rnd() % 60, color: img.ColorRgb8(rnd() % 256, rnd() % 256, rnd() % 256));
  }
  if (exif) {
    im.exif.imageIfd['Make'] = img.IfdValueAscii('PhoneMaker');
    im.exif.gpsIfd['GPSLatitudeRef'] = img.IfdValueAscii('N');
  }
  return img.encodeJpg(im, quality: 92);
}

bool _hasExif(Uint8List jpg) {
  const tag = [0x45, 0x78, 0x69, 0x66, 0, 0]; // "Exif\0\0"
  outer:
  for (var i = 0; i + tag.length <= jpg.length; i++) {
    for (var k = 0; k < tag.length; k++) {
      if (jpg[i + k] != tag[k]) continue outer;
    }
    return true;
  }
  return false;
}

void main() {
  testWidgets("a phone's photo: a JPEG of a few hundred pixels under the mesh's size, its shape kept, nothing of its file carried", (t) async {
    final src = _photo(1600, 1200, exif: true);
    expect(_hasExif(src), isTrue, reason: 'the photo carries EXIF (a maker, a place)');
    final out = await t.runAsync(() => chatPicture(src));
    expect(out, isNotNull);
    expect(out!.length, lessThanOrEqualTo(chatPicMax));
    final back = img.decodeJpg(out)!;
    expect(back.width, lessThanOrEqualTo(512));
    expect(back.width, greaterThanOrEqualTo(160));
    expect(back.width / back.height, closeTo(4 / 3, 0.02), reason: 'its shape kept');
    expect(_hasExif(out), isFalse, reason: 'only its pixels go');
  });

  testWidgets('a tall picture: its longer side bounded the same way', (t) async {
    final out = await t.runAsync(() => chatPicture(_photo(900, 1800)));
    final back = img.decodeJpg(out!)!;
    expect(back.height, lessThanOrEqualTo(512));
    expect(back.height, greaterThan(back.width));
    expect(out.length, lessThanOrEqualTo(chatPicMax));
  });

  testWidgets('a small picture is not made larger; what is not a picture is refused', (t) async {
    final out = await t.runAsync(() => chatPicture(_photo(120, 90)));
    final back = img.decodeJpg(out!)!;
    expect((back.width, back.height), (120, 90));
    expect(out.length, lessThanOrEqualTo(chatPicTarget));
    expect(await t.runAsync(() => chatPicture(Uint8List.fromList(List.filled(500, 7)))), isNull);
  });
}
