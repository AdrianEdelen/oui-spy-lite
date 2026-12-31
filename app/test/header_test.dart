// The header: no LIVE readout (the moon and cicadas say it), the state under the moon only
// when not live, and the header shorter than before.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';

Future<void> _frame(WidgetTester t, {required bool live}) async {
  t.view.physicalSize = const Size(1236, 2400);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  if (live) {
    m.conn('ble')
      ..device = 'recon'
      ..link = Link.up;
  }
  await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(backgroundColor: C.bg, body: ReconFrame(pulse: const AlwaysStoppedAnimation(0), body: const SizedBox()))));
  await t.pump();
}

void main() {
  testWidgets('connected: no LIVE readout', (t) async {
    await _frame(t, live: true);
    expect(find.text('LIVE'), findsNothing);
    await t.pump(const Duration(seconds: 5)); // let the model's change timers run out
  });

  testWidgets('not connected: the state shows under the moon', (t) async {
    await _frame(t, live: false);
    expect(find.textContaining(RegExp('OFFLINE|SEARCHING')), findsOneWidget);
    await t.pump(const Duration(seconds: 5));
  });
}
