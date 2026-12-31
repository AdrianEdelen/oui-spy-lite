// The Recon's all-radio capture (its rb_capture.cpp): every packet its radios hear at once,
// Wi-Fi 2.4 and 5 GHz, 802.15.4 and Bluetooth advertising, all from the C5, as PKT lines
// over the console (at most `cap rate` a second, shared out between the radios; the rest
// only counted), with
// per-radio counts in PKTSTAT every second. Every packet whole goes to a .pcapng on the
// Recon's card, fetched with capget like the other capture files.
//   cap on | off | status | rate <1-200>
//   PKT {"r":"w2|w5|zb|ble","ch","rssi","t","sa","da","bss","ssid","seq","pan","rnd","adv","len"}
// A Bluetooth line is one packet, "t" "adv" or "scan-rsp" (what a device answers the scan with,
// where most give their names); "adv" is its bytes in hex, read out on the device's page
// (ble_adv.dart); its "ch" is always 37, as the scan doesn't say which. A board before 0.2.332
// sent an advert with its scan response after it, as one "adv".
//   PKTSTAT {"on","w2","w5","zb","ble","shown","drop","rate","file","fbytes","ram"[,"ramfull":1][,"card":0]}
// "ram" is the capture's copy in the board's memory (ring:cap, for a board with no card: up to
// 4 MB on an OUI SPY, 1 MB on a Recon), "ramfull" once it keeps no more.
import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';

import 'backend.dart';
import 'ble_adv.dart';
import 'steady.dart';

class Pkt {
  Pkt(this.ts, this.j);
  final double ts;
  final Map<String, dynamic> j;
  String get radio => '${j['r'] ?? ''}';
  int get ch => (j['ch'] as num?)?.toInt() ?? 0;
  int get rssi => (j['rssi'] as num?)?.toInt() ?? 0;
  String get type => '${j['t'] ?? ''}';
  String get sa => '${j['sa'] ?? ''}';
  String get da => '${j['da'] ?? ''}';
  String get bss => '${j['bss'] ?? ''}';
  String get name => '${j['ssid'] ?? ''}';
  int get len => (j['len'] as num?)?.toInt() ?? 0;

  /// Zigbee: the network (PAN) and the frame's sequence number.
  String get pan => '${j['pan'] ?? ''}';
  int? get seq => (j['seq'] as num?)?.toInt();

  /// Bluetooth: the advertiser's address is a random one.
  bool get random => j['rnd'] == 1 || j['rnd'] == true;

  /// Bluetooth: the packet's bytes in hex ('' from a board that sends none).
  String get adv => '${j['adv'] ?? ''}';

  /// Bluetooth: a scan response, what a device answers the scan with.
  bool get scanRsp => type == 'scan-rsp';

  /// A Wi-Fi frame's radio band ('' for the other radios).
  String get band => radio == 'w2' ? '2.4 GHz' : (radio == 'w5' ? '5 GHz' : '');
}

/// What the capture's packets from one sender say (the phone keeps the newest [Capture.keep]
/// lines of every radio, and only up to `cap rate` of them a second): how many, when, how
/// strong, of which kinds and on which channels, the names and networks they carry, the networks
/// it asks for and whom it talks to, and its newest advert read out. The device page reads it
/// for a device the phone knows only from the capture.
class CapSeen {
  CapSeen._(this.mac);
  final String mac;

  /// Its packets, newest first.
  final pkts = <Pkt>[];

  String get radio => pkts.first.radio;
  bool get ble => radio == 'ble';
  bool get wifi => radio == 'w2' || radio == 'w5';

  /// 'ble' or 'wifi', as the device page's domains go ('' for another radio).
  String get dom => ble ? 'ble' : (wifi ? 'wifi' : '');

  double get last => pkts.first.ts;
  double get first => pkts.last.ts;

  /// The newest packet's signal, and the strongest.
  int get rssi => pkts.first.rssi;
  int best = -999;

  /// A packet of it said its address is random (Bluetooth).
  bool random = false;

  /// Its kinds of packet, with how many of each, the most first.
  final kinds = <String, int>{};

  /// The channels it was heard on (Wi-Fi: the Bluetooth scan doesn't say).
  final chans = <int>{};

  /// The bands it was heard on (Wi-Fi).
  final bands = <String>{};

  /// The names its packets carry, newest first: a Bluetooth device's own, an access point's
  /// network (its beacons and probe responses), never a network it asks for.
  final names = <String>[];

  /// The networks it asks for (probe requests), with how many times ('' asks for any).
  final asks = <String, int>{};

  /// Whom it sends to (Wi-Fi: an access point, a device), not a broadcast, with how many times.
  final talksTo = <String, int>{};

  int minLen = 0, maxLen = 0;

  /// Its newest advert read out, its newest scan response after it (the two come as packets of
  /// their own and say different things: most give their names in the second); null when no
  /// packet carried its bytes. [advPkt] is the newer of the two.
  BleAdv? adv;
  Pkt? advPkt;

  static const _bcast = 'FF:FF:FF:FF:FF:FF';

  /// [mac]'s packets in [pkts] (the capture's, newest first); null when there are none.
  static CapSeen? of(String mac, [List<Pkt>? pkts]) {
    final k = mac.toUpperCase();
    CapSeen? c;
    Pkt? advert, response;
    for (final p in pkts ?? Capture.I.pkts) {
      if (p.sa.toUpperCase() != k) continue;
      final s = c ??= CapSeen._(k);
      s.pkts.add(p);
      if (p.rssi > s.best) s.best = p.rssi;
      if (p.random) s.random = true;
      s.kinds[p.type] = (s.kinds[p.type] ?? 0) + 1;
      if (p.radio != 'ble' && p.ch > 0) s.chans.add(p.ch);
      if (p.band.isNotEmpty) s.bands.add(p.band);
      final asks = p.type == 'probe-req';
      if (asks) {
        s.asks[p.name] = (s.asks[p.name] ?? 0) + 1;
      } else if (p.name.isNotEmpty && !s.names.contains(p.name)) {
        s.names.add(p.name);
      }
      for (final to in {p.da, p.bss}) {
        if (to.length == 17 && to.toUpperCase() != _bcast && to.toUpperCase() != k) s.talksTo[to.toUpperCase()] = (s.talksTo[to.toUpperCase()] ?? 0) + 1;
      }
      s.minLen = s.pkts.length == 1 ? p.len : (p.len < s.minLen ? p.len : s.minLen);
      if (p.len > s.maxLen) s.maxLen = p.len;
      if (p.adv.isNotEmpty && (p.scanRsp ? response : advert) == null && BleAdv.fromHex(p.adv) != null) {
        p.scanRsp ? response = p : advert = p;
        s.advPkt ??= p;
      }
    }
    if (c != null) {
      c.adv = BleAdv.fromHex('${advert?.adv ?? ''}${response?.adv ?? ''}');
      final sorted = c.kinds.entries.toList()..sort((a, b) => b.value.compareTo(a.value));
      c.kinds
        ..clear()
        ..addEntries(sorted);
    }
    return c;
  }
}

class Capture extends ChangeNotifier {
  static final I = Capture();
  static const radios = ['w2', 'w5', 'zb', 'ble'];
  static const keep = 3000;

  final pkts = <Pkt>[]; // newest first
  bool on = false, paused = false;
  int rate = 20;
  String file = '';
  int fileBytes = 0;
  bool noCard = false;
  int ramBytes = 0; // the copy in the board's memory (ring:cap)
  bool ramFull = false; // ... and it keeps no more
  final perSec = {for (final r in radios) r: 0}; // the last PKTSTAT
  final total = {for (final r in radios) r: 0}; // since the app saw it start
  int shownSec = 0, dropSec = 0;
  double statTs = 0;

  StreamSubscription<ConsoleLine>? _sub;
  Console? _console;
  Timer? _ping;

  /// Follows the board on the phone's console ([c] null: none).
  void attach(Console? c) {
    if (identical(c, _console)) return;
    _sub?.cancel();
    _sub = null;
    _console = c;
    if (c != null) _sub = c.stream.listen((l) => line(l.line, ts: l.ts));
  }

  /// One console line; true when it was the capture's.
  bool line(String raw, {double? ts}) {
    final l = raw.trimLeft();
    final t = ts ?? clockNow();
    if (l.startsWith('PKT ')) {
      final j = _json(l.substring(4));
      if (j == null) return false;
      on = true;
      if (!paused) {
        pkts.insert(0, Pkt(t, j));
        if (pkts.length > keep) pkts.removeRange(keep, pkts.length);
      }
      _changed();
      return true;
    }
    if (l.startsWith('PKTSTAT ')) {
      final j = _json(l.substring(8));
      if (j == null) return false;
      on = j['on'] == 1 || j['on'] == true;
      for (final r in radios) {
        final n = (j[r] as num?)?.toInt() ?? 0;
        perSec[r] = n;
        total[r] = (total[r] ?? 0) + n;
      }
      shownSec = (j['shown'] as num?)?.toInt() ?? 0;
      dropSec = (j['drop'] as num?)?.toInt() ?? 0;
      rate = (j['rate'] as num?)?.toInt() ?? rate;
      file = '${j['file'] ?? ''}';
      fileBytes = (j['fbytes'] as num?)?.toInt() ?? 0;
      noCard = j['card'] == 0;
      ramBytes = (j['ram'] as num?)?.toInt() ?? 0;
      ramFull = j['ramfull'] == 1 || j['ramfull'] == true;
      statTs = t;
      _changed();
      return true;
    }
    if (l.startsWith('OK cap ')) {
      final w = l.substring(7).split(' ');
      if (w.isNotEmpty && (w[0] == 'on' || w[0] == 'off')) on = w[0] == 'on';
      if (w.length >= 2 && w[0] == 'rate') rate = int.tryParse(w[1]) ?? rate;
      _changed();
      return true;
    }
    return false;
  }

  /// No PKTSTAT for a while: the capture is not running (the board went or rebooted).
  bool get live => on && clockNow() - statTs < 5;

  void clear() {
    pkts.clear();
    for (final r in radios) {
      total[r] = 0;
    }
    notifyListeners();
  }

  void setPaused(bool p) {
    paused = p;
    notifyListeners();
  }

  /// Every capture off the board (`capdel *`): the Kept readout forgets the copy in its memory
  /// and the card file it named, except what [kept] names (the running capture's file and copy).
  void deletedAll(Iterable<String> kept) {
    final k = kept.toSet();
    if (!k.contains('ring:cap')) {
      ramBytes = 0;
      ramFull = false;
    }
    if (file.isNotEmpty && !k.contains(file)) {
      file = '';
      fileBytes = 0;
    }
    notifyListeners();
  }

  void _changed() => _ping ??= Timer(const Duration(milliseconds: 200), () {
    _ping = null;
    notifyListeners();
  });

  static Map<String, dynamic>? _json(String s) {
    try {
      final j = jsonDecode(s);
      return j is Map ? j.cast<String, dynamic>() : null;
    } catch (_) {
      return null; // a torn line
    }
  }
}
