// The connectors live in Settings itself, no page of their own (the user, 2026-11-27: "connectors
// should not be its own kindof menu. all that in main settings"): ATAK with its switch, what it
// shares and where it goes only while it is on; the dashboard's (Meshtastic's page, MQTT, the TAK
// server, Reticulum, its history) where the dashboard is, and on a desktop, which is the
// dashboard itself, a line saying they are not there. Nothing cut short.
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/atak.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// The app's own fonts, so "cut short" means what it means on a phone.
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

void _app() {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
}

void _phone(WidgetTester t, {double height = 2400}) {
  t.view.physicalSize = Size(412 * 2.625, height * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
}

Finder get _list => find.byType(Scrollable).first;

/// [f] scrolled onto the screen, the list at rest there.
Future<void> _to(WidgetTester t, Finder f) async {
  final pos = t.state<ScrollableState>(_list).position;
  await t.scrollUntilVisible(f, 300, scrollable: _list);
  for (var j = 0; j < 20 && pos.isScrollingNotifier.value; j++) {
    await t.pump(const Duration(milliseconds: 100));
  }
  await t.pump(const Duration(milliseconds: 300));
}

void _nothingCut(WidgetTester t) {
  for (final p in t.renderObjectList<RenderParagraph>(find.byType(RichText))) {
    expect(p.didExceedMaxLines, isFalse, reason: 'cut short: "${p.text.toPlainText()}"');
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);
  tearDown(() => Atak.I.on = false);

  testWidgets('Settings has ATAK in place: its switch; what it shares and where it goes only while it is on; no Connectors page', (t) async {
    _phone(t);
    _app();
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const SettingsView()));
    await t.pump(const Duration(milliseconds: 300));
    await _to(t, find.byKey(const ValueKey('atak-switch')));
    expect(find.text('ATAK'), findsWidgets, reason: 'its section, by its name (and the row saying which ATAK is installed)');
    expect(t.widget<Switch>(find.byKey(const ValueKey('atak-switch'))).value, isFalse, reason: 'off until switched on');
    expect(t.widget<Switch>(find.byKey(const ValueKey('atak-switch'))).onChanged, isNotNull);
    expect(find.text('SHARE WITH ATAK'), findsNothing, reason: 'off: Settings stays short');
    expect(find.text('WHERE IT GOES'), findsNothing);
    for (final gone in ['Connectors and data', 'Connectors']) {
      expect(find.text(gone), findsNothing, reason: '$gone: no page of its own');
    }
    _nothingCut(t);

    // on (as its own switch leaves it): what it shares and where it goes, the multicast off
    Atak.I.on = true;
    Atak.I.notifyListeners();
    await t.pump();
    expect(find.text('SHARE WITH ATAK'), findsOneWidget);
    expect(find.text('WHERE IT GOES'), findsOneWidget);
    expect(find.text('To ATAK on this phone'), findsOneWidget);
    expect(find.text('Multicast on this network'), findsOneWidget);
    expect(find.textContaining('stays on this phone. Multicast leaves this phone'), findsOneWidget);
    await _to(t, find.text('Multicast on this network'));
    _nothingCut(t);
    await t.pumpWidget(const SizedBox());
  });

  testWidgets('the dashboard\'s connectors in place: Meshtastic\'s page a tap away, and while the dashboard is not connected a line saying so', (t) async {
    _phone(t);
    _app();
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const SettingsView()));
    await t.pump(const Duration(milliseconds: 300));
    await _to(t, find.text('Meshtastic'));
    expect(find.text('DASHBOARD CONNECTORS'), findsOneWidget);
    expect(find.text('Link status, inbox, test message, settings'), findsOneWidget);
    expect(find.textContaining('Not connected to the dashboard: its MQTT, TAK server and Reticulum show here while it is.'), findsOneWidget);
    expect(find.byType(CircularProgressIndicator), findsNothing, reason: 'nothing to wait for while it is not there');
    _nothingCut(t);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 3)); // (Settings > Car asks Android about the car, a 2 s wait nobody answers here)
  });

  testWidgets('a desktop is the dashboard: its Settings say the dashboard\'s connectors are not there', (t) async {
    _phone(t);
    _app();
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const SettingsView()));
    await t.pump(const Duration(milliseconds: 300));
    await _to(t, find.text('DASHBOARD CONNECTORS'));
    await _to(t, find.textContaining('MQTT, TAK server, Reticulum and Meshtastic run on the home dashboard.'));
    expect(find.textContaining('The Mac app is the dashboard, and has none of them.'), findsOneWidget);
    expect(find.textContaining('Not connected to the dashboard'), findsNothing);
    _nothingCut(t);
    await t.pumpWidget(const SizedBox());
  }, variant: TargetPlatformVariant.only(TargetPlatform.macOS));
}
