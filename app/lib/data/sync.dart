// The phone and the dashboard in sync, the phone the higher truth.
//
// Every edit lands in the phone's own store first (MeshStore), whichever connection is up,
// so the phone is complete on its own. When the dashboard is connected (and ticked):
//   - a value the phone has (set, or deliberately cleared) wins: it is pushed to the
//     dashboard wherever the dashboard differs;
//   - a value only the dashboard has fills the phone in.
// Covered: each node's name, color, notes and place; device names and notes; each drone's
// name, tag and notes. A key present in the phone's record (even empty or null) means the
// phone decided it; an absent key means the phone has no say yet.
import 'dart:async';
import 'dart:convert';

import '../main.dart';
import 'store.dart';

class Sync {
  Sync._();
  static final I = Sync._();

  static const nodeKeys = ['alias', 'color', 'notes', 'lat', 'lon'];
  static const droneKeys = ['alias', 'tag', 'notes'];

  /// What was last pushed per field ("node|ID|key" -> json), so a value is sent once,
  /// not on every fleet update while the dashboard catches up.
  final _pushed = <String, String>{};

  bool get _dashOn {
    try {
      return App.I.s.useDash && App.I.dash.running;
    } catch (_) {
      return false; // no app around (tests)
    }
  }

  Future<MeshStore> _st() async {
    final st = MeshStore.I;
    await st.load();
    return st;
  }

  static bool _same(Object? a, Object? b) {
    if (a is num && b is num) return (a - b).abs() < 1e-7;
    final x = a is String && a.isEmpty ? null : a, y = b is String && b.isEmpty ? null : b;
    return x == y;
  }

  // ---------------------------------------------------------------- the phone's edits

  Future<void> nodeSet(String id, Map<String, dynamic> body) async {
    final st = await _st();
    final n = st.nodes.putIfAbsent(id.toUpperCase(), () => {});
    for (final k in nodeKeys) {
      if (body.containsKey(k)) n[k] = body[k];
    }
    st.dirty();
  }

  Future<void> alias(String mac, String v) async {
    final st = await _st();
    st.aliases[mac.toUpperCase()] = v; // '' = cleared on purpose
    st.dirty();
  }

  Future<void> notes(String mac, String v) async {
    final st = await _st();
    st.notes[mac.toUpperCase()] = v;
    st.dirty();
  }

  Future<void> droneMeta(String mac, Map<String, dynamic> body) async {
    final st = await _st();
    final d = st.droneMeta.putIfAbsent(mac.toUpperCase(), () => {});
    for (final k in droneKeys) {
      if (body.containsKey(k)) d[k] = body[k];
    }
    st.dirty();
  }

  // ---------------------------------------------------------------- against the dashboard

  void _push(String key, String path, Map<String, dynamic> body) {
    final j = jsonEncode(body);
    if (_pushed[key] == j) return;
    _pushed[key] = j;
    unawaited(App.I.dash.postChecked(path, body).then((r) {
      if (r.$1 == null) _pushed.remove(key); // refused or unreachable: try again next time
    }));
  }

  /// The dashboard's fleet: fill the phone in, push what the phone says otherwise.
  Future<void> dashNodes(Map<String, dynamic> fleet) async {
    final st = await _st();
    var changed = false;
    for (final n in (fleet['nodes'] as List? ?? const [])) {
      if (n is! Map) continue;
      final id = '${n['id'] ?? ''}'.toUpperCase();
      if (id.isEmpty) continue;
      final mine = st.nodes.putIfAbsent(id, () => {});
      final push = <String, dynamic>{};
      // a node that says where it is (GPS: build G / Y; a mesh link at the phone, L) is
      // never placed by hand: its place is left out both ways
      final fw = '${(n['cfg'] is Map ? (n['cfg'] as Map)['fw'] : null) ?? n['fw'] ?? ''}'.trim();
      final moving = fw.isNotEmpty && 'GYL'.contains(fw[fw.length - 1]);
      for (final k in nodeKeys) {
        if (moving && (k == 'lat' || k == 'lon')) continue;
        final theirs = n[k];
        if (mine.containsKey(k)) {
          if (!_same(mine[k], theirs)) push[k] = mine[k];
        } else if (theirs != null && !(theirs is String && theirs.isEmpty) && !(k == 'lat' && theirs == 0)) {
          mine[k] = theirs;
          changed = true;
        }
      }
      // a place goes as a pair
      if (push.containsKey('lat') || push.containsKey('lon')) {
        push['lat'] = mine['lat'];
        push['lon'] = mine['lon'];
      }
      if (push.isNotEmpty && _dashOn) _push('node|$id', '/api/nodes/$id', push);
    }
    if (changed) st.dirty();
  }

  /// The dashboard's device names (and notes): kept on the phone, and the phone's own
  /// shown over them.
  Future<void> dashAliases(Map<String, Map<String, dynamic>> theirs) async {
    final st = await _st();
    var changed = false;
    for (final e in theirs.entries) {
      final v = '${e.value['alias'] ?? ''}'.trim();
      if (!st.aliases.containsKey(e.key)) {
        if (v.isNotEmpty) {
          st.aliases[e.key] = v;
          changed = true;
        }
      }
      final n = '${e.value['notes'] ?? ''}'.trim();
      if (n.isNotEmpty && !st.notes.containsKey(e.key)) {
        st.notes[e.key] = n;
        changed = true;
      }
    }
    _overlay(st);
    // the phone's names the dashboard lacks or has otherwise
    if (_dashOn) {
      for (final e in st.aliases.entries) {
        final v = '${theirs[e.key]?['alias'] ?? ''}'.trim();
        if (!_same(e.value, v)) _push('alias|${e.key}', '/api/devices/${e.key}', {'alias': e.value});
      }
    }
    if (changed) st.dirty();
  }

  /// The model's names are the dashboard's as they arrive: the phone's go over them (a name
  /// set here and not on the dashboard yet, or cleared here, shows as the phone has it).
  void _overlay(MeshStore st) {
    try {
      final m = App.I.m;
      var any = false;
      for (final e in st.aliases.entries) {
        final cur = m.aliases[e.key];
        if ('${cur?['alias'] ?? ''}' == e.value) continue;
        if (e.value.isEmpty) {
          if (cur == null) continue;
          m.aliases[e.key] = {...cur, 'alias': ''};
        } else {
          m.aliases[e.key] = {...?cur, 'alias': e.value};
        }
        any = true;
      }
      if (any) m.changed();
    } catch (_) {} // no app around (tests)
  }

  /// One drone as the dashboard has it (its name, tag, notes).
  Future<void> dashDrone(Map<String, dynamic> d) async {
    final mac = '${d['mac'] ?? ''}'.toUpperCase();
    if (mac.isEmpty) return;
    final st = await _st();
    final mine = st.droneMeta.putIfAbsent(mac, () => {});
    final push = <String, dynamic>{};
    var changed = false;
    for (final k in droneKeys) {
      if (!d.containsKey(k)) continue;
      final theirs = d[k];
      if (mine.containsKey(k)) {
        if (!_same(mine[k], theirs) && !(k == 'tag' && mine[k] == 'unknown' && theirs == null)) push[k] = mine[k];
      } else if (theirs != null && !(theirs is String && theirs.isEmpty) && !(k == 'tag' && theirs == 'unknown')) {
        mine[k] = theirs;
        changed = true;
      }
    }
    if (push.isNotEmpty && _dashOn) _push('drone|$mac', '/api/drones/$mac', push);
    if (changed) st.dirty();
  }

  /// The phone's own values over the dashboard's, for the views (drone names, tags).
  Map<String, dynamic>? droneOverride(String mac) => MeshStore.I.droneMeta[mac.toUpperCase()];
}
