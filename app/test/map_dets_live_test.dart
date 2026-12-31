// The MAP tab's Detections button and the detections heard live: off hides every detection,
// the ones heard right now as well (until 0.2.319 it hid only the kept ones, so a DroneScout
// bridge a node was hearing stayed on the map with DETS OFF). A drone with no fix yet, marked
// where it is heard from, is its drone's only mark: it shows while Drones is on, too. A
// DroneScout bridge is a detection like any other, never a drone's detection location.
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/heard_here.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show LabelLayer;
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

const _lat0 = 40.0, _lon0 = -100.0;
const _bridge = 'AA:BB:CC:00:00:01', _cam = 'AA:BB:CC:00:00:02', _quiet = '60:60:1F:DD:EE:01';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('DETS OFF: no detection on the map, the ones heard now too; a no-fix drone while Drones is on', (t) async {
    final tmp = Directory.systemTemp.createTempSync('mapdetslive');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    // the map as the user had it: Detections off, Drones off
    SharedPreferences.setMockInitialValues({
      'map.prefs.v1': jsonEncode({'dets3': 0, 'drones': 0}),
    });
    FlutterSecureStorage.setMockInitialValues({});
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;
    final m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    m.conn('ble')
      ..device = 'recon'
      ..link = Link.up;
    Board.I.nodeId = '49709C';
    m.ingestFleet({
      'nodes': [
        {'id': '49709C', 'alias': 'Recon', 'lat': _lat0, 'lon': _lon0, 'online': true, 'age': 1, 'color': 190},
      ],
    }, src: 'ble');
    final now = m.now;
    // heard by the Recon just now: a DroneScout bridge (as a board with 0.2.319's firmware
    // reports it), a camera, and a drone that says nowhere yet
    for (final (mac, descr, type, dom) in [
      (_bridge, 'DroneScout Bridge', 'SVC', 'ble'),
      (_cam, 'Flock camera', 'WIFI', 'wifi'),
      (_quiet, 'DRONE Mini 2', 'RID', 'ble'),
    ]) {
      m.targets[mac] = Target(mac)
        ..descr = descr
        ..type = type
        ..dom = dom
        ..first = now - 60
        ..last = now - 2
        ..hits = 9
        ..seen = [Seen('49709C', -60, 1)];
    }

    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t);

    List<String> names() => [for (final l in t.widgetList<LabelLayer>(find.byType(LabelLayer))) for (final x in l.labels) x.text];
    bool named(String s) => names().any((x) => x.contains(s));
    final quietBox = find.text('Mini 2 · detection location\ndrone position unknown');
    Future<void> tap(String chip) async {
      await t.tap(find.text(chip));
      await _settle(t, 4);
    }

    // DETS OFF, DRONES OFF: nothing heard is on the map
    expect(find.text('DETS OFF'), findsOneWidget);
    expect(find.text('DRONES OFF'), findsOneWidget);
    expect(named('DroneScout Bridge'), isFalse, reason: 'DETS OFF: not the bridge a node hears right now');
    expect(named('Flock camera'), isFalse, reason: 'DETS OFF: no detection heard right now');
    expect(find.byType(HeardHere), findsNothing, reason: 'DRONES OFF and DETS OFF: not the drone with no fix either');
    expect(quietBox, findsNothing);

    // DRONES on: the drone with no fix, marked where it is heard from (its only mark); still no detection
    await tap('DRONES OFF');
    expect(find.text('DRONES'), findsOneWidget);
    expect(find.byType(HeardHere), findsOneWidget);
    expect(quietBox, findsOneWidget);
    expect(named('DroneScout Bridge'), isFalse);
    expect(named('Flock camera'), isFalse);

    // Drones round to off again (HIST, then OFF), Detections to SESSION: the detections heard now,
    // the bridge as a detection (never a drone's detection location), and the drone heard with
    // no fix (a drone's detection is a detection)
    await tap('DRONES');
    await tap('DRONES HIST');
    expect(find.text('DRONES OFF'), findsOneWidget);
    expect(find.byType(HeardHere), findsNothing);
    await tap('DETS OFF');
    expect(find.text('DETS SESSION'), findsOneWidget);
    expect(named('DroneScout Bridge'), isTrue, reason: 'a detection, on the map with DETS on');
    expect(named('Flock camera'), isTrue);
    expect(find.textContaining('DroneScout Bridge · detection location'), findsNothing, reason: 'the bridge is never a drone');
    expect(find.byType(HeardHere), findsOneWidget, reason: 'the drone heard with no fix: one mark, the bridge none');
    expect(quietBox, findsOneWidget);

    // and off again: gone
    await tap('DETS SESSION');
    await tap('DETS ALL');
    expect(find.text('DETS OFF'), findsOneWidget);
    expect(named('DroneScout Bridge'), isFalse);
    expect(named('Flock camera'), isFalse);
    expect(find.byType(HeardHere), findsNothing);

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
  });
}
