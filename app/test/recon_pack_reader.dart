// The Recon's own way into the map files on its card, step for step as its firmware does it
// (firmware/oui-spy-recon-blue/lib/recon_shell/src/map_tiles.cpp: the look round /maps as the card is
// mounted, openPack, packFind, packData), so the tests read what the app writes the way a Recon will.
import 'dart:io';
import 'dart:typed_data';

const _block = 256, _head = 64, _entry = 16, _maxPacks = 32, _bufN = 96 * 1024;

class ReconPack {
  ReconPack(this.path, this.f, this.layer, this.n, this.kmin, this.kmax, this.sparse);
  final String path;
  final RandomAccessFile f;
  final String layer;
  final int n, kmin, kmax;
  final List<int> sparse; // every 256th key
}

class ReconCard {
  ReconCard(String card) {
    final d = Directory('$card/maps');
    if (!d.existsSync()) return;
    for (final e in d.listSync()) {
      final name = e.path.split('/').last;
      if (name.length > 4 && name.toLowerCase().endsWith('.pak') && !name.startsWith('._')) _open(e.path);
    }
  }

  final packs = <ReconPack>[];

  static int _rd32(List<int> b, int at) => b[at] | b[at + 1] << 8 | b[at + 2] << 16 | b[at + 3] << 24;
  static int _rd64(List<int> b, int at) => _rd32(b, at) | _rd32(b, at + 4) << 32;

  void _open(String path) {
    if (packs.length == _maxPacks) return;
    final f = File(path).openSync();
    final h = f.readSync(_head);
    const magic = 'OSPK1\n\x00\x00';
    if (h.length != _head || String.fromCharCodes(h.sublist(0, 8)) != magic) return f.closeSync();
    final layer = String.fromCharCodes(h.sublist(8, 23).takeWhile((c) => c != 0));
    final n = _rd32(h, 24), kmin = _rd64(h, 28), kmax = _rd64(h, 36);
    if (n == 0) return f.closeSync();
    final ns = (n + _block - 1) ~/ _block;
    final sparse = <int>[];
    for (var i = 0; i < ns; i++) {
      f.setPositionSync(_head + i * _block * _entry);
      final e = f.readSync(_entry);
      if (e.length != _entry) return f.closeSync();
      sparse.add(_rd64(e, 0));
    }
    packs.add(ReconPack(path, f, layer, n, kmin, kmax, sparse));
  }

  /// packFind: the first pack from [from] on that has the tile, where its picture is and how long.
  (int, int, int)? find(int from, String layer, int z, int x, int y) {
    final key = z << 48 | x << 24 | y;
    for (var i = from; i < packs.length; i++) {
      final p = packs[i];
      if (key < p.kmin || key > p.kmax || p.layer != layer) continue;
      var lo = 0, hi = (p.n + _block - 1) ~/ _block;
      while (hi - lo > 1) {
        final mid = (lo + hi) ~/ 2;
        if (p.sparse[mid] <= key) {
          lo = mid;
        } else {
          hi = mid;
        }
      }
      final cnt = p.n - lo * _block < _block ? p.n - lo * _block : _block;
      p.f.setPositionSync(_head + lo * _block * _entry);
      final blk = p.f.readSync(cnt * _entry);
      if (blk.length != cnt * _entry) continue;
      var a = 0, b = cnt - 1;
      while (a <= b) {
        final m = (a + b) ~/ 2, k = _rd64(blk, m * _entry);
        if (k == key) return (i, _rd32(blk, m * _entry + 8), _rd32(blk, m * _entry + 12));
        if (k < key) {
          a = m + 1;
        } else {
          b = m - 1;
        }
      }
    }
    return null;
  }

  /// The picture of a tile, as the Recon would hand it to its decoder; null when no pack has it.
  Uint8List? tile(int z, int x, int y, {String layer = 'esri-sat'}) {
    for (var at = find(0, layer, z, x, y); at != null; at = find(at.$1 + 1, layer, z, x, y)) {
      final (i, off, len) = at;
      if (len > _bufN) continue;
      packs[i].f.setPositionSync(off);
      final b = packs[i].f.readSync(len);
      if (b.length == len) return b;
    }
    return null;
  }

  /// Every key in a pack, in the order of its index.
  List<int> keys(ReconPack p) {
    p.f.setPositionSync(_head);
    final b = p.f.readSync(p.n * _entry);
    return [for (var i = 0; i < p.n; i++) _rd64(b, i * _entry)];
  }

  void close() {
    for (final p in packs) {
      p.f.closeSync();
    }
    packs.clear();
  }
}
