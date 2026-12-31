// The wardrive maps show everything (wd_map_set.dart): every placed device of a wardrive
// (NOW) or of every wardrive (ALL), far past the old 3,000 / 4,000 caps and however long ago
// it was heard, read from the database once memory has let go of it; what is heard after
// joins at once. Each wardrive keeps its whole track (wd_track), cut where the fixes jump; a
// wardrive from before tracks gets one from its sightings. Pause keeps what is heard from the
// wardrive and quiet from ending it. A wardrive is named by when it began until it is given
// a name.
// SQLite through sqflite_common_ffi.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

const t0 = 1762250000.0;

String macOf(int n) {
  final b = [0x02, 0x00, (n >> 24) & 0xFF, (n >> 16) & 0xFF, (n >> 8) & 0xFF, n & 0xFF];
  return b.map((x) => x.toRadixString(16).padLeft(2, '0').toUpperCase()).join(':');
}

Map<String, dynamic> line(int n, {double? lat, double? lon, String t = 'ble'}) => {
  't': t,
  'mac': macOf(n),
  'rssi': -70,
  if (t == 'wifi') 'ssid': 'net$n',
  if (t == 'wifi') 'ch': 6,
  if (t == 'wifi') 'sec': 'WPA2',
  'lat': ?lat,
  'lon': ?lon,
};

Future<MacDb> freshDb() async {
  final d = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi);
  addTearDown(() async {
    try {
      await d.db.close();
    } catch (_) {}
  });
  return d;
}

Future<void> loaded(WdMapSet s) async {
  for (var i = 0; i < 2000 && s.loading; i++) {
    await Future<void>.delayed(const Duration(milliseconds: 5));
  }
}

Future<void> tracksLoaded(WdTrackSet s) async {
  for (var i = 0; i < 2000 && s.loading; i++) {
    await Future<void>.delayed(const Duration(milliseconds: 5));
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();
  SharedPreferences.setMockInitialValues({});

  final hot = Wardrive.keepHot, runHot = Wardrive.keepRunHot;
  tearDown(() {
    Wardrive.keepHot = hot;
    Wardrive.keepRunHot = runHot;
  });

  test('ALL and NOW: every placed device, no cap, none timed out, from the database past memory', () async {
    // memory holds few, so nearly every device the maps show comes from the database
    Wardrive.keepHot = 400;
    Wardrive.keepRunHot = 300;
    final db = await freshDb();
    final w = Wardrive(persist: false, db: db);
    await w.load();
    final r1 = await w.startSession(at: t0);
    for (var i = 0; i < 6000; i++) {
      w.ingest(line(i, lat: 40 + i * 1e-5, lon: -74, t: i.isEven ? 'wifi' : 'ble'), ts: t0 + i * 0.01);
      if (i % 1500 == 1499) await w.settle();
    }
    // one never placed: not on a map
    w.ingest(line(999999), ts: t0 + 70);
    w.stopSession(at: t0 + 100);
    // a year later, another wardrive
    final later = t0 + 365 * 86400;
    final r2 = await w.startSession(at: later);
    for (var i = 6000; i < 11000; i++) {
      w.ingest(line(i, lat: 41 + i * 1e-5, lon: -75), ts: later + (i - 6000) * 0.01);
      if (i % 1500 == 1499) await w.settle();
    }
    await w.settle();
    expect(w.devices.length, lessThan(1000), reason: 'memory let most of them go');

    final all = WdMapSet(w);
    final now = WdMapSet(w, run: r2.id);
    final first = WdMapSet(w, run: r1.id);
    addTearDown(() {
      all.dispose();
      now.dispose();
      first.dispose();
    });
    await loaded(all);
    await loaded(now);
    await loaded(first);
    expect(all.length, 11000, reason: 'ALL: every placed device of every wardrive (the old cap was 3,000)');
    expect(now.length, 5000, reason: 'NOW: every device of this wardrive');
    expect(first.length, 6000, reason: 'a year-old wardrive: all of it, nothing timed out');
    expect(all.devices.every((d) => d.placed), isTrue);

    // heard now: on the maps within a moment, without reading everything again (waited for,
    // up to 3 s: a fixed 0.9 s missed it now and then with the whole suite running at once)
    w.ingest(line(20000, lat: 42, lon: -76), ts: later + 60);
    for (var i = 0; i < 60 && (all.length < 11001 || now.length < 5001); i++) {
      await Future<void>.delayed(const Duration(milliseconds: 50));
    }
    expect(all.length, 11001);
    expect(now.length, 5001);
    expect(all.devices.last.mac, macOf(20000), reason: 'the newest is drawn last, on top');

    // heard again: in the place it had. It used to go to the top, so as the user drove, dots
    // heard over and over traded places with the ones under them ("dots can't be blinking and
    // fighting for layer ... as we drive")
    final v = all.version;
    w.ingest(line(7000, lat: 41 + 7000 * 1e-5, lon: -75), ts: later + 61);
    for (var i = 0; i < 60 && all.version == v; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 50));
    }
    expect(all.version, greaterThan(v), reason: 'taken in');
    expect(all.length, 11001);
    expect(all.devices.last.mac, macOf(20000), reason: 'a device heard again keeps its place in the draw order');

    // a tap reads the whole record
    final shown = first.devices.firstWhere((d) => d.mac == macOf(0));
    final full = await w.fullRecord(shown, run: r1.id);
    expect(full.name, 'net0');
    expect(full.sessions, {r1.id});
  });

  test('records that come in late (a remote wardriver, heard minutes before) show at once, zoomed out or not', () async {
    final db = await freshDb();
    final w = Wardrive(persist: false, db: db);
    await w.load();
    await w.startSession(at: t0);
    for (var i = 0; i < 50; i++) {
      w.ingest(line(i, lat: 40 + i * 1e-4, lon: -74, t: 'wifi'), ts: t0 + i);
    }
    await w.settle();
    final all = WdMapSet(w);
    addTearDown(all.dispose);
    await loaded(all);
    expect(all.length, 50);
    // the phone hears one now
    w.ingest(line(100, lat: 40.01, lon: -74, t: 'wifi'), ts: t0 + 300);
    await Future<void>.delayed(const Duration(milliseconds: 1500));
    expect(all.length, 51);
    // the car's records arrive over the mesh, heard minutes before that, across town: on the
    // map now, not once the map is opened again
    for (var i = 200; i < 220; i++) {
      w.ingest(line(i, lat: 40.2 + (i - 200) * 1e-3, lon: -74.3, t: 'wifi'), ts: t0 + 100 + (i - 200), node: 'AD5484');
    }
    await Future<void>.delayed(const Duration(milliseconds: 1500));
    expect(all.length, 71, reason: 'every late record on the map');
    expect(all.devices.where((d) => d.lat! > 40.1).length, 20);
    // and after they are written and memory reads them back, still there
    await w.settle();
    await Future<void>.delayed(const Duration(milliseconds: 1500));
    expect(all.length, 71);
  });

  test('a map up before the saved wardrive is read (the app just opened) shows all of it, tracks too', () async {
    // the phone's own database, opened as the app opens it
    MacDb.factory = databaseFactoryFfi;
    MacDb.pathOverride = inMemoryDatabasePath;
    addTearDown(() async {
      MacDb.factory = null;
      MacDb.pathOverride = null;
      await MacDb.reset();
    });
    final db = (await MacDb.open())!;
    // a drive from long ago, saved (memory takes in only the last day's devices when the
    // wardrive is read)
    final before = Wardrive(persist: false, db: db);
    await before.load();
    await before.startSession(at: t0);
    for (var i = 0; i < 300; i++) {
      before.gotFixAt(WdFix(40 + i * 1e-4, -74, 5), t0 + i);
      before.ingest(line(i, lat: 40 + i * 1e-4, lon: -74, t: 'wifi'), ts: t0 + i);
    }
    before.stopSession(at: t0 + 400);
    await before.settle();
    final saved = await db.db.rawQuery('SELECT count(*) AS n FROM wd_dev');
    expect(saved.first['n'], 300);

    // the app opens again: the map is up with WD ALL on before a board has connected, so
    // before the wardrive has read its database
    final w = Wardrive();
    final all = WdMapSet(w);
    final paths = WdTrackSet(w);
    addTearDown(() {
      all.dispose();
      paths.dispose();
    });
    await w.load(); // a board connects: the wardrive is read
    await loaded(all);
    await tracksLoaded(paths);
    await Future<void>.delayed(const Duration(milliseconds: 1500));
    expect(all.length, 300, reason: 'every saved device, not only what memory holds');
    expect(paths.tracks, isNotEmpty, reason: 'and the saved tracks');
  });

  test('each wardrive keeps its whole track, cut where the fixes jump', () async {
    final db = await freshDb();
    final w = Wardrive(persist: false, db: db);
    await w.load();
    final r = await w.startSession(at: t0);
    // 12,000 fixes 6 m apart (the old trail kept 8,000), then 2 km on with no fix between
    for (var i = 0; i < 12000; i++) {
      w.gotFixAt(WdFix(40 + i * 6 / 111320, -74, 5), t0 + i);
    }
    for (var i = 0; i < 100; i++) {
      w.gotFixAt(WdFix(40.9 + i * 6 / 111320, -74, 5), t0 + 13000 + i);
    }
    expect(w.trail.length, 12100, reason: 'the live trail: all of it');
    expect(w.trailTs.length, 12100);
    await w.settle();
    final n = await db.db.rawQuery('SELECT count(*) AS n FROM wd_track WHERE run = ?', [r.id]);
    expect(n.first['n'], 12100);

    // while it runs, NOW reads the saved part up to where the live trail starts: nothing
    // twice
    final live = WdTrackSet(w, run: r.id);
    addTearDown(live.dispose);
    await tracksLoaded(live);
    expect(live.hasLive, isTrue);
    expect(live.tracks, isEmpty);

    w.stopSession(at: t0 + 14000);
    final saved = WdTrackSet(w, run: r.id);
    final every = WdTrackSet(w);
    addTearDown(() {
      saved.dispose();
      every.dispose();
    });
    await tracksLoaded(saved);
    await tracksLoaded(every);
    expect(saved.hasLive, isFalse);
    expect(saved.tracks.length, 2, reason: 'no line across the 2 km with no fix');
    expect(saved.tracks.fold<int>(0, (a, t) => a + t.length), 12100);
    expect(every.tracks.length, 2);

    // paused: the track waits
    final r2 = await w.startSession(at: t0 + 20000);
    w.gotFixAt(const WdFix(41, -74, 5), t0 + 20001);
    w.pause();
    for (var i = 1; i < 50; i++) {
      w.gotFixAt(WdFix(41 + i * 6 / 111320, -74, 5), t0 + 20001 + i);
    }
    expect(w.trail.length, 1);
    w.resume();
    w.gotFixAt(const WdFix(41.01, -74, 5), t0 + 20100);
    expect(w.trail.length, 2);
    await w.settle();
    final n2 = await db.db.rawQuery('SELECT count(*) AS n FROM wd_track WHERE run = ?', [r2.id]);
    expect(n2.first['n'], 2);

    // a wardrive deleted takes its track with it
    w.deleteWardrive(r.id);
    await w.settle();
    await Future<void>.delayed(const Duration(milliseconds: 100));
    final gone = await db.db.rawQuery('SELECT count(*) AS n FROM wd_track WHERE run = ?', [r.id]);
    expect(gone.first['n'], 0);
  });

  test('a wardrive from before tracks gets one from its sightings', () async {
    final db = await freshDb();
    final w = Wardrive(persist: false, db: db);
    await w.load();
    final r = await w.startSession(at: t0);
    // 300 sightings 10 m apart, a second apart
    for (var i = 0; i < 300; i++) {
      w.ingest(line(i, lat: 40 + i * 10 / 111320, lon: -74), ts: t0 + i);
    }
    w.stopSession(at: t0 + 400);
    await w.settle();
    await db.db.execute('DELETE FROM wd_track');

    final again = Wardrive(persist: false, db: db);
    await again.load();
    var rows = 0;
    for (var i = 0; i < 200 && rows == 0; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 10));
      rows = ((await db.db.rawQuery('SELECT count(*) AS n FROM wd_track WHERE run = ?', [r.id])).first['n'] as int?) ?? 0;
    }
    expect(rows, greaterThan(100), reason: 'a point every 2 s of its sightings, 5 m or more apart');
    final t = WdTrackSet(again, run: r.id);
    addTearDown(t.dispose);
    await tracksLoaded(t);
    expect(t.tracks.length, 1);
  });

  test('Pause: what is heard goes to no wardrive, quiet does not end it, Resume goes on', () async {
    final w = Wardrive(persist: false);
    final r = await w.startSession(at: t0);
    w.ingest(line(1, lat: 40, lon: -74), ts: t0 + 1);
    w.pause();
    expect(w.paused, isTrue);
    w.ingest(line(2, lat: 40, lon: -74), ts: t0 + 2);
    expect(r.devices.keys, ['ble|${macOf(1)}']);
    expect(w.devices.containsKey('ble|${macOf(2)}'), isTrue, reason: 'heard all the same');
    w.checkIdle(t0 + 10 * wdSessionGapS);
    expect(w.running, isTrue, reason: 'a paused wardrive is not quiet');
    w.resume();
    expect(w.paused, isFalse);
    w.ingest(line(3, lat: 40, lon: -74), ts: t0 + 3);
    expect(r.devices.keys, containsAll(['ble|${macOf(1)}', 'ble|${macOf(3)}']));
    expect(w.stopSession(), isNotNull);
    expect(w.paused, isFalse);
  });

  test('a wardrive is named by when it began until it is given a name', () {
    final s = WdSession('L7', t0);
    expect(s.label, 'Wardrive ${wdStamp(t0)}');
    expect(wdStamp(t0), matches(RegExp(r'^[A-Z][a-z]{2} \d{1,2}, \d{4} \d{2}:\d{2}$')));
    s.note = 'Downtown loop';
    expect(s.label, 'Downtown loop');
  });
}
