// A node's signatures. The user, 2026-12-08: "filters per node vs detections is confusing", and
// "if we are doing the recon, detectoin signatures ARE the filters". What a node's Detector detects
// for is its signatures, wherever the app shows them. The firmware and the mesh call each one a
// filter (FilterType, `filters`, RFL, mfbegin...); the screens never do.
//
// Here: the one preset list, which presets each way of reaching a node can put on it and why not,
// the signature types in words and which types each Detector can use, and which of a node's
// signatures caught one of its detections.
import 'lookup.dart';

/// Every preset a Detector knows, by the name the firmware and the mesh give it, with its name on
/// the screens: one list for every page.
const allPresets = <(String, String)>[
  ('flock', 'Flock / ALPR'),
  ('axon', 'Axon'),
  ('meta', 'Meta glasses'),
  ('ipro', 'I-PRO'),
  ('verkada', 'Verkada'),
  ('trackers', 'Trackers'),
  ('flipper', 'Flipper'),
  ('police', 'Police gear'),
  ('drones', 'Drones'),
  ('wearables', 'Wearable cams'),
  ('vehicles', 'Vehicles'),
  ('meshtastic', 'Meshtastic'),
];

/// A preset's name on the screens.
String presetName(String id) => allPresets.where((p) => p.$1 == id).firstOrNull?.$2 ?? id;

/// The presets a Detector on the Recon's firmware has (a Recon, or an OUI SPY on its build:
/// det_presets.h k_rbPresets, switched on and off with `det preset`). Every one but Verkada, whose
/// cameras are Wi-Fi beacons only (presetOn: "nothing over BLE").
const unifiedPresetIds = ['flock', 'axon', 'meta', 'ipro', 'trackers', 'flipper', 'police', 'drones', 'wearables', 'vehicles', 'meshtastic'];

/// Canonical OUI-SPY Lite preset chip list (single owner shared by Settings and Signatures).
const litePresets = <(String, String)>[
  ('flock', 'Flock / ALPR'),
  ('police', 'Police'),
  ('axon', 'Axon'),
  ('meta', 'Meta glasses'),
  ('wearables', 'Wearables'),
  ('trackers', 'Trackers'),
  ('drones', 'Drones'),
  ('flipper', 'Flipper'),
  ('vehicles', 'Vehicles'),
];

/// The presets the mesh carries, by number (MESH_CMD_PRESET: rb_mesh.cpp PRESET_NAMES, the older
/// detector firmware's PRESETS). No Meshtastic.
const meshPresetIds = ['axon', 'meta', 'ipro', 'verkada', 'trackers', 'flipper', 'police', 'drones', 'wearables', 'vehicles'];

/// What a home on the Recon's firmware relays (`rpreset`: its own names table): the first four.
const unifiedHomePresetIds = ['axon', 'meta', 'ipro', 'verkada'];

/// One preset as it stands for one node: it can go on, or [why] it cannot.
class PresetOffer {
  const PresetOffer(this.id, this.name, {this.why = ''});
  final String id, name;

  /// Why it cannot go on this node, '' when it can.
  final String why;
  bool get ok => why.isEmpty;
}

/// Verkada on the Recon's firmware.
const presetWhyWifiOnly = 'Wi-Fi beacon cameras, which this Detector does not match';

/// Meshtastic on the older detector firmware.
const presetWhyOld = 'not on the older detector firmware';

/// Meshtastic over the mesh.
const presetWhyMesh = 'the mesh does not carry it, so switch it on with the node on the phone';

/// What a home on the Recon's firmware cannot relay; [home] is its name.
String presetWhyHome(String home) => '$home sends only Axon, Meta glasses, I-PRO and Verkada over the mesh';

/// Every preset for one node, with whether it can go on and why not.
/// - [unified]: the node runs the Recon's firmware (a Recon, an OUI SPY on its build); else the
///   older detector firmware.
/// - [onPhone]: it is the board on the phone's own link, which takes presets on its console.
/// - Else they go over the mesh through the home. [homeUnified]: the home runs the Recon's
///   firmware; [home] is its name.
List<PresetOffer> presetOffers({required bool unified, required bool onPhone, required bool homeUnified, String home = 'The home'}) => [
  for (final (id, name) in allPresets)
    PresetOffer(
      id,
      name,
      why: unified && id == 'verkada'
          ? presetWhyWifiOnly
          : !unified && id == 'meshtastic'
          ? presetWhyOld
          : !onPhone && id == 'meshtastic'
          ? presetWhyMesh
          : !onPhone && homeUnified && !unifiedHomePresetIds.contains(id)
          ? presetWhyHome(home)
          : '',
    ),
];

/// The greyed presets of [offers], one line for each reason: "Trackers, Flipper: why".
List<String> presetWhyLines(List<PresetOffer> offers) {
  final by = <String, List<String>>{};
  for (final o in offers) {
    if (!o.ok) by.putIfAbsent(o.why, () => []).add(o.name);
  }
  return [for (final e in by.entries) '${e.value.join(', ')}: ${e.key}.'];
}

/// The signature types a node's Detector takes, in the add form's order, as the form names them.
const sigTypes = <(String, String)>[
  ('OUI', 'Maker prefix'),
  ('MAC', 'Exact address'),
  ('NAME', 'Name contains'),
  ('PFX', 'Name starts with'),
  ('PAT', 'Name pattern'),
  ('CID', 'Company ID'),
  ('MFR', 'Company data'),
  ('SVC', 'Service UUID'),
  ('UUID', '128-bit service UUID'),
  ('PROBE', 'Wi-Fi probe prefix'),
  ('BEACON', 'Wi-Fi beacon prefix'),
];

/// A signature type in words for the middle of a line ("maker prefix").
String sigTypeWords(String t) {
  final u = t.toUpperCase();
  if (u == 'META') return 'Meta composite';
  final w = sigTypes.where((s) => s.$1 == u).firstOrNull?.$2;
  if (w == null) return u;
  return w.startsWith('Wi-Fi') ? w : w[0].toLowerCase() + w.substring(1);
}

/// Why a node of [kind] (FleetNode.kind: 'recon', 'OUI SPY', 'detector') cannot take signatures
/// of type [t], '' when it can. The Recon's firmware matches no Wi-Fi beacon or probe prefix: its
/// Wi-Fi chip (the C5) takes the Detector's maker prefixes and exact addresses for Wi-Fi gear and
/// its name signatures for network names, a name that contains one (3 to 32 characters;
/// c5_coscan.cpp). An OUI SPY hears Bluetooth only.
String sigTypeWhy(String kind, String t) {
  if (t != 'PROBE' && t != 'BEACON') return '';
  return switch (kind) {
    'OUI SPY' => 'an OUI SPY hears Bluetooth only',
    'recon' => 'a Recon matches Wi-Fi network names with "Name contains", and Wi-Fi gear by maker prefix',
    _ => '',
  };
}

int? _hex(String s) => int.tryParse(s.trim().replaceFirst(RegExp('^0[xX]'), ''), radix: 16);

String _pairs(String hex) => [for (var i = 0; i + 1 < hex.length; i += 2) hex.substring(i, i + 2)].join(':');

/// A signature's id as people read it: an address or prefix in pairs, a company ID or service with
/// the name the offline tables give it, a name in quotes.
String sigIdText(String t, String id) {
  final u = t.toUpperCase(), s = id.trim();
  final hex = s.replaceAll(RegExp('[^0-9A-Fa-f]'), '').toUpperCase();
  switch (u) {
    case 'OUI' || 'MAC' || 'PROBE' || 'BEACON':
      return hex.length == s.replaceAll(RegExp('[:-]'), '').length && hex.length.isEven ? _pairs(hex) : s;
    case 'CID':
      final who = Lookup.I.companyName(_hex(s) ?? -1);
      return '0x${s.toUpperCase().replaceFirst('0X', '')}${who == null ? '' : ' ($who)'}';
    case 'SVC':
      final who = Lookup.I.uuidName(_hex(s.split(':').first) ?? -1);
      return '${s.toUpperCase()}${who == null ? '' : ' ($who)'}';
    case 'MFR':
      final who = Lookup.I.companyName(_hex(s.split(':').first) ?? -1);
      return '${s.toUpperCase()}${who == null ? '' : ' ($who)'}';
    case 'NAME' || 'PFX':
      return '"$s"';
    case 'UUID':
      // the usual 8-4-4-4-12 form; a zero-width space after each dash lets a narrow row wrap
      // there (a line may not break after a dash before a digit, so it broke mid-group)
      return hex.length == 32 && hex.length == s.replaceAll('-', '').length
          ? [hex.substring(0, 8), hex.substring(8, 12), hex.substring(12, 16), hex.substring(16, 20), hex.substring(20)].join('-\u200B')
          : s;
    default:
      return s;
  }
}

/// A signature in words, its type and its id: "maker prefix 00:25:DF".
String sigText(Map<String, dynamic> sig) => '${sigTypeWords('${sig['t'] ?? ''}')} ${sigIdText('${sig['t'] ?? ''}', '${sig['id'] ?? ''}')}';

/// A signature's name: its description, else its type and id in words.
String sigName(Map<String, dynamic> sig) {
  final d = '${sig['d'] ?? ''}'.trim();
  return d.isNotEmpty ? d : sigText(sig);
}

const _hexTypes = {'OUI', 'MAC', 'CID', 'SVC', 'UUID', 'MFR', 'PROBE', 'BEACON'};

String _norm(String t, String s) => _hexTypes.contains(t) ? s.replaceAll(RegExp('[^0-9A-Fa-f]'), '').toUpperCase() : s.trim().toLowerCase();

/// Whether signature [sig] ({t, id}) is the one that caught a detection of [type] on [match], as
/// a board reports them (its DET line's type and match). The match can be cut short (the mesh
/// carries 17 characters of company data or a UUID), so one is the other's start.
bool sigCaught(Map<String, dynamic> sig, String type, String match) {
  final t = type.toUpperCase();
  if ('${sig['t'] ?? ''}'.toUpperCase() != t) return false;
  final a = _norm(t, '${sig['id'] ?? ''}'), b = _norm(t, match);
  if (a.length < 2 || b.length < 2) return false;
  return a.startsWith(b) || b.startsWith(a);
}

/// The signature in [sigs] that caught a detection of [type] on [match], or null.
Map<String, dynamic>? sigOf(Iterable<Map<String, dynamic>> sigs, String type, String match) {
  for (final s in sigs) {
    if (sigCaught(s, type, match)) return s;
  }
  return null;
}
