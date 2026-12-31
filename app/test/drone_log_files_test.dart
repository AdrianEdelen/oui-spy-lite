// A drone's log (MeshStore.droneReports) is a file of its own beside mesh.json (store.dart
// _writeReports): a save adds to it the reports that came since the last one, writes it anew
// only when the log changed other than at its end (thinned, a report from before now put in
// among the others), removes it with its drone; mesh.json's logs from an app from before move
// into files. Made-up places near 40.0, -74.0 only.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  final d = Directory.systemTemp.createTempSync('dronelogs');
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
}

const a = '60:60:1F:7A:44:01', b = '60:60:1F:7A:44:02';
const h = 1800000000.0;

/// Fixes [from] to [from] + [n] of a drone heard ten times a second (fix i at h + i / 10), on a
/// made-up circle, its pilot standing still.
void fly(MeshStore s, String mac, int from, int n) {
  for (var i = from; i < from + n; i++) {
    final t = h + i / 10;
    s.addDroneReport(mac, t, {
      'lat': 40.0 + 0.02 * math.sin(i / 2000),
      'lon': -74.0 + 0.02 * math.cos(i / 2000),
      'alt': 120.0,
      'hagl': 40.0,
      'spd': 11.0,
      'plat': 40.001,
      'plon': -74.001,
    }, ft: t - 0.05);
  }
}

File _logOf(_Paths p, String mac) => File('${p.d.path}/drone_reports/${mac.replaceAll(':', '%3A')}.jsonl');

List<Map<String, dynamic>> linesOf(File f) => [
  for (final s in f.readAsLinesSync())
    if (s.isNotEmpty) jsonDecode(s) as Map<String, dynamic>,
];

Map<String, dynamic> _meshJson(_Paths p) => jsonDecode(File('${p.d.path}/mesh.json').readAsStringSync()) as Map<String, dynamic>;

/// The app's store on [p]'s folder, as a start reads it.
Future<MeshStore> _opened(_Paths p) async {
  PathProviderPlatform.instance = p;
  final s = MeshStore.test();
  await s.load();
  return s;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test("a save adds to a drone's file what came since the last one; the next start reads it back as it was", () async {
    final p = _Paths();
    final s = await _opened(p);
    fly(s, a, 0, 300);
    await s.flush();
    final f = _logOf(p, a), first = f.readAsStringSync();
    expect(s.droneReports[a]!.length, greaterThan(50));
    expect(linesOf(f), s.droneReports[a]);
    expect(_meshJson(p).containsKey('droneReports'), isFalse);
    fly(s, a, 300, 100);
    await s.flush();
    final then = f.readAsStringSync();
    expect(then.length, greaterThan(first.length));
    expect(then.startsWith(first), isTrue, reason: 'added to, not written anew');
    expect(linesOf(f), s.droneReports[a]);
    await s.flush(); // nothing new: the file as it was
    expect(f.readAsStringSync(), then);
    final again = await _opened(p);
    expect(again.droneReports[a], s.droneReports[a]);
  });

  test('a log thinned, or given a report from before now in among the others: its file written anew, as the log is', () async {
    final p = _Paths();
    final s = await _opened(p);
    fly(s, a, 0, 29000); // 48 minutes: 5800 reports
    await s.flush();
    final f = _logOf(p, a), before = f.readAsStringSync();
    expect(linesOf(f), s.droneReports[a]);
    fly(s, a, 29000, 2000); // past the most a log keeps: thinned
    expect(s.droneReports[a]!.length, lessThan(MeshStore.keepReports));
    await s.flush();
    expect(f.readAsStringSync().startsWith(before), isFalse);
    expect(linesOf(f), s.droneReports[a]);
    // a Recon's catch-up: a report from before now, in a gap the thinning left among the older ones
    final l = s.droneReports[a]!;
    var k = 1;
    while ((l[k]['ts'] as num) - (l[k - 1]['ts'] as num) < 1.0) {
      k++;
    }
    final at = (((l[k]['ts'] as num) + (l[k - 1]['ts'] as num)) / 2).toDouble();
    expect(s.importDroneReport(a, at, {'lat': 40.01, 'lon': -74.01}), isTrue);
    await s.flush();
    expect(linesOf(f), s.droneReports[a]);
    expect([for (final r in linesOf(f)) r['ts']], contains(at));
    // and added to again from there
    final now = f.readAsStringSync();
    fly(s, a, 31000, 50);
    await s.flush();
    expect(f.readAsStringSync().startsWith(now), isTrue);
    expect(linesOf(f), s.droneReports[a]);
    final again = await _opened(p);
    expect(again.droneReports[a], s.droneReports[a]);
  });

  test("a forgotten drone's file goes with it; heard again, it starts a new one", () async {
    final p = _Paths();
    final s = await _opened(p);
    fly(s, a, 0, 100);
    fly(s, b, 0, 100);
    await s.flush();
    expect((_logOf(p, a).existsSync(), _logOf(p, b).existsSync()), (true, true));
    s.forgetDrone(a);
    await s.flush();
    expect((_logOf(p, a).existsSync(), _logOf(p, b).existsSync()), (false, true));
    fly(s, a, 5000, 50);
    await s.flush();
    expect(linesOf(_logOf(p, a)), s.droneReports[a]);
    expect(s.droneReports[a]!.first['ts'], h + 500);
    final again = await _opened(p);
    expect(again.droneReports.keys.toSet(), {a, b});
    expect(again.droneReports[a], s.droneReports[a]);
    expect(again.droneReports[b], s.droneReports[b]);
  });

  test('Clear all data: every log file goes, one this start could not read as well, and none comes back', () async {
    final p = _Paths();
    final s = await _opened(p);
    fly(s, a, 0, 100);
    fly(s, b, 0, 100);
    await s.flush();
    // a file this start cannot make out (not a name a save gives): left out when the logs are read
    final odd = File('${p.d.path}/drone_reports/%ZZ.jsonl')..writeAsStringSync('${jsonEncode({'ts': h, 'lat': 40.0, 'lon': -74.0})}\n');
    final c = await _opened(p);
    expect(c.droneReports.keys.toSet(), {a, b});
    c.droneLast.clear();
    c.droneReports.clear();
    await c.flush();
    expect((_logOf(p, a).existsSync(), _logOf(p, b).existsSync(), odd.existsSync()), (false, false, true), reason: 'a save removes the files it knows');
    await c.dropDroneLogs();
    expect(Directory('${p.d.path}/drone_reports').existsSync(), isFalse);
    // heard again after: a new log, in a new file
    fly(c, a, 9000, 30);
    await c.dropDroneLogs(); // a log came in: nothing goes
    await c.flush();
    expect(linesOf(_logOf(p, a)), c.droneReports[a]);
    final again = await _opened(p);
    expect(again.droneReports.keys.toSet(), {a});
  });

  test('mesh.json from an app from before: its logs move into files, and it is written without them', () async {
    final p = _Paths();
    final rows = [
      for (var i = 0; i < 5; i++) {'ts': h + i, 'lat': 40.0 + i / 1000, 'lon': -74.0},
    ];
    // a DroneScout bridge an app from before kept as a drone (odid.dart dsBridge), a file of its own
    const ping = '60:60:1F:7A:44:09';
    Directory('${p.d.path}/drone_reports').createSync();
    _logOf(p, ping).writeAsStringSync('${jsonEncode({'ts': h})}\n');
    File('${p.d.path}/mesh.json').writeAsStringSync(
      jsonEncode({
        'v': 1,
        'droneLast': {
          a: {'id': 'ZZZZA0000000042', 'first': h, 'last': h + 4, 'reports': 5},
          ping: {'id': 'DroneScout Bridge', 'first': h, 'last': h, 'reports': 1},
        },
        'droneReports': {
          a: rows,
          ping: [
            {'ts': h},
          ],
        },
      }),
    );
    final s = await _opened(p);
    expect(s.droneReports.keys, [a]);
    expect(s.droneReports[a], rows);
    await s.flush();
    expect(_meshJson(p).containsKey('droneReports'), isFalse);
    expect(linesOf(_logOf(p, a)), rows);
    expect(_logOf(p, ping).existsSync(), isFalse);
    final again = await _opened(p);
    expect(again.droneReports.keys, [a]);
    expect(again.droneReports[a], rows);
  });

  test('a log in both (an app from before ran meanwhile): joined by time, each report once', () async {
    final p = _Paths();
    Map<String, dynamic> r(double t) => {'ts': h + t, 'lat': 40.0 + t / 1000, 'lon': -74.0};
    Directory('${p.d.path}/drone_reports').createSync();
    _logOf(p, a).writeAsStringSync([for (final t in const [0.0, 1.0, 2.0]) '${jsonEncode(r(t))}\n'].join());
    File('${p.d.path}/mesh.json').writeAsStringSync(
      jsonEncode({
        'v': 1,
        'droneReports': {
          a: [r(2), r(3), r(4)],
        },
      }),
    );
    final s = await _opened(p);
    expect([for (final x in s.droneReports[a]!) x['ts']], [h, h + 1, h + 2, h + 3, h + 4]);
    await s.flush();
    expect(linesOf(_logOf(p, a)), s.droneReports[a]);
    expect(_meshJson(p).containsKey('droneReports'), isFalse);
  });

  test('a file cut short mid-line: the reports before the cut; the next save writes it whole; a half-written copy goes', () async {
    final p = _Paths();
    final r1 = {'ts': h, 'lat': 40.0, 'lon': -74.0}, r2 = {'ts': h + 1, 'lat': 40.001, 'lon': -74.0};
    Directory('${p.d.path}/drone_reports').createSync();
    _logOf(p, a).writeAsStringSync('${jsonEncode(r1)}\n${jsonEncode(r2)}\n{"ts": 18000');
    // and the one a save was writing anew when the app stopped: gone, the file it was to replace read
    final tmp = File('${_logOf(p, a).path}.tmp')..writeAsStringSync('{"ts": 1');
    final s = await _opened(p);
    expect(s.droneReports[a], [r1, r2]);
    expect(tmp.existsSync(), isFalse);
    await s.flush();
    expect(_logOf(p, a).readAsStringSync(), '${jsonEncode(r1)}\n${jsonEncode(r2)}\n');
  });

  test('two hours of a drone heard ten times a second, saved every 5 s: what the saves write', () async {
    final p = _Paths();
    final s = await _opened(p);
    final f = _logOf(p, a);
    var wrote = 0, size = 0, whole = 0, rewrites = 0, saves = 0, meshMax = 0;
    for (var i = 0; i < 72000; i += 50) {
      fly(s, a, i, 50);
      await s.flush();
      saves++;
      final n = f.lengthSync();
      if (n >= size) {
        wrote += n - size;
      } else {
        wrote += n;
        rewrites++;
      }
      size = n;
      whole += n; // mesh.json held the whole log, and each save wrote it all
      meshMax = math.max(meshMax, File('${p.d.path}/mesh.json').lengthSync());
    }
    final rows = s.droneReports[a]!.length;
    // ignore: avoid_print
    print(
      'saves $saves; log $rows reports, ${(size / 1e6).toStringAsFixed(2)} MB (${(size / rows).round()} B each); '
      'written: ${(wrote / 2e6).toStringAsFixed(1)} MB an hour ($rewrites written anew in 2 h); '
      'the whole log at every save: ${(whole / 2e6).toStringAsFixed(0)} MB an hour; mesh.json at most $meshMax B',
    );
    expect(linesOf(f), s.droneReports[a]);
    expect(wrote, lessThan(whole ~/ 50));
    expect(wrote / 2, lessThan(10e6)); // under 10 MB an hour
    expect(meshMax, lessThan(4000));
  });
}
