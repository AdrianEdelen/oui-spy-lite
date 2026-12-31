// A card formatted by the app itself (card_format.dart, on a phone): read back with the checks the
// Recon's own FatFs makes when a card goes in (ff.c: find_volume, check_fs, mount_volume), for cards of
// every size; the one that was on it before found by its number; a card that is worn out told.
import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/card_format.dart';

/// A card that holds only what is not nothing.
class FakeSectors extends Sectors {
  FakeSectors(this.count, {this.keeps = true});
  @override
  final int count;
  final bool keeps;
  final on = <int, Uint8List>{};
  final calls = <String>[];
  int writes = 0;

  /// Stops taking anything after so many.
  int? gives;

  void _take(int at, int n) {
    if (at < 0 || n <= 0 || at + n > count) throw RangeError('$at + $n of $count');
    if (gives != null && writes >= gives!) throw StateError('pulled');
    writes++;
  }

  @override
  Future<Uint8List> read(int at, int n) async {
    if (at + n > count) throw RangeError('$at + $n of $count');
    return Uint8List.fromList([for (var i = 0; i < n; i++) ...on[at + i] ?? Uint8List(512)]);
  }

  @override
  Future<void> write(int at, Uint8List b) async {
    expect(b.length % 512, 0);
    _take(at, b.length ~/ 512);
    if (!keeps) return;
    for (var i = 0; i < b.length ~/ 512; i++) {
      on[at + i] = Uint8List.fromList(b.sublist(i * 512, i * 512 + 512));
    }
  }

  @override
  Future<void> zero(int at, int n) async {
    _take(at, n);
    on.removeWhere((k, _) => k >= at && k < at + n);
  }
}

/// What the Recon's FatFs makes of the card: null when it does not take it.
({int cluster, int clusters, int data, String name})? mounted(FakeSectors d) {
  ByteData at(int s) => ByteData.sublistView(d.on[s] ?? Uint8List(512));
  int w(ByteData b, int o) => b.getUint16(o, Endian.little);
  int dw(ByteData b, int o) => b.getUint32(o, Endian.little);
  bool boot(ByteData b) => w(b, 510) == 0xAA55 && (b.getUint8(0) == 0xEB || b.getUint8(0) == 0xE9 || b.getUint8(0) == 0xE8) && ascii.decode(d8(b, 82, 8), allowInvalid: true) == 'FAT32   ';
  final map = at(0);
  if (w(map, 510) != 0xAA55 || boot(map)) return null;
  final from = dw(map, 446 + 8), kind = map.getUint8(446 + 4);
  if (from == 0 || kind != 0x0C || !boot(at(from))) return null;
  final b = at(from);
  if (w(b, 11) != 512 || w(b, 17) != 0 || w(b, 42) != 0) return null;
  final fat = dw(b, 36), per = b.getUint8(13), reserved = w(b, 14), all = dw(b, 32);
  if (b.getUint8(16) != 2 || per == 0 || per & (per - 1) != 0 || reserved == 0) return null;
  final n = (all - reserved - 2 * fat) ~/ per;
  if (n <= 0xFFF5 || n > 0x0FFFFFF5) return null; // FAT16, or too many
  if (fat < ((n + 2) * 4 + 511) ~/ 512) return null;
  final info = at(from + w(b, 48)), top = from + reserved + 2 * fat + (dw(b, 44) - 2) * per;
  if (dw(info, 0) != 0x41615252 || dw(info, 484) != 0x61417272 || w(info, 510) != 0xAA55 || dw(info, 488) != n - 1) return null;
  for (final t in [from + reserved, from + reserved + fat]) {
    if (dw(at(t), 0) & 0x0FFFFFFF != 0x0FFFFFF8 || dw(at(t), 4) & 0x0FFFFFFF != 0x0FFFFFFF || dw(at(t), 8) < 0x0FFFFFF8 || dw(at(t), 12) != 0) return null;
  }
  if (at(top).getUint8(11) != 8 || at(top).getUint8(32) != 0) return null;
  expect(d.on[from + 6], d.on[from], reason: 'its spare copy');
  expect((dw(map, 446 + 12), all), (d.count - from, d.count - from), reason: 'all of the card');
  return (cluster: per * 512, clusters: n, data: from + reserved + 2 * fat, name: ascii.decode(d8(at(top), 0, 11)).trim());
}

List<int> d8(ByteData b, int at, int n) => [for (var i = 0; i < n; i++) b.getUint8(at + i)];

Uint8List sector(Map<int, Object> put) {
  final b = Uint8List(512), d = ByteData.sublistView(b);
  put.forEach((at, v) => v is String ? b.setAll(at, ascii.encode(v)) : d.setUint32(at, v as int, Endian.little));
  b[510] = 0x55;
  b[511] = 0xAA;
  return b;
}

const gb = 1000 * 1000 * 1000 ~/ 512;

void main() {
  test('a card of any size, as the Recon reads it: FAT32, all of it, its files on a 4 MB line', () async {
    for (final (size, cluster) in [
      (131072, 512),
      (250000, 1024),
      (1 * gb, 8192),
      (2 * gb, 16384),
      (4 * gb, 32768),
      (8 * gb, 32768),
      (16 * gb, 32768),
      (32 * gb, 32768),
      (64 * gb + 12345, 32768),
      (128 * gb, 32768),
      (512 * gb + 7, 32768),
      (2000 * gb, 32768),
      (0xFFFFFFFF, 32768),
    ]) {
      final d = FakeSectors(size), steps = <double>[];
      await formatCard(d, serial: 0x1A2B3C4D, now: DateTime(2026, 12, 12), step: steps.add);
      final m = mounted(d);
      expect(m, isNotNull, reason: '$size');
      expect((m!.cluster, m.data % 8192, m.name), (cluster, 0, 'RECON'), reason: '$size');
      expect(size - m.data - m.clusters * m.cluster ~/ 512, lessThan(m.cluster ~/ 512), reason: 'nothing left over');
      expect(await cardNumbers(d), {'1A2B-3C4D'});
      expect(steps.last, 1);
      expect([for (var i = 1; i < steps.length; i++) steps[i] >= steps[i - 1]].every((x) => x), isTrue);
    }
  });

  test('a card too small, or too big for the older kind of map, is told and not touched', () async {
    for (final (size, small) in [(1000, true), (131071, true), (0x100000000, false)]) {
      final d = FakeSectors(size);
      await expectLater(formatCard(d, serial: 1), throwsA(isA<CardSizeError>().having((e) => e.small, 'small', small)));
      expect(d.writes, 0);
    }
  });

  test('cut off anywhere, the card has nothing on it to open, and can be formatted again', () async {
    final whole = FakeSectors(8 * gb);
    await formatCard(whole, serial: 5);
    for (var n = 1; n < whole.writes; n++) {
      final d = FakeSectors(8 * gb)..on[0] = sector({446 + 4: 7, 446 + 8: 2048, 446 + 12: 1000});
      d.gives = n;
      await expectLater(formatCard(d, serial: 5), throwsStateError);
      expect(mounted(d), isNull, reason: 'after $n');
      expect(d.on[0], isNull, reason: 'the old map went first');
      d.gives = null;
      await formatCard(d, serial: 5);
      expect(mounted(d), isNotNull);
    }
  });

  test('a card that keeps nothing of what is written to it is told', () async {
    await expectLater(formatCard(FakeSectors(32 * gb, keeps: false), serial: 5), throwsA(isA<CardKeepsNothing>()));
  });

  test('the number of what is on a card: exFAT or FAT, in parts of either kind of map or with none; all of the old gone after', () async {
    final exfat = sector({3: 'EXFAT   ', 100: 0x6B1D8B53}), fat32 = sector({82: 'FAT32   ', 67: 0x77261424}), fat16 = sector({54: 'FAT16   ', 39: 0x00010002});
    final size = 64 * gb;
    // as a big card is sold: one part, exFAT
    expect(await cardNumbers(FakeSectors(size)..on[0] = sector({446 + 4: 7, 446 + 8: 32768, 446 + 12: size - 32768})..on[32768] = exfat), {'6B1D-8B53'});
    // two parts, of FAT
    expect(
      await cardNumbers(FakeSectors(size)..on[0] = sector({446 + 4: 0x0C, 446 + 8: 8192, 462 + 4: 6, 462 + 8: 900000})..on[8192] = fat32..on[900000] = fat16),
      {'7726-1424', '0001-0002'},
    );
    // no map at all
    expect(await cardNumbers(FakeSectors(size)..on[0] = exfat), {'6B1D-8B53'});
    // a GUID map, as a Mac makes
    final guid = FakeSectors(size)
      ..on[0] = sector({446 + 4: 0xEE, 446 + 8: 1, 446 + 12: 0xFFFFFFFF})
      ..on[1] = sector({0: 'EFI PART', 72: 2, 80: 128, 84: 128})
      ..on[2] = sector({0: 0x1234, 32: 40, 128: 0x1234, 128 + 32: 409640})
      ..on[409640] = exfat
      ..on[size - 1] = sector({0: 'EFI PART'});
    expect(await cardNumbers(guid), {'6B1D-8B53'});
    // nothing, and rubbish
    expect(await cardNumbers(FakeSectors(size)), isEmpty);
    expect(await cardNumbers(FakeSectors(size)..on[0] = Uint8List.fromList([for (var i = 0; i < 510; i++) i * 7 & 255, 0x55, 0xAA])), isEmpty);

    await formatCard(guid, serial: cardSerial('6B1D-8B53')!);
    expect(await cardNumbers(guid), {'6B1D-8B53'}, reason: 'Android knows it again');
    expect(guid.on.keys.where((k) => k == 1 || k == 2 || k == size - 1), isEmpty, reason: 'of the GUID map nothing is left, nor of its spare copy at the end');
    expect(mounted(guid), isNotNull);
  });

  test('a number as Android writes it, and back', () {
    expect(cardNumber(0x1A2B), '0000-1A2B');
    expect((cardSerial('0000-1a2b'), cardSerial('FFFF-FFFF'), cardSerial(''), cardSerial('0123456789abcdef')), (0x1A2B, 0xFFFFFFFF, null, null));
  });
}
