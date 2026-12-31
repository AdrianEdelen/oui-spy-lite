// A Bluetooth advertisement read out, as the all-radio capture carries it (PKT "adv": its bytes
// in hex, its scan response a packet of its own, put after them by capture.dart CapSeen; firmware
// lib/recon_shell/src/pkt_line.h): its structures (flags, names, TX power, appearance, service UUIDs, service data,
// company data), named with the offline lookup tables (lookup.dart), and what the device is when
// the advert says so:
//   an item tracker            det_kinds.dart, the same rules as the Recon's own lists: Samsung
//                              SmartTag, Tile, Chipolo, Pebblebee, DULT, Google Find Hub, and
//                              Apple Find My away from its owner (AirTag, AirPods, an accessory)
//   a Meshtastic node          its 128-bit service UUID
//   an Apple device            its Continuity messages (company 0x004C, type-length-value):
//                              iBeacon, AirPrint, AirDrop, HomeKit, AirPods or Beats, Hey Siri,
//                              AirPlay, Magic Switch, Handoff, Instant Hotspot, Nearby Action,
//                              Nearby Info, Find My (near its owner, or away from it)
//   a Windows device           Microsoft's (0x0006) Connected Devices beacon, which says what it
//                              is (MS-CDP device types), or Swift Pair
//   a Fast Pair accessory      service data FE2C
//   an Eddystone beacon        service data FEAA: UID, URL (read out), TLM, EID
// Nothing here throws: a structure that runs past the bytes ends the reading ([torn]).
import 'dart:convert';
import 'dart:typed_data';

import 'det_kinds.dart';
import 'lookup.dart';
import 'probe_intel.dart' show shortMaker;

/// One structure of an advert: its type and the bytes after it.
class AdStruct {
  const AdStruct(this.type, this.data);
  final int type;
  final Uint8List data;
}

/// One thing an advert says the device is: [what] in a few words for a title ("AirTag", "Apple
/// device", "Windows laptop"), [line] for the page ("Find My, away from its owner: AirTag").
/// [rank] orders them for the title: 0 an item tracker or a Meshtastic node, 1 what the device
/// is, 2 only whose it is.
class AdvSays {
  const AdvSays(this.what, this.line, {this.rank = 1});
  final String what;
  final String line;
  final int rank;
  bool get tracker => rank == 0;
}

String _h2(int v) => v.toRadixString(16).padLeft(2, '0').toUpperCase();
String _h4(int v) => v.toRadixString(16).padLeft(4, '0').toUpperCase();
String _hex(Iterable<int> b, {String sep = ''}) => b.map(_h2).join(sep);

/// A 128-bit UUID as written (most significant byte first), 8-4-4-4-12.
String uuid128(String hex32) {
  final h = hex32.toUpperCase();
  if (h.length != 32) return h;
  return '${h.substring(0, 8)}-${h.substring(8, 12)}-${h.substring(12, 16)}-${h.substring(16, 20)}-${h.substring(20)}';
}

const _base = '00001000800000805F9B34FB';

/// What kind of Bluetooth address [mac] is. [random] is what the advert says of it (its TxAdd
/// bit, the capture's "rnd"); a random one's kind is in its top two bits (Bluetooth Core,
/// Vol 6 Part B 1.3). A Wi-Fi style test of the locally administered bit says nothing here.
String bleAddressKind(String mac, {required bool random}) {
  if (!random) return 'Public: the maker registered it, it never changes';
  final top = int.tryParse(mac.length >= 2 ? mac.substring(0, 2) : '', radix: 16);
  if (top == null) return 'Random';
  return switch (top >> 6) {
    3 => 'Random static: stays the same until the device restarts',
    1 => 'Resolvable private: changes every few minutes; only a device it is paired with can tell it is the same one',
    0 => 'Non-resolvable private: changes often and can never be tied back to the device',
    _ => 'Random (a reserved kind)',
  };
}

class BleAdv {
  BleAdv._(this.bytes);

  /// Every byte as heard, the scan response's after the advert's.
  final Uint8List bytes;

  /// The structures in order (a torn one left out).
  final structs = <AdStruct>[];

  /// A structure ran past the end of the bytes: the line was cut, or the advert is malformed.
  bool torn = false;

  int? flags;

  /// Its complete and short names.
  final names = <String>[];

  /// Its TX power level, dBm.
  int? tx;

  int? appearance;

  /// The service UUIDs it lists: 4 hex digits (16-bit), 8 (32-bit) or 32 (128-bit, written
  /// most significant byte first).
  final uuids = <String>[];

  /// Service data: its UUID (as [uuids] writes it) and the bytes after it.
  final svcData = <(String, Uint8List)>[];

  /// Company data: the company's identifier and the bytes after it.
  final mfr = <(int, Uint8List)>[];

  /// The advert from the capture's hex; null for none or a line that is no hex.
  static BleAdv? fromHex(String hex) {
    final h = hex.trim();
    if (h.isEmpty || h.length.isOdd || !RegExp(r'^[0-9A-Fa-f]+$').hasMatch(h)) return null;
    final b = Uint8List(h.length ~/ 2);
    for (var i = 0; i < b.length; i++) {
      b[i] = int.parse(h.substring(2 * i, 2 * i + 2), radix: 16);
    }
    return parse(b);
  }

  /// The advert in [b], read out.
  static BleAdv parse(Uint8List b) {
    final a = BleAdv._(b);
    var i = 0;
    while (i < b.length) {
      final l = b[i];
      if (l == 0) break; // the rest is padding
      if (i + 1 + l > b.length) {
        a.torn = true;
        break;
      }
      a._read(b[i + 1], Uint8List.sublistView(b, i + 2, i + 1 + l));
      i += 1 + l;
    }
    return a;
  }

  static int _le16(Uint8List d, int o) => d[o] | d[o + 1] << 8;

  String _uuidLe(Uint8List d, int o, int n) {
    final s = [for (var k = n - 1; k >= 0; k--) d[o + k]];
    return _hex(s);
  }

  void _read(int type, Uint8List d) {
    structs.add(AdStruct(type, d));
    switch (type) {
      case 0x01:
        if (d.isNotEmpty) flags = d[0];
      case 0x02 || 0x03 || 0x14:
        for (var o = 0; o + 2 <= d.length; o += 2) {
          uuids.add(_uuidLe(d, o, 2));
        }
      case 0x04 || 0x05 || 0x1F:
        for (var o = 0; o + 4 <= d.length; o += 4) {
          uuids.add(_uuidLe(d, o, 4));
        }
      case 0x06 || 0x07 || 0x15:
        for (var o = 0; o + 16 <= d.length; o += 16) {
          uuids.add(_uuidLe(d, o, 16));
        }
      case 0x08 || 0x09:
        final n = _name(d);
        if (n.isNotEmpty && !names.contains(n)) names.add(n);
      case 0x0A:
        if (d.isNotEmpty) tx = d[0] >= 128 ? d[0] - 256 : d[0];
      case 0x16:
        if (d.length >= 2) svcData.add((_uuidLe(d, 0, 2), Uint8List.sublistView(d, 2)));
      case 0x20:
        if (d.length >= 4) svcData.add((_uuidLe(d, 0, 4), Uint8List.sublistView(d, 4)));
      case 0x21:
        if (d.length >= 16) svcData.add((_uuidLe(d, 0, 16), Uint8List.sublistView(d, 16)));
      case 0x19:
        if (d.length >= 2) appearance = _le16(d, 0);
      case 0xFF:
        if (d.length >= 2) mfr.add((_le16(d, 0), Uint8List.sublistView(d, 2)));
    }
  }

  /// A name's bytes as text: UTF-8, anything unprintable left out.
  static String _name(Uint8List d) => utf8.decode(d, allowMalformed: true).replaceAll(RegExp(r'[\x00-\x1F\x7F\uFFFD]'), '').trim();

  /// A UUID as [uuids] writes it, as 16 bits when it is one (a 128-bit one on the Bluetooth
  /// base UUID too); null otherwise.
  static int? _short(String u) {
    if (u.length == 4) return int.tryParse(u, radix: 16);
    if (u.length == 32 && u.startsWith('0000') && u.substring(8) == _base) return int.tryParse(u.substring(4, 8), radix: 16);
    return null;
  }

  /// A UUID named for the page: "Tile, Inc. (FEED)", or as it is.
  static String uuidLabel(String u) {
    final s = _short(u);
    if (s != null) {
      final n = Lookup.I.uuidName(s);
      return n == null ? _h4(s) : '$n (${_h4(s)})';
    }
    return u.length == 32 ? uuid128(u) : u;
  }

  /// A company named for the page: "Apple, Inc.", or its identifier.
  static String companyLabel(int id) => Lookup.I.companyName(id) ?? '0x${_h4(id)}';

  /// The company in its data, named the short way ("Apple"); '' when it sends none, or none
  /// known.
  String get company {
    for (final (id, _) in mfr) {
      final n = Lookup.I.companyName(id);
      if (n != null && n.isNotEmpty) return shortMaker(n);
    }
    return '';
  }

  /// What its appearance says it is ("Watch"); '' when it says nothing.
  String get appearanceName {
    final a = appearance;
    if (a == null || a == 0) return '';
    return Lookup.I.appearanceName(a) ?? '';
  }

  List<AdvSays>? _says;

  /// Everything the advert says the device is, in the order it says it.
  List<AdvSays> get says => _says ??= _read2();

  /// What the device is, in a few words ('' when the advert doesn't say): a tracker first, then
  /// what kind of device, then only whose.
  String get what {
    AdvSays? best;
    for (final s in says) {
      if (best == null || s.rank < best.rank) best = s;
    }
    return best?.what ?? '';
  }

  /// The advert names an item tracker.
  bool get tracker => says.any((s) => s.tracker);

  List<AdvSays> _read2() {
    final out = <AdvSays>[];
    void add(AdvSays s) {
      if (!out.any((o) => o.line == s.line)) out.add(s);
    }

    // trackers by their service UUIDs (listed, or carrying data)
    for (final u in [...uuids, for (final (u, _) in svcData) u]) {
      final s = _short(u);
      if (s != null) {
        final k = kindOf('SVC', _h4(s));
        if (k != null) add(AdvSays(k.what, k.what, rank: 0));
      } else if (u.length == 32) {
        final k = kindOf('UUID', u);
        if (k != null) add(AdvSays(k.what, k.what, rank: 0));
      }
    }
    for (final (u, d) in svcData) {
      switch (_short(u)) {
        case 0xFE2C:
          add(
            AdvSays(
              'Fast Pair accessory',
              d.length == 3 ? 'Google Fast Pair: an accessory ready to pair (model ${_hex(d)})' : 'Google Fast Pair: an accessory paired to an account',
            ),
          );
        case 0xFEAA:
          add(_eddystone(d));
      }
    }
    for (final (id, d) in mfr) {
      switch (id) {
        case 0x004C:
          _apple(d).forEach(add);
        case 0x0006:
          add(_microsoft(d));
      }
    }
    // nothing else: whose it is, the company in its data
    final c = company;
    if (c.isNotEmpty && out.isEmpty) add(AdvSays('$c device', 'Company data from $c', rank: 2));
    return out;
  }

  /// Eddystone's frames (service data FEAA); Google's Find Hub frames are trackers.
  static AdvSays _eddystone(Uint8List d) {
    if (d.isEmpty) return const AdvSays('Eddystone beacon', 'Eddystone beacon');
    final k = kindOf('SVC', 'FEAA:${_h2(d[0])}');
    if (k != null) return AdvSays(k.what, k.what, rank: 0);
    return switch (d[0]) {
      0x00 => AdvSays('Eddystone beacon', d.length >= 18 ? 'Eddystone UID beacon: namespace ${_hex(d.sublist(2, 12))}, instance ${_hex(d.sublist(12, 18))}' : 'Eddystone UID beacon'),
      0x10 => AdvSays('Eddystone beacon', 'Eddystone URL beacon: ${_eddyUrl(d)}'),
      0x20 => const AdvSays('Eddystone beacon', 'Eddystone TLM: a beacon telling its battery and temperature'),
      0x30 => const AdvSays('Eddystone beacon', 'Eddystone EID: a beacon whose ID changes'),
      _ => AdvSays('Eddystone beacon', 'Eddystone frame 0x${_h2(d[0])}'),
    };
  }

  static const _schemes = ['http://www.', 'https://www.', 'http://', 'https://'];
  static const _ends = ['.com/', '.org/', '.edu/', '.net/', '.info/', '.biz/', '.gov/', '.com', '.org', '.edu', '.net', '.info', '.biz', '.gov'];

  static String _eddyUrl(Uint8List d) {
    if (d.length < 3) return '(no address)';
    final sb = StringBuffer(d[2] < _schemes.length ? _schemes[d[2]] : '');
    for (final c in d.skip(3)) {
      if (c < _ends.length) {
        sb.write(_ends[c]);
      } else if (c > 0x20 && c < 0x7F) {
        sb.writeCharCode(c);
      }
    }
    return sb.toString();
  }

  /// Apple's Continuity messages: type, length, value, one after another.
  static List<AdvSays> _apple(Uint8List d) {
    final out = <AdvSays>[];
    var i = 0;
    while (i + 2 <= d.length) {
      final t = d[i], l = d[i + 1];
      final end = i + 2 + l > d.length ? d.length : i + 2 + l;
      final v = Uint8List.sublistView(d, i + 2, end);
      out.add(_appleOne(t, l, v));
      i += 2 + l;
    }
    if (out.isEmpty) out.add(const AdvSays('Apple device', 'Company data from Apple', rank: 2));
    return out;
  }

  static AdvSays _appleOne(int t, int l, Uint8List v) {
    switch (t) {
      case 0x02:
        if (v.length >= 21) {
          final major = v[16] << 8 | v[17], minor = v[18] << 8 | v[19];
          final power = v[20] >= 128 ? v[20] - 256 : v[20];
          return AdvSays('iBeacon', 'iBeacon ${uuid128(_hex(v.sublist(0, 16)))}, major $major, minor $minor, $power dBm at 1 m');
        }
        return const AdvSays('iBeacon', 'iBeacon');
      case 0x03:
        return const AdvSays('AirPrint printer', 'AirPrint: a printer');
      case 0x05:
        return const AdvSays('Apple device', 'AirDrop: an iPhone, iPad or Mac looking to share', rank: 2);
      case 0x06:
        return const AdvSays('HomeKit accessory', 'HomeKit: a home accessory');
      case 0x07:
        return const AdvSays('AirPods or Beats', 'AirPods or Beats: their pairing and battery status');
      case 0x08:
        return const AdvSays('Apple device', 'Hey Siri: an Apple device that heard its wake word', rank: 2);
      case 0x09:
        return const AdvSays('AirPlay receiver', 'AirPlay: a receiver (an Apple TV, a HomePod or a speaker)');
      case 0x0A:
        return const AdvSays('Apple device', 'AirPlay: a device looking for a receiver', rank: 2);
      case 0x0B:
        return const AdvSays('Apple Watch', 'Magic Switch: an Apple Watch');
      case 0x0C:
        return const AdvSays('Apple device', 'Handoff: an iPhone, iPad or Mac offering what it was doing', rank: 2);
      case 0x0D:
        return const AdvSays('Apple device', 'Instant Hotspot: looking for a phone to share its connection', rank: 2);
      case 0x0E:
        return const AdvSays('iPhone or iPad', 'Instant Hotspot: an iPhone or iPad that can share its connection');
      case 0x0F:
        return const AdvSays('Apple device', 'Nearby Action: an Apple device offering setup or sharing', rank: 2);
      case 0x10:
        return const AdvSays('Apple device', 'Nearby Info: an iPhone, iPad, Mac or Apple Watch nearby', rank: 2);
      case 0x12:
        if (l == 0x19 && v.isNotEmpty) {
          final k = kindOf('MFR', '004C:1219${_h2(v[0])}');
          if (k != null) return AdvSays(k.what, 'Find My, away from its owner: ${k.what}', rank: 0);
          return const AdvSays('Apple device', 'Find My, away from its owner: an iPhone, iPad or Mac', rank: 2);
        }
        return const AdvSays('Find My device', 'Find My, near its owner');
    }
    return AdvSays('Apple device', 'Apple message 0x${_h2(t)}', rank: 2);
  }

  /// MS-CDP's device types, in the beacon's second byte (its low 6 bits).
  static const _cdp = {
    1: 'Xbox',
    6: 'iPhone',
    7: 'iPad',
    8: 'Android phone',
    9: 'Windows desktop',
    11: 'Windows phone',
    12: 'Linux device',
    13: 'Windows IoT device',
    14: 'Surface Hub',
    15: 'Windows laptop',
    16: 'Windows tablet',
  };

  /// Microsoft's beacons: the Connected Devices Platform's says what the device is, Swift Pair's
  /// that an accessory is ready to pair with Windows.
  static AdvSays _microsoft(Uint8List d) {
    if (d.isEmpty) return const AdvSays('Microsoft device', 'Company data from Microsoft', rank: 2);
    switch (d[0]) {
      case 0x01:
        final type = d.length >= 2 ? _cdp[d[1] & 0x3F] : null;
        return type == null
            ? const AdvSays('Windows device', 'Microsoft Connected Devices beacon')
            : AdvSays(type, 'Microsoft Connected Devices beacon: ${_a(type)} $type');
      case 0x03:
        return const AdvSays('Swift Pair accessory', 'Swift Pair: an accessory ready to pair with Windows');
    }
    return AdvSays('Microsoft device', 'Microsoft beacon 0x${_h2(d[0])}', rank: 2);
  }

  static String _a(String w) => RegExp(r'^[AEIOUaeiou]').hasMatch(w) ? 'an' : 'a';

  /// Its flags as a person reads them ("Discoverable, Bluetooth LE only"); '' with none.
  String get flagsText {
    final f = flags;
    if (f == null) return '';
    final disc = f & 0x01 != 0 ? 'Briefly discoverable' : (f & 0x02 != 0 ? 'Discoverable' : 'Not discoverable');
    return '$disc, ${f & 0x04 != 0 ? 'Bluetooth LE only' : 'LE and Classic Bluetooth'}';
  }

  /// The device page's rows for it: [label, value], each only when the advert has it.
  List<(String, String)> rows() {
    final r = <(String, String)>[];
    void row(String k, String v) {
      if (v.trim().isNotEmpty) r.add((k, v));
    }

    row('Advertises', [for (final s in says) s.line].join('\n'));
    row('Broadcast name', names.join(', '));
    row('Company', {for (final (id, _) in mfr) companyLabel(id)}.join(', '));
    row('Services', [for (final u in uuids) uuidLabel(u)].join('\n'));
    row('Service data', [for (final (u, d) in svcData) '${uuidLabel(u)}: ${d.isEmpty ? '-' : _hex(d, sep: ' ')}'].join('\n'));
    final app = appearance;
    if (app != null && app != 0) row('Appearance', Lookup.I.appearanceName(app) ?? '$app');
    if (tx != null) row('TX power', '$tx dBm');
    row('Flags', flagsText);
    return r;
  }

  /// Its bytes as hex, one structure a line (what ran past the end on a last line of its own).
  String get hexLines {
    final out = <String>[];
    var i = 0;
    while (i < bytes.length) {
      final l = bytes[i];
      if (l == 0 || i + 1 + l > bytes.length) {
        out.add(_hex(bytes.sublist(i), sep: ' '));
        break;
      }
      out.add(_hex(bytes.sublist(i, i + 1 + l), sep: ' '));
      i += 1 + l;
    }
    return out.join('\n');
  }
}
