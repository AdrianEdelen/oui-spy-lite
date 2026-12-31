// What one node detected (the user: "if we click on a node in fleet, we hsould be able to look at
// its detections per node, like if our back porch solar, we click on it in fleet or on map,
// somehwere in its info it shows everyhthing it has detected"): each device once, with that node's
// own record of it: when it first and last heard it, how many times, the signal it heard, what it
// is and why it was caught.
//
// Built from everything the app keeps: the phone's store (every detection and every device record,
// the database's too: MeshStore.nodeHistory), the dashboard's when it is up (its devices and
// detections for the node), and what is in memory now (the latest detections, the devices in view,
// the drones, the wardrive's flagged finds, the FPV finds). A device several of them know is one
// entry: the earliest first, the latest last, the newest reading's signal and words. Their counts
// are of the same sightings, so the largest is taken, never their sum; only the detections that
// came after the history was read are added to it.
import 'dart:math' as math;

import 'fpv.dart';
import 'model.dart';
import 'wardrive.dart';

String _s(Object? v) => v == null ? '' : '$v';
double _d(Object? v) => v is num ? v.toDouble() : 0;
int? _i(Object? v) => v is num ? v.round() : null;

/// One device a node detected (or one FPV channel it found video on), as that node heard it.
class NodeCatch {
  NodeCatch(this.key);

  /// Its MAC (capitals), or "FPV R1" (the channel) for a video find, which has none.
  final String key;

  /// What caught it, as the node reported it: its filter's words, the filter's type and what
  /// matched, its radio ('ble', 'wifi', 'fpv'), the name it gave.
  String descr = '', type = '', match = '', dom = '', name = '';

  /// How it was caught when no node's filters caught it: 'wardrive' (a wardrive sighting a watch
  /// rule or a detection names), 'fpv' (video on a channel); '' for a node's own detection, which
  /// stands over a wardrive's flag of the same device.
  String get source => _node ? '' : _via;
  bool _node = false;
  String _via = '';

  /// When this node first and last heard it (wall clock, s; 0 when unknown).
  double first = 0, last = 0;

  /// The signal of this node's newest reading of it, and the strongest it heard (dBm; an FPV
  /// find's level in percent).
  int? rssi, best;

  double _rssiTs = -1, _whatTs = -1, _histLast = 0;
  int _rows = 0, _extra = 0, _count = 0, _dashRows = 0;

  /// How many times this node heard it (at least once).
  int get times => math.max(1, math.max(_rows + _extra, math.max(_count, _dashRows)));

  /// It as a detection, for what the lists mark it with (common.dart: typeColor, detKind,
  /// isDrone, deviceTitle).
  Det det(String node) => Det.fromJson({
    'ts': last,
    'mac': key,
    'node': node,
    'descr': descr,
    'type': type,
    'match': match,
    'dom': dom,
    'name': name,
    'rssi': rssi,
    'source': source,
  });
}

/// The history of what a node detected, read once for its page: the phone's store (the
/// database's too), and the dashboard's devices and detections for it when the dashboard is up.
class NodeHistory {
  const NodeHistory({this.groups = const [], this.records = const {}, this.dashDevices = const [], this.dashRows = const [], this.read = false});

  /// Each device's detections summed up ({mac, first, last, n, best, row}: MeshStore.nodeHistory).
  final List<Map<String, dynamic>> groups;

  /// The device records that name the node ({nodes: {id: n}, at: {id: [first, last, rssi]}, ...}).
  final Map<String, Map<String, dynamic>> records;

  /// The dashboard's devices for the node (/api/devices?node=: {mac, first, last, hits, best,
  /// descr, type, dom, name}) and its latest detections by it (/api/detections?node=).
  final List<Map<String, dynamic>> dashDevices, dashRows;

  /// Read (false: not yet, or nothing could be read).
  final bool read;
}

/// The dashboard's devices and detections for [node] through [get] (its GET: a path to JSON);
/// empty lists when it does not answer.
Future<(List<Map<String, dynamic>>, List<Map<String, dynamic>>)> dashNodeDets(String node, Future<dynamic> Function(String path, {Duration timeout}) get) async {
  List<Map<String, dynamic>> rows(Object? j) => [
    if (j is Map && j['rows'] is List)
      for (final r in j['rows'] as List)
        if (r is Map) r.cast<String, dynamic>(),
  ];
  final n = Uri.encodeQueryComponent(node);
  try {
    final dev = await get('/api/devices?node=$n&src=det&limit=2000', timeout: const Duration(seconds: 30));
    final det = await get('/api/detections?node=$n&limit=1000', timeout: const Duration(seconds: 30));
    return (rows(dev), rows(det));
  } catch (_) {
    return (const <Map<String, dynamic>>[], const <Map<String, dynamic>>[]);
  }
}

/// Every device the nodes [ids] detected, folded together from each source in turn (the history
/// first, then what is in memory); [list] is the result, newest first. [ids] are one node's names:
/// its id, and for the board on the phone the names its catches had before its id came.
class NodeDets {
  NodeDets(Iterable<String> ids) : ids = {for (final i in ids) i.toUpperCase()};
  final Set<String> ids;
  final _by = <String, NodeCatch>{};

  /// One of these names [node].
  bool heardBy(String node) => ids.contains(node.toUpperCase());

  /// The entry for [key], when it is listed.
  NodeCatch? operator [](String key) => _by[key.toUpperCase()];
  Iterable<String> get keys => _by.keys;

  NodeCatch _of(String key) => _by.putIfAbsent(key.toUpperCase(), () => NodeCatch(key.toUpperCase()));

  /// A reading at [ts]: the times widen, the newest reading gives the signal and its words
  /// ([weak]: words that only fill a blank, as a wardrive's flag of something a node caught).
  void _at(NodeCatch c, double ts, {int? rssi, String descr = '', String type = '', String match = '', String dom = '', String name = '', bool weak = false}) {
    if (ts > 0) {
      if (c.first <= 0 || ts < c.first) c.first = ts;
      if (ts > c.last) c.last = ts;
    }
    if (rssi != null) {
      if (ts >= c._rssiTs) {
        c.rssi = rssi;
        c._rssiTs = ts;
      }
      if (c.best == null || rssi > c.best!) c.best = rssi;
    }
    final newer = !weak && ts >= c._whatTs;
    if (newer && (descr.isNotEmpty || type.isNotEmpty)) c._whatTs = ts;
    String pick(String v, String cur) => v.isNotEmpty && (newer || cur.isEmpty) ? v : cur;
    c.descr = pick(descr, c.descr);
    c.type = pick(type, c.type);
    c.match = pick(match, c.match);
    c.dom = pick(dom, c.dom);
    c.name = pick(name, c.name);
  }

  /// [key]'s entry, caught by the node itself.
  NodeCatch _mine(String key) => _of(key).._node = true;

  /// The store's summary of one device's detections by the node (MeshStore.nodeHistory).
  void group(Map<String, dynamic> g) {
    final mac = _s(g['mac']).toUpperCase();
    if (mac.isEmpty) return;
    final c = _mine(mac);
    final r = (g['row'] as Map?)?.cast<String, dynamic>() ?? const <String, dynamic>{};
    _at(c, _d(g['first']));
    final last = _d(g['last']);
    _at(c, last, rssi: _i(r['rssi']), descr: _s(r['descr']), type: _s(r['type']), match: _s(r['match']), dom: _s(r['dom']), name: _s(r['name']));
    final b = _i(g['best']);
    if (b != null && (c.best == null || b > c.best!)) c.best = b;
    c._rows = math.max(c._rows, _i(g['n']) ?? 0);
    c._histLast = math.max(c._histLast, last);
  }

  /// A device's record: how many times the node heard it (every sighting, updates too) and, since
  /// they are kept, the node's own first and last time and last signal. A device the node alone
  /// heard has the record's own times and best signal.
  void record(String mac, Map<String, dynamic> rec) {
    final ns = rec['nodes'];
    if (ns is! Map) return;
    var n = 0;
    var named = false;
    for (final e in ns.entries) {
      if (!heardBy(_s(e.key))) continue;
      named = true;
      n += _i(e.value) ?? 0;
    }
    if (!named) return;
    final c = _mine(mac);
    c._count = math.max(c._count, n);
    var timed = false;
    final at = rec['at'];
    if (at is Map) {
      for (final e in at.entries) {
        final p = e.value;
        if (!heardBy(_s(e.key)) || p is! List || p.length < 2) continue;
        timed = true;
        _at(c, _d(p[0]));
        _at(c, _d(p[1]), rssi: p.length > 2 ? _i(p[2]) : null);
      }
    }
    if (!timed && ns.keys.every((k) => heardBy(_s(k)))) {
      _at(c, _d(rec['first']));
      _at(c, _d(rec['last']));
      final b = _i(rec['best']);
      if (b != null && (c.best == null || b > c.best!)) c.best = b;
    }
    // its words fill what no detection gave
    _at(c, 0, descr: _s(rec['descr']), type: _s(rec['type']), dom: _s(rec['dom']), name: _s(rec['name']), weak: true);
  }

  /// One of the dashboard's devices for the node: its detections by the node summed up there.
  void dashDevice(Map<String, dynamic> r) {
    final mac = _s(r['mac']).toUpperCase();
    if (mac.isEmpty) return;
    final c = _mine(mac);
    final last = _d(r['last']);
    _at(c, _d(r['first']));
    _at(c, last, descr: _s(r['descr']), type: _s(r['type']), dom: _s(r['dom']), name: _s(r['name']));
    final b = _i(r['best']);
    if (b != null && (c.best == null || b > c.best!)) c.best = b;
    c._rows = math.max(c._rows, _i(r['hits']) ?? 0);
    c._histLast = math.max(c._histLast, last);
  }

  /// One of the dashboard's detections by the node: its signal and what matched.
  void dashRow(Map<String, dynamic> r) {
    final mac = _s(r['mac']).toUpperCase();
    if (mac.isEmpty || (_s(r['node']).isNotEmpty && !heardBy(_s(r['node'])))) return;
    final c = _mine(mac);
    _at(c, _d(r['ts']), rssi: _i(r['rssi']), descr: _s(r['descr']), type: _s(r['type']), match: _s(r['match']), dom: _s(r['dom']), name: _s(r['name']));
    c._dashRows++;
  }

  /// A detection in memory (the feed's): one more time when it came after the history was read.
  void row(Det d) {
    if (d.mac.isEmpty || !heardBy(d.node)) return;
    final c = _mine(d.mac);
    _at(c, d.ts, rssi: d.rssi, descr: d.descr, type: d.type, match: d.match, dom: d.dom, name: d.name);
    if (d.ts > c._histLast) c._extra++;
  }

  /// A device in view now: the node's reading of it in its latest report (seen_by). Its time and
  /// signal are this node's; the target's words may be another node's filter's, so they only fill
  /// a blank.
  void live(Target t) {
    for (final s in t.seen) {
      if (!heardBy(s.node)) continue;
      _at(_mine(t.mac), t.last - s.age, rssi: s.rssi, descr: t.descr, type: t.type, match: t.match, dom: t.dom, name: t.name, weak: true);
    }
  }

  /// A Remote ID drone whose last report came from the node: its latest time and signal on the
  /// node's entry for it (under the address the node heard it on, one drone one row). Its
  /// detections make the entry; the drone alone does not (it stays when they are cleared).
  void drone(Drone d) {
    if (!heardBy(_s(d.raw['node']))) return;
    final key = [d.mac, for (final l in d.links) l.$1].map((k) => k.toUpperCase()).where(_by.containsKey).firstOrNull;
    if (key == null) return;
    final named = d.label.isNotEmpty && d.label.toUpperCase() != d.mac;
    _at(_mine(key), d.last, rssi: d.rssi, descr: 'DRONE ${named ? d.label : 'Remote ID'}', type: 'RID', dom: _s(d.raw['src']) == 'ble' ? 'ble' : 'wifi', weak: true);
  }

  /// A wardrive sighting the node heard that a watch rule or a detection names ([why]: wd_flag.dart);
  /// one no wardriver is named on is nobody's.
  void wardrive(WdDevice w, String why) {
    final by = {
      for (final b in [...w.by, w.node])
        if (b.isNotEmpty) b.toUpperCase(),
    };
    if (!by.any(ids.contains)) return;
    final c = _of(w.mac).._via = 'wardrive';
    _at(c, w.first);
    _at(c, w.last, rssi: w.rssiNow ?? w.rssi, descr: why, type: 'WD', dom: w.isWifi ? 'wifi' : 'ble', name: w.name, weak: true);
    c._count = math.max(c._count, w.seen);
  }

  /// FPV video the node found on a channel: its channel's entry, one more find.
  void fpv(FpvDet f) {
    if (!heardBy(f.node)) return;
    final c = _of('FPV ${f.name}').._via = 'fpv';
    _at(c, f.ts, rssi: (f.level * 100).round(), descr: 'FPV video ${f.name} ${f.mhz} MHz', type: 'FPV', dom: 'fpv');
    c._extra++;
  }

  /// The history in, then what is in memory over it: [m]'s detections, the devices in view, the
  /// drones; [resident] the store's records in memory now (their counts as they are now); the
  /// wardrive's flagged finds with why ([flagged]); the FPV finds ([fpvs]).
  static NodeDets build(
    Iterable<String> ids,
    NodeHistory h, {
    Model? m,
    Map<String, Map<String, dynamic>> resident = const {},
    Iterable<(WdDevice, String)> flagged = const [],
    Iterable<FpvDet> fpvs = const [],
  }) {
    final out = NodeDets(ids);
    for (final g in h.groups) {
      out.group(g);
    }
    for (final e in h.records.entries) {
      out.record(e.key.toUpperCase(), e.value);
    }
    for (final r in h.dashDevices) {
      out.dashDevice(r);
    }
    for (final r in h.dashRows) {
      out.dashRow(r);
    }
    if (m != null) {
      for (final d in m.dets) {
        out.row(d);
      }
      for (final t in m.targets.values) {
        out.live(t);
      }
      for (final d in m.drones.values) {
        out.drone(d);
      }
    }
    // a device heard now, its record in memory: the counts as they stand
    for (final k in out._by.keys.toList()) {
      final r = resident[k];
      if (r != null) out.record(k, r);
    }
    for (final (w, why) in flagged) {
      out.wardrive(w, why);
    }
    for (final f in fpvs) {
      out.fpv(f);
    }
    return out;
  }

  /// Newest first (the one heard last on top); equal times by key, so the order holds still.
  List<NodeCatch> get list => _by.values.toList()
    ..sort((a, b) {
      final c = b.last.compareTo(a.last);
      return c != 0 ? c : a.key.compareTo(b.key);
    });
}
