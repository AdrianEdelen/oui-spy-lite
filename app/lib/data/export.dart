// History tools: the dashboard's exports (detections CSV / JSON, sightings CSV) written to
// the app's documents folder, and clearing detections (all, one node's, one device's).
// Detections also as KML / KMZ (a placemark a detection, where it was made: [detWhere]), and
// one device's detections in every format (CSV, JSON record, KML, KMZ) for its page.
//
// On the dashboard they are its own endpoints (/api/export/..., POST /api/detections/clear),
// so the files are the same ones its web UI downloads. On USB the phone is the dashboard:
// detections come from its store (MeshStore.dets, the same columns as store.py DET_COLS);
// the dashboard's sightings table (node join / leave events) has no phone twin, so the USB
// "sightings" file is one row per device heard (MeshStore.devices).
import 'dart:convert';
import 'dart:io';

import 'package:http/http.dart' as http;
import 'package:path_provider/path_provider.dart';

import 'backend.dart';
import 'dashboard.dart';
import 'kmz.dart';
import 'local_mesh.dart';
import 'model.dart';
import 'public_files.dart' show appOwnDir;
import 'store.dart';
import 'tri.dart';
import 'wardrive.dart';

/// store.py DET_COLS, with the dashboard's leading local `time` and trailing `mac_alias`.
const detCols = ['time', 'id', 'ts', 'node', 'mac', 'alias', 'rssi', 'type', 'match', 'descr', 'dom', 'source', 'is_new', 'mac_alias'];
const deviceCols = ['mac', 'alias', 'dom', 'type', 'name', 'descr', 'first', 'last', 'first_time', 'last_time', 'hits', 'best', 'nodes'];

String _two(int v) => v.toString().padLeft(2, '0');
String _time(num ts) {
  final t = DateTime.fromMillisecondsSinceEpoch((ts * 1000).round());
  return '${t.year}-${_two(t.month)}-${_two(t.day)} ${_two(t.hour)}:${_two(t.minute)}:${_two(t.second)}';
}

String _stamp() {
  final t = timeNow();
  return '${t.year}${_two(t.month)}${_two(t.day)}-${_two(t.hour)}${_two(t.minute)}${_two(t.second)}';
}

/// One CSV field (RFC 4180: quoted when it holds a comma, quote or line break).
String csvField(Object? v) {
  if (v == null) return '';
  final s = v is bool ? (v ? '1' : '0') : '$v';
  return s.contains(RegExp('[",\r\n]')) ? '"${s.replaceAll('"', '""')}"' : s;
}

String toCsv(List<String> cols, Iterable<Map<String, dynamic>> rows) {
  final b = StringBuffer()..write('${cols.join(',')}\r\n');
  for (final r in rows) {
    b.write('${cols.map((c) => csvField(r[c])).join(',')}\r\n');
  }
  return b.toString();
}

/// The detection filters the dashboard's exports take (`q`, `node`, `dom`, `since`).
class ExportFilter {
  const ExportFilter({this.q = '', this.node = '', this.dom = '', this.since});
  final String q, node, dom;
  final double? since;
  String get query => [
    if (q.isNotEmpty) 'q=${Uri.encodeQueryComponent(q)}',
    // the export endpoint takes one node id (a `kind:` pick is the device list's alone)
    if (node.isNotEmpty && !node.startsWith('kind:')) 'node=${Uri.encodeQueryComponent(node)}',
    if (dom.isNotEmpty) 'dom=$dom',
    if (since != null) 'since=${since!.round()}',
  ].join('&');
}

/// The phone's detections that pass [f], oldest first, as export rows. [nodeOk] decides a
/// node filter the store can't (a `kind:` one); by default it is the node id. (The ones in
/// memory: [exportDetections] reads every one from the database.)
List<Map<String, dynamic>> localDetRows(ExportFilter f, {bool Function(String node)? nodeOk}) => [
  for (final d in MeshStore.I.dets) ?_detRow(d, f, nodeOk),
];

/// One detection as an export row, or null when it does not pass [f].
Map<String, dynamic>? _detRow(Map<String, dynamic> d, ExportFilter f, bool Function(String node)? nodeOk) {
  final s = MeshStore.I;
  final ql = f.q.toLowerCase();
  final mac = '${d['mac'] ?? ''}';
  final node = '${d['node'] ?? ''}';
  if (f.dom.isNotEmpty && d['dom'] != f.dom) return null;
  if (f.node.isNotEmpty && !(nodeOk?.call(node) ?? node == f.node)) return null;
  final ts = (d['ts'] as num?) ?? 0;
  if (f.since != null && ts < f.since!) return null;
  if (ql.isNotEmpty && !'$mac ${d['descr'] ?? ''} ${d['name'] ?? ''} ${d['alias'] ?? ''} ${s.aliases[mac] ?? ''}'.toLowerCase().contains(ql)) return null;
  return {for (final c in detCols) c: d[c], 'time': _time(ts), 'is_new': d['is_new'] == true ? 1 : 0, 'mac_alias': s.aliases[mac]};
}

/// Every device a node caught (its filters' detections, drones too) that the phone keeps, as
/// export rows (the ones in memory: [exportSightings] reads every one from the database).
List<Map<String, dynamic>> localDeviceRows() => [
  for (final e in MeshStore.I.devices.entries) _deviceRow(e.key, e.value),
]..sort((a, b) => ((a['first'] as num?) ?? 0).compareTo((b['first'] as num?) ?? 0));

Map<String, dynamic> _deviceRow(String mac, Map<String, dynamic> d) => {
  'mac': mac,
  'alias': MeshStore.I.aliases[mac],
  'dom': d['dom'],
  'type': d['type'],
  'name': d['name'],
  'descr': d['descr'],
  'first': d['first'],
  'last': d['last'],
  'first_time': d['first'] is num ? _time(d['first'] as num) : '',
  'last_time': d['last'] is num ? _time(d['last'] as num) : '',
  'hits': d['hits'],
  'best': d['best'],
  'nodes': ((d['nodes'] as Map?) ?? const {}).keys.join(' '),
};

/// Rows written to a file as they come (CSV, or a JSON array), never all held at once.
class _RowSink {
  _RowSink(this.sink, this.cols, this.json) {
    sink.write(json ? '[\n' : '${cols.join(',')}\r\n');
  }
  final IOSink sink;
  final List<String> cols;
  final bool json;
  int n = 0;

  void add(Map<String, dynamic> r) {
    if (json) {
      sink.write('${n > 0 ? ',\n' : ''} ${jsonEncode(r)}');
    } else {
      sink.write('${cols.map((c) => csvField(r[c])).join(',')}\r\n');
    }
    n++;
  }

  Future<void> close() async {
    if (json) sink.write('\n]\n');
    await sink.flush();
    await sink.close();
  }
}

Future<File> _file(String name) async => File('${(await appOwnDir()).path}/$name');

Future<String> _write(String name, List<int> bytes) async {
  final dir = await appOwnDir();
  final f = File('${dir.path}/$name');
  await f.writeAsBytes(bytes, flush: true);
  return f.path;
}

Future<String> _download(Dashboard d, String path, String name) async {
  final r = await http.get(d.uri(path), headers: d.authHeaders).timeout(const Duration(seconds: 60));
  if (r.statusCode != 200) throw HttpException('HTTP ${r.statusCode} on $path');
  return _write(name, r.bodyBytes);
}

/// Detections as CSV, JSON, KML or KMZ ([fmt] `csv` | `json` | `kml` | `kmz`); returns the
/// file's path. KML and KMZ: a folder a device, a placemark a detection where it was made
/// ([detWhere]; one with no known place is left out of them).
Future<String> exportDetections(Backend b, {String fmt = 'csv', ExportFilter filter = const ExportFilter(), bool Function(String node)? nodeOk, Model? model}) async {
  final name = 'ouispy-detections-${_stamp()}.$fmt';
  if (fmt == 'kml' || fmt == 'kmz') {
    final rows = await _allDetRows(b, filter, nodeOk);
    final kml = detectionsKml(rows, model ?? Model(), 'OUI-SPY detections');
    return _write(name, fmt == 'kmz' ? kmz(kml) : utf8.encode(kml));
  }
  if (b is Dashboard) {
    final q = filter.query;
    return _download(b, '/api/export/detections.$fmt${q.isEmpty ? '' : '?$q'}', name);
  }
  final s = MeshStore.I;
  await s.load();
  if (!s.onDb) {
    final rows = localDetRows(filter, nodeOk: nodeOk);
    return _write(name, utf8.encode(fmt == 'json' ? const JsonEncoder.withIndent(' ').convert(rows) : toCsv(detCols, rows)));
  }
  // every detection the phone kept, read from the database a few thousand at a time
  final f = await _file(name);
  final out = _RowSink(f.openWrite(), detCols, fmt == 'json');
  try {
    await s.eachDet((d) {
      final r = _detRow(d, filter, nodeOk);
      if (r != null) out.add(r);
    }, since: filter.since);
  } finally {
    await out.close();
  }
  return f.path;
}

/// Every detection that passes [filter] as export rows (the dashboard's, or every one the
/// phone kept), oldest first, with its name.
Future<List<Map<String, dynamic>>> _allDetRows(Backend b, ExportFilter filter, bool Function(String node)? nodeOk) async {
  if (b is Dashboard) {
    final q = filter.query;
    final r = await http.get(b.uri('/api/export/detections.json${q.isEmpty ? '' : '?$q'}'), headers: b.authHeaders).timeout(const Duration(seconds: 60));
    if (r.statusCode != 200) throw HttpException('HTTP ${r.statusCode} on detections.json');
    final j = jsonDecode(utf8.decode(r.bodyBytes));
    return [
      if (j is List)
        for (final x in j)
          if (x is Map) x.cast<String, dynamic>(),
    ];
  }
  final s = MeshStore.I;
  await s.load();
  if (!s.onDb) return [for (final d in s.dets) ?_withName(d, _detRow(d, filter, nodeOk))];
  final out = <Map<String, dynamic>>[];
  await s.eachDet((d) {
    final r = _withName(d, _detRow(d, filter, nodeOk));
    if (r != null) out.add(r);
  }, since: filter.since);
  return out;
}

Map<String, dynamic>? _withName(Map<String, dynamic> d, Map<String, dynamic>? r) {
  if (r == null) return null;
  final n = '${d['name'] ?? ''}';
  if (n.isNotEmpty) r['name'] = n;
  return r;
}

/// Where a detection was made, best first: a place it carries itself; the device's
/// triangulated fix nearest in time (within 2 min); the detecting node's place; or, for the
/// phone's own board, where the phone was then. Null when none is known. [how] says which.
({double lat, double lon, String how})? detWhere(Map<String, dynamic> d, Model m) {
  num? n(Object? v) => v is num ? v : num.tryParse('${v ?? ''}');
  final la = n(d['lat']), lo = n(d['lon']);
  if (la != null && lo != null && !(la == 0 && lo == 0)) return (lat: la.toDouble(), lon: lo.toDouble(), how: 'reported with it');
  final mac = '${d['mac'] ?? ''}'.toUpperCase();
  final ts = (n(d['ts']) ?? 0).toDouble();
  ({double ts, double lat, double lon, double err})? best;
  for (final f in TriTrails.I.of(mac)) {
    if ((f.ts - ts).abs() <= 120 && (best == null || (f.ts - ts).abs() < (best.ts - ts).abs())) best = f;
  }
  if (best != null) return (lat: best.lat, lon: best.lon, how: 'triangulated, about ${best.err.round()} m');
  final node = '${d['node'] ?? ''}'.toUpperCase();
  final fn = m.nodes[node];
  if (fn != null && fn.hasPos && !(fn.lat == 0 && fn.lon == 0)) return (lat: fn.lat!, lon: fn.lon!, how: 'at node ${fn.label}');
  final w = Wardrive.I;
  if (node.isEmpty || node == 'HOME' || node == 'LOCAL' || node == w.selfNode.toUpperCase()) {
    final f = w.whereAt(ts);
    if (f != null) return (lat: f.lat, lon: f.lon, how: 'where the phone was');
  }
  return null;
}

/// Detections as KML: a folder a device, a placemark a detection where it was made (its
/// time on it, so Google Earth's time slider plays them), its record in the description;
/// a device's triangulated path as a line.
String detectionsKml(List<Map<String, dynamic>> rows, Model m, String title) {
  final b = StringBuffer(kmlHead(title))
    ..write(kmlDotStyle('wifi', 0xFF5CC8FF))
    ..write(kmlDotStyle('ble', 0xFF2F7DFF))
    ..write(kmlDotStyle('other', 0xFFFF9447))
    ..write(kmlLineStyle('tri', 0xFFFF3DA8, width: 2));
  final byMac = <String, List<Map<String, dynamic>>>{};
  for (final r in rows) {
    byMac.putIfAbsent('${r['mac'] ?? ''}'.toUpperCase(), () => []).add(r);
  }
  for (final e in byMac.entries) {
    final placed = [
      for (final r in e.value)
        if (detWhere(r, m) case final w?) (r, w),
    ];
    final trail = TriTrails.I.of(e.key);
    if (placed.isEmpty && trail.length < 2) continue;
    String last(String k) => e.value.reversed.map((r) => '${r[k] ?? ''}').firstWhere((v) => v.isNotEmpty, orElse: () => '');
    final al = m.aliasOf(e.key).isNotEmpty ? m.aliasOf(e.key) : (last('mac_alias').isNotEmpty ? last('mac_alias') : last('alias'));
    final label = al.isNotEmpty ? al : (last('name').isNotEmpty ? last('name') : (last('descr').isNotEmpty ? '${last('descr')} ${e.key}' : e.key));
    b.write('<Folder><name>${kmlEsc(label)}</name><description>${kmlEsc(e.key)}</description>\n');
    for (final (r, w) in placed) {
      final ts = ((r['ts'] as num?) ?? num.tryParse('${r['ts']}') ?? 0).toDouble();
      final dom = '${r['dom'] ?? ''}';
      final node = '${r['node'] ?? ''}';
      final desc = kmlTable([
        ('Time', ts > 0 ? kmlTime(ts) : '${r['time'] ?? ''}'),
        ('MAC', e.key),
        ('Name', al.isNotEmpty ? al : '${r['name'] ?? ''}'),
        ('Type', r['type']),
        ('Match', r['match']),
        ('What', r['descr']),
        ('Node', node.isEmpty ? '' : m.nodeName(node)),
        ('Signal', r['rssi'] == null ? '' : '${r['rssi']} dBm'),
        ('Radio', dom == 'wifi' ? 'Wi-Fi' : (dom == 'ble' ? 'Bluetooth LE' : dom)),
        ('Source', r['source']),
        ('New', r['is_new'] == 1 || r['is_new'] == true ? 'yes' : ''),
        ('Placed', w.how),
      ]);
      b.write(
        '<Placemark><name>${kmlEsc('${r['type'] ?? ''} ${ts > 0 ? kmlTime(ts) : ''}'.trim())}</name>'
        '${ts > 0 ? '<TimeStamp><when>${kmlTime(ts)}</when></TimeStamp>' : ''}'
        '<styleUrl>#${dom == 'wifi' ? 'wifi' : (dom == 'ble' ? 'ble' : 'other')}</styleUrl><description>$desc</description>'
        '<Point><coordinates>${kmlCoord(w.lat, w.lon)}</coordinates></Point></Placemark>\n',
      );
    }
    if (trail.length >= 2) {
      b.write('<Placemark><name>Triangulated path</name><styleUrl>#tri</styleUrl><LineString><tessellate>1</tessellate><coordinates>');
      for (final f in trail) {
        b.write('${kmlCoord(f.lat, f.lon)} ');
      }
      b.write('</coordinates></LineString></Placemark>\n');
    }
    b.write('</Folder>\n');
  }
  b.write(kmlFoot);
  return b.toString();
}

/// The columns of one device's detections export: the detections' own, its name, and where
/// each was made ([detWhere]).
const deviceDetCols = [...detCols, 'name', 'lat', 'lon', 'where'];

/// One device's every detection (the dashboard's, or every one the phone kept), oldest
/// first, as export rows with where each was made.
Future<List<Map<String, dynamic>>> deviceDetRows(Backend b, Model m, String mac) async {
  final want = mac.toUpperCase();
  final rows = [
    for (final r in await _allDetRows(b, ExportFilter(q: want), null))
      if ('${r['mac'] ?? ''}'.toUpperCase() == want) r,
  ];
  for (final r in rows) {
    final w = detWhere(r, m);
    if (w == null) continue;
    r['lat'] = double.parse(w.lat.toStringAsFixed(7));
    r['lon'] = double.parse(w.lon.toStringAsFixed(7));
    r['where'] = w.how;
  }
  rows.sort((a, c) => ((a['ts'] as num?) ?? 0).compareTo((c['ts'] as num?) ?? 0));
  return rows;
}

/// One device's detections as [fmt] (`csv` | `json` | `kml` | `kmz`) in the exports folder
/// the share sheet takes files from; null when it has none.
Future<File?> exportDeviceDetections(Backend b, Model m, String mac, String fmt, {String title = ''}) async {
  final rows = await deviceDetRows(b, m, mac);
  if (rows.isEmpty) return null;
  final name = title.isNotEmpty ? title : mac;
  final List<int> bytes = switch (fmt) {
    'json' => utf8.encode(const JsonEncoder.withIndent(' ').convert({
      'format': 'oui-spy-detections',
      'version': 1,
      'exported': kmlTime(clockNow()),
      'device': {'mac': mac.toUpperCase(), 'name': name, if (m.aliasOf(mac).isNotEmpty) 'alias': m.aliasOf(mac)},
      'detections': rows,
      'triangulated': [for (final f in TriTrails.I.of(mac)) {'ts': f.ts, 'lat': f.lat, 'lon': f.lon, 'err_m': f.err}],
    })),
    'kml' => utf8.encode(detectionsKml(rows, m, 'OUI-SPY: $name')),
    'kmz' => kmz(detectionsKml(rows, m, 'OUI-SPY: $name')),
    _ => utf8.encode(toCsv(deviceDetCols, rows)),
  };
  final dir = Directory('${(await getTemporaryDirectory()).path}/exports');
  await dir.create(recursive: true);
  final f = File('${dir.path}/OUI-SPY_detections_${name.replaceAll(RegExp(r'[^A-Za-z0-9._-]+'), '_')}.$fmt');
  await f.writeAsBytes(bytes, flush: true);
  return f;
}

/// The sightings CSV: the dashboard's node events; with a board, one row per device caught.
Future<String> exportSightings(Backend b) async {
  if (b is Dashboard) return _download(b, '/api/export/sightings.csv', 'ouispy-sightings-${_stamp()}.csv');
  final s = MeshStore.I;
  await s.load();
  if (!s.onDb) return _write('ouispy-devices-${_stamp()}.csv', utf8.encode(toCsv(deviceCols, localDeviceRows())));
  // every device the phone kept, oldest first, from the database a few thousand at a time
  final f = await _file('ouispy-devices-${_stamp()}.csv');
  final out = _RowSink(f.openWrite(), deviceCols, false);
  try {
    await s.eachDevice((mac, d) => out.add(_deviceRow(mac, d)));
  } finally {
    await out.close();
  }
  return f.path;
}

/// Clears detections: all of them, one node's, or one device's (the dashboard's
/// POST /api/detections/clear). Returns how many went, or null when it failed.
Future<int?> clearDetections(Backend b, Model m, {String? node, String? mac}) async {
  mac = mac?.toUpperCase();
  if (b is Dashboard) {
    final r = await b.post('/api/detections/clear', {'node': ?node, 'mac': ?mac});
    if (r == null) return null;
    m.ingestCleared({'node': node ?? '', 'mac': mac ?? ''}); // the socket echo does it too
    return (r['n'] as num?)?.toInt() ?? 0;
  }
  // the board link's own store (the phone's, MeshStore.I, unless a test gave it another)
  final s = b is LocalMesh ? b.store : MeshStore.I;
  await s.load();
  final n = await s.clearDetsEverywhere(node: node, mac: mac);
  await s.flush();
  if (b is LocalMesh && node == null) b.tri.clear(mac); // or the fixer puts them back on the map
  m.ingestCleared({'node': node ?? '', 'mac': mac ?? ''});
  return n;
}

/// A detection deleted from a long press on its row (det_menu.dart): every detection of [mac]
/// ([clearDetections]), and with [drone] the drone itself: its log, its flights and its other
/// radios' detections, so it leaves the Drones tab and the map too. Its name, notes, group and
/// kit stay; it is listed again when it is heard again. Returns how many detections went, or
/// null when the dashboard did not answer.
Future<int?> deleteDetection(Backend b, Model m, String mac, {bool drone = false}) async {
  final k = mac.toUpperCase();
  final macs = {k};
  if (drone) {
    final d = m.droneOf(k);
    macs.addAll([?d?.mac, for (final (lm, _) in d?.links ?? const <(String, String)>[]) lm]);
    if (b is LocalMesh) macs.addAll(b.forgetDrone(k));
    m.forgetDrone(macs);
  }
  var n = 0;
  for (final x in macs) {
    final r = await clearDetections(b, m, mac: x);
    if (r == null) return null;
    n += r;
  }
  return n;
}
