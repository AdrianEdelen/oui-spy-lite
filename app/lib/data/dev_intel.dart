// What the app knows of one device, read from memory only (never the database), so a list
// drawn again with every line can show it. A detected device's comes from its record in the
// phone's store (MeshStore: every sighting's broadcast intel folded in), named with the
// offline lookup tables; a wardriven device's from its wardrive record (WdDevice), as its
// sheet reads it. The device page's "Over the air" rows on a board link (LocalMesh.device)
// are made here, and the Feed's wide rows on a desktop read the same, so a row never
// disagrees with the page.
import 'lookup.dart';
import 'wardrive.dart';

String _s(Object? v) => v == null ? '' : '$v';

int? _hex(Object? v) => int.tryParse('$v'.replaceFirst('0x', ''), radix: 16);

bool _on(Object? v) => v == true || v == 1;

/// A Wi-Fi standard as a person reads it ('ax' is Wi-Fi 6), as the wardrive sheet words it.
String wifiStd(String s) => switch (s) {
  'ax' => 'WiFi 6 (802.11ax)',
  'ac' => 'WiFi 5 (802.11ac)',
  'n' => 'WiFi 4 (802.11n)',
  _ => s,
};

/// A Wi-Fi channel's band ('' when it is not a Wi-Fi channel).
String wifiBand(int? ch) {
  if (ch == null || ch <= 0) return '';
  if (ch <= 14) return '2.4 GHz';
  if (ch >= 32 && ch <= 177) return '5 GHz';
  return '';
}

class DevIntel {
  DevIntel._(this.mac, this.dom);

  final String mac;

  /// 'wifi', 'ble', or a wardrive kind ('zigbee').
  final String dom;

  /// The device page's MAC vendor row: its prefix's registered maker, 'random address' or
  /// 'not registered'. [maker] is the maker alone ('' when none).
  String vendor = '', maker = '';

  /// Its address is random: locally administered, or the advert says so.
  bool random = false;

  /// What caught it and how (a detected device: the filter's description and kind).
  String type = '', descr = '';

  /// What it says: its broadcast names, the networks it is (SSID) and the ones it asks for.
  List<String> names = const [], ssids = const [], probes = const [];

  // Wi-Fi
  String band = '', sec = '', std = '', cc = '';
  int? ch, rate;
  bool wps = false, hidden = false;

  /// Its vendor IEs' owners (a wardriven access point: the chipset and its software).
  List<String> ies = const [];

  // Bluetooth
  List<String> companies = const [], services = const [];
  String appearance = '';
  int? tx;
  bool? connectable;

  // what the record has seen of it
  double first = 0, last = 0;
  int hits = 0;
  int? best;

  /// The nodes that heard it (ids).
  List<String> nodes = const [];

  /// The wardrives it was heard on (a wardriven device).
  int wardrives = 0;

  /// Its record's fields, for [rows].
  Map<String, dynamic> _rec = const {};
  Map<String, dynamic> _it = const {};

  bool get wifi => dom == 'wifi';

  /// A detected device from its store record [rec] ({first, last, hits, best, dom, type,
  /// descr, name, nodes, intel}). [info] is its latest advert (the model's target): what the
  /// record has not got (a record kept from the dashboard, with no broadcast intel) is taken
  /// from it; [rows] reads the record alone.
  static DevIntel record(String mac, Map<String, dynamic> rec, {Map<String, dynamic>? info}) {
    final it = (rec['intel'] as Map?)?.cast<String, dynamic>() ?? const <String, dynamic>{};
    final d = DevIntel._(mac, _s(rec['dom']))
      .._rec = rec
      .._it = it;
    final v = Lookup.I.vendor(mac);
    d.maker = v ?? '';
    d.random = v == null && (Lookup.randomMac(mac) || _on(it['rnd']) || _on(info?['rnd']));
    d.vendor = v ?? (Lookup.randomMac(mac) ? 'random address' : 'not registered');
    d.type = _s(rec['type']);
    d.descr = _s(rec['descr']);
    List<String> list(String k) => [for (final x in (it[k] as List? ?? const [])) _s(x)];
    d.names = list('names');
    d.ssids = list('ssids');
    d.probes = list('probes');
    // the latest advert where the record has none: its name, its network
    final i = info ?? const <String, dynamic>{};
    if (d.names.isEmpty && _s(i['name']).isNotEmpty) d.names = [_s(i['name'])];
    if (_s(i['ssid']).isNotEmpty && d.ssids.isEmpty && d.probes.isEmpty) {
      if (_s(i['frame']) == 'probe') {
        d.probes = [_s(i['ssid'])];
      } else {
        d.ssids = [_s(i['ssid'])];
      }
    }
    Object? latest(String k) => it[k] ?? i[k];
    d.sec = _s(latest('sec'));
    final ch = latest('ch');
    d.ch = ch is num ? ch.toInt() : int.tryParse(_s(ch));
    d.band = d.wifi ? wifiBand(d.ch) : '';
    d.std = _s(latest('phy'));
    d.cc = _s(latest('cc'));
    final rate = latest('rate');
    d.rate = rate is num ? rate.toInt() : null;
    d.wps = _on(latest('wps'));
    d.hidden = _on(latest('hidden'));
    final cids = (it['cids'] as List?) ?? [?i['cid']];
    d.companies = [for (final c in cids) Lookup.I.companyName(_hex(c) ?? -1) ?? '$c'];
    final app = latest('app');
    d.appearance = app is num ? (Lookup.I.appearanceName(app.toInt()) ?? '$app') : '';
    final uuids = (it['uuids'] as List?) ?? (i['uuids'] as List? ?? const []);
    d.services = [for (final u in uuids) Lookup.I.uuidName(_hex(u) ?? -1) ?? '$u'];
    final tx = latest('tx');
    d.tx = tx is num ? tx.toInt() : null;
    final conn = latest('conn');
    d.connectable = conn == null ? null : _on(conn);
    d.first = (rec['first'] as num?)?.toDouble() ?? 0;
    d.last = (rec['last'] as num?)?.toDouble() ?? 0;
    d.hits = (rec['hits'] as num?)?.toInt() ?? 0;
    d.best = (rec['best'] as num?)?.toInt();
    d.nodes = [for (final n in (rec['nodes'] as Map? ?? const {}).keys) '$n'];
    return d;
  }

  /// A wardriven device, from its record [w].
  static DevIntel wd(WdDevice w) {
    final d = DevIntel._(w.mac, w.isWifi ? 'wifi' : w.kind);
    d.maker = w.maker;
    d.random = w.rnd || Lookup.randomMac(w.mac);
    d.vendor = w.maker.isNotEmpty ? w.maker : (d.random ? 'random address' : 'not registered');
    if (w.isWifi) {
      d.ssids = [w.name.isEmpty ? '(hidden)' : w.name];
    } else if (w.name.isNotEmpty) {
      d.names = [w.name];
    }
    d.band = switch (w.band) {
      '2.4' => '2.4 GHz',
      '5' => '5 GHz',
      '6' => '6 GHz',
      _ => '',
    };
    d.sec = w.sec;
    d.ch = w.ch;
    d.std = w.std;
    d.cc = w.cc;
    d.rate = w.rate;
    d.wps = w.wps;
    d.hidden = w.hidden;
    d.ies = {for (final o in w.vend) Lookup.I.vendor(o) ?? o}.toList(); // each owner once (MediaTek owns two)
    if (w.mfr != null) d.companies = [Lookup.I.companyName(w.mfr!) ?? '0x${w.mfr!.toRadixString(16).padLeft(4, '0').toUpperCase()}'];
    if (w.app != null && w.app != 0) d.appearance = Lookup.I.appearanceName(w.app!) ?? '${w.app}';
    d.services = [for (final u in w.svc) Lookup.I.uuidName(int.tryParse(u, radix: 16) ?? -1) ?? u];
    d.tx = w.tx;
    d.first = w.first;
    d.last = w.last;
    d.hits = w.seen;
    d.best = w.rssi;
    d.nodes = w.by.isNotEmpty ? w.by.toList() : [for (final n in w.node.split(',')) if (n.trim().isNotEmpty) n.trim()];
    d.wardrives = w.sessions.length;
    return d;
  }

  /// The device page's "Over the air" rows on a board link ([label, value]), from the record
  /// alone; [nodeName] names a node.
  List<List<String>> rows(String Function(String id) nodeName) {
    final d = _rec, it = _it;
    final rows = <List<String>>[];
    void row(String k, Object? v) {
      final s = v is List ? v.join(', ') : _s(v);
      if (s.isNotEmpty) rows.add([k, s]);
    }

    final vendor = Lookup.I.vendor(mac);
    row('MAC vendor', vendor ?? (Lookup.randomMac(mac) ? 'random address' : 'not registered'));
    row('Broadcast name', it['names']);
    if (d['dom'] == 'wifi') {
      row('SSID', it['ssids']);
      row('Looks for', it['probes']);
      row('Security', it['sec']);
      row('Channel', it['ch']);
      row('Standard', it['phy']);
    } else {
      final cids = [for (final c in (it['cids'] as List? ?? const [])) Lookup.I.companyName(_hex(c) ?? -1) ?? '$c'];
      row('Company', cids);
      final app = it['app'];
      if (app is num) row('Appearance', Lookup.I.appearanceName(app.toInt()) ?? '$app');
      row('Services', [for (final u in (it['uuids'] as List? ?? const [])) Lookup.I.uuidName(_hex(u) ?? -1) ?? '$u']);
      row('TX power', it['tx'] is num ? '${it['tx']} dBm' : null);
    }
    row('Type', d['type']);
    row('Description', d['descr']);
    row('First seen', _clock(d['first']));
    row('Last seen', _clock(d['last']));
    row('Detections', d['hits']);
    row('Best signal', d['best'] is num ? '${d['best']} dBm' : null);
    row('Heard by', [for (final n in (d['nodes'] as Map? ?? const {}).keys) nodeName('$n')]);
    return rows;
  }

  /// Its first broadcast name, as the device page names it ('' when none).
  String get firstName => _s((_it['names'] as List?)?.firstOrNull);

  static String _clock(Object? ts) {
    if (ts is! num) return '';
    final t = DateTime.fromMillisecondsSinceEpoch((ts * 1000).round());
    String two(int v) => v.toString().padLeft(2, '0');
    return '${t.year}-${two(t.month)}-${two(t.day)} ${two(t.hour)}:${two(t.minute)}';
  }
}
