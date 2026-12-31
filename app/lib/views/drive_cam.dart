// Drive: a map locked on you turns so the way you travel is up, the way a car's map does, with you
// where the lock keeps you: in the middle of the map. The user: "On the map, and wardriving, we
// need a way to make the map be up in the way we are traveling like google maps when we have a
// heading", then "So im driving, there should be a button toggle so the map always advances in
// front of us like google maps". You were drawn low on the map at first, the road ahead in view;
// the user (2026-12-01): "the icon has to be centered by lock, it just always keeps our heading vs
// the map", "The icon is too close to bottom of screen in drive mode. Center it".
//
// - One setting for the MAP tab and the wardrive maps ([WdMapPrefs.drive], kept on the phone):
//   the lock-on-me button's second step, and the DRIVE toggle in the MAP tab's lock banner. A map
//   drives while Drive is on and the map is locked on you; with the lock let go it is north up
//   again at once.
// - The way you travel is the GPS's own course ([MapGlide.courseNow]), run on round a bend
//   between fixes. Slower than [minMps] (a light, a jam, standing) the map keeps the way it last
//   turned to: a course at a crawl is mostly noise, and a car does not turn on the spot. Before
//   the first course it stays as it is.
// - It turns smoothly, the short way round ([tauS], [maxTurn]): a new course never snaps it. Drive turned
//   off with the lock kept, it turns back to north up the same way.
// - While it drives it is the only thing that moves the map (each map's glide asks it to: [kick]):
//   each frame the turn, then the move that keeps you in the middle.
import 'dart:math' as math;

import 'package:flutter/scheduler.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import 'map_glide.dart';
import 'wd_flag.dart' show WdMapPrefs;

class DriveCam extends ChangeNotifier {
  DriveCam(
    TickerProvider vsync, {
    required this.ctl,
    required this.glide,
    required this.locked,
    required this.shown,
    required this.where,
  }) {
    _ticker = vsync.createTicker(_tick);
  }

  final MapController ctl;

  /// Your glide: where you are drawn, and the way you travel.
  final MapGlide glide;

  /// The map is locked on you (and on nothing else).
  final bool Function() locked;

  /// The map is ready and on view: hidden, it holds still.
  final bool Function() shown;

  /// Where you are drawn now.
  final LatLng? Function() where;

  late final Ticker _ticker;

  /// Slower than this (m/s, about a brisk walk) the map keeps the way it last turned to.
  static const minMps = 1.5;

  /// How quickly it turns to a new course (s, a time constant), never faster than [maxTurn]
  /// (degrees a second: a half turn back to north up takes a second and a half) and, for its
  /// last few degrees, never slower than [minTurn] (it ends, not creeps).
  static const tauS = 0.5, maxTurn = 120.0, minTurn = 6.0;

  /// Drive on and the map locked on you: it turns with you.
  bool get on => WdMapPrefs.I.drive && locked();

  /// It moves the map: driving, or turning back to north up after.
  bool get active => on || _turned;

  /// Driving and turned by the way you travel: false until the first course comes.
  bool get turning => on && _way != null;

  double? _way; // the way you travel as last known (degrees true)
  bool _turned = false; // the map turned by it: undone when it stops
  Duration? _last;
  LatLng? _at; // where it put you on the last frame

  /// Something changed (a new fix, the lock, Drive, the map shown again): the map moved as it
  /// should be, frame by frame, until it is settled.
  void kick() {
    if (!shown() || !active) return; // hidden it holds still; shown again, its map kicks it
    if (!on && !locked()) return _north(); // the lock let go: north up at once
    if (!_ticker.isActive) {
      _last = null;
      _ticker.start();
    }
  }

  /// A gesture (a zoom) while it drives: you put back in the middle at once.
  void place() {
    final p = where();
    if (p == null || !shown()) return;
    ctl.move(p, ctl.camera.zoom);
  }

  /// North up where the map is (the lock let go).
  void _north() {
    if (_ticker.isActive) _ticker.stop();
    _turned = false;
    _at = null;
    if (ctl.camera.rotation != 0) ctl.rotate(0);
    notifyListeners();
  }

  void _tick(Duration e) {
    if (!shown()) {
      _ticker.stop();
      return;
    }
    if (!on && !locked()) return _north();
    final prev = _last;
    _last = e;
    final dtS = prev == null ? 1 / 60 : ((e - prev).inMicroseconds / 1e6).clamp(0.0, 0.1);
    final driving = on;
    final way = glide.courseNow(minMps: minMps);
    if (way != null) {
      final first = _way == null;
      _way = way;
      if (first) notifyListeners(); // the lock's note: it turns now
    }
    final cam = ctl.camera;
    // the turn: the way you travel up (driving; as it is before the first course), else north up
    final want = driving ? (_way == null ? cam.rotation : -_way!) : 0.0;
    final d = short(want - cam.rotation);
    final ease = d * (1 - math.exp(-dtS / tauS)), least = math.min(d.abs(), minTurn * dtS) * d.sign;
    final step = (ease.abs() < least.abs() ? least : ease).clamp(-maxTurn * dtS, maxTurn * dtS);
    final rot = d.abs() < 0.1 ? short(want) : short(cam.rotation + step);
    if (driving) _turned = true;
    if (rot != cam.rotation) ctl.rotate(rot);
    final p = where();
    if (p != null) ctl.move(p, ctl.camera.zoom);
    final settled = d.abs() < 0.1;
    final still = p == _at;
    _at = p;
    if (!settled || !still) return;
    // settled with you standing: no frames until something changes ([kick])
    _ticker.stop();
    if (!driving) {
      _turned = false;
      notifyListeners();
    }
  }

  /// [d] degrees as the same turn between -180 and 180: the short way round.
  static double short(double d) => (d + 180) % 360 - 180;

  @override
  void dispose() {
    _ticker.dispose();
    super.dispose();
  }
}
