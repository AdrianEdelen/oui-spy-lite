// The phone's GPS, followed so that it keeps coming, and left alone while location is off.
//
// Android stops a position stream when the app's screen goes: geolocator_android stops its
// location client when it is detached from the activity (a swipe away, or Android closing the
// screen of an app left in the background, as it does after a while), and the Dart side's
// subscription stays open and says nothing. Since 0.2.217 the app outlives its screen (its
// engine is the process's, LinkService keeps the process), so the wardrive's GPS, the fixes
// sent to the Recon and the map's own dot stayed silent until the process died: after a stop
// at home or a while indoors the fix never came back, until the phone was restarted. A
// [GpsKeep] listens again when the screen comes back, when the stream ends, and when no fix
// has come for a while (6 s, then twice as long each time none comes, up to 160 s).
//
// While the phone's location is switched off it asks for nothing: no stream, no position, until
// Android says location is on again (its service status, or a look at each check). Asking
// anyway was a bug a user reported (Android 17, 0.2.240: "repeatedly tries to access location
// before crashing"): on Android each listen runs Google Play services' settings check, which puts
// up "turn on device location"; declined, the app was back on screen, listened again ("the
// screen is back") and put it up again, a new one stacked on the last each time, with no way
// out. Its owners hear that location is off ([GpsKeep.new] onOff) and say so; detections,
// alerts and their sounds never needed location.
//
// The settings check also refuses with location on, when Google's location accuracy is turned
// off: declined once, the phone's own GPS (Android's LocationManager) is used from then on
// ([gpsPlain]), with no Google service and no question.
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:flutter/widgets.dart';
import 'package:geolocator/geolocator.dart';
import 'exp_flags.dart';
import 'gps_drift_filter.dart';
import 'steady.dart';
import 'gps_guard.dart';

/// The phone's location is switched on (Android's location, a Mac's Location Services). True
/// when the platform cannot say, so a device with no such switch is never left without a fix.
Future<bool> locationServiceOn() async {
  try {
    return await Geolocator.isLocationServiceEnabled();
  } catch (_) {
    return true;
  }
}

/// Google's settings check refused with the phone's location on (its accuracy switch off, its
/// question declined): positions come from Android's own GPS for the rest of the run, the
/// question never asked again ([gpsSettings]).
bool gpsPlain = false;

/// [s] as positions are asked for now: once Google's check has refused ([gpsPlain]), on Android
/// from the phone's own GPS (forceLocationManager), everything else as it was.
LocationSettings gpsSettings(LocationSettings s) {
  if (!gpsPlain || defaultTargetPlatform != TargetPlatform.android) return s;
  if (s is AndroidSettings) {
    return AndroidSettings(
      forceLocationManager: true,
      accuracy: s.accuracy,
      distanceFilter: s.distanceFilter,
      intervalDuration: s.intervalDuration,
      maxUpdateAge: s.maxUpdateAge,
      timeLimit: s.timeLimit,
      foregroundNotificationConfig: s.foregroundNotificationConfig,
      useMSLAltitude: s.useMSLAltitude,
    );
  }
  return AndroidSettings(forceLocationManager: true, accuracy: s.accuracy, distanceFilter: s.distanceFilter, timeLimit: s.timeLimit);
}

/// [e] came from asking for a position: true when it was Google's check refusing with location
/// on, so the phone's own GPS is used from now on ([gpsPlain]).
Future<bool> gpsRefused(Object e) async {
  if (e is! LocationServiceDisabledException || gpsPlain || defaultTargetPlatform != TargetPlatform.android) return false;
  if (!await locationServiceOn()) return false;
  gpsPlain = true;
  debugPrint("GPS: Google's location check refused with location on: the phone's own GPS from now on");
  return true;
}

/// [p] timed by the app's clock. In a car the radio's may be anything off the satellites', which time the fixes
/// (steady.dart): taken as they say, each was too old, or not yet taken, and the Recon had no place from it.
@visibleForTesting
Position timed(Position p) {
  if (!SteadyClock.I.car) return p;
  final at = SteadyClock.I.took(p.timestamp.millisecondsSinceEpoch / 1000);
  return Position(
    latitude: p.latitude,
    longitude: p.longitude,
    timestamp: DateTime.fromMillisecondsSinceEpoch((at * 1000).round()),
    accuracy: p.accuracy,
    altitude: p.altitude,
    altitudeAccuracy: p.altitudeAccuracy,
    heading: p.heading,
    headingAccuracy: p.headingAccuracy,
    speed: p.speed,
    speedAccuracy: p.speedAccuracy,
    floor: p.floor,
    isMocked: p.isMocked,
  );
}

class GpsKeep {
  GpsKeep(
    this._settings,
    this._onFix, {
    this.name = 'gps',
    void Function(Object e)? onError,
    void Function(bool off)? onOff,
    Duration quiet = const Duration(seconds: 6),
    Duration every = const Duration(seconds: 2),
    GpsDriftFilter? driftFilter, // exp-only: gpsDriftFilter
  }) : _onError = onError,
       _onOff = onOff,
       _quietFirst = quiet,
       _quiet = quiet,
       _drift = ExpFlags.gpsDriftFilter
           ? (driftFilter ?? GpsDriftFilter())
           : null {
    _start();
    try {
      _life = AppLifecycleListener(onResume: () => again('the screen is back'));
    } catch (_) {} // no Flutter binding (a plain test): no screen to come back
    try {
      // the moment location is switched on or off (Android); errors: each check looks instead
      _status = Geolocator.getServiceStatusStream().listen((s) => s == ServiceStatus.enabled ? _on() : _offNow(), onError: (Object _) {});
    } catch (_) {} // none here (a desktop, a test): each check looks instead
    _dog = Timer.periodic(every, (_) => _check());
  }

  final LocationSettings Function() _settings;
  final void Function(Position p) _onFix;
  final void Function(Object e)? _onError;
  final void Function(bool off)? _onOff;

  /// What it follows the GPS for, in the log line of each new listen.
  final String name;

  /// Times are read through this (tests).
  @visibleForTesting
  static DateTime Function() now = timeNow;

  final Duration _quietFirst;
  Duration get _quietMax => _quietFirst * 8;

  StreamSubscription<Position>? _sub;
  StreamSubscription<ServiceStatus>? _status;
  AppLifecycleListener? _life;
  Timer? _dog;
  bool _closed = false;
  DateTime _since = now(); // the last fix, or the last listen
  Duration _quiet;
  DateTime? _lastSample;
  final _guard=GpsGuard();
  final GpsDriftFilter? _drift; // exp-only: gpsDriftFilter

  /// The phone's location is off: nothing is asked for until it is on.
  bool get off => _off;
  bool _off = false;
  bool _looking = false; // a look at whether location is on, under way
  int _offChecks = 0;

  /// How many times it listened again (tests, the log).
  int restarts = 0;

  /// Listens, once the phone's location is on (looked at first: listening while it is off is
  /// what put Android's question up).
  Future<void> _start() async {
    if (_closed || _looking) return;
    _looking = true;
    final on = await locationServiceOn();
    _looking = false;
    if (_closed || _sub != null) return;
    if (!on) return _setOff(true);
    _setOff(false);
    _listen();
  }

  void _setOff(bool off) {
    _since = now();
    if (off == _off) return;
    _off = off;
    _offChecks = 0;
    if (!off) _quiet = _quietFirst;
    debugPrint('GPS $name: location is ${off ? 'off: asking for nothing until it is on' : 'on'}');
    _onOff?.call(off);
  }

  void _listen() {
    _since = now();
    try {
      _sub = Geolocator.getPositionStream(locationSettings: gpsSettings(_settings())).listen(
        (p) {
          // Cached Android callbacks during signal loss must not keep the watchdog alive.
          final fix = timed(p);
          final received = now();
          final age = received.difference(fix.timestamp);
          if (age >= const Duration(seconds: 3) || age < const Duration(seconds: -1)) return;
          final previous = _lastSample;
          if (previous != null && !p.timestamp.isAfter(previous) &&
              received.difference(_since).abs() < const Duration(seconds: 3)) {
            return;
          }
          if (!fix.accuracy.isFinite || fix.accuracy <= 0 ||
              !fix.latitude.isFinite || !fix.longitude.isFinite ||
              fix.latitude.abs() > 90 || fix.longitude.abs() > 180 ||
              (fix.latitude == 0 && fix.longitude == 0)) {
            return;
          }
          Position out = fix;
          if (ExpFlags.gpsDriftFilter && _drift != null) {
            final res = _drift.filter(
              GpsSample(
                lat: fix.latitude,
                lon: fix.longitude,
                t: fix.timestamp.millisecondsSinceEpoch / 1000,
                acc: fix.accuracy,
                speed: fix.speed.isFinite && fix.speed >= 0 ? fix.speed : null,
                speedAcc: fix.speedAccuracy.isFinite && fix.speedAccuracy > 0
                    ? fix.speedAccuracy
                    : null,
                heading: fix.heading.isFinite &&
                        fix.heading >= 0 &&
                        !(fix.heading == 0 && !(fix.headingAccuracy > 0))
                    ? fix.heading
                    : null,
              ),
            );
            if (res == null) return;
            if (res.held || res.state == GpsMotionState.anchored) {
              out = Position(
                latitude: res.lat,
                longitude: res.lon,
                timestamp: fix.timestamp,
                accuracy: res.acc,
                altitude: fix.altitude,
                altitudeAccuracy: fix.altitudeAccuracy,
                heading: 0.0,
                headingAccuracy: 0.0,
                speed: 0.0,
                speedAccuracy: fix.speedAccuracy,
                floor: fix.floor,
                isMocked: fix.isMocked,
              );
            }
          } else {
            if (!_guard.take(fix.latitude, fix.longitude, fix.timestamp.millisecondsSinceEpoch / 1000,
                fix.accuracy, fix.speed.isFinite && fix.speed >= 0 ? fix.speed : null)) {
              return;
            }
          }
          _lastSample = p.timestamp;
          _since = received;
          _quiet = _quietFirst;
          _onFix(ExpFlags.gpsDriftFilter ? out : fix);
        },
        onError: (Object e) {
          if (e is LocationServiceDisabledException) _refused(e);
          _onError?.call(e);
        },
        // the stream gone: listened to again at the next check
        onDone: () => _since = DateTime.fromMillisecondsSinceEpoch(0),
      );
    } catch (e) {
      _sub = null;
      _since = DateTime.fromMillisecondsSinceEpoch(0);
      _onError?.call(e);
    }
  }

  /// The stream said location is off (switched off, or Google's question declined): it goes.
  /// With location on that was Google's check: the phone's own GPS from now on. Otherwise it
  /// waits for location.
  Future<void> _refused(Object e) async {
    final old = _sub;
    _sub = null;
    try {
      await old?.cancel().timeout(const Duration(seconds: 3));
    } catch (_) {}
    if (_closed) return;
    if (await gpsRefused(e)) return _start();
    _setOff(!await locationServiceOn() || gpsPlain);
    if (!_off) _since = DateTime.fromMillisecondsSinceEpoch(0); // on after all: at the next check
  }

  /// Android says location went off: the stream goes (nothing would come), nothing is asked.
  void _offNow() {
    if (_closed) return;
    final old = _sub;
    _sub = null;
    old?.cancel().catchError((Object _) {});
    _setOff(true);
  }

  /// Android says location is on: listened to at once if it was waiting for it.
  void _on() {
    if (_closed || (!_off && _sub != null)) return;
    _start();
  }

  void _check() {
    if (_closed) return;
    if (_off) {
      // waiting for location: looked at every sixth check (30 s) besides Android's word, which
      // a phone asleep can miss
      if (++_offChecks % 6 == 0) _start();
      return;
    }
    if (_sub == null && _looking) return;
    if (now().difference(_since) < _quiet) return;
    final was = _quiet;
    _quiet = _quiet * 2 > _quietMax ? _quietMax : _quiet * 2;
    again('no fix for ${was.inSeconds} s');
  }

  /// Drops the stream and listens again, once location is on (with it off, only looks).
  Future<void> again(String why) async {
    if (_closed) return;
    if (_off) return _start();
    restarts++;
    debugPrint('GPS $name: listening again ($why)');
    final old = _sub;
    _sub = null;
    _since = now();
    try {
      await old?.cancel().timeout(const Duration(seconds: 3));
    } catch (_) {}
    if (!_closed && _sub == null) await _start();
  }

  /// Stops following the GPS for good.
  Future<void> cancel() async {
    _closed = true;
    _dog?.cancel();
    _life?.dispose();
    final st = _status;
    _status = null;
    try {
      await st?.cancel();
    } catch (_) {}
    final s = _sub;
    _sub = null;
    try {
      await s?.cancel();
    } catch (_) {}
  }
}
