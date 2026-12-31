// Periodic reports on the MCP tab: every few hours, or daily at a set time, the model sums up
// the window since the last report from the app's data within the grants (new devices, alerts,
// notable probes, drones, the wardriver, the sensors, the mesh), with every position taken out
// unless LOCATION is granted. Each lands in the Reports list, with a notification. Off until a
// person sets it up.
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:intl/intl.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'lookup.dart';
import 'mcp_app_tools.dart';
import 'mcp_chat.dart' show grantsLine, locationLine, tidy;
import 'mcp_grants.dart';
import 'mcp_llm.dart';
import 'steady.dart';

/// How often reports come: never, every few hours, or daily at a time.
enum ReportEvery { off, hours, daily }

class McpReport {
  McpReport({required this.at, required this.from, required this.until, required this.text, this.model = '', this.error = false});
  factory McpReport.fromJson(Map<String, dynamic> j) => McpReport(
    at: (j['at'] as num? ?? 0).toDouble(),
    from: (j['from'] as num? ?? 0).toDouble(),
    until: (j['until'] as num? ?? 0).toDouble(),
    text: '${j['text'] ?? ''}',
    model: '${j['model'] ?? ''}',
    error: j['error'] == true,
  );

  /// When it was written, and the window it covers (epoch seconds).
  final double at, from, until;
  final String text, model;

  /// It failed: [text] says why.
  final bool error;

  Map<String, dynamic> toJson() => {'at': at, 'from': from, 'until': until, 'text': text, 'model': model, if (error) 'error': true};
}

/// The longest window one report covers (a phone off for a week is not a week of reading).
const reportMaxWindowS = 7 * 24 * 3600.0;

/// The report's system prompt.
String reportPrompt(McpAccess a) => [
  'You write the periodic report in the OUI SPY phone app: what its detectors, wardriver and mesh picked up in a window of time. '
      'The data is what the app has, within what the person granted.',
  'Write it for the person in plain text, no emojis, no tables: a one-line headline, then short sections only for what there is: '
      'new devices, alerts, drones, notable probes, the wardriver, sensors, the mesh. Lead with what stands out: anything that '
      'may be surveillance gear (body cameras, licence plate readers, trackers, police radios), devices that keep turning up, '
      'drones, watch-list hits. Say plainly when nothing is notable. Never invent anything that is not in the data.',
  grantsLine(a),
  locationLine(a),
].join('\n\n');

final _fmt = DateFormat('EEE d MMM HH:mm');
String reportTime(double ts) => _fmt.format(DateTime.fromMillisecondsSinceEpoch((ts * 1000).round()));

/// What the model is given for the window [from] .. [until]: the app's data within the grants,
/// positions only with LOCATION (and taken out of everything otherwise).
String reportInput(McpData d, double from, double until) {
  final a = d.access;
  final m = d.m;
  String vendor(String mac) => Lookup.I.vendor(mac) ?? '';
  final out = <String, dynamic>{
    'window': {'from': reportTime(from), 'until': reportTime(until), 'hours': ((until - from) / 360).round() / 10},
  };
  if (a.granted('devices')) {
    final fresh = m.targets.values.where((t) => t.first >= from && t.first <= until).toList()..sort((x, y) => y.hits.compareTo(x.hits));
    final heard = m.targets.values.where((t) => t.last >= from).length;
    out['devices'] = {
      'heard': heard,
      'new': fresh.length,
      'new_most_seen': [
        for (final t in fresh.take(25))
          {
            'mac': t.mac,
            'name': m.labelOf(t.mac, t.name),
            if (vendor(t.mac).isNotEmpty) 'maker': vendor(t.mac),
            if (t.type.isNotEmpty) 'type': t.type,
            if (t.descr.isNotEmpty) 'matched': t.descr,
            'hits': t.hits,
            'best_rssi': ?t.best,
          },
      ],
    };
    final alerts = [for (final x in m.alerts) if (x.det.ts >= from && x.det.ts <= until) x];
    out['alerts'] = {
      'count': alerts.length,
      'list': [
        for (final x in alerts.take(25))
          {
            'mac': x.det.mac,
            'name': m.labelOf(x.det.mac, x.det.descr),
            'why': x.why,
            if (x.det.descr.isNotEmpty) 'matched': x.det.descr,
            'when': reportTime(x.det.ts),
          },
      ],
    };
    // probes: networks asked for in the window, by how many devices asked
    final asked = <String, Set<String>>{};
    for (final p in d.probes.devices.values) {
      for (final e in p.ssidLast.entries) {
        if (e.value >= from && e.value <= until) asked.putIfAbsent(e.key, () => {}).add(p.mac);
      }
    }
    final nets = asked.entries.toList()..sort((x, y) => y.value.length.compareTo(x.value.length));
    out['probes'] = {
      'networks_asked_for': nets.length,
      'devices_asking': {for (final v in asked.values) ...v}.length,
      'top': [for (final e in nets.take(15)) {'ssid': e.key, 'devices': e.value.length}],
    };
  }
  if (a.granted('drones')) {
    final ds = m.drones.values.where((x) => x.last >= from && x.first <= until).toList()..sort((x, y) => y.last.compareTo(x.last));
    out['drones'] = {
      'count': ds.length,
      'list': [
        for (final x in ds.take(20))
          {
            if (x.serial.isNotEmpty) 'serial': x.serial,
            'mac': x.mac,
            if (x.maker.isNotEmpty) 'maker_model': x.maker,
            if (x.alias.isNotEmpty) 'alias': x.alias,
            'tag': x.tag,
            'first': reportTime(x.first),
            'last': reportTime(x.last),
            'reports': x.reports,
            'altitude_m': ?x.alt,
            if (a.loc && x.hasPos) 'last_position': {'lat': x.lat, 'lon': x.lon},
            if (a.loc && x.hasPilot) 'pilot_position': {'lat': x.plat, 'lon': x.plon},
          },
      ],
    };
  }
  if (a.granted('wardrive')) {
    final w = d.wardrive.devices.values.where((x) => x.first >= from && x.first <= until).toList();
    out['wardrive'] = {
      'new': w.length,
      'new_wifi': w.where((x) => x.isWifi).length,
      'new_ble': w.where((x) => x.kind == 'ble').length,
      'new_open_wifi': w.where((x) => x.open).length,
      'all_time': d.wardrive.devices.length,
    };
  }
  if (a.granted('sensors')) {
    final p = d.board.ctl.sensors;
    out['sensors'] = {
      if (p.unit.isNotEmpty) 'unit': p.unit,
      'readings': [for (final c in p.chips.values) {'chip': c.chip, 'values': c.vals}],
    };
  }
  if (a.granted('mesh')) {
    out['mesh'] = {
      'nodes': m.nodes.length,
      'online': m.nodesOnline,
      'offline': [for (final n in m.nodes.values) if (!n.online) n.label],
    };
  }
  final s = const JsonEncoder.withIndent(' ').convert(out);
  return a.loc ? s : hidePositions(s);
}

class McpReports extends ChangeNotifier {
  /// The app's reports (a test makes its own).
  static McpReports I = McpReports();

  ReportEvery every = ReportEvery.off;

  /// Every this many hours ...
  int hours = 6;

  /// ... or daily at this many minutes after midnight.
  int dailyAt = 8 * 60;

  /// The end of the last report's window (epoch seconds): the next one starts there.
  double last = 0;

  /// Newest first, the last [keep].
  final reports = <McpReport>[];
  static const keep = 60;
  bool running = false;

  /// The provider set up, the grants and the app's data, and a notification: main.dart wires them.
  LlmProvider? Function() provider = () => null;
  McpAccess Function() access = () => McpAccess.I;
  McpData? Function() data = () => null;
  void Function(String title, String body)? notify;
  double Function() clock = () => clockNow();

  SharedPreferences? _p;
  Timer? _tick;

  Future<void> load() async {
    final p = _p = await SharedPreferences.getInstance();
    every = ReportEvery.values.firstWhere((e) => e.name == p.getString('mcpReportEvery'), orElse: () => ReportEvery.off);
    hours = (p.getInt('mcpReportHours') ?? 6).clamp(1, 24);
    dailyAt = (p.getInt('mcpReportDaily') ?? 8 * 60).clamp(0, 24 * 60 - 1);
    last = p.getDouble('mcpReportLast') ?? 0;
    reports.clear();
    try {
      for (final r in jsonDecode(p.getString('mcpReports') ?? '[]') as List) {
        if (r is Map) reports.add(McpReport.fromJson(r.cast<String, dynamic>()));
      }
    } catch (_) {}
    notifyListeners();
  }

  Future<void> _save() async {
    final p = _p ??= await SharedPreferences.getInstance();
    await p.setString('mcpReportEvery', every.name);
    await p.setInt('mcpReportHours', hours);
    await p.setInt('mcpReportDaily', dailyAt);
    await p.setDouble('mcpReportLast', last);
    await p.setString('mcpReports', jsonEncode([for (final r in reports) r.toJson()]));
  }

  /// Checks once a minute whether a report is due.
  void start() => _tick ??= Timer.periodic(const Duration(minutes: 1), (_) => due());

  /// Sets how often; the first report then covers from now on.
  Future<void> setUp(ReportEvery e, {int? hours, int? dailyAt}) async {
    every = e;
    if (hours != null) this.hours = hours.clamp(1, 24);
    if (dailyAt != null) this.dailyAt = dailyAt.clamp(0, 24 * 60 - 1);
    if (e != ReportEvery.off) last = clock();
    await _save();
    notifyListeners();
  }

  /// When the next report is due (epoch seconds), or null while reports are off.
  double? get next {
    switch (every) {
      case ReportEvery.off:
        return null;
      case ReportEvery.hours:
        return (last > 0 ? last : clock()) + hours * 3600;
      case ReportEvery.daily:
        final after = DateTime.fromMillisecondsSinceEpoch(((last > 0 ? last : clock()) * 1000).round());
        var at = DateTime(after.year, after.month, after.day, dailyAt ~/ 60, dailyAt % 60);
        if (!at.isAfter(after)) at = DateTime(after.year, after.month, after.day + 1, dailyAt ~/ 60, dailyAt % 60);
        return at.millisecondsSinceEpoch / 1000;
    }
  }

  /// Writes the report that is due, if one is (and MCP is on with a provider set up; else it
  /// waits, and the window grows).
  Future<void> due() async {
    final n = next;
    if (n == null || running || clock() < n) return;
    if (!access().on || provider() == null || data() == null) return;
    await run();
  }

  /// Writes a report now, for the window since the last one (the first: the last day; at most a
  /// week); null when it could not even start.
  Future<McpReport?> run() async {
    if (running) return null;
    final a = access();
    final llm = provider();
    final d = data();
    if (!a.on || llm == null || d == null) return null;
    running = true;
    notifyListeners();
    final until = clock();
    final first = !reports.any((x) => !x.error);
    final from = math.max(first || last <= 0 ? until - 24 * 3600 : last, until - reportMaxWindowS);
    McpReport r;
    try {
      final reply = await llm.send(a.loc ? reportPrompt(a) : hidePositions(reportPrompt(a)), [UserTurn(reportInput(d, from, until))], const []);
      final text = tidy(reply.text);
      r = McpReport(at: until, from: from, until: until, text: text.isEmpty ? 'The model gave no report (${reply.stop}).' : text, model: llm.model, error: text.isEmpty);
    } catch (e) {
      r = McpReport(at: until, from: from, until: until, text: 'The report failed: $e', model: llm.model, error: true);
    }
    reports.insert(0, r);
    if (reports.length > keep) reports.removeRange(keep, reports.length);
    if (!r.error) last = until;
    running = false;
    await _save();
    notifyListeners();
    if (!r.error) notify?.call('MCP report', r.text.split('\n').firstWhere((l) => l.trim().isNotEmpty, orElse: () => 'A new report'));
    return r;
  }

  Future<void> remove(McpReport r) async {
    reports.remove(r);
    await _save();
    notifyListeners();
  }
}
