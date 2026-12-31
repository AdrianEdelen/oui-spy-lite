// Sensors > BLUETOOTH's list, every Radiacode screen on its page (opened from its row) and full
// screen, and the DroneScout's page, in the app's own frame at phone and desktop sizes, large text
// too: no screen scrolls, none overflows, nothing is drawn outside it. Made-up readings, spectrum
// and drones.
import 'dart:convert';
import 'dart:math' as math;


import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_io.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/dronescout.dart';
import 'package:ouispy_mesh/data/isotopes.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/radiacode.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/bt_sensors_view.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/dronescout_view.dart';
import 'package:ouispy_mesh/views/radiacode_spectrum.dart';
import 'package:ouispy_mesh/views/radiacode_view.dart';
import 'package:ouispy_mesh/views/sensors_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'odid_encode.dart' show FakeScanBle, dsRelaying;

/// Peaks of Cs-137, K-40, Am-241, Co-60 and Na-22 on a falling floor.
RcSpectrum _spectrum() => RcSpectrum(600, 0, 3, 0, [
  for (var c = 0; c < 1024; c++)
    (200 * math.exp(-c * 3 / 300) +
            3 +
            [59.5, 661.7, 1460.8, 1173.2, 1332.5].fold(0.0, (v, e) {
              final s = peakWidth(e) / 2.355;
              return v + 4000 * 3 / (s * 2.5066) * math.exp(-0.5 * math.pow((c * 3 - e) / s, 2));
            }))
        .round(),
]);

void _fill() {
  final r = Radiacode.I
    ..id = 'AA:BB'
    ..name = 'RadiaCode-110#RC-110-000000'
    ..state = RcState.up
    ..heardAt = DateTime.now()
    ..settings = const RcSettings(sound: true, vibro: false, brightness: 6, alarm1: 0.4, alarm2: 1)
    ..spectrum = _spectrum()
    ..error = '';
  r.now
    ..cps = 1234.5
    ..rate = 12.345
    ..cpsErr = 5
    ..rateErr = 9
    ..dose = 1234.56
    ..temp = 23.5
    ..battery = 100;
  r.history.addAll([for (var i = 0; i < 120; i++) 40 + 6 * math.sin(i / 7)]);
}

const _sizes = [(412.0, 915.0, 1.0), (412.0, 915.0, 1.3), (360.0, 640.0, 1.0), (360.0, 640.0, 1.6), (320.0, 568.0, 1.3), (1440.0, 900.0, 1.0), (1000.0, 640.0, 1.0)];

/// Nothing that scrolls ([list]: a list may), nothing that overflowed, every text inside the pane.
void _fits(WidgetTester t, Finder pane, String what, {bool list = false}) {
  expect(t.takeException(), isNull, reason: what);
  if (!list) expect(find.descendant(of: pane, matching: find.byType(Scrollable)), findsNothing, reason: '$what scrolls');
  final box = t.getRect(pane).inflate(0.5);
  for (final e in find.descendant(of: pane, matching: find.byType(Text)).evaluate()) {
    final r = t.getRect(find.byElementPredicate((x) => x == e));
    expect(box.contains(r.topLeft) && box.contains(r.bottomRight), isTrue, reason: '$what: "${(e.widget as Text).data}" at $r outside $box');
  }
}

/// The app's own fonts: the test's stand-in is far wider than they are.
Future<void> _fonts() async {
  final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

void main() {
  setUpAll(_fonts);
  for (final (w, h, scale) in _sizes) {
    testWidgets('$w x $h, text x$scale: the BLUETOOTH list, and every Radiacode screen fits, on its page and full screen', (t) async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      final m = Model();
      final s = Settings();
      App.I = App.forTest(m, s, Dashboard(m, s));
      Radiacode.reset();
      t.view.physicalSize = Size(w * 2, h * 2);
      t.view.devicePixelRatio = 2;
      addTearDown(() {
        t.view.reset();
        Radiacode.reset();
        radiacodeScreen.value = 0;
        devicesTab.value = 0;
        sensorsTab.value = 0;
      });
      devicesTab.value = 5;
      sensorsTab.value = 2;
      Radiacode.I.found = const [RcFound('1', 'RadiaCode-110#RC-110-000001', -50), RcFound('2', 'RadiaCode-110#RC-110-000002', -60), RcFound('3', 'RadiaCode-110#RC-110-000003', -70)];
      Radiacode.I.error = 'No Radiacode heard. Turn its Bluetooth on and close any other app connected to it.';
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          builder: (c, child) => MediaQuery(
            // a phone's status bar and gesture bar
            data: MediaQuery.of(c).copyWith(textScaler: TextScaler.linear(scale), padding: w < 600 ? const EdgeInsets.only(top: 32, bottom: 24) : EdgeInsets.zero),
            child: child!,
          ),
          home: const Shell(),
        ),
      );
      await t.pump(const Duration(milliseconds: 500));
      t.takeException();
      // the tab: a list, the detector a row on it, never its screens
      final list = find.byType(BluetoothSensorsPane);
      _fits(t, list, 'the list', list: true);
      expect(find.text('Radiacode 110'), findsOneWidget);
      expect(find.text('Find my Radiacode'), findsNothing);
      await t.tap(find.text('Radiacode 110'));
      await t.pump();
      await t.pump(const Duration(seconds: 1));
      final pane = find.byType(RadiacodePane);
      expect(pane, findsOneWidget);

      _fits(t, pane, 'finding');

      _fill();
      Radiacode.I.found = const [];
      Future<void> every(Finder p, String where) async {
        for (final (i, name) in ['live', 'spectrum', 'detector'].indexed) {
          // away and back, so the screen is built from what is on hand now
          radiacodeScreen.value = (i + 1) % 3;
          await t.pump();
          radiacodeScreen.value = i;
          await t.pump(const Duration(milliseconds: 300));
          _fits(t, p, '$name $where');
          if (i == 0) expect(find.text('COUNTS'), findsOneWidget, reason: where);
          if (i == 1) expect(find.descendant(of: p, matching: find.text('RESTART')), findsOneWidget, reason: where);
          // a plot squeezed to a sliver is no spectrum
          if (i == 1) expect(t.getSize(find.descendant(of: p, matching: find.byWidgetPredicate((x) => x is CustomPaint && x.painter is SpectrumPlot))).height, greaterThanOrEqualTo(50), reason: 'plot $where');
        }
      }

      await every(pane, 'on its page');
      // not heard: said on every screen, as tight a fit
      Radiacode.I
        ..unheard = true
        ..state = RcState.connecting;
      for (var i = 0; i < 3; i++) {
        radiacodeScreen.value = (i + 1) % 3;
        await t.pump();
        radiacodeScreen.value = i;
        await t.pump(const Duration(milliseconds: 300));
        _fits(t, pane, 'not heard, screen $i');
      }
      Radiacode.I
        ..unheard = false
        ..state = RcState.up;
      // SPECTRUM always has its plot: nothing read yet, and again after the spectrum is dropped
      // (a reset, all time picked), whatever was tapped before
      radiacodeScreen.value = 1;
      final kept = Radiacode.I.spectrum;
      Radiacode.I.spectrum = null;
      spectrumLook.zoom(8, 3066, at: 0.9);
      radiacodeScreen.value = 0;
      await t.pump();
      radiacodeScreen.value = 1;
      await t.pump(const Duration(milliseconds: 300));
      _fits(t, pane, 'spectrum, nothing read');
      final plot = find.byWidgetPredicate((x) => x is CustomPaint && x.painter is SpectrumPlot);
      expect(plot, findsOneWidget);
      expect(t.getSize(plot).height, greaterThanOrEqualTo(50));
      expect(find.text('WATERFALL'), findsNothing);
      spectrumLook.whole();
      Radiacode.I.spectrum = kept;

      // the isotopes found are on the spectrum screen by themselves, nothing tapped
      radiacodeScreen.value = 1;
      await t.pump();
      if (pane.evaluate().isNotEmpty && t.getSize(pane).height > 220) expect(find.textContaining('CS-137'), findsOneWidget);

      radiacodeScreen.value = 0;
      await t.pump();
      await t.tap(find.byIcon(Ph.arrowsOut));
      await t.pump();
      await t.pump(const Duration(seconds: 1));
      final full = find.byWidgetPredicate((x) => x is RadiacodePane && x.full);
      expect(full, findsOneWidget);
      await every(full, 'full screen');

      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 30));
    });

    testWidgets('$w x $h, text x$scale: the BLUETOOTH list with the DroneScout row, and its page, fit', (t) async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      final m = Model();
      final s = Settings();
      App.I = App.forTest(m, s, Dashboard(m, s));
      Radiacode.reset();
      DroneScout.reset();
      BleIo.debugIo = FakeScanBle();
      t.view.physicalSize = Size(w * 2, h * 2);
      t.view.devicePixelRatio = 2;
      addTearDown(() {
        t.view.reset();
        Radiacode.reset();
        DroneScout.reset();
        BleIo.debugIo = null;
        devicesTab.value = 0;
        sensorsTab.value = 0;
      });
      devicesTab.value = 5;
      sensorsTab.value = 2;
      _fill();
      await t.runAsync(DroneScout.I.open);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          builder: (c, child) => MediaQuery(
            data: MediaQuery.of(c).copyWith(textScaler: TextScaler.linear(scale), padding: w < 600 ? const EdgeInsets.only(top: 32, bottom: 24) : EdgeInsets.zero),
            child: child!,
          ),
          home: const Shell(),
        ),
      );
      await t.pump(const Duration(milliseconds: 500));
      t.takeException();
      final list = find.byType(BluetoothSensorsPane);
      _fits(t, list, 'the list, the DroneScout off', list: true);
      expect(find.byType(DroneScoutRow), findsOneWidget);
      // its longest line: drones relayed, the bridge heard
      dsRelaying(m, 3);
      await t.pump();
      _fits(t, list, 'the list, 3 drones relayed', list: true);

      await t.tap(find.text('DroneScout ds110'));
      await t.pump();
      await t.pump(const Duration(seconds: 1));
      final page = find.byType(DroneScoutPane);
      expect(page, findsOneWidget);
      // one drone relayed: the bridge, the drone, all of it on the page
      DroneScout.I.heard.removeWhere((k, _) => !k.endsWith('10'));
      DroneScout.I.notifyListeners();
      await t.pump(const Duration(milliseconds: 300));
      _fits(t, page, 'its page, a drone relayed', list: true);
      expect(find.text('RELAYED NOW'), findsOneWidget);
      // listening, nothing heard: the setting-up notes only where they fit
      DroneScout.I
        ..heard.clear()
        ..bridgeAt = null;
      DroneScout.I.notifyListeners();
      await t.pump(const Duration(milliseconds: 300));
      _fits(t, page, 'its page, nothing heard', list: true);
      // off
      await t.tap(find.byType(Switch));
      await t.pump();
      await t.pump(const Duration(milliseconds: 300));
      _fits(t, page, 'its page, off', list: true);

      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 30));
    });
  }
}
