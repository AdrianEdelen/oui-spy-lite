// The phone's own database: every device the app ever heard, every positioned sighting and
// every detection, kept in SQLite with no cap. Memory holds only what the screens show live
// (the devices heard lately, the running wardrive); lists, maps, counts and exports that
// reach further back read it from here.
//
// One database and one writer. The wardrive and the mesh store each hand their changes to
// [MacDb.flush], which writes them in one transaction about once a second, on sqflite's own
// thread, never the UI's. A record that was not in memory when a line about it came is made
// up from that line at once (the screens show it), and its changes are kept; the next write
// reads the stored record first and applies the same changes to it, so nothing is counted
// twice and nothing older is lost (see [DbPart]).
//
// Portable: the app opens it with sqflite's own factory (Android, iOS, macOS); a desktop
// build or a test sets [MacDb.factory] to sqflite_common_ffi's.
//
// The schema keeps to what SQLite 3.9 (Android 7) has: no UPSERT, no window functions, no
// JSON functions. Upserts are INSERT OR REPLACE of a whole record that was read back first.
import 'dart:async';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:path_provider/path_provider.dart';
import 'package:sqflite/sqflite.dart';
import 'steady.dart';

/// A store that keeps its records in the database (the wardrive, the mesh store).
abstract class DbPart {
  /// Something waits to be written.
  bool get pending;

  /// Reads what the write needs first (records made up from a line, to be merged with the
  /// stored ones). Runs in the writer's turn, before [write].
  Future<void> prepare(DatabaseExecutor db);

  /// Adds its changes to the transaction: a snapshot of them, taken now.
  void write(Batch b);

  /// After the commit ([ok] false: it failed, and what was in it is still to be written).
  void written(bool ok);

  /// Another database is in the place of one that was broken ([MacDb._anew]): an older copy of it, or an empty one.
  /// All that memory holds is to be written again, and the counts are those of what will be in it.
  Future<void> again(DatabaseExecutor db);
}

/// The columns of one SQLite statement can hold at most 999 values (SQLite before 3.32).
const sqlMaxVars = 999;

/// Rows of [cols] columns in one multi-row INSERT, within [sqlMaxVars].
int rowsPerInsert(int cols) => (sqlMaxVars ~/ cols).clamp(1, 500);

/// Adds `INSERT [OR verb] INTO table (cols) VALUES (...), (...)` statements for [rows] to [b].
void insertRows(Batch b, String table, List<String> cols, List<List<Object?>> rows, {String verb = 'OR REPLACE'}) {
  if (rows.isEmpty) return;
  final per = rowsPerInsert(cols.length);
  final one = '(${List.filled(cols.length, '?').join(',')})';
  final head = 'INSERT ${verb.isEmpty ? '' : '$verb '}INTO $table (${cols.join(',')}) VALUES ';
  for (var i = 0; i < rows.length; i += per) {
    final part = rows.sublist(i, i + per > rows.length ? rows.length : i + per);
    b.rawInsert('$head${List.filled(part.length, one).join(',')}', [for (final r in part) ...r]);
  }
}

/// `?,?,?` for [n] values.
String qmarks(int n) => List.filled(n, '?').join(',');

/// [items] in slices of at most [n] (an IN (...) list stays within [sqlMaxVars]).
Iterable<List<T>> slices<T>(List<T> items, [int n = 500]) sync* {
  for (var i = 0; i < items.length; i += n) {
    yield items.sublist(i, i + n > items.length ? items.length : i + n);
  }
}

/// A LIKE pattern for [s] anywhere (its % and _ taken literally; use with ESCAPE '\').
String likeAny(String s) => '%${s.replaceAll(r'\', r'\\').replaceAll('%', r'\%').replaceAll('_', r'\_')}%';

/// A few megabytes kept beside the database, in a car, for the day the disk is full (a dash camera fills a radio's).
/// With no room at all SQLite does not even open: the history was missing and the drive not kept, until the next start
/// that found some. It is given up in parts, the last of it for the opening alone, and filled again when there is room.
class DiskSpare {
  static const size = 8 << 20;

  /// The bytes the disk has free, as Android counts them (car_screen.dart); null elsewhere.
  Future<int?> Function()? ask;

  /// Whether there is room for what can be had again: the pictures of the map, which over months of drives would fill a
  /// radio's storage. Not with less free than Android itself warns at. Asked for every couple of hundred of them.
  Future<bool> roomy() async {
    if (!MacDb.car) return true;
    if (tight || MacDb.full.value) return false;
    if (ask != null && _asked++ % 200 == 0) _roomy = await roomFor(0);
    return _roomy;
  }

  /// Whether there is, once [n] bytes more are taken.
  Future<bool> roomFor(int n) async => (await free() ?? _low + n) >= _low + n;

  /// What the disk has free, where it can be asked.
  Future<int?> free() async {
    try {
      return await ask?.call();
    } catch (_) {
      return null;
    }
  }

  static const _low = 500 << 20;
  bool _roomy = true;
  int _asked = 0;

  /// The disk was full a while ago: what room there is, is for what is found.
  bool tight = false;
  int _writes = 0;
  bool _busy = false;

  File _f(String db) => File('$db.spare');

  /// The database is open: filled up, as far as there is room; gone where no car's radio is.
  Future<void> start(String db) async {
    if (MacDb.car) {
      await _fill(db);
      return;
    }
    try {
      if (await _f(db).exists()) await _f(db).delete();
    } catch (_) {}
  }

  /// The disk is full.
  void filledUp() {
    tight = true;
    _writes = 0;
  }

  /// [n] bytes of it given up, no more than leave [down]: whether there was anything to give.
  Future<bool> give(String db, int n, {int down = 0}) async {
    try {
      final had = await _f(db).length();
      if (had <= down) return false;
      final f = await _f(db).open(mode: FileMode.append);
      try {
        await f.truncate(had - n < down ? down : had - n);
      } finally {
        await f.close();
      }
      return true;
    } catch (_) {
      return false; // (there is none)
    }
  }

  /// A write went through. After some ten minutes of them it is looked whether there is room again.
  void wrote(String db) {
    if (!MacDb.car) tight = false;
    if (!tight || ++_writes < 600) return;
    _writes = 0;
    unawaited(_fill(db).then((all) => tight = !all));
  }

  /// Filled to its size, or as far as there is room.
  Future<bool> _fill(String db) async {
    if (_busy) return false;
    _busy = true;
    try {
      final f = _f(db), some = Uint8List(256 << 10)..fillRange(0, 256 << 10, 0x55);
      for (var n = await f.exists() ? await f.length() : 0; n < size; n += some.length) {
        await f.writeAsBytes(some, mode: FileMode.append, flush: true);
      }
      return true;
    } catch (_) {
      return false;
    } finally {
      _busy = false;
    }
  }
}

/// A copy of the database, in a car, for the day it turns out broken: the power goes with the ignition, and a radio's
/// cheap storage may not hold what it said it had. (Android deletes a database it finds broken: the history was gone,
/// and from then on nothing was kept.) Made anew after ten minutes of finds or so, a large one's less often, and only
/// one that was read through and is whole takes the place of the last.
class DbCopy {
  /// What SQLite says of the database in a file, read to its end: asked of Android's side, which does it on a thread of
  /// its own (car_screen.dart); null: asked here.
  Future<List<String>> Function(String path)? ask;

  static File _f(String db) => File('$db.copy');
  final _since = Stopwatch(); // since the last one made in this run, or tried
  int _writes = 0, _dropped = 0;
  bool _busy = false;

  /// The copy in the place of a database that is not there: when it was made, or null where there is none (or no need).
  Future<double?> back(String db) async {
    if (await File(db).exists() || !await _f(db).exists()) return null;
    final at = (await _f(db).lastModified()).millisecondsSinceEpoch / 1000;
    await _clear(db);
    await _f(db).rename(db);
    _since
      ..stop()
      ..reset();
    return at;
  }

  static Future<void> _clear(String db) async {
    for (final e in const ['-wal', '-shm', '-journal']) {
      if (await File('$db$e').exists()) await File('$db$e').delete();
    }
  }

  /// None is kept: something was deleted on purpose (the next is made without it), the disk is full, or this is no
  /// car's radio. Whether there was one.
  Future<bool> drop(String db) async {
    _dropped++;
    _since
      ..stop()
      ..reset();
    var had = false;
    for (final f in [_f(db), File('$db.copy.tmp')]) {
      try {
        if (!await f.exists()) continue;
        await f.delete();
        had = true;
      } catch (_) {}
    }
    return had;
  }

  /// A write went through: every minute or so of them it is looked whether a new one is due.
  void wrote(MacDb d) {
    if (MacDb.car && ++_writes % 60 == 0) unawaited(make(d));
  }

  /// A new one, if it is time ([now]: all the same).
  Future<void> make(MacDb d, {bool now = false}) async {
    if (_busy) return;
    _busy = true;
    final c = _f(d.path), t = File('${d.path}.copy.tmp');
    try {
      final size = await File(d.path).length(), due = Duration(minutes: (size >> 20).clamp(10, 24 * 60));
      if (!now) {
        if (_since.isRunning) {
          if (_since.elapsed < due) return;
        } else if (await c.exists()) {
          final age = DateTime.now().difference(await c.lastModified()); // (an earlier run's)
          if (!age.isNegative && age < due) return;
        }
      }
      if (MacDb.spare.tight || !await MacDb.spare.roomFor(size)) return;
      _since
        ..reset()
        ..start();
      final dropped = _dropped;
      await _clear(t.path);
      // in the writer's turn, all of it in the one file: what is found meanwhile waits a moment
      final made = await d.run((db) async {
        final r = await db.rawQuery('PRAGMA wal_checkpoint(TRUNCATE)');
        if (MacDb.asInt(r.firstOrNull?.values.firstOrNull) != 0) return false; // (being read)
        await File(d.path).copy(t.path);
        return true;
      });
      if (!made) {
        _since
          ..stop()
          ..reset();
        return;
      }
      // its header says no longer that a log goes with it (bytes 18 and 19: 1, not 2): read as it is, it needs none
      // beside it. The database it is put in the place of one day has its log again as it is opened.
      final f = await t.open(mode: FileMode.append);
      try {
        await f.setPosition(18);
        await f.writeFrom(const [1, 1]);
        await f.flush();
      } finally {
        await f.close();
      }
      final whole = MacDb.sound(await (ask ?? MacDb._check)(t.path));
      if (dropped != _dropped) return;
      if (whole) {
        await t.rename(c.path);
      } else {
        // the database itself, most likely: read through now, before Android comes upon it and deletes it
        await MacDb._look(d.path).writeAsString('');
        unawaited(d.run((_) => d._anew()));
      }
    } catch (e) {
      debugPrint('macdb: no copy: $e');
    } finally {
      try {
        await _clear(t.path);
        if (await t.exists()) await t.delete();
      } catch (_) {}
      _busy = false;
    }
  }
}

/// A database that can be opened and is broken all the same.
class _Unsound implements Exception {
  const _Unsound(this.says);
  final List<String> says;
  @override
  String toString() => 'broken: ${says.join(', ')}';
}

class MacDb extends ChangeNotifier {
  MacDb._(this._db, this.path, this._f);

  /// The database itself (sqflite): another one once it was found broken ([_anew]).
  Database get db => _db;
  Database _db;
  final String path;
  final DatabaseFactory _f;

  /// On a car's radio (car_screen.dart), whose power goes at any moment: each write is on the disk before the next
  /// one, and a long read ([look]) holds none of them up.
  static bool car = false;
  bool _car = false;

  /// How the database is opened: sqflite's own (null), or sqflite_common_ffi's (a desktop
  /// build, a test).
  static DatabaseFactory? factory;

  /// Where it is (a test: inMemoryDatabasePath, or a file of its own).
  static String? pathOverride;

  static Future<MacDb?>? _opening;
  static MacDb? _i;

  /// The phone's database once it is open (null before, and when it could not be).
  static MacDb? get I => _i;

  /// Opens the phone's database (once; later calls wait for the first). Null when there is
  /// no SQLite to open it with (a unit test without sqflite_common_ffi), or it failed.
  static Future<MacDb?> open() => _opening ??= _open();

  /// Makes [d] the phone's database (a test's own).
  @visibleForTesting
  static void use(MacDb? d) => _i = d;

  /// Forgets the opened one (tests that start over).
  @visibleForTesting
  static Future<void> reset() async {
    final d = _i;
    _i = null;
    _opening = null;
    copy._since
      ..stop()
      ..reset();
    if (d != null) {
      d._tick?.cancel();
      try {
        await d.db.close();
      } catch (_) {}
    }
  }

  static Future<MacDb?> _open() async {
    DatabaseFactory f;
    String p;
    try {
      f = factory ?? databaseFactory;
      p = pathOverride ?? '${(await getApplicationSupportDirectory()).path}/ouispy.db';
    } catch (_) {
      return null; // no SQLite or no app folder here (a test)
    }
    final db = await _openFile(f, p);
    if (db == null) return null;
    if (p != inMemoryDatabasePath) unawaited(_car0(p));
    return _i = MacDb._(db, p, f);
  }

  /// The database at [p], opened: one that is broken put aside first, and its copy in its place, or a new one. Null
  /// where none can be. [was]: there was one open a moment ago, and what does not open now for another reason is left as
  /// it is; [sure]: what is there is broken.
  static Future<Database?> _openFile(DatabaseFactory f, String p, {bool was = false, bool sure = false}) async {
    final file = p != inMemoryDatabasePath;
    var given = 0, aside = 0, waited = false;
    double? from; // when the copy in its place was made
    if (sure && !await _aside(p)) return null;
    while (true) {
      Database? db;
      try {
        if (car && file) from = await copy.back(p) ?? from;
        final had = file && await File(p).exists();
        await _whole(f, p);
        db = await f.openDatabase(
          p,
          options: OpenDatabaseOptions(version: schemaVersion, onConfigure: _configure, onCreate: (db, v) => createSchema(db), onUpgrade: _upgrade),
        );
        // a file that opens but cannot be read is a broken one: found here, not mid-drive
        await db.rawQuery('SELECT n FROM counter LIMIT 1');
        if (aside > 0 || from != null || was && !had) mended.value = from ?? 0;
        if (mended.value != null && car) unawaited(_dropBroken(p, 2)); // (a storage that breaks one after the other)
        return db;
      } catch (e) {
        debugPrint('macdb: could not open $p: $e');
        if (!file) return null;
        try {
          await db?.close(); // (opened again by the same name it would be this one)
        } catch (_) {}
        // a full disk: SQLite cannot open the best of files then. A little of what is kept for that makes room for
        // it, or it stays where it is, for the next start
        if (!await room(p)) {
          if (given++ < 6 && await _give(p, 256 << 10)) continue;
          lost.value = await _worn();
          full.value = !lost.value;
          return null;
        }
        // (a disk full a moment ago, or something else that has passed: tried once more before the file is blamed)
        if (!waited && !_broken(e)) {
          waited = true;
          await Future<void>.delayed(const Duration(milliseconds: 300));
          continue;
        }
        from = null;
        if (was && !_broken(e) || aside++ > 1 || !await _aside(p)) return null;
      }
    }
  }

  /// A broken one put aside, not deleted: whether it is out of the way.
  static Future<bool> _aside(String p) async {
    try {
      final at = DateTime.now().millisecondsSinceEpoch;
      if (await File(p).exists()) await File(p).rename('$p.bad-$at');
      if (await File('$p-wal').exists()) await File('$p-wal').rename('$p.bad-$at-wal'); // (its last writes)
      return true;
    } catch (_) {
      return false;
    }
  }

  /// Of those put aside no more than [keep] left, the newest. Whether there were more.
  static Future<bool> _dropBroken(String p, int keep) async {
    var had = false;
    try {
      final all = [await for (final e in File(p).parent.list()) if (e is File && e.path.startsWith('$p.bad-')) e.path]..sort();
      final at = [for (final f in all) if (!f.endsWith('-wal')) f];
      for (final f in all) {
        if (at.skip(at.length - keep.clamp(0, at.length)).any(f.startsWith)) continue;
        await File(f).delete();
        had = true;
      }
    } catch (_) {}
    return had;
  }

  /// The disk is full: what of ours can go makes room for what is found. The broken ones put aside first, then a part of
  /// what is kept for such a day ([n] bytes of it, no more than leave [down]), the copy at last. Whether there was any.
  static Future<bool> _give(String p, int n, {int down = 0}) async {
    spare.filledUp();
    return await _dropBroken(p, 0) || await spare.give(p, n, down: down) || await copy.drop(p);
  }

  /// What a car's has beside it, or no longer has.
  static Future<void> _car0(String p) => Future.wait([spare.start(p), if (!car) copy.drop(p)]);

  /// Throws when the file at [path] is no database any more. Looked at on its own first, only to read: opened to
  /// write, Android itself deletes a broken one, before it can be put aside.
  /// In a car it is read through to its end, unless it is so large that the history would keep one waiting (and its
  /// last copy was whole: [_look]).
  static Future<void> _whole(DatabaseFactory f, String path) async {
    if (path == inMemoryDatabasePath || !await File(path).exists()) return;
    final look = _look(path);
    Database? d;
    try {
      final told = await look.exists(), all = car && (told || await File(path).length() < 64 << 20);
      if (told) await look.delete();
      if (all) await File(path).openRead().drain<void>(); // (from its start to its end: a radio's storage is slow at the hops of the check)
      d = await f.openDatabase(path, options: OpenDatabaseOptions(readOnly: true, singleInstance: false));
      if (!all) {
        await d.rawQuery('SELECT count(*) FROM sqlite_master');
        return;
      }
      final says = await _ask(d);
      if (!sound(says)) throw _Unsound(says);
    } on _Unsound {
      rethrow;
    } on DatabaseException catch (e) {
      if (_broken(e) || _code(e) == 10) rethrow; // (anything else: the opening below tells)
    } catch (_) {
    } finally {
      try {
        await d?.close();
      } catch (_) {}
    }
  }

  /// There while the database at [path] is to be read through before it is opened again.
  static File _look(String path) => File('$path.check');

  static int _code(Object e) => e is DatabaseException ? (e.getResultCode() ?? 0) & 0xff : 0;

  /// What SQLite says of a file that is broken, or no database: SQLITE_CORRUPT, SQLITE_NOTADB.
  static bool _broken(Object e) => e is _Unsound || const {11, 26}.contains(_code(e));

  static Future<List<String>> _ask(Database d) async => [for (final r in await d.rawQuery('PRAGMA quick_check(20)')) '${r.values.firstOrNull}'];

  /// The same of the file at [path] (a desktop, a test).
  static Future<List<String>> _check(String path) async {
    final d = await (factory ?? databaseFactory).openDatabase(path, options: OpenDatabaseOptions(readOnly: true, singleInstance: false));
    try {
      return await _ask(d);
    } finally {
      await d.close();
    }
  }

  /// Whether what SQLite's check says ([says]) is of a whole one. (A page of it that nothing uses, or a value of
  /// another kind than its column's, does no harm.)
  @visibleForTesting
  static bool sound(List<String> says) =>
      says.isNotEmpty &&
      says
          .expand((s) => s.split('\n'))
          .every((l) => l == 'ok' || l.isEmpty || l.startsWith('***') || l.contains('never used') || l.contains(' value in '));

  /// Room kept for a full disk, and a copy for a broken one (a car's).
  static final spare = DiskSpare();
  static final copy = DbCopy();

  /// Nothing can be written, and not for want of room (a worn storage takes nothing more), nor with the database
  /// opened anew.
  static final lost = ValueNotifier(false);

  /// The database was found broken: when its copy, now in its place, was made (epoch seconds), or 0: a new one was
  /// begun.
  static final mended = ValueNotifier<double?>(null);

  /// The device has no room left: nothing found can be kept until it has (a write of the phone's
  /// database, or its opening, failed for that; the next write that goes through takes it back).
  static final full = ValueNotifier(false);

  /// Whether there is room on the disk beside [path]: a small file written there to its end, and gone again.
  @visibleForTesting
  static Future<bool> Function(String path) room = _room;
  static Future<bool> _room(String path) async {
    final f = File('$path.room');
    try {
      await f.writeAsBytes(List.filled(256 * 1024, 0x55), flush: true);
      return true;
    } catch (_) {
      return false;
    } finally {
      try {
        await f.delete();
      } catch (_) {}
    }
  }

  /// Opens a database of its own at [path] (tests, tools): not the app's shared one.
  @visibleForTesting
  static Future<MacDb> openAt(String path, {DatabaseFactory? with_}) async {
    final f = with_ ?? factory ?? databaseFactory;
    final db = await f.openDatabase(
      path,
      // a database of its own, even in memory (sqflite would hand back the same one)
      options: OpenDatabaseOptions(version: schemaVersion, onConfigure: _configure, onCreate: (db, v) => createSchema(db), onUpgrade: _upgrade, singleInstance: false),
    );
    return MacDb._(db, path, f);
  }

  static Future<void> _configure(Database db) async {
    // write-ahead log: reads go on while a write commits; NORMAL sync is safe with it (a
    // power cut can lose what was written last, never corrupt the file; in a car: [car])
    try {
      await db.rawQuery('PRAGMA journal_mode=WAL');
    } catch (_) {}
    try {
      await db.execute('PRAGMA synchronous=NORMAL');
    } catch (_) {}
  }

  static Future<void> _upgrade(Database db, int from, int to) async {
    // version 1 is the first; later versions add their changes here
    if (from < 2) await db.execute(wdTrackDef); // 2: each wardrive's track
    // 3: which sightings WiGLE has from this phone (Wardrive.uploadWigle sends only the rest)
    if (from < 3) await db.execute('ALTER TABLE wd_obs ADD COLUMN up INTEGER');
    // 4: the detections by node (a node's page lists everything it detected: MeshStore.nodeHistory)
    if (from < 4) await db.execute(meshDetNodeDef);
  }

  static const schemaVersion = 4;

  /// The detections by node, each device's together in time order (version 4).
  static const meshDetNodeDef = 'CREATE INDEX IF NOT EXISTS mesh_det_node ON mesh_det (node, mac, ts)';

  /// Each wardrive's track: where the phone went, a point every few metres (the maps draw
  /// it under the wardrive's devices). A wardrive from before version 2 gets one made from
  /// its sightings (Wardrive._fillTracks).
  static const wdTrackDef =
      'CREATE TABLE IF NOT EXISTS wd_track (run TEXT NOT NULL, ts REAL NOT NULL, lat REAL NOT NULL, lon REAL NOT NULL, PRIMARY KEY (run, ts)) WITHOUT ROWID';

  /// The wardrive's device columns (wd_dev, and wd_run_dev after its run).
  static const wdCols = [
    'k', 'mac', 'kind', 'band', 'name', 'sec', 'maker', 'node', 'std', 'cc', //
    'ch', 'rssi', 'mfr', 'app', 'tx', 'fl', 'rate', 'rnow', 'rnow_ts', //
    'lat', 'lon', 'acc', 'first_ts', 'last_ts', 'seen', 'bits', 'svc', 'vend', 'runs', 'nodes', 'flag',
  ];

  static String _wdColsDef() =>
      'k TEXT NOT NULL, mac TEXT NOT NULL, kind TEXT NOT NULL, band TEXT, name TEXT, sec TEXT, maker TEXT, node TEXT, std TEXT, cc TEXT, '
      'ch INTEGER, rssi INTEGER, mfr INTEGER, app INTEGER, tx INTEGER, fl INTEGER, rate INTEGER, rnow INTEGER, rnow_ts REAL, '
      'lat REAL, lon REAL, acc REAL, first_ts REAL, last_ts REAL, seen INTEGER, bits INTEGER, svc TEXT, vend TEXT, runs TEXT, nodes TEXT, flag TEXT';

  /// Every table and index (as of [schemaVersion]).
  static Future<void> createSchema(DatabaseExecutor db) async {
    final b = db.batch();
    for (final s in schema) {
      b.execute(s);
    }
    await b.commit(noResult: true);
  }

  static final schema = [
    // small state (the wardrive's catch-up marks and track, the migration's mark)
    'CREATE TABLE IF NOT EXISTS kv (k TEXT PRIMARY KEY, v TEXT) WITHOUT ROWID',
    // counts kept as rows change, so a count is one row read, not a scan
    'CREATE TABLE IF NOT EXISTS counter (k TEXT PRIMARY KEY, n INTEGER NOT NULL DEFAULT 0) WITHOUT ROWID',
    "INSERT OR IGNORE INTO counter (k, n) VALUES ('macs', 0)",
    // every MAC ever heard, by any radio, from any source: the Feed's MACS
    'CREATE TABLE IF NOT EXISTS macs (mac TEXT PRIMARY KEY) WITHOUT ROWID',
    "CREATE TRIGGER IF NOT EXISTS macs_add AFTER INSERT ON macs BEGIN UPDATE counter SET n = n + 1 WHERE k = 'macs'; END",
    // each MAC heard in each hour (hour = epoch s / 3600): the Feed's 24 h graph
    'CREATE TABLE IF NOT EXISTS mac_hour (h INTEGER NOT NULL, mac TEXT NOT NULL, PRIMARY KEY (h, mac)) WITHOUT ROWID',
    // the wardrive: every device ever heard (kind|mac)
    'CREATE TABLE IF NOT EXISTS wd_dev (${_wdColsDef()}, PRIMARY KEY (k)) WITHOUT ROWID',
    'CREATE INDEX IF NOT EXISTS wd_dev_last ON wd_dev (last_ts)',
    'CREATE INDEX IF NOT EXISTS wd_dev_mac ON wd_dev (mac)',
    'CREATE INDEX IF NOT EXISTS wd_dev_flag ON wd_dev (flag) WHERE flag IS NOT NULL',
    // each wardrive, and its devices as heard in it
    'CREATE TABLE IF NOT EXISTS wd_run (id TEXT PRIMARY KEY, start_ts REAL, last_ts REAL, end_ts REAL, note TEXT, remote INTEGER, '
        'fresh INTEGER, nodes TEXT, n INTEGER, kinds TEXT, obs INTEGER) WITHOUT ROWID',
    'CREATE TABLE IF NOT EXISTS wd_run_dev (run TEXT NOT NULL, ${_wdColsDef()}, PRIMARY KEY (run, k)) WITHOUT ROWID',
    'CREATE INDEX IF NOT EXISTS wd_run_dev_last ON wd_run_dev (run, last_ts)',
    // every positioned sighting (the WiGLE rows)
    'CREATE TABLE IF NOT EXISTS wd_obs (id INTEGER PRIMARY KEY, ts REAL NOT NULL, mac TEXT NOT NULL, kind TEXT NOT NULL, rssi INTEGER, '
        'lat REAL NOT NULL, lon REAL NOT NULL, acc REAL, run TEXT NOT NULL, node TEXT, up INTEGER)',
    'CREATE INDEX IF NOT EXISTS wd_obs_run ON wd_obs (run, ts)',
    'CREATE INDEX IF NOT EXISTS wd_obs_ts ON wd_obs (ts)',
    'CREATE INDEX IF NOT EXISTS wd_obs_mac ON wd_obs (mac)',
    // each wardrive's track (version 2)
    wdTrackDef,
    // the mesh store: every device a node detected (its record as JSON, the columns the
    // lists sort and filter by beside it), and every detection
    'CREATE TABLE IF NOT EXISTS mesh_dev (mac TEXT PRIMARY KEY, first_ts REAL, last_ts REAL, hits INTEGER, best INTEGER, dom TEXT, '
        'type TEXT, descr TEXT, name TEXT, det INTEGER, wd INTEGER, j TEXT NOT NULL) WITHOUT ROWID',
    'CREATE INDEX IF NOT EXISTS mesh_dev_last ON mesh_dev (last_ts)',
    'CREATE TABLE IF NOT EXISTS mesh_det (id INTEGER PRIMARY KEY, ts REAL NOT NULL, mac TEXT, node TEXT, dom TEXT, type TEXT, descr TEXT, rssi INTEGER, j TEXT NOT NULL)',
    'CREATE INDEX IF NOT EXISTS mesh_det_ts ON mesh_det (ts)',
    'CREATE INDEX IF NOT EXISTS mesh_det_mac ON mesh_det (mac)',
    meshDetNodeDef,
  ];

  // ------------------------------------------------------------------ the writer

  final _parts = <DbPart>[];
  Future<void> _turn = Future.value();
  Timer? _tick;

  /// How long changes wait before they are written (one transaction for all of them).
  static Duration every = const Duration(milliseconds: 1000);

  /// Goes up after every write: what a screen read from the database may have changed.
  int gen = 0;

  /// Writes that failed (the health line).
  int failed = 0;

  void attach(DbPart p) {
    if (!_parts.contains(p)) _parts.add(p);
  }

  void detach(DbPart p) => _parts.remove(p);

  /// Runs [f] in the writer's turn: after every write and job before it, alone.
  Future<T> run<T>(Future<T> Function(Database db) f) {
    final done = Completer<T>();
    _turn = _turn.then((_) async {
      try {
        done.complete(await f(db));
      } catch (e, st) {
        await _takeBack();
        await _broke(e, _opened);
        done.completeError(e, st);
      }
    });
    return done.future;
  }

  /// What a store starts with, read by [f]; read once more where the database turned out broken under it and another is
  /// in its place.
  Future<void> begin(Future<void> Function() f) async {
    final was = _opened;
    try {
      await f();
    } catch (e) {
      await run((_) => _broke(e, was));
      if (was == _opened) rethrow;
      await f();
    }
  }

  /// Runs [f], a long read: in the writer's turn, the records as they stand; in a car beside it, on a connection of its
  /// own. (A wardrive's files are written as it ends, with the next one begun: for as long as that took, nothing found
  /// was kept.)
  Future<T> look<T>(Future<T> Function(DatabaseExecutor db) f) async {
    if (!car || path == inMemoryDatabasePath) return run(f);
    final Database d;
    final was = _opened;
    try {
      d = await _f.openDatabase(path, options: OpenDatabaseOptions(readOnly: true, singleInstance: false));
    } catch (e) {
      debugPrint('macdb: no second connection: $e');
      return run(f);
    }
    try {
      return await f(d);
    } catch (e) {
      unawaited(run((_) => _broke(e, was)));
      rethrow;
    } finally {
      await d.close();
    }
  }

  // ------------------------------------------------------------------ a broken one, in the middle of a run

  int _opened = 0; // how often it was opened anew
  bool _shut = false; // it could not be: the one under this is closed
  int _bad = 0; // writes in a row that failed though there was room

  /// [e], from a job or a read of the database as it was opened the [was]th time: where Android has deleted it as broken
  /// (and lets nobody at it any more), another is put in its place. One that is broken and still there has its copy in a
  /// car; elsewhere it goes on as long as it can be written ([_how]): it may be one page of what is long past.
  Future<void> _broke(Object e, int was) async {
    if (was != _opened || path == inMemoryDatabasePath || !identical(this, _i)) return;
    final sure = car && _broken(e);
    if (sure || !await File(path).exists()) await _anew(sure: sure);
  }

  /// The database closed and opened anew ([_openFile]), and all that memory holds written into what is there then. In
  /// the writer's turn.
  Future<void> _anew({bool sure = false}) async {
    _shut = true;
    try {
      await _db.close().timeout(const Duration(seconds: 5));
    } catch (_) {}
    final d = await _openFile(_f, path, was: true, sure: sure);
    if (d == null) return;
    _db = d;
    _opened++;
    _shut = _car = false;
    _bad = 0;
    for (final p in _parts) {
      try {
        await p.again(d);
      } catch (e) {
        debugPrint('macdb: again: $e');
      }
    }
    _todayAt = _hoursAt = 0;
    kick();
    gen++;
    notifyListeners();
  }

  /// With nothing to be written: whether there is plenty free, and the storage takes nothing all the same. (A worn one
  /// goes read-only.)
  static Future<bool> _worn() async => (await spare.free() ?? 0) > 100 << 20;

  /// How a write went ([e]: why it failed), for the screen to say, and what is done about one that failed.
  Future<void> _how(Object? e) async {
    if (e == null) {
      _bad = 0;
      full.value = lost.value = false;
      if (path == inMemoryDatabasePath) return;
      spare.wrote(path);
      copy.wrote(this);
      return;
    }
    // (a part of what is kept for a full disk lets the next write through)
    final roomy = await room(path), some = roomy || path != inMemoryDatabasePath && await _give(path, 1 << 20, down: 1 << 20);
    final worn = !some && await _worn();
    full.value = !some && !worn;
    if (some && path != inMemoryDatabasePath) {
      _bad++;
      final sure = _broken(e) && (car || _bad > 2);
      // (or half a minute of failures of whatever kind: that may be over once it is opened again)
      if (sure || _shut || _bad % 30 == 0 || !await File(path).exists()) await _anew(sure: sure);
    }
    lost.value = worn || some && (_shut || _bad > 2);
  }

  /// After a transaction that failed. Where its end failed too (the COMMIT, the disk being full), sqflite keeps
  /// every call after it waiting for that end, for good: it gets one here, past that queue. SQLite may have left
  /// the transaction open, or rolled it back by itself: then Android refuses the ROLLBACK, and one is begun for it
  /// to end. Where nothing failed to end, nothing changes.
  Future<void> _takeBack() async {
    Future<bool> say(String sql, {bool? open}) async {
      try {
        // (sqflite rolls back what it finds open in a database it opens again with the same call)
        // ignore: deprecated_member_use
        await db.devInvokeMethod<Object?>('execute', {'id': (db as dynamic).id, 'sql': sql, 'transactionId': -1, 'inTransaction': ?open});
        return true;
      } catch (_) {
        return false;
      }
    }

    if (await say('ROLLBACK', open: false)) return;
    await say('BEGIN');
    await say('ROLLBACK', open: false);
  }

  /// Something changed: a write in a moment (one for everything that comes meanwhile).
  /// With the disk full, or worn out, it waits longer: every try writes what there is room for.
  void kick() {
    _tick ??= Timer(full.value || lost.value ? every * 5 : every, () {
      _tick = null;
      unawaited(flush());
    });
  }

  /// Writes every part's changes now, in one transaction.
  Future<void> flush() {
    _tick?.cancel();
    _tick = null;
    return run((db) => _write(db));
  }

  Future<void> _write(Database db) async {
    final parts = [
      for (final p in _parts)
        if (p.pending) p,
    ];
    if (parts.isEmpty && _macs.isEmpty && _hours.isEmpty) return;
    Object? sick;
    for (final p in parts) {
      try {
        await p.prepare(db);
      } catch (e) {
        debugPrint('macdb: prepare failed: $e');
        if (_broken(e)) sick = e;
      }
    }
    if (car != _car) {
      try {
        await db.execute('PRAGMA synchronous=${car ? 'FULL' : 'NORMAL'}');
        _car = car;
        if (identical(this, _i) && path != inMemoryDatabasePath) unawaited(_car0(path)); // (switched on or off in this run)
      } catch (_) {}
    }
    final b = db.batch();
    for (final p in parts) {
      p.write(b);
    }
    final macs = _macs.toList(), hours = _hours.toList();
    _macs.clear();
    _hours.clear();
    insertRows(b, 'macs', const ['mac'], [for (final m in macs) [m]], verb: 'OR IGNORE');
    insertRows(b, 'mac_hour', const ['h', 'mac'], [for (final h in hours) [h.$1, h.$2]], verb: 'OR IGNORE');
    Object? why;
    try {
      await b.commit(noResult: true);
    } catch (e) {
      why = e;
      failed++;
      debugPrint('macdb: write failed: $e');
      await _takeBack();
      _macs.addAll(macs);
      _hours.addAll(hours);
    }
    final ok = why == null;
    for (final p in parts) {
      p.written(ok);
    }
    if (identical(this, _i)) await _how(why ?? sick);
    if (ok) {
      gen++;
      await _recount(db);
      notifyListeners();
    }
    // a part that changed again while this was written goes in the next one
    if (_parts.any((p) => p.pending) || _macs.isNotEmpty) kick();
  }

  // ------------------------------------------------------------------ MACs and their counts

  final _macs = <String>{};
  final _hours = <(int, String)>{};

  /// Every MAC ever heard (the macs table): the Feed's MACS.
  int macTotal = 0;

  /// MACs last heard since local midnight, wardriven or detected (refreshed after writes).
  int macToday = 0;
  double _todayAt = 0;

  /// Distinct MACs per hour (hour = epoch s / 3600), the last 25 hours.
  Map<int, int> perHour = {};
  double _hoursAt = 0;

  /// [mac] was heard at [ts] (any radio, any source): kept with the next write.
  void heard(String mac, double ts) {
    if (mac.isEmpty) return;
    final m = mac.toUpperCase();
    _macs.add(m);
    final h = ts ~/ 3600, now = timeNow().millisecondsSinceEpoch ~/ 3600000;
    if (h <= now && h > now - 25) _hours.add((h, m));
    kick();
  }

  static double get _wall => clockNow();

  static double midnight([DateTime? at]) {
    final t = at ?? timeNow();
    return DateTime(t.year, t.month, t.day).millisecondsSinceEpoch / 1000;
  }

  Future<void> _recount(Database db) async {
    try {
      final r = await db.rawQuery("SELECT n FROM counter WHERE k = 'macs'");
      macTotal = (r.firstOrNull?['n'] as num?)?.toInt() ?? macTotal;
      final now = _wall;
      // today and the hours are range reads: every few seconds is plenty
      if (now - _todayAt > 5) {
        _todayAt = now;
        macToday = await countToday(db);
      }
      if (now - _hoursAt > 20) {
        _hoursAt = now;
        final h0 = now ~/ 3600 - 24;
        final rows = await db.rawQuery('SELECT h, COUNT(*) AS n FROM mac_hour WHERE h >= ? GROUP BY h', [h0]);
        perHour = {for (final x in rows) (x['h'] as num).toInt(): (x['n'] as num).toInt()};
        // older hours are no use to the graph
        await db.rawDelete('DELETE FROM mac_hour WHERE h < ?', [h0 - 1]);
      }
    } catch (_) {}
  }

  /// MACs last heard since [since] (local midnight by default), in the wardrive or detected.
  static Future<int> countToday(DatabaseExecutor db, [double? since]) async {
    final t = since ?? midnight();
    final r = await db.rawQuery(
      'SELECT COUNT(*) AS n FROM (SELECT mac FROM wd_dev WHERE last_ts >= ? UNION SELECT mac FROM mesh_dev WHERE last_ts >= ?)',
      [t, t],
    );
    return (r.firstOrNull?['n'] as num?)?.toInt() ?? 0;
  }

  /// Reads the counts again now (a test, a screen just opened).
  Future<void> recount() => run((db) async {
    _todayAt = _hoursAt = 0;
    await _recount(db);
    notifyListeners();
  });

  /// Something was deleted on purpose: no copy keeps it. [all]: everything was, what is left of broken ones too.
  void forget({bool all = false}) {
    if (path == inMemoryDatabasePath || !identical(this, _i)) return;
    unawaited(copy.drop(path));
    if (all) unawaited(_dropBroken(path, 0));
  }

  /// Every MAC forgotten (Clear all data): the table is made anew, not emptied row by row.
  Future<void> clearMacs() => run((db) async {
    _macs.clear();
    _hours.clear();
    final b = db.batch()
      ..execute('DROP TABLE IF EXISTS macs')
      ..execute('DELETE FROM mac_hour')
      ..execute("UPDATE counter SET n = 0 WHERE k = 'macs'");
    for (final s in schema.where((s) => s.contains(' macs ') || s.contains('macs_add'))) {
      b.execute(s);
    }
    await b.commit(noResult: true);
    macTotal = macToday = 0;
    perHour = {};
    forget(all: true);
    notifyListeners();
  });

  // ------------------------------------------------------------------ small state

  Future<String?> getKv(String k) async {
    final r = await db.rawQuery('SELECT v FROM kv WHERE k = ?', [k]);
    return r.firstOrNull?['v'] as String?;
  }

  static void putKv(Batch b, String k, String v) => b.rawInsert('INSERT OR REPLACE INTO kv (k, v) VALUES (?, ?)', [k, v]);

  static int asInt(Object? v) => (v as num?)?.toInt() ?? 0;
}

/// A query whose answer a screen shows: run again when what it reads changes ([on]), at most
/// every [every], and while something listens. Its last answer stays for the next build.
class DbWatch<T> extends ChangeNotifier {
  DbWatch(this._q, {required this.on, this.every = const Duration(seconds: 2)}) {
    on.addListener(_poke);
    _go();
  }

  Future<T> Function() _q;

  /// What it follows (the wardrive, the store, the database's writes).
  final Listenable on;
  final Duration every;
  T? value;

  /// Asked for before an answer came: the screen shows that it is loading.
  bool get loading => value == null;
  bool _busy = false, _again = false, _gone = false;
  Timer? _wait;
  DateTime _last = DateTime(0);

  /// A new question (the filters changed): asked now, the old answer kept until it comes.
  set query(Future<T> Function() q) {
    _q = q;
    _wait?.cancel();
    _wait = null;
    _go();
  }

  /// Asks again now.
  void refresh() {
    _wait?.cancel();
    _wait = null;
    _go();
  }

  void _poke() {
    if (_gone || _wait != null) return;
    final since = timeNow().difference(_last);
    _wait = Timer(since >= every ? Duration.zero : every - since, () {
      _wait = null;
      _go();
    });
  }

  Future<void> _go() async {
    if (_gone) return;
    if (_busy) {
      _again = true;
      return;
    }
    _busy = true;
    _last = timeNow();
    try {
      final v = await _q();
      if (_gone) return;
      value = v;
      notifyListeners();
    } catch (e) {
      debugPrint('dbwatch: $e');
    } finally {
      _busy = false;
    }
    if (_again && !_gone) {
      _again = false;
      _poke();
    }
  }

  @override
  void dispose() {
    _gone = true;
    _wait?.cancel();
    on.removeListener(_poke);
    super.dispose();
  }
}
