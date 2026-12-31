// What a Recon holds, shared with the app the moment it links (USB or Bluetooth), every time
// it links. First the state each screen shows, asked now instead of when the screen opens:
// its FAA, web UI, Wi-Fi and GPS settings (asked on its first link only, before), its
// wardrive, Flock-You's prefixes, its captures and card, its SDR, and what its running mode
// holds (the Detector's devices and filters, the fox's target, a capture's state), and the walk of
// whatever it hunts.
//
// Then what it kept while nothing was linked. A Recon whose TLM says "detboot" keeps every
// catch it makes in memory (rb_detlog.cpp: its own detections, the mesh's, and its drones'
// reports, numbered under a boot id), and lists what has no other way out:
//   - `det since <boot> <after> <to>`: the catches the app does not have, as DETR lines with
//     their age, framed by DETSINCE and DETDONE. Per boot the app keeps every number it had
//     (wd_replay.dart, as the wardrive does), so a live line and its replay go in once, and
//     the holes a busy link left are asked for again for as long as the link is up;
//   - `alias list`: its names, taken quietly (alias adoption below);
//   - `faa list`: its FAA records, as FAA lines (blue_modes.dart takes them as it always did).
// Its card (sd_log.h: log/NNNN/detections.csv, a session a boot) keeps every catch too, and
// still gives what the memory cannot: the sessions of earlier boots, from where the last fetch
// stopped (capget, each range CRC-checked), the newest first. The session being written is
// fetched only from a Recon without `det since` (older firmware), or when its memory lost some
// of this boot's catches; otherwise it counts as taken up to its end. A catch the app had
// already (same MAC, kind and node within 10 s) is skipped; the rest go into its store and the
// Feed, with no alert.
//
// One line at a time, a quarter second apart, quietly (the console does not echo them); the
// Recon sends what it kept as the link has room, its live lines first.
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'backend.dart' show ConsoleLine;
import 'blue_modes.dart';
import 'car_mode.dart' show reconCarModeAsked;
import 'hunt_echo.dart';
import 'local_mesh.dart';
import 'model.dart' show Drone;
import 'odid.dart' show dsBridge, dsBridgeTitle;
import 'radar_array.dart' show RadarArrays;
import 'sdr.dart' show SdrCmd;
import 'steady.dart';
import 'wd_replay.dart';

/// detections.csv's columns (sd_log_core.cpp), for a fetch that starts past its header.
const cardDetCols = ['utc', 'up_ms', 'event', 'node', 'mac', 'alias', 'type', 'match', 'desc', 'rssi', 'band', 'muted', 'lat', 'lon', 'acc', 'pos'];

/// One catch from before now: a row of the card, or a catch the Recon kept (DETR).
class CardDet {
  CardDet({required this.ts, required this.node, required this.mac, required this.type, this.alias = '', this.match = '', this.desc = '', this.rssi, this.dom = 'ble', this.lat, this.lon, this.drone});
  final double ts;
  final String node, mac, type, alias, match, desc, dom;
  final int? rssi;
  final double? lat, lon;

  /// A drone's report (its Remote ID fields, as local_mesh.dart reads them): its track and its
  /// drone record take it too.
  final Map<String, dynamic>? drone;
}

/// The fields of one CSV line (quoted fields, "" for a quote).
List<String> csvFields(String line) {
  final out = <String>[];
  final b = StringBuffer();
  var q = false;
  for (var i = 0; i < line.length; i++) {
    final c = line[i];
    if (q) {
      if (c == '"') {
        if (i + 1 < line.length && line[i + 1] == '"') {
          b.write('"');
          i++;
        } else {
          q = false;
        }
      } else {
        b.write(c);
      }
    } else if (c == '"') {
      q = true;
    } else if (c == ',') {
      out.add(b.toString());
      b.clear();
    } else {
      b.write(c);
    }
  }
  out.add(b.toString());
  return out;
}

/// A desc without the mesh's "[mesh XXXXXX]" (the node is a field of its own), as the live line's.
String _plainDesc(String d) => d.replaceFirst(RegExp(r'\s*\[mesh [0-9A-Fa-f]{6}\]\s*$'), '');

int _int(Object? v) => v is num ? v.toInt() : (v is String ? int.tryParse(v) ?? 0 : 0);

double? _num(Object? v, {double lo = -1e12, double hi = 1e12}) {
  final d = v is num ? v.toDouble() : (v is String ? double.tryParse(v) : null);
  return d == null || d.isNaN || d < lo || d > hi ? null : d;
}

Map<String, dynamic> _json(String s) => (jsonDecode(s) as Map).cast<String, dynamic>();

/// A drone report's fields from its RID or DETR line, as local_mesh.dart's _rid reads them (no
/// position at 0, 0; the out-of-range values Remote ID sends for "unknown" left out).
Map<String, dynamic> droneFields(Map<String, dynamic> o) {
  var lat = _num(o['lat'], lo: -90, hi: 90), lon = _num(o['lon'], lo: -180, hi: 180);
  if (lat == 0 && lon == 0) lat = lon = null;
  var plat = _num(o['plat'], lo: -90, hi: 90), plon = _num(o['plon'], lo: -180, hi: 180);
  if (plat == 0 && plon == 0) plat = plon = null;
  double? bad(Object? v, List<double> no, {double lo = -1e12, double hi = 1e12}) {
    final d = _num(v, lo: lo, hi: hi);
    return d == null || no.contains(d) ? null : d;
  }

  final n = <String, dynamic>{
    'node': '${o['node'] ?? ''}'.toUpperCase(),
    'rssi': o['rssi'],
    'src': '${o['src'] ?? ''}'.isEmpty ? 'rid' : o['src'],
    'id': '${o['id'] ?? ''}'.trim(),
    'idt': o['idt'],
    'uat': o['uat'],
    'op': '${o['op'] ?? ''}'.trim(),
    'desc': '${o['desc'] ?? ''}'.trim(),
    'lat': lat,
    'lon': lon,
    'alt': bad(o['alt'], [-1000]),
    'altb': bad(o['altb'], [-1000]),
    'hagl': bad(o['hagl'], [-1000]),
    'spd': bad(o['spd'], [255, 254.25], lo: 0),
    'vspd': bad(o['vspd'], [63, 62]),
    'hdg': _num(o['hdg'], lo: 0, hi: 360),
    'st': o['st'],
    'plat': plat,
    'plon': plon,
    'palt': bad(o['palt'], [-1000]),
    'ploc': o['ploc'],
  };
  n.removeWhere((_, v) => v == null || v == '');
  return n;
}

class ReconSync {
  ReconSync({Board? board, this.gap = const Duration(milliseconds: 250), this.chunk = 32768, this.tlmWait = const Duration(seconds: 6)})
    : _board = board;
  static final I = ReconSync();

  final Board? _board;
  Board get board => _board ?? Board.I;

  /// Between two lines to the Recon.
  final Duration gap;

  /// Bytes of the card fetched at a time (the Recon sends them 240 to a line).
  final int chunk;

  /// How long a link-up waits for the Recon's first TLM (every 5 s): it says whether the Recon
  /// keeps its catches.
  final Duration tlmWait;

  /// A drone report from before now (a catch-up): main.dart puts it in the phone's drone log.
  static void Function(Drone d)? onPastDrone;

  int _gen = 0;

  /// A sync is under way.
  bool running = false;

  /// What the last catch-up took: catches and names new to the app, and when ([at], seconds).
  int taken = 0, named = 0;
  double at = 0;

  /// Every catch number the app has of each boot of the Recons it links to (boot ids are drawn
  /// at random, so one replay serves them all), saved with the app's preferences.
  final det = WdReplay(verb: 'det');
  bool _loaded = false;

  static const _prefsKey = 'reconCard', _detKey = 'reconDet', _aliasKey = 'reconAliases';

  /// What to ask a Recon running [mode] at every link-up: the state each screen shows. [recon]
  /// false: the OUI SPY build of its firmware, which has no Wi-Fi network of its own, no C5 (the
  /// SDR) and no card (the log), so those are not asked (each would only answer an error).
  static List<String> asks(String mode, ReconCtl ctl, {bool recon = true}) => [
    if (recon) ReconCmd.carMode, // (first: on a car's radio the whole look goes by it)
    ReconCmd.faa,
    ReconCmd.webui0query,
    if (recon) ReconCmd.wifi,
    if (recon) ReconCmd.wifiOnAsk,
    ReconCmd.gps,
    ReconCmd.wd,
    ReconCmd.flockOuis,
    'cap status',
    ReconCmd.capFiles,
    if (recon) SdrCmd.status,
    if (recon && ctl.sdr.bands.isEmpty) SdrCmd.bands,
    // FREEDRIVER (net_finder.dart): its state and what it found, asked; never switched on from here
    if (recon) 'net',
    if (recon) 'net list',
    ...switch (mode) {
      'detector' => [ReconCmd.det, ReconCmd.detDevices, ReconCmd.detFilters],
      'foxhunter' => [ReconCmd.fox],
      'pcap' => ['pcap'],
      'blesniff' => ['sniff'],
      _ => const <String>[],
    },
    // the hunt's walk so far, whatever it hunts (Foxhunter's target, or an FPV channel or the SDR
    // on the Recon's own screen): what it walked while the phone was away (fox_track.dart), asked
    // as Board.foxTrackAsk asks it, past the newest point had
    ReconCmd.foxTrack(),
    if (recon) 'log',
  ];

  /// What a Recon that keeps its catches lists besides (the same firmware has these verbs).
  static const lists = ['alias list', 'faa list'];

  static double _now() => clockNow();

  /// The board on [mesh] came up (each time): asks it for everything, then takes the catches it
  /// kept and its card's. A link that comes up again before this is done starts it over.
  Future<void> linked(LocalMesh mesh) async {
    final gen = ++_gen;
    // a card fetch of the last link-up, stuck on a link that went: it ends now
    if (board.ctl.dl?.name.startsWith('log/') == true) board.ctl.stopDownload();
    bool gone() => gen != _gen || !mesh.link.open || !board.isOn(mesh);
    await _listen(mesh);
    // what it is comes back to the probe's `status` (a moment over Bluetooth)
    // (a Recon, or an OUI SPY on the OUI SPY build of its firmware: the same catch-ups)
    for (var i = 0; i < 12 && !board.unified; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 250));
      if (gone()) return;
    }
    if (!board.unified) return;
    running = true;
    reconCarModeAsked();
    try {
      for (final l in asks(board.modeId, board.ctl, recon: board.family == BoardFamily.recon)) {
        if (gone()) return;
        if (l == ReconCmd.foxTrack()) {
          await board.foxTrackAsk(); // (its pages follow by themselves)
        } else {
          await board.sendQuiet(l);
        }
        await Future<void>.delayed(gap);
      }
      // the fleet's radar arrays, for its PRESENCE (radar_array.dart: its list asked for, the answer settles
      // which way they go)
      if (board.family == BoardFamily.recon) {
        await RadarArrays.I.linked(board.sendQuiet, gone);
        await Future<void>.delayed(gap);
      }
      // its TLM says whether it keeps its catches ("detboot")
      final until = timeNow().add(tlmWait);
      while (board.lastTlm == 0 && timeNow().isBefore(until)) {
        await Future<void>.delayed(const Duration(milliseconds: 100));
        if (gone()) return;
      }
      var n = 0, names = 0, card = 0;
      var covered = false;
      if (board.detBoot.isNotEmpty) {
        _aliasList.clear();
        _aliasEnd = Completer<int>();
        for (final l in lists) {
          if (gone()) return;
          await board.sendQuiet(l);
          await Future<void>.delayed(gap);
        }
        final r = await _catches(mesh, gone);
        n += r.$1;
        covered = r.$2;
        names = await _aliases(mesh, gone);
      }
      if (gone()) return;
      // the card's catches (a Recon's; the OUI SPY build has no card)
      if (board.family == BoardFamily.recon) card = await _card(mesh, gone, covered: covered);
      n += card;
      if (n > 0 || names > 0) {
        taken = n;
        named = names;
        at = _now();
        final what = [
          if (n > 0) '$n catch${n == 1 ? '' : 'es'}',
          if (names > 0) '$names name${names == 1 ? '' : 's'}',
        ].join(' and ');
        mesh.m.toast('$what from ${board.family == BoardFamily.recon ? 'the Recon' : 'the board'}${card == n && names == 0 ? ' card' : ''} that this app did not have');
      }
    } catch (e) {
      // a link gone mid-way, a card pulled: the next link-up picks up where this stopped
      debugPrint('recon sync: $e');
    } finally {
      if (gen == _gen) running = false;
    }
  }

  // ------------------------------------------------------------ what the Recon says

  StreamSubscription<ConsoleLine>? _sub;

  /// The boot id of the Recon on this link, from its TLM ('' until one says it keeps its
  /// catches: only then is `det since` ever sent).
  String _boot = '';
  final _aliasList = <String, String>{};
  Completer<int>? _aliasEnd;
  Map<String, dynamic> _aliasSeen = {};
  final _past = <CardDet>[];
  Future<void>? _draining;
  int _pastTaken = 0;
  Timer? _saveT;

  /// Follows the board's console for as long as this link lasts: its TLM (the newest catch),
  /// its live catches (had), a catch-up's lines, its names.
  Future<void> _listen(LocalMesh mesh) async {
    await _sub?.cancel();
    _sub = null;
    _boot = board.detBoot;
    if (!_loaded) {
      _loaded = true;
      try {
        final p = await SharedPreferences.getInstance();
        final d = p.getString(_detKey);
        if (d != null) det.loadJson((jsonDecode(d) as Map).cast<String, dynamic>());
        _aliasSeen = (jsonDecode(p.getString(_aliasKey) ?? '{}') as Map).cast<String, dynamic>();
      } catch (_) {}
    }
    _sub = mesh.console.stream.listen((c) => _line(mesh, c));
  }

  void _line(LocalMesh mesh, ConsoleLine c) {
    if (c.src == 'phone') return;
    final l = c.line.trimLeft();
    try {
      if (l.startsWith('TLM ')) {
        final j = _json(l.substring(4));
        final boot = '${j['detboot'] ?? ''}';
        _boot = boot;
        if (boot.isEmpty) return;
        det.tlm(boot, _int(j['detseq']), c.ts);
        return _ask(mesh);
      }
      if (l.startsWith('DETSINCE ')) return det.since(_json(l.substring(9)), c.ts);
      if (l.startsWith('DETDONE ')) {
        det.done(_json(l.substring(8)), c.ts);
        _saveSoon();
        return _ask(mesh);
      }
      if (l.startsWith('DETR ')) {
        det.moving(c.ts);
        final j = _json(l.substring(5));
        final boot = '${j['boot'] ?? ''}', seq = _int(j['seq']);
        if (boot.isEmpty || seq <= 0 || !det.take(boot, seq, c.ts)) return;
        det.replayed++;
        final r = _pastRow(mesh, j, c.ts);
        if (r != null) {
          _past.add(r);
          _draining ??= _drain(mesh).whenComplete(() => _draining = null);
        }
        return;
      }
      if (l.startsWith('OK rarray {')) {
        RadarArrays.I.reconLine(l);
        return;
      }
      if (l.startsWith('ALIASL ')) {
        final j = _json(l.substring(7));
        final mac = '${j['mac'] ?? ''}'.toUpperCase();
        if (mac.length == 17) _aliasList[mac] = '${j['name'] ?? ''}'.trim();
        return;
      }
      if (l.startsWith('OK alias list')) {
        final e = _aliasEnd;
        if (e != null && !e.isCompleted) e.complete(int.tryParse(l.substring(13).trim().split(' ').first) ?? -1);
        return;
      }
      if (l.startsWith('ALIAS ')) {
        // the Recon's name now (set on its screen, or the app's own, echoed): what its next
        // list is held against
        final j = _json(l.substring(6));
        final mac = '${j['mac'] ?? ''}'.toUpperCase();
        if (mac.length == 17 && mesh.selfId.isNotEmpty) {
          ((_aliasSeen[mesh.selfId] ??= <String, dynamic>{}) as Map)[mac] = '${j['name'] ?? ''}'.trim();
          _saveSoon();
        }
        return;
      }
      // a live catch the Recon numbered (a detection, a drone report it kept): had
      final body = l.startsWith('RID {') ? l.substring(4) : (l.startsWith('{') ? l : '');
      if (body.isEmpty || !body.contains('"seq"')) return;
      final j = _json(body);
      final boot = '${j['boot'] ?? ''}', seq = _int(j['seq']);
      if (boot.isEmpty || seq <= 0 || j['mac'] == null || j['upd'] != null) return;
      final past = seq > (det.marks[boot]?.high ?? 0) + 1;
      det.take(boot, seq, c.ts);
      if (past) _ask(mesh); // a number past a hole: the missing ones are asked for
    } catch (_) {
      // a torn line
    }
  }

  Timer? _askT;

  /// Asks the Recon for the catches it has that the app does not (one ask at a time, quietly);
  /// a hole that has to wait (asks go a second apart, longer after ones that got no answer) is
  /// asked for when it may be, not at the next TLM.
  void _ask(LocalMesh mesh) {
    if (!mesh.link.open || !board.isOn(mesh) || _boot.isEmpty || det.board != _boot) return;
    final l = det.ask(_now());
    if (l != null) {
      unawaited(board.sendQuiet(l).catchError((_) => false));
    } else if (det.asked.isEmpty && det.pending && _askT == null) {
      _askT = Timer(const Duration(milliseconds: 1100), () {
        _askT = null;
        _ask(mesh);
      });
    }
  }

  void _saveSoon() {
    _saveT?.cancel();
    _saveT = Timer(const Duration(seconds: 2), () => unawaited(_save()));
  }

  Future<void> _save() async {
    _saveT?.cancel();
    _saveT = null;
    try {
      final p = await SharedPreferences.getInstance();
      await p.setString(_detKey, jsonEncode(det.toJson()));
      await p.setString(_aliasKey, jsonEncode(_aliasSeen));
    } catch (_) {}
  }

  /// A catch-up's line as a catch from before now: heard "age" ms before it came.
  CardDet? _pastRow(LocalMesh mesh, Map<String, dynamic> j, double now) {
    final mac = '${j['mac'] ?? ''}'.toUpperCase();
    if (mac.isEmpty) return null;
    final ts = now - (_num(j['age'], lo: 0) ?? 0) / 1000;
    final node = '${j['node'] ?? ''}'.toUpperCase();
    final rssi = _num(j['rssi'])?.toInt();
    if (j['t'] == 'rid') {
      // a drone is a device in the feed like any other (local_mesh.dart _rid)
      final n = droneFields(j);
      // a DroneScout bridge's own Remote ID: the bridge, never a drone (local_mesh.dart _dsBridge)
      if (dsBridge('${n['id'] ?? ''}', '${n['desc'] ?? ''}')) {
        return CardDet(ts: ts, node: node, mac: mac, type: 'SVC', match: 'FFFA', desc: dsBridgeTitle('${n['desc'] ?? ''}'), rssi: rssi, dom: 'ble');
      }
      final alias = '${mesh.store.droneMeta[mesh.store.droneHome(mac)]?['alias'] ?? ''}';
      final label = [alias, '${n['desc'] ?? ''}', '${n['id'] ?? ''}'].firstWhere((x) => x.isNotEmpty, orElse: () => mac);
      return CardDet(ts: ts, node: node, mac: mac, type: 'RID', desc: 'DRONE $label', rssi: rssi, dom: n['src'] == 'ble' ? 'ble' : 'wifi', drone: n);
    }
    return CardDet(
      ts: ts,
      node: node,
      mac: mac,
      type: '${j['type'] ?? ''}'.toUpperCase(),
      alias: '${j['alias'] ?? ''}',
      match: '${j['match'] ?? ''}',
      desc: _plainDesc('${j['desc'] ?? ''}'),
      rssi: rssi,
      dom: j['dom'] == 'wifi' ? 'wifi' : 'ble',
      lat: _num(j['lat'], lo: -90, hi: 90),
      lon: _num(j['lon'], lo: -180, hi: 180),
    );
  }

  /// The catch-up's rows into the store, a batch at a time, one batch after another.
  Future<void> _drain(LocalMesh mesh) async {
    while (_past.isNotEmpty) {
      final rows = List.of(_past);
      _past.clear();
      try {
        _pastTaken += await _ingest(mesh, rows, source: 'recon');
      } catch (e) {
        debugPrint('recon sync: $e');
      }
    }
  }

  /// The catches the Recon kept that the app does not have (`det since`, as often as holes are
  /// left); how many it took, and whether the app now has every catch of this boot.
  Future<(int, bool)> _catches(LocalMesh mesh, bool Function() gone) async {
    final boot = _boot = board.detBoot;
    det.tlm(boot, board.detSeq, _now());
    _pastTaken = 0;
    final until = _now() + 600; // a full log over a slow link takes a couple of minutes
    while (!gone() && _now() < until) {
      _ask(mesh);
      final m = det.marks[boot];
      if (det.asked.isEmpty && (m == null || m.hole() == null)) break;
      if (det.asked.isEmpty && det.misses >= 3) break; // no answer, three times: the next TLM asks again
      await Future<void>.delayed(const Duration(milliseconds: 100));
    }
    while (_draining != null) {
      await _draining;
    }
    await _save();
    final m = det.marks[boot];
    return (_pastTaken, !gone() && det.asked.isEmpty && m != null && m.hole() == null && m.lost == 0);
  }

  /// The Recon's names (`alias list`) into the app's, quietly (no toast a name). A name the app
  /// does not have is taken; one the person cleared ('' in the store) never comes back; where
  /// both have a name and they differ, the Recon's is taken only when it was renamed there since
  /// the app last heard its name (on its screen while nothing was linked), else the app's stands.
  /// How many it took.
  Future<int> _aliases(LocalMesh mesh, bool Function() gone) async {
    final end = _aliasEnd;
    if (end == null) return 0;
    final n = await end.future.timeout(const Duration(seconds: 20), onTimeout: () => -1);
    _aliasEnd = null;
    if (n < 0 || gone() || mesh.selfId.isEmpty) return 0;
    final seen = ((_aliasSeen[mesh.selfId] as Map?) ?? {}).cast<String, dynamic>();
    final st = mesh.store;
    var took = 0;
    for (final e in _aliasList.entries) {
      final mac = e.key, name = e.value;
      final was = seen[mac] as String?;
      seen[mac] = name;
      if (name.isEmpty) continue;
      final have = st.aliases[mac];
      if (have == name || have == '') continue; // the same, or cleared on purpose
      if (have != null && (was == null || was == name)) continue; // the app's own name stands
      st.aliases[mac] = name;
      took++;
    }
    _aliasSeen[mesh.selfId] = seen;
    await _save();
    if (took > 0) {
      st.dirty();
      mesh.m.ingestAliases({for (final e in st.aliases.entries) e.key: e.value}, fromDash: false);
    }
    return took;
  }

  // ------------------------------------------------------------ the card

  /// Sends [line] and waits (up to [wait]) for the answer that moves [stamp]; false when
  /// none came.
  Future<bool> _askFor(String line, double Function() stamp, bool Function() gone, {Duration wait = const Duration(seconds: 6)}) async {
    final before = stamp();
    if (!await board.sendQuiet(line)) return false;
    final until = timeNow().add(wait);
    while (stamp() == before) {
      if (gone() || timeNow().isAfter(until)) return false;
      await Future<void>.delayed(const Duration(milliseconds: 100));
    }
    return true;
  }

  /// The catches on the card the app did not have; how many it took. [covered]: the Recon's
  /// memory gave every catch of this boot, so the session being written is not fetched (it
  /// counts as taken up to its end now; what it gains after comes live, or after a reboot as a
  /// past session from there).
  Future<int> _card(LocalMesh mesh, bool Function() gone, {bool covered = false}) async {
    final ctl = board.ctl;
    if (!await _askFor('log', () => ctl.logStTs, gone)) return 0;
    final card = '${ctl.logSt['card'] ?? ''}';
    if (card != 'ok' && card != 'full') return 0; // none in, not read yet, failed, ejected
    final p = await SharedPreferences.getInstance();
    Map<String, dynamic> all;
    try {
      all = (jsonDecode(p.getString(_prefsKey) ?? '{}') as Map).cast<String, dynamic>();
    } catch (_) {
      all = {};
    }
    final id = mesh.selfId.isNotEmpty ? mesh.selfId : mesh.link.name;
    final mine = ((all[id] as Map?) ?? {}).cast<String, dynamic>();
    Future<void> save() async {
      all[id] = mine;
      await p.setString(_prefsKey, jsonEncode(all));
    }

    // the same session as last time, with every one before it taken: only its file, from
    // where it stopped (no listing: a Recon starts a session each boot, hundreds in time)
    final cur = '${ctl.logSt['session'] ?? ''}';
    final known = cur.isNotEmpty && mine['_now'] == cur && mine['_past'] == true;
    final List<String> sessions;
    final String now;
    if (known) {
      sessions = [cur];
      now = cur;
    } else {
      if (!await _askFor('logfiles', () => ctl.logFilesTs, gone, wait: const Duration(seconds: 20))) return 0;
      sessions = ctl.logSessions.where((s) => s.startsWith('log/')).toList()..sort();
      if (sessions.isEmpty) return 0;
      now = ctl.logNow.isNotEmpty ? ctl.logNow : (cur.isNotEmpty ? cur : sessions.last);
    }

    var n = 0, past = true;
    for (final sess in sessions.reversed) {
      if (gone()) {
        past = false;
        break;
      }
      final name = '$sess/detections.csv';
      final had = ((mine[name] as Map?) ?? const {}).cast<String, dynamic>();
      if (had['done'] == true && sess != now) continue; // a past session, taken whole
      var off = (had['off'] as num?)?.toInt() ?? 0;
      // the listing's size, when this run listed (an older one is out of date)
      final listed = known ? null : ctl.logFiles.where((f) => f.name == name).firstOrNull;
      if (listed != null && listed.size < off) off = 0; // another card, or the file began again
      if (covered && sess == now) {
        final size = listed?.size ?? await _size(name, gone);
        if (size != null && size != off) {
          mine[name] = {'off': size};
          await save();
        }
        continue;
      }
      if (listed != null && listed.size == off) continue; // nothing new
      final r = await _take(mesh, sess, name, off, gone, (o) async {
        mine[name] = {'off': o};
        await save();
      });
      n += r.$2;
      if (sess != now) {
        if (r.$3) {
          mine[name] = {'off': r.$1, 'done': true};
          await save();
        } else {
          past = false;
        }
      }
    }
    if (!known && past) {
      mine['_now'] = now;
      mine['_past'] = true;
      await save();
    }
    return n;
  }

  /// [name]'s size on the card now, read by a fetch from past its end (the Recon answers with
  /// the size and no bytes); 0 when it is not there, null when that could not be read.
  Future<int?> _size(String name, bool Function() gone) async {
    final ctl = board.ctl;
    while (ctl.dl != null) {
      await Future<void>.delayed(const Duration(seconds: 1));
      if (gone()) return null;
    }
    var size = -1;
    try {
      await ctl.download(name, board.sendQuiet, chunk: chunk, from: 0x7FFFFFFF, max: 1, progress: (d) => size = d.size);
    } on StateError catch (e) {
      if ('$e'.contains('no such file')) return 0;
      return null;
    }
    return size < 0 ? null : size;
  }

  /// Takes [name] from [off]: the catches new to the app go in. Returns where it stopped,
  /// how many it took, and whether it reached the file's end (or the file is not there).
  Future<(int, int, bool)> _take(LocalMesh mesh, String sess, String name, int off, bool Function() gone, Future<void> Function(int) mark) async {
    final ctl = board.ctl;
    var cols = cardDetCols;
    var done = off, fetched = off, n = 0;
    var carry = <int>[];
    var again = false;
    while (!gone()) {
      // a download the person started goes first
      while (ctl.dl != null) {
        await Future<void>.delayed(const Duration(seconds: 1));
        if (gone()) return (done, n, false);
      }
      var size = 0;
      final Uint8List bytes;
      try {
        bytes = await ctl.download(name, board.sendQuiet, chunk: chunk, from: fetched, max: chunk, progress: (d) => size = d.size);
      } on StateError catch (e) {
        if ('$e'.contains('no such file')) return (done, n, true); // nothing caught that session
        rethrow;
      }
      if (size < fetched && !again) {
        // shorter than what was taken: another card, or the file began again
        again = true;
        done = fetched = 0;
        carry = [];
        continue;
      }
      fetched += bytes.length;
      final data = [...carry, ...bytes];
      final nl = data.lastIndexOf(10);
      if (nl >= 0) {
        final rows = <CardDet>[];
        var clockless = false;
        for (final line in utf8.decode(data.sublist(0, nl), allowMalformed: true).split('\n')) {
          final l = line.trimRight();
          if (l.isEmpty) continue;
          if (l.startsWith('utc,')) {
            cols = l.split(',');
            continue;
          }
          final r = await _row(csvFields(l), cols, sess, gone);
          if (r == null) {
            clockless = clockless || l.startsWith(',');
            continue;
          }
          rows.add(r);
        }
        if (clockless) debugPrint('recon sync: rows in $sess with no time left out');
        n += await _ingest(mesh, rows);
        done += nl + 1;
        carry = data.sublist(nl + 1);
        await mark(done);
      } else {
        carry = data;
      }
      if (bytes.isEmpty || fetched >= size) return (done, n, true);
      await Future<void>.delayed(gap);
    }
    return (done, n, false);
  }

  final _clocks = <String, (double, int)?>{};

  /// A catch on the card; null when it is not one ("update" is the same device heard again,
  /// not a new catch) or has no time.
  Future<CardDet?> _row(List<String> f, List<String> cols, String sess, bool Function() gone) async {
    String v(String k) {
      final i = cols.indexOf(k);
      return i >= 0 && i < f.length ? f[i].trim() : '';
    }

    if (v('event') != 'new') return null;
    final mac = v('mac').toUpperCase();
    if (mac.isEmpty) return null;
    double? ts;
    final utc = v('utc');
    if (utc.isNotEmpty) {
      ts = (DateTime.tryParse(utc)?.millisecondsSinceEpoch ?? -1) / 1000;
      if (ts < 0) ts = null;
    } else {
      // before the Recon had the time: placed by its clock row (events.csv), when it has one
      final up = int.tryParse(v('up_ms'));
      final c = await _clock(sess, gone);
      if (up != null && c != null) ts = c.$1 + (up - c.$2) / 1000;
    }
    if (ts == null) return null;
    final band = v('band');
    return CardDet(
      ts: ts,
      node: v('node').toUpperCase(),
      mac: mac,
      type: v('type').toUpperCase(),
      alias: v('alias'),
      match: v('match'),
      desc: _plainDesc(v('desc')),
      rssi: int.tryParse(v('rssi')),
      dom: band == 'wifi' ? 'wifi' : 'ble',
      lat: double.tryParse(v('lat')),
      lon: double.tryParse(v('lon')),
    );
  }

  /// When [sess]'s clock was set ("clock" in its events.csv): the UTC time and the ms since
  /// boot then. Null when it never was.
  Future<(double, int)?> _clock(String sess, bool Function() gone) async {
    if (_clocks.containsKey(sess)) return _clocks[sess];
    (double, int)? c;
    try {
      while (board.ctl.dl != null && !gone()) {
        await Future<void>.delayed(const Duration(seconds: 1));
      }
      final b = await board.ctl.download('$sess/events.csv', board.sendQuiet, chunk: chunk, max: 4 * chunk);
      for (final l in utf8.decode(b, allowMalformed: true).split('\n')) {
        final f = csvFields(l.trimRight());
        if (f.length < 3 || f[2] != 'clock' || f[0].isEmpty) continue;
        final t = DateTime.tryParse(f[0]);
        final up = int.tryParse(f[1]);
        if (t != null && up != null) {
          c = (t.millisecondsSinceEpoch / 1000, up);
          break;
        }
      }
    } catch (_) {}
    return _clocks[sess] = c;
  }

  /// Puts the catches the app did not have into its store and the Feed; how many. A drone's
  /// report goes into its track and record whether or not its catch was had.
  Future<int> _ingest(LocalMesh mesh, List<CardDet> rows, {String source = 'card'}) async {
    if (rows.isEmpty) return 0;
    final st = mesh.store;
    final lo = rows.map((r) => r.ts).reduce(math.min) - 12, hi = rows.map((r) => r.ts).reduce(math.max) + 12;
    // what the app has of that time: a catch it had live is on the card too (its time is when
    // its line came, a few seconds after the card's on a busy link)
    final have = <String, List<(double, String, String)>>{};
    for (final d in await st.detsBetween(lo, hi)) {
      (have['${d['mac']}'.toUpperCase()] ??= []).add((((d['ts'] as num?) ?? 0).toDouble(), '${d['node'] ?? ''}'.toUpperCase(), '${d['type'] ?? ''}'.toUpperCase()));
    }
    final self = mesh.selfId.toUpperCase();
    bool had(CardDet r) => (have[r.mac] ?? const []).any(
      (h) => (h.$1 - r.ts).abs() < 10 && h.$3 == r.type && (h.$2 == r.node || ((h.$2 == 'HOME' || h.$2 == 'LOCAL' || h.$2.isEmpty) && r.node == self)),
    );
    final out = <Map<String, dynamic>>[];
    var drones = false;
    for (final r in rows) {
      var dr = r.drone;
      // kept under its drone's own address when it came on one of its other radios
      // (drone_links.dart): the drone's track and record take it, the Feed has the address heard
      var home = r.mac;
      if (dr != null) {
        final src = '${dr['src'] ?? ''}';
        home = mesh.droneHomeFor(r.mac, '${dr['id'] ?? ''}', dr['idt'], src, r.ts);
        if (home != r.mac) {
          st.droneLink(home, r.mac, src, r.ts);
          dr = Map.of(dr)..remove('src');
        }
      }
      if (dr != null && st.importDroneReport(home, r.ts, dr)) {
        drones = true;
        onPastDrone?.call(Drone({...dr, 'mac': home, 'last': r.ts, 'alias': st.droneMeta[home]?['alias'] ?? ''}));
      }
      // already here, or a Foxhunter's echo of its target (hunt_echo.dart: no detection)
      if (had(r) || isHuntEcho(r.desc)) continue;
      st.intel(r.mac, r.ts, dom: r.dom, type: r.type, descr: r.desc, name: '', node: r.node, rssi: r.rssi, live: false);
      final row = <String, dynamic>{
        'id': 0,
        'ts': r.ts,
        'node': r.node,
        'mac': r.mac,
        'alias': st.aliases[r.mac] ?? r.alias,
        'rssi': r.rssi,
        'type': r.type,
        'match': r.match,
        'descr': r.desc,
        'dom': r.dom,
        'source': source,
        'name': '',
        'group': st.groupName(r.mac),
        'is_new': false,
        'seen_by': const [],
        'closest': '',
        'lat': ?r.lat,
        'lon': ?r.lon,
      };
      st.importDet(row, r.ts);
      (have[r.mac] ??= []).add((r.ts, r.node, r.type)); // a catch twice is taken once
      out.add(row);
    }
    if (out.isNotEmpty) {
      mesh.m.ingestPast(out);
      st.dirty();
      await mesh.fetchStats();
    }
    if (drones) await mesh.fetchDroneWindow();
    return out.length;
  }
}
