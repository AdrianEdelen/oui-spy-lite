// Public issue 5, "Infinite settings menus": the gear in the header opened Settings again on
// Settings (and on any page over it), and back had to undo every copy. Settings and Alerts now
// open once: Settings has no gear, the gear on a page above Settings goes back to that Settings,
// and one back from Settings always reaches the tabs. On a phone and in a desktop window too
// narrow for the rail (where the gear sits in the header's band).
import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart' hide Link;
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/alerts_view.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _names = ['Devices', 'Map', 'Drones', 'FPV', 'Talk', 'Fleet'];

void _app() {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
}

void _size(WidgetTester t, double w, double h) {
  t.view.physicalSize = Size(w * 2, h * 2);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
}

// a page's slide in or out, without waiting on the header's own animations (they run on)
Future<void> _settle(WidgetTester t) async {
  for (var i = 0; i < 8; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

// every Settings page on the navigator, the ones under another page too
int _settings() => find.byType(SettingsView, skipOffstage: false).evaluate().length;

Future<void> _gearOnce(WidgetTester t) async {
  await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Shell(pages: [for (final n in _names) Center(child: Text('$n page'))])));
  await _settle(t);
  expect(_settings(), 0);

  // the tabs: the gear opens Settings, which has no gear of its own
  await t.tap(find.byIcon(Ph.gearSix));
  await _settle(t);
  expect(_settings(), 1);
  expect(find.byIcon(Ph.gearSix), findsNothing, reason: 'on Settings the gear could only open Settings again');

  // anything else that opens Settings while it is on top (the state under the band, the key) leaves it as it is
  openSettings(t.element(find.byType(SettingsView)));
  await _settle(t);
  expect(_settings(), 1);

  // a page opened from Settings has the gear: it goes back to that Settings, never a second one
  Navigator.of(t.element(find.byType(SettingsView))).push(MaterialPageRoute<void>(builder: (_) => const ReconPage(title: 'Test page', body: SizedBox())));
  await _settle(t);
  expect(find.text('TEST PAGE'), findsOneWidget);
  await t.tap(find.byIcon(Ph.gearSix));
  await _settle(t);
  expect(find.text('TEST PAGE'), findsNothing);
  expect(_settings(), 1);
  expect(find.byType(SettingsView), findsOneWidget, reason: 'Settings is on top again');

  // one back: the tabs
  await t.tap(find.byIcon(Ph.arrowLeft).first);
  await _settle(t);
  expect(_settings(), 0);
  expect(find.text('Devices page'), findsOneWidget);

  // the gear works again after that, and Alerts open once the same way
  await t.tap(find.byIcon(Ph.gearSix));
  await _settle(t);
  expect(_settings(), 1);
  await t.tap(find.byIcon(Ph.arrowLeft).first);
  await _settle(t);
  final home = t.element(find.text('Devices page'));
  openAlerts(home);
  await _settle(t);
  openAlerts(home);
  await _settle(t);
  expect(find.byType(AlertsView, skipOffstage: false), findsOneWidget);
  await t.tap(find.byIcon(Ph.arrowLeft).first);
  await _settle(t);
  expect(find.byType(AlertsView, skipOffstage: false), findsNothing);
  expect(find.text('Devices page'), findsOneWidget);
  await t.pumpWidget(const SizedBox());
}

void main() {
  testWidgets('a phone: the gear opens Settings once; none on Settings, back to it from a page over it, one back to the tabs', (t) async {
    _size(t, 412, 915);
    _app();
    await _gearOnce(t);
  });

  testWidgets('a desktop window too narrow for the rail: the same, with the gear in the band', (t) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    try {
      _size(t, 900, 800);
      _app();
      await _gearOnce(t);
    } finally {
      debugDefaultTargetPlatformOverride = null;
    }
  });
}
