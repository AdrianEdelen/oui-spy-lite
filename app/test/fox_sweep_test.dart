// The Foxhunter's spin sweep (fox_sweep_panel.dart): the Recon's FOXSWEEP line
// (oui-spy-recon-blue lib/recon_shell/src/fox_sweep.cpp), and the panel that shows it.
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/views/fox_sweep_panel.dart';

import 'recon_ctl_test.dart' show FakeBackend, pump;

// a sweep the firmware's estimator finished (simulated yagi, host build of fox_sweep.cpp)
const _done = r'''FOXSWEEP {"state":"done","imu":true,"fix":true,"bearing":332.9,"peak_deg":335,"peak":-59,"floor":-71,"width":80,"contrast":12,"quality":"GOOD","cover":355,"turned":360,"n":195,"rel":349.7,"turn":-16.8,"rate":30,"ms":11239,"bin_deg":5,"bins":[-60,-61,-71,-68,-68,-68,-75,-70,-71,-73,-71,-70,-72,-67,-74,-72,-72,-70,-73,-77,-74,-80,-78,-78,-69,-73,-77,-74,-76,-81,-82,-77,-80,-77,-78,-75,-77,-77,-73,-72,-75,-72,-72,-75,-76,-72,-73,0,-73,-66,-71,-70,-71,-70,-69,-67,-65,-65,-60,-60,-60,-62,-59,-60,-59,-61,-59,-57,-57,-59,-61,-58],"smooth":[-60,-61,-62,-63,-66,-69,-70,-71,-71,-71,-71,-71,-71,-71,-71,-71,-72,-72,-72,-73,-74,-75,-75,-74,-74,-74,-74,-75,-76,-78,-78,-78,-78,-77,-77,-76,-76,-75,-75,-74,-74,-73,-73,-73,-73,-73,-72,0,-71,-70,-70,-70,-69,-68,-67,-65,-64,-63,-62,-61,-61,-60,-60,-60,-59,-59,-59,-59,-59,-59,-59,-59]}''';

// the GPS part: two sweeps 150 m apart, north from a walk (host build of fox_fix.cpp)
const _geo = r'''FOXGEO {"pos":true,"lat":37.0002531,"lon":-121.9980519,"acc":2.5,"north":true,"how":"walk","north_age":13,"true_bearing":352.2,"est":{"lat":37.0015045,"lon":-121.9982677,"err":116,"n":2,"dist":143,"brg":352},"lines":[{"lat":37.0002601,"lon":-121.9997559,"brg":43.7,"width":70,"q":"GOOD","ago":119},{"lat":37.0002531,"lon":-121.9980519,"brg":352.2,"width":75,"q":"GOOD","ago":0}]}''';

void main() {
  test('FOXSWEEP line from the Recon', () {
    final c = ReconCtl();
    expect(c.parse(_done, 1), 'foxhunter');
    final s = c.sweep!;
    expect(s.done, isTrue);
    expect(s.fix, isTrue);
    expect(s.bins.length, 72);
    expect(s.smooth.length, 72);
    expect(s.bearing, inInclusiveRange(0, 360));
    expect(s.quality, 'GOOD');
    expect(c.parse(_geo, 1), 'foxhunter');
    final g = c.geo!;
    expect(g.north, isTrue);
    expect(g.lines.length, 2);
    expect(g.lines.every((l) => l.brg != null), isTrue);
    expect(g.estDist, 143);
    expect(g.trueBearing, closeTo(352.2, 0.01));
  });

  testWidgets('the panel draws a sweep and starts one', (tester) async {
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    fake.feed('FOX {"target":"aa:bb:cc:dd:ee:ff","rssi":-61,"ago":800,"tracking":true,"buzzer":false,"led":true}');
    fake.feed(_done);
    fake.feed(_geo);
    await tester.runAsync(pump);
    final key = GlobalKey();
    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          backgroundColor: const Color(0xFF07090C),
          body: ListView(children: [RepaintBoundary(key: key, child: FoxSweepPanel(board: b))]),
        ),
      ),
    );
    await tester.pump();
    expect(fake.sent, contains('fox sweep'));
    expect(find.text('Sweep again'), findsOneWidget);
    expect(find.textContaining('Target about 143 m at 352'), findsOneWidget);
    expect(find.text('352°T'), findsOneWidget);
    final out = Platform.environment['FOX_SWEEP_PNG'];
    if (out != null) {
      await tester.runAsync(() async {
        final img = await (key.currentContext!.findRenderObject() as RenderRepaintBoundary).toImage(pixelRatio: 2);
        final png = await img.toByteData(format: ui.ImageByteFormat.png);
        File(out).writeAsBytesSync(png!.buffer.asUint8List());
      });
    }
    await tester.tap(find.text('Sweep again'));
    await tester.pump();
    expect(fake.sent, contains('fox sweep start'));
    await tester.pumpWidget(const SizedBox());
    await tester.pump(const Duration(seconds: 1)); // the Board's own timers
  });
}
