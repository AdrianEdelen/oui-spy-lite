// Sensors > BLUETOOTH (views/bt_sensors_view.dart): a list of the devices linked to the phone or
// computer itself, a row each, never one device's screens straight away (the user: "radiacode needs
// to be an option in sensors, not just goes directly to it in the app"). The Radiacode's row: none
// linked, looking, linked and reading (its dose rate in the colour of its band), not heard; a tap
// opens its page (LIVE, SPECTRUM, SETTINGS), and back is the list. The DroneScout ds110's row (the
// user: "so in bluetooth, we will have radiacode 110 and Dronescout"): off, listening, the bridge
// heard, the drones it relays, why it can't listen; a tap opens its page, where listening is
// switched. Made-up detector, readings and drones.
// BT_PNG_DIR=<dir> writes pictures in the app's own frame and fonts, a phone's and a Mac's: the
// BLUETOOTH list, the Radiacode's page and the DroneScout's from it, and the MESH list of two
// made-up radars.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_io.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/dronescout.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/radiacode.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/bt_sensors_view.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/dronescout_view.dart';
import 'package:ouispy_mesh/views/mesh_sensors_view.dart';
import 'package:ouispy_mesh/views/radiacode_view.dart';
import 'package:ouispy_mesh/views/sensors_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'odid_encode.dart' show FakeScanBle, dsRelaying;

final _shot = GlobalKey();
final _pngDir = Platform.environment['BT_PNG_DIR'];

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

Future<void> _snap(WidgetTester t, String name, double ratio) async {
  final dir = _pngDir;
  if (dir == null) return;
  // the art loads off the main loop
  await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 200)));
  await t.pump();
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: ratio);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

Future<void> _settle(WidgetTester t) async {
  for (var i = 0; i < 6; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

/// A detector linked and reading: [rate] uSv/h.
void _reading(double rate) {
  final r = Radiacode.I
    ..id = 'AA:BB'
    ..name = 'RadiaCode-110#RC-110-000000'
    ..state = RcState.up
    ..unheard = false
    ..heardAt = DateTime.now()
    ..settings = const RcSettings(sound: true, vibro: false, brightness: 6, alarm1: 0.4, alarm2: 1)
    ..error = '';
  r.now
    ..cps = 12.5
    ..rate = rate
    ..cpsErr = 5
    ..rateErr = 9
    ..dose = 3.21
    ..temp = 21.5
    ..battery = 86;
  if (r.history.isEmpty) r.history.addAll([for (var i = 0; i < 120; i++) 12 + 3 * math.sin(i / 6)]);
}

/// The colour the row's dose rate is printed in.
Color? _doseColor(WidgetTester t) {
  Color? c;
  for (final w in t.widgetList<RichText>(find.descendant(of: find.byType(RadiacodeRow), matching: find.byType(RichText)))) {
    w.text.visitChildren((s) {
      if (s is TextSpan && (s.text ?? '').endsWith('µSv/h')) c = s.style?.color;
      return true;
    });
  }
  return c;
}

Model _app() {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  Radiacode.reset();
  DroneScout.reset();
  BleIo.debugIo = FakeScanBle();
  return m;
}

void main() {
  setUpAll(_fonts);
  tearDown(() {
    Radiacode.reset();
    DroneScout.reset();
    BleIo.debugIo = null;
    radiacodeScreen.value = 0;
    devicesTab.value = 0;
    sensorsTab.value = 0;
  });

  testWidgets('the Radiacode a row on the list, as it stands; a tap opens its page, back is the list', (t) async {
    _app();
    t.view.physicalSize = const Size(412 * 2, 915 * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: BluetoothSensorsPane())));
    await t.pump(const Duration(milliseconds: 300));
    final r = Radiacode.I;

    // none linked: what it is, and where to find one; none of its screens
    expect(find.text('BLUETOOTH SENSORS'), findsOneWidget);
    expect(find.text('Radiacode 110'), findsOneWidget);
    expect(find.text('Radiation detector: dose rate, spectrum, isotopes'), findsOneWidget);
    expect(find.textContaining('None linked yet: open it to find yours'), findsOneWidget);
    expect(find.descendant(of: find.byType(RadiacodeRow), matching: find.byType(Tag)), findsNothing);
    expect(find.text('Find my Radiacode'), findsNothing);
    expect(find.text('LIVE'), findsNothing);

    r.state = RcState.scanning;
    r.notifyListeners();
    await t.pump();
    expect(find.textContaining('Looking for it'), findsOneWidget);
    expect(find.text('LOOKING'), findsOneWidget);

    // linked and reading: its dose rate in its band's colour, its counts
    _reading(0.12);
    r.notifyListeners();
    await t.pump();
    expect(find.textContaining('0.120\u00a0µSv/h · 12.5\u00a0cps'), findsOneWidget);
    expect(find.text('LIVE'), findsOneWidget);
    expect(_doseColor(t), C.green);
    r.now.rate = 2.5;
    r.notifyListeners();
    await t.pump();
    expect(find.textContaining('2.500\u00a0µSv/h'), findsOneWidget);
    expect(_doseColor(t), C.red);

    // not heard: said so, the detector it looks for, and no old reading passed off as now
    r
      ..unheard = true
      ..state = RcState.connecting
      ..heardAt = null;
    r.notifyListeners();
    await t.pump();
    expect(find.text('NOT HEARD'), findsOneWidget);
    expect(find.textContaining('µSv/h'), findsNothing);
    expect(find.textContaining('RC-110-000000'), findsOneWidget);

    // its page from its row, then back to the list
    _reading(0.12);
    r.notifyListeners();
    await t.pump();
    await t.tap(find.text('Radiacode 110'));
    await _settle(t);
    expect(find.byType(RadiacodePane), findsOneWidget);
    expect(find.text('BLUETOOTH SENSOR'), findsOneWidget, reason: 'its page\'s title');
    for (final s in ['LIVE', 'SPECTRUM', 'SETTINGS']) {
      expect(find.text(s), findsWidgets);
    }
    expect(find.text('COUNTS'), findsOneWidget);
    await t.tap(find.byIcon(Ph.arrowLeft));
    await _settle(t);
    expect(find.byType(RadiacodePane), findsNothing);
    expect(find.byType(RadiacodeRow), findsOneWidget);
    expect(t.takeException(), isNull);

    await t.pumpWidget(const SizedBox());
    r.disconnect();
    await t.pump(const Duration(seconds: 30));
  });

  testWidgets('the DroneScout a row on the list, as it stands; a tap opens its page, where listening is switched', (t) async {
    final m = _app();
    t.view.physicalSize = const Size(412 * 2, 915 * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await t.runAsync(DroneScout.I.open);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: BluetoothSensorsPane())));
    await t.pump(const Duration(milliseconds: 300));
    final ds = DroneScout.I;
    Finder tag(String s) => find.descendant(of: find.byType(DroneScoutRow), matching: find.text(s));

    // off: what it is, and how to start
    expect(find.text('DroneScout ds110'), findsOneWidget);
    expect(find.text('Remote ID bridge: drones on Wi-Fi and Bluetooth, relayed'), findsOneWidget);
    expect(find.text('Off: open it to listen for the bridge'), findsOneWidget);
    expect(tag('OFF'), findsOneWidget);
    // listening, nothing yet; then why it can't
    ds
      ..on = true
      ..listening = true;
    ds.notifyListeners();
    await t.pump();
    expect(find.text('Listening, nothing relayed yet'), findsOneWidget);
    expect(tag('LISTENING'), findsOneWidget);
    ds.error = 'Bluetooth is off';
    ds.notifyListeners();
    await t.pump();
    expect(find.descendant(of: find.byType(DroneScoutRow), matching: find.text('Bluetooth is off')), findsOneWidget);
    expect(tag('NOT LISTENING'), findsOneWidget);
    ds.error = '';
    // the bridge heard; then two drones it relays
    ds
      ..bridgeAt = DateTime.now()
      ..bridgeRssi = -49;
    ds.notifyListeners();
    await t.pump();
    expect(find.text('Bridge on · -49\u00a0dBm here'), findsOneWidget);
    expect(tag('BRIDGE ON'), findsOneWidget);
    dsRelaying(m, 2);
    await t.pump();
    expect(find.text('2 drones · bridge -49\u00a0dBm here'), findsOneWidget);
    expect(tag('2 DRONES'), findsOneWidget);
    expect(find.text('Radiacode 110'), findsOneWidget, reason: 'the Radiacode its row above');

    // its page from its row: the bridge, the drones it relays
    await t.tap(find.text('DroneScout ds110'));
    await _settle(t);
    expect(find.byType(DroneScoutPane), findsOneWidget);
    expect(find.text('BLUETOOTH SENSOR'), findsOneWidget, reason: "its page's title");
    expect(find.text('Bridge heard'), findsOneWidget);
    expect(find.textContaining('Porch'), findsOneWidget, reason: 'its label');
    expect(find.text('RELAYED NOW'), findsOneWidget);
    expect(find.text('Wi-Fi beacon · -64\u00a0dBm at the bridge'), findsOneWidget);
    expect(find.text('Bluetooth 5 long range · -69\u00a0dBm at the bridge · add-on'), findsOneWidget);
    expect(find.textContaining('41\u00a0m up · 12.5\u00a0m/s'), findsOneWidget);
    expect(find.text('SETTING IT UP'), findsNothing, reason: 'drones come: no setting-up notes');
    // listening switched off there; back, the row says so
    await t.tap(find.byType(Switch));
    await _settle(t);
    expect(ds.on, isFalse);
    expect(find.text('RELAYED NOW'), findsNothing);
    await t.tap(find.byIcon(Ph.arrowLeft));
    await _settle(t);
    expect(find.byType(DroneScoutPane), findsNothing);
    expect(find.text('Off: open it to listen for the bridge'), findsOneWidget);
    expect(t.takeException(), isNull);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
  });

  testWidgets('the DroneScout page with nothing relayed: how to set the bridge up, where there is room', (t) async {
    _app();
    t.view.physicalSize = const Size(412 * 2, 915 * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await t.runAsync(DroneScout.I.open);
    DroneScout.I
      ..on = true
      ..listening = true;
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: DroneScoutPane())));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('Listening'), findsOneWidget);
    expect(find.text('The bridge is not heard yet: its relay ping or a drone it relays shows it'), findsOneWidget);
    expect(find.text('SETTING IT UP'), findsOneWidget);
    expect(find.textContaining('192.168.50.1'), findsOneWidget);
    expect(t.takeException(), isNull);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
  });

  for (final (w, h, ratio, tag) in const [(412.0, 915.0, 2.625, 'phone'), (1440.0, 900.0, 1.5, 'mac')]) {
    testWidgets('pictures, $tag: the BLUETOOTH list, the Radiacode\'s page, the MESH list', (t) async {
      final m = _app();
      t.view.physicalSize = Size(w * 2, h * 2);
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      devicesTab.value = 5;
      sensorsTab.value = 2;
      _reading(0.118);
      // two made-up radars on the fleet, one with someone there
      final now = m.now;
      m.ingestFleet({
        'nodes': [
          {'id': '5E2A01', 'alias': 'Hall radar', 'online': true, 'age': 1},
          {'id': '5E2A02', 'alias': 'Porch radar', 'online': true, 'age': 1},
        ],
      });
      m.ingestSense({'node': '5E2A01', 'seq': 1, 'ev': 0, 'kind': 'radar', 'pres': 1, 'hr': 71, 'br': 14, 'dist': 0.84, 'n': 2, 'fov': 120, 'rng': 6.0, 'vr': 1.5}, now);
      m.ingestSense({'node': '5E2A02', 'seq': 1, 'ev': 0, 'kind': 'radar', 'pres': 0, 'n': 0, 'fov': 120, 'rng': 6.0, 'vr': 1.5}, now);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          debugShowCheckedModeBanner: false,
          builder: (c, child) => RepaintBoundary(
            key: _shot,
            child: MediaQuery(
              data: MediaQuery.of(c).copyWith(padding: w < 600 ? const EdgeInsets.only(top: 32, bottom: 24) : EdgeInsets.zero),
              child: child!,
            ),
          ),
          home: const Shell(),
        ),
      );
      await t.pump(const Duration(milliseconds: 500));
      t.takeException();
      expect(find.byType(RadiacodeRow), findsOneWidget);
      await t.runAsync(DroneScout.I.open);
      dsRelaying(m, 2);
      await t.pump();
      expect(find.byType(DroneScoutRow), findsOneWidget);
      await _snap(t, 'bt-list-$tag', ratio);

      await t.tap(find.text('DroneScout ds110'));
      await _settle(t);
      expect(find.byType(DroneScoutPane), findsOneWidget);
      await _snap(t, 'dronescout-page-$tag', ratio);
      await t.tap(find.byIcon(Ph.arrowLeft));
      await _settle(t);

      await t.tap(find.text('Radiacode 110'));
      await _settle(t);
      expect(find.byType(RadiacodePane), findsOneWidget);
      await _snap(t, 'radiacode-page-$tag', ratio);
      await t.tap(find.byIcon(Ph.arrowLeft));
      await _settle(t);

      sensorsTab.value = 1;
      await _settle(t);
      expect(find.byType(MeshSensorRow), findsNWidgets(2));
      await _snap(t, 'mesh-list-$tag', ratio);
      expect(t.takeException(), isNull);

      await t.pumpWidget(const SizedBox());
      Radiacode.I.disconnect();
      await t.pump(const Duration(seconds: 30));
    });
  }
}
