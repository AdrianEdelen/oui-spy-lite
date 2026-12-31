// How often a car's screen is drawn. A radio's chip is ten or twenty times slower than a phone's: asked for sixty
// pictures a second it does nothing but draw, and a tap waits behind them. So each picture is asked for when the
// chip has had time for the one before and for everything else (the Recon's lines, the database, a finger on
// the glass): fewer of them, evenly, and no slower than it must be. A radio that keeps up is left alone, and so is a
// phone.
import 'dart:async';
import 'dart:math' as math;
import 'dart:ui' show FrameTiming;

import 'package:flutter/widgets.dart';

import 'data/car_screen.dart' show CarScreen;

/// How many of the screen's own pictures each one of the app's stands for ([each]), by what the last ones
/// took.
class CarPace {
  CarPace({this.screen = 1 / 60});

  /// One picture of the screen (s).
  double screen;

  /// The share of its thread the drawing may take; the rest is for the lines, the database and the fingers.
  static const share = 0.6;

  /// Never fewer than one picture in so many of the screen's: about eight a second.
  static const most = 8;
  static const _keep = 24;
  final _build = <double>[], _raster = <double>[];
  var _at = 0;

  /// 1: every picture of the screen.
  int get each => _each;
  var _each = 1;

  /// A picture took [build] s to work out and [raster] s to draw.
  void took(double build, double raster) {
    if (_build.length < _keep) {
      _build.add(build);
      _raster.add(raster);
    } else {
      _build[_at % _keep] = build;
      _raster[_at % _keep] = raster;
    }
    _at++;
    if (_build.length < 8) return;
    var need = _mid(_build) / share;
    // (a raster thread that keeps up still counts the wait for the screen: up to a picture's time is no work)
    final drawn = _mid(_raster);
    if (drawn > screen * 1.25) need = math.max(need, drawn / 0.85);
    final n = need / screen;
    final up = (n - 0.1).ceil().clamp(1, most);
    // fewer at once when they take too long; more only when there is clearly room for them
    if (up > _each) {
      _each = up;
    } else if (n < _each - 1 - 0.15) {
      _each = math.max(up, _each - 1);
    }
  }

  static double _mid(List<double> l) => ([...l]..sort())[l.length * 6 ~/ 10];

  /// When the next picture may be asked for, one begun at [begun] (s): half a picture of the screen before it
  /// is due, so that it comes with the screen's next.
  double next(double begun) => _each <= 1 ? begun : begun + (_each - 0.5) * screen;
}

/// The app's own way to ask for pictures: [CarPace] in between while it is on a car's screen.
class CarBinding extends WidgetsFlutterBinding {
  /// In place of [WidgetsFlutterBinding.ensureInitialized], first thing in main().
  static WidgetsBinding start() {
    CarBinding();
    return WidgetsBinding.instance;
  }

  final pace = CarPace();
  final _clock = Stopwatch()..start();
  double _begun = -1;
  Timer? _due;

  double get _now => _clock.elapsedMicroseconds / 1e6;

  @override
  void initInstances() {
    super.initInstances();
    addTimingsCallback(_timed);
  }

  void _timed(List<FrameTiming> l) {
    if (!CarScreen.I.on) return;
    final hz = platformDispatcher.views.firstOrNull?.display.refreshRate ?? 60;
    pace.screen = 1 / (hz < 24 || hz > 240 ? 60 : hz);
    for (final t in l) {
      pace.took(t.buildDuration.inMicroseconds / 1e6, t.rasterDuration.inMicroseconds / 1e6);
    }
  }

  @override
  void handleBeginFrame(Duration? rawTimeStamp) {
    _begun = _now;
    super.handleBeginFrame(rawTimeStamp);
  }

  @override
  void scheduleFrame() {
    if (_due != null) return;
    final wait = CarScreen.I.on && framesEnabled && !hasScheduledFrame ? pace.next(_begun) - _now : 0.0;
    if (wait < 0.002) return super.scheduleFrame();
    _due = Timer(Duration(microseconds: (wait * 1e6).round()), () {
      _due = null;
      super.scheduleFrame();
    });
  }

  /// How often the car's screen is drawn now (1: every picture of the screen), null where this is not in use.
  @visibleForTesting
  static int? get eachNow => WidgetsBinding.instance is CarBinding ? (WidgetsBinding.instance as CarBinding).pace.each : null;
}
