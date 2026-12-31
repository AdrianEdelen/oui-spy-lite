// Carrying a node with this device's own location ([Carry], data/node_ops.dart) when location is
// off, not allowed, or on: off or refused, nothing is carried and the person is told why (the
// node's page shows the carry's note only while a node is carried, so a tap that could not start
// said nothing: on Linux, where GNOME's Location Services is off until switched on, Carry did
// nothing at all). On, it carries and says so.
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:geolocator/geolocator.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/node_ops.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

class _Gps extends GeolocatorPlatform with MockPlatformInterfaceMixin {
  _Gps({this.on = true, this.permission = LocationPermission.whileInUse});
  final bool on;
  final LocationPermission permission;
  final streams = <StreamController<Position>>[];

  @override
  Future<bool> isLocationServiceEnabled() async => on;

  @override
  Future<LocationPermission> checkPermission() async => permission;

  @override
  Future<LocationPermission> requestPermission() async => permission;

  @override
  Stream<ServiceStatus> getServiceStatusStream() => const Stream.empty();

  @override
  Stream<Position> getPositionStream({LocationSettings? locationSettings}) {
    final c = StreamController<Position>();
    streams.add(c);
    return c.stream;
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  late Model m;
  late List<String> said;
  late StreamSubscription<String> sub;
  final before = GeolocatorPlatform.instance;

  setUp(() {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    said = [];
    sub = m.toasts.listen(said.add);
  });

  tearDown(() async {
    await Carry.I.stop();
    await sub.cancel();
    GeolocatorPlatform.instance = before;
  });

  test('location off: nothing carried, and the person is told why', () async {
    GeolocatorPlatform.instance = _Gps(on: false);
    await Carry.I.start('AAAA01');
    await Future<void>.delayed(Duration.zero);
    expect(Carry.I.nodes, isEmpty);
    expect(said, ["can't carry AAAA01: location is off on this phone"]);
  });

  test("on a computer it names the computer (GNOME's Location Services off: the Linux app's case)", () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.linux;
    addTearDown(() => debugDefaultTargetPlatformOverride = null);
    GeolocatorPlatform.instance = _Gps(on: false);
    await Carry.I.start('AAAA01');
    await Future<void>.delayed(Duration.zero);
    expect(Carry.I.nodes, isEmpty);
    expect(said, ["can't carry AAAA01: location is off on this computer"]);
  });

  test('location refused: nothing carried, and it says so', () async {
    GeolocatorPlatform.instance = _Gps(permission: LocationPermission.deniedForever);
    await Carry.I.start('AAAA01');
    await Future<void>.delayed(Duration.zero);
    expect(Carry.I.nodes, isEmpty);
    expect(said, ["can't carry AAAA01: location permission denied"]);
  });

  test('location on and allowed: carried, and said', () async {
    final gps = _Gps();
    GeolocatorPlatform.instance = gps;
    await Carry.I.start('AAAA01');
    await Future<void>.delayed(const Duration(milliseconds: 20));
    expect(Carry.I.nodes, ['AAAA01']);
    expect(said.single, startsWith('carrying AAAA01'));
    expect(gps.streams, hasLength(1), reason: 'one location stream, opened once');
  });
}
