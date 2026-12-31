// The phone's own drone log: every drone report it gets (from a board on USB or
// Bluetooth, or from the dashboard), with every field Remote ID gave, one JSON line per
// report in a file per day. Exports (drone_export.dart) read any drone, flight or period
// out of it; nothing here depends on the dashboard being around.
//
// At most two reports a second per drone are kept (a USB node prints up to twenty); a day
// of one drone in the air for an hour is ~3 MB. Files older than [keepDays] are removed.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:path_provider/path_provider.dart';

import 'model.dart';
import 'rid_lookup.dart';
import 'steady.dart';
import 'street_address.dart';

/// Every key of a drone record worth keeping per report (local_mesh.dart / the dashboard).
const droneLogKeys = [
  'node', 'closest', 'rssi', 'src', 'id', 'idt', 'uat', 'ua_type', 'op', 'desc', 'status', 'st', //
  'lat', 'lon', 'alt', 'altb', 'hagl', 'href', 'spd', 'vspd', 'hdg', //
  'plat', 'plon', 'palt', 'ploc', 'pilot_dist_m', //
  'hacc', 'vacc', 'bacc', 'sacc', 'fts', 'tsacc', 'cls', 'cat', 'ecls', 'acnt', 'arad', 'aceil', 'aflr', 'sts', //
  'opt', 'id2', 'idt2', 'auth', 'vendor', 'alias',
];

/// The street addresses looked up for a report (street_address.dart, on a tap): under the drone
/// ('daddr') and where its pilot stood ('paddr'). A report carries one when its drone or its
/// pilot was within [StreetAddress.nearM] of a spot that has one; an export gives the reports
/// from before the lookup the same address by the same rule (drone_export.dart withAddresses).
const droneAddrKeys = ['daddr', 'paddr'];

/// A pause this long (s) between reports starts a new flight, unless it was high in the
/// air on both sides of it (heard on and off at range): then [flightAirGapS]. As drones.py.
const flightGapS = 300.0, flightAirGapS = 1500.0, flightAirM = 10.0;

class DroneLog {
  DroneLog._();
  static final I = DroneLog._();
  static const keepDays = 90;
  static const minGapS = 0.5;

  Directory? _dir;
  final _last = <String, double>{};
  final _pending = <String, StringBuffer>{}; // day file -> lines not written yet
  Timer? _flush;

  Future<Directory> dir() async {
    if (_dir != null) return _dir!;
    final d = Directory('${(await getApplicationSupportDirectory()).path}/dronelog');
    await d.create(recursive: true);
    _dir = d;
    return d;
  }

  static String _day(double ts) {
    final t = DateTime.fromMillisecondsSinceEpoch((ts * 1000).round());
    return '${t.year}-${t.month.toString().padLeft(2, '0')}-${t.day.toString().padLeft(2, '0')}';
  }

  /// One live report of [d] (Model.onDrone): kept unless the last one is under [minGapS] old.
  void add(Drone d) {
    final ts = d.last > 0 ? d.last : clockNow();
    if (ts - (_last[d.mac] ?? 0) < minGapS) return;
    _last[d.mac] = ts;
    _put(d, ts);
  }

  /// A report from before now (a Recon's catch-up, recon_sync.dart): kept at its own time, in
  /// that day's file (a query sorts them).
  void addPast(Drone d) {
    if (d.last > 0) _put(d, d.last);
  }

  /// [d] as it was when its street address was looked up (the report the address belongs to,
  /// at its own time), again, now with the address: the log keeps it even if [d] is not heard
  /// again.
  void addAddressed(Drone d) => _put(d, d.last > 0 ? d.last : clockNow());

  void _put(Drone d, double ts) {
    final who = RidLookup.I.describe(d);
    final da = d.hasPos ? StreetAddress.I.foundAt(d.lat!, d.lon!) : '';
    final pa = d.hasPilot ? StreetAddress.I.foundAt(d.plat!, d.plon!) : '';
    final r = <String, Object?>{
      'ts': ts,
      'mac': d.mac,
      for (final k in droneLogKeys)
        if (d.raw[k] != null && d.raw[k] != '') k: d.raw[k],
      if (who.known) 'maker': who.text,
      if (da.isNotEmpty) 'daddr': da,
      if (pa.isNotEmpty) 'paddr': pa,
    };
    _pending.putIfAbsent(_day(ts), () => StringBuffer()).writeln(jsonEncode(r));
    _flush ??= Timer(const Duration(seconds: 5), flush);
  }

  Future<void> flush() async {
    _flush?.cancel();
    _flush = null;
    unawaited(_prune());
    if (_pending.isEmpty) return;
    final d = await dir();
    final out = Map.of(_pending);
    _pending.clear();
    for (final e in out.entries) {
      try {
        await File('${d.path}/${e.key}.jsonl').writeAsString(e.value.toString(), mode: FileMode.append, flush: true);
      } catch (_) {}
    }
  }

  bool _pruned = false;

  /// The old ones away, once a run, as soon as the date is right beyond doubt (a car's radio that thinks it is 2030
  /// would throw them all away).
  Future<void> _prune() async {
    if (_pruned || !SteadyClock.I.agreed) return;
    _pruned = true;
    try {
      final cut = _day(clockNow() - keepDays * 86400.0);
      await for (final f in (await dir()).list()) {
        final n = f.uri.pathSegments.last;
        if (n.endsWith('.jsonl') && n.substring(0, 10).compareTo(cut) < 0) await f.delete();
      }
    } catch (_) {}
  }

  /// Every report from [from] to [to] (epoch s), of one drone ([mac]) or all, oldest first.
  Future<List<Map<String, dynamic>>> query(double from, double to, {String? mac}) async {
    await flush();
    final d = await dir();
    final first = _day(from), last = _day(math.min(to, clockNow() + 86400));
    final out = <Map<String, dynamic>>[];
    final files = <File>[];
    await for (final f in d.list()) {
      final n = f.uri.pathSegments.last;
      if (f is File && n.endsWith('.jsonl') && n.substring(0, 10).compareTo(first) >= 0 && n.substring(0, 10).compareTo(last) <= 0) files.add(f);
    }
    files.sort((a, b) => a.path.compareTo(b.path));
    final want = mac?.toUpperCase();
    for (final f in files) {
      for (final line in await f.readAsLines()) {
        if (line.isEmpty) continue;
        try {
          final r = (jsonDecode(line) as Map).cast<String, dynamic>();
          final ts = (r['ts'] as num).toDouble();
          if (ts < from || ts > to) continue;
          if (want != null && r['mac'] != want) continue;
          out.add(r);
        } catch (_) {}
      }
    }
    out.sort((a, b) => (a['ts'] as num).compareTo(b['ts'] as num));
    return out;
  }

  /// The days the log has (newest first) and how many bytes each.
  Future<List<(String, int)>> days() async {
    final d = await dir();
    final out = <(String, int)>[];
    await for (final f in d.list()) {
      if (f is File && f.path.endsWith('.jsonl')) out.add((f.uri.pathSegments.last.substring(0, 10), await f.length()));
    }
    out.sort((a, b) => b.$1.compareTo(a.$1));
    return out;
  }
}

/// [rows] (one drone, oldest first) cut into flights by the gaps between reports.
List<List<Map<String, dynamic>>> splitFlights(List<Map<String, dynamic>> rows) {
  final out = <List<Map<String, dynamic>>>[];
  var cur = <Map<String, dynamic>>[];
  for (final r in rows) {
    if (cur.isNotEmpty) {
      final gap = (r['ts'] as num) - (cur.last['ts'] as num);
      final aloft = ((r['hagl'] as num?) ?? 0) > flightAirM && ((cur.last['hagl'] as num?) ?? 0) > flightAirM;
      if (gap > (aloft ? flightAirGapS : flightGapS)) {
        out.add(cur);
        cur = [];
      }
    }
    cur.add(r);
  }
  if (cur.isNotEmpty) out.add(cur);
  return out;
}
