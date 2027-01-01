// What the app keeps when it is the dashboard. The same records home-dashboard keeps in
// SQLite (store.py), trimmed to what a phone needs: names, notes, groups, drone tags,
// node names / colors / places, marks, every device heard (with its broadcast intel),
// every detection, hourly counts and drone reports for flights.
//
// Every device and every detection go into the phone's database (macdb.dart), with no
// cap; memory keeps the devices heard lately ([MeshStore.devices]) and the latest
// detections ([MeshStore.dets]) for the live screens. A device heard again after it left
// memory is read back and the new sighting applied to it (as the wardrive does). The rest
// (names, notes, groups, drones, nodes, marks, the hourly counts) is small and stays one
// JSON file in the app's private storage, written a few seconds after a change; each drone's
// reports for its flights are a file of their own beside it, added to at the same time.
//
// With no database (a test, a phone where it would not open) everything is in memory and
// in that JSON file, as it always was.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:path_provider/path_provider.dart';
import 'package:sqflite/sqflite.dart';

import 'drone_links.dart';
import 'hunt_echo.dart';
import 'macdb.dart';
import 'model.dart' show droneUnseenS;
import 'odid.dart' show dsBridge;
import 'steady.dart';
import 'whole_file.dart';

// A drone's reports kept for its flights: a fix that moved it at most every 0.45 s (every one of
// a drone sending once a second; 2 a second of a faster one, or of one heard ten times a second),
// else one every 2 s. Past [_keepReports] of a drone they are thinned (thinReports): the newest
// [_wholeReportsS] whole, older ones fewer the older they are.
const _keepReports = 6000, _wholeReportsS = 300.0;
const _reportMovedS = 0.45, _reportStillS = 2.0;
// A pause this long between a drone's reports starts a new flight (local_mesh.dart's, drones.py's).
const _flightGapS = 300.0;

/// A drone's log ([MeshStore.droneReports]: one drone's reports, as they came) past
/// [MeshStore.keepReports], thinned to three quarters of it in place, as its live track is
/// (local_mesh.dart _thin): the newest five minutes whole; of the older reports every other one,
/// oldest first, and again as needed ([thinPath]); never the first or last of a flight, or the
/// one that says where the phone's board first heard it. On each path in it (the drone's fixes
/// in the order it flew them, by the time each was taken; its pilot's as they came) a stretch
/// flown seen never comes to look flown unseen, and one flown unseen keeps both its ends. A log
/// of so many flights that all that leaves is too many loses its oldest.
void thinReports(List<Map<String, dynamic>> l) {
  if (l.length <= _keepReports) return;
  final n = l.length;
  double ts(int i) => (l[i]['ts'] as num).toDouble();
  double at(int i) => ((l[i]['ft'] ?? l[i]['ts']) as num).toDouble();
  var recent = ts(0);
  for (var i = 0; i < n; i++) {
    recent = math.max(recent, ts(i));
  }
  recent -= _wholeReportsS;
  final fixes = [
    for (var i = 0; i < n; i++)
      if (l[i]['lat'] is num && l[i]['lon'] is num) i,
  ]..sort((a, b) => at(a) != at(b) ? at(a).compareTo(at(b)) : a.compareTo(b));
  final pilots = [
    for (var i = 0; i < n; i++)
      if (l[i]['plat'] is num && l[i]['plon'] is num) i,
  ];
  bool edge(int i) => i == 0 || i == n - 1 || ts(i) - ts(i - 1) > _flightGapS || ts(i + 1) - ts(i) > _flightGapS;
  final keep = thinPath(n, _keepReports * 3 ~/ 4, (i) => edge(i) || l[i]['heard'] != null || ts(i) >= recent, [
    (items: fixes, from: at, to: at),
    (items: pilots, from: ts, to: ts),
  ], droneUnseenS);
  for (var j = 0; j < keep.length; j++) {
    l[j] = l[keep[j]];
  }
  l.length = keep.length;
  if (l.length > _keepReports) l.removeRange(0, l.length - _keepReports);
  _reshaped(l);
}

// Each drone's log is a file of its own in [_reportsDir] (one JSON line a report), not part of
// mesh.json: that is written whole a few seconds after any change (a detection, a device), and
// a drone heard ten times a second has some 8000 reports an hour to keep (~1 MB once its log is
// full), which every one of those saves wrote again, flying or not. A save now adds to a drone's
// file the reports that came since the last one (a few KB), and writes the file anew only when
// its log changed other than at its end (MeshStore._writeReports).
const _reportsDir = 'drone_reports';

// How often each log was changed other than at its end (thinned, a report from before now put
// in among the others): a save that finds the count moved writes the drone's file anew.
final _reshapes = Expando<int>();
void _reshaped(List l) => _reshapes[l] = (_reshapes[l] ?? 0) + 1;

/// The file name of the log of the drone [key]: capitals, digits, - and _ as they are, every
/// other byte as %XX (the same name on any file system, one that ignores case too).
String _reportFile(String key) {
  final b = StringBuffer();
  for (final c in utf8.encode(key)) {
    final keep = (c >= 0x30 && c <= 0x39) || (c >= 0x41 && c <= 0x5a) || c == 0x2d || c == 0x5f;
    b.write(keep ? String.fromCharCode(c) : '%${c.toRadixString(16).toUpperCase().padLeft(2, '0')}');
  }
  return '$b.jsonl';
}

/// Reports as the lines of a drone's log file.
Uint8List _reportLines(List<Map<String, dynamic>> rows) {
  final b = StringBuffer();
  for (final r in rows) {
    b
      ..write(jsonEncode(r))
      ..write('\n');
  }
  return utf8.encode(b.toString());
}

Map<String, Uint8List> _reportsLines(Map<String, List<Map<String, dynamic>>> logs) => {for (final e in logs.entries) e.key: _reportLines(e.value)};

typedef _LogFile = ({List<Map<String, dynamic>> rows, bool whole});

/// Every drone's log in the folder [path] (MeshStore._readReports, in an isolate of its own):
/// the drone -> its reports, and whether its file read whole (one cut short mid-line keeps the
/// reports before the cut, and is written anew at the next save).
Map<String, _LogFile> _readReportFiles(String path) {
  final out = <String, _LogFile>{};
  final dir = Directory(path);
  if (!dir.existsSync()) return out;
  for (final f in dir.listSync()) {
    final name = f.uri.pathSegments.last;
    if (f is File && name.endsWith('.jsonl.tmp')) {
      // one being written anew when the app stopped (the file it was to replace is whole)
      try {
        f.deleteSync();
      } catch (_) {}
      continue;
    }
    if (f is! File || !name.endsWith('.jsonl')) continue;
    try {
      final key = Uri.decodeComponent(name.substring(0, name.length - 6));
      final text = utf8.decode(f.readAsBytesSync(), allowMalformed: true);
      final rows = <Map<String, dynamic>>[];
      var whole = text.isEmpty || text.endsWith('\n');
      for (final s in const LineSplitter().convert(text)) {
        if (s.isEmpty) continue;
        try {
          final r = jsonDecode(s);
          if (r is Map<String, dynamic> && r['ts'] is num) {
            rows.add(r);
            continue;
          }
        } catch (_) {}
        whole = false;
      }
      out[key] = (rows: rows, whole: whole);
    } catch (_) {} // not one of ours
  }
  return out;
}

class MeshStore {
  MeshStore._([MacDb? db, this._files = true]) : _db = db {
    if (db != null) db.attach(_part);
  }
  static final I = MeshStore._();

  /// A store of its own on [db] (tests): not the app's. Without one, memory only; [files]
  /// false: it neither reads nor writes mesh.json.
  @visibleForTesting
  factory MeshStore.test([MacDb? db, bool files = true]) => MeshStore._(db, files);

  /// It keeps its small state in mesh.json (not a test's throwaway store).
  final bool _files;
  static const keepReports = _keepReports;

  /// How many devices and detections stay in memory with the database (the rest are in it).
  static int keepHot = 20000, keepDets = 3000;

  Map<String, String> aliases = {}, notes = {};
  List<Map<String, dynamic>> groups = []; // {id, name, color, members: [mac]}
  /// The fleet's radar arrays (radar_array.dart): {name, r: [[node, facing]]}; and whether any were
  /// ever made here (until then a linked Recon's are taken as the app's).
  List<Map<String, dynamic>> radarArrays = [];
  bool radarArraysMine = false;

  /// The Recon's count of changes made on its own screen, as last seen here (null: never): when it has
  /// moved on, the Recon's arrays are the newer.
  int? radarArraysRev;

  /// An array's look: the motion tracker, round; else the plain round view.
  bool radarArrayAlien = false;
  Map<String, Map<String, dynamic>> droneMeta = {}; // mac -> {alias, tag, notes}
  Map<String, Map<String, dynamic>> droneLast = {}; // mac -> last public state (no tracks)
  Map<String, List<Map<String, dynamic>>> droneReports = {}; // mac -> [{ts, node, lat, lon, alt, hagl, spd, plat, plon}]

  /// A drone's other addresses (drone_links.dart): the linked address -> {to: the drone's own
  /// MAC, src: the radio it came on, at: when it was linked}.
  Map<String, Map<String, dynamic>> droneLinks = {};

  /// Drone kits (drone_kits.dart): the drone's MAC -> {parts: [{mac, role, by, at}], no: [mac]}
  /// (no: devices said not to be part of it, never suggested again).
  Map<String, Map<String, dynamic>> kits = {};
  Map<String, Map<String, dynamic>> nodes = {}; // id -> {alias, color, lat, lon}
  Map<String, List<dynamic>> filters = {}; // id -> the node's filter list (RFL)
  List<Map<String, dynamic>> marks = [];

  /// mac -> {first, last, hits, best, dom, type, descr, name, nodes: {id: n}, intel: {}}: every
  /// device without the database; with it the ones heard lately, the most recent last.
  Map<String, Map<String, dynamic>> devices = {};

  /// The detections, oldest first: every one without the database; with it the latest
  /// [keepDets] (the database has every one).
  List<Map<String, dynamic>> dets = [];
  Map<String, int> hours = {}; // "hour since epoch" -> detections
  int total = 0;
  // who turns up with whom: pairs heard within the same minute (store.py companions)
  Map<String, Map<String, int>> together = {};
  final _recent = <String, double>{};

  // one read, shared: a second caller waits for it rather than seeing an empty store
  Future<void>? _loading;
  // one write at a time: two at once would share the .tmp file and could tear it
  Future<void> _flushing = Future.value();
  Timer? _save;
  File? _file;
  // what each drone's log file holds (_writeReports): the log as it was written (that list,
  // how many of its reports, the last of them, how often it had been reshaped then)
  final _onDisk = <String, ({List<Map<String, dynamic>> l, int n, Map<String, dynamic>? last, int v})>{};
  // kept as drones by an app from before, never drones (dsBridge): their log files go too
  final _notDrones = <String>{};
  // the drones' log files could not be read: left as they are, the logs kept in mesh.json
  bool _reportsUnread = false;

  Future<File> _f() async => _file ??= File('${(await getApplicationSupportDirectory()).path}/mesh.json');

  // ---- the database's side
  MacDb? _db;
  late final _part = _MeshPart(this);
  final _pend = <String, List<void Function(Map<String, dynamic>)>>{};
  final _dirtyDev = <String>{};
  final _detOut = <Map<String, dynamic>>[];
  final _wDev = <String>{};
  List<Map<String, dynamic>> _wDets = const [];
  bool _countsDirty = false;

  /// With the database: every device and every detection kept.
  int deviceCount = 0, detCount = 0;

  /// Devices and detections are kept in the database (or will be, once it is read).
  bool get _keeping => _db != null || _expect;
  bool _expect = false;

  /// The phone keeps its devices and detections in the database.
  bool get onDb => _db != null;

  Future<void> load() => _loading ??= _load();

  Future<void> _load() async {
    File? f;
    Map<String, dynamic>? j;
    try {
      if (_files) f = await _f();
    } catch (_) {} // no app folder here (a test)
    _expect = f != null || _db != null;
    if (f != null) {
      try {
        if (await f.exists()) j = jsonDecode(await f.readAsString()) as Map<String, dynamic>;
      } catch (_) {
        // a torn file: start clean rather than not at all, but keep it aside (the next save
        // would otherwise write over whatever could still be read out of it)
        try {
          if (await f.exists()) await f.rename('${f.path}.bad-${DateTime.now().millisecondsSinceEpoch}');
        } catch (_) {}
      }
    }
    if (j != null) {
      try {
        _fromJson(j);
      } catch (_) {}
    }
    if (f != null) await _readReports(f.parent);
    final db = _db ?? (f == null ? null : await MacDb.open());
    if (db == null) {
      // no database: memory and the JSON file hold everything, as they always did
      _expect = false;
      _pend.clear();
      _dirtyDev.clear();
      _detOut.clear();
      _dropEchoes(counts: true);
      return;
    }
    _db = db;
    db.attach(_part);
    try {
      await db.begin(() async {
        await db.run((x) => _migrate(db, x, j, f));
        await db.run((x) => _dropEchoesDb(db, x));
        await _dbLoad(db);
      });
    } catch (e) {
      debugPrint('store: reading the database failed: $e');
    }
    _dropEchoes(counts: false);
  }

  /// Drones, devices and detections kept while the device's clock was ahead, and it has been set back since ([now]), as
  /// happens to a car's radio: heard a little while ago ([past]), not now and until their time comes round.
  void toPast(double now) {
    for (final (l, ks) in [(droneLast.values, const ['first', 'last']), (devices.values, const ['first', 'last']), (dets, const ['ts'])]) {
      for (final m in l) {
        for (final k in ks) {
          final t = m[k];
          if (t is num && toCome(t.toDouble(), now)) m[k] = past(t.toDouble(), now);
        }
      }
    }
  }

  /// FOXHUNTER's echoes of its targets, kept as detections before the app took them for the
  /// hunt's (hunt_echo.dart), out of what memory holds: their detection rows, and the
  /// description they left on their devices' records. [counts]: with no database (memory holds
  /// every one), the hours and the total less them too.
  void _dropEchoes({required bool counts}) {
    var n = 0;
    dets.removeWhere((d) {
      if (!isHuntEcho(d['descr'])) return false;
      n++;
      if (counts) {
        final h = '${((d['ts'] as num?) ?? 0).toDouble() ~/ 3600}';
        final left = (hours[h] ?? 0) - 1;
        if (left > 0) {
          hours[h] = left;
        } else {
          hours.remove(h);
        }
      }
      return true;
    });
    var changed = n > 0;
    for (final d in devices.values) {
      if (isHuntEcho(d['descr'])) {
        d.remove('descr');
        changed = true;
      }
    }
    if (counts) total = math.max(0, total - n);
    if (changed) dirty();
  }

  /// The same out of the database, once: the echoes' rows deleted, their description off the
  /// devices' records, the detections' count and the hours less them.
  Future<void> _dropEchoesDb(MacDb mdb, Database db) async {
    const done = 'mesh.huntEchoesGone';
    if (await mdb.getKv(done) != null) return;
    const echo = "descr LIKE 'FOXHUNT TARGET%'";
    final per = await db.rawQuery('SELECT CAST(ts / 3600 AS INTEGER) AS h, COUNT(*) AS n FROM mesh_det WHERE $echo GROUP BY h');
    final devs = await db.rawQuery('SELECT mac, j FROM mesh_dev WHERE $echo');
    final b = db.batch()..rawDelete('DELETE FROM mesh_det WHERE $echo');
    for (final r in devs) {
      final d = (jsonDecode('${r['j']}') as Map).cast<String, dynamic>()..remove('descr');
      b.rawUpdate('UPDATE mesh_dev SET descr = NULL, j = ? WHERE mac = ?', [jsonEncode(d), '${r['mac']}']);
    }
    b.execute("INSERT OR REPLACE INTO counter (k, n) SELECT 'mesh:det', COUNT(*) FROM mesh_det");
    MacDb.putKv(b, done, '1');
    await b.commit(noResult: true);
    var n = 0;
    for (final r in per) {
      final h = '${MacDb.asInt(r['h'])}', k = MacDb.asInt(r['n']);
      n += k;
      final left = (hours[h] ?? 0) - k;
      if (left > 0) {
        hours[h] = left;
      } else {
        hours.remove(h);
      }
    }
    if (n > 0) total = math.max(0, total - n);
    if (n > 0 || devs.isNotEmpty) dirty();
  }

  void _fromJson(Map<String, dynamic> j) {
    Map<String, Map<String, dynamic>> mm(Object? o) => {for (final e in ((o as Map?) ?? const {}).entries) '${e.key}': (e.value as Map).cast<String, dynamic>()};
    aliases = ((j['aliases'] as Map?) ?? const {}).map((k, v) => MapEntry('$k', '$v'));
    notes = ((j['notes'] as Map?) ?? const {}).map((k, v) => MapEntry('$k', '$v'));
    groups = [for (final g in (j['groups'] as List? ?? const [])) (g as Map).cast<String, dynamic>()];
    droneMeta = mm(j['droneMeta']);
    droneLast = mm(j['droneLast']);
    droneReports = {
      for (final e in ((j['droneReports'] as Map?) ?? const {}).entries) '${e.key}': [for (final r in e.value as List) (r as Map).cast<String, dynamic>()],
    };
    // a DroneScout bridge's own Remote ID kept as a drone by an app from before it knew the
    // bridge (odid.dart dsBridge): never a drone, so never kept as one
    droneLast.removeWhere((k, v) {
      if (!dsBridge('${v['id'] ?? ''}', '${v['desc'] ?? ''}')) return false;
      droneReports.remove(k);
      _notDrones.add(k);
      return true;
    });
    droneLinks = mm(j['droneLinks']);
    kits = {
      for (final e in ((j['kits'] as Map?) ?? const {}).entries)
        '${e.key}': {
          'parts': [for (final p in ((e.value as Map)['parts'] as List? ?? const [])) (p as Map).cast<String, dynamic>()],
          'no': [for (final x in ((e.value as Map)['no'] as List? ?? const [])) '$x'],
        },
    };
    nodes = mm(j['nodes']);
    radarArrays = [for (final a in (j['radarArrays'] as List? ?? const [])) if (a is Map) a.cast<String, dynamic>()];
    radarArraysMine = j['radarArraysMine'] == true;
    radarArraysRev = (j['radarArraysRev'] as num?)?.toInt();
    radarArrayAlien = j['radarArrayAlien'] == true;
    filters = {for (final e in ((j['filters'] as Map?) ?? const {}).entries) '${e.key}': e.value as List};
    marks = [for (final x in (j['marks'] as List? ?? const [])) (x as Map).cast<String, dynamic>()];
    devices = mm(j['devices']);
    dets = [for (final d in (j['dets'] as List? ?? const [])) (d as Map).cast<String, dynamic>()];
    hours = ((j['hours'] as Map?) ?? const {}).map((k, v) => MapEntry('$k', (v as num).toInt()));
    total = (j['total'] as num?)?.toInt() ?? dets.length;
    together = {for (final e in ((j['together'] as Map?) ?? const {}).entries) '${e.key}': (e.value as Map).map((k, v) => MapEntry('$k', (v as num).toInt()))};
  }

  void dirty() {
    _save ??= Timer(const Duration(seconds: 5), flush);
  }

  /// Writes the small state (and, with the database, what waits to go in it).
  Future<void> flush() async {
    _save?.cancel();
    _save = null;
    await _db?.flush();
    if (!_files) return;
    return _flushing = _flushing.then((_) => _write());
  }

  Future<void> _write() async {
    if (!_files) return;
    try {
      // never write before the file was read: that would replace it with an empty store
      await _loading;
      final f = await _f();
      await _writeReports(f.parent);
      // a drone's log is in its own file once that was written (and here until then: a log an
      // app from before kept here, one whose file could not be written)
      final reports = {
        for (final e in droneReports.entries)
          if (!_onDisk.containsKey(e.key)) e.key: e.value,
      };
      final db = _db != null;
      // JSON text off the UI thread (without the database the store holds every device)
      await writeWhole(
        f,
        await compute(jsonEncode, {
          'v': 1,
          'aliases': aliases,
          'notes': notes,
          'groups': groups,
          'droneMeta': droneMeta,
          'droneLast': droneLast,
          if (reports.isNotEmpty) 'droneReports': reports,
          'droneLinks': droneLinks,
          'kits': kits,
          'nodes': nodes,
          'radarArrays': radarArrays,
          if (radarArraysMine) 'radarArraysMine': true,
          if (radarArraysRev != null) 'radarArraysRev': radarArraysRev,
          if (radarArrayAlien) 'radarArrayAlien': true,
          'filters': filters,
          'marks': marks,
          // with the database these live there (mesh_dev, mesh_det)
          if (!db) 'devices': devices,
          if (!db) 'dets': dets,
          'hours': hours,
          'total': total,
          'together': together,
          if (db) 'indb': true,
        }),
      );
    } catch (_) {}
  }

  /// The drones' logs into their files ([_reportsDir], beside mesh.json): to each one's file the
  /// reports that came since the last save; a log changed other than at its end (thinned, a
  /// report from before now put in among the others, joined with another drone's, the
  /// dashboard's flights merged in) written anew; a forgotten drone's file removed. A file that
  /// could not be written is written anew by the next save, its log in mesh.json meanwhile.
  Future<void> _writeReports(Directory app) async {
    // files not read (or not yet): never written over; the logs stay in mesh.json meanwhile
    if (_loading == null || _reportsUnread) return;
    final dir = '${app.path}/$_reportsDir';
    // what goes where, settled before any of it is written: the logs change meanwhile
    final gone = <String, ({List<Map<String, dynamic>> l, int n, Map<String, dynamic>? last, int v})>{
      for (final e in _onDisk.entries)
        if (!droneReports.containsKey(e.key)) e.key: e.value,
    };
    gone.keys.forEach(_onDisk.remove);
    final add = <String, List<Map<String, dynamic>>>{}, whole = <String, List<Map<String, dynamic>>>{};
    var rows = 0;
    for (final e in droneReports.entries) {
      final l = e.value, was = _onDisk[e.key], v = _reshapes[l] ?? 0;
      if (was != null && identical(was.l, l) && was.v == v && was.n <= l.length && (was.n == 0 || identical(l[was.n - 1], was.last))) {
        if (was.n == l.length) continue;
        add[e.key] = l.sublist(was.n);
        rows += l.length - was.n;
      } else {
        whole[e.key] = List.of(l);
        rows += l.length;
      }
      _onDisk[e.key] = (l: l, n: l.length, last: l.isEmpty ? null : l.last, v: v);
    }
    if (gone.isEmpty && add.isEmpty && whole.isEmpty) return;
    final jobs = {...add, ...whole};
    final Map<String, Uint8List> bytes;
    try {
      // a few reports' lines made here; more (a log written anew) off the UI thread
      bytes = rows <= 500 ? _reportsLines(jobs) : await compute(_reportsLines, jobs);
      await Directory(dir).create(recursive: true);
    } catch (e) {
      debugPrint('store: could not write the drone logs: $e');
      jobs.keys.forEach(_onDisk.remove);
      _onDisk.addAll(gone);
      return;
    }
    for (final e in gone.entries) {
      final f = File('$dir/${_reportFile(e.key)}');
      try {
        if (await f.exists()) await f.delete();
      } catch (_) {
        // tried again at the next save (one heard again meanwhile is written anew)
        _onDisk.putIfAbsent(e.key, () => e.value);
      }
    }
    for (final e in bytes.entries) {
      final f = File('$dir/${_reportFile(e.key)}');
      try {
        if (add.containsKey(e.key)) {
          // onto the file as it was written (one gone meanwhile is written anew next time)
          if (!await f.exists()) throw FileSystemException('gone', f.path);
          await f.writeAsBytes(e.value, mode: FileMode.append);
        } else {
          await writeWhole(f, e.value);
        }
      } catch (_) {
        _onDisk.remove(e.key);
      }
    }
  }

  /// The drones' logs out of their files ([_writeReports]), with what mesh.json had of them (an
  /// app from before kept every log there; a save that could not write a drone's file leaves
  /// its log there): the two joined by time, one report a time.
  Future<void> _readReports(Directory app) async {
    final path = '${app.path}/$_reportsDir';
    var got = const <String, _LogFile>{};
    try {
      if (await Directory(path).exists()) got = await compute(_readReportFiles, path);
    } catch (e) {
      debugPrint('store: could not read the drone logs: $e');
      _reportsUnread = true;
      return;
    }
    for (final e in got.entries) {
      final k = e.key, rows = e.value.rows;
      if (_notDrones.contains(k)) {
        // not a drone: its file goes at the next save
        _onDisk[k] = (l: rows, n: rows.length, last: null, v: 0);
        continue;
      }
      final had = droneReports[k];
      if (had == null || had.isEmpty) {
        droneReports[k] = rows;
        if (e.value.whole) _onDisk[k] = (l: rows, n: rows.length, last: rows.isEmpty ? null : rows.last, v: 0);
        continue;
      }
      final byTs = <num, Map<String, dynamic>>{
        for (final r in rows) r['ts'] as num: r,
        for (final r in had) r['ts'] as num: r,
      };
      final l = byTs.values.toList()..sort((a, b) => (a['ts'] as num).compareTo(b['ts'] as num));
      thinReports(l);
      droneReports[k] = l;
    }
    // a log not in its file yet (mesh.json's, or one joined with it), a file to remove: soon
    if (droneReports.keys.any((k) => !_onDisk.containsKey(k)) || _onDisk.keys.any((k) => !droneReports.containsKey(k))) dirty();
  }

  /// The drones' log files gone, the folder they are in with whatever it holds (Clear all data,
  /// views/common.dart, after the logs are emptied and saved): a save removes only the files it
  /// knows, and one this start could not read would otherwise come back at a later one. Nothing
  /// while a log has come in since.
  Future<void> dropDroneLogs() {
    return _flushing = _flushing.then((_) async {
      if (!_files || droneReports.isNotEmpty) return;
      try {
        final d = Directory('${(await _f()).parent.path}/$_reportsDir');
        if (await d.exists()) await d.delete(recursive: true);
        _onDisk.clear();
        _reportsUnread = false;
      } catch (e) {
        debugPrint('store: could not remove the drone logs: $e');
      }
    });
  }

  // ------------------------------------------------------------------ devices

  /// [mac]'s record, moved to the end (heard most recently); made with [make] when it is not
  /// in memory (with the database, until the stored one is read back and the changes made
  /// meanwhile applied to it).
  Map<String, dynamic> _touch(String mac, Map<String, dynamic> Function() make) {
    final had = devices.remove(mac);
    if (had != null) return devices[mac] = had;
    final d = devices[mac] = make();
    if (_keeping) _pend[mac] = [];
    return d;
  }

  /// A change to [mac]'s record [d] (kept to apply again when [d] was made up).
  void _mut(String mac, Map<String, dynamic> d, void Function(Map<String, dynamic> d) f) {
    f(d);
    if (!_keeping) return;
    _pend[mac]?.add(f);
    _dirtyDev.add(mac);
    _db?.kick();
  }

  /// Changes [mac]'s record (made with [make] when there is none): the dashboard's copy
  /// merged in (mirror.dart), a flag set.
  Map<String, dynamic> change(String mac, void Function(Map<String, dynamic> d) f, {Map<String, dynamic> Function()? make}) {
    final d = make == null ? devices[mac] : _touch(mac, make);
    if (d == null) return const {};
    _mut(mac, d, f);
    dirty();
    return d;
  }

  /// Folds one sighting into the device's record; returns the record. [live] false: one
  /// from before now (a Recon's card), which pairs with nobody as a companion (what is heard
  /// now was not there with it).
  Map<String, dynamic> intel(
    String mac,
    double ts, {
    required String dom,
    required String type,
    required String descr,
    required String name,
    required String node,
    int? rssi,
    Map<String, dynamic>? info,
    bool live = true,
  }) {
    final d = _touch(mac, () => {'first': ts, 'hits': 0, 'nodes': <String, dynamic>{}, 'intel': <String, dynamic>{}});
    _mut(mac, d, (d) => _intelInto(d, ts, dom, type, descr, name, node, rssi, info));
    if (live) _companions(mac, ts);
    _db?.heard(mac, ts);
    dirty();
    return d;
  }

  static void _intelInto(Map<String, dynamic> d, double ts, String dom, String type, String descr, String name, String node, int? rssi, Map<String, dynamic>? info) {
    if (ts < ((d['first'] as num?) ?? ts)) d['first'] = ts;
    d['last'] = math.max(ts, ((d['last'] as num?) ?? 0).toDouble());
    d['hits'] = ((d['hits'] as num?) ?? 0).toInt() + 1;
    if (rssi != null && rssi > ((d['best'] as num?) ?? -999)) d['best'] = rssi;
    d['dom'] = dom;
    if (type.isNotEmpty) d['type'] = type;
    if (descr.isNotEmpty) d['descr'] = descr;
    if (name.isNotEmpty) d['name'] = name;
    final ns = ((d['nodes'] as Map?) ?? const {}).cast<String, dynamic>();
    ns[node] = ((ns[node] as num?) ?? 0) + 1;
    d['nodes'] = ns;
    // each node's own first and last time and the signal it heard last ([first, last, rssi]):
    // a node's page lists what that node heard (node_dets.dart), not what any node did
    final at = (d['at'] as Map?)?.cast<String, dynamic>() ?? <String, dynamic>{};
    final p = at[node] is List ? at[node] as List : const [];
    final f0 = p.isNotEmpty && p[0] is num ? (p[0] as num).toDouble() : ts;
    final l0 = p.length > 1 && p[1] is num ? (p[1] as num).toDouble() : ts;
    final r0 = p.length > 2 && p[2] is num ? (p[2] as num).toInt() : null;
    at[node] = [math.min(f0, ts), math.max(l0, ts), ts >= l0 ? (rssi ?? r0) : r0];
    d['at'] = at;
    if (info != null) {
      final it = ((d['intel'] as Map?) ?? const {}).cast<String, dynamic>();
      void addTo(String k, Object? v) {
        if (v == null || '$v'.isEmpty) return;
        final l = (it[k] as List?)?.toList() ?? [];
        if (!l.contains(v)) l.add(v);
        if (l.length > 64) l.removeAt(0);
        it[k] = l;
      }

      addTo('names', info['name']);
      final frame = '${info['frame'] ?? ''}';
      addTo(frame == 'probe' ? 'probes' : 'ssids', info['ssid']);
      addTo('aps', info['bssid']);
      addTo('cids', info['cid']);
      for (final u in (info['uuids'] as List? ?? const [])) {
        addTo('uuids', u);
      }
      for (final k in const ['sec', 'ch', 'phy', 'tx', 'app', 'rnd', 'conn', 'wps', 'hidden', 'cc', 'rate']) {
        if (info[k] != null) it[k] = info[k];
      }
      d['intel'] = it;
    }
  }

  void _companions(String mac, double ts) {
    _recent[mac] = ts;
    _recent.removeWhere((_, t) => ts - t > 60);
    if ((_recent[mac] ?? 0) != ts) return;
    for (final o in _recent.keys) {
      if (o == mac) continue;
      final a = together.putIfAbsent(mac, () => {});
      a[o] = (a[o] ?? 0) + 1;
    }
    if (together.length > 4000) together.remove(together.keys.first);
  }

  List<Map<String, dynamic>> companions(String mac) {
    final a = together[mac] ?? const {};
    final occ = math.max(1, ((devices[mac]?['hits'] as num?) ?? 1).toInt());
    final l = [
      for (final e in a.entries)
        if (e.value >= 3) {'mac': e.key, 'label': aliases[e.key] ?? devices[e.key]?['name'] ?? devices[e.key]?['descr'] ?? e.key, 'together': e.value, 'occasions': occ},
    ]..sort((x, y) => (y['together'] as int).compareTo(x['together'] as int));
    return l.take(8).toList();
  }

  /// [mac]'s record: memory first, then the database.
  Future<Map<String, dynamic>?> deviceOf(String mac) async {
    final db = _db;
    if (db != null && _pend.containsKey(mac)) await db.flush(); // read back first
    final m = devices[mac];
    if (db == null || m != null) return m;
    final r = await db.run((x) => x.rawQuery('SELECT j FROM mesh_dev WHERE mac = ?', [mac]));
    return r.isEmpty ? null : (jsonDecode('${r.first['j']}') as Map).cast<String, dynamic>();
  }

  // ------------------------------------------------------------------ detections

  void addDet(Map<String, dynamic> row, double ts) {
    dets.add(row);
    _detIn(row);
    final h = '${ts ~/ 3600}';
    hours[h] = (hours[h] ?? 0) + 1;
    if (hours.length > 24 * 40) hours.remove(hours.keys.reduce((a, b) => int.parse(a) < int.parse(b) ? a : b));
    total++;
    dirty();
  }

  /// A detection from elsewhere (the dashboard's recent list) put in its place by time,
  /// not counted as a new sighting.
  void keepDet(Map<String, dynamic> row, double ts) {
    final i = dets.indexWhere((x) => ((x['ts'] as num?) ?? 0) > ts);
    if (i < 0) {
      dets.add(row);
    } else {
      dets.insert(i, row);
    }
    _detIn(row);
    dirty();
  }

  /// A detection from before now that the phone did not have (a Recon's card): put in its
  /// place by time, and counted in its hour and in the total.
  void importDet(Map<String, dynamic> row, double ts) {
    keepDet(row, ts);
    final h = '${ts ~/ 3600}';
    hours[h] = (hours[h] ?? 0) + 1;
    if (hours.length > 24 * 40) hours.remove(hours.keys.reduce((a, b) => int.parse(a) < int.parse(b) ? a : b));
    total++;
  }

  void _detIn(Map<String, dynamic> row) {
    if (!_keeping) return;
    _detOut.add(row);
    detCount++;
    // memory keeps the latest; every one goes in the database
    if (dets.length > keepDets + 500) dets.removeRange(0, dets.length - keepDets);
    _db?.kick();
  }

  /// Deletes detections: all, one node's, or one device's. The device list, the hour
  /// counts and who-came-with-whom follow; names, notes, groups and drones stay.
  /// Returns how many detections went (of those in memory: [clearDetsEverywhere] counts the
  /// database's too).
  int clearDets({String? node, String? mac}) {
    final before = dets.length;
    if (node == null && mac == null) {
      dets.clear();
      devices.clear();
      hours.clear();
      together.clear();
      _recent.clear();
      total = 0;
      dirty();
      return before;
    }
    bool hit(Map<String, dynamic> d) => (node == null || d['node'] == node) && (mac == null || d['mac'] == mac);
    for (final d in dets.where(hit)) {
      final h = '${((d['ts'] as num?) ?? 0) ~/ 3600}';
      if ((hours[h] ?? 0) > 0) hours[h] = hours[h]! - 1;
    }
    dets.removeWhere(hit);
    total = math.max(0, total - (before - dets.length));
    if (mac != null && node == null) {
      devices.remove(mac);
      together.remove(mac);
      for (final a in together.values) {
        a.remove(mac);
      }
    } else {
      devices.removeWhere((k, d) {
        if (mac != null && k != mac) return false;
        final ns = (d['nodes'] as Map?)?.cast<String, dynamic>() ?? {};
        ns.remove(node);
        d['nodes'] = ns;
        (d['at'] as Map?)?.remove(node); // its own times and signal go with it
        return ns.isEmpty;
      });
    }
    dirty();
    return before - dets.length;
  }

  /// [clearDets] on every detection and device kept, the database's too; how many
  /// detections went.
  Future<int> clearDetsEverywhere({String? node, String? mac}) async {
    final db = _db;
    if (db == null) return clearDets(node: node, mac: mac);
    await db.flush();
    final n = await db.run((x) async {
      if (node == null && mac == null) {
        final c = MacDb.asInt((await x.rawQuery('SELECT COUNT(*) AS n FROM mesh_det')).first['n']);
        final b = x.batch()
          ..execute('DELETE FROM mesh_det')
          ..execute('DELETE FROM mesh_dev')
          ..execute("DELETE FROM counter WHERE k IN ('mesh:dev', 'mesh:det')");
        await b.commit(noResult: true);
        clearDets();
        _pend.clear();
        _dirtyDev.clear();
        _detOut.clear();
        deviceCount = detCount = 0;
        return c;
      }
      final w = <String>[], a = <Object?>[];
      if (node != null) {
        w.add('node = ?');
        a.add(node);
      }
      if (mac != null) {
        w.add('mac = ?');
        a.add(mac);
      }
      final where = w.join(' AND ');
      // the hours lose what went (memory's copy of these detections is in the database too)
      for (final r in await x.rawQuery('SELECT CAST(ts / 3600 AS INTEGER) AS h, COUNT(*) AS n FROM mesh_det WHERE $where GROUP BY h', a)) {
        final h = '${r['h']}';
        if (hours.containsKey(h)) hours[h] = math.max(0, hours[h]! - MacDb.asInt(r['n']));
      }
      final c = await x.rawDelete('DELETE FROM mesh_det WHERE $where', a);
      detCount = math.max(0, detCount - c);
      total = math.max(0, total - c);
      bool hit(Map<String, dynamic> d) => (node == null || d['node'] == node) && (mac == null || d['mac'] == mac);
      dets.removeWhere(hit);
      // the devices: one deleted, or one node taken out of each (gone when no node is left)
      final rows = mac != null ? await x.rawQuery('SELECT mac, j FROM mesh_dev WHERE mac = ?', [mac]) : await x.rawQuery('SELECT mac, j FROM mesh_dev WHERE j LIKE ? ESCAPE \'\\\'', [likeAny('"$node"')]);
      final b = x.batch();
      for (final r in rows) {
        final k = '${r['mac']}';
        final resident = devices[k] != null && !_pend.containsKey(k);
        if (resident) continue; // memory's: done below and written with it
        var gone = node == null;
        if (!gone) {
          final d = (jsonDecode('${r['j']}') as Map).cast<String, dynamic>();
          final ns = ((d['nodes'] as Map?) ?? const {}).cast<String, dynamic>()..remove(node);
          d['nodes'] = ns;
          (d['at'] as Map?)?.remove(node);
          gone = ns.isEmpty;
          if (!gone) b.rawUpdate('UPDATE mesh_dev SET j = ? WHERE mac = ?', [jsonEncode(d), k]);
        }
        if (gone) {
          b.rawDelete('DELETE FROM mesh_dev WHERE mac = ?', [k]);
          deviceCount = math.max(0, deviceCount - 1);
        }
      }
      for (final e in devices.entries.toList()) {
        if (_pend.containsKey(e.key) || (mac != null && e.key != mac)) continue;
        final ns = ((e.value['nodes'] as Map?) ?? const {}).cast<String, dynamic>();
        if (node != null && !ns.containsKey(node)) continue;
        if (node != null) {
          ns.remove(node);
          e.value['nodes'] = ns;
          (e.value['at'] as Map?)?.remove(node);
        }
        if (node == null || ns.isEmpty) {
          devices.remove(e.key);
          _dirtyDev.remove(e.key);
          b.rawDelete('DELETE FROM mesh_dev WHERE mac = ?', [e.key]);
          deviceCount = math.max(0, deviceCount - 1);
        } else {
          _dirtyDev.add(e.key);
        }
      }
      if (mac != null && node == null) {
        together.remove(mac);
        for (final t in together.values) {
          t.remove(mac);
        }
      }
      _countsDirty = true;
      await b.commit(noResult: true);
      return c;
    });
    db.forget();
    dirty();
    db.kick();
    return n;
  }

  /// A report of the drone [mac] heard at [ts] ([n], its fix in it) into its log, and its last
  /// state. [ft]: the time its fix was taken by the drone's own clock (local_mesh.dart
  /// ridFixTime), kept with it so a restart puts the fix back in its place (_restoreFlight).
  /// [late]: a fix that came after newer ones (its lat, lon, alt, hagl; [n] says none of it),
  /// logged in among them by its time unless one this close is there already; the drone's last
  /// state stays where the newer ones put it.
  void addDroneReport(String mac, double ts, Map<String, dynamic> n, {double? ft, Map<String, dynamic>? late}) {
    final l = droneReports.putIfAbsent(mac, () => []);
    // a fix that came late, with one this close to it in the log already: a report without a fix
    final fix = late == null ? n : (ft != null && !_fixNear(l, ts, ft) ? late : const <String, dynamic>{});
    final lat = fix['lat'], lon = fix['lon'];
    final hasFix = lat is num && lon is num;
    // a new fix is its flight's path: kept as it comes (drones.py's one every 2 s left a drone
    // sending once a second with half its path, every other fix), one that came late as well
    // (the one that says where the phone's board first heard the flight is kept whatever came
    // just before: a restart mid-flight puts that spot back, local_mesh.dart _restoreFlight)
    if (n['heard'] == null && l.isNotEmpty && !(late != null && hasFix)) {
      final last = l.last, la = last['lat'], lo = last['lon'];
      final moved = hasFix && !(la is num && lo is num && samePlace(la.toDouble(), lo.toDouble(), lat.toDouble(), lon.toDouble()));
      if (ts - (last['ts'] as num) < (moved ? _reportMovedS : _reportStillS)) return;
    }
    l.add({
      'ts': ts,
      if (ft != null && hasFix) 'ft': ft,
      if (n['node'] != null) 'node': n['node'],
      for (final k in const ['lat', 'lon', 'alt', 'hagl'])
        if (fix[k] != null) k: fix[k],
      for (final k in const ['spd', 'plat', 'plon', 'heard'])
        if (n[k] != null) k: n[k],
    });
    thinReports(l);
    final last = droneLast.putIfAbsent(mac, () => {'first': ts, 'reports': 0});
    last['reports'] = ((last['reports'] as num?) ?? 0).toInt() + 1;
    last['last'] = ts;
    for (final k in const ['id', 'idt', 'op', 'desc', 'lat', 'lon', 'alt', 'hagl', 'spd', 'hdg', 'plat', 'plon', 'src', 'rssi', 'node']) {
      if (n[k] != null && n[k] != '') last[k] = n[k];
    }
    dirty();
  }

  /// A fix taken at [ft] (the drone's own time) in [l] already, or one taken within
  /// [_reportMovedS] of it: among the reports that came in the last few minutes before [ts].
  static bool _fixNear(List<Map<String, dynamic>> l, double ts, double ft) {
    for (var k = l.length - 1; k >= 0 && ts - (l[k]['ts'] as num) < 240; k--) {
      final f = l[k]['ft'];
      if (f is num && (f - ft).abs() < _reportMovedS) return true;
    }
    return false;
  }

  /// A drone report from before now (a Recon's catch-up): in its place by time among the ones
  /// kept, as close as live ones are kept; the drone's last state moves only when it is the
  /// newest (an older one fills in only what is missing). False when one this close in time was
  /// kept already (it came live).
  bool importDroneReport(String mac, double ts, Map<String, dynamic> n) {
    final l = droneReports.putIfAbsent(mac, () => []);
    var i = l.length;
    while (i > 0 && (l[i - 1]['ts'] as num) > ts) {
      i--;
    }
    if (i > 0 && ts - (l[i - 1]['ts'] as num) < _reportMovedS) return false;
    if (i < l.length && (l[i]['ts'] as num) - ts < _reportMovedS) return false;
    if (i < l.length) _reshaped(l); // in among the others: its file written anew
    l.insert(i, {
      'ts': ts,
      for (final k in const ['node', 'lat', 'lon', 'alt', 'hagl', 'spd', 'plat', 'plon'])
        if (n[k] != null) k: n[k],
    });
    thinReports(l);
    final last = droneLast.putIfAbsent(mac, () => {'first': ts, 'reports': 0});
    last['reports'] = ((last['reports'] as num?) ?? 0).toInt() + 1;
    if (ts < ((last['first'] as num?) ?? ts)) last['first'] = ts;
    final newest = ts >= ((last['last'] as num?) ?? 0);
    if (newest) last['last'] = ts;
    for (final k in const ['id', 'idt', 'op', 'desc', 'lat', 'lon', 'alt', 'hagl', 'spd', 'hdg', 'plat', 'plon', 'src', 'rssi', 'node']) {
      if (n[k] != null && n[k] != '' && (newest || last[k] == null)) last[k] = n[k];
    }
    dirty();
    return true;
  }

  /// Forgets the drone [home] (a long press on it, export.dart deleteDetection): its last
  /// report and its flights. Its name, tag and notes, its other addresses and its kit stay,
  /// for when it is heard again.
  void forgetDrone(String home) {
    home = home.toUpperCase();
    droneLast.remove(home);
    droneReports.remove(home);
    dirty();
  }

  // ------------------------------------------------------------------ drone links

  /// The drone [mac] is: its own MAC when [mac] is linked to one (drone_links.dart), else [mac].
  String droneHome(String mac) {
    var k = mac.toUpperCase();
    for (var i = 0; i < 4; i++) {
      final to = droneLinks[k]?['to'];
      if (to is! String || to.isEmpty || to == k) break;
      k = to;
    }
    return k;
  }

  /// The drone [home]'s other addresses and the radio each came on, in the order linked.
  List<(String, String)> droneLinksOf(String home) {
    final h = home.toUpperCase();
    final l = [
      for (final e in droneLinks.entries)
        if (e.value['to'] == h) (e.key, '${e.value['src'] ?? ''}', ((e.value['at'] as num?) ?? 0).toDouble()),
    ]..sort((a, b) => a.$3.compareTo(b.$3));
    return [for (final x in l) (x.$1, x.$2)];
  }

  /// [mac] is the drone [home] heard on another radio ([src]); what was linked to [mac] goes to
  /// [home] with it. The radio is brought up to date on a link already made.
  void droneLink(String home, String mac, String src, double ts) {
    home = home.toUpperCase();
    mac = mac.toUpperCase();
    if (mac.isEmpty || mac == home) return;
    final cur = droneLinks[mac];
    if (cur != null && cur['to'] == home) {
      if (src.isNotEmpty && cur['src'] != src) {
        cur['src'] = src;
        dirty();
      }
      return;
    }
    droneLinks[mac] = {'to': home, 'src': src, 'at': ts};
    for (final e in droneLinks.values) {
      if (e['to'] == mac) e['to'] = home;
    }
    droneLinks.remove(home); // the drone's own address is no link
    dirty();
  }

  /// The drone kept under [other] is [home] heard on another radio ([src]): its reports join
  /// [home]'s in time order, its last state fills in what [home]'s lacks (the newer one's
  /// position), its name, tag and notes where [home] has none, its kit; [other] becomes a link.
  void foldDrone(String home, String other, {String src = '', double ts = 0}) {
    home = home.toUpperCase();
    other = other.toUpperCase();
    if (home == other) return;
    final ro = droneReports.remove(other);
    if (ro != null && ro.isNotEmpty) {
      final l = [...?droneReports[home], ...ro]..sort((a, b) => ((a['ts'] as num?) ?? 0).compareTo((b['ts'] as num?) ?? 0));
      thinReports(l);
      droneReports[home] = l;
    }
    final lo = droneLast.remove(other);
    if (lo != null) {
      final lh = droneLast[home];
      if (lh == null) {
        droneLast[home] = lo;
      } else {
        final newer = ((lo['last'] as num?) ?? 0) > ((lh['last'] as num?) ?? 0);
        lo.forEach((k, v) {
          if (v == null || v == '' || k == 'src') return;
          if (k == 'reports') {
            lh['reports'] = ((lh['reports'] as num?) ?? 0).toInt() + ((v as num?) ?? 0).toInt();
          } else if (k == 'first') {
            if ((v as num) < ((lh['first'] as num?) ?? v)) lh['first'] = v;
          } else if (k == 'last') {
            if ((v as num) > ((lh['last'] as num?) ?? 0)) lh['last'] = v;
          } else if (lh[k] == null || lh[k] == '' || (newer && const {'lat', 'lon', 'alt', 'hagl', 'spd', 'hdg', 'plat', 'plon', 'rssi', 'node'}.contains(k))) {
            lh[k] = v;
          }
        });
      }
    }
    final mo = droneMeta.remove(other);
    if (mo != null) {
      final mh = droneMeta.putIfAbsent(home, () => {});
      for (final k in const ['alias', 'notes']) {
        final v = '${mo[k] ?? ''}';
        if (v.isEmpty) continue;
        final h = '${mh[k] ?? ''}';
        mh[k] = h.isEmpty ? v : (k == 'notes' && h != v ? '$h\n$v' : h);
      }
      if ((mh['tag'] ?? 'unknown') == 'unknown' && mo['tag'] != null) mh['tag'] = mo['tag'];
    }
    final ko = kits.remove(other);
    if (ko != null) {
      for (final p in ko['parts'] as List) {
        final pm = (p as Map).cast<String, dynamic>();
        kitAdd(home, '${pm['mac']}', '${pm['role']}', by: '${pm['by'] ?? 'you'}', ts: ((pm['at'] as num?) ?? ts).toDouble());
      }
      for (final x in ko['no'] as List) {
        kitNo(home, '$x');
      }
    }
    droneLink(home, other, src.isNotEmpty ? src : '${lo?['src'] ?? ''}', ts);
    dirty();
  }

  /// The drones in the phone's drone log kept apart that send one aircraft's ID (heard before
  /// the app kept a drone's radios together): each folded into the one heard first. The pairs
  /// folded, (the drone kept, the one folded into it).
  List<(String, String)> foldDronesByID() {
    final by = <String, List<String>>{};
    for (final e in droneLast.entries) {
      final id = '${e.value['id'] ?? ''}';
      if (!idNamesOne(id, e.value['idt'])) continue;
      (by[id.trimRight().toUpperCase()] ??= []).add(e.key);
    }
    final out = <(String, String)>[];
    for (final g in by.values) {
      if (g.length < 2) continue;
      g.sort((a, b) => ((droneLast[a]?['first'] as num?) ?? 0).compareTo((droneLast[b]?['first'] as num?) ?? 0));
      for (final o in g.skip(1)) {
        foldDrone(g.first, o, ts: ((droneLast[o]?['first'] as num?) ?? 0).toDouble());
        out.add((g.first, o));
      }
    }
    return out;
  }

  // ------------------------------------------------------------------ drone kits

  /// [drone]'s kit: its parts ({mac, role, by: 'you' | 'suggested', at}), in the order added.
  List<Map<String, dynamic>> kitParts(String drone) => [
    for (final p in (kits[droneHome(drone)]?['parts'] as List? ?? const [])) (p as Map).cast<String, dynamic>(),
  ];

  /// The devices said not to be part of [drone]'s kit.
  Set<String> kitNos(String drone) => {for (final x in (kits[droneHome(drone)]?['no'] as List? ?? const [])) '$x'};

  /// The kits [mac] is part of: (the drone, its role there).
  List<(String, String)> kitsOf(String mac) {
    final k = mac.toUpperCase();
    return [
      for (final e in kits.entries)
        for (final p in e.value['parts'] as List)
          if ((p as Map)['mac'] == k) (e.key, '${p['role']}'),
    ];
  }

  Map<String, dynamic> _kit(String drone) => kits.putIfAbsent(droneHome(drone), () => {'parts': <Map<String, dynamic>>[], 'no': <String>[]});

  /// [mac] is part of [drone]'s kit as [role] (drone_kits.dart KitRole), added by [by]: 'you',
  /// or 'suggested' (a suggestion taken). Its role changes when it is already.
  void kitAdd(String drone, String mac, String role, {String by = 'you', double? ts}) {
    final k = mac.toUpperCase();
    final home = droneHome(drone);
    if (k.isEmpty || k == home || droneHome(k) == home) return; // the drone itself, or one of its radios
    final kit = _kit(home);
    final parts = (kit['parts'] as List).cast<Map<String, dynamic>>();
    final cur = parts.where((p) => p['mac'] == k).firstOrNull;
    if (cur != null) {
      cur['role'] = role;
    } else {
      parts.add({'mac': k, 'role': role, 'by': by, 'at': ts ?? clockNow()});
    }
    (kit['no'] as List).remove(k);
    dirty();
  }

  /// [mac] taken out of [drone]'s kit.
  void kitRemove(String drone, String mac) {
    final kit = kits[droneHome(drone)];
    if (kit == null) return;
    (kit['parts'] as List).removeWhere((p) => (p as Map)['mac'] == mac.toUpperCase());
    dirty();
  }

  /// [mac] is not part of [drone]'s kit: never suggested for it again (taken out if it was in).
  void kitNo(String drone, String mac) {
    final k = mac.toUpperCase();
    final kit = _kit(drone);
    (kit['parts'] as List).removeWhere((p) => (p as Map)['mac'] == k);
    final no = kit['no'] as List;
    if (!no.contains(k)) no.add(k);
    dirty();
  }

  Map<String, dynamic> stats(double now) {
    final h = now ~/ 3600;
    var day = 0;
    for (var i = 0; i < 24; i++) {
      day += hours['${h - i}'] ?? 0;
    }
    return {'total': total, 'day': day, 'macs': _db != null ? math.max(deviceCount, devices.length) : devices.length};
  }

  List<Map<String, dynamic>> hourly(double now) {
    final h = now ~/ 3600;
    return [
      for (var i = 23; i >= 0; i--) {'h': (h - i) * 3600, 'c': hours['${h - i}'] ?? 0},
    ];
  }

  // ---- groups
  Map<String, dynamic>? groupFor(String mac) => groups.where((g) => (g['members'] as List).contains(mac)).firstOrNull;
  String groupName(String mac) => '${groupFor(mac)?['name'] ?? ''}';
  Map<String, dynamic> groupOf() => {
    for (final g in groups)
      for (final mac in g['members'] as List) '$mac': {'name': g['name'], 'color': g['color']},
  };

  int groupCreate(String name, int color) {
    final id = groups.fold<int>(0, (a, g) => math.max(a, (g['id'] as num).toInt())) + 1;
    groups.add({'id': id, 'name': name, 'color': color, 'members': <String>[]});
    dirty();
    return id;
  }

  void groupMove(String mac, int? id) {
    for (final g in groups) {
      (g['members'] as List).remove(mac);
    }
    if (id != null) {
      final g = groups.where((g) => g['id'] == id).firstOrNull;
      if (g != null) (g['members'] as List).add(mac);
    }
    dirty();
  }

  // ------------------------------------------------------------------ reads for the views

  /// The stored devices, newest first, as the Devices list asks ([src] 'det': detected,
  /// 'wd': wardriven, '' both; [dom]; [q] in its MAC, name, description, the user's name for
  /// it or its maker), [limit] of them, and how many match: every device, the database's too.
  Future<(List<MapEntry<String, Map<String, dynamic>>>, int)> devicesWhere({String q = '', String dom = '', String src = '', int limit = 300, String? Function(String mac)? vendor}) async {
    final ql = q.toLowerCase();
    bool srcOk(Map v) {
      final wdOnly = v['wd'] == true && v['det'] != true;
      return src == 'wd' ? v['wd'] == true : (src == 'det' ? !wdOnly : true);
    }

    bool ok(String mac, Map<String, dynamic> v) =>
        srcOk(v) &&
        (dom.isEmpty || v['dom'] == dom) &&
        (ql.isEmpty || '$mac ${v['descr']} ${v['name']} ${aliases[mac] ?? ''} ${vendor?.call(mac) ?? ''}'.toLowerCase().contains(ql));
    final db = _db;
    if (db == null) {
      final all = [
        for (final e in devices.entries)
          if (ok(e.key, e.value)) e,
      ]..sort((a, b) => ((b.value['last'] as num?) ?? 0).compareTo((a.value['last'] as num?) ?? 0));
      return (all.take(limit).toList(), all.length);
    }
    await db.flush();
    final w = <String>[], a = <Object?>[];
    if (src == 'wd') w.add('wd = 1');
    if (src == 'det') w.add('NOT (ifnull(wd, 0) = 1 AND ifnull(det, 0) = 0)');
    if (dom.isNotEmpty) {
      w.add('dom = ?');
      a.add(dom);
    }
    final where = w.isEmpty ? '1' : w.join(' AND ');
    if (ql.isEmpty) {
      return db.run((x) async {
        final rows = await x.rawQuery('SELECT mac, j FROM mesh_dev WHERE $where ORDER BY last_ts DESC LIMIT ?', [...a, limit]);
        final n = MacDb.asInt((await x.rawQuery('SELECT COUNT(*) AS n FROM mesh_dev WHERE $where', a)).first['n']);
        return ([for (final r in rows) MapEntry('${r['mac']}', _resident('${r['mac']}', '${r['j']}'))], n);
      });
    }
    // a text match takes the maker's name too (a lookup, not in the table): every device of
    // the filter is read, a few thousand at a time, newest first
    final out = <MapEntry<String, Map<String, dynamic>>>[];
    var n = 0;
    double? before;
    while (true) {
      final rows = await db.run((x) => x.rawQuery(
        'SELECT mac, last_ts, descr, name, dom, det, wd, j FROM mesh_dev WHERE $where${before == null ? '' : ' AND last_ts < ?'} ORDER BY last_ts DESC LIMIT 4000',
        [...a, ?before],
      ));
      if (rows.isEmpty) break;
      for (final r in rows) {
        final mac = '${r['mac']}';
        final v = {'descr': r['descr'], 'name': r['name'], 'dom': r['dom'], 'det': r['det'] == 1, 'wd': r['wd'] == 1};
        if (!ok(mac, v)) continue;
        n++;
        if (out.length < limit) out.add(MapEntry(mac, _resident(mac, '${r['j']}')));
      }
      if (rows.length < 4000) break;
      before = (rows.last['last_ts'] as num?)?.toDouble();
      if (before == null) break;
    }
    return (out, n);
  }

  Map<String, dynamic> _resident(String mac, String j) {
    final m = devices[mac];
    if (m != null && !_pend.containsKey(mac)) return m;
    return (jsonDecode(j) as Map).cast<String, dynamic>();
  }

  /// Every detection that passes [ok], oldest first, read [chunk] at a time ([each] gets
  /// them): the export's rows without the whole list in memory.
  Future<void> eachDet(void Function(Map<String, dynamic> d) each, {double? since, int chunk = 5000}) async {
    final db = _db;
    if (db == null) {
      for (final d in dets) {
        if (since == null || ((d['ts'] as num?) ?? 0) >= since) each(d);
      }
      return;
    }
    await db.flush();
    var after = -1;
    while (true) {
      final rows = await db.run((x) => x.rawQuery('SELECT id, j FROM mesh_det WHERE id > ?${since == null ? '' : ' AND ts >= ?'} ORDER BY id LIMIT ?', [after, ?since, chunk]));
      for (final r in rows) {
        each((jsonDecode('${r['j']}') as Map).cast<String, dynamic>());
      }
      if (rows.length < chunk) break;
      after = MacDb.asInt(rows.last['id']);
    }
  }

  /// The detections from [since] to [until] (the Metrics view's range): their ts, mac,
  /// node, dom, type, descr and rssi.
  Future<List<Map<String, dynamic>>> detsBetween(double since, double until) async {
    final db = _db;
    if (db == null) {
      return [
        for (final r in dets)
          if (((r['ts'] as num?) ?? 0) >= since && ((r['ts'] as num?) ?? 0) <= until) r,
      ];
    }
    await db.flush();
    final rows = await db.run((x) => x.rawQuery('SELECT ts, mac, node, dom, type, descr, rssi FROM mesh_det WHERE ts >= ? AND ts <= ? ORDER BY ts', [since, until]));
    return [for (final r in rows) Map<String, dynamic>.of(r)];
  }

  /// What the nodes [ids] detected, as the phone keeps it (the database's too), for a node's
  /// page (node_dets.dart). [groups]: each device's detections by them summed up ({mac, first,
  /// last, n, best, row: the newest one}). [records]: the device records that name one of them
  /// (each node's sightings counted, and since 'at' is kept its own first and last time and last
  /// signal), the wardriven-only ones aside.
  Future<({List<Map<String, dynamic>> groups, Map<String, Map<String, dynamic>> records})> nodeHistory(Iterable<String> ids) async {
    final want = {for (final i in ids) i.toUpperCase()};
    final groups = <String, Map<String, dynamic>>{};
    final records = <String, Map<String, dynamic>>{};
    bool named(Map<String, dynamic> d) {
      if (d['wd'] == true && d['det'] != true) return false;
      final ns = d['nodes'];
      return ns is Map && ns.keys.any((k) => want.contains('$k'.toUpperCase()));
    }

    if (want.isEmpty) return (groups: <Map<String, dynamic>>[], records: records);
    final db = _db;
    if (db == null) {
      // memory holds every one
      for (final r in dets) {
        final mac = '${r['mac'] ?? ''}'.toUpperCase();
        if (mac.isEmpty || !want.contains('${r['node'] ?? ''}'.toUpperCase())) continue;
        final ts = ((r['ts'] as num?) ?? 0).toDouble();
        final rssi = (r['rssi'] as num?)?.toInt();
        final g = groups[mac];
        if (g == null) {
          groups[mac] = {'mac': mac, 'first': ts, 'last': ts, 'n': 1, 'best': rssi, 'row': r};
          continue;
        }
        g['n'] = (g['n'] as int) + 1;
        if (ts < (g['first'] as double)) g['first'] = ts;
        if (ts >= (g['last'] as double)) {
          g['last'] = ts;
          g['row'] = r;
        }
        if (rssi != null && (g['best'] == null || rssi > (g['best'] as int))) g['best'] = rssi;
      }
      for (final e in devices.entries) {
        if (named(e.value)) records[e.key] = e.value;
      }
      return (groups: groups.values.toList(), records: records);
    }
    await db.flush();
    final q = qmarks(want.length), a = want.toList();
    await db.run((x) async {
      for (final r in await x.rawQuery('SELECT mac, MIN(ts) AS f, MAX(ts) AS l, COUNT(*) AS n, MAX(rssi) AS b FROM mesh_det WHERE node IN ($q) GROUP BY mac', a)) {
        final mac = '${r['mac'] ?? ''}'.toUpperCase();
        if (mac.isEmpty) continue;
        groups[mac] = {'mac': mac, 'first': (r['f'] as num?)?.toDouble() ?? 0, 'last': (r['l'] as num?)?.toDouble() ?? 0, 'n': MacDb.asInt(r['n']), 'best': (r['b'] as num?)?.toInt()};
      }
      // each device's newest detection by them (with one max() alone, SQLite gives that row's columns)
      for (final r in await x.rawQuery('SELECT mac, MAX(ts) AS l, j FROM mesh_det WHERE node IN ($q) GROUP BY mac', a)) {
        final g = groups['${r['mac'] ?? ''}'.toUpperCase()];
        if (g == null) continue;
        try {
          g['row'] = (jsonDecode('${r['j']}') as Map).cast<String, dynamic>();
        } catch (_) {}
      }
      // the records, in one pass (a node by no name, the board's own catches before its id came,
      // has no record to look for)
      final likes = [
        for (final id in want)
          if (id.isNotEmpty) likeAny('"$id"'),
      ];
      if (likes.isEmpty) return;
      final where = List.filled(likes.length, "j LIKE ? ESCAPE '\\'").join(' OR ');
      for (final r in await x.rawQuery('SELECT mac, j FROM mesh_dev WHERE $where', likes)) {
        try {
          final d = (jsonDecode('${r['j']}') as Map).cast<String, dynamic>();
          if (named(d)) records['${r['mac']}'] = d;
        } catch (_) {}
      }
    });
    // memory's records over the database's: the newest, with what was heard since they were written
    for (final e in devices.entries) {
      if (!_pend.containsKey(e.key) && named(e.value)) records[e.key] = e.value;
    }
    return (groups: groups.values.toList(), records: records);
  }

  /// When each of [macs] was first heard (the database's records, memory's first).
  Future<Map<String, double>> firstsOf(Iterable<String> macs) async {
    final out = <String, double>{};
    final rest = <String>[];
    for (final m in macs) {
      final d = devices[m];
      if (d != null && !_pend.containsKey(m)) {
        out[m] = ((d['first'] as num?) ?? 0).toDouble();
      } else {
        rest.add(m);
      }
    }
    final db = _db;
    if (db == null || rest.isEmpty) return out;
    await db.flush();
    for (final part in slices(rest)) {
      for (final r in await db.run((x) => x.rawQuery('SELECT mac, first_ts FROM mesh_dev WHERE mac IN (${qmarks(part.length)})', part))) {
        out['${r['mac']}'] = ((r['first_ts'] as num?) ?? 0).toDouble();
      }
    }
    return out;
  }

  /// Every device, oldest first, [chunk] at a time (the devices export).
  Future<void> eachDevice(void Function(String mac, Map<String, dynamic> d) each, {int chunk = 5000}) async {
    final db = _db;
    if (db == null) {
      final l = devices.entries.toList()..sort((a, b) => ((a.value['first'] as num?) ?? 0).compareTo((b.value['first'] as num?) ?? 0));
      for (final e in l) {
        each(e.key, e.value);
      }
      return;
    }
    await db.flush();
    double? after;
    var macAfter = '';
    while (true) {
      final rows = await db.run((x) => x.rawQuery(
        after == null
            ? 'SELECT mac, first_ts, j FROM mesh_dev ORDER BY first_ts, mac LIMIT ?'
            : 'SELECT mac, first_ts, j FROM mesh_dev WHERE first_ts > ? OR (first_ts = ? AND mac > ?) ORDER BY first_ts, mac LIMIT ?',
        [if (after != null) ...[after, after, macAfter], chunk],
      ));
      for (final r in rows) {
        each('${r['mac']}', (jsonDecode('${r['j']}') as Map).cast<String, dynamic>());
      }
      if (rows.length < chunk) break;
      after = (rows.last['first_ts'] as num?)?.toDouble() ?? 0;
      macAfter = '${rows.last['mac']}';
    }
  }

  // ------------------------------------------------------------------ the database

  Future<void> _dbLoad(MacDb db) async {
    for (final r in await db.db.rawQuery("SELECT k, n FROM counter WHERE k IN ('mesh:dev', 'mesh:det')")) {
      if (r['k'] == 'mesh:dev') deviceCount = MacDb.asInt(r['n']);
      if (r['k'] == 'mesh:det') detCount = MacDb.asInt(r['n']);
    }
    // the live screens' share: the latest detections and the devices heard in the last day
    final d = await db.db.rawQuery('SELECT j FROM mesh_det ORDER BY id DESC LIMIT ?', [keepDets]);
    final fromDb = [for (final r in d.reversed) (jsonDecode('${r['j']}') as Map).cast<String, dynamic>()];
    // anything taken while the database was being read goes after what it had
    final waiting = _detOut.toSet();
    dets = [...fromDb, ...dets.where(waiting.contains)];
    final since = clockNow() - 86400;
    final rows = await db.db.rawQuery('SELECT mac, j FROM mesh_dev WHERE last_ts >= ? ORDER BY last_ts DESC LIMIT ?', [since, keepHot ~/ 2]);
    for (final r in rows.reversed) {
      devices.putIfAbsent('${r['mac']}', () => (jsonDecode('${r['j']}') as Map).cast<String, dynamic>());
    }
  }

  /// mesh.json's devices and detections (an earlier version kept them there) into the
  /// database, once, in one transaction; the file as it was is copied to
  /// backup-premigration/ first. The next save writes it without them.
  Future<void> _migrate(MacDb mdb, Database db, Map<String, dynamic>? j, File? f) async {
    if (await mdb.getKv('mesh.migrated') != null) {
      if (j?['indb'] != true) {
        // a file written without the database (it would not open once): what it has goes in
        // too, merged by device, its detections added
        if (devices.isNotEmpty || dets.isNotEmpty) await _putAll(db, merge: true);
      }
      _afterMigrate();
      return;
    }
    if (f != null && devices.isNotEmpty) {
      try {
        final dir = Directory('${f.parent.path}/backup-premigration');
        await dir.create(recursive: true);
        final to = File('${dir.path}/mesh.json');
        await f.copy(await to.exists() ? '${to.path}.${DateTime.now().millisecondsSinceEpoch}' : to.path);
      } catch (e) {
        debugPrint('store: could not copy mesh.json aside ($e): left as it is');
        return; // nothing changes until a copy is safe
      }
    }
    await _putAll(db, merge: false);
    _afterMigrate();
  }

  Future<void> _putAll(Database db, {required bool merge}) async {
    // not what came in while the database was read: that is written as usual
    final waiting = _detOut.toSet();
    final devs = {
      for (final e in devices.entries)
        if (!_pend.containsKey(e.key)) e.key: e.value,
    };
    var ds = [
      for (final d in dets)
        if (!waiting.contains(d)) d,
    ];
    if (merge) {
      // a file from a time without the database: its detections from after the newest the
      // database has (the older ones it has already)
      final top = (await db.rawQuery('SELECT MAX(ts) AS t FROM mesh_det')).first['t'] as num?;
      if (top != null) ds = [for (final d in ds) if (((d['ts'] as num?) ?? 0) > top) d];
    }
    await db.transaction((txn) async {
      final rows = <List<Object?>>[];
      for (final part in slices(devs.keys.toList())) {
        final got = merge
            ? {for (final r in await txn.rawQuery('SELECT mac, j FROM mesh_dev WHERE mac IN (${qmarks(part.length)})', part)) '${r['mac']}': '${r['j']}'}
            : const <String, String>{};
        for (final mac in part) {
          final d = devs[mac]!;
          final had = got[mac];
          rows.add(_row(mac, had == null ? d : _merged((jsonDecode(had) as Map).cast<String, dynamic>(), d)));
        }
      }
      final b = txn.batch();
      insertRows(b, 'mesh_dev', _devCols, rows);
      insertRows(b, 'mesh_det', _detCols, [for (final d in ds) _detRow(d)], verb: '');
      b
        ..execute('INSERT OR IGNORE INTO macs (mac) SELECT mac FROM mesh_dev')
        ..execute("INSERT OR REPLACE INTO counter (k, n) SELECT 'mesh:dev', COUNT(*) FROM mesh_dev")
        ..execute("INSERT OR REPLACE INTO counter (k, n) SELECT 'mesh:det', COUNT(*) FROM mesh_det");
      MacDb.putKv(b, 'mesh.migrated', '${timeNow().toIso8601String()} devices=${devs.length} dets=${ds.length}');
      await b.commit(noResult: true);
    });
    debugPrint('store: moved into the database: ${devs.length} devices, ${ds.length} detections');
  }

  /// Two records of one device as one (a file's and the database's).
  static Map<String, dynamic> _merged(Map<String, dynamic> a, Map<String, dynamic> b) {
    final out = {...a};
    double n(Object? v) => (v as num?)?.toDouble() ?? 0;
    out['first'] = math.min(n(a['first'] ?? b['first']), n(b['first'] ?? a['first']));
    out['last'] = math.max(n(a['last']), n(b['last']));
    out['hits'] = math.max(n(a['hits']), n(b['hits'])).toInt();
    if (b['best'] is num && (a['best'] is! num || (b['best'] as num) > (a['best'] as num))) out['best'] = b['best'];
    for (final k in const ['dom', 'type', 'descr', 'name']) {
      if ('${out[k] ?? ''}'.isEmpty && '${b[k] ?? ''}'.isNotEmpty) out[k] = b[k];
    }
    if (b['det'] == true) out['det'] = true;
    if (b['wd'] == true) out['wd'] = true;
    out['nodes'] = {...((a['nodes'] as Map?) ?? const {}), ...((b['nodes'] as Map?) ?? const {})};
    out['intel'] = {...((a['intel'] as Map?) ?? const {}), ...((b['intel'] as Map?) ?? const {})};
    return out;
  }

  /// After the move: memory keeps the live share (the rest is in the database).
  void _afterMigrate() {
    if (devices.length > keepHot) {
      final l = devices.entries.toList()..sort((a, b) => ((a.value['last'] as num?) ?? 0).compareTo((b.value['last'] as num?) ?? 0));
      devices = {for (final e in l.skip(l.length - keepHot)) e.key: e.value};
    }
    if (dets.length > keepDets) dets = dets.sublist(dets.length - keepDets);
    dirty(); // the file again, now without them
  }

  static const _devCols = ['mac', 'first_ts', 'last_ts', 'hits', 'best', 'dom', 'type', 'descr', 'name', 'det', 'wd', 'j'];
  static const _detCols = ['ts', 'mac', 'node', 'dom', 'type', 'descr', 'rssi', 'j'];

  static List<Object?> _row(String mac, Map<String, dynamic> d) => [
    mac,
    (d['first'] as num?)?.toDouble(),
    (d['last'] as num?)?.toDouble(),
    (d['hits'] as num?)?.toInt(),
    (d['best'] as num?)?.toInt(),
    d['dom'] == null ? null : '${d['dom']}',
    d['type'] == null ? null : '${d['type']}',
    d['descr'] == null ? null : '${d['descr']}',
    d['name'] == null ? null : '${d['name']}',
    d['det'] == true ? 1 : 0,
    d['wd'] == true ? 1 : 0,
    jsonEncode(d),
  ];

  static List<Object?> _detRow(Map<String, dynamic> d) => [
    (d['ts'] as num?)?.toDouble() ?? 0,
    d['mac'] == null ? null : '${d['mac']}',
    d['node'] == null ? null : '${d['node']}',
    d['dom'] == null ? null : '${d['dom']}',
    d['type'] == null ? null : '${d['type']}',
    d['descr'] == null ? null : '${d['descr']}',
    (d['rssi'] as num?)?.toInt(),
    jsonEncode(d),
  ];

  Future<void> _prepare(DatabaseExecutor db) async {
    if (_pend.isEmpty) return;
    for (final part in slices(_pend.keys.toList())) {
      final got = {for (final r in await db.rawQuery('SELECT mac, j FROM mesh_dev WHERE mac IN (${qmarks(part.length)})', part)) '${r['mac']}': '${r['j']}'};
      for (final mac in part) {
        final ops = _pend.remove(mac);
        final d = devices[mac];
        if (ops == null || d == null) continue;
        final j = got[mac];
        if (j != null) {
          final s = (jsonDecode(j) as Map).cast<String, dynamic>();
          for (final op in ops) {
            op(s);
          }
          d
            ..clear()
            ..addAll(s);
        } else {
          deviceCount++;
          _countsDirty = true;
        }
        _dirtyDev.add(mac);
      }
    }
  }

  void _writeTo(Batch b) {
    _wDev.clear();
    final rows = <List<Object?>>[];
    for (final mac in _dirtyDev) {
      if (_pend.containsKey(mac)) continue;
      _wDev.add(mac);
      final d = devices[mac];
      if (d != null) rows.add(_row(mac, d));
    }
    _dirtyDev.removeAll(_wDev);
    insertRows(b, 'mesh_dev', _devCols, rows);
    insertRows(b, 'macs', const ['mac'], [for (final r in rows) [r[0]]], verb: 'OR IGNORE');
    _wDets = [..._detOut];
    _detOut.clear();
    insertRows(b, 'mesh_det', _detCols, [for (final d in _wDets) _detRow(d)], verb: '');
    if (_countsDirty || _wDets.isNotEmpty) {
      b
        ..rawInsert('INSERT OR REPLACE INTO counter (k, n) VALUES (?, ?)', ['mesh:dev', deviceCount])
        ..rawInsert('INSERT OR REPLACE INTO counter (k, n) VALUES (?, ?)', ['mesh:det', detCount]);
      _countsDirty = false;
    }
  }

  /// Another database in the place of a broken one ([DbPart.again]): the devices and the detections that memory holds
  /// are written into it, those it lacks.
  Future<void> _again(DatabaseExecutor db) async {
    _dirtyDev.addAll(devices.keys);
    double ts(Map<String, dynamic> d) => (d['ts'] as num?)?.toDouble() ?? 0;
    final waiting = _detOut.toSet(), since = dets.fold(double.maxFinite, (t, d) => math.min(t, ts(d)));
    final has = {for (final r in await db.rawQuery('SELECT ts, mac, node FROM mesh_det WHERE ts >= ?', [since])) (ts(r), r['mac'], r['node'])};
    _detOut.insertAll(0, [for (final d in dets) if (!waiting.contains(d) && !has.contains((ts(d), d['mac'], d['node']))) d]);
    detCount = MacDb.asInt((await db.rawQuery('SELECT COUNT(*) AS n FROM mesh_det')).first['n']) + _detOut.length;
    deviceCount = MacDb.asInt((await db.rawQuery('SELECT COUNT(*) AS n FROM mesh_dev')).first['n']);
    for (final part in slices([for (final k in devices.keys) if (!_pend.containsKey(k)) k])) {
      deviceCount += part.length - MacDb.asInt((await db.rawQuery('SELECT COUNT(*) AS n FROM mesh_dev WHERE mac IN (${qmarks(part.length)})', part)).first['n']);
    }
    _countsDirty = true;
  }

  void _written(bool ok) {
    if (!ok) {
      _dirtyDev.addAll(_wDev);
      _detOut.insertAll(0, _wDets);
      _countsDirty = true;
    }
    _wDev.clear();
    _wDets = const [];
    if (!ok) return;
    // memory down to [keepHot]: the least recently heard ones that are written go
    var over = devices.length - keepHot;
    if (over <= 0) return;
    final drop = <String>[];
    for (final k in devices.keys) {
      if (over <= 0) break;
      if (_dirtyDev.contains(k) || _pend.containsKey(k)) continue;
      drop.add(k);
      over--;
    }
    for (final k in drop) {
      devices.remove(k);
    }
  }
}

class _MeshPart implements DbPart {
  _MeshPart(this.s);
  final MeshStore s;
  @override
  bool get pending => s._pend.isNotEmpty || s._dirtyDev.isNotEmpty || s._detOut.isNotEmpty || s._countsDirty;
  @override
  Future<void> prepare(DatabaseExecutor db) => s._prepare(db);
  @override
  void write(Batch b) => s._writeTo(b);
  @override
  void written(bool ok) => s._written(ok);
  @override
  Future<void> again(DatabaseExecutor db) => s._again(db);
}
