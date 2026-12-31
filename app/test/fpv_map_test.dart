import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/recon_ctl.dart' show ReconCmd;
import 'package:ouispy_mesh/data/rid_lookup.dart' show faaIndexable;
import 'package:ouispy_mesh/views/map_view.dart' show fpvRidMatch;

void main() {
  test('an FPV find heard while a Remote ID drone is up is matched to it', () {
    final d = FpvDet(ts: 1000, mhz: 5800, channel: 0, level: 0.5);
    final up = Drone({'mac': 'AA', 'first': 900.0, 'last': 1010.0});
    final gone = Drone({'mac': 'BB', 'first': 100.0, 'last': 200.0});
    expect(fpvRidMatch(d, [gone, up])?.raw['mac'], 'AA');
    expect(fpvRidMatch(d, [gone]), isNull);
  });

  test('a find and its pin come back as saved', () {
    final d = FpvDet(ts: 1000, mhz: 5800, channel: 3, level: 0.4, node: 'n1')
      ..lat = 35.1
      ..lon = -82.2;
    final b = FpvDet.fromJson(d.toJson())!;
    expect((b.ts, b.mhz, b.channel, b.level, b.node, b.lat, b.lon), (1000.0, 5800, 3, 0.4, 'n1', 35.1, -82.2));
    expect(FpvDet.fromJson(FpvDet(ts: 1, mhz: 0, channel: 0, level: 0).toJson())!.placed, isFalse);
  });

  test('a Sky Spy drone (no ID type) with a serial-shaped ID is looked up at the FAA', () {
    expect(faaIndexable(Drone({'mac': 'A', 'id': '1581F5FJC24B70000000'})), isTrue);
    expect(faaIndexable(Drone({'mac': 'A', 'id': '1581F5FJC24B70000000', 'idt': 3})), isFalse);
    expect(faaIndexable(Drone({'mac': 'A', 'id': 'FA3XYZ12', 'idt': 2})), isTrue);
    expect(faaIndexable(Drone({'mac': 'A', 'id': 'not a serial'})), isFalse);
  });

  test('an FAA answer goes to the Recon as one faaput line', () {
    expect(ReconCmd.faaPut('1581f5fjc24b7', true, make: 'DJI', model: 'M3T|x', status: 'accepted'), 'faaput 1581F5FJC24B7 found DJI|M3T x|accepted');
    expect(ReconCmd.faaPut('1581F5FJC24B7', false), 'faaput 1581F5FJC24B7 missing ||');
    expect(ReconCmd.wifiOnSet(false), 'wifion 0');
  });
}
