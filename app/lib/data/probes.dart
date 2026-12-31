// Probe requests: every device that asked for a Wi-Fi network by name, and the names it
// asked for, kept on the phone (like the wardrives). They come as PROBE lines from the board's
// probe gate (firmware probe_gate.h: a device's first ask for a network at once, the same ask
// once a minute): a Recon's C5 scanner in every role, an OUI SPY's own radio while no capture
// runs. A capture's (PKT, "t":"probe-req") go past its line budget through the same gate. A
// Recon before the gate sent its C5 survey's (C5DEV lines, kind "probe", a device once a
// minute); one with it still prints those on USB, the raw survey for tools, so once a PROBE line
// has come on a console its C5DEV lines are not taken again.
//   PROBE {"mac","rssi","ch","band"[,"ssid"]}
//   PKT {"r":"w2|w5","ch","rssi","t":"probe-req","sa","ssid",...}
//   C5DEV {"t":"wifi","mac","rssi","ch","band","kind":"probe"[,"ssid"]}
// Each one heard also goes on the live list ([ProbeLive]: the wardrive's live probes), every
// one since the app started, newest last, and its device on the list of devices heard probing
// (the hunt's Probes, each device once at its newest).
// Every device is kept, however many: there is no cap. On the phone the database is
// probes.json (every device as of the last full save) and probes.log (a line for each device
// that changed since). Reading it back, a log line wins over what came before when its count
// of probes is at least as high, so a line older than the full save changes nothing. A save
// appends only what changed; once the log outgrows the full save, everything is written again
// (a slice at a time, so the screen keeps drawing) and the log starts over. So a save costs
// what moved, not the size of the database, and the reading is done off the screen's thread.
import 'dart:async';
import 'dart:collection';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';

import 'backend.dart';
import 'fox_probe.dart' show probeSame;
import 'lookup.dart';
import 'public_files.dart' show appOwnDir;
import 'steady.dart';

class ProbeDev {
  ProbeDev(this.mac);
  final String mac;
  double first = 0, last = 0;
  int count = 0;
  int? rssi; // the strongest heard

  // made with the first name it asks for: most devices never ask for one by name, and a
  // database of any size holds only what they did ask for
  Map<String, int>? _ssids;
  Map<String, double>? _ssidLast;

  /// The names it asked for, with how many times (empty when it never named one).
  Map<String, int> get ssids => _ssids ?? const {};

  /// When it last asked for each name.
  Map<String, double> get ssidLast => _ssidLast ?? const {};

  /// It asked for [ssid] at [ts].
  void _asked(String ssid, double ts) {
    final s = _ssids ??= {};
    s[ssid] = (s[ssid] ?? 0) + 1;
    (_ssidLast ??= {})[ssid] = ts;
  }

  /// The bands it was heard asking on: [band24] and [band5] (the C5's line says which, or
  /// its channel does).
  int bands = 0;
  static const band24 = 1, band5 = 2;

  /// A randomised (locally administered) address: a phone hiding its real one.
  bool get random => mac.length >= 2 && (int.tryParse(mac.substring(0, 2), radix: 16) ?? 0) & 2 != 0;

  /// The search ([q] in lower case, '' for all): its MAC, a name it asked for or its maker
  /// (the registered owner of its MAC's prefix) has it.
  bool matches(String q) => q.isEmpty || '$mac ${ssids.keys.join(' ')} ${Lookup.I.vendor(mac) ?? ''}'.toLowerCase().contains(q);

  Map<String, dynamic> toJson() => {
    'mac': mac,
    'first': first,
    'last': last,
    'count': count,
    'rssi': rssi,
    if (_ssids != null) 'ssids': _ssids,
    if (_ssidLast != null) 'ssidLast': _ssidLast,
    if (bands != 0) 'bands': bands,
  };

  static ProbeDev fromJson(Map<String, dynamic> j) {
    final d = ProbeDev('${j['mac']}')
      ..first = (j['first'] as num?)?.toDouble() ?? 0
      ..last = (j['last'] as num?)?.toDouble() ?? 0
      ..count = (j['count'] as num?)?.toInt() ?? 0
      ..rssi = (j['rssi'] as num?)?.toInt()
      ..bands = (j['bands'] as num?)?.toInt() ?? 0;
    final s = j['ssids'], l = j['ssidLast'];
    if (s is Map && s.isNotEmpty) d._ssids = {for (final e in s.entries) '${e.key}': (e.value as num).toInt()};
    if (l is Map && l.isNotEmpty) d._ssidLast = {for (final e in l.entries) '${e.key}': (e.value as num).toDouble()};
    return d;
  }
}

/// One probe request as it came in: who asked ([mac], as the database keys it), for which
/// network ([ssid]; '' a wildcard ask, any network), how loud, on which channel (0 when the
/// line did not say) and band ([ProbeDev.band24], [ProbeDev.band5], 0 not known), and when.
class ProbeHeard {
  const ProbeHeard(this.mac, this.ssid, this.rssi, this.ch, this.band, this.ts, {String? raw}) : _raw = raw;
  final String mac, ssid;
  final int? rssi;
  final int ch, band;
  final double ts;
  final String? _raw;

  /// It asked for any network, none by name.
  bool get wildcard => ssid.isEmpty;

  /// The network's name exactly as the line had it (a space at either end kept, which [ssid]
  /// trims off): what a probe hunt hunts (fox_probe.dart).
  String get name => _raw ?? ssid;
}

/// A device heard probing since the app started ([ProbeLive.askers]): its newest probe request
/// ([last]), how many it sent, and every network it asked for by name, the newest ask first.
class ProbeAsker {
  ProbeAsker(this.last);

  /// Its newest probe request: its signal, band and channel, and when, as heard last.
  ProbeHeard last;
  String get mac => last.mac;

  /// The probe requests it sent.
  int count = 0;

  // by name, the newest ask last (an ask again moves to the end)
  final _nets = <String>{};

  /// The networks it asked for by name, the newest ask first; empty when it only ever asked
  /// for any network.
  List<String> get nets => _nets.toList(growable: false).reversed.toList(growable: false);

  void _heard(ProbeHeard h) {
    last = h;
    count++;
    if (!h.wildcard) {
      _nets
        ..remove(h.ssid)
        ..add(h.ssid);
    }
  }
}

/// Every probe request heard since the app started, as it came: [all] of them, however many
/// (never cut), newest last, and the ones that named a network ([named]) or asked for any
/// ([wildcard]) apart, so a view of either is ready as it is. Each device among them is kept
/// once too ([askers], the hunt's Probes), and the networks asked for are counted as they come.
/// Listeners hear of new ones within [_every] (a burst drawn once), never more often.
class ProbeLive extends ChangeNotifier {
  final all = <ProbeHeard>[];
  final named = <ProbeHeard>[];
  final wildcard = <ProbeHeard>[];
  final _nets = <String>{};

  // every device heard probing, by MAC, the one heard last at the end (one heard again moves
  // there): newest first is this backwards, ready as it is however many there are
  final _askers = <String, ProbeAsker>{};

  /// The devices among them, and the networks asked for by name.
  int get devices => _askers.length;
  int get networks => _nets.length;

  /// Goes up with every probe request and every clear: what is worked out from the list is
  /// worked out again only when it moved.
  int rev = 0;

  /// Every device heard probing, the one heard last first: all of them, however many.
  List<ProbeAsker> askers() {
    final v = _askers.values.toList(growable: false);
    final n = v.length;
    return List.generate(n, (i) => v[n - 1 - i], growable: false);
  }

  /// The device with [mac] ("AA:BB:CC:DD:EE:FF") as heard probing, null when it was not.
  ProbeAsker? asker(String mac) => _askers[mac.toUpperCase()];

  static const _every = Duration(milliseconds: 120);
  Timer? _ping;

  void add(ProbeHeard h) {
    all.add(h);
    (h.wildcard ? wildcard : named).add(h);
    if (!h.wildcard) _nets.add(h.ssid);
    final a = _askers.remove(h.mac) ?? ProbeAsker(h);
    _askers[h.mac] = a.._heard(h);
    rev++;
    _ping ??= Timer(_every, () {
      _ping = null;
      notifyListeners();
    });
  }

  /// The newest ask for the network [name] at [since] or later (s), null with none: the live
  /// list's reading of the device a probe hunt hunts (FIND IT's, with no hunt on the board).
  ProbeHeard? lastAsk(String name, {double since = 0}) {
    if (name.isEmpty) return null;
    final n = utf8.encode(name).length;
    for (var i = named.length - 1; i >= 0 && named[i].ts >= since; i--) {
      final h = named[i], s = h.name;
      // (a line's name is printable ASCII: one as long as the name's bytes may be it)
      if (s == name || (s.length == n && probeSame(name, s))) return h;
    }
    return null;
  }

  /// How many came within [s] seconds before [now] (the newest are last: counted from the end).
  int within(double now, [double s = 60]) {
    var n = 0;
    for (var i = all.length - 1; i >= 0 && all[i].ts >= now - s; i--) {
      n++;
    }
    return n;
  }

  void clear() {
    all.clear();
    named.clear();
    wildcard.clear();
    _askers.clear();
    _nets.clear();
    rev++;
    notifyListeners();
  }
}

class Probes extends ChangeNotifier {
  Probes({this.persist = true, this.dir});
  static final I = Probes();
  final bool persist;

  /// Every probe request heard since the app started, as it came (the wardrive's live probes).
  final live = ProbeLive();

  /// Where the database is kept: the app's documents folder unless a test gives one.
  final Directory? dir;

  /// The log is written into the full save once it is bigger than the full save and than
  /// this (bytes).
  @visibleForTesting
  static int logFloor = 256 * 1024;

  /// Every device that asked, by MAC: all of them, however many.
  final devices = <String, ProbeDev>{};
  int total = 0; // probes taken in since launch

  /// How many devices asked for a network by name.
  int get named => _named;
  int _named = 0;

  /// How many network names were asked for.
  int get networks => _netDevs.length;
  final _netDevs = <String, int>{}; // name -> devices asking for it, kept as probes come in
  final _netLast = <String, double>{}; // name -> when it was last asked for
  // name -> its spelling as heard where that had a space at either end (the name trims them off):
  // what a probe hunt of it hunts
  final _rawOf = <String, String>{};
  List<({String name, double last, int devices})>? _recent;
  int _recentRev = -1;

  /// Goes up with every change: what is worked out from the devices (the rankings) is
  /// worked out again only when it moved.
  int rev = 0;

  StreamSubscription<ConsoleLine>? _sub;
  Console? _console;
  bool _gated = false; // a PROBE line came on this console: its C5DEV probe lines are the raw copy
  Timer? _ping, _save;
  Future<void>? _loading, _saving;
  final _dirty = <String>{}; // MACs changed since the last save
  bool _wipe = false; // cleared: the saved database goes too, at the next save
  int _gen = 0; // goes up with every clear: a read started before one is dropped
  int _fullBytes = 0, _logBytes = 0;

  /// Follows the board on the phone's console ([c] null: none).
  void attach(Console? c) {
    if (identical(c, _console)) return;
    _sub?.cancel();
    _sub = null;
    _console = c;
    _gated = false; // another board: what it sends is learned again
    if (c == null) return;
    load().then((_) {
      if (identical(c, _console)) _sub = c.stream.listen((l) => line(l.line, ts: l.ts));
    });
  }

  /// One console line; true when it was a probe request.
  bool line(String raw, {double? ts}) {
    final l = raw.trimLeft();
    Map<String, dynamic>? j;
    String mac = '', ssid = '';
    var gate = false;
    if (l.startsWith('C5DEV ') && l.contains('"probe"')) {
      // a board with the probe gate sends its every probe request as a PROBE line: its survey's
      // C5DEV lines (on USB) are the raw copy, never counted twice
      if (_gated) return false;
      j = _json(l.substring(6));
      if (j == null || j['kind'] != 'probe') return false;
      mac = '${j['mac'] ?? ''}';
    } else if (l.startsWith('PKT ') && l.contains('"probe-req"')) {
      j = _json(l.substring(4));
      if (j == null || j['t'] != 'probe-req') return false;
      mac = '${j['sa'] ?? ''}';
    } else if (l.startsWith('PROBE ')) {
      j = _json(l.substring(6));
      if (j == null) return false;
      mac = '${j['mac'] ?? ''}';
      gate = true;
    } else {
      return false;
    }
    mac = mac.toUpperCase();
    if (mac.length != 17) return false;
    if (gate) _gated = true;
    final spelt = j['ssid'] is String ? j['ssid'] as String : '';
    ssid = spelt.trim();
    add(mac, ssid, (j['rssi'] as num?)?.toInt(), ts ?? clockNow(), band: _band(j), ch: (j['ch'] as num?)?.toInt() ?? 0, raw: spelt);
    return true;
  }

  /// The band a probe was heard on: the C5's "band" ("2g", "5g"), the capture's radio ("w2",
  /// "w5"), else its channel; 0 when the line says nothing of it.
  static int _band(Map<String, dynamic> j) {
    final b = '${j['band'] ?? j['r'] ?? ''}';
    if (b == '5g' || b == 'w5') return ProbeDev.band5;
    if (b == '2g' || b == 'w2') return ProbeDev.band24;
    final ch = (j['ch'] as num?)?.toInt() ?? 0;
    return ch <= 0 ? 0 : (ch <= 14 ? ProbeDev.band24 : ProbeDev.band5);
  }

  /// A probe request heard: into its device and onto the live list ([ch]: its channel, 0 not
  /// known; [raw]: the name as the line had it, when that had a space at either end).
  void add(String mac, String ssid, int? rssi, double ts, {int band = 0, int ch = 0, String? raw}) {
    final d = devices.putIfAbsent(mac, () => ProbeDev(mac)..first = ts);
    final spelt = ssid.isNotEmpty && raw != null && raw != ssid ? raw : null;
    live.add(ProbeHeard(d.mac, ssid, rssi, ch, band, ts, raw: spelt));
    d.first = d.first == 0 ? ts : math.min(d.first, ts);
    d.last = math.max(d.last, ts);
    d.count++;
    d.bands |= band;
    if (rssi != null && (d.rssi == null || rssi > d.rssi!)) d.rssi = rssi;
    if (ssid.isNotEmpty) {
      if (d.ssids.isEmpty) _named++;
      if (!d.ssids.containsKey(ssid)) _netDevs[ssid] = (_netDevs[ssid] ?? 0) + 1;
      d._asked(ssid, ts);
      _netLast[ssid] = math.max(_netLast[ssid] ?? 0, ts);
      if (spelt != null) _rawOf[ssid] = spelt;
    }
    total++;
    _dirty.add(d.mac);
    _changed();
  }

  /// Every network name asked for, with how many devices asked for it.
  Map<String, int> ssidDevices() => UnmodifiableMapView(_netDevs);

  /// The network [ssid] (as the database names it) spelt as it was heard: with the space at
  /// either end it had, which the database trims off; what a probe hunt of it hunts.
  String spelling(String ssid) => _rawOf[ssid] ?? ssid;

  /// Every network asked for by name, the most recently asked first: its name as heard (what a
  /// probe hunt of it hunts), when it was last asked for, and by how many devices. Worked out
  /// again only when the database moved.
  List<({String name, double last, int devices})> recentNetworks() {
    final had = _recent;
    if (had != null && _recentRev == rev) return had;
    final out = [for (final e in _netLast.entries) (name: _rawOf[e.key] ?? e.key, last: e.value, devices: _netDevs[e.key] ?? 0)]
      ..sort((a, b) => b.last.compareTo(a.last));
    _recentRev = rev;
    return _recent = List.unmodifiable(out);
  }

  /// The counts worked out again from every device (after a read).
  void _recount() {
    _netDevs.clear();
    _netLast.clear();
    _named = 0;
    for (final d in devices.values) {
      if (d.ssids.isEmpty) continue;
      _named++;
      for (final s in d.ssids.keys) {
        _netDevs[s] = (_netDevs[s] ?? 0) + 1;
        _netLast[s] = math.max(_netLast[s] ?? 0, d.ssidLast[s] ?? d.last);
      }
    }
  }

  /// Every device goes, here and on the phone, and the live list with them.
  void clear() {
    devices.clear();
    _dirty.clear();
    _netDevs.clear();
    _netLast.clear();
    _rawOf.clear();
    _named = 0;
    total = 0;
    live.clear();
    _gen++;
    _wipe = true;
    _loading ??= Future<void>.value(); // nothing left to read
    _changed();
    flush();
  }

  void _changed() {
    rev++;
    _ping ??= Timer(const Duration(milliseconds: 300), () {
      _ping = null;
      notifyListeners();
    });
    if (persist) _save ??= Timer(const Duration(seconds: 30), flush);
  }

  Future<(File, File)> _files() async {
    final d = (dir ?? await appOwnDir()).path;
    return (File('$d/probes.json'), File('$d/probes.log'));
  }

  /// The saved database, read once (off the screen's thread).
  Future<void> load() => _loading ??= _load();

  Future<void> _load() async {
    if (!persist) return;
    final gen = _gen;
    try {
      final (f, lg) = await _files();
      final r = await compute(_read, (f.path, lg.path));
      if (gen != _gen) return; // cleared meanwhile: what was read goes with it
      for (final d in r.devs.values) {
        devices.putIfAbsent(d.mac, () => d);
      }
      _fullBytes = r.full;
      _logBytes = r.log;
      _recount();
      rev++;
      notifyListeners();
    } catch (_) {}
  }

  /// Saves what changed, one save after another: appended to the log, or everything again
  /// once the log outgrows the full save.
  Future<void> flush() {
    _save?.cancel();
    _save = null;
    if (!persist) return Future<void>.value();
    return _saving = (_saving ?? Future<void>.value()).then((_) => _flush()).catchError((_) {});
  }

  Future<void> _flush() async {
    await load(); // never write over a database not read yet
    final (f, lg) = await _files();
    if (_wipe) {
      _wipe = false;
      if (await lg.exists()) await lg.delete();
      if (await f.exists()) await f.delete();
      _fullBytes = _logBytes = 0;
    }
    final has = await f.exists();
    if (has && _dirty.isEmpty) return;
    if (!has || _logBytes > math.max(_fullBytes, logFloor)) {
      await _writeAll(f);
      if (await lg.exists()) await lg.delete();
      _logBytes = 0;
      return;
    }
    final batch = _dirty.toList(growable: false);
    _dirty.clear();
    final b = StringBuffer();
    for (final m in batch) {
      final d = devices[m];
      if (d != null) {
        b
          ..write(jsonEncode(d.toJson()))
          ..write('\n');
      }
    }
    final s = b.toString();
    try {
      await lg.writeAsString(s, mode: FileMode.append, flush: true);
    } catch (_) {
      _dirty.addAll(batch); // saved next time
      rethrow;
    }
    _logBytes += s.length;
  }

  /// Every device written again, a slice at a time so the screen keeps drawing; what changes
  /// meanwhile goes in the next save's log.
  Future<void> _writeAll(File f) async {
    final all = devices.values.toList(growable: false);
    _dirty.clear();
    final tmp = File('${f.path}.tmp');
    var n = 0;
    try {
      final out = tmp.openWrite();
      try {
        final b = StringBuffer('{"devices":[');
        void slice() {
          final s = b.toString();
          b.clear();
          n += s.length;
          out.write(s);
        }

        for (var i = 0; i < all.length; i++) {
          if (i > 0) b.write(',');
          b.write(jsonEncode(all[i].toJson()));
          if (i % 2000 == 1999) {
            slice();
            await Future<void>.delayed(Duration.zero);
          }
        }
        b.write(']}');
        slice();
        await out.flush();
      } finally {
        await out.close();
      }
      await tmp.writeAsBytes(const [], mode: FileMode.append, flush: true); // (onto the disk to its end first)
      await tmp.rename(f.path);
    } catch (_) {
      _dirty.addAll([for (final d in all) d.mac]); // saved next time
      rethrow;
    }
    _fullBytes = n;
  }

  static Map<String, dynamic>? _json(String s) {
    try {
      final j = jsonDecode(s);
      return j is Map ? j.cast<String, dynamic>() : null;
    } catch (_) {
      return null;
    }
  }
}

/// The saved database, read off the screen's thread: the full save, then the log over it (a
/// line wins when its count of probes is at least as high; a line cut short is skipped).
({Map<String, ProbeDev> devs, int full, int log}) _read((String, String) paths) {
  final devs = <String, ProbeDev>{};
  var full = 0, log = 0;
  String text(File f) => utf8.decode(f.readAsBytesSync(), allowMalformed: true);
  final f = File(paths.$1);
  if (f.existsSync()) {
    final s = text(f);
    full = s.length;
    try {
      final j = jsonDecode(s);
      for (final r in (j is Map ? j['devices'] as List? : null) ?? const []) {
        if (r is Map) {
          final d = ProbeDev.fromJson(r.cast<String, dynamic>());
          devs[d.mac] = d;
        }
      }
    } catch (_) {}
  }
  final lg = File(paths.$2);
  if (lg.existsSync()) {
    final s = text(lg);
    log = s.length;
    for (final line in const LineSplitter().convert(s)) {
      if (line.isEmpty) continue;
      try {
        final r = jsonDecode(line);
        if (r is! Map) continue;
        final d = ProbeDev.fromJson(r.cast<String, dynamic>());
        final had = devs[d.mac];
        if (had == null || d.count >= had.count) devs[d.mac] = d;
      } catch (_) {} // cut short: the app stopped mid-save
    }
  }
  return (devs: devs, full: full, log: log);
}
