part of 'wardrive.dart';

// The wardrive in the phone's database (macdb.dart): every device, every wardrive and its
// own records, every positioned sighting, with no cap.
//
// Memory holds the devices heard lately (Wardrive.devices) and the running wardrive's. A
// line about a device that is not in memory makes up a record from the line at once (the
// screens show it) and keeps each change made to it; the next write reads the stored record,
// applies the same changes to it and puts the result in place of the made-up one. So a
// device heard again a month later keeps its first time, its loudest place, its count and
// its wardrives. Records that were written and not heard for a while leave memory (the
// least recently heard first); the database still has them.
//
// Writes go in one transaction about once a second (MacDb), each record whole (INSERT OR
// REPLACE), with the sightings, the wardrives' counts and the catch-up marks of the lines
// they came from, so a killed app asks the Recon again for exactly what it never saved.
//
// What reaches back further than memory reads the database: [WardriveQueries] (lists with
// their filters and sort, counts, KPIs, metrics, a device's sightings, the maps' devices)
// and the WiGLE export, which streams the rows to the file a few thousand at a time.

/// The wardrive's share of each write.
class _WdPart implements DbPart {
  _WdPart(this.w);
  final Wardrive w;
  @override
  bool get pending =>
      w._pend.isNotEmpty ||
      w._pendR.isNotEmpty ||
      w._dirtyG.isNotEmpty ||
      w._dirtyR.isNotEmpty ||
      w._obsOut.isNotEmpty ||
      w._trackOut.isNotEmpty ||
      w._dirtyRuns.isNotEmpty ||
      w._goneRuns.isNotEmpty ||
      w._stateDue ||
      w._countsDirty;
  @override
  Future<void> prepare(DatabaseExecutor db) => w._prepare(db);
  @override
  void write(Batch b) => w._writeTo(b);
  @override
  void written(bool ok) => w._written(ok);
  @override
  Future<void> again(DatabaseExecutor db) => w._again(db);
}

const _obsCols = ['ts', 'mac', 'kind', 'rssi', 'lat', 'lon', 'acc', 'run', 'node'];
const _runCols = ['id', 'start_ts', 'last_ts', 'end_ts', 'note', 'remote', 'fresh', 'nodes', 'n', 'kinds', 'obs'];
const _trackCols = ['run', 'ts', 'lat', 'lon'];

/// How a list of wardriven devices is sorted ([seen]: the most sightings first).
enum WdSort { recent, signal, name, channel, seen }

/// Which wardriven devices a list, a map or a count wants.
class WdQuery {
  const WdQuery({
    this.run,
    this.text = '',
    this.kinds,
    this.band = '',
    this.sec = '',
    this.placed = false,
    this.openOnly = false,
    this.since,
    this.newSince,
    this.pick = true,
    this.sort = WdSort.recent,
    this.limit = 300,
    this.offset = 0,
    this.nodes,
    this.macs,
    this.notMacs = false,
  });

  /// A wardrive's own records (as heard in it), or (null) every device's.
  final String? run;

  /// Every word of it somewhere in the device (SSID, name, MAC with or without colons,
  /// maker, security, channel, the node and its name, the user's name for it).
  final String text;

  /// wifi, ble, other (anything else); null: any.
  final Set<String>? kinds;

  /// '' any, or one band; [sec] '' any, or one security (WPA3 takes WPA2/WPA3 too).
  final String band, sec;
  final bool placed, openOnly;

  /// Heard at or after [since]; first heard (ever) at or after [newSince].
  final double? since, newSince;

  /// The node pick ([Wardrive.pick]) applies.
  final bool pick;
  final WdSort sort;
  final int limit, offset;

  /// Heard by one of these nodes (its node); null: any.
  final Set<String>? nodes;

  /// Only these MACs ([notMacs]: any but these); null: any.
  final Set<String>? macs;
  final bool notMacs;

  WdQuery copyWith({int? limit, int? offset, WdSort? sort, String? text}) => WdQuery(
    run: run,
    text: text ?? this.text,
    kinds: kinds,
    band: band,
    sec: sec,
    placed: placed,
    openOnly: openOnly,
    since: since,
    newSince: newSince,
    pick: pick,
    sort: sort ?? this.sort,
    limit: limit ?? this.limit,
    offset: offset ?? this.offset,
    nodes: nodes,
    macs: macs,
    notMacs: notMacs,
  );
}

/// The wardrive's reads that reach every device, not only those in memory: from the
/// database, or (with none) from memory, which then holds everything.
extension WardriveQueries on Wardrive {
  /// The phone keeps its wardriving in the database (false in a test without one, or on a
  /// phone where it would not open: then memory holds everything).
  bool get onDb => _db != null;

  /// Every device ever heard (all kinds).
  int get total => _db != null ? kindCount.values.fold(0, (a, b) => a + b) : devices.length;

  /// Every device of [kind] ever heard.
  int totalOf(String kind) => _db != null ? (kindCount[kind] ?? 0) : devices.values.where((d) => d.kind == kind).length;

  /// The devices [q] asks for, in its order, [q.limit] from [q.offset].
  Future<List<WdDevice>> query(WdQuery q) async {
    final db = _db;
    if (db == null) {
      final l = _memScope(q).where(_memTest(q)).toList()..sort(_memOrder(q.sort));
      return l.skip(q.offset).take(q.limit).toList();
    }
    await db.flush();
    final (from, where, args) = _sqlScope(q);
    final rows = await db.run((x) => x.rawQuery('SELECT t.* FROM $from WHERE $where ORDER BY ${_sqlOrder(q.sort)} LIMIT ? OFFSET ?', [...args, q.limit, q.offset]));
    return [for (final r in rows) _resident(q.run, r)];
  }

  /// How many devices [q] matches (its limit and offset aside).
  Future<int> count(WdQuery q) async {
    final db = _db;
    if (db == null) return _memScope(q).where(_memTest(q)).length;
    await db.flush();
    final (from, where, args) = _sqlScope(q);
    final r = await db.run((x) => x.rawQuery('SELECT COUNT(*) AS n FROM $from WHERE $where', args));
    return MacDb.asInt(r.first['n']);
  }

  /// How many of [q]'s devices have each security (Wi-Fi: 'sec:open', 'sec:WPA2'...) and each
  /// band ('band:2.4', 'band:ble'...): the list's chips. [q]'s own band and security aside.
  Future<Map<String, int>> facets(WdQuery q) async {
    final base = WdQuery(run: q.run, pick: q.pick, kinds: q.kinds, since: q.since, newSince: q.newSince, text: q.text, placed: q.placed, openOnly: q.openOnly);
    final out = <String, int>{};
    final db = _db;
    if (db == null) {
      for (final d in _memScope(base).where(_memTest(base))) {
        if (d.isWifi) out['sec:${d.sec}'] = (out['sec:${d.sec}'] ?? 0) + 1;
        final b = d.band.isEmpty ? Wardrive.bandOf(d.kind, d.ch, null) : d.band;
        out['band:$b'] = (out['band:$b'] ?? 0) + 1;
      }
      return out;
    }
    await db.flush();
    final (from, where, args) = _sqlScope(base);
    await db.run((x) async {
      for (final r in await x.rawQuery("SELECT ifnull(t.sec, '') AS v, COUNT(*) AS n FROM $from WHERE $where AND t.kind = 'wifi' GROUP BY v", args)) {
        out['sec:${r['v']}'] = MacDb.asInt(r['n']);
      }
      for (final r in await x.rawQuery("SELECT ifnull(t.band, '') AS v, COUNT(*) AS n FROM $from WHERE $where GROUP BY v", args)) {
        out['band:${r['v']}'] = MacDb.asInt(r['n']);
      }
    });
    return out;
  }

  /// What a wardrive (or everything) adds up to, as [Wardrive.stats], over every device.
  Future<WdStats> statsOf({String? session, double? now}) async {
    final db = _db;
    if (db == null) return stats(session: session, now: now);
    final t = now ?? _now();
    final st = WdStats();
    final h0 = (t ~/ 3600 - 23) * 3600.0;
    st.hourStart = h0;
    await db.flush();
    final (from, where, args) = _sqlScope(WdQuery(run: session));
    await db.run((x) async {
      final a = (await x.rawQuery(
        'SELECT COUNT(*) AS total, '
        'SUM(CASE WHEN t.lat IS NOT NULL AND t.lon IS NOT NULL THEN 1 ELSE 0 END) AS placed, '
        "SUM(CASE WHEN t.kind = 'wifi' AND t.sec = 'open' THEN 1 ELSE 0 END) AS open, "
        "SUM(CASE WHEN t.kind = 'wifi' AND (t.bits & 2) != 0 THEN 1 ELSE 0 END) AS hidden, "
        "SUM(CASE WHEN t.kind = 'wifi' AND (t.bits & 4) != 0 THEN 1 ELSE 0 END) AS wps, "
        'SUM(CASE WHEN t.first_ts > ? THEN 1 ELSE 0 END) AS nh '
        'FROM $from WHERE $where',
        [t - 3600, ...args],
      )).first;
      st
        ..total = MacDb.asInt(a['total'])
        ..placed = MacDb.asInt(a['placed'])
        ..open = MacDb.asInt(a['open'])
        ..hidden = MacDb.asInt(a['hidden'])
        ..wps = MacDb.asInt(a['wps'])
        ..newHour = MacDb.asInt(a['nh']);
      for (final r in await x.rawQuery('SELECT t.kind AS kd, ifnull(t.band, \'\') AS b, COUNT(*) AS n FROM $from WHERE $where GROUP BY kd, b', args)) {
        final n = MacDb.asInt(r['n']);
        st.byKind['${r['kd']}'] = (st.byKind['${r['kd']}'] ?? 0) + n;
        st.byBand['${r['b']}'] = (st.byBand['${r['b']}'] ?? 0) + n;
      }
      for (final r in await x.rawQuery(
        "SELECT CASE WHEN ifnull(t.sec, '') = '' THEN 'unknown' ELSE t.sec END AS s, COUNT(*) AS n FROM $from WHERE $where AND t.kind = 'wifi' GROUP BY s",
        args,
      )) {
        st.bySec['${r['s']}'] = MacDb.asInt(r['n']);
      }
      for (final r in await x.rawQuery("SELECT t.ch AS c, COUNT(*) AS n FROM $from WHERE $where AND t.kind = 'wifi' AND t.ch > 0 GROUP BY c", args)) {
        st.byCh[MacDb.asInt(r['c'])] = MacDb.asInt(r['n']);
      }
      final mk = await x.rawQuery(
        "SELECT CASE WHEN ifnull(t.maker, '') != '' THEN t.maker WHEN (t.bits & 1) != 0 OR substr(t.mac, 2, 1) IN ('2','3','6','7','A','B','E','F') "
        "THEN 'Random address' ELSE 'Unknown' END AS m, COUNT(*) AS n FROM $from WHERE $where GROUP BY m ORDER BY n DESC LIMIT 10",
        args,
      );
      st.byMaker = [for (final r in mk) ('${r['m']}', MacDb.asInt(r['n']))];
      for (final r in await x.rawQuery(
        'SELECT CAST((t.first_ts - ?) / 3600 AS INTEGER) AS i, COUNT(*) AS n FROM $from WHERE $where AND t.first_ts >= ? AND t.first_ts < ? GROUP BY i',
        [h0, ...args, h0, h0 + 86400],
      )) {
        final i = MacDb.asInt(r['i']);
        if (i >= 0 && i < 24) st.newPerHour[i] = MacDb.asInt(r['n']);
      }
    });
    return st;
  }

  /// The wardriving half of the Metrics view ([Wardrive.metrics]) over every device.
  Future<Map<String, dynamic>> metricsOf(double since, double until, {String? node, String? dom, required int bucket, required double start, required int nb}) async {
    final db = _db;
    if (db == null) return metrics(since, until, node: node, dom: dom, bucket: bucket, start: start, nb: nb);
    await db.flush();
    final w = <String>['t.last_ts >= ?', 't.first_ts <= ?'], a = <Object?>[since, until];
    if (node != null) {
      w.add('t.node = ?');
      a.add(node);
    }
    if (dom != null) {
      w.add('t.kind = ?');
      a.add(dom);
    }
    final where = w.join(' AND ');
    return db.run((x) async {
      final s = (await x.rawQuery(
        'SELECT COUNT(*) AS total, SUM(CASE WHEN t.first_ts >= ? THEN 1 ELSE 0 END) AS nw, '
        'SUM(CASE WHEN t.lat IS NOT NULL AND t.lon IS NOT NULL THEN 1 ELSE 0 END) AS placed, '
        "SUM(CASE WHEN t.kind = 'wifi' AND ifnull(t.sec, '') = 'open' THEN 1 ELSE 0 END) AS open FROM wd_dev t WHERE $where",
        [since, ...a],
      )).first;
      final kinds = <String, int>{'wifi': 0, 'ble': 0};
      for (final r in await x.rawQuery('SELECT t.kind AS kd, COUNT(*) AS n FROM wd_dev t WHERE $where GROUP BY kd', a)) {
        kinds['${r['kd']}'] = MacDb.asInt(r['n']);
      }
      final newSeries = <String, List<int>>{'wifi': List.filled(nb, 0), 'ble': List.filled(nb, 0)};
      for (final r in await x.rawQuery(
        'SELECT t.kind AS kd, CAST((t.first_ts - ?) / ? AS INTEGER) AS i, COUNT(*) AS n FROM wd_dev t WHERE $where AND t.first_ts >= ? GROUP BY kd, i',
        [start, bucket, ...a, since],
      )) {
        final i = math.min(nb - 1, math.max(0, MacDb.asInt(r['i'])));
        newSeries.putIfAbsent('${r['kd']}', () => List.filled(nb, 0))[i] += MacDb.asInt(r['n']);
      }
      final nodes = await x.rawQuery("SELECT t.node AS id, COUNT(*) AS n FROM wd_dev t WHERE $where AND ifnull(t.node, '') != '' GROUP BY id ORDER BY n DESC", a);
      final makers = await x.rawQuery(
        "SELECT CASE WHEN ifnull(t.maker, '') != '' THEN t.maker WHEN (t.bits & 1) != 0 THEN 'Random address' ELSE 'Unknown' END AS m, COUNT(*) AS n "
        'FROM wd_dev t WHERE $where GROUP BY m ORDER BY n DESC LIMIT 10',
        a,
      );
      final secs = await x.rawQuery(
        "SELECT CASE WHEN ifnull(t.sec, '') = '' THEN 'unknown' ELSE t.sec END AS s, COUNT(*) AS n FROM wd_dev t WHERE $where AND t.kind = 'wifi' "
        'GROUP BY s ORDER BY n DESC LIMIT 8',
        a,
      );
      final chs = await x.rawQuery("SELECT t.ch AS c, COUNT(*) AS n FROM wd_dev t WHERE $where AND t.kind = 'wifi' AND t.ch > 0 GROUP BY c ORDER BY c", a);
      return {
        'total': MacDb.asInt(s['total']),
        'new': MacDb.asInt(s['nw']),
        'wifi': kinds['wifi'] ?? 0,
        'ble': kinds['ble'] ?? 0,
        'placed': MacDb.asInt(s['placed']),
        'open': MacDb.asInt(s['open']),
        'nodes': nodes.length,
        'new_series': newSeries,
        'by_node': [
          for (final r in nodes) {'id': '${r['id']}', 'count': MacDb.asInt(r['n'])},
        ],
        'by_maker': [
          for (final r in makers) {'name': '${r['m']}', 'count': MacDb.asInt(r['n'])},
        ],
        'by_sec': [
          for (final r in secs) {'name': '${r['s']}', 'count': MacDb.asInt(r['n'])},
        ],
        'by_ch': [
          for (final r in chs) {'ch': MacDb.asInt(r['c']), 'count': MacDb.asInt(r['n'])},
        ],
      };
    });
  }

  /// For each of [names] that access points on the wardrives carry as their network name
  /// (SSID): how many carry it, and when one was last heard. Every wardrive (the database), or
  /// what memory holds without one.
  Future<Map<String, (int, double)>> wifiNamed(Set<String> names) async {
    final out = <String, (int, double)>{};
    if (names.isEmpty) return out;
    final db = _db;
    if (db == null) {
      for (final d in devices.values) {
        if (!d.isWifi || !names.contains(d.name)) continue;
        final o = out[d.name];
        out[d.name] = ((o?.$1 ?? 0) + 1, math.max(o?.$2 ?? 0, d.last));
      }
      return out;
    }
    await db.flush();
    final l = names.toList();
    for (var i = 0; i < l.length; i += 500) {
      final part = l.sublist(i, math.min(l.length, i + 500));
      final rows = await db.run(
        (x) => x.rawQuery(
          "SELECT name, COUNT(*) AS n, MAX(last_ts) AS t FROM wd_dev WHERE kind = 'wifi' AND name IN (${List.filled(part.length, '?').join(',')}) GROUP BY name",
          part,
        ),
      );
      for (final r in rows) {
        out['${r['name']}'] = (MacDb.asInt(r['n']), (r['t'] as num?)?.toDouble() ?? 0);
      }
    }
    return out;
  }

  /// How many devices each node heard (a device heard by two counts for both).
  Future<Map<String, int>> nodeCounts() async {
    final out = <String, int>{};
    void add(Iterable<String> by, String node, int n) {
      if (by.isEmpty) {
        if (node.isNotEmpty) out[node] = (out[node] ?? 0) + n;
        return;
      }
      for (final b in by) {
        out[b] = (out[b] ?? 0) + n;
      }
    }

    final db = _db;
    if (db == null) {
      for (final d in devices.values) {
        add(d.by, d.node, 1);
      }
      return out;
    }
    await db.flush();
    final rows = await db.run((x) => x.rawQuery("SELECT ifnull(t.nodes, '') AS b, ifnull(t.node, '') AS nd, COUNT(*) AS n FROM wd_dev t GROUP BY b, nd"));
    for (final r in rows) {
      final b = '${r['b']}';
      add(b.isEmpty ? const [] : b.split(','), '${r['nd']}', MacDb.asInt(r['n']));
    }
    return out;
  }

  /// Every placed device counted on a grid of [cell] degrees (Wi-Fi, the rest): the [top]
  /// fullest squares, their south-west corners in cell units (the ATAK density layer).
  Future<List<(int, int, int, int)>> densityCells(double cell, {int top = 300}) async {
    final db = _db;
    if (db == null) {
      final cells = <(int, int), List<int>>{};
      for (final d in devices.values) {
        if (!d.placed) continue;
        final c = cells.putIfAbsent(((d.lat! / cell).floor(), (d.lon! / cell).floor()), () => [0, 0]);
        c[d.isWifi ? 0 : 1]++;
      }
      final l = cells.entries.toList()..sort((a, b) => (b.value[0] + b.value[1]).compareTo(a.value[0] + a.value[1]));
      return [for (final e in l.take(top)) (e.key.$1, e.key.$2, e.value[0], e.value[1])];
    }
    // floor() in SQL: shifted to positive first, so the truncating cast floors
    final rows = await db.run((x) => x.rawQuery(
      'SELECT CAST(t.lat / ? + 1000000 AS INTEGER) - 1000000 AS cy, CAST(t.lon / ? + 1000000 AS INTEGER) - 1000000 AS cx, '
      "SUM(CASE WHEN t.kind = 'wifi' THEN 1 ELSE 0 END) AS wifi, SUM(CASE WHEN t.kind = 'wifi' THEN 0 ELSE 1 END) AS other "
      'FROM wd_dev t WHERE t.lat IS NOT NULL AND t.lon IS NOT NULL GROUP BY cy, cx ORDER BY wifi + other DESC LIMIT ?',
      [cell, cell, top],
    ));
    return [for (final r in rows) (MacDb.asInt(r['cy']), MacDb.asInt(r['cx']), MacDb.asInt(r['wifi']), MacDb.asInt(r['other']))];
  }

  /// One device's record by kind and MAC (memory first, then the database).
  Future<WdDevice?> lookup(String kind, String mac) async {
    final k = '$kind|${mac.toUpperCase()}';
    final m = devices[k] ?? flagged[k];
    if (m != null || _db == null) return m;
    final r = await _db!.run((x) => x.rawQuery('SELECT * FROM wd_dev WHERE k = ?', [k]));
    return r.isEmpty ? null : WdDevice.fromRow(r.first);
  }

  /// Every record of [mac] (its radios), memory first, then the database.
  Future<List<WdDevice>> byMac(String mac) async {
    final m = mac.toUpperCase();
    final out = <String, WdDevice>{
      for (final d in devices.values)
        if (d.mac == m) d.key: d,
    };
    final db = _db;
    if (db != null) {
      for (final r in await db.run((x) => x.rawQuery('SELECT * FROM wd_dev WHERE mac = ?', [m]))) {
        out.putIfAbsent('${r['k']}', () => WdDevice.fromRow(r));
      }
    }
    return out.values.toList();
  }

  /// How many positioned sightings the phone kept of [d] (every wardrive).
  Future<int> sightingCount(WdDevice d) async {
    final db = _db;
    if (db == null) return obs.where((o) => o.mac == d.mac && o.kind == d.kind).length;
    await db.flush();
    final r = await db.run((x) => x.rawQuery('SELECT COUNT(*) AS n FROM wd_obs WHERE mac = ? AND kind = ?', [d.mac, d.kind]));
    return MacDb.asInt(r.first['n']);
  }

  /// What a map draws for a wardrive (or everything): the newest [limit] placed devices,
  /// and every placed one a watch rule flags however old, newest first.
  Future<List<WdDevice>> mapDevices({String? session, int limit = 3000}) async {
    final db = _db;
    if (db == null) {
      return [
        for (final d in inScope(session: session))
          if (d.placed) d,
      ]..sort((a, b) => b.last.compareTo(a.last));
    }
    final q = WdQuery(run: session, placed: true, limit: limit);
    final out = <String, WdDevice>{for (final d in await query(q)) d.key: d};
    if (session == null) {
      for (final d in flagged.values) {
        if (d.placed && _picked(d)) out.putIfAbsent(d.key, () => devices[d.key] ?? d);
      }
    } else {
      final (from, where, args) = _sqlScope(q);
      final rows = await db.run((x) => x.rawQuery('SELECT t.* FROM $from WHERE $where AND t.flag IS NOT NULL', args));
      for (final r in rows) {
        out.putIfAbsent('${r['k']}', () => _resident(session, r));
      }
    }
    return out.values.toList()..sort((a, b) => b.last.compareTo(a.last));
  }

  /// Devices the watch rules flag, everything heard (the detections' list and maps): the
  /// ones in memory and every flagged one however old.
  Iterable<WdDevice> get withFlagged sync* {
    yield* devices.values;
    for (final e in flagged.entries) {
      if (!devices.containsKey(e.key)) yield e.value;
    }
  }

  /// The watch rules may have changed: every device's flag is worked out again (in the
  /// background) when they are not the ones the database's flags came from.
  void rulesChanged() {
    if (_db != null) unawaited(_rescanFlags());
  }

  /// Writes everything that waits now and frees memory as a write does (tests).
  @visibleForTesting
  Future<void> settle() async {
    await _db?.flush();
    await _db?.flush();
  }

  // ---------------------------------------------------------------- memory's answers

  Iterable<WdDevice> _memScope(WdQuery q) {
    final l = q.run == null ? devices.values : (sessions[q.run]?.devices.values ?? const <WdDevice>[]);
    return q.pick ? l.where(_picked) : l;
  }

  bool Function(WdDevice) _memTest(WdQuery q) {
    final words = _words(q.text);
    return (d) {
      if (q.kinds != null) {
        final k = d.kind == 'wifi' || d.kind == 'ble' ? d.kind : 'other';
        if (!q.kinds!.contains(k)) return false;
      }
      if (q.band.isNotEmpty && (d.band.isEmpty ? Wardrive.bandOf(d.kind, d.ch, null) : d.band) != q.band) return false;
      if (q.sec.isNotEmpty && !(q.sec == 'WPA3' ? (d.sec == 'WPA3' || d.sec == 'WPA2/WPA3') : d.sec == q.sec)) return false;
      if (q.placed && !d.placed) return false;
      if (q.openOnly && !d.open) return false;
      if (q.since != null && d.last < q.since!) return false;
      if (q.newSince != null && (devices[d.key]?.first ?? d.first) < q.newSince!) return false;
      if (q.nodes != null && !q.nodes!.contains(d.node)) return false;
      if (q.macs != null && q.macs!.contains(d.mac) == q.notMacs) return false;
      if (words.isNotEmpty) {
        final s = '${_flat(d.toJson())} ${d.label} ${Wardrive.nodeNameOf?.call(d.node) ?? ''}'.toLowerCase();
        final hay = '$s ${_bare(s)}';
        for (final w in words) {
          if (!hay.contains(w) && !hay.contains(_bare(w))) return false;
        }
      }
      return true;
    };
  }

  static String _flat(Object? v) => switch (v) {
    Map m => m.entries.map((e) => '${e.key} ${_flat(e.value)}').join(' '),
    Iterable l => l.map(_flat).join(' '),
    null => '',
    _ => '$v',
  };

  static String _bare(String s) => s.replaceAll(':', '').replaceAll('-', '');
  static List<String> _words(String q) => [
    for (final w in q.toLowerCase().split(RegExp(r'\s+')))
      if (w.isNotEmpty) w,
  ];

  static int Function(WdDevice, WdDevice) _memOrder(WdSort s) => switch (s) {
    WdSort.recent => (a, b) => b.last.compareTo(a.last),
    WdSort.signal => (a, b) => (b.rssi ?? -999).compareTo(a.rssi ?? -999),
    WdSort.name => (a, b) => a.label.toLowerCase().compareTo(b.label.toLowerCase()),
    WdSort.channel => (a, b) => (a.ch ?? 999).compareTo(b.ch ?? 999),
    WdSort.seen => (a, b) => b.seen.compareTo(a.seen),
  };

  // ---------------------------------------------------------------- the database's answers

  /// FROM, WHERE and its values for [q]: the device table as `t`.
  (String, String, List<Object?>) _sqlScope(WdQuery q) {
    final w = <String>[], a = <Object?>[];
    final from = q.run == null ? 'wd_dev t' : 'wd_run_dev t';
    if (q.run != null) {
      w.add('t.run = ?');
      a.add(q.run);
    }
    if (q.kinds != null) {
      final named = [for (final k in q.kinds!) if (k != 'other') k];
      final parts = <String>[];
      if (named.isNotEmpty) {
        parts.add('t.kind IN (${qmarks(named.length)})');
        a.addAll(named);
      }
      if (q.kinds!.contains('other')) parts.add("t.kind NOT IN ('wifi', 'ble')");
      w.add(parts.isEmpty ? '0' : '(${parts.join(' OR ')})');
    }
    if (q.band.isNotEmpty) {
      w.add('t.band = ?');
      a.add(q.band);
    }
    if (q.sec.isNotEmpty) {
      if (q.sec == 'WPA3') {
        w.add("t.sec IN ('WPA3', 'WPA2/WPA3')");
      } else {
        w.add('t.sec = ?');
        a.add(q.sec);
      }
    }
    if (q.placed) w.add('t.lat IS NOT NULL AND t.lon IS NOT NULL');
    if (q.openOnly) w.add("t.kind = 'wifi' AND t.sec = 'open'");
    if (q.since != null) {
      w.add('t.last_ts >= ?');
      a.add(q.since);
    }
    if (q.newSince != null) {
      w.add(q.run == null ? 't.first_ts >= ?' : '(SELECT g.first_ts FROM wd_dev g WHERE g.k = t.k) >= ?');
      a.add(q.newSince);
    }
    if (q.nodes != null) {
      final n = q.nodes!.toList();
      w.add(n.isEmpty ? '0' : 't.node IN (${qmarks(n.length)})');
      a.addAll(n);
    }
    if (q.macs != null) {
      final m = q.macs!.take(800).toList(); // with the rest of the statement, within 999 values
      if (m.isEmpty) {
        if (!q.notMacs) w.add('0');
      } else {
        w.add('t.mac ${q.notMacs ? 'NOT ' : ''}IN (${qmarks(m.length)})');
        a.addAll(m);
      }
    }
    if (q.pick && pick.isNotEmpty) {
      final p = pick.toList();
      w.add(
        "(${[for (final _ in p) "(',' || ifnull(t.nodes, '') || ',') LIKE ? ESCAPE '\\'"].join(' OR ')} "
        "OR (ifnull(t.nodes, '') = '' AND t.node IN (${qmarks(p.length)})))",
      );
      a
        ..addAll([for (final n in p) likeAny(',$n,')])
        ..addAll(p);
    }
    final words = _words(q.text);
    if (words.isNotEmpty) {
      final h = _sqlHay;
      final hay = "($h || ' ' || replace(replace($h, ':', ''), '-', ''))";
      for (final word in words) {
        final alts = <String>["$hay LIKE ? ESCAPE '\\'"];
        a.add(likeAny(word));
        if (_bare(word) != word && _bare(word).isNotEmpty) {
          alts.add("$hay LIKE ? ESCAPE '\\'");
          a.add(likeAny(_bare(word)));
        }
        final named = Wardrive.macsNamed?.call(word).take(400).toList() ?? const <String>[];
        if (named.isNotEmpty) {
          alts.add('t.mac IN (${qmarks(named.length)})');
          a.addAll(named);
        }
        final nodes = [
          for (final n in _byNode.keys)
            if ((Wardrive.nodeNameOf?.call(n) ?? '').toLowerCase().contains(word)) n,
        ];
        if (nodes.isNotEmpty) {
          alts.add('t.node IN (${qmarks(nodes.length)})');
          a.addAll(nodes);
        }
        w.add('(${alts.join(' OR ')})');
      }
    }
    return (from, w.isEmpty ? '1' : w.join(' AND '), a);
  }

  /// A device's searchable text in SQL (its fields, and the words its label falls back on).
  static const _sqlHay =
      "(t.mac || ' ' || t.kind || ' ' || ifnull(t.band, '') || ' ' || ifnull(t.name, '') || ' ' || ifnull(t.sec, '') || ' ' || ifnull(t.maker, '') "
      "|| ' ' || ifnull(t.node, '') || ' ' || ifnull(t.std, '') || ' ' || ifnull(t.cc, '') || ' ' || ifnull(t.ch, '') || ' ' || ifnull(t.mfr, '') "
      "|| ' ' || ifnull(t.app, '') || ' ' || ifnull(t.svc, '') || ' ' || ifnull(t.vend, '') || ' ' || ifnull(t.nodes, '') || ' ' || ifnull(t.runs, '') "
      "|| (CASE WHEN ifnull(t.name, '') = '' THEN (CASE t.kind WHEN 'wifi' THEN ' hidden wi-fi' WHEN 'ble' THEN ' ble device' WHEN 'zigbee' THEN ' 802.15.4 device' ELSE ' device' END) ELSE '' END) "
      "|| (CASE WHEN (t.bits & 2) != 0 THEN ' hidden' ELSE '' END) || (CASE WHEN (t.bits & 4) != 0 THEN ' wps' ELSE '' END) "
      "|| (CASE WHEN (t.bits & 1) != 0 THEN ' rnd' ELSE '' END))";

  static String _sqlOrder(WdSort s) => switch (s) {
    WdSort.recent => 't.last_ts DESC, t.k',
    WdSort.signal => 'ifnull(t.rssi, -999) DESC, t.k',
    WdSort.channel => 'ifnull(t.ch, 999), t.k',
    WdSort.seen => 'ifnull(t.seen, 0) DESC, t.k',
    WdSort.name =>
      "lower(CASE WHEN ifnull(t.name, '') != '' THEN t.name WHEN t.kind = 'wifi' THEN (CASE WHEN ifnull(t.maker, '') != '' THEN 'Hidden Wi-Fi (' || t.maker || ')' "
          "ELSE 'Hidden Wi-Fi' END) WHEN ifnull(t.maker, '') != '' THEN t.maker WHEN t.kind = 'ble' THEN 'BLE device' WHEN t.kind = 'zigbee' THEN '802.15.4 device' "
          "ELSE upper(t.kind) || ' device' END), t.k",
  };

  /// A row as a device: the one in memory when it is there (the same object the live
  /// screens hold), else read from the row.
  WdDevice _resident(String? run, Map<String, Object?> r) {
    final k = '${r['k']}';
    final m = run == null ? (devices[k] ?? flagged[k]) : sessions[run]?.devices[k];
    if (m != null && !(run == null ? _pend.containsKey(k) : _pendR.containsKey('$run|$k'))) return m;
    final d = WdDevice.fromRow(r);
    if (run != null) d.sessions = {run};
    return d;
  }
}

/// The wardrive's writes, reads at the start, migration and the jobs that change many rows.
extension _WdStore on Wardrive {
  /// Records are kept in the database (or will be, once it is read).
  bool get _keeping => _db != null || (persist && !_dbFailed);

  /// A change to the all-time record [key] (kept to apply again if [g] is made up).
  void _mutG(String key, WdDevice g, void Function(WdDevice d) f) {
    f(g);
    if (!_keeping) return;
    _pend[key]?.add(f);
    _dirtyG.add(key);
  }

  /// A change to [run]'s own record [key].
  void _mutR(WdSession run, String key, WdDevice rd, void Function(WdDevice d) f) {
    f(rd);
    if (!_keeping) return;
    final rk = '${run.id}|$key';
    _pendR[rk]?.add(f);
    _dirtyR.add(rk);
  }

  void _runChanged(WdSession s) {
    if (_keeping) _dirtyRuns.add(s.id);
  }

  void _runGone(String id) {
    if (!_keeping) return;
    _dirtyRuns.remove(id);
    _goneRuns.add(id);
  }

  /// The small state (the running wardrive, the track, the nodes) is written within 30 s; with the next
  /// write ([now]) when it is which wardrive runs: a car's radio loses its power at any moment.
  void _stateChanged({bool now = false}) {
    if (!_keeping) return;
    if (now) {
      _stateDue = true;
      // (STOP, and the key turned)
      MacDb.car ? unawaited(_db?.flush() ?? Future.value()) : _db?.kick();
      return;
    }
    _stateTimer ??= Timer(const Duration(seconds: 30), () {
      _stateTimer = null;
      _stateDue = true;
      _db?.kick();
    });
  }

  void _heard(String mac, double ts) {
    final db = _db;
    if (db != null) {
      db.heard(mac, ts);
    } else {
      noteHeard(mac, ts);
    }
  }

  /// No database after all: memory holds everything, and the JSON files are written.
  void _noDb() {
    _dbFailed = true;
    for (final e in _freshFor.entries) {
      sessions[e.value]?.fresh++;
    }
    _pend.clear();
    _pendR.clear();
    _freshFor.clear();
    _dirtyG.clear();
    _dirtyR.clear();
    _dirtyRuns.clear();
    _goneRuns.clear();
    for (final o in _obsOut) {
      sessions[o.session]?.obs.add(o);
    }
    _obsOut.clear();
    for (final s in sessions.values) {
      s.counted = false;
    }
  }

  // ---------------------------------------------------------------- reading it at the start

  Future<void> _dbLoad(MacDb mdb) async {
    await mdb.run((db) => _migrate(mdb, db));
    final db = mdb.db;
    final st = await mdb.getKv('wd.state');
    var next = 0; // the number of the next wardrive, when the state was last written
    if (st != null) {
      try {
        final j = (jsonDecode(st) as Map).cast<String, dynamic>();
        next = _i(j['next']) ?? 0;
        _nextLocal = math.max(_nextLocal, next);
        _loadTrack(j['track']);
        _histMark = past(_d(j['hist']) ?? 0);
        for (final e in ((j['nodes'] as Map?) ?? const {}).entries) {
          final t = _d(e.value);
          if (t != null) _byNode['${e.key}'] = math.max(_byNode['${e.key}'] ?? 0, past(t));
        }
        currentId ??= j['current'] as String?;
        if (j['paused'] != null) {
          paused = true;
          _pausedAt = _d(j['paused']) ?? 0;
        }
        _heldAt = math.max(_heldAt, _d(j['held']) ?? 0);
        _freeAt = math.max(_freeAt, _d(j['free']) ?? 0);
        _boardSaid = math.max(_boardSaid, _d(j['said']) ?? 0);
      } catch (_) {}
    }
    final rp = await mdb.getKv('wd.replay');
    if (rp != null) {
      try {
        replay.loadJson((jsonDecode(rp) as Map).cast<String, dynamic>());
      } catch (_) {}
    }
    for (final r in await db.rawQuery('SELECT * FROM wd_run')) {
      final s = _runOf(r);
      sessions.putIfAbsent(s.id, () => s);
      if (s.remote && s.id == currentId && !s.ended) _dashSession = s.id;
    }
    // a car's radio without a date goes on from the last time the app knew, and that is after all it has kept
    final newest = await db.rawQuery('SELECT max(last_ts) AS t FROM wd_dev WHERE last_ts <= ?', [_now() + 3600]);
    for (final t in [(newest.first['t'] as num?)?.toDouble() ?? 0, _said, _freeAt, for (final s in sessions.values) if (!s.remote) s.end ?? s.last]) {
      SteadyClock.I.seen(t);
    }
    final cur = currentId == null ? null : sessions[currentId];
    if (cur == null || cur.ended) currentId = null;
    // one left open, begun since the state was last written (the power went): the one that runs; any
    // before it ended when it was last heard from
    final open = [for (final s in sessions.values) if (!s.ended && !s.remote) s]..sort((a, b) => _no(a) - _no(b));
    if (open.isNotEmpty && _no(open.last) < next && cur == null) {
      // (one from long ago, never ended: it does not run)
    } else if (open.isNotEmpty && (currentId == null || (!cur!.remote && cur != open.last))) {
      currentId = open.last.id;
      paused = false;
    }
    for (final s in open) {
      if (s.id == currentId) continue;
      s.end = s.last;
      _runChanged(s);
    }
    if (currentId == null) paused = false;
    for (final r in await db.rawQuery('SELECT kind, n FROM (SELECT substr(k, 4) AS kind, n FROM counter WHERE k LIKE \'wd:%\')')) {
      kindCount['${r['kind']}'] = MacDb.asInt(r['n']);
    }
    // what the live screens show: the devices heard in the last day, the newest first
    final since = _now() - 86400;
    final recent = await db.rawQuery('SELECT * FROM wd_dev WHERE last_ts >= ? ORDER BY last_ts DESC LIMIT ?', [since, Wardrive.keepHot ~/ 2]);
    for (final r in recent.reversed) {
      final d = WdDevice.fromRow(r);
      devices.putIfAbsent(d.key, () => d);
    }
    if (currentId != null) {
      final s = sessions[currentId]!;
      final rows = await db.rawQuery('SELECT * FROM wd_run_dev WHERE run = ? ORDER BY last_ts DESC LIMIT ?', [s.id, Wardrive.keepRunHot]);
      for (final r in rows.reversed) {
        final d = WdDevice.fromRow(r)..sessions = {s.id};
        s.devices.putIfAbsent(d.key, () => s.remote ? (devices[d.key] ?? d) : d);
      }
    }
    await _loadFlagged(mdb);
    for (final d in [...devices.values, ...flagged.values]) {
      if (d.node == 'LOCAL' || d.by.contains('LOCAL')) _localLeft = true;
    }
    unawaited(_rescanFlags());
    unawaited(_fillTracks(mdb));
  }

  /// Every wardrive without a track (one from before tracks were kept, or a dashboard's) gets
  /// one made from its sightings: where the phone was each time it heard something, a point
  /// every 2 s (their middle), then every 5 m or more, as the live trail keeps them.
  Future<void> _fillTracks(MacDb mdb) async {
    try {
      final runs = [
        for (final r in await mdb.db.rawQuery('SELECT id FROM wd_run r WHERE NOT EXISTS (SELECT 1 FROM wd_track t WHERE t.run = r.id)')) '${r['id']}',
      ];
      var any = false;
      for (final id in runs) {
        final rows = await mdb.db.rawQuery(
          'SELECT min(ts) AS ts, avg(lat) AS lat, avg(lon) AS lon FROM wd_obs WHERE run = ? GROUP BY CAST(ts / 2 AS INTEGER) ORDER BY 1',
          [id],
        );
        final pts = <List<Object?>>[];
        double? la, lo;
        for (final r in rows) {
          final t = (r['ts'] as num?)?.toDouble(), a = (r['lat'] as num?)?.toDouble(), o = (r['lon'] as num?)?.toDouble();
          if (t == null || a == null || o == null) continue;
          if (la != null && Geolocator.distanceBetween(la, lo!, a, o) < 5) continue;
          pts.add([id, t, a, o]);
          la = a;
          lo = o;
        }
        if (pts.isEmpty) continue;
        await mdb.run((x) async {
          final b = x.batch();
          insertRows(b, 'wd_track', _trackCols, pts, verb: 'OR IGNORE');
          await b.commit(noResult: true);
        });
        any = true;
      }
      if (any) {
        _mapsAgain();
        miles._measure(); // their miles too
      }
    } catch (e) {
      debugPrint('wardrive: tracks from sightings: $e');
    }
  }

  /// The number of a wardrive of this phone's: "L12" is the twelfth.
  static int _no(WdSession s) => int.tryParse(s.id.substring(1)) ?? 0;

  static WdSession _runOf(Map<String, Object?> r) {
    final s = WdSession('${r['id']}', (r['start_ts'] as num?)?.toDouble() ?? 0,
        last: (r['last_ts'] as num?)?.toDouble(), end: (r['end_ts'] as num?)?.toDouble(), note: '${r['note'] ?? ''}', remote: r['remote'] == 1)
      ..fresh = MacDb.asInt(r['fresh'])
      ..counted = true
      ..nObs = MacDb.asInt(r['obs']);
    s.nodes.addAll(WdDevice._split(r['nodes']));
    for (final p in WdDevice._split(r['kinds'])) {
      final i = p.lastIndexOf(':');
      if (i > 0) s.kinds[p.substring(0, i)] = int.tryParse(p.substring(i + 1)) ?? 0;
    }
    return s;
  }

  static List<Object?> _runRow(WdSession s) => [
    s.id, s.start, s.last, s.end, s.note, s.remote ? 1 : 0, s.fresh, s.nodes.join(','), s.size, //
    [for (final e in s.kinds.entries) '${e.key}:${e.value}'].join(','), s.nObs,
  ];

  Map<String, dynamic> _stateJson() => {
    'next': _nextLocal,
    'current': currentId,
    if (paused) 'paused': _pausedAt,
    if (_heldAt > 0) 'held': _heldAt,
    if (_freeAt > 0) 'free': _freeAt,
    if (_boardSaid > 0) 'said': _boardSaid,
    'track': _trackJson(),
    'nodes': _byNode,
    'hist': _histMark,
  };

  // ---------------------------------------------------------------- the write

  Future<void> _prepare(DatabaseExecutor db) async {
    // the stored all-time records read back now, as they were before this write's lines: what
    // a wardrive's own record, new in it, may take from (below)
    final stored = <String, WdDevice>{};
    // all-time records made up from a line: the stored one, with the same changes applied
    if (_pend.isNotEmpty) {
      for (final part in slices(_pend.keys.toList())) {
        final rows = await db.rawQuery('SELECT * FROM wd_dev WHERE k IN (${qmarks(part.length)})', part);
        final got = {for (final r in rows) '${r['k']}': r};
        for (final k in part) {
          final ops = _pend.remove(k);
          final run = _freshFor.remove(k);
          final g = devices[k];
          if (ops == null || g == null) continue; // forgotten meanwhile (cleared)
          final row = got[k];
          if (row != null) {
            stored[k] = WdDevice.fromRow(row);
            final s = WdDevice.fromRow(row);
            for (final op in ops) {
              op(s);
            }
            g
              ..copyFrom(s)
              ..touched(); // the stored record's place: the maps take it in now
            _readBack = true;
            final f = flagged[k];
            if (f != null && !identical(f, g)) flagged[k] = g;
          } else {
            // never heard before: one more device, and NEW in the wardrive it came in
            kindCount[g.kind] = (kindCount[g.kind] ?? 0) + 1;
            _countsDirty = true;
            final s = run == null ? null : sessions[run];
            if (s != null) {
              s.fresh++;
              _dirtyRuns.add(s.id);
            }
          }
          _dirtyG.add(k);
        }
      }
    }
    // the wardrives' own records made up from a line
    if (_pendR.isNotEmpty) {
      final byRun = <String, List<String>>{};
      for (final rk in _pendR.keys) {
        final i = rk.indexOf('|');
        (byRun[rk.substring(0, i)] ??= []).add(rk.substring(i + 1));
      }
      for (final e in byRun.entries) {
        for (final part in slices(e.value)) {
          final rows = await db.rawQuery('SELECT * FROM wd_run_dev WHERE run = ? AND k IN (${qmarks(part.length)})', [e.key, ...part]);
          final got = {for (final r in rows) '${r['k']}': r};
          final run = sessions[e.key];
          for (final k in part) {
            final rk = '${e.key}|$k';
            final ops = _pendR.remove(rk);
            final rd = run?.devices[k];
            if (ops == null || run == null || rd == null) continue;
            final g = devices[k];
            final row = got[k];
            if (row != null) {
              // a dashboard wardrive's record is the all-time one, read back already
              if (!identical(rd, g) && !run.remote) {
                final s = WdDevice.fromRow(row);
                for (final op in ops) {
                  op(s);
                }
                rd.copyFrom(s..sessions = {run.id});
              }
            } else {
              run.kinds[rd.kind] = (run.kinds[rd.kind] ?? 0) + 1;
              _dirtyRuns.add(run.id);
              // new in this wardrive, copied from an all-time record still being read back: what
              // the stored one knew from before. Never the all-time record as it is now, which
              // may hold what a later wardrive learned (a hidden network's name heard in the next
              // one): this wardrive's record, and its WiGLE rows, then said what it never heard,
              // and the database said other than memory
              final was = stored[k];
              if (was != null && !identical(rd, g)) rd.fillFrom(was);
            }
            _dirtyR.add(rk);
          }
        }
      }
    }
  }

  void _writeTo(Batch b) {
    final rule = Wardrive.ruleOf;
    // all-time records (not one still waiting for its stored one)
    _wG.clear();
    final gRows = <List<Object?>>[];
    for (final k in _dirtyG) {
      if (_pend.containsKey(k)) continue;
      _wG.add(k);
      final g = devices[k] ?? flagged[k];
      if (g == null) continue;
      final f = rule?.call(g);
      gRows.add(g.toRow(f));
      if (f != null) {
        flagged[k] = g;
      } else {
        flagged.remove(k);
      }
    }
    _dirtyG.removeAll(_wG);
    insertRows(b, 'wd_dev', MacDb.wdCols, gRows);
    // every device's MAC is one of the MACs (the Feed's count)
    insertRows(b, 'macs', const ['mac'], [for (final r in gRows) [r[1]]], verb: 'OR IGNORE');
    // the wardrives' own records
    _wR.clear();
    final rRows = <List<Object?>>[];
    for (final rk in _dirtyR) {
      if (_pendR.containsKey(rk)) continue;
      final i = rk.indexOf('|');
      final run = sessions[rk.substring(0, i)];
      final k = rk.substring(i + 1);
      final rd = run?.devices[k];
      if (rd != null && identical(rd, devices[k]) && _pend.containsKey(k)) continue; // shared: its stored one first
      _wR.add(rk);
      if (rd == null) continue;
      rRows.add([run!.id, ...(rd.toRow(rule?.call(rd))..[MacDb.wdCols.indexOf('runs')] = run.id)]);
    }
    _dirtyR.removeAll(_wR);
    insertRows(b, 'wd_run_dev', ['run', ...MacDb.wdCols], rRows);
    // the sightings
    _wO = [..._obsOut];
    _obsOut.clear();
    insertRows(b, 'wd_obs', _obsCols, [for (final o in _wO) [o.ts, o.mac, o.kind, o.rssi, o.lat, o.lon, o.acc, o.session, o.node]], verb: '');
    // the tracks
    _wT = [..._trackOut];
    _trackOut.clear();
    insertRows(b, 'wd_track', _trackCols, [for (final t in _wT) [t.$1, t.$2, t.$3, t.$4]], verb: 'OR IGNORE');
    // the wardrives
    _wRuns = {..._dirtyRuns};
    _dirtyRuns.clear();
    insertRows(b, 'wd_run', _runCols, [
      for (final id in _wRuns)
        if (sessions[id] case final s?) _runRow(s),
    ]);
    _wGone = {..._goneRuns};
    _goneRuns.clear();
    for (final id in _wGone) {
      b.rawDelete('DELETE FROM wd_run WHERE id = ?', [id]);
    }
    if (_countsDirty) {
      for (final e in kindCount.entries) {
        b.rawInsert('INSERT OR REPLACE INTO counter (k, n) VALUES (?, ?)', ['wd:${e.key}', e.value]);
      }
      _countsDirty = false;
    }
    // the catch-up marks go with the lines they speak for
    if (gRows.isNotEmpty || _wO.isNotEmpty || rRows.isNotEmpty) MacDb.putKv(b, 'wd.replay', jsonEncode(replay.toJson()));
    _wState = _stateDue;
    if (_stateDue) {
      MacDb.putKv(b, 'wd.state', jsonEncode(_stateJson()));
      _stateDue = false;
    }
  }

  void _written(bool ok) {
    // stored records read back into memory: the maps are told (they take in what changed)
    if (_readBack) {
      _readBack = false;
      _changed(save: false);
    }
    if (!ok) {
      _dirtyG.addAll(_wG);
      _dirtyR.addAll(_wR);
      _obsOut.insertAll(0, _wO);
      _trackOut.insertAll(0, _wT);
      _dirtyRuns.addAll(_wRuns);
      _goneRuns.addAll(_wGone);
      _countsDirty = true;
      if (_wState) _stateDue = true;
    }
    _wG.clear();
    _wR.clear();
    _wO = const [];
    _wT = const [];
    _wRuns = const {};
    _wGone = const {};
    if (ok) _evict();
  }

  /// Another database in the place of a broken one ([DbPart.again]): the devices memory holds, the wardrives with their
  /// own, and the running one's track are written into it, over what an older copy knew.
  Future<void> _again(DatabaseExecutor db) async {
    final mine = {...devices.keys, ...flagged.keys};
    _dirtyG.addAll(mine);
    for (final s in sessions.values) {
      _dirtyRuns.add(s.id);
      for (final k in s.devices.keys) {
        _dirtyR.add('${s.id}|$k');
      }
    }
    if (_trailRun case final run?) {
      _trackOut.insertAll(0, [for (final (i, f) in trail.indexed) (run, trailTs[i], f.lat, f.lon)]); // (one it has is left as it is)
    }
    // the counts: its own, and the devices that come to it now (one still to be merged with its stored record counts then)
    final n = {for (final r in await db.rawQuery('SELECT kind, COUNT(*) AS n FROM wd_dev GROUP BY kind')) '${r['kind']}': MacDb.asInt(r['n'])};
    for (final part in slices([for (final k in mine) if (!_pend.containsKey(k)) k])) {
      final got = {for (final r in await db.rawQuery('SELECT k FROM wd_dev WHERE k IN (${qmarks(part.length)})', part)) '${r['k']}'};
      for (final k in part) {
        if (got.contains(k)) continue;
        final kind = k.substring(0, k.indexOf('|'));
        n[kind] = (n[kind] ?? 0) + 1;
      }
    }
    kindCount
      ..clear()
      ..addAll(n);
    _countsDirty = _stateDue = true;
  }

  /// Memory down to [Wardrive.keepHot] records (and the running wardrive's to
  /// [Wardrive.keepRunHot], a saved one's to none): the least recently heard ones that are
  /// written go; the database keeps them.
  void _evict() {
    // a rule that flags a great many: memory keeps those heard last
    if (flagged.length > Wardrive.keepFlagged * 5 ~/ 4) {
      final l = flagged.entries.toList()..sort((a, b) => b.value.last.compareTo(a.value.last));
      for (final e in l.skip(Wardrive.keepFlagged)) {
        flagged.remove(e.key);
      }
    }
    var over = devices.length - Wardrive.keepHot;
    if (over > 0) {
      final drop = <String>[];
      for (final k in devices.keys) {
        if (over <= 0) break;
        if (_dirtyG.contains(k) || _pend.containsKey(k)) continue;
        drop.add(k);
        over--;
      }
      for (final k in drop) {
        devices.remove(k);
      }
    }
    for (final s in sessions.values) {
      if (s.devices.isEmpty) continue;
      var over = s.devices.length - (s.id == currentId ? Wardrive.keepRunHot : 0);
      if (over <= 0) continue;
      final drop = <String>[];
      for (final k in s.devices.keys) {
        if (over <= 0) break;
        final rk = '${s.id}|$k';
        if (_dirtyR.contains(rk) || _pendR.containsKey(rk)) continue;
        drop.add(k);
        over--;
      }
      for (final k in drop) {
        s.devices.remove(k);
      }
    }
  }

  // ---------------------------------------------------------------- jobs on many rows

  /// Everything gone (Clear all data): the tables emptied at once (no triggers on them, so
  /// SQLite drops their pages rather than deleting row by row).
  void _dbClearAll() {
    _pend.clear();
    _pendR.clear();
    _freshFor.clear();
    _dirtyG.clear();
    _dirtyR.clear();
    _dirtyRuns.clear();
    _goneRuns.clear();
    _obsOut.clear();
    _trackOut.clear();
    kindCount.clear();
    _histMark = 0;
    _stateChanged();
    final db = _db;
    if (db == null) return;
    unawaited(db.run((x) async {
      final b = x.batch()
        ..execute('DELETE FROM wd_dev')
        ..execute('DELETE FROM wd_run')
        ..execute('DELETE FROM wd_run_dev')
        ..execute('DELETE FROM wd_obs')
        ..execute('DELETE FROM wd_track')
        ..execute("DELETE FROM counter WHERE k LIKE 'wd:%'");
      await b.commit(noResult: true);
      db.forget();
    }).then((_) => _mapsAgain()));
  }

  /// A saved wardrive deleted: its rows, its sightings, and the devices only it heard ([gone]
  /// were in memory and went already). A device in memory is memory's to write; the rest are
  /// changed here, a few hundred at a time.
  void _dbDeleteRun(String id, List<String> gone) {
    _dirtyRuns.remove(id);
    _pendR.removeWhere((k, _) => k.startsWith('$id|'));
    _dirtyR.removeWhere((k) => k.startsWith('$id|'));
    _obsOut.removeWhere((o) => o.session == id);
    _trackOut.removeWhere((t) => t.$1 == id);
    final db = _db;
    if (db == null) return;
    unawaited(db.run((x) async {
      final keys = [for (final r in await x.rawQuery('SELECT k FROM wd_run_dev WHERE run = ?', [id])) '${r['k']}'];
      final b = x.batch();
      for (final part in slices([
        for (final k in keys)
          if (devices[k] == null || _pend.containsKey(k)) k,
      ])) {
        for (final r in await x.rawQuery('SELECT k, kind, runs FROM wd_dev WHERE k IN (${qmarks(part.length)})', part)) {
          final runs = WdDevice._split(r['runs'])..remove(id);
          final k = '${r['k']}';
          if (runs.isEmpty) {
            b.rawDelete('DELETE FROM wd_dev WHERE k = ?', [k]);
            final kind = '${r['kind']}';
            kindCount[kind] = math.max(0, (kindCount[kind] ?? 0) - 1);
          } else {
            b.rawUpdate('UPDATE wd_dev SET runs = ? WHERE k = ?', [runs.join(','), k]);
          }
        }
      }
      for (final k in gone) {
        final kind = k.substring(0, k.indexOf('|'));
        final n = await x.rawDelete('DELETE FROM wd_dev WHERE k = ?', [k]);
        if (n > 0) kindCount[kind] = math.max(0, (kindCount[kind] ?? 0) - 1);
      }
      b
        ..rawDelete('DELETE FROM wd_run_dev WHERE run = ?', [id])
        ..rawDelete('DELETE FROM wd_obs WHERE run = ?', [id])
        ..rawDelete('DELETE FROM wd_track WHERE run = ?', [id])
        ..rawDelete('DELETE FROM wd_run WHERE id = ?', [id]);
      for (final e in kindCount.entries) {
        b.rawInsert('INSERT OR REPLACE INTO counter (k, n) VALUES (?, ?)', ['wd:${e.key}', e.value]);
      }
      await b.commit(noResult: true);
      db.forget();
    }).then((_) => _mapsAgain()));
  }

  /// The board's lines saved under LOCAL (before its id came) moved to its id: the rows not
  /// in memory (memory's were moved and are written with it).
  void _dbAdoptLocal(String id) {
    final db = _db;
    if (db == null) return;
    _stateChanged();
    unawaited(db.run((x) async {
      for (final t in const ['wd_dev', 'wd_run_dev']) {
        final rows = await x.rawQuery(
          "SELECT ${t == 'wd_run_dev' ? 'run, ' : ''}k, node, nodes FROM $t WHERE node = 'LOCAL' OR (',' || ifnull(nodes, '') || ',') LIKE '%,LOCAL,%'",
        );
        final b = x.batch();
        for (final r in rows) {
          final k = '${r['k']}';
          if (t == 'wd_dev' ? (devices[k] != null && !_pend.containsKey(k)) : (sessions['${r['run']}']?.devices[k] != null && !_pendR.containsKey('${r['run']}|$k'))) {
            continue;
          }
          final by = WdDevice._split(r['nodes']).toSet();
          if (by.remove('LOCAL')) by.add(id);
          final node = r['node'] == 'LOCAL' ? id : '${r['node'] ?? ''}';
          if (t == 'wd_dev') {
            b.rawUpdate('UPDATE wd_dev SET node = ?, nodes = ? WHERE k = ?', [node, by.join(','), k]);
          } else {
            b.rawUpdate('UPDATE wd_run_dev SET node = ?, nodes = ? WHERE run = ? AND k = ?', [node, by.join(','), r['run'], k]);
          }
        }
        await b.commit(noResult: true);
      }
      final runs = await x.rawQuery("SELECT id, nodes FROM wd_run WHERE (',' || ifnull(nodes, '') || ',') LIKE '%,LOCAL,%'");
      final b = x.batch();
      for (final r in runs) {
        final n = WdDevice._split(r['nodes']).toSet();
        if (n.remove('LOCAL')) n.add(id);
        b.rawUpdate('UPDATE wd_run SET nodes = ? WHERE id = ?', [n.join(','), r['id']]);
      }
      await b.commit(noResult: true);
    }));
  }

  /// Dashboard records merged: the ones in memory there (written with it), the rest in the
  /// database a few hundred at a time, without bringing them into memory.
  void _coldMerge(List<Map<String, dynamic>> rows) {
    final cold = <String, List<Map<String, dynamic>>>{};
    for (final r in rows) {
      final kind = Wardrive.kindOf('${r['kind'] ?? ''}');
      final mac = '${r['mac'] ?? ''}'.toUpperCase();
      if (kind.isEmpty || mac.isEmpty) continue;
      final k = '$kind|$mac';
      if (devices.containsKey(k) || flagged.containsKey(k)) {
        _mergeRemote(r);
      } else {
        (cold[k] ??= []).add(r);
      }
    }
    final db = _db;
    if (cold.isEmpty || db == null) return;
    unawaited(db.run((x) async {
      final rule = Wardrive.ruleOf;
      for (final part in slices(cold.keys.toList())) {
        final got = {for (final r in await x.rawQuery('SELECT * FROM wd_dev WHERE k IN (${qmarks(part.length)})', part)) '${r['k']}': r};
        final out = <List<Object?>>[];
        for (final k in part) {
          final rs = cold[k]!;
          final g = devices[k];
          if (g != null && !_pend.containsKey(k)) {
            // came into memory meanwhile: merged there
            for (final r in rs) {
              _mergeRemote(r);
            }
            continue;
          }
          final i = k.indexOf('|');
          final row = got[k];
          final d = row != null ? WdDevice.fromRow(row) : WdDevice(k.substring(i + 1), k.substring(0, i));
          for (final r in rs) {
            final first = _d(r['first']) ?? _now(), last = _d(r['last']) ?? first;
            if (row == null && d.first == 0) d.first = first;
            _mergeInto(d, r, first, last);
            final node = '${r['node'] ?? ''}'.toUpperCase();
            _noteNode(node, last);
            db.heard(d.mac, last);
          }
          if (row == null) {
            kindCount[d.kind] = (kindCount[d.kind] ?? 0) + 1;
            _countsDirty = true;
          }
          final f = rule?.call(d);
          if (f != null) flagged[k] = d;
          out.add(d.toRow(f));
        }
        final b = x.batch();
        insertRows(b, 'wd_dev', MacDb.wdCols, out);
        insertRows(b, 'macs', const ['mac'], [for (final r in out) [r[1]]], verb: 'OR IGNORE');
        await b.commit(noResult: true);
      }
      _stateChanged();
      db.kick();
    }).then((_) => _mapsAgain()));
  }

  /// The flagged devices memory holds: the ones the database marks, heard last first, up to
  /// [Wardrive.keepFlagged] (and those in memory a write flagged meanwhile).
  Future<void> _loadFlagged(MacDb db) async {
    final rows = await db.run((x) => x.rawQuery('SELECT * FROM wd_dev WHERE flag IS NOT NULL ORDER BY last_ts DESC LIMIT ?', [Wardrive.keepFlagged]));
    final next = <String, WdDevice>{};
    for (final r in rows) {
      final k = '${r['k']}';
      next[k] = devices[k] ?? WdDevice.fromRow(r);
    }
    final rule = Wardrive.ruleOf;
    for (final e in flagged.entries) {
      if (devices.containsKey(e.key) && rule?.call(e.value) != null) next.putIfAbsent(e.key, () => e.value);
    }
    flagged
      ..clear()
      ..addAll(next);
  }

  /// Every device's flag worked out again when the watch rules are not the ones the
  /// database's flags were worked out with ([force]: they changed). In the background, a
  /// few thousand rows at a time.
  Future<void> _rescanFlags({bool force = false}) async {
    final db = _db, rule = Wardrive.ruleOf, key = Wardrive.rulesKey?.call();
    if (db == null || rule == null || key == null) return;
    if (!force && await db.getKv('wd.rules') == key) return;
    var after = '';
    while (true) {
      // only what a rule looks at
      final rows = await db.run((x) => x.rawQuery('SELECT k, mac, kind, name, maker, mfr, svc, flag FROM wd_dev WHERE k > ? ORDER BY k LIMIT 4000', [after]));
      if (rows.isEmpty) break;
      after = '${rows.last['k']}';
      final changed = <(String?, String)>[];
      for (final r in rows) {
        final k = '${r['k']}';
        final d = devices[k] ??
            (WdDevice('${r['mac']}', '${r['kind']}')
              ..name = '${r['name'] ?? ''}'
              ..maker = '${r['maker'] ?? ''}'
              ..mfr = (r['mfr'] as num?)?.toInt()
              ..svc = WdDevice._split(r['svc']));
        final f = rule(d);
        if (f != r['flag']) changed.add((f, k));
      }
      if (changed.isNotEmpty) {
        await db.run((x) async {
          final b = x.batch();
          for (final (f, k) in changed) {
            b
              ..rawUpdate('UPDATE wd_dev SET flag = ? WHERE k = ?', [f, k])
              ..rawUpdate('UPDATE wd_run_dev SET flag = ? WHERE k = ?', [f, k]);
          }
          await b.commit(noResult: true);
        });
      }
    }
    await _loadFlagged(db);
    await db.run((x) async {
      final b = x.batch();
      MacDb.putKv(b, 'wd.rules', key);
      await b.commit(noResult: true);
    });
    _notify();
  }

  // ---------------------------------------------------------------- reads

  Future<List<WdObs>> _dbSightings(WdDevice d, int limit) async {
    final db = _db!;
    await db.flush();
    final rows = await db.run((x) => x.rawQuery('SELECT * FROM wd_obs WHERE mac = ? AND kind = ? ORDER BY ts DESC LIMIT ?', [d.mac, d.kind, limit]));
    return [
      for (final r in rows)
        WdObs((r['ts'] as num).toDouble(), '${r['mac']}', '${r['kind']}', (r['rssi'] as num?)?.toInt(), (r['lat'] as num).toDouble(), (r['lon'] as num).toDouble(),
            (r['acc'] as num?)?.toDouble(), '${r['run']}', '${r['node'] ?? ''}'),
    ];
  }

  /// The WiGLE CSV of [session] (or everything) from the database into [f], as [wigleCsv]
  /// makes it: one row per positioned sighting ([Wardrive.wigleRow] says which), oldest first,
  /// a few thousand at a time. Only sightings, none made up for a device with none of its own.
  /// A network heard again has a row only when WiGLE's own app would keep one ([WigleThin]).
  /// With [out] (an upload): only those WiGLE has not had (wd_obs.up not set), as they stood
  /// when it began, the rule going on from the last row WiGLE has of each network; each one
  /// written, or kept back, noted in [out].
  Future<void> _dbWigle(File f, String? session, {WigleOut? out}) async {
    final mdb = _db!;
    await mdb.flush();
    final sink = f.openWrite();
    sink.write(Wardrive.wigleHead);
    final p = pick.toList();
    final obsWhere = <String>["o.kind IN ('wifi', 'ble')"], obsArgs = <Object?>[];
    if (session != null) {
      obsWhere.add('o.run = ?');
      obsArgs.add(session);
    }
    final thin = WigleThin();
    if (out != null) {
      // what comes in while it is written waits for the next one
      final top = await mdb.run((x) => x.rawQuery('SELECT ifnull(max(id), 0) AS m FROM wd_obs'));
      obsWhere
        ..add('o.up IS NULL')
        ..add('o.id <= ?');
      obsArgs.add(MacDb.asInt(top.first['m']));
      // where WiGLE's app would go on from: the last row WiGLE has of each network (SQLite
      // takes the other columns from the row max() picks)
      final seeds = await mdb.run(
        (x) => x.rawQuery(
          "SELECT o.kind, o.mac, max(o.ts) AS ts, o.lat, o.lon, o.rssi, CASE WHEN r.k IS NOT NULL THEN r.mfr ELSE g.mfr END AS mfr "
          "FROM wd_obs o LEFT JOIN wd_run_dev r ON r.run = o.run AND r.k = o.kind || '|' || o.mac "
          "LEFT JOIN wd_dev g ON g.k = o.kind || '|' || o.mac WHERE o.up = 1 AND o.kind IN ('wifi', 'ble') GROUP BY o.kind, o.mac",
        ),
      );
      for (final r in seeds) {
        thin.seed('${r['kind']}|${r['mac']}', (r['ts'] as num).toDouble(), (r['lat'] as num).toDouble(), (r['lon'] as num).toDouble(),
            (r['rssi'] as num?)?.toInt() ?? -127, (r['mfr'] as num?)?.toInt());
      }
    }
    await mdb.look((x) async {
      final obs = await x.rawQueryCursor(
        'SELECT o.id AS oid, o.ts, o.mac, o.kind, o.rssi, o.lat, o.lon, o.acc, o.node AS onode, '
        'r.k AS rk, r.name AS rname, r.sec AS rsec, r.ch AS rch, r.node AS rnode, r.nodes AS rnodes, r.band AS rband, r.mfr AS rmfr, r.bits AS rbits, '
        'g.k AS gk, g.name AS gname, g.sec AS gsec, g.ch AS gch, g.node AS gnode, g.nodes AS gnodes, g.band AS gband, g.mfr AS gmfr, g.bits AS gbits '
        'FROM wd_obs o LEFT JOIN wd_run_dev r ON r.run = o.run AND r.k = o.kind || \'|\' || o.mac '
        "LEFT JOIN wd_dev g ON g.k = o.kind || '|' || o.mac WHERE ${obsWhere.join(' AND ')} ORDER BY o.ts, o.id",
        obsArgs,
        bufferSize: 2000,
      );
      try {
        var n = 0;
        while (await obs.moveNext()) {
          final r = obs.current;
          final run = r['rk'] != null;
          if (!run && r['gk'] == null) continue;
          final d = WdDevice('${r['mac']}', '${r['kind']}')
            ..name = '${(run ? r['rname'] : r['gname']) ?? ''}'
            ..sec = '${(run ? r['rsec'] : r['gsec']) ?? ''}'
            ..ch = ((run ? r['rch'] : r['gch']) as num?)?.toInt()
            ..node = '${(run ? r['rnode'] : r['gnode']) ?? ''}'
            ..by = WdDevice._split(run ? r['rnodes'] : r['gnodes']).toSet()
            ..band = '${(run ? r['rband'] : r['gband']) ?? ''}'
            ..mfr = ((run ? r['rmfr'] : r['gmfr']) as num?)?.toInt()
            ..wps = (((run ? r['rbits'] : r['gbits']) as num?)?.toInt() ?? 0) & 4 != 0;
          final onode = '${r['onode'] ?? ''}';
          if (p.isNotEmpty && (onode.isNotEmpty ? !pick.contains(onode) : !_picked(d))) continue;
          final ts = (r['ts'] as num).toDouble(), lat = (r['lat'] as num).toDouble(), lon = (r['lon'] as num).toDouble();
          final rssi = (r['rssi'] as num?)?.toInt();
          final row = Wardrive.wigleRow(d, ts, rssi, lat, lon, (r['acc'] as num?)?.toDouble());
          if (row == null) continue;
          if (!thin.keep('${r['kind']}|${r['mac']}', ts, lat, lon, rssi!, d.mfr)) {
            out?.keptIds.add(MacDb.asInt(r['oid']));
            continue;
          }
          sink.write(row);
          out?.sentIds.add(MacDb.asInt(r['oid']));
          if (++n % 5000 == 0) await sink.flush();
        }
      } finally {
        await obs.close();
      }
    });
    await sink.flush();
    await sink.close();
  }

  /// The sightings [ids] marked [v] (an upload WiGLE took: 1 sent, 2 kept back by the repeat
  /// rule), a few hundred at a time.
  Future<void> _dbWigleUp(List<int> ids, int v) async {
    final mdb = _db;
    if (mdb == null || ids.isEmpty) return;
    await mdb.run((x) async {
      final b = x.batch();
      for (var i = 0; i < ids.length; i += 500) {
        final part = ids.sublist(i, math.min(i + 500, ids.length));
        b.rawUpdate('UPDATE wd_obs SET up = ? WHERE id IN (${qmarks(part.length)})', [v, ...part]);
      }
      await b.commit(noResult: true);
    });
  }

  /// Whether WiGLE has any of the sightings [ids] already (another upload sent them).
  Future<bool> _dbWigleAnyUp(List<int> ids) async {
    final mdb = _db;
    if (mdb == null || ids.isEmpty) return false;
    for (var i = 0; i < ids.length; i += 500) {
      final part = ids.sublist(i, math.min(i + 500, ids.length));
      final r = await mdb.run((x) => x.rawQuery('SELECT 1 FROM wd_obs WHERE up IS NOT NULL AND id IN (${qmarks(part.length)}) LIMIT 1', part));
      if (r.isNotEmpty) return true;
    }
    return false;
  }

  /// The marks belong to one WiGLE account ([name]): for another, WiGLE has none of them.
  Future<void> _dbWigleAccount(String name) async {
    final mdb = _db;
    if (mdb == null || await mdb.getKv('wigle.acct') == name) return;
    await mdb.run((x) async {
      final b = x.batch();
      b.rawUpdate('UPDATE wd_obs SET up = NULL WHERE up IS NOT NULL');
      MacDb.putKv(b, 'wigle.acct', name);
      await b.commit(noResult: true);
    });
  }

  /// How many of [session]'s sightings (or every wardrive's) WiGLE has from this phone.
  Future<int> _dbWigleHas(String? session) async {
    final r = await _db!.run(
      (x) => x.rawQuery(
        "SELECT count(*) AS n FROM wd_obs WHERE up = 1 AND kind IN ('wifi', 'ble')${session == null ? '' : ' AND run = ?'}",
        [?session],
      ),
    );
    return MacDb.asInt(r.first['n']);
  }

  // ---------------------------------------------------------------- the old files, once

  /// The JSON files of earlier versions (wardrive.json and `wardrives/<id>.json`) into the
  /// database, once, in one transaction: if the app stops halfway nothing is half in. The
  /// files then move to backup-premigration/ beside them, kept as they were. A device the
  /// old all-time list had dropped (its cap) but a saved wardrive still had comes back.
  Future<void> _migrate(MacDb mdb, Database db) async {
    if (await mdb.getKv('wd.migrated') != null) return;
    Directory dir;
    try {
      dir = await _dir();
    } catch (_) {
      return; // no files to look at here (a test): nothing to bring in
    }
    final f = File('${dir.path}/wardrive.json');
    final rd = Directory('${dir.path}/wardrives');
    final hasF = await f.exists(), hasR = await rd.exists();
    if (!hasF && !hasR) {
      await db.rawInsert('INSERT OR REPLACE INTO kv (k, v) VALUES (?, ?)', ['wd.migrated', 'nothing ${timeNow().toIso8601String()}']);
      return;
    }
    final files = <File>[
      if (hasR)
        for (final e in await rd.list().toList())
          if (e is File && e.path.endsWith('.json')) e,
    ];
    final stats = await db.transaction((txn) async {
      var devs = 0, runs = 0, obsN = 0, back = 0;
      final done = <String>{};
      Wardrive? main;
      if (hasF) {
        try {
          main = Wardrive(persist: false)..loadJson(jsonDecode(await f.readAsString()) as Map<String, dynamic>);
        } catch (e) {
          debugPrint('wardrive: wardrive.json would not read ($e): kept as it is');
        }
      }
      // the all-time list as it was
      if (main != null) {
        final b = txn.batch();
        insertRows(b, 'wd_dev', MacDb.wdCols, [for (final d in main.devices.values) d.toRow()]);
        await b.commit(noResult: true);
        devs += main.devices.length;
      }
      // each saved wardrive with its records and sightings, one file at a time; then the
      // one that was running
      Future<void> putRun(WdSession s) async {
        if (done.contains(s.id)) return;
        done.add(s.id);
        s.kinds.clear();
        for (final d in s.devices.values) {
          s.kinds[d.kind] = (s.kinds[d.kind] ?? 0) + 1;
        }
        s.nObs = s.obs.length;
        s.counted = true;
        final b = txn.batch();
        insertRows(b, 'wd_run', _runCols, [_runRow(s)]);
        insertRows(b, 'wd_run_dev', ['run', ...MacDb.wdCols], [
          for (final d in s.devices.values) [s.id, ...(d.toRow()..[MacDb.wdCols.indexOf('runs')] = s.id)],
        ]);
        insertRows(b, 'wd_obs', _obsCols, [for (final o in s.obs) [o.ts, o.mac, o.kind, o.rssi, o.lat, o.lon, o.acc, s.id, o.node]], verb: '');
        await b.commit(noResult: true);
        runs++;
        obsN += s.obs.length;
        // its devices into the all-time list: what that list lacks (dropped by its cap)
        // comes back; what it has learns this wardrive
        for (final part in slices(s.devices.keys.toList())) {
          final got = {for (final r in await txn.rawQuery('SELECT * FROM wd_dev WHERE k IN (${qmarks(part.length)})', part)) '${r['k']}': r};
          final out = <List<Object?>>[];
          for (final k in part) {
            final rd = s.devices[k]!;
            final row = got[k];
            if (row == null) {
              out.add((WdDevice.fromJson(rd.toJson())..sessions = {s.id}).toRow());
              devs++;
              back++;
              continue;
            }
            final g = WdDevice.fromRow(row);
            final had = g.sessions.contains(s.id);
            g.sessions.add(s.id);
            g.by.addAll(rd.by);
            g.fillFrom(rd);
            g.first = math.min(g.first, rd.first);
            g.last = math.max(g.last, rd.last);
            // its count holds this wardrive's sightings when it lists it; else they add
            g.seen = had ? math.max(g.seen, rd.seen) : g.seen + rd.seen;
            if (rd.placed && (g.lat == null || (rd.rssi != null && (g.rssi == null || rd.rssi! > g.rssi!)))) {
              g.lat = rd.lat;
              g.lon = rd.lon;
              g.acc = rd.acc;
            }
            if (rd.rssi != null && (g.rssi == null || rd.rssi! > g.rssi!)) g.rssi = rd.rssi;
            out.add(g.toRow());
          }
          final b2 = txn.batch();
          insertRows(b2, 'wd_dev', MacDb.wdCols, out);
          await b2.commit(noResult: true);
        }
      }

      for (final e in files) {
        try {
          final s = WdSession.fromJson(jsonDecode(await e.readAsString()) as Map<String, dynamic>);
          if (s.ended) await putRun(s);
        } catch (_) {} // a torn file: it stays in the backup as it was
      }
      if (main != null) {
        for (final s in main.sessions.values) {
          await putRun(s);
        }
      }
      // the counts, the MACs, the small state
      final b = txn.batch();
      for (final r in await txn.rawQuery('SELECT kind, COUNT(*) AS n FROM wd_dev GROUP BY kind')) {
        b.rawInsert('INSERT OR REPLACE INTO counter (k, n) VALUES (?, ?)', ['wd:${r['kind']}', r['n']]);
      }
      b.execute('INSERT OR IGNORE INTO macs (mac) SELECT DISTINCT mac FROM wd_dev');
      if (main != null) {
        final nodes = <String, double>{};
        for (final d in main.devices.values) {
          for (final n in d.by) {
            if (d.last > (nodes[n] ?? -1)) nodes[n] = d.last;
          }
        }
        MacDb.putKv(b, 'wd.state', jsonEncode({'next': main._nextLocal, 'current': main.current?.id, 'track': main._trackJson(), 'nodes': nodes}));
        MacDb.putKv(b, 'wd.replay', jsonEncode(main.replay.toJson()));
      } else {
        var next = 1;
        for (final id in done) {
          if (id.startsWith('L')) next = math.max(next, (int.tryParse(id.substring(1)) ?? 0) + 1);
        }
        MacDb.putKv(b, 'wd.state', jsonEncode({'next': next}));
      }
      MacDb.putKv(b, 'wd.migrated', '${timeNow().toIso8601String()} devices=$devs runs=$runs obs=$obsN recovered=$back');
      await b.commit(noResult: true);
      return (devs, runs, obsN, back);
    });
    debugPrint('wardrive: moved into the database: ${stats.$1} devices (${stats.$4} the old cap had dropped), ${stats.$2} wardrives, ${stats.$3} sightings');
    // the files kept as they were, out of the way
    try {
      var bak = Directory('${dir.path}/backup-premigration');
      if (await bak.exists()) bak = Directory('${bak.path}-${DateTime.now().millisecondsSinceEpoch}');
      await bak.create(recursive: true);
      if (hasF) await f.rename('${bak.path}/wardrive.json');
      if (hasR) await rd.rename('${bak.path}/wardrives');
    } catch (e) {
      debugPrint('wardrive: the old files stay where they are ($e)');
    }
  }
}
