// Drone logs out of the phone: KML and KMZ (Google Earth, ATAK: the drone's track in 3D,
// its pilot's track, takeoff / landing / pilot points, a folder per drone and per flight),
// GPX, GeoJSON, CSV (every report, every field) and a JSON record (each drone, its flights,
// every report). Built from DroneLog rows; only what the drones sent, and the street addresses
// looked up for them (a tap on LOOK UP ADDRESS: street_address.dart), nothing filled in.
// A drone's export or one flight's is the same thing with fewer rows (export_sheet.dart).
import 'dart:convert';
import 'dart:io';

import 'package:path_provider/path_provider.dart';

import 'drone_log.dart';
import 'kmz.dart';
import 'share_out.dart';
import 'steady.dart';
import 'street_address.dart';

enum ExportFormat { kml, kmz, gpx, geojson, csv, json }

String formatName(ExportFormat f) => switch (f) {
  ExportFormat.kml => 'KML (Google Earth, ATAK)',
  ExportFormat.kmz => 'KMZ (KML zipped: Google Earth, ATAK)',
  ExportFormat.gpx => 'GPX (tracks)',
  ExportFormat.geojson => 'GeoJSON (GIS)',
  ExportFormat.csv => 'CSV (every report)',
  ExportFormat.json => 'JSON (the record: drones, flights, reports)',
};

String _ext(ExportFormat f) => switch (f) {
  ExportFormat.kml => 'kml',
  ExportFormat.kmz => 'kmz',
  ExportFormat.gpx => 'gpx',
  ExportFormat.geojson => 'geojson',
  ExportFormat.csv => 'csv',
  ExportFormat.json => 'json',
};

String _iso(num ts) => DateTime.fromMillisecondsSinceEpoch((ts * 1000).round(), isUtc: true).toIso8601String().replaceFirst(RegExp(r'\.\d+Z$'), 'Z');

String _x(Object? s) => '${s ?? ''}'.replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');

bool _pos(Map r) => r['lat'] is num && r['lon'] is num && !(r['lat'] == 0 && r['lon'] == 0);
bool _ppos(Map r) => r['plat'] is num && r['plon'] is num && !(r['plat'] == 0 && r['plon'] == 0);

/// [rows] with the street addresses looked up near them: a report from before the lookup, or
/// any other with its drone (or its pilot) within [StreetAddress.nearM] of a spot a report was
/// given an address at (drone_log.dart droneAddrKeys), carries that spot's address, the
/// nearest when two are. The others as they were.
List<Map<String, dynamic>> withAddresses(List<Map<String, dynamic>> rows) {
  final spots = {for (final k in droneAddrKeys) k: <(double, double, String)>[]};
  (double, double)? at(Map r, String k) => switch (k) {
    'daddr' when _pos(r) => ((r['lat'] as num).toDouble(), (r['lon'] as num).toDouble()),
    'paddr' when _ppos(r) => ((r['plat'] as num).toDouble(), (r['plon'] as num).toDouble()),
    _ => null,
  };
  for (final r in rows) {
    for (final k in droneAddrKeys) {
      final t = r[k], p = at(r, k);
      if (t is! String || t.isEmpty || p == null) continue;
      final l = spots[k]!;
      if (!l.any((s) => s.$3 == t && metresApart(s.$1, s.$2, p.$1, p.$2) < 5)) l.add((p.$1, p.$2, t));
    }
  }
  if (spots.values.every((l) => l.isEmpty)) return rows;
  String? near(String k, Map r) {
    final p = at(r, k);
    if (p == null) return null;
    String? best;
    var bd = StreetAddress.nearM;
    for (final (a, b, t) in spots[k]!) {
      final d = metresApart(a, b, p.$1, p.$2);
      if (d <= bd) {
        bd = d;
        best = t;
      }
    }
    return best;
  }

  final out = <Map<String, dynamic>>[];
  for (final r in rows) {
    Map<String, dynamic>? got; // a copy, only of a row given one
    for (final k in droneAddrKeys) {
      if (r[k] != null) continue;
      if (near(k, r) case final t?) (got ??= {...r})[k] = t;
    }
    out.add(got ?? r);
  }
  return out;
}

/// The addresses [rows] carry under [k] (droneAddrKeys), each once, in order.
List<String> addressesIn(List<Map<String, dynamic>> rows, String k) => [
  ...{
    for (final r in rows)
      if (r[k] case final String t when t.isNotEmpty) t,
  },
];

/// An address's line in an export, with its source's credit.
String _addrNote(String a) => '$a (street address: ${StreetAddress.credit})';

/// A drone's name in an export: your alias, its make and model, its serial, its MAC.
String droneName(List<Map<String, dynamic>> rows) {
  String last(String k) => rows.reversed.map((r) => '${r[k] ?? ''}').firstWhere((v) => v.isNotEmpty, orElse: () => '');
  for (final k in const ['alias', 'maker', 'id']) {
    final v = last(k);
    if (v.isNotEmpty) return v;
  }
  return '${rows.first['mac']}';
}

/// Rows of every drone grouped: mac -> its rows, oldest first.
Map<String, List<Map<String, dynamic>>> byDrone(List<Map<String, dynamic>> rows) {
  final out = <String, List<Map<String, dynamic>>>{};
  for (final r in rows) {
    out.putIfAbsent('${r['mac']}', () => []).add(r);
  }
  return out;
}

String buildKml(List<Map<String, dynamic>> rows, String title) {
  rows = withAddresses(rows);
  final b = StringBuffer()
    ..writeln('<?xml version="1.0" encoding="UTF-8"?>')
    ..writeln('<kml xmlns="http://www.opengis.net/kml/2.2" xmlns:gx="http://www.google.com/kml/ext/2.2"><Document>')
    ..writeln('<name>${_x(title)}</name>')
    ..writeln('<Style id="drone"><LineStyle><color>ffa83dff</color><width>3</width></LineStyle><IconStyle><color>ffa83dff</color></IconStyle></Style>')
    ..writeln('<Style id="pilot"><LineStyle><color>ff2a9cff</color><width>2</width></LineStyle><IconStyle><color>ff2a9cff</color></IconStyle></Style>');
  for (final e in byDrone(rows).entries) {
    b.writeln('<Folder><name>${_x(droneName(e.value))}</name><description>${_x(e.key)}</description>');
    for (final f in splitFlights(e.value)) {
      final pts = f.where(_pos).toList();
      final ppts = f.where(_ppos).toList();
      final t0 = f.first['ts'] as num, t1 = f.last['ts'] as num;
      b.writeln('<Folder><name>Flight ${_iso(t0)}</name><TimeSpan><begin>${_iso(t0)}</begin><end>${_iso(t1)}</end></TimeSpan>');
      if (pts.length > 1) {
        // gx:Track: every point with its time, so Google Earth can replay it
        // 3D only when every point has a height (a missing one sank to 0 m). Remote ID
        // heights are above the WGS-84 ellipsoid, KML's "absolute" is above sea level: the
        // track sits off by the local geoid (about -30 m in the US), not by a guess
        final h3 = pts.every((r) => r['alt'] is num);
        b.writeln('<Placemark><name>Drone track</name><styleUrl>#drone</styleUrl><gx:Track><altitudeMode>${h3 ? 'absolute' : 'clampToGround'}</altitudeMode>');
        for (final r in pts) {
          b.writeln('<when>${_iso(r['ts'] as num)}</when>');
        }
        for (final r in pts) {
          b.writeln('<gx:coord>${r['lon']} ${r['lat']} ${h3 ? r['alt'] : 0}</gx:coord>');
        }
        b.writeln('</gx:Track></Placemark>');
      }
      if (ppts.length > 1) {
        b.writeln('<Placemark><name>Pilot track</name><styleUrl>#pilot</styleUrl><LineString><coordinates>');
        for (final r in ppts) {
          b.write('${r['plon']},${r['plat']},0 ');
        }
        b.writeln('</coordinates></LineString></Placemark>');
      }
      // a pin: its street address (when one was looked up there) in its description
      final shown = <String>{};
      void pin(String name, Map r, {bool pilot = false, String? descr}) {
        final a = '${r[pilot ? 'paddr' : 'daddr'] ?? ''}';
        if (descr == null && a.isNotEmpty) shown.add('${pilot ? 'p' : 'd'}$a');
        final d = descr ?? (a.isEmpty ? '' : _addrNote(a));
        b.writeln(
          '<Placemark><name>${_x(name)}</name>${d.isEmpty ? '' : '<description>${_x(d)}</description>'}<TimeStamp><when>${_iso(r['ts'] as num)}</when></TimeStamp><styleUrl>#${pilot ? 'pilot' : 'drone'}</styleUrl>'
          '<Point><coordinates>${pilot ? r['plon'] : r['lon']},${pilot ? r['plat'] : r['lat']},0</coordinates></Point></Placemark>',
        );
      }

      if (pts.isNotEmpty) {
        pin('First fix', pts.first);
        pin('Last fix', pts.last);
      }
      if (ppts.isNotEmpty) pin('Pilot', ppts.first, pilot: true);
      // every other address looked up in this flight: a pin named with it, where it was
      for (final (pilot, l) in [(false, pts), (true, ppts)]) {
        final k = pilot ? 'paddr' : 'daddr';
        for (final a in addressesIn(l, k)) {
          if (!shown.add('${pilot ? 'p' : 'd'}$a')) continue;
          pin(a, l.firstWhere((r) => r[k] == a), pilot: pilot, descr: '${pilot ? 'Where the pilot stood' : 'Under the drone'} (street address: ${StreetAddress.credit})');
        }
      }
      b.writeln('</Folder>');
    }
    b.writeln('</Folder>');
  }
  b.writeln('</Document></kml>');
  return b.toString();
}

String buildGpx(List<Map<String, dynamic>> rows, String title) {
  rows = withAddresses(rows);
  final b = StringBuffer()
    ..writeln('<?xml version="1.0" encoding="UTF-8"?>')
    ..writeln('<gpx version="1.1" creator="OUI-SPY" xmlns="http://www.topografix.com/GPX/1/1">')
    ..writeln('<metadata><name>${_x(title)}</name></metadata>');
  // the street addresses looked up: a waypoint each, named with it, where it was (GPX puts its
  // waypoints before its tracks)
  for (final e in byDrone(rows).entries) {
    for (final f in splitFlights(e.value)) {
      for (final (pilot, l) in [(false, f.where(_pos).toList()), (true, f.where(_ppos).toList())]) {
        final k = pilot ? 'paddr' : 'daddr';
        for (final a in addressesIn(l, k)) {
          final r = l.firstWhere((r) => r[k] == a), who = droneName(e.value);
          b.writeln(
            '<wpt lat="${pilot ? r['plat'] : r['lat']}" lon="${pilot ? r['plon'] : r['lon']}"><time>${_iso(r['ts'] as num)}</time><name>${_x(a)}</name>'
            '<desc>${_x(pilot ? 'Where the pilot of $who stood' : 'Under $who')}</desc><src>${_x(StreetAddress.credit)}</src></wpt>',
          );
        }
      }
    }
  }
  for (final e in byDrone(rows).entries) {
    for (final f in splitFlights(e.value)) {
      final pts = f.where(_pos).toList();
      if (pts.isNotEmpty) {
        b.writeln('<trk><name>${_x(droneName(e.value))} ${_iso(f.first['ts'] as num)}</name><desc>${_x(e.key)}</desc><trkseg>');
        for (final r in pts) {
          b.writeln('<trkpt lat="${r['lat']}" lon="${r['lon']}">${r['alt'] is num ? '<ele>${r['alt']}</ele>' : ''}<time>${_iso(r['ts'] as num)}</time></trkpt>');
        }
        b.writeln('</trkseg></trk>');
      }
      final ppts = f.where(_ppos).toList();
      if (ppts.isNotEmpty) {
        b.writeln('<trk><name>Pilot of ${_x(droneName(e.value))} ${_iso(f.first['ts'] as num)}</name><trkseg>');
        for (final r in ppts) {
          b.writeln('<trkpt lat="${r['plat']}" lon="${r['plon']}"><time>${_iso(r['ts'] as num)}</time></trkpt>');
        }
        b.writeln('</trkseg></trk>');
      }
    }
  }
  b.writeln('</gpx>');
  return b.toString();
}

String buildGeoJson(List<Map<String, dynamic>> rows) {
  rows = withAddresses(rows);
  final feats = <Map<String, Object?>>[];
  // the street addresses looked up along a track, each once, and whose they are
  Map<String, Object?> addrs(List<Map<String, dynamic>> l, String k) {
    final a = addressesIn(l, k);
    return a.isEmpty ? const {} : {'addresses': a, 'addresses_source': StreetAddress.credit};
  }

  for (final e in byDrone(rows).entries) {
    for (final f in splitFlights(e.value)) {
      final pts = f.where(_pos).toList();
      final props = {'mac': e.key, 'name': droneName(e.value), 'start': _iso(f.first['ts'] as num), 'end': _iso(f.last['ts'] as num), 'reports': f.length};
      if (pts.isNotEmpty) {
        feats.add({
          'type': 'Feature',
          'properties': {...props, 'kind': 'drone', 'times': [for (final r in pts) _iso(r['ts'] as num)], ...addrs(pts, 'daddr')},
          'geometry': _line([
            for (final r in pts) [r['lon'], r['lat'], if (pts.every((p) => p['alt'] is num)) r['alt']],
          ]),
        });
      }
      final ppts = f.where(_ppos).toList();
      if (ppts.isNotEmpty) {
        feats.add({
          'type': 'Feature',
          'properties': {...props, 'kind': 'pilot', ...addrs(ppts, 'paddr')},
          'geometry': _line([for (final r in ppts) [r['plon'], r['plat']]]),
        });
      }
    }
  }
  return const JsonEncoder.withIndent(' ').convert({'type': 'FeatureCollection', 'features': feats});
}

String buildCsv(List<Map<String, dynamic>> rows) {
  rows = withAddresses(rows);
  final cols = ['time_utc', 'ts', 'mac', 'maker', ...droneLogKeys, ...droneAddrKeys];
  String cell(Object? v) {
    final s = '${v ?? ''}';
    return s.contains(RegExp(r'[",\n]')) ? '"${s.replaceAll('"', '""')}"' : s;
  }

  final b = StringBuffer()..writeln(cols.join(','));
  for (final r in rows) {
    b.writeln([_iso(r['ts'] as num), r['ts'], r['mac'], r['maker'], for (final k in [...droneLogKeys, ...droneAddrKeys]) r[k]].map(cell).join(','));
  }
  return b.toString();
}

/// The record of [rows] as JSON: each drone (its MAC, name, serial, make and model, first and
/// last report), its flights (start, end, every report with every field it sent).
String buildJson(List<Map<String, dynamic>> rows, String title) {
  rows = withAddresses(rows);
  final addressed = rows.any((r) => droneAddrKeys.any((k) => r[k] != null));
  String last(List<Map<String, dynamic>> l, String k) => l.reversed.map((r) => '${r[k] ?? ''}').firstWhere((v) => v.isNotEmpty, orElse: () => '');
  return const JsonEncoder.withIndent(' ').convert({
    'format': 'oui-spy-drones',
    'version': 1,
    'title': title,
    'exported': _iso(clockNow()),
    // the reports' street addresses ('daddr' under the drone, 'paddr' where the pilot stood)
    if (addressed) 'addresses_source': StreetAddress.credit,
    'drones': [
      for (final e in byDrone(rows).entries)
        {
          'mac': e.key,
          'name': droneName(e.value),
          if (last(e.value, 'alias').isNotEmpty) 'alias': last(e.value, 'alias'),
          if (last(e.value, 'id').isNotEmpty) 'serial': last(e.value, 'id'),
          if (last(e.value, 'maker').isNotEmpty) 'maker': last(e.value, 'maker'),
          'first': _iso(e.value.first['ts'] as num),
          'last': _iso(e.value.last['ts'] as num),
          'reports': e.value.length,
          'flights': [
            for (final f in splitFlights(e.value))
              {
                'start': _iso(f.first['ts'] as num),
                'end': _iso(f.last['ts'] as num),
                'reports': [
                  for (final r in f) {'time_utc': _iso(r['ts'] as num), ...r},
                ],
              },
          ],
        },
    ],
  });
}

/// [format] built from [rows] as the bytes of its file.
List<int> buildExport(List<Map<String, dynamic>> rows, ExportFormat format, String title) => switch (format) {
  ExportFormat.kml => utf8.encode(buildKml(rows, title)),
  ExportFormat.kmz => kmz(buildKml(rows, title)),
  ExportFormat.gpx => utf8.encode(buildGpx(rows, title)),
  ExportFormat.geojson => utf8.encode(buildGeoJson(rows)),
  ExportFormat.csv => utf8.encode(buildCsv(rows)),
  ExportFormat.json => utf8.encode(buildJson(rows, title)),
};

/// Builds [format] from [rows], writes it to a file named after [title] and opens the
/// share sheet with it. Returns the file, or null when there was nothing to export.
Future<File?> shareExport(List<Map<String, dynamic>> rows, ExportFormat format, String title) async {
  if (rows.isEmpty) return null;
  final f = await exportFile(title, _ext(format), buildExport(rows, format, title));
  await shareFile(f.path, subject: title, sub: 'Drones');
  return f;
}

/// [bytes] written to `exports/title.ext` in the app's temporary folder (the share sheet
/// takes it from there), [title] made safe for a file name.
Future<File> exportFile(String title, String ext, List<int> bytes) async {
  final safe = title.replaceAll(RegExp(r'[^A-Za-z0-9._-]+'), '_');
  final dir = Directory('${(await getTemporaryDirectory()).path}/exports');
  await dir.create(recursive: true);
  final f = File('${dir.path}/$safe.$ext');
  await f.writeAsBytes(bytes, flush: true);
  return f;
}

/// A LineString needs two positions (RFC 7946 3.1.4): one is a Point.
Map<String, Object?> _line(List<List<Object?>> c) => c.length == 1 ? {'type': 'Point', 'coordinates': c.first} : {'type': 'LineString', 'coordinates': c};
