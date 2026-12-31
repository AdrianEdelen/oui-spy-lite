// GpsKeep (data/gps_keep.dart): the phone's GPS listened to again when the stream goes
// silent (as Android leaves it when the app's screen closes), when it ends, and when the
// screen comes back; never once it is cancelled. With the phone's location switched off it
// asks for nothing at all (on Android each ask put up "turn on device location", and declining
// it brought the app back to the screen, which asked again: a user's "repeatedly tries to
// access location before crashing"), and it listens again the moment location is on. Google's
// settings check refusing with location on (its accuracy switch off) moves it to the phone's
// own GPS.
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:geolocator/geolocator.dart';
import 'package:ouispy_mesh/data/gps_keep.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';

class _Gps extends GeolocatorPlatform with MockPlatformInterfaceMixin {
  /// The phone's location switch.
  bool on = true;
  final status = StreamController<ServiceStatus>.broadcast();
  final streams = <StreamController<Position>>[];
  final settings = <LocationSettings?>[];

  @override
  Future<bool> isLocationServiceEnabled() async => on;

  @override
  Stream<ServiceStatus> getServiceStatusStream() => status.stream;

  @override
  Stream<Position> getPositionStream({LocationSettings? locationSettings}) {
    settings.add(locationSettings);
    final c = StreamController<Position>();
    streams.add(c);
    return c.stream;
  }
}

Position _at(double lat, [DateTime? stamp]) => Position(
  latitude: lat,
  longitude: -75,
  timestamp: stamp ?? DateTime.now(),
  accuracy: 5,
  altitude: 0,
  altitudeAccuracy: 0,
  heading: 0,
  headingAccuracy: 0,
  speed: 0,
  speedAccuracy: 0,
);

Future<void> _wait(int ms) => Future<void>.delayed(Duration(milliseconds: ms));

/// The app leaves the screen and comes back to it (Android's question declined does this).
void _away(TestWidgetsFlutterBinding b) {
  for (final s in [AppLifecycleState.inactive, AppLifecycleState.hidden, AppLifecycleState.paused, AppLifecycleState.hidden, AppLifecycleState.inactive, AppLifecycleState.resumed]) {
    b.handleAppLifecycleStateChanged(s);
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  late _Gps gps;
  setUp(() {
    GeolocatorPlatform.instance = gps = _Gps();
    gpsPlain = false;
  });
  tearDown(() => gpsPlain = false);

  test('tunnel replay cannot keep the stream alive or replace a recovered fix', () async {
    final got = <double>[];
    final k = GpsKeep(() => const LocationSettings(), (p) => got.add(p.latitude),
        quiet: const Duration(milliseconds: 200), every: const Duration(milliseconds: 20));
    addTearDown(k.cancel);
    await _wait(10);
    final entrance = _at(40);
    gps.streams.last.add(entrance);
    for (var i = 0; i < 8; i++) {
      await _wait(40);
      gps.streams.last.add(entrance);
    }
    expect(k.restarts, greaterThan(0));
    gps.streams.last.add(_at(42, DateTime.now().subtract(const Duration(seconds: 40))));
    gps.streams.last.add(_at(40.00001));
    gps.streams.last.add(entrance);
    await _wait(10);
    expect(got, [40, 40.00001]);
  });

  test('a silent stream is listened to again, later each time none comes; a fix resets that', () async {
    final got = <double>[];
    final k = GpsKeep(() => const LocationSettings(), (p) => got.add(p.latitude), quiet: const Duration(milliseconds: 200), every: const Duration(milliseconds: 20));
    addTearDown(k.cancel);
    await _wait(1); // it looks whether location is on first
    expect(gps.streams.length, 1);
    gps.streams.last.add(_at(40));
    await _wait(10);
    expect(got, [40]);
    // silent, as Android leaves it once the screen is gone: listened to again after 0.2 s
    await _wait(320);
    expect(gps.streams.length, 2);
    expect(gps.streams.first.hasListener, false, reason: 'the silent one dropped');
    // still nothing: the next try waits twice as long (0.4 s)
    await _wait(250);
    expect(gps.streams.length, 2);
    await _wait(300);
    expect(gps.streams.length, 3);
    // a fix on the new stream: it is kept, and the wait is back to 0.2 s
    gps.streams.last.add(_at(40.00001));
    await _wait(10);
    expect(got, [40, 40.00001]);
    await _wait(150);
    expect(gps.streams.length, 3, reason: 'a fix 0.15 s ago is no silence');
  });

  test('a stream that ends is listened to again at the next check', () async {
    final k = GpsKeep(() => const LocationSettings(), (_) {}, quiet: const Duration(seconds: 30), every: const Duration(milliseconds: 20));
    addTearDown(k.cancel);
    await _wait(1);
    await gps.streams.last.close();
    await _wait(80);
    expect(gps.streams.length, 2);
  });

  test('the screen coming back listens again; cancelled, nothing listens', () async {
    final k = GpsKeep(() => const LocationSettings(), (_) {}, quiet: const Duration(seconds: 30), every: const Duration(seconds: 1));
    final b = TestWidgetsFlutterBinding.instance;
    await _wait(1);
    for (final s in [AppLifecycleState.inactive, AppLifecycleState.hidden, AppLifecycleState.paused]) {
      b.handleAppLifecycleStateChanged(s);
    }
    expect(gps.streams.length, 1);
    for (final s in [AppLifecycleState.hidden, AppLifecycleState.inactive, AppLifecycleState.resumed]) {
      b.handleAppLifecycleStateChanged(s);
    }
    await _wait(10);
    expect(gps.streams.length, 2);
    expect(gps.streams.first.hasListener, false);
    await k.cancel();
    expect(gps.streams.last.hasListener, false);
    _away(b);
    await _wait(30);
    expect(gps.streams.length, 2, reason: 'cancelled: the screen coming back starts nothing');
  });

  test('location off: nothing is asked for, the quiet and the screen coming back ask nothing, switched on it listens at once', () async {
    gps.on = false;
    final offs = <bool>[];
    final k = GpsKeep(() => const LocationSettings(), (_) {}, onOff: offs.add, quiet: const Duration(milliseconds: 50), every: const Duration(milliseconds: 20));
    addTearDown(k.cancel);
    await _wait(1);
    expect(gps.streams, isEmpty, reason: 'no stream: on Android listening is what puts the question up');
    expect(k.off, isTrue);
    expect(offs, [true]);
    // declined, the question brings the app back to the screen: that asks nothing either
    for (var i = 0; i < 5; i++) {
      _away(TestWidgetsFlutterBinding.instance);
      await _wait(20);
    }
    await _wait(300); // many quiet spells
    expect(gps.streams, isEmpty);
    expect(k.restarts, 0);
    // switched on: Android says so, and it listens at once
    gps.on = true;
    gps.status.add(ServiceStatus.enabled);
    await _wait(5);
    expect(gps.streams.length, 1);
    expect(k.off, isFalse);
    expect(offs, [true, false]);
  });

  test('switched off while it follows: the stream goes, nothing more is asked until it is on', () async {
    final offs = <bool>[];
    final k = GpsKeep(() => const LocationSettings(), (_) {}, onOff: offs.add, quiet: const Duration(milliseconds: 50), every: const Duration(milliseconds: 10));
    addTearDown(k.cancel);
    await _wait(1);
    expect(gps.streams.length, 1);
    gps.on = false;
    gps.status.add(ServiceStatus.disabled);
    await _wait(5);
    expect(gps.streams.first.hasListener, isFalse);
    expect(k.off, isTrue);
    _away(TestWidgetsFlutterBinding.instance);
    await _wait(400);
    expect(gps.streams.length, 1, reason: 'no listen while it is off');
    gps.on = true;
    gps.status.add(ServiceStatus.enabled);
    await _wait(5);
    expect(gps.streams.length, 2);
    expect(gps.streams.last.hasListener, isTrue);
    expect(offs, [true, false]);
  });

  test("Android's word missed (a phone asleep): it looks again every sixth check", () async {
    gps.on = false;
    final k = GpsKeep(() => const LocationSettings(), (_) {}, every: const Duration(milliseconds: 10));
    addTearDown(k.cancel);
    await _wait(1);
    expect(gps.streams, isEmpty);
    gps.on = true; // no word from Android
    await _wait(120);
    expect(gps.streams.length, 1);
    expect(k.off, isFalse);
  });

  test('the stream says location is off and it is: it waits for it, asking nothing', () async {
    final k = GpsKeep(() => const LocationSettings(), (_) {}, quiet: const Duration(milliseconds: 50), every: const Duration(milliseconds: 10));
    addTearDown(k.cancel);
    await _wait(1);
    gps.on = false;
    gps.streams.last.addError(const LocationServiceDisabledException());
    await _wait(300);
    expect(gps.streams.length, 1);
    expect(gps.streams.first.hasListener, isFalse);
    expect(k.off, isTrue);
    expect(gpsPlain, isFalse);
  });

  test("Google's check refusing with location on (its question declined): the phone's own GPS from then on", () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.android;
    addTearDown(() => debugDefaultTargetPlatformOverride = null);
    final k = GpsKeep(
      () => AndroidSettings(accuracy: LocationAccuracy.bestForNavigation, intervalDuration: const Duration(milliseconds: 100)),
      (_) {},
      quiet: const Duration(seconds: 30),
      every: const Duration(milliseconds: 20),
    );
    addTearDown(k.cancel);
    await _wait(1);
    expect((gps.settings.last! as AndroidSettings).forceLocationManager, isFalse, reason: "Google's fused provider first");
    gps.streams.last.addError(const LocationServiceDisabledException());
    await _wait(10);
    expect(gpsPlain, isTrue);
    expect(gps.streams.length, 2);
    final s = gps.settings.last! as AndroidSettings;
    expect(s.forceLocationManager, isTrue);
    expect(s.accuracy, LocationAccuracy.bestForNavigation);
    expect(s.intervalDuration, const Duration(milliseconds: 100));
    expect(k.off, isFalse);
    // the rest of the run asks the same way: no question again
    expect((gpsSettings(const LocationSettings(accuracy: LocationAccuracy.high)) as AndroidSettings).forceLocationManager, isTrue);
  });
}
