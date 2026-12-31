part of 'wardrive.dart';

// Miles driven: each wardrive's, and all of this phone's wardrives together, from where the
// phone went (wd_track: a point every 5 m or more, as the trail keeps them).
//
// A track's length is the sum of its steps, less the steps nobody drives ([WdOdometer]): a GPS
// jump (faster than about 250 km/h from the point before) and a gap that teleports (over 5 min
// with no point and over 1 km from the point before: a drive resumed far from where it paused,
// the app gone for a while). The same rules measure the trail as it grows and a track read
// back, so a wardrive reads the same miles after the app starts again.
//
// Read once: each wardrive's measure is kept in the database with what it was measured from
// (kv 'wd.miles': its track's point count and its last point), so a start reads again only the
// tracks that changed since. The running wardrive's miles grow with each point its trail takes,
// on from the last point its track had; nothing is read again per fix.
//
// ALL is this phone's own wardrives. A dashboard's (D) shows its own miles but stays out of ALL:
// its track is made from what the dashboard's nodes heard (one of them at home), and the same
// drive can be one of this phone's own wardrives as well.

/// Metres from one point to another (great circle, the Earth's mean radius).
double wdMetres(double lat1, double lon1, double lat2, double lon2) {
  const r = 6371008.8, k = math.pi / 180;
  final sLat = math.sin((lat2 - lat1) * k / 2), sLon = math.sin((lon2 - lon1) * k / 2);
  final a = sLat * sLat + math.cos(lat1 * k) * math.cos(lat2 * k) * sLon * sLon;
  return 2 * r * math.asin(math.min(1.0, math.sqrt(a)));
}

/// Metres in a mile.
const wdMetresPerMile = 1609.344;

/// Miles as the screens show them: "3.27 mi" (to the hundredth under 100), "148.7 mi", then
/// "1,234 mi"; "-" while not known.
String wdMilesText(double? metres) {
  if (metres == null) return '-';
  final mi = metres / wdMetresPerMile;
  if (mi < 99.995) return '${mi.toStringAsFixed(2)} mi';
  if (mi < 999.95) return '${mi.toStringAsFixed(1)} mi';
  final s = '${mi.round()}', b = StringBuffer();
  for (var i = 0; i < s.length; i++) {
    if (i > 0 && (s.length - i) % 3 == 0) b.write(',');
    b.write(s[i]);
  }
  return '$b mi';
}

/// A track as measured: its length, how many points it had and its last point (where the next
/// step starts), so it is measured again only once it changed.
class WdMeasure {
  const WdMeasure(this.metres, this.points, this.t, this.lat, this.lon);
  final double metres;
  final int points;
  final double t, lat, lon;

  List<num> toJson() => [metres, points, t, lat, lon];

  static WdMeasure? fromJson(Object? j) {
    if (j is! List || j.length < 5) return null;
    final m = _d(j[0]), n = _i(j[1]), t = _d(j[2]), la = _d(j[3]), lo = _d(j[4]);
    if (m == null || n == null || t == null || la == null || lo == null) return null;
    return WdMeasure(m, n, t, la, lo);
  }
}

/// A track's length as driven, a point at a time in time order ([add]): each step from the
/// point before counts, less the steps nobody drives. A GPS jump: faster than [maxMps] (about
/// 250 km/h) from the point before. A gap that teleports: more than [gapS] since the point
/// before and more than [gapM] from it. Either way the next step starts at the new point.
class WdOdometer {
  WdOdometer();

  /// Going on from a track measured already: its length and its last point.
  WdOdometer.from(WdMeasure m) : metres = m.metres, points = m.points {
    if (m.points > 0) {
      _t = m.t;
      _lat = m.lat;
      _lon = m.lon;
    }
  }

  static const maxMps = 250 / 3.6, gapS = 300.0, gapM = 1000.0;

  double metres = 0;
  int points = 0;
  double? _t, _lat, _lon;

  /// The last point's time (null: none yet).
  double? get lastTs => _t;

  /// The clock put right since ([Wardrive.clockSet]).
  void redate(double Function(double t) at) {
    if (_t case final t?) _t = at(t);
  }

  /// The next point; true when the step to it counted.
  bool add(double t, double lat, double lon) {
    final t0 = _t;
    var counted = false;
    if (t0 != null) {
      final d = wdMetres(_lat!, _lon!, lat, lon), dt = t - t0;
      if (dt > 0 && d <= maxMps * dt && !(dt > gapS && d > gapM)) {
        metres += d;
        counted = d > 0;
      }
    }
    _t = t;
    _lat = lat;
    _lon = lon;
    points++;
    return counted;
  }

  WdMeasure get measure => WdMeasure(metres, points, _t ?? 0, _lat ?? 0, _lon ?? 0);

  /// The length of a whole track: (time, latitude, longitude), oldest first.
  static double of(Iterable<(double, double, double)> pts) {
    final o = WdOdometer();
    for (final (t, la, lo) in pts) {
      o.add(t, la, lo);
    }
    return o.metres;
  }
}

/// Miles driven, as the screens show them: each wardrive's ([WdSession.metres]) and all of this
/// phone's wardrives together ([allM]). Tells its listeners when they change: as the running
/// wardrive grows (each point its trail takes), when a wardrive starts, ends or goes, and once
/// the saved ones are measured. The wardrive map's HUD is built again from this alone.
class WdMiles extends ChangeNotifier {
  WdMiles._(this._w);
  final Wardrive _w;

  /// Every saved wardrive measured (until then their miles read "-"). With no database
  /// (memory holds every wardrive, with its miles) at once.
  bool get ready => _measured || !_w._keeping;
  bool _measured = false;

  /// The tracks measured from their points since this started (the rest came from the
  /// database's note of them; tests).
  @visibleForTesting
  int tracksRead = 0;

  // the running wardrive's odometer: from its saved track once that is measured (the points
  // that come before then wait in [_early]; those of one that ended meanwhile in [_ending])
  String? _run;
  WdOdometer? _odo;
  final _early = <(double, double, double)>[];
  final _ending = <String, List<(double, double, double)>>{};

  /// Wardrives whose miles this app's odometer keeps (the running one, and the ones it ran to
  /// their end): a measure of the saved tracks, a moment behind them, leaves them be.
  final _live = <String>{};
  bool _busy = false, _again = false, _disposed = false;

  @override
  void dispose() {
    _disposed = true;
    super.dispose();
  }

  /// All of this phone's own wardrives together, in metres, the running one with them (a
  /// dashboard's are left out: see above); null until they are measured.
  double? get allM {
    if (!ready) return null;
    var m = 0.0;
    for (final s in _w.sessions.values) {
      if (!s.remote) m += s.metres ?? 0;
    }
    return m;
  }

  /// The wardrive the map's SESSION is: the running one, or the last one.
  WdSession? get session {
    final c = _w.current;
    if (c != null) return c;
    WdSession? last;
    for (final s in _w.sessions.values) {
      if (last == null || s.start > last.start) last = s;
    }
    return last;
  }

  /// A wardrive started, with no track yet: its odometer from nothing.
  void _started(WdSession s) {
    _run = s.id;
    _odo = WdOdometer();
    _early.clear();
    _live.add(s.id);
    s.metres = 0;
    notifyListeners();
  }

  /// A point the running wardrive's trail took ([run]: that wardrive).
  void _point(String run, double t, double lat, double lon) {
    if (run != _run) _follow(run);
    final o = _odo;
    if (o == null) {
      _early.add((t, lat, lon));
      return;
    }
    if (o.add(t, lat, lon)) {
      _w.sessions[run]?.metres = o.metres;
      notifyListeners();
    }
  }

  /// The running wardrive is [run], with a track saved before now (the app started again on
  /// it, a dashboard's wardrive taken up): its odometer waits for that to be measured.
  void _follow(String run) {
    _run = run;
    _odo = null;
    _early.clear();
    _live.add(run);
    if (_w._db == null) {
      _seed(run, null);
    } else {
      _measure();
    }
  }

  /// The odometer of [run] as it starts: from its saved track as measured ([m]; null: none, on
  /// from the miles it has), then [pts], the points that came meanwhile (those after the last
  /// one it had). Its miles are that.
  WdOdometer _from(String run, WdMeasure? m, List<(double, double, double)> pts) {
    final o = m != null ? WdOdometer.from(m) : (WdOdometer()..metres = _w.sessions[run]?.metres ?? 0);
    for (final (t, la, lo) in pts) {
      final last = o.lastTs;
      if (last == null || t > last) o.add(t, la, lo);
    }
    _w.sessions[run]?.metres = o.metres;
    return o;
  }

  void _seed(String run, WdMeasure? m) {
    final o = _from(run, m, _early);
    _early.clear();
    _run = run;
    _odo = o;
    _live.add(run);
  }

  /// A wardrive ended, kept or dropped: its odometer stops, its miles stay. One that ended
  /// before its saved track was measured gets its miles once that is in.
  void _ended(String id) {
    if (_run == id) {
      if (_odo == null) _ending[id] = [..._early];
      _run = null;
      _odo = null;
      _early.clear();
    }
    notifyListeners();
  }

  /// The clock put right: the points it has, and those that wait for it.
  void _redate(double Function(double t) at) {
    _odo?.redate(at);
    for (final l in [_early, ..._ending.values]) {
      for (var i = 0; i < l.length; i++) {
        l[i] = (at(l[i].$1), l[i].$2, l[i].$3);
      }
    }
  }

  /// A wardrive deleted.
  void _gone(String id) {
    _ended(id);
    _live.remove(id);
    _ending.remove(id);
  }

  /// Every wardrive deleted.
  void _cleared() {
    _run = null;
    _odo = null;
    _early.clear();
    _ending.clear();
    _live.clear();
    notifyListeners();
  }

  /// Measures the saved tracks (the ones that changed since they were last measured; the rest
  /// from the database's note of them), then starts the running wardrive's odometer from its
  /// own. One at a time: asked again meanwhile, it goes again after.
  void _measure() {
    if (_disposed) return;
    if (_busy) {
      _again = true;
      return;
    }
    _busy = true;
    unawaited(_measureAll().whenComplete(() {
      _busy = false;
      if (_again) {
        _again = false;
        _measure();
      }
    }));
  }

  /// Until no measure is going (tests).
  @visibleForTesting
  Future<void> settled() async {
    while (_busy) {
      await Future<void>.delayed(const Duration(milliseconds: 5));
    }
  }

  Future<void> _measureAll() async {
    final db = _w._db;
    Map<String, WdMeasure>? got;
    if (db != null) {
      try {
        got = await _measureDb(db);
      } catch (e) {
        // the database shut under it (the app closing, everything cleared): what it has stands
        debugPrint('wardrive: miles: $e');
        return;
      }
      if (_disposed) return;
      for (final s in _w.sessions.values) {
        if (!_live.contains(s.id)) s.metres = got[s.id]?.metres ?? 0;
      }
      for (final e in _ending.entries) {
        _from(e.key, got[e.key], e.value);
      }
      _ending.clear();
    }
    final cur = _w.current;
    if (cur != null && (_run != cur.id || _odo == null)) {
      if (_run != cur.id) _early.clear();
      _seed(cur.id, got?[cur.id]);
    }
    _measured = true;
    notifyListeners();
    _w._changed(save: false); // the lists and pages that show each wardrive's
  }

  static const _kv = 'wd.miles';

  Future<Map<String, WdMeasure>> _measureDb(MacDb db) async {
    final kept = <String, WdMeasure>{};
    final note = await db.run((x) => x.rawQuery('SELECT v FROM kv WHERE k = ?', [_kv]));
    try {
      final j = jsonDecode('${note.firstOrNull?['v'] ?? '{}'}');
      if (j is Map) {
        for (final e in j.entries) {
          final m = WdMeasure.fromJson(e.value);
          if (m != null) kept['${e.key}'] = m;
        }
      }
    } catch (_) {} // a torn note: every track measured again
    final rows = await db.run((x) => x.rawQuery('SELECT run, COUNT(*) AS n, MAX(ts) AS t FROM wd_track GROUP BY run'));
    final got = <String, WdMeasure>{};
    var changed = kept.length != rows.length;
    for (final r in rows) {
      final id = '${r['run']}', n = MacDb.asInt(r['n']), t = (r['t'] as num?)?.toDouble() ?? 0;
      final k = kept[id];
      if (k != null && k.points == n && k.t == t) {
        got[id] = k;
        continue;
      }
      got[id] = await _measureRun(db, id);
      changed = true;
    }
    if (changed) {
      final v = jsonEncode({for (final e in got.entries) e.key: e.value.toJson()});
      await db.run((x) => x.rawInsert('INSERT OR REPLACE INTO kv (k, v) VALUES (?, ?)', [_kv, v]));
    }
    return got;
  }

  /// One wardrive's saved track measured, its points read a few thousand at a time.
  Future<WdMeasure> _measureRun(MacDb db, String id) => db.run((x) async {
    final o = WdOdometer();
    final c = await x.rawQueryCursor('SELECT ts, lat, lon FROM wd_track WHERE run = ? ORDER BY ts', [id], bufferSize: 4000);
    try {
      while (await c.moveNext()) {
        final r = c.current;
        o.add((r['ts'] as num).toDouble(), (r['lat'] as num).toDouble(), (r['lon'] as num).toDouble());
      }
    } finally {
      await c.close();
    }
    tracksRead++;
    return o.measure;
  });
}
