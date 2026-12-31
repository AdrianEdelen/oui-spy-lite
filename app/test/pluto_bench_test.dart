import 'dart:isolate';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/views/pluto_bench.dart';
import 'package:ouispy_mesh/theme.dart';

// A simulated session requests a permit, then waits for the test before
// asking for the next block. No native device is opened.
Future<void> fake((SendPort, int, int, int) args) async {
  final ui = args.$1;
  final asks = ReceivePort();
  var count = 0;
  ui.send((asks.sendPort, count));
  await for (final go in asks) {
    if (go != true) break;
    await Future<void>.delayed(const Duration(milliseconds: 10));
    ui.send((asks.sendPort, ++count));
  }
  asks.close();
  ui.send('Fake stopped');
}

void main() {
  for (final reason in ['Stop', 'hidden', 'paused', 'burst']) {
    testWidgets('TX ends on $reason', (t) async {
      t.binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed);
      Widget screen(bool show) => MaterialApp(
        theme: buildTheme(),
        home: Scaffold(
          body: TickerMode(
            enabled: show,
            child: const PlutoBench(worker: fake),
          ),
        ),
      );
      await t.pumpWidget(screen(true));
      await t.tap(find.text('Saw'));
      await t.pump();
      expect(find.textContaining('Sawtooth'), findsOneWidget);
      if (reason != 'burst') {
        await t.tap(find.text('CONTINUOUS'));
        await t.pump();
      }
      Future<void> until(String label) async {
        for (int i = 0; i < 100 && find.text(label).evaluate().isEmpty; i++) {
          await t.runAsync(
            () => Future<void>.delayed(const Duration(milliseconds: 10)),
          );
          await t.pump();
        }
        expect(find.text(label), findsOneWidget);
      }

      await t.runAsync(
        () => t.tap(
          find.text(reason == 'burst' ? 'Transmit burst' : 'Start continuous'),
        ),
      );
      await until(reason == 'burst' ? 'Burst active' : 'Streaming');
      if (reason == 'Stop') await t.tap(find.text('STOP'));
      if (reason == 'hidden') await t.pumpWidget(screen(false));
      if (reason == 'paused') {
        t.binding.handleAppLifecycleStateChanged(AppLifecycleState.paused);
        t.binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed);
      }
      await until('Fake stopped');
    });
  }
}
