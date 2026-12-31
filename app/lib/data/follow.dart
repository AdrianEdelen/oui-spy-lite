// Following us, or staying around: for each device our detections catch (a node's filter hit, a
// device on the watch list), where and when it was heard, kept on the phone (follow.json), and
// what that says about it (the user, 2026-12-06: "so we want a way to tell if detected items are
// following us, or staying around, this is important"):
// - FOLLOWING: on one trip, the Recon we carry heard it at several places, each far from the
//   others, and still heard it a while after it left the first, within a day: it came with us (at
//   Medium, 3 places 400 m apart over 10 minutes; Settings > Following has Low and High);
// - STAYING AROUND: heard over a long stretch at one place (30 minutes at Medium), in one go or on
//   separate visits: a car parked outside, one circling the block, a device back the next day; at
//   a fixed node too, as Settings > Following picks (every node, the ones picked, or none);
// - PASSING: heard briefly, once.
// A kind of detection, or one device, can have a time of its own (the user, 2026-12-06: "if we
// detect a bodycam, and it stays around we should def know", "we can have a choice here", "if
// they stay around more than 5/10/15 sec we continue to treack"): heard that long on one visit
// (the Recon we carry hearing it again and again wherever we go, or one fixed node), or back at a
// place over that long, it stays around and the user is told, once a visit; it stays on the map
// while that visit goes on. Body cams have 15 s from the first run. A device with no time of its
// own is judged by How sure's time and never alerts as staying around.
// A sighting by the board on this phone (its detections, their updates every 10 s while it hears
// the device, its wardrive lines) is placed where we were then (the Recon's GPS or the phone's);
// a fixed node's is that node, and a fixed node never counts as us moving. A fix worse than
// [followFixM] places nothing: indoors the phone's position drifts by more than a place, and the
// device would seem to follow. The user's own gear ("This is mine" on its page) is kept out.
//
// Addresses that rotate limit what can be said: a phone changes its Bluetooth address about every
// 15 minutes, so it is judged within one address (in a car, 3 places 400 m apart come well inside
// that); a tracker away from its owner keeps one address about a day, and fixed-address gear
// (Axon, car kits, hotspots, Flock) its own for good. The thresholds follow AirGuard's (3
// sightings, 400 m, 30 minutes for a tracker away from its owner), made a choice.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:path_provider/path_provider.dart';

import 'steady.dart';
import 'whole_file.dart';

/// One place: a sighting within this of where a stay began is at that place.
const followPlaceM = 150.0;

/// A stay goes on while the device is heard again within this long (s); after it, a new visit.
const followGapS = 900.0;

/// A gap longer than this (s) between two sightings with us ends a trip: a device that came with
/// us alerts once a trip.
const followTripGapS = 3600.0;

/// Following is judged within a day: the places that count come within this long (s) after it
/// left the first.
const followDayS = 86400.0;

/// What is kept: this long (s), so many stays a device, so many devices, so many stays in all.
const followKeepS = 14 * 86400.0;
const followKeepStays = 500, followKeepDevices = 3000, followKeepTotal = 60000;

/// A fix worse than this (m) places no sighting (the time still counts).
const followFixM = 75.0;

/// A sighting older than this (s) when it comes (a catch-up's) never alerts.
const followLiveS = 600.0;

/// How sure the app must be (Settings > Following, Low / Medium / High): High says it soonest,
/// Low needs the most.
class FollowRules {
  const FollowRules(this.places, this.apartM, this.overS, this.stayS);

  /// Following: on one trip, heard by the Recon we carry at [places] places, each [apartM] or
  /// more from the others, and heard with us [overS] or more after it left the first.
  final int places;
  final double apartM, overS;

  /// Staying around, for a device with no time of its own ([FollowLog.tellAfter]): heard over this
  /// long (s), on one visit or at one place over separate visits.
  final double stayS;

  static const low = FollowRules(4, 800, 1800, 3600);
  static const medium = FollowRules(3, 400, 600, 1800);
  static const high = FollowRules(3, 300, 300, 900);

  /// By the setting's number: 0 Low, 1 Medium (the default), 2 High.
  static FollowRules of(int level) => switch (level) {
    0 => low,
    2 => high,
    _ => medium,
  };

  /// The rules in a sentence (Settings).
  String get words =>
      'Following: heard with you at $places places ${apartM.round()} m apart, over ${followMins(overS)}. '
      'Staying around: heard over ${followMins(stayS)}, unless its kind or the device has a time of its own.';
}

/// "25 s" under a minute, else as [followMins].
String followSpan(double s) => s < 59.5 ? '${s.round()} s' : followMins(s);

/// "10 min", "1 h", "1 h 30 min", "2 d 4 h".
String followMins(double s) {
  final m = (s / 60).round();
  if (m < 60) return '$m min';
  if (m < 1440) return m % 60 == 0 ? '${m ~/ 60} h' : '${m ~/ 60} h ${m % 60} min';
  final h = (m / 60).round();
  return h % 24 == 0 ? '${h ~/ 24} d' : '${h ~/ 24} d ${h % 24} h';
}

/// "350 m", "2.4 km", "12 km".
String followDist(double m) => m < 1000 ? '${(m / 10).round() * 10} m' : (m < 10000 ? '${(m / 1000).toStringAsFixed(1)} km' : '${(m / 1000).round()} km');

/// Which fixed nodes can say a device stays around (Settings > Following).
enum FollowNodes {
  /// None: only the Recon we carry counts.
  none,

  /// Every node but ours.
  every,

  /// The nodes picked ([FollowLog.picked]).
  picked;

  static FollowNodes of(int i) => FollowNodes.values[i.clamp(0, FollowNodes.values.length - 1)];
}

/// A device's time at one place: ours (where we were when the board on this phone heard it), or a
/// fixed node's.
class FollowStay {
  FollowStay(this.first, this.last, {this.lat, this.lon, this.node = '', this.n = 1});
  double first, last;

  /// Sightings in it.
  int n;

  /// Ours: where we were as it began (null: no fix good enough then).
  final double? lat, lon;

  /// '' ours; else the fixed node that heard it.
  final String node;
  bool get ours => node.isEmpty;
  bool get placed => lat != null && lon != null;
  double get spanS => last - first;

  List<Object?> toJson() => [
    (first * 10).round() / 10,
    (last * 10).round() / 10,
    n,
    lat == null ? null : (lat! * 1e6).round() / 1e6,
    lon == null ? null : (lon! * 1e6).round() / 1e6,
    if (node.isNotEmpty) node,
  ];

  static FollowStay? fromJson(Object? o) {
    if (o is! List || o.length < 5) return null;
    double? d(Object? v) => v is num && v.isFinite ? v.toDouble() : null;
    final f = d(o[0]), l = d(o[1]);
    if (f == null || l == null) return null;
    final la = d(o[3]), lo = d(o[4]);
    final node = o.length > 5 && o[5] is String ? o[5] as String : '';
    final placed = node.isEmpty && la != null && lo != null;
    return FollowStay(f, math.max(f, l), lat: placed ? la : null, lon: placed ? lo : null, node: node, n: o[2] is num ? (o[2] as num).round() : 1);
  }
}

/// A trip it came with us on: from the place it was heard at as it began to come with us, every
/// stay with us to the trip's end; the places among them each far from the others.
class FollowEpisode {
  const FollowEpisode({required this.from, required this.to, required this.left, required this.marks, required this.pathM, required this.stays});

  /// When the trip began (first heard on it) and ended (last heard on it).
  final double from, to;

  /// When it left the first place (it came with us from then).
  final double left;

  /// Its places, each [FollowRules.apartM] or more from the others, in time order, with how far
  /// along our path from the first each is (m).
  final List<({FollowStay at, double alongM})> marks;
  int get places => marks.length;

  /// How far it came with us, its stays in turn (m).
  final double pathM;

  /// Our stays from the first place on, in time order (the map's line).
  final List<FollowStay> stays;
}

/// One place a device was heard at: a fixed node's, or ours (within [followPlaceM]), every visit.
class FollowPlace {
  FollowPlace({required this.node, this.lat, this.lon, required this.first, required this.last, this.visits = 1, this.n = 0});

  /// '' ours; else the node.
  final String node;
  final double? lat, lon;
  double first, last;
  int visits, n;
  double get spanS => last - first;
}

/// One visit: the Recon we carry hearing a device again and again, wherever we went, or one fixed
/// node; each time within [followGapS] of the last.
class FollowVisit {
  FollowVisit(this.node, this.first, this.last, this.stays);

  /// '' the Recon we carry; else the fixed node ('*' when every source is taken together).
  final String node;
  double first, last;

  /// Its stays, in time order.
  final List<FollowStay> stays;
  double get spanS => last - first;
  int get n => stays.fold(0, (a, s) => a + s.n);

  /// Where we were through it (its stays of ours that have a position).
  List<FollowStay> get placed => [for (final s in stays) if (s.ours && s.placed) s];
}

/// The visits in [stays], in time order: each source's own ([apart]: the Recon we carry, each
/// fixed node), or every source taken together (the device near us at all, one way or another).
List<FollowVisit> followVisits(Iterable<FollowStay> stays, {bool apart = true}) {
  final by = <String, List<FollowStay>>{};
  for (final s in stays) {
    (by[apart ? s.node : '*'] ??= []).add(s);
  }
  final out = <FollowVisit>[];
  for (final e in by.entries) {
    final ss = e.value..sort((a, b) => a.first.compareTo(b.first));
    FollowVisit? v;
    for (final s in ss) {
      if (v != null && s.first <= v.last + followGapS) {
        v.stays.add(s);
        v.last = math.max(v.last, s.last);
      } else {
        out.add(v = FollowVisit(e.key, s.first, s.last, [s]));
      }
    }
  }
  return out..sort((a, b) => a.first.compareTo(b.first));
}

enum FollowKind {
  /// It came with us ([FollowVerdict.episodes]).
  following,

  /// Heard over its time ([FollowVerdict.stayS]): on one visit ([FollowVerdict.visit]), or at one
  /// place over every visit there ([FollowVerdict.place]).
  staying,

  /// Heard briefly.
  passing,

  /// Heard, but nothing counts: no position when the Recon we carry heard it, or only fixed nodes
  /// that Settings leave out.
  unplaced,
}

class FollowVerdict {
  const FollowVerdict(
    this.kind, {
    this.episodes = const [],
    this.place,
    this.places = const [],
    this.visit,
    this.first = 0,
    this.last = 0,
    this.nodesOnly = false,
    this.stayS = 0,
    this.tell = false,
  });
  final FollowKind kind;

  /// Its longest visit (the Recon we carry, wherever we went, or one fixed node that counts).
  final FollowVisit? visit;

  /// How long it must stay around (s): its own time, its kind's, or How sure's; [tell] when the
  /// time is the user's (the device's, its kind's or any detection's), which alerts.
  final double stayS;
  final bool tell;

  /// Following: every trip it came with us on, oldest first.
  final List<FollowEpisode> episodes;

  /// The place it was heard at longest (staying around: there).
  final FollowPlace? place;

  /// Every place it was heard at that counts, the longest first.
  final List<FollowPlace> places;

  /// When it was first and last heard (by what counts).
  final double first, last;

  /// Unplaced: heard only by fixed nodes that Settings leave out.
  final bool nodesOnly;
}

/// Each device's stays, in time order.
class FollowRec {
  FollowRec(this.mac);
  final String mac;
  final stays = <FollowStay>[];

  /// When it last alerted as following (s), 0 never.
  double alertTs = 0;

  /// When the sighting that told the user it stays around was heard (s), 0 never: one alert a
  /// visit, and the map shows that visit.
  double stayTs = 0;

  /// Bumps with each change; [_pver] with each change to our placed stays.
  int ver = 0, _pver = 0;

  List<FollowEpisode>? _eps;
  (int, int)? _epsKey;
  FollowVerdict? _v;
  (int, int)? _vKey;

  double get last => stays.isEmpty ? 0 : stays.map((s) => s.last).reduce(math.max);
}

/// Great-circle distance in metres.
double followDistM(double la1, double lo1, double la2, double lo2) {
  const r = 6371000.0;
  final p1 = la1 * math.pi / 180, p2 = la2 * math.pi / 180;
  final dp = (la2 - la1) * math.pi / 180, dl = (lo2 - lo1) * math.pi / 180;
  final a = math.sin(dp / 2) * math.sin(dp / 2) + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) * math.sin(dl / 2);
  return 2 * r * math.asin(math.min(1, math.sqrt(a)));
}

double _dist(FollowStay a, FollowStay b) => followDistM(a.lat!, a.lon!, b.lat!, b.lon!);

class FollowLog extends ChangeNotifier {
  FollowLog._({this.files = true});

  /// The app's log (a test puts one of its own: [FollowLog.test]).
  static FollowLog I = FollowLog._();

  /// A log of its own (tests): neither reads nor writes follow.json.
  @visibleForTesting
  factory FollowLog.test() => FollowLog._(files: false);

  final bool files;
  final _recs = <String, FollowRec>{};

  /// Bumps with each change (the map works its lines out again by it).
  int ver = 0;

  // ---- what Settings say (follow_view.dart keeps them in step)
  FollowRules _rules = FollowRules.medium;
  FollowNodes _nodes = FollowNodes.every;
  Set<String> _picked = {};

  /// The user's own gear, by address: never logged, never following.
  Set<String> _mine = {};
  int _cfg = 0;

  FollowRules get rules => _rules;
  FollowNodes get nodes => _nodes;
  Set<String> get picked => _picked;
  Set<String> get mine => _mine;

  /// Settings > Following changed: every verdict is worked out again. One of the user's own
  /// devices goes from the log.
  void configure({FollowRules? rules, FollowNodes? nodes, Set<String>? picked, Set<String>? mine}) {
    if (rules != null) _rules = rules;
    if (nodes != null) _nodes = nodes;
    if (picked != null) _picked = {for (final p in picked) p.toUpperCase()};
    if (mine != null) {
      _mine = {for (final p in mine) p.toUpperCase()};
      if (_recs.keys.any(_mine.contains)) {
        _recs.removeWhere((k, _) => _mine.contains(k));
        _gone();
      }
    }
    _cfg++;
    ver++;
    _notifySoon();
  }

  /// Whether a fixed node's sightings count, as [nodes] says.
  bool nodeCounts(String node) => switch (_nodes) {
    FollowNodes.none => false,
    FollowNodes.every => true,
    FollowNodes.picked => _picked.contains(node.toUpperCase()),
  };

  // ---- set by the app (follow_view.dart wireFollow)

  /// Whether [node] is the board on this phone (ours: it goes where we go).
  bool Function(String node) ours = (_) => false;

  /// Where we were at [ts]: the Recon's GPS or the phone's; null with no fix then.
  ({double lat, double lon, double? acc})? Function(double ts) where = (_) => null;

  /// A device began following us (the trip [FollowEpisode] it came with us on): the alert.
  void Function(FollowRec r, FollowEpisode e)? onFollowing;

  /// How long [mac] must stay around for the user to be told (s): its own time, its kind's or any
  /// detection's (Settings > Following); 0 none: How sure's time then, and no alert.
  double Function(String mac) tellAfter = (_) => 0;

  /// A device stayed around as long as its time says, heard at [ts]: [at] is this visit (one
  /// source: the Recon we carry, or a fixed node), or the place it is back at, over every visit
  /// there. The alert, once a visit.
  void Function(FollowRec r, FollowPlace at, double ts)? onStaying;

  /// Wall time (s); tests set it.
  double Function() clock = () => clockNow();

  /// Every device logged, the one heard longest ago first.
  Iterable<FollowRec> get recs => _recs.values;
  FollowRec? recOf(String mac) => _recs[mac.toUpperCase()];

  int _calls = 0;

  /// A sighting of [mac] at [ts] by [node]: the board on this phone ([own], else asked of
  /// [ours]) at where we were ([lat], [lon], [acc]; else asked of [where]), or a fixed node.
  /// [live] false: a catch-up's line from before, which never alerts.
  void heard(String mac, double ts, {required String node, bool? own, double? lat, double? lon, double? acc, bool live = true}) {
    if (mac.isEmpty || !ts.isFinite || ts <= 0) return;
    final k = mac.toUpperCase();
    if (_mine.contains(k)) return;
    final us = own ?? ours(node);
    if (us && (lat == null || lon == null)) {
      final w = where(ts);
      if (w != null) {
        lat = w.lat;
        lon = w.lon;
        acc = w.acc;
      }
    }
    final placed = us && lat != null && lon != null && lat.isFinite && lon.isFinite && !(lat == 0 && lon == 0) && (acc == null || acc <= followFixM);
    final r = _recs.remove(k) ?? FollowRec(k); // (to the end: heard most recently)
    _recs[k] = r;
    _stay(r, ts, us ? '' : node.toUpperCase(), placed ? lat : null, placed ? lon : null);
    r.ver++;
    if (placed) r._pver++;
    _trim(r, ts);
    if (r.stays.isNotEmpty && live && clock() - ts < followLiveS) {
      if (placed) _maybeAlert(r);
      if (us || nodeCounts(node)) _maybeStay(r, us ? '' : node.toUpperCase(), ts);
    }
    if (_recs.length > followKeepDevices) _recs.remove(_recs.keys.first);
    if (++_calls % 500 == 0) _cap();
    ver++;
    _dirty();
    _notifySoon();
  }

  /// The stay [ts] belongs to, made longer; or a new one, in its place by time. A sighting with a
  /// position goes with a stay that has one (at the same place), one without with one without.
  void _stay(FollowRec r, double ts, String node, double? lat, double? lon) {
    for (var i = r.stays.length - 1; i >= 0; i--) {
      final s = r.stays[i];
      if (s.node != node || s.placed != (lat != null)) continue;
      // the latest of its kind: an older one is a past visit
      final near = ts >= s.first - followGapS && ts <= s.last + followGapS;
      final here = lat == null || followDistM(s.lat!, s.lon!, lat, lon!) <= followPlaceM;
      if (near && here) {
        if (ts < s.first) s.first = ts;
        if (ts > s.last) s.last = ts;
        s.n++;
        return;
      }
      break;
    }
    final s = FollowStay(ts, ts, lat: lat, lon: lon, node: node);
    var i = r.stays.length;
    while (i > 0 && r.stays[i - 1].first > ts) {
      i--;
    }
    r.stays.insert(i, s);
  }

  /// Old stays out, and no more than a device keeps; one with none left goes.
  void _trim(FollowRec r, double now) {
    final cut = math.max(now, clock()) - followKeepS;
    var gone = 0;
    while (r.stays.isNotEmpty && r.stays.first.last < cut) {
      r.stays.removeAt(0);
      gone++;
    }
    if (r.stays.length > followKeepStays) {
      gone += r.stays.length - followKeepStays;
      r.stays.removeRange(0, r.stays.length - followKeepStays);
    }
    if (gone > 0) r._pver++;
    if (r.stays.isEmpty) _recs.remove(r.mac);
  }

  /// Every trip [r] came with us on (worked out once for its stays and the rules).
  List<FollowEpisode> episodesOf(FollowRec r) {
    final key = (r._pver, _cfg);
    if (r._eps != null && r._epsKey == key) return r._eps!;
    r._epsKey = key;
    return r._eps = followEpisodes([for (final s in r.stays) if (s.ours && s.placed) s], _rules);
  }

  /// [mac]'s verdict; null when it was never logged.
  FollowVerdict? verdictOf(String mac) {
    final r = _recs[mac.toUpperCase()];
    return r == null ? null : verdict(r);
  }

  FollowVerdict verdict(FollowRec r) {
    final key = (r.ver, _cfg);
    if (r._v != null && r._vKey == key) return r._v!;
    r._vKey = key;
    return r._v = _verdict(r);
  }

  FollowVerdict _verdict(FollowRec r) {
    final eps = episodesOf(r);
    final told = tellAfter(r.mac);
    final stayS = told > 0 ? told : _rules.stayS;
    // a visit needs no position: the Recon we carry hearing it again and again is it near us
    final heard = [for (final s in r.stays) if (s.ours || nodeCounts(s.node)) s];
    FollowVisit? visit;
    for (final v in followVisits(heard)) {
      if (visit == null || v.spanS > visit.spanS) visit = v;
    }
    final staysVisit = visit != null && visit.spanS >= stayS;
    final counted = [for (final s in heard) if (!s.ours || s.placed) s];
    if (counted.isEmpty) {
      return FollowVerdict(
        staysVisit ? FollowKind.staying : FollowKind.unplaced,
        visit: visit,
        first: heard.isNotEmpty ? heard.first.first : (r.stays.isEmpty ? 0 : r.stays.first.first),
        last: r.last,
        nodesOnly: r.stays.every((s) => !s.ours),
        stayS: stayS,
        tell: told > 0,
      );
    }
    final first = counted.first.first, last = counted.map((s) => s.last).reduce(math.max);
    final places = followPlaces(counted)..sort((a, b) => b.spanS.compareTo(a.spanS));
    final place = places.first;
    final kind = eps.isNotEmpty
        ? FollowKind.following
        : (staysVisit || place.spanS >= stayS ? FollowKind.staying : FollowKind.passing);
    return FollowVerdict(kind, episodes: eps, place: place, places: places, visit: visit, first: first, last: last, stayS: stayS, tell: told > 0);
  }

  /// Whether [r] just stayed around as long as its own time says, heard by [src] ('' the Recon we
  /// carry) at [ts]: over this visit of [src]'s, or back at a place, over every visit there. Once
  /// while it is near us at all (every source together): a node that hears it too says nothing
  /// more.
  void _maybeStay(FollowRec r, String src, double ts) {
    final t = tellAfter(r.mac);
    if (t <= 0) return;
    bool counts(FollowStay s) => s.ours || nodeCounts(s.node);
    final near = followVisits([for (final s in r.stays) if (counts(s)) s], apart: false).where((v) => v.first <= ts && ts <= v.last).lastOrNull;
    if (near == null || (r.stayTs >= near.first && r.stayTs <= near.last)) return;
    final v = followVisits([for (final s in r.stays) if (s.node == src) s]).where((v) => v.first <= ts && ts <= v.last).lastOrNull;
    if (v == null) return;
    FollowPlace? at;
    if (v.spanS >= t) {
      at = FollowPlace(node: src, first: v.first, last: v.last, n: v.n);
    } else {
      final p = _placeAt(r, src, ts);
      if (p != null && p.visits > 1 && p.spanS >= t) at = p;
    }
    if (at == null) return;
    r.stayTs = ts;
    onStaying?.call(r, at, ts);
  }

  /// The place [src]'s sighting at [ts] is at, over every visit there: a fixed node's own, or ours
  /// (where we were; null with no position then).
  FollowPlace? _placeAt(FollowRec r, String src, double ts) {
    final s = r.stays.where((s) => s.node == src && s.first <= ts && ts <= s.last).lastOrNull;
    if (s == null || (s.ours && !s.placed)) return null;
    for (final p in followPlaces([for (final x in r.stays) if (x.node == src && (!x.ours || x.placed)) x])) {
      if (!s.ours || followDistM(p.lat!, p.lon!, s.lat!, s.lon!) <= followPlaceM) return p;
    }
    return null;
  }

  /// Devices the user was told stay around whose visit then (near us at all) went on at or after
  /// [since] (the map's), with that visit.
  List<(FollowRec, FollowVisit)> stayingSince(double since) {
    final out = <(FollowRec, FollowVisit)>[];
    for (final r in _recs.values) {
      if (r.stayTs <= 0 || r.last < since) continue;
      final v = followVisits([for (final s in r.stays) if (s.ours || nodeCounts(s.node)) s], apart: false)
          .where((v) => v.first <= r.stayTs && r.stayTs <= v.last)
          .lastOrNull;
      if (v != null && v.last >= since) out.add((r, v));
    }
    return out;
  }

  /// The trip it is on now, when it just made [r] one that came with us: the alert, once a trip.
  void _maybeAlert(FollowRec r) {
    final eps = episodesOf(r);
    if (eps.isEmpty) return;
    final e = eps.last;
    if (r.alertTs >= e.from || clock() - e.to > followLiveS) return;
    r.alertTs = clock();
    onFollowing?.call(r, e);
  }

  /// Devices that came with us whose last trip with us ended at or after [since] (the map's), with
  /// that trip.
  List<(FollowRec, FollowEpisode)> followingSince(double since) => [
    for (final r in _recs.values)
      if (episodesOf(r) case final eps when eps.isNotEmpty && eps.last.to >= since) (r, eps.last),
  ];

  /// Whether the user was told [mac] follows us on the trip it is on now, or stays around on the
  /// visit it is on now (as of its newest sighting), and since when: that trip's or that visit's
  /// first sighting (s). Null when neither: never told, or that trip or visit is over and this is
  /// a new one, not told yet. The phone keeps a device told in view while it is near (near_you.dart).
  ({bool following, double since})? toldNow(String mac) {
    final r = _recs[mac.toUpperCase()];
    if (r == null || (r.alertTs <= 0 && r.stayTs <= 0)) return null;
    final at = r.last;
    if (r.alertTs > 0) {
      final eps = episodesOf(r);
      if (eps.isNotEmpty && r.alertTs >= eps.last.from && at - eps.last.to <= followTripGapS) {
        return (following: true, since: eps.last.from);
      }
    }
    if (r.stayTs > 0) {
      final v = followVisits([for (final s in r.stays) if (s.ours || nodeCounts(s.node)) s], apart: false)
          .where((v) => v.first <= r.stayTs && r.stayTs <= v.last)
          .lastOrNull;
      if (v != null && at <= v.last + followGapS) return (following: false, since: v.first);
    }
    return null;
  }

  /// Forgets [mac] (its detections deleted).
  void forget(String mac) {
    if (_recs.remove(mac.toUpperCase()) == null) return;
    ver++;
    _gone();
    _notifySoon();
  }

  /// Forgets everything (Clear all data).
  void clear() {
    _recs.clear();
    ver++;
    _gone();
    _notifySoon();
  }

  /// Something deleted: written at once, not left in the file until the next save.
  void _gone() {
    if (files) unawaited(flush());
  }

  // ---- kept on the phone

  Timer? _tick, _save;
  void _notifySoon() {
    _tick ??= Timer(const Duration(milliseconds: 250), () {
      _tick = null;
      notifyListeners();
    });
  }

  void _dirty() {
    if (!files) return;
    _save ??= Timer(const Duration(seconds: 15), () => unawaited(flush()));
  }

  Future<File> _f() async => File('${(await getApplicationSupportDirectory()).path}/follow.json');
  Future<void>? _loading;
  Future<void> _flushing = Future.value();

  /// Reads what was kept (once; later calls wait for the first).
  Future<void> load() => _loading ??= _load();

  Future<void> _load() async {
    if (!files) return;
    try {
      final f = await _f();
      if (!await f.exists()) return;
      fromJson(await compute(jsonDecode, await f.readAsString()));
    } catch (_) {} // a torn file: start clean
  }

  /// What was kept, under what came since it was read: a device heard meanwhile keeps both.
  @visibleForTesting
  void fromJson(Object? j) {
    if (j is! Map || j['devs'] is! Map) return;
    final now = clock();
    final kept = <String, FollowRec>{};
    for (final e in (j['devs'] as Map).entries) {
      final k = '${e.key}'.toUpperCase();
      final v = e.value;
      if (v is! Map || _mine.contains(k)) continue;
      final r = FollowRec(k)
        ..alertTs = past(v['a'] is num ? (v['a'] as num).toDouble() : 0, now)
        ..stayTs = past(v['w'] is num ? (v['w'] as num).toDouble() : 0, now);
      for (final s in (v['s'] is List ? v['s'] as List : const [])) {
        final st = FollowStay.fromJson(s);
        if (st == null) continue;
        r.stays.add(st
          ..first = past(st.first, now)
          ..last = past(st.last, now));
      }
      final since = _recs[k];
      if (since != null) {
        r.stays.addAll(since.stays);
        r.alertTs = math.max(r.alertTs, since.alertTs);
        r.stayTs = math.max(r.stayTs, since.stayTs);
      }
      r.stays.sort((a, b) => a.first.compareTo(b.first));
      if (since != null) _join(r);
      kept[k] = r;
    }
    final rest = {
      for (final e in _recs.entries)
        if (!kept.containsKey(e.key)) e.key: e.value,
    };
    _recs
      ..clear()
      ..addAll(kept)
      ..addAll(rest);
    for (final r in kept.values) {
      r.ver++;
      r._pver++;
      _trim(r, now);
    }
    while (_recs.length > followKeepDevices) {
      _recs.remove(_recs.keys.first);
    }
    _cap();
    ver++;
    _notifySoon();
  }

  /// Stays of one kind that run into each other (one kept, the next heard since it was read) made
  /// one.
  static void _join(FollowRec r) {
    final out = <FollowStay>[];
    for (final s in r.stays) {
      FollowStay? prev;
      for (var i = out.length - 1; i >= 0; i--) {
        if (out[i].node == s.node && out[i].placed == s.placed) {
          prev = out[i];
          break;
        }
      }
      if (prev != null && s.first <= prev.last + followGapS && (!s.placed || followDistM(prev.lat!, prev.lon!, s.lat!, s.lon!) <= followPlaceM)) {
        prev.last = math.max(prev.last, s.last);
        prev.n += s.n;
      } else {
        out.add(s);
      }
    }
    r.stays
      ..clear()
      ..addAll(out);
  }

  Map<String, Object?> toJson() => {
    'v': 1,
    'devs': {
      for (final r in _recs.values)
        r.mac: {
          if (r.alertTs > 0) 'a': (r.alertTs * 10).round() / 10,
          if (r.stayTs > 0) 'w': (r.stayTs * 10).round() / 10,
          's': [for (final s in r.stays) s.toJson()],
        },
    },
  };

  /// No more stays in all than [followKeepTotal]: the devices heard longest ago go first.
  void _cap() {
    var total = _recs.values.fold<int>(0, (n, r) => n + r.stays.length);
    while (total > followKeepTotal && _recs.isNotEmpty) {
      total -= _recs.remove(_recs.keys.first)!.stays.length;
    }
  }

  /// Writes it now (and what waits), off the UI thread.
  Future<void> flush() {
    _save?.cancel();
    _save = null;
    if (!files) return Future.value();
    return _flushing = _flushing.then((_) => _write());
  }

  Future<void> _write() async {
    try {
      await _loading; // never over a file not read yet
      _cap();
      await writeWhole(await _f(), await compute(jsonEncode, toJson()));
    } catch (_) {}
  }
}

/// Every trip a device came with us on, from our placed stays in time order ([ours]). A trip runs
/// on while each stay comes within [followTripGapS] of the ones before. On a trip, from each place
/// on, the places it was heard at next within a day of leaving it, each [FollowRules.apartM] or
/// more from every one taken before: with [FollowRules.places] of them, and heard with us
/// [FollowRules.overS] or more after it left the first, it came with us, from there to the trip's
/// end.
List<FollowEpisode> followEpisodes(List<FollowStay> ours, FollowRules rules) {
  final out = <FollowEpisode>[];
  var t0 = 0;
  while (t0 < ours.length) {
    var t1 = t0;
    var reach = ours[t0].last;
    while (t1 + 1 < ours.length && ours[t1 + 1].first - reach <= followTripGapS) {
      t1++;
      reach = math.max(reach, ours[t1].last);
    }
    final e = _cameWith(ours, t0, t1, rules);
    if (e != null) out.add(e);
    t0 = t1 + 1;
  }
  return out;
}

FollowEpisode? _cameWith(List<FollowStay> ours, int t0, int t1, FollowRules rules) {
  for (var i = t0; i < t1; i++) {
    final a = ours[i];
    final taken = <FollowStay>[a];
    var found = false;
    for (var j = i + 1; j <= t1; j++) {
      final s = ours[j];
      if (s.first - a.last > followDayS) break;
      if (taken.every((t) => _dist(t, s) >= rules.apartM)) taken.add(s);
      if (taken.length >= rules.places && s.last - a.last >= rules.overS) {
        found = true;
        break;
      }
    }
    if (!found) continue;
    // it came with us: from [a] on to the trip's end, every place it was heard at
    final along = <FollowStay, double>{a: 0};
    var path = 0.0, to = a.last;
    for (var k = i + 1; k <= t1; k++) {
      final s = ours[k];
      path += _dist(ours[k - 1], s);
      to = math.max(to, s.last);
      if (taken.contains(s) || taken.every((t) => _dist(t, s) >= rules.apartM)) {
        if (!taken.contains(s)) taken.add(s);
        along[s] = path;
      }
    }
    final marks = [for (final s in taken) (at: s, alongM: along[s] ?? 0.0)]..sort((x, y) => x.at.first.compareTo(y.at.first));
    return FollowEpisode(from: ours[t0].first, to: to, left: a.last, marks: marks, pathM: path, stays: ours.sublist(i, t1 + 1));
  }
  return null;
}

/// The places [stays] were heard at: each fixed node's, and ours, a stay of ours with one when it
/// began within [followPlaceM] of where that place's first did. Every visit (stay) counts.
List<FollowPlace> followPlaces(Iterable<FollowStay> stays) {
  final out = <FollowPlace>[];
  final byNode = <String, FollowPlace>{};
  for (final s in stays) {
    FollowPlace? p;
    if (s.ours) {
      if (!s.placed) continue;
      for (final q in out) {
        if (q.node.isEmpty && followDistM(q.lat!, q.lon!, s.lat!, s.lon!) <= followPlaceM) {
          p = q;
          break;
        }
      }
    } else {
      p = byNode[s.node];
    }
    if (p == null) {
      p = FollowPlace(node: s.node, lat: s.lat, lon: s.lon, first: s.first, last: s.last, n: s.n);
      out.add(p);
      if (!s.ours) byNode[s.node] = p;
    } else {
      p.first = math.min(p.first, s.first);
      p.last = math.max(p.last, s.last);
      p.visits++;
      p.n += s.n;
    }
  }
  return out;
}

/// The staying-around alert's words: "heard near you over 25 s", "heard by Back porch over 40 s",
/// "back at one place: heard over 2 d, 3 visits".
String followStayWords(FollowPlace at, String Function(String node) nodeName) {
  final by = at.node.isEmpty ? 'one place' : nodeName(at.node);
  if (at.visits > 1) return 'back at $by: heard over ${followSpan(at.spanS)}, ${at.visits} visits';
  return at.node.isEmpty ? 'heard near you over ${followSpan(at.spanS)}' : 'heard by $by over ${followSpan(at.spanS)}';
}

/// The verdict in a word or two (its tag).
String followHead(FollowKind k) => switch (k) {
  FollowKind.following => 'Following',
  FollowKind.staying => 'Staying around',
  FollowKind.passing => 'Passing',
  FollowKind.unplaced => 'Not placed',
};

/// Why, in a sentence: how far and how long it came with us; how long it stayed and where; or why
/// nothing can be said. [nodeName] names a node.
String followWhy(FollowVerdict v, String Function(String node) nodeName) {
  String at(FollowPlace p) => p.node.isEmpty ? 'at one place' : 'by ${nodeName(p.node)}';
  String visits(FollowPlace p) => p.visits > 1 ? ', ${p.visits} visits' : '';
  switch (v.kind) {
    case FollowKind.following:
      final e = v.episodes.last;
      final more = v.episodes.length > 1 ? ' It came with you on ${v.episodes.length} trips.' : '';
      return 'Came ${followDist(e.pathM)} with you: heard at ${e.places} places over ${followMins(e.to - e.left)}.$more';
    case FollowKind.staying:
      final p = v.place, x = v.visit;
      if (p != null && (x == null || p.spanS >= x.spanS)) return 'Heard ${at(p)} over ${followSpan(p.spanS)}${visits(p)}.';
      return x!.node.isEmpty ? 'Heard near you over ${followSpan(x.spanS)}.' : 'Heard by ${nodeName(x.node)} over ${followSpan(x.spanS)}.';
    case FollowKind.passing:
      final p = v.place;
      if (p == null || p.spanS < 60) return p == null ? 'Heard briefly.' : 'Heard briefly ${at(p)}.';
      return 'Heard ${at(p)} for ${followMins(p.spanS)}${visits(p)}.';
    case FollowKind.unplaced when v.visit != null && v.visit!.spanS >= 60:
      final x = v.visit!;
      final by = x.node.isEmpty ? 'near you' : 'by ${nodeName(x.node)}';
      return 'Heard $by for ${followMins(x.spanS)}, with no position good enough to place it.';
    case FollowKind.unplaced:
      return v.nodesOnly
          ? 'Heard only by fixed nodes that Settings, Following leaves out.'
          : 'No position when it was heard: neither the Recon\'s GPS nor this phone\'s location had a good fix.';
  }
}
