// Drone exports: flights split at gaps, every format carries the tracks it was given and
// nothing it was not.
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/drone_export.dart';
import 'package:ouispy_mesh/data/drone_log.dart';

void main() {
  final rows = <Map<String, dynamic>>[
    for (var i = 0; i < 5; i++)
      {'ts': 1000.0 + i, 'mac': '60:60:1F:14:97:AE', 'id': '1581F5BKD229H00D376F', 'maker': 'DJI Mini 4 Pro', 'lat': 40.0 + i * 1e-4, 'lon': -74.0, 'alt': 120 + i, 'hagl': 30, 'href': 0, 'plat': 40.0, 'plon': -74.001},
    // a second flight: 20 minutes later, on the ground between
    for (var i = 0; i < 3; i++) {'ts': 2300.0 + i, 'mac': '60:60:1F:14:97:AE', 'lat': 40.1, 'lon': -74.1 + i * 1e-4, 'hagl': 2},
  ];

  test('a long pause on the ground starts a new flight', () {
    expect(splitFlights(rows).map((f) => f.length), [5, 3]);
  });

  test('KML has a timed 3D track per flight, the pilot, and the name', () {
    final k = buildKml(rows, 'test');
    expect('<gx:Track>'.allMatches(k).length, 2);
    expect(k, contains('<gx:coord>-74.0 40.0 120</gx:coord>'));
    expect(k, contains('Pilot track'));
    expect(k, contains('DJI Mini 4 Pro'));
  });

  test('GPX and GeoJSON carry both flights; CSV every report', () {
    expect('<trk>'.allMatches(buildGpx(rows, 't')).length, 3); // 2 drone flights + 1 pilot track
    final g = jsonDecode(buildGeoJson(rows)) as Map;
    expect((g['features'] as List).length, 3);
    final csv = buildCsv(rows).trim().split('\n');
    expect(csv.length, 1 + rows.length);
    expect(csv.first, startsWith('time_utc,ts,mac,maker,'));
  });
}
