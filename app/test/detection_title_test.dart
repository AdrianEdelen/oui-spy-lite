// A detection is titled by what it is, never "Unknown device" (the user: "if we get a detection,
// it shouldn't just say unknown device as the name but shoudl show what it is"): its drone's name,
// else why it was caught (its target's description, a Watch rule's, and on its page the feed's or
// a wardrive flag's), a drone maker's catch a drone, then its maker. A device nothing caught keeps
// its maker, or "Random address" / "Unknown device" (views/common.dart deviceTitle,
// detectionWhat; views/device_detail.dart).
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/data/watch.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/heard_here.dart' show droneDescr, droneMac;
import 'package:ouispy_mesh/views/map_view.dart' show ArtPin;
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;

late Model m;

void _app() {
  m = Model();
  final st = Settings();
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = LocalMesh(m, FakeLink(), store: MeshStore.test(null, false));
}

// no maker list in a test: these are nobody's, the first two by their own addresses
const _plain = '0C:11:22:33:44:55';
const _random = '0E:11:22:33:44:55';
const _flock = 'B4:E3:F9:01:02:03';
const _dji = '4C:43:F6:11:22:33';
const _axon = '00:25:DF:11:22:33';
const _ble = '0C:AA:BB:CC:DD:EE';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});

  late List<Rule> rules;
  setUp(() {
    _app();
    rules = Watch.I.rules;
    Watch.I.rules = [];
  });
  tearDown(() => Watch.I.rules = rules);

  test('a device nothing caught keeps its fallback', () {
    expect(deviceTitle(_plain), 'Unknown device');
    expect(deviceTitle(_random), 'Random address');
    expect(detectionWhat(_plain), isNull);
  });

  test('a detection is what it was caught for, never "Unknown device"', () {
    // its target's description, though the row came without one
    m.targets[_flock] = Target(_flock)
      ..descr = 'Flock camera'
      ..type = 'WIFI';
    expect(deviceTitle(_flock), 'Flock camera');
    // a mesh node's tag left off
    m.targets[_axon] = Target(_axon)..descr = 'Axon body camera [mesh 49709C]';
    expect(deviceTitle(_axon), 'Axon body camera');
    // a drone maker's catch is a drone, with what caught it
    m.targets[_dji] = Target(_dji)..descr = 'DJI OUI';
    expect(deviceTitle(_dji), 'Drone · DJI OUI');
    expect(deviceTitle(_dji, 'DJI CID (drones, RCs, Osmo)'), 'Drone · DJI CID (drones, RCs, Osmo)', reason: 'from the row\'s own reason');
    expect(deviceTitle(_ble, 'Remote ID broadcast (Bluetooth)'), 'Drone · Remote ID broadcast (Bluetooth)');
    // a Remote ID drone by its name
    m.ingestDrone({'mac': _ble, 'alias': 'Porch quad', 'last': m.now - 5}, notify: false);
    expect(deviceTitle(_ble), 'Porch quad');
  });

  test("a DroneScout bridge is a DroneScout, never a drone, though its name says drone (and an app from before listed it as one)", () {
    const bridge = 'D4:0A:11:22:33:02';
    m.ingestDet({'mac': bridge, 'descr': 'DroneScout Bridge', 'type': 'SVC', 'match': 'FFFA', 'dom': 'ble', 'ts': m.now - 5, 'node': '49709C'});
    expect(deviceTitle(bridge), 'DroneScout Bridge');
    expect(isDrone(m.dets.first), isFalse);
    expect(droneMac(m, bridge), isFalse);
    expect(droneDescr('DroneScout Bridge · Porch'), isFalse);
    expect(ArtPin.forDevice(mac: bridge, type: 'SVC', descr: 'DroneScout Bridge'), isNot(ArtPin.mavic));
    // the row an app from before made of it: still not a drone
    final old = Det.fromJson({'mac': bridge, 'descr': 'DRONE DroneScout Bridge', 'type': 'RID', 'dom': 'ble', 'ts': m.now - 50, 'node': '49709C'});
    expect(isDrone(old), isFalse);
    expect(ArtPin.forDevice(mac: bridge, type: 'RID', descr: 'DRONE DroneScout Bridge'), isNot(ArtPin.mavic));
    // a drone is still a drone
    expect(isDrone(Det.fromJson({'mac': _ble, 'descr': 'DRONE 1581F5BKD229H00D376F', 'type': 'RID', 'dom': 'ble', 'ts': m.now, 'node': '49709C'})), isTrue);
  });

  test('a Watch rule says what it is', () {
    Watch.I.rules = [Rule('OUI', '0C1122', 'Axon body camera')];
    expect(deviceTitle(_plain), 'Axon body camera');
    expect(deviceTitle(_random), 'Random address', reason: 'a device no rule catches keeps its fallback');
  });

  testWidgets("a detection's page: what it is from the feed or a wardrive flag, never \"Unknown device\"", (t) async {
    t.view.physicalSize = const Size(412 * 3, 2400 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    // the feed's detection of it (its target gone): the page says what caught it
    m.ingestDet({'mac': _plain, 'descr': 'Flipper Zero', 'type': 'BLE', 'dom': 'ble', 'ts': m.now - 30, 'node': '49709C'});
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: _plain)));
    await t.pump();
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('Flipper Zero'), findsWidgets);
    expect(find.text('Unknown device'), findsNothing);

    // a wardrive flag by a rule that goes by the name it advertises: the rule's words
    Watch.I.rules = [Rule('NAME', 'Pineapple', 'WiFi Pineapple')];
    final w = WdDevice(_random, 'wifi')..name = 'Pineapple_1A2B';
    Wardrive.I.devices['t|$_random'] = w;
    addTearDown(() => Wardrive.I.devices.remove('t|$_random'));
    await t.pumpWidget(const SizedBox()); // a page of its own, as each one opens
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: _random)));
    await t.pump();
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('WiFi Pineapple'), findsWidgets);
    expect(find.text('Random address'), findsNothing);
    expect(find.text('Unknown device'), findsNothing);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets('the Feed row of a drone maker catch says it is a drone', (t) async {
    m.ingestDet({'mac': _dji, 'descr': 'DJI OUI', 'type': 'BLE', 'dom': 'ble', 'ts': m.now - 5, 'node': '49709C'});
    final d = m.dets.firstWhere((x) => x.mac == _dji);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: DetRow(d))));
    await t.pump();
    expect(find.text('Drone · DJI OUI'), findsOneWidget);
    expect(find.text('Unknown device'), findsNothing);
    await t.pump(const Duration(seconds: 2));
  });
}
