// When a drive begins and ends in a car (data/wd_trip.dart): a radio that is switched off and on, sleeps, forgets the
// date or has a wrong one, and a Recon that goes on hearing by its battery meanwhile and sends what it kept when they
// meet again. The database is the real one, read again at every start of the radio.
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/steady.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

/// Where it begins: 2026-12-14 18:00 UTC.
const t0 = 1797271200.0, hour = 3600.0, minute = 60.0;

/// The Recon: each line numbered and kept, said live while there is a link, and again when it is asked for.
class Recon {
  Recon(this.now);
  final double Function() now;
  String boot = 'A1B2C3D4';
  int seq = 0;
  final log = <(int, double, Map<String, dynamic>)>[];
  Console? link;

  void hear(int n) {
    final line = {'t': 'WIFI', 'mac': '02:00:00:00:${(n >> 8).toRadixString(16).padLeft(2, '0')}:${(n & 255).toRadixString(16).padLeft(2, '0')}', 'ssid': 'net $n', 'rssi': -60, 'boot': boot, 'seq': ++seq};
    log.add((seq, now(), line));
    link?.add('WD ${jsonEncode(line)}');
  }

  /// Its report, every few seconds whether it hears anything or not.
  void report() => link?.add('TLM {"id":"0A1B2C","up":1,"wdboot":"$boot","wdseq":$seq}');

  Future<bool> ask(String line) async {
    final l = link, p = line.split(' ');
    if (l == null || p.length < 5 || p[1] != 'since') return false;
    await Future<void>.delayed(const Duration(milliseconds: 2));
    if (!identical(l, link)) return true;
    final from = int.parse(p[3]), to = int.parse(p[4]);
    final has = [for (final e in log) if (e.$1 > from && e.$1 <= to) e];
    l.add('WDSINCE {"boot":"$boot","from":${from + 1},"to":$to,"n":${has.length},"lost":0}');
    for (final (_, at, m) in has) {
      l.add('WDR ${jsonEncode({...m, 'age': ((now() - at) * 1000).round()})}');
    }
    l.add('WDDONE {"boot":"$boot","n":${has.length}}');
    return true;
  }
}

/// The car: the time that really is, the radio with its own idea of it, the app on it.
class Car {
  Car(this.db);
  final MacDb db;
  double now = t0;
  late final recon = Recon(() => now);

  // ---- the radio
  double off = 0; // its clock less the right time
  double? dateAt; // without a date: where its clock starts each time
  double _onAt = t0 - 100, _slept = 0;
  SteadyClock? clock;
  double? _kept, _odd;
  late Wardrive app;
  Console? console;

  double get _wall => dateAt == null ? now + off : dateAt! + now - _onAt;

  /// Switched on, the app started; [link]: the Recon on its cable.
  Future<void> start({bool link = true, bool read = true}) async {
    _onAt = now;
    _slept = 0;
    clock = SteadyClock.I = SteadyClock(
      wall: () => DateTime.fromMillisecondsSinceEpoch((_wall * 1000).round()),
      run: () => now - _onAt + 20, // (it takes a while to start)
      awakeRun: () => now - _onAt - _slept + 20,
    )
      ..knew(_kept, _odd)
      ..car = true;
    app = Wardrive(persist: false, db: db)..mode = mode;
    clock!.onSet.add(app.clockSet);
    if (read) await app.load();
    if (link) await plug();
  }

  WdMode mode = WdMode.always;

  Future<void> plug() async {
    console = Console()..quiet = recon.ask;
    app.attachConsole(console!);
    recon.link = console;
    recon.report();
    await calm();
  }

  void pull() => recon.link = console = null;

  /// The power gone, as it goes: nothing is told. (What was written each second is there.)
  Future<void> cut() async {
    pull();
    _kept = clock!.toKeep;
    _odd = clock!.odd ?? _odd;
    await db.flush();
    app.dispose();
  }

  void sleep(double s) {
    pull();
    now += s;
    _slept += s;
  }

  static Future<void> calm() => Future<void>.delayed(const Duration(milliseconds: 25));

  /// [n] finds, one every [every] seconds, from number [from] on; the radio's GPS on the road meanwhile.
  Future<void> drive(int n, {required int from, double every = 2, bool gps = true}) async {
    for (var i = 0; i < n; i++) {
      now += every;
      if (gps) app.gotFixAt(WdFix(40.8 + (now - t0) * 1e-5, -96.7, 4, 12, 0), clockNow());
      recon.hear(from + i);
      if (i % 5 == 0) recon.report();
      await Future<void>.delayed(Duration.zero); // (taken in as it comes)
    }
    await calm();
  }

  /// What the Recon hears with the radio off.
  void alone(int n, {required int from, double every = 60}) {
    for (var i = 0; i < n; i++) {
      now += every;
      recon.hear(from + i);
    }
  }

  List<WdSession> get all => app.sessions.values.toList()..sort((a, b) => a.start.compareTo(b.start));
}

void main() {
  late MacDb db;
  late Car car;
  setUp(() async {
    db = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi);
    car = Car(db);
    Wardrive.oneDrive = () => true;
    Wardrive.dayWait = const Duration(milliseconds: 600);
  });
  tearDown(() async {
    car.pull();
    Wardrive.oneDrive = () => false;
    SteadyClock.I = SteadyClock();
    await db.flush();
    await db.db.close();
  });

  Future<int> size(WdSession s) async {
    await db.flush();
    return s.size;
  }

  test('the engine off and on at a pump, the plug out and in: one drive', () async {
    await car.start();
    await car.drive(30, from: 0);
    final id = car.app.currentId!, began = car.app.current!.start;
    car.pull();
    await car.drive(5, from: 30); // the plug is out, the Recon hears on
    await car.plug();
    expect(car.app.currentId, id);
    await car.cut();
    car.alone(12, from: 40);
    await car.start();
    await car.drive(5, from: 60);
    expect((car.app.currentId, car.app.current!.start), (id, began));
    expect(await size(car.app.current!), 30 + 5 + 12 + 5);
    expect(car.all, hasLength(1));
  });

  for (final (name, gone) in [('40 minutes', 40 * minute), ('an hour and a half', 90 * minute), ('a night', 13 * hour)]) {
    test('$name off with the Recon on by its battery: two drives, and what it heard meanwhile is in the first', () async {
      await car.start();
      await car.drive(60, from: 0);
      final id = car.app.currentId!, took = car.app.current!.duration;
      await car.cut();
      car.alone(20, from: 100, every: gone / 20);
      await car.start();
      final on = car.now;
      await car.drive(30, from: 200);
      expect(car.app.currentId, isNot(id));
      final a = car.app.sessions[id]!, b = car.app.current!;
      expect(a.ended, isTrue);
      expect(a.duration, closeTo(took, 0.01), reason: 'parked is no part of its time');
      expect(b.start, inInclusiveRange(on - 25, on + 3));
      // (the last of what it heard alone was heard as the radio came on)
      expect((await size(a), await size(b)), (60 + 19, 30 + 1));
      expect(car.all, hasLength(2));
      // and it is all there when the radio starts again
      await car.cut();
      car.now += 3 * minute;
      await car.start();
      expect((car.app.currentId, car.app.current!.size, car.app.sessions[id]!.size), (b.id, 31, 79));
    });
  }

  test('what was heard as the radio came on is in the drive it came on for', () async {
    await car.start();
    await car.drive(20, from: 0);
    await car.cut();
    car.now += 5 * hour;
    car.alone(6, from: 100, every: 10); // (waking up in the drive)
    await car.start(link: false);
    final on = car.now;
    car.alone(8, from: 120, every: 10); // the app is on, the Recon not linked yet
    await car.plug();
    await car.drive(10, from: 200);
    final b = car.app.current!;
    expect(b.start, closeTo(on - 10, 11)); // the radio took 20 s to start the app
    expect(await size(b), greaterThanOrEqualTo(10 + 8 + 2));
    expect(await size(car.all.first), lessThanOrEqualTo(20 + 4));
    expect((await size(b)) + (await size(car.all.first)), 20 + 6 + 8 + 10);
  });

  test("a cable that was out for the last ten minutes of a drive: the drive's time is as long as the drive", () async {
    await car.start();
    await car.drive(60, from: 0);
    final id = car.app.currentId!;
    car.pull();
    for (var i = 0; i < 100; i++) {
      car.now += 6;
      car.app.gotFixAt(WdFix(40.8 + (car.now - t0) * 1e-5, -96.7, 4, 12, 0), clockNow());
      car.recon.hear(100 + i);
    }
    final end = car.now;
    await car.cut();
    car.alone(50, from: 300, every: 600);
    await car.start();
    await car.drive(3, from: 400);
    final a = car.app.sessions[id]!;
    expect(a.end, closeTo(end, 21));
    expect(await size(a), 60 + 100 + 49);
    expect(car.all, hasLength(2));
  });

  test('a radio that only sleeps: the same', () async {
    await car.start();
    await car.drive(30, from: 0);
    final id = car.app.currentId!, end = car.app.current!.last;
    car.sleep(9 * hour);
    car.now += 5;
    car.app.gotFixAt(WdFix(33.5, -112.9, 4, 0, 0), clockNow()); // a place comes before the Recon's line
    expect(car.app.running, isFalse, reason: 'this place is not in the drive of yesterday');
    await car.plug();
    await car.drive(5, from: 50);
    expect(car.app.currentId, isNot(id));
    expect(car.app.sessions[id]!.end, end);
    expect(car.app.current!.start, greaterThan(end + 8 * hour));
  });

  test('PAUSE: forgotten over night it is over with its drive; for a while it is kept', () async {
    await car.start();
    await car.drive(20, from: 0);
    final id = car.app.currentId!, end = car.app.current!.last;
    car.app.pause();
    await car.drive(20, from: 30); // in no drive
    await car.cut();
    car.now += 20 * minute; // the shop
    await car.start();
    await car.drive(5, from: 60);
    expect((car.app.currentId, car.app.paused), (id, true));
    expect(await size(car.app.current!), 20);
    // an hour on the road paused, the Recon talking all the while: still paused
    await car.drive(180, from: 0, every: 20);
    expect((car.app.currentId, car.app.paused), (id, true));
    await car.cut();
    car.alone(10, from: 500, every: hour);
    await car.start();
    await car.drive(10, from: 600);
    expect(car.app.paused, isFalse);
    expect(car.app.currentId, isNot(id));
    expect(car.app.sessions[id]!.end, end);
    expect(await size(car.app.current!), 10 + 1);
  });

  test('STOP holds: over a loose plug, Bluetooth coming up, a power cut; until START', () async {
    await car.start();
    await car.drive(20, from: 0);
    car.app.stopSession();
    expect(car.app.held, isTrue);
    await car.drive(30, from: 30);
    car.pull();
    await car.drive(5, from: 70); // (heard, and kept)
    await car.plug();
    await car.plug(); // another link to the same Recon
    await car.cut();
    car.now += 2 * minute;
    await car.start();
    await car.drive(30, from: 100);
    expect((car.app.held, car.app.running), (true, false));
    // a quiet road: nothing heard for ten minutes, but the Recon is there
    for (var i = 0; i < 120; i++) {
      car.now += 5;
      car.recon.report();
    }
    await car.drive(10, from: 200);
    expect((car.app.held, car.app.running), (true, false));
    expect(car.all, hasLength(1));
    expect(await size(car.all.single), 20);
    // every one of them is in the list of all the same
    await db.flush();
    expect(MacDb.asInt((await db.db.rawQuery('SELECT COUNT(*) AS n FROM wd_dev')).first['n']), 20 + 30 + 5 + 30 + 10);
    await car.app.startSession();
    await car.drive(10, from: 300);
    expect(await size(car.app.current!), 10);
    expect(car.app.held, isFalse);
  });

  test('STOP, and the next trip records by itself', () async {
    await car.start();
    await car.drive(20, from: 0);
    final id = car.app.currentId!;
    car.app.stopSession();
    await car.cut();
    car.alone(20, from: 100); // after the STOP: in no drive
    await car.start();
    await car.drive(10, from: 200);
    expect(car.app.running, isTrue);
    expect((await size(car.app.sessions[id]!), await size(car.app.current!)), (20, 11));
    // asleep in the car park with the app still there: the same
    car.app.stopSession();
    car.sleep(hour);
    await car.plug();
    await car.drive(10, from: 300);
    expect(car.app.running, isTrue);
    expect(car.all, hasLength(3));
  });

  test('START tapped before the radio has read what it kept: the drive that was open goes on', () async {
    await car.start();
    await car.drive(20, from: 0);
    final id = car.app.currentId!;
    await car.cut();
    car.now += 3 * minute;
    await car.start(link: false, read: false);
    expect(car.app.read, isFalse);
    await car.app.startSession();
    expect(car.app.currentId, id);
    await car.plug();
    await car.drive(5, from: 50);
    expect(await size(car.app.current!), 25);
    // one paused goes on as well
    car.app.pause();
    await car.cut();
    car.now += 3 * minute;
    await car.start(link: false, read: false);
    await car.app.startSession();
    expect((car.app.currentId, car.app.paused), (id, false));
    // and one that is over does not
    await car.cut();
    car.now += 3 * hour;
    await car.start(link: false, read: false);
    await car.app.startSession();
    expect(car.app.currentId, isNot(id));
    expect(car.app.sessions[id]!.ended, isTrue);
  });

  test('in MANUAL only STOP ends a drive, and nothing from before START is in it', () async {
    car.mode = WdMode.sessions;
    await car.start();
    await car.drive(10, from: 0);
    expect(car.app.running, isFalse);
    await car.app.startSession();
    await car.drive(10, from: 20);
    final id = car.app.currentId!;
    await car.cut();
    car.alone(10, from: 100, every: hour);
    await car.start();
    await car.drive(10, from: 200);
    expect(car.app.currentId, id);
    expect(await size(car.app.current!), 10 + 10 + 10);
    car.app.stopSession();
    await car.drive(10, from: 300);
    expect(car.app.running, isFalse);
    expect(await size(car.app.sessions[id]!), 30);
  });

  // ---- the day

  /// Every time kept lies in what really was: from [from] on, none in the time to come.
  Future<void> dates(double from) async {
    await db.flush();
    for (final sql in [
      'SELECT start_ts AS t FROM wd_run', 'SELECT last_ts AS t FROM wd_run', 'SELECT ts AS t FROM wd_obs', 'SELECT ts AS t FROM wd_track', //
      'SELECT first_ts AS t FROM wd_dev', 'SELECT last_ts AS t FROM wd_dev', 'SELECT first_ts AS t FROM wd_run_dev', 'SELECT last_ts AS t FROM wd_run_dev',
    ]) {
      for (final r in await db.db.rawQuery(sql)) {
        expect(r['t'], inInclusiveRange(from - 1, car.now + 1), reason: sql);
      }
    }
    for (final d in car.app.devices.values) {
      expect(d.first, inInclusiveRange(from - 1, car.now + 1));
      expect(d.last, inInclusiveRange(d.first, car.now + 1));
    }
    for (final (t, _) in car.app.track) {
      expect(t, lessThanOrEqualTo(car.now + 1));
    }
  }

  test("a radio that forgets the date: the Recon's clock tells, and a pump stop is a pump stop, a night a night", () async {
    await car.start();
    await car.drive(20, from: 0);
    final id = car.app.currentId!;
    car.dateAt = 1514764800; // 2018, at every start from now on
    Future<void> again() async {
      await car.start(link: false);
      expect(car.clock!.known, isNull);
      car.console = Console()..quiet = car.recon.ask;
      car.app.attachConsole(car.console!);
      car.recon.link = car.console;
      car.recon
        ..report()
        ..hear(900);
      await Car.calm();
      expect(car.app.ingested, 0, reason: 'nothing is taken in before the day is known');
      car.clock!.told(car.now); // `OK carmode on at ...`
      await Future<void>.delayed(const Duration(milliseconds: 250));
    }

    await car.cut();
    car.now += 12 * minute;
    await again();
    await car.drive(10, from: 100);
    expect(car.app.currentId, id);
    expect(await size(car.app.current!), 31);
    await dates(t0);
    await car.cut();
    car.now += 11 * hour;
    final on = car.now;
    await again();
    await car.drive(10, from: 200);
    expect(car.app.currentId, isNot(id));
    expect(car.app.current!.start, closeTo(on, 25));
    expect(car.app.sessions[id]!.end, lessThan(on - 10 * hour));
    expect(await size(car.app.current!), 11);
    await dates(t0);
    // a STOP is kept to as well
    car.app.stopSession();
    await car.cut();
    car.now += 2 * minute;
    await again();
    await car.drive(10, from: 300);
    expect((car.app.running, car.app.held), (false, true));
  });

  test('nobody knows the day: a new drive, dated anew when the satellites tell', () async {
    await car.start();
    await car.drive(20, from: 0);
    final id = car.app.currentId!, end = car.app.current!.last;
    await car.cut();
    car.now += 14 * hour;
    car.dateAt = 1514764800;
    final on = car.now;
    await car.start();
    await Future<void>.delayed(const Duration(milliseconds: 900));
    await car.drive(40, from: 10, gps: false); // (ten of them heard yesterday too)
    final b = car.app.current!;
    expect(b.id, isNot(id));
    expect(b.start, lessThan(on - 13 * hour), reason: 'by the last time it knew, so far');
    expect(car.app.sessions[id]!.end, end);
    // the satellites: two fixes in step
    for (var i = 0; i < 4; i++) {
      car.now += 1;
      SteadyClock.I.took(car.now - 0.3);
    }
    await car.drive(20, from: 40);
    expect(car.app.currentId, b.id);
    expect(b.start, closeTo(on, 30));
    expect(b.duration, closeTo(car.now - on, 30));
    expect(car.app.sessions[id]!.end, end);
    expect((await size(car.app.sessions[id]!), await size(b)), (20, 50));
    await dates(t0);
    // none of the first drive's is dated today, none of the second's yesterday
    Future<double> edge(String sql, String run) async => ((await db.db.rawQuery(sql, [run])).first['t'] as num).toDouble();
    expect(await edge('SELECT max(last_ts) AS t FROM wd_run_dev WHERE run = ?', id), lessThan(end + 1));
    expect(await edge('SELECT min(first_ts) AS t FROM wd_run_dev WHERE run = ?', b.id), greaterThan(on - 1));
    expect(await edge('SELECT min(ts) AS t FROM wd_track WHERE run = ?', b.id), greaterThan(on - 1));
    // and so it is read again
    await car.cut();
    car.dateAt = null;
    car.now += minute;
    await car.start();
    expect(car.app.currentId, b.id);
    expect(car.app.current!.start, closeTo(on, 30));
  });

  test('a clock an hour slow, put right in the middle of a drive: the drive goes on, and each thing is moved once', () async {
    car.off = -hour;
    await car.start();
    final on = car.now;
    await car.drive(400, from: 0, every: 12); // (longer than the hour it is off: what was moved is not moved again)
    final id = car.app.currentId!;
    car.off = 0;
    await car.drive(50, from: 390);
    expect(car.app.currentId, id);
    final s = car.app.current!;
    expect(s.start, closeTo(on, 30));
    expect(s.duration, closeTo(car.now - on, 30));
    expect(await size(s), 440);
    await dates(on - 30);
    // the first heard are still an hour and more before the last
    final rows = await db.db.rawQuery('SELECT min(first_ts) AS a, max(last_ts) AS b FROM wd_run_dev WHERE run = ?', [id]);
    expect((rows.first['b'] as num) - (rows.first['a'] as num), closeTo(car.now - on, 30));
    final d = car.app.devices['wifi|02:00:00:00:00:05']!;
    expect(d.first, closeTo(on + 6 * 12, 2));
    final t = await db.db.rawQuery('SELECT COUNT(*) AS n, min(ts) AS a, max(ts) AS b FROM wd_track WHERE run = ?', [id]);
    expect((t.first['b'] as num) - (t.first['a'] as num), closeTo(car.now - on, 30));
    expect(MacDb.asInt(t.first['n']), greaterThan(400));
    // the miles as they were: no step of an hour in them
    expect(s.metres, closeTo((car.now - on) * 1e-5 * 111195, 300));
  });

  test('a phone goes by its own rules', () async {
    Wardrive.oneDrive = () => false;
    await car.start();
    car.clock!.car = false;
    await car.drive(20, from: 0);
    final id = car.app.currentId!;
    car.app.stopSession();
    expect(car.app.held, isFalse);
    await car.drive(5, from: 30);
    expect(car.app.running, isTrue, reason: 'always on: the next line begins another');
    expect(car.app.currentId, isNot(id));
    // out of reach for an hour with the phone gone: what the board heard is in the drive it was in
    final two = car.app.currentId!;
    car.pull();
    car.alone(50, from: 100);
    await car.plug();
    await car.drive(5, from: 200);
    expect(car.app.currentId, two);
    expect(await size(car.app.current!), 60);
  });
}
