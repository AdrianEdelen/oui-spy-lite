part of 'wardrive.dart';

// A wardrive out of the phone, every way: the WiGLE CSV (wardrive.dart), a CSV log of every
// positioned sighting, a JSON record (the wardrive, every device, the tracks, every
// sighting), and KML / KMZ for Google Earth and ATAK (each device at its loudest place,
// colored by its kind and security, and the wardrive's track as a line). The same for
// everything at once (every wardrive), and for one device (its every sighting). Big ones are
// read from the database a few thousand rows at a time and written as they come.
//
// When a wardrive is saved its WiGLE CSV and KMZ are also written where a file manager
// reaches them ([PublicFiles]: on Android Download/OUI-SPY Recon/Wardrives), in case.

/// What a wardrive export is written as.
enum WdOut { wigle, log, json, kml, kmz }

String wdOutName(WdOut f) => switch (f) {
  WdOut.wigle => "WiGLE CSV (for wigle.net: the rows WiGLE's app keeps)",
  WdOut.log => 'CSV log (every sighting)',
  WdOut.json => 'JSON record (devices, tracks, sightings)',
  WdOut.kml => 'KML (Google Earth, ATAK)',
  WdOut.kmz => 'KMZ (KML zipped: Google Earth, ATAK)',
};

String wdOutExt(WdOut f) => switch (f) {
  WdOut.wigle || WdOut.log => 'csv',
  WdOut.json => 'json',
  WdOut.kml => 'kml',
  WdOut.kmz => 'kmz',
};

/// One point of a track.
typedef WdTrackPt = ({double ts, double lat, double lon});

/// The sightings log's columns.
const wdLogCols = ['time_utc', 'ts', 'wardrive', 'node', 'kind', 'mac', 'name', 'sec', 'ch', 'band', 'rssi', 'lat', 'lon', 'acc', 'maker'];

/// Each kind's and security's KML style: the app's map colors (wardrive_view.dart's
/// wdColor and secColor).
const _wdStyles = <String, int>{
  'open': 0xFF3DFF9A,
  'wep': 0xFFFF4D5E,
  'wpa': 0xFFFFB547,
  'wpa2': 0xFF38D5FF,
  'wpa3': 0xFFA78BFA,
  'unknown': 0xFFFF8AD0,
  'ble': 0xFF2F7DFF,
  'zigbee': 0xFFA6F04A,
  'other': 0xFFFF9447,
};
const _trackColor = 0xFF4DA3FF;

/// A device's KML style id (as [_wdStyles]) and the folder it goes in.
(String, String) _wdStyle(WdDevice d) {
  if (d.kind == 'ble') return ('ble', 'Bluetooth LE');
  if (d.kind == 'zigbee') return ('zigbee', '802.15.4');
  if (!d.isWifi) return ('other', 'Other');
  final u = d.sec.toUpperCase();
  if (u == 'OPEN') return ('open', 'Wi-Fi: open');
  if (u.contains('WPA3') || u.contains('SAE') || u.contains('OWE')) return ('wpa3', 'Wi-Fi: WPA3');
  if (u.contains('WPA2')) return ('wpa2', 'Wi-Fi: WPA2');
  if (u.contains('WPA')) return ('wpa', 'Wi-Fi: WPA');
  if (u.contains('WEP')) return ('wep', 'Wi-Fi: WEP');
  return ('unknown', 'Wi-Fi: security not known');
}

/// Whether wardrives are backed up where a file manager reaches them when they are saved
/// (off in tests).
bool wdBackups = true;

extension WardriveExports on Wardrive {
  /// [run]'s tracks, or every wardrive's (null): by wardrive, then by node, the pieces of
  /// where it went, each oldest first, a point every 10 m or so, a new piece after a jump of
  /// 300 m (a stretch with no fix). This phone's from the track it kept (wd_track); the other
  /// nodes', and a wardrive's from before tracks were kept, from the positioned sightings
  /// (each placed where its wardriver was when it was heard). The one place an export reads
  /// a track.
  Future<Map<String, Map<String, List<List<WdTrackPt>>>>> trackOf(String? run) async {
    final out = <String, Map<String, List<List<WdTrackPt>>>>{};
    final last = <String, WdTrackPt>{};
    void add(String r, String node, double ts, double lat, double lon) {
      final n = node.isEmpty ? selfNode : node;
      final pieces = out.putIfAbsent(r, () => {}).putIfAbsent(n, () => []);
      final k = '$r|$n';
      final p = last[k];
      final d = p == null ? double.infinity : Geolocator.distanceBetween(p.lat, p.lon, lat, lon);
      if (p != null && d < 10) return;
      final pt = (ts: ts, lat: lat, lon: lon);
      if (p == null || d > 300) {
        pieces.add([pt]);
      } else {
        pieces.last.add(pt);
      }
      last[k] = pt;
    }

    final db = _db;
    if (db == null) {
      for (final s in run == null ? sessions.values : [?sessions[run]]) {
        for (final o in [...s.obs]..sort((a, b) => a.ts.compareTo(b.ts))) {
          add(s.id, o.node, o.ts, o.lat, o.lon);
        }
      }
      return out;
    }
    await db.flush();
    // this phone's own track as it was kept (wd_track: a point every 5 m, where nothing was
    // heard too); a wardrive from before that has none, and the other nodes, from the
    // sightings
    final kept = <String>{};
    final me = {selfNode, 'LOCAL', ''};
    await db.look((x) async {
      final c = await x.rawQueryCursor('SELECT run, ts, lat, lon FROM wd_track${run == null ? '' : ' WHERE run = ?'} ORDER BY run, ts', [?run], bufferSize: 4000);
      try {
        while (await c.moveNext()) {
          final r = c.current;
          kept.add('${r['run']}');
          add('${r['run']}', selfNode, (r['ts'] as num).toDouble(), (r['lat'] as num).toDouble(), (r['lon'] as num).toDouble());
        }
      } finally {
        await c.close();
      }
    });
    await db.look((x) async {
      final c = await x.rawQueryCursor(
        'SELECT run, ifnull(node, \'\') AS node, ts, lat, lon FROM wd_obs${run == null ? '' : ' WHERE run = ?'} ORDER BY run, ts',
        [?run],
        bufferSize: 4000,
      );
      try {
        while (await c.moveNext()) {
          final r = c.current;
          final id = '${r['run']}', node = '${r['node']}';
          if (kept.contains(id) && me.contains(node)) continue;
          add(id, node, (r['ts'] as num).toDouble(), (r['lat'] as num).toDouble(), (r['lon'] as num).toDouble());
        }
      } finally {
        await c.close();
      }
    });
    return out;
  }

  /// Writes [f] for one wardrive ([session]) or everything, and returns the file's path.
  Future<String> exportWardrive(WdOut f, {String? session}) async {
    if (f == WdOut.wigle) return exportWigle(session: session);
    final s = session == null ? null : sessions[session];
    final dir = Directory('${(await getTemporaryDirectory()).path}/exports');
    await dir.create(recursive: true);
    final file = File('${dir.path}/${wdExportName(s)}.${wdOutExt(f)}');
    switch (f) {
      case WdOut.log:
        await _writeLog(file, session: session);
      case WdOut.json:
        await _writeJson(file, s, session: session);
      case WdOut.kml:
        await file.writeAsString(await wardriveKml(session: session));
      case WdOut.kmz:
        await file.writeAsBytes(kmz(await wardriveKml(session: session)), flush: true);
      case WdOut.wigle:
        break;
    }
    return file.path;
  }

  /// The file name of a wardrive's exports (everything: "every wardrive" and the date).
  String wdExportName(WdSession? s) {
    final t = DateTime.fromMillisecondsSinceEpoch(((s?.start ?? _now()) * 1000).round());
    String p(int v) => v.toString().padLeft(2, '0');
    final when = '${t.year}${p(t.month)}${p(t.day)}_${p(t.hour)}${p(t.minute)}${p(t.second)}';
    final note = (s?.note ?? '').replaceAll(RegExp(r'[^A-Za-z0-9._-]+'), '_');
    return s == null ? 'OUI-SPY_wardrives_$when' : 'OUI-SPY_wardrive_$when${note.isEmpty ? '' : '_$note'}';
  }

  /// Every positioned sighting of [session] (or every wardrive), oldest first, a CSV row
  /// each with what the device is ([wdLogCols]).
  Future<void> _writeLog(File f, {String? session}) async {
    final sink = f.openWrite();
    sink.write('${wdLogCols.join(',')}\n');
    String row(double ts, String run, String node, WdDevice d, int? rssi, double lat, double lon, double? acc) => [
      Wardrive._utc(ts),
      ts.toStringAsFixed(3),
      run,
      node,
      d.kind,
      d.mac,
      d.name,
      d.sec,
      d.ch,
      d.band,
      rssi,
      lat.toStringAsFixed(7),
      lon.toStringAsFixed(7),
      acc?.toStringAsFixed(1),
      d.maker,
    ].map((v) => Wardrive.wigleField('${v ?? ''}')).join(',');
    final db = _db;
    try {
      if (db == null) {
        final all = <(double, String)>[];
        for (final s in session == null ? sessions.values : [?sessions[session]]) {
          for (final o in s.obs) {
            final key = '${o.kind}|${o.mac}';
            final d = s.devices[key] ?? devices[key] ?? WdDevice(o.mac, o.kind);
            if (pick.isNotEmpty && (o.node.isNotEmpty ? !pick.contains(o.node) : !_picked(d))) continue;
            all.add((o.ts, row(o.ts, s.id, o.node, d, o.rssi, o.lat, o.lon, o.acc)));
          }
        }
        all.sort((a, b) => a.$1.compareTo(b.$1));
        for (final r in all) {
          sink.write('${r.$2}\n');
        }
        return;
      }
      await db.flush();
      final p = pick.toList();
      await db.look((x) async {
        final c = await x.rawQueryCursor(
          'SELECT o.ts, o.run, ifnull(o.node, \'\') AS onode, o.mac, o.kind, o.rssi, o.lat, o.lon, o.acc, '
          'ifnull(r.name, g.name) AS name, ifnull(r.sec, g.sec) AS sec, ifnull(r.ch, g.ch) AS ch, ifnull(r.band, g.band) AS band, '
          'ifnull(r.maker, g.maker) AS maker, ifnull(r.node, g.node) AS dnode, ifnull(r.nodes, g.nodes) AS dnodes '
          "FROM wd_obs o LEFT JOIN wd_run_dev r ON r.run = o.run AND r.k = o.kind || '|' || o.mac "
          "LEFT JOIN wd_dev g ON g.k = o.kind || '|' || o.mac${session == null ? '' : ' WHERE o.run = ?'} ORDER BY o.ts",
          [?session],
          bufferSize: 4000,
        );
        try {
          var n = 0;
          while (await c.moveNext()) {
            final r = c.current;
            final d = WdDevice('${r['mac']}', '${r['kind']}')
              ..name = '${r['name'] ?? ''}'
              ..sec = '${r['sec'] ?? ''}'
              ..ch = (r['ch'] as num?)?.toInt()
              ..band = '${r['band'] ?? ''}'
              ..maker = '${r['maker'] ?? ''}'
              ..node = '${r['dnode'] ?? ''}'
              ..by = WdDevice._split(r['dnodes']).toSet();
            final onode = '${r['onode']}';
            if (p.isNotEmpty && (onode.isNotEmpty ? !pick.contains(onode) : !_picked(d))) continue;
            final ts = (r['ts'] as num).toDouble();
            sink.write('${row(ts, '${r['run']}', onode, d, (r['rssi'] as num?)?.toInt(), (r['lat'] as num).toDouble(), (r['lon'] as num).toDouble(), (r['acc'] as num?)?.toDouble())}\n');
            if (++n % 5000 == 0) await sink.flush();
          }
        } finally {
          await c.close();
        }
      });
    } finally {
      await sink.flush();
      await sink.close();
    }
  }

  /// Every device of [session] (or every one), placed or not, a page at a time.
  Future<void> _eachDevice(String? session, Future<void> Function(WdDevice d) each, {bool placed = false}) async {
    final db = _db;
    if (db == null) {
      // the database's order: by kind, then by key
      final l = [
        for (final d in inScope(session: session))
          if (!placed || d.placed) d,
      ]..sort((a, b) => a.kind != b.kind ? a.kind.compareTo(b.kind) : a.key.compareTo(b.key));
      for (final d in l) {
        await each(d);
      }
      return;
    }
    await db.flush();
    final (from, where, args) = _sqlScope(WdQuery(run: session, placed: placed));
    await db.look((x) async {
      final c = await x.rawQueryCursor('SELECT t.* FROM $from WHERE $where ORDER BY t.kind, t.k', args, bufferSize: 2000);
      try {
        while (await c.moveNext()) {
          final d = WdDevice.fromRow(c.current);
          if (session != null) d.sessions = {session};
          await each(d);
        }
      } finally {
        await c.close();
      }
    });
  }

  /// The JSON record: the wardrive (or every wardrive), every device, the tracks and every
  /// sighting, written as they are read.
  Future<void> _writeJson(File f, WdSession? s, {String? session}) async {
    final sink = f.openWrite();
    try {
      sink.write('{\n "format": "oui-spy-wardrive",\n "version": 1,\n "exported": ${jsonEncode(kmlTime(_now()))},\n');
      Map<String, dynamic> run(WdSession r) => {
        'id': r.id,
        'label': r.label,
        if (r.note.isNotEmpty) 'note': r.note,
        'start': kmlTime(r.start),
        'end': r.end == null ? null : kmlTime(r.end!),
        'running': !r.ended,
        'remote': r.remote,
        'nodes': r.nodes.toList(),
        'devices': r.size,
        'sightings': r.sightings,
        'new': r.fresh,
        // how far it drove, its track's length (wd_miles.dart), to the hundredth of a mile
        if (r.metres != null) 'miles': (r.metres! / wdMetresPerMile * 100).round() / 100,
      };
      sink.write(' "wardrives": ${jsonEncode([for (final r in s == null ? sessionList : [s]) run(r)])},\n "devices": [');
      var n = 0;
      await _eachDevice(session, (d) async {
        if (!_picked(d)) return;
        sink.write('${n++ > 0 ? ',' : ''}\n  ${jsonEncode({'key': d.key, 'label': d.label, ...d.toJson()})}');
        if (n % 2000 == 0) await sink.flush();
      });
      sink.write('\n ],\n "tracks": {');
      final tr = await trackOf(session);
      var i = 0;
      for (final e in tr.entries) {
        sink.write('${i++ > 0 ? ',' : ''}\n  ${jsonEncode(e.key)}: {');
        var j = 0;
        for (final nd in e.value.entries) {
          final pieces = [
            for (final p in nd.value) [for (final q in p) [q.ts, q.lat, q.lon]],
          ];
          sink.write('${j++ > 0 ? ',' : ''}\n   ${jsonEncode(nd.key)}: ${jsonEncode(pieces)}');
        }
        sink.write('\n  }');
      }
      sink.write('\n },\n "sightings_columns": ["ts", "wardrive", "node", "kind", "mac", "rssi", "lat", "lon", "acc"],\n "sightings": [');
      var k = 0;
      final db = _db;
      if (db == null) {
        final all = [
          for (final r in s == null ? sessions.values : [s]) ...r.obs,
        ]..sort((a, b) => a.ts.compareTo(b.ts));
        for (final o in all) {
          sink.write('${k++ > 0 ? ',' : ''}\n  ${jsonEncode([o.ts, o.session, o.node, o.kind, o.mac, o.rssi, o.lat, o.lon, o.acc])}');
        }
      } else {
        await db.look((x) async {
          final c = await x.rawQueryCursor(
            'SELECT ts, run, ifnull(node, \'\') AS node, kind, mac, rssi, lat, lon, acc FROM wd_obs${session == null ? '' : ' WHERE run = ?'} ORDER BY ts',
            [?session],
            bufferSize: 4000,
          );
          try {
            while (await c.moveNext()) {
              final r = c.current;
              sink.write('${k++ > 0 ? ',' : ''}\n  ${jsonEncode([r['ts'], r['run'], r['node'], r['kind'], r['mac'], r['rssi'], r['lat'], r['lon'], r['acc']])}');
              if (k % 5000 == 0) await sink.flush();
            }
          } finally {
            await c.close();
          }
        });
      }
      sink.write('\n ]\n}\n');
    } finally {
      await sink.flush();
      await sink.close();
    }
  }

  /// The wardrive (or every wardrive) as KML: each placed device at its loudest place,
  /// colored and foldered by its kind and security, its record in the description; the
  /// tracks as lines, a folder a wardrive.
  Future<String> wardriveKml({String? session}) async {
    final s = session == null ? null : sessions[session];
    final title = s == null ? 'OUI-SPY: every wardrive' : 'OUI-SPY wardrive: ${s.label}';
    final b = StringBuffer(kmlHead(title, description: s == null ? '' : '${kmlTime(s.start)} to ${kmlTime(s.end ?? s.last)}'));
    for (final e in _wdStyles.entries) {
      b.write(kmlDotStyle(e.key, e.value));
    }
    b.write(kmlLineStyle('track', _trackColor, width: 4));
    // the tracks
    final tr = await trackOf(session);
    if (tr.isNotEmpty) {
      b.write('<Folder><name>Tracks</name>\n');
      for (final e in tr.entries) {
        final r = sessions[e.key];
        final many = tr.length > 1;
        if (many) b.write('<Folder><name>${kmlEsc(r?.label ?? e.key)}</name>\n');
        for (final nd in e.value.entries) {
          final lines = [for (final p in nd.value) if (p.length > 1) p];
          if (lines.isEmpty) continue;
          final name = Wardrive.nodeNameOf?.call(nd.key) ?? '';
          b.write('<Placemark><name>${kmlEsc(name.isNotEmpty ? name : nd.key)}</name><styleUrl>#track</styleUrl><MultiGeometry>\n');
          for (final p in lines) {
            b.write('<LineString><tessellate>1</tessellate><coordinates>');
            for (final q in p) {
              b.write('${kmlCoord(q.lat, q.lon)} ');
            }
            b.write('</coordinates></LineString>\n');
          }
          b.write('</MultiGeometry></Placemark>\n');
        }
        if (many) b.write('</Folder>\n');
      }
      b.write('</Folder>\n');
    }
    // the devices, a folder a kind and security
    final folders = <String, StringBuffer>{};
    await _eachDevice(session, (d) async {
      if (!_picked(d)) return;
      final (style, folder) = _wdStyle(d);
      (folders[folder] ??= StringBuffer()).write(wdPlacemark(d, style));
    }, placed: true);
    for (final e in (folders.entries.toList()..sort((a, c) => a.key.compareTo(c.key)))) {
      b.write('<Folder><name>${kmlEsc(e.key)}</name>\n${e.value}</Folder>\n');
    }
    b.write(kmlFoot);
    return b.toString();
  }

  /// One device as a KML placemark at its loudest place, its record in the description.
  String wdPlacemark(WdDevice d, String style, {double? lat, double? lon, String? name, List<(String, Object?)> extra = const []}) {
    final mhz = d.isWifi ? Wardrive.wifiMhz(d.ch, d.band) : null;
    final desc = kmlTable([
      ('MAC', d.mac),
      ('Kind', d.isWifi ? 'Wi-Fi' : (d.kind == 'ble' ? 'Bluetooth LE' : d.kind)),
      if (d.isWifi) ('SSID', d.name.isEmpty ? '(hidden)' : d.name) else ('Name', d.name),
      if (d.isWifi) ('Security', d.sec.isEmpty ? 'not known' : d.sec),
      ('Channel', d.ch == null ? '' : '${d.ch}${mhz == null ? '' : ' ($mhz MHz)'}'),
      ('Band', d.band),
      ('Loudest', d.rssi == null ? '' : '${d.rssi} dBm'),
      ('Maker', d.maker),
      if (d.mfr != null) ('Company ID', '${d.mfr}'),
      ('First heard', d.first > 0 ? kmlTime(d.first) : ''),
      ('Last heard', d.last > 0 ? kmlTime(d.last) : ''),
      ('Times heard', d.seen > 0 ? '${d.seen}' : ''),
      ('Heard by', (d.by.isNotEmpty ? d.by : {d.node}).where((n) => n.isNotEmpty).join(', ')),
      ('Accuracy', d.acc == null ? '' : '${d.acc!.toStringAsFixed(0)} m'),
      if (d.wps) ('WPS', 'yes'),
      if (d.rnd) ('Address', 'random'),
      ...extra,
    ]);
    return '<Placemark><name>${kmlEsc(name ?? d.label)}</name><styleUrl>#$style</styleUrl><description>$desc</description>'
        '<Point><coordinates>${kmlCoord(lat ?? d.lat!, lon ?? d.lon!)}</coordinates></Point></Placemark>\n';
  }

  /// One device's every positioned sighting (every wardrive's), oldest first.
  Future<List<WdObs>> sightingsOf(WdDevice d) async {
    final db = _db;
    if (db == null) {
      return [
        for (final s in sessions.values)
          for (final o in s.obs)
            if (o.mac == d.mac && o.kind == d.kind) o,
      ]..sort((a, b) => a.ts.compareTo(b.ts));
    }
    await db.flush();
    final rows = await db.run((x) => x.rawQuery('SELECT * FROM wd_obs WHERE mac = ? AND kind = ? ORDER BY ts', [d.mac, d.kind]));
    return [
      for (final r in rows)
        WdObs((r['ts'] as num).toDouble(), '${r['mac']}', '${r['kind']}', (r['rssi'] as num?)?.toInt(), (r['lat'] as num).toDouble(), (r['lon'] as num).toDouble(), (r['acc'] as num?)?.toDouble(), '${r['run']}', '${r['node'] ?? ''}'),
    ];
  }

  /// One device out of the phone as [f]: its every sighting (a CSV log row, a JSON record
  /// with the device, a KML placemark each, with its loudest place), or its WiGLE rows.
  Future<String> exportDevice(WdDevice d, WdOut f) async {
    final obs = await sightingsOf(d);
    final dir = Directory('${(await getTemporaryDirectory()).path}/exports');
    await dir.create(recursive: true);
    final base = 'OUI-SPY_${d.kind}_${d.mac.replaceAll(':', '')}';
    final file = File('${dir.path}/$base.${wdOutExt(f)}');
    switch (f) {
      case WdOut.wigle:
        // the rows WiGLE's own app would keep of it, oldest first (Wardrive.wigleCsv)
        final b = StringBuffer(Wardrive.wigleHead);
        final thin = WigleThin();
        for (final o in [...obs]..sort((a, c) => a.ts.compareTo(c.ts))) {
          final r = Wardrive.wigleRow(d, o.ts, o.rssi, o.lat, o.lon, o.acc);
          if (r != null && thin.keep(d.key, o.ts, o.lat, o.lon, o.rssi!, d.mfr)) b.write(r);
        }
        await file.writeAsString(b.toString());
      case WdOut.log:
        final b = StringBuffer('${wdLogCols.join(',')}\n');
        for (final o in obs) {
          b.write('${[Wardrive._utc(o.ts), o.ts.toStringAsFixed(3), o.session, o.node, d.kind, d.mac, d.name, d.sec, d.ch, d.band, o.rssi, o.lat.toStringAsFixed(7), o.lon.toStringAsFixed(7), o.acc?.toStringAsFixed(1), d.maker].map((v) => Wardrive.wigleField('${v ?? ''}')).join(',')}\n');
        }
        await file.writeAsString(b.toString());
      case WdOut.json:
        await file.writeAsString(const JsonEncoder.withIndent(' ').convert({
          'format': 'oui-spy-wardrive-device',
          'version': 1,
          'exported': kmlTime(_now()),
          'device': {'key': d.key, 'label': d.label, ...d.toJson()},
          'sightings_columns': ['ts', 'wardrive', 'node', 'rssi', 'lat', 'lon', 'acc'],
          'sightings': [for (final o in obs) [o.ts, o.session, o.node, o.rssi, o.lat, o.lon, o.acc]],
        }));
      case WdOut.kml || WdOut.kmz:
        final kml = deviceKml(d, obs);
        if (f == WdOut.kml) {
          await file.writeAsString(kml);
        } else {
          await file.writeAsBytes(kmz(kml), flush: true);
        }
    }
    return file.path;
  }

  /// One device's KML: its loudest place, and a placemark for each sighting (when, how
  /// loud, by which node), on its time.
  String deviceKml(WdDevice d, List<WdObs> obs) {
    final (style, _) = _wdStyle(d);
    final b = StringBuffer(kmlHead('OUI-SPY: ${d.label}', description: d.mac))
      ..write(kmlDotStyle(style, _wdStyles[style]!, scale: 1.0))
      ..write(kmlDotStyle('seen', _wdStyles[style]!, scale: 0.5));
    if (d.placed) b.write(wdPlacemark(d, style, name: '${d.label} (loudest)'));
    if (obs.isNotEmpty) {
      b.write('<Folder><name>Sightings (${obs.length})</name>\n');
      for (final o in obs) {
        b.write(
          '<Placemark><name>${kmlEsc(o.rssi == null ? kmlTime(o.ts) : '${o.rssi} dBm')}</name><TimeStamp><when>${kmlTime(o.ts)}</when></TimeStamp><styleUrl>#seen</styleUrl>'
          '<description>${kmlTable([('Time', kmlTime(o.ts)), ('Signal', o.rssi == null ? '' : '${o.rssi} dBm'), ('Node', o.node), ('Wardrive', sessions[o.session]?.label ?? o.session), ('Accuracy', o.acc == null ? '' : '${o.acc!.toStringAsFixed(0)} m')])}</description>'
          '<Point><coordinates>${kmlCoord(o.lat, o.lon)}</coordinates></Point></Placemark>\n',
        );
      }
      b.write('</Folder>\n');
    }
    b.write(kmlFoot);
    return b.toString();
  }

  /// A saved wardrive's WiGLE CSV and KMZ, written where a file manager reaches them
  /// ([PublicFiles]), in case. Quiet: a failure only says so in the log.
  Future<void> _backupSaved(WdSession s) async {
    if (!persist || !wdBackups || !identical(this, Wardrive.I)) return;
    try {
      final name = wdExportName(s);
      final csv = await exportWigle(session: s.id);
      await PublicFiles.save(csv, name: '$name.wigle.csv', sub: 'Wardrives', mime: 'text/csv');
      final k = await exportWardrive(WdOut.kmz, session: s.id);
      await PublicFiles.save(k, name: '$name.kmz', sub: 'Wardrives', mime: 'application/vnd.google-earth.kmz');
    } catch (e) {
      debugPrint('wardrive: backup of ${s.id} failed: $e');
    }
  }
}
