// Every map marks things with its art: the Mavic for drones, the spider for
// detections, the groundhog for Flock cameras, the raccoon for the device being hunted, the
// squirrel for wardriven devices, the skull for nodes, the jar for captures.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart' show Board;
import 'package:ouispy_mesh/views/map_view.dart' show ArtPin;

void main() {
  tearDown(() => Board.I.ctl.foxTarget = '');

  test('each kind of device gets its art', () {
    expect(ArtPin.forDevice(type: 'RID'), ArtPin.mavic);
    expect(ArtPin.forDevice(descr: 'DRONE DJI Mavic'), ArtPin.mavic);
    expect(ArtPin.forDevice(descr: 'Flock Safety camera'), ArtPin.marmot);
    expect(ArtPin.forDevice(name: 'Penguin-FLOCK-1234'), ArtPin.marmot);
    expect(ArtPin.forDevice(mac: 'AA:BB:CC:00:11:22', descr: 'watch rule'), ArtPin.spider);
    Board.I.ctl.foxTarget = 'AA:BB:CC:00:11:22';
    expect(ArtPin.forDevice(mac: 'aa:bb:cc:00:11:22', descr: 'Flock Safety camera'), ArtPin.raccoon);
    // the main MAP tab shows no hunt: the hunted device keeps its own art there
    expect(ArtPin.forDevice(mac: 'aa:bb:cc:00:11:22', descr: 'Flock Safety camera', hunt: false), ArtPin.marmot);
    expect(ArtPin.forDevice(mac: 'aa:bb:cc:00:11:22', descr: 'watch rule', hunt: false), ArtPin.spider);
  });

  testWidgets('every marker draws from the app\'s assets', (tester) async {
    const all = [ArtPin.mavic, ArtPin.quad, ArtPin.skull, ArtPin.spider, ArtPin.marmot, ArtPin.raccoon, ArtPin.squirrel, ArtPin.jar];
    await tester.pumpWidget(MaterialApp(home: Row(children: [for (final a in all) ArtPin(a, Colors.green, size: 20)])));
    await tester.pumpAndSettle();
    expect(find.byType(ArtPin), findsNWidgets(all.length));
    expect(tester.takeException(), isNull);
  });
}
