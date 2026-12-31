// The app's own data over MCP: the MCP tab's model reads it through these tools (devices,
// alerts, probes, names, drones, wardrive, sensors, mesh, places), each within the grants a
// person gave (mcp_grants.dart). Positions are in them only while LOCATION is granted;
// everything they return also goes through hidePositions on the way out. The Recon's own
// tools are held to the same grants here (reconRefusal), whatever its firmware enforces.
import 'dart:convert';
import 'dart:math' as math;

import 'package:intl/intl.dart';

import 'blue_modes.dart';
import 'lookup.dart';
import 'mcp.dart';
import 'mcp_grants.dart';
import 'model.dart';
import 'probe_ranks.dart';
import 'probes.dart';
import 'updater.dart' show appVersion;
import 'wardrive.dart';
import 'watch.dart';

/// Where the app's data is, for the tools (the app's singletons, or a test's own).
class McpData {
  McpData(this.m, {required this.access, Wardrive? wardrive, Probes? probes, Board? board, this.rename, this.mute, this.me})
    : wardrive = wardrive ?? Wardrive.I,
      probes = probes ?? Probes.I,
      board = board ?? Board.I;
  final Model m;
  final McpAccess access;
  final Wardrive wardrive;
  final Probes probes;
  final Board board;

  /// Names a device (here and on a Recon), and mutes or unmutes it: the app's actions.
  final Future<void> Function(String mac, String name)? rename;
  final Future<void> Function(String mac, bool muted)? mute;

  /// Where this phone (or its Recon) is now, when known.
  final (double, double)? Function()? me;

  double get now => m.now;
  bool get loc => access.loc;
}

/// One of the app's tools: what it is, what it needs granted, and what it does.
class AppTool {
  const AppTool(this.name, this.description, this.schema, this.needs, this.run, {this.anyOf = const {}});
  final String name, description;
  final Map<String, dynamic> schema;

  /// Every one of these granted ...
  final Set<String> needs;

  /// ... and at least one of these (when any are listed).
  final Set<String> anyOf;
  final Future<Object?> Function(McpData d, Map<String, dynamic> args) run;

  bool allowed(McpAccess a) => a.all(needs) && (anyOf.isEmpty || anyOf.any(a.granted));
  McpTool get mcp => McpTool(name, description: description, inputSchema: schema);
}

/// The app's tools a person's grants allow now.
List<AppTool> appToolsFor(McpAccess a) => [for (final t in appTools) if (t.allowed(a)) t];

/// Runs [name] within the grants; its answer as text (JSON), positions taken out unless
/// LOCATION is granted. A refusal or a failure is an error.
Future<({String text, bool error})> runAppTool(McpData d, String name, Map<String, dynamic> args) async {
  final t = appTools.where((x) => x.name == name).firstOrNull;
  if (t == null) return (text: 'No app tool named "$name".', error: true);
  if (!t.allowed(d.access)) return (text: 'Not allowed: ${_needsText(t, d.access)}', error: true);
  try {
    var s = jsonEncode(await t.run(d, args));
    if (s.length > _cap) s = '${s.substring(0, _cap)}... (cut at $_cap characters: ask for fewer, or narrow it)';
    return (text: d.loc ? s : hidePositions(s), error: false);
  } catch (e) {
    return (text: 'The app could not answer that: $e', error: true);
  }
}

const _cap = 14000;

String _needsText(AppTool t, McpAccess a) {
  if (!a.on) return 'MCP is off';
  final miss = [for (final k in t.needs) if (!a.granted(k)) grantOf(k).label];
  if (miss.isEmpty && t.anyOf.isNotEmpty) miss.add(t.anyOf.map((k) => grantOf(k).label).join(' or '));
  return '${miss.join(', ')} not granted (Settings > MCP)';
}

// ------------------------------------------------------------------ helpers

final _fmt = DateFormat('yyyy-MM-dd HH:mm:ss');
String _when(double ts) => ts <= 0 ? '' : _fmt.format(DateTime.fromMillisecondsSinceEpoch((ts * 1000).round()));
double _ago(McpData d, double ts) => ts <= 0 ? -1 : ((d.now - ts) / 60 * 10).round() / 10;
int _int(Object? v, int def, {int lo = 1, int hi = 1000}) => ((v is num ? v.toInt() : int.tryParse('${v ?? ''}')) ?? def).clamp(lo, hi);
String _str(Object? v) => v == null ? '' : '$v'.trim();
double _r6(double v) => (v * 1e6).round() / 1e6;

/// Metres as miles, to the hundredth.
double _miles(double m) => (m / wdMetresPerMile * 100).round() / 100;

/// Metres between two positions (haversine).
double metresBetween(double lat1, double lon1, double lat2, double lon2) {
  const r = 6371000.0;
  final p1 = lat1 * math.pi / 180, p2 = lat2 * math.pi / 180;
  final dp = p2 - p1, dl = (lon2 - lon1) * math.pi / 180;
  final h = math.sin(dp / 2) * math.sin(dp / 2) + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) * math.sin(dl / 2);
  return 2 * r * math.asin(math.min(1, math.sqrt(h)));
}

Map<String, dynamic> _schema(Map<String, dynamic> props) => {'type': 'object', 'properties': props};
const _limit = {'type': 'integer', 'minimum': 1, 'maximum': 100, 'description': 'How many at most (default 30)'};
const _since = {'type': 'integer', 'minimum': 1, 'description': 'Only what was heard in the last this many minutes (default 1440, a day)'};
const _query = {'type': 'string', 'description': 'Only what has this in its MAC, name, maker or description'};

// ------------------------------------------------------------------ the tools

final appTools = <AppTool>[
  AppTool(
    'app_health',
    "The phone app and its links now: the app's version, each connection (the home dashboard, a board on USB, one over Bluetooth) "
        "and whether it is up, and the board on the phone (what it is, its firmware, mode, node id and its own mesh setting). "
        'Always readable while MCP is on.',
    _schema({}),
    const {},
    (d, _) async => _health(d),
  ),
  AppTool(
    'app_devices',
    'Devices the app has seen (its detections): name or alias, maker (from the MAC), type and radio, what the detector matched, '
        'first and last heard, how often, the best signal and which nodes heard it. Newest first unless sorted otherwise.',
    _schema({
      'query': _query,
      'since_minutes': _since,
      'limit': _limit,
      'sort': {
        'type': 'string',
        'enum': ['recent', 'signal', 'seen'],
        'description': 'recent (default), signal (strongest first) or seen (most often first)',
      },
    }),
    const {'devices'},
    (d, a) async => _devices(d, a),
  ),
  AppTool(
    'app_alerts',
    'The alerts: devices new to the app or matching the watch list, newest first, with what matched and which node heard them.',
    _schema({'limit': _limit}),
    const {'devices'},
    (d, a) async => _alerts(d, a),
  ),
  AppTool(
    'app_probes',
    'Wi-Fi probe requests: the networks devices ask for by name (the most-asked first, with how many devices asked) and the '
        'devices asking for the most networks (randomised addresses flagged).',
    _schema({'query': _query, 'limit': _limit}),
    const {'devices'},
    (d, a) async => _probes(d, a),
  ),
  AppTool(
    'app_names',
    "The person's names for devices (aliases), the watch list (the makers, prefixes and names that raise an alert) and the "
        'muted devices.',
    _schema({}),
    const {'devices'},
    (d, _) async => _names(d),
  ),
  AppTool(
    'app_drones',
    'Remote ID drones: serial, maker and model (from the FAA registry when looked up), type, status, the person\'s tag, first '
        'and last heard, reports, altitude, height, speed and heading, signal, and how far the pilot was. Newest first.',
    _schema({'since_minutes': _since, 'limit': _limit}),
    const {'drones'},
    (d, a) async => _drones(d, a),
  ),
  AppTool(
    'app_wardrive',
    'The wardriver: how many Wi-Fi, BLE and 802.15.4 devices it has (open networks, hidden ones), its sessions with the miles '
        "each drove, the miles of all this phone's wardrives together, and devices (name, maker, security, channel, signal, first "
        'and last seen).',
    _schema({
      'query': _query,
      'kind': {
        'type': 'string',
        'enum': ['wifi', 'ble', 'zigbee'],
      },
      'limit': _limit,
    }),
    const {'wardrive'},
    (d, a) async => _wardrive(d, a),
  ),
  AppTool(
    'app_sensors',
    "What is on the Recon's Grove port (M5Stack and Seeed units) and its latest readings.",
    _schema({}),
    const {'sensors'},
    (d, _) async => _sensors(d),
  ),
  AppTool(
    'app_mesh',
    'The mesh nodes: id and name, role (home or remote), kind, online, last heard, signal, firmware, filters, peers, channel and '
        'uptime; and the home.',
    _schema({}),
    const {'mesh'},
    (d, _) async => _mesh(d),
  ),
  AppTool(
    'app_near',
    'What was near a place: devices (with a position), wardrive sightings and drones and their pilots within a radius of home, '
        'this phone, a mesh node or a position, nearest first. Needs LOCATION.',
    _schema({
      'place': {'type': 'string', 'description': 'home, me (this phone or its Recon), a mesh node id, or "lat,lon"'},
      'radius_m': {'type': 'integer', 'minimum': 10, 'maximum': 20000, 'description': 'Metres (default 250)'},
      'since_minutes': _since,
      'limit': _limit,
    }),
    const {'loc'},
    (d, a) async => _near(d, a),
    anyOf: const {'devices', 'wardrive', 'drones'},
  ),
  AppTool(
    'app_device_action',
    "The app's own actions on a device: give it a name (alias, also on a Recon on the phone), or mute or unmute its alerts.",
    {
      'type': 'object',
      'properties': {
        'mac': {'type': 'string', 'description': 'The device, AA:BB:CC:DD:EE:FF'},
        'action': {
          'type': 'string',
          'enum': ['alias', 'mute', 'unmute'],
        },
        'name': {'type': 'string', 'description': 'The name, for alias ("" clears it)'},
      },
      'required': ['mac', 'action'],
    },
    const {'control', 'devices'},
    (d, a) async => _action(d, a),
  ),
];

Map<String, dynamic> _health(McpData d) {
  final b = d.board;
  final self = d.m.nodes[b.nodeId];
  return {
    'app': appVersion,
    'connections': [
      for (final c in d.m.conns.values)
        {'via': c.key, 'name': c.title, 'state': c.link.name, 'live': c.live, if (c.lastError.isNotEmpty && !c.up) 'note': c.lastError},
    ],
    'board': b.attached
        ? {
            'what': b.summary,
            if (b.firmware.isNotEmpty) 'firmware': b.firmware,
            if (b.chip.isNotEmpty) 'chip': b.chip,
            if (b.modeId.isNotEmpty) 'mode': b.modeLabel,
            if (b.nodeId.isNotEmpty) 'node': b.nodeId,
            if (b.meshOn != null) 'mesh': {'on': b.meshOn, 'role': b.meshRole, 'channel': ?b.meshCh, if (b.meshState.isNotEmpty) 'state': b.meshState},
            if (self?.up != null) 'uptime_s': self!.up,
          }
        : null,
    'battery': 'the Recon reports its own: its recon_status tool',
  };
}

String _vendor(String mac) => Lookup.I.vendor(mac) ?? '';

Map<String, dynamic> _devices(McpData d, Map<String, dynamic> a) {
  final q = _str(a['query']).toLowerCase();
  final since = d.now - _int(a['since_minutes'], 1440, hi: 1 << 20) * 60;
  final limit = _int(a['limit'], 30, hi: 100);
  final all = d.m.targets.values.where((t) => t.last >= since).toList();
  final rows = [
    for (final t in all)
      if (q.isEmpty || '${t.mac} ${d.m.labelOf(t.mac, t.descr)} ${t.name} ${t.descr} ${t.type} ${_vendor(t.mac)}'.toLowerCase().contains(q)) t,
  ];
  switch (_str(a['sort'])) {
    case 'signal':
      rows.sort((x, y) => (y.best ?? -999).compareTo(x.best ?? -999));
    case 'seen':
      rows.sort((x, y) => y.hits.compareTo(x.hits));
    default:
      rows.sort((x, y) => y.last.compareTo(x.last));
  }
  return {
    'heard_in_window': all.length,
    'shown': math.min(limit, rows.length),
    'devices': [
      for (final t in rows.take(limit))
        {
          'mac': t.mac,
          'name': d.m.labelOf(t.mac, t.name),
          if (d.m.aliasOf(t.mac).isNotEmpty) 'alias': d.m.aliasOf(t.mac),
          if (_vendor(t.mac).isNotEmpty) 'maker': _vendor(t.mac),
          if (t.type.isNotEmpty) 'type': t.type,
          if (t.dom.isNotEmpty) 'radio': t.dom,
          if (t.descr.isNotEmpty) 'matched': t.descr,
          'first': _when(t.first),
          'last': _when(t.last),
          'ago_min': _ago(d, t.last),
          'hits': t.hits,
          'best_rssi': ?t.best,
          if (t.seen.isNotEmpty) 'heard_by': [for (final s in t.seen) d.m.nodeName(s.node)],
          if (d.m.muted.contains(t.mac)) 'muted': true,
          if (d.loc && t.triOk) 'position': {'lat': _r6(t.triLat), 'lon': _r6(t.triLon), 'within_m': t.triErr.round()},
        },
    ],
  };
}

Map<String, dynamic> _alerts(McpData d, Map<String, dynamic> a) {
  final limit = _int(a['limit'], 30, hi: 100);
  return {
    'alerts': d.m.alerts.length,
    'unacknowledged': d.m.alertsUnacked,
    'newest': [
      for (final x in d.m.alerts.take(limit))
        {
          'mac': x.det.mac,
          'name': d.m.labelOf(x.det.mac, x.det.descr),
          if (_vendor(x.det.mac).isNotEmpty) 'maker': _vendor(x.det.mac),
          'why': x.why,
          if (x.det.type.isNotEmpty) 'type': x.det.type,
          if (x.det.descr.isNotEmpty) 'matched': x.det.descr,
          'rssi': ?x.det.rssi,
          'node': d.m.nodeName(x.det.node),
          'when': _when(x.det.ts),
          'ago_min': _ago(d, x.det.ts),
        },
    ],
  };
}

Map<String, dynamic> _probes(McpData d, Map<String, dynamic> a) {
  final q = _str(a['query']).toLowerCase();
  final limit = _int(a['limit'], 30, hi: 100);
  final nets = rankNetworks(d.probes.devices.values, q);
  final devs = rankDevices(d.probes.devices.values, q);
  return {
    'networks_asked_for': nets.total,
    'devices_asking': devs.total,
    'networks': [
      for (final n in nets.list.take(limit)) {'ssid': n.ssid, 'devices': n.devices, 'times': n.times, 'last': _when(n.last)},
    ],
    'devices': [
      for (final p in devs.list.take(limit))
        {
          'mac': p.mac,
          if (p.random) 'randomised': true,
          if (!p.random && _vendor(p.mac).isNotEmpty) 'maker': _vendor(p.mac),
          'networks': p.ssids.length,
          'probes': p.count,
          'asks_for': (p.ssids.keys.toList()..sort()).take(12).toList(),
          'last': _when(p.last),
        },
    ],
  };
}

Map<String, dynamic> _names(McpData d) => {
  'aliases': {
    for (final e in d.m.aliases.entries)
      if ('${e.value['alias'] ?? ''}'.isNotEmpty) e.key: '${e.value['alias']}',
  },
  'watch_list': [
    for (final r in Watch.I.rules) {'kind': r.t, 'match': r.id, 'what': r.d, if (r.group.isNotEmpty) 'group': r.group},
  ],
  'muted': d.m.muted.toList()..sort(),
};

Map<String, dynamic> _drones(McpData d, Map<String, dynamic> a) {
  final since = d.now - _int(a['since_minutes'], 1440, hi: 1 << 20) * 60;
  final limit = _int(a['limit'], 30, hi: 100);
  final list = d.m.drones.values.where((x) => x.last >= since).toList()..sort((x, y) => y.last.compareTo(x.last));
  return {
    'drones_in_window': list.length,
    'drones': [
      for (final x in list.take(limit))
        {
          'mac': x.mac,
          if (x.serial.isNotEmpty) 'serial': x.serial,
          if (x.alias.isNotEmpty) 'alias': x.alias,
          if (x.maker.isNotEmpty) 'maker_model': x.maker,
          if (x.ua.isNotEmpty) 'type': x.ua,
          if (x.status.isNotEmpty) 'status': x.status,
          'tag': x.tag,
          if (x.op.isNotEmpty) 'operator_id': x.op,
          'first': _when(x.first),
          'last': _when(x.last),
          'ago_min': _ago(d, x.last),
          'reports': x.reports,
          'altitude_m': ?x.alt,
          'height_m': ?x.hagl,
          'speed_mps': ?x.spd,
          'heading': ?x.hdg,
          'rssi': ?x.rssi,
          'pilot_distance_m': ?x.pilotDist,
          if (x.closest.isNotEmpty) 'closest_node': d.m.nodeName(x.closest),
          if (d.loc && x.hasPos) 'position': {'lat': _r6(x.lat!), 'lon': _r6(x.lon!)},
          if (d.loc && x.hasPilot) 'pilot_position': {'lat': _r6(x.plat!), 'lon': _r6(x.plon!)},
        },
    ],
  };
}

Map<String, dynamic> _wardrive(McpData d, Map<String, dynamic> a) {
  final w = d.wardrive;
  final q = _str(a['query']).toLowerCase();
  final kind = _str(a['kind']);
  final limit = _int(a['limit'], 30, hi: 100);
  final all = w.devices.values;
  int count(bool Function(WdDevice) f) => all.where(f).length;
  final rows = [
    for (final x in all)
      if ((kind.isEmpty || x.kind == kind) && (q.isEmpty || '${x.mac} ${x.label} ${x.maker}'.toLowerCase().contains(q))) x,
  ]..sort((x, y) => y.last.compareTo(x.last));
  return {
    'devices': all.length,
    'wifi': count((x) => x.isWifi),
    'ble': count((x) => x.kind == 'ble'),
    'zigbee': count((x) => x.kind == 'zigbee'),
    'open_wifi': count((x) => x.open),
    'hidden_wifi': count((x) => x.isWifi && x.hidden),
    'sessions': [
      for (final s in w.sessionList.take(5))
        {
          'id': s.id,
          'start': _when(s.start),
          if (s.end != null) 'end': _when(s.end!),
          'devices': s.devices.length,
          if (s.note.isNotEmpty) 'note': s.note,
          if (s.metres != null) 'miles': _miles(s.metres!),
        },
    ],
    // every one of this phone's wardrives (a dashboard's left out: wd_miles.dart)
    if (w.miles.allM case final m?) 'miles_all': _miles(m),
    'shown': math.min(limit, rows.length),
    'list': [
      for (final x in rows.take(limit))
        {
          'mac': x.mac,
          'name': x.label,
          'kind': x.kind,
          if (x.band.isNotEmpty) 'band': x.band,
          if (x.sec.isNotEmpty) 'security': x.sec,
          'channel': ?x.ch,
          if (x.maker.isNotEmpty) 'maker': x.maker,
          'rssi': ?x.rssi,
          'first': _when(x.first),
          'last': _when(x.last),
          'seen': x.seen,
          if (d.loc && x.placed) 'position': {'lat': _r6(x.lat!), 'lon': _r6(x.lon!)},
        },
    ],
  };
}

Map<String, dynamic> _sensors(McpData d) {
  final p = d.board.ctl.sensors;
  return {
    'reporting': p.heard,
    'port': p.port,
    if (p.unit.isNotEmpty) 'unit': p.unit,
    if (p.list.isNotEmpty) 'chips_found': p.list,
    'readings': [
      for (final c in p.chips.values) {'chip': c.chip, 'address': c.addr, 'values': c.vals, 'age_s': timeNow().difference(c.at).inSeconds},
    ],
  };
}

Map<String, dynamic> _mesh(McpData d) {
  final nodes = d.m.nodes.values.toList()..sort((x, y) => x.isHome != y.isHome ? (x.isHome ? -1 : 1) : x.label.compareTo(y.label));
  return {
    'online': d.m.nodesOnline,
    'nodes': [
      for (final n in nodes)
        {
          'id': n.id,
          if (n.alias.isNotEmpty) 'name': n.alias,
          'role': n.role,
          'kind': n.kind,
          'online': n.online,
          'last_heard_s': n.age.round(),
          'rssi': ?n.rssi,
          if (n.fw.isNotEmpty) 'firmware': n.fw,
          'filters': ?n.filters,
          'peers': ?n.peers,
          'channel': ?n.ch,
          'uptime_s': ?n.up,
          if (d.loc && n.hasPos) 'position': {'lat': _r6(n.lat!), 'lon': _r6(n.lon!)},
        },
    ],
  };
}

/// A place by name: home, me, a node id, or "lat,lon".
(double, double)? _place(McpData d, String p) {
  final s = p.trim();
  if (s.isEmpty || s.toLowerCase() == 'home') {
    final h = d.m.nodes.values.where((n) => n.isHome && n.hasPos).firstOrNull;
    if (h != null) return (h.lat!, h.lon!);
    final lat = d.m.home['lat'], lon = d.m.home['lon'];
    return lat is num && lon is num ? (lat.toDouble(), lon.toDouble()) : null;
  }
  if (s.toLowerCase() == 'me') return d.me?.call();
  final n = d.m.nodes[s.toUpperCase()];
  if (n != null && n.hasPos) return (n.lat!, n.lon!);
  final m = RegExp(r'^(-?\d+(?:\.\d+)?)\s*,\s*(-?\d+(?:\.\d+)?)$').firstMatch(s);
  return m == null ? null : (double.parse(m[1]!), double.parse(m[2]!));
}

Map<String, dynamic> _near(McpData d, Map<String, dynamic> a) {
  final place = _str(a['place']);
  final at = _place(d, place);
  if (at == null) return {'error': 'no position known for "${place.isEmpty ? 'home' : place}"'};
  final r = _int(a['radius_m'], 250, lo: 10, hi: 20000).toDouble();
  final since = d.now - _int(a['since_minutes'], 1440, hi: 1 << 20) * 60;
  final limit = _int(a['limit'], 30, hi: 100);
  final hits = <Map<String, dynamic>>[];
  void add(String kind, String id, String name, double lat, double lon, double last, [Map<String, dynamic> more = const {}]) {
    final m = metresBetween(at.$1, at.$2, lat, lon);
    if (m <= r && last >= since) {
      hits.add({'what': kind, 'id': id, 'name': name, 'distance_m': m.round(), 'last': _when(last), 'position': {'lat': _r6(lat), 'lon': _r6(lon)}, ...more});
    }
  }

  final ac = d.access;
  if (ac.granted('devices')) {
    for (final t in d.m.targets.values) {
      if (t.triOk) add('device', t.mac, d.m.labelOf(t.mac, t.name), t.triLat, t.triLon, t.last, {if (_vendor(t.mac).isNotEmpty) 'maker': _vendor(t.mac)});
    }
  }
  if (ac.granted('wardrive')) {
    for (final x in d.wardrive.devices.values) {
      if (x.placed) add('wardrive ${x.kind}', x.mac, x.label, x.lat!, x.lon!, x.last);
    }
  }
  if (ac.granted('drones')) {
    for (final x in d.m.drones.values) {
      if (x.hasPos) add('drone', x.serial.isNotEmpty ? x.serial : x.mac, x.label, x.lat!, x.lon!, x.last);
      if (x.hasPilot) add('drone pilot', x.serial.isNotEmpty ? x.serial : x.mac, '${x.label} pilot', x.plat!, x.plon!, x.last);
    }
  }
  hits.sort((x, y) => (x['distance_m'] as int).compareTo(y['distance_m'] as int));
  return {
    'place': {'name': place.isEmpty ? 'home' : place, 'lat': _r6(at.$1), 'lon': _r6(at.$2)},
    'radius_m': r.round(),
    'found': hits.length,
    'nearest': hits.take(limit).toList(),
  };
}

Future<Map<String, dynamic>> _action(McpData d, Map<String, dynamic> a) async {
  final mac = _str(a['mac']).toUpperCase();
  if (!RegExp(r'^[0-9A-F]{2}(:[0-9A-F]{2}){5}$').hasMatch(mac)) return {'error': 'mac must be AA:BB:CC:DD:EE:FF'};
  switch (_str(a['action'])) {
    case 'alias':
      final name = _str(a['name']);
      if (d.rename == null) return {'error': 'naming is not available here'};
      await d.rename!(mac, name);
      return {'ok': true, 'mac': mac, 'alias': name};
    case 'mute' || 'unmute':
      final muted = _str(a['action']) == 'mute';
      if (d.mute == null) return {'error': 'muting is not available here'};
      await d.mute!(mac, muted);
      return {'ok': true, 'mac': mac, 'muted': muted};
  }
  return {'error': 'action is alias, mute or unmute'};
}

// ------------------------------------------------------------------ the Recon's tools

/// Why the Recon's [tool] may not run with these grants (null: it may). The Recon's own
/// firmware holds them too; this keeps older firmware to the same.
String? reconRefusal(McpAccess a, String tool, Map<String, dynamic> args) {
  if (!a.on) return 'MCP is off';
  Set<String> needs;
  switch (tool) {
    case 'recon_status':
      needs = const {}; // device health
    case 'grove_sensors':
      needs = const {'sensors'};
    case 'wardrive':
      final act = _str(args['action']);
      needs = (act == 'on' || act == 'off' || _str(args['channels']).isNotEmpty) ? const {'wardrive', 'control'} : const {'wardrive'};
    case 'open_app' || 'set_theme' || 'identify':
      needs = const {'control'};
    case 'recon_command':
      needs = reconCommandNeeds(_str(args['command']));
    default:
      needs = const {'control'}; // a tool this app does not know: it may change things
  }
  final miss = [for (final k in needs) if (!a.granted(k)) grantOf(k).label];
  return miss.isEmpty ? null : '${miss.join(', ')} not granted (Settings > MCP on the phone, or SETTINGS > MCP on the Recon)';
}

/// What a console command needs granted: reading the Recon's own health needs nothing, its data
/// the data's grant, and changing anything CONTROL (other nodes: MESH; irreversible, and putting
/// the C5 on the air with SIGGEN's START: IRREVERSIBLE).
Set<String> reconCommandNeeds(String line) {
  final w = line.trim().toLowerCase().split(RegExp(r'\s+'));
  final v = w.first;
  final bare = w.length == 1;
  final rest = w.skip(1).join(' ');
  const health = {'status', 'mode', 'bat', 'c5', 'version', 'help', 'mcp'};
  // (blepin, read or set: whoever has the pairing PIN can pair a phone)
  const irreversible = {'wipe', 'rwipe', 'capdel', 'logdel', 'meshkey', 'provisiondone', 'blepin'};
  const otherNodes = {'rstatus', 'ralias', 'raudio', 'rident', 'rlocate', 'rpreset', 'rreboot', 'rwd', 'meshpush', 'mfadd', 'mfdel', 'nodealias'};
  const screens = {'uiopen', 'uitap', 'uiswipe', 'uihold', 'uipinch', 'map', 'mapopen', 'maplayer', 'mapopt', 'mapsd', 'maphome'};
  if (irreversible.contains(v) || v.startsWith('fw') || (v == 'ble' && (rest.startsWith('forget') || rest == '0'))) return const {'danger'};
  // skey, the fleet key by sound: its state read; stopping it; giving, taking, sending or accepting one
  // hands the fleet key on (or replaces it), as meshkey does (mcp_grants.c)
  if (v == 'skey') return bare || rest == 'stats' ? const {'mesh'} : (rest == 'stop' || rest == 'decline' ? const {'mesh', 'control'} : const {'danger'});
  // sdfmt: the card in the Recon's slot, its size and what is on it; sdfmt yes formats it
  if (v == 'sdfmt') return bare ? const {} : const {'danger'};
  // SIGGEN's START puts the C5 on the air: a person's to allow, as the Recon holds it (rb_mcp.cpp);
  // its state is only read, its settings and its STOP change things
  if (v == 'siggen') return bare ? const {} : (rest.startsWith('start') ? const {'control', 'danger'} : const {'control'});
  // net, FREEDRIVER: its state, its networks and its last checks read; net on has the C5 join the open
  // networks around, and net one that one ('on' begins both): a person's to press, as SIGGEN's START is; the
  // rest are its settings and a check asked for again
  if (v == 'net') {
    if (bare || rest == 'list' || rest == 'log') return const {'wardrive'};
    return rest.startsWith('on') ? const {'wardrive', 'control', 'danger'} : const {'wardrive', 'control'};
  }
  if (health.contains(v) || ((v == 'ble' || v == 'theme' || v == 'tempunit' || v == 'carmode' || v == 'gps' || v == 'log') && bare)) return const {};
  if (otherNodes.contains(v)) return const {'mesh'};
  // meshcount: the link counters read; meshcount clear zeroes them
  if (v == 'mesh' || v == 'meshcount') return bare ? const {'mesh'} : const {'mesh', 'control'};
  if (v == 'wd') return bare || rest == 'status' ? const {'wardrive'} : const {'wardrive', 'control'};
  if (v == 'rid') return bare ? const {'drones'} : const {'drones', 'control'};
  // grove: the Grove port read; grove cam alone lists the UnitV2's functions; grove thermal counts a
  // thermal camera's frames; grove send puts a message on the serial unit's mesh; grove cam <function>
  // and grove tare change the unit; grove mode alone reads the port's mode, grove mode <mode> sets it
  if (v == 'grove') {
    if (bare || rest == 'cam' || rest == 'thermal' || rest == 'mode') return const {'sensors'};
    return rest.startsWith('send') ? const {'sensors', 'mesh', 'control'} : const {'sensors', 'control'};
  }
  // tracker: how fast the radars' people come and the motion tracker draws them (rates and times, no places)
  if (v == 'tracker') return bare ? const {'sensors'} : const {'sensors', 'control'};
  // rarray: the radar arrays the Recon's PRESENCE draws (radar_array.dart): listed; set, deleted or cleared
  if (v == 'rarray') return bare || rest == 'list' ? const {'sensors'} : const {'sensors', 'control'};
  if (v == 'faaput') return const {'drones', 'control'};
  if (v == 'det' || v == 'fox') return bare || rest == 'devices' || rest == 'filters' || rest == 'near' ? const {'devices'} : const {'devices', 'control'};
  if (v == 'filters' || v == 'flock') return bare || rest == 'ouis' ? const {'devices'} : const {'devices', 'control'};
  if (v == 'alias') return const {'devices', 'control'};
  if (v == 'capfiles' || v == 'logfiles' || v == 'capget' || v == 'logget') return const {'files'};
  if (v == 'pcap' || v == 'sniff') return bare ? const {'files'} : const {'files', 'control'};
  if (v == 'capstop') return const {'files', 'control'};
  if (screens.contains(v)) return const {'control'};
  return const {'control'}; // everything else changes something (modes, the theme, audio, wifi, reboot ...)
}
