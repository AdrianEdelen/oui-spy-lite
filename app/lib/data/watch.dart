// The Detections area: what to watch for. Rules are the nodes' own filter types (OUI,
// MAC, NAME, CID, SVC, PROBE, BEACON; home-dashboard/filters.py) plus VENDOR, a
// phone-only match on the registered maker. The phone alerts on every match (model.dart
// watcher), and the same rules install on OUI-SPY nodes as their filter list, so the
// nodes beep and flash for them too.
import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'apex.dart';
import 'lookup.dart';
import 'model.dart';

const filterTypes = ['OUI', 'MAC', 'NAME', 'CID', 'SVC', 'PROBE', 'BEACON', 'META', 'UUID', 'MFR', 'PFX', 'PAT'];
// the firmware's FilterType numbers (8-11 since the 2026-11 signature work)
const typeCode = {'OUI': 0, 'MAC': 1, 'CID': 2, 'SVC': 3, 'NAME': 4, 'META': 5, 'PROBE': 6, 'BEACON': 7, 'UUID': 8, 'MFR': 9, 'PFX': 10, 'PAT': 11};
const hexLen = {'OUI': 6, 'PROBE': 6, 'BEACON': 6, 'MAC': 12, 'CID': 4, 'SVC': 4, 'UUID': 32};

/// The longest identifier a node holds (FILTER_ID_MAX).
const filterIdMax = 40;
const typeLabel = {
  'OUI': 'BLE maker prefix',
  'MAC': 'Exact MAC',
  'NAME': 'BLE name contains',
  'CID': 'BLE company ID',
  'SVC': 'BLE service UUID',
  'PROBE': 'Wi-Fi probe prefix',
  'BEACON': 'Wi-Fi beacon prefix',
  'META': 'Meta composite',
  'UUID': 'BLE 128-bit service UUID',
  'MFR': 'BLE company data',
  'PFX': 'BLE name starts with',
  'PAT': 'BLE name pattern',
  'VENDOR': 'Maker name contains',
};

/// What to type for a rule of type [t].
String idHint(String t) => switch (t) {
  'MFR' => 'CCCC:HEX[/MASK], e.g. 004C:121910/FFFF18',
  'PAT' => '# hex digit, ? any char, * any run',
  'PFX' => 'Start of the name, e.g. "Flipper "',
  _ => hexLen.containsKey(t) ? '${hexLen[t]} hex digits' : 'Text, 1-$filterIdMax characters',
};

class Rule {
  Rule(this.t, this.id, this.d, {this.group = ''});
  final String t, id, d;
  final String group; // the library vendor it came from, if any

  Map<String, dynamic> toJson() => {'t': t, 'id': id, 'd': d, if (group.isNotEmpty) 'g': group};
  static Rule from(Map o) => Rule('${o['t']}', '${o['id']}', '${o['d'] ?? ''}', group: '${o['g'] ?? ''}');

  static final _bleTag = RegExp(r'\s*\((BLE|BLE OUI|Bluetooth)\)\s*$', caseSensitive: false);

  /// Its radio tag matching what it catches (tool/make_library.py does the same): a maker
  /// prefix is on both radios, so it carries none; a probe or beacon is Wi-Fi only.
  Rule get radioFixed {
    if (!_bleTag.hasMatch(d)) return this;
    if (t == 'OUI' || t == 'MAC') return Rule(t, id, d.replaceFirst(_bleTag, ''), group: group);
    if (t == 'PROBE' || t == 'BEACON') return Rule(t, id, '${d.replaceFirst(_bleTag, '')} (WiFi)', group: group);
    return this;
  }

  /// Catches Wi-Fi only (probe and beacon rules): never matched against a Bluetooth device.
  bool get wifiOnly => t == 'PROBE' || t == 'BEACON';

  /// Neutral: the same on both radios (a maker prefix or full MAC, a vendor name).
  bool get eitherRadio => t == 'OUI' || t == 'MAC' || t == 'VENDOR';

  /// The node can hold it (VENDOR is the phone's own).
  bool get forNodes => typeCode.containsKey(t);
  late final RegExp _apexPattern = Apex.pattern(t, id);
  bool localHit(bool wifi, String hex, String name) {
    if (t == 'WIFI-SET') return wifi && Apex.wifiHit(id, hex);
    if (id.isEmpty || name.isEmpty || !(t.endsWith('-GLOB') || t.endsWith('-WORD'))) return false;
    if ((wifi && t.startsWith('BLE-')) || (!wifi && t.startsWith('WIFI-'))) return false;
    return _apexPattern.hasMatch(name);
  }

  /// {t, id, d} as the firmware and the dashboard take it.
  Map<String, dynamic> get filter => {'t': t, 'id': id, 'd': d};

  /// Cleans a typed rule; null with a reason when it can't be one.
  static (Rule?, String?) parse(String t, String id, String d) {
    t = t.toUpperCase();
    var v = id.trim();
    if (hexLen.containsKey(t)) {
      v = v.replaceAll(RegExp(r'[:\-\s]'), '').toUpperCase();
      if ((t == 'CID' || t == 'SVC') && v.startsWith('0X')) v = v.substring(2);
      if (t == 'UUID') v = v.replaceAll('-', '');
      if (v.length != hexLen[t] || !RegExp(r'^[0-9A-F]+$').hasMatch(v)) return (null, '${typeLabel[t]} needs ${hexLen[t]} hex digits');
    } else if (t == 'MFR') {
      // CCCC:HEX[/MASK]: a company ID, the bytes after it, and an optional mask as long
      v = v.replaceAll(RegExp(r'\s'), '').toUpperCase();
      final m = RegExp(r'^([0-9A-F]{4}):((?:[0-9A-F]{2})+)(?:/((?:[0-9A-F]{2})+))?$').firstMatch(v);
      if (m == null || (m[3] != null && m[3]!.length != m[2]!.length) || v.length > filterIdMax) {
        return (null, 'Company data is CCCC:HEX or CCCC:HEX/MASK, e.g. 004C:121910/FFFF18');
      }
    } else if (v.isEmpty || v.length > (t == 'VENDOR' ? 48 : filterIdMax) || v.codeUnits.any((c) => c < 0x20 || c > 0x7E)) {
      return (null, '${typeLabel[t]} needs 1-${t == 'VENDOR' ? 48 : filterIdMax} plain characters');
    }
    final desc = String.fromCharCodes(d.codeUnits.where((c) => c >= 0x20 && c <= 0x7E));
    return (Rule(t, v, desc.length > 48 ? desc.substring(0, 48) : desc), null);
  }
}

class Vendor {
  Vendor(this.key, this.label, this.rows, this.meta);
  final String key, label;
  final List<Rule> rows;
  final Map<String, dynamic> meta;
}

/// Signals that only back up a vendor's OUI and never detect on their own (any advert can
/// carry the bytes: a TASER CID alone alerted on non-Axon devices). Axon is detected on its
/// OUI 00:25:DF; these show on a hit as corroboration (tool/make_library.py SUPPLEMENTARY).
const supplementary = <String, String>{
  'CID 034D': 'TASER International CID 0x034D (Axon)',
  'SVC FC81': 'Axon Enterprise service FC81',
  'SVC FE6B': 'Axon / TASER service FE6B',
  'SVC FE6C': 'Axon / TASER service FE6C',
};

/// The supplementary signals a device's advert carries (its CID and service UUIDs).
List<String> supportingSigns(Map<String, dynamic>? info) {
  if (info == null) return const [];
  final cid = '${info['cid'] ?? ''}'.toUpperCase().replaceFirst('0X', '');
  final keys = [if (cid.isNotEmpty) 'CID ${cid.padLeft(4, '0')}', for (final u in (info['uuids'] as List? ?? const [])) 'SVC ${'$u'.toUpperCase().replaceFirst('0X', '')}'];
  return [for (final k in keys) ?supplementary[k]];
}

class Watch extends ChangeNotifier {
  Watch._();
  static final I = Watch._();

  List<Rule> rules = [];
  /// Goes up whenever the rules change (the maps' flag cache keys on it).
  int ver = 0;
  List<Vendor> library = [];
  List<String> presets = [];
  SharedPreferences? _p;

  Future<void> load() async {
    _p = await SharedPreferences.getInstance();
    try {
      rules = [for (final r in jsonDecode(_p!.getString('watch') ?? '[]') as List) Rule.from(r as Map)];
      ver++;
      // supplementary signals never detect on their own: drop any an older build installed
      final n = rules.length;
      rules.removeWhere((r) => supplementary.containsKey('${r.t} ${r.id.toUpperCase()}'));
      // radio tags that read wrong ("AXON (BLE)" on a maker prefix) fixed on rules installed
      // before the library was: the nodes get the new wording when filters are next sent
      var fixed = false;
      for (var i = 0; i < rules.length; i++) {
        final f = rules[i].radioFixed;
        if (!identical(f, rules[i])) {
          rules[i] = f;
          fixed = true;
        }
      }
      if (rules.length != n || fixed) await _save();
    } catch (_) {}
    try {
      final j = jsonDecode(await rootBundle.loadString('assets/library.json')) as Map;
      presets = [for (final p in j['presets'] as List) '$p'];
      library = [
        for (final g in j['library'] as List)
          Vendor('${g['key']}', '${g['label']}', [for (final r in g['rows'] as List) Rule.from(r as Map)], ((g['meta'] as Map?) ?? const {}).cast<String, dynamic>()),
      ];
      await _renewOld();
      final apex = jsonDecode(await rootBundle.loadString('assets/apex.json')) as Map;
      Apex.load(apex);
      for (final g in apex['library'] as List) {
        library.add(Vendor(g['key'], g['label'], [for (final r in g['rows'] as List) Rule.from(r as Map)], (g['meta'] as Map).cast<String, dynamic>()));
      }
    } catch (_) {}
  }

  /// Families an older library put in with signatures that were wrong, by those signatures. The
  /// trackers: Find My under a 0x18 mask, which took AirPods for AirTags and an accessory for an
  /// iPhone; Tile's and Chipolo's identifiers that no source ties to a tracker's advert. Starlink:
  /// a SpaceX prefix no router is known to use.
  static const _old = <String, Set<String>>{
    'trackers': {'MFR 004C:121910/FFFF18', 'MFR 004C:121908/FFFF18', 'MFR 004C:121900/FFFF18', 'SVC FD84', 'CID 067C', 'SVC FE65', 'CID 08C3'},
    'starlink spacex': {'PROBE 002612', 'BEACON 002612'},
  };

  /// Families with some makers as probe and beacon rules only.
  static const _partWifi = {'police', 'drones'};

  /// The rules such a family put in become the library's own, once. So do those of a family an older
  /// library had as probe and beacon rules only, which a Recon does not match: it has the maker
  /// prefixes too now. That is looked for only once ('watch_wifi'), so a prefix deleted later stays
  /// deleted. The nodes get them when filters are next sent.
  Future<void> _renewOld() async {
    final wifi = !(_p!.getBool('watch_wifi') ?? false);
    var renewed = false;
    for (final v in library) {
      final mine = rules.where((r) => r.group == v.key);
      if (mine.isEmpty) continue;
      final wrong = _old[v.key];
      final old = (wrong != null && mine.any((r) => wrong.contains('${r.t} ${r.id.toUpperCase()}'))) ||
          (wifi && (mine.every((r) => r.wifiOnly) || (_partWifi.contains(v.key) && mine.any((r) => r.wifiOnly))) && !v.rows.every((r) => r.wifiOnly));
      if (!old) continue;
      rules.removeWhere((r) => r.group == v.key);
      for (final r in v.rows) {
        if (!has(r)) rules.add(Rule(r.t, r.id, r.d, group: v.key));
      }
      renewed = true;
    }
    if (renewed) await _save();
    if (wifi) await _p!.setBool('watch_wifi', true);
  }

  Future<void> _save() async {
    ver++;
    await _p?.setString('watch', jsonEncode([for (final r in rules) r.toJson()]));
    notifyListeners();
  }

  int _indexedVer = -1;
  List<Rule>? _indexedRules;
  final _keys = <(String, String)>{};
  bool has(Rule r) {
    if (_indexedVer != ver || !identical(_indexedRules, rules) || _keys.length != rules.length) {
      _keys..clear()..addAll(rules.map((x) => (x.t, x.id.toUpperCase())));
      _indexedVer = ver;
      _indexedRules = rules;
    }
    return _keys.contains((r.t, r.id.toUpperCase()));
  }

  Future<void> add(Iterable<Rule> rs) async {
    final seen = {for (final x in rules) (x.t, x.id.toUpperCase())};
    for (final r in rs) {
      if (seen.add((r.t, r.id.toUpperCase()))) rules.add(r);
    }
    await _save();
  }

  Future<void> remove(Iterable<Rule> rs) async {
    for (final r in rs) {
      rules.removeWhere((x) => x.t == r.t && x.id.toUpperCase() == r.id.toUpperCase());
    }
    await _save();
  }

  /// How much of a vendor is on the list: 0 none, 1 some, 2 all.
  int vendorState(Vendor v) {
    final n = v.rows.where(has).length;
    return n == 0 ? 0 : (n == v.rows.length ? 2 : 1);
  }

  /// The label of the first rule a detection matches, or null.
  String? match(Det d, Target? t) {
    if (rules.isEmpty) return null;
    final hex = d.mac.replaceAll(':', '').toUpperCase();
    final name = '${t?.name ?? ''} ${d.name} ${d.descr}'.toLowerCase();
    final info = t?.info ?? const {};
    String? vendor, either;
    final ble = d.dom == 'ble';
    for (final r in rules) {
      if (ble && r.wifiOnly) continue;
      if (r.t.startsWith('WIFI-') && d.dom != 'wifi') continue;
      if (r.t.startsWith('BLE-') && !ble) continue;
      final id = r.id.toUpperCase();
      final hit = switch (r.t) {
        'MAC' => hex == id,
        'OUI' || 'PROBE' || 'BEACON' => hex.startsWith(id),
        'NAME' => name.contains(r.id.toLowerCase()),
        'VENDOR' => (vendor ??= (Lookup.I.vendor(d.mac) ?? '').toLowerCase()).contains(r.id.toLowerCase()),
        'CID' => '${info['cid'] ?? ''}'.isNotEmpty && '${info['cid'] ?? ''}'.toUpperCase().replaceFirst('0X', '').padLeft(4, '0') == id,
        'SVC' => [for (final u in (info['uuids'] as List? ?? const [])) '$u'.toUpperCase().replaceFirst('0X', '')].contains(id),
        'PFX' => (t?.name ?? d.name).toLowerCase().startsWith(r.id.toLowerCase()),
        // what the phone can't see in a detection (the advert's bytes): the node's own match
        'UUID' when r.group.startsWith('apex-') =>
          (info['uuids'] as List? ?? const []).any((u) => '$u'.toUpperCase().replaceAll('-', '') == id.replaceAll('-', '')) ||
          (r.d.isNotEmpty && d.descr.toLowerCase() == r.d.toLowerCase()),
        'UUID' || 'MFR' || 'PAT' || 'META' => d.descr.toLowerCase().contains(r.d.toLowerCase()) && r.d.isNotEmpty,
        _ => r.localHit(!ble, hex, (t?.name ?? '').isEmpty ? d.name : t!.name),
      };
      if (!hit) continue;
      final why = r.d.isNotEmpty ? r.d : '${typeLabel[r.t]} ${r.id}';
      // a rule for this radio wins over a maker prefix that fits both
      if (r.eitherRadio) {
        either ??= why;
        continue;
      }
      return why;
    }
    return either;
  }
}

/// The label of the first rule a wardriven device matches, or null: what the phone can see
/// of it (MAC, name, maker, company ID, service UUIDs). [mfr] is the BLE company ID.
String? matchWdRules(List<Rule> rules, {required String mac, String name = '', String maker = '', int? mfr, List<String> svc = const [], bool wifi = true}) {
  if (rules.isEmpty) return null;
  final hex = mac.replaceAll(':', '').toUpperCase();
  final nm = name.toLowerCase();
  String? vendor;
  final cid = mfr == null ? '' : mfr.toRadixString(16).toUpperCase().padLeft(4, '0');
  final svcs = [for (final u in svc) u.toUpperCase().replaceFirst('0X', '')];
  String? either;
  for (final r in rules) {
    if (!wifi && r.wifiOnly) continue;
    final id = r.id.toUpperCase();
    final hit = switch (r.t) {
      'MAC' => hex == id,
      'OUI' || 'PROBE' || 'BEACON' => hex.startsWith(id),
      'NAME' => nm.isNotEmpty && nm.contains(r.id.toLowerCase()),
      'PFX' => nm.isNotEmpty && nm.startsWith(r.id.toLowerCase()),
      'VENDOR' => (vendor ??= (maker.isNotEmpty ? maker : (Lookup.I.vendor(mac) ?? '')).toLowerCase()).contains(r.id.toLowerCase()),
      'CID' => cid.isNotEmpty && cid == id.replaceFirst('0X', '').padLeft(4, '0'),
      'SVC' || 'UUID' => svcs.contains(id.replaceFirst('0X', '')),
      _ => r.localHit(wifi, hex, name),
    };
    if (!hit) continue;
    final why = r.d.isNotEmpty ? r.d : '${typeLabel[r.t]} ${r.id}';
    // a rule for this radio wins over a maker prefix that fits both
    if (r.eitherRadio) {
      either ??= why;
      continue;
    }
    return why;
  }
  return either;
}

/// The firmware's filter record: u8 type, u8 flags (bit0 full MAC), u8 idLen, u8 descLen, id, desc.
Uint8List encodeFilters(List<Map<String, dynamic>> fs) {
  final b = BytesBuilder();
  final seen = <String>{};
  for (final f in fs) {
    final t = '${f['t']}'.toUpperCase();
    final id = '${f['id']}';
    if (!typeCode.containsKey(t) || !seen.add('$t|${id.toUpperCase()}')) continue;
    // an id is printable ASCII on the node (it refuses anything else); a description is
    // whatever bytes >= 0x20 it holds (UTF-8 from the portal), cut at 48 bytes as the
    // node cuts it for its CRC, so a non-ASCII description read back still matches
    final ib = [
      for (final c in id.codeUnits)
        if (c >= 0x20 && c <= 0x7E) c,
    ];
    if (ib.isEmpty) continue; // the node skips an empty id in its CRC too
    final dbAll = utf8.encode('${f['d'] ?? ''}'.replaceAll(RegExp(r'[\x00-\x1F]'), ''));
    final db = dbAll.length > 48 ? dbAll.sublist(0, 48) : dbAll;
    b.add([typeCode[t]!, t == 'MAC' ? 1 : 0, ib.length, db.length, ...ib, ...db]);
  }
  return b.toBytes();
}
