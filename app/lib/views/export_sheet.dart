import '../data/air_log.dart';
// Exports from where each thing is shown: drone logs (pick a period unless one is given, as
// for one flight, then a format), a wardrive or everything wardriven, one wardriven device,
// one detected device's detections. The file goes to the share sheet (Drive, email, ATAK,
// Google Earth, WiGLE's app...); a wardrive's, a wardriven device's and a detected device's can
// instead be downloaded: saved to this phone's Downloads (Download/OUI-SPY Recon/Wardrives,
// where the wardrives' own backups go), each format with a Download and a Share.
import 'dart:io';

import 'package:flutter/material.dart';

import '../data/dashboard.dart';
import '../data/drone_export.dart';
import '../data/drone_log.dart';
import '../data/export.dart';
import '../data/public_files.dart';
import '../data/steady.dart';
import '../data/store.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import '../data/share_out.dart';

/// Exports drone reports: of one drone ([mac]) or all, from [from] to [to] (epoch s), or
/// a period picked here when they are not given.
Future<void> exportDrones(BuildContext context, {String? mac, String? title, double? from, double? to}) async {
  final m = App.I.m;
  final now = clockNow();
  var a = from, b = to, what = title;
  if (a == null || b == null) {
    final p = await showSheet<(double, double, String)>(
      context: context,
      builder: (c) {
        (double, double, String) back(double s, String l) => (now - s, now, l);
        final today = timeNow();
        final midnight = DateTime(today.year, today.month, today.day).millisecondsSinceEpoch / 1000;
        return SafeArea(
          child: ListView(
            shrinkWrap: true,
            children: [
              const SectionHead('Export which period'),
              for (final (l, v) in [
                ('Last hour', back(3600, 'last-hour')),
                ('Today', (midnight, now, 'today')),
                ('Last 24 hours', back(86400, 'last-24h')),
                ('Last 7 days', back(7 * 86400, 'last-7d')),
                ('Last 30 days', back(30 * 86400, 'last-30d')),
                ('Everything kept (90 days)', back(DroneLog.keepDays * 86400.0, 'all')),
              ])
                ListTile(dense: true, leading: const Icon(Ph.clockCounterClockwise, color: C.muted), title: Text(l), onTap: () => Navigator.pop(c, v)),
              ListTile(
                dense: true,
                leading: const Icon(Ph.calendarBlank, color: C.muted),
                title: const Text('Pick dates'),
                onTap: () async {
                  final r = await showDateRangePicker(context: c, firstDate: DateTime(2024), lastDate: timeNow(), initialEntryMode: datesBy);
                  if (r == null || !c.mounted) return;
                  final s = r.start.millisecondsSinceEpoch / 1000, e = r.end.add(const Duration(days: 1)).millisecondsSinceEpoch / 1000;
                  Navigator.pop(c, (s, e, '${r.start.toIso8601String().substring(0, 10)}_to_${r.end.toIso8601String().substring(0, 10)}'));
                },
              ),
            ],
          ),
        );
      },
    );
    if (p == null) return;
    a = p.$1;
    b = p.$2;
    what = '${title ?? 'drones'}_${p.$3}';
  }
  if (!context.mounted) return;
  final f = await showSheet<ExportFormat>(
    context: context,
    builder: (c) => SafeArea(
      child: ListView(
        shrinkWrap: true,
        children: [
          const SectionHead('Export as'),
          for (final e in ExportFormat.values)
            ListTile(
              dense: true,
              leading: Icon(
                switch (e) {
                  ExportFormat.csv => Ph.table,
                  ExportFormat.json => Ph.bracketsCurly,
                  ExportFormat.kmz => Ph.fileZip,
                  _ => Ph.mapTrifold,
                },
                color: C.accent,
              ),
              title: Text(formatName(e)),
              onTap: () => Navigator.pop(c, e),
            ),
        ],
      ),
    ),
  );
  if (f == null || !context.mounted) return;
  // your names for the drones in the file, or only what the drones themselves sent
  final names = await showSheet<bool>(
    context: context,
    builder: (c) => SafeArea(
      child: ListView(
        shrinkWrap: true,
        children: [
          const SectionHead('Names in the file'),
          ListTile(
            dense: true,
            leading: Icon(Ph.tag, color: C.accent),
            title: const Text('With my aliases'),
            subtitle: Text('Drones named as you named them', style: T.meta),
            onTap: () => Navigator.pop(c, true),
          ),
          ListTile(
            dense: true,
            leading: Icon(Ph.broadcast, color: C.accent),
            title: const Text('Without aliases'),
            subtitle: Text('Only what the drones broadcast: serial, make and model, MAC', style: T.meta),
            onTap: () => Navigator.pop(c, false),
          ),
        ],
      ),
    ),
  );
  if (names == null) return;
  var rows = await DroneLog.I.query(a, b, mac: mac);
  // nothing in the drone log (flown before this app kept one): the flights the phone kept
  // from the dashboard (mirror.dart), positions only
  if (rows.isEmpty) rows = await _fromStore(mac, a, b);
  // one drone the phone never logged (heard before this app kept a log): the dashboard's
  // stored flights, positions only (its height column is AGL or MSL, unsaid: left out)
  if (rows.isEmpty && mac != null && App.I.link is Dashboard) rows = await _fromDashboard(mac, a, b);
  if (rows.isEmpty) {
    m.toast('nothing logged for that period');
    return;
  }
  if (names) {
    // the names as they are now (a drone named after it flew still gets its name)
    for (final r in rows) {
      final al = m.droneOf('${r['mac']}')?.alias ?? '';
      if (al.isNotEmpty) r['alias'] = al;
    }
  } else {
    for (final r in rows) {
      r.remove('alias');
    }
    if (what != null && mac != null) {
      final d = m.droneOf(mac);
      if (d != null && d.alias.isNotEmpty) what = what.replaceAll(d.alias, d.serial.isNotEmpty ? d.serial : d.mac);
    }
  }
  final file = await shareExport(rows, f, 'oui-spy_${what ?? 'drones'}');
  if (file != null) m.toast('${rows.length} reports exported');
}

Future<List<Map<String, dynamic>>> _fromStore(String? mac, double from, double to) async {
  final st = MeshStore.I;
  await st.load();
  final out = <Map<String, dynamic>>[];
  final want = mac?.toUpperCase();
  for (final e in st.droneReports.entries) {
    if (want != null && e.key != want) continue;
    final last = st.droneLast[e.key];
    for (final r in e.value) {
      final ts = (r['ts'] as num).toDouble();
      if (ts < from || ts > to) continue;
      out.add({
        'ts': ts,
        'mac': e.key,
        for (final k in const ['node', 'lat', 'lon', 'alt', 'hagl', 'spd', 'plat', 'plon'])
          if (r[k] != null) k: r[k],
        if (last?['id'] != null && last!['id'] != '') 'id': last['id'],
      });
    }
  }
  out.sort((x, y) => (x['ts'] as num).compareTo(y['ts'] as num));
  return out;
}

Future<List<Map<String, dynamic>>> _fromDashboard(String mac, double from, double to) async {
  try {
    final j = await App.I.dash.getJson('/api/drones/$mac/flights?days=365');
    if (j is! Map || j['flights'] is! List) return [];
    final out = <double, Map<String, dynamic>>{};
    for (final fl in j['flights'] as List) {
      if (fl is! Map) continue;
      for (final p in (fl['track'] as List? ?? const [])) {
        if (p is List && p.length >= 3 && p[0] is num) {
          final ts = (p[0] as num).toDouble();
          if (ts < from || ts > to) continue;
          (out[ts] ??= {'ts': ts, 'mac': mac.toUpperCase()}).addAll({'lat': p[1], 'lon': p[2]});
        }
      }
      for (final p in (fl['ptrack'] as List? ?? const [])) {
        if (p is List && p.length >= 3 && p[0] is num) {
          final ts = (p[0] as num).toDouble();
          if (ts < from || ts > to) continue;
          (out[ts] ??= {'ts': ts, 'mac': mac.toUpperCase()}).addAll({'plat': p[1], 'plon': p[2]});
        }
      }
    }
    final l = out.values.toList()..sort((x, y) => (x['ts'] as num).compareTo(y['ts'] as num));
    final d = App.I.m.droneOf(mac);
    if (d != null) {
      for (final r in l) {
        if (d.alias.isNotEmpty) r['alias'] = d.alias;
        if (d.serial.isNotEmpty) r['id'] = d.serial;
      }
    }
    return l;
  } catch (_) {
    return [];
  }
}

/// A format picked from [items] (its value, its name, its icon), under [title]; null when
/// the sheet is dismissed.
Future<V?> pickFormat<V>(BuildContext context, String title, List<(V, String, IconData)> items) => showSheet<V>(
  context: context,
  builder: (c) => SafeArea(
    child: ListView(
      shrinkWrap: true,
      children: [
        SectionHead(title),
        for (final (v, name, icon) in items)
          ListTile(dense: true, leading: Icon(icon, color: C.accent), title: Text(name), onTap: () => Navigator.pop(c, v)),
      ],
    ),
  ),
);

IconData _wdIcon(WdOut f) => switch (f) {
  WdOut.wigle || WdOut.log => Ph.fileCsv,
  WdOut.json => Ph.bracketsCurly,
  WdOut.kml => Ph.mapTrifold,
  WdOut.kmz => Ph.fileZip,
};

/// The format picker with a Download and a Share on each format (a tap on the row shares, as
/// it always did): the format, and whether it is downloaded.
Future<(V, bool)?> pickFormatTo<V>(BuildContext context, String title, List<(V, String, IconData)> items) => showSheet<(V, bool)>(
  context: context,
  builder: (c) => SafeArea(
    child: ListView(
      shrinkWrap: true,
      children: [
        SectionHead(title),
        for (final (v, name, icon) in items)
          ListTile(
            dense: true,
            leading: Icon(icon, color: C.accent),
            title: Text(name),
            trailing: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                IconButton(
                  key: ValueKey('fmt-download-$v'),
                  tooltip: 'Download',
                  icon: Icon(Ph.downloadSimple, size: 20, color: C.accent),
                  onPressed: () => Navigator.pop(c, (v, true)),
                ),
                IconButton(
                  key: ValueKey('fmt-share-$v'),
                  tooltip: 'Share',
                  icon: Icon(Ph.shareNetwork, size: 20, color: C.accent),
                  onPressed: () => Navigator.pop(c, (v, false)),
                ),
              ],
            ),
            onTap: () => Navigator.pop(c, (v, false)),
          ),
      ],
    ),
  ),
);

Future<void> _share(String path) => shareFile(path, sub: 'Wardrive');

String _mime(String path) => switch (path.split('.').last.toLowerCase()) {
  'csv' => 'text/csv',
  'json' => 'application/json',
  'kml' => 'application/vnd.google-earth.kml+xml',
  'kmz' => 'application/vnd.google-earth.kmz',
  _ => 'application/octet-stream',
};

/// Saves [path] to this phone's Downloads (Download/OUI-SPY Recon/Wardrives; a desktop's
/// Downloads/OUI-SPY Recon/Wardrives), or hands it on; a toast says where it went.
Future<void> wdOut(String path, {required bool download}) async {
  if (!download) return _share(path);
  final name = path.split('/').last;
  final to = await PublicFiles.save(path, name: name, sub: 'Wardrives', mime: _mime(path));
  App.I.m.toast(to == null ? "couldn't save $name to ${PublicFiles.placeName}" : 'saved $name to ${PublicFiles.placeOf('Wardrives')}');
}

/// Exports a wardrive ([session]) or everything wardriven, every wardrive in one file: WiGLE
/// CSV, the sightings log, the JSON record, KML or KMZ (its devices and its track), downloaded
/// or to the share sheet.
Future<void> exportWardriveSheet(BuildContext context, {String? session}) async {
  final m = App.I.m;
  final pick = await pickFormatTo<Object>(context, session == null ? 'Export everything wardriven as' : 'Export this wardrive as', [
    ('air', 'ADS-B aircraft CSV', Ph.airplaneTilt),
    for (final f in WdOut.values) (f, wdOutName(f), _wdIcon(f)),
  ]);
  if (pick == null) return;
  final (f, download) = pick;
  m.toast('exporting…');
  try {
    await wdOut(f is WdOut ? await Wardrive.I.exportWardrive(f, session: session) : await AirLog.export(session), download: download);
  } catch (e) {
    m.toast("couldn't export ($e)");
  }
}

/// Exports one wardriven device: its every sighting as WiGLE CSV, a CSV log, a JSON record,
/// KML or KMZ (its loudest place and each sighting), downloaded or to the share sheet.
Future<void> exportWdDeviceSheet(BuildContext context, WdDevice d) async {
  final m = App.I.m;
  final pick = await pickFormatTo(context, 'Export ${d.label} as', [
    for (final f in WdOut.values) (f, wdOutName(f), _wdIcon(f)),
  ]);
  if (pick == null) return;
  final (f, download) = pick;
  try {
    await wdOut(await Wardrive.I.exportDevice(d, f), download: download);
  } catch (e) {
    m.toast("couldn't export ($e)");
  }
}

/// Exports one detected device's detections: CSV, a JSON record, KML or KMZ (a placemark a
/// detection, where it was made), downloaded or to the share sheet.
Future<void> exportDetectedDevice(BuildContext context, String mac, String title) async {
  final m = App.I.m;
  final pick = await pickFormatTo(context, 'Export its detections as', [
    ('csv', 'CSV (every detection, where it was made)', Ph.fileCsv),
    ('json', 'JSON record (the device, its detections)', Ph.bracketsCurly),
    ('kml', 'KML (Google Earth, ATAK)', Ph.mapTrifold),
    ('kmz', 'KMZ (KML zipped: Google Earth, ATAK)', Ph.fileZip),
  ]);
  if (pick == null) return;
  final (fmt, download) = pick;
  m.toast('exporting…');
  try {
    final File? f = await exportDeviceDetections(App.I.link, m, mac, fmt, title: title);
    if (f == null) return m.toast('no detections kept for it');
    await wdOut(f.path, download: download);
  } catch (e) {
    m.toast("couldn't export ($e)");
  }
}
