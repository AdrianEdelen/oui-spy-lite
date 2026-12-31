// Miles driven (data/wd_miles.dart). A track's length is the sum of its steps, less GPS jumps
// (faster than about 250 km/h) and gaps that teleport (over 5 min and over 1 km). The running
// wardrive's miles grow a step at a time, with nothing read again per fix. Each wardrive reads
// the same after the app starts again, measured from the database once and then from its note
// while the track is unchanged. ALL counts the phone's own wardrives once each; a dashboard's
// shows its own miles but stays out. The MCP tool and the JSON export carry the miles too.
// Every position here is made up.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/mcp_app_tools.dart';
import 'package:ouispy_mesh/data/mcp_grants.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

const t0 = 1762250000.0;
const lat0 = 40.0, lon0 = -100.0;

/// Metres of latitude in a degree, on the sphere [wdMetres] uses.
const mPerDeg = 6371008.8 * math.pi / 180;

/// [i] steps of [step] metres north of where a drive starts ([from] metres along already).
double north(int i, {double step = 10, double from = 0}) => lat0 + (from + i * step) / mPerDeg;

/// A point [m] metres east of [lat0], [lon0].
double east(double m) => lon0 + m / (mPerDeg * math.cos(lat0 * math.pi / 180));

Future<MacDb> freshDb() async {
  final d = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi);
  addTearDown(() async {
    try {
      await d.db.close();
    } catch (_) {}
  });
  return d;
}

/// The wardriver as a Start / Stop user has it (always-on would end a wardrive this old as
/// soon as the app starts again).
Wardrive open([MacDb? db]) => Wardrive(persist: false, db: db)..mode = WdMode.sessions;

/// Until the saved wardrives are measured (and any measure asked for since is done).
Future<void> measured(Wardrive w) async {
  for (var i = 0; i < 400 && !w.miles.ready; i++) {
    await Future<void>.delayed(const Duration(milliseconds: 5));
  }
  expect(w.miles.ready, isTrue, reason: 'measured');
  await w.miles.settled();
}

var _macs = 0;

/// A device heard (a made-up one, where the phone is), so the wardrive is kept when it stops:
/// one that heard nothing is dropped.
void seen(Wardrive w, double at) {
  final n = ++_macs;
  String h(int v) => (v & 255).toRadixString(16).padLeft(2, '0').toUpperCase();
  w.ingest({'t': 'ble', 'mac': '02:00:00:00:${h(n >> 8)}:${h(n)}', 'rssi': -70}, ts: at);
}

/// A drive north from where the last one ended: [n] fixes [step] metres and a second apart.
void drive(Wardrive w, int n, {required double from, required double at, double step = 10}) {
  for (var i = 1; i <= n; i++) {
    w.gotFixAt(WdFix(north(i, step: step, from: from), lon0, 5), at + i);
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();
  SharedPreferences.setMockInitialValues({});

  group('the distance rules', () {
    test('a track is the sum of its steps', () {
      expect(wdMetres(lat0, lon0, lat0 + 1, lon0), closeTo(mPerDeg, 1e-6), reason: 'a degree of latitude');
      expect(wdMetres(lat0, lon0, lat0, lon0), 0);
      final pts = [for (var i = 0; i <= 100; i++) (t0 + i, north(i), lon0)];
      expect(WdOdometer.of(pts), closeTo(1000, 0.01), reason: '100 steps of 10 m');
      // a fast drive counts all of it: a highway at 120 km/h, and just under the limit
      final fast = [for (var i = 0; i <= 60; i++) (t0 + i, north(i, step: 33.3), lon0)];
      expect(WdOdometer.of(fast), closeTo(60 * 33.3, 0.01));
      final limit = [for (var i = 0; i <= 10; i++) (t0 + i, north(i, step: 69), lon0)];
      expect(WdOdometer.of(limit), closeTo(690, 0.01), reason: '248 km/h still counts');
      final over = [for (var i = 0; i <= 10; i++) (t0 + i, north(i, step: 70), lon0)];
      expect(WdOdometer.of(over), 0, reason: 'every step at 252 km/h is a jump');
    });

    test('a GPS jump adds nothing, and the drive goes on from it', () {
      // 20 m a second north (72 km/h), the 50th fix thrown 2 km east for a moment
      final pts = [
        for (var i = 0; i <= 100; i++) (t0 + i, north(i, step: 20), i == 50 ? east(2000) : lon0),
      ];
      final o = WdOdometer();
      final counted = [for (final (t, la, lo) in pts) o.add(t, la, lo)];
      expect(counted[50], isFalse, reason: 'out to the jump');
      expect(counted[51], isFalse, reason: 'and back from it');
      expect(counted.where((c) => c).length, 98);
      expect(o.metres, closeTo(98 * 20, 0.01), reason: 'the two steps beside it are all it costs: never 4 km more');
      // out of order (a fix timed before the last): no step
      expect(o.add(t0 + 50, north(101, step: 20), lon0), isFalse);
    });

    test('a gap that teleports adds nothing; a short or near one counts', () {
      double gap({required double seconds, required double metres}) {
        final o = WdOdometer()
          ..add(t0, lat0, lon0)
          ..add(t0 + 1, north(1), lon0); // 10 m
        o.add(t0 + 1 + seconds, north(1, from: metres), lon0);
        return o.metres - 10;
      }

      expect(gap(seconds: 600, metres: 3000), closeTo(0, 1e-6), reason: 'paused, resumed 10 min on and 3 km away: not driven');
      expect(gap(seconds: 600, metres: 800), closeTo(800, 0.01), reason: 'within 1 km: counted');
      expect(gap(seconds: 240, metres: 3000), closeTo(3000, 0.01), reason: 'within 5 min (a tunnel at 45 km/h): counted');
      expect(gap(seconds: 30, metres: 3000), closeTo(0, 1e-6), reason: '3 km in 30 s is a jump all the same');
    });

    test('miles as the screens show them', () {
      const mile = wdMetresPerMile;
      expect(wdMilesText(null), '-');
      expect(wdMilesText(0), '0.00 mi');
      expect(wdMilesText(3.267 * mile), '3.27 mi');
      expect(wdMilesText(99.994 * mile), '99.99 mi');
      expect(wdMilesText(99.996 * mile), '100.0 mi');
      expect(wdMilesText(148.66 * mile), '148.7 mi');
      expect(wdMilesText(999.96 * mile), '1,000 mi');
      expect(wdMilesText(12345.4 * mile), '12,345 mi');
      expect(wdMilesText(1234567 * mile), '1,234,567 mi');
    });
  });

  group('on the phone', () {
    test('the running wardrive grows a step at a time; nothing is read again per fix', () async {
      final db = await freshDb();
      final w = open(db);
      await w.load();
      await measured(w);
      final r = await w.startSession(at: t0);
      expect(r.metres, 0);
      expect(w.miles.session, same(r));
      var told = 0;
      w.miles.addListener(() => told++);
      w.gotFixAt(const WdFix(lat0, lon0, 5), t0 + 1);
      for (var i = 1; i <= 300; i++) {
        w.gotFixAt(WdFix(north(i), lon0, 5), t0 + 1 + i);
        expect(r.metres, closeTo(i * 10, 1e-6), reason: 'after step $i');
      }
      // the GPS several times a metre apart: not a trail point, no step
      w.gotFixAt(WdFix(north(300, from: 2), lon0, 5), t0 + 302);
      expect(r.metres, closeTo(3000, 1e-6));
      expect(told, 300, reason: 'told once a step');
      expect(w.miles.tracksRead, 0, reason: 'no track read while driving');
      expect(w.miles.allM, closeTo(3000, 1e-6));
      await w.settle();
      expect(w.miles.tracksRead, 0);
    });

    test('after the app starts again: the same miles, measured once, then from their note', () async {
      final db = await freshDb();
      final w = open(db);
      await w.load();
      await measured(w);
      // a 2 km drive, saved; then a 1 km one, still running when the app goes
      final r1 = await w.startSession(at: t0);
      w.gotFixAt(const WdFix(lat0, lon0, 5), t0);
      seen(w, t0);
      drive(w, 200, from: 0, at: t0);
      w.stopSession(at: t0 + 300);
      final r2 = await w.startSession(at: t0 + 1000);
      w.gotFixAt(WdFix(north(0, from: 5000), lon0, 5), t0 + 1000);
      seen(w, t0 + 1000);
      drive(w, 100, from: 5000, at: t0 + 1000);
      expect(r1.metres, closeTo(2000, 1e-6));
      expect(r2.metres, closeTo(1000, 1e-6));
      expect(w.miles.allM, closeTo(3000, 1e-6));
      await w.flush(); // the running wardrive's state with it
      await w.settle();
      w.dispose();

      // started again: both measured from their tracks, the same miles
      final again = open(db);
      await again.load();
      await measured(again);
      expect(again.current?.id, r2.id, reason: 'still running');
      expect(again.sessions[r1.id]!.metres, closeTo(2000, 1e-6));
      expect(again.sessions[r2.id]!.metres, closeTo(1000, 1e-6));
      expect(again.miles.allM, closeTo(3000, 1e-6));
      expect(again.miles.tracksRead, 2, reason: 'each track measured once');
      // driving on: on from the last point the running one had
      drive(again, 100, from: 6000, at: t0 + 1100);
      expect(again.sessions[r2.id]!.metres, closeTo(2000, 1e-6), reason: 'on from its last saved point: 1 km before, 1 km since');
      expect(again.miles.allM, closeTo(4000, 1e-6));
      expect(again.miles.tracksRead, 2, reason: 'nothing read while driving');
      await again.flush();
      await again.settle();
      again.dispose();

      // and again: the saved one from its note, the running one (its track grew) measured
      final third = open(db);
      await third.load();
      await measured(third);
      expect(third.miles.tracksRead, 1, reason: 'only the track that changed');
      expect(third.sessions[r1.id]!.metres, closeTo(2000, 1e-6));
      expect(third.sessions[r2.id]!.metres, closeTo(2000, 1e-6));
      expect(third.stopSession(at: t0 + 1300), isNotNull, reason: 'kept');
      await third.flush();
      await third.settle();
      third.dispose();
      final fourth = open(db);
      await fourth.load();
      await measured(fourth);
      expect(fourth.miles.tracksRead, 0, reason: 'nothing changed: nothing read');
      expect(fourth.miles.allM, closeTo(4000, 1e-6));
      fourth.dispose();
    });

    test('a fix that comes before the saved track is measured waits for it', () async {
      final db = await freshDb();
      final w = open(db);
      await w.load();
      await measured(w);
      final r = await w.startSession(at: t0);
      w.gotFixAt(const WdFix(lat0, lon0, 5), t0);
      seen(w, t0);
      drive(w, 50, from: 0, at: t0);
      await w.flush();
      await w.settle();
      w.dispose();
      // the app again: a fix at once, before its measure is in
      final again = open(db);
      await again.load(); // its measure is asked for, not in yet
      expect(again.current?.id, r.id);
      drive(again, 50, from: 500, at: t0 + 50);
      await measured(again);
      expect(again.sessions[r.id]!.metres, closeTo(1000, 1e-6), reason: 'the saved 500 m, then the 500 m since, none twice');
      again.dispose();
    });

    test('one stopped before its saved track is measured keeps the points since', () async {
      final db = await freshDb();
      final w = open(db);
      await w.load();
      await measured(w);
      final r = await w.startSession(at: t0);
      w.gotFixAt(const WdFix(lat0, lon0, 5), t0);
      seen(w, t0);
      drive(w, 50, from: 0, at: t0);
      await w.flush();
      await w.settle();
      w.dispose();
      final again = open(db);
      await again.load();
      drive(again, 50, from: 500, at: t0 + 50);
      expect(again.stopSession(at: t0 + 120), isNotNull, reason: 'stopped at once');
      await measured(again);
      expect(again.sessions[r.id]!.metres, closeTo(1000, 1e-6), reason: 'the saved 500 m and the 500 m since');
      await again.flush();
      await again.settle();
      again.dispose();
      final third = open(db);
      await third.load();
      await measured(third);
      expect(third.sessions[r.id]!.metres, closeTo(1000, 1e-6), reason: 'the same from its track');
      third.dispose();
    });

    test('Pause: the drive resumed far from where it paused is not counted', () async {
      final db = await freshDb();
      final w = open(db);
      await w.load();
      await measured(w);
      final r = await w.startSession(at: t0);
      w.gotFixAt(const WdFix(lat0, lon0, 5), t0);
      seen(w, t0);
      drive(w, 100, from: 0, at: t0);
      w.pause();
      // driven across town with the wardrive paused: no point taken
      for (var i = 1; i <= 50; i++) {
        w.gotFixAt(WdFix(north(i, step: 100, from: 1000), lon0, 5), t0 + 100 + i * 10);
      }
      expect(r.metres, closeTo(1000, 1e-6));
      w.resume();
      w.gotFixAt(WdFix(north(0, from: 7000), lon0, 5), t0 + 700);
      drive(w, 100, from: 7000, at: t0 + 700);
      expect(r.metres, closeTo(2000, 1e-6), reason: 'the 6 km while paused left out');
      await w.settle();
    });

    test("ALL: the phone's own wardrives once each; a dashboard's shows its own, left out", () async {
      final db = await freshDb();
      final w = open(db);
      await w.load();
      await measured(w);
      final a = await w.startSession(at: t0);
      w.gotFixAt(const WdFix(lat0, lon0, 5), t0);
      seen(w, t0);
      drive(w, 100, from: 0, at: t0);
      expect(w.stopSession(at: t0 + 200), isNotNull);
      // the home dashboard's wardrive, taken up: the phone's GPS goes on its track meanwhile
      w.mergeDashboard({
        'session': 7,
        'session_start': t0 + 300,
        'devices': [
          {'mac': '02:00:00:00:0D:07', 'kind': 'wifi', 'first': t0 + 300, 'last': t0 + 300, 'seen': 1, 'now': true},
        ],
      });
      expect(w.current?.id, 'D7');
      w.gotFixAt(WdFix(north(0, from: 2000), lon0, 5), t0 + 300);
      drive(w, 300, from: 2000, at: t0 + 300);
      await measured(w);
      expect(w.sessions['D7']!.metres, closeTo(3000, 1e-6), reason: 'its own miles');
      w.sourceGone(all: true);
      expect(w.sessions['D7']?.ended, isTrue, reason: 'kept');
      final b = await w.startSession(at: t0 + 1000);
      w.gotFixAt(WdFix(north(0, from: 9000), lon0, 5), t0 + 1000);
      seen(w, t0 + 1000);
      drive(w, 200, from: 9000, at: t0 + 1000);
      expect(w.miles.allM, closeTo(3000, 1e-6), reason: "the phone's two (1 km and 2 km), not the dashboard's");
      expect(w.miles.session, same(b));
      await w.flush();
      await w.settle();
      w.dispose();

      final again = open(db);
      await again.load();
      await measured(again);
      expect(again.sessions[a.id]!.metres, closeTo(1000, 1e-6));
      expect(again.sessions['D7']!.metres, closeTo(3000, 1e-6));
      expect(again.sessions[b.id]!.metres, closeTo(2000, 1e-6));
      expect(again.miles.allM, closeTo(3000, 1e-6), reason: 'the same after a start');

      // a wardrive deleted goes from ALL; everything cleared, nothing
      expect(again.stopSession(at: t0 + 1300), isNotNull);
      again.deleteWardrive(a.id);
      expect(again.miles.allM, closeTo(2000, 1e-6));
      again.clear();
      expect(again.miles.allM, 0);
      await again.settle();
      again.dispose();
    });

    test('a wardrive from before tracks: measured once its track is made from its sightings', () async {
      final db = await freshDb();
      final w = open(db);
      await w.load();
      await measured(w);
      final r = await w.startSession(at: t0);
      // 300 sightings 10 m and a second apart, no fix of the phone's own
      for (var i = 0; i < 300; i++) {
        w.ingest({'t': 'ble', 'mac': '02:00:00:00:${(i >> 8).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}', 'rssi': -70, 'lat': north(i), 'lon': lon0}, ts: t0 + i);
      }
      expect(w.stopSession(at: t0 + 400), isNotNull);
      await w.flush();
      await w.settle();
      expect(await db.db.rawQuery('SELECT 1 FROM wd_track'), isEmpty, reason: 'no track of its own');
      w.dispose();
      final again = open(db);
      await again.load();
      for (var i = 0; i < 400 && (again.sessions[r.id]?.metres ?? 0) == 0; i++) {
        await Future<void>.delayed(const Duration(milliseconds: 5));
      }
      // its track: a point every 2 s (the two sightings in each, 20 m apart, averaged)
      expect(again.sessions[r.id]!.metres, closeTo(2980, 0.01));
      again.dispose();
    });

    test('with no database the miles are kept all the same, and saved with the wardrive', () async {
      final w = open();
      expect(w.miles.ready, isTrue, reason: 'memory holds everything');
      final r = await w.startSession(at: t0);
      w.gotFixAt(const WdFix(lat0, lon0, 5), t0);
      seen(w, t0);
      drive(w, 120, from: 0, at: t0);
      expect(w.stopSession(at: t0 + 200), isNotNull);
      expect(r.metres, closeTo(1200, 1e-6));
      expect(w.miles.allM, closeTo(1200, 1e-6));
      final back = WdSession.fromJson(jsonDecode(jsonEncode(r.toJson())) as Map<String, dynamic>);
      expect(back.metres, closeTo(1200, 1e-6));
    });

    test("the MCP tool and the JSON export say each wardrive's miles, and ALL", () async {
      final db = await freshDb();
      final w = open(db);
      await w.load();
      await measured(w);
      final r = await w.startSession(at: t0);
      w.ingest({'t': 'wifi', 'mac': '02:00:00:00:00:01', 'ssid': 'net', 'ch': 6, 'sec': 'WPA2', 'rssi': -60, 'lat': lat0, 'lon': lon0}, ts: t0);
      w.gotFixAt(const WdFix(lat0, lon0, 5), t0);
      drive(w, 161, from: 0, at: t0);
      expect(w.stopSession(at: t0 + 200), isNotNull);
      await w.settle();
      final access = McpAccess()..on = true;
      access.grants['wardrive'] = true;
      final tool = appTools.firstWhere((t) => t.name == 'app_wardrive');
      final out = await tool.run(McpData(Model(), access: access, wardrive: w, probes: Probes(persist: false), board: Board()), {}) as Map;
      expect((out['sessions'] as List).single['miles'], 1.0, reason: '1610 m, to the hundredth of a mile');
      expect(out['miles_all'], 1.0);
      final dir = Directory.systemTemp.createTempSync('wdmiles');
      addTearDown(() => dir.deleteSync(recursive: true));
      PathProviderPlatform.instance = _Paths(dir);
      final j = jsonDecode(File(await w.exportWardrive(WdOut.json, session: r.id)).readAsStringSync()) as Map;
      expect((j['wardrives'] as List).single['miles'], 1.0);
      w.dispose();
    });
  });
}
