// Drilling into a drone opens its drone page (views/drones_view.dart DroneDetail) wherever it
// is tapped: the Feed's and the Devices' Drones, a map pin, a Sky Spy row. The device page
// knows Bluetooth and Wi-Fi devices and showed a drone as "Unknown device" with nothing else.
// A drone heard before the drones window opens from the phone's drone log and stays off the
// map, which draws what the window holds.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/rid_lookup.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/drones_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

class _Link implements LineLink {
  final _l = StreamController<String>.broadcast();
  final _s = StreamController<bool>.broadcast();
  @override
  String get name => 'fake';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async {}
}

const _drone = '60:60:1F:12:34:56';
const _phone = 'AA:BB:CC:00:11:22';

late Model m;
late LocalMesh mesh;

void _app(WidgetTester t) {
  // a tall phone, so each page builds every section at once
  t.view.physicalSize = const Size(412 * 3, 2400 * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  m = Model();
  final st = Settings();
  mesh = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = mesh;
  showDrone.value = null;
}

/// A page with one button that opens [mac] the way every list does.
Widget _opener(String mac) => MaterialApp(
  theme: buildTheme(),
  home: Scaffold(
    body: Builder(builder: (c) => Center(child: TextButton(onPressed: () => openDevice(c, mac), child: const Text('open')))),
  ),
);

Future<void> _settle(WidgetTester t) async {
  await t.pump();
  await t.pump(const Duration(milliseconds: 500)); // the page's slide in
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});

  testWidgets("a drone in the Feed's Drones opens its drone page, not \"Unknown device\"", (t) async {
    _app(t);
    m.ingestDrone({'mac': _drone, 'alias': 'Feed quad', 'last': m.now - 5, 'lat': 40.0, 'lon': -75.0, 'alt': 80.0}, notify: false);
    m.ingestDet({'mac': _drone, 'type': 'RID', 'descr': 'DRONE Feed quad', 'dom': 'ble', 'ts': m.now - 5, 'node': '49709C'});
    final det = m.dets.firstWhere((d) => d.mac == _drone);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: DetRow(det))));
    await t.tap(find.byType(DetRow));
    await _settle(t);
    expect(find.byType(DroneDetail), findsOneWidget);
    expect(find.byType(DeviceDetail), findsNothing);
    expect(find.text('Unknown device'), findsNothing);
    expect(find.text('Feed quad'), findsWidgets); // the title, and its label on the page's map
    expect(find.text('In the air now'), findsOneWidget);
  });

  testWidgets('a drone heard before the window opens from the drone log, off the map', (t) async {
    _app(t);
    // two days ago: the 24 h window does not hold it, the phone's drone log does
    final last = m.now - 2 * 86400;
    mesh.store.droneLast[_drone] = {'mac': _drone, 'last': last, 'lat': 40.0, 'lon': -75.0, 'alt': 60.0};
    mesh.store.droneMeta[_drone] = {'alias': 'Porch quad'};
    expect(m.drones.containsKey(_drone), isFalse);
    await t.pumpWidget(_opener(_drone));
    await t.tap(find.text('open'));
    await _settle(t);
    expect(find.byType(DroneDetail), findsOneWidget);
    expect(find.text('Porch quad'), findsWidgets);
    expect(find.text('Last heard ${clock(last, date: true)}'), findsOneWidget); // the log's time
    expect(find.text('Not in this window'), findsNothing);
    expect(find.text('Unknown device'), findsNothing);
    // opening it leaves the window as it was (the map and the Drones tab draw the window)
    expect(m.drones.containsKey(_drone), isFalse);
    // the map has no place for it: Show on map does nothing
    await t.tap(find.text('SHOW ON MAP'));
    await _settle(t);
    expect(showDrone.value, isNull);
    expect(find.byType(DroneDetail), findsOneWidget);

    // a name given on its page: the page keeps the log's drone, with the new name
    await mesh.droneMeta(_drone, {'alias': 'Back porch quad'});
    await _settle(t);
    expect(find.text('Back porch quad'), findsWidgets);
    expect(find.text('Last heard ${clock(last, date: true)}'), findsOneWidget); // the log's time
    expect(find.text('Not in this window'), findsNothing);
    await t.pump(const Duration(seconds: 6)); // the drone log's save
  });

  testWidgets('a drone the window holds: Show on map shows it', (t) async {
    _app(t);
    m.ingestDrone({'mac': _drone, 'alias': 'Live quad', 'last': m.now - 5, 'lat': 40.0, 'lon': -75.0}, notify: false);
    await t.pumpWidget(_opener(_drone));
    await t.tap(find.text('open'));
    await _settle(t);
    expect(find.byType(DroneDetail), findsOneWidget);
    await t.tap(find.text('SHOW ON MAP'));
    await _settle(t);
    expect(showDrone.value, _drone);
  });

  testWidgets('a Bluetooth device still opens the device page', (t) async {
    _app(t);
    m.ingestDet({'mac': _phone, 'type': 'BLE', 'descr': 'Pixel 7', 'dom': 'ble', 'ts': m.now - 5, 'node': '49709C'});
    await t.pumpWidget(_opener(_phone));
    await t.tap(find.text('open'));
    await _settle(t);
    expect(find.byType(DeviceDetail), findsOneWidget);
    expect(find.byType(DroneDetail), findsNothing);
  });

  testWidgets('knownDrone: the window, the feed, the log; nothing else', (t) async {
    _app(t);
    expect(knownDrone(_drone), isFalse);
    mesh.store.droneLast[_drone] = {'mac': _drone, 'last': m.now - 3 * 86400};
    expect(knownDrone(_drone.toLowerCase()), isTrue);
    mesh.store.droneLast.clear();
    m.ingestDet({'mac': _drone, 'type': 'RID', 'descr': 'DRONE x', 'dom': 'wifi', 'ts': m.now, 'node': '49709C'});
    expect(knownDrone(_drone), isTrue);
    m.ingestDet({'mac': _phone, 'type': 'BLE', 'descr': 'Pixel 7', 'dom': 'ble', 'ts': m.now, 'node': '49709C'});
    expect(knownDrone(_phone), isFalse);
    await t.pump(const Duration(seconds: 2)); // the model's coalesced notify
  });

  testWidgets('the device page never calls a drone "Unknown device"', (t) async {
    _app(t);
    m.ingestDet({'mac': _drone, 'type': 'RID', 'descr': '', 'dom': 'ble', 'ts': m.now - 5, 'node': '49709C'});
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: _drone)));
    await _settle(t);
    expect(find.text('Unknown device'), findsNothing);
    expect(find.text('Remote ID drone'), findsOneWidget);
  });
}
