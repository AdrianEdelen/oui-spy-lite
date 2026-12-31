// The phone's database on a car's radio, whose power goes at any moment (data/macdb.dart): what is written is on the
// disk before the next write, and the files of a drive that ends, read as they are written, hold up nothing found
// meanwhile.
import 'dart:async';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/steady.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

import 'car_town.dart' show TestPaths;

void main() {
  sqfliteFfiInit();
  late Directory dir;
  late MacDb db;
  setUp(() async {
    dir = Directory.systemTemp.createTempSync('dbcar');
    PathProviderPlatform.instance = TestPaths(dir);
    db = await MacDb.openAt('${dir.path}/ouispy.db', with_: databaseFactoryFfi);
  });
  tearDown(() async {
    MacDb.car = false;
    await db.db.close();
    dir.deleteSync(recursive: true);
  });

  Future<int> sync() async => (await db.db.rawQuery('PRAGMA synchronous')).first.values.first! as int;

  test('each write is on the disk before the next in a car, and only there', () async {
    final w = Wardrive(persist: false, db: db);
    await w.load();
    var n = 0;
    Future<void> find() async {
      w.ingest({'t': 'WIFI', 'mac': '02:00:00:00:02:0${++n}', 'rssi': -60}, ts: clockNow());
      await db.flush();
    }

    await find();
    expect(await sync(), 1); // NORMAL
    MacDb.car = true;
    await find();
    expect(await sync(), 2); // FULL
    await find();
    expect(await sync(), 2);
    MacDb.car = false;
    await find();
    expect(await sync(), 1);
    w.dispose();
  });

  test('a long read holds up no write in a car, and sees what was there as it began', () async {
    final w = Wardrive(persist: false, db: db);
    await w.load();
    var n = 0;
    Future<void> find() async {
      w.ingest({'t': 'WIFI', 'mac': '02:00:00:00:00:${(++n).toString().padLeft(2, '0')}', 'rssi': -60, 'lat': 40.8, 'lon': -96.7}, ts: clockNow());
      await db.flush();
    }

    Future<int> kept(DatabaseExecutor x) async => MacDb.asInt((await x.rawQuery('SELECT count(*) AS n FROM wd_dev')).first['n']);
    await find();
    for (final car in [true, false]) {
      MacDb.car = car;
      final was = n, go = Completer<void>(), read = Completer<void>();
      final long = db.look((x) async {
        final c = await x.rawQueryCursor('SELECT k FROM wd_dev ORDER BY k', null, bufferSize: 1);
        await c.moveNext();
        read.complete();
        await go.future;
        var k = 1;
        while (await c.moveNext()) {
          k++;
        }
        await c.close();
        return k;
      });
      await read.future;
      final found = find();
      final done = await found.then((_) => true).timeout(const Duration(milliseconds: 600), onTimeout: () => false);
      expect(done, car, reason: 'in a car: $car');
      if (car) expect(await kept(db.db), was + 1);
      go.complete();
      expect(await long, was, reason: 'in a car: $car');
      await found;
      expect(await kept(db.db), was + 1);
    }
    // and it is there to write as ever
    await find();
    expect(await kept(db.db), n);
    w.dispose();
  });

  test('a read that fails says so and leaves nothing open', () async {
    MacDb.car = true;
    await expectLater(db.look((x) => x.rawQuery('SELECT * FROM nothing_of_the_kind')), throwsA(isA<DatabaseException>()));
    await expectLater(db.look((x) => x.rawInsert("INSERT INTO kv (k, v) VALUES ('a', 'b')")), throwsA(isA<DatabaseException>()));
    expect(await db.run((x) => x.rawQuery('SELECT * FROM kv')), isEmpty);
  });

  test('the files of a drive are the same either way', () async {
    final w = Wardrive(persist: false, db: db);
    await w.load();
    final t = clockNow() - 600;
    for (var i = 0; i < 60; i++) {
      w.ingest({
        't': i.isEven ? 'WIFI' : 'ble',
        'mac': '02:00:00:00:01:${i.toString().padLeft(2, '0')}',
        'ssid': 'net $i',
        'ch': 1 + i % 11,
        'auth': 'WPA2',
        'rssi': -40 - i % 50,
        'lat': 40.8 + i * 1e-4,
        'lon': -96.7,
        'acc': 4,
      }, ts: t + i * 5);
    }
    final id = w.currentId!;
    w.stopSession();
    await db.flush();
    Future<List<String>> files() async => [
      for (final k in [WdOut.wigle, WdOut.log, WdOut.kml, WdOut.json])
        File(await w.exportWardrive(k, session: id)).readAsStringSync().replaceAll(RegExp(r'"exported": "[^"]*"'), ''),
    ];
    MacDb.car = true;
    final car = await files();
    MacDb.car = false;
    final phone = await files();
    expect(car, phone);
    expect([for (final s in car) '02:00:00:00:01:59'.allMatches(s).isNotEmpty], everyElement(isTrue));
    w.dispose();
  });
}
