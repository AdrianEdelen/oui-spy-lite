// What is on the other end of the console, and what it is saying. Reads a Backend's
// console lines and recognises the board (an OUI-SPY mesh detector, an OUI-SPY Recon running
// Unified Blue, the legacy bare-XIAO Unified Blue wrapper) and the Unified Blue mode it runs,
// then keeps each mode's live data in bounded rings.
//
// Line formats (read-only references):
//   Recon:  oui-spy-recon-blue/lib/oui_mesh/src/rb_mesh.cpp (TLM kind:"reconblue", app, mstate;
//           RST fw "Nov04 21:21:25R"; `blue <id>`; the mesh detection line)
//   modes:  oui-spy-recon-blue/lib/blue_modes/src/raw/*.cpp (detector, foxhunter, flock-you,
//           pcap, blesniff, skyspy, axeoff), sky-spy-c5/src/main.cpp (5 GHz drones)
//   legacy: oui-spy-unified-blue/src/main.cpp (banner, FINAL BOOT MODE N)
//   mesh:   ouispy-detector src/main.cpp (TLM kind, fw suffix W/Y/S/G)
import 'dart:async';
import 'dart:convert';

import 'package:flutter/foundation.dart';

import 'alert_catalog_gen.dart';
import 'backend.dart';
import 'exp_flags.dart';
import 'fox_probe.dart';
import 'local_mesh.dart';
import 'model.dart' show deviceOfKind;
import 'recon_ctl.dart';
import 'sdr.dart' show SdrSession;
import 'settings.dart' show Settings;
import 'signatures.dart' show unifiedPresetIds;
import 'steady.dart';
import 'usb_link.dart' show assertSingleLineCmd;
import 'wardrive.dart' show Wardrive, WdMode;

export 'fox_probe.dart';
export 'recon_ctl.dart';

/// The mesh channel a board is on when it was never set: the firmware's default (oui_mesh
/// mesh.cpp mesh_loadConfig, "mesh_ch" 6; the Recon's firmware on an OUI SPY loads the same).
/// What the app assumes until the board says its own.
const meshDefaultChannel = 6;

enum BoardFamily { unknown, ouispy, recon, legacyUnified }

String familyName(BoardFamily f) => switch (f) {
  BoardFamily.ouispy => 'OUI-SPY mesh detector',
  BoardFamily.recon => 'OUI-SPY Recon',
  BoardFamily.legacyUnified => 'Unified Blue (legacy)',
  BoardFamily.unknown => 'Unknown',
};

/// What a family of board has besides its ESP32-S3. A Recon's display S3 drives an ESP32-C5
/// co-processor: 5.8 GHz FPV video, ESP-SDR, 5 GHz Wi-Fi, 802.15.4 and the Grove port all go
/// through it. An OUI SPY (a bare XIAO ESP32-S3 on the OUI SPY board, whatever it runs) has
/// the one S3 and its 2.4 GHz radio: Bluetooth, 2.4 GHz Wi-Fi and the mesh, taking turns.
bool familyHasC5(BoardFamily f) => f == BoardFamily.recon;

/// Whether the app offers the C5's screens: the FPV tab, the SDR and the Grove sensors. They
/// go while the board on this phone (USB or Bluetooth) is an OUI SPY, which has no C5 to drive;
/// they stay with a Recon, with no board on the phone (the dashboard, or nothing yet), and with
/// a bare FPV receiver (a C5 on an OUI SPY board, on USB) whatever else is linked. A board not
/// recognised yet leaves them as they were, so a relink does not flash them back for a second.
class C5Gate extends ValueNotifier<bool> {
  C5Gate() : super(true);
  static final I = C5Gate();
  Board? _board;
  bool Function() _receiver = _none;
  static bool _none() => false;

  /// Follows [b], the board the app drives; [receiver] says whether a bare FPV receiver is on
  /// USB (App.usb.isVrx).
  void watch(Board b, {bool Function()? receiver}) {
    _board?.removeListener(check);
    _board = b..addListener(check);
    _receiver = receiver ?? _none;
    check();
  }

  /// Looks again: the board changed, or a receiver came or went on USB.
  void check() {
    final b = _board;
    if (_receiver() || b == null || !b.attached || !b.local) {
      value = true;
      return;
    }
    if (b.family == BoardFamily.unknown) return;
    value = b.hasC5;
  }
}

/// The Unified Blue modes: id (as `blue <id>` and TLM `app` spell it), name, one line.
const blueModes = <(String, String, String)>[
  ('detector', 'Detector', 'BLE alert tool for specific devices'),
  ('foxhunter', 'Foxhunter', 'RSSI proximity tracker for one MAC'),
  ('flock-wifi', 'Flock-You', 'Promiscuous 2.4 GHz surveillance sniffer'),
  ('pcap', 'PCAP', 'Passive Wi-Fi packet capture'),
  ('skyspy', 'Sky Spy', 'Drone Remote ID monitor'),
  ('blesniff', 'BLE Sniff', 'Passive BLE advertising capture'),
  ('axeoff', 'AXEOFF', 'Headless Axon detector'),
  ('mesh', 'Mesh node', 'OUI-SPY Mesh relay or home, no scanning'),
];

/// The legacy wrapper numbers its modes (0 is its selector AP).
const legacyModeIds = ['selector', 'detector', 'foxhunter', 'flock-wifi', 'pcap', 'skyspy', 'blesniff', 'axeoff'];

String modeName(String id) {
  if (id.isEmpty) return '';
  if (id == 'selector') return 'Mode selector';
  for (final (i, n, _) in blueModes) {
    if (i == id) return n;
  }
  return id;
}

/// The OUI SPY build of the Recon's unified firmware (oui-spy-recon-blue/ouispy): the OUI SPY
/// board running every Unified Blue mode, with the Recon's console verbs, and no C5.
const ouispyBlueKind = 'ouispyblue';

/// The mesh detect (oui-spy-recon-blue/meshbridge): the OUI SPY build, every mode, plus a Meshtastic
/// link that carries the mesh's detections to another mesh and brings that mesh's back.
const meshDetectKind = 'meshdetect';

/// The Recon's firmware on the OUI SPY board, either build: it answers the Recon's console verbs.
bool isOuispyUnified(String k) => k == ouispyBlueKind || k == meshDetectKind;

/// What an OUI-SPY mesh detector build is, from its TLM kind.
String ouispyKindName(String k) => switch (k) {
  ouispyBlueKind => 'Unified Blue',
  meshDetectKind => 'Mesh detect',
  'wardrive' => 'Wardriver',
  'gpswd' => 'GPS wardriver',
  'gps' => 'GPS node',
  'skyspy' => 'Sky-Spy node',
  'meshlink' => 'Mesh link',
  'detector' => 'Mesh detector',
  'sensor' => 'Mesh sensor',
  _ => k,
};

/// From the build stamp's last letter (FleetNode.kind): R = Recon, else a mesh detector kind.
String kindFromFw(String fw) {
  if (fw.isEmpty) return '';
  return switch (fw[fw.length - 1]) {
    'R' => 'reconblue',
    'U' => ouispyBlueKind,
    'M' => meshDetectKind,
    'W' => 'wardrive',
    'Y' => 'gpswd',
    'S' => 'skyspy',
    'G' => 'gps',
    'L' => 'meshlink',
    'N' => 'sensor',
    _ => 'detector',
  };
}

/// A fixed-size log, oldest first inside; [items] gives newest first.
class Ring<T> {
  Ring([this.cap = 500]);
  final int cap;
  final _l = <T>[];
  void add(T v) {
    _l.add(v);
    if (_l.length > cap) _l.removeRange(0, _l.length - cap);
  }

  int get length => _l.length;
  bool get isEmpty => _l.isEmpty;
  bool get isNotEmpty => _l.isNotEmpty;
  T? get last => _l.isEmpty ? null : _l.last;
  Iterable<T> get items => _l.reversed;
  List<T> get oldestFirst => List.unmodifiable(_l);
  void clear() => _l.clear();
}

/// Delegates to [redactConsoleLine] so console ring, live tail, and board replies share one redactor.
String redact(String l) => redactConsoleLine(l);

// ---------------------------------------------------------------- per-mode records

class RssiPoint {
  RssiPoint(this.ts, this.rssi);
  final double ts;
  final int rssi;
}

class FoxEvent {
  FoxEvent(this.ts, this.what);
  final double ts;
  final String what; // acquired | reacquired | lost
}

class FoxState {
  String target = '';
  String state = ''; // searching | tracking | lost | config
  int? rssi;
  double last = 0;
  final history = Ring<RssiPoint>(500);
  final events = Ring<FoxEvent>(100);
  void clear() {
    target = '';
    state = '';
    rssi = null;
    last = 0;
    history.clear();
    events.clear();
  }
}

class PcapFrame {
  PcapFrame({
    required this.ts,
    required this.ch,
    required this.rssi,
    this.type = '',
    this.sub = '',
    this.src = '',
    this.dst = '',
    this.bssid = '',
    this.len = 0,
    this.ssid = '',
  });
  final double ts;
  final int ch, rssi, len;
  final String type, sub, src, dst, bssid, ssid;
  String get kind => sub.isEmpty ? type : '$type/$sub';
}

class PcapState {
  final frames = Ring<PcapFrame>(500);
  final byType = <String, int>{};
  final byKind = <String, int>{};
  final byChan = <int, int>{};
  int total = 0;
  Map<String, dynamic> status = {};
  double statusTs = 0;
  void clear() {
    frames.clear();
    byType.clear();
    byKind.clear();
    byChan.clear();
    total = 0;
    status = {};
    statusTs = 0;
  }

  int? get channel => (status['chan'] as num?)?.toInt();
  int? get dwell => (status['dwell'] as num?)?.toInt();
  int? get hopMask {
    final h = status['hopmask'];
    if (h is num) return h.toInt();
    if (h is String) return int.tryParse(h.replaceFirst(RegExp('^0[xX]'), ''), radix: 16);
    return null;
  }

  bool get hopping => '${status['mode'] ?? ''}'.toUpperCase() == 'HOP';
}

class Advert {
  Advert({
    required this.ts,
    this.ch,
    required this.rssi,
    required this.pdu,
    required this.addrType,
    required this.mac,
    this.name = '',
    this.svc = '',
    this.mfrId,
    this.mfrName = '',
  });
  final double ts;
  final int? ch;
  final int rssi;
  final String pdu, addrType, mac, name, svc, mfrName;
  final int? mfrId;
}

class BleDev {
  BleDev(this.mac);
  final String mac;
  String addrType = '', name = '', mfrName = '', svc = '';
  int? mfrId;
  int count = 0;
  int best = -127, rssi = -127;
  double first = 0, last = 0;
}

class BleSniffState {
  final adverts = Ring<Advert>(500);
  final devices = <String, BleDev>{};
  int total = 0;
  Map<String, dynamic> status = {};
  double statusTs = 0;
  void clear() {
    adverts.clear();
    devices.clear();
    total = 0;
    status = {};
    statusTs = 0;
  }

  int? get window => (status['scan_win'] as num?)?.toInt();
  int? get interval => (status['scan_int'] as num?)?.toInt();

  /// Devices by most recently heard.
  List<BleDev> get byLast => devices.values.toList()..sort((a, b) => b.last.compareTo(a.last));
}

class FlockDet {
  FlockDet(this.ts, this.raw);
  final double ts;
  final Map<String, dynamic> raw;
  String get method => _s(raw['detection_method']);
  int? get tier => _i(raw['detection_tier']);
  String get protocol => _s(raw['protocol']);
  String get mac => _s(raw['mac_address']).toUpperCase();
  String get oui => _s(raw['oui']);
  String get name => _s(raw['device_name']);
  int? get rssi => _i(raw['rssi']);
  int? get channel => _i(raw['channel']);
  int? get freq => _i(raw['frequency']);
  String get ssid => _s(raw['ssid']);
  bool get ble => protocol == 'ble';
}

class FlockTier {
  FlockTier(this.tier, this.method, this.beep);
  final int tier;
  final String method;
  final bool beep;
}

/// Flock-You's tiers (flockyou_promiscious.cpp TIER_*), the label when no config came yet.
const flockTierNames = ['SSID', 'OUI echo (addr1/addr3)', 'OUI (addr2)', 'Wildcard probe', 'Probe IE signature'];

class FlockState {
  final dets = Ring<FlockDet>(500);
  int? beepMask;
  int? ouiCount;
  List<FlockTier> tiers = [];
  double configTs = 0;
  void clear() {
    dets.clear();
    beepMask = null;
    ouiCount = null;
    tiers = [];
    configTs = 0;
  }

  bool tierBeeps(int t) => beepMask != null && (beepMask! >> t) & 1 == 1;
}

class DetectorDet {
  DetectorDet(this.ts, this.raw);
  final double ts;
  final Map<String, dynamic> raw;
  String get mac => _s(raw['mac_address'] ?? raw['mac']).toUpperCase();
  int? get rssi => _i(raw['rssi']);
  int? get rssiMin => _i(raw['rssi_min']);
  int? get rssiMax => _i(raw['rssi_max']);
  String get method => _s(raw['match_method'] ?? raw['detection_method']);
  String get addrType => _s(raw['addr_type']);
  String get name => _s(raw['device_name']).isNotEmpty ? _s(raw['device_name']) : _s(raw['local_name']);
  String get alias => _s(raw['alias']);
  String get signature => _s(raw['matched_signature']);
  int? get companyId => _i(raw['company_id']);
  int? get serviceUuid => _i(raw['service_uuid']);
  int? get hits => _i(raw['hit_count']);
  int? get firstMs => _i(raw['first_seen_ms']);
  int? get lastMs => _i(raw['last_seen_ms']);
  String get replay => _s(raw['replay_source']);
}

class DetectorState {
  final live = Ring<DetectorDet>(500);
  List<DetectorDet> dumpLive = [], dumpPrev = [];
  double dumpLiveTs = 0, dumpPrevTs = 0;
  String dumping = ''; // live | prev while a dump is streaming
  final _buf = <DetectorDet>[];
  Map<String, dynamic> status = {};
  double statusTs = 0;
  void clear() {
    live.clear();
    dumpLive = [];
    dumpPrev = [];
    dumpLiveTs = dumpPrevTs = 0;
    dumping = '';
    _buf.clear();
    status = {};
    statusTs = 0;
  }
}

class AxeDet {
  AxeDet(this.ts, this.mac, this.rssi, this.type, this.match, this.note);
  final double ts;
  final String mac, type, match, note;
  final int? rssi;
  bool get ble => type.startsWith('BLE');
}

class AxeState {
  final dets = Ring<AxeDet>(500);
  String state = ''; // IDLE | TRACKING
  double stateTs = 0;
  void clear() {
    dets.clear();
    state = '';
    stateTs = 0;
  }
}

class SkyDrone {
  SkyDrone(this.mac);
  final String mac;
  int? rssi;
  double? lat, lon, plat, plon;
  int? alt, channel;
  String basicId = '', band = '', src = '';
  int count = 0;
  double first = 0, last = 0;
  bool get hasPos => lat != null && lon != null && !(lat == 0 && lon == 0);
}

class SkyState {
  final drones = <String, SkyDrone>{};
  final log = Ring<SkyDrone>(500);
  Map<String, dynamic> status = {};
  double statusTs = 0;
  void clear() {
    drones.clear();
    log.clear();
    status = {};
    statusTs = 0;
  }

  List<SkyDrone> get byLast => drones.values.toList()..sort((a, b) => b.last.compareTo(a.last));
}

/// A mesh detection line ({mac, rssi, type, desc, node, dom}): Recon prints it in every
/// scanning mode once the USB feed or the mesh is on, the mesh detector always.
class MeshDet {
  MeshDet(this.ts, this.raw);
  final double ts;
  final Map<String, dynamic> raw;
  String get mac => _s(raw['mac']).toUpperCase();
  int? get rssi => _i(raw['rssi']);
  String get type => _s(raw['type']);
  String get match => _s(raw['match']);
  String get desc => _s(raw['desc']);
  String get node => _s(raw['node']);
  String get dom => _s(raw['dom']);
}

// ---------------------------------------------------------------- the commands

/// The exact console lines each mode reads.
class BlueCmd {
  static const status = 'status';
  static const version = 'CMD:VERSION';
  static const getConfig = '{"cmd":"get_config"}';
  static String pcapChan(int ch) => 'CMD:CHAN ${ch.clamp(1, 14)}';

  /// Channel n is bit n-1 (the PCAP dashboard's hopmask).
  static int hopMaskOf(Iterable<int> channels) {
    var m = 0;
    for (final c in channels) {
      if (c >= 1 && c <= 14) m |= 1 << (c - 1);
    }
    return m;
  }

  static Set<int> channelsOf(int mask) => {
    for (var c = 1; c <= 14; c++)
      if ((mask >> (c - 1)) & 1 == 1) c,
  };
  static String pcapHop(int mask) => 'CMD:HOP 0x${(mask & 0x3FFF).toRadixString(16).padLeft(4, '0')}';
  static String pcapDwell(int ms) => 'CMD:DWELL ${ms.clamp(100, 2000)}';
  static String bleWindow(int ms) => 'CMD:WINDOW ${ms.clamp(10, 2000)}';
  static String bleInterval(int ms) => 'CMD:INTERVAL ${ms.clamp(20, 4000)}';
  static const modeStatus = 'CMD:STATUS';
  static const dumpLive = 'CMD:DUMP_LIVE', dumpPrev = 'CMD:DUMP_PREV', clearLive = 'CMD:CLEAR_LIVE', clearPrev = 'CMD:CLEAR_PREV';
  static String setBeep(int tier, bool on) => '{"cmd":"set_beep","tier":$tier,"on":${on ? 1 : 0}}';
  static String setBeepMask(int mask) => '{"cmd":"set_beep_mask","mask":${mask & 0x1F}}';

  /// Recon: run a Unified Blue mode (in place on current firmware; older builds save it and
  /// reboot). Never a bare `blue`:
  /// that saves an empty mode.
  static String blue(String id) {
    if (!blueModes.any((m) => m.$1 == id)) throw ArgumentError('unknown Unified Blue mode "$id"');
    return 'blue $id';
  }

  static String mesh(bool on, String role, int ch) {
    if (role != 'home' && role != 'remote') throw ArgumentError('role is home or remote');
    return 'mesh ${on ? 1 : 0} $role ${ch.clamp(1, 11)}';
  }
}

// ---------------------------------------------------------------- the board

String _s(Object? v) => v == null ? '' : '$v';
int? _i(Object? v) => v is num ? v.toInt() : (v is String ? int.tryParse(v) : null);
double? _d(Object? v) => v is num ? v.toDouble() : (v is String ? double.tryParse(v) : null);

final _pcapRe = RegExp(r'^\[Ch(\d+) RSSI(-?\d+)dBm\] (?:SHORT len=(\d+)|([^/\s]+)/(\S+) src=(\S+) dst=(\S+) bssid=(\S+) len=(\d+)(?: ssid=(.*))?)\s*$');
final _bleRe = RegExp(r'^\[Ch(\d+|\?) RSSI(-?\d+)dBm\] ([A-Z_?]+) ([\w-]+):([0-9a-fA-F:]{17})(?: name="(.*?)")?(?: svc=(\S+))?(?: mfr=([0-9A-Fa-f]{4})\(([^)]*)\))?\s*$');
final _foxRssi = RegExp(r'^RSSI: (-?\d+) dBm');
final _foxDebug = RegExp(r'^DEBUG: (?:Target detected|Beep ON), RSSI: (-?\d+)');
final _foxTarget = RegExp(r'^(?:Received target MAC|Target MAC): ?([0-9A-Fa-f:]{17})');
final _verRe = RegExp(r'^OUI-SPY (BLE DETECTOR|PCAP|BLESNIFF) (\S+)');
final _legacyBanner = RegExp(r'OUI SPY UNIFIED FIRMWARE v?(\S+)');
final _legacyMode = RegExp(r'\[OUI-SPY\] (?:FINAL BOOT MODE: |\*\*\* BOOTING INTO FIRMWARE MODE |REBOOTING INTO MODE )(\d+)');
final _legacyStart = RegExp(r'>>> STARTING .* \(mode (\d+)\) <<<');
final _modeMgr = RegExp(r"^\[MODEMGR\] starting '([\w-]+)'");
final _okBlue = RegExp(r'^OK blue ([\w-]+|-)');
// boards print `OK mesh on home ch6` (on/off; the Recon adds a note); early builds 1/0
final _okMesh = RegExp(r'^OK mesh (on|off|\d) (\w+) ch(\d+)');
final _okBuzzVol = RegExp(r'^OK buzzvol (\d+)');
final _okBuzzCat = RegExp(r'^OK buzzcat mask=(0x[0-9a-fA-F]+)');
final _okBuzzTone = RegExp(r'^OK buzztone\s+(\S+)\s+(\S+)');
final _okAudio = RegExp(r'^OK audio (?:buzzer=)?(\d) (?:led=)?(\d)');
final _okBleScan = RegExp(r'^OK blescan (\d+)\s*%');
const _axeTypes = {'BLE_CID', 'BLE_SVC', 'BLE_MAC', 'WIFI_PROBE', 'WIFI_BEACON'};

/// A piezo tone entry reported by `BUZZCFG` or generated from shared/alert_catalog.json.
class BoardBuzzTone {
  const BoardBuzzTone({required this.id, required this.label});
  final String id;
  final String label;
}

/// An alert category entry reported by `BUZZCFG` or generated from shared/alert_catalog.json.
class BoardBuzzCat {
  BoardBuzzCat({
    required this.id,
    required this.label,
    required this.bit,
    required this.on,
    required this.tone,
    required this.defaultTone,
  });

  final String id;
  final String label;
  final int bit;
  bool on;
  String tone;
  final String defaultTone;
}

/// Outcome of a board command that waits for an explicit `OK` or `ERR` reply.
class BoardCmdResult {
  const BoardCmdResult.ok(this.reply) : ok = true, error = null;
  const BoardCmdResult.fail(this.error, {this.reply}) : ok = false;

  final bool ok;
  final String? reply;
  final String? error;
}

class Board extends ChangeNotifier {
  Board({double Function()? clock}) : _clock = clock ?? (() => clockNow()) {
    ctl.onC5Use = (use, off) => sdrSession.c5use(use, off);
  }
  static final I = Board();
  final double Function() _clock;

  static const catBits = <String, int>{
    'hit': 0,
    'flock': 1,
    'police': 2,
    'glasses': 3,
    'tracker': 4,
    'drone': 5,
    'follow': 6,
  };

  /// Matches firmware RbAlertCat bit layout (hit=0, flock=1, police=2, glasses=3, tracker=4, drone=5, follow=6).
  static int catMaskFromSettings(Settings s) =>
      (s.sndHit ? 1 << 0 : 0) |
      (s.sndFlock ? 1 << 1 : 0) |
      (s.sndPolice ? 1 << 2 : 0) |
      (s.sndGlasses ? 1 << 3 : 0) |
      (s.sndTracker ? 1 << 4 : 0) |
      (s.sndDrone ? 1 << 5 : 0) |
      (s.sndFollow ? 1 << 6 : 0);

  /// Called once per connection when Lite firmware is first detected.
  void Function()? onLiteFwReady;

  /// Called after TLM or RST updates authoritative board state.
  void Function()? onBoardStateSync;

  final _busyOps = <String>{};
  bool isBusy(String key) => _busyOps.contains(key);
  bool get anyBusy => _busyOps.isNotEmpty;

  Future<T> runOp<T>(String key, Future<T> Function() fn) async {
    if (_busyOps.contains(key)) {
      throw StateError('Operation $key already in progress');
    }
    _busyOps.add(key);
    _changed(now: true);
    try {
      return await fn();
    } finally {
      _busyOps.remove(key);
      _changed(now: true);
    }
  }

  Backend? _b;
  StreamSubscription<ConsoleLine>? _sub;
  StreamSubscription<bool>? _linkSub;
  Timer? _notify;
  bool _dirty = false;

  // what it is
  BoardFamily family = BoardFamily.unknown;
  String chip = '';
  String firmware = ''; // the build stamp (RST/TLM fw) or the banner version
  String version = ''; // a mode's own version (CMD:VERSION)
  String fwKind = ''; // reconblue | detector | wardrive | gpswd | gps | skyspy
  String modeId = '';
  bool _reportedIdle = false;
  bool get reportedIdle => _reportedIdle && modeId.isEmpty;
  bool get idleOuispy => fwKind == ouispyBlueKind && reportedIdle;
  bool get localLoggingOff => attached && local && fwKind == ouispyBlueKind && ctl.wdOn == false;
  String nodeId = '';
  String pendingMode = ''; // `OK blue X — rebooting` seen, the new mode not yet heard
  // a Recon that keeps its catches for the app (rb_detlog.cpp): its TLM's boot id ('' from
  // firmware without `det since`, `alias list` and `faa list`) and its newest catch's number
  String detBoot = '';
  int detSeq = 0;
  // OUI-SPY Lite firmware state (false/null until confirmed by the board)
  bool hasLiteFw = false;
  bool _liteSynced = false;
  int? buzzVol;
  int? buzzCatMask;
  List<BoardBuzzTone>? buzzTones;
  List<BoardBuzzCat>? buzzCats;
  int? buzzCatCount;
  bool? buzzerOn;
  bool? ledOn;
  int? bleScanPct;

  List<BoardBuzzTone> get effectiveBuzzTones =>
      buzzTones ?? [for (final t in alertTones) BoardBuzzTone(id: t.id, label: t.label)];

  List<BoardBuzzCat> get effectiveBuzzCats {
    if (buzzCats != null && buzzCats!.isNotEmpty) return buzzCats!;
    return [
      for (final c in alertCategoriesByUiOrder)
        BoardBuzzCat(
          id: c.id,
          label: c.label,
          bit: c.bit,
          on: buzzCatState(c.bit) == true,
          tone: c.defaultTone,
          defaultTone: c.defaultTone,
        ),
    ];
  }

  int get _allCatMask {
    if (buzzCats != null && buzzCats!.isNotEmpty) {
      var m = 0;
      for (final c in buzzCats!) {
        if (c.bit >= 0 && c.bit < 32) m |= 1 << c.bit;
      }
      return m;
    }
    return alertAllMask;
  }

  String buzzCatTone(String id) {
    final cats = buzzCats;
    if (cats != null) {
      for (final c in cats) {
        if (c.id == id) return c.tone;
      }
    }
    return alertCategoryById(id)?.defaultTone ?? 'pip';
  }

  bool _knownBuzzCat(String cat) {
    if (catBits.containsKey(cat)) return true;
    if (!ExpFlags.customAlertTones) return false;
    if (alertCategoryById(cat) != null) return true;
    final cats = buzzCats;
    if (cats != null) return cats.any((c) => c.id == cat);
    return false;
  }

  bool _knownBuzzTone(String tone) {
    if (tone == 'default') return true;
    return effectiveBuzzTones.any((t) => t.id == tone);
  }

  bool? buzzCatState(int bit) => buzzCatMask == null ? null : ((buzzCatMask! >> bit) & 1) != 0;
  bool buzzCatOn(int bit) => buzzCatState(bit) ?? true;
  bool buzzCatNameOn(String cat) => buzzCatOn(catBits[cat] ?? 0);
  bool get isTracking => attached && modeId == 'detector' && ctl.wdOn == true;
  // its mesh
  bool? meshOn;
  String meshRole = '', meshRate = '', meshState = '';
  int? meshCh;
  // the console
  final lines = Ring<ConsoleLine>(200); // redacted
  double lastLine = 0, lastTlm = 0;
  int lineCount = 0;
  String lastRxLine = '';
  DateTime? lastRxAt;
  bool probing = false;
  double probedAt = 0;

  int? get rxAgeSeconds => lastRxAt == null ? null : DateTime.now().difference(lastRxAt!).inSeconds.clamp(0, 999999);

  String get lastRxSummary {
    if (lastRxLine.isEmpty) return '';
    final clean = lastRxLine.replaceAll(RegExp(r'[\r\n\t]+'), ' ').trim();
    if (clean.startsWith('TLM {')) {
      try {
        final j = _json(clean.substring(4));
        final app = _s(j['app']);
        final bvol = _i(j['bvol']);
        final wdRaw = j['wdon'];
        final wdon = wdRaw == null ? null : (wdRaw == true || wdRaw == 1 || wdRaw == '1');
        return 'TLM · ${app.isEmpty ? 'idle' : app}${bvol != null ? ' · vol $bvol%' : ''}${wdon != null ? (wdon ? ' · wd on' : ' · wd off') : ''}';
      } catch (_) {}
    } else if (clean.startsWith('RST {')) {
      try {
        final j = _json(clean.substring(4));
        final fw = _s(j['fw']);
        final node = _s(j['node']);
        if (fw.isNotEmpty || node.isNotEmpty) {
          return 'RST · ${fw.isNotEmpty ? fw : node}';
        }
      } catch (_) {}
    } else if (clean.startsWith('WD {')) {
      try {
        final j = _json(clean.substring(3));
        final ssid = _s(j['ssid']);
        final mac = _s(j['mac']);
        if (ssid.isNotEmpty || mac.isNotEmpty) {
          return 'WD · ${ssid.isNotEmpty ? ssid : mac}';
        }
      } catch (_) {}
    }
    return clean;
  }

  // the modes
  final fox = FoxState();
  final pcap = PcapState();
  final ble = BleSniffState();
  final flock = FlockState();
  final det = DetectorState();
  final axe = AxeState();
  final sky = SkyState();
  final meshDets = Ring<MeshDet>(500);
  /// The Recon's mode controls (no AP): fox / det / pcap / sniff / capture files.
  final ctl = ReconCtl();

  /// The phone's SDR session on this board (sdr.dart): the SDR view's switch, kept here and not
  /// in the view, so FPV can switch it off while the SDR page is out of sight.
  late final sdrSession = SdrSession(ctl.sdr, send: send, link: () => _b);

  String get modeLabel => modeName(modeId);
  bool get hasBackend => _b != null;
  bool get attached => _b?.connected ?? false;
  Stream<ConsoleLine>? get consoleStream => _b?.console.stream;
  String get transportLabel => _b?.label ?? '';
  String get viaLabel => !attached ? '' : (transportLabel == 'usb' ? 'USB' : 'Bluetooth');

  /// The time on this board's clock (s): the wall's, unless a test gave it its own.
  double get now => _clock();
  bool get recognised => family != BoardFamily.unknown || modeId.isNotEmpty;

  /// The board has a Recon's C5 co-processor ([familyHasC5]): false for an OUI SPY, and until
  /// the board is recognised.
  bool get hasC5 => familyHasC5(family);

  /// The board is an OUI SPY: one ESP32-S3, no C5 and no screen (a XIAO on the OUI SPY board
  /// running any mesh build or the legacy Unified Blue wrapper; the AtomS3 GPS builds count too).
  bool get ouiSpy => family == BoardFamily.ouispy || family == BoardFamily.legacyUnified;

  /// The board runs the Recon's unified firmware and answers its console verbs (`blue`, `fox`,
  /// `det`, `wd`, `gps phone`, the catch-ups, capture files, MCP): a Recon, or an OUI SPY on
  /// the OUI SPY build ([ouispyBlueKind]). What needs the C5 is [hasC5]'s.
  bool get unified => family == BoardFamily.recon || (family == BoardFamily.ouispy && isOuispyUnified(fwKind));

  /// The board's name in a line of text: Recon, OUI SPY, or board (not known yet).
  String get named => family == BoardFamily.recon ? 'Recon' : (ouiSpy ? 'OUI SPY' : 'board');

  /// The same with "the": "the Recon", "the OUI SPY", "the board"; [whoCap] at a line's start.
  String get who => 'the $named';
  String get whoCap => 'The $named';

  /// A one-line "what is this": the family and its mode or kind.
  String get summary {
    final f = family == BoardFamily.unknown && modeId.isNotEmpty ? 'Unified Blue' : familyName(family);
    if (family == BoardFamily.ouispy && isOuispyUnified(fwKind)) {
      final k = ouispyKindName(fwKind);
      return modeId.isEmpty ? 'OUI-SPY · $k' : 'OUI-SPY · ${fwKind == meshDetectKind ? '$k · ' : ''}${modeName(modeId)}';
    }
    if (family == BoardFamily.ouispy) return fwKind.isEmpty ? f : '$f · ${ouispyKindName(fwKind)}';
    return modeId.isEmpty ? f : '$f · ${modeName(modeId)}';
  }

  /// It follows [b] (the board on that connection).
  bool isOn(Backend b) => identical(_b, b);

  void attach(Backend b) {
    if (identical(b, _b)) return;
    detach();
    // the new board is the one forgotten into: never told around as no board at all (the
    // C5's screens would come back for a moment on every relink of an OUI SPY, C5Gate)
    _b = b;
    reset();
    _sub = b.console.stream.listen(_take);
    if (b is LocalMesh) {
      _linkSub = b.link.state.listen((up) {
        if (!up) {
          reset();
        } else {
          _changed(now: true);
        }
      });
    }
    _changed(now: true);
  }

  void detach() {
    _sub?.cancel();
    _sub = null;
    _linkSub?.cancel();
    _linkSub = null;
    _b = null;
    reset();
  }

  /// Forget everything about the board (a new one may be plugged in).
  void reset() {
    family = BoardFamily.unknown;
    _reportedIdle = false;
    chip = firmware = version = fwKind = modeId = nodeId = pendingMode = detBoot = '';
    detSeq = 0;
    hasLiteFw = false;
    _liteSynced = false;
    buzzVol = null;
    buzzCatMask = null;
    buzzTones = null;
    buzzCats = null;
    buzzCatCount = null;
    buzzerOn = null;
    ledOn = null;
    bleScanPct = null;
    meshOn = null;
    meshRole = meshRate = meshState = '';
    meshCh = null;
    reconCarMode.value = null;
    lines.clear();
    lastLine = lastTlm = probedAt = 0;
    lineCount = 0;
    lastRxLine = '';
    lastRxAt = null;
    for (final c in [fox.clear, pcap.clear, ble.clear, flock.clear, det.clear, axe.clear, sky.clear, meshDets.clear, ctl.clear]) {
      c();
    }
    _changed(now: true);
  }

  void _markLiteFw() {
    hasLiteFw = true;
    if (!_liteSynced) {
      _liteSynced = true;
      if (ExpFlags.customAlertTones && buzzCats == null && attached) {
        unawaited(send('buzzcfg'));
      }
      onLiteFwReady?.call();
    }
  }

  /// Send [cmd] and wait for an explicit `OK`/`ERR` confirmation from the board.
  /// When attached to a [LocalMesh], routes through its FIFO wire queue so concurrent
  /// commands never interleave replies or overwrite shared state.
  Future<BoardCmdResult> sendAndConfirm(
    String cmd, {
    required bool Function(String line) matchOk,
    bool Function(String line)? matchErr,
    Duration timeout = const Duration(milliseconds: 2500),
    bool quiet = false,
    bool redactReply = false,
    int maxRetries = 0,
    bool Function(String err)? retryIf,
    Duration retryDelay = const Duration(milliseconds: 350),
  }) async {
    try {
      assertSingleLineCmd(cmd);
    } catch (_) {
      return const BoardCmdResult.fail('Invalid command characters');
    }
    final b = _b;
    if (b == null || !b.connected) {
      return const BoardCmdResult.fail('Board is offline');
    }

    BoardCmdResult wrap(BoardCmdResult r) {
      if (!redactReply) return r;
      final rep = r.reply == null ? null : redactConsoleLine(r.reply!);
      if (r.ok) return BoardCmdResult.ok(rep);
      final err = r.error == null ? null : redactConsoleLine(r.error!);
      return BoardCmdResult.fail(err, reply: rep);
    }

    Future<BoardCmdResult> once() async {
      final cur = _b;
      if (cur == null || !cur.connected) {
        return const BoardCmdResult.fail('Board is offline');
      }
      if (cur is LocalMesh) {
        final res = await cur.runConfirm(
          cmd,
          matchOk: matchOk,
          matchErr: matchErr,
          timeout: timeout,
          quiet: quiet,
        );
        if (res.err != null) return BoardCmdResult.fail(res.err);
        return BoardCmdResult.ok(res.reply ?? '');
      }

      final completer = Completer<BoardCmdResult>();
      StreamSubscription<ConsoleLine>? sub;
      Timer? timer;

      void finish(BoardCmdResult res) {
        if (completer.isCompleted) return;
        timer?.cancel();
        sub?.cancel();
        completer.complete(res);
      }

      final cmdVerb = cmd.trimLeft().split(RegExp(r'\s+')).first.toLowerCase();
      sub = cur.console.stream.listen((cl) {
        if (cl.src == 'phone') return;
        final trimmed = cl.line.trim();
        if (trimmed.isEmpty) return;
        if (matchOk(trimmed)) {
          finish(BoardCmdResult.ok(trimmed));
          return;
        }
        bool isErr;
        if (matchErr != null) {
          isErr = matchErr(trimmed);
        } else if (trimmed.startsWith('ERR')) {
          final m = RegExp(r'^ERR\s+(\w+)(?::|\s|$)').firstMatch(trimmed);
          final errVerb = m?.group(1)?.toLowerCase();
          isErr = errVerb == null || errVerb == 'usage' || errVerb == 'unknown' || errVerb == cmdVerb;
        } else {
          isErr = false;
        }
        if (isErr) {
          final msg = trimmed.replaceFirst(RegExp(r'^ERR\s+'), '').trim();
          finish(BoardCmdResult.fail(msg.isEmpty ? 'Board rejected command' : msg, reply: trimmed));
        }
      });
      timer = Timer(timeout, () {
        finish(const BoardCmdResult.fail('No confirmation from board'));
      });

      final sent = quiet ? await sendQuiet(cmd) : await send(cmd);
      if (!sent) {
        finish(const BoardCmdResult.fail('Could not send command to board'));
      }
      return completer.future;
    }

    BoardCmdResult last = const BoardCmdResult.fail('No confirmation from board');
    for (var attempt = 0; attempt <= maxRetries; attempt++) {
      last = wrap(await once());
      if (last.ok) return last;
      final err = last.error ?? '';
      if (attempt < maxRetries && retryIf != null && retryIf(err)) {
        await Future<void>.delayed(retryDelay);
        continue;
      }
      break;
    }
    return last;
  }

  /// Set the hardware buzzer and LED switches on the board (confirmed by `OK audio`).
  Future<BoardCmdResult> setAudio({
    required bool buzzer,
    required bool led,
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    final res = await sendAndConfirm(
      'audio ${buzzer ? 1 : 0} ${led ? 1 : 0}',
      matchOk: _okAudio.hasMatch,
      timeout: timeout,
    );
    if (res.ok) {
      final m = _okAudio.firstMatch(res.reply ?? '');
      if (m == null || (m[1] == '1') != buzzer || (m[2] == '1') != led) {
        return BoardCmdResult.fail('Board replied ${res.reply}', reply: res.reply);
      }
      buzzerOn = buzzer;
      ledOn = led;
      _changed(now: true);
    }
    return res;
  }

  /// Push a category mute mask to OUI-SPY Lite firmware (confirmed by `OK buzzcat mask=`).
  Future<BoardCmdResult> syncBuzzCatsMask(
    int mask, {
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    if (!hasLiteFw) return const BoardCmdResult.fail('Requires OUI-SPY Lite firmware');
    final clean = ExpFlags.customAlertTones ? (mask & _allCatMask) : (mask & 0x7f);
    final res = await sendAndConfirm(
      'buzzcat mask 0x${clean.toRadixString(16).padLeft(2, '0')}',
      matchOk: _okBuzzCat.hasMatch,
      timeout: timeout,
    );
    if (res.ok) {
      final m = _okBuzzCat.firstMatch(res.reply ?? '');
      if (m != null) {
        final parsed = int.tryParse(m[1]!.substring(2), radix: 16);
        buzzCatMask = parsed;
        if (ExpFlags.customAlertTones && parsed != null && buzzCats != null) {
          for (final c in buzzCats!) {
            if (c.bit >= 0 && c.bit < 32) c.on = ((parsed >> c.bit) & 1) != 0;
          }
        }
        _markLiteFw();
        _changed(now: true);
      }
    }
    return res;
  }

  /// Set the OUI-SPY Lite hardware buzzer volume (0..100). If [pip], plays a short preview tick.
  Future<BoardCmdResult> setBuzzVol(
    int pct, {
    bool pip = false,
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    if (!hasLiteFw) return const BoardCmdResult.fail('Requires OUI-SPY Lite firmware');
    final v = pct.clamp(0, 100);
    final res = await sendAndConfirm(
      'buzzvol $v${pip ? ' pip' : ''}',
      matchOk: _okBuzzVol.hasMatch,
      timeout: timeout,
    );
    if (res.ok) {
      final m = _okBuzzVol.firstMatch(res.reply ?? '');
      if (m != null) {
        buzzVol = int.tryParse(m[1]!);
        _markLiteFw();
        _changed(now: true);
      }
    }
    return res;
  }

  /// Enable/disable a hardware alert category on OUI-SPY Lite firmware.
  Future<BoardCmdResult> setBuzzCat(
    String cat,
    bool on, {
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    if (!hasLiteFw) return const BoardCmdResult.fail('Requires OUI-SPY Lite firmware');
    if (!_knownBuzzCat(cat)) return BoardCmdResult.fail('Unknown category: $cat');
    final res = await sendAndConfirm(
      'buzzcat $cat ${on ? 1 : 0}',
      matchOk: _okBuzzCat.hasMatch,
      timeout: timeout,
    );
    if (res.ok) {
      final m = _okBuzzCat.firstMatch(res.reply ?? '');
      if (m != null) {
        final parsed = int.tryParse(m[1]!.substring(2), radix: 16);
        buzzCatMask = parsed;
        if (ExpFlags.customAlertTones && parsed != null && buzzCats != null) {
          for (final c in buzzCats!) {
            if (c.bit >= 0 && c.bit < 32) c.on = ((parsed >> c.bit) & 1) != 0;
          }
        }
        _markLiteFw();
        _changed(now: true);
      }
    }
    return res;
  }

  /// Play a category's piezo alert melody (or tone id in Experimental mode) immediately on the board.
  Future<BoardCmdResult> testBoardBeep(
    String catOrTone, {
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    if (!hasLiteFw) return const BoardCmdResult.fail('Requires OUI-SPY Lite firmware');
    final validCat = _knownBuzzCat(catOrTone);
    final validTone = ExpFlags.customAlertTones && effectiveBuzzTones.any((t) => t.id == catOrTone);
    if (!validCat && !validTone) return BoardCmdResult.fail('Unknown category: $catOrTone');
    return sendAndConfirm(
      'buzztest $catOrTone',
      matchOk: (l) => l.startsWith('OK buzztest'),
      timeout: timeout,
    );
  }

  /// Assign a piezo melody tone to a hardware alert category (confirmed by `OK buzztone`).
  Future<BoardCmdResult> setBuzzTone(
    String cat,
    String tone, {
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!ExpFlags.customAlertTones) return const BoardCmdResult.fail('Requires Experimental build');
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    if (!hasLiteFw) return const BoardCmdResult.fail('Requires OUI-SPY Lite firmware');
    if (!_knownBuzzCat(cat)) return BoardCmdResult.fail('Unknown category: $cat');
    if (!_knownBuzzTone(tone)) return BoardCmdResult.fail('Unknown tone: $tone');
    final res = await sendAndConfirm(
      'buzztone $cat $tone',
      matchOk: _okBuzzTone.hasMatch,
      timeout: timeout,
    );
    if (res.ok) {
      final m = _okBuzzTone.firstMatch(res.reply ?? '');
      if (m != null && buzzCats != null) {
        final rCat = m[1]!;
        final rTone = m[2]!;
        for (final c in buzzCats!) {
          if (c.id == rCat) c.tone = rTone;
        }
        _changed(now: true);
      }
    }
    return res;
  }

  /// Reset all board alert category tones back to catalog defaults (confirmed by `OK buzztone`).
  Future<BoardCmdResult> resetBuzzTones({
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!ExpFlags.customAlertTones) return const BoardCmdResult.fail('Requires Experimental build');
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    if (!hasLiteFw) return const BoardCmdResult.fail('Requires OUI-SPY Lite firmware');
    final res = await sendAndConfirm(
      'buzztone reset',
      matchOk: (l) => l.startsWith('OK buzztone'),
      timeout: timeout,
    );
    if (res.ok && buzzCats != null) {
      for (final c in buzzCats!) {
        c.tone = c.defaultTone;
      }
      _changed(now: true);
    }
    return res;
  }

  /// Set BLE scan duty cycle percentage (10..100) with confirmation.
  Future<BoardCmdResult> setBleScanPct(
    int pct, {
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    final v = pct.clamp(10, 100);
    final res = await sendAndConfirm(
      'blescan $v',
      matchOk: _okBleScan.hasMatch,
      timeout: timeout,
    );
    if (res.ok) {
      final m = _okBleScan.firstMatch(res.reply ?? '');
      if (m != null) {
        bleScanPct = int.tryParse(m[1]!);
        _changed(now: true);
      }
    }
    return res;
  }

  /// Set or clear BLE pairing PIN quietly so secrets never hit console ring or UI errors.
  /// Firmware accepts '-' (clear custom PIN) or 6 digits not starting with 0.
  Future<BoardCmdResult> setBlePinConfirmed(
    String pin, {
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    final clean = pin.trim();
    if (clean != '-' && !RegExp(r'^[1-9]\d{5}$').hasMatch(clean)) {
      return const BoardCmdResult.fail('PIN must be 6 digits (not starting with 0)');
    }
    return sendAndConfirm(
      'blepin $clean',
      matchOk: (l) => l.startsWith('OK blepin'),
      quiet: true,
      redactReply: true,
      timeout: timeout,
    );
  }

  /// Set or clear a device alias on the board via `alias <mac> <name|->` (works in any mode).
  Future<BoardCmdResult> setAliasConfirmed(
    String mac,
    String name, {
    Duration timeout = const Duration(milliseconds: 2500),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    if (!unified) return const BoardCmdResult.fail('Requires unified firmware');
    final cleanMac = mac.trim().toUpperCase();
    if (!RegExp(r'^([0-9A-F]{2}:){5}[0-9A-F]{2}$').hasMatch(cleanMac)) {
      return const BoardCmdResult.fail('Invalid MAC address');
    }
    final cleanName = name.replaceAll(RegExp(r'[^\x20-\x7E]'), '').trim();
    final safeName = cleanName.length > 32 ? cleanName.substring(0, 32) : cleanName;
    return sendAndConfirm(
      ReconCmd.alias(cleanMac, safeName),
      matchOk: (l) => l.startsWith('ALIAS ') && l.toUpperCase().contains(cleanMac),
      timeout: timeout,
    );
  }

  /// Switch Unified Blue mode with confirmation (`OK blue ...`).
  Future<BoardCmdResult> switchModeConfirmed(
    String id, {
    Duration timeout = const Duration(milliseconds: 4000),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    return sendAndConfirm(
      BlueCmd.blue(id),
      matchOk: _okBlue.hasMatch,
      timeout: timeout,
    );
  }

  /// Sound the Following alarm on the board if connected with Lite firmware.
  Future<void> alertBoardFollow() async {
    if (!attached || !hasLiteFw) return;
    await send('buzzalert follow');
  }

  /// Stop only the phone-local wardriving session when the board is disconnected.
  void stopLocalTrackingOffline() {
    Wardrive.I.stopSession();
    _changed(now: true);
  }

  /// Unified tracking toggle: Detector alerts + Wi-Fi/BLE logging + GPS track as one task.
  Future<BoardCmdResult> setTracking(
    bool on, {
    Duration timeout = const Duration(milliseconds: 3000),
  }) async {
    if (!attached) return const BoardCmdResult.fail('Board is offline');
    if (on) {
      if (modeId != 'detector') {
        final sw = await switchModeConfirmed('detector');
        if (!sw.ok) return sw;
        final watch = Stopwatch()..start();
        while (modeId != 'detector' && watch.elapsed < const Duration(seconds: 4)) {
          await Future<void>.delayed(const Duration(milliseconds: 100));
        }
        if (modeId != 'detector') {
          return const BoardCmdResult.fail('Detector mode did not start');
        }
      }
      final res = await sendAndConfirm(
        'wd on',
        matchOk: (l) => l.startsWith('OK wd on'),
        timeout: timeout,
      );
      if (!res.ok) return res;
      await Wardrive.I.setMode(WdMode.sessions);
      await Wardrive.I.startSession();
      _changed(now: true);
      return res;
    } else {
      final res = await sendAndConfirm(
        'wd off',
        matchOk: (l) => l.startsWith('OK wd off'),
        timeout: timeout,
      );
      if (!res.ok) return res;
      Wardrive.I.stopSession();
      _changed(now: true);
      return res;
    }
  }

  @override
  void dispose() {
    detach();
    _notify?.cancel();
    sdrSession.dispose();
    super.dispose();
  }

  void _take(ConsoleLine c) {
    if (c.src == 'phone') return; // our own commands echoed into the console
    feed(c.line, ts: c.ts, src: c.src);
  }

  // Lines arrive by the hundred a second in PCAP: coalesce the repaints.
  void _changed({bool now = false}) {
    _dirty = true;
    if (now) {
      _notify?.cancel();
      _notify = null;
      _dirty = false;
      notifyListeners();
      return;
    }
    _notify ??= Timer(const Duration(milliseconds: 250), () {
      _notify = null;
      if (_dirty) {
        _dirty = false;
        notifyListeners();
      }
    });
  }

  // ------------------------------------------------------------ sending

  Future<bool> send(String line) async {
    final b = _b;
    if (b == null || !b.connected) return false;
    return b.sendLine(line);
  }

  /// The board is on this phone (USB or Bluetooth), not reached through the dashboard.
  bool get local => _b is LocalMesh;

  /// A line not echoed into the console (the phone's GPS, once a second; or secrets like blepin).
  Future<bool> sendQuiet(String line) async {
    final b = _b;
    return b is LocalMesh ? b.sendQuiet(line) : false;
  }

  /// Ask the board for its full authoritative state on connect/reconnect: identity, telemetry,
  /// detector presets, BLE scan duty cycle, and buzzer volume.
  Future<void> probe() async {
    if (probing) return;
    probing = true;
    probedAt = _clock();
    _changed(now: true);
    try {
      final cmds = ExpFlags.customAlertTones
          ? [BlueCmd.status, 'tlm', 'buzzcfg', 'det', 'blescan', 'buzzvol']
          : [BlueCmd.status, 'tlm', 'det', 'blescan', 'buzzvol'];
      for (final (i, l) in cmds.indexed) {
        if (i > 0) await Future<void>.delayed(const Duration(milliseconds: 120));
        await send(l);
      }
      await Future<void>.delayed(const Duration(milliseconds: 1200));
    } finally {
      probing = false;
      _changed(now: true);
    }
  }

  Future<bool> modeStatus() => send(BlueCmd.modeStatus);
  Future<bool> pcapChannel(int ch) => send(BlueCmd.pcapChan(ch));
  Future<bool> pcapHop(Iterable<int> channels) {
    final m = BlueCmd.hopMaskOf(channels);
    return m == 0 ? Future.value(false) : send(BlueCmd.pcapHop(m));
  }

  Future<bool> pcapDwell(int ms) => send(BlueCmd.pcapDwell(ms));
  Future<bool> bleWindow(int ms) => send(BlueCmd.bleWindow(ms));
  Future<bool> bleInterval(int ms) => send(BlueCmd.bleInterval(ms));
  Future<bool> detDump({bool prev = false}) => send(prev ? BlueCmd.dumpPrev : BlueCmd.dumpLive);
  Future<bool> detClear({bool prev = false}) async {
    final ok = await send(prev ? BlueCmd.clearPrev : BlueCmd.clearLive);
    if (ok) {
      if (prev) {
        det.dumpPrev = [];
      } else {
        det.live.clear();
        det.dumpLive = [];
      }
      _changed(now: true);
    }
    return ok;
  }

  Future<bool> flockConfig() => send(BlueCmd.getConfig);
  Future<bool> flockSetBeep(int tier, bool on) => send(BlueCmd.setBeep(tier, on));
  Future<bool> flockSetBeepMask(int mask) => send(BlueCmd.setBeepMask(mask));

  // the Recon's mode controls (recon_ctl.dart); each verb answers with its state line
  Future<bool> foxStatus() => send(ReconCmd.fox);
  Future<bool> foxSetTarget(String mac) {
    ctl.targetAsked('', _clock());
    return send(ReconCmd.foxTarget(mac));
  }

  /// Hunt the device asking for the network [ssid] (a probe hunt, fox_probe.dart): `fox target
  /// probe`, or `probehex` for a name a console line cannot carry. False when the name cannot be
  /// hunted (empty, over 32 bytes) or the board is not reached.
  Future<bool> foxSetProbe(String ssid) {
    final l = ReconCmd.foxTargetProbe(ssid);
    if (l == null) return Future.value(false);
    ctl.targetAsked(ssid, _clock());
    return send(l);
  }

  /// Why this board cannot hunt by network ('' it has not said it cannot): its refusal on this
  /// link, or one it gave before on this app's run (the same board and firmware).
  String get probeRefusal {
    final r = ctl.probeRefused;
    if (r.isNotEmpty) return r;
    final k = _probeKey;
    return k == null ? '' : _probeRefusals[k] ?? '';
  }

  // a board's refusal of probe hunts, kept by its node and firmware while the app runs: a new
  // link to it starts with its actions greyed again
  static final _probeRefusals = <String, String>{};
  int _probeTaken = 0;
  String? get _probeKey => nodeId.isEmpty || firmware.isEmpty ? null : '$nodeId|$firmware';

  void _probeRefusalSeen() {
    final k = _probeKey;
    if (k == null) return;
    if (ctl.probeRefused.isNotEmpty) {
      _probeRefusals[k] = ctl.probeRefused;
    } else if (ctl.probeTaken != _probeTaken) {
      _probeRefusals.remove(k);
    }
    _probeTaken = ctl.probeTaken;
  }

  /// Forgets every board's refusal (tests).
  @visibleForTesting
  static void forgetProbeRefusals() => _probeRefusals.clear();
  Future<bool> foxNearby([int secs = 30]) => send(ReconCmd.foxNear(secs));
  Future<bool> foxSetBuzzer(bool on) => send(ReconCmd.foxBuzzer(on));
  Future<bool> foxSetLed(bool on) => send(ReconCmd.foxLed(on));
  /// The Recon's live sweep: ONE TURN ([once]) or CONTINUOUS (SETTINGS > MODES > FOX SWEEP there).
  Future<bool> foxSetSweepMode(bool once) {
    ctl.foxSweepMode = once ? 'once' : 'continuous';
    _changed(now: true);
    return send(ReconCmd.foxSweepMode(once));
  }
  Future<bool> foxSweep([String op = '']) => send(ReconCmd.foxSweep(op));

  /// The hunt's walk on the board, the points the app does not have yet ([from]: past that
  /// number; the newest had when not given): asked quietly on a board on the phone (every few
  /// seconds while a map shows the hunt, a page after a page while there is more), as a
  /// catch-up is. Its pages come back as FOXPT lines (fox_track.dart).
  Future<bool> foxTrackAsk({int? from}) {
    final l = ReconCmd.foxTrack(ctl.foxTrack.asking(_clock(), from: from));
    return local ? sendQuiet(l) : send(l);
  }

  /// The walk so far forgotten, on the board and here (the hunt goes on).
  Future<bool> foxTrackClear() async {
    final ok = await send(ReconCmd.foxTrackClear);
    if (ok) {
      ctl.foxTrack.forget();
      _changed(now: true);
    }
    return ok;
  }

  /// Foxhunter's state line (FOX), asked quietly on a board on the phone: the hunt strip's meter
  /// when nothing else brings the target's signal (fox_hunt.dart).
  Future<bool> foxAsk() => local ? sendQuiet(ReconCmd.fox) : send(ReconCmd.fox);

  /// Hunt [mac] on the Recon: at once in Foxhunter, else switch it to Foxhunter (in place)
  /// and set the target when the mode is up.
  Future<bool> foxHunt(String mac) {
    ctl.foxPendingProbe = '';
    if (modeId == 'foxhunter') return foxSetTarget(mac);
    ctl.foxPending = mac;
    ctl.foxPendingTs = _clock();
    return switchMode('foxhunter');
  }

  /// Hunt the device asking for the network [ssid] on the Recon (a probe hunt): at once in
  /// Foxhunter, else switch it to Foxhunter (in place) and set the target when the mode is up, as
  /// [foxHunt] does a MAC. False when the name cannot be hunted.
  Future<bool> foxHuntProbe(String ssid) {
    if (!probeNameOk(ssid)) return Future.value(false);
    ctl.foxPending = '';
    if (modeId == 'foxhunter') {
      ctl.foxPendingProbe = '';
      return foxSetProbe(ssid);
    }
    ctl.foxPendingProbe = ssid;
    ctl.foxPendingTs = _clock();
    return switchMode('foxhunter');
  }
  Future<bool> detStatus() => send(ReconCmd.det);
  Future<bool> detSetPreset(String id, bool on) => send(ReconCmd.detPreset(id, on));

  /// Wait for an OK/ERR det reply, retrying up to [maxRetries] times on RB_BUSY ("would not stop") or timeout.
  static Future<({bool ok, String? err})> retryDetCommand({
    required Future<bool> Function() sendCmd,
    required String Function() readReply,
    required double Function() readReplyTs,
    int maxRetries = 4,
    Duration wait = const Duration(milliseconds: 2200),
    Duration backoff = const Duration(milliseconds: 400),
  }) async {
    String? lastErr;
    for (var attempt = 0; attempt <= maxRetries; attempt++) {
      final beforeTs = readReplyTs();
      final beforeText = readReply();
      final sent = await sendCmd();
      if (!sent) return (ok: false, err: 'Could not send command to board');
      final deadline = DateTime.now().add(wait);
      String? reply;
      while (DateTime.now().isBefore(deadline)) {
        final ts = readReplyTs();
        final txt = readReply();
        if ((ts != beforeTs || txt != beforeText) && (txt.startsWith('OK det') || txt.startsWith('ERR det'))) {
          reply = txt;
          break;
        }
        await Future<void>.delayed(const Duration(milliseconds: 60));
      }
      if (reply != null && reply.startsWith('OK det')) {
        return (ok: true, err: null);
      }
      if (reply != null && reply.startsWith('ERR det')) {
        lastErr = reply.replaceFirst(RegExp(r'^ERR\s+'), '');
        final busy = lastErr.contains('would not stop') || lastErr.contains('busy');
        if (!busy) return (ok: false, err: lastErr);
      } else {
        lastErr = 'No reply from board';
      }
      if (attempt < maxRetries) {
        await Future<void>.delayed(backoff);
      }
    }
    return (ok: false, err: lastErr ?? 'Board was busy scanning — try again');
  }

  Future<({bool ok, String? err})> detSetPresetChecked(String id, bool on) async {
    if (!unifiedPresetIds.contains(id)) {
      return (ok: false, err: 'Unknown preset: $id');
    }
    final res = await sendAndConfirm(
      ReconCmd.detPreset(id, on),
      matchOk: (l) => l.startsWith('OK det'),
      matchErr: (l) => l.startsWith('ERR det'),
      timeout: const Duration(milliseconds: 2200),
      maxRetries: 4,
      retryIf: (err) => err.contains('would not stop') || err.contains('busy'),
      retryDelay: const Duration(milliseconds: 400),
    );
    return (ok: res.ok, err: res.error);
  }

  Future<({bool ok, String? err})> detClearFiltersChecked() async {
    final res = await sendAndConfirm(
      ReconCmd.detClearFilters,
      matchOk: (l) => l.startsWith('OK det'),
      matchErr: (l) => l.startsWith('ERR det'),
      timeout: const Duration(milliseconds: 2200),
      maxRetries: 4,
      retryIf: (err) => err.contains('would not stop') || err.contains('busy'),
      retryDelay: const Duration(milliseconds: 400),
    );
    return (ok: res.ok, err: res.error);
  }

  Future<bool> detDevices() => send(ReconCmd.detDevices);
  Future<bool> detSetAlias(String mac, String name) async {
    final ok = await send(ReconCmd.detAlias(mac, name));
    if (ok) await detDevices();
    return ok;
  }

  Future<bool> detCtl(String cmd) => send(cmd);

  // the Recon's filters: the Detector's list (while it runs) and Flock-You's prefixes (always)
  Future<bool> detFilters() => send(ReconCmd.detFilters);
  Future<bool> detRemoveFilter(int i) async {
    final ok = await send(ReconCmd.detRmFilter(i));
    await detFilters(); // indexes shift: read the list again
    return ok;
  }

  Future<bool> flockOuis() => send(ReconCmd.flockOuis);
  Future<bool> flockOuiSet(String prefix, bool on) async {
    final ok = await send(ReconCmd.flockOui(prefix, on));
    await flockOuis();
    return ok;
  }
  Future<bool> capStatus(String m) => send(m);
  Future<bool> capOp(String m, String op) => send(ReconCmd.cap(m, op));
  Future<bool> capSet(String m, String key, String value) => send(ReconCmd.capSet(m, key, value));
  Future<bool> capFiles() => send(ReconCmd.capFiles);
  Future<bool> capDelete(String name) async {
    final ok = await send(ReconCmd.capDel(name));
    if (ok) await capFiles();
    return ok;
  }

  /// Every capture off the board in one command (`capdel *`: recon_ctl.dart deleteAll), then its
  /// list asked again.
  Future<CapDelResult> capDeleteAll() async {
    final r = await ctl.deleteAll(send);
    _changed(now: true);
    if (r.error != 'not connected') await capFiles();
    return r;
  }

  Future<bool> setWebui(bool on) => send(ReconCmd.webui(on));

  /// The Recon's own Wi-Fi (FAA lookups): ask, save, forget. Each answers
  /// `OK wifi ...` (recon_ctl.dart); the password never comes back.
  Future<bool> wifiStatus() async {
    final ok = await send(ReconCmd.wifi);
    if (ok) await send(ReconCmd.wifiOnAsk);
    return ok;
  }
  Future<bool> setWifiOn(bool on) => send(ReconCmd.wifiOnSet(on));

  /// The microSD card in the Recon's own slot (recon_card.dart): asked what it is ...
  Future<bool> sdCardAsk() {
    if (ctl.sdCard.asked == 0) ctl.sdCard.asked = _clock();
    return send(ReconCmd.sdfmt);
  }

  /// ... and waited for; false when the Recon says nothing.
  Future<bool> sdCardLook() async {
    final word = ctl.sdCard.word();
    if (!await sdCardAsk()) return false;
    return word.then((_) => true).timeout(const Duration(seconds: 6), onTimeout: () => false);
  }

  /// The Recon formats it: everything on it goes. It says how far it is, and how it ended.
  Future<bool> sdCardFormat() {
    ctl.sdCard.wanted = true;
    return send(ReconCmd.sdfmtYes);
  }

  Future<bool> wifiSet(String ssid, String pass) async {
    // not echoed into the app's console: the line carries the password
    final l = ReconCmd.wifiSet(ssid, pass);
    final ok = local ? await sendQuiet(l) : await send(l);
    if (ok) await Future<void>.delayed(const Duration(milliseconds: 400)).then((_) => wifiStatus());
    return ok;
  }
  Future<bool> wifiForget() async {
    final ok = await send(ReconCmd.wifiForget);
    if (ok) await Future<void>.delayed(const Duration(milliseconds: 400)).then((_) => wifiStatus());
    return ok;
  }

  /// MCP on the Recon (recon_ctl.dart): asks for its switches (every grant from firmware that
  /// keeps them, `mcp json`; then the human line any MCP firmware prints), or sets them. A
  /// person's switches only: the Recon refuses `mcp` when it comes over MCP.
  Future<bool> mcpStatus() async {
    ctl.mcpAsked = _clock();
    if (ctl.mcpJson != false) await send(ReconCmd.mcpJsonAsk);
    return send(ReconCmd.mcp);
  }

  Future<bool> mcpSet(bool on) => send(ReconCmd.mcpSet(on));
  Future<bool> mcpDangerSet(bool on) => mcpGrant('danger', on);

  /// One grant on the Recon: `mcp grant` where its firmware keeps them all; on older firmware
  /// only LOCATION and IRREVERSIBLE (false for the rest: they stay the app's own).
  Future<bool> mcpGrant(String key, bool on) {
    if (ctl.mcpJson == true) return send(ReconCmd.mcpGrant(key, on));
    if (key == 'loc') return send(ReconCmd.mcpLoc(on));
    if (key == 'danger') return send(ReconCmd.mcpDanger(on));
    return Future.value(false);
  }

  /// The Recon's wardriver (`wd`, `wd on|off`): answers OK wd on|off and a WDST line.
  Future<bool> wdStatus() => send(ReconCmd.wd);
  Future<bool> wdSet(bool on) async {
    final ok = await send(ReconCmd.wdSet(on));
    if (ok) await wdStatus();
    return ok;
  }

  /// A capture file off the board's card (or its stopped session), over the console.
  Future<Uint8List> capDownload(String name, {void Function(CapDownload)? progress}) =>
      ctl.download(name, send, progress: (d) {
        progress?.call(d);
        _changed();
      });

  /// The running mode's state, asked the way that mode answers (Recon verbs first).
  Future<void> refreshMode() async {
    if (!unified) return;
    switch (modeId) {
      case 'foxhunter':
        await foxStatus();
        await foxNearby();
      case 'detector':
        await detStatus();
        await detDevices();
      case 'pcap':
      case 'blesniff':
        await capStatus(modeId == 'pcap' ? 'pcap' : 'sniff');
        await capFiles();
    }
  }

  /// Recon only: switches the mode (in place; older firmware reboots into it).
  Future<bool> switchMode(String id) => send(BlueCmd.blue(id));
  Future<bool> meshProvision(bool on, String role, int ch) => send(BlueCmd.mesh(on, role, ch));

  // ------------------------------------------------------------ reading

  /// One console line in; public so tests (and a replay) can feed lines straight.
  void feed(String raw, {double? ts, String src = 'serial'}) {
    final t = ts ?? _clock();
    final l = raw.trimRight();
    if (l.isEmpty) return;
    lastLine = t;
    lineCount++;
    final redacted = redact(l);
    lastRxLine = redacted;
    lastRxAt = DateTime.now();
    // the SDR's spectra, the microphone's live rows, the hunt's walk (a page of a hundred and more
    // at once), the Recon's heading (once a second) and a radar's people (up to ten times a second):
    // all data, kept out of the console's history
    if (!l.startsWith('SDRS ') && !l.startsWith('MICW ') && !l.startsWith('FOXPT ') && !l.startsWith('HDG ') && !l.startsWith('TRACK ')) {
      lines.add(ConsoleLine(t, src, redacted));
    }
    try {
      _parse(l.trimLeft(), t);
    } catch (_) {
      // a torn or foreign line
    }
    _changed();
  }

  void _setMode(String id) {
    if (id.isEmpty || id == modeId) return;
    if (modeId == 'detector' && id != 'detector') ctl.det = {};
    modeId = id;
    if (pendingMode == id) pendingMode = '';
    // a hunt picked in the app while the Recon ran another mode: its target once Foxhunter runs,
    // if that is now (the switch it asked for), never later: a pick older than
    // ReconCtl.foxPendingSecs is dropped, so it never takes over the Recon's own pick
    if (id == 'foxhunter' && ctl.foxPending.isNotEmpty) {
      final mac = ctl.foxPending;
      final fresh = _clock() - ctl.foxPendingTs <= ReconCtl.foxPendingSecs;
      ctl.foxPending = '';
      if (fresh) Future<void>.delayed(const Duration(milliseconds: 800), () => foxSetTarget(mac));
    }
    // a probe hunt picked the same way (fox_probe.dart)
    if (id == 'foxhunter' && ctl.foxPendingProbe.isNotEmpty) {
      final ssid = ctl.foxPendingProbe;
      final fresh = _clock() - ctl.foxPendingTs <= ReconCtl.foxPendingSecs;
      ctl.foxPendingProbe = '';
      if (fresh) Future<void>.delayed(const Duration(milliseconds: 800), () => foxSetProbe(ssid));
    }
  }

  void _family(BoardFamily f) {
    // a Recon or a legacy wrapper is a stronger claim than a guess from a mode's lines
    if (family == f) return;
    family = f;
    // the Recon's web-UI switch, once (recon_ctl.dart)
    if (f == BoardFamily.recon && ctl.webui == null && _b != null) Future.microtask(() => send(ReconCmd.webui0query));
    if (f == BoardFamily.recon && _b != null) Future.microtask(() => onRecon?.call());
    if (f == BoardFamily.recon && ctl.wifiSsid == null && _b != null) Future.microtask(wifiStatus);
    // the OUI SPY build answers the Recon's verbs: its FAA records and MCP switches too
    if (f == BoardFamily.ouispy && isOuispyUnified(fwKind) && _b != null) Future.microtask(() => onRecon?.call());
    final b = _b;
    if (b is LocalMesh && f != BoardFamily.unknown) b.c.device = f == BoardFamily.recon ? 'recon' : deviceOfKind(fwKind);
    if (chip.isEmpty || chip.startsWith('ESP32-S3')) {
      chip = switch (f) {
        BoardFamily.recon => 'ESP32-S3 (OUI-SPY Recon)',
        BoardFamily.legacyUnified => 'ESP32-S3 (XIAO)',
        BoardFamily.ouispy => fwKind == 'gpswd' ? 'ESP32-S3 (AtomS3)' : 'ESP32-S3 (XIAO)',
        BoardFamily.unknown => chip,
      };
    }
  }

  /// A name set on the Recon's screen (`ALIAS {"mac","name"}`; "" cleared): main.dart
  /// puts it into the phone's names.
  static void Function(String mac, String name)? onAlias;

  /// The Recon's FAA lookup switch changed or was reported (`OK faa auto 0|1`, or the
  /// "auto" of a bare `faa`'s FAA line): main.dart sets the app's switch to match.
  static void Function(bool on)? onFaaAuto;

  /// An FAA record from the Recon (`FAA {"serial","state","make","model","status"}`).
  static void Function(String serial, bool found, String make, String model, String status)? onFaaRecord;

  /// A Recon was recognised on this connection (main.dart links its settings to the app's).
  static void Function()? onRecon;

  /// The Recon's screen theme, its number [n] (from 1) and [name] (`OK theme <n> <NAME> ...`: its
  /// answer to `theme`, and its word when the theme changes on it): main.dart puts it on the app
  /// while the app follows the Recon.
  static void Function(int n, String name)? onTheme;

  /// The unit the Recon's screen shows temperatures in, Fahrenheit [f] or Celsius (`OK tempunit F|C`:
  /// its answer to `tempunit`, and its word when it changes on it): main.dart shows the same here.
  static void Function(bool f)? onTempUnit;

  /// The Recon's CAR MODE (`OK carmode on|off [at <unix>]`: its answer to `carmode`, and its word when it is
  /// switched on it), null with none here or one that has none; car_mode.dart goes by it. With the time by its own
  /// clock once it has one: it goes on by its battery, and a car's radio may have lost its own (steady.dart).
  static final reconCarMode = ValueNotifier<bool?>(null);
  static void Function(bool on)? onCarMode;
  static final _carModeRe = RegExp(r'^OK carmode (on|off)(?: at (\d{9,10}))?$');

  /// The Recon's screen brightness and BATTERY SAVE (`OK screen bright <0-4> (<pct> %) save on|off`:
  /// its answer to `screen`, and its word when either changes on it).
  static final reconScreen = ValueNotifier<({int level, int pct, bool save})?>(null);

  void _parse(String l, double t) {
    if (l.startsWith('OK screen bright ')) {
      final m = RegExp(r'^OK screen bright (\d) \((\d+) %\) save (on|off)').firstMatch(l);
      if (m != null) reconScreen.value = (level: int.parse(m[1]!), pct: int.parse(m[2]!), save: m[3] == 'on');
      return;
    }
    if (l.startsWith('OK faa auto ')) {
      final v = l.substring(12).trim();
      if (v == '1' || v == '0') onFaaAuto?.call(v == '1');
      return;
    }
    if (l.startsWith('OK tempunit ')) {
      final u = l.substring(12).trim();
      if (u == 'F' || u == 'C') onTempUnit?.call(u == 'F');
      return;
    }
    if (_carModeRe.firstMatch(l) case final m?) {
      if (m[2] case final at?) SteadyClock.I.told(double.parse(at));
      reconCarMode.value = m[1] == 'on';
      onCarMode?.call(m[1] == 'on');
      return;
    }
    if (l.startsWith('OK theme ')) {
      final w = l.split(' ');
      final n = w.length > 3 ? int.tryParse(w[2]) : null;
      if (n != null && n > 0 && w[3].isNotEmpty) onTheme?.call(n, w[3]);
      return;
    }
    if (l.startsWith('FAA {')) {
      try {
        final j = _json(l.substring(4));
        final a = j['auto'];
        if (a is num) onFaaAuto?.call(a != 0);
        // a record the Recon has (looked up itself, or kept on its card)
        final st = '${j['state'] ?? ''}';
        if ('${j['serial'] ?? ''}'.isNotEmpty && (st == 'found' || st == 'missing')) {
          onFaaRecord?.call('${j['serial']}', st == 'found', '${j['make'] ?? ''}', '${j['model'] ?? ''}', '${j['status'] ?? ''}');
        }
      } catch (_) {}
      return;
    }
    if (l.startsWith('ALIAS ')) {
      try {
        final j = _json(l.substring(6));
        final mac = '${j['mac'] ?? ''}'.toUpperCase();
        if (mac.length == 17) onAlias?.call(mac, '${j['name'] ?? ''}'.trim());
      } catch (_) {}
      return;
    }
    final c = ctl.parse(l, t);
    if (c != null) {
      if (c.isNotEmpty) {
        _unifiedReply(); // only the unified firmware answers these verbs
        _setMode(c);
        if (c == 'foxhunter' && ctl.foxTarget.isNotEmpty) fox.target = ctl.foxTarget;
      }
      // the walk's next page, when its last said there is more (or lost a line on the way)
      final next = ctl.foxTrack.takeNext();
      if (next != null) unawaited(foxTrackAsk(from: next));
      // a file's chunks, the microphone's live rows, the walk's points, the heading and a probe
      // hunt's probes redraw only what shows them (the walk's page with its OK line; the heading
      // and the probes with the next redraw)
      if (!l.startsWith('CAPD ') && !l.startsWith('MICW ') && !l.startsWith('FOXPT ') && !l.startsWith('HDG ') && !l.startsWith('FOXPROBE ')) _changed(now: true);
      if (!l.startsWith('OK ') && !l.startsWith('ERR ')) return;
      _probeRefusalSeen();
    }
    if (ExpFlags.customAlertTones && l.startsWith('BUZZCFG ')) return _buzzCfg(_json(l.substring(8)));
    if (l.startsWith('TLM ')) return _tlm(_json(l.substring(4)), t);
    if (l.startsWith('RST ')) return _rst(_json(l.substring(4)));
    if (l.startsWith('RID ')) return _drone(_json(l.substring(4)), t, rid: true);
    if (l.startsWith('{')) {
      final end = l.lastIndexOf('}');
      if (end < 0) return;
      final note = l.substring(end + 1).trim();
      return _jsonLine(_json(l.substring(0, end + 1)), note, t);
    }
    if (l.startsWith('[Ch')) {
      var m = _pcapRe.firstMatch(l);
      if (m != null) return _pcapFrame(m, t);
      m = _bleRe.firstMatch(l);
      if (m != null) return _advert(m, t);
      return;
    }
    if (l.startsWith('BEGIN_DUMP ')) {
      _setMode('detector');
      det.dumping = l.contains(' prev') ? 'prev' : 'live';
      det._buf.clear();
      return;
    }
    if (l.startsWith('END_DUMP ')) {
      final which = l.contains(' prev') ? 'prev' : 'live';
      if (which == 'prev') {
        det.dumpPrev = List.of(det._buf);
        det.dumpPrevTs = t;
      } else {
        det.dumpLive = List.of(det._buf);
        det.dumpLiveTs = t;
      }
      det._buf.clear();
      det.dumping = '';
      return _changed(now: true);
    }
    // foxhunter
    var m = _foxRssi.firstMatch(l) ?? _foxDebug.firstMatch(l);
    if (m != null) {
      _setMode('foxhunter');
      final r = int.parse(m[1]!);
      fox.rssi = r;
      fox.last = t;
      if (fox.state != 'tracking') fox.state = 'tracking';
      fox.history.add(RssiPoint(t, r));
      return;
    }
    if (l.startsWith('TARGET ACQUIRED') || l.startsWith('TARGET REACQUIRED')) {
      _setMode('foxhunter');
      fox.state = 'tracking';
      fox.events.add(FoxEvent(t, l.startsWith('TARGET RE') ? 'reacquired' : 'acquired'));
      return _changed(now: true);
    }
    if (l.startsWith('TARGET LOST')) {
      _setMode('foxhunter');
      fox.state = 'lost';
      fox.rssi = null;
      fox.events.add(FoxEvent(t, 'lost'));
      return _changed(now: true);
    }
    m = _foxTarget.firstMatch(l);
    if (m != null) {
      fox.target = m[1]!.toUpperCase();
      return;
    }
    if (l.contains('STARTING FOXHUNT TRACKING MODE') || l.startsWith('FOXHUNT REALTIME')) {
      _setMode('foxhunter');
      fox.state = 'searching';
      return;
    }
    if (l.contains('STARTING FOXHUNT CONFIG MODE')) {
      _setMode('foxhunter');
      fox.state = 'config';
      return;
    }
    if (l.contains('OUI-SPY FOXHUNT MODE')) return _setMode('foxhunter');
    // axeoff
    if (l.startsWith('[axeoff]') || l.startsWith('=== AXEOFF')) return _setMode('axeoff');
    if (l.startsWith('[state] ')) {
      _setMode('axeoff');
      if (l.contains('-> TRACKING')) axe.state = 'TRACKING';
      if (l.contains('-> IDLE')) axe.state = 'IDLE';
      axe.stateTs = t;
      return _changed(now: true);
    }
    // sky spy, flock-you
    if (l.startsWith('[SKY-SPY]')) return _setMode('skyspy');
    if (l.startsWith('[flockyou]')) return _setMode('flock-wifi');
    // versions
    m = _verRe.firstMatch(l);
    if (m != null) {
      _setMode(switch (m[1]) {
        'PCAP' => 'pcap',
        'BLESNIFF' => 'blesniff',
        _ => 'detector',
      });
      version = m[2]!;
      return _changed(now: true);
    }
    // the legacy wrapper
    m = _legacyBanner.firstMatch(l);
    if (m != null) {
      _family(BoardFamily.legacyUnified);
      firmware = 'Unified Blue v${m[1]}';
      return;
    }
    m = _legacyMode.firstMatch(l) ?? _legacyStart.firstMatch(l);
    if (m != null) {
      _family(BoardFamily.legacyUnified);
      final i = int.parse(m[1]!);
      if (i >= 0 && i < legacyModeIds.length) _setMode(legacyModeIds[i]);
      return _changed(now: true);
    }
    if (l.contains('OUI SPY - Firmware Selector') || l.startsWith('[SELECTOR]')) {
      _family(BoardFamily.legacyUnified);
      return _setMode('selector');
    }
    m = _modeMgr.firstMatch(l);
    if (m != null) return _setMode(m[1]!);
    // Recon console replies
    m = _okBlue.firstMatch(l);
    if (m != null) {
      _unifiedReply();
      if (l.contains('(live)')) {
        // switched in place: it runs now (or none, for `blue -`)
        pendingMode = '';
        if (m[1] == '-') {
          ctl.det = {};
          _reportedIdle = true;
          modeId = '';
        } else {
          _setMode(m[1]!);
        }
      } else {
        pendingMode = m[1]!;
      }
      return _changed(now: true);
    }
    m = _okMesh.firstMatch(l);
    if (m != null) {
      meshOn = m[1] == 'on' || m[1] == '1';
      meshRole = m[2]!;
      meshCh = int.parse(m[3]!);
      return _changed(now: true);
    }
    m = _okBuzzVol.firstMatch(l);
    if (m != null) {
      buzzVol = int.tryParse(m[1]!);
      _markLiteFw();
      return _changed(now: true);
    }
    m = _okBuzzCat.firstMatch(l);
    if (m != null) {
      buzzCatMask = int.tryParse(m[1]!.substring(2), radix: 16);
      _markLiteFw();
      return _changed(now: true);
    }
    m = _okAudio.firstMatch(l);
    if (m != null) {
      buzzerOn = m[1] == '1';
      ledOn = m[2] == '1';
      return _changed(now: true);
    }
    m = _okBleScan.firstMatch(l);
    if (m != null) {
      bleScanPct = int.tryParse(m[1]!);
      return _changed(now: true);
    }
    if (l.contains('a Recon Blue node') || l.contains('(Recon Blue)')) return _family(BoardFamily.recon);
    if (l.startsWith('[MESH] paused')) {
      meshState = 'paused';
      return;
    }
    if (l.contains('Hardware: Xiao ESP32 S3') && chip.isEmpty) chip = 'ESP32-S3 (XIAO)';
  }

  Map<String, dynamic> _json(String s) => (jsonDecode(s) as Map).cast<String, dynamic>();

  /// A reply only the unified firmware gives (a mode verb's state line, `OK blue`): a Recon,
  /// unless the board has said it is the OUI SPY build, which answers them too.
  void _unifiedReply() {
    if (isOuispyUnified(fwKind)) return;
    _family(BoardFamily.recon);
  }

  void _buzzCfg(Map<String, dynamic> j) {
    if (j.isEmpty) return;
    if (j.containsKey('vol')) buzzVol = _i(j['vol']) ?? buzzVol;
    if (j.containsKey('mask')) buzzCatMask = _i(j['mask']) ?? buzzCatMask;
    if (j.containsKey('on')) buzzerOn = j['on'] == true || j['on'] == 1 || j['on'] == '1';
    final rawTones = j['tones'];
    if (rawTones is List) {
      final parsed = <BoardBuzzTone>[];
      for (final item in rawTones) {
        if (item is Map) {
          final id = _s(item['id']);
          if (id.isEmpty) continue;
          final label = _s(item['label']);
          parsed.add(BoardBuzzTone(id: id, label: label.isEmpty ? id : label));
        }
      }
      if (parsed.isNotEmpty) buzzTones = parsed;
    }
    final rawCats = j['cats'];
    if (rawCats is List) {
      final parsed = <BoardBuzzCat>[];
      for (final item in rawCats) {
        if (item is Map) {
          final id = _s(item['id']);
          final bit = _i(item['bit']);
          if (id.isEmpty || bit == null || bit < 0 || bit >= 32) continue;
          final label = _s(item['label']);
          final onRaw = item['on'];
          final defTone = _s(item['default_tone']);
          final tone = _s(item['tone']);
          parsed.add(BoardBuzzCat(
            id: id,
            label: label.isEmpty ? id : label,
            bit: bit,
            on: onRaw == true || onRaw == 1 || onRaw == '1',
            tone: tone.isEmpty ? (defTone.isEmpty ? 'pip' : defTone) : tone,
            defaultTone: defTone.isEmpty ? 'pip' : defTone,
          ));
        }
      }
      if (parsed.isNotEmpty) {
        buzzCats = parsed;
        buzzCatCount = parsed.length;
      }
    }
    _markLiteFw();
    _changed(now: true);
  }

  void _tlm(Map<String, dynamic> j, double t) {
    lastTlm = t;
    final kind = _s(j['kind']);
    nodeId = _s(j['id']).toUpperCase();
    if (kind == 'reconblue' || isOuispyUnified(kind)) {
      // the Recon, or the OUI SPY build of its firmware: the same TLM, the board apart
      fwKind = kind;
      _family(kind == 'reconblue' ? BoardFamily.recon : BoardFamily.ouispy);
      // the Recon's wardriver switch, as it reports it (one setting with its screen's
      // toggle): the fleet's "wdon"; "wd" is the [wifi, ble] counts
      final wd = j['wdon'];
      if (wd != null) ctl.wdOn = wd == true || wd == 1 || wd == '1';
      // where its position comes from (rb_gps.h): the setting and the fix in use
      if (j['gsrc'] != null) ctl.gpsSrc = _s(j['gsrc']);
      if (j['gps'] != null) ctl.gpsUse = _s(j['gps']);
      // its own receiver while it looks, and with a fix (gon: st, used, heard, cn0)
      if (j['gon'] is Map) ctl.gpsOnb = Map<String, dynamic>.from(j['gon'] as Map);
      final app = _s(j['app']);
      // A fresh S3 explicitly reports an empty app. A missing field says nothing.
      if ((kind == ouispyBlueKind || kind == 'reconblue') && j['app'] == '') {
        ctl.det = {};
        modeId = '';
        _reportedIdle = true;
      } else if (app.isNotEmpty) {
        _reportedIdle = false;
        _setMode(app);
      }
      meshState = _s(j['mstate']);
      detBoot = _s(j['detboot']);
      detSeq = _i(j['detseq']) ?? 0;
      if (j.containsKey('bvol')) {
        buzzVol = _i(j['bvol']);
        _markLiteFw();
      }
      if (j.containsKey('bmask')) buzzCatMask = _i(j['bmask']);
      if (ExpFlags.customAlertTones && j.containsKey('bcats')) buzzCatCount = _i(j['bcats']) ?? buzzCatCount;
      if (j.containsKey('bon')) buzzerOn = j['bon'] == true || j['bon'] == 1 || j['bon'] == '1';
      if (j.containsKey('lon')) ledOn = j['lon'] == true || j['lon'] == 1 || j['lon'] == '1';
    } else {
      fwKind = kind.isNotEmpty ? kind : fwKind;
      _family(BoardFamily.ouispy);
      if (fwKind == 'gpswd') chip = 'ESP32-S3 (AtomS3)';
    }
    final role = _s(j['role']);
    // role is solo when the mesh is disabled; mesh:1 says it is up right now
    meshOn = role.isNotEmpty ? role != 'solo' : (_i(j['mesh']) ?? 0) == 1;
    meshRole = role;
    meshCh = _i(j['ch']) ?? meshCh;
    final rate = _s(j['rate']);
    if (rate.isNotEmpty) meshRate = rate;
    onBoardStateSync?.call();
    _changed(now: true);
  }

  void _rst(Map<String, dynamic> j) {
    final node = _s(j['node']).toUpperCase();
    // RST lines also answer `rstatus` for other nodes: only this board's own counts
    if (nodeId.isNotEmpty && node != nodeId) return;
    final fw = _s(j['fw']);
    if (fw.isEmpty) return;
    nodeId = node;
    firmware = fw;
    final k = kindFromFw(fw);
    if (k == 'reconblue') {
      fwKind = k;
      _family(BoardFamily.recon);
    } else {
      fwKind = k;
      _family(BoardFamily.ouispy);
    }
    if (j.containsKey('buzzer')) buzzerOn = j['buzzer'] == true || j['buzzer'] == 1 || j['buzzer'] == '1';
    if (j.containsKey('led')) ledOn = j['led'] == true || j['led'] == 1 || j['led'] == '1';
    meshRole = _s(j['role']).isNotEmpty ? _s(j['role']) : meshRole;
    meshCh = _i(j['ch']) ?? meshCh;
    onBoardStateSync?.call();
    _changed(now: true);
  }

  void _jsonLine(Map<String, dynamic> j, String note, double t) {
    final ev = _s(j['event']);
    if (ev == 'config') {
      _setMode('flock-wifi');
      flock.beepMask = _i(j['beep_mask']);
      flock.ouiCount = _i(j['oui_count']);
      flock.tiers = [
        for (final x in (j['tiers'] as List? ?? const []))
          if (x is Map) FlockTier(_i(x['tier']) ?? 0, _s(x['method']), (_i(x['beep']) ?? 0) == 1),
      ];
      flock.configTs = t;
      return _changed(now: true);
    }
    if (ev == 'detection') {
      if (j.containsKey('detection_tier')) {
        _setMode('flock-wifi');
        flock.dets.add(FlockDet(t, j));
        return;
      }
      _setMode('detector');
      final d = DetectorDet(t, j);
      if (det.dumping.isNotEmpty) {
        det._buf.add(d);
      } else if (d.replay.isEmpty || d.replay == 'live') {
        det.live.add(d);
      } else {
        det._buf.add(d); // a dump line seen without its BEGIN (opened mid-dump)
      }
      return;
    }
    if (j.containsKey('drone_lat')) return _drone(j, t);
    final mac = _s(j['mac']);
    if (mac.isEmpty) {
      if (j.containsKey('hopmask')) {
        _setMode('pcap');
        pcap.status = j;
        pcap.statusTs = t;
        return _changed(now: true);
      }
      if (j.containsKey('scan_win')) {
        _setMode('blesniff');
        ble.status = j;
        ble.statusTs = t;
        return _changed(now: true);
      }
      if (_s(j['mode']) == 'ble_detector') {
        _setMode('detector');
        det.status = j;
        det.statusTs = t;
        return _changed(now: true);
      }
      if (j.containsKey('status')) {
        _setMode('skyspy');
        sky.status = j;
        sky.statusTs = t;
        if (_s(j['src']) == 'c5') chip = 'ESP32-C5';
        return;
      }
      return;
    }
    // the mesh detection line (Recon in any scanning mode, the mesh detector)
    if (j.containsKey('desc') || j.containsKey('node')) {
      final d = MeshDet(t, j);
      final prev = meshDets.items.take(30).where((x) => x.mac == d.mac && t - x.ts < 3).firstOrNull;
      if (prev == null || j['upd'] == 1) meshDets.add(d);
      return;
    }
    final type = _s(j['type']);
    if (_axeTypes.contains(type)) {
      _setMode('axeoff');
      axe.dets.add(AxeDet(t, mac.toUpperCase(), _i(j['rssi']), type, _s(j['match']), note));
      if (axe.state.isEmpty) axe.state = 'TRACKING';
      return;
    }
    if (j.containsKey('alias') && !j.containsKey('type')) {
      // the Detector's plain hit line; the event line for the same MAC carries more
      _setMode('detector');
      final up = mac.toUpperCase();
      final dup = det.live.items.take(20).any((x) => x.mac == up && t - x.ts < 3);
      if (!dup) det.live.add(DetectorDet(t, j));
      return;
    }
  }

  void _drone(Map<String, dynamic> j, double t, {bool rid = false}) {
    final mac = _s(j['mac']).toUpperCase();
    if (mac.isEmpty) return;
    _setMode('skyspy');
    final d = sky.drones.putIfAbsent(mac, () => SkyDrone(mac)..first = t);
    d.count++;
    d.last = t;
    d.rssi = _i(j['rssi']) ?? d.rssi;
    d.lat = _d(j['drone_lat'] ?? j['lat']) ?? d.lat;
    d.lon = _d(j['drone_long'] ?? j['lon']) ?? d.lon;
    final alt = _i(j['drone_altitude'] ?? j['alt']);
    if (alt != null && alt != -1000) d.alt = alt; // -1000: Remote ID's "unknown"
    d.plat = _d(j['pilot_lat'] ?? j['plat']) ?? d.plat;
    d.plon = _d(j['pilot_long'] ?? j['plon']) ?? d.plon;
    final id = _s(j['basic_id'] ?? j['id']);
    if (id.isNotEmpty) d.basicId = id;
    if (j['band'] != null) d.band = _s(j['band']);
    d.channel = _i(j['channel']) ?? d.channel;
    if (j['src'] != null) d.src = _s(j['src']);
    if (d.src == 'c5') chip = 'ESP32-C5';
    if (sky.drones.length > 200) {
      final old = sky.byLast.last;
      sky.drones.remove(old.mac);
    }
    sky.log.add(
      SkyDrone(mac)
        ..rssi = d.rssi
        ..lat = d.lat
        ..lon = d.lon
        ..alt = d.alt
        ..basicId = d.basicId
        ..band = d.band
        ..channel = d.channel
        ..last = t,
    );
  }

  void _pcapFrame(RegExpMatch m, double t) {
    _setMode('pcap');
    final ch = int.parse(m[1]!);
    final f = m[3] != null
        ? PcapFrame(ts: t, ch: ch, rssi: int.parse(m[2]!), type: 'SHORT', len: int.parse(m[3]!))
        : PcapFrame(ts: t, ch: ch, rssi: int.parse(m[2]!), type: m[4]!, sub: m[5]!, src: m[6]!, dst: m[7]!, bssid: m[8]!, len: int.parse(m[9]!), ssid: m[10] ?? '');
    pcap.frames.add(f);
    pcap.total++;
    pcap.byType[f.type] = (pcap.byType[f.type] ?? 0) + 1;
    pcap.byKind[f.kind] = (pcap.byKind[f.kind] ?? 0) + 1;
    pcap.byChan[ch] = (pcap.byChan[ch] ?? 0) + 1;
  }

  void _advert(RegExpMatch m, double t) {
    _setMode('blesniff');
    final a = Advert(
      ts: t,
      ch: int.tryParse(m[1]!),
      rssi: int.parse(m[2]!),
      pdu: m[3]!,
      addrType: m[4]!,
      mac: m[5]!.toUpperCase(),
      name: m[6] ?? '',
      svc: m[7] ?? '',
      mfrId: m[8] == null ? null : int.parse(m[8]!, radix: 16),
      mfrName: m[9] ?? '',
    );
    ble.adverts.add(a);
    ble.total++;
    final d = ble.devices.putIfAbsent(a.mac, () => BleDev(a.mac)..first = t);
    d.count++;
    d.rssi = a.rssi;
    if (a.rssi > d.best) d.best = a.rssi;
    d.last = t;
    d.addrType = a.addrType;
    if (a.name.isNotEmpty) d.name = a.name;
    if (a.svc.isNotEmpty) d.svc = a.svc;
    if (a.mfrId != null) {
      d.mfrId = a.mfrId;
      d.mfrName = a.mfrName;
    }
    if (ble.devices.length > 500) {
      final old = ble.devices.values.reduce((x, y) => x.last <= y.last ? x : y);
      ble.devices.remove(old.mac);
    }
  }
}
