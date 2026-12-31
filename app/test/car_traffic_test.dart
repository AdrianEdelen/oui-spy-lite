import 'dart:async';
import 'package:ouispy_mesh/data/mesh_pluto.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/views/adsb_module.dart';
import 'package:ouispy_mesh/views/air_map.dart';
import 'car_harness.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  carTest('Traffic keys open their modules without changing either layer', (
    r,
  ) async {
    final t = r.t;
    expect(r.key('car-map-ais'), findsNothing);
    expect(r.key('car-map-adsb'), findsNothing);
    MeshPluto.report('ABC123', 2);
    await r.settle();
    final refresh = Timer.periodic(const Duration(seconds: 2), (_) => MeshPluto.report('ABC123', 2));
    addTearDown(() { refresh.cancel(); MeshPluto.clear(); });
    for (final marine in [false, true]) {
      final name = marine ? 'ais' : 'adsb';
      final f = marine ? AirFeed.sea : AirFeed.I;
      final prior = f.show;
      await t.longPress(r.key('car-map-$name').hitTestable());
      await r.settle(10);
      expect(t.widget<AdsbModule>(find.byType(AdsbModule)).marine, marine);
      expect(f.show, prior);
      await r.look('$name-traffic');
      for (final word in ['LIVE MAP', 'LOGS', 'SETTINGS']) {
        await t.tap(
          find
              .descendant(
                of: find.byType(AdsbModule),
                matching: find.text(word),
              )
              .hitTestable()
              .first,
        );
        await r.settle(6);
        if (word == 'LIVE MAP') {
          expect(r.key('live-$name').hitTestable(), findsOneWidget);
        }
        await r.look('$name-$word');
      }
      await r.back();
      if (f.show != prior) f.toggleMap();
      await r.settle();
    }
    PlutoPresence.available.value = true;
    await r.settle();
    await r.open('ADS-B');
    expect(find.byType(AdsbModule), findsOneWidget);
    refresh.cancel();
    MeshPluto.clear();
    PlutoPresence.available.value = false;
    await r.settle();
    expect(find.byType(AdsbModule), findsNothing);
  });
}
