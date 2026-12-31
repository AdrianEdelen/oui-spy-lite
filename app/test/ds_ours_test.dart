// Our DroneScout bridge (ds_ours.dart): called ours from a bridge's page ("This is ours", the
// user: "when we hear it, we can call it ours, with a button"), kept in the settings; the Drones
// tab's top line says whether it is on, heard by which node or this phone, else when it was last
// heard. A bridge not ours has no line; a device that is no bridge has no button.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/dronescout.dart';
import 'package:ouispy_mesh/data/ds_ours.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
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

const _bridge = 'AA:BB:CC:00:00:01', _other = 'AA:BB:CC:00:00:02', _plain = 'AA:BB:CC:00:00:03';

/// The app with two nodes, a bridge one of them heard just now, and a plain device.
Future<(Model, Settings)> _app() async {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  DroneScout.reset();
  final m = Model();
  final s = Settings();
  await s.load();
  App.I = App.forTest(m, s, Dashboard(m, s))..ble = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
  m.nodes['AB12CD'] = FleetNode({'id': 'AB12CD', 'alias': 'Porch node'});
  m.nodes['49709C'] = FleetNode({'id': '49709C', 'alias': 'Recon'});
  for (final (mac, descr, type) in [
    (_bridge, 'DroneScout Bridge [mesh AB12CD]', 'SVC'),
    (_other, 'DroneScout Bridge', 'SVC'),
    (_plain, 'Flock camera', 'WIFI'),
  ]) {
    m.targets[mac] = Target(mac)
      ..descr = descr
      ..type = type
      ..dom = 'ble'
      ..first = m.now - 60
      ..last = m.now - 3
      ..hits = 9
      // the porch heard it last, the Recon 20 s before
      ..seen = [Seen('49709C', -80, 20), Seen('AB12CD', -70, 0)];
  }
  return (m, s);
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('when ours was heard and by whom: the node that heard it last, or this phone when newer; kept', () async {
    final (m, s) = await _app();
    final h = dsLastHeard(m, _bridge)!;
    expect(h.by, 'Porch node');
    expect(h.at, m.targets[_bridge]!.last);
    // this phone heard its ping since: the phone's
    DroneScout.I.bridgeSeen[_bridge] = DateTime.now();
    expect(dsLastHeard(m, _bridge)!.by, 'this phone');
    expect(dsLastHeard(m, 'AA:BB:CC:99:99:99'), isNull, reason: 'heard by nothing');

    expect(dsIsOurs(_bridge), isFalse);
    dsSetOurs(_bridge.toLowerCase(), true);
    expect(dsIsOurs(_bridge), isTrue);
    expect(s.dsOurs, {_bridge}, reason: 'kept by its address, upper case');
    await Future<void>.delayed(Duration.zero);
    final again = Settings();
    await again.load();
    expect(again.dsOurs, {_bridge}, reason: 'kept across a restart');
    dsSetOurs(_bridge, false);
    expect(dsIsOurs(_bridge), isFalse);
  });

  testWidgets("a bridge's page calls it ours; the Drones tab's line says it is on, then off", (t) async {
    t.view.physicalSize = const Size(412 * 3, 2400 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    late Model m;
    late Settings s;
    await t.runAsync(() async => (m, s) = await _app());

    // a plain device: no button
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: _plain)));
    await t.pump(const Duration(milliseconds: 200));
    expect(find.byKey(const ValueKey('dsOurs')), findsNothing);

    // the bridge's page: This is ours; a tap, Ours, kept
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: _bridge)));
    await t.pump(const Duration(milliseconds: 200));
    expect(find.text('This is ours'), findsOneWidget);
    await t.tap(find.byKey(const ValueKey('dsOurs')));
    await t.pump(const Duration(milliseconds: 200));
    expect(find.text('Ours'), findsOneWidget);
    expect(s.dsOurs, {_bridge});

    // the Drones tab: ours on, heard by the porch just now; the other bridge (not ours) no line
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: DronesView())));
    await t.pump(const Duration(milliseconds: 200));
    expect(find.byKey(const ValueKey('dsOurs:$_bridge')), findsOneWidget);
    expect(find.byKey(const ValueKey('dsOurs:$_other')), findsNothing);
    expect(find.textContaining('DRONESCOUT'), findsOneWidget);
    expect(find.textContaining('ON  ·  heard by Porch node just now'), findsOneWidget);

    // a while unheard: off, and when it was last heard
    m.targets[_bridge]!.last = m.now - 300;
    m.changed();
    await t.pump(const Duration(milliseconds: 200));
    expect(find.textContaining('OFF  ·  last heard'), findsOneWidget);
    expect(find.textContaining('by Porch node'), findsOneWidget);

    // named: its name on the line
    m.aliases[_bridge] = {'alias': 'Porch bridge'};
    m.changed();
    await t.pump(const Duration(milliseconds: 200));
    expect(find.textContaining('DRONESCOUT  ·  PORCH BRIDGE'), findsOneWidget);

    // not ours any more: no line
    dsSetOurs(_bridge, false);
    await t.pump(const Duration(milliseconds: 200));
    expect(find.byKey(const ValueKey('dsOurs:$_bridge')), findsNothing);

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 6));
  });
}
