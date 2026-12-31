// A card formatted for a Recon, sector by sector: on a phone, where Android has nothing an app could ask
// to do it, and the app talks to the card reader itself (sd_card.dart AndroidCards, UsbCard.kt). A Mac and
// a Linux computer have their own way.
//
// What a Recon reads (its FatFs is built without exFAT and without GUID partition maps): FAT32, in one
// part, on the older kind of map (MBR). Laid out as the SD Association's own formatter does it: the part
// starts 4 MB in and the files on a 4 MB line, in step with the blocks a card is made of.
import 'dart:math' as math;
import 'dart:typed_data';
import 'steady.dart';

/// The sectors of a card, [sectorSize] bytes each.
abstract class Sectors {
  static const sectorSize = 512;
  int get count;
  Future<Uint8List> read(int at, int n);
  Future<void> write(int at, Uint8List b);

  /// [n] sectors of nothing.
  Future<void> zero(int at, int n);
}

/// The card cannot be one a Recon reads: too small for FAT32, or too big for the older kind of map.
class CardSizeError implements Exception {
  const CardSizeError(this.sectors);
  final int sectors;
  bool get small => sectors < Fat32Layout.least;
  @override
  String toString() => small ? 'the card is too small' : 'the card is too big';
}

/// Where everything goes on a card of [sectors].
class Fat32Layout {
  Fat32Layout._(this.sectors, this.perCluster, this.reserved, this.fatSize);

  factory Fat32Layout(int sectors) {
    if (sectors < least || sectors > most) throw CardSizeError(sectors);
    // 32 KB to a cluster, the most a FAT32 card has: a big file then takes the Recon the fewest steps to
    // find its way in. Less on a card too small for that many.
    for (var per = 64; ; per ~/= 2) {
      final fat = ((sectors - start - 32) ~/ per + 2 + 127) ~/ 128; // 4 bytes a cluster
      final head = start + 32 + 2 * fat;
      final l = Fat32Layout._(sectors, per, 32 + (line - head % line) % line, fat);
      if (l.clusters >= _leastClusters || per == 1) return l;
    }
  }

  /// 4 MB, in sectors; the part starts there.
  static const line = 8192, start = line;

  /// 64 MB; 2 TB, as far as 32 bits of sectors go.
  static const least = 131072, most = 0xFFFFFFFF;

  // fewer, and it is FAT16 to all who read it
  static const _leastClusters = 65525 + 16;

  final int sectors, perCluster, reserved, fatSize;

  /// The part's own sectors.
  int get size => sectors - start;

  /// The first of the two tables, and the files' first sector.
  int get fat => start + reserved;
  int get data => fat + 2 * fatSize;
  int get clusters => (sectors - data) ~/ perCluster;
}

Uint8List _sector(void Function(ByteData b) fill) {
  final b = Uint8List(Sectors.sectorSize);
  fill(ByteData.sublistView(b));
  return b;
}

void _text(ByteData b, int at, String s, int n) {
  for (var i = 0; i < n; i++) {
    b.setUint8(at + i, i < s.length ? s.codeUnitAt(i) : 0x20);
  }
}

// cylinder, head, sector, as the older map has them beside the number that counts
void _chs(ByteData b, int at, int sector) {
  final c = sector ~/ (255 * 63), h = sector ~/ 63 % 255, s = sector % 63 + 1;
  final far = c > 1023;
  b.setUint8(at, far ? 0xFE : h);
  b.setUint8(at + 1, far ? 0xFF : s | (c >> 2 & 0xC0));
  b.setUint8(at + 2, far ? 0xFF : c & 0xFF);
}

Uint8List _map(Fat32Layout l, int serial) => _sector((b) {
  b.setUint32(440, serial, Endian.little);
  _chs(b, 447, Fat32Layout.start);
  b.setUint8(450, 0x0C); // FAT32, by sector number
  _chs(b, 451, l.sectors - 1);
  b.setUint32(454, Fat32Layout.start, Endian.little);
  b.setUint32(458, l.size, Endian.little);
  b.setUint16(510, 0xAA55, Endian.little);
});

Uint8List _boot(Fat32Layout l, int serial, String label) => _sector((b) {
  b.setUint32(0, 0x9058EB, Endian.little);
  _text(b, 3, 'MSDOS5.0', 8);
  b.setUint16(11, Sectors.sectorSize, Endian.little);
  b.setUint8(13, l.perCluster);
  b.setUint16(14, l.reserved, Endian.little);
  b.setUint8(16, 2);
  b.setUint8(21, 0xF8);
  b.setUint16(24, 63, Endian.little);
  b.setUint16(26, 255, Endian.little);
  b.setUint32(28, Fat32Layout.start, Endian.little);
  b.setUint32(32, l.size, Endian.little);
  b.setUint32(36, l.fatSize, Endian.little);
  b.setUint32(44, 2, Endian.little); // the top folder's cluster
  b.setUint16(48, 1, Endian.little);
  b.setUint16(50, 6, Endian.little);
  b.setUint8(64, 0x80);
  b.setUint8(66, 0x29);
  b.setUint32(67, serial, Endian.little);
  _text(b, 71, label, 11);
  _text(b, 82, 'FAT32', 8);
  b.setUint16(90, 0xFEEB, Endian.little); // (a computer started from it stands still)
  b.setUint16(510, 0xAA55, Endian.little);
});

Uint8List _info(Fat32Layout l) => _sector((b) {
  b.setUint32(0, 0x41615252, Endian.little);
  b.setUint32(484, 0x61417272, Endian.little);
  b.setUint32(488, l.clusters - 1, Endian.little); // all free but the top folder's
  b.setUint32(492, 3, Endian.little);
  b.setUint16(510, 0xAA55, Endian.little);
});

Uint8List _top(String label, DateTime now) => _sector((b) {
  _text(b, 0, label, 11);
  b.setUint8(11, 0x08); // the card's name
  b.setUint16(22, now.hour << 11 | now.minute << 5 | now.second ~/ 2, Endian.little);
  b.setUint16(24, (now.year - 1980).clamp(0, 127) << 9 | now.month << 5 | now.day, Endian.little);
});

/// [d] formatted: everything on it goes. [serial] is the card's number (1A2B-3C4D), by which Android
/// knows a card again. [step] hears how far it is, 0 to 1. Cut off in the middle, the card shows as one
/// with nothing on it, to be formatted again.
Future<void> formatCard(Sectors d, {required int serial, String label = 'RECON', DateTime? now, void Function(double)? step}) async {
  final l = Fat32Layout(d.count), at = now ?? timeNow();
  // the map first and last: until the end there is nothing on it for anyone to open
  final end = l.data + l.perCluster, last = math.max(end, d.count - 34), all = end + d.count - last;
  var done = 0;
  Future<void> clear(int from, int to) async {
    for (var i = from; i < to;) {
      final n = math.min(2048, to - i);
      await d.zero(i, n);
      i += n;
      step?.call(math.min(1, (done += n) / all));
    }
  }

  await clear(0, end);
  await clear(last, d.count); // a GUID map has its second copy there
  final head = _sector((b) {
    b.setUint32(0, 0x0FFFFFF8, Endian.little);
    b.setUint32(4, 0x0FFFFFFF, Endian.little);
    b.setUint32(8, 0x0FFFFFFF, Endian.little); // the top folder: one cluster
  });
  final boot = _boot(l, serial, label), info = _info(l), third = _sector((b) => b.setUint16(510, 0xAA55, Endian.little));
  final put = <(int, Uint8List)>[
    (l.data, _top(label, at)),
    (l.fat, head),
    (l.fat + l.fatSize, head),
    for (final from in [Fat32Layout.start + 6, Fat32Layout.start]) ...[(from + 2, third), (from + 1, info), (from, boot)],
    (0, _map(l, serial)),
  ];
  for (final (i, b) in put) {
    await d.write(i, b);
  }
  // read back: a worn-out card takes everything and keeps nothing
  for (final (i, b) in put) {
    final got = await d.read(i, 1);
    for (var j = 0; j < b.length; j++) {
      if (got.length != b.length || got[j] != b[j]) throw const CardKeepsNothing();
    }
  }
}

/// What was written to the card is not on it: it is worn out, or locked without saying so.
class CardKeepsNothing implements Exception {
  const CardKeepsNothing();
  @override
  String toString() => 'the card does not keep what is written to it: it is worn out';
}

/// The numbers (1A2B-3C4D) of what is on a card, as Android calls it by them: of each part that is FAT or
/// exFAT. It shows that the card in the reader is the one that was meant.
Future<Set<String>> cardNumbers(Sectors d) async {
  bool has(Uint8List b, int at, String s) => [for (var i = 0; i < s.length; i++) b[at + i] == s.codeUnitAt(i)].every((x) => x);
  bool signed(Uint8List b) => b[510] == 0x55 && b[511] == 0xAA;
  final first = await d.read(0, 1), m = ByteData.sublistView(first), from = <int>{0};
  if (signed(first)) {
    for (var i = 446; i < 510; i += 16) {
      final kind = m.getUint8(i + 4), at = m.getUint32(i + 8, Endian.little);
      if (m.getUint8(i) & 0x7F != 0 || kind == 0 || at == 0 || at >= d.count) continue;
      if (kind != 0xEE) {
        from.add(at);
        continue;
      }
      final g = await d.read(1, 1), h = ByteData.sublistView(g);
      if (!has(g, 0, 'EFI PART')) continue;
      final list = h.getUint32(72, Endian.little), size = h.getUint32(84, Endian.little);
      if (size < 128 || size > 512 || list == 0 || list >= d.count) continue;
      final e = await d.read(list, 1), p = ByteData.sublistView(e);
      for (var j = 0; j + size <= 512; j += size) {
        final at = p.getUint32(j + 32, Endian.little); // (of 64 bits: a card has fewer than 32 of them)
        if (at > 0 && at < d.count && p.getUint32(j + 36, Endian.little) == 0) from.add(at);
      }
    }
  }
  final out = <String>{};
  for (final at in from) {
    final b = at == 0 ? first : await d.read(at, 1);
    if (!signed(b)) continue;
    final n = has(b, 3, 'EXFAT   ')
        ? 100
        : has(b, 82, 'FAT32')
        ? 67
        : has(b, 54, 'FAT')
        ? 39
        : 0;
    if (n > 0) out.add(cardNumber(ByteData.sublistView(b).getUint32(n, Endian.little)));
  }
  return out;
}

/// 1A2B-3C4D, and back; null when it is not one.
String cardNumber(int serial) {
  final h = serial.toRadixString(16).toUpperCase().padLeft(8, '0');
  return '${h.substring(0, 4)}-${h.substring(4)}';
}

int? cardSerial(String number) => RegExp(r'^[0-9A-Fa-f]{4}-[0-9A-Fa-f]{4}$').hasMatch(number) ? int.parse(number.replaceFirst('-', ''), radix: 16) : null;
