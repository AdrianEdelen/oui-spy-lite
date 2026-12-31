// Linux's location: GeoClue (the geoclue-2.0 service) asked with the app's own id, the name of
// the desktop entry the app writes for itself, so GNOME's location prompt can find the app (with
// the package's name, ouispy_mesh, it found none and refused every time); "unable to determine"
// (Linux has nothing to ask beforehand) counted as allowed, so the maps show the computer where
// it is; and no GeoClue at all said in words, not a button that does nothing
// (lib/data/linux_location.dart). The GeoClue here is a fake on a private bus that, as GNOME's
// agent does, refuses an app it has no desktop entry for. A GeoClue that knows where the computer
// is already (a fixed place, another app's fix) says so while the client starts, and a computer
// that does not move says it once: the stream must not lose it (the geoclue package's own stream
// did, so a desktop's map never found itself, 2026-11-28).
import 'dart:async';
import 'dart:io';

import 'package:dbus/dbus.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:geoclue/geoclue.dart';
import 'package:geolocator_platform_interface/geolocator_platform_interface.dart';
import 'package:ouispy_mesh/data/desk_linux.dart';
import 'package:ouispy_mesh/data/linux_location.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _iClient = 'org.freedesktop.GeoClue2.Client', _iLocation = 'org.freedesktop.GeoClue2.Location';

/// GeoClue on a bus of its own: one client, a fix once started, only for the desktop ids it
/// has an entry for.
class _GeoClue {
  _GeoClue._(this._server, this._address, this._dir, this.knownAtStart);
  final DBusServer _server;
  final DBusAddress _address;
  final Directory _dir;
  DBusClient? _own;

  /// The desktop entries there are (an id GeoClue's agent can find).
  final known = <String>{DeskLinux.id};

  /// The desktop id each Start came with.
  final starts = <String>[];

  /// Where the computer is, known before a client starts (else found 50 ms after).
  final bool knownAtStart;

  static Future<_GeoClue> start({bool running = true, bool knownAtStart = false}) async {
    final dir = await Directory.systemTemp.createTemp('fgc');
    final server = DBusServer();
    final address = await server.listenAddress(DBusAddress.unix(dir: dir));
    final g = _GeoClue._(server, address, dir, knownAtStart);
    if (running) {
      final b = g._own = g.connect();
      await b.requestName('org.freedesktop.GeoClue2');
      final client = _Client(g);
      await b.registerObject(_Manager(client));
      await b.registerObject(client);
      await b.registerObject(_Location());
    }
    return g;
  }

  DBusClient connect() => DBusClient(_address, authClient: DBusAuthClient(uid: '1000', requestUnixFd: false));

  /// A manager on a connection of its own, as the app makes one for each ask.
  GeoClueManager manager() => GeoClueManager(bus: connect());

  Future<void> close() async {
    await _own?.close();
    await _server.close();
    await _dir.delete(recursive: true);
  }
}

class _Manager extends DBusObject {
  _Manager(this.one) : super(DBusObjectPath('/org/freedesktop/GeoClue2/Manager'));
  final _Client one;
  @override
  Future<DBusMethodResponse> handleMethodCall(DBusMethodCall c) async =>
      c.name == 'GetClient' || c.name == 'CreateClient' ? DBusMethodSuccessResponse([one.path]) : DBusMethodErrorResponse.unknownMethod();
  @override
  Future<DBusMethodResponse> getAllProperties(String interface) async =>
      DBusGetAllPropertiesResponse({'InUse': const DBusBoolean(false), 'AvailableAccuracyLevel': const DBusUint32(8)});
}

class _Client extends DBusObject {
  _Client(this.g) : super(DBusObjectPath('/org/freedesktop/GeoClue2/Client/1'));
  final _GeoClue g;
  String desktopId = '';
  bool active = false, fixed = false;
  final _props = <String, DBusValue>{'RequestedAccuracyLevel': const DBusUint32(0), 'DistanceThreshold': const DBusUint32(0), 'TimeThreshold': const DBusUint32(0)};

  Map<String, DBusValue> get _all => {
    ..._props,
    'DesktopId': DBusString(desktopId),
    'Active': DBusBoolean(active),
    'Location': DBusObjectPath(fixed ? '/org/freedesktop/GeoClue2/Location/1' : '/'),
  };

  @override
  Future<DBusMethodResponse> handleMethodCall(DBusMethodCall c) async {
    if (c.interface != _iClient) return DBusMethodErrorResponse.unknownInterface();
    switch (c.name) {
      case 'Start':
        g.starts.add(desktopId);
        // GNOME's agent: an app with no desktop entry of that name is refused, never asked about
        if (!g.known.contains(desktopId)) return DBusMethodErrorResponse.accessDenied("'$desktopId' disallowed, no agent for UID 1000");
        active = true;
        if (g.knownAtStart) {
          // as GeoClue with a place known: the Location property changes before Start answers,
          // and no other change comes while the computer stays where it is
          fixed = true;
          emitPropertiesChanged(_iClient, changedProperties: {'Location': _all['Location']!});
          return DBusMethodSuccessResponse();
        }
        // the fix a moment after, as GeoClue finds one: the Location property changes
        Timer(const Duration(milliseconds: 50), () {
          if (!active) return;
          fixed = true;
          emitPropertiesChanged(_iClient, changedProperties: {'Location': _all['Location']!});
        });
        return DBusMethodSuccessResponse();
      case 'Stop':
        active = fixed = false;
        return DBusMethodSuccessResponse();
    }
    return DBusMethodErrorResponse.unknownMethod();
  }

  @override
  Future<DBusMethodResponse> setProperty(String interface, String name, DBusValue value) async {
    if (name == 'DesktopId') {
      desktopId = value.asString();
    } else {
      _props[name] = value;
    }
    return DBusMethodSuccessResponse();
  }

  @override
  Future<DBusMethodResponse> getProperty(String interface, String name) async =>
      _all.containsKey(name) ? DBusGetPropertyResponse(_all[name]!) : DBusMethodErrorResponse.unknownProperty();

  @override
  Future<DBusMethodResponse> getAllProperties(String interface) async => DBusGetAllPropertiesResponse(_all);
}

class _Location extends DBusObject {
  _Location() : super(DBusObjectPath('/org/freedesktop/GeoClue2/Location/1'));
  @override
  Future<DBusMethodResponse> getAllProperties(String interface) async => interface != _iLocation
      ? DBusGetAllPropertiesResponse({})
      : DBusGetAllPropertiesResponse({
          'Latitude': const DBusDouble(51.4778),
          'Longitude': const DBusDouble(-0.0015),
          'Accuracy': const DBusDouble(25),
          'Altitude': const DBusDouble(-1.7976931348623157e308),
          'Speed': const DBusDouble(-1),
          'Heading': const DBusDouble(-1),
          'Description': const DBusString(''),
          'Timestamp': DBusStruct([DBusUint64(DateTime.now().millisecondsSinceEpoch ~/ 1000), const DBusUint64(0)]),
        });
}

/// What geolocator_linux would be (only its stream is wanted, and LinuxLocation does that).
class _Inner extends GeolocatorPlatform {
  @override
  Future<LocationPermission> checkPermission() async => LocationPermission.unableToDetermine;
}

void main() {
  test("GeoClue is asked with the app's own id, its desktop entry's name, and a fix comes; with the package's name it was refused", () async {
    final g = await _GeoClue.start();
    addTearDown(g.close);
    final loc = LinuxLocation(_Inner(), manager: g.manager);
    final p = await loc.getPositionStream(locationSettings: const LocationSettings(accuracy: LocationAccuracy.best)).first.timeout(const Duration(seconds: 5));
    expect((p.latitude, p.longitude, p.accuracy), (51.4778, -0.0015, 25.0));
    expect(g.starts, [DeskLinux.id]);
    final once = await loc.getCurrentPosition().timeout(const Duration(seconds: 5));
    expect(once.latitude, 51.4778);

    // as geolocator_linux asked: by the package's name, which no desktop entry has
    final before = LinuxLocation(_Inner(), desktopId: 'ouispy_mesh', manager: g.manager);
    await expectLater(before.getPositionStream().first.timeout(const Duration(seconds: 5)), throwsA(isA<DBusAccessDeniedException>()));
  });

  test('a place GeoClue knows already, said while the client starts and never again, comes first', () async {
    final g = await _GeoClue.start(knownAtStart: true);
    addTearDown(g.close);
    final loc = LinuxLocation(_Inner(), manager: g.manager);
    final p = await loc.getPositionStream().first.timeout(const Duration(seconds: 5));
    expect((p.latitude, p.longitude), (51.4778, -0.0015));
    expect(g.starts, [DeskLinux.id]);
    await Future<void>.delayed(const Duration(milliseconds: 100));
    final once = await loc.getCurrentPosition().timeout(const Duration(seconds: 5));
    expect(once.latitude, 51.4778);
  });

  test("Linux's \"unable to determine\" lets a map follow the computer once the person has asked for its location in the app; elsewhere only an allow does", () async {
    SharedPreferences.setMockInitialValues({});
    LinuxLocation.agreed = false;
    debugDefaultTargetPlatformOverride = TargetPlatform.linux;
    try {
      expect(allowedHere(LocationPermission.unableToDetermine), isFalse, reason: 'a map never asks on its own: GNOME would put its question up');
      await LinuxLocation.asked(LocationPermission.unableToDetermine); // the map's you, Computer location, a wardrive
      expect(allowedHere(LocationPermission.unableToDetermine), isTrue);
      expect((await SharedPreferences.getInstance()).getBool('linuxLocationAgreed'), isTrue, reason: 'kept for the next launch');
      expect(allowedHere(LocationPermission.denied), isFalse);
      expect(allowedHere(LocationPermission.deniedForever), isFalse);
    } finally {
      debugDefaultTargetPlatformOverride = null;
    }
    expect(allowedHere(LocationPermission.unableToDetermine), isFalse, reason: 'a phone that cannot tell is not allowed');
    expect(allowedHere(LocationPermission.whileInUse), isTrue);
    expect(allowedHere(LocationPermission.always), isTrue);
    LinuxLocation.agreed = false;
  });

  test('no GeoClue on the computer is said in words; one there says nothing', () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.linux;
    final none = await _GeoClue.start(running: false);
    final there = await _GeoClue.start();
    try {
      expect(await LinuxLocation.whyNone(manager: none.manager), contains('GeoClue (the geoclue-2.0 package)'));
      expect(await LinuxLocation.whyNone(manager: there.manager), isNull);
    } finally {
      debugDefaultTargetPlatformOverride = null;
      await none.close();
      await there.close();
    }
    expect(await LinuxLocation.whyNone(manager: () => throw StateError('never asked')), isNull, reason: 'a phone has no GeoClue to miss');
  });
}
