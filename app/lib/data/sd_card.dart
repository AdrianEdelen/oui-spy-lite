// The microSD card a map file goes on (map_maker.dart), in this machine's card reader: which cards are
// in, whether a Recon can read them (FAT32: exFAT, as most cards over 32 GB are sold, it cannot), and
// the files in their /maps folder.
//
// On a computer a card is a folder like any other, written with plain file calls. The Mac says which
// folders are cards (MainFlutterWindow.swift Cards, channel ouispy/cards), Linux through lsblk; any
// other folder can be picked instead, to carry over to a card later. On a phone a card in a USB-C
// reader is reached through Android's own folder picker (CardPlugin.kt, the same channel): picked once,
// kept from then on.
//
// A card a Recon cannot read, the app formats: the Mac and Linux have their own way to, which it asks;
// on a phone it does it itself, sector by sector (card_format.dart).
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import 'card_format.dart';
import 'map_area.dart' show sizeText;

/// How a card is formatted, as far as a Recon goes.
enum CardFormat { fat, exfat, other, unknown }

class CardInfo {
  const CardInfo(this.id, this.name, {this.format = CardFormat.fat, this.formatName = 'FAT32', this.gpt = false, this.free, this.size, this.readOnly = false, this.locked = false, this.folder = false, this.closed = false, this.device = '', this.whole = '', this.all});

  /// Where it is: its folder; on a phone, what Android gave for it.
  final String id;
  final String name;
  final CardFormat format;
  final String formatName;

  /// Laid out with a GUID partition map, as Disk Utility does when not told otherwise: a Recon's card
  /// reader knows the older kind only (its FatFs is built without: FF_LBA64 0), and finds nothing.
  final bool gpt;

  /// Bytes free, and in all; null when the machine does not say.
  final int? free, size;

  /// Nothing can be written to it as it is; [locked]: by the little switch on its adapter, so it cannot be
  /// formatted either.
  final bool readOnly, locked;

  /// Not a card: a folder on this machine, its files to be copied to a card by hand.
  final bool folder;

  /// In the reader, but not opened by the system yet (Linux without automatic opening).
  final bool closed;

  /// What the system ejects it by (Linux: /dev/sdb1).
  final String device;

  /// The whole card, of which this may be only a part: what is formatted (Mac: disk4, Linux: /dev/sdb, a
  /// phone: usb). Empty when the app cannot format it: a folder, a drive, the phone's own slot.
  final String whole;

  /// Bytes on the whole card, when the machine says.
  final int? all;

  /// Whether a map can be written to it, for a Recon to read.
  bool get good => !readOnly && !closed && (folder || (!gpt && (format == CardFormat.fat || format == CardFormat.unknown)));

  /// Formatting is what it needs first, and the app can do that here.
  bool get toFormat => whole.isNotEmpty && !locked && (gpt || readOnly || format == CardFormat.exfat || format == CardFormat.other);

  /// "29.1 GB free".
  String get freeText => free == null ? '' : '${sizeText(free!)} free';

  @override
  bool operator ==(Object other) =>
      other is CardInfo &&
      other.id == id &&
      other.name == name &&
      other.format == format &&
      other.gpt == gpt &&
      other.free == free &&
      other.size == size &&
      other.readOnly == readOnly &&
      other.locked == locked &&
      other.folder == folder &&
      other.closed == closed &&
      other.whole == whole &&
      other.all == all;
  @override
  int get hashCode => Object.hash(id, name, format, gpt, free, size, readOnly, locked, folder, closed, whole, all);
}

/// What went wrong with a card; busy: something else has it open.
enum CardFail { full, gone, locked, denied, busy, other }

class CardError implements Exception {
  const CardError(this.why, [this.said = '']);
  final CardFail why;

  /// The system's own words, for what none of the others covers.
  final String said;
  @override
  String toString() => 'CardError(${why.name}${said.isEmpty ? '' : ': $said'})';
}

/// A card in a phone's own slot, before it is picked. Android lets no app at such a card whole, only at
/// a folder on it: it has a maps folder to pick ([maps]), or one has to be made first ([bare]).
enum OwnSlot { none, bare, maps }

/// This machine's card readers.
abstract class CardReader {
  const CardReader();

  static CardReader I = CardReader.here();

  factory CardReader.here() => switch (defaultTargetPlatform) {
    TargetPlatform.macOS => const MacCards(),
    TargetPlatform.linux => const LinuxCards(),
    TargetPlatform.android => const AndroidCards(),
    TargetPlatform.iOS => const NoCards('Not on an iPhone: use a computer or an Android phone with a card reader.'),
    _ => const NoCards('Not on this computer yet: use a Mac, a Linux computer or an Android phone with a card reader.'),
  };

  /// Why this machine cannot write a card; null when it can.
  String? get cannot => null;

  /// A card shows by itself when it goes in; else (a phone) it is picked first ([pick]), and that one
  /// alone shows from then on.
  bool get finds;

  /// The cards that are in now (a phone: the one picked before, while it is in). What a phone says is
  /// free on it is from when it was last tried, which writes to it: now, with [fresh].
  Future<List<CardInfo>> cards({bool fresh = false});

  /// The card or folder picked in the system's own picker; null when none was.
  Future<CardInfo?> pick();
  Future<OwnSlot> slot() async => OwnSlot.none;

  /// The folder at [at], picked before, as it is now; null when it is not there any more.
  Future<CardInfo?> folder(String at) async {
    if (!await Directory(at).exists()) return null;
    final room = (await diskRoom([at]))[at];
    return CardInfo(at, at.split('/').last, format: CardFormat.other, formatName: '', free: room?.$1, size: room?.$2, folder: true);
  }

  CardDisk open(CardInfo c);

  /// Whether the app can make a card safe to take out. Null when it did, else what stood in the way.
  bool get ejects => false;
  Future<String?> eject(CardInfo c) async => null;

  /// The card in the reader when none shows here: on a phone, one not picked yet, or one Android cannot
  /// open. It is the app's until it is formatted or given back ([giveBack]). Throws a [CardError] when
  /// there is none.
  Future<CardInfo> inReader() async => throw const CardError(CardFail.gone);
  Future<void> giveBack() async {}

  /// Card [c] made one for a Recon: FAT32, all of it, named RECON, with nothing on it. Throws a
  /// [CardError] when it was not. [step] hears how far it is, where that is known.
  Future<void> format(CardInfo c, {void Function(double)? step}) async => throw const CardError(CardFail.other);
}

class NoCards extends CardReader {
  const NoCards(this.why);
  final String why;
  @override
  String? get cannot => why;
  @override
  bool get finds => false;
  @override
  Future<List<CardInfo>> cards({bool fresh = false}) async => const [];
  @override
  Future<CardInfo?> pick() async => null;
  @override
  CardDisk open(CardInfo c) => throw const CardError(CardFail.other);
}

/// A file in a card's /maps.
class CardEntry {
  const CardEntry(this.name, this.size);
  final String name;
  final int size;
}

/// A card's /maps folder. Every call throws a [CardError] when the card says no.
abstract class CardDisk {
  /// The folder made if it was not there, and tried: a card that cannot be written says so here.
  Future<void> ready();
  Future<List<CardEntry>> list();

  /// Bytes free now; null when the machine does not say.
  Future<int?> free();

  /// A new file, in place of any of that name.
  Future<CardFile> create(String name);

  /// A file given its name, and that onto the card itself.
  Future<void> rename(String from, String to);

  /// Gone, or never there: both fine.
  Future<void> delete(String name);

  /// [n] bytes of a file from [at]; fewer at its end.
  Future<Uint8List> read(String name, int at, int n);
}

/// A file being written to a card, from its start to its end.
abstract class CardFile {
  Future<void> write(Uint8List b);

  /// [n] bytes of the file [path] on this machine, from [at].
  Future<void> copy(String path, int at, int n);

  /// Everything written so far onto the card itself, not only on its way there.
  Future<void> flush();
  Future<void> close();
}

// ------------------------------------------------------------------ a folder

/// A card (or a folder standing in for one) as the computer has it: a folder.
class FolderDisk extends CardDisk {
  FolderDisk(this.root);
  final String root;

  /// Its maps folder; [root] itself when that is what was picked.
  String get maps => root.split('/').last.toLowerCase() == 'maps' ? root : '$root/maps';

  Future<T> _do<T>(Future<T> Function() f) async {
    try {
      return await f();
    } on FileSystemException catch (e) {
      throw errorOf(e);
    }
  }

  /// The system's error as a card's. The numbers are the same on the Mac and Linux.
  CardError errorOf(FileSystemException e) {
    final code = e.osError?.errorCode ?? 0;
    final said = e.osError?.message ?? e.message;
    if (code == 28 || code == 69 || code == 122) return CardError(CardFail.full, said); // ENOSPC, EDQUOT
    if (code == 30) return CardError(CardFail.locked, said); // EROFS
    if (!Directory(root).existsSync()) return CardError(CardFail.gone, said);
    if (code == 1 || code == 13) return CardError(CardFail.denied, said); // EPERM, EACCES
    if (code == 5 || code == 6 || code == 19) return CardError(CardFail.gone, said); // EIO, ENXIO, ENODEV
    return CardError(CardFail.other, said);
  }

  @override
  Future<void> ready() => _do(() async {
    if (!await Directory(root).exists()) throw const CardError(CardFail.gone);
    await Directory(maps).create();
    final t = File('$maps/ouispy.tmp');
    await t.writeAsBytes(const [0]);
    await t.delete();
  });

  @override
  Future<List<CardEntry>> list() => _do(() async {
    final d = Directory(maps);
    if (!await d.exists()) return const [];
    return [
      await for (final e in d.list())
        if (e is File) CardEntry(e.path.split('/').last, await e.length()),
    ];
  });

  @override
  Future<int?> free() => diskFree(root);

  @override
  Future<CardFile> create(String name) => _do(() async => _FolderFile(this, await File('$maps/$name').open(mode: FileMode.write)));

  @override
  Future<void> rename(String from, String to) => _do(() async {
    final f = await File('$maps/$from').rename('$maps/$to');
    // its new name onto the card too, not only on its way there: the card may be pulled right after
    final o = await f.open(mode: FileMode.append);
    try {
      await o.flush();
    } finally {
      await o.close();
    }
  });

  @override
  Future<void> delete(String name) => _do(() async {
    final f = File('$maps/$name');
    if (await f.exists()) await f.delete();
  });

  @override
  Future<Uint8List> read(String name, int at, int n) => _do(() async {
    final f = await File('$maps/$name').open();
    try {
      await f.setPosition(at);
      return await f.read(n);
    } finally {
      await f.close();
    }
  });
}

class _FolderFile extends CardFile {
  _FolderFile(this.disk, this.out);
  final FolderDisk disk;
  final RandomAccessFile out;
  RandomAccessFile? _src;
  String _path = '';

  @override
  Future<void> write(Uint8List b) => disk._do(() => out.writeFrom(b));

  @override
  Future<void> copy(String path, int at, int n) async {
    if (path != _path) {
      await _src?.close();
      _src = await File(path).open();
      _path = path;
    }
    await _src!.setPosition(at);
    final b = await _src!.read(n);
    if (b.length != n) throw CardError(CardFail.other, 'the map on this machine is cut short');
    await write(b);
  }

  @override
  Future<void> flush() => disk._do(() => out.flush());

  @override
  Future<void> close() async {
    try {
      await _src?.close();
    } catch (_) {}
    _src = null;
    await disk._do(() => out.close());
  }
}

/// Bytes free where [path] is, as `df` has it (a Mac, Linux); null when it does not say.
Future<int?> diskFree(String path) async => (await diskRoom([path]))[path]?.$1;

/// Free and in all, for each of [paths] that `df` knows.
Future<Map<String, (int, int)>> diskRoom(List<String> paths) async {
  if (paths.isEmpty || !(Platform.isMacOS || Platform.isLinux)) return const {};
  final out = <String, (int, int)>{};
  for (final p in paths) {
    try {
      final r = await Process.run('df', ['-kP', p], environment: const {'LC_ALL': 'C'});
      final got = dfRoom(r.stdout as String);
      if (got != null) out[p] = got;
    } catch (_) {}
  }
  return out;
}

/// `df -kP`'s answer for one path: free and in all, in bytes.
(int, int)? dfRoom(String said) {
  for (final l in const LineSplitter().convert(said).skip(1)) {
    // Filesystem 1024-blocks Used Available Capacity Mounted on: a name in front may have blanks
    final m = RegExp(r'\s(\d+)\s+(\d+)\s+(\d+)\s+(\d+%|-)\s').firstMatch(l);
    if (m != null) return (int.parse(m[3]!) * 1024, int.parse(m[1]!) * 1024);
  }
  return null;
}

// --------------------------------------------------------------------- the Mac

class MacCards extends CardReader {
  const MacCards({this.images = false});

  /// Disk images taken for cards: to try the app without one, never in it.
  final bool images;
  static const _ch = MethodChannel('ouispy/cards');

  @override
  bool get finds => true;
  @override
  bool get ejects => true;

  @override
  Future<List<CardInfo>> cards({bool fresh = false}) async {
    try {
      final l = await _ch.invokeListMethod<Map<dynamic, dynamic>>('list') ?? const [];
      return cardsOf([for (final m in l) m.cast<String, dynamic>()], images: images);
    } catch (_) {
      return const [];
    }
  }

  /// The volumes that are cards, the ones a Recon can read first. One it cannot read is here only when
  /// it is on a medium that comes out of its reader: what is said of it is how to erase it, and that
  /// must never be said of somebody's backup drive. Not a disk image, not a drive of the Mac's own.
  static List<CardInfo> cardsOf(List<Map<String, dynamic>> volumes, {bool images = false}) {
    final out = <CardInfo>[];
    for (final v in volumes) {
      final f = _format('${v['fs'] ?? ''}'.toLowerCase()), image = v['image'] == true && !images;
      if (image && f != CardFormat.fat) continue;
      final c = _info(v, f, '${v['desc'] ?? ''}', card: v['removable'] == true && !image);
      if (c.good || v['removable'] == true) out.add(c);
    }
    return out..sort((a, b) => (a.good ? 0 : 1) - (b.good ? 0 : 1));
  }

  static CardFormat _format(String fs) => switch (fs) {
    'msdos' => CardFormat.fat,
    'exfat' => CardFormat.exfat,
    _ => CardFormat.other,
  };

  static CardInfo _info(Map<String, dynamic> v, CardFormat f, String desc, {bool folder = false, bool card = false}) => CardInfo(
    '${v['path']}'.isEmpty ? '/dev/${v['disk']}' : '${v['path']}', // (none: the Mac opened nothing of it)
    '${v['name'] ?? 'SD card'}',
    format: f,
    formatName: switch (f) {
      CardFormat.fat => 'FAT32',
      CardFormat.exfat => 'exFAT',
      _ => desc,
    },
    gpt: v['gpt'] == true,
    free: (v['free'] as num?)?.toInt(),
    size: (v['total'] as num?)?.toInt(),
    readOnly: v['readOnly'] == true,
    locked: v['locked'] == true,
    folder: folder,
    closed: '${v['path']}'.isEmpty,
    whole: card ? '${v['disk'] ?? ''}' : '',
    all: card ? (v['diskSize'] as num?)?.toInt() : null,
  );

  /// A folder picked: the card it is on when it is on one (the map goes in the card's own /maps),
  /// else the folder itself.
  @override
  Future<CardInfo?> pick() async {
    final m = await _ch.invokeMapMethod<String, dynamic>('pick');
    if (m == null) return null;
    final card = m['root'] == '/' ? const <CardInfo>[] : cardsOf([{...m, 'path': m['root'], 'name': m['volume']}], images: images);
    return card.isNotEmpty ? card.first : _info(m, _format('${m['fs'] ?? ''}'.toLowerCase()), '${m['desc'] ?? ''}', folder: true);
  }

  @override
  CardDisk open(CardInfo c) => FolderDisk(c.id);

  @override
  Future<String?> eject(CardInfo c) async {
    try {
      return await _ch.invokeMethod<String>('eject', {'path': c.id});
    } catch (e) {
      return '$e';
    }
  }

  @override
  Future<void> format(CardInfo c, {void Function(double)? step}) => _said(() => _ch.invokeMethod<void>('format', {'disk': c.whole, 'size': c.all, if (images) 'image': true}));
}

/// [f], what the system says against it as a [CardError].
Future<T> _said<T>(Future<T> Function() f) async {
  try {
    return await f();
  } on PlatformException catch (e) {
    throw CardError(CardFail.values.asNameMap()[e.code] ?? CardFail.other, e.message ?? '');
  }
}

// ----------------------------------------------------------------------- Linux

class LinuxCards extends CardReader {
  const LinuxCards();
  static const _ch = MethodChannel('ouispy/desk');

  @override
  bool get finds => true;
  @override
  bool get ejects => true;

  @override
  Future<List<CardInfo>> cards({bool fresh = false}) async {
    try {
      const what = 'NAME,LABEL,FSTYPE,MOUNTPOINT,RM,HOTPLUG,RO,SIZE';
      Future<ProcessResult> ask(String of) => Process.run('lsblk', ['-J', '-b', '-o', of], environment: const {'LC_ALL': 'C'});
      var r = await ask('$what,PTTYPE');
      if (r.exitCode != 0) r = await ask(what); // (one too old to know how a disk is laid out)
      final found = cardsOf(jsonDecode(r.stdout as String) as Map<String, dynamic>, soldered: _soldered);
      final room = await diskRoom([for (final c in found) if (!c.closed) c.id]);
      return [for (final c in found) _with(c, room[c.id])];
    } catch (_) {
      return const [];
    }
  }

  static CardInfo _with(CardInfo c, (int, int)? room, {String? whole, int? all}) => CardInfo(
    c.id,
    c.name,
    format: c.format,
    formatName: c.formatName,
    gpt: c.gpt,
    free: room?.$1 ?? c.free,
    size: room?.$2 ?? c.size,
    readOnly: c.readOnly,
    locked: c.locked,
    folder: c.folder,
    closed: c.closed,
    device: c.device,
    whole: whole ?? c.whole,
    all: all ?? c.all,
  );

  /// Storage soldered into the computer, which Linux names as it names a card in a built-in reader
  /// (mmcblk0): its kind says MMC, a card's SD.
  static bool _soldered(String disk) {
    try {
      return disk.startsWith('mmcblk') && File('/sys/block/$disk/device/type').readAsStringSync().trim() == 'MMC';
    } catch (_) {
      return false;
    }
  }

  /// The cards in `lsblk -J`'s answer: what is opened where a desktop opens what is plugged in
  /// (/media, /run/media, /mnt), or is plugged in and not opened yet. Never a disk the system runs
  /// from, nor one [soldered] in. As on the Mac, one a Recon cannot read is here only when it is on a
  /// medium that comes out of its reader (a USB drive's does not), and has nothing on it a Recon reads.
  static List<CardInfo> cardsOf(Map<String, dynamic> said, {bool Function(String disk)? soldered}) {
    final out = <CardInfo>[];
    bool yes(Object? v) => v == true || v == 1 || v == '1';
    bool media(String at) => at.startsWith('/media/') || at.startsWith('/run/media/') || at.startsWith('/mnt/');
    List<Map<String, dynamic>> kids(Map<String, dynamic> d) => (d['children'] as List?)?.cast<Map<String, dynamic>>() ?? const [];
    bool ours(Map<String, dynamic> d) {
      final at = '${d['mountpoint'] ?? ''}';
      return (at.isNotEmpty && !media(at)) || kids(d).any(ours);
    }

    void look(Map<String, dynamic> d, bool plugged0, bool ro0, List<CardInfo> out) {
      final plugged = plugged0 || yes(d['rm']) || yes(d['hotplug']), ro = ro0 || yes(d['ro']);
      final fs = '${d['fstype'] ?? ''}'.toLowerCase(), at = '${d['mountpoint'] ?? ''}', dev = '/dev/${d['name']}';
      if (fs.isNotEmpty && (media(at) || (plugged && at.isEmpty)) && !fs.startsWith('squash') && !fs.startsWith('iso')) {
        final f = switch (fs) {
          'vfat' || 'msdos' => CardFormat.fat,
          'exfat' => CardFormat.exfat,
          _ => CardFormat.other,
        };
        final size = num.tryParse('${d['size']}')?.toInt();
        out.add(
          CardInfo(
            at.isEmpty ? dev : at,
            '${d['label'] ?? ''}'.isNotEmpty ? '${d['label']}' : (at.isEmpty ? '${d['name']}' : at.split('/').last),
            format: f,
            formatName: switch (f) {
              CardFormat.fat => 'FAT32',
              CardFormat.exfat => 'exFAT',
              _ => fs,
            },
            gpt: d['pttype'] == 'gpt',
            size: size,
            readOnly: ro,
            locked: ro,
            closed: at.isEmpty,
            device: dev,
          ),
        );
      }
      for (final k in kids(d)) {
        look(k, plugged, ro, out);
      }
    }

    for (final d in ((said['blockdevices'] as List?) ?? const []).cast<Map<String, dynamic>>()) {
      final disk = '${d['name']}', on = <CardInfo>[];
      if (ours(d) || (soldered?.call(disk) ?? false)) continue;
      look(d, false, false, on);
      // a card, not a drive nor a CD: one that comes out of its reader, or is in a built-in one
      final card = RegExp(r'^sd[a-z]+$').hasMatch(disk) && yes(d['rm']) || RegExp(r'^mmcblk\d+$').hasMatch(disk);
      final size = num.tryParse('${d['size']}')?.toInt() ?? 0;
      if (card && on.isEmpty && size > 0) {
        on.add(CardInfo('/dev/$disk', 'SD card', format: CardFormat.other, formatName: '', size: size, readOnly: yes(d['ro']), locked: yes(d['ro']), closed: true, device: '/dev/$disk'));
      }
      final fat = [for (final c in on) if (c.format == CardFormat.fat && !c.gpt && !c.readOnly) c];
      for (final c in fat.isNotEmpty ? fat : (card ? on : const <CardInfo>[])) {
        out.add(card ? _with(c, null, whole: '/dev/$disk', all: size) : c);
      }
    }
    return out..sort((a, b) => (a.good ? 0 : 1) - (b.good ? 0 : 1));
  }

  @override
  Future<CardInfo?> pick() async {
    final at = await _ch.invokeMethod<String>('pickFolder', {'title': 'Where the map goes'});
    if (at == null || at.isEmpty) return null;
    // on a card: the card
    for (final c in await cards()) {
      if (!c.closed && (at == c.id || at.startsWith('${c.id}/'))) return c;
    }
    final room = await diskRoom([at]);
    return CardInfo(at, at.split('/').last, format: CardFormat.other, formatName: '', free: room[at]?.$1, size: room[at]?.$2, folder: true);
  }

  @override
  CardDisk open(CardInfo c) => FolderDisk(c.id);

  @override
  Future<String?> eject(CardInfo c) async {
    for (final cmd in [
      if (c.device.isNotEmpty) ['udisksctl', 'unmount', '-b', c.device],
      ['umount', c.id],
    ]) {
      try {
        final r = await Process.run(cmd.first, cmd.sublist(1));
        if (r.exitCode == 0) return null;
        if (cmd.first == 'umount') return '${r.stderr}'.trim();
      } catch (_) {} // not on this computer: the other way
    }
    return 'this computer has no way for the app to do it: use its file manager';
  }

  @override
  Future<void> format(CardInfo c, {void Function(double)? step}) => _said(() => _ch.invokeMethod<void>('formatCard', {'disk': c.whole, 'size': c.all}));
}

// ---------------------------------------------------------------------- Android

class AndroidCards extends CardReader {
  const AndroidCards();
  static const _ch = MethodChannel('ouispy/cards');

  @override
  bool get finds => false;

  @override
  Future<List<CardInfo>> cards({bool fresh = false}) async {
    try {
      final m = await _ch.invokeMapMethod<String, dynamic>('kept', {'fresh': fresh});
      return m == null ? const [] : [infoOf(m)];
    } catch (_) {
      return const [];
    }
  }

  @override
  Future<CardInfo?> pick() async {
    final m = await _said(() => _ch.invokeMapMethod<String, dynamic>('pick'));
    if (m == null) return null;
    final at = '${m['path'] ?? ''}'.toLowerCase();
    if (m['phone'] != true && at.isNotEmpty && at != 'maps') throw const CardError(CardFail.other, 'a Recon looks for its maps in the folder named maps, at the top of the card. Pick that one, or make it there');
    return infoOf(m);
  }

  @override
  Future<OwnSlot> slot() async {
    try {
      return switch (await _ch.invokeMethod<String>('slot')) {
        'maps' => OwnSlot.maps,
        'bare' => OwnSlot.bare,
        _ => OwnSlot.none,
      };
    } catch (_) {
      return OwnSlot.none;
    }
  }

  /// The phone's screen kept on, while a map is made with the app in front: locked, Android would hold
  /// the app still, and the map with it.
  static Future<void> awake(bool on) async {
    try {
      await _ch.invokeMethod<void>('awake', {'on': on});
    } catch (_) {}
  }

  /// What CardPlugin.kt says of a picked folder: on the phone's own storage it is only a folder.
  static CardInfo infoOf(Map<String, dynamic> m) {
    final fs = '${m['fs'] ?? ''}'.toLowerCase();
    final folder = m['phone'] == true;
    final f = switch (fs) {
      'vfat' || 'msdos' => CardFormat.fat,
      'exfat' || 'texfat' => CardFormat.exfat,
      '' => CardFormat.unknown,
      _ => CardFormat.other,
    };
    return CardInfo(
      '${m['uri']}',
      '${m['name'] ?? ''}',
      format: f,
      formatName: switch (f) {
        CardFormat.fat => 'FAT32',
        CardFormat.exfat => 'exFAT',
        CardFormat.unknown => '',
        _ => fs,
      },
      free: (m['free'] as num?)?.toInt(),
      size: (m['total'] as num?)?.toInt(),
      readOnly: m['readOnly'] == true,
      locked: m['readOnly'] == true, // (as far as Android tells)
      folder: folder,
      whole: !folder && m['usb'] == true && _numbered('${m['uri']}').isNotEmpty ? 'usb' : '',
      all: folder ? null : (m['total'] as num?)?.toInt(),
    );
  }

  @override
  CardDisk open(CardInfo c) => _TreeDisk(c.id);

  // The card in a USB reader is the app's own while it formats it: Android is made to let go of it.
  static Future<(Sectors, Map<String, dynamic>)> _take() async {
    final m = (await _TreeDisk._call<Map<dynamic, dynamic>>('usbOpen', const {}))!.cast<String, dynamic>();
    return (_UsbSectors((m['sectors'] as num).toInt()), m);
  }

  @override
  Future<void> giveBack() async {
    try {
      await _ch.invokeMethod<void>('usbClose');
    } catch (_) {}
  }

  @override
  Future<CardInfo> inReader() async {
    final (d, m) = await _take();
    return CardInfo('', 'the card in ${m['name'] ?? 'the reader'}', format: CardFormat.unknown, formatName: '', readOnly: m['locked'] == true, locked: m['locked'] == true, whole: 'usb', all: d.count * Sectors.sectorSize);
  }

  // the number Android knows a picked card by (1A2B-3C4D); empty when it has another kind
  static String _numbered(String uri) => RegExp(r'/tree/([0-9A-F]{4}-[0-9A-F]{4})(%3A|:)', caseSensitive: false).firstMatch(uri)?[1]?.toUpperCase() ?? '';

  @override
  Future<void> format(CardInfo c, {void Function(double)? step}) async {
    try {
      final (d, m) = await _take();
      if (m['locked'] == true) throw const CardError(CardFail.locked);
      final number = _numbered(c.id);
      // the one that was picked, and not another that is in the reader by now
      if (c.id.isNotEmpty && !(await cardNumbers(d)).contains(number)) throw const CardError(CardFail.other, 'the card in the USB reader is not the one picked here');
      // it keeps its number: Android then still lets the app at it, and it need not be picked again
      await formatCard(d, serial: cardSerial(number) ?? math.Random().nextInt(0xFFFFFFFF), step: step);
    } on CardSizeError catch (e) {
      throw CardError(CardFail.other, '$e');
    } on CardKeepsNothing catch (e) {
      throw CardError(CardFail.other, '$e');
    } finally {
      await giveBack();
    }
  }
}

/// The card in a phone's USB reader.
class _UsbSectors extends Sectors {
  _UsbSectors(this.count);
  @override
  final int count;
  @override
  Future<Uint8List> read(int at, int n) async => await _TreeDisk._call<Uint8List>('usbRead', {'at': at, 'n': n}) ?? Uint8List(0);
  @override
  Future<void> write(int at, Uint8List b) => _TreeDisk._call<void>('usbWrite', {'at': at, 'bytes': b});
  @override
  Future<void> zero(int at, int n) => _TreeDisk._call<void>('usbZero', {'at': at, 'n': n});
}

class _TreeDisk extends CardDisk {
  _TreeDisk(this.uri);
  final String uri;

  static Future<T?> _call<T>(String what, Map<String, Object?> args) => _said(() => AndroidCards._ch.invokeMethod<T>(what, args));

  @override
  Future<void> ready() => _call<void>('ready', {'uri': uri});

  @override
  Future<List<CardEntry>> list() async {
    final l = await _call<List<dynamic>>('list', {'uri': uri}) ?? const [];
    return [for (final m in l.cast<Map<dynamic, dynamic>>()) CardEntry('${m['name']}', (m['size'] as num?)?.toInt() ?? 0)];
  }

  @override
  Future<int?> free() => _call<int>('free', {'uri': uri});

  @override
  Future<CardFile> create(String name) async => _TreeFile(await _call<int>('create', {'uri': uri, 'name': name}) ?? 0);

  @override
  Future<void> rename(String from, String to) => _call<void>('rename', {'uri': uri, 'from': from, 'to': to});

  @override
  Future<void> delete(String name) => _call<void>('delete', {'uri': uri, 'name': name});

  @override
  Future<Uint8List> read(String name, int at, int n) async => await _call<Uint8List>('read', {'uri': uri, 'name': name, 'at': at, 'n': n}) ?? Uint8List(0);
}

class _TreeFile extends CardFile {
  _TreeFile(this.file);
  final int file;
  @override
  Future<void> write(Uint8List b) => _TreeDisk._call<void>('write', {'file': file, 'bytes': b});
  @override
  Future<void> copy(String path, int at, int n) => _TreeDisk._call<void>('copy', {'file': file, 'path': path, 'at': at, 'n': n});
  @override
  Future<void> flush() => _TreeDisk._call<void>('flush', {'file': file});
  @override
  Future<void> close() => _TreeDisk._call<void>('close', {'file': file});
}

/// Free bytes where the app keeps what it makes, on any machine; null when it does not say.
Future<int?> ownFree(String path) async {
  if (!Platform.isAndroid) return diskFree(path);
  try {
    return await AndroidCards._ch.invokeMethod<int>('room', {'path': path});
  } catch (_) {
    return null;
  }
}
