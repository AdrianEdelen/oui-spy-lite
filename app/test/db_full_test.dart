// The disk full, as a car's radio that a dash camera fills: a write that fails at its very end holds up
// nothing after it, and a database that cannot be opened for want of room is not taken for a broken one
// (data/macdb.dart).
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/steady.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/data/whole_file.dart';
// ignore: implementation_imports, depend_on_referenced_packages
import 'package:sqflite_common/src/mixin/factory.dart' show SqfliteInvokeHandler, buildDatabaseFactory;
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

/// One row to write; while [bad], one the database finds wrong only as it commits.
class _Part implements DbPart {
  bool bad = true;
  int ok = 0;
  @override
  bool pending = true;
  @override
  Future<void> prepare(DatabaseExecutor db) async {}
  @override
  void write(Batch b) {
    b.rawInsert('INSERT INTO kid (id, mum) VALUES (1, ?)', [bad ? 99 : 1]);
    pending = false;
  }

  @override
  void written(bool done) => done ? ok++ : pending = true;
  @override
  Future<void> again(DatabaseExecutor db) async {}
}

/// Where a write finds the disk full.
enum _Full {
  /// At its COMMIT, SQLite taking the transaction back by itself (what Android 14 was seen to do).
  commit,

  /// At its COMMIT, the transaction left open.
  open,

  /// At a row of it, SQLite taking the transaction back by itself.
  row,
}

/// SQLite as sqflite has it on Android (its Database.java on Android's SQLiteSession): a transaction's end that fails is
/// no end, and every call after it waits; a ROLLBACK with nothing open is refused. (The one of a computer sees by itself
/// that a transaction is over.)
class _Android {
  _Full? full;

  /// Full only while this is so (none: for as long as [full] says).
  bool Function()? when;
  _Full? get _now0 => when?.call() ?? true ? full : null;

  /// So many openings that fail for another reason.
  int shut = 0;
  int? _now;
  int _last = 0, _open = 0;
  final _waiting = <(String, Map, Completer<dynamic>)>[];
  late final factory = buildDatabaseFactory(invokeMethod: (m, [a]) => _call(m, a));

  Future<dynamic> _ffi(String m, Object? a) => (databaseFactoryFfi as SqfliteInvokeHandler).invokeMethod<dynamic>(m, a);

  Future<dynamic> _call(String m, Object? a) async {
    if (m == 'openDatabase' && (a as Map)['readOnly'] != true) {
      if (_now0 != null) throw Exception('unable to open database file (code 14 SQLITE_CANTOPEN)');
      if (shut-- > 0) throw Exception('database is locked (code 5 SQLITE_BUSY)');
    }
    if (a is! Map || !const {'execute', 'insert', 'update', 'query', 'batch'}.contains(m)) return _ffi(m, a);
    final id = a['transactionId'];
    if (_now != null && id != _now && id != -1) {
      final c = Completer<dynamic>();
      _waiting.add((m, a, c));
      return c.future;
    }
    try {
      return await _run(m, a);
    } finally {
      while (_now == null && _waiting.isNotEmpty) {
        final (wm, wa, c) = _waiting.removeAt(0);
        await _run(wm, wa).then(c.complete, onError: c.completeError);
      }
    }
  }

  Future<dynamic> _run(String m, Map a) async {
    // (the one below is told nothing of transactions: they are kept here)
    Future<dynamic> plain(String m, Map a) => _ffi(m, {...a}..removeWhere((k, _) => k == 'transactionId' || k == 'inTransaction'));
    Future<dynamic> say(String sql) => plain('execute', {...a, 'sql': sql});
    final sql = '${a['sql']}';
    final begins = a['inTransaction'] == true && a['transactionId'] == null;
    final full = _now0;
    if (m == 'batch' && full == _Full.row) {
      await say('ROLLBACK');
      throw Exception('database or disk is full (code 13 SQLITE_FULL)');
    }
    if (sql.startsWith('BEGIN')) {
      if (_open++ == 0) await say(sql);
      if (begins) return {'transactionId': _now = ++_last};
    } else if (sql == 'COMMIT' || sql == 'ROLLBACK') {
      if (_open == 0) throw Exception('Cannot perform this operation because there is no current transaction.');
      if (--_open == 0) {
        if (sql == 'COMMIT' && full != null) {
          if (full == _Full.commit) await say('ROLLBACK');
          if (full == _Full.open) _open++;
          throw Exception('database or disk is full (code 13 SQLITE_FULL)');
        }
        await say(sql);
      }
      if (a['inTransaction'] == false) _now = null;
    } else {
      return plain(m, a);
    }
  }
}

void main() {
  sqfliteFfiInit();

  for (final full in _Full.values) {
    test('on Android, a disk full at ${full.name}: what was found is kept once there is room', () async {
      final a = _Android();
      final db = await MacDb.openAt(inMemoryDatabasePath, with_: a.factory);
      addTearDown(() => db.db.close());
      final w = Wardrive(persist: false, db: db);
      await w.load();
      void hear(int i) => w.ingest({'t': 'WIFI', 'mac': '02:00:00:00:00:0$i', 'rssi': -60, 'lat': 40.8, 'lon': -96.7}, ts: clockNow());
      Future<int> kept() async => (await db.db.rawQuery('SELECT * FROM wd_obs').timeout(const Duration(seconds: 5))).length;
      const soon = Duration(seconds: 5);
      hear(1);
      await db.flush().timeout(soon);
      expect((db.failed, await kept()), (0, 1));
      a.full = full;
      hear(2);
      await db.flush().timeout(soon);
      hear(3);
      await db.flush().timeout(soon);
      expect((db.failed, await kept()), (2, 1));
      expect(w.current!.size, 3, reason: 'counted all the same');
      a.full = null;
      await db.flush().timeout(soon);
      expect((db.failed, await kept()), (2, 3));
      // and a job of its own after it
      a.full = full;
      await expectLater(db.run((x) => x.transaction((t) async => (t.batch()..rawInsert("INSERT INTO kv (k, v) VALUES ('a', 'b')")).commit())).timeout(soon), throwsA(anything));
      a.full = null;
      hear(4);
      await db.flush().timeout(soon);
      expect((db.failed, await kept()), (2, 4));
      expect(await db.getKv('a').timeout(soon), isNull);
    });
  }

  test('a write that fails as it commits is tried again, and nothing waits behind it', () async {
    final db = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi);
    addTearDown(() => db.db.close());
    await db.db.execute('PRAGMA foreign_keys = ON');
    await db.db.execute('CREATE TABLE mum (id INTEGER PRIMARY KEY)');
    await db.db.execute('INSERT INTO mum (id) VALUES (1)');
    await db.db.execute('CREATE TABLE kid (id INTEGER PRIMARY KEY, mum INTEGER REFERENCES mum (id) DEFERRABLE INITIALLY DEFERRED)');
    final p = _Part(), w = Wardrive(persist: false, db: db);
    await w.load();
    db.attach(p);
    w.ingest({'t': 'WIFI', 'mac': '02:00:00:00:00:01', 'rssi': -60, 'lat': 40.8, 'lon': -96.7}, ts: clockNow());
    const soon = Duration(seconds: 5);
    await db.flush().timeout(soon);
    expect((db.failed, p.ok), (1, 0));
    // nothing of it is in the database, and it can be asked as ever
    expect(await db.run((x) => x.rawQuery('SELECT * FROM kid')).timeout(soon), isEmpty);
    expect(await db.db.rawQuery('SELECT * FROM wd_dev').timeout(soon), isEmpty);
    p.bad = false;
    await db.flush().timeout(soon);
    expect((db.failed, p.ok), (1, 1));
    expect(await db.db.rawQuery('SELECT * FROM kid').timeout(soon), hasLength(1));
    expect(await db.db.rawQuery('SELECT * FROM wd_dev').timeout(soon), hasLength(1));
    expect(await db.db.rawQuery('SELECT * FROM wd_obs').timeout(soon), hasLength(1));
  });

  test('a job of its own that fails as it commits holds up nothing either', () async {
    final db = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi);
    addTearDown(() => db.db.close());
    await db.db.execute('PRAGMA foreign_keys = ON');
    await db.db.execute('CREATE TABLE mum (id INTEGER PRIMARY KEY)');
    await db.db.execute('CREATE TABLE kid (id INTEGER PRIMARY KEY, mum INTEGER REFERENCES mum (id) DEFERRABLE INITIALLY DEFERRED)');
    const soon = Duration(seconds: 5);
    await expectLater(db.run((x) => x.transaction((t) => t.rawInsert('INSERT INTO kid (id, mum) VALUES (1, 99)'))).timeout(soon), throwsA(isA<DatabaseException>()));
    // and one that fails before its end, which sqflite rolls back itself
    await expectLater(db.run((x) => x.transaction((t) => t.rawInsert('INSERT INTO none (id) VALUES (1)'))).timeout(soon), throwsA(isA<DatabaseException>()));
    expect(await db.run((x) => x.rawQuery('SELECT * FROM kid')).timeout(soon), isEmpty);
    await db.run((x) => x.transaction((t) => t.rawInsert('INSERT INTO mum (id) VALUES (1)'))).timeout(soon);
    expect(await db.db.rawQuery('SELECT * FROM mum').timeout(soon), hasLength(1));
  });

  group('in a car, with a little kept for a full disk,', () {
    late Directory dir;
    late String p;
    late _Android a;
    final room = MacDb.room;
    const soon = Duration(seconds: 5);
    var left = 0; // the disk is full as long as what is kept for that holds more than this
    int spare() => File('$p.spare').existsSync() ? File('$p.spare').lengthSync() : 0;
    List<String> names() => [for (final e in dir.listSync()) e.path.split('/').last];
    Future<void> filled() async {
      for (var i = 0; i < 500 && spare() < DiskSpare.size; i++) {
        await Future<void>.delayed(const Duration(milliseconds: 10));
      }
      expect(spare(), DiskSpare.size);
    }

    setUp(() async {
      dir = Directory.systemTemp.createTempSync('dbspare');
      p = '${dir.path}/ouispy.db';
      a = _Android()
        ..full = _Full.commit
        ..when = () => spare() > left;
      left = 1 << 30;
      MacDb.car = true;
      MacDb.factory = a.factory;
      MacDb.pathOverride = p;
      MacDb.room = (_) async => spare() <= left;
      await MacDb.reset();
    });
    tearDown(() async {
      await MacDb.reset();
      MacDb.car = false;
      MacDb.pathOverride = null;
      MacDb.factory = null;
      MacDb.room = room;
      MacDb.full.value = false;
      MacDb.spare.tight = false;
      dir.deleteSync(recursive: true);
    });

    void hear(Wardrive w, int i) => w.ingest({'t': 'WIFI', 'mac': '02:00:00:00:00:0$i', 'rssi': -60, 'lat': 40.8, 'lon': -96.7}, ts: clockNow());
    Future<int> kept(MacDb db) async => (await db.db.rawQuery('SELECT * FROM wd_obs').timeout(soon)).length;

    test('the history opens, and the drive is kept', () async {
      var db = (await MacDb.open())!;
      await filled();
      var w = Wardrive(persist: false, db: db);
      await w.load();
      hear(w, 1);
      await db.flush().timeout(soon);
      expect(await kept(db), 1);
      // the next start finds nothing left
      await MacDb.reset();
      left = DiskSpare.size - 1;
      db = (await MacDb.open())!;
      expect((await kept(db), MacDb.full.value, names().where((n) => n.contains('.bad-')).length), (1, false, 0));
      await filled(); // (what the opening did not need is taken back)
      w = Wardrive(persist: false, db: db);
      await w.load();
      hear(w, 2);
      await db.flush().timeout(soon);
      expect((db.failed, spare(), MacDb.full.value), (1, 7 << 20, false), reason: 'a part of it for what is found');
      await db.flush().timeout(soon);
      expect((db.failed, await kept(db)), (1, 2));
      expect(await MacDb.spare.roomy(), isFalse, reason: 'and none for the pictures of the map');
      // what was put aside as broken goes before any of it, the copy after it
      for (final n in ['.bad-1', '.bad-1-wal', '.copy']) {
        File('$p$n').writeAsStringSync('x' * 100);
      }
      String ours() => (names().where((n) => n.contains('.bad-') || n.contains('.copy')).toList()..sort()).join(' ');
      left = 0;
      hear(w, 3);
      await db.flush().timeout(soon);
      expect((ours(), spare()), ('ouispy.db.copy', 7 << 20));
      // and when only the last of it is left, it says so; that is for the opening
      for (var i = 0; i < 6; i++) {
        await db.flush().timeout(soon);
      }
      expect((ours(), spare(), MacDb.full.value), ('ouispy.db.copy', 1 << 20, false));
      for (var i = 0; i < 2; i++) {
        await db.flush().timeout(soon);
      }
      expect((ours(), spare(), MacDb.full.value, await kept(db)), ('', 1 << 20, true, 2));
      left = 1 << 30;
      await db.flush().timeout(soon);
      expect((MacDb.full.value, await kept(db)), (false, 3));
    });

    test('one that did not open for a moment is not taken for a broken one', () async {
      var db = (await MacDb.open())!;
      await db.run((x) => x.rawInsert("INSERT INTO kv (k, v) VALUES ('a', 'b')"));
      await filled();
      await MacDb.reset();
      a.shut = 1;
      db = (await MacDb.open())!;
      expect(await db.getKv('a'), 'b');
      expect(names().where((n) => n.contains('.bad-')), isEmpty);
    });

    test('it goes with car mode', () async {
      await MacDb.open();
      await filled();
      await MacDb.reset();
      MacDb.car = false;
      await MacDb.open();
      for (var i = 0; i < 100 && spare() > 0; i++) {
        await Future<void>.delayed(const Duration(milliseconds: 10));
      }
      expect(names(), isNot(contains('ouispy.db.spare')));
    });
  });

  test('a file is written whole, or stays as it was', () async {
    final dir = Directory.systemTemp.createTempSync('whole');
    addTearDown(() => dir.deleteSync(recursive: true));
    final f = File('${dir.path}/chat.json');
    await writeWhole(f, 'one');
    await writeWhole(f, 'two');
    expect(f.readAsStringSync(), 'two');
    expect(dir.listSync(), hasLength(1), reason: 'the one beside it gone');
    await writeWhole(f, utf8.encode('three'));
    expect(f.readAsStringSync(), 'three');
    Directory('${f.path}.tmp').createSync(); // it cannot be written
    await expectLater(writeWhole(f, 'four'), throwsA(isA<FileSystemException>()));
    expect(f.readAsStringSync(), 'three');
  });

  group('one that does not open', () {
    late Directory dir;
    late File f;
    final room = MacDb.room;
    setUp(() async {
      dir = Directory.systemTemp.createTempSync('dbfull');
      f = File('${dir.path}/ouispy.db')..writeAsStringSync('no database at all, whatever its name says ' * 200);
      MacDb.factory = databaseFactoryFfi;
      MacDb.pathOverride = f.path;
      await MacDb.reset();
    });
    tearDown(() async {
      await MacDb.reset();
      MacDb.pathOverride = null;
      MacDb.factory = null;
      MacDb.room = room;
      MacDb.full.value = false;
      dir.deleteSync(recursive: true);
    });

    test('with no room on the disk stays where it is', () async {
      final was = f.readAsBytesSync();
      MacDb.room = (_) async => false;
      expect(await MacDb.open(), isNull);
      expect(MacDb.full.value, isTrue);
      expect(f.readAsBytesSync(), was);
      expect([for (final e in dir.listSync()) e.path.split('/').last].where((n) => n.contains('.bad-')), isEmpty);
    });

    test('with room is put aside as broken, and a new one begun', () async {
      final db = await MacDb.open();
      expect(db, isNotNull);
      expect(MacDb.full.value, isFalse);
      final names = [for (final e in dir.listSync()) e.path.split('/').last];
      expect(names.where((n) => n.contains('.bad-')), hasLength(1));
      expect(names.where((n) => n.endsWith('.room')), isEmpty);
    });
  });
}
