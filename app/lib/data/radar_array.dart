// Radar arrays: several mesh radars (Seeed's MR60BHA2 kit on the sensor-node firmware, mesh_sensors.dart)
// in one printed mount, each facing its own way for all the way round, seen as one round view
// (views/radar_array_view.dart; the Recon's PRESENCE has the same, firmware radar_array_core.h).
//
// An array is a name and its radars, each with its facing in the mount: degrees clockwise from the
// array's front (0), as the print holds it (four sides: 0, 90, 180, 270; three: 0, 120, 240). The user
// says them: nothing here assumes a mount. They are kept with the fleet's settings (store.dart
// radarArrays) and sent to a Recon on its link (`rarray set`), where its own screen draws them.
//
// A radar's people come in its own frame (SensePerson: x across its face, + to its right; y out from
// it). In the array's frame (x to the right of its front, y ahead of it) a person a radar facing f
// places at (x, y) is at
//     X = x cos f + y sin f,   Y = y cos f - x sin f
// (its bearing to them plus f, the same range). The radars stand at the array's middle: a mount's few
// centimetres between them are less than a radar places anyone to.
//
// The cones overlap at their edges, so one person there is placed by two radars at once. Placings
// from two radars at the same time ([arrayMergeS]) and place ([arrayMergeM]) are one person, one dot
// where they average; one radar's two placings are never merged (it says they are two). Pairs are
// taken nearest first, a dot never holding two of one radar's placings, and two dots join only while
// their middles are that near too (never a chain run together). The same rule as the Recon's
// (radar_array_core.c ra_merge), tested on both.
//
// Only placings count: the people a radar's frames carry, which since 5bdcad50 are only those its own
// gate agreed on (sensor-node mr60_core.h: a walking path, a heart and breathing rate in range, or back
// where one was last agreed), and only while its lines still say them ([MeshSensor.personsAt]). Never
// its word "someone" with nobody placed, never a distance alone ([MeshSensor.contacts] makes one up from
// a distance for the motion tracker; never here).
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';

import 'mesh_sensors.dart';
import 'store.dart';

/// Two radars' placings this near (metres) and this near in time (seconds: a moving person's TRACK
/// lines come 0.1 s apart, a still one's 0.5 s) are one person (firmware RA_MERGE_M, RA_MERGE_MS).
const arrayMergeM = 0.7, arrayMergeS = 1.0;

/// Arrays kept, radars an array holds (the Recon keeps eight sensors), a name's characters
/// (firmware RA_ARRAYS, RA_RADARS, RA_NAME - 1).
const arrayMax = 4, arrayRadarsMax = 8, arrayNameMax = 23;

/// One radar of an array: its node, and its facing in the mount (degrees clockwise from the array's
/// front, 0 to 359).
class ArrayRadar {
  const ArrayRadar(this.node, this.facing);
  final String node;
  final int facing;
  @override
  bool operator ==(Object other) => other is ArrayRadar && other.node == node && other.facing == facing;
  @override
  int get hashCode => Object.hash(node, facing);
}

class RadarArray {
  const RadarArray({required this.name, required this.radars});
  final String name;
  final List<ArrayRadar> radars;

  Map<String, dynamic> toJson() => {
    'name': name,
    'r': [for (final r in radars) [r.node, r.facing]],
  };

  /// One kept or listed ({"name", "r": [[node, facing]...]}); null when it is not one an array can be.
  static RadarArray? fromJson(Object? o) {
    if (o is! Map) return null;
    final r = o['r'];
    if (r is! List) return null;
    final radars = <ArrayRadar>[];
    for (final x in r) {
      if (x is! List || x.length < 2 || x[1] is! num) return null;
      radars.add(ArrayRadar('${x[0]}'.toUpperCase(), (x[1] as num).round()));
    }
    final a = RadarArray(name: '${o['name'] ?? ''}'.trim(), radars: radars);
    return arrayError(a) == null ? a : null;
  }

  /// The line the Recon reads (`rarray set <slot> <this>`; firmware ra_parse): "ID:deg,... NAME".
  String get line => '${radars.map((r) => '${r.node}:${r.facing}').join(',')} $name';

  @override
  bool operator ==(Object other) => other is RadarArray && other.name == name && listEquals(other.radars, radars);
  @override
  int get hashCode => Object.hash(name, Object.hashAll(radars));
}

/// What is wrong with [name] as an array's name (null: nothing): 1 to [arrayNameMax] characters of
/// printable ASCII, no quote or backslash (the Recon's console line and its screen's font).
String? arrayNameError(String name) {
  final n = name.trim();
  if (n.isEmpty) return 'Give it a name';
  if (n.length > arrayNameMax) return 'At most $arrayNameMax characters';
  if (!RegExp(r'^[\x20-\x7E]+$').hasMatch(n) || n.contains('"') || n.contains(r'\')) return 'Letters, digits and plain marks only (no quotes)';
  return null;
}

/// What is wrong with [a] (null: nothing): its name, one to [arrayRadarsMax] radars, each a node's id
/// once, each facing 0 to 359.
String? arrayError(RadarArray a) {
  final e = arrayNameError(a.name);
  if (e != null) return e;
  if (a.radars.isEmpty) return 'Pick its radars';
  if (a.radars.length > arrayRadarsMax) return 'At most $arrayRadarsMax radars';
  final seen = <String>{};
  for (final r in a.radars) {
    if (!RegExp(r'^[0-9A-F]{6}$').hasMatch(r.node)) return 'Not a node: ${r.node}';
    if (!seen.add(r.node)) return '${r.node} is in it twice';
    if (r.facing < 0 || r.facing > 359) return 'A facing is 0 to 359 degrees';
  }
  return null;
}

/// [n] radars spread evenly round a mount, the first facing its front: 4 -> 0, 90, 180, 270.
List<int> spreadFacings(int n) => [for (var i = 0; i < n; i++) (360 * i / n).round() % 360];

/// A person a radar facing [deg] places at ([x], [y]) in its own frame, in the array's frame.
(double, double) arrayRotate(double deg, double x, double y) {
  final f = deg * math.pi / 180, c = math.cos(f), s = math.sin(f);
  return (x * c + y * s, y * c - x * s);
}

/// One placing in the array's frame: which of its radars (its place in the array) and when (s).
class ArrayPt {
  const ArrayPt(this.x, this.y, this.radar, this.at);
  final double x, y, at;
  final int radar;
}

/// One person: where (the mean of their placings), which of its radars placed them, how many.
class ArrayDot {
  const ArrayDot(this.x, this.y, this.radars, this.n);
  final double x, y;
  final Set<int> radars;
  final int n;

  /// Metres from the array; degrees clockwise from its front (0 to 360).
  double get range => math.sqrt(x * x + y * y);
  double get bearing => (math.atan2(x, y) * 180 / math.pi + 360) % 360;
}

/// The people [pts] are (above), in the order their first placing came.
List<ArrayDot> arrayMerge(List<ArrayPt> pts, {double gateM = arrayMergeM, double gateS = arrayMergeS}) {
  final n = pts.length;
  final parent = [for (var i = 0; i < n; i++) i], cnt = List.filled(n, 1);
  final sx = [for (final p in pts) p.x], sy = [for (final p in pts) p.y];
  final mask = [for (final p in pts) <int>{p.radar}];
  final g2 = gateM * gateM;
  final pairs = <(double, int, int)>[];
  for (var i = 0; i < n; i++) {
    for (var j = i + 1; j < n; j++) {
      if (pts[i].radar == pts[j].radar || (pts[i].at - pts[j].at).abs() > gateS) continue;
      final dx = pts[i].x - pts[j].x, dy = pts[i].y - pts[j].y, d2 = dx * dx + dy * dy;
      if (!(d2 <= g2)) continue; // (a NaN never merges)
      pairs.add((d2, i, j));
    }
  }
  pairs.sort((a, b) => a.$1 != b.$1 ? a.$1.compareTo(b.$1) : (a.$2 != b.$2 ? a.$2 - b.$2 : a.$3 - b.$3));
  int root(int i) {
    while (parent[i] != i) {
      i = parent[i];
    }
    return i;
  }

  for (final (_, i, j) in pairs) {
    var a = root(i), b = root(j);
    if (a == b || mask[a].intersection(mask[b]).isNotEmpty) continue;
    final dx = sx[a] / cnt[a] - sx[b] / cnt[b], dy = sy[a] / cnt[a] - sy[b] / cnt[b];
    if (dx * dx + dy * dy > g2) continue;
    if (b < a) (a, b) = (b, a);
    parent[b] = a;
    cnt[a] += cnt[b];
    sx[a] += sx[b];
    sy[a] += sy[b];
    mask[a] = {...mask[a], ...mask[b]};
  }
  return [
    for (var i = 0; i < n; i++)
      if (parent[i] == i) ArrayDot(sx[i] / cnt[i], sy[i] / cnt[i], mask[i], cnt[i]),
  ];
}

/// An array now: its people, its radars heard (live), and its reach (the farthest of their ranges,
/// metres; a radar not heard yet: the MR60BHA2's 6 m).
class ArrayNow {
  const ArrayNow(this.dots, this.heard, this.reach);
  final List<ArrayDot> dots;
  final int heard;
  final double reach;

  /// How far the nearest is (m); null with nobody.
  double? get nearest => dots.isEmpty ? null : dots.map((d) => d.range).reduce(math.min);
}

ArrayNow arrayNow(RadarArray a, Map<String, MeshSensor> sensors, double now) {
  final pts = <ArrayPt>[];
  var heard = 0;
  var reach = 0.0;
  for (final (k, r) in a.radars.indexed) {
    final s = sensors[r.node];
    reach = math.max(reach, s?.range ?? 6);
    if (s == null) continue;
    if (s.live(now)) heard++;
    final at = s.saidAt > 0 ? s.saidAt : s.readAt;
    // its placings only while its lines say them (personsAt): never old ones, never one made up
    for (final p in s.personsAt(now)) {
      final (x, y) = arrayRotate(r.facing.toDouble(), p.x, p.y);
      pts.add(ArrayPt(x, y, k, at));
    }
  }
  return ArrayNow(arrayMerge(pts), heard, reach > 0 ? reach : 6);
}

/// Where an array stands on the map, and the way its front faces (degrees from true north).
class ArrayPlace {
  const ArrayPlace(this.lat, this.lon, this.front);
  final double lat, lon, front;
}

/// An array's place, from its radars' own (each radar keeps its place and aim, as every placed radar
/// does, so the fleet and every app has it): where its placed radars stand (PLACE ARRAY puts them all
/// on one spot), its front the first aimed one's aim less its facing in the mount. Null while none of
/// its radars is placed and aimed. [at] gives a node's place and aim (null: not placed).
ArrayPlace? arrayPlace(RadarArray a, (double, double, double?)? Function(String node) at) {
  var la = 0.0, lo = 0.0, n = 0;
  double? front;
  for (final r in a.radars) {
    final p = at(r.node);
    if (p == null) continue;
    la += p.$1;
    lo += p.$2;
    n++;
    final aim = p.$3;
    if (front == null && aim != null) front = ((aim - r.facing) % 360 + 360) % 360;
  }
  if (n == 0 || front == null) return null;
  return ArrayPlace(la / n, lo / n, front);
}

/// The aim each radar of [a] takes with its front facing [front]: its facing in the mount on from it.
Map<String, double> arrayAims(RadarArray a, double front) => {
  for (final r in a.radars) r.node: ((front + r.facing) % 360 + 360) % 360,
};

/// Where [d], a person in the array's frame, is on the map with the array at [p].
(double, double) arrayDotSpot(ArrayPlace p, ArrayDot d) => metresFrom(p.lat, p.lon, p.front + d.bearing, d.range);

/// The Recon's list (`rarray`: "OK rarray {"arrays":[...]}"): its arrays, null for any other line.
List<RadarArray>? reconArrays(String line) {
  final l = line.trim();
  if (!l.startsWith('OK rarray {')) return null;
  try {
    final j = jsonDecode(l.substring(10));
    final list = j is Map ? j['arrays'] : null;
    if (list is! List) return null;
    return [
      for (final o in list) ?RadarArray.fromJson(o),
    ];
  } catch (_) {
    return null;
  }
}

/// The Recon's count of changes made on its own screen, from its `rarray` answer; null: not said (older
/// firmware).
int? reconArraysRev(String line) {
  final l = line.trim();
  if (!l.startsWith('OK rarray {')) return null;
  try {
    final j = jsonDecode(l.substring(10));
    final r = j is Map ? j['rev'] : null;
    return r is num ? r.toInt() : null;
  } catch (_) {
    return null;
  }
}

/// The lines that make the Recon's arrays ([have]) the app's ([want]): each one set where it differs
/// (a slot that holds it already is left be: the Recon saves only a change), those past the app's
/// taken away from the end.
List<String> arraySyncLines(List<RadarArray> have, List<RadarArray> want) => [
  for (final (i, a) in want.indexed)
    if (i >= have.length || have[i] != a) 'rarray set $i ${a.line}',
  for (var i = have.length - 1; i >= want.length; i--) 'rarray del $i',
];

/// The fleet's arrays: kept with its settings (MeshStore radarArrays), sent to a linked Recon.
class RadarArrays {
  RadarArrays({MeshStore? store}) : _store = store;
  static RadarArrays I = RadarArrays(); // (a test gives its own, on a store of its own)
  final MeshStore? _store;
  MeshStore get _st => _store ?? MeshStore.I;

  /// Bumps with every change (the views listen).
  final changed = ValueNotifier<int>(0);

  List<RadarArray> get all => [
    for (final j in _st.radarArrays) ?RadarArray.fromJson(j),
  ];

  /// The arrays as [l]: kept, and the linked Recon told.
  void put(List<RadarArray> l) {
    _st.radarArrays = [for (final a in l.take(arrayMax)) a.toJson()];
    _st.radarArraysMine = true;
    _st.dirty();
    _mineNewer = true;
    changed.value++;
    unawaited(sync());
  }

  /// The look an array opens in: the motion tracker, round; else the plain round view. Kept.
  bool get alien => _st.radarArrayAlien;
  set alien(bool on) {
    if (on == _st.radarArrayAlien) return;
    _st.radarArrayAlien = on;
    _st.dirty();
    changed.value++;
  }

  // changed here since the Recon last answered: here the newer, whatever its screen did
  bool _mineNewer = false;

  // ------------------------------------------------------------ the Recon's
  Future<bool> Function(String line)? _send;
  bool Function()? _gone;
  bool _linkUp = false;
  Future<void>? _pushing;

  /// A Recon came up on the link: its arrays asked for (the answer, [reconLine], settles which way
  /// they go). [send] sends a line quietly; [gone] says the link went.
  Future<void> linked(Future<bool> Function(String line) send, bool Function() gone) async {
    _send = send;
    _gone = gone;
    _linkUp = true;
    await send('rarray');
  }

  /// The link went: nothing more is sent.
  void unlinked() {
    _linkUp = false;
    _send = null;
  }

  /// The app's arrays changed: the Recon asked for its own, to be brought in line.
  Future<void> sync() async {
    final s = _send;
    if (!_linkUp || s == null || (_gone?.call() ?? false)) return;
    await s('rarray');
  }

  /// A line from the Recon: its list taken in. With none of the app's own ever made here (a new
  /// phone, a reinstall), the Recon's become the app's; otherwise the Recon is brought in line.
  /// True when it was the Recon's list.
  ///
  /// The Recon's own screen makes and changes arrays too: it counts those changes (its `rev`). When the
  /// count has moved on since the app last saw it, and nothing changed here since, the Recon's are the
  /// newer and become the app's.
  bool reconLine(String line) {
    final have = reconArrays(line);
    if (have == null) return false;
    final rev = reconArraysRev(line), seen = _st.radarArraysRev, mine = _mineNewer;
    _mineNewer = false;
    if (rev != null && rev != seen) {
      _st.radarArraysRev = rev;
      _st.dirty();
    }
    final reconNewer = rev != null && seen != null && rev != seen && !mine;
    if (!_st.radarArraysMine || reconNewer) {
      if (have.isNotEmpty || reconNewer) {
        _st.radarArrays = [for (final a in have) a.toJson()];
        _st.dirty();
        changed.value++;
      }
      return true;
    }
    final lines = arraySyncLines(have, all);
    if (lines.isNotEmpty && _pushing == null) _pushing = _push(lines).whenComplete(() => _pushing = null);
    return true;
  }

  Future<void> _push(List<String> lines) async {
    for (final l in lines) {
      final s = _send;
      if (!_linkUp || s == null || (_gone?.call() ?? false)) return;
      await s(l);
      await Future<void>.delayed(const Duration(milliseconds: 250));
    }
  }
}
