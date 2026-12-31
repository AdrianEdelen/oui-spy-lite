// What MCP may read and do, permissions style: MCP itself is a switch, and under it each grant
// is off until a person switches it on. The Recon keeps the same switches under the same keys,
// labels and defaults (SETTINGS > MCP), and it is the truth for the ones it keeps: they are
// read from it when it links (`mcp json`, or the `OK mcp ...` line of older firmware) and a
// change here is sent to it. What it does not keep (older firmware keeps only MCP, LOCATION and
// IRREVERSIBLE) stays the app's own. The app's MCP (the MCP tab over the app's data) obeys the
// same grants, and with LOCATION off every position is taken out of what a model is sent.
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'blue_modes.dart';

/// One grant: its key (as the Recon names it), its label and what it covers.
class McpGrant {
  const McpGrant(this.key, this.label, this.what, {this.ask = ''});
  final String key, label, what;

  /// Why switching it on asks first ('' when it does not).
  final String ask;
}

/// The grants, in the Recon's order. All off by default.
const mcpGrants = [
  McpGrant('devices', 'DEVICES', 'Detections: devices seen, alerts, probes, signatures, aliases'),
  McpGrant('drones', 'DRONES', 'Remote ID drones and pilots'),
  McpGrant('wardrive', 'WARDRIVE', 'Wardrive counts and sightings, FREEDRIVER\'s networks'),
  McpGrant('sensors', 'SENSORS', 'Grove / M5Stack sensor readings'),
  McpGrant(
    'loc',
    'LOCATION',
    'Positions (GPS, sightings, drones and pilots, mesh nodes, home). Off: every position is taken out of what the model is sent',
    ask: 'Positions go to the model you connect: where you, your nodes, the devices you saw and the drones and their pilots were.',
  ),
  McpGrant('mesh', 'MESH', 'Other mesh nodes: their status and actions on them'),
  McpGrant('files', 'CAPTURES', 'Pcap captures: list and pull'),
  McpGrant(
    'control',
    'CONTROL',
    'Change things: modes, wardrive on/off, screens, theme, identify, app actions',
    ask: 'The model can change things: modes, the wardriver, the screens, the theme, identify, and the app\'s own actions (names, muting).',
  ),
  McpGrant(
    'danger',
    'IRREVERSIBLE',
    'Wipe, firmware, the mesh key, forgetting phones, transmitting (SIGGEN START), joining open networks (FREEDRIVER\'s check)',
    ask:
        'The model can wipe nodes, flash firmware, change the mesh key, forget paired phones, put the Recon\'s C5 on the air (SIGGEN) '
        'and have it join the open networks around (FREEDRIVER\'s check), whenever it decides to.',
  ),
];

McpGrant grantOf(String key) => mcpGrants.firstWhere((g) => g.key == key);

/// Always readable while MCP is on, whatever is granted.
const mcpHealth = 'Device health: battery, modes, links, uptime';

/// Said when MCP is switched on, when a cloud provider is picked, and always in Settings > MCP.
const mcpDisclaimer =
    'MCP gives the AI you connect what you allow here. A cloud or enterprise AI service (Claude, ChatGPT, Gemini, Copilot and the '
    "like) sends it to the provider's servers, where it may be logged, kept or reviewed under their terms and your organisation's "
    'policies. For data that must stay on your own hardware, use a local model (Ollama).';

class McpAccess extends ChangeNotifier {
  /// The app's switches (a test makes its own).
  static McpAccess I = McpAccess();

  bool on = false;
  final grants = <String, bool>{for (final g in mcpGrants) g.key: false};

  /// A Recon linked on this phone (main.dart wires it): its switches are the truth.
  bool Function() reconHere = () => false;

  Board? _board;
  int _seen = -1; // the last of the Recon's MCP lines applied (ReconCtl.mcpGen)
  SharedPreferences? _p;

  /// MCP on and [key] granted.
  bool granted(String key) => on && (grants[key] ?? false);
  bool get loc => granted('loc');

  /// Every one of [keys] granted (none needed: MCP on).
  bool all(Iterable<String> keys) => on && keys.every((k) => grants[k] ?? false);

  Future<void> load() async {
    final p = _p = await SharedPreferences.getInstance();
    on = p.getBool('mcpOn') ?? false;
    for (final g in mcpGrants) {
      grants[g.key] = p.getBool('mcpGrant.${g.key}') ?? false;
    }
    notifyListeners();
  }

  Future<void> _save() async {
    final p = _p ??= await SharedPreferences.getInstance();
    await p.setBool('mcpOn', on);
    for (final e in grants.entries) {
      await p.setBool('mcpGrant.${e.key}', e.value);
    }
  }

  /// Follow [b]'s Recon: every MCP line it prints sets what it keeps here.
  void watch(Board b) {
    _board?.removeListener(_fromRecon);
    _board = b..addListener(_fromRecon);
    _seen = -1;
    _fromRecon();
  }

  void _fromRecon() {
    final c = _board?.ctl;
    if (c == null || c.mcpGen == _seen) return;
    _seen = c.mcpGen;
    var changed = false;
    // A Recon whose firmware has just started keeping every grant has never had them set: the
    // ones this app kept for it (all but MCP, LOCATION and IRREVERSIBLE, which older firmware kept
    // itself) go to it, once, instead of its all-off defaults replacing them here.
    final fresh = c.mcpFresh && c.mcpJson == true;
    if (fresh) {
      for (final g in mcpGrants) {
        if (g.key == 'loc' || g.key == 'danger') continue;
        if (grants[g.key] ?? false) unawaited(_board!.mcpGrant(g.key, true));
      }
    }
    for (final key in ['on', for (final g in mcpGrants) g.key]) {
      if (fresh && key != 'on' && key != 'loc' && key != 'danger') continue;
      final v = c.mcpReported(key);
      if (v == null || v == _value(key)) continue;
      _put(key, v);
      changed = true;
    }
    if (changed) {
      _save();
      notifyListeners();
    }
  }

  bool _value(String key) => key == 'on' ? on : (grants[key] ?? false);
  void _put(String key, bool v) => key == 'on' ? on = v : grants[key] = v;

  /// Where [key] is kept: on the Recon (linked, and its firmware keeps it) or in this app.
  bool onRecon(String key) => reconHere() && (_board?.ctl.mcpKeeps(key) ?? false);

  /// Sets 'on' or a grant: sent to the Recon when it keeps it (its answer is what stays), and
  /// kept here either way. The confirmations are the screen's to ask first.
  Future<void> set(String key, bool v) async {
    final b = _board;
    if (b != null && onRecon(key)) {
      if (key == 'on') {
        await b.mcpSet(v);
      } else {
        await b.mcpGrant(key, v);
      }
    }
    if (_value(key) != v) {
      _put(key, v);
      notifyListeners();
    }
    await _save();
  }
}

// ------------------------------------------------------------------ positions

final _keyed = RegExp(
  r'"([A-Za-z_]*(?:lat|lon|lng|latitude|longitude)[A-Za-z_]*)"\s*:\s*-?\d+(?:\.\d+)?(?:[eE][-+]?\d+)?',
  caseSensitive: false,
);
final _pair = RegExp(r'(?<![\w.])-?\d{1,2}\.\d{3,}\s*,\s*-?\d{1,3}\.\d{3,}(?![\w.])');
final _long = RegExp(r'(?<![\w.])-?\d{1,3}\.\d{5,}(?![\w])');

/// [s] with every position taken out (LOCATION off): a lat / lon value under its JSON key, a
/// pair of coordinates, and any number with 5 or more decimal places and at most 3 whole digits
/// (the Recon's own rule: nothing else it prints is that precise) read "[location off]".
String hidePositions(String s) => s
    .replaceAllMapped(_keyed, (m) => '"${m[1]}":"[location off]"')
    .replaceAll(_pair, '[location off]')
    .replaceAll(_long, '[location off]');

/// [v] (a tool's arguments, say) with every string in it through [hidePositions].
Object? hidePositionsIn(Object? v) => switch (v) {
  String s => hidePositions(s),
  Map m => {for (final e in m.entries) '${e.key}': hidePositionsIn(e.value)},
  List l => [for (final x in l) hidePositionsIn(x)],
  _ => v,
};
