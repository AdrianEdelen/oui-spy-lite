// Intel on the MCP tab: the model says what a device the app saw is likely to be (its maker, the
// kind of device, and why it may matter, surveillance gear say) from everything the app knows
// of it, on request, and, when a person switches it on, by itself for each new notable device
// (an alert: new, or on the watch list). Needs DEVICES granted; positions are never sent. The
// notes are kept on the phone.
import 'dart:async';
import 'dart:collection';
import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'lookup.dart';
import 'mcp_app_tools.dart';
import 'mcp_chat.dart' show tidy;
import 'mcp_grants.dart';
import 'mcp_llm.dart';
import 'model.dart';

class IntelNote {
  IntelNote({required this.mac, required this.at, required this.text, this.model = '', this.error = false});
  factory IntelNote.fromJson(Map<String, dynamic> j) =>
      IntelNote(mac: '${j['mac'] ?? ''}', at: (j['at'] as num? ?? 0).toDouble(), text: '${j['text'] ?? ''}', model: '${j['model'] ?? ''}', error: j['error'] == true);
  final String mac, text, model;
  final double at;
  final bool error;
  Map<String, dynamic> toJson() => {'mac': mac, 'at': at, 'text': text, 'model': model, if (error) 'error': true};
}

/// The intel system prompt.
const intelPrompt =
    'You identify a radio device for a person who wants to know what is around them, from what the OUI SPY app knows of it: '
    'its MAC address and maker prefix, its advertised name and services, what a detector matched, how it was heard. Answer '
    'in four short plain-text lines, no emojis: "Maker:", "Likely:" (the kind of device), "Why it may matter:" (surveillance '
    'gear such as body cameras, licence plate readers, trackers or police radios, or why it is ordinary), and "Confidence:" '
    '(low, medium or high, and why). Only from the data and general knowledge of makers and identifiers; say when unsure. '
    'A randomised MAC hides its maker: say so.';

/// What the model is given about [mac]: everything the app knows of it but where it was.
String intelInput(McpData d, String mac) {
  final m = d.m;
  final t = m.targets[mac];
  final w = d.wardrive.devices.values.where((x) => x.mac == mac).toList();
  final p = d.probes.devices[mac];
  final alerts = [for (final a in m.alerts) if (a.det.mac == mac) a];
  final first = int.tryParse(mac.length >= 2 ? mac.substring(0, 2) : '', radix: 16) ?? 0;
  final out = <String, dynamic>{
    'mac': mac,
    'randomised_address': first & 2 != 0,
    if ((Lookup.I.vendor(mac) ?? '').isNotEmpty) 'maker_prefix': Lookup.I.vendor(mac),
    if (m.aliasOf(mac).isNotEmpty) 'person_named_it': m.aliasOf(mac),
    if (t != null) ...{
      if (t.name.isNotEmpty) 'advertised_name': t.name,
      if (t.type.isNotEmpty) 'type': t.type,
      if (t.dom.isNotEmpty) 'radio': t.dom,
      if (t.descr.isNotEmpty) 'detector_matched': t.descr,
      'times_heard': t.hits,
      'best_rssi': ?t.best,
      'heard_by_nodes': t.seen.length,
      if (t.info != null) 'advert': {for (final e in t.info!.entries) if (!e.key.contains('lat') && !e.key.contains('lon')) e.key: e.value},
    },
    if (alerts.isNotEmpty) 'alerts': [for (final a in alerts.take(3)) a.why],
    if (w.isNotEmpty)
      'wardrive': [
        for (final x in w.take(3))
          {
            'kind': x.kind,
            if (x.name.isNotEmpty) 'name': x.name,
            if (x.maker.isNotEmpty) 'maker': x.maker,
            if (x.sec.isNotEmpty) 'security': x.sec,
            'channel': ?x.ch,
            if (x.svc.isNotEmpty) 'services': x.svc,
            if (x.vend.isNotEmpty) 'vendor_tags': x.vend,
            'manufacturer_id': ?x.mfr,
            'appearance': ?x.app,
            if (x.rnd) 'random_address': true,
          },
      ],
    if (p != null) 'probes_for': (p.ssids.keys.toList()..sort()).take(20).toList(),
  };
  // never where it was: intel does not need it
  return hidePositions(const JsonEncoder.withIndent(' ').convert(out));
}

class McpIntel extends ChangeNotifier {
  /// The app's intel (a test makes its own).
  static McpIntel I = McpIntel();

  /// The notes, by MAC.
  final notes = <String, IntelNote>{};

  /// Enrich each new notable device (an alert) by itself.
  bool auto = false;

  /// MACs being enriched now, and waiting for it.
  final working = <String>{};
  final _queue = Queue<String>();

  /// The provider set up, the grants and the app's data: main.dart wires them.
  LlmProvider? Function() provider = () => null;
  McpAccess Function() access = () => McpAccess.I;
  McpData? Function() data = () => null;
  double Function() clock = () => clockNow();

  /// Automatic enrichment at most this often, and this many a day.
  static const autoGap = Duration(seconds: 20);
  static const autoPerDay = 40;
  final _autoAt = <double>[];

  SharedPreferences? _p;
  StreamSubscription<Alert>? _sub;
  static const keep = 400;

  Future<void> load() async {
    final p = _p = await SharedPreferences.getInstance();
    auto = p.getBool('mcpIntelAuto') ?? false;
    notes.clear();
    try {
      for (final n in jsonDecode(p.getString('mcpIntel') ?? '[]') as List) {
        if (n is Map) {
          final x = IntelNote.fromJson(n.cast<String, dynamic>());
          notes[x.mac] = x;
        }
      }
    } catch (_) {}
    notifyListeners();
  }

  Future<void> _save() async {
    final p = _p ??= await SharedPreferences.getInstance();
    final list = notes.values.toList()..sort((a, b) => b.at.compareTo(a.at));
    await p.setString('mcpIntel', jsonEncode([for (final n in list.take(keep)) n.toJson()]));
    await p.setBool('mcpIntelAuto', auto);
  }

  Future<void> setAuto(bool v) async {
    auto = v;
    await _save();
    notifyListeners();
  }

  /// Follows [m]'s alerts: each new notable device is enriched while [auto] is on.
  void watch(Model m) {
    _sub?.cancel();
    _sub = m.alertStream.listen((a) => autoEnrich(a.det.mac));
  }

  /// Ready to enrich: MCP on, DEVICES granted, a provider set up and the app's data here.
  bool get ready => access().granted('devices') && provider() != null && data() != null;

  /// Queues [mac] for enrichment by itself (auto on, none yet, within the rate).
  void autoEnrich(String mac) {
    mac = mac.toUpperCase();
    if (!auto || !ready || notes.containsKey(mac) || working.contains(mac) || _queue.contains(mac)) return;
    _queue.add(mac);
    _drain();
  }

  bool _draining = false;
  Future<void> _drain() async {
    if (_draining) return;
    _draining = true;
    try {
      while (_queue.isNotEmpty) {
        final now = clock();
        _autoAt.removeWhere((t) => now - t > 24 * 3600);
        if (_autoAt.length >= autoPerDay) {
          _queue.clear();
          break;
        }
        if (_autoAt.isNotEmpty && now - _autoAt.last < autoGap.inSeconds) {
          await Future<void>.delayed(Duration(milliseconds: ((autoGap.inSeconds - (now - _autoAt.last)) * 1000).round()));
          continue;
        }
        final mac = _queue.removeFirst();
        _autoAt.add(clock());
        await enrich(mac);
      }
    } finally {
      _draining = false;
    }
  }

  /// Asks the model about [mac]; its note (kept), or null when it could not ask.
  Future<IntelNote?> enrich(String mac) async {
    mac = mac.toUpperCase();
    final a = access();
    final llm = provider();
    final d = data();
    if (!a.granted('devices') || llm == null || d == null || working.contains(mac)) return null;
    working.add(mac);
    notifyListeners();
    IntelNote n;
    try {
      final r = await llm.send(intelPrompt, [UserTurn(intelInput(d, mac))], const []);
      final text = tidy(r.text);
      n = IntelNote(mac: mac, at: clock(), text: text.isEmpty ? 'The model gave no answer (${r.stop}).' : text, model: llm.model, error: text.isEmpty);
    } catch (e) {
      n = IntelNote(mac: mac, at: clock(), text: 'It failed: $e', model: llm.model, error: true);
    }
    notes[mac] = n;
    working.remove(mac);
    await _save();
    notifyListeners();
    return n;
  }

  Future<void> forget(String mac) async {
    notes.remove(mac.toUpperCase());
    await _save();
    notifyListeners();
  }

  @override
  void dispose() {
    _sub?.cancel();
    super.dispose();
  }
}
