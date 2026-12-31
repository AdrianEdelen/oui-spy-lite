// The phone's own Meshtastic link: a Meshtastic radio over Bluetooth (meshtastic_ble.dart)
// as the phone's way to the OUI-SPY mesh when there is no Wi-Fi or USB, the same field
// link a Tab5 runs through its Grove radio (home-dashboard/mtastic.py, the home end):
//
//   phone -> home  OSM1 H <node> lora|wifi     hello: here, and whether it needs airtime
//                  OSM1 P <node> <lat> <lon> <acc>   where the phone is
//                  OSM2 B<base64>              its own node's catches (USB / BLE), 12 a message
//   home -> phone  OSM1 S <on>/<all> <d24> <id>:<up>:<rssi>,...   the fleet, every minute
//                  OSM2 B<base64>              the home's catches
//                  OUI-SPY ...                 the dashboard's alerts
//
// Only on a private channel (a key of its own, never the public default), one message per
// 15 s at most: LoRa airtime is shared by every radio in range. While the phone has the
// dashboard (Wi-Fi) it says so and sends nothing else, and the home sends it nothing.
import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:flutter/foundation.dart';
import 'package:geolocator/geolocator.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'gps_keep.dart' show gpsRefused, gpsSettings, locationServiceOn;
import 'meshtastic_ble.dart';
import 'model.dart';

const mtGapS = 15.0, mtHelloS = 300.0, mtPosS = 120.0, mtPosMoveM = 50.0;
const mtRec = 12, mtBatch = 12;

/// One parsed OSM1 S summary: on/all, today's catches, and each node's up and signal.
class MtSummary {
  MtSummary(this.on, this.all, this.day, this.nodes, this.ts);
  final int on, all, day;
  final List<(String, bool, int)> nodes;
  final double ts;
}

MtSummary? parseSummary(String text, double now) {
  final m = RegExp(r'^OSM1 S (\d+)/(\d+) (\d+) ?(.*)$').firstMatch(text.trim());
  if (m == null) return null;
  final nodes = <(String, bool, int)>[];
  for (final tok in m[4]!.split(',')) {
    final p = tok.split(':');
    if (p.length < 2 || !RegExp(r'^[0-9A-Fa-f]{6}$').hasMatch(p[0])) continue;
    nodes.add((p[0].toUpperCase(), p[1] == '1', p.length > 2 ? int.tryParse(p[2]) ?? 0 : 0));
  }
  return MtSummary(int.parse(m[1]!), int.parse(m[2]!), int.parse(m[3]!), nodes, now);
}

/// OSM2 B records: mac[6], node[3], rssi i8, flags (bit0 wifi, bit1 new), age s.
List<Map<String, dynamic>> parseBatch(String b64, double now) {
  final Uint8List raw;
  try {
    raw = base64.decode(b64.trim());
  } catch (_) {
    return const [];
  }
  String h(List<int> b, [String sep = '']) => b.map((x) => x.toRadixString(16).padLeft(2, '0').toUpperCase()).join(sep);
  return [
    for (var k = 0; k + mtRec <= raw.length; k += mtRec)
      {
        'mac': h(raw.sublist(k, k + 6), ':'),
        'node': h(raw.sublist(k + 6, k + 9)),
        'rssi': raw[k + 9].toSigned(8),
        'dom': raw[k + 10] & 1 != 0 ? 'wifi' : 'ble',
        'is_new': raw[k + 10] & 2 != 0,
        'ts': now - raw[k + 11],
      },
  ];
}

String encodeBatch(List<(String mac, String node, int rssi, bool wifi, bool isNew, int age)> recs) {
  final b = BytesBuilder();
  List<int> hex(String s) => [for (var i = 0; i + 1 < s.length; i += 2) int.parse(s.substring(i, i + 2), radix: 16)];
  for (final r in recs) {
    final mac = hex(r.$1.replaceAll(':', '')), node = hex(r.$2);
    if (mac.length != 6 || node.length != 3) continue;
    b
      ..add(mac)
      ..add(node)
      ..addByte(r.$3.clamp(-128, 127) & 0xFF)
      ..addByte((r.$4 ? 1 : 0) | (r.$5 ? 2 : 0))
      ..addByte(r.$6.clamp(0, 255));
  }
  return 'OSM2 B${base64.encode(b.toBytes())}';
}

class MeshLink extends ChangeNotifier {
  MeshLink._();
  static final I = MeshLink._();

  late Model m;
  SharedPreferences? _p;
  bool enabled = false;
  String radioId = '', radioName = '';
  int? channelPick; // the channel picked, or null: the first private one
  String nodeName = 'PHONE'; // how the home shows this end

  MtRadio? radio;
  String state = 'off'; // off | connecting | ready | error
  String error = '';
  String stage = ''; // what a connect is doing now
  int sent = 0, heard = 0;
  MtSummary? summary;
  double lastTx = 0, _helloAt = 0, _posAt = 0;
  double _posTry = -1e9; // the last try that came to nothing (location off, no fix)
  double? _posLat, _posLon;
  final inbox = <(double, String, String)>[]; // ts, from, text
  final _outbox = <String>[];
  final _queue = <(String, String, int, bool, bool, double)>[]; // our own catches waiting
  final _seen = <String, double>{};
  int _lastEvents = 0;
  bool? _wasWifi;
  bool _stepping = false;
  int _gen = 0; // bumped by each connect and each full disconnect: a stale connect gives up
  Timer? _tick;
  StreamSubscription<MtText>? _texts;
  StreamSubscription<bool>? _st;

  double get _now => clockNow();
  MtChannel? get channel {
    final r = radio;
    if (r == null) return null;
    final priv = r.channels.values.where((c) => c.role != 0 && c.private).toList()..sort((a, b) => a.index.compareTo(b.index));
    if (channelPick != null) return priv.where((c) => c.index == channelPick).firstOrNull;
    return priv.firstOrNull;
  }

  List<MtChannel> get privateChannels => [
    for (final c in (radio?.channels.values ?? const <MtChannel>[]))
      if (c.role != 0 && c.private) c,
  ]..sort((a, b) => a.index.compareTo(b.index));

  Future<void> init(Model model) async {
    m = model;
    _p = await SharedPreferences.getInstance();
    enabled = _p!.getBool('mt_on') ?? false;
    radioId = _p!.getString('mt_radio') ?? '';
    radioName = _p!.getString('mt_radio_name') ?? '';
    channelPick = _p!.getInt('mt_channel');
    nodeName = _p!.getString('mt_node') ?? 'PHONE';
    m.addListener(_onModel);
    if (enabled && radioId.isNotEmpty) unawaited(connect());
  }

  Future<void> pick(String id, String name) async {
    radioId = id;
    radioName = name;
    await _p?.setString('mt_radio', id);
    await _p?.setString('mt_radio_name', name);
    await setEnabled(true);
  }

  Future<void> setChannel(int? idx) async {
    channelPick = idx;
    idx == null ? await _p?.remove('mt_channel') : await _p?.setInt('mt_channel', idx);
    notifyListeners();
  }

  Future<void> setEnabled(bool on) async {
    enabled = on;
    await _p?.setBool('mt_on', on);
    on ? await connect() : await disconnect();
  }

  Future<void> forget() async {
    await disconnect();
    radioId = radioName = '';
    await _p?.remove('mt_radio');
    await _p?.remove('mt_radio_name');
    await setEnabled(false);
  }

  Future<void> connect() async {
    final gen = ++_gen;
    await disconnect(keepState: true);
    // a later connect (or a disconnect) came in while this one waited: it is that one's turn
    if (gen != _gen || radioId.isEmpty) return;
    _set('connecting');
    final r = MtRadio(radioId);
    radio = r;
    r.onStage = (s) {
      if (radio != r) return;
      stage = s;
      notifyListeners();
    };
    _texts = r.texts.listen(_onText);
    _st = r.state.listen((up) {
      if (!up && enabled) {
        _set('error', 'the radio went away; retrying');
        Future.delayed(const Duration(seconds: 10), () {
          if (enabled && state == 'error') connect();
        });
      }
    });
    final ok = await r.start();
    if (radio != r) {
      // superseded while it connected: never leave this radio running
      await r.stop();
      return;
    }
    if (!ok) {
      _set('error', r.failWhy.isNotEmpty ? '${r.failWhy}; retrying' : "the radio didn't answer; retrying");
      Future.delayed(const Duration(seconds: 15), () {
        if (enabled && radio == r && state == 'error') connect();
      });
      return;
    }
    if (r.longName.isNotEmpty) radioName = r.longName;
    if (channel == null) {
      _set('error', 'no private channel on the radio: add one with a key of its own in the Meshtastic app (alerts never go out on a public channel)');
      return;
    }
    _set('ready');
    m.conn('mtastic').link = Link.up;
    _tick?.cancel();
    _tick = Timer.periodic(const Duration(seconds: 3), (_) => _step());
  }

  Future<void> disconnect({bool keepState = false}) async {
    if (!keepState) _gen++;
    _tick?.cancel();
    _tick = null;
    await _texts?.cancel();
    await _st?.cancel();
    final r = radio;
    radio = null;
    await r?.stop();
    m.conn('mtastic').link = Link.off;
    m.dropFleet('mtastic');
    if (!keepState) _set('off');
  }

  void _set(String s, [String err = '']) {
    state = s;
    if (s != 'connecting') stage = '';
    error = err;
    final c = m.conn('mtastic');
    c.lastError = err;
    if (s != 'ready') c.link = s == 'connecting' ? Link.connecting : Link.off;
    notifyListeners();
  }

  /// The phone has the fleet some other way (dashboard, a board on USB or BLE).
  bool get _otherLink => m.conns.values.any((c) => c.key != 'mtastic' && c.live);

  void send(String text) {
    _outbox.add(text.length > 200 ? text.substring(0, 200) : text);
    notifyListeners();
  }

  // ---- out

  Future<void> _step() async {
    // a send can take longer than the tick: one step at a time, or two go out <15 s apart
    if (_stepping) return;
    _stepping = true;
    try {
      _refreshSummary();
      await _stepOnce();
    } finally {
      _stepping = false;
    }
  }

  Future<void> _stepOnce() async {
    final r = radio, ch = channel;
    if (r == null || ch == null || !r.ready) return;
    final now = _now;
    if (now - lastTx < mtGapS) return;
    final wifi = m.conns['dash']?.live == true;
    if (wifi != _wasWifi) {
      _wasWifi = wifi;
      _helloAt = 0;
    }
    String? out;
    if (_outbox.isNotEmpty) {
      out = _outbox.removeAt(0);
    } else if (wifi) {
      // the dashboard feeds us: tell the home so it spends no airtime on us
      if (now - _helloAt > mtHelloS) out = 'OSM1 H $nodeName wifi';
    } else {
      out = await _position(now);
      if (out == null && _queue.isNotEmpty) {
        final take = _queue.take(mtBatch).toList();
        _queue.removeRange(0, take.length);
        out = encodeBatch([for (final q in take) (q.$1, q.$2, q.$3, q.$4, q.$5, (now - q.$6).round())]);
      }
      if (out == null && now - _helloAt > mtHelloS) out = 'OSM1 H $nodeName lora';
    }
    if (out == null) return;
    if (await r.sendText(out, channel: ch.index)) {
      lastTx = now;
      if (out.startsWith('OSM')) _helloAt = now;
      sent++;
      notifyListeners();
    }
  }

  Future<String?> _position(double now) async {
    if (now - _posAt < mtPosS && _posLat != null) return null;
    if (now - _posTry < mtPosS) return null; // the last try came to nothing: not again yet
    try {
      // the phone's location switched off: nothing asked for (on Android asking puts up "turn on
      // device location", again each try)
      if (!await locationServiceOn()) {
        _posTry = now;
        return null;
      }
      final p =
          await Geolocator.getLastKnownPosition() ??
          await Geolocator.getCurrentPosition(locationSettings: gpsSettings(const LocationSettings(timeLimit: Duration(seconds: 8))));
      final moved = _posLat == null ? 1e9 : Geolocator.distanceBetween(_posLat!, _posLon!, p.latitude, p.longitude);
      if (now - _posAt < mtPosS && moved < mtPosMoveM) return null;
      _posAt = now;
      _posLat = p.latitude;
      _posLon = p.longitude;
      return 'OSM1 P $nodeName ${p.latitude.toStringAsFixed(5)} ${p.longitude.toStringAsFixed(5)} ${p.accuracy.round()}';
    } catch (e) {
      await gpsRefused(e); // Google's check refused with location on: the phone's own GPS next time
      _posTry = now; // no fix: try again later
      return null;
    }
  }

  /// New catches from this phone's own board (USB / BLE) go into the batch queue.
  void _onModel() {
    if (state != 'ready') return;
    // (a counter, not dets.length: that stops growing at its cap)
    if (m.events == _lastEvents) return;
    final now = _now;
    for (final d in m.dets.take(30)) {
      if (now - d.ts > 30) break;
      if (d.source != 'usb' && d.source != 'ble') continue;
      final key = '${d.mac}|${d.node}';
      if (now - (_seen[key] ?? 0) < 60) continue;
      _seen[key] = now;
      if (d.node.length == 6) _queue.add((d.mac, d.node, d.rssi ?? 0, d.dom == 'wifi', d.isNew, d.ts));
    }
    _lastEvents = m.events;
    if (_queue.length > 120) _queue.removeRange(0, _queue.length - 120);
    if (_seen.length > 2000) _seen.removeWhere((_, t) => now - t > 60);
  }

  // ---- in

  /// The home's last summary as a fleet: each node as old as the summary (so a fresher
  /// record from another connection wins), and down once the summaries stop. With another
  /// link live, that link has the fleet and this one keeps out of it.
  void _refreshSummary({bool notify = false}) {
    final s = summary;
    if (s == null || state != 'ready') return;
    if (_otherLink) {
      m.dropFleet('mtastic');
      return;
    }
    final now = _now;
    final age = (now - s.ts).clamp(0.0, 1e9);
    final stale = age > 3 * 60; // the home says it every minute
    m.ingestFleet({
      'ts': s.ts,
      'nodes': [
        for (final (id, up, rssi) in s.nodes) {'id': id, 'online': up && !stale, 'age': up && !stale ? age : 9999.0, 'rssi': rssi, 'via': 'meshtastic'},
      ],
    }, src: 'mtastic', notify: notify);
  }

  void _onText(MtText t) {
    // only the link's own private channel: anything on another (the public default) is not ours
    final ch = channel;
    if (ch == null || t.channel != ch.index) return;
    final now = _now;
    final text = t.text.replaceFirst(RegExp(r'^[\x00\s]+'), '');
    if (text.isEmpty) return;
    heard++;
    if (text.startsWith('OSM1 S ')) {
      final s = parseSummary(text, now);
      if (s != null) {
        summary = s;
        _refreshSummary(notify: true);
      }
    } else if (text.startsWith('OSM2 B')) {
      if (!_otherLink) {
        for (final d in parseBatch(text.substring(6), now)) {
          m.ingestDet({...d, 'descr': 'via Meshtastic', 'source': 'mtastic'});
        }
      }
    } else if (text.startsWith('OSM')) {
      // another field end's own lines: not for us
    } else {
      inbox.insert(0, (now, t.fromId, text));
      if (inbox.length > 30) inbox.removeLast();
      if (text.startsWith('OUI-SPY')) m.toast(text.length > 90 ? text.substring(0, 90) : text);
    }
    notifyListeners();
  }
}
