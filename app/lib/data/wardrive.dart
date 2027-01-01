import 'air_log.dart';
// Wardriving, WiGLE style: every access point and Bluetooth device a wardriver node heard
// (the `wardrive` firmware build prints "WD {json}" lines, src/wardrive.cpp), kept on the
// phone the way home-dashboard/wardrive.py keeps them on the dashboard.
//
// Per device (MAC + kind): name / SSID, security, channel, band, maker, the strongest signal
// and where it was heard (WiGLE places a device where it was loudest), first and last seen,
// sightings, and the wardrives it was heard in. Every positioned sighting is logged too, for
// the WiGLE CSV export. A line with no fix of its own takes the phone's GPS (a fix every
// 5 s while a wardriver is talking on a node on USB).
//
// Wardrives: the current one and the past ones, each saved on the phone with its own
// devices and sightings. Always on (the default): every WD line is recorded, a wardrive
// begins with the first line and ends after 30 min of quiet or when the source goes away.
// Sessions: nothing is recorded until Start; Stop ends it. Either way an ended wardrive is
// saved. With the home dashboard as the source its wardrives and devices are merged in
// (/api/wardrive), and the export comes from the dashboard's own WiGLE CSV.
//
// Kinds are open-ended: wifi and ble today; 5 GHz WiFi is a band of wifi, and a Zigbee
// (802.15.4) find slots in as kind 'zigbee' with band 'zigbee'.
//
// No gaps: a Recon keeps every WD line it makes, numbered (wd_replay.dart). What the phone
// missed while its link was down comes back as WDR lines, each placed where the phone was
// when the Recon heard it (the phone keeps its own track meanwhile, saved with the rest), and
// a line that comes twice is taken once.
//
// No caps: every device and every positioned sighting goes into the phone's database
// (macdb.dart, written about once a second, off the UI thread). Memory keeps what the
// screens show live: the devices heard lately ([Wardrive.devices], the most recent
// [Wardrive.keepHot]) and the running wardrive's. Lists, maps, counts and exports that reach
// further back ask the database ([Wardrive.query], [Wardrive.statsOf], [Wardrive.exportWigle]).
// With no database (a test, or a phone where it would not open) everything stays in memory
// and is saved as JSON, the way it always was.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:geolocator/geolocator.dart';
import 'package:http/http.dart' as http;
import 'package:path_provider/path_provider.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite/sqflite.dart';

import '../views/map_edit.dart' show locationAllowed, locationOk, phonePosition;
import '../views/map_glide.dart' show fixMotion, liveLocation;
import 'exp_flags.dart';
import 'gps_drift_filter.dart';
import 'gps_keep.dart';
import 'gps_guard.dart';
import 'backend.dart';
import 'dashboard.dart';
import 'kmz.dart';
import 'lookup.dart';
import 'secrets.dart';
import 'macdb.dart';
import 'public_files.dart';
import 'steady.dart';
import 'updater.dart' show appVersion;
import 'wd_keep.dart';
import 'wd_replay.dart';
import 'whole_file.dart';

part 'wardrive_db.dart';
part 'wd_exports.dart';
part 'wd_trip.dart';
part 'wd_map_set.dart';
part 'wd_miles.dart';
part 'wd_mirror.dart';


const wdSessionGapS = 1800.0;

/// When a wardrive began, as its name says it: the phone's local time, "Nov 13, 2026 14:05".
String wdStamp(double ts) {
  final t = DateTime.fromMillisecondsSinceEpoch((ts * 1000).round());
  const m = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];
  String two(int v) => v.toString().padLeft(2, '0');
  return '${m[t.month - 1]} ${t.day}, ${t.year} ${two(t.hour)}:${two(t.minute)}';
}

/// A position: latitude, longitude, accuracy in metres.
class WdFix {
  const WdFix(this.lat, this.lon, [this.acc, this.mps, this.crs]);
  final double lat, lon;
  final double? acc;

  /// The GPS's own speed (m/s) and heading (degrees from north) at the fix, when it gave them.
  final double? mps, crs;
}

/// How wardrives begin and end.
enum WdMode {
  /// Every WD line is recorded: a wardrive begins with the first line and ends after
  /// [wdSessionGapS] of quiet (or when the source goes away), then is saved.
  always,

  /// Nothing is recorded until the user starts a wardrive; stopping it saves it.
  sessions,
}

/// One wardrive: the one running, or a saved one. It keeps its own devices (as heard in
/// this run: its loudest place, its first and last time, its sightings) and its own
/// positioned sightings.
///
/// With the database, [devices] holds only the running wardrive's most recently heard ones
/// (a saved one's stay in the database) and [obs] none (each is written as it comes); the
/// counts are kept apart ([kinds], [nObs]). Without it both hold everything.
class WdSession {
  WdSession(this.id, this.start, {double? last, this.end, this.note = '', this.remote = false}) : last = last ?? start;
  final String id; // 'L3' on the phone, 'D12' on the dashboard

  /// When it began: a line caught up from before the first one it had moves it back.
  double start;
  double last;

  /// When it ended; null while it runs.
  double? end;
  String note;
  final bool remote;

  /// The wardriver nodes that reported in it (stable IDs).
  final nodes = <String>{};

  /// Its devices, kind|mac (with the database: the running one's heard lately).
  final devices = <String, WdDevice>{};

  /// Its positioned sightings, oldest first (with the database: none, they are written).
  final obs = <WdObs>[];

  /// Devices it heard that the phone had never heard before.
  int fresh = 0;

  /// With the database: its devices by kind and its sightings, counted as they are written.
  bool counted = false;
  final kinds = <String, int>{};
  int nObs = 0;

  bool get ended => end != null;
  double get duration => math.max(0, (end ?? last) - start);
  /// Its name: the note given it, else when it began ("Wardrive Nov 13, 2026 14:05"), so it
  /// is saved with a name of its own without asking for one first.
  String get label => note.isNotEmpty ? note : (remote ? 'Dashboard wardrive ${id.substring(1)}' : 'Wardrive ${wdStamp(start)}');
  int count(String kind) => counted ? (kinds[kind] ?? 0) : devices.values.where((d) => d.kind == kind).length;

  /// How far it drove, in metres: the length of its track ([WdMiles]; wd_miles.dart); null
  /// until that is measured.
  double? metres;

  /// How many devices it heard (every one, not only those in memory).
  int get size => counted ? kinds.values.fold(0, (a, b) => a + b) : devices.length;

  /// How many positioned sightings it kept.
  int get sightings => counted ? nObs : obs.length;
  int get placed => devices.values.where((d) => d.placed).length;

  Map<String, dynamic> toJson() => {
    'id': id,
    'start': start,
    'last': last,
    'end': ?end,
    'note': note,
    'remote': remote,
    'fresh': fresh,
    'metres': ?metres,
    'nodes': nodes.toList(),
    'devices': [for (final d in devices.values) d.toJson()],
    'obs': [for (final o in obs) o.toJson()],
  };

  static WdSession fromJson(Map<String, dynamic> j) {
    final s = WdSession('${j['id']}', _d(j['start']) ?? 0, last: _d(j['last']), end: _d(j['end']), note: '${j['note'] ?? ''}', remote: j['remote'] == true)
      ..fresh = _i(j['fresh']) ?? 0
      ..metres = _d(j['metres']);
    s.nodes.addAll([for (final n in (j['nodes'] as List? ?? const [])) '$n']);
    for (final d in (j['devices'] as List? ?? const [])) {
      final x = WdDevice.fromJson((d as Map).cast<String, dynamic>());
      s.devices[x.key] = x;
    }
    s.obs.addAll([for (final o in (j['obs'] as List? ?? const [])) WdObs.fromJson(o as List)]);
    return s;
  }
}

/// One positioned sighting (for the WiGLE export and a device's places).
class WdObs {
  WdObs(this.ts, this.mac, this.kind, this.rssi, this.lat, this.lon, this.acc, this.session, [this.node = '']);

  /// What WiGLE has of it from this phone, after an upload WiGLE took: 0 nothing yet; 1 sent;
  /// 2 not sent, as WiGLE's own app would not have kept it (no move, no louder: [WigleThin]).
  /// The next upload leaves out both. In the database, wd_obs.up (NULL for 0).
  int up = 0;
  final double ts;
  final String mac, kind;
  final int? rssi;
  final double lat, lon;
  final double? acc;
  final String session;

  /// The node whose wardriver heard it ('' in files from before nodes were kept).
  final String node;

  /// The same, at [ts] (the clock was put right since).
  WdObs at(double ts) => WdObs(ts, mac, kind, rssi, lat, lon, acc, session, node)..up = up;

  List<dynamic> toJson() => [ts, mac, kind, rssi, lat, lon, acc, session, if (node.isNotEmpty) node];
  static WdObs fromJson(List<dynamic> l) =>
      WdObs(_d(l[0]) ?? 0, '${l[1]}', '${l[2]}', _i(l[3]), _d(l[4]) ?? 0, _d(l[5]) ?? 0, _d(l[6]), '${l[7]}', l.length > 8 ? '${l[8]}' : '');
}

class WdDevice {
  WdDevice(this.mac, this.kind);
  final String mac, kind; // kind: wifi | ble | zigbee | whatever a later build sends

  /// When it last changed in memory, by a count (not a time): the maps take in every device
  /// that changed since they last looked ([WdMapSet]), however long ago it was heard (a
  /// remote wardriver's records come in late, with the times they were heard).
  int tick = ++_ticks;
  static int _ticks = 0;

  /// Changed now (see [tick]).
  void touched() => tick = ++_ticks;
  String band = ''; // '2.4' | '5' | 'ble' | 'zigbee'
  String name = ''; // SSID for wifi, advertised name for ble
  String sec = ''; // open | WEP | WPA | WPA2 | WPA3 | WPA2/WPA3
  String maker = '';
  String node = '';
  String std = '', cc = '';
  int? ch, rssi, mfr, app, tx, fl, rate;
  /// The signal of the latest sighting and when ([rssi] is the strongest, for the map):
  /// what a hunt follows, up and down as you walk.
  int? rssiNow;
  double rssiNowTs = 0;
  double? lat, lon, acc;
  double first = 0, last = 0;
  int seen = 0;
  bool rnd = false, hidden = false, wps = false;
  List<String> svc = [], vend = [];
  Set<String> sessions = {};

  /// Every node whose wardriver heard it (node ids; the console's own board by its id).
  Set<String> by = {};

  /// What a map works out of it and what the watch rules say of it, kept with it by the views that ask
  /// (wd_map_layer.dart, wd_flag.dart) while it holds: nobody else's business, and not saved.
  Object? drawn, ruled;

  String get key => '$kind|$mac';
  bool get isWifi => kind == 'wifi';
  bool get placed => lat != null && lon != null;
  bool get open => isWifi && sec == 'open';
  /// The user's alias for a MAC ('' when none), set by the app (the model's aliases).
  static String Function(String mac)? aliasOf;

  /// What the screens call it: the user's alias first (they name their own things better
  /// than a network or a maker does), then its name, then what it is.
  String get label {
    final a = aliasOf?.call(mac) ?? '';
    if (a.isNotEmpty) return a;
    if (name.isNotEmpty) return name;
    if (isWifi) return maker.isNotEmpty ? 'Hidden Wi-Fi ($maker)' : 'Hidden Wi-Fi';
    if (maker.isNotEmpty) return maker;
    return kind == 'ble' ? 'BLE device' : (kind == 'zigbee' ? '802.15.4 device' : '${kind.toUpperCase()} device');
  }

  Map<String, dynamic> toJson() => {
    'mac': mac,
    'kind': kind,
    'band': band,
    if (name.isNotEmpty) 'name': name,
    if (sec.isNotEmpty) 'sec': sec,
    if (maker.isNotEmpty) 'maker': maker,
    if (node.isNotEmpty) 'node': node,
    if (std.isNotEmpty) 'std': std,
    if (cc.isNotEmpty) 'cc': cc,
    'ch': ?ch,
    'rssi': ?rssi,
    'mfr': ?mfr,
    'app': ?app,
    'tx': ?tx,
    'fl': ?fl,
    'rate': ?rate,
    'lat': ?lat,
    'lon': ?lon,
    'acc': ?acc,
    'first': first,
    'last': last,
    'seen': seen,
    if (rnd) 'rnd': true,
    if (hidden) 'hidden': true,
    if (wps) 'wps': true,
    if (svc.isNotEmpty) 'svc': svc,
    if (vend.isNotEmpty) 'vend': vend,
    'sessions': sessions.toList(),
    if (by.isNotEmpty) 'by': by.toList(),
  };

  /// A new record of [g] for one wardrive: what it is (name, security, maker...), not how or
  /// where it was heard.
  static WdDevice seed(WdDevice g, double first) => WdDevice(g.mac, g.kind)
    ..first = first
    ..band = g.band
    ..name = g.name
    ..sec = g.sec
    ..maker = g.maker
    ..node = g.node
    ..by = {...g.by}
    ..std = g.std
    ..cc = g.cc
    ..ch = g.ch
    ..mfr = g.mfr
    ..app = g.app
    ..tx = g.tx
    ..fl = g.fl
    ..rate = g.rate
    ..rnd = g.rnd
    ..hidden = g.hidden
    ..wps = g.wps
    ..svc = [...g.svc]
    ..vend = [...g.vend];

  static WdDevice fromJson(Map<String, dynamic> j) {
    final d = WdDevice('${j['mac']}', '${j['kind']}')
      ..band = '${j['band'] ?? ''}'
      ..name = '${j['name'] ?? ''}'
      ..sec = '${j['sec'] ?? ''}'
      ..maker = '${j['maker'] ?? ''}'
      ..node = '${j['node'] ?? ''}'
      ..std = '${j['std'] ?? ''}'
      ..cc = '${j['cc'] ?? ''}'
      ..ch = _i(j['ch'])
      ..rssi = _i(j['rssi'])
      ..mfr = _i(j['mfr'])
      ..app = _i(j['app'])
      ..tx = _i(j['tx'])
      ..fl = _i(j['fl'])
      ..rate = _i(j['rate'])
      ..lat = _d(j['lat'])
      ..lon = _d(j['lon'])
      ..acc = _d(j['acc'])
      ..first = _d(j['first']) ?? 0
      ..last = _d(j['last']) ?? 0
      ..seen = _i(j['seen']) ?? 0
      ..rnd = j['rnd'] == true
      ..hidden = j['hidden'] == true
      ..wps = j['wps'] == true
      ..svc = [for (final s in (j['svc'] as List? ?? const [])) '$s']
      ..vend = [for (final s in (j['vend'] as List? ?? const [])) '$s']
      ..sessions = {for (final s in (j['sessions'] as List? ?? const [])) '$s'}
      ..by = {for (final s in (j['by'] as List? ?? const [])) '$s'};
    if (d.by.isEmpty && d.node.isNotEmpty) d.by.add(d.node);
    return d;
  }

  /// Everything [o] knows, in place (the same device: a record read back from the database
  /// takes the place of the one made up from a line, wherever that one is held).
  void copyFrom(WdDevice o) {
    band = o.band;
    name = o.name;
    sec = o.sec;
    maker = o.maker;
    node = o.node;
    std = o.std;
    cc = o.cc;
    ch = o.ch;
    rssi = o.rssi;
    mfr = o.mfr;
    app = o.app;
    tx = o.tx;
    fl = o.fl;
    rate = o.rate;
    rssiNow = o.rssiNow;
    rssiNowTs = o.rssiNowTs;
    lat = o.lat;
    lon = o.lon;
    acc = o.acc;
    first = o.first;
    last = o.last;
    seen = o.seen;
    rnd = o.rnd;
    hidden = o.hidden;
    wps = o.wps;
    svc = [...o.svc];
    vend = [...o.vend];
    sessions = {...o.sessions};
    by = {...o.by};
  }

  /// What it is, from [g] where this record has nothing yet (a wardrive's record started
  /// before the device's own came back from the database).
  void fillFrom(WdDevice g) {
    if (name.isEmpty) name = g.name;
    if (sec.isEmpty) sec = g.sec;
    if (maker.isEmpty) maker = g.maker;
    if (std.isEmpty) std = g.std;
    if (cc.isEmpty) cc = g.cc;
    if (band.isEmpty) band = g.band;
    ch ??= g.ch;
    mfr ??= g.mfr;
    app ??= g.app;
    tx ??= g.tx;
    fl ??= g.fl;
    rate ??= g.rate;
    if (svc.isEmpty) svc = [...g.svc];
    if (vend.isEmpty) vend = [...g.vend];
    rnd = rnd || g.rnd;
    hidden = hidden || g.hidden;
    wps = wps || g.wps;
    by.addAll(g.by); // as [seed] copies them
  }

  static String _join(Iterable<String> l) => l.join(',');
  static List<String> _split(Object? v) => v is String && v.isNotEmpty ? v.split(',') : <String>[];

  /// Its database row, in [MacDb.wdCols] order ([flag]: what a watch rule says of it).
  List<Object?> toRow([String? flag]) => [
    key, mac, kind, band.isEmpty ? Wardrive.bandOf(kind, ch, null) : band, name, sec, maker, node, std, cc, //
    ch, rssi, mfr, app, tx, fl, rate, rssiNow, rssiNowTs, //
    lat, lon, acc, first, last, seen, (rnd ? 1 : 0) | (hidden ? 2 : 0) | (wps ? 4 : 0), _join(svc), _join(vend), _join(sessions), _join(by), flag,
  ];

  static WdDevice fromRow(Map<String, Object?> r) {
    final bits = (r['bits'] as num?)?.toInt() ?? 0;
    final d = WdDevice('${r['mac']}', '${r['kind']}')
      ..band = '${r['band'] ?? ''}'
      ..name = '${r['name'] ?? ''}'
      ..sec = '${r['sec'] ?? ''}'
      ..maker = '${r['maker'] ?? ''}'
      ..node = '${r['node'] ?? ''}'
      ..std = '${r['std'] ?? ''}'
      ..cc = '${r['cc'] ?? ''}'
      ..ch = (r['ch'] as num?)?.toInt()
      ..rssi = (r['rssi'] as num?)?.toInt()
      ..mfr = (r['mfr'] as num?)?.toInt()
      ..app = (r['app'] as num?)?.toInt()
      ..tx = (r['tx'] as num?)?.toInt()
      ..fl = (r['fl'] as num?)?.toInt()
      ..rate = (r['rate'] as num?)?.toInt()
      ..rssiNow = (r['rnow'] as num?)?.toInt()
      ..rssiNowTs = (r['rnow_ts'] as num?)?.toDouble() ?? 0
      ..lat = (r['lat'] as num?)?.toDouble()
      ..lon = (r['lon'] as num?)?.toDouble()
      ..acc = (r['acc'] as num?)?.toDouble()
      ..first = (r['first_ts'] as num?)?.toDouble() ?? 0
      ..last = (r['last_ts'] as num?)?.toDouble() ?? 0
      ..seen = (r['seen'] as num?)?.toInt() ?? 0
      ..rnd = bits & 1 != 0
      ..hidden = bits & 2 != 0
      ..wps = bits & 4 != 0
      ..svc = _split(r['svc'])
      ..vend = _split(r['vend'])
      ..sessions = _split(r['runs']).toSet()
      ..by = _split(r['nodes']).toSet();
    // kept while the clock was ahead: heard a while ago (its signal of then kept off the one of now)
    d
      ..last = past(d.last)
      ..rssiNowTs = past(d.rssiNowTs)
      ..first = math.min(d.first, d.last);
    return d;
  }
}

/// What a set of devices adds up to.
class WdStats {
  int total = 0, placed = 0, open = 0, hidden = 0, wps = 0, newHour = 0;
  final byKind = <String, int>{}, byBand = <String, int>{}, bySec = <String, int>{};
  final byCh = <int, int>{};
  List<(String, int)> byMaker = [];

  /// Devices first seen in each of the last 24 hours, oldest first; hour 0 starts at [hourStart].
  List<int> newPerHour = List.filled(24, 0);
  double hourStart = 0;
}

class WigleResult {
  const WigleResult(this.ok, this.message);
  final bool ok;
  final String message;
}

/// WiGLE's own app's rule for when a network heard again is worth another row (WiGLE WiFi
/// Wardriving, DatabaseHelper.java: changeWorthy, fast mode off as it ships): from the last row
/// written for it, a new row when it moved more than 0.001 degrees (about 110 m), or more than
/// 0.0001 (about 11 m) over an hour later, or is heard 5 dB louder than that row, or a BLE
/// device's company ID changed; a network's first row always. WiGLE's app keeps no other.
class WigleThin {
  final _last = <String, (double, double, double, int, int)>{};

  /// The last row written of [key] (one WiGLE has already).
  void seed(String key, double ts, double lat, double lon, int rssi, int? mfr) => _last[key] = (ts, lat, lon, rssi, mfr ?? 0);

  /// Whether WiGLE's app would keep this sighting of [key]; when it would, it is the last row.
  bool keep(String key, double ts, double lat, double lon, int rssi, int? mfr) {
    final w = _last[key];
    var go = w == null;
    if (w != null) {
      final dLat = (lat - w.$2).abs(), dLon = (lon - w.$3).abs();
      go = dLat > 0.001 || dLon > 0.001 || // medium (big, 0.01, is in it)
          (ts - w.$1 > 3600 && (dLat > 0.0001 || dLon > 0.0001)) || // small, an hour on
          w.$4 <= rssi - 5 || // 5 dB louder
          (mfr ?? 0) != w.$5; // its company ID changed
    }
    if (go) _last[key] = (ts, lat, lon, rssi, mfr ?? 0);
    return go;
  }
}

/// An upload's file: the WiGLE account it is for, the sightings it sends, and those the
/// repeat rule keeps back ([WigleThin]): database ids, or the sightings in memory.
class WigleOut {
  WigleOut(this.account);
  final String account;
  final sentIds = <int>[], keptIds = <int>[];
  final sentObs = <WdObs>[], keptObs = <WdObs>[];
}

double? _d(Object? v) => v is num ? v.toDouble() : (v is String ? double.tryParse(v) : null);
int? _i(Object? v) => v is num ? v.toInt() : (v is bool ? (v ? 1 : 0) : (v is String ? int.tryParse(v) : null));
double? _num(Object? v, double lo, double hi) {
  final x = _d(v);
  if (x == null || x.isNaN || x < lo || x > hi) return null;
  return x;
}

bool _truthy(Object? v) => v == true || (v is num && v != 0) || v == '1' || v == 'true';

class Wardrive extends ChangeNotifier {
  /// [db]: a database of its own (tests); by default the phone's ([MacDb.open]) when
  /// [persist] is on.
  Wardrive({this.persist = true, MacDb? db}) : _db = db {
    if (db != null) db.attach(_part);
  }
  static final I = Wardrive();

  /// False in tests: nothing is read from or written to disk (unless given a [MacDb]).
  final bool persist;

  /// The devices heard lately, kind|mac, the most recently heard last. Without the database
  /// every device ever heard; with it the most recent [keepHot] or so (the database has
  /// every one: [query], [count], [lookup]).
  final devices = <String, WdDevice>{};

  /// How many devices stay in memory with the database (all-time records, and the running
  /// wardrive's own). Not a cap on what is kept: the rest are in the database.
  static int keepHot = 20000, keepRunHot = 10000;

  /// Devices a watch rule flags ([ruleOf]), however long ago they were heard, so the
  /// detections and the maps' red rings reach back past [devices]: usually few, every one;
  /// with a rule that flags a great many, the [keepFlagged] heard last (the database marks
  /// every one).
  final flagged = <String, WdDevice>{};
  static int keepFlagged = 5000;

  /// What a watch rule says of a device (null: nothing), and the rules' fingerprint; set by
  /// the app (watch.dart). The database keeps each device's answer.
  static String? Function(WdDevice d)? ruleOf;
  static String Function()? rulesKey;

  /// A node's name (search matches it), and the MACs whose name (alias) holds a word; set by
  /// the app.
  static String Function(String id)? nodeNameOf;

  /// Where node [id] is, when the app knows (its own GPS, or where it was placed): a remote
  /// wardriver's line with no position of its own is put there, never where the phone is; set
  /// by the app.
  static WdFix? Function(String id)? nodePlace;

  /// A device heard live ([node] heard it, at [ts]; not a catch-up's past line), after its
  /// record took the line: the app alerts on a flagged one (wd_flag.dart wireWardrive).
  static void Function(WdDevice d, String node, int? rssi, double ts)? onHeard;

  /// Every line's device with where it was heard ([at]: the line's own position, else where the
  /// phone was for the board it carries ([own]), a remote wardriver's place; null with none), live
  /// or from a catch-up ([live] false), after its record took the line: the follow log takes a
  /// flagged one (follow_view.dart wireFollow).
  static void Function(WdDevice d, String node, double ts, WdFix? at, {required bool own, required bool live})? onPlaced;
  static Iterable<String> Function(String word)? macsNamed;

  // ---- the database's side (wardrive_db.dart)
  MacDb? _db;
  bool _readBack = false; // a write read stored records back into memory (the maps are told)
  bool _dbFailed = false, _ready = false;
  late final _part = _WdPart(this);

  /// Records made up from a line while the stored one was not in memory: the changes made to
  /// them since, applied again to the stored one when it is read back (kind|mac; a
  /// wardrive's own: id|kind|mac).
  final _pend = <String, List<void Function(WdDevice)>>{}, _pendR = <String, List<void Function(WdDevice)>>{};

  /// A made-up record's wardrive: it counts as NEW there if the database never had it.
  final _freshFor = <String, String>{};
  final _dirtyG = <String>{}, _dirtyR = <String>{}, _dirtyRuns = <String>{}, _goneRuns = <String>{};
  final _obsOut = <WdObs>[];

  /// Calls that came before the database was read (run once it is).
  final _waiting = <void Function()>[];

  // what the write in progress holds (put back if it fails)
  final _wG = <String>{}, _wR = <String>{};
  List<WdObs> _wO = const [];
  Set<String> _wRuns = const {}, _wGone = const {};
  bool _countsDirty = false, _stateDue = false, _wState = false;
  Timer? _stateTimer;

  /// Every device, by kind (with the database: counted as new ones are written).
  final kindCount = <String, int>{};

  /// Every wardrive, the running one and the saved ones, by id.
  final sessions = <String, WdSession>{};

  /// The running wardrive's id (null: none).
  String? currentId;
  int _nextLocal = 1;

  WdMode mode = WdMode.always;

  /// Called when a wardrive ends and is saved (a toast, say).
  void Function(WdSession run)? onSaved;

  /// When the last WD line came in (recorded or not).
  double lastLine = 0;
  int ingested = 0; // sightings taken in (the health report, main.dart)

  /// The numbered lines had from a board that keeps its own (a Recon), and the catch-up of
  /// the ones missed (wd_replay.dart).
  final replay = WdReplay();
  Console? _main; // the console the wardrive records from (where catch-ups are asked)

  /// The phone's latest fix and when it was taken.
  WdFix? fix;
  double fixTs = 0;

  /// Where the phone is; replaceable (tests, a GPS node).
  Future<WdFix?> Function() locate = _phoneFix;

  /// The running wardrive's track as the phone went, oldest first: each fix 5 m or more from
  /// the one before, all of it ([trailTs] their times). Written to the database as it grows
  /// (wd_track), so every wardrive keeps its track; cleared when another wardrive starts.
  final trail = <WdFix>[];
  final trailTs = <double>[];

  /// Track points waiting to be written: (wardrive, time, lat, lon).
  final _trackOut = <(String, double, double, double)>[];
  List<(String, double, double, double)> _wT = const [];

  /// Bumps when what the maps show changed in the database at large (a wardrive deleted,
  /// everything cleared, records merged in): they read it again ([WdMapSet]).
  int mapGen = 0;

  /// Miles driven: each wardrive's and all of them together (wd_miles.dart). The wardrive
  /// map's HUD is built again from this alone, never from the wardrive at large.
  late final miles = WdMiles._(this);

  void _mapsAgain() {
    mapGen++;
    notifyListeners();
  }

  /// The running wardrive is paused ([pause]): what is heard meanwhile goes to no wardrive
  /// (the all-time list still has it), its track waits, and quiet does not end it.
  bool paused = false;
  double _pausedAt = 0;

  /// The phone's own GPS as it comes, every good fix (to [_goodAccM]) while a wardrive screen
  /// follows it ([watchGps]), whatever places the finds: the maps' "you" dot and their camera
  /// ride it while it is fresh ([phoneLiveFresh]). It comes steadily, about once a second, with
  /// the GPS's own speed and heading; a board's fixes come over Bluetooth behind its sightings,
  /// late and in bursts, and a dot riding them lurched.
  final phoneLive = ValueNotifier<WdFix?>(null);
  double phoneLiveTs = 0;

  // The board's GPS and the phone's disagree by metres (two receivers, two antennas): plotted
  // raw, a drive came out as two lanes of dots along one road, with you (the phone) beside them
  // ("shit plotting ... the thing is away from where they plot", the user, 2026-12-10). The
  // offset between them is learnt while both have a good fix at the same moment, and every place
  // is put in one frame by it: the board's GPS's while the Recon is set to its own ([boardFrame]),
  // else the phone's. So the dots, the trail and you agree, whichever GPS gave each.

  /// The board's own GPS is the frame (the Recon set to use it); set by [ReconGps].
  static bool Function() boardFrame = _no;
  static bool _no() => false;

  /// The phone's own GPS may place things (not while the Recon is set to its own GPS only); set by
  /// [ReconGps].
  static bool Function() phoneAllowed = _yes;
  static bool _yes() => true;
  WdFix? _phFix; // the phone's last good fix, and when the GPS took it
  double _phAt = 0;
  double _offLat = 0, _offLon = 0, _offAt = -1e9;
  int _offN = 0;
  static const _offKeepS = 10.0; // relearn receiver bias after an outage

  /// The phone's place minus the board's, in degrees, while it is known and fresh.
  @visibleForTesting
  (double, double)? get boardOffset => _offN > 0 && (_now() - _offAt).abs() < _offKeepS ? (_offLat, _offLon) : null;

  /// The phone's own fix at [at] as the GPS stream gives it (tests).
  @visibleForTesting
  void debugPhoneFix(WdFix f, double at) {
    _phFix = f;
    _phAt = at;
  }

  /// A board fix taken at [at]: beside a phone fix of the same moment, the offset learnt from it.
  void _learnOffset(WdFix b, double at) {
    final p = _phFix;
    if (p == null || (at - _phAt).abs() > 0.6) return;
    if ((b.acc ?? 99) > _goodAccM || (p.acc ?? 99) > _goodAccM) return;
    final q = runOn(p, at - _phAt); // the phone where it was when the board's fix was taken
    final dLat = q.lat - b.lat, dLon = q.lon - b.lon;
    // more than 60 m apart is one of them wrong, not an offset
    if (Geolocator.distanceBetween(b.lat, b.lon, q.lat, q.lon) > 60) return;
    if (boardOffset == null) _offN = 0;
    final k = _offN < 10 ? 1.0 / (_offN + 1) : 0.1; // the first few averaged, then a slow follow
    _offLat += (dLat - _offLat) * k;
    _offLon += (dLon - _offLon) * k;
    _offN++;
    _offAt = _now();
  }

  /// A place from the board's GPS ([board]) or the phone's, in the track's frame (as is with no
  /// offset known).
  WdFix inFrame(WdFix f, {required bool board}) {
    final o = boardOffset;
    if (o == null || board == boardFrame()) return f;
    final s = board ? 1.0 : -1.0; // the board's into the phone's: + the offset; the phone's into the board's: -
    return WdFix(f.lat + s * o.$1, f.lon + s * o.$2, f.acc, f.mps, f.crs);
  }

  /// The phone's own GPS has given a good fix in the last few seconds.
  bool get phoneLiveFresh => phoneLive.value != null && (_now() - phoneLiveTs).abs() < 3;

  /// The board's own GPS (a Recon, a GPS node: its `GPS {..}` lines) and when; it wins over
  /// the phone's while fresh.
  final _boardGuard = GpsGuard(), _oneShotGuard = GpsGuard();
  final GpsDriftFilter? _phoneDrift = ExpFlags.gpsDriftFilter
      ? GpsDriftFilter()
      : null;
  final GpsDriftFilter? _fixDrift = ExpFlags.gpsDriftFilter
      ? GpsDriftFilter()
      : null;
  bool _lostBoard=false;
  WdFix? boardFix;
  double boardTs = 0;
  /// Its last fix taken within [_boardFreshS]: the board sends a new one each second, so past that
  /// it has none, and the phone's own GPS places what it hears (it was 15 s, and the first 15 to 20 s
  /// of each of the board's outages stacked every find on its last fix: a gap in the trail).
  bool get onBoardGps => !_lostBoard && boardFix != null && (_now() - boardTs).abs() < _boardFreshS;
  static const _boardFreshS = 3.0;

  /// The phone's own GPS is clearly sharper than the board's right now (both fresh): the phone places us, the
  /// board's fixes wait. A Recon's small antenna inside a car's cab is often the worse of the two (the user: "gps
  /// position doesn't seem accurate as it could", on the car's screen). Its offset keeps the two in one frame
  /// ([inFrame]), so going from one to the other is no jump.
  bool get phoneSharper {
    final p = phoneLive.value, b = boardFix;
    if (!phoneLiveFresh || p == null || b == null || !phoneAllowed()) return false;
    return (p.acc ?? 99) < (b.acc ?? 99) * _sharperBy;
  }

  /// The phone's accuracy must be under this part of the board's to win (no flipping between two alike).
  static const _sharperBy = 0.7;

  /// The board's GPS places us: fresh, and the phone's not clearly sharper.
  bool get _boardWins => onBoardGps && !phoneSharper;
  String? _trailRun;
  GpsKeep? _follow;
  int _watchers = 0;
  Timer? _gpsLater; // location not allowed yet, a map watching that never asks: looked at again

  /// How many screens follow the phone's GPS now ([watchGps]; tests).
  @visibleForTesting
  int get gpsWatchers => _watchers;

  Backend? _backend;
  StreamSubscription<ConsoleLine>? _sub;

  /// Each device heard per hour (hour = epoch seconds / 3600), the last 25 hours, from every
  /// source: the feed's 24 h graph counts devices heard, not only filter catches.
  final hourMacs = <int, Set<String>>{};
  void noteHeard(String mac, double ts) {
    final h = ts ~/ 3600, now = _now() ~/ 3600;
    if (h > now || h <= now - 25) return;
    (hourMacs[h] ??= <String>{}).add(mac.toUpperCase());
    if (hourMacs.length > 26) hourMacs.removeWhere((k, _) => k <= now - 25);
  }

  // The board on the phone (Recon over Bluetooth or USB) while the main source is something
  // else (the dashboard): its sightings still come in, live, so the list never stalls when
  // the main source flips between the two. They show and update devices; they go in no
  // wardrive (that is the main source's).
  StreamSubscription<ConsoleLine>? _side;
  Console? _sideConsole;
  String _sideNode = '';

  void attachSide(Console? c) {
    if (identical(c, _sideConsole)) return;
    _side?.cancel();
    _side = null;
    _sideConsole = c;
    _sideNode = '';
    if (c == null) return;
    _side = c.stream.listen((x) {
      if (x.src == 'phone') return;
      final l = x.line.trimLeft();
      if (l.startsWith('TLM ')) {
        try {
          final j = jsonDecode(l.substring(4));
          if (j is Map && '${j['id'] ?? ''}'.isNotEmpty) _sideNode = '${j['id']}'.toUpperCase();
        } catch (_) {}
        return;
      }
      if (!l.startsWith('WD ')) return;
      try {
        final j = jsonDecode(l.substring(3));
        if (j is! Map) return;
        final o = j.cast<String, dynamic>();
        // its numbered lines count as had (the main source has them): should this board
        // become the main source, a catch-up skips them rather than taking them twice
        final boot = '${o['boot'] ?? ''}', seq = _i(o['seq']);
        if (boot.isNotEmpty && seq != null && seq > 0 && !replay.take(boot, seq, x.ts, main: false)) return;
        if (ingest(o, ts: x.ts, node: '${o['node'] ?? ''}'.isNotEmpty ? null : (_sideNode.isEmpty ? null : _sideNode), side: true)) _changed();
      } catch (_) {}
    });
  }
  Timer? _gps, _poll, _save, _ping, _idle;
  bool _locating = false;
  Future<void>? _loading;
  int _gen = 0;
  double _lastConsoleTs = 0;
  String _dashSession = '';
  String _srcNode = ''; // the node on the console (its TLM id)

  /// When each node's wardriver was last heard (its WD lines; the console's own board by its
  /// TLM id, or 'LOCAL' before one came).
  final nodeLast = <String, double>{};

  /// The nodes the map, counts, lists and exports show; empty = all of them.
  final pick = <String>{};

  /// Lines that came before the board's id (its first TLM) counted under 'LOCAL': they are
  /// the board's own, so they move to its id (one row for it, not two).
  void _adoptLocal() {
    final id = _srcNode;
    if (id.isEmpty) return;
    final t = nodeLast.remove('LOCAL');
    // nothing counts under LOCAL: nothing to move (every TLM comes here)
    if (t == null && !_localLeft && !_byNode.containsKey('LOCAL')) return;
    _localLeft = false;
    if (t != null) nodeLast[id] = math.max(nodeLast[id] ?? 0, t);
    final b = _byNode.remove('LOCAL');
    if (b != null) _byNode[id] = math.max(_byNode[id] ?? 0, b);
    bool local(WdDevice d) => d.node == 'LOCAL' || d.by.contains('LOCAL');
    void move(WdDevice d) {
      if (d.by.remove('LOCAL')) d.by.add(id);
      if (d.node == 'LOCAL') d.node = id;
    }

    for (final e in devices.entries) {
      if (local(e.value)) _mutG(e.key, e.value, move);
    }
    for (final e in flagged.entries) {
      if (!identical(devices[e.key], e.value) && local(e.value)) move(e.value);
    }
    for (final r in sessions.values) {
      if (r.nodes.remove('LOCAL')) {
        r.nodes.add(id);
        _runChanged(r);
      }
      for (final e in r.devices.entries) {
        if (local(e.value)) _mutR(r, e.key, e.value, move);
      }
    }
    if (pick.remove('LOCAL')) pick.add(id);
    if (_keeping) _dbAdoptLocal(id);
  }

  /// Records saved before the board's id came may still count under LOCAL (loaded from the
  /// phone): moved at the next TLM.
  bool _localLeft = false;

  /// The latest a device was heard by each node (every node that ever wardrove, kept with
  /// the database so the wardrivers' list does not need every device in memory).
  final _byNode = <String, double>{};

  void _noteNode(String n, double t) {
    if (_keeping && n.isNotEmpty && t > (_byNode[n] ?? -1)) _byNode[n] = t;
  }

  /// The id the console's own board's lines count under.
  String get selfNode => _srcNode.isNotEmpty ? _srcNode : 'LOCAL';

  /// Every node that wardrove, the latest heard first.
  List<String> get wdNodes {
    final all = <String, double>{..._byNode};
    for (final e in nodeLast.entries) {
      if (e.value > (all[e.key] ?? -1)) all[e.key] = e.value;
    }
    if (!_keeping) {
      for (final d in devices.values) {
        for (final n in d.by) {
          if (d.last > (all[n] ?? 0)) all[n] = d.last;
        }
      }
    }
    return all.keys.toList()..sort((a, b) => all[b]!.compareTo(all[a]!));
  }

  /// Wardrivers heard in the last minute.
  List<String> get liveNodes => [
    for (final e in nodeLast.entries)
      if (_now() - e.value < 60) e.key,
  ];

  void setPick(Set<String> nodes) {
    pick
      ..clear()
      ..addAll(nodes);
    _changed(save: false);
  }

  bool _picked(WdDevice d) => pick.isEmpty || d.by.any(pick.contains) || (d.by.isEmpty && pick.contains(d.node));
  String? _wigleName, _wigleToken;
  final _dirty = <String>{}, _deleted = <String>{};

  static Future<WdFix?> _phoneFix() async {
    final p = await phonePosition();
    if (p == null) return null;
    if (ExpFlags.gpsDriftFilter) {
      final (mps, crs) = fixMotion(p);
      return WdFix(p.latitude, p.longitude, p.accuracy, mps, crs);
    }
    return WdFix(p.latitude, p.longitude, p.accuracy);
  }

  double _now() => clockNow();

  /// The running wardrive, or null.
  WdSession? get current {
    final c = currentId == null ? null : sessions[currentId];
    return c == null || c.ended ? null : c;
  }

  bool get running => current != null;

  /// A wardriver is talking: a WD line in the last minute.
  bool get hearing => _now() - lastLine < 60;

  bool get onDashboard => _backend is Dashboard;

  /// Every wardrive, newest first.
  List<WdSession> get sessionList {
    final l = sessions.values.toList()..sort((a, b) => b.start.compareTo(a.start));
    final now = _now();
    if (l.isEmpty || !toCome(l.first.start, now)) return l;
    // begun while the device's clock was ahead: older than each one begun since, whatever its date says
    int n(WdSession s) => s.remote ? -1 : int.tryParse(s.id.substring(1)) ?? -1;
    final ahead = [...l.where((s) => n(s) >= 0 && toCome(s.start, now))]..sort((a, b) => n(b).compareTo(n(a)));
    l.removeWhere(ahead.contains);
    for (final s in ahead) {
      l.insert(l.lastIndexWhere((o) => n(o) > n(s)) + 1, s);
    }
    return l;
  }

  /// The saved wardrives, newest first.
  List<WdSession> get past => [
    for (final s in sessionList)
      if (s.ended) s,
  ];

  /// Every positioned sighting kept, all wardrives.
  Iterable<WdObs> get obs => sessions.values.expand((s) => s.obs);

  // ------------------------------------------------------------------ wiring

  /// Takes WD lines from this backend's console (call again when the source changes). A
  /// change of source ends the running wardrive in always-on mode (and in either mode when
  /// the dashboard takes over, or a dashboard wardrive was running).
  void attach(Backend b) {
    if (identical(this, Wardrive.I) && persist) WdKeep.I.watch(this);
    if (identical(_backend, b)) return;
    if (_backend != null) sourceGone(all: b is Dashboard);
    _backend = b;
    _poll?.cancel();
    _gps?.cancel();
    _poll = _gps = null;
    _idle ??= Timer.periodic(const Duration(seconds: 30), (_) => checkIdle());
    attachConsole(b.console);
    if (b is Dashboard) {
      b.onWd = (j) {
        if (identical(_backend, b)) mergeDashboard(j);
      };
      refreshDashboard(history: true);
      _poll = Timer.periodic(const Duration(seconds: 20), (_) => refreshDashboard());
    } else {
      _gps = Timer.periodic(const Duration(seconds: 5), (_) => _gpsTick());
    }
  }

  /// Takes WD lines from [c] once the saved state is loaded: the ones already in its ring
  /// that are newer than the last kept, then the live ones.
  void attachConsole(Console c) {
    _sub?.cancel();
    _sub = null;
    _main = c;
    final gen = ++_gen;
    load().then((_) => _dated(c, gen)).then((_) {
      if (gen != _gen) return;
      _now(); // (a clock put right meanwhile says so now)
      for (final l in c.ring.toList()) {
        final t = SteadyClock.I.right(l.ts);
        if (t > _lastConsoleTs) _onConsole(t == l.ts ? l : ConsoleLine(t, l.src, l.line));
      }
      _sub = c.stream.listen(_onConsole);
    });
  }

  void _onConsole(ConsoleLine c) {
    if (c.src == 'phone') return;
    _lastConsoleTs = math.max(_lastConsoleTs, c.ts);
    _tripLine(c.ts);
    final l = c.line.trimLeft();
    if (l.startsWith('TLM ')) {
      try {
        final j = jsonDecode(l.substring(4));
        if (j is Map && '${j['id'] ?? ''}'.isNotEmpty) {
          _srcNode = '${j['id']}'.toUpperCase();
          _adoptLocal();
        }
        // a board that keeps its WD lines says its newest: what is missing shows even when
        // nothing new is heard (parked in a quiet street after the link came back)
        if (j is Map && '${j['wdboot'] ?? ''}'.isNotEmpty) {
          replay.tlm('${j['wdboot']}', _i(j['wdseq']) ?? 0, c.ts);
          _askReplay(c.ts);
        }
      } catch (_) {}
      return;
    }
    if (l.startsWith('GPS ')) {
      try {
        final j = jsonDecode(l.substring(4));
        final lat = j is Map ? _num(j['lat'], -90, 90) : null, lon = j is Map ? _num(j['lon'], -180, 180) : null;
        if(j is Map && (j['fix']==0 || j['fix']==false || j['src']=='none')){
          _lostBoard=true;
          _boardAcc=null;
          _offN=0;
          if(phoneAllowed() && phoneLiveFresh && phoneLiveTs>fixTs){
            _gotFix(phoneLive.value!,at:phoneLiveTs);
          }
          return;
        }
        // a Recon on this phone's own fix says so ("src":"phone"): that is not board GPS
        if (lat != null && lon != null && !(lat == 0 && lon == 0) && j['fix'] != 0 && j['src'] != 'phone') {
          // timed when the board took it ("age", ms): the same fix said again is not a new one
          final age = j.containsKey('age') ? _num(j['age'],0,600000) : 0;
          if(age==null || age>=3000)return;
          final at = c.ts - age / 1000;
          if (boardFix != null && at < boardTs - 0.05) return; // an older fix than the one held
          final acc=_num(j['acc'],0,100000),speed=_num(j['spd'],0,200);
          if(acc!=null && acc>=_accUnheardM && (_lostBoard || !onBoardGps))return;
          if(!_boardGuard.take(lat,lon,at,_boardAccOf(acc,live:false),speed))return;
          final raw=WdFix(lat,lon,_boardAccOf(acc),speed,_num(j['crs'],0,360));
          _learnOffset(raw, at);
          _boardAt(inFrame(raw, board: true), at);
        }
      } catch (_) {}
      return;
    }
    ingestLine(l, ts: c.ts);
    if (l.startsWith('WD')) _askReplay(c.ts); // a numbered line past a hole, or a catch-up's end
  }

  /// Asks the board on the main console for the lines it has that the phone does not (one
  /// ask at a time, quietly: the console does not show it).
  void _askReplay(double now) {
    final send = _main?.quiet;
    if (send == null) return;
    final line = replay.ask(now);
    if (line != null) unawaited(send(line).catchError((_) => false));
  }

  Future<void> _gpsTick() async {
    // also while a board that keeps its lines is out of reach: what it hears meanwhile comes
    // back later, and is placed by where the phone was then
    if (_follow != null || !(hearing || replay.owed(_now())) || _locating || (!running && mode == WdMode.sessions)) return;
    _locating = true;
    try {
      final f = await locate();
      if (f != null && !_boardWins && phoneAllowed()) {
        if (ExpFlags.gpsDriftFilter && _phoneDrift != null) {
          final res = _phoneDrift.filter(
            GpsSample(
              lat: f.lat,
              lon: f.lon,
              t: _now(),
              acc: f.acc ?? 20.0,
              speed: f.mps,
              heading: f.crs,
            ),
          );
          if (res != null) {
            final out = WdFix(res.lat, res.lon, res.acc, res.speed, res.heading);
            _gotFix(
              inFrame(out, board: false),
              stabilized: true,
              driftState: res.state,
              driftHeld: res.held,
            );
          }
        } else if (_oneShotGuard.take(f.lat, f.lon, _now(), f.acc, null)) {
          _gotFix(inFrame(f, board: false));
        }
      }
    } catch (_) {
    } finally {
      _locating = false;
    }
  }

  /// A map that shows you is up ([on]) or gone (the wardrive map, the MAP tab with you on it):
  /// while any is up the phone's GPS is followed live (every few metres), so the maps show us
  /// moving and every WD line gets a fresh fix. With [ask] false it never asks for location (the
  /// MAP tab): not allowed yet, it looks again now and then, and follows once it is allowed.
  Future<void> watchGps(bool on, {bool ask = true}) async {
    _watchers = math.max(0, _watchers + (on ? 1 : -1));
    if (_watchers == 0) {
      _gpsLater?.cancel();
      _gpsLater = null;
      await _follow?.cancel();
      _follow = null;
      return;
    }
    if (_follow != null) return;
    await _followGps(ask);
  }

  Future<void> _followGps(bool ask) async {
    // no location service here (permission refused, no GPS, a test): no fix, no error
    bool ok;
    try {
      ok = ask ? await locationOk() : await locationAllowed();
    } catch (_) {
      ok = false;
    }
    if (_watchers == 0 || _follow != null) return;
    if (!ok) {
      if (ask) return; // asked: the answer stands (it was no)
      _gpsLater ??= Timer.periodic(const Duration(seconds: 15), (_) {
        if (_watchers == 0 || _follow != null) {
          _gpsLater?.cancel();
          _gpsLater = null;
        } else {
          _followGps(false);
        }
      });
      return;
    }
    _gpsLater?.cancel();
    _gpsLater = null;
    _follow = GpsKeep(
      liveLocation,
      name: 'wardrive',
      driftFilter: ExpFlags.gpsDriftFilter ? _phoneDrift : null,
      (p) {
      final (mps, crs) = fixMotion(p);
      // timed when the GPS took it, not when the stream handed it over
      final now = _now();
      final at = math.min(now, p.timestamp.millisecondsSinceEpoch / 1000);
      if (now - at >= _boardFreshS || (at <= phoneLiveTs && phoneLiveTs <= now)) return;
      final f = WdFix(p.latitude, p.longitude, p.accuracy, mps, crs);
      if (p.accuracy <= _goodAccM) {
        phoneLiveTs = at;
        phoneLive.value = f;
        _phFix = f;
        _phAt = at;
      }
      if (!_boardWins && phoneAllowed()) {
        if (ExpFlags.gpsDriftFilter) {
          _gotFix(
            inFrame(f, board: false),
            at: at,
            stabilized: true,
            driftState: _phoneDrift?.state,
            driftHeld: _phoneDrift?.lastHeld ?? false,
          );
        } else {
          _gotFix(inFrame(f, board: false), at: at);
        }
      }
    });
  }

  /// Recent fixes with their times, oldest first, so a sighting is placed where we were when
  /// it was heard, not where we are when its line arrives. Three hours of them (a catch-up
  /// after a long drop places lines from that far back): a fix every half second for the last
  /// ten minutes, every three seconds before that. Saved with the wardrive, so lines caught up
  /// after the app was killed still find where the phone was before it went.
  final _hist = <(double, WdFix)>[];
  static const _histKeepS = 3 * 3600.0, _histDenseS = 600.0, _histMax = 6000;
  double _goodTs = 0; // the last fix good to [_goodAccM]

  /// The track the phone kept (tests).
  @visibleForTesting
  List<(double, WdFix)> get track => List.unmodifiable(_hist);

  void _addHist(double t, WdFix f) {
    if (_hist.isEmpty || t >= _hist.last.$1) {
      if (_hist.isNotEmpty && t - _hist.last.$1 < 0.5) return; // the GPS stream gives several a second
      _hist.add((t, f));
    } else {
      _hist.insert(_histIndex(t), (t, f)); // a board's fix timed a moment before the phone's
    }
    if (_hist.length > _histMax) _thinHist();
  }

  /// The first fix later than [t].
  int _histIndex(double t) {
    var lo = 0, hi = _hist.length;
    while (lo < hi) {
      final mid = (lo + hi) >> 1;
      if (_hist[mid].$1 <= t) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    return lo;
  }

  void _thinHist() {
    final newest = _hist.last.$1;
    var kept = -double.infinity;
    final out = <(double, WdFix)>[];
    for (final e in _hist) {
      final age = newest - e.$1;
      if (age > _histKeepS) continue;
      if (age > _histDenseS && e.$1 - kept < 3) continue;
      out.add(e);
      kept = e.$1;
    }
    if (out.length > _histMax) out.removeRange(0, out.length - _histMax);
    _hist
      ..clear()
      ..addAll(out);
  }

  /// A GPS fix this good or better; a much worse one (the phone falling back to Wi-Fi or
  /// cell location when the satellites drop for a moment) is skipped while a good one is
  /// recent, or the dot and the finds jump tens of metres and back.
  static const _goodAccM = 30.0;

  // The board's own fixes are never too coarse: the Recon takes them by tests of its own and places
  // what it hears by each, so you are there too. Thrown away here for 10 s after a good one, you
  // stood still while the networks landed up to 90 m ahead (the user, driving, 2026-12-13).

  /// A Recon's accuracy of this much (its HDOP 99, x 5 m) is none heard, not a place that wide: at
  /// 9600 baud its receiver loses sentences, and a scanner from before 2026-12-12 says this of each
  /// good place once the one with the satellites has been missing for 3 s.
  static const _accUnheardM = 490.0;
  double? _boardAcc; // the last one heard

  double? _boardAccOf(double? acc, {bool live = true}) {
    if (acc == null || acc >= _accUnheardM) return _boardAcc;
    if (live) _boardAcc = acc;
    return acc;
  }

  /// Where the board's own GPS says we are (in the track's frame), taken at [at].
  void _boardAt(WdFix f, double at) {
    _lostBoard=false;
    boardFix = f;
    boardTs = at;
    if (!phoneSharper) _gotFix(f, board: true, at: at); // (the phone's sharper fixes place us meanwhile)
  }

  /// A network of this phone's Recon, placed by its own GPS as it was heard at [at]: that is where we
  /// are as well. Its GPS lines say it better (with the speed and heading), so only once none has
  /// come for [_linesQuietS]: lost on the way, you go on with the networks all the same.
  void _boardHeard(WdFix f, double at) {
    if (at - fixTs > _linesQuietS) _boardAt(f, at);
  }

  static const _linesQuietS = 1.6;

  /// Standing (the GPS says under half a metre a second), a GPS's place wanders by metres: held where
  /// it was until it is this far off.
  static const _standM = 4.0, _standMps = 0.5;

  WdFix _standing(WdFix f) {
    final p = fix;
    if (p == null || (f.mps ?? 9) >= _standMps || (p.mps ?? 9) >= _standMps) return f;
    if (Geolocator.distanceBetween(p.lat, p.lon, f.lat, f.lon) > _standM) return f;
    return WdFix(p.lat, p.lon, f.acc, f.mps, f.crs);
  }

  /// A fix at a given time, as the GPS would deliver it (tests).
  @visibleForTesting
  void gotFixAt(WdFix f, double t) => _gotFix(f, at: t);

  bool _gotFix(
    WdFix raw, {
    bool board = false,
    double? at,
    bool stabilized = false, // exp-only: gpsDriftFilter
    GpsMotionState? driftState,
    bool driftHeld = false,
  }) {
    final t = at ?? (board ? boardTs : _now());
    if (oneDrive()) checkIdle(); // a radio that slept: this place is not yesterday's drive's
    final acc = raw.acc;
    if(acc!=null && (!acc.isFinite || acc<=0 || acc>60))return false;
    if (board || acc == null || acc <= _goodAccM) {
      _goodTs = t;
    } else if ((t - _goodTs).abs() < 10) {
      return false;
    }
    // the GPS's own place as it is. From 2026-12-10 to 12-13 a filter of ours went between, by the
    // speed and heading far more than by the place: the receiver came back from 19 m beside the road in a
    // few seconds, and the filter left you out there for half a minute, beside the networks placed
    // by the same receiver. A receiver has its own filter, and what is left of its error is a slow
    // drift, not a jump each second: no averaging takes that away.
    late final WdFix f;
    GpsMotionState? motionState = driftState;
    var wasHeld = driftHeld;
    if (ExpFlags.gpsDriftFilter) {
      if (!stabilized && (fix == null || t >= fixTs) && _fixDrift != null) {
        final res = _fixDrift.filter(
          GpsSample(
            lat: raw.lat,
            lon: raw.lon,
            t: t,
            acc: raw.acc ?? 20.0,
            speed: raw.mps,
            heading: raw.crs,
          ),
        );
        if (res == null) return false;
        f = WdFix(
          res.lat,
          res.lon,
          raw.acc == null && !res.held ? null : res.acc,
          res.speed,
          res.heading,
        );
        motionState = res.state;
        wasHeld = res.held;
      } else {
        f = raw;
      }
    } else {
      f = fix == null || t >= fixTs ? _standing(raw) : raw;
    }
    _addHist(t, f);
    // an older fix than the one held (a board's, come late after a link stall): its place kept for
    // the lines heard then, but the current fix and the trail stay with the newer one (it zigzagged
    // back and the miles grew)
    if (fix != null && t < fixTs) return true;
    fix = f;
    fixTs = t;
    // with the board out of reach no line comes to save the track: save it anyway, for a
    // catch-up after the app was killed
    if (replay.owed(_now())) {
      if (_keeping) {
        _stateChanged();
      } else if (persist) {
        _save ??= Timer(const Duration(seconds: 30), flush);
      }
    }
    final run = current?.id;
    if (run != _trailRun) {
      trail.clear();
      trailTs.clear();
      _trailRun = run;
    }
    final l = trail.isEmpty ? null : trail.last;
    final addTrail = ExpFlags.gpsDriftFilter
        ? shouldAppendTrailPoint(
            lastLat: l?.lat,
            lastLon: l?.lon,
            lat: f.lat,
            lon: f.lon,
            acc: f.acc,
            state: motionState,
            held: wasHeld,
          )
        : (l == null || Geolocator.distanceBetween(l.lat, l.lon, f.lat, f.lon) >= 5);
    if (!paused && addTrail) {
      trail.add(f);
      trailTs.add(t);
      if (run != null && _db != null) {
        _trackOut.add((run, t, f.lat, f.lon));
        _db!.kick();
      }
      // its miles grow with it, step by step (nothing read again)
      if (run != null) miles._point(run, t, f.lat, f.lon);
    }
    notifyListeners();
    return true;
  }

  /// Where we were at [t] (s): the latest fix run on, or between the fixes around it; null
  /// with no reliable position nearby.
  WdFix? whereAt(double t) => _freshFix(t);

  WdFix? _freshFix(double now) {
    if(fix!=null && now>=fixTs && (now-fixTs>=3 || (_lostBoard && fixTs==boardTs && now>fixTs)))return null;
    if (fix == null || (now - fixTs).abs() >= 20) return _fixAt(now);
    // a line from before the latest fix: where we were then, between the fixes around it
    if (now < fixTs - 0.5) return _fixAt(now);
    return runOn(fix!, now - fixTs);
  }

  /// Where we were [dt] seconds after fix [f]: run on by the speed and heading the GPS
  /// measured with it (up to 2 s; at 15 m/s pinning a find to the last fix put it up to 15 m
  /// behind where it was heard). A fix without them stays put.
  static WdFix runOn(WdFix f, double dt) {
    final v = f.mps, c = f.crs;
    if (v == null || c == null || v < 0.8 || dt <= 0) return f;
    final d = v * math.min(dt, 2.0), h = c * math.pi / 180; // 2 s at most: straight on past a corner overshot
    const mPerDeg = 111195.0;
    return WdFix(f.lat + d * math.cos(h) / mPerDeg, f.lon + d * math.sin(h) / (mPerDeg * math.cos(f.lat * math.pi / 180)), f.acc,
        f.mps, f.crs);
  }

  /// Where we were at [t]: interpolated between the fixes either side, or the nearest one
  /// within 3 s. Leave long gaps unplaced.
  WdFix? _fixAt(double t) {
    if (_hist.isEmpty) return null;
    // the last fix at or before t (a catch-up asks for thousands, hours back)
    final i = math.max(0, _histIndex(t) - 1);
    final (ta, a) = _hist[i];
    if (ta > t) return (ta - t) < 3 ? a : null; // before the first we have
    if (i == _hist.length - 1) return (t - ta) < 3 ? runOn(a, t - ta) : null; // after the last
    final (tb, b) = _hist[i + 1];
    if (tb-ta>10 || Geolocator.distanceBetween(a.lat,a.lon,b.lat,b.lon)>65*(tb-ta)+50) {
      return t-ta<3?a:tb-t<3?b:null;
    }
    final k = tb == ta ? 0.0 : (t - ta) / (tb - ta);
    return WdFix(a.lat + (b.lat - a.lat) * k, a.lon + (b.lon - a.lon) * k, a.acc);
  }

  // ------------------------------------------------------------------ wardrives

  /// Sets always-on or sessions (kept on the phone).
  Future<void> setMode(WdMode m) async {
    if (mode == m) return;
    mode = m;
    if (_held) _freeAt = _now();
    notifyListeners();
    if (!persist) return;
    try {
      final p = await SharedPreferences.getInstance();
      await p.setString(_kMode, m.name);
    } catch (_) {}
  }

  static const _kMode = 'wardrive_mode';

  /// Ends an always-on wardrive after [wdSessionGapS] of quiet, and a dashboard one when the
  /// dashboard is no longer the source. Runs every 30 s once attached. In a car: wd_trip.dart.
  void checkIdle([double? now]) {
    final c = current;
    if (c == null) return;
    final t = now ?? _now();
    if (oneDrive() && !c.remote) {
      if (_tripOver(c, t)) _end(c, c.last);
      return;
    }
    if (paused) return;
    // a board that keeps its lines and went out of reach is not quiet: what it heard comes
    // back with the link, into this wardrive
    if (c.remote ? (_backend != null && _backend is! Dashboard) : (mode == WdMode.always && t - c.last > wdSessionGapS && !replay.owed(t))) {
      _end(c, c.last);
    }
  }

  /// The source went away: ends a running always-on or dashboard wardrive ([all]: any). In a car
  /// ([oneDrive]) the one on this phone stays open.
  void sourceGone({bool all = false}) {
    final c = current;
    if (c == null || (!c.remote && oneDrive())) return;
    if (all || c.remote || mode == WdMode.always) _end(c, c.last);
  }

  /// Whether a board gone and back is one drive: car mode (views/wd_flag.dart wireWardrive), and its
  /// own rules for when one begins and ends (wd_trip.dart).
  static bool Function() oneDrive = () => false;

  /// In a car: when the board last said anything; when STOP was pressed, and when that held no
  /// longer (both 0: never); the earliest that counts as this trip's.
  double _boardSaid = 0, _heldAt = 0, _freeAt = 0;
  double? _tripFrom;
  (WdSession, double)? _before; // the drive that kept lines last went to, and until when they do
  final _late = <String>{}; // the drives before this one that got lines since they were over
  bool _dayAsked = false;

  /// How long a radio without a date waits for one, from the board's first line on: the Recon's
  /// clock tells at once where it has one (car_mode.dart), the satellites' takes a while.
  @visibleForTesting
  static Duration dayWait = const Duration(seconds: 15);

  /// The app's clock was put right (steady.dart): what it stamped [from] .. [to] was [by] seconds
  /// later, and is dated so.
  void clockSet(double from, double to, double by) => _redate(from, to, by);

  WdSession _newRun(double at, [String note = '']) {
    _tripFrom = math.min(at, _tripSince(_now()));
    var id = 'L${_nextLocal++}';
    while (sessions.containsKey(id)) {
      id = 'L${_nextLocal++}';
    }
    final s = WdSession(id, at, note: note)..counted = _keeping;
    sessions[id] = s;
    currentId = id;
    paused = false;
    miles._started(s);
    _runChanged(s);
    _stateChanged(now: true);
    _changed();
    return s;
  }

  /// Ends [c] and saves it to the history (an empty one is dropped). True when it was kept.
  bool _end(WdSession c, double at) {
    c.end = math.max(at, c.start);
    if (currentId == c.id) {
      currentId = null;
      paused = false;
    }
    _stateChanged(now: true);
    if (c.devices.isEmpty && c.size == 0) {
      sessions.remove(c.id);
      _runGone(c.id);
      miles._gone(c.id);
      _changed();
      return false;
    }
    _dirty.add(c.id);
    _runChanged(c);
    miles._ended(c.id);
    _changed();
    onSaved?.call(c);
    unawaited(_backupSaved(c)); // its WiGLE CSV and KMZ where a file manager reaches them
    return true;
  }

  /// Starts a wardrive (sessions mode's Start; in always-on mode it ends the running one and
  /// starts the next): on the dashboard when it is the source, else on the phone.
  Future<WdSession> startSession({String note = '', double? at}) async {
    final early = !read;
    if (early) await load();
    if (_held) _freeAt = _now();
    final b = _backend;
    if (b is Dashboard) {
      final r = await b.post('/api/wardrive/session', {'note': note}, okToast: 'new wardrive session');
      final id = _i(r?['session']);
      if (id != null) {
        final s = _dashRun('D$id', _now());
        if (note.isNotEmpty) s.note = note;
        _changed();
        return s;
      }
    }
    final c = current;
    if (c != null && early && !c.remote && oneDrive()) {
      // tapped before it was known that one is still open (the radio just came on): it goes on
      resume();
      return c;
    }
    if (c != null) _end(c, at ?? math.max(c.last, _now()));
    return _newRun(at ?? _now(), note);
  }

  /// What was kept is read: which wardrive runs is known.
  bool get read => !_keeping || _ready;

  /// Stopped to stay stopped, in always-on mode too: a car's STOP holds until START, a change of
  /// mode, or the next trip (wd_trip.dart).
  bool get held => _held && oneDrive();

  /// Stops the running phone wardrive and saves it; null when none was running or it heard
  /// nothing (then it is dropped). A dashboard wardrive is the dashboard's to end. In always-on mode
  /// the next line heard begins another; not in a car ([held]).
  WdSession? stopSession({double? at}) {
    final c = current;
    if (c == null || c.remote) return null;
    if (oneDrive()) _heldAt = _now();
    return _end(c, math.max(at ?? _now(), c.last)) ? c : null;
  }

  /// Pauses the running wardrive (see [paused]); [resume] goes on with it.
  void pause() {
    final c = current;
    if (c == null || c.remote || paused) return;
    paused = true;
    _pausedAt = _now();
    _stateChanged(now: true);
    _changed();
  }

  void resume() {
    if (!paused) return;
    paused = false;
    // the pause is not quiet: an always-on wardrive goes on from now
    final c = current;
    if (c != null) c.last = math.max(c.last, _now());
    _stateChanged(now: true);
    _changed();
  }

  /// A saved wardrive's note (its title when set).
  void rename(String id, String note) {
    final s = sessions[id];
    if (s == null) return;
    s.note = note.trim();
    if (s.ended) _dirty.add(id);
    _runChanged(s);
    _changed();
  }

  /// Forgets one wardrive (devices no other wardrive heard go from the all-time list too),
  /// or everything.
  void clear({String? session}) {
    if (persist && identical(this,Wardrive.I)) AirLog.clear(session);
    if (session == null) {
      _deleted.addAll(sessions.keys);
      devices.clear();
      sessions.clear();
      flagged.clear();
      _byNode.clear();
      currentId = null;
      miles._cleared();
      if (_keeping) _dbClearAll();
    } else {
      sessions.remove(session);
      _dirty.remove(session);
      _deleted.add(session);
      miles._gone(session);
      // its devices that no other wardrive heard (a device heard with nothing recording,
      // in no wardrive, is not one of them: it stays)
      final gone = <String>[];
      for (final e in devices.entries) {
        final d = e.value;
        if (!d.sessions.contains(session)) continue;
        _mutG(e.key, d, (x) => x.sessions.remove(session));
        if (d.sessions.isEmpty) gone.add(e.key);
      }
      for (final e in flagged.entries) {
        if (!identical(devices[e.key], e.value)) e.value.sessions.remove(session);
        if (e.value.sessions.isEmpty) gone.add(e.key);
      }
      for (final k in gone) {
        devices.remove(k);
        flagged.remove(k);
      }
      if (currentId == session) currentId = null;
      _stateChanged();
      if (_keeping) _dbDeleteRun(session, gone);
    }
    _changed();
  }

  /// Deletes a saved wardrive.
  void deleteWardrive(String id) => clear(session: id);

  // ------------------------------------------------------------------ input

  /// One console line of the board the wardrive records from; true when it was a WD line
  /// (live, or WDR from a catch-up) that was kept. A numbered line the phone already had is
  /// skipped; WDSINCE and WDDONE move the catch-up along.
  bool ingestLine(String line, {double? ts, String? node}) {
    final l = line.trimLeft();
    final now = ts ?? _now();
    final again = l.startsWith('WDR ');
    try {
      if (l.startsWith('WDSINCE ') || l.startsWith('WDDONE ')) {
        final j = jsonDecode(l.substring(l.indexOf(' ') + 1));
        if (j is Map) {
          l.startsWith('WDSINCE ') ? replay.since(j.cast<String, dynamic>(), now) : replay.done(j.cast<String, dynamic>(), now);
          _tripCaught();
        }
        return false;
      }
      if (!again && !l.startsWith('WD ')) return false;
      final j = jsonDecode(l.substring(again ? 4 : 3));
      if (j is! Map) return false;
      final o = j.cast<String, dynamic>();
      final boot = '${o['boot'] ?? ''}', seq = _i(o['seq']);
      if (again) replay.moving(now);
      if (boot.isNotEmpty && seq != null && seq > 0 && !replay.take(boot, seq, now)) return false;
      return again ? _caughtUp(o, now, node) : ingest(o, ts: ts, node: node);
    } catch (_) {
      return false; // a torn line
    }
  }

  /// A line from a catch-up (WDR): heard "age" ms before it came, so it goes in at that time
  /// and where the phone was then. A position of the board's own GPS stands (it was there);
  /// one the board had from the phone gives way to the phone's own track, which kept going
  /// while the link was down; with no track then, the board's copy is the best there is.
  bool _caughtUp(Map<String, dynamic> o, double now, String? node) {
    final at = now - (_num(o['age'], 0, 1e11) ?? 0) / 1000;
    final own = o['gsrc'] == 'onboard' && _num(o['lat'], -90, 90) != null && _num(o['lon'], -180, 180) != null;
    var p = o;
    if (!own) {
      final f = whereAt(at);
      if (f != null) p = {...o, 'lat': f.lat, 'lon': f.lon, 'acc': f.acc};
    }
    replay.replayed++;
    return ingest(p, ts: at, node: node, caughtUp: true);
  }

  static String kindOf(String t) => switch (t.toLowerCase()) {
    'wifi' || 'wifi5' || 'wifi6' || 'wlan' => 'wifi',
    'ble' || 'bt' => 'ble',
    'zigbee' || '154' || '802154' || '802.15.4' || 'zb' => 'zigbee',
    final o => o,
  };

  static String bandOf(String kind, int? ch, Object? band) {
    final b = '${band ?? ''}'.toLowerCase().replaceAll('ghz', '').trim();
    if (b.isNotEmpty) {
      if (b.startsWith('2')) return '2.4';
      if (b.startsWith('5')) return '5';
      if (b.startsWith('6')) return '6';
      return b;
    }
    return switch (kind) {
      'wifi' => (ch != null && ch > 14) ? '5' : '2.4',
      _ => kind,
    };
  }

  /// The wardrive a line at [now] goes to; null when none is running in sessions mode.
  /// [caughtUp]: a line from a catch-up, heard a while ago.
  WdSession? _runFor(double now, {bool caughtUp = false}) {
    if (_backend is Dashboard && _dashSession.isNotEmpty) return _dashRun(_dashSession, now);
    if (oneDrive()) return caughtUp ? _tripKept(now) : _tripLive(now);
    // paused: what is heard meanwhile goes to no wardrive (a caught-up line from before the
    // pause still goes to it)
    if (paused && current != null && !(caughtUp && now < _pausedAt)) return null;
    var c = current;
    if (c != null && c.remote) {
      _end(c, c.last); // the dashboard is not the source any more
      c = null;
    }
    // A long gap ends an always-on wardrive, but not one a catch-up is still filling (the
    // board heard things meanwhile; its lines come back after this one), nor for a line from
    // that catch-up itself.
    if (c != null && mode == WdMode.always && now - c.last > wdSessionGapS && !caughtUp && !replay.pending) {
      _end(c, c.last);
      c = null;
    }
    if (c != null && caughtUp && now < c.start) {
      if (mode == WdMode.sessions) return null; // heard before this wardrive was started
      c.start = now;
    }
    if (c != null) return c;
    return mode == WdMode.always ? _newRun(now) : null;
  }

  /// One WD object (already JSON-decoded), the firmware's fields: t, mac, ssid, ch, rssi,
  /// sec, hidden, wps, std, rate, cc, vend / name, rnd, mfr, app, tx, fl, svc; lat, lon, acc;
  /// new; boot, seq (a board that keeps its lines). Optional: band, node. [caughtUp]: from a
  /// catch-up, [ts] when it was heard.
  bool ingest(Map<String, dynamic> o, {double? ts, String? node, bool side = false, bool caughtUp = false}) {
    if (_keeping && !_ready) {
      // before the database is read: taken in order once it is
      final at = ts ?? _now();
      _waiting.add(() => ingest(o, ts: at, node: node, side: side, caughtUp: caughtUp));
      unawaited(load());
      return true;
    }
    final kind = kindOf('${o['t'] ?? ''}');
    final mac = '${o['mac'] ?? ''}'.toUpperCase();
    if (kind.isEmpty || mac.isEmpty) return false;
    if ((kind == 'wifi' || kind == 'ble') && mac.length != 17) return false;
    final now = ts ?? _now();
    lastLine = math.max(lastLine, now);
    final nd0 = (node ?? '${o['node'] ?? ''}').toUpperCase();
    final heardBy = nd0.isNotEmpty ? nd0 : selfNode;
    nodeLast[heardBy] = math.max(nodeLast[heardBy] ?? 0, now);
    // Not recording (Manual, nothing started): the sighting still shows live (devices and the
    // map), it just goes in no wardrive.
    final run = side ? null : _runFor(now, caughtUp: caughtUp);
    ingested++;
    final rssi = _num(o['rssi'], -127, 20)?.round();
    var lat = _num(o['lat'], -90, 90), lon = _num(o['lon'], -180, 180);
    var acc = _num(o['acc'], 0, 100000);
    final gs = o['gsrc'];
    if (lat != null && lon != null && (gs == 'onboard' || gs == 'phone') && (heardBy == selfNode || heardBy == 'LOCAL')) {
      // this phone's board's line, placed by its GPS or this phone's: in the track's frame (another
      // node's GPS has no offset to this phone's)
      if (gs == 'onboard') acc = _boardAccOf(acc, live: false);
      final m = inFrame(WdFix(lat, lon, acc), board: gs == 'onboard');
      final localLive=!caughtUp && !side;
      final recent=fix;
      final outside=recent!=null && Geolocator.distanceBetween(recent.lat,recent.lon,m.lat,m.lon)>
          50+65*(now-fixTs).clamp(0,6);
      if(localLive && ((gs=='onboard' && _lostBoard) || outside || (acc??0)>60)){
        lat=lon=acc=null;
      }else{
        if (gs == 'onboard' && localLive && !(lat == 0 && lon == 0)) _boardHeard(m, now);
        lat = m.lat;
        lon = m.lon;
      }
    }
    if (lat == null || lon == null || (lat == 0 && lon == 0)) {
      lat = lon = acc = null;
      // no position of its own: a line of the board the phone carries (its own wardriver, no node
      // named, or this board's id) is where the phone is; a remote wardriver's is at that node's
      // place when the app knows it (its GPS, where it was placed), else nowhere: never the phone's
      final own = heardBy == selfNode || heardBy == 'LOCAL';
      final f = own ? _freshFix(now) : nodePlace?.call(heardBy);
      if (f != null) {
        lat = f.lat;
        lon = f.lon;
        acc = f.acc;
      }
    }
    final nd = heardBy;
    final key = '$kind|$mac';
    _heard(mac, now);
    _noteNode(nd, now);
    // the device's own record: in memory, or made up from this line until the stored one
    // is read back (its changes then applied to that)
    final g = _touch(key, mac, kind, now, run);
    _mutG(key, g, (d) {
      if (now < d.first) d.first = now; // caught up from before it was first seen live
      _apply(d, o, now, rssi, lat, lon, acc, nd);
      if (run != null) d.sessions.add(run.id);
    });
    // heard live (a catch-up's lines are the past): a flagged device alerts as a detection would
    if (!caughtUp) onHeard?.call(g, nd, rssi, now);
    onPlaced?.call(g, nd, now, lat != null && lon != null ? WdFix(lat, lon, acc) : null, own: nd == selfNode || nd == 'LOCAL', live: !caughtUp);
    if (run == null) {
      _changed();
      return true;
    }
    final rd = _touchRun(run, key, g, now);
    if (!identical(rd, g)) {
      _mutR(run, key, rd, (d) {
        if (now < d.first) d.first = now;
        _apply(d, o, now, rssi, lat, lon, acc, nd);
      });
    }
    _lastOf(run, now);
    if (nd != 'LOCAL') run.nodes.add(nd);
    _runChanged(run);
    if (lat != null && lon != null) _sighting(run, WdObs(now, mac, kind, rssi, lat, lon, acc, run.id, nd));
    _changed();
    return true;
  }

  /// The all-time record of [key] (moved to the end: heard most recently). Not in memory:
  /// a new one, which with the database is made up until the stored one comes back.
  WdDevice _touch(String key, String mac, String kind, double first, WdSession? run) {
    final had = devices.remove(key);
    if (had != null) return devices[key] = had..touched();
    final f = flagged[key];
    if (f != null && !_pend.containsKey(key)) return devices[key] = f..touched();
    final g = devices[key] = WdDevice(mac, kind)..first = first;
    if (_keeping) {
      _pend[key] = [];
      if (run != null) _freshFor[key] = run.id;
    } else if (run != null) {
      run.fresh++; // never heard before: everything heard is in memory
    }
    return g;
  }

  /// [run]'s own record of [key] (a copy of what [g] is, heard first [now]).
  WdDevice _touchRun(WdSession run, String key, WdDevice g, double now) {
    final had = run.devices.remove(key);
    if (had != null) return run.devices[key] = had..touched();
    final rd = run.devices[key] = WdDevice.seed(g, now)..sessions = {run.id};
    if (_keeping) _pendR['${run.id}|$key'] = [];
    return rd;
  }

  /// A positioned sighting: with the database written with the next write (and counted),
  /// without it kept in the wardrive.
  void _sighting(WdSession run, WdObs o) {
    if (_keeping) {
      _obsOut.add(o);
      run.nObs++;
    } else {
      run.obs.add(o);
    }
  }

  /// One line's fields into a device record (the all-time one or a wardrive's own).
  void _apply(WdDevice d, Map<String, dynamic> o, double now, int? rssi, double? lat, double? lon, double? acc, String nd) {
    final kind = d.kind;
    if (rssi != null && now >= d.rssiNowTs) {
      d.rssiNow = rssi;
      d.rssiNowTs = now;
    }
    var name = '${(kind == 'wifi' ? o['ssid'] : o['name']) ?? ''}';
    // an 802.15.4 device has no name: its network (PAN) says which one it is
    if (name.isEmpty && kind == 'zigbee' && '${o['pan'] ?? ''}'.isNotEmpty) name = 'PAN ${o['pan']}';
    if (name.length > 64) name = name.substring(0, 64);
    if (name.isNotEmpty) d.name = name;
    final sec = '${o['sec'] ?? ''}';
    if (sec.isNotEmpty) d.sec = sec;
    d.ch = _i(o['ch']) ?? d.ch;
    d.band = bandOf(kind, d.ch, o['band']);
    d.mfr = _i(o['mfr']) ?? d.mfr;
    d.app = _i(o['app']) ?? d.app;
    d.tx = _i(o['tx']) ?? d.tx;
    d.fl = _i(o['fl']) ?? d.fl;
    d.rate = _i(o['rate']) ?? d.rate;
    if (o['std'] != null && '${o['std']}'.isNotEmpty) d.std = '${o['std']}';
    if (o['cc'] != null && '${o['cc']}'.isNotEmpty) d.cc = '${o['cc']}';
    if (o.containsKey('hidden')) d.hidden = _truthy(o['hidden']);
    if (o.containsKey('wps')) d.wps = _truthy(o['wps']);
    if (o.containsKey('rnd')) d.rnd = _truthy(o['rnd']);
    if (o['svc'] is List) d.svc = {...d.svc, for (final s in o['svc'] as List) '$s'.toUpperCase()}.toList()..sort();
    final vend = o['vend'] ?? o['vendor'];
    if (vend is List) {
      d.vend = {...d.vend, for (final s in vend) '$s'.toUpperCase()}.toList();
    } else if (vend is String && vend.isNotEmpty) {
      d.maker = vend;
    }
    if (d.maker.isEmpty) d.maker = makerOf(d) ?? '';
    if (nd.isNotEmpty) {
      d.node = nd;
      d.by.add(nd);
    }
    // Position: where it was loudest (with a fix).
    final better = lat != null && (d.lat == null || (rssi != null && (d.rssi == null || rssi > d.rssi!)));
    if (better) {
      d.lat = lat;
      d.lon = lon;
      d.acc = acc;
    }
    // the loudest it was ever heard: a first fix heard faintly never lowers it
    if (rssi != null && (d.rssi == null || rssi > d.rssi!)) d.rssi = rssi;
    d.last = math.max(d.last, now);
    d.seen++;
  }

  /// The maker: the line's own, the BLE company ID, else the MAC's OUI (not for random addresses).
  static String? makerOf(WdDevice d) {
    if (d.mfr != null) {
      final c = Lookup.I.companyName(d.mfr!);
      if (c != null) return c;
    }
    if (d.rnd || Lookup.randomMac(d.mac)) return null;
    return Lookup.I.vendor(d.mac);
  }

  // ------------------------------------------------------------------ dashboard

  /// Loads the dashboard's wardrive devices (this session, or the whole history) and merges them.
  Future<void> refreshDashboard({bool history = false}) async {
    final b = _backend;
    if (b is! Dashboard) return;
    final j = await b.getJson('/api/wardrive?scope=${history ? 'history' : 'session'}', timeout: const Duration(seconds: 30));
    if (j is! Map) return;
    mergeDashboard(j.cast<String, dynamic>());
  }

  /// The dashboard's wardrive [id] as the running one; the one before it (and a phone
  /// wardrive) ends and is saved.
  WdSession _dashRun(String id, double at) {
    final c = current;
    if (c != null && c.id != id) _end(c, c.last);
    _dashSession = id;
    final s = sessions.putIfAbsent(id, () => WdSession(id, at, remote: true)..counted = _keeping);
    s.end = null;
    _dirty.remove(id);
    if (currentId != id) _stateChanged();
    currentId = id;
    _runChanged(s);
    return s;
  }

  /// One /api/wardrive reply: {session, session_start, devices: [{mac, kind, name, sec, ch,
  /// mfr, app, rssi, lat, lon, acc, first, last, seen, node, rnd, now, vendor}]}.
  void mergeDashboard(Map<String, dynamic> j) {
    if (_keeping && !_ready) {
      _waiting.add(() => mergeDashboard(j));
      unawaited(load());
      return;
    }
    final sid = _i(j['session']);
    if (sid != null) _dashRun('D$sid', _d(j['session_start']) ?? _now());
    for (final r in (j['devices'] as List? ?? const [])) {
      if (r is Map) _mergeRemote(r.cast<String, dynamic>());
    }
    // new in this wardrive = first heard after it began (a device it heard again from an
    // earlier one is not new), counted from the merged first-heard times
    final s = sessions[_dashSession];
    if (s != null) {
      s.fresh = s.devices.values.where((d) => d.first >= s.start).length;
      _runChanged(s);
    }
    _changed();
  }

  /// The dashboard's whole wardrive history kept on the phone (mirror.dart), whichever
  /// connection is the main one: merged into the all-time list, no wardrive of its own.
  /// With the database only what changed since the last one is merged (a record the
  /// dashboard has not heard again is the same as before), and devices not in memory are
  /// merged in the database, not brought into memory.
  void keepHistory(List devices) {
    if (_keeping && !_ready) {
      _waiting.add(() => keepHistory(devices));
      unawaited(load());
      return;
    }
    final rows = <Map<String, dynamic>>[];
    var top = _histMark;
    for (final r in devices) {
      if (r is! Map) continue;
      final m = {...r.cast<String, dynamic>(), 'now': false};
      final last = _d(m['last']) ?? _d(m['first']) ?? 0;
      top = math.max(top, last);
      // a minute of slack: a record the dashboard updated while the last pull was read
      if (_keeping && _histMark > 0 && last < _histMark - 60) continue;
      rows.add(m);
    }
    if (_keeping) {
      _coldMerge(rows);
      _histMark = top;
      _stateChanged();
    } else {
      for (final r in rows) {
        _mergeRemote(r);
      }
    }
    _changed();
  }

  /// The newest record of the dashboard's history merged so far (what the next one skips).
  double _histMark = 0;

  void _mergeRemote(Map<String, dynamic> r) {
    final kind = kindOf('${r['kind'] ?? ''}');
    final mac = '${r['mac'] ?? ''}'.toUpperCase();
    if (kind.isEmpty || mac.isEmpty) return;
    final first = _d(r['first']) ?? _now(), last = _d(r['last']) ?? first;
    final key = '$kind|$mac';
    final d = _touch(key, mac, kind, first, null);
    _heard(mac, last);
    final node = '${r['node'] ?? ''}'.toUpperCase();
    _noteNode(node, last);
    _mutG(key, d, (x) => _mergeInto(x, r, first, last));
    final sid = _dashSession;
    if (r['now'] == true && sid.isNotEmpty) {
      _mutG(key, d, (x) => x.sessions.add(sid));
      final s = sessions[sid];
      if (s != null) {
        // the dashboard's wardrive and the all-time list share the record
        final had = s.devices.remove(key);
        s.devices[key] = d;
        if (had == null && _keeping) _pendR['$sid|$key'] = [];
        if (_keeping) _dirtyR.add('$sid|$key');
        if (d.node.isNotEmpty) s.nodes.add(d.node);
        s.last = math.max(s.last, d.last);
        _runChanged(s);
      }
    }
  }

  /// One dashboard record's fields into [d] (first heard [first], last [last]).
  void _mergeInto(WdDevice d, Map<String, dynamic> r, double first, double last) {
    final kind = d.kind;
    d.first = math.min(d.first, first);
    d.last = math.max(d.last, last);
    d.seen = math.max(d.seen, _i(r['seen']) ?? 1);
    if ('${r['name'] ?? ''}'.isNotEmpty) d.name = '${r['name']}';
    if ('${r['sec'] ?? ''}'.isNotEmpty) d.sec = '${r['sec']}';
    d.ch = _i(r['ch']) ?? d.ch;
    d.band = bandOf(kind, d.ch, r['band']);
    d.mfr = _i(r['mfr']) ?? d.mfr;
    d.app = _i(r['app']) ?? d.app;
    if (r.containsKey('rnd')) d.rnd = _truthy(r['rnd']);
    if ('${r['node'] ?? ''}'.isNotEmpty) {
      d.node = '${r['node']}'.toUpperCase();
      d.by.add(d.node);
    }
    if (r['vendor'] is String && (r['vendor'] as String).isNotEmpty) d.maker = r['vendor'];
    if (d.maker.isEmpty) d.maker = makerOf(d) ?? '';
    final rssi = _i(r['rssi']);
    final rnow = _i(r['rnow']);
    if (rnow != null && last >= d.rssiNowTs) {
      d.rssiNow = rnow;
      d.rssiNowTs = last;
    }
    final lat = _num(r['lat'], -90, 90), lon = _num(r['lon'], -180, 180);
    if (lat != null && lon != null && (d.lat == null || (rssi != null && (d.rssi == null || rssi > d.rssi!)))) {
      d.lat = lat;
      d.lon = lon;
      d.acc = _d(r['acc']);
      d.rssi = rssi ?? d.rssi;
    } else if (rssi != null && (d.rssi == null || rssi > d.rssi!)) {
      d.rssi = rssi;
    }
  }

  /// Where a device was heard (every wardrive), newest first: the phone's sightings (with
  /// the database the newest [limit]; [sightingCount] says how many there are), and the
  /// dashboard's when it is the source.
  Future<List<WdObs>> sightings(WdDevice d, {int limit = 1000}) async => (await sightingsCounted(d, limit: limit)).$1;

  /// [sightings], and how many there are in all (the phone's every one, and the
  /// dashboard's).
  Future<(List<WdObs>, int)> sightingsCounted(WdDevice d, {int limit = 1000}) async {
    final out = _db != null
        ? await _dbSightings(d, limit)
        : [
            for (final o in obs)
              if (o.mac == d.mac && o.kind == d.kind) o,
          ];
    var n = _db != null ? await sightingCount(d) : out.length;
    final b = _backend;
    if (b is Dashboard) {
      final j = await b.getJson('/api/wardrive/device/${d.mac}?kind=${d.kind}');
      if (j is Map && j['sightings'] is List) {
        for (final s in j['sightings'] as List) {
          final m = (s as Map).cast<String, dynamic>();
          final la = _d(m['lat']), lo = _d(m['lon']);
          if (la == null || lo == null) continue;
          out.add(WdObs(_d(m['ts']) ?? 0, d.mac, d.kind, _i(m['rssi']), la, lo, _d(m['acc']), 'D${m['session'] ?? ''}'));
          n++;
        }
      }
    }
    out.sort((a, b) => b.ts.compareTo(a.ts));
    return (out, n);
  }

  // ------------------------------------------------------------------ queries

  /// A wardrive's devices (or every device), of the picked nodes ([pick]; [allNodes] ignores
  /// it), as held in memory: with the database the ones heard lately (the live screens);
  /// [query] reaches every one.
  List<WdDevice> inScope({String? session, bool allNodes = false}) {
    final l = session == null ? devices.values : (sessions[session]?.devices.values ?? const <WdDevice>[]);
    return [
      for (final d in l)
        if (allNodes || _picked(d)) d,
    ];
  }

  WdStats stats({String? session, double? now}) {
    final t = now ?? _now();
    final st = WdStats();
    final makers = <String, int>{};
    final h0 = (t ~/ 3600 - 23) * 3600.0;
    st.hourStart = h0;
    for (final d in inScope(session: session)) {
      st.total++;
      st.byKind[d.kind] = (st.byKind[d.kind] ?? 0) + 1;
      final band = d.band.isEmpty ? bandOf(d.kind, d.ch, null) : d.band;
      st.byBand[band] = (st.byBand[band] ?? 0) + 1;
      if (d.placed) st.placed++;
      if (d.isWifi) {
        final s = d.sec.isEmpty ? 'unknown' : d.sec;
        st.bySec[s] = (st.bySec[s] ?? 0) + 1;
        if (d.open) st.open++;
        if (d.hidden) st.hidden++;
        if (d.wps) st.wps++;
        if (d.ch != null && d.ch! > 0) st.byCh[d.ch!] = (st.byCh[d.ch!] ?? 0) + 1;
      }
      final mk = d.maker.isNotEmpty ? d.maker : (d.rnd || Lookup.randomMac(d.mac) ? 'Random address' : 'Unknown');
      makers[mk] = (makers[mk] ?? 0) + 1;
      final i = ((d.first - h0) ~/ 3600);
      if (i >= 0 && i < 24) st.newPerHour[i]++;
      if (t - d.first < 3600) st.newHour++;
    }
    st.byMaker = [for (final e in makers.entries) (e.key, e.value)]..sort((a, b) => b.$2.compareTo(a.$2));
    if (st.byMaker.length > 10) st.byMaker = st.byMaker.sublist(0, 10);
    return st;
  }

  /// The wardriving half of the Metrics view, the same keys as wardrive.py metrics().
  Map<String, dynamic> metrics(double since, double until, {String? node, String? dom, required int bucket, required double start, required int nb}) {
    final rows = [
      for (final d in devices.values)
        if (d.last >= since && d.first <= until && (node == null || d.node == node) && (dom == null || (dom == 'wifi' ? d.isWifi : d.kind == dom))) d,
    ];
    final newSeries = <String, List<int>>{'wifi': List.filled(nb, 0), 'ble': List.filled(nb, 0)};
    final kinds = <String, int>{'wifi': 0, 'ble': 0};
    final perNode = <String, int>{}, perMaker = <String, int>{}, perSec = <String, int>{};
    final perCh = <int, int>{};
    var nw = 0, placed = 0, open = 0;
    for (final d in rows) {
      kinds[d.kind] = (kinds[d.kind] ?? 0) + 1;
      if (d.first >= since) {
        nw++;
        final i = math.min(nb - 1, math.max(0, (d.first - start) ~/ bucket));
        newSeries.putIfAbsent(d.kind, () => List.filled(nb, 0))[i]++;
      }
      if (d.placed) placed++;
      if (d.node.isNotEmpty) perNode[d.node] = (perNode[d.node] ?? 0) + 1;
      if (d.isWifi) {
        final s = d.sec.isEmpty ? 'unknown' : d.sec;
        perSec[s] = (perSec[s] ?? 0) + 1;
        if (s == 'open') open++;
        if (d.ch != null && d.ch! > 0) perCh[d.ch!] = (perCh[d.ch!] ?? 0) + 1;
      }
      final mk = d.maker.isNotEmpty ? d.maker : (d.rnd ? 'Random address' : 'Unknown');
      perMaker[mk] = (perMaker[mk] ?? 0) + 1;
    }
    List<Map<String, dynamic>> top(Map<String, int> m, int n) {
      final l = m.entries.toList()..sort((a, b) => b.value.compareTo(a.value));
      return [
        for (final e in l.take(n)) {'name': e.key, 'count': e.value},
      ];
    }

    final nodes = perNode.entries.toList()..sort((a, b) => b.value.compareTo(a.value));
    return {
      'total': rows.length,
      'new': nw,
      'wifi': kinds['wifi'] ?? 0,
      'ble': kinds['ble'] ?? 0,
      'placed': placed,
      'open': open,
      'nodes': perNode.length,
      'new_series': newSeries,
      'by_node': [
        for (final e in nodes) {'id': e.key, 'count': e.value},
      ],
      'by_maker': top(perMaker, 10),
      'by_sec': top(perSec, 8),
      'by_ch': [
        for (final c in (perCh.keys.toList()..sort())) {'ch': c, 'count': perCh[c]},
      ],
    };
  }

  // ------------------------------------------------------------------ WiGLE CSV

  /// The app's release, written into the WiGLE pre-header.
  static String appRelease = appVersion;

  /// The system it runs on, the pre-header's release (WiGLE's app writes Android's release
  /// there; a test sets its own).
  static String osRelease = Platform.operatingSystem;

  /// The first two lines of a WiGLE CSV file, format 1.6 (api.wigle.net/csvFormat.html):
  /// the pre-header (the app, the wardriver, and where on which planet) and the 14 columns,
  /// as WiGLE's own Android app writes them (ObservationUploader.java).
  static String get wigleHead =>
      'WigleWifi-1.6,appRelease=${_preVal(appRelease)},model=OUI-SPY Mesh,release=${_preVal(osRelease)},device=OUI-SPY wardriver,'
      'display=,board=,brand=colonelpanic.tech,star=Sol,body=3,subBody=0\n'
      'MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,CurrentLatitude,CurrentLongitude,'
      'AltitudeMeters,AccuracyMeters,RCOIs,MfgrId,Type\n';

  /// A pre-header value: no comma, quote or line break (nothing there needs quoting).
  static String _preVal(String v) => v.replaceAll(RegExp(r'[,"\r\n]'), '_');

  static const _auth = {
    'open': '',
    'WEP': '[WEP]',
    'WPA': '[WPA-PSK-CCMP]',
    'WPA2': '[WPA2-PSK-CCMP]',
    'WPA3': '[WPA3-SAE-CCMP]',
    'WPA2/WPA3': '[WPA2-PSK-CCMP][WPA3-SAE-CCMP]',
  };

  /// WiGLE's AuthMode for our security name, in Android's capability tags as WiGLE's app
  /// writes them ("[WPA2-PSK-CCMP][WPS][ESS]"): blank when we don't know it (never "[ESS]"
  /// alone, which WiGLE takes as open), a name we have no mapping for passed through as a
  /// tag. [wps]: the network offers WPS.
  static String wigleAuth(String sec, {bool wps = false}) {
    if (sec.isEmpty) return '';
    final t = _auth[sec] ?? '[${sec.replaceAll(RegExp(r'[\[\],"\r\n]'), '')}]';
    return '$t${wps ? '[WPS]' : ''}[ESS]';
  }

  /// One CSV field quoted as WiGLE's app quotes it (Apache Commons CSV, RFC 4180, minimal):
  /// when it starts with a space, a control character, '!', '"' or '#', ends with a space or
  /// a control character, or holds a comma, a quote or a line break; quotes doubled.
  static String wigleField(String s) {
    if (s.isEmpty) return '';
    var q = s.codeUnitAt(0) <= 0x23 || s.codeUnitAt(s.length - 1) <= 0x20;
    if (!q) {
      for (final c in s.codeUnits) {
        if (c == 0x2c || c == 0x22 || c == 0x0a || c == 0x0d) {
          q = true;
          break;
        }
      }
    }
    return q ? '"${s.replaceAll('"', '""')}"' : s;
  }

  static String _utc(double ts) {
    final t = DateTime.fromMillisecondsSinceEpoch((ts * 1000).floor(), isUtc: true);
    String p(int v) => v.toString().padLeft(2, '0');
    return '${t.year.toString().padLeft(4, '0')}-${p(t.month)}-${p(t.day)} ${p(t.hour)}:${p(t.minute)}:${p(t.second)}';
  }

  /// A Wi-Fi channel's centre frequency in MHz ([band] '2.4', '5' or '6' when known), null
  /// when there is no such channel.
  static int? wifiMhz(int? ch, [String band = '']) {
    if (ch == null || ch <= 0) return null;
    if (band == '6') return ch == 2 ? 5935 : (ch <= 233 ? 5950 + 5 * ch : null);
    if (band == '2.4' || (band.isEmpty && ch <= 14)) return ch == 14 ? 2484 : (ch <= 13 ? 2407 + 5 * ch : null);
    if (ch >= 182 && ch <= 196) return 4000 + 5 * ch; // 4.9 GHz (Japan)
    return ch >= 32 && ch <= 177 ? 5000 + 5 * ch : null;
  }

  /// One WiGLE 1.6 row, as WiGLE's app writes one: the MAC lower case; Wi-Fi with its channel
  /// and frequency, its RCOIs and MfgrId blank; BLE as "Misc [LE]" on channel 0 with its
  /// manufacturer's company ID (blank when not known, or 0, as WiGLE's app leaves it). Null
  /// for a sighting WiGLE should not get (an audit against WiGLE's format and its app's
  /// source, 2026-11-25):
  ///  - a kind WiGLE has no type for (802.15.4 and the rest);
  ///  - no signal level: none, or 0 and up (an older C5's survey line says 0 for none). WiGLE
  ///    places a network by its strongest reading, and 0 dBm is the strongest there is;
  ///  - no accuracy: a sighting placed at a remote node's last known spot, not by a fix (0
  ///    would read as a perfect fix; WiGLE's app never writes a row without a real one);
  ///  - a Wi-Fi network whose security is not known yet: with no tag WiGLE takes it as open.
  static String? wigleRow(WdDevice d, double ts, int? rssi, double lat, double lon, double? acc) {
    if (rssi == null || rssi >= 0 || acc == null || acc <= 0) return null;
    final mac = d.mac.toLowerCase();
    final r = '$rssi';
    final pos = '${lat.toStringAsFixed(7)},${lon.toStringAsFixed(7)},0,${acc.toStringAsFixed(1)}';
    if (d.kind == 'wifi') {
      if (d.sec.isEmpty) return null;
      return '$mac,${wigleField(d.name)},${wigleField(wigleAuth(d.sec, wps: d.wps))},${_utc(ts)},${d.ch ?? ''},${wifiMhz(d.ch, d.band) ?? ''},$r,$pos,,,WIFI\n';
    }
    if (d.kind == 'ble') {
      final m = d.mfr == null || d.mfr == 0 ? '' : '${d.mfr}';
      return '$mac,${wigleField(d.name)},Misc [LE],${_utc(ts)},0,,$r,$pos,,$m,BLE\n';
    }
    return null;
  }

  /// WiGLE's file name, as WiGLE's own app names its files (WigleWifi_yyyyMMddHHmmss).
  static String wigleStamp([DateTime? at]) {
    final t = at ?? timeNow();
    String p(int v) => v.toString().padLeft(2, '0');
    return 'WigleWifi_${t.year}${p(t.month)}${p(t.day)}${p(t.hour)}${p(t.minute)}${p(t.second)}';
  }

  /// WiGLE CSV (format 1.6), one row per positioned sighting ([wigleRow] says which), oldest
  /// first, for one wardrive (only its own sightings) or all. Only sightings: a device heard
  /// with none of its own in the wardrive (heard while paused, with nothing recording, by a
  /// node not picked) has no row, never one made up from its loudest place and last time.
  /// A network heard again has a row only when WiGLE's own app would keep one ([WigleThin]):
  /// the file is the one WiGLE's app would have made of the same drive. Every sighting stays in
  /// the CSV log and the JSON record (the whole database, for the records).
  /// With [out] (an upload): only the sightings WiGLE has not had yet, the repeat rule going on
  /// from the last row WiGLE has of each network; each one written, or kept back by the rule,
  /// noted in [out] (marked once WiGLE takes the file).
  String wigleCsv({String? session, WigleOut? out}) {
    final b = StringBuffer(wigleHead);
    final rows = <(double, int, WdObs, WdDevice, String)>[];
    final run = session == null ? null : sessions[session];
    if (session != null && run == null) return b.toString();
    var seq = 0; // the order they came in: ties in time as the database has them (its id)
    for (final s in run == null ? sessions.values : [run]) {
      for (final o in s.obs) {
        final key = '${o.kind}|${o.mac}';
        final d = s.devices[key] ?? devices[key];
        if (d == null) continue;
        if (pick.isNotEmpty && (o.node.isNotEmpty ? !pick.contains(o.node) : !_picked(d))) continue;
        if (out != null && o.up != 0) continue;
        final r = wigleRow(d, o.ts, o.rssi, o.lat, o.lon, o.acc);
        if (r == null) continue;
        rows.add((o.ts, seq++, o, d, r));
      }
    }
    rows.sort((a, c) => a.$1 != c.$1 ? a.$1.compareTo(c.$1) : a.$2.compareTo(c.$2));
    final thin = WigleThin();
    if (out != null) {
      // where WiGLE's app would go on from: the last row WiGLE has of each network
      final last = <String, (WdObs, WdDevice?)>{};
      for (final s in sessions.values) {
        for (final o in s.obs) {
          if (o.up != 1) continue;
          final key = '${o.kind}|${o.mac}';
          final had = last[key];
          if (had == null || o.ts > had.$1.ts) last[key] = (o, s.devices[key] ?? devices[key]);
        }
      }
      for (final e in last.entries) {
        final o = e.value.$1;
        thin.seed(e.key, o.ts, o.lat, o.lon, o.rssi ?? -127, e.value.$2?.mfr);
      }
    }
    for (final (_, _, o, d, r) in rows) {
      if (thin.keep('${o.kind}|${o.mac}', o.ts, o.lat, o.lon, o.rssi!, d.mfr)) {
        b.write(r);
        out?.sentObs.add(o);
      } else {
        out?.keptObs.add(o);
      }
    }
    return b.toString();
  }

  /// A WiGLE CSV file's name: WiGLE's own app's (WigleWifi_yyyyMMddHHmmss.csv).
  static String wigleFileName([DateTime? at]) => '${wigleStamp(at)}.csv';

  /// Writes the WiGLE CSV (one wardrive, or all) to the app's documents folder and returns
  /// its path; a wardrive's file is named for its start. Always the app's own file, from what
  /// it holds (no longer the dashboard's export, passed on as it came: WiGLE 1.4 with upper-
  /// case MACs and a network of unknown security as open). With the database the rows are
  /// read and written a few thousand at a time, so a big export never holds the whole file in
  /// memory.
  ///
  /// [fresh]: for an upload. Only the sightings WiGLE has not had yet from this phone, to the
  /// WiGLE account set now (another account has had none of them); the file in a folder of
  /// its own, apart from the exports, its sightings marked as WiGLE's once WiGLE takes it
  /// ([uploadWigle]). A sighting left out (no fix, no signal level, a network's security not
  /// known yet, a node not picked) is not marked: once it can go, it goes.
  Future<String> exportWigle({String? session, bool fresh = false}) async {
    final base = fresh ? Directory('${(await getTemporaryDirectory()).path}/wigle-upload') : await appOwnDir();
    if (fresh) await base.create(recursive: true);
    final st = session == null ? null : sessions[session]?.start;
    var name = wigleFileName(st == null ? null : DateTime.fromMillisecondsSinceEpoch((st * 1000).round()));
    // an upload's file a name of its own: two made in the same second never share one
    if (fresh) name = name.replaceFirst('.csv', '_${timeNow().microsecondsSinceEpoch}.csv');
    final f = File('${base.path}/$name');
    final out = fresh ? WigleOut(await wigleName()) : null;
    if (fresh && _db != null) await _dbWigleAccount(out!.account);
    if (fresh && _db == null && _wigleAcct != out!.account) {
      for (final s in sessions.values) {
        for (final o in s.obs) {
          o.up = 0;
        }
      }
      _wigleAcct = out.account;
    }
    if (_db != null) {
      await _dbWigle(f, session, out: out);
    } else {
      await f.writeAsString(wigleCsv(session: session, out: out));
    }
    if (out != null) _wigleSent[f.path] = out;
    return f.path;
  }

  /// An upload's file -> what it sends and what the repeat rule keeps back, marked once WiGLE
  /// has it.
  final _wigleSent = <String, WigleOut>{};

  /// An upload is going: one at a time, so no two send the same sightings.
  bool _wigleBusy = false;

  /// The WiGLE account the in-memory marks belong to (the database keeps its own).
  String? _wigleAcct;

  /// The sightings in [path] (an upload's file, [exportWigle] fresh) are WiGLE's now: the
  /// next upload leaves them out.
  Future<void> wigleSent(String path) async {
    final s = _wigleSent.remove(path);
    if (s == null) return;
    for (final o in s.sentObs) {
      o.up = 1;
    }
    for (final o in s.keptObs) {
      o.up = 2;
    }
    await _dbWigleUp(s.sentIds, 1);
    await _dbWigleUp(s.keptIds, 2);
  }

  /// How many of [session]'s sightings (or every wardrive's) WiGLE has from this phone.
  Future<int> wigleHas({String? session}) async {
    if (_db != null) return _dbWigleHas(session);
    var n = 0;
    for (final s in session == null ? sessions.values : [?sessions[session]]) {
      n += s.obs.where((o) => o.up == 1).length;
    }
    return n;
  }

  /// Rows (sightings) in a CSV file or string, not counting the two header lines.
  static int csvRows(String csv) => math.max(0, '\n'.allMatches(csv).length - 2);

  // ------------------------------------------------------------------ WiGLE upload

  static const _kName = 'wigle_api_name', _kToken = 'wigle_api_token';

  /// The API name in the preferences (shown in the app); the token, the secret half, in the
  /// Keystore-wrapped store, out of the backups (secrets.dart).
  Future<void> _loadWigle() async {
    if (_wigleName != null) return;
    try {
      final p = await SharedPreferences.getInstance();
      _wigleName = p.getString(_kName) ?? '';
      _wigleToken = await Secrets.read(p, _kToken, old: _kToken);
    } catch (_) {
      _wigleName = _wigleToken = '';
    }
  }

  /// The user's own WiGLE API name (never the token: that stays inside upload).
  Future<String> wigleName() async {
    await _loadWigle();
    return _wigleName ?? '';
  }

  Future<bool> hasWigle() async {
    await _loadWigle();
    return (_wigleName ?? '').isNotEmpty && (_wigleToken ?? '').isNotEmpty;
  }

  /// Keeps the user's WiGLE API name and token (wigle.net, Account, API Token) on the phone.
  /// Empty clears them.
  Future<void> setWigle(String name, String token) async {
    _wigleName = name.trim();
    _wigleToken = token.trim();
    try {
      final p = await SharedPreferences.getInstance();
      if (_wigleName!.isEmpty || _wigleToken!.isEmpty) {
        await p.remove(_kName);
        await Secrets.write(p, _kToken, '', old: _kToken);
        _wigleName = _wigleToken = '';
      } else {
        await p.setString(_kName, _wigleName!);
        await Secrets.write(p, _kToken, _wigleToken!, old: _kToken);
      }
    } catch (_) {}
    notifyListeners();
  }

  /// Changes the API name, keeping the saved token.
  Future<void> renameWigle(String name) async {
    await _loadWigle();
    await setWigle(name, _wigleToken ?? '');
  }

  /// The sightings (rows) in a WiGLE CSV file, not counting its two header lines.
  static Future<int> wigleFileRows(String path) async {
    var n = 0;
    await for (final chunk in File(path).openRead()) {
      for (final b in chunk) {
        if (b == 10) n++;
      }
    }
    return math.max(0, n - 2);
  }

  /// Uploads a WiGLE CSV to the user's WiGLE account (POST /api/v2/file/upload, basic auth),
  /// gzipped as WiGLE's own app sends it (WiGLE takes .gz; a file may be 180 MiB at most, and
  /// a big wardrive goes up in a fraction of the time). No "donate": that would give WiGLE
  /// commercial use of the file, which WiGLE's app asks before it sends; this app never has.
  /// A file with no sighting in it is not sent. WiGLE's warning, if it gives one, is said.
  ///
  /// Sent once, never twice, nothing lost: one upload at a time; a file another upload has
  /// sent some of meanwhile, or made for another WiGLE account than the one set now, is not
  /// sent (made again, it holds only what is still new); the sightings are marked only once
  /// WiGLE has taken the file, so a failure, or the app stopped before it marks them, sends
  /// them again next time rather than never.
  Future<WigleResult> uploadWigle(String path) async {
    if (!await hasWigle()) return const WigleResult(false, 'Set your WiGLE API name and token first.');
    if (_wigleBusy) return const WigleResult(false, 'An upload to WiGLE is going already: wait for it, then upload again.');
    _wigleBusy = true;
    try {
      final pend = _wigleSent[path];
      if (pend != null && pend.account != await wigleName()) {
        _wigleSent.remove(path);
        return const WigleResult(false, 'The WiGLE account changed since this file was made: upload again.');
      }
      if (pend != null && (pend.sentObs.any((o) => o.up != 0) || pend.keptObs.any((o) => o.up != 0) || await _dbWigleAnyUp([...pend.sentIds, ...pend.keptIds]))) {
        _wigleSent.remove(path);
        return const WigleResult(false, 'Another upload sent some of these already: upload again for what is still new.');
      }
      if (!await File(path).exists()) return const WigleResult(false, 'The file to upload is gone: upload again.');
      if (await wigleFileRows(path) == 0) return const WigleResult(false, 'Nothing new to upload.');
      return await _wigleSend(path);
    } finally {
      _wigleBusy = false;
      // an upload's own file: made again for the next one
      if (path.contains('/wigle-upload/')) {
        try {
          await File(path).delete();
        } catch (_) {}
      }
    }
  }

  Future<WigleResult> _wigleSend(String path) async {
    final gz = File('$path.gz');
    try {
      await File(path).openRead().transform(gzip.encoder).pipe(gz.openWrite());
      final req = http.MultipartRequest('POST', Uri.parse('https://api.wigle.net/api/v2/file/upload'))
        ..headers['Authorization'] = 'Basic ${base64Encode(utf8.encode('$_wigleName:$_wigleToken'))}'
        ..headers['Accept'] = 'application/json'
        // named as WiGLE's own app names its uploads
        ..files.add(await http.MultipartFile.fromPath('file', gz.path, filename: '${wigleStamp()}.csv.gz'));
      final res = await http.Response.fromStream(await req.send().timeout(const Duration(minutes: 10)));
      Map<String, dynamic> j = {};
      try {
        final x = jsonDecode(utf8.decode(res.bodyBytes));
        if (x is Map) j = x.cast<String, dynamic>();
      } catch (_) {}
      if (res.statusCode == 401 || res.statusCode == 403) return const WigleResult(false, 'WiGLE refused the API name / token.');
      final ok = res.statusCode == 200 && j['success'] != false;
      final msg = '${j['message'] ?? j['observer'] ?? ''}'.trim();
      final warn = '${j['warning'] ?? ''}'.trim();
      final results = j['results'];
      final extra = results is Map && results['filesize'] != null ? ' (${results['filesize']} bytes)' : '';
      final also = warn.isNotEmpty && warn != 'null' ? '\nWiGLE warns: $warn' : '';
      // WiGLE queues the file and reads it later: its uploads page says how that went
      if (ok) {
        // the next upload leaves these out; WiGLE has them whatever the marking does
        var marked = true;
        try {
          await wigleSent(path);
        } catch (_) {
          marked = false;
        }
        final note = marked ? '' : '\nThey could not be marked as sent: the next upload sends them again.';
        return WigleResult(true, '${msg.isNotEmpty ? 'Uploaded to WiGLE: $msg$extra' : 'Uploaded to WiGLE$extra'}. WiGLE reads it in a while (wigle.net, Uploads).$also$note');
      }
      return WigleResult(false, '${msg.isNotEmpty ? 'WiGLE: $msg' : 'WiGLE said HTTP ${res.statusCode}'}$also');
    } on TimeoutException {
      return const WigleResult(false, 'WiGLE did not answer in time.');
    } catch (e) {
      return WigleResult(false, 'Upload failed (${e.runtimeType}).');
    } finally {
      try {
        await gz.delete();
      } catch (_) {}
    }
  }

  // ------------------------------------------------------------------ persistence

  // With the database (macdb.dart) every change is written there about once a second
  // (wardrive_db.dart). Without one (a phone where it would not open) the old way: saved
  // wardrives one file each (wardrives/<id>.json), written once when they end (and on a
  // rename), wardrive.json the all-time list and the running wardrive, every 30 s.

  Future<Directory> _dir() async => getApplicationSupportDirectory();

  /// Loads the saved state and the mode, once (later calls wait for the first).
  Future<void> load() => _loading ??= _load();

  Future<void> _load() async {
    if (persist) {
      try {
        final p = await SharedPreferences.getInstance();
        mode = WdMode.values.firstWhere((m) => m.name == p.getString(_kMode), orElse: () => WdMode.always);
      } catch (_) {}
    }
    if (_db != null || persist) {
      final db = _db ?? await MacDb.open();
      if (db != null) {
        _db = db;
        db.attach(_part);
        try {
          await db.begin(() => _dbLoad(db));
        } catch (e) {
          debugPrint('wardrive: loading the database failed: $e');
        }
        _isReady();
        _notAhead();
        checkIdle();
        notifyListeners();
        db.kick();
        miles._measure();
        return;
      }
      _noDb();
    }
    if (!persist) {
      _isReady();
      miles._measure();
      return;
    }
    try {
      final dir = await _dir();
      final f = File('${dir.path}/wardrive.json');
      if (await f.exists()) loadJson(jsonDecode(await f.readAsString()) as Map<String, dynamic>);
      final rd = Directory('${dir.path}/wardrives');
      if (await rd.exists()) {
        await for (final e in rd.list()) {
          if (e is! File || !e.path.endsWith('.json')) continue;
          try {
            _addRun(WdSession.fromJson(jsonDecode(await e.readAsString()) as Map<String, dynamic>));
          } catch (_) {} // a torn file: skip it
        }
      }
    } catch (_) {
      // a torn file: start clean
    }
    _isReady();
    _notAhead();
    checkIdle();
    miles._measure();
    notifyListeners();
  }

  /// A wardrive kept from a time to come is over (the device's clock has been set back since): it would never
  /// have been quiet for long enough to end.
  void _notAhead() {
    final c = current;
    if (c != null && !c.remote && toCome(c.last)) _end(c, c.last);
  }

  void _notify() => notifyListeners();

  void _isReady() {
    _ready = true;
    final w = [..._waiting];
    _waiting.clear();
    for (final f in w) {
      f();
    }
  }

  /// A saved wardrive in; its file wins over a running copy of the same id.
  void _addRun(WdSession r) {
    final have = sessions[r.id];
    if (have != null && (have.ended || !r.ended)) return;
    sessions[r.id] = r;
    if (r.ended && currentId == r.id) currentId = null;
  }

  /// Merges a saved state in (what [toJson] wrote; a version 1 file's sessions become saved
  /// wardrives).
  void loadJson(Map<String, dynamic> j) {
    for (final d in (j['devices'] as List? ?? const [])) {
      final x = WdDevice.fromJson((d as Map).cast<String, dynamic>());
      devices.putIfAbsent(x.key, () => x);
      if (x.node == 'LOCAL' || x.by.contains('LOCAL')) _localLeft = true;
    }
    _nextLocal = math.max(_nextLocal, _i(j['next']) ?? 1);
    if ((_i(j['v']) ?? 1) < 2) {
      final ob = [for (final o in (j['obs'] as List? ?? const [])) WdObs.fromJson(o as List)];
      for (final m in (j['sessions'] as List? ?? const [])) {
        final s = WdSession.fromJson((m as Map).cast<String, dynamic>());
        if (sessions.containsKey(s.id)) continue;
        s.end ??= s.last;
        for (final d in devices.values) {
          if (d.sessions.contains(s.id)) s.devices[d.key] = WdDevice.fromJson(d.toJson())..sessions = {s.id};
        }
        s.obs.addAll(ob.where((o) => o.session == s.id));
        if (s.devices.isEmpty) continue;
        sessions[s.id] = s;
        _dirty.add(s.id);
      }
    } else {
      for (final r in (j['runs'] as List? ?? const [])) {
        _addRun(WdSession.fromJson((r as Map).cast<String, dynamic>()));
      }
      final c = j['current'];
      if (c is Map) {
        final s = WdSession.fromJson(c.cast<String, dynamic>())..end = null;
        if (!sessions.containsKey(s.id)) {
          sessions[s.id] = s;
          if (current == null) currentId = s.id;
        }
      }
    }
    // the catch-up marks and the phone's track: written with the lines they speak for, so a
    // killed app asks again for exactly what it never saved
    final r = j['replay'];
    if (r is Map) replay.loadJson(r.cast<String, dynamic>());
    _loadTrack(j['track']);
    _loadPause(j['paused']);
    notifyListeners();
  }

  /// The state: the all-time list, the running wardrive, (with [runs]) the saved ones, the
  /// catch-up marks and the phone's track (every 5 s of the last three hours).
  Map<String, dynamic> toJson({bool runs = true}) => {
    'v': 2,
    'next': _nextLocal,
    'current': current?.toJson(),
    if (paused) 'paused': _pausedAt,
    'devices': [for (final d in devices.values) d.toJson()],
    if (runs) 'runs': [for (final s in past) s.toJson()],
    'replay': replay.toJson(),
    'track': _trackJson(),
  };

  /// The phone's track as saved: a fix every 5 s of the last three hours.
  List<List<double?>> _trackJson() {
    final newest = _hist.isEmpty ? 0.0 : _hist.last.$1;
    var kept = -double.infinity;
    final track = <List<double?>>[];
    for (final (t, f) in _hist) {
      if (newest - t > _histKeepS || t - kept < 5) continue;
      kept = t;
      track.add([t, f.lat, f.lon, f.acc, f.mps, f.crs]);
    }
    return track;
  }

  /// A pause saved with the state (its start), kept only while that wardrive still runs.
  void _loadPause(Object? at) {
    final t = _d(at);
    paused = t != null && current != null;
    _pausedAt = t ?? 0;
  }

  void _loadTrack(Object? l) {
    for (final e in (l as List? ?? const [])) {
      if (e is! List || e.length < 3) continue;
      final t = _d(e[0]), la = _num(e[1], -90, 90), lo = _num(e[2], -180, 180);
      if (t == null || la == null || lo == null || toCome(t)) continue;
      _addHist(t, WdFix(la, lo, e.length > 3 ? _d(e[3]) : null, e.length > 4 ? _d(e[4]) : null, e.length > 5 ? _d(e[5]) : null));
    }
  }

  void _changed({bool save = true}) {
    if (save) {
      if (_keeping) {
        _db?.kick(); // the database: about once a second, everything that changed meanwhile
      } else if (persist) {
        // the JSON files: every 30 s (the list runs to tens of thousands of devices)
        _save ??= Timer(const Duration(seconds: 30), flush);
      }
    }
    _ping ??= Timer(const Duration(milliseconds: 300), () {
      _ping = null;
      notifyListeners();
    });
  }

  /// Writes what changed now (the database, or without one the JSON files).
  Future<void> flush() async {
    _save?.cancel();
    _save = null;
    final db = _db;
    if (db != null) {
      _stateDue = true;
      return db.flush();
    }
    if (!persist || _keeping) return;
    try {
      final dir = await _dir();
      final rd = Directory('${dir.path}/wardrives');
      await rd.create(recursive: true);
      for (final id in _deleted.toList()) {
        _deleted.remove(id);
        final f = File('${rd.path}/$id.json');
        if (await f.exists()) await f.delete();
      }
      for (final id in _dirty.toList()) {
        _dirty.remove(id);
        final s = sessions[id];
        if (s == null || !s.ended) continue;
        await _write(File('${rd.path}/$id.json'), await _encode(s.toJson()));
      }
      await _write(File('${dir.path}/wardrive.json'), await _encode(toJson(runs: false)));
    } catch (_) {}
  }

  /// JSON text off the UI thread: tens of thousands of devices took the screen for long
  /// enough that the feed looked frozen every few seconds.
  static Future<String> _encode(Object j) => compute(jsonEncode, j);

  static Future<void> _write(File f, String body) => writeWhole(f, body);

  /// Cancels periodic background timers started by [attach] so tests leave no pending timers.
  @visibleForTesting
  void cancelTimersForTest() {
    _sub?.cancel();
    _sub = null;
    _gps?.cancel();
    _poll?.cancel();
    _save?.cancel();
    _ping?.cancel();
    _idle?.cancel();
    _gps = _poll = _save = _ping = _idle = null;
    _backend = null;
  }

  @override
  void dispose() {
    _sub?.cancel();
    _gps?.cancel();
    _poll?.cancel();
    _save?.cancel();
    _ping?.cancel();
    _idle?.cancel();
    _db?.detach(_part);
    miles.dispose();
    super.dispose();
  }
}
