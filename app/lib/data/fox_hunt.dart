// The hunt on this phone's maps: FIND IT's (fox_map.dart) and the foxhunt map, the hunt's own
// (fox_hunt_map.dart; the main MAP tab has none of it). While either is on view the board is asked
// for its walk every 2 s while it hunts (`fox track since <newest>`, its pages one after another:
// fox_track.dart), every 10 s while it does not (a hunt started on the Recon's own screen, an FPV
// channel's or the SDR's, shows up), once a minute from a board that refused it (updated firmware
// links up again and is asked then: recon_sync.dart); and each second Foxhunter heard its target
// at with no place on the walk is placed where the phone was then ([FoxTrack.tag]). Where the
// target is ([foxFix]) is worked out again as the walk grows, off the screen's thread: a long walk
// is thousands of grid cells over a hundred places, a few frames' work. The board is asked once
// at every link-up too (recon_sync.dart).
//
// What was walked stays on the maps when the hunt ends (STOP, the Recon's own screen, the link
// going), until a new hunt begins: the board's next answer forgets the walk, and the app's own
// seconds go with the target, so the walk as the maps last drew it is kept ([FoxScene.ended]).
// The same hunt again (the link back, Foxhunter on the same target) carries on from it: the
// seconds it had before, under what comes since. Clear walk clears it as well.
//
// The foxhunt map's strip reads the target's signal here ([meter], fox_meter.dart): Foxhunter's
// RSSI and FOX lines, and any hunt's walk at the seconds those have none of. With neither coming
// (RSSI lines that do not reach the phone over Bluetooth, a board with no position for its walk),
// Foxhunter's state line is asked for, as FIND IT asks it.
//
// A probe hunt (fox_probe.dart: Foxhunter hunting the device asking for a network, not a MAC) is
// a hunt like any other here: its key is its network ([huntKey]), its readings the FOXPROBE
// lines' (and FOX's), its walk the board's FOXPT points ("src":"probe"), placed by the app where
// the board had no position. Its readings come in bursts, so the meter holds the last one, its
// age shown, for [foxProbeHoldS].
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';

import 'blue_modes.dart';
import 'fox_meter.dart';
import 'fox_spin.dart';
import 'fox_track.dart';
import 'model.dart' show distM;
import 'steady.dart';
import 'tri.dart';
import 'wardrive.dart';

/// What a map draws of the hunt ([FoxHunt.scene]): the walk ([pts], oldest first), where the
/// target is and where it was loudest ([est]), the board's sweeps' bearing lines and their
/// crossing ([geo]). Made once for each change: every map that draws it draws the same.
class FoxScene {
  const FoxScene({this.pts = const [], this.est = FoxEstimate.empty, this.geo, this.spins = const [], this.target = '', this.probe = '', this.nofixS = 0, this.kept, this.ended = false, this.spinning});
  final List<FoxPt> pts;
  final FoxEstimate est;
  final FoxGeo? geo;

  /// The yagi's spins with true north, the newest first (fox_spin.dart): the heat's fans.
  final List<FoxSpin> spins;

  /// The spin under way, as far as it has turned (fox_spin.dart foxSpinLive): its fan lit heading
  /// by heading as it turns; null with none.
  final FoxSpin? spinning;

  /// The device hunted ('' none), or the network a probe hunt hunts the device asking for ([probe],
  /// '' none), and what the board said of its walk: seconds it had no position for, whether it
  /// keeps one at all (null: not said yet).
  final String target, probe;
  final int nofixS;
  final bool? kept;

  /// The hunt is over: its walk as the maps last drew it, kept till a new hunt begins.
  final bool ended;

  /// The same, ended.
  FoxScene get asEnded => FoxScene(pts: pts, est: est, geo: geo, spins: spins, target: target, probe: probe, nofixS: nofixS, kept: kept, ended: true);

  /// The sweeps' lines with a true bearing (those a map can draw).
  List<FoxLine> get lines => [
    for (final l in geo?.lines ?? const <FoxLine>[])
      if (l.brg != null) l,
  ];

  /// Where the sweeps' lines cross ([FoxGeo.est]): its middle and radius, null with none.
  ({double lat, double lon, double err})? get crossing {
    final g = geo, la = g?.estLat, lo = g?.estLon;
    return g == null || la == null || lo == null ? null : (lat: la, lon: lo, err: g.estErr);
  }

  /// The one best guess (the user: spin, then walk): where the walk's fit and the sweeps' crossing
  /// put the target, together, each counted by how close it says it is (1 / its radius squared),
  /// its radius theirs together but never less than half the way between them. Null unless both
  /// are there and agree (within 1.5 times their radii added): then each stays as it is.
  ({double lat, double lon, double err})? get together {
    final f = est.fix, c = crossing;
    if (f == null || c == null) return null;
    final e1 = math.max(1.0, f.err), e2 = math.max(1.0, c.err);
    final d = distM(f.lat, f.lon, c.lat, c.lon);
    if (d > 1.5 * (e1 + e2)) return null;
    final w1 = 1 / (e1 * e1), w2 = 1 / (e2 * e2);
    return (lat: (f.lat * w1 + c.lat * w2) / (w1 + w2), lon: (f.lon * w1 + c.lon * w2) / (w1 + w2), err: math.max(math.sqrt(1 / (w1 + w2)), d / 2));
  }

  /// Nothing to draw.
  bool get isEmpty => pts.isEmpty && est.fix == null && est.peak == null && lines.isEmpty && crossing == null;

  static const none = FoxScene();
}

/// The model a walk's fit takes for [mac] heard on [src] (FOXPT's radio): the phone's
/// triangulation model for its radio (Wi-Fi or Bluetooth, its calibration if it has one), P0
/// held looser than a node's (the Recon in a hand, its antenna turned this way and that); an
/// FPV transmitter or what the SDR hears has a P0 of its own, held loosest.
FoxModel foxModelFor(String mac, String src, TriModel m) {
  if (src == 'fpv' || src == 'sdr') return (p0: -40.0, p0Sd: 20.0, n: m.n, sigma: m.sigma);
  // (a probe hunt's readings are Wi-Fi probe requests)
  final dm = m.forDevice(mac, src == 'wifi' || src == 'probe' ? 'wifi' : 'ble');
  return (p0: dm.p0, p0Sd: math.max(src == 'zigbee' ? 12.0 : 6.0, dm.p0Sd), n: dm.n, sigma: m.sigma);
}

FoxEstimate _fitJob((List<FoxPt>, FoxModel, double) j) => foxFix(j.$1, j.$2, now: j.$3);

class FoxHunt extends ChangeNotifier {
  FoxHunt({Board? board, FoxPlace? Function(double t)? where, double Function()? clock}) : _board = board, _where = where, _clock = clock;
  static final I = FoxHunt();

  final Board? _board;
  Board get board => _board ?? Board.I;

  /// Where the phone was at a time (s): the wardrive's fixes, between the ones round it.
  final FoxPlace? Function(double t)? _where;
  FoxPlace? where(double t) {
    final w = _where;
    if (w != null) return w(t);
    final f = Wardrive.I.whereAt(t);
    return f == null ? null : (lat: f.lat, lon: f.lon, acc: f.acc);
  }

  final double Function()? _clock;
  double get _now => _clock?.call() ?? clockNow();

  /// Works out where the target is on the screen's own thread (tests: no isolate to wait on).
  @visibleForTesting
  bool fitInline = false;

  FoxTrack get track => board.ctl.foxTrack;

  /// The board on this phone hunts something now: Foxhunter's target (a MAC, or a probe hunt's
  /// network), or a hunt its walk says it has (another radio's, an FPV channel or the SDR's,
  /// hunted on the Recon's own screen).
  bool get hunting => board.unified && (huntKey.isNotEmpty || track.hunt != 0);

  /// A hunt runs, as the maps show it ([hunting]): not one whose target was let go, though the
  /// board's walk still has its number till its next answer says none ([_ended]).
  bool get running => board.unified && (huntKey.isNotEmpty || (track.hunt != 0 && track.hunt != _ended));

  /// The device Foxhunter hunts ('' none: another radio's hunt has no MAC, a probe hunt [probe]).
  String get target => board.unified && board.modeId == 'foxhunter' ? board.ctl.foxTarget : '';

  /// The network a probe hunt hunts the device asking for, as the board printed it ('' none:
  /// fox_probe.dart).
  String get probe => board.unified && board.modeId == 'foxhunter' && board.ctl.foxTarget.isEmpty ? board.ctl.foxProbe : '';

  /// What Foxhunter hunts, as one key: its MAC, or a probe hunt's network (`probe:` and its name,
  /// never a MAC's); '' none.
  String get huntKey {
    final t = target;
    if (t.isNotEmpty) return t;
    final p = probe;
    return p.isEmpty ? '' : 'probe:$p';
  }

  /// The radio the hunt is on: Foxhunter's target ('fox'), a probe hunt ('probe'), else its walk's
  /// ('fpv', 'sdr', ...; '' not said yet).
  String get source {
    if (target.isNotEmpty) return 'fox';
    if (probe.isNotEmpty) return 'probe';
    final b = track.board;
    return b.isEmpty ? '' : b.last.src;
  }

  /// A probe hunt's readings are held, their age shown, this long (s); any other hunt's are the
  /// signal for [foxLiveS].
  double get holdS => probe.isNotEmpty ? foxProbeHoldS : foxLiveS;

  // ------------------------------------------------------------ on view

  int _watchers = 0;
  Timer? _timer;
  int _ticks = 0;

  /// How many screens show the hunt now (tests).
  @visibleForTesting
  int get watchers => _watchers;

  /// A screen that shows the hunt came on view ([on]) or went: while any is up, the board is
  /// asked for its walk (every 2 s while it hunts), and its readings with no place on it placed
  /// here.
  void watch(bool on) {
    _watchers = math.max(0, _watchers + (on ? 1 : -1));
    if (_watchers == 0) {
      _timer?.cancel();
      _timer = null;
      return;
    }
    // a page coming on view is being built just now: what it finds here is told once that is done (a
    // page of the hunt under it cannot be built again before)
    _hush = true;
    _listen();
    _timer ??= Timer.periodic(const Duration(seconds: 1), (_) => _tick());
    if (on) _tick(ask: true);
    _hush = false;
  }

  bool _hush = false, _owed = false;

  void _tell() {
    if (!_hush) return notifyListeners();
    if (_owed) return;
    _owed = true;
    scheduleMicrotask(() {
      _owed = false;
      if (hasListeners) notifyListeners();
    });
  }

  bool _listening = false;

  void _listen() {
    if (_listening) return;
    _listening = true;
    board.addListener(_onBoard);
    _onBoard();
  }

  void _tick({bool ask = false}) {
    _ticks++;
    tag();
    if (!board.unified) return;
    // Foxhunter's target and nothing of it heard lately (its RSSI lines do not reach the phone,
    // its walk has no position to put a second at; a probe hunt between bursts): its state line,
    // every 2 s, for the meter (and a probe hunt's last probe)
    if (huntKey.isNotEmpty && _ticks.isEven && _heardAgo() > foxAskS) unawaited(board.foxAsk());
    final t = track;
    if (t.waiting(board.now)) return;
    // every 2 s while something is hunted; with nothing, every 10 s (a hunt started on the Recon's
    // own screen shows up); a board that refused `fox track`, once a minute (a usage line taken
    // for its answer that was another verb's)
    final every = t.kept == false ? 60 : (hunting ? 2 : 10);
    if (!ask && _ticks % every != 0) return;
    unawaited(board.foxTrackAsk());
  }

  // ------------------------------------------------------------ the app's own seconds

  /// The FOX lines' readings (polled by FIND IT), for a board whose RSSI lines do not reach
  /// the phone: (heard, dBm), the last couple of minutes.
  final _foxReads = <(double, int)>[];
  double _foxTs = 0;

  void _takeFoxLine() {
    final c = board.ctl;
    if (c.foxTs == _foxTs) return;
    _foxTs = c.foxTs;
    if (!c.foxTracking || c.foxRssi == 0 || c.foxAgoMs > 3000) return;
    final at = c.foxTs - c.foxAgoMs / 1000;
    if (_foxReads.isNotEmpty && (at - _foxReads.last.$1).abs() < 0.2) return; // the same reading again
    _foxReads.add((at, c.foxRssi));
    while (_foxReads.isNotEmpty && at - _foxReads.first.$1 > 150) {
      _foxReads.removeAt(0);
    }
  }

  /// The board's readings of its target, oldest first: its RSSI lines (a probe hunt's FOXPROBE
  /// lines), and the FOX lines' readings in the seconds those have none.
  List<(double, int)> _reads() {
    final net = probe, ph = board.ctl.probeHunt;
    final hist = net.isNotEmpty
        ? (probeSame(net, ph.ssid) && !ph.ended ? ph.reads : const <(double, int)>[])
        : [for (final p in board.fox.history.oldestFirst) (p.ts, p.rssi)];
    if (_foxReads.isEmpty) return hist;
    final secs = {for (final r in hist) r.$1.floor()};
    return [
      ...hist,
      for (final r in _foxReads)
        if (!secs.contains(r.$1.floor())) r,
    ]..sort((a, b) => a.$1.compareTo(b.$1));
  }

  String _was = '';
  bool _seenOne = false;
  double _since = 0;

  /// Places the board's readings it did not place itself where the phone was ([FoxTrack.tag]):
  /// the first hunt seen with what the board's lines held already, a later one (another target,
  /// or the same hunted again) from when it began (what was read before is another hunt's).
  void tag() {
    final mac = huntKey;
    if (mac != _was) {
      _since = mac.isEmpty || !_seenOne ? 0 : _now;
      _seenOne |= mac.isNotEmpty;
      _was = mac;
    }
    _takeFoxLine();
    final placed = track.tag(mac, _reads(), where, _now, from: _since);
    if (placed > 0) _onBoard();
  }

  // ------------------------------------------------------------ the meter

  /// Nothing heard of Foxhunter's target for this long (s): its state line is asked for.
  static const foxAskS = 4.0;

  /// How long ago (s) the target was last heard: its RSSI lines (a probe hunt's probes), its FOX
  /// lines, its walk.
  double _heardAgo() {
    final c = board.ctl;
    final pts = track.points;
    final probed = probe.isNotEmpty ? c.probeHunt.last : 0.0;
    final last = [board.fox.last, probed, c.foxTracking && c.foxRssi != 0 ? c.foxTs - c.foxAgoMs / 1000 : 0.0, pts.isEmpty ? 0.0 : pts.last.ts].reduce(math.max);
    return last <= 0 ? double.infinity : _now - last;
  }

  /// The target's readings for the hunt strip's meter, (s, dBm) oldest first, from [since] s ago:
  /// Foxhunter's target's from its RSSI and FOX lines (a probe hunt's FOXPROBE lines; from when it
  /// became the target), and any hunt's from its walk at the seconds those have none of (each
  /// second's mean). None while no hunt runs.
  List<(double, double)> meterReads({double since = 60}) {
    if (!running) return const [];
    final from = _now - since;
    final out = <(double, double)>[];
    final secs = <int>{};
    if (huntKey.isNotEmpty) {
      for (final (ts, r) in _reads()) {
        if (ts < from || ts < _since) continue;
        out.add((ts, r.toDouble()));
        secs.add(ts.floor());
      }
    }
    final pts = scene.pts;
    for (var i = pts.length - 1; i >= 0 && pts[i].ts >= from; i--) {
      if (!secs.contains(pts[i].ts.floor())) out.add((pts[i].ts, pts[i].rssi));
    }
    out.sort((a, b) => a.$1.compareTo(b.$1));
    return out;
  }

  List<FoxPt>? _bestOf;
  double? _bestWalk;

  /// The loudest the walk [pts] heard the target at: each second's loudest reading.
  double? _walkBest(List<FoxPt> pts) {
    if (identical(pts, _bestOf)) return _bestWalk;
    double? b;
    for (final p in pts) {
      final v = p.max < 0 ? math.max(p.max.toDouble(), p.rssi) : p.rssi;
      if (b == null || v > b) b = v;
    }
    _bestOf = pts;
    return _bestWalk = b;
  }

  /// What the hunt strip's meter reads out now ([foxMeter]): the signal, the strongest of the hunt
  /// so far (its walk's loudest second, its lines' readings since it began), which way it goes. A
  /// probe hunt's last reading is held between its bursts, its age shown ([holdS]).
  FoxMeterRead get meter {
    if (!running) return const FoxMeterRead();
    var best = _walkBest(scene.pts);
    if (huntKey.isNotEmpty) {
      for (final (ts, r) in _reads()) {
        if (ts >= _since && (best == null || r > best)) best = r.toDouble();
      }
    }
    final hold = holdS;
    return foxMeter(meterReads(since: math.max(60, hold)), now: _now, best: best, holdS: hold);
  }

  // ------------------------------------------------------------ what the maps draw

  Object? _seen;
  FoxScene? _scene;

  // the hunt's target as of the last change, and the number of a hunt whose target was let go
  String _mac = '';
  int _ended = 0;
  bool _wasRunning = false;

  // the walk as the maps showed it at the last change while a hunt ran, and whose it was (target,
  // hunt); the walk of a hunt that ended, kept till a new one begins, and whose
  FoxScene? _last, _kept;
  (String, int) _lastOf = ('', 0), _keptOf = ('', 0);
  int _clears = 0;

  /// The walk kept of the hunt that ended (tests).
  @visibleForTesting
  FoxScene? get keptWalk => _kept;

  /// What a map draws of the hunt now: the one running, else the last one's walk as it was when it
  /// ended ([FoxScene.ended]) till a new hunt begins, else none. Where the target is comes from the
  /// walk a moment ago (worked out again as it grows); never another hunt's.
  FoxScene get scene => _scene ??= _shown();

  FoxScene _shown() {
    final kept = _kept;
    if (!running) return kept ?? FoxScene.none;
    final t = track;
    final est = _fitOf == (huntKey, t.hunt) ? estimate : FoxEstimate.empty;
    final geo = board.ctl.geo;
    final live = FoxScene(
      pts: t.points,
      est: est,
      geo: geo,
      spins: foxSpins(geo, board.ctl.sweep),
      spinning: foxSpinLive(geo, board.ctl.sweep, board.ctl.headingAt(board.now)),
      target: target,
      probe: probe,
      nofixS: t.nofixS,
      kept: t.kept,
    );
    if (kept == null) return live;
    // the same hunt again (the link went and came back): the seconds walked before it, under
    // what has come since; once the board has given them all back, nothing more is kept
    final before = _notIn(kept.pts, live.pts);
    if (before.isEmpty) {
      _kept = null;
      return live;
    }
    final pts = List<FoxPt>.unmodifiable([...before, ...live.pts]..sort((a, b) => a.ts.compareTo(b.ts)));
    return FoxScene(
      pts: pts,
      est: est.fix != null || est.peak != null ? est : kept.est,
      geo: live.geo ?? kept.geo,
      spins: live.geo != null ? live.spins : kept.spins,
      spinning: live.spinning,
      target: live.target,
      probe: live.probe,
      nofixS: live.nofixS,
      kept: live.kept,
    );
  }

  /// The points of [kept] that [live] has not got: the board's by their number in the hunt, any by
  /// a point of [live] within 0.75 s of it (the app's own seconds, or the board's re-sent).
  static List<FoxPt> _notIn(List<FoxPt> kept, List<FoxPt> live) {
    final ids = {
      for (final p in live)
        if (!p.byApp && p.i > 0) (p.h, p.i),
    };
    final ts = [for (final p in live) p.ts]..sort();
    bool near(double t) {
      var lo = 0, hi = ts.length;
      while (lo < hi) {
        final mid = (lo + hi) >> 1;
        if (ts[mid] < t) {
          lo = mid + 1;
        } else {
          hi = mid;
        }
      }
      return (lo < ts.length && ts[lo] - t < 0.75) || (lo > 0 && t - ts[lo - 1] < 0.75);
    }

    return [
      for (final p in kept)
        if (!((!p.byApp && ids.contains((p.h, p.i))) || near(p.ts))) p,
    ];
  }

  /// The hunt of [mac] numbered [hunt] is the kept walk's own (its target, and its number unless
  /// either is not known: 0, firmware that keeps no walk or one not answered yet).
  bool _sameHunt(String mac, int hunt) {
    final (km, kh) = _keptOf;
    return mac == km && (hunt == kh || hunt == 0 || kh == 0);
  }

  void _onBoard() {
    _takeFoxLine(); // (each FOX line as it comes: the tick sees only the last)
    final t = track;
    final mac = huntKey;
    // Clear walk: what was walked goes, kept or not
    if (t.cleared != _clears) {
      _clears = t.cleared;
      _kept = _last = null;
    }
    // Foxhunter's target let go: its hunt is over, though the board's walk has its number till the
    // board's next answer says none
    if (mac.isEmpty && _mac.isNotEmpty && t.hunt != 0) _ended = t.hunt;
    if (t.hunt == 0) _ended = 0;
    _mac = mac;
    final runs = running;
    // the hunt ended (or the link went): what was walked stays on the maps till a new hunt begins
    if (_wasRunning && !runs) {
      final l = _last;
      if (l != null && l.pts.isNotEmpty) {
        _kept = l.asEnded;
        _keptOf = _lastOf;
      }
      _last = null;
    }
    if (runs && _kept != null && !_sameHunt(mac, t.hunt)) _kept = null; // a new hunt: its own walk
    _wasRunning = runs;
    // (a spin's sweep lines too: the spin under way lights its fan as it turns)
    final key = (t.version, board.ctl.geo, board.ctl.sweep, mac, runs, _kept);
    if (key == _seen) return;
    _seen = key;
    _scene = null;
    if (runs) {
      _last = scene;
      _lastOf = (mac, t.hunt);
    }
    _fitSoon();
    _tell();
  }

  // ------------------------------------------------------------ where the target is

  /// Where the target is, from the walk as it was at [_fitFor] (of the hunt [_fitOf]).
  FoxEstimate estimate = FoxEstimate.empty;
  int _fitFor = -1;
  (String, int)? _fitOf;
  bool _fitting = false;
  Timer? _fitT;

  /// The model for the walk: the radio its board said (its newest point's; a probe hunt's Wi-Fi),
  /// else Bluetooth.
  FoxModel get model {
    final b = track.board;
    return foxModelFor(target, probe.isNotEmpty ? 'probe' : (b.isEmpty ? '' : b.last.src), triModel);
  }

  void _fitSoon() {
    if (_fitFor == track.version || _fitting || _fitT != null) return;
    // a burst of pages taken as one walk
    _fitT = Timer(const Duration(milliseconds: 500), () {
      _fitT = null;
      unawaited(refit());
    });
  }

  /// Works out where the target is from the walk as it is now (by itself as the walk grows).
  Future<void> refit() async {
    if (_fitting) return;
    final v = track.version, of = (huntKey, track.hunt);
    final pts = hunting ? track.points : const <FoxPt>[];
    _fitting = true;
    try {
      final job = (pts, model, _now);
      final e = pts.isEmpty ? FoxEstimate.empty : (fitInline ? _fitJob(job) : await compute(_fitJob, job));
      _fitFor = v;
      _fitOf = of;
      estimate = e;
      _scene = null;
      // (kept with the walk: where it most likely is stays on the maps when the hunt ends)
      if (running && _wasRunning) {
        _last = scene;
        _lastOf = (huntKey, track.hunt);
      }
      notifyListeners();
    } catch (e) {
      debugPrint('fox fit: $e');
      _fitFor = v;
    } finally {
      _fitting = false;
    }
    if (_fitFor != track.version) _fitSoon();
  }
}
