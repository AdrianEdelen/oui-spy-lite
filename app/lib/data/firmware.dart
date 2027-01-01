// Firmware images and putting them on nodes (home-dashboard/firmware.py, commands.py).
//
// An image is an ESP-IDF application: header magic 0xE9, chip id 9 (ESP32-S3: both the
// XIAO and the AtomS3 boards), the app description (magic 0xABCD5432) at byte 32, the
// OUI-SPY build stamp (the newest `__DATE__ __TIME__` in it, what nodes report as `fw`)
// and `OUISPY-KIND=<kind>` naming which firmware it is. Two boards: the XIAO ESP32-S3
// runs detector / skyspy / wardrive, the AtomS3 + GPS base runs gps / gpswd; one board's
// build never goes on the other.
//
// Two ways to update: the dashboard (it stages its own library build or an uploaded .bin on
// the home over its USB, then sends it over the mesh: fw_install / fw_stage / fw_send /
// fw_self jobs), or the phone through the board on its own link, Bluetooth or USB, whatever
// that board's role in the mesh (local_mesh.dart: fwbegin / fwdata / fwend, then fwsend <id>
// or fwself; fwsend takes any role, the offer being signed with the fleet key). That way
// fwstatus is asked first (an image the board already holds is not sent again) and whenever
// an answer is lost (is it staged, is the send under way), and every node's row says its step
// until its new build is confirmed from its own status (FwRun).
//
// A node keeps a new build once it hears the fleet's home over the mesh within 3 minutes of
// restarting into it (a Recon: or its own console); else it goes back to the build it had.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart' show rootBundle;
import 'package:http/http.dart' as http;
import 'package:path_provider/path_provider.dart';

import '../main.dart';
import 'backend.dart';
import 'dashboard.dart';
import 'desk.dart' show deskBuild;
import 'exp_flags.dart';
import 'local_mesh.dart';
import 'model.dart';
import 'usb_link.dart' show LineLink, boardLinks;

// ------------------------------------------------------------ SHA-256 (FIPS 180-4)

const _k = <int>[
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, //
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

/// The SHA-256 of [data] as 64 lowercase hex digits (what `fwbegin` wants).
String sha256Hex(List<int> data) {
  const m = 0xffffffff;
  int r(int x, int n) => ((x >> n) | (x << (32 - n))) & m;
  final h = Uint32List.fromList([0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19]);
  final len = data.length;
  final padded = ((len + 9 + 63) ~/ 64) * 64;
  final b = Uint8List(padded)..setRange(0, len, data);
  b[len] = 0x80;
  final bits = len * 8;
  for (var i = 0; i < 8; i++) {
    b[padded - 1 - i] = (bits ~/ (1 << (8 * i))) & 0xff;
  }
  final w = Uint32List(64);
  for (var o = 0; o < padded; o += 64) {
    for (var i = 0; i < 16; i++) {
      final j = o + i * 4;
      w[i] = (b[j] << 24) | (b[j + 1] << 16) | (b[j + 2] << 8) | b[j + 3];
    }
    for (var i = 16; i < 64; i++) {
      final x = w[i - 15], y = w[i - 2];
      final s0 = r(x, 7) ^ r(x, 18) ^ (x >> 3);
      final s1 = r(y, 17) ^ r(y, 19) ^ (y >> 10);
      w[i] = (w[i - 16] + s0 + w[i - 7] + s1) & m;
    }
    var a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (var i = 0; i < 64; i++) {
      final s1 = r(e, 6) ^ r(e, 11) ^ r(e, 25);
      final ch = (e & f) ^ ((~e & m) & g);
      final t1 = (hh + s1 + ch + _k[i] + w[i]) & m;
      final s0 = r(a, 2) ^ r(a, 13) ^ r(a, 22);
      final mj = (a & bb) ^ (a & c) ^ (bb & c);
      final t2 = (s0 + mj) & m;
      hh = g;
      g = f;
      f = e;
      e = (d + t1) & m;
      d = c;
      c = bb;
      bb = a;
      a = (t1 + t2) & m;
    }
    h[0] += a;
    h[1] += bb;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
  return h.map((x) => x.toRadixString(16).padLeft(8, '0')).join();
}

// ------------------------------------------------------------ images (firmware.py inspect)

const chipEsp32s3 = 9;
const chipEsp32c5 = 23; // the Recon's C5
const chipEsp32c6 = 13; // a mesh sensor node's XIAO ESP32-C6 (the mmWave radar kit)
const appDescMagic = 0xABCD5432;
const fwMaxSize = 0x330000; // one app slot of default_8MB.csv (OUI-SPY nodes)
const fwMaxSizeRecon = 0x600000; // one app slot of the Recon's partitions-16MB.csv
const fwMaxSizeC5 = 0x2A0000; // one app slot of the Recon's C5 (c5vrx/partitions-ota.csv)
const fwMaxSizeSensor = 0x140000; // one app slot of a mesh sensor node (sensor-node/partitions.csv)
const fwChunk = 512; // bytes per fwdata line

/// The firmwares, as the dashboard's library names them.
const fwKinds = ['detector', 'skyspy', 'wardrive', 'meshlink', 'gps', 'gpswd', 'reconblue', 'ouispyblue', 'meshdetect', 'sensor'];
const fwNames = {
  'detector': 'OUI-SPY detector',
  'skyspy': 'Sky-Spy',
  'wardrive': 'Wardriver',
  'meshlink': 'Mesh link (phone node)',
  'gps': 'GPS node',
  'gpswd': 'GPS wardriver',
  'reconblue': 'OUI SPY Recon (Unified Blue)',
  'ouispyblue': 'OUI SPY (Unified Blue)',
  'meshdetect': 'Mesh detect (OUI SPY + Meshtastic)',
  'sensor': 'Mesh sensor (mmWave radar)',
  'reconrid': 'OUI SPY Recon C5 scanner',
  'reconvrx': 'OUI SPY Recon C5 FPV receiver (C5VRX)',
};

/// The Recon's C5's own images, each in a slot of its own (c5_slots.h): the scanner (ota_1, the
/// one it boots) and C5VRX, the 5.8 GHz video receiver (ota_0). They go through the Recon's S3 on
/// the phone's link (staged there, then `fwc5`), never over the mesh, and are no board of their own
/// ([fwKinds] names the boards).
const fwC5Kinds = ['reconrid', 'reconvrx'];

/// Each C5 kind's slot on the Recon's C5.
const fwC5Slot = {'reconvrx': 0, 'reconrid': 1};

/// What each build does, one line under its name wherever a build is picked.
const fwAbout = {
  'detector': 'Watches for the OUI and Bluetooth signatures you give it (Axon, Flock, police gear and more) and reports every hit over the mesh.',
  'skyspy': 'Drone Remote ID: every drone and its pilot, live on the map. Parks on channel 6 and listens on Bluetooth too. No signatures.',
  'wardrive': 'Logs every Wi-Fi access point and Bluetooth device it hears, WiGLE style, and shares them over the mesh. No signatures.',
  'meshlink': 'The phone\'s node: mesh plus a Bluetooth link to this app, and no scanning, so the phone link never takes time from any scanner. Keep it with the phone (in the car).',
  'gps': 'AtomS3 with GPS: a detector that stamps where it is on everything it hears.',
  'gpswd': 'AtomS3 with GPS: a wardriver that places every access point and device it hears.',
  'sensor': "Seeed's 60 GHz mmWave kit (XIAO ESP32-C6) as a mesh sensor: someone there, heart rate, breathing, distance, people and where they are, light. Always a remote.",
  'reconblue': 'OUI-SPY Recon display S3: Unified Blue modes (detector, Sky-Spy, Flock-You, foxhunter and more) with the mesh and a Bluetooth link to this app.',
  'ouispyblue': 'The Recon\'s firmware on the OUI SPY board: every Unified Blue mode (detector, Sky-Spy, Flock-You, foxhunter, AXEOFF, PCAP, BLE sniff), switched from this app, with the mesh, the wardriver and a Bluetooth link to this app. No screen and no C5: this app is its screen.',
  'meshdetect': "The OUI SPY build with every mode, Remote ID always on (Wi-Fi Remote ID a switch), and a Meshtastic radio on its Grove port: what this mesh and the board see goes over LoRa to another mesh, and what the other side sees (a Recon, an OUI SPY, another mesh detect, its sensors) comes back here.",
  'reconrid': "The Recon's second radio: Wi-Fi on 2.4 and 5 GHz, BLE and 802.15.4 for the wardriver, the Detector and Sky Spy, live probe requests, and TALK's radio. Installed through the Recon on this app's link.",
  'reconvrx': "The Recon's 5.8 GHz FPV video receiver (C5VRX, GPL-3.0), in the C5's other slot: it runs while FPV is open. Installed through the Recon on this app's link.",
};
const _atom = {'gps', 'gpswd'};

bool isAtomKind(String kind) => _atom.contains(kind);
bool isReconKind(String kind) => kind == 'reconblue';

/// The Recon's firmware on the OUI SPY board: the OUI SPY build, and the mesh detect (the same build
/// with a Meshtastic link). The two keep the fleet key and the mesh's settings in the same place.
bool isOuispyUnifiedKind(String kind) => kind == 'ouispyblue' || kind == 'meshdetect';
bool isC5Kind(String kind) => fwC5Kinds.contains(kind);

/// The line under a build this app does not carry: a public build leaves out the Recon's firmware
/// (tool/release.sh), which comes with the Recon.
String fwNotBuiltIn(String kind) => isReconKind(kind) || isC5Kind(kind) ? "The Recon's firmware comes with the Recon" : 'not in this build of the app';

/// The boards: OUI-SPY's XIAO ESP32-S3, the AtomS3 + GPS base, the OUI SPY Recon's display S3
/// (Unified Blue, build stamp ending 'R', its own 16 MB partitions), and a mesh sensor's XIAO
/// ESP32-C6 (the mmWave radar kit, build stamp ending 'N'): no image of one ever goes on another.
String boardFamily(String kind) => isReconKind(kind) || isC5Kind(kind)
    ? 'recon'
    : (isAtomKind(kind) ? 'atom' : (kind == 'sensor' ? 'c6' : 'xiao'));
String boardOf(String kind) => switch (boardFamily(kind)) {
  'recon' => 'OUI SPY Recon display (XIAO S3 Plus)',
  'atom' => 'AtomS3 + GPS base',
  'c6' => 'XIAO ESP32-C6 (mesh sensor)',
  _ => 'XIAO ESP32-S3',
};

/// A node's firmware from the build stamp it reports ("Oct28 20:37:51S" = Sky-Spy).
String nodeKindOf(String fw) {
  final f = fw.trimRight();
  if (f.isEmpty) return 'detector';
  return switch (f[f.length - 1]) {
    'S' => 'skyspy',
    'W' => 'wardrive',
    'G' => 'gps',
    'Y' => 'gpswd',
    'R' => 'reconblue',
    'U' => 'ouispyblue',
    'M' => 'meshdetect', // the mesh detect: the OUI SPY build with a Meshtastic link (meshbridge/)
    'L' => 'meshlink',
    // a mesh sensor node (firmware sensor-node/, an ESP32-C6): its own kind, so no detector
    // (ESP32-S3) image is ever offered to it
    'N' => 'sensor',
    _ => 'detector',
  };
}

class FwError implements Exception {
  FwError(this.msg);
  final String msg;
  @override
  String toString() => msg;
}

class FwImage {
  FwImage._(this.bytes, this.name, this.chip, this.version, this.project, this.date, this.time, this.build, this.kind, this.sha256, this.elf);
  final Uint8List bytes;
  final String name, version, project, date, time, build, kind, sha256;

  /// Its ELF's SHA-256 as its app description holds it (set when it was built), the first 4
  /// bytes in hex: what a C5 says each of its slots holds (link_ota.h link_ota_slot_shas).
  final String elf;
  final int chip;
  int get size => bytes.length;
  bool get c5 => chip == chipEsp32c5;

  /// Checks the image as the dashboard does; throws [FwError] when it is not a node app.
  factory FwImage.parse(List<int> data, {String name = 'firmware.bin', bool hash = true}) {
    final b = data is Uint8List ? data : Uint8List.fromList(data);
    if (b.length < 64 * 1024 || b.length > fwMaxSizeRecon) {
      throw FwError('size ${b.length} bytes is not a plausible app image (64 KB to ${fwMaxSizeRecon ~/ 1024} KB)');
    }
    if (b[0] != 0xE9) throw FwError('not an ESP32 application image (use firmware.bin, not a merged or bootloader file)');
    final bd = ByteData.sublistView(b);
    final chip = bd.getUint16(12, Endian.little);
    if (chip != chipEsp32s3 && chip != chipEsp32c5 && chip != chipEsp32c6) {
      throw FwError('built for chip id $chip, not the ESP32-S3 these nodes use (or the Recon\'s ESP32-C5, or a mesh sensor\'s ESP32-C6)');
    }
    if (bd.getUint32(32, Endian.little) != appDescMagic) throw FwError('no ESP-IDF app description in the image');
    String cs(int a, int z) {
      final s = b.sublist(a, z);
      final n = s.indexOf(0);
      return latin1.decode(n < 0 ? s : s.sublist(0, n)).trim();
    }

    final text = latin1.decode(b);
    final elf = [for (var i = 0xB0; i < 0xB4; i++) b[i].toRadixString(16).padLeft(2, '0')].join();
    if (chip == chipEsp32c5) {
      // the Recon's C5's own: its kind marker (the scanner, C5VRX), or C5VRX by its app name
      final kind = text.contains('OUISPY-KIND=reconrid')
          ? 'reconrid'
          : (text.contains('OUISPY-KIND=reconvrx') || cs(80, 112) == 'c5vrx3' ? 'reconvrx' : '');
      if (kind.isEmpty) throw FwError("an ESP32-C5 image the Recon's C5 does not take: only its scanner and its FPV receiver go through this app");
      if (b.length > fwMaxSizeC5) throw FwError("${b.length} bytes is more than a slot of the Recon's C5 (${fwMaxSizeC5 ~/ 1024} KB)");
      return FwImage._(b, name, chip, cs(48, 80), cs(80, 112), cs(128, 144), cs(112, 128), buildStamp(text), kind, hash ? sha256Hex(b) : '', elf);
    }
    final kind = kindIn(text);
    // a mesh sensor node's own (sensor-node/): an ESP32-C6, its slot smaller still; and a C6 is
    // nothing else here
    if (chip == chipEsp32c6) {
      if (kind != 'sensor') throw FwError('an ESP32-C6 image that is no OUI SPY mesh sensor build');
      if (b.length > fwMaxSizeSensor) throw FwError("${b.length} bytes is more than a mesh sensor's app slot (${fwMaxSizeSensor ~/ 1024} KB)");
      return FwImage._(b, name, chip, cs(48, 80), cs(80, 112), cs(128, 144), cs(112, 128), buildStamp(text), kind, hash ? sha256Hex(b) : '', elf);
    }
    if (kind == 'sensor') throw FwError('a mesh sensor build for chip id $chip: the sensor nodes are ESP32-C6');
    // an OUI-SPY node's app slot is half the Recon's
    if (!isReconKind(kind) && b.length > fwMaxSize) throw FwError('${b.length} bytes is more than an OUI-SPY node\'s app slot (${fwMaxSize ~/ 1024} KB)');
    return FwImage._(b, name, chip, cs(48, 80), cs(80, 112), cs(128, 144), cs(112, 128), buildStamp(text), kind, hash ? sha256Hex(b) : '', elf);
  }

  String get label => '${fwNames[kind] ?? kind} ${build.isNotEmpty ? build : '$date $time'}';
}

const _months = ['Jan', 'Feb', 'Mar', 'Apr', 'May', 'Jun', 'Jul', 'Aug', 'Sep', 'Oct', 'Nov', 'Dec'];

/// The newest `Mmm dd yyyy hh:mm:ss` in the image: the firmware's FW_BUILD.
String buildStamp(String text) {
  DateTime? best;
  var out = '';
  for (final m in RegExp(r'([A-Z][a-z]{2}) ([ \d]\d) (\d{4}) (\d\d):(\d\d):(\d\d)').allMatches(text)) {
    final mo = _months.indexOf(m.group(1)!);
    if (mo < 0) continue;
    final t = DateTime(int.parse(m.group(3)!), mo + 1, int.parse(m.group(2)!.trim()), int.parse(m.group(4)!), int.parse(m.group(5)!), int.parse(m.group(6)!));
    if (best == null || t.isAfter(best)) {
      best = t;
      out = m.group(0)!;
    }
  }
  return out;
}

/// `OUISPY-KIND=<lowercase>` in the image; images from before the marker are detectors. A Recon
/// image also carries its C5 images' kinds (reconvrx, reconrid: it names the C5's slots by them),
/// ahead of its own wherever the linker put them: an S3 build's own kind ([fwKinds]) wins.
/// The Recon's images carry no kind of their own: the linker drops FW_KIND (rb_mesh.cpp), which
/// nothing refers to, and only the OUI SPY env keeps it (-Wl,-u,FW_KIND). An image naming both
/// C5 slots (c5_slots.h) and no other kind is the Recon's, then; a C5's own image names itself
/// alone (reconvrx, reconrid), and stays that (its chip is refused anyway: [FwImage.parse]).
String kindIn(String text) {
  String? first;
  final named = <String>{};
  for (final m in RegExp(r'OUISPY-KIND=([a-z]{1,16})').allMatches(text)) {
    final k = m.group(1)!;
    if (fwKinds.contains(k)) return k;
    first ??= k;
    named.add(k);
  }
  if (named.length == 2 && named.containsAll(const ['reconvrx', 'reconrid'])) return 'reconblue';
  return first ?? 'detector';
}

/// "Oct 27 2026 21:21:25" (an image) -> "Oct27 21:21:25" (what nodes report, plus a kind letter).
String fwCompact(String build) {
  final x = RegExp(r'^([A-Z][a-z]{2}) +(\d{1,2}) \d{4} (\d\d:\d\d:\d\d)$').firstMatch(build);
  return x == null ? '' : '${x.group(1)}${x.group(2)!.padLeft(2, '0')} ${x.group(3)}';
}

/// Does a node reporting [nodeFw] already run [build]?
bool fwIsCurrent(String nodeFw, String build) {
  if (nodeFw.isEmpty || build.isEmpty) return false;
  final f = nodeFw.trim().replaceFirst(RegExp(r'(?<=\d\d:\d\d:\d\d)[A-Z]$'), '');
  if (RegExp(r'^[A-Z][a-z]{2}\d{2} \d\d:\d\d:\d\d$').hasMatch(f)) return f == fwCompact(build);
  return f.length >= 15 && build.startsWith(f); // older firmware cut its stamp to 15 characters
}

/// "Nov 29 2026 10:48:20" (an image's build) as a time, or null.
DateTime? fwStampTime(String build) {
  final x = RegExp(r'^([A-Z][a-z]{2}) +(\d{1,2}) (\d{4}) (\d\d):(\d\d):(\d\d)$').firstMatch(build.trim());
  final mo = x == null ? -1 : _months.indexOf(x.group(1)!);
  if (x == null || mo < 0) return null;
  return DateTime(int.parse(x.group(3)!), mo + 1, int.parse(x.group(2)!), int.parse(x.group(4)!), int.parse(x.group(5)!), int.parse(x.group(6)!));
}

/// Is a node's build [nodeFw] ("Nov29 10:48:20R") older than [build] (an image's)? False when
/// either cannot be read, and for the same build or a newer one (a board on a build of its own).
/// A node's stamp names no year: the image's, or the year before for one more than half a year
/// ahead of it.
bool fwIsOlder(String nodeFw, String build) {
  final b = fwStampTime(build);
  final f = RegExp(r'^([A-Z][a-z]{2})(\d{2}) (\d\d):(\d\d):(\d\d)').firstMatch(nodeFw.trim());
  final mo = f == null ? -1 : _months.indexOf(f.group(1)!);
  if (b == null || f == null || mo < 0) return false;
  var t = DateTime(b.year, mo + 1, int.parse(f.group(2)!), int.parse(f.group(3)!), int.parse(f.group(4)!), int.parse(f.group(5)!));
  if (t.isAfter(b.add(const Duration(days: 183)))) t = DateTime(b.year - 1, t.month, t.day, t.hour, t.minute, t.second);
  return t.isBefore(b);
}

/// Why [kind] must not go on this node (the wrong board), or null when it fits.
String? boardError(String kind, String nodeFw, String id) {
  // its build not reported yet: no telling its board, and the node takes any image
  if (nodeFw.trim().isEmpty) return "$id hasn't reported its build: read its status first";
  final have = nodeKindOf(nodeFw);
  if (boardFamily(have) != boardFamily(kind)) return '$id is ${boardOf(have)}: the ${fwNames[kind] ?? kind} build is for ${boardOf(kind)}';
  // the OUI SPY build of the Recon's firmware and the mesh builds keep the fleet key and the
  // mesh's settings in different places: either put over the other brings the board up off the
  // fleet with no key, its mesh off. They never replace each other here (an OUI SPY board gets
  // its first OUI SPY build over USB)
  if (isOuispyUnifiedKind(kind) != isOuispyUnifiedKind(have)) {
    return isOuispyUnifiedKind(have)
        ? '$id runs the OUI SPY build: it takes OUI SPY builds only (the ${fwNames[kind] ?? kind} build goes on over USB)'
        : '$id runs the ${fwNames[have] ?? have} build: the OUI SPY build goes on over USB, not over the air';
  }
  return null;
}

/// An image checked against a node: the chip, then the board. Null when it may go on.
String? imageError(FwImage img, FleetNode n) {
  if (img.c5) return boardFamily(nodeKindOf(n.fw)) == 'recon' || n.fw.trim().isEmpty ? null : "${n.id} is no Recon: the image is for a Recon's C5";
  // a mesh sensor's image (ESP32-C6) goes on a mesh sensor node alone: the board check says so
  if (img.chip != chipEsp32s3 && img.chip != chipEsp32c6) return 'built for chip id ${img.chip}, not the ESP32-S3 these nodes use';
  return boardError(img.kind, n.fw, n.id);
}

// ------------------------------------------------------------ the dashboard's REST, raw

/// One request to the dashboard that keeps its answer even on an error (Dashboard.post
/// throws the body of a 400 away): (status, decoded JSON). Status 0: no answer.
Future<(int, dynamic)> dashReq(
  Dashboard d,
  String method,
  String path, {
  Object? json,
  List<int>? bytes,
  Map<String, String> headers = const {},
  Duration timeout = const Duration(seconds: 15),
}) async {
  if (d.base.isEmpty) return (0, null);
  try {
    final rq = http.Request(method, d.uri(path))..headers.addAll({...d.authHeaders, ...headers});
    if (json != null) {
      rq.headers['Content-Type'] = 'application/json';
      rq.body = jsonEncode(json);
    } else if (bytes != null) {
      rq.headers['Content-Type'] = 'application/octet-stream';
      rq.bodyBytes = bytes;
    }
    final r = await http.Response.fromStream(await rq.send().timeout(timeout));
    dynamic body;
    try {
      body = jsonDecode(utf8.decode(r.bodyBytes));
    } catch (_) {}
    return (r.statusCode, body);
  } catch (_) {
    return (0, null);
  }
}

String dashError((int, dynamic) r, String what) {
  final (st, b) = r;
  if (b is Map && b['error'] != null) return '${b['error']}';
  return st == 0 ? 'no answer from the dashboard' : '$what: HTTP $st';
}

// ------------------------------------------------------------ where images come from

/// The dashboard's library: {kind: {size, sha256, build, kind}} of what this checkout built.
Future<Map<String, Map<String, dynamic>>> fwLibrary(Dashboard d) async {
  final j = await d.getJson('/api/firmware/library');
  if (j is! Map) return {};
  return {
    for (final e in j.entries)
      if (e.value is Map) '${e.key}': (e.value as Map).cast<String, dynamic>(),
  };
}

/// Folders the app can read a .bin from without a file picker: a phone's Download folder, a
/// desktop's Downloads, an iPhone's firmware folder in the app's own documents (made here, so the
/// Files app shows it under On My iPhone, OUI-SPY Recon, for a .bin to be put in).
Future<List<Directory>> fwFolders() async {
  if (defaultTargetPlatform == TargetPlatform.iOS) {
    try {
      final d = Directory('${(await getApplicationDocumentsDirectory()).path}/firmware');
      await d.create(recursive: true);
      return [d];
    } catch (_) {
      return [];
    }
  }
  final out = <Directory>[];
  try {
    final ext = await getExternalStorageDirectory();
    if (ext != null) out.add(Directory('${ext.path}/firmware'));
  } catch (_) {}
  try {
    out.add(Directory('${(await getApplicationDocumentsDirectory()).path}/firmware'));
  } catch (_) {}
  if (deskBuild) {
    try {
      final d = await getDownloadsDirectory();
      if (d != null) out.add(d);
    } catch (_) {}
  } else {
    out.add(Directory('/sdcard/Download'));
  }
  return out;
}

/// What the path box starts with when nothing is loaded: a .bin in the Download folder (an
/// iPhone's: in its firmware folder).
Future<String> fwPathHint() async {
  if (defaultTargetPlatform == TargetPlatform.iOS) {
    final d = await fwFolders();
    return d.isEmpty ? '' : '${d.first.path}/firmware.bin';
  }
  if (!deskBuild) return '/sdcard/Download/firmware.bin';
  try {
    final d = await getDownloadsDirectory();
    if (d != null) return '${d.path}/firmware.bin';
  } catch (_) {}
  return '';
}

/// The .bin files in [fwFolders], newest first.
Future<List<File>> fwFiles() async {
  final out = <File>[];
  for (final d in await fwFolders()) {
    try {
      if (!await d.exists()) continue;
      await for (final f in d.list()) {
        if (f is File && f.path.toLowerCase().endsWith('.bin')) out.add(f);
      }
    } catch (_) {}
  }
  out.sort((a, b) => b.statSync().modified.compareTo(a.statSync().modified));
  return out;
}

/// An image from a path on the phone or an http(s) URL. Throws [FwError].
Future<FwImage> fwLoad(String where) async {
  where = where.trim();
  final name = where.split('/').last.split('?').first;
  final List<int> data;
  if (where.startsWith('http://') || where.startsWith('https://')) {
    try {
      final r = await http.get(Uri.parse(where)).timeout(const Duration(seconds: 60));
      if (r.statusCode != 200) throw FwError('HTTP ${r.statusCode} from $where');
      data = r.bodyBytes;
    } on FwError {
      rethrow;
    } catch (e) {
      throw FwError('could not download it ($e)');
    }
  } else {
    // a desktop's ~/ is its home folder
    final home = Platform.environment['HOME'] ?? '';
    if (where.startsWith('~/') && home.isNotEmpty) where = '$home${where.substring(1)}';
    final f = File(where);
    if (!await f.exists()) throw FwError('no file at $where');
    data = await f.readAsBytes();
  }
  return compute(_parse, (data, name));
}

FwImage _parse((List<int>, String) a) => FwImage.parse(a.$1, name: a.$2);

/// The firmware built into the app (tool/make_firmware.py): {kind: {file, size, sha256, build}}.
Future<Map<String, Map<String, dynamic>>> fwBundled() async {
  try {
    final j = jsonDecode(await rootBundle.loadString('assets/firmware/manifest.json')) as Map;
    return {for (final e in j.entries) '${e.key}': (e.value as Map).cast<String, dynamic>()};
  } catch (_) {
    return {};
  }
}

/// A built-in image, checked like any other. Throws [FwError].
Future<FwImage> fwLoadBundled(String kind) async {
  final b = await rootBundle.load('assets/firmware/$kind.bin');
  return compute(_parse, (b.buffer.asUint8List(b.offsetInBytes, b.lengthInBytes), '$kind.bin'));
}

// ------------------------------------------------------------ an update run

/// One node's part in a run: the step it is on, how far, and the line under its bar.
class FwStep {
  FwStep(this.id);
  final String id;

  /// waiting (its turn not come), staging (the image going to the board on the link),
  /// checking (that board checks and saves it), offering, sending, installing (the node
  /// restarts into it), confirming (its build asked for), then done, failed, unconfirmed
  /// (not heard on its new build in time) or skipped.
  String state = 'waiting';

  /// 0 to 100; null while a step under way has nothing to measure (an indeterminate bar).
  int? pct = 0;

  /// Its place in this node's part: [step] of [steps] (0: a step with no number).
  int step = 0, steps = 0;

  /// The step in words ("Sending to bushes over the mesh"), and the line under the bar: its
  /// numbers, what it waits for, or why it failed (in the firmware's words where it said).
  String title = '', detail = '';

  /// A failure, short (the phonestat field).
  String why = '';
  int? kbps;

  /// When this step began (the row's clock), and when the node's part ended.
  DateTime since = FwRun.now();
  DateTime? ended;

  bool get over => const {'done', 'failed', 'unconfirmed', 'skipped'}.contains(state);
  bool get live => !over && state != 'waiting';
  Duration get elapsed => (ended ?? FwRun.now()).difference(since);
}

/// Bytes a second over the last few seconds, from (time, bytes done) samples.
class _Rate {
  final _s = <(DateTime, int)>[];
  void reset() => _s.clear();
  void add(int done) {
    final t = FwRun.now();
    if (_s.isNotEmpty && done < _s.last.$2) _s.clear(); // started over
    _s.add((t, done));
    while (_s.length > 2 && t.difference(_s.first.$1) > const Duration(seconds: 8)) {
      _s.removeAt(0);
    }
  }

  double? get perS {
    if (_s.length < 2) return null;
    final dt = _s.last.$1.difference(_s.first.$1).inMilliseconds / 1000;
    final db = _s.last.$2 - _s.first.$2;
    return dt < 0.5 || db <= 0 ? null : db / dt;
  }
}

/// A firmware run: stage once on the board that sends it (the board on the phone's link, or
/// the dashboard's home), then each remote in turn, that board last (app.js fwGo). Each row
/// says its step: through the board on the link, a remote's six are the upload to that
/// board, its check, the offer, the send over the mesh, the node's install and restart, and
/// its new build confirmed from its status.
class FwRun extends ChangeNotifier {
  FwRun._();
  static final I = FwRun._();

  /// The run's clock, and its waits (tests shorten them): a confirmation asks the node's
  /// status every [confirmEvery] for [confirmFor] after its send is done; a send the board
  /// says nothing of for [quietFor] is asked about (fwstatus), for [stallFor] is dead; a
  /// fwsend with no answer waits [sendGrace] for the send's own lines. A command over the
  /// mesh (a status read) keeps the board's command channel busy about 4 s, and a fwsend
  /// meanwhile is refused (mesh busy): it waits [busyWait] after the run's own status read,
  /// and goes again that long after such a refusal.
  static DateTime Function() now = timeNow;
  static Duration confirmEvery = const Duration(seconds: 15),
      confirmFor = const Duration(minutes: 4),
      quietFor = const Duration(seconds: 20),
      stallFor = const Duration(minutes: 2),
      sendGrace = const Duration(seconds: 10),
      busyWait = const Duration(seconds: 5);

  bool running = false, _stop = false;
  String what = '', error = '';

  /// The board the image is staged on, how the phone reaches it ([via]: Bluetooth or USB;
  /// '' through the dashboard, to its home), and whether it is the fleet's home.
  String hub = '', via = '';
  bool hubHome = false;

  /// The staging, one for every row: probe (the board asked what it holds), upload, check
  /// (it checks and saves the image), staged, skipped (it held this very image), failed.
  String stage = '';
  int stagePct = 0;
  String stageDetail = '';
  DateTime started = FwRun.now();
  DateTime? ended;
  final steps = <String, FwStep>{};
  Backend? _backend;
  Timer? _clock;
  DateTime _polled = DateTime(0); // the run's last status read over the mesh

  Duration get elapsed => (ended ?? now()).difference(started);

  /// A step's news for [id]: a new state or step starts its clock again. [spin]: under way
  /// with nothing to measure.
  void _step(String id, String state, {int? step, String? title, int? pct, bool spin = false, String? detail, int? kbps, String? why}) {
    final s = steps.putIfAbsent(id, () => FwStep(id));
    if (s.state != state || (step != null && step != s.step)) s.since = now();
    s.state = state;
    if (step != null) s.step = step;
    if (title != null) s.title = title;
    if (spin) {
      s.pct = null;
    } else if (pct != null) {
      s.pct = pct;
    }
    if (detail != null) s.detail = detail;
    if (kbps != null) s.kbps = kbps;
    if (why != null) s.why = why;
    if (s.over) s.ended ??= now();
    notifyListeners();
  }

  // the dashboard's steps carry no number: their names come from the state
  static const _dashTitles = {'staging': 'Staging on the home', 'sending': 'Sending over the mesh', 'installing': 'Installing'};

  void _set(String id, String state, {int? pct, String? detail, int? kbps}) =>
      _step(id, state, pct: pct, detail: detail, kbps: kbps, title: _dashTitles[state], why: state == 'failed' ? detail : null);

  void _begin(String label, List<String> ids, {required Backend backend, required String hub, String via = '', bool hubHome = false, Map<String, int> of = const {}}) {
    running = true;
    _stop = false;
    what = label;
    error = '';
    _backend = backend;
    this.hub = hub;
    this.via = via;
    this.hubHome = hubHome;
    stage = '';
    stagePct = 0;
    stageDetail = '';
    started = now();
    ended = null;
    steps
      ..clear()
      ..addEntries(ids.map((i) => MapEntry(i, FwStep(i)..steps = of[i] ?? 0)));
    // the live rows' clocks tick
    _clock?.cancel();
    _clock = Timer.periodic(const Duration(seconds: 1), (_) {
      if (running) notifyListeners();
    });
    notifyListeners();
  }

  void _end([String err = '']) {
    running = false;
    if (ExpFlags.fastUsbFlash && App.ready) {
      App.I.usb?.link.suppressWatchdog = false;
      App.I.ble?.link.suppressWatchdog = false;
    }
    error = err;
    ended = now();
    _clock?.cancel();
    _clock = null;
    for (final s in steps.values) {
      if (s.over) continue;
      s.state = 'skipped';
      s.ended = now();
      s.detail = 'not sent: ${err.isNotEmpty ? err : 'the run ended first'}';
    }
    notifyListeners();
    final bad = steps.values.where((s) => s.state == 'failed' || s.state == 'unconfirmed').length;
    App.I.m.toast(err.isNotEmpty ? 'firmware: $err' : (bad > 0 ? 'firmware: $bad node(s) need attention' : 'firmware: all selected nodes updated'));
  }

  /// Stops the run after the node in flight; through the board on the phone's link also
  /// aborts the transfer itself, and stops waiting on the builds still being confirmed.
  Future<void> abort() async {
    _stop = true;
    notifyListeners();
    final l = _backend ?? App.I.link;
    if (l is LocalMesh) {
      await l.fwAbort();
    } else if (l is Dashboard) {
      // the dashboard has no abort route: its fwabort goes to the home's console
      await l.sendLine('fwabort');
    }
  }

  /// The run in one field for the board's console (main.dart's phonestat line), no space in
  /// it: `fw=idle`, `fw=staging:-:34`, `fw=sending:712B3C:47`, `fw=failed:712B3C:<why>`.
  String get stat {
    if (running) {
      if (stage == 'probe' || stage == 'upload') return 'fw=staging:-:$stagePct';
      final at = steps.values.where((s) => s.state == 'checking').firstOrNull;
      if (stage == 'check' && at != null) return 'fw=checking:-:${at.elapsed.inSeconds}s';
      // the node in flight first, then a build being confirmed
      for (final st in const ['offering', 'sending', 'installing', 'confirming']) {
        final s = steps.values.where((s) => s.state == st).firstOrNull;
        if (s != null) return 'fw=$st:${s.id}:${st == 'sending' ? '${s.pct ?? 0}' : '${s.elapsed.inSeconds}s'}';
      }
      return 'fw=running:-:-';
    }
    if (ended == null || now().difference(ended!) > const Duration(minutes: 10)) return 'fw=idle';
    final bad = steps.values.where((s) => s.state == 'failed' || s.state == 'unconfirmed').firstOrNull;
    if (bad != null) return 'fw=${bad.state}:${bad.id}:${fwSlug(bad.why.isNotEmpty ? bad.why : bad.detail)}';
    if (error.isNotEmpty) return 'fw=failed:-:${fwSlug(error)}';
    if (steps.values.any((s) => s.state == 'skipped')) return 'fw=stopped:-:-';
    return 'fw=done:${steps.length == 1 ? steps.keys.single : '-'}:100';
  }

  /// Updates [ids] (the hub among them is done last, see [fwHub]) with a built-in or library
  /// build of [kind] or an uploaded [img], through whichever backend the app is on.
  Future<void> run(List<String> ids, {String? kind, FwImage? img}) async {
    if (running) return;
    final m = App.I.m;
    // the Recon's C5: through the Recon on the phone's link, whatever its role in the mesh
    if ((img?.c5 ?? false) || (img == null && kind != null && isC5Kind(kind))) return _runC5(ids, kind: kind, img: img);
    // The board on the phone's own link (Bluetooth or USB) updates itself whatever its role in
    // the mesh: staged on it over the link, then fwself. A Recon that is a remote in its fleet,
    // or has no home in range, could not be updated from the phone at all: it all went through
    // a home.
    final link = App.I.link;
    if (link is LocalMesh && ids.length == 1 && link.selfId.isNotEmpty && ids.first == link.selfId && link.homeId != link.selfId) {
      final n = m.nodes[link.selfId];
      final k = kind ?? img?.kind ?? 'reconblue';
      if (n != null) {
        final e = img != null ? imageError(img, n) : boardError(k, n.fw, n.id);
        if (e != null) {
          m.toast(e);
          return;
        }
      }
      FwImage im;
      try {
        im = img ?? await fwLoadBundled(k);
      } catch (e) {
        m.toast('firmware: $e');
        return;
      }
      _begin(im.label, [link.selfId], backend: link, hub: link.selfId, via: _linkVia(link), of: {link.selfId: 4});
      try {
        await _own(link, im);
      } catch (e) {
        _end('$e');
      }
      return;
    }
    final l = App.I.link;
    final hub = fwHub(l is LocalMesh ? l.selfId : null, m.nodes.values);
    if (hub == null) {
      m.toast(l is LocalMesh ? 'the board on the link has not said which node it is yet' : 'no home node: the dashboard sends firmware through its home');
      return;
    }
    final k = kind ?? img?.kind ?? 'detector';
    // never one board's firmware on the other
    for (final id in ids) {
      final n = m.nodes[id];
      if (n == null) continue;
      final e = img != null ? imageError(img, n) : boardError(k, n.fw, n.id);
      if (e != null) {
        m.toast(e);
        return;
      }
    }
    final remotes = [
      for (final id in ids)
        if (id != hub) id,
    ];
    final self = ids.contains(hub);
    if (l is LocalMesh) {
      // through the board on the phone's link: a built-in build comes from the app
      FwImage im;
      try {
        im = img ?? await fwLoadBundled(k);
      } catch (e) {
        m.toast('firmware: $e');
        return;
      }
      _begin(im.label, [...remotes, if (self) hub], backend: l, hub: hub, via: _linkVia(l), hubHome: m.nodes[hub]?.role == 'home', of: {for (final id in remotes) id: 6, if (self) hub: 4});
      try {
        await _hub(l, hub, remotes, self, im);
      } catch (e) {
        _end('$e');
      }
      return;
    }
    _begin(img != null ? img.label : '${fwNames[k] ?? k} (library)', [...remotes, if (self) hub], backend: l, hub: hub, hubHome: true);
    try {
      if (l is Dashboard) {
        await _dash(l, hub, remotes, self, kind: kind, img: img);
      } else {
        _end('no backend');
      }
    } catch (e) {
      _end('$e');
    }
  }

  static String _linkVia(LocalMesh mesh) => mesh.label == 'ble' ? 'Bluetooth' : 'USB';

  static int? _boots(FleetNode? n) => ((n?.cfg['boots'] ?? n?.tlm['boots']) as num?)?.toInt();

  /// A tick for a wait of [d]: often enough to keep to it, never busy.
  static Duration _tickOf(Duration d) => Duration(milliseconds: (d.inMilliseconds ~/ 4).clamp(10, 1000));

  /// Waits until [ok] holds or [d] passes (or the run is stopped).
  Future<void> _until(bool Function() ok, Duration d) async {
    final until = now().add(d);
    while (!ok() && !_stop && now().isBefore(until)) {
      await Future<void>.delayed(_tickOf(d));
    }
  }

  // ---- through the board on the phone's link (Bluetooth or USB), whatever its role

  /// The board on the phone's link updating itself (any mesh role): its four steps.
  /// A C5 image ([isC5Kind]) on the Recon on the phone's link: staged on its S3 (steps 1 and 2),
  /// written into its kind's C5 slot (3) and read back (4): [_c5Install].
  Future<void> _runC5(List<String> ids, {String? kind, FwImage? img}) async {
    final m = App.I.m, link = App.I.link;
    if (link is! LocalMesh || link.selfId.isEmpty) {
      m.toast("The C5's firmware goes through the Recon on this app's link: connect it over $boardLinks");
      return;
    }
    if (ids.length != 1 || ids.single != link.selfId) {
      m.toast("The C5's firmware goes through the Recon on this app's link: pick it alone");
      return;
    }
    final n = m.nodes[link.selfId];
    if (n != null && n.fw.isNotEmpty && boardFamily(nodeKindOf(n.fw)) != 'recon') {
      m.toast('${m.nodeName(link.selfId)} is no Recon: it has no C5');
      return;
    }
    FwImage im;
    try {
      im = img ?? await fwLoadBundled(kind!);
    } catch (e) {
      m.toast('firmware: $e');
      return;
    }
    if (!im.c5 || !isC5Kind(im.kind)) {
      m.toast("${im.label} is not an image for the Recon's C5");
      return;
    }
    _begin(im.label, [link.selfId], backend: link, hub: link.selfId, via: _linkVia(link), of: {link.selfId: 4});
    try {
      if (await _stage(link, link.selfId, im) && !_stop) await _c5Install(link, im);
      _end(_stop ? 'stopped' : '');
    } catch (e) {
      _end('$e');
    }
    // what it runs now, read again (the Firmware page and the Fleet's mark)
    Future.delayed(const Duration(seconds: 5), () => ReconFw.I.check(link).catchError((_) {}));
  }

  /// How long the C5 may take to run another slot after `c5boot` (it restarts into it), and to
  /// write a slot (`fwc5`: about 30 s for 1.5 MB at 500 kbps); settable for tests.
  static Duration c5BootWait = const Duration(seconds: 45), c5WriteWait = const Duration(minutes: 8);
  static Duration c5Poll = const Duration(milliseconds: 1500);

  /// What the Recon on the link says its C5 holds and runs (`c5`): {"run","pend","s0".."s2","sha"},
  /// or null with no answer (a C5 that predates link updates, or its link down).
  static Future<Map<String, dynamic>?> c5Status(LocalMesh mesh) async {
    final r = await mesh.nodeRun(mesh.selfId, 'c5_status');
    final line = '${r.r?['reply'] ?? ''}';
    if (!line.startsWith('C5 {')) return null;
    try {
      final j = (jsonDecode(line.substring(3)) as Map).cast<String, dynamic>();
      return j['ok'] == 1 && j['c5'] is Map ? (j['c5'] as Map).cast<String, dynamic>() : null;
    } catch (_) {
      return null;
    }
  }

  /// The build each of the C5's slots holds, by slot: the first 4 bytes of its ELF's SHA-256
  /// ("" an empty slot, null for a C5 whose firmware does not say: link_ota.h link_ota_slot_shas).
  static List<String>? c5Shas(Map<String, dynamic>? c5) {
    final s = c5?['sha'];
    if (s is! String) return null;
    final l = s.split(',');
    return l.length == 3 ? l : null;
  }

  /// Steps 3 and 4 of a C5 image staged on the Recon on [mesh]: its C5 moved off the image's
  /// own slot when it runs that one (`c5boot` the other: a slot that runs is never written), the
  /// image written into its slot (`fwc5`, C5OTA lines), the C5 back on the slot it ran, and
  /// that slot's build read back. Whatever fails, the C5 is put back on the slot it ran.
  Future<void> _c5Install(LocalMesh mesh, FwImage img) async {
    final me = mesh.selfId, name = App.I.m.nodeName(me), kind = fwNames[img.kind] ?? img.kind;
    final slot = fwC5Slot[img.kind]!;
    const title = "Into the C5's slot";
    _step(me, 'installing', step: 3, title: title, spin: true, detail: 'Asking $name what its C5 holds and runs (c5)');
    final c5 = await c5Status(mesh);
    final run = (c5?['run'] as num?)?.toInt();
    if (c5 == null || run == null) {
      return _step(me, 'failed', detail: "$name's C5 did not answer: its firmware predates updates through the S3, or its link is down", why: 'no C5');
    }
    Future<bool> runs(int want, Duration within) async {
      final end = now().add(within);
      while (now().isBefore(end) && !_stop) {
        await Future<void>.delayed(c5Poll);
        final s = await c5Status(mesh);
        if ((s?['run'] as num?)?.toInt() == want && (s?['pend'] ?? 0) == 0) return true;
      }
      return false;
    }

    int? away; // the slot the C5 runs while its own is written
    if (run == slot) {
      // the other slot with an image in it: C5VRX for the scanner, the scanner for C5VRX
      final other = slot == 1 ? 0 : 1;
      final o = c5['s$other'];
      if (o is! Map || o.isEmpty) {
        return _step(
          me,
          'failed',
          detail: "$name's C5 runs $kind and its other slot is empty: with nothing to run meanwhile, slot $slot cannot be written",
          why: 'no other C5 slot',
        );
      }
      away = other;
      _step(me, 'installing', step: 3, title: title, spin: true, detail: '$name restarts its C5 on slot $other while slot $slot is written (c5boot $other)');
      final b = await mesh.nodeRun(me, 'c5_boot', {'slot': other});
      if (b.r == null || !await runs(other, c5BootWait)) {
        return _step(me, 'failed', detail: "$name's C5 did not move to slot $other: ${b.err ?? 'it still runs slot $slot'}", why: 'c5boot');
      }
    }
    Future<void> back() async {
      if (away == null) return;
      await mesh.nodeRun(me, 'c5_boot', {'slot': slot});
      await runs(slot, c5BootWait);
    }

    if (_stop) return back();
    // the write: its progress lines as it goes
    var done = false, failed = '';
    final fin = Completer<void>();
    final sub = mesh.c5otaLines.listen((j) {
      final st = '${j['state'] ?? ''}', pct = (j['pct'] as num?)?.toInt() ?? 0, kbps = (j['kbps'] as num?)?.toInt();
      if (st == 'done') {
        done = true;
        if (!fin.isCompleted) fin.complete();
      } else if (st == 'failed') {
        failed = '${j['err'] ?? 'failed'}';
        if (!fin.isCompleted) fin.complete();
      } else {
        _step(me, 'installing', step: 3, title: title, pct: pct, kbps: kbps, detail: '$name writes $kind into its C5\'s slot $slot ($st, $pct%)');
      }
    });
    try {
      _step(me, 'installing', step: 3, title: title, pct: 0, detail: '$name writes $kind into its C5\'s slot $slot (fwc5)');
      final w = await mesh.nodeRun(me, 'fw_c5');
      if (w.r == null) {
        await back();
        return _step(me, 'failed', detail: "$name did not write its C5: ${w.err}", why: w.err ?? 'fwc5');
      }
      await fin.future.timeout(c5WriteWait, onTimeout: () => failed = 'no end of the write within ${fwSpan(c5WriteWait)}');
    } finally {
      await sub.cancel();
    }
    if (!done) {
      await back();
      return _step(me, 'failed', detail: "$name's C5 write failed: $failed", why: failed);
    }
    // back on the slot it ran, then the slot's build read back
    _step(me, 'confirming', step: 4, title: 'Confirming its new build', spin: true, detail: away == null ? 'Reading what slot $slot holds now (c5)' : '$name restarts its C5 on slot $slot, the new $kind (c5boot $slot)');
    if (away != null) {
      await mesh.nodeRun(me, 'c5_boot', {'slot': slot});
      if (!await runs(slot, c5BootWait)) {
        return _step(me, 'failed', detail: "$name's C5 did not come back on slot $slot after the write: it runs slot $away (c5boot $slot again, or update it over USB)", why: 'c5boot back');
      }
    }
    final shas = c5Shas(await c5Status(mesh));
    if (shas == null) {
      // a C5 that does not say its slots' builds (firmware from before): written and running
      return _step(me, 'done', detail: '$name\'s C5 has $kind in slot $slot (its C5 does not say which build: it took the whole image)');
    }
    if (shas[slot] != img.elf) {
      return _step(me, 'failed', detail: "$name's C5 slot $slot holds build ${shas[slot]}, not the one sent (${img.elf})", why: 'other build');
    }
    // (C5VRX written while the scanner runs: it holds it, and runs it when FPV opens)
    _step(me, 'done', detail: away != null ? "$name's C5 runs $kind ${img.build} from slot $slot" : "$name's C5 holds $kind ${img.build} in slot $slot");
  }

  Future<void> _own(LocalMesh mesh, FwImage img) async {
    if (!await _stage(mesh, mesh.selfId, img)) return;
    if (_stop) return _end('stopped');
    await _selfInstall(mesh, img);
    _end(_stop ? 'stopped' : '');
    // a Recon: what it runs now, once it is back from its restart
    if (isReconKind(img.kind)) Future.delayed(const Duration(seconds: 20), () => ReconFw.I.check(mesh).catchError((_) {}));
  }

  Future<void> _hub(LocalMesh mesh, String home, List<String> remotes, bool self, FwImage img) async {
    if (mesh.selfId.isEmpty || mesh.selfId != home) return _end('the board on the link is not the one sending');
    // (a hub not picked only stages: no row of its own)
    if (!await _stage(mesh, home, img)) return;
    for (final id in steps.keys.toList()) {
      _step(id, 'waiting', pct: 0, detail: '');
    }
    _queue();
    final confirms = <Future<void>>[];
    for (final id in remotes) {
      if (_stop) break;
      final n = App.I.m.nodes[id];
      final oldFw = n?.fw ?? '', oldBoots = _boots(n);
      if (await _send(mesh, id, img)) confirms.add(_confirm(mesh, id, img, step: 5, oldFw: oldFw, oldBoots: oldBoots));
      _queue();
    }
    // the board on the link goes last, once the others are confirmed: it is their link to
    // the phone (and maybe their home) while they restart into their new builds
    if (self && !_stop) {
      await Future.wait(confirms);
      if (!_stop) await _selfInstall(mesh, img);
    }
    await Future.wait(confirms);
    _end(_stop ? 'stopped' : '');
  }

  static const _slowStageModes = {'detector', 'pcap', 'blesniff'};

  /// Steps 1 and 2 of every row, at once: the image goes to the board on the link one time
  /// for all of them (fwstatus first: a board that holds this very image is not sent it
  /// again), then that board checks and saves it. False when it failed (the run is over).
  Future<bool> _stage(LocalMesh mesh, String board, FwImage img) async {
    final name = App.I.m.nodeName(board);
    final kb = (img.size / 1024).round();
    final up = 'Upload to $name over $via', check = '$name checks and saves it';
    final rate = _Rate();
    var shown = DateTime(0);
    void all(String state, int step, String title, {int? pct, bool spin = false, required String detail}) {
      for (final id in steps.keys.toList()) {
        _step(id, state, step: step, title: title, pct: pct, spin: spin, detail: detail);
      }
    }

    stage = 'probe';
    stageDetail = 'asking $name what it has staged';
    all('staging', 1, up, pct: 0, detail: '$stageDetail (fwstatus)');

    final suppressedLinks = <LineLink>{
      if (ExpFlags.fastUsbFlash) ...[
        mesh.link,
        if (App.I.usb != null) App.I.usb!.link,
        if (App.I.ble != null) App.I.ble!.link,
      ],
    };
    for (final l in suppressedLinks) {
      l.suppressWatchdog = true;
    }

    String? pausedMode;
    final ({Map<String, dynamic>? r, String? err}) st;
    try {
      if (ExpFlags.fastUsbFlash && mesh.label == 'usb' && !img.c5) {
        final pre = await mesh.nodeRun(board, 'fw_status');
        final idle = pre.r?['idle'] is Map ? (pre.r!['idle'] as Map).cast<String, dynamic>() : null;
        final alreadyStaged = idle != null && fwStagedIs(idle, img.size, img.sha256, strict: true);
        final fastFw = ((idle?['fast'] as num?)?.toInt() ?? 0) == 1;
        if (!alreadyStaged && !fastFw) {
          final node = App.I.m.nodes[board];
          final tlmKind = '${node?.tlm['kind'] ?? ''}'.trim();
          final nodeKind = tlmKind.isNotEmpty ? tlmKind : nodeKindOf(node?.fw ?? '');
          if (isOuispyUnifiedKind(nodeKind)) {
            var runningMode = '${node?.tlm['app'] ?? ''}'.trim();
            if (runningMode.isEmpty) {
              final mr = await mesh.nodeRun(board, 'raw', {'line': 'mode', 'silent': true});
              runningMode = RegExp(r'^OK mode (\S+)').firstMatch('${mr.r?['reply'] ?? ''}')?.group(1) ?? '';
            }
            if (_slowStageModes.contains(runningMode)) {
              all('staging', 1, up, pct: 0, detail: 'Pausing $runningMode mode for faster USB upload');
              final p = await mesh.nodeRun(board, 'blue_mode', {'mode': '-', 'silent': true});
              final rep = '${p.r?['reply'] ?? ''}'.toLowerCase();
              if (p.r != null && !rep.contains('reboot')) {
                pausedMode = runningMode;
              } else if (rep.contains('reboot')) {
                all('staging', 1, up, pct: 0, detail: 'Board rebooted to pause $runningMode; waiting for reconnect...');
                await _until(() => !mesh.link.open, const Duration(seconds: 3));
                await _until(() => mesh.link.open, const Duration(seconds: 15));
              }
            }
          }
        }
      }

      st = await mesh.nodeRun(board, 'fw_stage', {
        'image': img.bytes,
        'sha256': img.sha256,
        'phase': (String p) {
          switch (p) {
            case 'begin':
              stage = 'upload';
              stageDetail = '0 of $kb KB';
              all('staging', 1, up, pct: 0, detail: '$name makes room for $kb KB (fwbegin)');
            case 'data':
              rate.reset();
            case 'end':
              stage = 'check';
              stagePct = 100;
              stageDetail = '$name checks the SHA-256 and saves it';
              all('checking', 2, check, spin: true, detail: '$name checks the SHA-256 and writes it to its spare slot (fwend): 10 to 30 s, its console busy meanwhile');
            case 'verify':
              all('checking', 2, check, spin: true, detail: 'no answer to fwend in ${LocalMesh.fwEndWait.inSeconds} s: asking $name whether it has it staged (fwstatus)');
            case 'skip':
              stage = 'skipped';
              stagePct = 100;
              all('staging', 1, up, pct: 100, detail: '$name already has this image staged (the same SHA-256 and size): no upload');
          }
        },
        'progress': (int done, int size) {
          rate.add(done);
          final p = size == 0 ? 0 : done * 100 ~/ size;
          // a line a chunk: the rows a few times a second, and at every percent
          if (p == stagePct && now().difference(shown) < const Duration(milliseconds: 300)) return;
          shown = now();
          stagePct = p;
          stageDetail = _upNote(done, size, rate.perS);
          if (stage == 'upload') all('staging', 1, up, pct: p, detail: stageDetail);
        },
      });
    } finally {
      if (pausedMode != null && mesh.link.open) {
        try {
          await mesh.nodeRun(board, 'blue_mode', {'mode': pausedMode, 'silent': true});
        } catch (_) {}
      }
      for (final l in suppressedLinks) {
        l.suppressWatchdog = false;
      }
    }
    if (st.r == null) {
      final e = st.err ?? noAnswer;
      if (_stop) {
        _end('stopped');
        return false;
      }
      stage = 'failed';
      for (final id in steps.keys.toList()) {
        _step(id, 'failed', detail: '$name: $e', why: e);
      }
      _end('staging failed: $e');
      return false;
    }
    stagePct = 100;
    if (st.r!['skipped'] == true) {
      stage = 'skipped';
      stageDetail = '$name already has this image staged (the same SHA-256 and size): no upload';
    } else {
      stage = 'staged';
      stageDetail = st.r!['recovered'] == true ? '$kb KB on $name (fwend\'s answer was lost: fwstatus says it is staged)' : '$kb KB on $name, checked';
    }
    return true;
  }

  /// "34% · 470 of 1374 KB · 9.8 KB/s · about 1 min 32 s left"
  static String _upNote(int done, int size, double? perS) {
    final p = size == 0 ? 0 : done * 100 ~/ size;
    final kb = '${(done / 1024).round()} of ${(size / 1024).round()} KB';
    if (perS == null) return '$p%  ·  $kb';
    return '$p%  ·  $kb  ·  ${fwKBs(perS)}  ·  ${fwLeft((size - done) / perS)}';
  }

  /// The rows waiting their turn say what for: the board sends to one node at a time, and
  /// installs on itself after the others.
  void _queue() {
    final m = App.I.m, link = m.nodeName(hub);
    final order = [
      for (final id in steps.keys)
        if (id != hub) id,
    ];
    final cur = order.where((id) => const {'offering', 'sending'}.contains(steps[id]!.state)).firstOrNull;
    final waiting = order.where((id) => steps[id]!.state == 'waiting').toList();
    String now0(String id) {
      final s = steps[id]!;
      return '${m.nodeName(id)} (${s.state == 'sending' ? 'sending, ${s.pct ?? 0}%' : 'being offered it'})';
    }

    for (final (i, id) in waiting.indexed) {
      final ahead = [if (cur != null) now0(cur), for (final w in waiting.take(i)) m.nodeName(w)];
      steps[id]!.detail = 'waiting its turn: $link sends to one node at a time${ahead.isEmpty ? '' : '; first ${ahead.join(', then ')}'}';
    }
    final me = steps[hub];
    if (me != null && me.state == 'waiting') {
      final left = order.where((id) => !steps[id]!.over).map(m.nodeName).toList();
      me.detail = '$link installs it on itself last${left.isEmpty ? '' : ', once ${left.join(', ')} ${left.length == 1 ? 'has' : 'have'} it and ${left.length == 1 ? 'is' : 'are'} confirmed'}';
    }
    notifyListeners();
  }

  /// Steps 3 and 4 of a remote: the board on the link offers it the image (fwsend), then
  /// sends it over the mesh. True when the node has it all (the send's "done").
  Future<bool> _send(LocalMesh mesh, String id, FwImage img) async {
    final m = App.I.m;
    final name = m.nodeName(id), link = m.nodeName(hub);
    final offer = 'Offering it to $name', send = 'Sending to $name over the mesh';
    _step(id, 'offering', step: 3, title: offer, spin: true, detail: '$link offers $name the image over the mesh (fwsend), signed with the fleet key');
    _queue();
    var started = false;
    var last = now();
    final rate = _Rate();
    final got = Completer<Map<String, dynamic>?>();
    final sub = mesh.otaLines.where((o) => o['node'] == id).listen((o) {
      final state = '${o['state']}';
      if (state == 'offered' || state == 'sending') {
        started = true;
      } else if (!started) {
        return; // an earlier send's report (fwstatus prints the last send's first)
      }
      last = now();
      final pct = (o['pct'] as num?)?.toInt() ?? 0, bytes = (o['bytes'] as num?)?.toInt() ?? 0;
      switch (state) {
        case 'offered' || 'sending' when bytes <= 0 && pct <= 0:
          _step(id, 'offering', step: 3, title: offer, spin: true, detail: 'offered: waiting for $name to take it (the offer stands 60 s)');
        case 'sending':
          rate.add(bytes);
          _step(id, 'sending', step: 4, title: send, pct: pct, kbps: (o['kbps'] as num?)?.toInt(), detail: _sendNote(o, rate.perS, img.size));
        case 'done' || 'failed':
          if (!got.isCompleted) got.complete(o);
      }
      _queue();
    });
    // not on the heels of a status read of the run's own: the board would say mesh busy
    final clear = _polled.add(busyWait);
    if (now().isBefore(clear)) await _until(() => !now().isBefore(clear), busyWait);
    var r = await mesh.nodeRun(id, 'fw_send');
    // mesh busy: another command's rounds (a status read, the app's or the board's own) for a
    // few seconds more, so once more after them
    for (var i = 0; i < 3 && r.r == null && !started && !_stop && (r.err ?? '').contains('mesh busy'); i++) {
      _step(id, 'offering', detail: '$link is busy with another command over the mesh: offering it again in ${fwSpan(busyWait)} (${r.err})');
      await _until(() => started, busyWait);
      if (started || _stop) break;
      r = await mesh.nodeRun(id, 'fw_send');
    }
    if (r.r == null && !started) {
      final e = r.err ?? noAnswer;
      final refused = e.startsWith('fwsend:') || e.startsWith('usage:');
      // no answer: the send's own lines may still say it is under way
      if (!refused && e != 'aborted') await _until(() => started, sendGrace);
      if (!started) {
        unawaited(sub.cancel());
        _step(id, 'failed', detail: refused ? '$link refused it: ${e.substring(e.indexOf(':') + 1).trim()}' : '$link: $e', why: e);
        return false;
      }
    }
    // the board reports every 2 s while it sends: quiet a while, it is asked (fwstatus, whose
    // report line comes here as any other); quiet for [stallFor], the send is dead
    var asked = now();
    final watch = Timer.periodic(_tickOf(quietFor), (_) {
      final quiet = now().difference(last);
      if (_stop || quiet >= stallFor) {
        if (!got.isCompleted) got.complete(null);
      } else if (quiet >= quietFor && now().difference(asked) >= quietFor && mesh.link.open) {
        asked = now();
        unawaited(mesh.nodeRun(hub, 'fw_status'));
      }
    });
    final o = await got.future;
    watch.cancel();
    unawaited(sub.cancel());
    if (o == null) {
      _step(id, 'failed', detail: _stop ? 'stopped (fwabort sent to $link)' : 'no word from $link about the send for ${fwSpan(stallFor)}', why: _stop ? 'stopped' : 'stalled');
      return false;
    }
    if (o['state'] == 'failed') {
      final err = '${o['err'] ?? ''}'.trim();
      _step(id, 'failed', detail: err.isEmpty ? 'the send failed' : err, why: err.isEmpty ? 'send-failed' : err);
      return false;
    }
    _step(id, 'sending', step: 4, title: send, pct: 100, detail: 'all ${(img.size / 1024).round()} KB sent');
    return true;
  }

  /// "47% · 646 of 1374 KB · 96 kbps · direct · about 1 min 10 s left"
  static String _sendNote(Map<String, dynamic> o, double? perS, int size0) {
    final pct = (o['pct'] as num?)?.toInt() ?? 0, bytes = (o['bytes'] as num?)?.toInt() ?? 0;
    final size = (o['size'] as num?)?.toInt() ?? size0;
    final kbps = (o['kbps'] as num?)?.toInt();
    final direct = o['direct'];
    return [
      '$pct%',
      '${(bytes / 1024).round()} of ${(size / 1024).round()} KB',
      if (kbps != null && kbps > 0) '$kbps kbps',
      if (direct != null) (direct == 1 || direct == true) ? 'direct' : 'relayed',
      if (perS != null && size > bytes) fwLeft((size - bytes) / perS),
    ].join('  ·  ');
  }

  /// The board on the link installs the staged image on itself (fwself) and restarts: steps
  /// 3 and 4 of its row.
  Future<void> _selfInstall(LocalMesh mesh, FwImage img) async {
    final me = mesh.selfId, name = App.I.m.nodeName(me);
    final n = App.I.m.nodes[me];
    final oldFw = n?.fw ?? '', oldBoots = _boots(n);
    _step(me, 'installing', step: 3, title: '$name installs and restarts', spin: true, detail: '$name writes it to its boot slot and restarts into it (fwself); the link drops a moment');
    final r = await mesh.nodeRun(me, 'fw_self');
    if (r.r == null && r.err != noAnswer) {
      _step(me, 'failed', detail: '$name: ${r.err}', why: r.err);
      return;
    }
    // (its answer lost: it may be restarting already; its build will say)
    await _confirm(mesh, me, img, step: 3, oldFw: oldFw, oldBoots: oldBoots);
  }

  /// A node's last two steps: it installs the image and restarts into it (step [step]), then
  /// its status is asked every [confirmEvery] until its build is the new one (done), its old
  /// one is back (failed: it rolled back), or [confirmFor] passes. A node keeps a new build
  /// once it hears the fleet's home within 3 minutes of restarting (a Recon: or the phone on
  /// its console): with no home heard, it is watched for the whole time.
  Future<void> _confirm(LocalMesh mesh, String id, FwImage img, {required int step, required String oldFw, int? oldBoots}) async {
    final m = App.I.m;
    final name = m.nodeName(id), link = m.nodeName(hub), kind = fwNames[img.kind] ?? img.kind;
    final self = id == mesh.selfId;
    final pollEvery = (ExpFlags.fastUsbFlash && self && confirmEvery > const Duration(seconds: 4)) ? const Duration(seconds: 4) : confirmEvery;
    const title = 'Confirming its new build';
    final t0 = now();
    // the board on the phone's link keeps it once the app talks to its console again (the Recon's
    // firmware and the OUI SPY board's on it alike: rb_mesh.cpp otaConsoleHeard)
    bool keeps() => (self && (isReconKind(img.kind) || isOuispyUnifiedKind(img.kind))) || fwKeepsOnFleet(img.kind) || fwHomeHeard(m.nodes.values, except: id);
    const noHome = 'it keeps it once it hears the home, and none is heard here (without one within 3 min of restarting it goes back to its old build)';
    final restarting = '$name checks the image and restarts into $kind';
    _step(id, 'installing', step: step, title: '$name installs and restarts', spin: true, detail: '$restarting${keeps() ? '' : ': $noHome'}');
    // an image with no build stamp in it: nothing the node reports can be told from its old build
    if (img.build.isEmpty) return _step(id, 'done', detail: '$name has it and restarts into it (the image has no build stamp to confirm it by)');
    var asks = 0, sawNew = false, restarted = false;
    var heard = '', newFw = '', oldHeard = '';
    final fin = Completer<void>();
    void finish(String state, String detail, String why) {
      if (fin.isCompleted) return;
      _step(id, state, detail: detail, why: why);
      fin.complete();
    }

    String asking() => '${heard.isEmpty ? '' : '$heard. '}Asking $name for its build every ${fwSpan(pollEvery)} (asked $asks ${asks == 1 ? 'time' : 'times'})';
    void show() => _step(id, steps[id]!.state, detail: steps[id]!.state == 'confirming' ? asking() : heard);
    final sub = mesh.rstLines.where((r) => '${r['node']}'.toUpperCase() == id).listen((r) {
      final fw = '${r['fw'] ?? ''}'.trim();
      if (fw.isEmpty || fin.isCompleted) return;
      final since = now().difference(t0);
      final boots = (r['boots'] as num?)?.toInt(), up = (r['up'] as num?)?.toInt();
      if ((boots != null && oldBoots != null && boots > oldBoots) || (up != null && up + 2 < since.inSeconds)) restarted = true;
      if (fwIsCurrent(fw, img.build) && nodeKindOf(fw) == img.kind) {
        sawNew = true;
        newFw = fw;
        if (keeps()) return finish('done', '$name runs $kind $fw', '');
        // with no home heard it goes back 3 min after restarting: watched the whole time
        heard =
            '$name runs $kind $fw now, but no home is heard: without one it goes back to its old build 3 min after restarting, '
            'so it is watched until ${fwSpan(confirmFor)} after the send';
        _step(id, 'confirming', step: step + 1, title: title, spin: true, detail: asking());
        return;
      }
      if (sawNew || restarted) {
        final rr = '${r['rr'] ?? ''}';
        final crashed = const {'PANIC', 'TASK_WDT', 'INT_WDT', 'WDT'}.contains(rr);
        final what = fw == oldFw || oldFw.isEmpty ? 'went back to its old build $fw' : 'restarted into $fw, not the new build';
        final why = crashed
            ? 'the new build did not start (it ${resetReasonText(rr)})'
            : (fwKeepsOnFleet(img.kind)
                  ? 'it heard no node of its fleet within 3 min of restarting into it'
                  : (fwHomeHeard(m.nodes.values, except: id) ? 'it did not hear the home within 3 min of restarting into it' : 'no home heard within 3 min of restarting into it'));
        return finish('failed', '$name $what: $why', 'rolled-back');
      }
      oldHeard = fw;
      heard = '$name still runs its old build $fw: not restarted into $kind yet';
      show();
    });
    var linkDown = false;
    var next = t0.add(pollEvery); // the next status read
    while (!fin.isCompleted) {
      final since = now().difference(t0);
      if (_stop) {
        finish('unconfirmed', 'stopped before its new build was confirmed', 'stopped');
        break;
      }
      if (since >= confirmFor) {
        final span = fwSpan(confirmFor);
        if (sawNew) {
          finish('done', '$name runs $kind $newFw (still on it $span after the send)', '');
        } else if (oldHeard.isNotEmpty) {
          final home = keeps() ? 'it did not hear the home' : 'no home heard';
          finish('failed', '$name still runs its old build $oldHeard $span after the send: it did not take $kind, or went back to its old build ($home within 3 min of restarting)', 'old-build');
        } else {
          finish('unconfirmed', '$name not heard in the $span since the send: its new build is not confirmed (read its status when it is back)', 'not-heard');
        }
        break;
      }
      // its status every [pollEvery] (while the phone's link is down, once it is back; while
      // another node is being offered its image, once that is done: the offer's rounds hold the
      // board's command channel, and a status read would keep the offer waiting; and never
      // within [busyWait] of another node's, whose rounds would turn this one away)
      final offering = steps.values.any((s) => s.state == 'offering');
      if (!mesh.link.open) {
        if (ExpFlags.fastUsbFlash && self) next = now();
        if (!linkDown) {
          linkDown = true;
          _step(id, 'confirming', step: step + 1, title: title, spin: true, detail: 'the phone\'s $via link to $link is down: its build is asked for once it is back');
        }
      } else if (!now().isBefore(next) && !offering && now().difference(_polled) >= busyWait) {
        asks++;
        linkDown = false;
        _polled = now();
        next = now().add(pollEvery);
        _step(id, 'confirming', step: step + 1, title: title, spin: true, detail: asking());
        unawaited(mesh.nodeRun(id, 'status'));
      }
      await Future.any([fin.future, Future<void>.delayed(_tickOf(pollEvery))]);
    }
    unawaited(sub.cancel());
  }

  // ---- the dashboard

  Future<Map<String, dynamic>?> _cmd(Dashboard d, String id, String op, Map<String, dynamic> args) async {
    final r = await dashReq(d, 'POST', '/api/nodes/$id/cmd', json: {'op': op, 'args': args});
    final b = r.$2;
    if (r.$1 != 200 || b is! Map || b['ok'] != true || b['job'] is! Map) {
      _set(id, 'failed', detail: dashError(r, op));
      return null;
    }
    return (b['job'] as Map).cast<String, dynamic>();
  }

  /// Polls /api/jobs until the job settles; [onJob] sees every update.
  Future<Map<String, dynamic>?> _wait(Dashboard d, Map<String, dynamic> job, String node, Duration limit, void Function(Map<String, dynamic>) onJob) async {
    final until = timeNow().add(limit);
    while (timeNow().isBefore(until)) {
      if (_stop) return null;
      final j = await d.getJson('/api/jobs?node=$node');
      if (j is List) {
        for (final x in j) {
          if (x is Map && x['id'] == job['id']) {
            final jm = x.cast<String, dynamic>();
            onJob(jm);
            if (const ['done', 'failed', 'partial'].contains(jm['state'])) return jm;
          }
        }
      }
      await Future.delayed(const Duration(seconds: 1));
    }
    return null;
  }

  String _jobErr(Map<String, dynamic>? j) {
    if (j == null) return _stop ? 'stopped' : 'no result in time';
    final e = '${j['error'] ?? ''}';
    if (e.isNotEmpty) return e;
    final rs = j['replies'];
    return rs is Map ? rs.values.map((x) => x is Map ? '${x['text']}' : '$x').join(', ') : '${j['state']}';
  }

  Future<void> _dash(Dashboard d, String home, List<String> remotes, bool self, {String? kind, FwImage? img}) async {
    if (img != null) {
      final up = await dashReq(d, 'POST', '/api/firmware', bytes: img.bytes, headers: {'X-Filename': img.name}, timeout: const Duration(seconds: 120));
      if (up.$1 != 200 || up.$2 is! Map || (up.$2 as Map)['ok'] != true) return _end('upload refused: ${dashError(up, 'upload')}');
    }
    // one node, a library build: fw_install (the dashboard stages, then sends or self-installs)
    final one = [...remotes, if (self) home];
    if (kind != null && img == null && one.length == 1) {
      final id = one.single;
      _set(id, 'staging', pct: 0, detail: 'staging on home');
      final job = await _cmd(d, id, 'fw_install', {'kind': kind});
      if (job == null) return _end();
      final j = await _wait(d, job, id, const Duration(minutes: 45), (x) => _dashProgress(id, x));
      _set(id, j?['state'] == 'done' ? 'done' : 'failed', pct: j?['state'] == 'done' ? 100 : null, detail: j?['state'] == 'done' ? 'updated, rebooting' : _jobErr(j));
      return _end();
    }
    final a = <String, dynamic>{'kind': ?kind, 'convert': true};
    stage = 'upload';
    final sj = await _cmd(d, home, 'fw_stage', {'kind': ?kind});
    if (sj == null) return _end('staging refused');
    final st = await _wait(d, sj, home, const Duration(minutes: 10), (x) {
      stagePct = (x['progress'] as num?)?.toInt() ?? stagePct;
      notifyListeners();
    });
    if (st?['state'] != 'done') return _end('staging failed: ${_jobErr(st)}');
    stagePct = 100;
    stage = 'staged';
    for (final id in remotes) {
      if (_stop) return _end('stopped');
      _set(id, 'sending', pct: 0, detail: 'offering');
      final job = await _cmd(d, id, 'fw_send', a);
      if (job == null) continue;
      final j = await _wait(d, job, id, const Duration(minutes: 40), (x) => _dashProgress(id, x));
      _set(id, j?['state'] == 'done' ? 'done' : 'failed', pct: j?['state'] == 'done' ? 100 : null, detail: j?['state'] == 'done' ? fwDoneDetail(App.I.m.nodes.values, id) : _jobErr(j));
    }
    if (self && !_stop) {
      _set(home, 'installing', pct: 100);
      final job = await _cmd(d, home, 'fw_self', a);
      if (job != null) {
        final j = await _wait(d, job, home, const Duration(minutes: 2), (_) {});
        _set(home, j?['state'] == 'done' ? 'done' : 'failed', detail: j?['state'] == 'done' ? 'installing, rebooting' : _jobErr(j));
      }
    }
    _end(_stop ? 'stopped' : '');
  }

  void _dashProgress(String id, Map<String, dynamic> j) {
    final ota = j['ota'] is Map ? (j['ota'] as Map) : const {};
    final staging = j['op'] == 'fw_stage' || j['state'] == 'queued';
    final pct = (j['progress'] as num?)?.toInt(), kbps = (ota['kbps'] as num?)?.toInt();
    _set(
      id,
      staging ? 'staging' : 'sending',
      pct: pct,
      kbps: kbps,
      detail: [if (pct != null) '$pct%', staging ? 'staging on home' : '${ota['state'] ?? j['state'] ?? ''}', if (kbps != null && kbps > 0) '$kbps kbps'].join('  ·  '),
    );
  }
}

/// Which node sends firmware on to the others ([FwRun.run]): over the phone's own link
/// ([linkSelf], the board on it: Bluetooth or USB) that board, whatever its role in the mesh
/// (a Recon out with the phone is the hub there; fwsend takes any role); with the dashboard,
/// the home. Null: none (a link board that has not said which node it is, or no home).
String? fwHub(String? linkSelf, Iterable<FleetNode> nodes) {
  if (linkSelf != null) return linkSelf.isEmpty ? null : linkSelf;
  return nodes.where((n) => n.isHome).firstOrNull?.id;
}

/// What a node that has its new build is told: it keeps it once it hears the fleet's home in
/// the 3 minutes after it restarts into it. Without a home heard here now it says so, or the
/// update would look done and then quietly go back to the old build.
String fwDoneDetail(Iterable<FleetNode> nodes, String id) {
  final home = fwHomeHeard(nodes, except: id) || (nodes.where((n) => n.id == id).firstOrNull?.isSensor ?? false);
  return home
      ? 'updated, rebooting into it'
      : 'updated, rebooting into it: it keeps it once it hears the home (no home heard here now; '
            'without one within 3 min of restarting it goes back to its old build)';
}

/// A node of [kind] keeps a new build once it hears any node of its fleet (frames sealed with its
/// key), home or not: the mesh sensor node, which needs no home (firmware mesh_ota.h
/// otaFleetHeard; the user: "blue means its connected to mesh"). The board sending it the image is
/// one, so no home need be heard for it.
bool fwKeepsOnFleet(String kind) => kind == 'sensor';

/// Whether a home is heard in the fleet ([except] aside): a node keeps a new build once it
/// hears the home within 3 minutes of restarting into it. (A mesh link on the phone's link is
/// marked the home there, as it speaks for the mesh, but it is a remote: its role says so.)
bool fwHomeHeard(Iterable<FleetNode> nodes, {String? except}) => nodes.any((n) => n.id != except && n.heard && (n.role == 'home' || (n.isHome && n.role != 'remote' && n.role != 'solo')));

/// The FIRMWARE page's warning before a run through the board on the phone's link
/// ([selfId]): no home is heard and that board is not the home, so a node that takes a new
/// build goes back to its old one 3 minutes after restarting into it. Null with a home heard
/// (that board or another).
String? fwNoHome(Iterable<FleetNode> nodes, String selfId) {
  if (selfId.isEmpty || fwHomeHeard(nodes)) return null;
  final me = nodes.where((n) => n.id == selfId).firstOrNull;
  final name = me?.label ?? selfId;
  return 'No home is heard in the fleet, and $name is not the home. A node keeps a new build only once it hears '
      "the fleet's home within 3 minutes of restarting into it; with none, it goes back to its old build 3 minutes later."
      "${me?.kind == 'recon' ? " The Recon is the fleet's home by default." : ''} "
      'Make $name the home (it restarts as the home, on the channel it is on), or update with your home in range.';
}

/// A wait in words: "15 s", "4 min", "1 min 30 s".
String fwSpan(Duration d) {
  final s = d.inSeconds < 0 ? 0 : d.inSeconds;
  if (s < 60) return '$s s';
  final m = s ~/ 60, r = s % 60;
  return r == 0 ? '$m min' : '$m min $r s';
}

/// A rate: "9.8 KB/s", "12.5 KB/s", "140 KB/s".
String fwKBs(double bytesPerS) {
  final k = bytesPerS / 1024;
  return '${k < 100 ? k.toStringAsFixed(1) : k.round()} KB/s';
}

/// Roughly how long is left: "about 1 min 20 s left", "about 45 s left", "a few seconds left".
String fwLeft(double seconds) {
  final s = seconds.isFinite ? seconds.round() : 0;
  if (s < 10) return 'a few seconds left';
  if (s < 60) return 'about ${(s / 5).round() * 5} s left';
  if (s >= 600) return 'about ${(s / 60).round()} min left';
  var m = s ~/ 60, r = ((s % 60) / 10).round() * 10;
  if (r == 60) {
    m++;
    r = 0;
  }
  return r == 0 ? 'about $m min left' : 'about $m min $r s left';
}

/// A row's clock: "0:42", "12:05", "1:02:09".
String fwClock(Duration d) {
  final s = d.inSeconds < 0 ? 0 : d.inSeconds;
  String two(int v) => v.toString().padLeft(2, '0');
  final h = s ~/ 3600, m = (s % 3600) ~/ 60;
  return h > 0 ? '$h:${two(m)}:${two(s % 60)}' : '$m:${two(s % 60)}';
}

/// A reason as one word, for a console field: lower case, dashes between words, 40
/// characters at most (cut at a word).
String fwSlug(String s) {
  var t = s.toLowerCase().replaceAll(RegExp(r'[^a-z0-9.%]+'), '-').replaceAll(RegExp(r'^-+|-+$'), '');
  if (t.length > 40) {
    t = t.substring(0, 40);
    final i = t.lastIndexOf('-');
    if (i > 16) t = t.substring(0, i);
  }
  return t.isEmpty ? '-' : t;
}

/// What the Recon on the phone's link runs, against what this app carries ([fwBundled]): its
/// S3's build (the "fw" of its status) and each of its C5's slots' (`c5`: the first 4 bytes of an
/// ELF's SHA-256, link_ota.h). Read each time a Recon comes on the link ([LocalMesh.onSelf]) and
/// after an update of it; what is behind shows on the Firmware page and as a mark where the page
/// is opened. Never a pop-up.
class ReconFw extends ChangeNotifier {
  ReconFw._();
  static final I = ReconFw._();

  /// The Recon it is about ('' none), what its C5 said, and when.
  String id = '';
  Map<String, dynamic>? c5;
  DateTime? at;

  /// The builds this app carries that the Recon does not run: 'reconblue' (its S3, older than
  /// this app's), 'reconrid' (its C5's scanner) and 'reconvrx' (its C5's FPV receiver), each not
  /// the build this app carries.
  List<String> behind = const [];
  bool get any => behind.isNotEmpty;

  Map<String, Map<String, dynamic>>? _bundled;
  bool _busy = false;

  /// For tests: what the app carries.
  @visibleForTesting
  set bundledForTest(Map<String, Map<String, dynamic>> b) => _bundled = b;

  @visibleForTesting
  void resetForTest() {
    id = '';
    c5 = null;
    at = null;
    behind = const [];
    _bundled = null;
    _busy = false;
  }

  Future<void> check(LocalMesh mesh) async {
    if (_busy) return;
    final me = mesh.selfId, fw = App.I.m.nodes[me]?.fw ?? '';
    if (me.isEmpty || fw.isEmpty || !isReconKind(nodeKindOf(fw))) {
      if (id.isNotEmpty) {
        id = '';
        c5 = null;
        behind = const [];
        notifyListeners();
      }
      return;
    }
    _busy = true;
    try {
      _bundled ??= await fwBundled();
      c5 = await FwRun.c5Status(mesh);
      id = me;
      at = timeNow();
      behind = behindOf(fw, c5, _bundled!);
      notifyListeners();
    } finally {
      _busy = false;
    }
  }

  /// Which of [bundled]'s Recon builds a Recon running S3 build [s3Fw] with C5 status [c5] lacks.
  static List<String> behindOf(String s3Fw, Map<String, dynamic>? c5, Map<String, Map<String, dynamic>> bundled) {
    final out = <String>[];
    final s3 = bundled['reconblue']?['build'];
    if (s3 is String && fwIsOlder(s3Fw, s3)) out.add('reconblue');
    if (c5 == null) return out; // its C5 did not answer: nothing known of it
    final shas = FwRun.c5Shas(c5);
    for (final k in fwC5Kinds) {
      final elf = bundled[k]?['elf'];
      if (elf is! String || elf.isEmpty) continue; // not carried
      if (shas == null) {
        // a C5 that does not say its slots' builds runs a scanner from before this check
        if (k == 'reconrid') out.add(k);
        continue;
      }
      if (shas[fwC5Slot[k]!] != elf) out.add(k);
    }
    return out;
  }
}
