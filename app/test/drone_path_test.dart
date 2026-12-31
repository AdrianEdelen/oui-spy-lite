// A drone's path as the maps draw it, from the board's lines (local_mesh.dart _rid): every fix
// as it comes and the whole flight, a late fix from another node (or the same one again) moving
// nothing, Sky-Spy's own JSON lines left to the RID lines while those come, and each new fix
// kept for the drone's flights. After an app restart the flight goes on from the fixes kept on
// the phone, a stretch flown unseen is marked and dotted (a drone holding still is not), and
// each drone is drone-mesh-mapper's colour for its MAC.
import 'package:flutter/material.dart' show Color;
import 'package:flutter_map/flutter_map.dart' show Polyline;
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/views/map_view.dart' show macHue, trackLines;

import 'local_mesh_test.dart' show FakeLink;

const mac = '60:60:1F:7A:22:01';
const lat0 = 35.5950581, lon0 = -82.5514869;

String rid(String node, double lat, {double? fts, int rssi = -70, double lon = lon0}) =>
    'RID {"mac":"60:60:1f:7a:22:01","node":"$node","rssi":$rssi,"src":"ble","id":"1581F5FKD229400D","idt":1,"uat":2,'
    '"lat":${lat.toStringAsFixed(7)},"lon":${lon.toStringAsFixed(7)},"alt":640,"altb":638,"hagl":60,"spd":10.00,"vspd":0.00,'
    '"hdg":0.0,"st":2,"plat":35.5940000,"plon":-82.5520000,"palt":0,"ploc":1${fts == null ? '' : ',"href":1,"fts":${fts.toStringAsFixed(1)}'}}';

String skySpy(double lat) =>
    '{"mac":"60:60:1f:7a:22:01","rssi":-72,"drone_lat":${lat.toStringAsFixed(6)},"drone_long":${lon0.toStringAsFixed(6)},'
    '"drone_altitude":640,"pilot_lat":35.594000,"pilot_long":-82.552000,"basic_id":"1581F5FKD229400D"}';

double latOf(int i) => lat0 + i * 0.00002; // ~2.2 m a step north

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  late Model m;
  late FakeLink link;
  late LocalMesh mesh;
  late MeshStore store;
  var t = 1800000000.0;

  Future<void> feed(String l, {double after = 0}) async {
    t += after;
    link.feed(l);
    await Future<void>.delayed(Duration.zero);
  }

  List<List<double>> track() => m.drones[mac]!.track;

  setUp(() async {
    m = Model();
    link = FakeLink();
    store = MeshStore.test(null, false);
    mesh = LocalMesh(m, link, store: store);
    await mesh.start();
    t = 1800000000.0;
    localMeshNow = () => t;
  });
  tearDown(() async {
    localMeshNow = null;
    await mesh.stop();
  });

  test('every fix is a point, and the whole flight stays on the track', () async {
    // 25 minutes of a drone sending its position once a second: 1500 points (600 were kept)
    for (var i = 0; i < 1500; i++) {
      await feed(rid('712B3C', latOf(i), fts: ((100 + i) % 3600).toDouble()), after: 1);
    }
    final tr = track();
    expect(tr.length, 1500);
    expect(tr.first[0], closeTo(latOf(0), 1e-9));
    expect(tr.last[0], closeTo(latOf(1499), 1e-9));
    expect(m.drones[mac]!.lat, closeTo(latOf(1499), 1e-9));
    // a pause longer than a flight's gap (5 minutes): the next flight is a track of its own
    await feed(rid('712B3C', latOf(2000), fts: 900), after: 301);
    expect(track().length, 1);
  });

  test('a late fix from another node, or the same one again, moves nothing', () async {
    // node A (the louder, nearer one) reports each fix first; node B the same fixes a little later
    await feed(rid('712B3C', latOf(0), fts: 100.0, rssi: -60));
    await feed(rid('712B3C', latOf(1), fts: 101.0, rssi: -60), after: 1);
    await feed(rid('8D04A8', latOf(0), fts: 100.0, rssi: -80), after: 0.2); // the same fix as the first
    await feed(rid('8D04A8', latOf(1) - 0.000001, fts: 100.6, rssi: -80), after: 0.1); // an older fix, heard only by B
    await feed(rid('712B3C', latOf(2), fts: 102.0, rssi: -60), after: 0.7);
    expect(track().map((p) => p[0]).toList(), [for (var i = 0; i < 3; i++) closeTo(latOf(i), 1e-9)]);
    final d = m.drones[mac]!;
    expect(d.lat, closeTo(latOf(2), 1e-9));
    expect(d.reports, 5); // every report counted: B heard it all the same
  });

  test('without fix times, the same place as one of the last points is the same fix', () async {
    await feed(rid('712B3C', latOf(0)));
    await feed(rid('8D04A8', latOf(0)), after: 0.1);
    await feed(rid('712B3C', latOf(1)), after: 0.9);
    await feed(rid('8D04A8', latOf(0)), after: 0.1); // B's report of the first fix, after the second
    await feed(rid('712B3C', latOf(2)), after: 0.9);
    expect(track().map((p) => p[0]).toList(), [for (var i = 0; i < 3; i++) closeTo(latOf(i), 1e-9)]);
    expect(m.drones[mac]!.lat, closeTo(latOf(2), 1e-9));
  });

  test('a drone whose clock never runs is drawn as its reports come', () async {
    for (var i = 0; i < 5; i++) {
      await feed(rid('712B3C', latOf(i), fts: 0), after: 1);
    }
    expect(track().length, 5);
  });

  test('Sky-Spy\'s own JSON lines are left to the RID lines while those come', () async {
    await feed(rid('5D1E00', latOf(0), fts: 10));
    // the Recon's Sky Spy mode (or its C5 on USB) printing the same drone: ignored
    await feed(skySpy(latOf(1)), after: 0.1);
    await feed(skySpy(latOf(2)), after: 0.1);
    expect(track().length, 1);
    expect(m.drones[mac]!.lat, closeTo(latOf(0), 1e-9));
    await feed(rid('5D1E00', latOf(3), fts: 11), after: 0.8);
    expect(track().length, 2);
    // no RID line for half a minute (a bare Sky-Spy board on USB): its lines draw it
    await feed(skySpy(latOf(4)), after: 31);
    expect(track().length, 3);
    expect(m.drones[mac]!.lat, closeTo(latOf(4), 1e-6));
  });

  test('each new fix is kept for the drone\'s flights', () async {
    // a drone sending once a second, then one sending every 400 ms, then hovering
    for (var i = 0; i < 20; i++) {
      await feed(rid('712B3C', latOf(i), fts: 100.0 + i), after: 1);
    }
    for (var i = 0; i < 20; i++) {
      await feed(rid('712B3C', latOf(100 + i), fts: 120.0 + i * 0.4), after: 0.4);
    }
    for (var i = 0; i < 20; i++) {
      await feed(rid('712B3C', latOf(119), fts: 128.0 + i * 0.4), after: 0.4);
    }
    final kept = store.droneReports[mac]!;
    int step(Map<String, dynamic> r) => (((r['lat'] as num) - lat0) / 0.00002).round();
    expect(kept.where((r) => step(r) < 20).length, 20); // every fix of the first
    expect(kept.where((r) => step(r) >= 100 && step(r) < 119).length, 9); // one in 0.8 s of the second's 400 ms reports
    expect(kept.where((r) => step(r) == 119).length, 5); // its last fix, then hovering there 8 s: one in 2 s
    final fl = await mesh.flights(mac);
    expect(fl, hasLength(1));
    expect(fl.first.track.length, kept.where((r) => r['lat'] != null).length);
  });

  List<bool> unseen() => [for (final p in m.drones[mac]!.raw['track'] as List) (p as List).length > 5 && p[5] == 1];

  test('heard again after the app restarts, a drone goes on from its flight so far', () async {
    // the reports the phone kept before the restart: two minutes of a flight, a fix a second,
    // 15 s unheard in the middle of it
    final rows = <Map<String, dynamic>>[];
    var ts = t - 140;
    for (var i = 0; i < 60; i++, ts += 1) {
      rows.add({'ts': ts, 'node': '712B3C', 'lat': latOf(i), 'lon': lon0, 'alt': 640.0, 'hagl': 60.0, 'plat': 35.594, 'plon': -82.552});
    }
    ts += 14;
    for (var i = 60; i < 120; i++, ts += 1) {
      rows.add({'ts': ts, 'node': '712B3C', 'lat': latOf(i), 'lon': lon0, 'alt': 640.0, 'hagl': 60.0});
    }
    store.droneReports[mac] = rows;
    await feed(rid('712B3C', latOf(120), fts: 500), after: 1);
    final tr = track();
    expect(tr.length, 121); // the flight so far and the new fix (it started again at 1)
    expect(tr.first[0], closeTo(latOf(0), 1e-9));
    expect(tr.last[0], closeTo(latOf(120), 1e-9));
    expect([for (var i = 0; i < tr.length; i++) if (unseen()[i]) i], [60]); // after the 15 s
    expect(m.drones[mac]!.ptrack, hasLength(1));
  });

  test('a restart past a flight\'s gap: the next flight starts afresh', () async {
    store.droneReports[mac] = [for (var i = 0; i < 30; i++) {'ts': t - 400 + i, 'lat': latOf(i), 'lon': lon0}];
    await feed(rid('712B3C', latOf(50), fts: 500), after: 1);
    expect(track(), hasLength(1));
  });

  test('a stretch flown with no fix for 10 s is marked; a drone holding still is not', () async {
    for (var i = 0; i < 5; i++) {
      await feed(rid('712B3C', latOf(i), fts: 100.0 + i), after: 1);
    }
    await feed(rid('712B3C', latOf(20), fts: 115), after: 10); // 10 s unheard, flown on
    await feed(rid('712B3C', latOf(21), fts: 116), after: 1);
    // no fix times: the same place again and again (holding still) for 20 s, then on
    for (var i = 0; i < 20; i++) {
      await feed(rid('712B3C', latOf(21)), after: 1);
    }
    await feed(rid('712B3C', latOf(22)), after: 1);
    expect(unseen(), [false, false, false, false, false, true, false, false]);
  });

  test('holding still past a flight\'s gap, heard all along, is still the same flight', () async {
    await feed(rid('712B3C', latOf(0)), after: 1);
    await feed(rid('712B3C', latOf(1)), after: 1);
    for (var i = 0; i < 400; i++) {
      await feed(rid('712B3C', latOf(1)), after: 1);
    }
    await feed(rid('712B3C', latOf(2)), after: 1);
    expect(track(), hasLength(3));
    expect(unseen(), [false, false, false]);
  });

  test('each drone is drone-mesh-mapper\'s colour for its MAC', () {
    // mesh-mapper.py's colorFromMac, run in node on these MACs
    const want = {
      'aa:bb:cc:dd:ee:ff': 322,
      '60:60:1f:12:34:56': 210,
      'e4:7a:2c:00:11:22': 60,
      '00:00:00:00:00:00': 38,
      'ff:ff:ff:ff:ff:ff': 290,
      '12:34:56:78:9a:bc': 213,
      'f2:af:c1:0b:3e:7d': 90,
    };
    want.forEach((mac, h) {
      expect(macHue(mac), h, reason: mac);
      expect(macHue(mac.toUpperCase()), h, reason: '$mac in capitals');
    });
  });

  test('a track is solid where the drone was seen, dotted across a stretch flown unseen', () {
    const c = Color(0xFF00FF88);
    final l = trackLines([
      [1.0, 35.0, -82.0, 0.0, 0.0],
      [2.0, 35.0001, -82.0, 0.0, 0.0],
      [20.0, 35.001, -82.0, 0.0, 0.0, 1.0],
      [21.0, 35.0011, -82.0, 0.0, 0.0],
      [22.0, 35.0012, -82.0, 0.0, 0.0],
    ], c, border: true);
    expect([for (final Polyline p in l) p.points.length], [2, 2, 3]);
    expect([for (final Polyline p in l) p.strokeWidth], [3, closeTo(2.1, 1e-9), 3]);
    expect(l[1].points.first.latitude, 35.0001);
    expect(l[1].points.last.latitude, 35.001);
    // points with no times ([lat, lon], a dashboard's): one line
    expect(trackLines([[35.0, -82.0], [35.1, -82.0], [35.2, -82.0]], c).single.points, hasLength(3));
    expect(trackLines([[35.0, -82.0]], c), isEmpty);
  });
}
