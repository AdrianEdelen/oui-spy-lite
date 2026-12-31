// The maps made on this machine (map_maker.dart), each in a folder of its own: what it is (map.json) and
// its tiles ([TileStore]). One that is for the app's own map too ([MapJob.keep]) shows there wherever the
// satellite layer's own picture does not come, with no internet above all: tiles.dart asks [SavedMaps.find].
// A map stays until it is removed, stopped part of the way or whole; one that is for a card only goes once
// it is on it.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter/foundation.dart';
import 'package:path_provider/path_provider.dart';

import 'map_area.dart';
import 'recon_tile.dart';
import 'steady.dart';
import 'tile_pack.dart';
import 'whole_file.dart';

/// A map to make: what was picked, and what for.
class MapJob {
  MapJob({required this.name, required this.area, required this.zoom, this.imagery = usgsImagery, this.keep = false, this.card = true, this.file = '', this.missed = 0});

  static MapJob? fromJson(Map<String, dynamic> j) {
    try {
      if (j['v'] != 1 || j['imagery'] != usgsImagery.layer) return null;
      return MapJob(
        name: j['name'] as String,
        area: MapArea.fromJson((j['area'] as Map).cast<String, dynamic>()),
        zoom: (j['zoom'] as num).toInt(),
        keep: j['keep'] == true,
        card: j['card'] != false,
        file: '${j['file'] ?? ''}',
        missed: (j['missed'] as num?)?.toInt() ?? 0,
      );
    } catch (_) {
      return null;
    }
  }

  final String name;
  final MapArea area;
  final int zoom;
  final Imagery imagery;

  /// Where it goes: the app's own map; a card for a Recon (or a folder, to copy to one).
  bool keep, card;

  /// Its name on the card, without the .pak; picked as it is first written there.
  String file;

  /// Tiles the server would not give, though it gave others.
  int missed;

  late final plan = TilePlan(area, zoom, imagery: imagery);

  Map<String, dynamic> toJson() => {'v': 1, 'name': name, 'area': area.toJson(), 'zoom': zoom, 'imagery': imagery.layer, 'keep': keep, 'card': card, 'file': file, 'missed': missed};
}

/// The tiles got so far: the pictures in one file, in the plan's order, and a record of each tile
/// settled (its key, its length; 0: the server has no picture there) in another. A tile the imagery
/// does not reach has no record: the plan knows it.
class TileStore {
  TileStore(this.dir, this.plan) : _len = Uint32List(plan.length), _at = Int64List(plan.length);
  final Directory dir;
  final TilePlan plan;
  final Uint32List _len;
  final Int64List _at;

  File get pictures => File('${dir.path}/tiles.dat');
  File get records => File('${dir.path}/tiles.idx');
  RandomAccessFile? _dat, _idx;

  /// The place in the plan after the last tile settled; how many are settled, how many of those have a
  /// picture, and the pictures' bytes.
  int next = 0, settled = 0, got = 0, bytes = 0;

  /// What is there has been looked at: the counts are its own.
  bool known = false;

  bool has(int place) => _len[place] > 0;

  static const _record = 16;

  /// What is there already, up to the last tile that is whole: a power cut can leave the end of either
  /// file short, or a picture not yet on the disk.
  Future<void> read() async {
    final raw = await records.exists() ? await records.readAsBytes() : Uint8List(0);
    final have = await pictures.exists() ? await pictures.length() : 0;
    final v = ByteData.sublistView(raw);
    final places = <int>[];
    var last = -1, at = 0;
    for (var i = 0; i + _record <= raw.length; i += _record) {
      final (z, x, y) = keyTile(v.getUint64(i, Endian.little));
      final len = v.getUint32(i + 8, Endian.little), p = plan.placeOf(z, x, y);
      if (p <= last || len > reconTileMax || at + len > have) break;
      _len[p] = len;
      _at[p] = at;
      at += len;
      last = p;
      places.add(p);
    }
    if (places.isNotEmpty) at = await _whole(places, at);
    next = places.isEmpty ? 0 : places.last + 1;
    settled = places.length;
    got = places.where(has).length;
    bytes = at;
    known = true;
  }

  /// The same, then ready for more.
  Future<void> open() async {
    await dir.create(recursive: true);
    await read();
    _dat = await pictures.open(mode: FileMode.append);
    _idx = await records.open(mode: FileMode.append);
    await _dat!.truncate(bytes);
    await _dat!.setPosition(bytes);
    await _idx!.truncate(settled * _record);
    await _idx!.setPosition(settled * _record);
  }

  // The last pictures looked at: what follows the first broken one is let go, to be got again.
  Future<int> _whole(List<int> places, int end) async {
    final f = await pictures.open();
    try {
      for (var i = math.max(0, places.length - 64); i < places.length; i++) {
        final n = _len[places[i]], at = _at[places[i]];
        if (n == 0) continue;
        await f.setPosition(at);
        final b = await f.read(n);
        if (b.length == n && isJpeg(b) && b[n - 2] == 0xFF && b[n - 1] == 0xD9) continue;
        for (final p in places.sublist(i)) {
          _len[p] = 0;
        }
        places.length = i;
        return at;
      }
    } finally {
      await f.close();
    }
    return end;
  }

  /// The next tiles settled, in the plan's order; null: no picture there.
  Future<void> add(List<(int, Uint8List?)> tiles) async {
    final pics = BytesBuilder(copy: false), recs = Uint8List(tiles.length * _record);
    final v = ByteData.sublistView(recs);
    for (final (i, (p, b)) in tiles.indexed) {
      final (z, x, y) = plan.tile(p);
      final n = b?.length ?? 0;
      v.setUint64(i * _record, tileKey(z, x, y), Endian.little);
      v.setUint32(i * _record + 8, n, Endian.little);
      _len[p] = n;
      _at[p] = bytes;
      if (b != null) pics.add(b);
      bytes += n;
      settled++;
      if (n > 0) got++;
      next = p + 1;
    }
    if (pics.isNotEmpty) await _dat!.writeFrom(pics.takeBytes());
    await _idx!.writeFrom(recs);
  }

  /// The picture kept at [place]; null when there is none, or it is not all there.
  Future<Uint8List?> picture(int place) async {
    final n = _len[place];
    if (n == 0) return null;
    final f = await pictures.open();
    try {
      await f.setPosition(_at[place]);
      final b = await f.read(n);
      return b.length == n ? b : null;
    } finally {
      await f.close();
    }
  }

  Future<void> flush() async {
    await _dat?.flush();
    await _idx?.flush();
  }

  Future<void> close() async {
    final d = _dat, i = _idx;
    _dat = _idx = null;
    await d?.close();
    await i?.close();
  }

  /// The tiles that have a picture, for the map files.
  PackTiles tiles() {
    final keys = Int64List(got), lens = Uint32List(got);
    var n = 0;
    for (var p = 0; p < next; p++) {
      if (_len[p] == 0) continue;
      final (z, x, y) = plan.tile(p);
      keys[n] = tileKey(z, x, y);
      lens[n++] = _len[p];
    }
    return PackTiles(keys, lens);
  }
}

/// An area the MAP tab is to show (a saved map's: views/saved_maps_view.dart); null once it does.
final showArea = ValueNotifier<MapArea?>(null);

/// A map on this machine: its folder, what it is, its tiles.
class SavedMap {
  SavedMap(this.dir, this.job, {this.made = 0, this.done = false, this.folder = ''});

  /// The one in [dir]; null when there is none there that this app can read.
  static Future<SavedMap?> at(Directory dir) async {
    try {
      final j = jsonDecode(await File('${dir.path}/map.json').readAsString()) as Map<String, dynamic>;
      final job = MapJob.fromJson(j);
      if (job == null) return null;
      final m = SavedMap(dir, job, made: (j['made'] as num?)?.toInt() ?? 0, done: j['done'] == true, folder: '${j['folder'] ?? ''}');
      Future<int> size(String f) async => await File('${dir.path}/$f').exists() ? File('${dir.path}/$f').length() : 0;
      m._bytes = await size('tiles.dat');
      m._settled = await size('tiles.idx') ~/ TileStore._record;
      return m;
    } catch (_) {
      return null;
    }
  }

  final Directory dir;
  final MapJob job;

  /// When it was begun, in milliseconds.
  final int made;

  /// All that was asked for it is done.
  bool done;

  /// The folder it goes to, when that is no card ('' else): a card shows by itself, a folder would have
  /// to be picked again.
  String folder;

  String get id => dir.path.split('/').last;

  TileStore? _store;
  TileStore get store => _store ??= TileStore(dir, job.plan);
  Future<void>? _looked;

  // by its files alone, until its tiles have been looked at
  int _bytes = 0, _settled = 0;
  bool get _known => _store?.known ?? false;
  int get bytes => _known ? store.bytes : _bytes;
  int get settled => _known ? store.settled : _settled;

  /// All its tiles are here.
  bool get whole => settled >= job.plan.tiles;

  /// Its tiles looked at, once.
  Future<void> look() => _looked ??= store.read().then(
    (_) {},
    onError: (Object e) {
      _looked = null;
      throw e;
    },
  );

  /// Its tiles ready for more. (Not while they are looked at: that counts them anew.)
  Future<void> open() async {
    await look();
    await store.open();
  }

  Future<void> close() async => _store?.close();

  // one at a time: they share the file they are written to first
  Future<void> _saves = Future.value();
  Future<void> save() {
    final say = jsonEncode({...job.toJson(), 'made': made, 'done': done, if (folder.isNotEmpty) 'folder': folder});
    final r = _saves.then((_) async {
      await writeWhole(File('${dir.path}/map.json'), say);
    });
    _saves = r.then((_) {}, onError: (_) {});
    return r;
  }
}

class SavedMaps extends ChangeNotifier {
  SavedMaps({Future<Directory> Function()? home}) : _home = home ?? (() async => Directory('${(await getApplicationSupportDirectory()).path}/maps'));
  static SavedMaps I = SavedMaps();

  final Future<Directory> Function() _home;

  /// Where they are.
  Future<Directory> home() => _home();

  /// The last one begun first.
  List<SavedMap> get all => _all;
  List<SavedMap> _all = const [];

  /// Those the app's own map has.
  Iterable<SavedMap> get kept => _all.where((m) => m.job.keep);

  int get bytes => _all.fold(0, (a, m) => a + m.bytes);

  Future<void>? _loading;
  Future<void> load() => _loading ??= _load();

  Future<void> _load() async {
    try {
      final h = await _home();
      if (!await h.exists()) return;
      final l = <SavedMap>[];
      await for (final e in h.list()) {
        if (e is! Directory) continue;
        if (await SavedMap.at(e) case final m?) {
          l.add(m);
        } else if (!await File('${e.path}/map.json').exists()) {
          await _wipe(e); // cut off while it was removed
        }
      }
      _all = l..sort((a, b) => b.made.compareTo(a.made));
      if (l.isNotEmpty) notifyListeners();
    } catch (e) {
      debugPrint('saved maps: $e');
    }
  }

  /// A folder for [job].
  Future<SavedMap> make(MapJob job) async {
    await load();
    final h = await _home(), base = fileBase(job.name);
    var d = Directory('${h.path}/$base');
    for (var n = 2; await d.exists(); n++) {
      d = Directory('${h.path}/$base-$n');
    }
    await d.create(recursive: true);
    final m = SavedMap(d, job, made: timeNow().millisecondsSinceEpoch);
    await m.save();
    _all = [m, ..._all];
    notifyListeners();
    return m;
  }

  /// [m] gone from this machine, its tiles with it.
  Future<void> remove(SavedMap m) async {
    _all = [
      for (final x in _all)
        if (!identical(x, m)) x,
    ];
    notifyListeners();
    await m._saves;
    await m.close();
    await _wipe(m.dir);
  }

  /// Something about one of them changed.
  void changed() => notifyListeners();

  // what it is first: a folder without it is none of theirs any more ([_load])
  static Future<void> _wipe(Directory d) async {
    for (final n in const ['map.json', 'map.json.tmp', 'tiles.dat', 'tiles.idx']) {
      final f = File('${d.path}/$n');
      if (await f.exists()) await f.delete();
    }
    if (await d.exists() && await d.list().isEmpty) await d.delete();
  }

  /// The picture of a tile in the maps the app has, or else of the nearest one over it, at most [up] zooms
  /// out: how many zooms out that is, and how to read it. Null with neither.
  Future<(int, Future<Uint8List?> Function())?> find(int z, int x, int y, {int up = 0}) async {
    await load();
    for (var k = 0; k <= up && k <= z; k++) {
      for (final m in kept) {
        final p = m.job.plan.placeOf(z - k, x >> k, y >> k);
        if (p < 0) continue;
        try {
          await m.look();
          if (m.store.has(p)) return (k, () => m.store.picture(p));
        } catch (_) {} // removed meanwhile, or not to be read
      }
    }
    return null;
  }
}
