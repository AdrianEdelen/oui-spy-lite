// A map picture made ready for a Recon: what its decoder takes as it came, the rest made so
// (map_maker.dart puts them in a map file). The Recon draws a tile through the ESP32-S3's own JPEG
// decoder (firmware map_jpeg.cpp): baseline, colour, 256 by 256, 96 kB at most. The imagery's tiles
// mostly are. Where the pictures end (a coast, an island, the border) they come as PNG, see-through
// past the edge and up to twice that size: those are drawn over the map one step further out, as the
// Recon draws a tile it does not have, and put out as JPEG.
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:image/image.dart' as img;

/// The most bytes the Recon reads for one tile (map_tiles.cpp BUF_N).
const reconTileMax = 96 * 1024;

/// What the server sent for a tile.
enum TileBody {
  /// A JPEG the Recon draws as it is.
  ready,

  /// A picture it would not draw: to be made into one it does ([makeTile]).
  make,

  /// No picture at all (an error page sent as if it were one): to be asked for again.
  junk,
}

bool isJpeg(List<int> b) => b.length > 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF;
bool isPng(List<int> b) => b.length > 8 && b[0] == 0x89 && b[1] == 0x50 && b[2] == 0x4E && b[3] == 0x47;

/// A tile this small may be one flat colour, the server's way of saying it has nothing there: worth
/// a look ([makeTile]). A flat JPEG of 256 by 256 is under 3 kB; a lake or the sea a little over.
const _maybeFlat = 4096;

TileBody lookAt(Uint8List b) {
  if (isPng(b)) return TileBody.make;
  if (!isJpeg(b)) return TileBody.junk;
  if (b[b.length - 2] != 0xFF || b[b.length - 1] != 0xD9) return TileBody.junk; // cut short on the way
  return b.length < _maybeFlat || b.length > reconTileMax || !reconDraws(b) ? TileBody.make : TileBody.ready;
}

/// Whether the Recon's decoder takes this JPEG, as it checks one (TJpgDec jd_prepare): baseline, three
/// colour parts, the brightness at 1x1, 2x1 or 2x2 and the colours at 1x1; and 256 by 256.
bool reconDraws(Uint8List b) {
  if (!isJpeg(b)) return false;
  var i = 2;
  while (i + 9 < b.length) {
    if (b[i] != 0xFF) return false;
    final m = b[i + 1];
    final len = b[i + 2] << 8 | b[i + 3];
    if (m == 0xC0) {
      final h = b[i + 5] << 8 | b[i + 6], w = b[i + 7] << 8 | b[i + 8];
      if (b[i + 4] != 8 || w != 256 || h != 256 || b[i + 9] != 3 || i + 19 > b.length) return false;
      final y = b[i + 11];
      return (y == 0x11 || y == 0x21 || y == 0x22) && b[i + 14] == 0x11 && b[i + 17] == 0x11;
    }
    // any other frame (progressive, lossless, arithmetic), or the picture before its frame
    if ((m > 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) || m == 0xD9 || m == 0xDA || len < 2) return false;
    i += 2 + len;
  }
  return false;
}

/// A picture to make ready: the server's [body]; under it, where it is see-through, the part of a
/// tile further out that this one is: [under], [up] zooms out, this one's place in it [ux], [uy].
class TileWork {
  const TileWork(this.body, {this.under, this.up = 1, this.ux = 0, this.uy = 0});
  final Uint8List body;
  final Uint8List? under;
  final int up, ux, uy;
}

/// What the Recon's map shows where it has no tile (app_dash.cpp drawTiles).
const _dark = (12, 16, 26);

/// [w] as a JPEG the Recon draws; null when there is nothing in it (see-through all over, or one flat
/// colour: the Recon shows the tile further out there, enlarged, and that is better). Throws when it
/// is no picture. Heavy for a screen's thread: run it apart (compute).
Uint8List? makeTile(TileWork w) {
  final src = img.decodeImage(w.body);
  if (src == null) throw const FormatException('not a picture');
  var im = src.numChannels == 4 && src.format == img.Format.uint8 && !src.hasPalette ? src : src.convert(format: img.Format.uint8, numChannels: 4);
  if (im.width != 256 || im.height != 256) im = img.copyResize(im, width: 256, height: 256, interpolation: img.Interpolation.linear);
  var lo = 255, hi = 0, clear = 0;
  for (final p in im) {
    if (p.a < 128) {
      clear++;
      continue;
    }
    final l = (p.r * 299 + p.g * 587 + p.b * 114) ~/ 1000;
    lo = math.min(lo, l);
    hi = math.max(hi, l);
  }
  if (hi - lo < 4) return null; // as tilepack.py's blank(); and all of it see-through
  if (clear == 0 && isJpeg(w.body) && w.body.length <= reconTileMax && reconDraws(w.body)) return w.body; // small, but a picture
  final out = img.Image(width: 256, height: 256);
  final u = w.under == null ? null : img.decodeJpg(w.under!);
  final n = 1 << w.up, side = 256 >> w.up;
  for (final p in im) {
    num r = _dark.$1, g = _dark.$2, b = _dark.$3;
    if (p.a < 255 && u != null && u.width == 256 && u.height == 256 && side > 0) {
      final q = u.getPixel((w.ux % n) * side + (p.x >> w.up), (w.uy % n) * side + (p.y >> w.up));
      (r, g, b) = (q.r, q.g, q.b);
    }
    final a = p.a / 255;
    out.setPixelRgb(p.x, p.y, p.r * a + r * (1 - a), p.g * a + g * (1 - a), p.b * a + b * (1 - a));
  }
  for (final q in const [85, 75, 60, 45, 30]) {
    final j = img.encodeJpg(out, quality: q);
    if (j.length <= reconTileMax - 2048) return j;
  }
  return null;
}
