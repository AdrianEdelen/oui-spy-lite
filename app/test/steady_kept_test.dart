// What was kept while the device's clock was ahead, read again after it was set back: it was heard a little while ago, not
// "now" until its time comes round (data/steady.dart past). And a radio whose clock is set back in the middle of a
// drive: the drive goes on (car mode).
import 'package:flutter_test/flutter_test.dart';
import 'package:geolocator/geolocator.dart';
import 'package:ouispy_mesh/data/gps_keep.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/recon_ctl.dart';
import 'package:ouispy_mesh/data/steady.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

Position fix(double at, {double lat = 33.40, double lon = -112.90}) => Position(
  latitude: lat,
  longitude: lon,
  timestamp: DateTime.fromMillisecondsSinceEpoch((at * 1000).round()),
  accuracy: 4,
  altitude: 300,
  altitudeAccuracy: 3,
  heading: 90,
  headingAccuracy: 2,
  speed: 12,
  speedAccuracy: 1,
);

void main() {
  tearDown(() => SteadyClock.I.car = false);

  test('a drive kept from a time to come is over, and the next find begins another', () async {
    final db = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi), now = clockNow();
    final a = Wardrive(persist: false, db: db);
    await a.load();
    a.ingest({'t': 'WIFI', 'mac': '02:00:00:00:00:01', 'rssi': -60}, ts: now + 7 * 3600);
    final was = a.currentId;
    expect(was, isNotNull);
    // on a phone the clock set back in the middle of it changes nothing
    a.checkIdle();
    expect(a.currentId, was);
    await db.flush();
    a.dispose();
    final w = Wardrive(persist: false, db: db);
    await w.load();
    expect(w.currentId, isNull);
    // the device heard then was heard a while ago, and its signal now is the one heard now
    final d = w.devices['wifi|02:00:00:00:00:01']!;
    expect(d.last, closeTo(now - 900, 5));
    expect(d.rssiNowTs, closeTo(now - 900, 5));
    w.ingest({'t': 'WIFI', 'mac': '02:00:00:00:00:01', 'rssi': -48}, ts: now);
    expect((d.rssiNow, d.last), (-48, now));
    expect(w.currentId, isNot(was));
    expect(w.current!.start, now);
    w.checkIdle();
    expect(w.currentId, isNotNull);
    // and it is the newest of them, though it says it began before the other
    expect([for (final s in w.sessionList) s.id], [w.currentId, was]);
    await db.flush();
    w.dispose();
    await db.db.close();
  });

  test('wardrives are listed newest first, those begun while the clock was ahead in their place', () {
    final w = Wardrive(persist: false), now = clockNow();
    void run(String id, double start, {bool remote = false}) => w.sessions[id] = WdSession(id, start, end: start + 60, remote: remote);
    run('L1', now - 9000);
    run('L2', now - 8000);
    run('L3', now + 90000); // the clock a day ahead
    run('L4', now + 80000);
    run('D7', now - 7500, remote: true);
    run('L5', now - 3000);
    run('L6', now - 60);
    List<String> ids() => [for (final s in w.sessionList) s.id];
    expect(ids(), ['L6', 'L5', 'L4', 'L3', 'D7', 'L2', 'L1']);
    w.sessions.remove('L3');
    w.sessions.remove('L4');
    expect(ids(), ['L6', 'L5', 'D7', 'L2', 'L1']);
    run('L7', now + 70000); // (the last one: first, as it should be)
    expect(ids(), ['L7', 'L6', 'L5', 'D7', 'L2', 'L1']);
  });

  test('a clock without a date makes nothing a time to come', () {
    expect(toCome(1797222400, 60), isFalse);
    expect(past(1797222400, 1514764800), 1797222400);
    expect(past(1797222400, 1797222400 - 7200), 1797222400 - 7200 - 900);
  });

  test("the track's places from a time to come are left out", () {
    final w = Wardrive(persist: false), now = clockNow();
    w.loadJson({
      'v': 2,
      'track': [
        [now - 60, 33.4, -112.9, 4.0, 10.0, 90.0],
        [now + 7 * 3600, 33.5, -112.8, 4.0, 10.0, 90.0],
      ],
    });
    expect(w.track, hasLength(1));
  });

  test('a device last heard in a time to come alerts when it is heard again', () async {
    final m = Model(), now = clockNow(), got = <Alert>[];
    final sub = m.alertStream.listen(got.add);
    Map<String, dynamic> det(double ts) => {'ts': ts, 'node': 'HOME', 'mac': '02:00:00:00:00:05', 'descr': 'Plate camera', 'type': 'OUI', 'dom': 'ble', 'rssi': -50, 'is_new': true};
    m.ingestState({
      'recent': [det(now + 5 * 3600)],
    });
    m.ingestDet(det(now));
    await Future<void>.delayed(Duration.zero);
    expect(got, hasLength(1));
    m.ingestDet(det(now + 10)); // and once only
    await Future<void>.delayed(Duration.zero);
    expect(got, hasLength(1));
    await sub.cancel();
  });

  test('a drone from a time to come is not in the air', () {
    final s = MeshStore.test(null, false), now = clockNow();
    s.addDroneReport('60:60:1F:00:00:01', now + 5 * 3600, {'id': '1581F0000000000001', 'idt': 1, 'src': 'ble', 'lat': 33.4, 'lon': -112.9});
    s.addDroneReport('60:60:1F:00:00:02', now - 40, {'id': '1581F0000000000002', 'idt': 1, 'src': 'ble', 'lat': 33.4, 'lon': -112.9});
    s.toPast(now);
    expect(s.droneLast['60:60:1F:00:00:01']!['last'], now - 900);
    expect(s.droneLast['60:60:1F:00:00:01']!['first'], now - 900);
    expect(s.droneLast['60:60:1F:00:00:02']!['last'], now - 40);
  });

  test("in a car the Recon is told a fix's true age, whatever the radio's clock", () {
    // a radio 40 s behind the satellites: its fixes come from a time to come
    SteadyClock.I.car = true;
    final watch = Stopwatch()..start();
    double sky() => DateTime.now().millisecondsSinceEpoch / 1000 + 40;
    final first = timed(fix(sky()));
    expect((clockNow() - first.timestamp.millisecondsSinceEpoch / 1000).abs(), greaterThan(30), reason: 'one alone may be anything');
    while (watch.elapsedMilliseconds < 400) {} // the next one, in step
    final p = timed(fix(sky()));
    final age = timeNow().difference(p.timestamp).inMilliseconds;
    expect(age, inInclusiveRange(100, 400));
    expect((p.latitude, p.longitude, p.speed, p.heading, p.accuracy), (33.40, -112.90, 12.0, 90.0, 4.0));
    final line = ReconCmd.gpsPhone(p.latitude, p.longitude, p.accuracy, timeNow(), ageMs: age, mps: 12, crs: 90);
    expect(int.parse(line.split(' ')[6]), inInclusiveRange(100, 400));
    // a phone's fix is passed on as it is
    SteadyClock.I.car = false;
    final q = fix(sky());
    expect(identical(timed(q), q), isTrue);
  });
}
