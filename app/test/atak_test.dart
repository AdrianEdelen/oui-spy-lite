import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/atak.dart';

void main() {
  test('plain CoT: a node, a drone with its pilot, a fix', () {
    final now = 1762300000.0;
    final nodes = cotEvents('nodes', [
      {'uid': 'ouispy-node-AD5484', 'id': 'AD5484', 'name': 'Home <roof>', 'role': 'home', 'kind': 'detector', 'fw': '', 'lat': 38.1, 'lon': -77.2, 'online': true, 'gps': false},
    ], now: now);
    expect(nodes, hasLength(1));
    expect(nodes.first, contains('uid="ouispy-node-AD5484" type="a-f-G-E-S" how="h-e"'));
    expect(nodes.first, contains('callsign="OUI Home &lt;roof&gt;"'));
    expect(nodes.first, contains('stale="2025-11-04T23:51:40.000Z"'));

    final drones = cotEvents('drones', [
      {
        'uid': 'ouispy-drone-AA:BB',
        'label': 'DJI Mini',
        'serial': '1581F',
        'lat': 38.2,
        'lon': -77.3,
        'alt': 120.0,
        'hdg': 90.0,
        'spd': 5.5,
        'node': 'Home',
        'pilot': {'uid': 'ouispy-pilot-AA:BB', 'lat': 38.21, 'lon': -77.31, 'dist': 300},
      },
    ], now: now);
    expect(drones, hasLength(2));
    expect(drones[0], contains('type="a-u-A-M-H-Q"'));
    expect(drones[0], contains('<track course="90.0" speed="5.5"/>'));
    expect(drones[1], contains('callsign="PILOT DJI Mini"'));
    // speed but no heading: no track (course 0 would point it north)
    final noHdg = cotEvents('drones', [
      {'uid': 'ouispy-drone-CC', 'label': 'X', 'serial': 'S', 'lat': 38.2, 'lon': -77.3, 'spd': 4.0},
    ], now: now);
    expect(noHdg.single, isNot(contains('<track')));
    expect(drones[1], contains('<link uid="ouispy-drone-AA:BB" type="a-u-A-M-H-Q" relation="p-p"/>'));

    final fixes = cotEvents('fixes', [
      {'uid': 'ouispy-tri-11:22', 'mac': '11:22', 'label': 'Axon body cam', 'vendor': 'Axon', 'dom': 'ble', 'rssi': -70, 'node': 'Home', 'lat': 38.0, 'lon': -77.0, 'ce': 25},
    ], now: now);
    expect(fixes.single, contains('ce="25.0"'));
    expect(fixes.single, contains('Axon  BLE  -70 dBm'));

    // no position, no marker
    expect(cotEvents('fpv', [{'uid': 'ouispy-fpv-R1', 'ch': 'R1', 'mhz': 5658}], now: now), isEmpty);
  });
}
