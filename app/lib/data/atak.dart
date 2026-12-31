// ATAK: the mesh on ATAK's map, on this phone. Off until switched on (Settings > Connectors),
// and then nothing leaves the phone unless multicast is switched on too. The markers go as
// plain CoT, which any ATAK reads (the Play Store's too): UDP to 127.0.0.1:4242, ATAK's own
// input; multicast to the SA group 239.2.3.1:6969 leaves the phone over Wi-Fi, so it has its
// own switch, off by default. The uids are steady (ouispy-node-<id>, ouispy-drone-<mac>...),
// so a marker moves rather than doubles.
// The OUI-SPY ATAK plugin went on 2026-11-25 (the user: "we can lose that plugin, its not
// signed and won't work on standard atak"; "we still want atak compatibility"): its command
// receiver had to be open to every app, so any app could have muted the alerts.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'fpv.dart';
import 'lookup.dart';
import 'model.dart';
import 'wardrive.dart';

const atakLayers = ['nodes', 'drones', 'catches', 'fixes', 'fpv'];
const atakLayerNames = {
  'nodes': 'Nodes',
  'drones': 'Drones and pilots',
  'catches': 'Signature catches',
  'fixes': 'Triangulated fixes',
  'fpv': 'FPV locks',
};

const _everyS = 6; // a round of CoT this often
const localCot = ('127.0.0.1', 4242), mcastCot = ('239.2.3.1', 6969);

double _wall() => clockNow();

class Atak extends ChangeNotifier {
  Atak._();
  static final I = Atak._();
  static const _ch = MethodChannel('ouispy/atak');

  // ---- settings
  bool on = false;
  Set<String> layers = atakLayers.toSet();
  bool plainLocal = true; // CoT to ATAK on this phone, 127.0.0.1
  bool mcast = false; // and to the SA multicast group, off the phone: never on by default

  // ---- state
  List<String> atakPkgs = [];
  int sentCot = 0;
  double lastSent = 0;
  String error = '';

  Model? _m;
  Timer? _timer;
  /// The CoT socket, bound once: two rounds racing here share the one bind.
  Future<RawDatagramSocket>? _udp;

  bool get android => !kIsWeb && Platform.isAndroid;

  /// How it is going out right now, for the settings page.
  String get route {
    if (!on) return 'off';
    if (plainLocal || mcast) return 'cot';
    return 'idle';
  }

  Future<void> load(Model m) async {
    _m = m;
    final p = await SharedPreferences.getInstance();
    on = p.getBool('atakOn') ?? false;
    layers = (p.getStringList('atakLayers') ?? atakLayers).where(atakLayers.contains).toSet();
    plainLocal = p.getBool('atakPlainLocal') ?? true;
    mcast = p.getBool('atakMcast') ?? false;
    await probe();
    _apply();
  }

  Future<void> save() async {
    final p = await SharedPreferences.getInstance();
    await p.setBool('atakOn', on);
    await p.setStringList('atakLayers', [for (final l in atakLayers) if (layers.contains(l)) l]);
    await p.setBool('atakPlainLocal', plainLocal);
    await p.setBool('atakMcast', mcast);
    _apply();
    notifyListeners();
  }

  /// Which ATAK is installed.
  Future<void> probe() async {
    if (!android) return;
    try {
      final r = await _ch.invokeMapMethod<String, dynamic>('probe');
      atakPkgs = [for (final p in (r?['atak'] as List? ?? const [])) '$p'];
    } catch (_) {}
    notifyListeners();
  }

  void _apply() {
    if (on && _timer == null) {
      _timer = Timer.periodic(const Duration(seconds: _everyS), (_) => _tick());
      if (android) _ch.invokeMethod('service', {'on': true}).catchError((_) => null);
      Future.delayed(const Duration(milliseconds: 300), _tick);
    } else if (!on && _timer != null) {
      _timer?.cancel();
      _timer = null;
      if (android) _ch.invokeMethod('service', {'on': false}).catchError((_) => null);
      _udp?.then((s) => s.close(), onError: (_) {});
      _udp = null;
    }
  }

  // ------------------------------------------------------------ what goes out

  Future<void> _tick() async {
    final m = _m;
    if (!on || m == null) return;
    try {
      if (plainLocal || mcast) await _sendPlain(m);
      error = '';
    } catch (e) {
      error = '$e';
    }
    notifyListeners();
  }

  /// One layer's items: what its CoT says ([cotEvents]).
  List<Map<String, dynamic>> _items(Model m, String layer) {
    final now = m.now;
    switch (layer) {
      case 'nodes':
        return [
          for (final n in m.nodes.values)
            if (n.hasPos)
              {
                'uid': 'ouispy-node-${n.id}',
                'id': n.id,
                'name': m.nodeName(n.id),
                'role': n.role,
                'kind': n.kind,
                'fw': n.fw,
                'lat': n.lat,
                'lon': n.lon,
                'online': n.online,
                'silent': n.silent,
                'home': n.isHome,
                'gps': n.kind.contains('gps'),
                'rssi': n.rssi,
                'age': n.age.round(),
              },
        ];
      case 'catches':
        final out = <Map<String, dynamic>>[];
        for (final t in m.liveTargets) {
          if (t.triOk || now - t.last > targetLiveS || t.seen.isEmpty) continue;
          final best = t.seen.first;
          final n = m.nodes[best.node];
          if (n == null || !n.hasPos) continue;
          out.add({..._device(m, t), 'uid': 'ouispy-catch-${t.mac}', 'lat': n.lat, 'lon': n.lon, 'ce': _rangeM(best.rssi).round()});
          if (out.length >= 200) break;
        }
        return out;
      case 'fixes':
        final l = m.targets.values.where((t) => t.triOk && now - t.triTs < 1800).toList()..sort((a, b) => b.triTs.compareTo(a.triTs));
        return [
          for (final t in l.take(200))
            {
              ..._device(m, t),
              'uid': 'ouispy-tri-${t.mac}',
              'lat': t.triLat,
              'lon': t.triLon,
              'ce': t.triErr.round(),
              'rough': t.triRough,
              'ts': t.triTs,
              'n': t.seen.length,
            },
        ];
      case 'drones':
        final l = m.drones.values.where((d) => now - d.last < 120 && (d.hasPos || d.hasPilot)).toList()..sort((a, b) => b.last.compareTo(a.last));
        return [
          for (final d in l.take(50))
            {
              'uid': 'ouispy-drone-${d.mac}',
              'mac': d.mac,
              'label': d.label,
              'serial': d.serial,
              'op': d.op,
              'ua': d.ua,
              'maker': d.maker,
              'vendor': d.vendor,
              if (d.hasPos) 'lat': d.lat,
              if (d.hasPos) 'lon': d.lon,
              'alt': d.alt,
              'hagl': d.hagl,
              'spd': d.spd,
              'vspd': d.vspd,
              'hdg': d.hdg,
              'rssi': d.rssi,
              'node': d.closest.isEmpty ? '' : m.nodeName(d.closest),
              'last': d.last,
              'tag': d.tag,
              if (d.hasPilot) 'pilot': {'uid': 'ouispy-pilot-${d.mac}', 'lat': d.plat, 'lon': d.plon, 'dist': ?d.pilotDist},
            },
        ];
      case 'fpv':
        final wall = _wall();
        final fix = Wardrive.I.fix != null && wall - Wardrive.I.fixTs < 300 ? Wardrive.I.fix : null;
        return [
          for (final c in Fpv.I.contacts)
            if (wall - c.last < 120)
              () {
                final n = m.nodes[c.node];
                final at = n != null && n.hasPos ? (n.lat!, n.lon!) : (fix == null ? null : (fix.lat, fix.lon));
                return {
                  'uid': 'ouispy-fpv-${c.name}',
                  'ch': c.name,
                  'mhz': c.mhz,
                  'level': c.peak,
                  'node': c.node.isEmpty ? '' : m.nodeName(c.node),
                  'video': c.video,
                  'first': c.first,
                  'last': c.last,
                  'onair': c.onAir.round(),
                  if (at != null) 'lat': at.$1,
                  if (at != null) 'lon': at.$2,
                  'ce': 1000,
                };
              }(),
        ];
    }
    return const [];
  }

  Map<String, dynamic> _device(Model m, Target t) => {
    'mac': t.mac,
    'label': m.labelOf(t.mac, t.descr),
    'vendor': Lookup.I.vendor(t.mac) ?? '',
    'random': Lookup.randomMac(t.mac),
    'type': t.type,
    'dom': t.dom,
    'rssi': t.best,
    'node': t.seen.isEmpty ? '' : m.nodeName(t.seen.first.node),
    'seen': [for (final s in t.seen.take(8)) [m.nodeName(s.node), s.rssi, s.age.round()]],
    'hits': t.hits,
    'first': t.first,
    'last': t.last,
  };

  /// A rough "within" radius from signal strength, for a catch drawn at the node that heard it.
  static double _rangeM(int rssi) => math.pow(10, (-45 - rssi) / 25).toDouble().clamp(10, 400);

  // ------------------------------------------------------------ plain CoT

  Future<void> _sendPlain(Model m) async {
    final bind = _udp ??= RawDatagramSocket.bind(InternetAddress.anyIPv4, 0);
    final RawDatagramSocket u;
    try {
      u = await bind;
    } catch (_) {
      if (identical(_udp, bind)) _udp = null; // try again next tick
      rethrow;
    }
    final dest = [
      if (plainLocal) localCot,
      if (mcast) mcastCot,
    ];
    if (mcast) u.multicastHops = 1; // the local network only
    var n = 0;
    for (final l in atakLayers) {
      if (!layers.contains(l)) continue;
      for (final xml in cotEvents(l, _items(m, l))) {
        final b = utf8.encode(xml);
        var sent = false;
        for (final (h, p) in dest) {
          try {
            if (u.send(b, InternetAddress(h), p) > 0) sent = true;
          } catch (_) {}
        }
        if (sent) n++; // 0 bytes = not sent (buffer full, closed): not counted
      }
    }
    sentCot += n;
    lastSent = _wall();
  }
}

// ------------------------------------------------------------ CoT

String _iso(double t) => DateTime.fromMillisecondsSinceEpoch((t * 1000).round(), isUtc: true).toIso8601String();

String _esc(String s) => s
    .replaceAll('&', '&amp;')
    .replaceAll('<', '&lt;')
    .replaceAll('>', '&gt;')
    .replaceAll('"', '&quot;')
    .replaceAll("'", '&apos;')
    .replaceAll(RegExp(r'[\x00-\x08\x0B\x0C\x0E-\x1F]'), '');

String cot(
  String uid,
  String type,
  double lat,
  double lon,
  String callsign, {
  String how = 'm-g',
  double? hae,
  double? ce,
  int staleS = 90,
  String remarks = '',
  String extra = '',
  double? now,
}) {
  final t = now ?? _wall();
  return '<event version="2.0" uid="${_esc(uid)}" type="$type" how="$how" time="${_iso(t)}" start="${_iso(t)}" stale="${_iso(t + staleS)}">'
      '<point lat="$lat" lon="$lon" hae="${hae ?? 9999999.0}" ce="${ce ?? 9999999.0}" le="9999999.0"/>'
      '<detail><contact callsign="${_esc(callsign)}"/><remarks>${_esc(remarks)}</remarks>$extra</detail></event>';
}

String _join(List<String?> parts) => parts.where((p) => p != null && p.isNotEmpty).join('  ');

double? _n(Object? v) => v is num ? v.toDouble() : null;

/// The CoT for one layer's items.
List<String> cotEvents(String layer, List<Map<String, dynamic>> items, {double? now}) {
  final out = <String>[];
  for (final o in items) {
    final lat = _n(o['lat']), lon = _n(o['lon']);
    final uid = '${o['uid'] ?? ''}';
    switch (layer) {
      case 'nodes':
        if (lat == null || lon == null) continue;
        final online = o['online'] == true;
        out.add(
          cot(
            uid,
            'a-f-G-E-S',
            lat,
            lon,
            'OUI ${o['name']}${online ? '' : (o['silent'] == true ? ' (silent)' : ' (offline)')}',
            how: o['gps'] == true ? 'm-g' : 'h-e',
            staleS: 300,
            remarks: _join(['OUI-SPY ${o['kind']} ${o['role']}'.trim(), '${o['id']}', online ? 'online' : 'OFFLINE', if ('${o['fw']}'.isNotEmpty) 'fw ${o['fw']}']),
            now: now,
          ),
        );
      case 'catches':
      case 'fixes':
        if (lat == null || lon == null) continue;
        final fix = layer == 'fixes';
        final vendor = '${o['vendor'] ?? ''}';
        out.add(
          cot(
            uid,
            'a-u-G',
            lat,
            lon,
            '${fix ? 'FIX ' : ''}${o['label']}',
            how: fix ? 'm-p' : 'h-e',
            ce: _n(o['ce']),
            staleS: fix ? 600 : 120,
            remarks: _join([
              '${o['mac']}',
              vendor.isNotEmpty ? vendor : (o['random'] == true ? 'random MAC' : ''),
              '${o['dom'] ?? ''}'.toUpperCase(),
              if (o['rssi'] != null) '${o['rssi']} dBm',
              'heard by ${o['node']}',
              fix ? '${o['rough'] == true ? 'rough fix' : 'fix'} +/- ${o['ce']} m' : 'near ${o['node']}',
            ]),
            now: now,
          ),
        );
      case 'drones':
        final label = '${o['label']}';
        if (lat != null && lon != null) {
          final hdg = _n(o['hdg']), spd = _n(o['spd']);
          out.add(
            cot(
              uid,
              'a-u-A-M-H-Q',
              lat,
              lon,
              'UAS $label',
              hae: _n(o['alt']),
              remarks: _join([
                'Remote ID ${o['serial']}',
                '${o['maker'] ?? ''}',
                '${o['ua'] ?? ''}',
                if (o['rssi'] != null) '${o['rssi']} dBm',
                if ('${o['node']}'.isNotEmpty) 'via ${o['node']}',
              ]),
              // no heading, no track: course 0 would draw it flying north
              extra: hdg == null ? '' : '<track course="$hdg"${spd == null ? '' : ' speed="$spd"'}/>',
              now: now,
            ),
          );
        }
        final p = o['pilot'];
        if (p is Map && _n(p['lat']) != null && _n(p['lon']) != null) {
          out.add(
            cot(
              '${p['uid']}',
              'a-u-G',
              _n(p['lat'])!,
              _n(p['lon'])!,
              'PILOT $label',
              remarks: _join(['operator of $label', if (p['dist'] != null) '${p['dist']} m from it']),
              extra: '<link uid="${_esc(uid)}" type="a-u-A-M-H-Q" relation="p-p"/>',
              now: now,
            ),
          );
        }
      case 'fpv':
        if (lat == null || lon == null) continue;
        out.add(
          cot(
            uid,
            'a-u-A',
            lat,
            lon,
            'FPV ${o['ch']} ${o['mhz']}',
            how: 'h-e',
            ce: _n(o['ce']),
            staleS: 120,
            remarks: _join([
              '5.8 GHz analog video ${o['ch']} ${o['mhz']} MHz',
              o['video'] == true ? 'picture' : 'carrier',
              if ('${o['node']}'.isNotEmpty) 'heard at ${o['node']}',
              'transmitter within range of the receiver, not located',
            ]),
            now: now,
          ),
        );
    }
  }
  return out;
}
