import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/mesh_pluto.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/views/adsb_module.dart';
import 'package:ouispy_mesh/views/air_map.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  testWidgets('Cardputer inventory, paired aircraft reports and unplug', (
    t,
  ) async {
    final m = Model();
    final watcher = PlutoPresence();
    final feed = AirFeed.I;
    feed.show = true;
    watcher.start();
    addTearDown(() {
      watcher.dispose();
      MeshPluto.clear();
      feed.show = false;
    });
    var received = 0.0;
    void report(int seq, int status, [String? air]) => m.ingestSense({
      'node': 'abcd12',
      'kind': 'cardputer',
      'seq': seq,
      'pluto': status,
      'usb': 1,
      if (air != null) 'air': air,
    }, ++received);
    report(1, 2);
    expect(TrafficAccess.air && TrafficAccess.sea, isTrue);
    report(2, 2, 'invalid');
    expect(feed.connected, isFalse);
    report(3, 2, '8d40621d58c386435cc412692ad68d40621d58c382d690c8ac2863a7');
    expect(feed.traffic.contacts['40621D']!.altitude, 38000);
    expect(feed.traffic.contacts['40621D']!.latitude, closeTo(52.25, .02));
    report(2, 0);
    expect(TrafficAccess.air, isTrue);
    report(4, 0);
    expect(TrafficAccess.air || TrafficAccess.sea || feed.connected, isFalse);
    await t.pump(const Duration(milliseconds: 200));
    m.dispose();
  });
  test('internet access is independent for each filter', () {
    for (final src in [TrafficSource.air, TrafficSource.sea]) {
      src.enabled = true;
      expect(TrafficAccess.air, !src.feed.marine);
      expect(TrafficAccess.sea, src.feed.marine);
      src.enabled = false;
    }
  });
}
