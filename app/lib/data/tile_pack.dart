// A Recon's map file (a pack), /maps/<name>.pak on its SD card, as its firmware reads it
// (firmware map_tiles.cpp openPack, packFind) and as the dashboard's tilepack.py writes it:
//   64 bytes: "OSPK1\n\0\0", the map layer's name in 16, then little-endian how many tiles (u32),
//             the first tile's key and the last one's (u64 each), zeros
//   16 bytes a tile, in the order of their keys: key (u64), where its picture starts in the file
//             (u32), how long it is (u32)
//   the pictures, one after another
// A tile's key is zoom << 48 | x << 24 | y. A pack stays under 1.9 GB (a FAT32 file's limit is 4, the
// Recon seeks with a signed 32-bit number), so a big map is more than one, each with a run of the
// keys of its own.
import 'dart:math' as math;
import 'dart:typed_data';

/// The first bytes of every pack.
const packMagic = [0x4F, 0x53, 0x50, 0x4B, 0x31, 0x0A, 0, 0];

/// The layer a pack stands in for on the Recon: its satellite map (map_tiles.cpp k_lid).
const packLayer = 'esri-sat';

const packHead = 64, packEntry = 16, packMax = 1900000000;

/// The most packs a Recon reads off a card (map_tiles.cpp MAX_PACKS).
const packsRead = 32;

int tileKey(int z, int x, int y) => z << 48 | x << 24 | y;

(int, int, int) keyTile(int key) => (key >> 48, key >> 24 & 0xffffff, key & 0xffffff);

/// The tiles that go in: their keys in order, and how long each one's picture is. The pictures
/// themselves lie one after another in a file, in the same order (map_maker.dart).
class PackTiles {
  PackTiles(this.keys, this.lengths) : assert(keys.length == lengths.length);
  final Int64List keys;
  final Uint32List lengths;
  int get count => keys.length;

  /// The packs they make, none over [max] bytes.
  List<PackCut> cuts({int max = packMax}) {
    final out = <PackCut>[];
    var from = 0, bytes = 0, at = 0;
    for (var i = 0; i < count; i++) {
      if (i > from && packHead + packEntry * (i + 1 - from) + bytes + lengths[i] > max) {
        out.add(PackCut(this, from, i, at, bytes));
        at += bytes;
        from = i;
        bytes = 0;
      }
      bytes += lengths[i];
    }
    if (count > from) out.add(PackCut(this, from, count, at, bytes));
    return out;
  }
}

/// One pack: the tiles at [from] up to [to], whose pictures are [bytes] long together and start at
/// [dataFrom] in the file they lie in.
class PackCut {
  const PackCut(this.tiles, this.from, this.to, this.dataFrom, this.bytes);
  final PackTiles tiles;
  final int from, to, dataFrom, bytes;
  int get count => to - from;
  int get size => packHead + packEntry * count + bytes;

  /// Its first 64 bytes.
  Uint8List head() {
    final b = Uint8List(packHead)
      ..setAll(0, packMagic)
      ..setAll(8, packLayer.codeUnits);
    _put32(b, 24, count);
    _put64(b, 28, tiles.keys[from]);
    _put64(b, 36, tiles.keys[to - 1]);
    return b;
  }

  /// Its index, [piece] tiles at a time.
  Iterable<Uint8List> index({int piece = 4096}) sync* {
    var at = packHead + packEntry * count;
    for (var i = from; i < to; i += piece) {
      final n = math.min(piece, to - i);
      final b = Uint8List(n * packEntry);
      for (var k = 0; k < n; k++) {
        final len = tiles.lengths[i + k];
        _put64(b, k * packEntry, tiles.keys[i + k]);
        _put32(b, k * packEntry + 8, at);
        _put32(b, k * packEntry + 12, len);
        at += len;
      }
      yield b;
    }
  }
}

void _put32(Uint8List b, int at, int v) {
  for (var i = 0; i < 4; i++) {
    b[at + i] = v >> (8 * i) & 0xff;
  }
}

void _put64(Uint8List b, int at, int v) {
  for (var i = 0; i < 8; i++) {
    b[at + i] = v >> (8 * i) & 0xff;
  }
}

/// What a pack's first 64 bytes say; null when they are no pack's.
class PackHead {
  const PackHead(this.layer, this.count, this.first, this.last);

  static PackHead? read(Uint8List b) {
    if (b.length < packHead) return null;
    for (var i = 0; i < packMagic.length; i++) {
      if (b[i] != packMagic[i]) return null;
    }
    final v = ByteData.sublistView(b);
    final name = b.sublist(8, 24).takeWhile((c) => c != 0);
    return PackHead(String.fromCharCodes(name), v.getUint32(24, Endian.little), v.getUint64(28, Endian.little), v.getUint64(36, Endian.little));
  }

  final String layer;
  final int count, first, last;
}
