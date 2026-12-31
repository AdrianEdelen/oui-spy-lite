// Open Drone ID (ASTM F3411-22a), the Remote ID drones broadcast, decoded on the phone or computer
// itself. A Bluetooth legacy advert carries one 25-byte message in its service data (UUID 0xFFFA:
// the app code 0x0D, a counter, then the message); Wi-Fi carries them in packs. Decoded as the
// boards' firmware decodes them (firmware lib/blue_modes/src/opendroneid.c), a drone's messages
// kept together as lib/oui_mesh/src/rid.cpp merge() keeps them (a serial as its main ID, another
// ID type beside it), and given out as the RID line the boards print (rb_detlog.cpp
// detlogRidLine): the same names, units and roundings, and only what the drone has sent, so a
// drone heard here reads as one a board heard. Pure Dart, no Flutter.
import 'dart:typed_data';

/// The service data's first byte in a Remote ID advert: Open Drone ID's application code.
const odidAppCode = 0x0D;

/// Every Open Drone ID message is this long.
const odidMessageSize = 25;

/// Message types: the header byte's high nibble.
const odidBasicId = 0x0, odidLocation = 0x1, odidAuth = 0x2, odidSelfId = 0x3, odidSystem = 0x4, odidOperatorId = 0x5, odidPack = 0xF;

/// Seconds from 1970 to Remote ID's epoch (2019-01-01 00:00 UTC): the System message's time.
const odidEpoch = 1546300800;

/// The message (or pack) in a Remote ID advert's service data [sd] (what follows the UUID): the
/// app code, a counter, then the message. Null when [sd] is not one.
Uint8List? odidInServiceData(List<int> sd) {
  if (sd.length < 2 + odidMessageSize || sd[0] != odidAppCode) return null;
  return Uint8List.fromList(sd.sublist(2));
}

/// [msg]'s type (its header's high nibble); -1 when empty.
int odidType(List<int> msg) => msg.isEmpty ? -1 : msg[0] >> 4;

/// A text field as the boards print it (rb_detlog.cpp ridEsc): up to its first NUL, a byte
/// outside printable ASCII a '?', the spaces padding it out gone.
String odidText(List<int> b) {
  final s = StringBuffer();
  for (final c in b) {
    if (c == 0) break;
    s.writeCharCode(c < 0x20 || c > 0x7E ? 0x3F : c);
  }
  return s.toString().trimRight();
}

/// A Self ID message's text; null when [msg] is not one.
String? odidSelfIdText(List<int> msg) => msg.length >= odidMessageSize && odidType(msg) == odidSelfId ? odidText(msg.sublist(2, 25)) : null;

/// A Basic ID message's UAS ID; null when [msg] is not one.
String? odidBasicIdText(List<int> msg) => msg.length >= odidMessageSize && odidType(msg) == odidBasicId ? odidText(msg.sublist(2, 22)) : null;

/// [text] (a Remote ID text: an ID, a Self ID) is a DroneScout bridge's own name: BlueMark's
/// bridge sends Remote ID of its own to show it is on (its Relay ping, on as it ships): a Basic ID
/// alone, "DroneScout Bridge" (an ID of the serial type, the aircraft "other"), every 5 s, from
/// the one Bluetooth address it relays every drone from (a ds110 heard 2026-12-05). Boards with
/// older firmware print it "DroneScoutBridge". The bridge, never a drone (dronescout.dart,
/// local_mesh.dart _rid; the boards' rid.cpp ridDsName).
bool dsPing(String text) => text.toLowerCase().replaceAll(RegExp('[^a-z]'), '').contains('dronescout');

/// A drone's ID [id] or text [desc] says it is a DroneScout bridge's own Remote ID.
bool dsBridge(String id, String desc) => dsPing(id) || dsPing(desc);

/// The Basic ID in [msg] (a message, or a pack of them: its serial before another ID type, so a
/// drone's key holds); null when it has none.
String? odidBasicIdIn(List<int> msg) {
  if (odidType(msg) != odidPack) {
    final t = odidBasicIdText(msg);
    return t == null || t.isEmpty ? null : t;
  }
  if (msg.length < 3) return null;
  String? id;
  final n = msg[2];
  for (var i = 0; i < n && 3 + (i + 1) * odidMessageSize <= msg.length; i++) {
    final m = msg.sublist(3 + i * odidMessageSize, 3 + (i + 1) * odidMessageSize);
    final t = odidBasicIdText(m);
    if (t != null && t.isNotEmpty && (id == null || m[1] >> 4 == 1)) id = t;
  }
  return id;
}

/// The address a drone a DroneScout bridge relays is kept under, made from its ID: the bridge
/// sends its ping and every drone from its one address, so each drone gets its own, locally
/// administered (02:...), the same for the same ID wherever it is heard. The boards make the same
/// (rid.cpp ridRelayAddr): FNV-1a over the ID (its trailing spaces aside), then again from there.
String dsRelayAddr(String id) {
  var n = id.length;
  while (n > 0 && id.codeUnitAt(n - 1) == 0x20) {
    n--;
  }
  final b = [for (var i = 0; i < n && i < 20; i++) id.codeUnitAt(i) & 0xFF];
  var h = 0x811C9DC5;
  for (final c in b) {
    h = ((h ^ c) * 0x01000193) & 0xFFFFFFFF;
  }
  var g = h;
  for (final c in b) {
    g = ((g ^ c) * 0x01000193) & 0xFFFFFFFF;
  }
  return [0x02, h >> 24 & 0xFF, h >> 16 & 0xFF, h >> 8 & 0xFF, h & 0xFF, g & 0xFF].map((x) => x.toRadixString(16).padLeft(2, '0').toUpperCase()).join(':');
}

/// A DroneScout bridge as a detection is titled: its name, its label beside ([desc] when that is
/// not its name: the bridge's Relay ping label).
String dsBridgeTitle([String desc = '']) {
  final l = desc.trim();
  return l.isEmpty || dsPing(l) ? 'DroneScout Bridge' : 'DroneScout Bridge · $l';
}

/// One drone's Remote ID as its messages come in (rid.cpp's Drone and merge()).
class OdidDrone {
  // what it has sent
  bool hasBasic = false, hasLoc = false, hasSys = false, hasOp = false, hasSelf = false;

  // Basic ID: the main one (a serial once one comes) and one of another type beside it
  String id = '', id2 = '';
  int idType = 0, idType2 = 0, uaType = 0;

  // Location / Vector: unknowns as opendroneid.c decodes them (-1000 m, 255 m/s, 63 m/s, 361°)
  double lat = 0, lon = 0, altGeo = -1000, altBaro = -1000, height = -1000;
  double speed = 255, vspeed = 63, dir = 361;
  int status = 0, heightRef = 0, hAcc = 0, vAcc = 0, bAcc = 0, sAcc = 0, tsAcc = 0;

  /// The fix's time, seconds after the UTC hour; -1 unknown.
  double fixTs = -1;

  // System
  double plat = 0, plon = 0, palt = -1000, areaCeil = -1000, areaFloor = -1000;
  int opLocType = 0, cls = 0, catEU = 0, classEU = 0, areaCount = 0, areaRadius = 0;

  /// Seconds since Remote ID's epoch ([odidEpoch]); 0 unknown.
  int sysTs = 0;

  // Operator ID, Self ID, Authentication (-1: none heard)
  String opId = '', desc = '';
  int opIdType = 0, authType = -1;

  /// [msg] (one message, or a pack of them) taken in. True when it said something it had not
  /// (a new fix or height, the pilot moved, an ID or a text it had not sent), as rid.cpp counts
  /// news; false for the same again, or no Remote ID message.
  bool add(List<int> msg) {
    if (msg.length < odidMessageSize) return false;
    final b = ByteData.sublistView(Uint8List.fromList(msg));
    switch (odidType(msg)) {
      case odidBasicId:
        return _basic(msg);
      case odidLocation:
        return _location(b);
      case odidAuth:
        // page 0 says the type (rid.cpp keeps Auth[0]'s)
        if (msg[1] & 0x0F == 0) authType = msg[1] >> 4;
        return false;
      case odidSelfId:
        final t = odidText(msg.sublist(2, 25));
        final news = !hasSelf || t != desc;
        hasSelf = true;
        desc = t;
        return news;
      case odidSystem:
        return _system(b);
      case odidOperatorId:
        final t = odidText(msg.sublist(2, 22));
        final news = !hasOp || t != opId;
        hasOp = true;
        opIdType = msg[1];
        opId = t;
        return news;
      case odidPack:
        // [type][size of each, 25][how many], then the messages
        if (msg.length < 3 || msg[1] != odidMessageSize) return false;
        var news = false;
        for (var i = 0; i < msg[2] && 3 + (i + 1) * odidMessageSize <= msg.length; i++) {
          final one = msg.sublist(3 + i * odidMessageSize, 3 + (i + 1) * odidMessageSize);
          if (odidType(one) != odidPack && add(one)) news = true;
        }
        return news;
      default:
        return false;
    }
  }

  bool _basic(List<int> msg) {
    final t = msg[1] >> 4, ua = msg[1] & 0x0F;
    final uas = odidText(msg.sublist(2, 22));
    final fresh = !hasBasic;
    hasBasic = true;
    if (uas.isEmpty) return fresh;
    // the first ID heard is the main one until a serial comes; a serial after another type puts
    // that one second
    final main = id.isEmpty || t == idType || t == 1 || uas == id;
    if (main && id.isNotEmpty && t != idType && idType != 0 && uas != id) {
      id2 = id;
      idType2 = idType;
    }
    final news = fresh || (main ? id : id2) != uas;
    if (main) {
      id = uas;
      idType = t;
      uaType = ua;
    } else {
      id2 = uas;
      idType2 = t;
    }
    return news;
  }

  bool _location(ByteData b) {
    final f = b.getUint8(1);
    final la = b.getInt32(5, Endian.little) / 1e7, lo = b.getInt32(9, Endian.little) / 1e7;
    final ab = _alt(b.getUint16(13, Endian.little)), ag = _alt(b.getUint16(15, Endian.little)), h = _alt(b.getUint16(17, Endian.little));
    final news = !hasLoc || la != lat || lo != lon || ag != altGeo || ab != altBaro || h != height;
    hasLoc = true;
    lat = la;
    lon = lo;
    altBaro = ab;
    altGeo = ag;
    height = h;
    status = f >> 4;
    heightRef = (f >> 2) & 1;
    dir = b.getUint8(2) + ((f >> 1) & 1 == 1 ? 180.0 : 0.0);
    final sp = b.getUint8(3);
    speed = f & 1 == 1 ? sp * 0.75 + 255 * 0.25 : sp * 0.25;
    vspeed = b.getInt8(4) * 0.5;
    hAcc = b.getUint8(19) & 0x0F;
    vAcc = b.getUint8(19) >> 4;
    sAcc = b.getUint8(20) & 0x0F;
    bAcc = b.getUint8(20) >> 4;
    final ts = b.getUint16(21, Endian.little);
    fixTs = ts == 0xFFFF || ts > 36000 ? -1 : ts / 10;
    tsAcc = b.getUint8(23) & 0x0F;
    return news;
  }

  bool _system(ByteData b) {
    final f = b.getUint8(1);
    final pla = b.getInt32(2, Endian.little) / 1e7, plo = b.getInt32(6, Endian.little) / 1e7;
    final news = !hasSys || pla != plat || plo != plon;
    hasSys = true;
    plat = pla;
    plon = plo;
    opLocType = f & 0x03;
    cls = (f >> 2) & 0x07;
    areaCount = b.getUint16(10, Endian.little);
    areaRadius = b.getUint8(12) * 10;
    areaCeil = _alt(b.getUint16(13, Endian.little));
    areaFloor = _alt(b.getUint16(15, Endian.little));
    classEU = b.getUint8(17) & 0x0F;
    catEU = b.getUint8(17) >> 4;
    palt = _alt(b.getUint16(18, Endian.little));
    sysTs = b.getUint32(20, Endian.little);
    return news;
  }

  static double _alt(int enc) => enc * 0.5 - 1000;

  /// [v] as the boards' wire carries it: whole metres in 16 bits.
  static int _m(double v) => v.round().clamp(-32768, 32767);

  /// Its RID line's fields (rb_detlog.cpp detlogRidLine), without the address, node, signal and
  /// radio the line starts with: what it has sent, in the line's names and units.
  Map<String, Object> line() => {
    if (hasBasic) ...{'id': id, 'idt': idType, 'uat': uaType},
    if (hasLoc) ...{
      'lat': lat,
      'lon': lon,
      'alt': _m(altGeo),
      'altb': _m(altBaro),
      'hagl': _m(height),
      'spd': (speed * 100).round() / 100,
      'vspd': (vspeed * 100).round().clamp(-32768, 32767) / 100,
      'hdg': (dir * 10).round() / 10,
      'st': status,
      'href': heightRef,
      if (hAcc != 0) 'hacc': hAcc,
      if (vAcc != 0) 'vacc': vAcc,
      if (bAcc != 0) 'bacc': bAcc,
      if (sAcc != 0) 'sacc': sAcc,
      if (fixTs >= 0) 'fts': (fixTs * 10).round() / 10,
      if (tsAcc != 0) 'tsacc': tsAcc,
    },
    if (hasSys) ...{
      'plat': plat,
      'plon': plon,
      'palt': _m(palt),
      'ploc': opLocType,
      'cls': cls,
      if (cls == 1) ...{'cat': catEU, 'ecls': classEU},
      if (areaCount > 1 || areaRadius != 0) ...{'acnt': areaCount, 'arad': areaRadius},
      if (_m(areaCeil) > -1000) 'aceil': _m(areaCeil),
      if (_m(areaFloor) > -1000) 'aflr': _m(areaFloor),
      if (sysTs != 0) 'sts': sysTs + odidEpoch,
    },
    if (hasOp) ...{'op': opId, 'opt': opIdType},
    if (hasSelf) 'desc': desc,
    if (id2.isNotEmpty) ...{'id2': id2, 'idt2': idType2},
    if (authType >= 0) 'auth': authType,
  };
}
