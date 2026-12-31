// A hunt with no board that hunts (nothing on the link, or a board without Foxhunter): Foxhunt
// still opens the foxhunt map (the user: "Why does this open to this mode and not the map
// hybrid"), and this app hunts the device itself. Its signal is what the phone and its mesh hear
// of it, FIND IT's way (proximity_view.dart): the mesh node that hears it best, else a live
// wardrive sighting, else a probe request it sent lately. Its walk is logged by the app from the
// phone's GPS, a point each second it was heard ('app' points, as the board's older firmware has
// the app place its seconds: fox_hunt.dart FoxTrack.tag). The meter, the pulse and BUZZ go by the
// same readings. Nothing is sent to a board.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/foundation.dart' show visibleForTesting;

import '../data/fox_hunt.dart';
import '../data/fox_meter.dart';
import '../data/fox_track.dart';
import '../data/probes.dart';
import '../data/steady.dart';
import '../data/tri.dart' show triModel;
import '../data/wardrive.dart';
import '../main.dart' show App;

/// What the phone and its mesh hear of [mac] now: its signal, where it came from ('mesh' |
/// 'wardrive' | 'probe' | '') and when it was heard (FIND IT's, less the Recon's own hunt).
(int?, String, double) foxHeard(String mac) {
  if (!App.ready) return (null, '', 0);
  final m = App.I.m, k = mac.toUpperCase();
  final t = m.targets[k];
  if (t != null && t.best != null && m.now - t.last <= 20) return (t.best, 'mesh', t.last); // 20 s quiet: gone
  // a Foxhunter elsewhere on the mesh hunting it: its echo's signal (hunt_echo.dart)
  final e = m.echoOf(k);
  if (e != null && e.rssi != null && m.now - e.ts <= 20) return (e.rssi, 'mesh', e.ts);
  for (final kind in const ['ble', 'wifi', 'zigbee']) {
    final d = Wardrive.I.devices['$kind|$k'];
    // the latest sighting's signal, not the strongest ever (that only ever rises)
    if (d != null && d.rssiNow != null && m.now - d.rssiNowTs <= 20) return (d.rssiNow, 'wardrive', d.rssiNowTs);
  }
  final wall = clockNow();
  final p = Probes.I.live.asker(k)?.last;
  if (p != null && p.rssi != null && wall - p.ts <= 20) return (p.rssi, 'probe', p.ts);
  return (null, '', 0);
}

/// The app's own hunt of one device ([mac]), for the foxhunt map with no board that hunts.
class FoxAppHunt extends FoxHunt {
  FoxAppHunt({super.board, super.where, super.clock, (int?, String, double) Function(String mac)? heard}) : _heard = heard;
  static final I = FoxAppHunt();

  final (int?, String, double) Function(String mac)? _heard;
  double get _wall => clockNow();

  /// The device hunted ('' none), and whether its hunt was stopped (its walk kept till another).
  String mac = '';
  bool _ended = false;

  final _pts = <FoxPt>[];
  final _reads = <(double, double)>[];
  double _lastTs = 0;
  FoxScene? _scene;
  FoxEstimate _est = FoxEstimate.empty;
  Timer? _t;
  int _watchers = 0;

  /// Hunts [m] from now: a new walk.
  void start(String m) {
    mac = m.toUpperCase();
    _ended = false;
    _pts.clear();
    _reads.clear();
    _lastTs = 0;
    _est = FoxEstimate.empty;
    _scene = null;
    notifyListeners();
  }

  /// Stops it: its walk stays, ended, till another begins.
  void stop() {
    if (mac.isEmpty || _ended) return;
    _ended = true;
    _scene = null;
    notifyListeners();
  }

  @override
  bool get running => mac.isNotEmpty && !_ended;
  @override
  bool get hunting => running;
  @override
  String get target => mac;
  @override
  String get probe => '';
  @override
  String get huntKey => running ? mac : '';
  @override
  String get source => mac.isEmpty ? '' : 'app';

  @override
  FoxScene get scene => _scene ??= mac.isEmpty ? FoxScene.none : FoxScene(pts: List.unmodifiable(_pts), est: _est, target: mac, ended: _ended);

  @override
  List<(double, double)> meterReads({double since = 60}) {
    if (!running) return const [];
    final from = _wall - since;
    return [
      for (final r in _reads)
        if (r.$1 >= from) r,
    ];
  }

  @override
  FoxMeterRead get meter {
    if (!running) return const FoxMeterRead();
    double? best;
    for (final (_, v) in _reads) {
      if (best == null || v > best) best = v;
    }
    return foxMeter(meterReads(), now: _wall, best: best);
  }

  /// On view: a look each second at what is heard of it, and where the phone is.
  @override
  void watch(bool on) {
    _watchers = math.max(0, _watchers + (on ? 1 : -1));
    if (_watchers == 0) {
      _t?.cancel();
      _t = null;
      return;
    }
    _t ??= Timer.periodic(const Duration(seconds: 1), (_) => sample());
    // a first look at once, out of the build that put the map on view
    if (on) Timer.run(sample);
  }

  @override
  int get watchers => _watchers;

  /// What is heard of it now: a reading for the meter (and the pulse), and a point of the walk
  /// where the phone was then, when it was heard since the last.
  void sample() {
    if (!running) return;
    final (rssi, src, ts) = (_heard ?? foxHeard)(mac);
    if (rssi == null || ts <= _lastTs) return;
    _lastTs = ts;
    _reads.add((ts, rssi.toDouble()));
    _reads.removeWhere((r) => r.$1 < ts - 600);
    final at = where(ts);
    if (at != null) {
      _pts.add(FoxPt(ts: ts, lat: at.lat, lon: at.lon, rssi: rssi.toDouble(), acc: at.acc, src: src, gsrc: 'app'));
      // where it most likely is, worked out again as the walk grows (each fifth second once it is long)
      if (_pts.length < 30 || _pts.length % 5 == 0) _est = foxFix(_pts, foxModelFor(mac, src == 'probe' ? 'wifi' : 'ble', triModel), now: ts);
    }
    _scene = null;
    notifyListeners();
  }

  /// No hunt, nothing kept (tests: the app's one hunt between them).
  @visibleForTesting
  void reset() {
    mac = '';
    _ended = false;
    _pts.clear();
    _reads.clear();
    _lastTs = 0;
    _est = FoxEstimate.empty;
    _scene = null;
  }

  /// Clear walk: what the app walked goes.
  void clearWalk() {
    _pts.clear();
    _est = FoxEstimate.empty;
    _scene = null;
    notifyListeners();
  }
}
