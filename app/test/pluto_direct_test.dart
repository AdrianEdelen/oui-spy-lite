import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/views/pluto_direct.dart';
import 'package:ouispy_mesh/theme.dart';

void main() {
  testWidgets('Drag tunes both ways and guide tunes the selected frequency', (
    t,
  ) async {
    final r = PlutoRx.shared;
    r.tune(100000000);
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: const Scaffold(body: PlutoDirect()),
      ),
    );
    final plot = find.byKey(const ValueKey('pluto-hud'));
    await t.drag(plot, const Offset(-70, 0));
    await t.pumpAndSettle();
    final high = r.hz;
    expect(high, closeTo(100000000 + 700000000 / t.getSize(plot).width, 2));
    expect(high, greaterThan(100000000));
    await t.drag(plot, const Offset(70, 0));
    await t.pumpAndSettle();
    expect(r.hz, lessThan(high));
    r.changeMode(true);
    await t.pump();
    await t.drag(plot, const Offset(-45, 0));
    await t.pumpAndSettle();
    expect(r.aircraft, false);
    expect(r.hz, greaterThan(1090000000));
    r.rate = 10000000;
    await t.tap(find.byKey(const ValueKey('band-guide')));
    await t.pumpAndSettle();
    await t.enterText(find.byType(TextField).last, 'GPS L1');
    await t.pumpAndSettle();
    await t.tap(find.text('GPS L1').last);
    await t.pumpAndSettle();
    expect(r.hz, 1575420000);
    r.tune(100000000);
  });
  for (final width in [320.0, 412.0, 1024.0]) {
    testWidgets('USB Pluto controls without Recon at $width', (t) async {
      t.view.devicePixelRatio = 1;
      t.view.physicalSize = Size(width, 930);
      addTearDown(t.view.reset);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: const Scaffold(body: PlutoDirect()),
        ),
      );
      expect(find.text('PLUTO NANO'), findsOneWidget);
      for (final mode in ['NOAA', '162.550', 'FM audio', 'Off']) {
        final btn = find.text(mode.toUpperCase()).first;
        await t.ensureVisible(btn);
        await t.pumpAndSettle();
        await t.tap(btn);
        await t.pumpAndSettle();
        expect(t.takeException(), isNull);
        if (mode == 'NOAA') expect(PlutoRx.shared.hz, 162475000);
        if (mode == '162.550') expect(PlutoRx.shared.hz, 162550000);
        if (mode == 'FM audio') expect(PlutoRx.shared.hz, 99900000);
      }
      PlutoRx.shared.tune(100000000);
      await t.ensureVisible(find.byTooltip('Maximize').last);
      await t.pumpAndSettle();
      for (final name in [
        'Maximize',
        'Trace only',
        'Waterfall only',
        'Split',
        'Restore',
      ]) {
        await t.tap(find.byTooltip(name).last);
        await t.pumpAndSettle();
        expect(t.takeException(), isNull);
      }
      await t.enterText(find.byType(TextField), '101.25');
      await t.tap(find.byIcon(Icons.check));
      await t.pump();
      expect(find.text('101.25'), findsWidgets);
      await t.tap(find.byIcon(Icons.add));
      await t.pump();
      expect(find.text('103.75'), findsWidgets);
      await t.tap(find.text('ADS-B'));
      await t.pump();
      expect(find.text('1090 MHz'), findsOneWidget);
      expect(find.text('AIRCRAFT'), findsOneWidget);
      expect(find.byType(TextField), findsNothing);
      await t.tap(find.text('SPECTRUM'));
      await t.pump();
      expect(find.text('103.75'), findsWidgets);
      await t.pumpWidget(const SizedBox());
    });
  }
}
