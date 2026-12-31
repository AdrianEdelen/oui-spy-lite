// A drone's make and model: looked up for every report (not only with the Drones tab up),
// and shown as its name once known.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/model.dart';

void main() {
  test('every drone report reaches the lookup hook, the lookup\'s own merge does not', () {
    final m = Model();
    final seen = <String>[];
    m.onDrone = (d) => seen.add(d.mac);
    m.ingestDrone({'mac': '60:60:1F:14:97:AE', 'id': '1581F5BKD229H00D376F', 'idt': 1, 'last': 1.0});
    m.ingestDrone({'mac': '60:60:1F:14:97:AE', 'lat': 40.0, 'lon': -74.0, 'last': 2.0});
    m.ingestDrone({
      'mac': '60:60:1F:14:97:AE',
      'faa': {
        'data': {'items': <Object>[]},
      },
    });
    expect(seen, ['60:60:1F:14:97:AE', '60:60:1F:14:97:AE']);
  });

  test('a drone is named by its make and model once the FAA record is in, before its serial', () {
    final m = Model();
    m.ingestDrone({'mac': '60:60:1F:14:97:AE', 'id': '1581F5BKD229H00D376F', 'idt': 1, 'last': 1.0});
    expect(m.drones['60:60:1F:14:97:AE']!.label, '1581F5BKD229H00D376F');
    m.ingestDrone({
      'mac': '60:60:1F:14:97:AE',
      'faa': {
        'data': {
          'items': [
            {'makeName': 'DJI', 'modelName': 'Mini 4 Pro'},
          ],
        },
      },
    });
    expect(m.drones['60:60:1F:14:97:AE']!.label, 'DJI Mini 4 Pro');
    m.ingestDrone({'mac': '60:60:1F:14:97:AE', 'alias': 'Neighbor', 'meta': true});
    expect(m.drones['60:60:1F:14:97:AE']!.label, 'Neighbor');
  });
}
