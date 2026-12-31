// The dashboard's history kept on the phone. While the dashboard is connected (and
// ticked), what it knows lands in the phone's own store (MeshStore) as well: every device
// it has detected, its whole wardrive history (into the phone's wardrive list), the detections, the drones and their flights, the
// hourly counts. So the phone has all of it with the dashboard gone, on a board over
// Bluetooth or USB, or on nothing at all.
//
// Nothing is counted twice: a record from the dashboard is merged (first = earliest,
// last = latest, hits = the larger), a detection the phone already has is skipped.
// Names and notes go through Sync (the phone's own win). It all stays in the app's private
// storage; nothing here sends anything anywhere.
import 'dart:async';

import 'hunt_echo.dart';
import 'steady.dart';
import 'store.dart';
import 'wardrive.dart';

class Mirror {
  Mirror._();
  static final I = Mirror._();

  /// A full pull this often while connected (the live feed fills the gaps between).
  static const everyS = 600;

  bool _busy = false;
  double _lastPull = 0;

  static double get _now => clockNow();
  static String _s(Object? v) => v == null ? '' : '$v';

  Future<MeshStore> _st() async {
    final st = MeshStore.I;
    await st.load();
    return st;
  }

  /// Time for a full pull (on connect, then every [everyS]).
  bool get due => !_busy && _now - _lastPull >= everyS;

  /// Everything the dashboard has, merged in. [get] is the dashboard's GET (path -> json).
  Future<void> pull(Future<dynamic> Function(String path, {Duration timeout}) get) async {
    if (_busy) return;
    _busy = true;
    _lastPull = _now;
    try {
      final st = await _st();
      final j = await get('/api/devices?src=det&limit=2000', timeout: const Duration(seconds: 30));
      if (j is Map && j['rows'] is List) {
        for (final r in j['rows'] as List) {
          if (r is Map) device(st, r.cast<String, dynamic>());
        }
      }
      // the wardrive history whole (its own endpoint has no 2000 cap), into the phone's
      // wardrive list, which the Wardrive tab and the Feed both read
      final w = await get('/api/wardrive?scope=history', timeout: const Duration(seconds: 60));
      if (w is Map && w['devices'] is List) Wardrive.I.keepHistory(w['devices'] as List);
      final s = await get('/api/stats', timeout: const Duration(seconds: 12));
      if (s is Map) stats(st, s.cast<String, dynamic>());
      // every drone it kept, with their flights where the phone has fewer reports
      final d = await get('/api/drones?hours=876000&track=0&rtrack=0&limit=500', timeout: const Duration(seconds: 30));
      if (d is Map) {
        for (final l in const ['live', 'recent']) {
          for (final o in (d[l] as List? ?? const [])) {
            if (o is! Map) continue;
            final dr = o.cast<String, dynamic>();
            final mac = _s(dr['mac']).toUpperCase();
            if (mac.isEmpty) continue;
            droneState(st, dr);
            final mine = st.droneReports[mac] ?? const [];
            final theirs = (dr['reports'] as num?)?.toInt() ?? 0;
            // the dashboard counts every report and keeps more than the phone does, so its
            // count stays above ours: fetch again only when it grew since the last merge
            final had = (st.droneLast[mac]?['mirrored'] as num?)?.toInt() ?? 0;
            if (theirs > mine.length && theirs > had) {
              final f = await get('/api/drones/$mac/flights?days=365', timeout: const Duration(seconds: 30));
              if (f is Map && f['flights'] is List) {
                flights(st, mac, f['flights'] as List);
                st.droneLast[mac]?['mirrored'] = theirs;
              }
            }
          }
        }
      }
      st.dirty();
    } catch (_) {
      // a dashboard gone mid-pull: the next one picks up
    } finally {
      _busy = false;
    }
  }

  /// One device record from the dashboard (/api/devices row), merged into the phone's.
  static void device(MeshStore st, Map<String, dynamic> r, {bool wardriven = false}) {
    final mac = _s(r['mac']).toUpperCase();
    if (mac.isEmpty) return;
    final first = (r['first'] as num?)?.toDouble(), last = (r['last'] as num?)?.toDouble();
    if (last == null) return;
    st.change(mac, make: () => {'first': first ?? last, 'last': last, 'hits': 0, 'nodes': <String, dynamic>{}, 'intel': <String, dynamic>{}}, (d) {
      if (first != null && first < ((d['first'] as num?) ?? double.infinity)) d['first'] = first;
      if (last > ((d['last'] as num?) ?? 0)) d['last'] = last;
      final hits = (r['hits'] as num?)?.toInt() ?? 0;
      if (hits > ((d['hits'] as num?) ?? 0)) d['hits'] = hits;
      final best = (r['best'] as num?)?.toInt();
      if (best != null && best > ((d['best'] as num?) ?? -999)) d['best'] = best;
      for (final k in const ['dom', 'type', 'descr', 'name']) {
        final v = _s(r[k]);
        // (a Foxhunter's echo of its target is no description: hunt_echo.dart)
        if (v.isNotEmpty && _s(d[k]).isEmpty && !(k == 'descr' && isHuntEcho(v))) d[k] = v;
      }
      if (wardriven) {
        d['wd'] = true;
        for (final k in const ['sec', 'ch']) {
          if (r[k] != null) ((d['intel'] ??= <String, dynamic>{}) as Map)[k] = r[k];
        }
      } else {
        d['det'] = true;
      }
      final ns = ((d['nodes'] as Map?) ?? const {}).cast<String, dynamic>();
      for (final n in (r['nodes'] as List? ?? const [])) {
        final id = _s(n).toUpperCase();
        if (id.isNotEmpty) ns.putIfAbsent(id, () => 1);
      }
      d['nodes'] = ns;
    });
  }

  /// A live detection from the dashboard (its socket, or the state's recent list): kept
  /// unless the phone already has it (a board on the phone heard it too).
  static void det(MeshStore st, Map<String, dynamic> o, {bool live = true}) {
    final mac = _s(o['mac']).toUpperCase();
    final ts = (o['ts'] as num?)?.toDouble();
    if (mac.isEmpty || ts == null) return;
    if (isHuntEcho(o['descr'])) return; // a Foxhunter's echo of its target: no detection
    final node = _s(o['node']).toUpperCase(), type = _s(o['type']).toUpperCase();
    for (final x in st.dets.reversed.take(400)) {
      if ((x['ts'] as num? ?? 0) < ts - 60) break;
      if (x['mac'] == mac && _s(x['node']).toUpperCase() == node && _s(x['type']).toUpperCase() == type && ((x['ts'] as num) - ts).abs() < 6) return;
    }
    // an older one the store has already scrolled past: skip it rather than re-add it
    if (!live && st.dets.isNotEmpty && ts < ((st.dets.first['ts'] as num?) ?? 0)) return;
    final dom = _s(o['dom']).isNotEmpty ? _s(o['dom']) : (type == 'PROBE' || type == 'BEACON' ? 'wifi' : 'ble');
    final row = <String, dynamic>{
      'id': 0,
      'ts': ts,
      'node': node,
      'mac': mac,
      'alias': _s(o['alias']),
      'rssi': o['rssi'],
      'type': type,
      'match': _s(o['match']),
      'descr': _s(o['descr']),
      'dom': dom,
      'source': 'dash',
      'name': _s(o['name']),
      'group': _s(o['group']),
      'is_new': o['is_new'] == true || o['is_new'] == 1,
      'seen_by': o['seen_by'] ?? const [],
      'closest': _s(o['closest']),
    };
    if (live) {
      st.intel(mac, ts, dom: dom, type: type, descr: row['descr'] as String, name: row['name'] as String, node: node.isEmpty ? 'HOME' : node, rssi: (o['rssi'] as num?)?.toInt());
      st.change(mac, (d) => d['det'] = true);
      st.addDet(row, ts);
    } else {
      // the state's recent list: in time order, without counting them as new sightings
      st.keepDet(row, ts);
    }
  }

  /// The dashboard's hourly counts and totals: the larger of its and the phone's per hour.
  static void stats(MeshStore st, Map<String, dynamic> s) {
    for (final h in (s['hourly'] as List? ?? const [])) {
      if (h is! Map || h['h'] is! num) continue;
      final k = '${(h['h'] as num) ~/ 3600}';
      final c = (h['c'] as num?)?.toInt() ?? 0;
      if (c > (st.hours[k] ?? 0)) st.hours[k] = c;
    }
    final t = (s['total'] as num?)?.toInt();
    if (t != null && t > st.total) st.total = t;
  }

  /// A drone as the dashboard lists it: its latest public state, when newer than the phone's.
  static void droneState(MeshStore st, Map<String, dynamic> o) {
    final mac = _s(o['mac']).toUpperCase();
    final last = (o['last'] as num?)?.toDouble();
    if (mac.isEmpty || last == null) return;
    final cur = st.droneLast.putIfAbsent(mac, () => {'first': (o['first'] as num?)?.toDouble() ?? last, 'reports': 0});
    final first = (o['first'] as num?)?.toDouble();
    if (first != null && first < ((cur['first'] as num?) ?? double.infinity)) cur['first'] = first;
    final n = (o['reports'] as num?)?.toInt() ?? 0;
    if (n > ((cur['reports'] as num?) ?? 0)) cur['reports'] = n;
    if (last < ((cur['last'] as num?) ?? 0)) return;
    cur['last'] = last;
    for (final k in const ['id', 'op', 'desc', 'lat', 'lon', 'alt', 'hagl', 'spd', 'hdg', 'plat', 'plon', 'src', 'rssi', 'node', 'ua', 'uat', 'ua_type', 'vendor']) {
      if (o[k] != null && o[k] != '') cur[k] = o[k];
    }
  }

  /// A live drone report from the dashboard's socket, kept as the phone's own would be.
  static void droneReport(MeshStore st, Map<String, dynamic> o) {
    final mac = _s(o['mac']).toUpperCase();
    final ts = (o['last'] as num?)?.toDouble();
    if (mac.isEmpty || ts == null || o['meta'] == true || o['faa'] != null) return;
    if (o['lat'] == null && o['plat'] == null) {
      droneState(st, o);
      return;
    }
    st.addDroneReport(mac, ts, o);
  }

  /// A drone's stored flights (`/api/drones/<mac>/flights`): their track points as reports.
  static void flights(MeshStore st, String mac, List fl) {
    final byTs = <double, Map<String, dynamic>>{};
    for (final r in st.droneReports[mac] ?? const <Map<String, dynamic>>[]) {
      byTs[(r['ts'] as num).toDouble()] = r;
    }
    void put(List p, String la, String lo) {
      if (p.length < 3 || p[0] is! num || p[1] is! num || p[2] is! num) return;
      final ts = (p[0] as num).toDouble();
      final r = byTs.putIfAbsent(ts, () => {'ts': ts});
      r[la] = p[1];
      r[lo] = p[2];
      // its 4th value is height above ground or altitude, unsaid: left out
    }

    for (final f in fl) {
      if (f is! Map) continue;
      for (final p in (f['track'] as List? ?? const [])) {
        if (p is List) put(p, 'lat', 'lon');
      }
      for (final p in (f['ptrack'] as List? ?? const [])) {
        if (p is List) put(p, 'plat', 'plon');
      }
    }
    if (byTs.isEmpty) return;
    final l = byTs.values.toList()..sort((a, b) => (a['ts'] as num).compareTo(b['ts'] as num));
    thinReports(l); // past the most a drone's log keeps: thinned, its flights whole
    st.droneReports[mac] = l;
  }
}
