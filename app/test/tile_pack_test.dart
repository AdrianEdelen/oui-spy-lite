// The map file the app writes for a Recon's card (lib/data/tile_pack.dart): byte for byte what the
// dashboard's tilepack.py writes of the same tiles (test/tilepack_small.pak, made with it by
// tool/make_pack_fixture.py), read back the way the Recon reads one (recon_pack_reader.dart), and cut
// into more than one when it would be too big.
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/tile_pack.dart';

import 'recon_pack_reader.dart';

/// [cut] written out, its pictures taken from [data].
Uint8List packed(PackCut cut, Uint8List data) {
  final b = BytesBuilder()..add(cut.head());
  for (final i in cut.index(piece: 100)) {
    b.add(i);
  }
  b.add(Uint8List.sublistView(data, cut.dataFrom, cut.dataFrom + cut.bytes));
  return b.takeBytes();
}

void main() {
  late Directory tmp;
  setUp(() => tmp = Directory.systemTemp.createTempSync('pack'));
  tearDown(() => tmp.deleteSync(recursive: true));

  test('the same file as tilepack.py, to the byte', () {
    final was = File('test/tilepack_small.pak').readAsBytesSync();
    final h = PackHead.read(was)!;
    expect((h.layer, h.count), ('esri-sat', 300));
    // its tiles, as its own index has them
    Directory('${tmp.path}/maps').createSync();
    File('${tmp.path}/maps/small.pak').writeAsBytesSync(was);
    final card = ReconCard(tmp.path);
    final keys = card.keys(card.packs.single);
    final pics = [for (final k in keys) card.tile(keyTile(k).$1, keyTile(k).$2, keyTile(k).$3)!];
    card.close();
    final tiles = PackTiles(Int64List.fromList(keys), Uint32List.fromList([for (final p in pics) p.length]));
    final data = Uint8List.fromList([for (final p in pics) ...p]);
    final cut = tiles.cuts().single;
    expect(cut.size, was.length);
    expect(packed(cut, data), was);
  });

  test('the Recon finds every tile in it, and no other', () {
    Directory('${tmp.path}/maps').createSync();
    File('test/tilepack_small.pak').copySync('${tmp.path}/maps/SMALL.PAK'); // (a card's names may come back in capitals)
    File('${tmp.path}/maps/._SMALL.PAK').writeAsBytesSync([0, 5, 22, 7]); // a Mac's own, passed over
    final card = ReconCard(tmp.path);
    expect(card.packs.length, 1);
    final keys = card.keys(card.packs.single), have = keys.toSet();
    expect(keys, [...keys]..sort());
    for (final k in keys) {
      final (z, x, y) = keyTile(k);
      expect(tileKey(z, x, y), k);
      expect(card.tile(z, x, y), isNotNull);
      for (final (dx, dy) in const [(-1, 0), (1, 0), (0, 1), (0, -1)]) {
        if (x + dx < 0 || y + dy < 0) continue;
        expect(card.tile(z, x + dx, y + dy) != null, have.contains(tileKey(z, x + dx, y + dy)));
      }
    }
    expect(card.tile(17, 1, 1), isNull);
    expect(card.tile(0, 0, 0, layer: 'esri-dark'), isNull);
    card.close();
  });

  test('a big map is cut into files under the limit, each a run of keys of its own', () {
    final r = math.Random(3);
    const n = 5000, limit = 400000;
    final lens = Uint32List.fromList([for (var i = 0; i < n; i++) 100 + r.nextInt(900)]);
    final keys = Int64List.fromList([for (var i = 0; i < n; i++) tileKey(14, 4000 + i ~/ 50, 6000 + i % 50)]);
    final data = Uint8List.fromList([for (var i = 0; i < n; i++) ...List.filled(lens[i], i & 0xff)]);
    final cuts = PackTiles(keys, lens).cuts(max: limit);
    expect(cuts.length, greaterThan(5));
    Directory('${tmp.path}/maps').createSync();
    var to = 0;
    for (final (i, c) in cuts.indexed) {
      expect(c.from, to, reason: 'no tile left out or twice');
      to = c.to;
      expect(c.size, lessThanOrEqualTo(limit));
      if (i + 1 < cuts.length) expect(c.size + packEntry + lens[c.to], greaterThan(limit), reason: 'as full as it goes');
      final b = packed(c, data);
      expect(b.length, c.size);
      File('${tmp.path}/maps/big-part${i + 1}.pak').writeAsBytesSync(b);
    }
    expect(to, n);
    final card = ReconCard(tmp.path);
    expect(card.packs.length, cuts.length);
    for (var i = 0; i < n; i++) {
      final (z, x, y) = keyTile(keys[i]);
      final b = card.tile(z, x, y)!;
      expect((b.length, b.first, b.last), (lens[i], i & 0xff, i & 0xff));
    }
    card.close();
    // what a Recon can take: an offset it can seek to, a file FAT32 can hold
    expect(packMax, lessThan(1 << 31));
  });
}
