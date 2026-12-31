// What a Recon on a radio's USB says in every one of its modules, for the car screen's pages
// (car_pages_test.dart): made up, as the firmware prints it. Every name, address and place in it is
// nobody's.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_reactive_ble/flutter_reactive_ble.dart';
import 'package:image/image.dart' as img;
import 'package:ouispy_mesh/data/ble_io.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/capture.dart';
import 'package:ouispy_mesh/data/dronescout.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/data/mcp_chat.dart';
import 'package:ouispy_mesh/data/mcp_grants.dart';
import 'package:ouispy_mesh/data/mcp_intel.dart';
import 'package:ouispy_mesh/data/mcp_reports.dart';
import 'package:ouispy_mesh/data/mcp_settings.dart';
import 'package:ouispy_mesh/data/meshtastic_ble.dart' show mtService;
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/net_finder.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/radiacode.dart';
import 'package:ouispy_mesh/data/rotor_mic.dart';
import 'package:ouispy_mesh/data/talk.dart';
import 'package:ouispy_mesh/data/talk_audio.dart';
import 'package:ouispy_mesh/data/talk_chat.dart';

import 'car_town.dart';
import 'fpv_fixtures.dart';

double get _wall => DateTime.now().millisecondsSinceEpoch / 1000;
void _say(String tag, Map<String, Object?> m) => Board.I.feed('$tag ${jsonEncode(m)}');
String _mac(int a, int i) => '02:5A:${a.toRadixString(16).padLeft(2, '0').toUpperCase()}:10:00:${i.toRadixString(16).padLeft(2, '0').toUpperCase()}';

/// The radio's own Bluetooth: two boards and two Meshtastic radios in range.
class CarBle implements BleIo {
  static DiscoveredDevice _near(int i, String name, int rssi) =>
      DiscoveredDevice(id: _mac(9, i), name: name, serviceData: const {}, manufacturerData: Uint8List(0), rssi: rssi, serviceUuids: const []);

  @override
  Stream<BleStatus> get statusStream => Stream.value(BleStatus.ready);

  @override
  Stream<DiscoveredDevice> scanForDevices({required List<Uuid> withServices, ScanMode scanMode = ScanMode.balanced, bool requireLocationServicesEnabled = true}) => Stream.fromIterable(
    withServices.contains(mtService)
        ? [_near(1, 'Rover_4c19', -58), _near(2, 'Gate_77e0', -81)]
        : [_near(3, 'OUI-SPY Recon $townRecon', -49), _near(4, 'OUI-SPY 0C5A11', -74)],
  );

  /// One asked for does not come up: too far away.
  @override
  Stream<ConnectionStateUpdate> connectToDevice({required String id, Map<Uuid, List<Uuid>>? servicesWithCharacteristicsToDiscover, Duration? connectionTimeout}) async* {
    yield ConnectionStateUpdate(deviceId: id, connectionState: DeviceConnectionState.connecting, failure: null);
    await Future<void>.delayed(const Duration(seconds: 4));
    yield ConnectionStateUpdate(deviceId: id, connectionState: DeviceConnectionState.disconnected, failure: null);
  }

  @override
  Future<void> clearGattCache(String deviceId) async {}

  @override
  dynamic noSuchMethod(Invocation i) => throw UnimplementedError('${i.memberName}');
}

/// The fleet: a wardriver in the truck, a board in the woods and a radar at home, heard over the mesh
/// (what each runs is the last letter of its build).
void boardFleet(Model m) {
  final (la, lo) = townAt(0, 0);
  final (wa, wo) = townAt(-380, 230);
  final (ga, go) = townAt(420, -190);
  m.ingestFleet({
    'nodes': [
      {'id': townRecon, 'alias': 'Recon', 'lat': la, 'lon': lo, 'online': true, 'age': 1, 'color': 190, 'cfg': {'fw': 'Dec12 23:45:10R', 'bat': 91}},
      {'id': 'A2C402', 'alias': 'Rover', 'lat': wa, 'lon': wo, 'online': true, 'age': 4, 'color': 320, 'rssi': -71, 'cfg': {'fw': 'Dec12 23:45:10W', 'bat': 64}},
      {'id': 'A2C403', 'alias': 'North ridge', 'lat': ga, 'lon': go, 'online': true, 'age': 9, 'color': 90, 'rssi': -88, 'cfg': {'fw': 'Dec12 23:45:10U', 'bat': 37}},
      {'id': 'A2C404', 'alias': 'Barn radar', 'online': true, 'age': 2, 'color': 60, 'rssi': -64, 'cfg': {'fw': 'Nov30 14:02:11N'}},
    ],
  }, src: 'mesh'); // (kept beside what the board here says of itself)
}

/// What was caught raised alerts.
void boardAlerts(Model m) {
  final now = m.now;
  for (final (i, (mac, descr, dom, rssi)) in const [
    ('02:25:DF:11:22:33', 'WatchGuard Video cam', 'wifi', -69),
    ('02:7A:62:0C:44:19', 'Axon body cam', 'ble', -58),
  ].indexed) {
    m.ingestDet({'mac': mac, 'ts': now - 60 + i * 50, 'node': townRecon, 'type': dom == 'ble' ? 'BLE' : 'WIFI', 'match': 'sig', 'descr': descr, 'dom': dom, 'rssi': rssi, 'source': 'usb', 'new': true});
  }
}

var _another = 0;

/// Another one just caught: a device never heard before, each time.
void boardAlert(Model m) => m.ingestDet({
  'mac': _mac(7, ++_another), 'ts': m.now, 'node': townRecon, 'type': 'BLE', 'match': 'sig', 'descr': 'Axon body cam', 'dom': 'ble', 'rssi': -55, 'source': 'usb', 'new': true,
});

/// The device it hunts, walked round and loud by now.
Future<void> boardHunt({String mac = '02:7A:62:0C:44:19'}) async {
  Board.I.feed('OK fox target $mac');
  for (final (i, r) in const [-88, -84, -85, -79, -74, -76, -70, -66, -67, -61, -58].indexed) {
    _say('FOX', {'target': mac.toLowerCase(), 'rssi': r, 'ago': 90, 'tracking': true, 'buzzer': true, 'led': true});
    if (i.isOdd) await Future<void>.delayed(const Duration(milliseconds: 15));
  }
}

/// Open networks, some that really reach the internet.
void boardNets() {
  void say(String tag, Map<String, Object?> m) => NetFinder.I.line('$tag ${jsonEncode(m)}');
  void net(int i, String ssid, int ch, int rssi, String res, (double, double) at, {String? why, String? host, int? ms, int age = 3}) {
    final (la, lo) = townAt(at.$1, at.$2);
    say('NET', {'mac': _mac(1, i).toLowerCase(), 'ssid': ssid, 'ch': ch, 'rssi': rssi, 'res': res, 'adv': '', 'why': ?why, 'host': ?host, 'ms': ?ms, 'tries': 1, 'lat': la, 'lon': lo, 'age': age, 'seen': 900});
  }

  say('NETST', {'on': 1, 'st': 'idle', 'ssid': '', 'n': 6, 'inet': 2, 'portal': 1, 'fail': 2, 'open': 6, 'rssi': -80, 'retry': 30});
  net(1, 'Corner Cafe Guest', 6, -52, 'inet', (40, 30), ms: 1410);
  net(2, 'Public Library', 36, -61, 'inet', (-70, 90), ms: 2230);
  net(3, 'Hotel Lobby', 44, -66, 'portal', (120, -40), host: 'login.hotel.example', ms: 1800);
  net(4, 'Old Router', 1, -72, 'nouplink', (-120, -60), why: 'DNS does not answer', ms: 4000);
  net(5, 'Workshop', 11, -78, 'nojoin', (90, -120), why: 'join refused (203)');
  net(6, 'Laundromat', 11, -83, '', (200, 60), age: 9);
}

/// The check of one of them under way: joined, given an address, its web page asked for.
void boardNetCheck() => NetFinder.I.line('NETST ${jsonEncode({'on': 1, 'st': 'http', 'ssid': 'Corner Cafe Guest', 'mac': _mac(1, 1).toLowerCase(), 'ch': 6, 'rssi': -52, 'ms': 2100, 'n': 6, 'inet': 2, 'portal': 1, 'fail': 2, 'open': 6, 'retry': 30})}');

/// People's phones asking for networks by name.
void boardProbes() {
  const asks = ['CoffeeHouse', 'Home-5G', '', 'AirportFree', 'Guest', '', 'GymWifi', 'CoffeeHouse', 'Office', ''];
  for (var i = 0; i < 46; i++) {
    final s = asks[(i * 7) % asks.length];
    final m = {'mac': _mac(2, i % 17), 'rssi': -52 - (i * 5) % 38, 'ch': const [1, 6, 11, 149][i % 4], 'band': i % 4 == 3 ? '5g' : '2g', if (s.isNotEmpty) 'ssid': s};
    Probes.I.line('PROBE ${jsonEncode(m)}', ts: _wall - 150 + i * 3.2);
  }
}

/// A capture running, with files on the card.
void boardCapture() {
  final rnd = math.Random(3);
  String hex(int k) => List.generate(k, (_) => rnd.nextInt(16).toRadixString(16)).join().toUpperCase();
  const aps = [('CoffeeHouse', 6), ('Home-5G', 1), ('Guest', 11), ('PrinterSetup', 6), ('', 1)];
  for (var i = 0; i < 180; i++) {
    final roll = rnd.nextDouble();
    final (s, ch) = aps[rnd.nextInt(aps.length)];
    final a = _mac(3, rnd.nextInt(9)), b = _mac(4, rnd.nextInt(9));
    final m = roll < 0.36
        ? {'r': 'w2', 'ch': ch, 'rssi': -40 - rnd.nextInt(50), 't': 'beacon', 'da': 'FF:FF:FF:FF:FF:FF', 'sa': a, 'bss': a, if (s.isNotEmpty) 'ssid': s, 'len': 180 + rnd.nextInt(160)}
        : roll < 0.5
        ? {'r': 'w2', 'ch': ch, 'rssi': -50 - rnd.nextInt(40), 't': 'qos-data', 'da': b, 'sa': a, 'bss': a, 'len': 60 + rnd.nextInt(1400)}
        : roll < 0.64
        ? {'r': 'w5', 'ch': const [36, 44, 149][rnd.nextInt(3)], 'rssi': -55 - rnd.nextInt(35), 't': 'beacon', 'da': 'FF:FF:FF:FF:FF:FF', 'sa': a, 'bss': a, 'ssid': 'Home-5G', 'len': 220 + rnd.nextInt(120)}
        : roll < 0.74
        ? {'r': 'zb', 'ch': 15, 'rssi': -60 - rnd.nextInt(30), 't': 'data', 'seq': rnd.nextInt(256), 'pan': '1A62', 'da': '0000', 'sa': hex(4), 'len': 20 + rnd.nextInt(80)}
        : {'r': 'ble', 'ch': const [37, 38, 39][rnd.nextInt(3)], 'rssi': -45 - rnd.nextInt(50), 't': 'adv', 'sa': a, 'rnd': 1, if (i % 3 == 0) 'ssid': 'Headphones', 'len': 20 + rnd.nextInt(19)};
    Capture.I.line('PKT ${jsonEncode(m)}', ts: _wall - (180 - i) * 0.05);
  }
  Capture.I.line('PKTSTAT ${jsonEncode({'on': 1, 'w2': 4821, 'w5': 1904, 'zb': 212, 'ble': 2377, 'shown': 1440, 'drop': 0, 'rate': 20, 'file': 'cap-0007.pcapng', 'fbytes': 3481200, 'ram': 0, 'card': 1})}', ts: _wall);
  for (final (n, z) in const [('cap-0007.pcapng', 3481200), ('cap-0006.pcapng', 18220544), ('cap-0005.pcapng', 902144)]) {
    _say('CAPFILE', {'name': n, 'size': z});
  }
  Board.I.feed('OK capfiles 3');
}

/// A speaker and a microphone that make no sound.
class QuietAudio extends TalkAudio {
  @override
  bool get supported => true;
  @override
  Future<bool> playStart() async => true;
  @override
  Future<int> play(Int16List pcm) async => 0;
  @override
  Future<void> playStop() async {}
  @override
  Future<bool> micPermission({bool ask = true}) async => true;
  @override
  Future<bool> micStart(void Function(Int16List pcm) onPcm) async => true;
  @override
  Future<void> micStop() async {}
}

/// TALK's own sound and files, in [dir]: the board answers what it is asked.
Future<void> boardTalkReady(Directory dir) async {
  Talk.I
    ..audio = QuietAudio()
    ..ask = ((_) async => true)
    ..folder = (() async => dir);
  TalkChat.I
    ..ask = ((_) async => true)
    ..folder = (() async => dir);
  await Talk.I.load();
  await TalkChat.I.load();
  final now = _wall;
  Talk.I.overs.addAll([
    for (final (i, (id, s, r)) in const [('A2C402', 4.2, -58), ('A2C403', 2.6, -77), ('A2C402', 7.8, -61), ('A2C403', 3.1, -80)].indexed)
      TalkOver(file: 'made-up-$i.wav', id: id, t: now - 40 - i * 95, secs: s, rssi: r, ch: 4),
  ]);
}

/// A radio in the fleet talking, and what was written.
void boardTalk(Model m) {
  _say('TALKST', {'state': 'rx', 'refused': 0, 'peer': 'A2C402', 'src': 'dev', 'ch': 4, 'mhz': 2427, 'enc': 1, 'cipher': 'AES-256-GCM'});
  final info = ChatInfo(ver: 1, icon: 4, colour: 3, members: [townRecon, 'A2C402', 'A2C403'], name: 'North lot');
  _say('CHATINFO', {'from': 'A2C402', 'to': '*', 'g': '6A11F0', 'mid': 90, 'b': base64Encode(info.encode()), 'mine': 0, 'old': 0});
  _say('CHAT', {'from': 'A2C403', 'to': '*', 'g': '6A11F0', 'mid': 91, 'text': 'two trucks at the gate, no plates', 'mine': 0, 'old': 0, 'rssi': -70, 'tm': 3});
  _say('CHAT', {'from': 'A2C402', 'to': '*', 'mid': 101, 'text': 'parked at the north lot, mesh looks good from here', 'mine': 0, 'old': 0, 'rssi': -58});
  _say('CHAT', {'from': townRecon, 'to': '*', 'mid': 102, 'text': 'copy, heading over now', 'mine': 1, 'old': 0, 'rssi': 0});
  _say('CHAT', {'from': 'A2C403', 'to': townRecon, 'mid': 103, 'text': 'drone over the ridgeline again, same one as earlier', 'mine': 0, 'old': 0, 'rssi': -77});
  for (final (id, fp) in const [('A2C402', '0011223344556677'), ('A2C403', '8899AABBCCDDEEFF')]) {
    _say('CHATKEY', {'id': id, 'fp': fp, 'state': 'ok'});
  }
  _say('CHATACK', {'mid': 102, 'by': 'A2C402'});
  _say('CHATACK', {'mid': 102, 'by': 'A2C403'});
}

/// A made-up picture, as a camera's: hills under a low sun.
Uint8List boardPhoto([int w = 640, int h = 400]) {
  final im = img.Image(width: w, height: h);
  for (var y = 0; y < h; y++) {
    for (var x = 0; x < w; x++) {
      im.setPixelRgb(x, y, 40 + 150 * y ~/ h, 60 + 60 * y ~/ h, 130 - 80 * y ~/ h);
    }
  }
  img.fillCircle(im, x: w * 3 ~/ 4, y: h * 2 ~/ 5, radius: h ~/ 10, color: img.ColorRgb8(255, 214, 120));
  for (var k = 0; k < 3; k++) {
    for (var x = 0; x < w; x++) {
      final top = (h * (0.55 + k * 0.13) + math.sin(x / w * 7 + k * 2) * h * 0.06).round();
      img.drawLine(im, x1: x, y1: top, x2: x, y2: h - 1, color: img.ColorRgb8(34 - k * 8, 66 - k * 16, 58 - k * 12));
    }
  }
  return img.encodeJpg(im, quality: 80);
}

/// A picture in the fleet's conversation, from the truck.
void boardPicture() {
  final b = boardPhoto(320, 200);
  for (var o = 0; o < b.length; o += 600) {
    _say('CHATPICD', {'from': 'A2C402', 'mid': 120, 'o': o, 'b': base64Encode(b.sublist(o, math.min(o + 600, b.length)))});
  }
  _say('CHATPIC', {'from': 'A2C402', 'to': '*', 'mid': 120, 'n': 6, 'size': b.length, 'mine': 0, 'old': 0, 'rssi': -60});
}

/// Its signal generator, set up and off the air: [kind] wifi, ble or cw.
void boardSiggen([String kind = 'wifi']) => _say('SIGGEN', {
  'ev': 'state', 'why': '', 'open': 1, 'want': 0, 'state': 'off', 'kind': kind, 'ch': kind == 'wifi' ? 6 : 37, 'mhz': kind == 'wifi' ? 2437 : 2402,
  'att': 16, 'attmax': 15, 'rate': kind == 'wifi' ? '6M' : '1M', 'duty': 'full', 'seq': 2,
});

/// MCP on with most of its grants and a model on the network: a question it answered with what it asked the
/// app and the Recon, two reports, and what it made of a device.
Future<void> boardMcp() async {
  final s = McpSettings.I, a = McpAccess.I, now = _wall;
  McpGate.I.watch(a, s);
  await s.setProvider(LlmKind.ollama);
  await s.setOllamaUrl('192.168.1.20');
  await s.setModel(LlmKind.ollama, 'qwen3:8b');
  for (final k in const ['on', 'devices', 'drones', 'wardrive', 'sensors', 'mesh']) {
    await a.set(k, true);
  }
  McpChat.I.items
    ..clear()
    ..addAll([
      AskItem('Which body cams were near the north lot today?'),
      ToolItem('app_devices', {'find': 'cam', 'hours': 12})
        ..done = true
        ..result = 'Axon body cam  02:7A:62:0C:44:19  BLE  -58 dBm  14 times\nWatchGuard Video cam  02:7A:62:0C:51:07  WIFI  -71 dBm  6 times\nRing doorbell  WIFI  -80 dBm  2 times',
      ToolItem('recon_command', {'command': 'wd status'})
        ..done = true
        ..result = 'OK wd on, 629 devices, GPS fix',
      ReplyItem(
        'Two. An **Axon body cam** was heard 14 times, loudest at `-58 dBm` near the truck, and a hidden **WatchGuard Video** network 6 times by the gate. Both are still in range.',
        'qwen3:8b',
      ),
      NoteItem('LOCATION is off: where they were is not in the answer.'),
    ]);
  McpReports.I
    ..every = ReportEvery.hours
    ..hours = 6
    ..last = now - 3 * 3600
    ..reports.clear()
    ..reports.addAll([
      McpReport(
        at: now - 3 * 3600,
        from: now - 9 * 3600,
        until: now - 3 * 3600,
        model: 'qwen3:8b',
        text: 'New devices: 41 networks and 12 Bluetooth devices.\nAlerts: an Axon body cam by the truck, a separated AirTag twice.\nDrones: none.\nProbes: one phone asked for Airport Free Wi-Fi.\n'
            'Wardrive: 6.2 miles, 629 devices placed.\nMesh: all nodes up.\nSensors: two people at the hall radar until 18:10.\nNothing else stands out.',
      ),
      McpReport(at: now - 9 * 3600, from: now - 15 * 3600, until: now - 9 * 3600, text: 'The model at 192.168.1.20 did not answer.', error: true),
    ]);
  McpIntel.I.notes['02:7A:62:0C:44:19'] = IntelNote(
    mac: '02:7A:62:0C:44:19',
    at: now - 600,
    model: 'qwen3:8b',
    text: 'Maker: Axon Enterprise.\nLikely: a body-worn camera.\nWhy it may matter: an officer is near, and it may be recording.\nSure: fairly, by its maker prefix and its name.',
  );
}

/// What [boardMcp] switched on, off again.
Future<void> boardMcpOff() async {
  await McpAccess.I.set('on', false);
  McpChat.I.items.clear();
  McpReports.I.reports.clear();
  McpIntel.I.notes.clear();
}

/// A radar on its Grove port, two people before it.
void boardGrove([String unit = 'radar']) {
  switch (unit) {
    case 'radar':
      Board.I.feed('SENSOR {"port":"i2c","sda":9,"scl":8,"unit":"MR60BHA2","list":"mr60@6E"}');
      Board.I.feed('SENSOR {"s":"mr60","a":110,"id":"198D1C","pres":1,"dist":0.84,"hr":72,"br":14,"n":2,"lux":38,"tg":[[0.31,0.80,0.05],[-0.50,1.90,0.00]],"rng":6.0,"fov":120,"vr":1.5}');
    case 'thermal':
      const w = 32, h = 24;
      final px = base64Encode([
        for (var y = 0; y < h; y++)
          for (var x = 0; x < w; x++)
            (28 + 205 * math.exp(-(math.pow((x - 13) / 3.2, 2) + math.pow((y - 8) / 3.4, 2))) + 170 * math.exp(-(math.pow((x - 13) / 6.5, 2) + math.pow((y - 21) / 6.0, 2))) + 60 * math.exp(-math.pow((x - 27) / 2.0, 2)) + (x * 7 + y * 13) % 9).round().clamp(0, 255),
      ]);
      Board.I.feed('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"THERMAL","list":"mlx90640@33"}');
      Board.I.feed('SENSOR {"s":"mlx90640","a":51,"cols":$w,"rows":$h,"tmax":36.2,"tmin":21.4,"tc":29.1,"amb":24.3,"px":"$px"}');
    case 'env':
      Board.I.feed('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"ENV III","list":"sht30@44 qmp6988@70"}');
      Board.I.feed('SENSOR {"s":"sht30","a":68,"t":23.41,"h":44.2}');
      Board.I.feed('SENSOR {"s":"qmp6988","a":112,"p":1013.2}');
    case 'synth':
      Board.I.feed('SENSOR {"port":"synth","pin":8,"unit":"SYNTH","list":"synth"}');
      Board.I.feed('SENSOR {"s":"synth","a":0,"prog":1,"vol":60,"rev":0}');
  }
}

/// A radar node's last minutes on the mesh.
var _senseSaid = 100;
void boardMeshSensor(Model m) {
  final now = m.now, told = m.sensors.containsKey('A2C404'); // (its last minutes said once, then what it says now)
  m.ingestDet({'mac': '02:53:4E:A2:C4:04', 'ts': now - 30, 'node': 'A2C404', 'type': 'SENSE', 'match': 'radar', 'descr': 'PERSON 0.8m HR72 BR14 x2', 'dom': 'sense', 'rssi': null, 'source': 'mesh'});
  for (var i = told ? 0 : 20; i >= 0; i--) {
    final there = i <= 12;
    m.ingestSense({
      'node': 'A2C404', 'seq': told ? ++_senseSaid : _senseSaid - i, 'ev': 0, 'kind': 'radar', 'pres': there ? 1 : 0,
      if (there) ...{'hr': 70 + (i % 5), 'br': 13 + (i % 3), 'dist': 0.8 + i * 0.01, 'n': 2, 'tg': [[0.12, 0.85, 0.0], [-1.2, 2.4, 0.3]]} else 'n': 0,
      'lux': 40 + i, 'fov': 120, 'rng': 6.0, 'vr': 1.5,
    }, now - i * 15);
  }
}

/// A radiation detector over Bluetooth.
void boardRadiacode() {
  final r = Radiacode.I
    ..id = 'AA:BB'
    ..name = 'RadiaCode-110#RC-110-000000'
    ..state = RcState.up
    ..unheard = false
    ..heardAt = DateTime.now()
    ..settings = const RcSettings(sound: true, vibro: false, brightness: 6, alarm1: 0.4, alarm2: 1)
    ..error = '';
  r.now
    ..cps = 12.5
    ..rate = 0.142
    ..cpsErr = 5
    ..rateErr = 9
    ..dose = 3.21
    ..temp = 21.5
    ..battery = 86;
  if (r.history.isEmpty) r.history.addAll([for (var i = 0; i < 120; i++) 12 + 3 * math.sin(i / 6)]);
}

/// A DroneScout bridge on a roof near by, relaying the drone overhead.
void boardDroneScout(String drone) {
  final t = DateTime.now();
  DroneScout.I
    ..on = true
    ..listening = true
    ..bridgeAt = t
    ..bridgeRssi = -61
    ..bridgeLabel = 'Roof bridge'
    ..heard[drone] = (DsDrone(drone, t)
      ..home = drone
      ..rssi = -61
      ..note = DsNote.parse('DS WIFI B -74 drone'));
}

/// Wi-Fi 2.4 on a busy street, spectrum after spectrum (the firmware's own state and band lines).
void boardSdr({int spectra = 220}) {
  for (final l in File('test/sdr_console.txt').readAsLinesSync()) {
    if (l.startsWith('SDRBAND ')) Board.I.feed(l);
  }
  Board.I.feed(
    'SDR {"st":"run","on":1,"by":2,"band":"wifi24","bname":"WI-FI 2.4","ch":"ALL","chi":0,"nch":14,"f":2442,"rc":0,"rate":80000000,"bins":1024,"gain":-1,"gmax":84,"det":"max","hold":1,"bw":0,"lock":1,"slot":0,"card":2,"fps":200,"bad":0,"usb":1,"stream":4,"inst":-1,"err":""}',
  );
  final r = math.Random(5);
  for (var n = 0; n < spectra; n++) {
    final sig = [(2437.0, 17.0, 146 + r.nextInt(10)), if (n % 37 < 22) (2412.0, 17.0, 124 + r.nextInt(10)), if (n % 29 < 15) (2462.0, 17.0, 132 + r.nextInt(8)), (2402.0, 1.2, r.nextInt(10) < 4 ? 138 : 70), (2480.0, 1.2, r.nextInt(10) < 3 ? 134 : 70)];
    final d = List<int>.generate(128, (i) {
      final mhz = 2442 - 40 + (i + 0.5) * 80 / 128;
      var v = 64 + r.nextInt(7);
      for (final (c, w, lvl) in sig) {
        final dd = (mhz - c).abs();
        v = math.max(v, dd <= w / 2 ? lvl - r.nextInt(7) : (dd <= w / 2 + 1.3 ? lvl - 26 - r.nextInt(6) : 0));
      }
      return v.clamp(0, 255);
    });
    _say('SDRS', {
      'seq': n, 'f': 2442, 'sr': 80000000, 'n': 128, 'det': 1, 'fl': 62, 'd': base64Encode(d),
      'fx': [{'k': 'wifi', 'f': 2437, 'l': '6', 'db': 41, 'w': 20}, if (n % 29 < 15) {'k': 'wifi', 'f': 2462, 'l': '11', 'db': 34, 'w': 20}, {'k': 'ble', 'f': 2402, 'l': '37', 'db': 31, 'w': 2}],
    });
  }
}

/// The 5.8 GHz receiver: a pass over the channels with a drone on A1, then its picture.
Future<void> boardFpv() async {
  final f = Fpv.I..setEnabled(true, watch: true);
  fpvFeedPass(f, (_) {});
  for (var n = 1; n < 4; n++) {
    for (var y = 0; y < fpvH; y++) {
      f.feedBytes(linkPacket(linkRow, n, y, [0, for (var x = 0; x < fpvW; x++) _view(x / fpvW, y / fpvH)]));
    }
    f.feedBytes(linkPacket(linkInfo, n, 0, fpvInfoPayload(fpvCh('A1'), gain: 34, power: 84, error: 0, scanning: false, rows: 168)));
    await Future<void>.delayed(const Duration(milliseconds: 60));
  }
}

/// A grey view from the air: a sky, hills, a road running off to them.
int _view(double x, double y) {
  final hill = 0.44 + 0.05 * math.sin(x * 9) + 0.03 * math.sin(x * 23 + 1);
  if (y < hill) return (205 - 90 * y / hill).round();
  final d = (y - hill) / (1 - hill), half = 0.012 + 0.2 * d;
  final off = (x - 0.52 - 0.05 * math.sin(d * 3)).abs();
  if (off < half) return off < half * 0.04 && (d * 22).floor().isEven ? 220 : 96 + (30 * d).round();
  final field = (x * 14 / (d + 0.3)).floor() + (math.log(d + 0.05) * 7).floor();
  return (field.isEven ? 62 : 78) + (26 * d).round();
}

/// A rotor's comb in what its microphone hears.
void boardRotor() {
  RotorMic.I
    ..listening = true
    ..level = -38
    ..mark = const RotorMark(on: true, hz: 182, harmonics: 7, rise: 21);
  final r = math.Random(11);
  for (var row = 0; row < 90; row++) {
    final codes = List<int>.generate(160, (i) => 78 + r.nextInt(10) + (i < 8 ? 20 - 2 * i : 0));
    for (var h = 1; h <= 12; h++) {
      final c = (h * 182 / 37.5).round();
      if (c < 160) codes[c] = 124 - 2 * h + r.nextInt(6);
    }
    final wave = <int>[];
    for (var i = 0; i < 128; i++) {
      final v = (90 * math.sin(i / 128 * 2 * math.pi * 6)).round(), n = r.nextInt(16);
      wave
        ..add((v - n) & 0xff)
        ..add((v + n) & 0xff);
    }
    _say('MICW', {'seq': row, 'span': 6000, 'n': 160, 'fl': 80, 'lv': -38.0, 'd': base64Encode(codes), if (row.isOdd) 'w': base64Encode(wave), 'rot': 182.0, 'hm': 0x7f});
  }
}
