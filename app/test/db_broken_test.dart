// A database found broken, at a start or in the middle of a run: Android deletes it and lets nobody at it any more, so
// that nothing was kept from then on. Another is put in its place, a car's copy or an empty one, and what memory holds
// is written into it (data/macdb.dart).
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/steady.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
// ignore: implementation_imports, depend_on_referenced_packages
import 'package:sqflite_common/src/exception.dart' show SqfliteDatabaseException;
// ignore: implementation_imports, depend_on_referenced_packages
import 'package:sqflite_common/src/mixin/factory.dart' show SqfliteInvokeHandler, buildDatabaseFactory;
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

/// SQLite as Android has it: a database found broken as it is used is closed and its files deleted there and then.
class _Android {
  /// The next call to a database open to write finds it broken; [on]: the next that says this.
  bool broken = false;
  String on = '';

  /// No database opens to write.
  bool shut = false;

  /// Those open now are broken as on a computer: they stay, and say so at every write.
  void sick() => _sick.addAll(_paths.keys);
  final _sick = <int>{};
  final _paths = <int, String>{};
  final _dead = <int>{};
  late final factory = buildDatabaseFactory(invokeMethod: (m, [a]) => _call(m, a));

  Future<dynamic> _ffi(String m, Object? a) => (databaseFactoryFfi as SqfliteInvokeHandler).invokeMethod<dynamic>(m, a);

  Future<dynamic> _call(String m, Object? a) async {
    final id = a is Map ? a['id'] as int? : null;
    if (m == 'openDatabase') {
      final writes = (a as Map)['readOnly'] != true;
      if (writes && shut) throw SqfliteDatabaseException('disk I/O error (code 10 SQLITE_IOERR)', null);
      final r = await _ffi(m, a);
      if (writes) _paths[r is Map ? r['id'] as int : r as int] = '${a['path']}';
      return r;
    }
    if (_dead.contains(id)) {
      if (m == 'closeDatabase') return null;
      throw SqfliteDatabaseException('attempt to re-open an already-closed object: SQLiteDatabase: ${_paths[id]}', null);
    }
    if (_sick.contains(id) && m == 'batch') throw SqfliteDatabaseException('database disk image is malformed (code 11 SQLITE_CORRUPT)', null);
    if (broken && _paths.containsKey(id) && m != 'closeDatabase' && (on.isEmpty || '$a'.contains(on))) {
      broken = false;
      _dead.add(id!);
      await _ffi('closeDatabase', {'id': id});
      for (final e in const ['', '-wal', '-shm', '-journal']) {
        final f = File('${_paths[id]}$e');
        if (f.existsSync()) f.deleteSync();
      }
      throw SqfliteDatabaseException('database disk image is malformed (code 11 SQLITE_CORRUPT)', null);
    }
    return _ffi(m, a);
  }
}

void main() {
  sqfliteFfiInit();
  late Directory dir;
  late String p;
  late _Android a;
  const soon = Duration(seconds: 20);

  setUp(() async {
    dir = Directory.systemTemp.createTempSync('dbbroken');
    p = '${dir.path}/ouispy.db';
    a = _Android();
    MacDb.factory = a.factory;
    MacDb.pathOverride = p;
    MacDb.car = true;
    MacDb.mended.value = null;
    await MacDb.reset();
  });
  tearDown(() async {
    // (what is kept for a full disk is still being filled)
    await Future<void>.delayed(const Duration(milliseconds: 50));
    await MacDb.reset();
    MacDb.copy.ask = null;
    MacDb.car = false;
    MacDb.pathOverride = null;
    MacDb.factory = null;
    MacDb.lost.value = MacDb.full.value = false;
    for (var i = 0; i < 100 && dir.existsSync(); i++) {
      try {
        dir.deleteSync(recursive: true);
      } catch (_) {
        await Future<void>.delayed(const Duration(milliseconds: 20));
      }
    }
  });

  // (but for the logs: the SQLite of a Mac leaves them there as it closes)
  List<String> names(String s) => [for (final e in dir.listSync()) e.path.split('/').last].where((n) => n.contains(s) && !n.endsWith('-wal')).toList();
  String mac(int i) => '02:00:00:00:${(i >> 8).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}'.toUpperCase();
  void hear(Wardrive w, int from, int to) {
    for (var i = from; i < to; i++) {
      w.ingest({'t': i.isEven ? 'WIFI' : 'BLE', 'mac': mac(i), 'rssi': -60, 'lat': 40.8 + i * 1e-4, 'lon': -96.7, 'ssid': 'net $i'}, ts: clockNow());
    }
  }

  Future<int> count(MacDb db, String what) async => MacDb.asInt((await db.db.rawQuery('SELECT COUNT(*) AS n FROM $what').timeout(soon)).first['n']);
  Future<Map<String, int>> counters(MacDb db) async => {for (final r in await db.db.rawQuery('SELECT k, n FROM counter')) '${r['k']}': MacDb.asInt(r['n'])};

  /// Rubbish in the place of the page that [table] begins with.
  Future<void> rot(String table) async {
    final d = await databaseFactoryFfi.openDatabase(p, options: OpenDatabaseOptions(readOnly: true, singleInstance: false));
    final page = MacDb.asInt((await d.rawQuery("SELECT rootpage AS n FROM sqlite_master WHERE name = '$table'")).first['n']);
    final size = MacDb.asInt((await d.rawQuery('PRAGMA page_size')).first.values.first);
    await d.close();
    final f = File(p).openSync(mode: FileMode.append);
    f
      ..setPositionSync((page - 1) * size)
      ..writeFromSync(Uint8List(size)..fillRange(0, size, 0xA7))
      ..closeSync();
  }

  test('found at a start: the copy is in its place, the broken one put aside', () async {
    var db = (await MacDb.open())!;
    var w = Wardrive(persist: false, db: db);
    await w.load();
    hear(w, 0, 300);
    await db.flush();
    await MacDb.copy.make(db, now: true);
    expect(names('.copy'), ['ouispy.db.copy'], reason: 'whole, and nothing left beside it');
    hear(w, 300, 320);
    await db.flush();
    final id = w.current!.id;
    await MacDb.reset();
    await rot('wd_dev');

    db = (await MacDb.open().timeout(soon))!;
    expect(names('.bad-'), hasLength(1));
    expect(names('.copy'), isEmpty, reason: 'it is the database now');
    expect(clockNow() - MacDb.mended.value!, inInclusiveRange(-2, 60));
    expect((await count(db, 'wd_dev'), await count(db, 'wd_obs')), (300, 300));
    w = Wardrive(persist: false, db: db);
    await w.load();
    expect((w.current?.id, w.current?.size), (id, 300), reason: 'the same drive goes on');
    hear(w, 310, 330);
    await db.flush();
    expect((await count(db, 'wd_dev'), db.failed), (320, 0));
    expect(await counters(db), containsPair('wd:wifi', 160));
  });

  test('a page that is never read in a run is found all the same, in a car', () async {
    var db = (await MacDb.open())!;
    await db.run((x) => x.rawInsert("INSERT INTO kv (k, v) VALUES ('a', 'b')"));
    await MacDb.copy.make(db, now: true);
    await MacDb.reset();
    await rot('wd_obs_mac');
    db = (await MacDb.open().timeout(soon))!;
    expect((names('.bad-').length, await db.getKv('a')), (1, 'b'));
  });

  test('with its copy broken too, a new one is begun', () async {
    var db = (await MacDb.open())!;
    await MacDb.copy.make(db, now: true);
    await MacDb.reset();
    await rot('kv');
    File(p).copySync('$p.copy').openSync(mode: FileMode.append)
      ..setPositionSync(18)
      ..writeFromSync(const [1, 1]) // (as the app makes it)
      ..closeSync();
    db = (await MacDb.open().timeout(soon))!;
    expect((names('.bad-').length, MacDb.mended.value, await count(db, 'kv')), (2, 0, 0));
  });

  for (final car in [true, false]) {
    test('in the middle of a run, ${car ? 'a car\'s: its copy' : 'a phone\'s: a new one'}, and all that memory holds', () async {
      MacDb.car = car;
      final db = (await MacDb.open())!;
      final w = Wardrive(persist: false, db: db);
      final s = MeshStore.test(db, false);
      await w.load();
      await s.load();
      hear(w, 0, 300);
      w.gotFixAt(const WdFix(33.4, -112.9), clockNow());
      s.addDet({'ts': clockNow(), 'mac': mac(1), 'node': 'A', 'type': 'BLE', 'rssi': -50}, clockNow());
      await db.flush();
      if (car) await MacDb.copy.make(db, now: true);
      hear(w, 300, 340);
      s.addDet({'ts': clockNow() + 1, 'mac': mac(2), 'node': 'A', 'type': 'BLE', 'rssi': -51}, clockNow());
      await db.flush();
      expect((await count(db, 'wd_dev'), await count(db, 'mesh_det')), (340, 2));
      var told = 0;
      db.addListener(() => told++);

      a.broken = true;
      hear(w, 340, 350);
      s.addDet({'ts': clockNow() + 2, 'mac': mac(3), 'node': 'A', 'type': 'BLE', 'rssi': -52}, clockNow());
      await db.flush().timeout(soon);
      expect(told, greaterThan(0), reason: 'what a screen shows is read anew');
      expect(MacDb.mended.value, car ? greaterThan(1) : 0);
      await db.flush().timeout(soon);
      expect((await count(db, 'wd_dev'), await count(db, 'wd_run_dev'), await count(db, 'wd_run'), await count(db, 'wd_track')), (350, 350, 1, 1));
      expect(await count(db, 'wd_obs'), car ? 310 : 10, reason: 'where they were heard: what the copy has, and since');
      expect((await count(db, 'mesh_det'), s.detCount), (3, 3));
      expect(await counters(db), {...await counters(db), 'wd:wifi': 175, 'wd:ble': 175, 'mesh:det': 3, 'mesh:dev': await count(db, 'mesh_dev')});
      expect((w.current!.size, w.total, MacDb.lost.value, MacDb.full.value), (350, 350, false, false));
      // and on it goes, the next start from it
      hear(w, 350, 360);
      await db.flush().timeout(soon);
      expect((await count(db, 'wd_dev'), db.failed), (360, 1));
      await MacDb.reset();
      final w2 = Wardrive(persist: false, db: (await MacDb.open())!);
      await w2.load();
      expect((w2.current?.id, w2.current?.size, w2.total), (w.current!.id, 360, 360));
    });
  }

  test('on a computer it stays as long as it can be written', () async {
    MacDb.car = false;
    final db = (await MacDb.open())!;
    final w = Wardrive(persist: false, db: db);
    await w.load();
    hear(w, 0, 5);
    await db.flush();
    // a page of what is long past: whoever asks for it is told, and that is all
    await expectLater(db.run((x) async => throw SqfliteDatabaseException('malformed (code 11 SQLITE_CORRUPT)', null)), throwsA(isA<DatabaseException>()));
    expect((names('.bad-').length, MacDb.mended.value), (0, null));
    a.sick();
    for (var i = 5; i < 7; i++) {
      hear(w, i, i + 1);
      await db.flush().timeout(soon);
    }
    expect((names('.bad-').length, await count(db, 'wd_dev')), (0, 5));
    // a third that fails: nothing would be kept any more
    hear(w, 7, 8);
    await db.flush().timeout(soon);
    expect((names('.bad-').length, MacDb.mended.value, MacDb.lost.value), (1, 0, false));
    await db.flush().timeout(soon);
    expect((await count(db, 'wd_dev'), await count(db, 'wd_run_dev')), (8, 8));
  });

  test('of those put aside a car keeps the newest two', () async {
    for (final n in const ['1', '1-wal', '2', '3', '3-wal']) {
      File('$p.bad-$n').writeAsStringSync('x');
    }
    var db = (await MacDb.open())!;
    await MacDb.copy.make(db, now: true);
    await MacDb.reset();
    await rot('kv');
    db = (await MacDb.open().timeout(soon))!;
    await Future<void>.delayed(const Duration(milliseconds: 100));
    final left = [for (final e in dir.listSync()) e.path.split('/').last].where((n) => n.contains('.bad-')).toSet();
    expect(left, containsAll(['ouispy.db.bad-3', 'ouispy.db.bad-3-wal']));
    expect(left.where((n) => !n.endsWith('-wal')), hasLength(2));
    expect(left, isNot(contains('ouispy.db.bad-1-wal')));
  });

  test('found by a screen that reads, with nothing to write: the next read is of the one in its place', () async {
    final db = (await MacDb.open())!;
    final w = Wardrive(persist: false, db: db);
    await w.load();
    hear(w, 0, 10);
    await db.flush();
    await MacDb.copy.make(db, now: true);
    a.broken = true;
    await expectLater(db.run((x) => x.rawQuery('SELECT * FROM wd_dev')).timeout(soon), throwsA(isA<DatabaseException>()));
    expect(await db.run((x) => x.rawQuery('SELECT * FROM wd_dev')).timeout(soon), hasLength(10));
  });

  test('found as the app reads it in: read again from the one in its place', () async {
    var db = (await MacDb.open())!;
    var w = Wardrive(persist: false, db: db);
    var s = MeshStore.test(db, false);
    await w.load();
    await s.load();
    hear(w, 0, 10);
    s.addDet({'ts': clockNow(), 'mac': mac(1), 'node': 'A', 'type': 'BLE', 'rssi': -50}, clockNow());
    await db.flush();
    final id = w.current!.id;
    await MacDb.copy.make(db, now: true);
    await MacDb.reset();
    db = (await MacDb.open())!;
    a
      ..on = 'FROM wd_run'
      ..broken = true;
    w = Wardrive(persist: false, db: db);
    s = MeshStore.test(db, false);
    await Future.wait([w.load(), s.load()]).timeout(soon);
    expect(a.broken, isFalse);
    expect((w.current?.id, w.current?.size, w.total, s.dets.length, s.detCount), (id, 10, 10, 1, 1));
    hear(w, 10, 12);
    await db.flush();
    expect((await count(db, 'wd_dev'), w.sessions.length), (12, 1));
  });

  test('one that cannot be opened again: it says that nothing is kept, and goes on once it can', () async {
    final db = (await MacDb.open())!;
    final w = Wardrive(persist: false, db: db);
    await w.load();
    hear(w, 0, 5);
    await db.flush();
    a
      ..broken = true
      ..shut = true;
    hear(w, 5, 10);
    for (var i = 0; i < 3; i++) {
      await db.flush().timeout(soon);
    }
    expect((MacDb.lost.value, MacDb.full.value, names('.bad-').length), (true, false, 0));
    a.shut = false;
    await db.flush().timeout(soon);
    await db.flush().timeout(soon);
    expect((MacDb.lost.value, await count(db, 'wd_dev')), (false, 10));
  });

  test('what is deleted on purpose is in no copy, and with everything goes what was put aside', () async {
    final db = (await MacDb.open())!;
    final w = Wardrive(persist: false, db: db);
    await w.load();
    Future<void> again() async {
      hear(w, 0, 10);
      await db.flush();
      await MacDb.copy.make(db, now: true);
      expect(names('.copy'), hasLength(1));
    }

    Future<void> gone(String what) async {
      for (var i = 0; i < 100 && names(what).isNotEmpty; i++) {
        await Future<void>.delayed(const Duration(milliseconds: 10));
      }
      expect(names(what), isEmpty);
    }

    await again();
    w.deleteWardrive(w.sessions.keys.first);
    await db.flush();
    await gone('.copy');
    await again();
    File('$p.bad-1').writeAsStringSync('x');
    w.clear();
    await db.flush();
    await gone('.copy');
    expect(names('.bad-'), hasLength(1));
    await again();
    await db.clearMacs();
    await gone('.copy');
    await gone('.bad-');
  });

  test('a copy that is not whole takes nobody\'s place, and the database is looked at', () async {
    final db = (await MacDb.open())!;
    await db.run((x) => x.rawInsert("INSERT INTO kv (k, v) VALUES ('a', 'one')"));
    await MacDb.copy.make(db, now: true);
    final had = File('$p.copy').readAsBytesSync();
    await db.run((x) => x.rawUpdate("UPDATE kv SET v = 'two' WHERE k = 'a'"));
    MacDb.copy.ask = (_) async => ['*** in database main ***\nPage 12: btreeInitPage() returns error code 11'];
    await MacDb.copy.make(db, now: true);
    expect(File('$p.copy').readAsBytesSync(), had);
    expect(names('.tmp'), isEmpty);
    // (it is whole: it stays)
    expect(await db.run((x) async => (await x.rawQuery("SELECT v FROM kv WHERE k = 'a'")).first['v']).timeout(soon), 'two');
    expect((names('.bad-').length, names('.check').length, MacDb.mended.value), (0, 0, null));
    // one that could not be asked: no copy, and nothing else
    MacDb.copy.ask = (_) async => throw StateError('no such call');
    await MacDb.copy.make(db, now: true);
    expect(File('$p.copy').readAsBytesSync(), had);
    expect(names('.tmp'), isEmpty);
  });

  test('a copy is made in time, and only with room to spare', () async {
    final db = (await MacDb.open())!;
    final w = Wardrive(persist: false, db: db);
    await w.load();
    Future<void> writes(int n) async {
      for (var i = 0; i < n; i++) {
        hear(w, i, i + 1);
        await db.flush();
      }
      await Future<void>.delayed(const Duration(milliseconds: 300));
    }

    MacDb.spare.ask = () async => 300 << 20;
    addTearDown(() => MacDb.spare.ask = null);
    await writes(61);
    expect(names('.copy'), isEmpty);
    MacDb.spare.ask = () async => 5 << 30;
    await writes(60);
    expect(names('.copy'), hasLength(1));
    final at = File('$p.copy').lastModifiedSync();
    await writes(60);
    expect(File('$p.copy').lastModifiedSync(), at, reason: 'the next in ten minutes');
  });

  test('what the check says', () {
    expect(MacDb.sound(['ok']), isTrue);
    expect(MacDb.sound(['*** in database main ***\nPage 7 is never used\nPage 9 is never used']), isTrue);
    expect(MacDb.sound(['NULL value in mesh_dev.j']), isTrue);
    expect(MacDb.sound([]), isFalse);
    expect(MacDb.sound(['*** in database main ***\nPage 7 is never used', 'On tree page 3 cell 1: Rowid 5 out of order']), isFalse);
    expect(MacDb.sound(['malformed database schema (wd_dev)']), isFalse);
  });

  test('it goes with car mode', () async {
    final db = (await MacDb.open())!;
    final w = Wardrive(persist: false, db: db);
    await w.load();
    hear(w, 0, 1);
    await db.flush();
    await MacDb.copy.make(db, now: true);
    expect(names('.copy'), hasLength(1));
    MacDb.car = false;
    hear(w, 1, 2);
    await db.flush();
    await Future<void>.delayed(const Duration(milliseconds: 100));
    expect(names('.copy'), isEmpty);
  });
}
