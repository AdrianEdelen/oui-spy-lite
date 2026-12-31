import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/store.dart';

Map<String, dynamic> _det(int id, String node, String mac, double ts) =>
    {'id': id, 'ts': ts, 'node': node, 'mac': mac, 'type': 'OUI', 'dom': 'ble', 'descr': 'x', 'source': 'usb'};

void main() {
  test('store: clearing one node keeps the others and fixes counts and devices', () {
    final s = MeshStore.I;
    s.dets
      ..clear()
      ..addAll([_det(1, 'AAAAAA', 'M1', 7200), _det(2, 'BBBBBB', 'M1', 7200), _det(3, 'AAAAAA', 'M2', 7200)]);
    s.devices
      ..clear()
      ..addAll({
        'M1': {'nodes': {'AAAAAA': 1, 'BBBBBB': 1}},
        'M2': {'nodes': {'AAAAAA': 1}},
      });
    s.hours = {'2': 3};
    s.total = 3;
    expect(s.clearDets(node: 'AAAAAA'), 2);
    expect(s.dets.map((d) => d['id']), [2]);
    expect(s.devices.keys, ['M1']);
    expect((s.devices['M1']!['nodes'] as Map).keys, ['BBBBBB']);
    expect(s.hours['2'], 1);
    expect(s.total, 1);
    expect(s.clearDets(), 1);
    expect(s.dets, isEmpty);
    expect(s.devices, isEmpty);
    expect(s.total, 0);
  });

  test('model: a cleared node takes its alerts and map-only devices with it', () {
    final m = Model();
    m.ingestDet(_det(1, 'AAAAAA', 'M1', 100));
    m.ingestDet(_det(2, 'BBBBBB', 'M2', 101));
    m.ingestDet(_det(3, 'AAAAAA', 'M2', 102));
    expect(m.targets.length, 2);
    m.ingestCleared({'node': 'AAAAAA', 'mac': ''});
    expect(m.dets.map((d) => d.node).toSet(), {'BBBBBB'});
    expect(m.alerts.every((a) => a.det.node != 'AAAAAA'), isTrue);
    expect(m.targets.keys, ['M2']);
    m.clearMapTargets();
    expect(m.targets, isEmpty);
    expect(m.dets, isNotEmpty);
    m.ingestCleared({'node': '', 'mac': ''});
    expect(m.dets, isEmpty);
    expect(m.alerts, isEmpty);
  });
}
