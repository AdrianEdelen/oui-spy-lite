// The Radiacode spectrum's zoom: pinch and drag on a phone; plus, minus, keys and wheel on a
// computer. The visible energy range changes, and nothing scrolls.
import 'package:flutter/foundation.dart';
import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/radiacode.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/radiacode_spectrum.dart';

const _full = 3066.0; // keV of the last channel drawn

SpectrumPlot _plot(WidgetTester t) => t.widget<CustomPaint>(find.byWidgetPredicate((x) => x is CustomPaint && x.painter is SpectrumPlot)).painter! as SpectrumPlot;

Future<Rect> _open(WidgetTester t, Size size) async {
  Radiacode.reset();
  spectrumLook.whole();
  spectrumLook.live = false;
  Radiacode.I.spectrum = RcSpectrum(600, 0, 3, 0, [for (var c = 0; c < 1024; c++) 5 + c % 7]);
  t.view.physicalSize = size;
  t.view.devicePixelRatio = 1;
  addTearDown(() {
    t.view.reset();
    spectrumLook.whole();
    Radiacode.reset();
  });
  await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: RadiacodeSpectrumView())));
  await t.pump();
  expect((_plot(t).start, _plot(t).end), (0, _full));
  return t.getRect(find.byWidgetPredicate((x) => x is CustomPaint && x.painter is SpectrumPlot));
}

void main() {
  testWidgets('SPECTRUM always shows the plot, read or not, every control tapped', (t) async {
    await _open(t, const Size(412, 700));
    final plot = find.byWidgetPredicate((x) => x is CustomPaint && x.painter is SpectrumPlot);
    for (final label in ['SINCE RESET', 'ALL TIME', 'LIVE', 'LOG', 'LINEAR', 'ALL KEV', 'BACKGROUND', 'BACKGROUND']) {
      if (find.text(label).evaluate().isEmpty) continue;
      await t.tap(find.text(label));
      await t.pump(const Duration(milliseconds: 200));
      expect(plot, findsOneWidget, reason: 'after $label');
    }
    expect(find.textContaining('WATERFALL'), findsNothing);
    Radiacode.I.spectrum = null;
    spectrumLook.set(log: true); // rebuilt with nothing read
    await t.pump();
    expect(plot, findsOneWidget);
    expect(find.text('Connect the detector to read it'), findsWidgets);
    expect(t.takeException(), isNull);
  });

  testWidgets('SPECTRUM opens LIVE (since it started), its button named LIVE; then SINCE RESET, ALL TIME and back', (t) async {
    await _open(t, const Size(412, 700));
    expect(SpectrumLook().live, isTrue, reason: 'LIVE by default');
    spectrumLook.set(live: SpectrumLook().live); // as the app starts
    await t.pump();
    expect(find.text('LIVE'), findsOneWidget, reason: 'the range, and no LIVE tag beside the count as well');
    expect(find.text('LAST 30 S'), findsNothing);
    for (final (now, next) in [('LIVE', 'SINCE RESET'), ('SINCE RESET', 'ALL TIME'), ('ALL TIME', 'LIVE')]) {
      await t.tap(find.text(now));
      await t.pump();
      expect(find.text(next), findsOneWidget, reason: 'after $now');
    }
    expect(t.takeException(), isNull);
  });

  testWidgets('pinch zooms, spread back out, drag moves along; nothing scrolls', (t) async {
    final r = await _open(t, const Size(412, 700));
    expect(find.byTooltip('Zoom in'), findsNothing);
    Future<void> pinch(double from, double to) async {
      final a = await t.startGesture(r.center - Offset(from, 0), pointer: 1);
      final b = await t.startGesture(r.center + Offset(from, 0), pointer: 2);
      for (var i = 1; i <= 8; i++) {
        final d = from + (to - from) * i / 8;
        await a.moveTo(r.center - Offset(d, 0));
        await b.moveTo(r.center + Offset(d, 0));
        await t.pump();
      }
      await a.up();
      await b.up();
      await t.pump();
    }

    await pinch(40, 160); // fingers apart: closer in
    final inSpan = _plot(t).end - _plot(t).start;
    expect(inSpan, lessThan(_full / 2));

    final before = _plot(t).start;
    await t.dragFrom(r.center, const Offset(-120, 0));
    await t.pump();
    expect(_plot(t).start, greaterThan(before));
    expect(_plot(t).end - _plot(t).start, closeTo(inSpan, 1));

    await pinch(160, 80); // together: out again
    expect(_plot(t).end - _plot(t).start, greaterThan(inSpan * 1.5));

    await t.tap(find.text('ALL KEV'));
    await t.pump();
    expect((_plot(t).start, _plot(t).end), (0, _full));
    expect(find.byType(Scrollable), findsNothing);
    expect(t.takeException(), isNull);
  });

  testWidgets('a computer: plus and minus, Ctrl and the wheel', (t) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.linux;
    try {
      final r = await _open(t, const Size(1200, 700));
      double span() => _plot(t).end - _plot(t).start;
      await t.tap(find.byTooltip('Zoom in'));
      await t.pump();
      expect(span(), closeTo(_full / 1.5, 1));
      await t.tap(find.byTooltip('Zoom out'));
      await t.pump();
      expect(span(), closeTo(_full, 1));

      await t.sendKeyDownEvent(LogicalKeyboardKey.controlLeft);
      await t.sendKeyEvent(LogicalKeyboardKey.equal);
      await t.sendKeyUpEvent(LogicalKeyboardKey.controlLeft);
      await t.pump();
      expect(span(), closeTo(_full / 1.5, 1));

      final mouse = TestPointer(9, PointerDeviceKind.mouse)..hover(r.center);
      await t.sendEventToBinding(mouse.scroll(const Offset(0, -50)));
      await t.pump();
      expect(span(), closeTo(_full / 1.5 / 1.25, 1));

      // never closer than the narrowest window, never off the axis
      for (var i = 0; i < 20; i++) {
        spectrumLook.zoom(2, _full, at: 1);
      }
      await t.pump();
      expect(span(), closeTo(SpectrumLook.narrowest, 0.1));
      expect(_plot(t).end, lessThanOrEqualTo(_full + 0.1));
      expect(find.byType(Scrollable), findsNothing);
      expect(t.takeException(), isNull);
    } finally {
      debugDefaultTargetPlatformOverride = null;
    }
  });
}
