import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/geofence.dart';
import 'package:ouispy_mesh/data/model.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('inside an area: ray casting', () {
    const sq = [
      [35.0, -82.0],
      [35.0, -81.9],
      [35.1, -81.9],
      [35.1, -82.0],
    ];
    expect(insideArea(35.05, -81.95, sq), true);
    expect(insideArea(35.2, -81.95, sq), false);
  });

  test('a drone entering a fenced area alerts once; leaving alerts only when asked', () async {
    final m = Model();
    final g = Geofence.I..persist = false;
    await g.start(m);
    m.ingestMarks({
      'marks': [
        {
          'id': 'pyard',
          'kind': 'area',
          'name': 'Yard',
          'pts': [
            [35.0, -82.0],
            [35.0, -81.9],
            [35.1, -81.9],
            [35.1, -82.0],
          ],
        },
      ],
    });
    final events = <MeshEvent>[];
    final sub = m.meshEvents.listen(events.add);
    g.setRule('pyard', FenceRule(on: true, exit: true));
    void drone(double lat) => m.ingestDrone({'mac': '60:60:1F:00:00:01', 'id': 'SN1', 'lat': lat, 'lon': -81.95, 'last': m.now, 'ts': m.now}, notify: false);
    drone(35.5); // outside
    expect(g.check(), isEmpty); // the starting point
    drone(35.05);
    final c = g.check();
    expect(c.single.entered, true);
    expect(c.single.area, 'Yard');
    expect(g.check(), isEmpty); // still inside: no repeat
    drone(35.5);
    expect(g.check().single.entered, false);
    await Future<void>.delayed(Duration.zero);
    expect(events.where((e) => e.kind == MeshEventKind.geofence).length, 2);
    await sub.cancel();
  });

  test('a drone that only goes quiet does not leave, and is not re-entered when heard again', () async {
    final m = Model();
    final g = Geofence.I..persist = false;
    await g.start(m);
    m.ingestMarks({
      'marks': [
        {
          'id': 'pquiet',
          'kind': 'area',
          'name': 'Field',
          'pts': [
            [35.0, -82.0],
            [35.0, -81.9],
            [35.1, -81.9],
            [35.1, -82.0],
          ],
        },
      ],
    });
    g.setRule('pquiet', FenceRule(on: true, exit: true));
    void drone(double lat, {double age = 0}) =>
        m.ingestDrone({'mac': '60:60:1F:00:00:02', 'id': 'SN2', 'lat': lat, 'lon': -81.95, 'last': m.now - age, 'ts': m.now - age}, notify: false);
    drone(35.05);
    expect(g.check(), isEmpty); // starting point: inside
    drone(35.05, age: droneLiveS + 30); // unheard for a while
    expect(g.check(), isEmpty, reason: 'gone quiet is not "left"');
    drone(35.05);
    expect(g.check(), isEmpty, reason: 'heard again where it was: not "entered"');
    drone(35.5, age: droneLiveS + 30); // a stale position outside is not a fresh exit
    expect(g.check(), isEmpty);
    drone(35.5);
    expect(g.check().single.entered, false);
    g.forget('pquiet');
  });
}
