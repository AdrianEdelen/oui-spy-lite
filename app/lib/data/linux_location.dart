// Linux: the computer's location comes from GeoClue (the geoclue-2.0 service on the system bus),
// through geolocator_linux, with two things changed:
//
// - GeoClue is told the app's id (com.colonelpanic.ouispy.ouispy_mesh, DeskLinux.id), the name of
//   the desktop entry the app writes for itself (desk_linux.dart). geolocator_linux tells it the
//   package's name (ouispy_mesh), and GNOME's location prompt finds the app asking by its
//   desktop entry: with none of that name, GNOME refused every request without asking.
// - Whether location is allowed cannot be told beforehand on Linux (geolocator_linux answers
//   LocationPermission.unableToDetermine: GeoClue's agent asks the desktop's own question when a
//   position is first wanted), and the maps took that answer for a no: they never showed the
//   computer where it is. Now it is a yes once the person has asked for this computer's location
//   in the app ([LinuxLocation.agreed]; [allowedHere]): a map that only shows where you are still
//   never asks on its own, as on a phone.
//
// - The stream hears GeoClue from before the client starts: GeoClue says a place it knows
//   already (a fixed one, or another app's fix) while the client starts, and a computer that does
//   not move says nothing after. The geoclue package's stream listened only once the client had
//   started and lost that first place, so a desktop's map never found itself.
//
// [whyNone] says, before a position is asked for, when there is no GeoClue to ask.
import 'dart:async';
import 'dart:io' show Platform;

import 'package:flutter/foundation.dart';
import 'package:geoclue/geoclue.dart';
import 'package:geolocator_platform_interface/geolocator_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'desk_linux.dart';
import 'steady.dart';

/// [p] lets the app use location now: allowed; or, on Linux, where nothing can be told beforehand
/// (unableToDetermine), once the person has asked for this computer's location in the app.
bool allowedHere(LocationPermission p) =>
    p == LocationPermission.whileInUse ||
    p == LocationPermission.always ||
    (p == LocationPermission.unableToDetermine && defaultTargetPlatform == TargetPlatform.linux && LinuxLocation.agreed);

class LinuxLocation extends GeolocatorPlatform {
  LinuxLocation(this._inner, {this.desktopId = DeskLinux.id, GeoClueManager Function()? manager}) : _manager = manager;

  final GeolocatorPlatform _inner;

  /// The name GeoClue (and its agent's prompt) knows the app by.
  final String desktopId;

  /// A manager of the test's own (null: GeoClue's own, on the system bus, one for each ask).
  final GeoClueManager Function()? _manager;

  /// In place of geolocator_linux's (main.dart, at launch), with [agreed] as it was left. Nothing
  /// off Linux.
  static Future<void> install() async {
    if (!Platform.isLinux) return;
    final inner = GeolocatorPlatform.instance;
    if (inner is! LinuxLocation) GeolocatorPlatform.instance = LinuxLocation(inner);
    try {
      agreed = (await SharedPreferences.getInstance()).getBool(_agreedKey) ?? false;
    } catch (_) {}
  }

  /// The person has asked for this computer's location in the app (the map's you, Computer
  /// location for a Recon, a wardrive): from then on a map may follow it without asking first.
  /// GeoClue's agent asks the desktop's own question at the first ask, and keeps the answer.
  static bool agreed = false;
  static const _agreedKey = 'linuxLocationAgreed';

  /// [p] answered an ask of the person's: on Linux, where it is always unableToDetermine, that
  /// ask is their yes ([agreed], kept).
  static Future<void> asked(LocationPermission p) async {
    if (p != LocationPermission.unableToDetermine || defaultTargetPlatform != TargetPlatform.linux || agreed) return;
    agreed = true;
    try {
      await (await SharedPreferences.getInstance()).setBool(_agreedKey, true);
    } catch (_) {}
  }

  /// Why this computer has no location to give, in the user's words; null when GeoClue answers
  /// (started by the system bus on the first ask, when it is installed but not running). Also
  /// null off Linux.
  static Future<String?> whyNone({GeoClueManager Function()? manager}) async {
    if (defaultTargetPlatform != TargetPlatform.linux) return null;
    final m = manager?.call() ?? GeoClueManager();
    try {
      await m.connect().timeout(const Duration(seconds: 5));
      return null;
    } catch (_) {
      return 'no location on this computer: it comes from GeoClue (the geoclue-2.0 package), which is not installed or not running';
    } finally {
      unawaited(m.close().catchError((Object _) {}));
    }
  }

  static GeoClueAccuracyLevel? _level(LocationSettings? s) => switch (s?.accuracy) {
    null => null,
    LocationAccuracy.reduced || LocationAccuracy.lowest => GeoClueAccuracyLevel.country,
    LocationAccuracy.low => GeoClueAccuracyLevel.city,
    LocationAccuracy.medium => GeoClueAccuracyLevel.neighborhood,
    LocationAccuracy.high => GeoClueAccuracyLevel.street,
    LocationAccuracy.best || LocationAccuracy.bestForNavigation => GeoClueAccuracyLevel.exact,
  };

  static Position _position(GeoClueLocation l) => Position(
    latitude: l.latitude,
    longitude: l.longitude,
    accuracy: l.accuracy,
    altitude: l.altitude ?? 0,
    altitudeAccuracy: 0,
    heading: l.heading ?? 0,
    headingAccuracy: 0,
    speed: l.speed ?? 0,
    speedAccuracy: 0,
    timestamp: l.timestamp ?? timeNow(),
  );

  @override
  Future<Position> getCurrentPosition({LocationSettings? locationSettings}) => GeoClue.getLocation(
    manager: _manager?.call(),
    desktopId: desktopId,
    accuracyLevel: _level(locationSettings),
    distanceThreshold: locationSettings?.distanceFilter,
    timeThreshold: locationSettings?.timeLimit?.inSeconds,
  ).then(_position);

  /// GeoClue's places as they come, the first one too: the client heard from before it starts,
  /// and a place GeoClue had already said once it has (it says it while the client starts).
  @override
  Stream<Position> getPositionStream({LocationSettings? locationSettings}) {
    final own = _manager == null;
    GeoClueManager? m;
    GeoClueClient? client;
    StreamSubscription<GeoClueLocation>? sub;
    GeoClueLocation? said;
    late final StreamController<Position> out;
    void say(GeoClueLocation l) {
      if (identical(l, said) || out.isClosed) return;
      said = l;
      out.add(_position(l));
    }

    out = StreamController<Position>(
      onListen: () async {
        try {
          final mm = m = _manager?.call() ?? GeoClueManager();
          await mm.connect();
          final c = client = await mm.getClient();
          await c.setDesktopId(desktopId);
          final level = _level(locationSettings);
          if (level != null) await c.setRequestedAccuracyLevel(level);
          final d = locationSettings?.distanceFilter;
          if (d != null) await c.setDistanceThreshold(d);
          final t = locationSettings?.timeLimit?.inSeconds;
          if (t != null) await c.setTimeThreshold(t);
          sub = c.locationUpdated.listen(say, onError: (Object e, StackTrace st) => out.isClosed ? null : out.addError(e, st));
          await c.start();
          if (c.location case final l?) say(l);
        } catch (e, st) {
          if (!out.isClosed) out.addError(e, st);
        }
      },
      onCancel: () async {
        await sub?.cancel();
        try {
          await client?.stop();
        } catch (_) {}
        if (own) {
          try {
            await m?.close();
          } catch (_) {}
        }
      },
    );
    return out.stream;
  }

  // ---- the rest as geolocator_linux has it

  @override
  Future<LocationPermission> checkPermission() => _inner.checkPermission();

  @override
  Future<LocationPermission> requestPermission() => _inner.requestPermission();

  @override
  Future<bool> isLocationServiceEnabled() => _inner.isLocationServiceEnabled();

  @override
  Future<Position?> getLastKnownPosition({bool forceLocationManager = false}) => _inner.getLastKnownPosition(forceLocationManager: forceLocationManager);

  @override
  Stream<ServiceStatus> getServiceStatusStream() => _inner.getServiceStatusStream();

  @override
  Future<LocationAccuracyStatus> requestTemporaryFullAccuracy({required String purposeKey}) => _inner.requestTemporaryFullAccuracy(purposeKey: purposeKey);

  @override
  Future<LocationAccuracyStatus> getLocationAccuracy() => _inner.getLocationAccuracy();

  @override
  Future<bool> openAppSettings() => _inner.openAppSettings();

  @override
  Future<bool> openLocationSettings() => _inner.openLocationSettings();
}
