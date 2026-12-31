// Open Drone ID messages laid out as a drone sends them (ASTM F3411-22a, opendroneid.c's
// encoders), for the tests of odid.dart and dronescout.dart, and the Bluetooth advert one rides
// in. Made-up drones only.
import 'dart:async';
import 'dart:typed_data';

import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';
import 'package:ouispy_mesh/data/ble_io.dart';
import 'package:ouispy_mesh/data/dronescout.dart';
import 'package:ouispy_mesh/data/model.dart';

/// The header byte: the type, protocol version 2.
int _head(int type) => type << 4 | 0x2;

/// [s] in [n] bytes, NUL padded.
List<int> _text(String s, int n) => [for (var i = 0; i < n; i++) i < s.length ? s.codeUnitAt(i) : 0];

/// [v] in [n] bytes, least significant first.
List<int> _le(int v, int n) => [for (var i = 0; i < n; i++) (v >> (8 * i)) & 0xFF];

/// An altitude as sent: half metres above -1000 m.
List<int> _alt(double m) => _le(((m + 1000) / 0.5).round(), 2);

/// Basic ID: the ID's type (1 serial, 2 CAA registration, 3 UTM, 4 session) and the aircraft's.
List<int> basicId(String id, {int idType = 1, int uaType = 2}) => [_head(0x0), idType << 4 | uaType, ..._text(id, 20), 0, 0, 0];

/// Location / Vector. [dir] 361, [speed] 255 and [vspeed] 63 are "unknown" as sent.
List<int> location({
  double lat = 0,
  double lon = 0,
  double altGeo = -1000,
  double altBaro = -1000,
  double height = -1000,
  double speed = 255,
  double vspeed = 63,
  double dir = 361,
  int status = 2,
  int heightRef = 1,
  int hAcc = 0,
  int vAcc = 0,
  int bAcc = 0,
  int sAcc = 0,
  double? ts,
  int tsAcc = 0,
}) {
  final ew = dir >= 180;
  final mult = speed > 63.75;
  final sp = mult ? ((speed - 63.75) / 0.75).round().clamp(0, 255) : (speed / 0.25).round();
  return [
    _head(0x1),
    status << 4 | heightRef << 2 | (ew ? 2 : 0) | (mult ? 1 : 0),
    (ew ? dir - 180 : dir).round(),
    sp,
    (vspeed / 0.5).round() & 0xFF,
    ..._le((lat * 1e7).round(), 4),
    ..._le((lon * 1e7).round(), 4),
    ..._alt(altBaro),
    ..._alt(altGeo),
    ..._alt(height),
    vAcc << 4 | hAcc,
    bAcc << 4 | sAcc,
    ..._le(ts == null ? 0xFFFF : (ts * 10).round(), 2),
    tsAcc & 0x0F,
    0,
  ];
}

/// System: where the pilot is, the area, the class, the time ([at]: seconds since 1970).
List<int> system({
  double plat = 0,
  double plon = 0,
  double palt = -1000,
  int opLocType = 1,
  int cls = 0,
  int catEU = 0,
  int classEU = 0,
  int areaCount = 1,
  int areaRadius = 0,
  double areaCeil = -1000,
  double areaFloor = -1000,
  int at = 0,
}) => [
  _head(0x4),
  cls << 2 | opLocType,
  ..._le((plat * 1e7).round(), 4),
  ..._le((plon * 1e7).round(), 4),
  ..._le(areaCount, 2),
  areaRadius ~/ 10,
  ..._alt(areaCeil),
  ..._alt(areaFloor),
  catEU << 4 | classEU,
  ..._alt(palt),
  ..._le(at == 0 ? 0 : at - 1546300800, 4),
  0,
];

/// Self ID: up to 23 characters.
List<int> selfId(String text, {int type = 0}) => [_head(0x3), type, ..._text(text, 23)];

/// Operator ID.
List<int> operatorId(String id, {int type = 0}) => [_head(0x5), type, ..._text(id, 20), 0, 0, 0];

/// Authentication, page [page] of type [type].
List<int> auth({int type = 1, int page = 0}) => [_head(0x2), type << 4 | page, ...List.filled(23, 0)];

/// A pack of messages.
List<int> pack(List<List<int>> msgs) => [_head(0xF), 25, msgs.length, for (final m in msgs) ...m];

/// The service data a Bluetooth legacy advert carries [msg] in: the app code, a counter, it.
Uint8List serviceData(List<int> msg, {int counter = 0}) => Uint8List.fromList([0x0D, counter & 0xFF, ...msg]);

/// A Bluetooth advert from [addr] with Remote ID [msg] (its UUID as [uuid] gives it: the short
/// form CoreBluetooth gives, the long one BlueZ gives).
DiscoveredDevice ridAdvert(String addr, List<int> msg, {int rssi = -60, Uuid? uuid}) => DiscoveredDevice(
  id: addr,
  name: '',
  serviceData: {uuid ?? Uuid.parse('fffa'): serviceData(msg)},
  manufacturerData: Uint8List(0),
  rssi: rssi,
  serviceUuids: [uuid ?? Uuid.parse('fffa')],
);

/// Bluetooth that scans when asked; what it hears a test puts in ([scan]).
class FakeScanBle implements BleIo {
  var scans = 0;
  StreamController<DiscoveredDevice>? scan;

  @override
  Stream<BleStatus> get statusStream => Stream.value(BleStatus.ready);

  @override
  Stream<DiscoveredDevice> scanForDevices({required List<Uuid> withServices, ScanMode scanMode = ScanMode.balanced, bool requireLocationServicesEnabled = true}) {
    scans++;
    return (scan = StreamController<DiscoveredDevice>()).stream;
  }

  @override
  dynamic noSuchMethod(Invocation i) => throw UnimplementedError('${i.memberName}');
}

/// The DroneScout listening, its bridge heard (its label [label]) and relaying [n] made-up drones,
/// as its row and page show them: the fields its scan fills, set straight.
void dsRelaying(Model m, int n, {String label = 'Porch'}) {
  final ds = DroneScout.I, t = DateTime.now();
  ds
    ..on = true
    ..listening = true
    ..error = ''
    ..bridgeAt = t
    ..bridgeRssi = -49
    ..bridgeLabel = label;
  for (var i = 0; i < n; i++) {
    final mac = 'D4:0A:11:22:33:1$i';
    ds.heard[mac] = DsDrone(mac, t)
      ..home = mac
      ..rssi = -52
      ..note = DsNote(radio: const ['wifi', 'ble5', 'nan'][i % 3], rssi: -64 - 5 * i, kind: i == 1 ? 'addon' : 'drone');
    m.ingestDrone({
      'mac': mac,
      'id': 'ZZZZA00000000${10 + i}',
      'idt': 1,
      'src': 'phone',
      'rssi': -64 - 5 * i,
      'last': m.now,
      'live': true,
      'lat': 40.1 + i * 0.001,
      'lon': -74.2,
      'hagl': 41.0 + 12 * i,
      'spd': 12.5 - i,
    }, notify: false);
  }
  ds.notifyListeners();
}
