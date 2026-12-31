// The power taken from the app in the middle of a drive, as a car's radio does: what was written is what is read again, and
// the drive that ran goes on, however short a while ago it began (data/wardrive_db.dart).
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/steady.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

Map<String, dynamic> find(int n) => {'t': 'WIFI', 'mac': '02:00:00:00:00:${n.toRadixString(16).padLeft(2, '0')}', 'rssi': -60, 'lat': 40.8, 'lon': -96.7, 'acc': 5};

void main() {
  late MacDb db;
  setUp(() async => db = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi));
  tearDown(() => db.db.close());

  /// The app as it starts again over what was written (the one before it just gone, nothing ended or saved).
  Future<Wardrive> again() async {
    final w = Wardrive(persist: false, db: db);
    await w.load();
    return w;
  }

  test('a drive a second old goes on', () async {
    final w = await again(), now = clockNow();
    w.ingest(find(1), ts: now);
    final id = w.currentId;
    await db.flush(); // the write each second
    final b = await again();
    expect(b.currentId, id);
    b.ingest(find(2), ts: now + 20);
    expect(b.currentId, id);
    await db.flush(); // (counted as it is written)
    expect(b.current!.size, 2);
    expect(b.past, isEmpty);
  });

  test('a pause and a STOP hold over it', () async {
    final w = await again(), now = clockNow();
    w.ingest(find(1), ts: now);
    w.pause();
    await db.flush();
    var b = await again();
    expect((b.currentId, b.paused), (w.currentId, true));
    b.resume();
    await db.flush();
    b = await again();
    expect((b.currentId, b.paused), (w.currentId, false));
    b.stopSession();
    await db.flush();
    b = await again();
    expect(b.currentId, isNull);
    expect(b.past, hasLength(1));
  });

  test('two left open by a version that wrote which one ran only now and then: the last goes on, the one before it is over and in the list', () async {
    final now = clockNow();
    final w = await again();
    w.ingest(find(1), ts: now - 8000);
    w.ingest(find(2), ts: now - 7900);
    final first = w.currentId!;
    await w.startSession();
    w.ingest(find(3), ts: now);
    final second = w.currentId!;
    await db.flush();
    // as it stood with the first still named in the state, and no end to it
    await db.db.rawUpdate("UPDATE kv SET v = REPLACE(v, '\"$second\"', '\"$first\"') WHERE k = 'wd.state'");
    await db.db.rawUpdate('UPDATE wd_run SET end_ts = NULL');
    final b = await again();
    expect(b.currentId, second);
    expect([for (final s in b.past) s.id], [first]);
    expect(b.past.single.end, closeTo(now - 7900, 0.01));
    await db.flush();
    final rows = await db.db.rawQuery('SELECT id, end_ts FROM wd_run ORDER BY id');
    expect([for (final r in rows) (r['id'], r['end_ts'] == null)], [(first, false), (second, true)]);
  });

  test('one left open long ago ends by itself, at its last find', () async {
    final w = await again(), now = clockNow();
    w.ingest(find(1), ts: now - 90000);
    await db.flush();
    final b = await again();
    expect(b.currentId, isNull);
    expect(b.past.single.end, closeTo(now - 90000, 0.01));
    b.ingest(find(1), ts: now);
    expect(b.currentId, isNot(w.currentId));
  });
}
