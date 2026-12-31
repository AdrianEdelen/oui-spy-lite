// Geofences: any area drawn on the map can alert when something crosses it. Per area, what
// counts (live drones, their pilots, targets placed by triangulation, nodes, the phone itself)
// and whether leaving alerts too. The rules are kept on the phone, by the area's mark id, so
// they work the same whether the marks live on the dashboard or on the phone.
//
// Every few seconds each fenced area's insiders are worked out again; one that is new is an
// "entered", one that is gone a "left". The first pass after start (or after an area's rule
// changes) only takes note of who is already inside, so opening the app is not a storm.
import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'model.dart';
import 'wardrive.dart';

/// How fresh a target's triangulated fix must be to count (the map's TRI window).
const fenceTriS = 600.0;

/// What one area alerts on.
class FenceRule {
  FenceRule({this.on = false, this.drones = true, this.pilots = true, this.targets = true, this.nodes = false, this.me = false, this.exit = false});
  bool on, drones, pilots, targets, nodes, me, exit;

  bool get any => drones || pilots || targets || nodes || me;

  Map<String, dynamic> toJson() => {'on': on, 'drones': drones, 'pilots': pilots, 'targets': targets, 'nodes': nodes, 'me': me, 'exit': exit};

  static FenceRule fromJson(Map<String, dynamic> j) {
    bool b(String k, bool d) => j[k] is bool ? j[k] as bool : d;
    return FenceRule(
      on: b('on', false),
      drones: b('drones', true),
      pilots: b('pilots', true),
      targets: b('targets', true),
      nodes: b('nodes', false),
      me: b('me', false),
      exit: b('exit', false),
    );
  }

  FenceRule copy() => FenceRule.fromJson(toJson());
}

/// One crossing: who, which area, in or out.
class FenceCross {
  const FenceCross(this.area, this.key, this.who, this.entered);
  final String area, key, who;
  final bool entered;
}

/// Ray casting over [poly] ([lat, lon] corners).
bool insideArea(double lat, double lon, List<List<double>> poly) {
  var c = false;
  for (var i = 0, j = poly.length - 1; i < poly.length; j = i++) {
    final yi = poly[i][0], xi = poly[i][1], yj = poly[j][0], xj = poly[j][1];
    if ((yi > lat) != (yj > lat) && lon < (xj - xi) * (lat - yi) / (yj - yi) + xi) c = !c;
  }
  return c;
}

class Geofence extends ChangeNotifier {
  Geofence._();
  static final I = Geofence._();

  static const _key = 'geofence.v1';

  /// Mark id -> its rule.
  final rules = <String, FenceRule>{};

  /// The latest crossings, newest first (the area sheet shows them).
  final log = <(double, FenceCross)>[];

  Model? _m;
  Timer? _t;
  final _inside = <String, Map<String, String>>{}; // area id -> key -> label
  bool _watchingGps = false;

  /// False in tests: nothing is read from or written to disk.
  bool persist = true;

  Future<void> start(Model m) async {
    _m = m;
    if (persist) await _load();
    _gps();
    _t?.cancel();
    _t = Timer.periodic(const Duration(seconds: 3), (_) => check());
  }

  Future<void> _load() async {
    try {
      final p = await SharedPreferences.getInstance();
      final s = p.getString(_key);
      if (s == null) return;
      final j = (jsonDecode(s) as Map).cast<String, dynamic>();
      for (final e in j.entries) {
        if (e.value is Map) rules[e.key] = FenceRule.fromJson((e.value as Map).cast<String, dynamic>());
      }
    } catch (_) {}
  }

  Future<void> _save() async {
    if (!persist) return;
    try {
      final p = await SharedPreferences.getInstance();
      await p.setString(_key, jsonEncode({for (final e in rules.entries) e.key: e.value.toJson()}));
    } catch (_) {}
  }

  FenceRule ruleOf(String id) => rules[id]?.copy() ?? FenceRule();

  bool fenced(String id) => rules[id]?.on == true;

  /// Sets an area's rule; who is inside now is taken as the starting point.
  void setRule(String id, FenceRule r) {
    if (r.on && r.any) {
      rules[id] = r;
    } else {
      rules.remove(id);
    }
    _inside.remove(id);
    _save();
    _gps();
    notifyListeners();
  }

  /// An area went away.
  void forget(String id) {
    if (rules.remove(id) == null) return;
    _inside.remove(id);
    _save();
    _gps();
    notifyListeners();
  }

  // the phone's own position only matters while an area watches it
  void _gps() {
    final want = rules.values.any((r) => r.on && r.me);
    if (want == _watchingGps) return;
    _watchingGps = want;
    Wardrive.I.watchGps(want);
  }

  double _now() => _m?.now ?? clockNow();

  /// Who is inside [poly] under [r], key -> label (fresh positions only).
  Map<String, String> insiders(Model m, List<List<double>> poly, FenceRule r, double now) => _scan(m, poly, r, now).inside;

  /// Every watched item: [inside] (key -> label) holds those with a fresh position in the
  /// area, [fresh] every key with a fresh position (inside or out), [known] every key
  /// still in the model at all (fresh or gone quiet).
  ({Map<String, String> inside, Set<String> fresh, Set<String> known}) _scan(Model m, List<List<double>> poly, FenceRule r, double now) {
    final inside = <String, String>{};
    final fresh = <String>{}, known = <String>{};
    void see(String k, bool live, bool Function() isIn, String Function() label) {
      known.add(k);
      if (!live) return;
      fresh.add(k);
      if (isIn()) inside[k] = label();
    }

    for (final d in m.drones.values) {
      final live = now - d.last < droneLiveS;
      if (r.drones) see('d:${d.mac}', live && d.hasPos, () => insideArea(d.lat!, d.lon!, poly), () => 'Drone ${d.label}');
      if (r.pilots) see('p:${d.mac}', live && d.hasPilot, () => insideArea(d.plat!, d.plon!, poly), () => 'Pilot of ${d.label}');
    }
    if (r.targets) {
      for (final t in m.targets.values) {
        see('t:${t.mac}', t.triOk && now - t.triTs < fenceTriS, () => insideArea(t.triLat, t.triLon, poly), () => _targetName(m, t));
      }
    }
    if (r.nodes) {
      for (final n in m.nodes.values) {
        see('n:${n.id}', n.hasPos && n.online, () => insideArea(n.lat!, n.lon!, poly), () => 'Node ${n.label}');
      }
    }
    if (r.me) {
      final f = Wardrive.I.fix;
      see('me', f != null && (clockNow() - Wardrive.I.fixTs).abs() < 60, () => insideArea(f!.lat, f.lon, poly), () => 'You');
    }
    return (inside: inside, fresh: fresh, known: known);
  }

  static String _targetName(Model m, Target t) {
    final a = m.aliasOf(t.mac);
    if (a.isNotEmpty) return a;
    if (t.name.isNotEmpty) return t.name;
    return t.descr.isNotEmpty ? '${t.descr} ${t.mac}' : t.mac;
  }

  /// One pass over every fenced area; returns the crossings it found (and raises them).
  List<FenceCross> check() {
    final m = _m;
    if (m == null || rules.isEmpty) return const [];
    final now = _now();
    final out = <FenceCross>[];
    final areas = {
      for (final mk in m.marks)
        if (mk.kind == 'area' && mk.pts.length >= 3) mk.id: mk,
    };
    for (final e in rules.entries) {
      final mk = areas[e.key];
      if (mk == null || !e.value.on) continue;
      final sc = _scan(m, mk.pts, e.value, now);
      final prev = _inside[e.key];
      // an item that only went quiet (drone unheard, node offline, fix gone stale) keeps
      // its last state: it has not left, it is just not heard; one gone from the model drops
      final cur = {
        ...sc.inside,
        for (final p in (prev ?? const <String, String>{}).entries)
          if (!sc.fresh.contains(p.key) && sc.known.contains(p.key)) p.key: p.value,
      };
      _inside[e.key] = cur;
      if (prev == null) continue; // the starting point
      final name = mk.name.isEmpty ? 'Area' : mk.name;
      for (final k in sc.inside.keys) {
        if (!prev.containsKey(k)) out.add(FenceCross(name, k, sc.inside[k]!, true));
      }
      if (e.value.exit) {
        // left = seen now, at a fresh position, outside
        for (final k in prev.keys) {
          if (sc.fresh.contains(k) && !sc.inside.containsKey(k)) out.add(FenceCross(name, k, prev[k]!, false));
        }
      }
    }
    for (final c in out) {
      log.insert(0, (now, c));
      m.fenceEvent(
        MeshEvent(
          MeshEventKind.geofence,
          c.key,
          'GEOFENCE  ${c.area}',
          '${c.who} ${c.entered ? 'entered' : 'left'} ${c.area}',
          data: {'area': c.area, 'who': c.who, 'key': c.key, 'entered': c.entered},
        ),
      );
    }
    if (log.length > 100) log.removeRange(100, log.length);
    if (out.isNotEmpty) notifyListeners();
    return out;
  }
}
