// The home dashboard client: the same endpoints, events and token as the Tab5
// (tab5-dashboard/src/net.cpp). REST for state and on-demand records, Socket.IO for the
// live feed, the access token as the `ouispy_token` cookie, the dashboard found on the
// LAN as _ouispy._tcp or typed in (a Tailscale name or IP).
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/foundation.dart' show TargetPlatform, defaultTargetPlatform, visibleForTesting;
import 'package:http/http.dart' as http;
import 'package:nsd/nsd.dart' as nsd;
import 'package:socket_io_client/socket_io_client.dart' as io;

import 'backend.dart';
import 'mirror.dart';
import 'model.dart';
import 'settings.dart';
import 'store.dart';
import 'sync.dart';

/// Anything that feeds the model. The dashboard is the only one in phase 1; a node on USB
/// serial or BLE (docs/PHASE2.md) implements the same thing.
abstract class FeedSource {
  Future<void> start();
  Future<void> stop();
  String get label;
}

class Discovered {
  Discovered(this.name, this.host, this.port);
  final String name, host;
  final int port;
}

/// Whether something takes connections at [host]:[port] (within [limit]).
Future<bool> tcpOpen(String host, int port, {Duration limit = const Duration(milliseconds: 500)}) async {
  try {
    final s = await Socket.connect(host, port, timeout: limit);
    s.destroy();
    return true;
  } catch (_) {
    return false;
  }
}

/// Looks for dashboards announcing `_ouispy._tcp` for [wait]. (A device whose Android has no such search, as some
/// cars' radios, never answers: it is not waited for, and one that starts after all is stopped again.)
Future<List<Discovered>> discoverDashboards({Duration wait = const Duration(seconds: 4)}) async {
  const limit = Duration(seconds: 5);
  final out = <Discovered>[];
  nsd.Discovery? d;
  try {
    final start = nsd.startDiscovery('_ouispy._tcp', ipLookupType: nsd.IpLookupType.v4);
    d = await start.timeout(
      limit,
      onTimeout: () {
        unawaited(start.then(nsd.stopDiscovery).catchError((_) {}));
        throw TimeoutException('no answer');
      },
    );
    await Future.delayed(wait);
    for (final s in d.services) {
      final ip = s.addresses?.where((a) => a.type == InternetAddressType.IPv4).map((a) => a.address).firstOrNull ?? s.host;
      if (ip == null || s.port == null) continue;
      if (out.any((o) => o.host == ip && o.port == s.port)) continue;
      out.add(Discovered(s.name ?? 'OUI-SPY Mesh', ip, s.port!));
    }
  } catch (_) {
    // no multicast here (emulator, VPN-only): the host field is the way in
  } finally {
    if (d != null) {
      try {
        await nsd.stopDiscovery(d).timeout(limit);
      } catch (_) {}
    }
  }
  return out;
}

class Dashboard implements FeedSource, Backend {
  /// The dashboard's live wardrive sightings ({session, devices}), for wardrive.dart.
  void Function(Map<String, dynamic> j)? onWd;

  Dashboard(this.m, this.s);
  final Model m;
  final Settings s;

  /// This connection's own state (the model sums every connection's).
  late final Conn c = m.conn('dash');

  io.Socket? _sock;
  String _host = '';
  int _port = 5077;
  Timer? _poll;
  bool _running = false;
  DateTime _lastState = DateTime(0), _lastStats = DateTime(0), _lastDrones = DateTime(0);
  final _client = http.Client();

  @override
  String get label => 'dashboard';
  @override
  bool get connected => _running && c.up;
  bool get running => _running;
  String get base => _host.isEmpty ? '' : 'http://$_host:$_port';
  Map<String, String> get _headers => {'User-Agent': 'OUI-SPY-Mesh-Mobile', if (s.token.isNotEmpty) 'Cookie': 'ouispy_token=${s.token}'};
  Map<String, String> get authHeaders => _headers;

  Future<bool> _resolve() async {
    var h = s.host.trim();
    _port = s.port;
    if (h.isEmpty || h == 'auto') {
      // the Mac app runs next to the dashboard: the one on this computer first (it lets this
      // computer in without the token, and no local network prompt), then the network
      final desktop = defaultTargetPlatform != TargetPlatform.android && defaultTargetPlatform != TargetPlatform.iOS;
      if (desktop && await tcpOpen('127.0.0.1', _port)) {
        _host = '127.0.0.1';
        return true;
      }
      c.lastError = 'looking for OUI-SPY Mesh on this network';
      m.changed();
      final found = await discoverDashboards();
      if (found.isEmpty) {
        c.lastError = 'no OUI-SPY Mesh found on this network (set a host in Settings)';
        return false;
      }
      _host = found.first.host;
      _port = found.first.port;
      return true;
    }
    // a pasted URL: no scheme, no trailing slash ("http://host:5000/" is host:5000)
    h = h.replaceFirst(RegExp(r'^https?://', caseSensitive: false), '').replaceFirst(RegExp(r'/+$'), '');
    // "host:port" typed in one field
    final colon = h.lastIndexOf(':');
    if (colon > 0 && !h.contains(']') && int.tryParse(h.substring(colon + 1)) != null) {
      _port = int.parse(h.substring(colon + 1));
      h = h.substring(0, colon);
    }
    _host = h.replaceFirst(RegExp(r'^https?://'), '');
    return true;
  }

  /// Where [start] would connect, without connecting ([base] says it).
  @visibleForTesting
  Future<bool> resolveHost() => _resolve();

  @override
  Future<void> start() async {
    await stop();
    _running = true;
    c.link = Link.connecting;
    m.changed();
    final found = await _resolve();
    // switched off while it looked for the dashboard (4 s of discovery): stop() already
    // said Off; carrying on connected anyway and sat at "connecting" for good
    if (!_running) return;
    if (!found) {
      c.link = Link.off;
      m.changed();
      // try discovery again in a while
      _poll = Timer(const Duration(seconds: 10), () {
        if (_running) start();
      });
      return;
    }
    c.target = '$_host:$_port';
    _connectSocket();
    _poll = Timer.periodic(const Duration(seconds: 1), (_) => _tick());
  }

  void _connectSocket() {
    final opts = io.OptionBuilder()
        .setTransports(['websocket'])
        .setExtraHeaders(_headers)
        .disableAutoConnect()
        .enableReconnection()
        .setReconnectionDelay(3000)
        .enableForceNew()
        .build();
    final sock = io.io(base, opts);
    // a socket from before a stop (or a restart) says nothing about the connection now
    bool stale() => !_running || !identical(_sock, sock);
    sock.onConnect((_) {
      if (stale()) return;
      c.link = Link.up;
      c.lastError = '';
      m.changed();
      fetchState(); // resync: the feed may have moved while we were away
    });
    sock.onDisconnect((_) {
      if (stale()) return;
      if (c.link == Link.up) c.link = Link.connecting;
      m.changed();
    });
    sock.onConnectError((e) {
      if (stale()) return;
      c.link = Link.refused;
      c.lastError = 'no socket to $base (${_short(e)})';
      m.changed();
    });
    void on(String ev, void Function(Map<String, dynamic>) f) => sock.on(ev, (d) {
      if (d is Map) {
        try {
          f(d.cast<String, dynamic>());
        } catch (_) {}
      }
    });
    on('fleet', m.ingestFleet);
    on('console', (c) => console.add('${c['line'] ?? ''}', src: '${c['source'] ?? 'serial'}', ts: (c['ts'] as num?)?.toDouble()));
    on('det', (d) {
      m.ingestDet(d);
      _keep((st) => Mirror.det(st, d));
    });
    on('sighting', m.ingestSighting);
    // every wardrive sighting as the dashboard stores it, so the phone has it at once (the
    // 20 s poll in wardrive.dart only catches up after a gap)
    on('wd', (d) => onWd?.call(d));
    on('dets_cleared', m.ingestCleared);
    on('drone', (d) {
      m.ingestDrone(d);
      Sync.I.dashDrone(d);
      _keep((st) => Mirror.droneReport(st, d));
    });
    on('tri', m.ingestTri);
    on('mac_aliases', m.ingestAliases);
    on('groups', m.ingestGroups);
    on('marks', m.ingestMarks);
    // a node joining or dropping: a toast (the sound comes from the fleet's online flag
    // flipping, model.dart, which also toasts unless this one said it first)
    // a node joining or dropping: the fleet's online flag flipping says it (model.dart,
    // once a drop has lasted, the same for every connection); the event itself is not news
    on('node_event', (_) {});
    on('node_filters', (b) => m.toast(b['filters_ok'] == true ? '${m.nodeName('${b['id']}')} signatures updated' : '${m.nodeName('${b['id']}')} signature push failed'));
    on('lost_node', m.lostNode);
    on('sources', m.ingestSources);
    on('job', (b) {
      final st = '${b['state']}';
      final sent = _mine['${b['op']}'];
      if (sent == null || timeNow().difference(sent).inMinutes >= 5) return;
      if (st == 'done' || st == 'error' || st == 'failed') m.toast('${b['label'] ?? b['op']}: $st');
    });
    _sock = sock;
    sock.connect();
  }

  String _short(Object? e) {
    final t = '$e';
    return t.length > 60 ? t.substring(0, 60) : t;
  }

  void _tick() {
    final now = timeNow();
    if (c.link != Link.up) return;
    if (now.difference(_lastState).inMinutes >= 10) fetchState();
    if (now.difference(_lastStats).inSeconds >= 30) {
      _lastStats = now;
      fetchStats();
    }
    if (now.difference(_lastDrones).inSeconds >= 60) fetchDroneWindow();
    if (now.second % 5 == 0) m.pruneTargets();
    if (Mirror.I.due) Mirror.I.pull(getJson);
  }

  /// The phone keeps its own copy of what the dashboard sends (mirror.dart).
  void _keep(void Function(MeshStore st) f) {
    MeshStore.I.load().then((_) => f(MeshStore.I));
  }

  @override
  Future<void> stop() async {
    _running = false;
    _poll?.cancel();
    _poll = null;
    _sock?.dispose();
    _sock = null;
    c.link = Link.off;
    m.dropFleet('dash');
  }

  // ------------------------------------------------------------ REST

  Uri uri(String path) => Uri.parse('$base$path');

  Future<dynamic> getJson(String path, {Duration timeout = const Duration(seconds: 12)}) async {
    if (base.isEmpty) return null;
    try {
      final r = await _client.get(uri(path), headers: _headers).timeout(timeout);
      if (r.statusCode == 401) {
        c.lastError = 'the dashboard wants the access token (Settings)';
        c.link = Link.refused;
        m.changed();
        return null;
      }
      if (r.statusCode != 200) {
        c.lastError = 'HTTP ${r.statusCode} on $path';
        m.changed();
        return null;
      }
      return jsonDecode(utf8.decode(r.bodyBytes));
    } catch (e) {
      c.lastError = 'no reply on $path';
      m.changed();
      return null;
    }
  }

  Future<Map<String, dynamic>?> post(String path, Map<String, dynamic> body, {String? okToast}) async {
    if (base.isEmpty) return null;
    try {
      final r = await _client.post(uri(path), headers: {..._headers, 'Content-Type': 'application/json'}, body: jsonEncode(body)).timeout(const Duration(seconds: 10));
      if (r.statusCode != 200) {
        m.toast("dashboard didn't take it (${r.statusCode})");
        return null;
      }
      if (okToast != null) m.toast(okToast);
      final j = jsonDecode(utf8.decode(r.bodyBytes));
      return j is Map ? j.cast<String, dynamic>() : {};
    } catch (_) {
      m.toast("dashboard didn't take it");
      return null;
    }
  }

  /// A POST whose refusal matters to the page: (reply, null) or (null, why), the
  /// dashboard's own error text when it gave one. No toasts.
  Future<(Map<String, dynamic>?, String?)> postChecked(String path, Map<String, dynamic> body) async {
    if (base.isEmpty) return (null, 'not connected to the dashboard');
    try {
      final r = await _client.post(uri(path), headers: {..._headers, 'Content-Type': 'application/json'}, body: jsonEncode(body)).timeout(const Duration(seconds: 10));
      Object? j;
      try {
        j = jsonDecode(utf8.decode(r.bodyBytes));
      } catch (_) {}
      if (r.statusCode != 200) {
        final why = j is Map && j['error'] != null ? '${j['error']}' : 'HTTP ${r.statusCode}';
        return (null, why);
      }
      return (j is Map ? j.cast<String, dynamic>() : <String, dynamic>{}, null);
    } catch (_) {
      return (null, 'no reply from the dashboard');
    }
  }

  /// The dashboard reachable now (the app's source is the dashboard and its socket is up).
  bool get reachable => base.isNotEmpty && _running && c.link == Link.up;

  @override
  Future<void> fetchState() async {
    _lastState = timeNow();
    // The Tab5's trimmed state: everything the views draw, a quarter of the full one.
    final j = await getJson('/api/state?for=tab5', timeout: const Duration(seconds: 20));
    if (j is Map) {
      m.ingestState(j.cast<String, dynamic>());
      _keep((st) {
        for (final d in (j['recent'] as List? ?? const [])) {
          if (d is Map) Mirror.det(st, d.cast<String, dynamic>(), live: false);
        }
        for (final d in (j['drones'] as List? ?? const [])) {
          if (d is Map) Mirror.droneState(st, d.cast<String, dynamic>());
        }
      });
    }
    fetchDroneWindow();
    fetchStats();
  }

  @override
  Future<void> fetchStats() async {
    final j = await getJson('/api/stats');
    if (j is Map) {
      m.stats = j.cast<String, dynamic>();
      if (j['hourly'] is List) m.hourly = [for (final h in j['hourly']) (h as Map).cast<String, dynamic>()];
      m.changed();
    }
  }

  /// Every drone heard in the window, with its recent track (the drones tab and the map).
  @override
  Future<void> fetchDroneWindow() async {
    _lastDrones = timeNow();
    final j = await getJson('/api/drones?${m.droneWindow.query}&track=0&rtrack=64&limit=60');
    if (j is! Map) return;
    if (j['tags'] is List) m.droneTags = [for (final t in j['tags']) '$t'];
    for (final l in ['live', 'recent']) {
      if (j[l] is List) {
        for (final d in j[l]) {
          final o = (d as Map).cast<String, dynamic>();
          m.ingestDrone(o, notify: false);
          Sync.I.dashDrone(o);
          _keep((st) => Mirror.droneState(st, o));
        }
      }
    }
    m.changed();
  }

  @override
  Future<List<Flight>> flights(String mac) async {
    final j = await getJson('/api/drones/$mac/flights?compact=1&limit=10&pts=96');
    if (j is! Map || j['flights'] is! List) return [];
    return [for (final f in j['flights']) Flight((f as Map).cast<String, dynamic>())];
  }

  @override
  Future<Map<String, dynamic>?> device(String mac) async {
    final j = await getJson('/api/devices/$mac?flat=1');
    return j is Map ? j.cast<String, dynamic>() : null;
  }

  @override
  Future<Map<String, dynamic>?> history({String q = '', String dom = '', int limit = 300, String src = 'det'}) async {
    final p = StringBuffer('/api/devices?limit=$limit');
    if (src.isNotEmpty) p.write('&src=$src');
    if (q.isNotEmpty) p.write('&q=${Uri.encodeQueryComponent(q)}');
    if (dom.isNotEmpty) p.write('&dom=$dom');
    final j = await getJson(p.toString());
    return j is Map ? j.cast<String, dynamic>() : null;
  }

  Future<Map<String, String>> tileLayers() async {
    final j = await getJson('/api/tiles');
    if (j is! Map) return {};
    return {for (final e in j.entries) '${e.key}': '${(e.value as Map)['name']}'};
  }

  // ---- writes (the same bodies the Tab5 posts)
  @override
  Future<void> setAlias(String mac, String alias) async {
    await Sync.I.alias(mac, alias); // the phone's copy first: it is the higher truth
    await post('/api/devices/$mac', {'alias': alias}, okToast: alias.isEmpty ? 'name cleared' : 'named $alias');
  }
  @override
  Future<void> setNotes(String mac, String notes) async {
    await Sync.I.notes(mac, notes);
    await post('/api/devices/$mac', {'notes': notes}, okToast: 'notes saved');
  }
  @override
  Future<void> groupAdd(int id, String mac) => post('/api/groups', {
    'id': id,
    'add': [mac],
  }, okToast: 'added to group');
  @override
  Future<void> groupRemove(int id, String mac) => post('/api/groups', {
    'id': id,
    'remove': [mac],
  }, okToast: 'taken out of group');
  @override
  Future<void> groupNew(String name, String mac) => post('/api/groups', {
    'name': name,
    'color': timeNow().millisecond % 360,
    'add': [mac],
  }, okToast: 'group $name made');
  @override
  Future<void> droneMeta(String mac, Map<String, dynamic> body) async {
    await Sync.I.droneMeta(mac, body);
    await post('/api/drones/$mac', body, okToast: 'saved');
  }
  @override
  Future<void> nodeSet(String id, Map<String, dynamic> body) async {
    await Sync.I.nodeSet(id, body);
    await post('/api/nodes/$id', body, okToast: 'saved');
  }

  /// Ops this phone sent lately: only their job results are announced (the Tab5 and the web
  /// page run jobs of their own, which the dashboard broadcasts to everyone).
  final _mine = <String, DateTime>{};

  @override
  Future<Map<String, dynamic>?> nodeCmd(String id, String op, [Map<String, dynamic>? args]) async {
    // the boot sound is a third audio value the dashboard's audio op does not carry yet:
    // the console line goes to the home as it is (audio / raudio take it)
    if (op == 'audio' && args != null && args['boot'] != null) {
      int b(Object? v) => (v == true || (v is num && v != 0)) ? 1 : 0;
      final home = m.nodes[id]?.isHome == true;
      final vals = '${b(args['buzzer'])} ${b(args['led'])} ${b(args['boot'])}';
      final ok = await sendLine(home ? 'audio $vals' : 'raudio ${id == 'all' ? 'all' : id} $vals');
      m.toast(ok ? 'sound settings sent to ${id == 'all' ? 'the fleet' : m.nodeName(id)}' : "dashboard didn't take it");
      return ok ? {'ok': true} : null;
    }
    _mine[op] = timeNow();
    return post(id == 'all' ? '/api/fleet/cmd' : '/api/nodes/$id/cmd', {'op': op, 'args': ?args}, okToast: '$op sent to ${id == 'all' ? 'the fleet' : m.nodeName(id)}');
  }

  @override
  final console = Console();

  @override
  Future<bool> sendLine(String line) async {
    console.add(line, src: 'phone');
    return await post('/api/console', {'line': line}) != null;
  }

  @override
  Future<void> addMark(Map<String, dynamic> mark) => post('/api/marks', mark, okToast: mark['delete'] == true ? 'mark deleted' : 'mark saved');
}
