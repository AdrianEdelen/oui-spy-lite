// FPV: the OUI SPY Recon's 5.8 GHz analog receiver (the C5) as the phone sees it. This is
// a straight port of the receiver's own link protocol (c5vrx/main/link_proto.h, protocol 2):
// the packet parser, the 224x168 row codec (RAW and the near-lossless DPCM + Rice "NL") and
// the INFO metrics. So once the display board passes its link packets through to USB
// (docs/FIRMWARE-NEEDS.md), the phone shows the live picture, the channel map and the lock
// events. FPV detections also arrive as `FPV {json}` console lines, so they reach the feed,
// the alerts and the Drones tab with Remote ID.
//
//   packet: A5 5A | type | a | b | len | payload | crc16 lo hi  (CRC-16/CCITT-FALSE over type..payload)
//   0x11 ROW  a = frame, b = row 0..167, payload[0] codec (0 RAW 224 B, 1 NL)
//   0x10 INFO 20 B, closes a frame (or alone while scanning)
//   0x20 CMD  a = command, b = argument (phone -> receiver, through the display)
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';

import 'app_front.dart';
import 'backend.dart';
import 'local_mesh.dart';
import 'public_files.dart' show appOwnDir;
import 'sdr.dart' show SdrSession;
import 'steady.dart';
import 'whole_file.dart';

const fpvW = 224, fpvH = 168;

// ------------------------------------------------------------------ channels (c5vrx/main/rf.c)

const fpvBands = ['R', 'A', 'B', 'E', 'F', 'L'];
const fpvBandNames = ['RaceBand', 'Boscam A', 'Boscam B', 'Boscam E', 'FatShark', 'LowBand'];
const fpvMhz = [
  5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917, // R
  5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725, // A
  5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866, // B
  5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945, // E
  5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880, // F
  5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621, // L
];

/// "R6" for a channel index (band * 8 + channel - 1); "--" when unknown.
String fpvChannelName(int i) => i < 0 || i >= 48 ? '--' : '${fpvBands[i ~/ 8]}${i % 8 + 1}';

/// The index of "R6" (or of a frequency), or -1.
int fpvChannelIndex(String s) {
  final m = RegExp(r'^([RABEFL])([1-8])$').firstMatch(s.toUpperCase().trim());
  if (m != null) return fpvBands.indexOf(m.group(1)!) * 8 + int.parse(m.group(2)!) - 1;
  final f = int.tryParse(s.trim());
  return f == null ? -1 : fpvMhz.indexOf(f);
}

// ------------------------------------------------------------------ packets

const linkInfo = 0x10, linkRow = 0x11, linkCmd = 0x20;
const cmdScanStart = 1, cmdScanStop = 2, cmdChannelStep = 3, cmdMode = 4, cmdSmoothing = 5, cmdChannelSet = 6, cmdSurvey = 7, cmdHop = 8;
const modeAuto = 0, modeFine = 1, modeRaw = 2;

final Uint16List _crcTable = () {
  final t = Uint16List(256);
  for (var i = 0; i < 256; i++) {
    var c = i << 8;
    for (var b = 0; b < 8; b++) {
      c = (c & 0x8000) != 0 ? ((c << 1) ^ 0x1021) & 0xFFFF : (c << 1) & 0xFFFF;
    }
    t[i] = c;
  }
  return t;
}();

/// CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF), as link_crc16.
int linkCrc16(List<int> d, [int start = 0, int? end]) {
  var c = 0xFFFF;
  for (var i = start; i < (end ?? d.length); i++) {
    c = ((c << 8) & 0xFFFF) ^ _crcTable[((c >> 8) ^ d[i]) & 0xFF];
  }
  return c;
}

/// A packet, as link_packet builds it.
Uint8List linkPacket(int type, int a, int b, [List<int> payload = const []]) {
  final out = Uint8List(8 + payload.length);
  out.setAll(0, [0xA5, 0x5A, type, a & 0xFF, b & 0xFF, payload.length]);
  out.setAll(6, payload);
  final c = linkCrc16(out, 2, 6 + payload.length);
  out[6 + payload.length] = c & 0xFF;
  out[7 + payload.length] = c >> 8;
  return out;
}

/// The link parser (link_parser_feed): hunts for the magic, waits for the whole packet,
/// checks the CRC, and after a bad one looks again from the byte after it.
class LinkParser {
  LinkParser(this.onPacket);
  final void Function(int type, int a, int b, Uint8List payload) onPacket;
  final _q = <int>[];
  int packets = 0, crcErrors = 0, skipped = 0;

  /// Drops a half-read packet (the bytes came from another connection).
  void reset() => _q.clear();

  void feed(List<int> data) {
    _q.addAll(data);
    var s = 0;
    for (;;) {
      while (s < _q.length && !(_q[s] == 0xA5 && (s + 1 == _q.length || _q[s + 1] == 0x5A))) {
        s++;
        skipped++;
      }
      if (s + 6 > _q.length) break;
      final len = _q[s + 5];
      if (s + 8 + len > _q.length) break;
      final c = linkCrc16(_q, s + 2, s + 6 + len);
      if ((c & 0xFF) == _q[s + 6 + len] && (c >> 8) == _q[s + 7 + len]) {
        packets++;
        onPacket(_q[s + 2], _q[s + 3], _q[s + 4], Uint8List.fromList(_q.sublist(s + 6, s + 6 + len)));
        s += 8 + len;
      } else {
        crcErrors++;
        s += 1;
      }
    }
    if (s > 0) _q.removeRange(0, s);
    if (_q.length > 4096) _q.removeRange(0, _q.length - 600); // junk with no magic: keep a tail
  }
}

// ------------------------------------------------------------------ rows

/// link_row_decode: one 224-pixel row (RAW or NL) into [px]. False for a malformed row.
bool linkRowDecode(Uint8List inp, Uint8List px) => _rowDecode(inp, px, fpvW, 0, 1);

/// Row codecs 2 (NL) and 3 (RAW) are the Recon's Bluetooth half rows (`fpv blefmt half`):
/// 112 pixels, one field, drawn over two rows at twice the width.
const linkCodecHalfNl = 2, linkCodecHalfRaw = 3, fpvHalfW = fpvW ~/ 2;
bool linkRowIsHalf(Uint8List inp) => inp.isNotEmpty && (inp[0] == linkCodecHalfNl || inp[0] == linkCodecHalfRaw);

/// A half row into [px] (fpvW pixels): decoded, then widened by linear interpolation.
bool linkHalfRowDecode(Uint8List inp, Uint8List half, Uint8List px) {
  if (!_rowDecode(inp, half, fpvHalfW, linkCodecHalfRaw, linkCodecHalfNl)) return false;
  for (var x = 0; x < fpvHalfW; x++) {
    final a = half[x], b = x + 1 < fpvHalfW ? half[x + 1] : a;
    px[2 * x] = a;
    px[2 * x + 1] = (a + b + 1) >> 1;
  }
  return true;
}

bool _rowDecode(Uint8List inp, Uint8List px, int w, int codecRaw, int codecNl) {
  final len = inp.length;
  if (len < 1) return false;
  if (inp[0] == codecRaw) {
    if (len < 1 + w) return false;
    px.setRange(0, w, inp, 1);
    return true;
  }
  if (inp[0] != codecNl || len < 3) return false;
  final delta = inp[1] & 15, k = (inp[1] >> 4) & 7, q = 2 * delta + 1;
  var p = 3;
  var acc = 0; // next bits, left aligned in 32
  var n = 0;
  var r = inp[2];
  px[0] = r;
  for (var x = 1; x < w; x++) {
    while (n <= 24 && p < len) {
      acc |= inp[p++] << (24 - n);
      n += 8;
    }
    acc &= 0xFFFFFFFF;
    final z = acc == 0 ? 32 : 31 - acc.bitLength + 1;
    int v;
    if (z < 12) {
      final need = z + 1 + k;
      if (need > n) return false;
      v = (z << k) | (k > 0 ? (((acc << (z + 1)) & 0xFFFFFFFF) >> (32 - k)) : 0);
      acc = need < 32 ? (acc << need) & 0xFFFFFFFF : 0;
      n -= need;
    } else {
      const need = 12 + 9;
      if (need > n) return false;
      v = ((acc << 12) & 0xFFFFFFFF) >> (32 - 9);
      acc = (acc << need) & 0xFFFFFFFF;
      n -= need;
    }
    final qe = (v & 1) != 0 ? -((v + 1) >> 1) : (v >> 1);
    r += qe * q;
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    px[x] = r;
  }
  return true;
}

// ------------------------------------------------------------------ INFO

class FpvInfo {
  FpvInfo(Uint8List b)
    : version = b.isNotEmpty ? b[0] : 0,
      rows = b.length > 1 ? b[1] : 0,
      flags = b.length > 2 ? b[2] : 0,
      mhz = b.length > 4 ? b[3] | (b[4] << 8) : 0,
      gain = b.length > 5 ? b[5] : 0,
      error = b.length > 6 ? b[6] : 0,
      channel = b.length > 12 ? b[12] : 0xFF,
      locks = b.length > 13 ? b[13] : 0,
      power = b.length > 14 ? b[14] : 0,
      clip = b.length > 15 ? b[15] : 0,
      jitterNs = b.length > 17 ? b[17] * 4 : 0,
      late = b.length > 18 ? b[18] : 0,
      noSync = b.length > 19 ? b[19] : 0;
  final int version, rows, flags, mhz, gain, error, channel, locks, power, clip, jitterNs, late, noSync;

  bool get pal => flags & 0x01 != 0;
  /// A picture with sync on this channel: rows came, and no sync error (1 no hsync, 2 no
  /// vsync, 5 no picture) and not a neighbour's carrier (7).
  bool get video => flags & 0x02 != 0 && rows > 0 && !const [1, 2, 5, 7].contains(error);
  int get mode => (flags >> 2) & 3;
  bool get scanning => flags & 0x10 != 0;
  bool get smoothing => flags & 0x20 != 0;
  bool get survey => flags & 0x40 != 0;
  bool get hop => flags & 0x80 != 0;
  String get channelName => fpvChannelName(channel == 0xFF ? -1 : channel);
  String get errorText => const ['', 'no hsync', 'no vsync', 'lost sync', 'timeout', 'no picture', 'lost vsync', 'off carrier'][error.clamp(0, 7)];

  /// The display's proximity level (shell.cpp): (62 - gain) + 10 log10(power / 2), over 45 dB.
  /// [level] with the receiver's own noise taken out: an empty channel reads power 0-3 at
  /// any gain (after a strong drone leaves the gain sits low, where [level] would call that
  /// up to 100 %), which is nothing on the air, so 0. Under [fpvQuietPower] the receiver
  /// itself calls a channel empty; a picture with sync is never zeroed.
  double get signal => power < fpvQuietPower && !video ? 0 : level;

  double get level {
    final p = power < 2 ? 2 : power;
    return ((62 - gain) + 10 * math.log(p / 2) / math.ln10).clamp(0, 45) / 45;
  }
}

/// An FPV transmitter heard: on a lock, and once a second while locked.
class FpvDet {
  FpvDet({required this.ts, required this.mhz, required this.channel, required this.level, this.node = '', this.video = true, this.snapshot});
  final double ts;
  final int mhz, channel;
  final double level;
  final String node;
  final bool video;
  String? snapshot; // a picture saved at the time, when snapshots are on
  double? lat, lon; // where we were when it was heard (Fpv.placeAt): near it, not on it
  bool get placed => lat != null && lon != null;
  String get name => fpvChannelName(channel);

  Map<String, dynamic> toJson() => {
    'ts': ts, 'mhz': mhz, 'ch': channel, 'level': level, 'node': node, 'video': video,
    if (snapshot != null) 'snap': snapshot,
    if (placed) 'lat': lat,
    if (placed) 'lon': lon,
  };

  static FpvDet? fromJson(Object? o) {
    if (o is! Map) return null;
    double? n(Object? v) => v is num ? v.toDouble() : null;
    final ts = n(o['ts']), ch = n(o['ch']);
    if (ts == null || ch == null) return null;
    return FpvDet(ts: ts, mhz: n(o['mhz'])?.toInt() ?? 0, channel: ch.toInt(), level: n(o['level']) ?? 0, node: '${o['node'] ?? ''}', video: o['video'] != false, snapshot: o['snap'] as String?)
      ..lat = n(o['lat'])
      ..lon = n(o['lon']);
  }
}

/// A picture saved from the receiver (fpv/snapshots): a lock snap, saved when the receiver
/// locked onto a channel ([find], the find it was saved for), or a snapshot taken by hand. Its
/// channel and time are in its file's name (fpv-A1-2026-11-15T20-01-33.png).
class FpvSnap {
  FpvSnap(this.path, this.channel, this.at, {this.find});
  final String path;
  final int channel; // -1: not known
  final DateTime at;
  FpvDet? find;
  String get name => fpvChannelName(channel);
  bool get lock => find != null;

  static final _file = RegExp(r'^fpv-(.+)-(\d{4})-(\d{2})-(\d{2})T(\d{2})-(\d{2})-(\d{2})\.png$');

  /// A saved picture's file; null when the name is not one the app gives.
  static FpvSnap? ofFile(String path) {
    final m = _file.firstMatch(fpvBaseName(path));
    if (m == null) return null;
    int g(int k) => int.parse(m.group(k)!);
    return FpvSnap(path, fpvChannelIndex(m.group(1)!), DateTime(g(2), g(3), g(4), g(5), g(6), g(7)));
  }
}

/// A file's name without its folder (a snapshot is matched to its find by it: the app's folder
/// moves when the app is installed again).
String fpvBaseName(String path) => path.split(RegExp(r'[\\/]')).last;

/// One transmitter the receiver found: a channel, from the first lock to the last, how long it
/// was actually on the air (runs closer than [fpvRunGapS] join), and its strongest signal.
class FpvContact {
  FpvContact(this.channel, this.mhz, this.first) : last = first;
  final int channel, mhz;
  final double first;
  double last, onAir = 0, peak = 0;
  int runs = 1, hits = 0;
  bool video = false;
  String node = '';
  String? snapshot;
  String get name => fpvChannelName(channel);

  void see(double ts, double level, {bool video = false}) {
    final gap = ts - last;
    if (gap > fpvRunGapS) {
      runs++;
    } else if (gap > 0) {
      onAir += gap;
    }
    last = ts > last ? ts : last;
    if (level > peak) peak = level;
    hits++;
    this.video |= video;
  }
}

const fpvRunGapS = 10.0;

/// "Watch live" on an FPV transmitter's page (views/fpv_detail.dart): the channel it asks for;
/// the app goes to its FPV tab (main.dart) and sets it back to null.
final fpvWatchAsked = ValueNotifier<int?>(null);

/// A transmitter sounds again only after this long without a find on its channel.
const fpvAlertGapS = 60.0;

/// The weakest signal (0..1) that alerts: below it a lock is noise, not a transmitter.
const fpvAlertMinLevel = 0.05;

/// Seconds after the receiver starts (FPV opened, or packets after a silence) in which no
/// find is recorded: it settles its gain and may lock on noise for a moment.
const fpvWarmupS = 5.0;

/// A silence this long before a packet or FPV line counts as the receiver starting again.
const fpvSilentRestartS = 10.0;

/// Hunting: a receiver sitting with no picture this long goes back to scanning.
const fpvHuntIdleS = 6.0;

/// No status packet from the receiver this long: it is not there (unplugged, or silent).
const fpvSilentS = 3.0;

/// Under this power a channel holds nothing (the receiver's own noise reads 1-2), as the
/// receiver's HUNT_QUIET_POWER.
const fpvQuietPower = 6;

/// A channel tuned by hand holds the hunt this long, as the receiver does (HUNT_PARK_US).
const fpvParkS = 30.0;

/// A find waits this long for its first picture before it is recorded without one.
const fpvFindWaitS = 3.0;

/// A find (a scan, hop or sweep stopped on video) waiting for its first picture.
class _Find {
  _Find(this.ts, this.channel, this.mhz);
  final double ts;
  final int channel, mhz;
  double best = -1; // the strongest signal measured on its channel since: -1 none
}

/// The receiver's picture without its lines: an analog FM link at the edge of its range
/// clicks (a short bright or dark streak on one row), and a row whose sync was missed lands
/// off (the whole row wrong). Rows alternate fields, so a row's neighbours above and below
/// are a field apart and do not share its noise: a pixel far from both while they agree
/// with each other is a click, and takes their middle; a row far from its neighbours all
/// along (compared with how the frame's rows differ in general) is replaced by their mean.
/// Detail the neighbours share, edges and text, is left alone. Writes into [out].
Uint8List fpvClean(Uint8List src, Uint8List out) {
  const w = fpvW, h = fpvH;
  out.setAll(0, src);
  // whole rows first: a row far from the row above and from the row below, while those
  // two agree with each other (one bad row also differs from its neighbours, but not both)
  double dist(int y1, int y2) {
    var acc = 0;
    final a = y1 * w, b = y2 * w;
    for (var x = 0; x < w; x++) {
      acc += (src[a + x] - src[b + x]).abs();
    }
    return acc / w;
  }

  final across = List<double>.filled(h, 0); // row y-1 against row y+1
  final near = List<double>.filled(h, 0); // row y against the closer of its two neighbours
  for (var y = 1; y < h - 1; y++) {
    across[y] = dist(y - 1, y + 1);
    final up = dist(y, y - 1), down = dist(y, y + 1);
    near[y] = up < down ? up : down;
  }
  final sorted = across.sublist(1, h - 1)..sort();
  final typical = sorted[sorted.length ~/ 2];
  final bad = List<bool>.filled(h, false);
  for (var y = 1; y < h - 1; y++) {
    bad[y] = near[y] > 18 && near[y] > typical * 3 && across[y] < near[y] / 2;
  }
  for (var y = 1; y < h - 1; y++) {
    if (!bad[y] || bad[y - 1] || bad[y + 1]) continue; // two bad rows together: nothing good to borrow
    final a = (y - 1) * w, r = y * w, b = (y + 1) * w;
    for (var x = 0; x < w; x++) {
      out[r + x] = (src[a + x] + src[b + x]) >> 1;
    }
  }
  // then the clicks
  for (var y = 1; y < h - 1; y++) {
    if (bad[y]) continue;
    final a = (y - 1) * w, r = y * w, b = (y + 1) * w;
    for (var x = 0; x < w; x++) {
      final u = src[a + x], d = src[b + x], p = src[r + x];
      if ((u - d).abs() > 40) continue; // an edge runs through here: keep it
      final m = (u + d) >> 1;
      if ((p - m).abs() > 48) out[r + x] = m;
    }
  }
  return out;
}

// ------------------------------------------------------------------ the receiver

/// How long the Recon keeps the video after one ask (`fpv stream 1 <s>`): the app asks every
/// 5 s while an FPV screen is on view, so a phone that stops asking (any way at all: another
/// screen, the background, the app closed, the link gone, a lost `fpv stream 0`) gives the C5
/// back to the scanner this long after its last ask. A Recon from before reads it as
/// `fpv stream 1`, which never runs out.
const fpvLeaseS = 15;

/// How long an FPV screen shows no words for a receiver that has not spoken yet ([Fpv.askedS]).
const fpvQuietS = 12.0;

class Fpv extends ChangeNotifier {
  Fpv._() {
    parser = LinkParser(_packet);
    AppFront.I.addListener(_apply);
  }
  static final I = Fpv._();

  late final LinkParser parser;

  /// The receiver's last status packet; null until one comes, and again once none has come
  /// for [fpvSilentS] (unplugged, or gone quiet): a stale status must not look live.
  FpvInfo? get info => _info != null && _wall - _infoT < fpvSilentS ? _info : null;
  FpvInfo? _info;
  double _infoT = 0;
  Timer? _silent;
  ui.Image? frame;
  double frameT = 0; // when [frame] was published

  /// Whether [frame] is what the receiver sees now (any picture: locked video, or the snow of
  /// a channel passed by a scan or hop), not a picture left over from before.
  bool get frameLive => frame != null && _wall - frameT < 1.0;

  /// Pictures a second, from when the last ones were put on screen (up to 25 of them, the
  /// last 3 s); 0 while no picture is coming.
  double get fps {
    if (!frameLive) return 0;
    final now = _wall;
    final recent = _shownT.where((t) => now - t <= 3.0).toList();
    if (recent.length < 2) return 0;
    final span = recent.last - recent.first;
    return span <= 0 ? 0 : (recent.length - 1) / span;
  }

  final _shownT = <double>[];
  final dets = <FpvDet>[];

  /// The finds kept on the phone (fpv/finds.json), so they and their map pins survive a
  /// restart, and the pictures saved before ([snaps]). [load] once at start; each new find
  /// saves (a second later, once per burst).
  Future<void> load() async {
    await _loadFinds();
    await _loadSnaps();
    notifyListeners();
  }

  Future<void> _loadFinds() async {
    try {
      final f = await _findsFile();
      if (!await f.exists()) return;
      final l = jsonDecode(await f.readAsString());
      if (l is! List) return;
      final got = [for (final o in l) ?FpvDet.fromJson(o)];
      final have = {for (final d in dets) '${d.channel}:${d.ts}'};
      dets.addAll(got.where((d) => !have.contains('${d.channel}:${d.ts}')));
      dets.sort((a, b) => b.ts.compareTo(a.ts));
      if (dets.length > 300) dets.removeRange(300, dets.length);
      for (final d in got.reversed) {
        _contact(d.ts, d.channel, d.mhz, d.level, video: d.video, node: d.node);
      }
    } catch (_) {}
  }

  /// The pictures saved, newest first: lock snaps and snapshots ([FpvSnap]), those in
  /// fpv/snapshots from before ([load]), then each one as it is saved.
  final snaps = <FpvSnap>[];

  Future<void> _loadSnaps() async {
    try {
      final d = Directory('${(await appOwnDir()).path}/fpv/snapshots');
      if (!await d.exists()) return;
      final finds = {for (final x in dets) if (x.snapshot != null) fpvBaseName(x.snapshot!): x};
      final have = {for (final x in snaps) fpvBaseName(x.path)};
      await for (final e in d.list()) {
        if (e is! File || have.contains(fpvBaseName(e.path))) continue;
        final s = FpvSnap.ofFile(e.path);
        if (s == null) continue;
        s.find = finds[fpvBaseName(e.path)];
        snaps.add(s);
      }
      snaps.sort((a, b) => b.at.compareTo(a.at));
    } catch (_) {}
  }

  /// Deletes a saved picture from a long press on it (det_menu.dart): its file, its place in
  /// [snaps], and the mark of it on its find and its transmitter (their camera icon). The find
  /// itself stays. False when there was no file left to delete.
  Future<bool> forgetSnap(FpvSnap s) async {
    final name = fpvBaseName(s.path);
    snaps.removeWhere((x) => fpvBaseName(x.path) == name);
    var finds = false;
    for (final d in dets) {
      if (d.snapshot != null && fpvBaseName(d.snapshot!) == name) {
        d.snapshot = null;
        finds = true;
      }
    }
    for (final c in contacts) {
      if (c.snapshot != null && fpvBaseName(c.snapshot!) == name) c.snapshot = null;
    }
    if (finds) _saveSoon();
    notifyListeners();
    try {
      await File(s.path).delete();
      return true;
    } catch (_) {
      return false; // gone already
    }
  }

  /// A picture just saved, first in [snaps] (one saved under the same name, the same second on
  /// the same channel, is this one now).
  void _addSnap(FpvSnap s) {
    snaps.removeWhere((x) => fpvBaseName(x.path) == fpvBaseName(s.path));
    snaps.insert(0, s);
    notifyListeners();
  }

  Timer? _saveT;
  void _saveSoon() {
    _saveT?.cancel();
    _saveT = Timer(const Duration(seconds: 1), () async {
      try {
        final f = await _findsFile();
        await f.parent.create(recursive: true);
        await writeWhole(f, jsonEncode([for (final d in dets) d.toJson()]));
      } catch (_) {}
    });
  }

  static Future<File> _findsFile() async => File('${(await appOwnDir()).path}/fpv/finds.json');

  /// Deletes finds from a long press (det_menu.dart): [d] alone (by its channel and time, so a
  /// copy of it will do), or with [channel] every find on its channel and its transmitter with
  /// them. A transmitter with finds left on its channel is made again from them, as a restart
  /// makes it. Their map pins go; saved pictures stay in the gallery, no longer a find's.
  /// Returns how many finds went.
  int forget(FpvDet d, {bool channel = false}) {
    bool hit(FpvDet x) => x.channel == d.channel && (channel || (x.ts - d.ts).abs() < 0.001);
    final gone = dets.where(hit).toSet();
    final had = contacts.where((c) => c.channel == d.channel).firstOrNull;
    if (gone.isEmpty && (had == null || !channel)) return 0;
    dets.removeWhere(hit);
    for (final s in snaps) {
      if (gone.contains(s.find)) s.find = null;
    }
    contacts.removeWhere((c) => c.channel == d.channel);
    final left = [for (final x in dets.reversed) if (x.channel == d.channel) x]; // oldest first
    for (final x in left) {
      _contact(x.ts, x.channel, x.mhz, x.level, video: x.video, node: x.node);
    }
    if (left.isNotEmpty) {
      final c = contacts.firstWhere((c) => c.channel == d.channel);
      c.snapshot = had?.snapshot != null && left.any((x) => x.snapshot == had!.snapshot) ? had!.snapshot : left.lastWhere((x) => x.snapshot != null, orElse: () => left.last).snapshot;
      contacts.sort((a, b) => b.last.compareTo(a.last)); // newest first, as they came in
    }
    _saveSoon();
    notifyListeners();
    return gone.length;
  }

  /// Distinct transmitters, newest first (one per channel).
  final contacts = <FpvContact>[];

  /// The picture on screen as grey rows (224 x 168, cleaned when [clean] is on): what [frame]
  /// was made from, as it was put on screen.
  @visibleForTesting
  Uint8List get luma => _shownLuma;
  final _shownLuma = Uint8List(fpvW * fpvH);
  final survey = <int, FpvInfo>{}; // channel -> the last measurement of it (scan, hop, sweep or tuned)
  final surveyT = <int, double>{}; // channel -> when that measurement came

  /// How long a channel's last measurement stands on the channel map. A scan passes every
  /// channel in about 2.5 s; one older than this is not what is on the air now.
  static const surveyKeepS = 30.0;

  /// What the receiver last measured on channel [ch] (its [FpvInfo.signal] is the channel's
  /// heat on the map), or null when it has not measured it in the last [surveyKeepS] seconds.
  /// Nothing is held over or made up: a channel shows only what was measured on it.
  FpvInfo? measured(int ch) {
    final at = surveyT[ch];
    return at == null || _wall - at > surveyKeepS ? null : survey[ch];
  }

  /// How far a transmitter's signal reaches past its own channel, MHz: the receiver hears a
  /// strong one on the channels round it, 20 MHz off and more, and the 48 channels lie closer
  /// together than that (20 MHz at most between neighbours in 5645 to 5945).
  static const spillMhz = 20.0;

  /// The channels the map flags, one a transmitter, the strongest first: each one the strongest
  /// channel within [spillMhz] either side of it, so a transmitter's spill onto the channels
  /// round it is not flagged and transmitters further apart are flagged each. Measured in the
  /// last [surveyKeepS] seconds, at least [fpvAlertMinLevel] (under it nothing is on the air),
  /// and not a neighbour's carrier (error 7: what it hears is a transmitter on another channel).
  /// A stronger channel measured later within reach (a scan, a sweep) takes the flag from the
  /// ones round it; a channel not measured for [surveyKeepS] loses it. Of equals, the first
  /// channel (R1 to L8).
  List<FpvInfo> flagged() {
    final on = [
      for (var ch = 0; ch < 48; ch++)
        if (measured(ch) case final s? when s.error != 7 && s.signal >= fpvAlertMinLevel) (ch, s),
    ];
    bool beaten(int ch, FpvInfo s) => on.any(
      (o) => o.$1 != ch && (fpvMhz[o.$1] - fpvMhz[ch]).abs() <= spillMhz && (o.$2.signal > s.signal || (o.$2.signal == s.signal && o.$1 < ch)),
    );
    final out = [for (final (ch, s) in on) if (!beaten(ch, s)) s];
    out.sort((a, b) => b.signal != a.signal ? b.signal.compareTo(a.signal) : a.channel.compareTo(b.channel));
    return out;
  }
  bool snapOnLock = true, record = false;

  /// Line cleanup on the picture ([fpvClean]); off by default (the receiver's own picture).
  bool clean = false;
  final _clean = Uint8List(fpvW * fpvH);

  void setClean(bool on) {
    clean = on;
    notifyListeners();
  }
  int _lastLocks = -1;
  final _rows = Uint8List(fpvW * fpvH);
  final _rowCh = Uint8List(fpvH)..fillRange(0, fpvH, 0xFF); // the channel each row of [_rows] came from
  final _got = List<bool>.filled(fpvH, false); // rows that came in the frame being collected
  final _row = Uint8List(fpvW);
  final _half = Uint8List(fpvHalfW);
  int _frameNo = -1, _frameRows = 0;
  bool _shown = true; // the frame being collected is on screen already
  StreamSubscription<ConsoleLine>? _sub;
  Backend? _b;
  Directory? _rec;
  int _recN = 0;

  /// A find waiting for its first picture (see [_found]).
  _Find? _pend;

  /// FPV lines from the console (`FPV {json}`, `[SCAN]`/`[LINK] tuned` text) and, once the
  /// display passes them through, link packets (fed to [feedBytes] by the transport).
  void attach(Backend b) {
    _sub?.cancel();
    if (!identical(b, _b)) {
      // another receiver: its own lock counter, frames and half-read packets
      _lastLocks = -1;
      parser.reset();
      _frameNo = -1;
      _frameRows = 0;
      _shown = true;
      _got.fillRange(0, fpvH, false);
      _pend = null;
    }
    _b = b;
    _sub = b.console.stream.listen((c) => _line(c.line));
    // A Recon's display forwards the receiver's packets only once asked (`fpv stream 1`;
    // off at every boot). It is asked only while an FPV screen is on view ([watch]): asked
    // always, the Recon kept its C5 on video (so it never scanned) and flooded USB.
    _streamAsk?.cancel();
    _streamAsk = null;
    _asking = _active;
    if (_asking) _startAsking();
  }

  /// The screens showing FPV now (the FPV tab while selected, a pushed FPV page).
  final Set<Object> _watchers = {};

  /// [who] shows FPV ([on]) or stopped. The first watcher asks the display for the video
  /// (and again every 5 s: the Recon keeps it [fpvLeaseS] after each ask); the last one to
  /// leave sends `fpv stream 0`.
  // Explicit navigation opens the receiver. A targeted SDR WATCH stays tuned.
  void openView(Object who, bool on) {
    final opening = on && _watchers.isEmpty;
    if (opening) {
      _hopOnReport = true;
      if (!enabled) {
        scheduleMicrotask(() {
          if (_watchers.contains(who) && !enabled) setEnabled(true);
        });
      }
    }
    watch(who, on);
  }

  bool _hopOnReport = false;
  void watch(Object who, bool on) {
    on ? _watchers.add(who) : _watchers.remove(who);
    if (_watchers.isEmpty) _hopOnReport = false;
    _apply();
  }

  /// FPV switched on in the FPV window. Off (the default at every launch), an open FPV
  /// screen asks nothing of the Recon, so its C5 keeps scanning; on, the video runs while
  /// an FPV screen is on view. The Recon's C5 runs FPV or the SDR, never both, and whichever
  /// was switched on last has it: switched on here, the SDR's session on the same Recon goes
  /// off first (sdr.dart). [watch]: for the SDR's own WATCH (the picture of one of its FPV
  /// marks), which is the SDR's and leaves it on.
  bool enabled = false;
  void setEnabled(bool on, {bool watch = false}) {
    if (on == enabled) return;
    if (on && !watch) SdrSession.fpvOn(_b);
    if (!on) _hopOnReport = false;
    enabled = on;
    _apply();
    notifyListeners();
  }

  /// The connection FPV goes over (the SDR's session: on the same one, the same C5).
  Backend? get backend => _b;

  /// The Recon gave its C5 to the SDR and stopped the phone's video (its C5USE line, sdr.dart):
  /// the switch off to match, and the video not asked for again (`fpv stream 1`, the 5 s
  /// re-ask, would take the C5 back from the SDR, and the two would fight). Nothing sent: the
  /// Recon has stopped it.
  void sdrTookC5() {
    if (!enabled) return;
    enabled = false;
    _asking = false;
    _streamAsk?.cancel();
    _streamAsk = null;
    notifyListeners();
  }

  /// The video wanted: FPV switched on, an FPV screen on view, the app in front ([AppFront]:
  /// the FPV tab left selected in a pocket is on view to nobody).
  bool get _active => enabled && _watchers.isNotEmpty && AppFront.I.value;

  /// Asking the display for the video now.
  bool _asking = false;

  /// Seconds since the video was asked for (FPV on, its screen on view); infinite while it is
  /// not. The C5 switches to its receiver in a second or two: a screen draws its picture's place
  /// empty meanwhile, with no words about it, and says why there is none only past
  /// [fpvQuietS].
  double get askedS => _asking ? _wall - _startT : double.infinity;

  void _apply() {
    final now = _active;
    if (now == _asking || _b == null) return;
    _asking = now;
    if (now) {
      _startAsking();
    } else {
      _streamAsk?.cancel();
      _streamAsk = null;
      if (_b!.label != 'dashboard') stream(false);
    }
  }

  bool get watched => _watchers.isNotEmpty;

  /// [fpvWarmupS], settable for tests.
  @visibleForTesting
  static double warmupS = fpvWarmupS;

  /// When the receiver last started for us (FPV opened, or packets after a silence): finds
  /// within [fpvWarmupS] of it are not finds.
  double _startT = 0, _heardT = 0;
  void _heard() {
    final now = _wall;
    if (now - _heardT > fpvSilentRestartS) _startT = now;
    _heardT = now;
  }

  void _startAsking() {
    _startT = _wall;
    final b = _b;
    if (b == null || b.label == 'dashboard') return; // a bare C5 streams anyway
    _streamAsk?.cancel();
    _askStream();
    // every 5 s: the Recon keeps the video [fpvLeaseS] after an ask; the picture's settings
    // again only when no INFO has come for 5 s (a reboot, a reconnect)
    _streamAsk = Timer.periodic(const Duration(seconds: 5), (_) {
      final quiet = _infoT == 0 || _wall - _infoT > 5;
      _askStream(full: quiet);
      if (quiet) notifyListeners(); // a screen waiting on the receiver looks again ([askedS])
    });
  }

  Timer? _streamAsk;
  void _askStream({bool full = true}) {
    _say('fpv stream 1 $fpvLeaseS');
    // over Bluetooth: the half-size field the Recon makes for it, at the picked rate (a
    // Recon without blefmt answers ERR and keeps sending full frames, which still decode)
    if (full && overBle) {
      _say('fpv blefmt half');
      _say('fpv ble $bleFps');
    }
  }

  /// Link packet bytes from a connection; [from] is its [Backend.label] ('usb', 'ble'). Only
  /// the connection [attach]ed is this receiver: with a C5 on USB and a Recon over Bluetooth
  /// both send packets, and mixed together their lock counters, finds and rows would be
  /// nonsense. Untagged bytes (tests) are always taken.
  void feedBytes(List<int> d, {String? from}) {
    final b = _b;
    if (from != null && b != null && from != b.label) return;
    parser.feed(d);
  }

  @visibleForTesting
  void debugLine(String l) => _line(l);

  /// Records the find still waiting for its picture now, with what was measured.
  @visibleForTesting
  void debugSettle() => _settle();

  /// Frames put on screen since start.
  @visibleForTesting
  int debugFramesShown = 0;

  /// The receiver's own lock lines: `[SCAN] video on R6 (5843 MHz), ...`, `[HOP] video on ...`,
  /// `[SURVEY] done, strongest video on ...`. A lock whose picture does not hold never sends
  /// an `FPV {..}` line, so these count as finds too.
  static final _lockText = RegExp(r'^\[(SCAN|HOP|SURVEY)\] .*video on ([RABEFL][1-8]) \((\d+) MHz\)');

  void _line(String l) {
    final t = _lockText.firstMatch(l);
    if (t != null) {
      final ch = fpvChannelIndex(t.group(2)!);
      _found(ch, int.tryParse(t.group(3)!) ?? (ch >= 0 ? fpvMhz[ch] : 0));
      return;
    }
    if (!l.startsWith('FPV ')) return;
    _heard();
    try {
      final j = jsonDecode(l.substring(4)) as Map;
      if (j['lock'] == 0 || j['lock'] == false) return; // a status line, not a find
      // the name (R6) is unambiguous; a bare index or the frequency only when there is none
      final named = j['ch'] is String ? fpvChannelIndex('${j['ch']}') : -1;
      final ch = named >= 0
          ? named
          : j['idx'] is num
          ? (j['idx'] as num).toInt()
          : ((j['ch'] as num?)?.toInt() ?? fpvMhz.indexOf((j['mhz'] as num?)?.toInt() ?? 0));
      final d = _det(
        FpvDet(
          ts: _wall,
          mhz: (j['mhz'] as num?)?.toInt() ?? (ch >= 0 ? fpvMhz[ch] : 0),
          channel: ch,
          level: ((j['level'] as num?)?.toDouble() ?? 0).clamp(0, 1), // no level sent: none measured
          node: '${j['node'] ?? ''}',
          video: j['video'] != 0,
        ),
      );
      // a snapshot only when the picture on screen is that channel's, locked
      final i = info;
      if (d != null && i != null && i.channel == ch && i.video && !i.scanning && frameLive) _snap(d);
    } catch (_) {}
  }

  static double get _wall => debugNow?.call() ?? clockNow();

  /// The clock, for tests (null: the wall clock).
  @visibleForTesting
  static double Function()? debugNow;

  /// A find to tell the user about (a sound, a notification, a toast): a transmitter new to
  /// the list, or one back after [fpvAlertGapS] quiet. Set by the app.
  static void Function(FpvDet d)? onFound;

  /// Where we were at [ts] (s): the GPS while driving, else the home board. Set by the app;
  /// a find is pinned there on the map (heard near there).
  static (double, double)? Function(double ts)? placeAt;

  /// A scan, hop or sweep stopped on video at [ch] (its text line, or the lock counter). The
  /// line comes before any status or picture of that channel, so nothing measured yet belongs
  /// to it: the find waits for its first picture (locked, on its channel), which gives its
  /// level and its snapshot. Without one within [fpvFindWaitS] it is recorded with the
  /// strongest signal measured on its channel meanwhile (0 when none was).
  void _found(int ch, int mhz) {
    if (ch < 0 || ch >= 48) return;
    final now = _wall;
    if (_pend?.channel == ch) return; // the same lock told twice (its line and the counter)
    if (dets.any((x) => x.channel == ch && now - x.ts < 10)) return;
    _settle();
    _pend = _Find(now, ch, mhz);
  }

  /// The waiting find recorded: its level from [on] (its first picture), else from what was
  /// measured on its channel since.
  FpvDet? _settle([FpvInfo? on]) {
    final p = _pend;
    if (p == null) return null;
    _pend = null;
    final level = on?.signal ?? (p.best < 0 ? 0.0 : p.best);
    return _det(FpvDet(ts: p.ts, mhz: p.mhz, channel: p.channel, level: level, video: on != null));
  }

  /// When each channel last had real video (a picture and a signal), for the alert gap.
  final Map<int, double> _realAt = {};

  /// Records a find; null when it folds into one already listed.
  FpvDet? _det(FpvDet d) {
    // Only real video is a find: a picture seen, a signal measured, and not while the
    // receiver is starting (entering FPV, or the first packets after a silence: its gain
    // settles and it locks on noise for a moment, which was listed and alerted as a find).
    if (!d.video || d.level < fpvAlertMinLevel || d.ts - _startT < warmupS) return null;
    // one entry per channel per 10 s: a lock and its once-a-second updates fold together
    final prev = dets.where((x) => x.channel == d.channel && (d.ts - x.ts).abs() < 10).firstOrNull;
    if (prev != null) return null;
    final at = placeAt?.call(d.ts);
    if (at != null) {
      d.lat = at.$1;
      d.lon = at.$2;
    }
    dets.insert(0, d);
    if (dets.length > 300) dets.removeLast();
    // An alert only for real video: a picture seen and a signal measured. A stop with no
    // picture after it (noise, or nobody watching the FPV screen, so no picture is sent)
    // is listed, never alerted ("video, signal 0").
    if (d.video && d.level >= fpvAlertMinLevel) {
      final last = _realAt[d.channel];
      if (last == null || d.ts - last > fpvAlertGapS) onFound?.call(d);
      _realAt[d.channel] = d.ts;
    }
    _contact(d.ts, d.channel, d.mhz, d.level, video: d.video, node: d.node);
    _saveSoon();
    notifyListeners();
    return d;
  }

  /// A snapshot of the picture on screen for [d], named by its channel.
  void _snap(FpvDet d) {
    if (!snapOnLock || frame == null) return;
    snapshot(channel: d.channel, find: d).then((p) {
      d.snapshot = p;
      final c = contacts.where((x) => x.channel == d.channel).firstOrNull;
      c?.snapshot ??= p;
      _saveSoon();
      notifyListeners();
    }, onError: (_) {}); // no storage: the find stands without its picture
  }

  FpvContact? _contact(double ts, int ch, int mhz, double level, {bool video = false, String node = ''}) {
    if (ch < 0 && mhz <= 0) return null;
    var c = contacts.where((x) => x.channel == ch).firstOrNull;
    if (c == null) {
      c = FpvContact(ch, mhz, ts);
      contacts.insert(0, c);
      if (contacts.length > 64) contacts.removeLast();
    } else if (contacts.first != c) {
      contacts
        ..remove(c)
        ..insert(0, c);
    }
    c.see(ts, level, video: video);
    if (node.isNotEmpty) c.node = node;
    return c;
  }

  /// A status packet into its contact's time on the air, while locked on video.
  void _sample(FpvInfo i, double ts) {
    final ch = i.channel == 0xFF ? -1 : i.channel;
    // on-air time only from a locked picture: a scan passing the channel is not the drone
    if (i.video && !i.scanning && ch >= 0 && contacts.any((c) => c.channel == ch)) _contact(ts, ch, i.mhz, i.level, video: true);
  }

  void _packet(int type, int a, int b, Uint8List p) {
    if (type == linkRow && b < fpvH) {
      if (a != _frameNo) {
        // a new frame: the last one lost its INFO on the way, so show it now, not never
        if (_frameRows > 0 && !_shown) _publish();
        _frameNo = a;
        _frameRows = 0;
        _shown = false;
        _got.fillRange(0, fpvH, false);
      }
      if (linkRowIsHalf(p)) {
        // a Bluetooth half row: one field line, drawn over rows b and b + 1
        if (linkHalfRowDecode(p, _half, _row)) {
          for (final y in [b, b + 1]) {
            if (y >= fpvH) continue;
            _rows.setRange(y * fpvW, (y + 1) * fpvW, _row);
            _got[y] = true;
            _frameRows++;
          }
        }
      } else if (linkRowDecode(p, _row)) {
        _rows.setRange(b * fpvW, (b + 1) * fpvW, _row);
        _got[b] = true;
        _frameRows++;
      }
    } else if (type == linkInfo) {
      _heard();
      final i = FpvInfo(p);
      _info = i;
      _infoT = _wall;
      // tell the screens when the packets stop (and record a find left waiting)
      _silent?.cancel();
      _silent = Timer(const Duration(milliseconds: (fpvSilentS * 1000 + 100) ~/ 1), () {
        _settle();
        notifyListeners();
      });
      _sample(i, _wall);
      // every channel the receiver sits on (scanning, hopping, sweeping or tuned) keeps its
      // last measurement, so the screen can show what is on each one as the scan passes it.
      // While the receiver is starting ([warmupS]: FPV opened, or the first packets after a
      // silence) only a channel it hears nothing on: its gain settles and it locks on noise for
      // a moment, and the map flagged a channel with nothing on it, for its 30 s (the finds
      // were held off already, [_det]); the cold ones fill the map at once
      if (i.channel < 48 && (_wall - _startT >= warmupS || i.signal < fpvAlertMinLevel)) {
        survey[i.channel] = i;
        surveyT[i.channel] = _wall;
      }
      // a scan, hop or sweep that finds video bumps the counter. The INFO that carries it
      // has no rows (the scan stops on the lock; the picture comes with the next frame), so
      // its video flag is off: the bump alone is the find. A jump of more than a few is the
      // receiver restarting, not finds.
      final bump = (i.locks - _lastLocks) & 0xFF;
      if (_lastLocks >= 0 && bump >= 1 && bump <= 3 && i.channel < 48) _found(i.channel, i.mhz);
      _lastLocks = i.locks;
      // a find waiting for its picture: what its own channel measures meanwhile, and a
      // deadline
      final w = _pend;
      if (w != null) {
        if (i.channel == w.channel && i.signal > w.best) w.best = i.signal;
        if (_wall - w.ts > fpvFindWaitS) _settle();
      }
      if (_asking && _hopOnReport) {
        _hopOnReport = false;
        if (!i.video && !i.scanning && _pend == null && i.channel < 48) {
          _huntSent = _wall;
          unawaited(hop());
        }
      }
      _huntTick(i);
      // the INFO closes its frame: shown once, and only when its rows came (an INFO alone,
      // while scanning or with the frame skipped on a slow link, keeps the last picture)
      if (i.rows > 0 && a == _frameNo && _frameRows > 0 && !_shown) _publish();
      notifyListeners();
    }
  }

  void _publish() {
    _shown = true;
    frameT = _wall;
    debugFramesShown++;
    _shownT.add(frameT);
    if (_shownT.length > 25) _shownT.removeAt(0);
    // rows this frame did not bring: a row left from the same channel stays (a steady
    // picture over a lossy link), one from another channel is not this picture: black
    final i = _info;
    final ch = i == null ? 0xFF : i.channel;
    for (var y = 0; y < fpvH; y++) {
      if (_got[y]) {
        _rowCh[y] = ch;
      } else if (_rowCh[y] != ch) {
        _rows.fillRange(y * fpvW, (y + 1) * fpvW, 0);
        _rowCh[y] = ch;
      }
    }
    final img = clean ? fpvClean(_rows, _clean) : _rows;
    _shownLuma.setAll(0, img);
    // its find's first picture: the find's level and its snapshot come from it
    final w = _pend;
    final FpvDet? find = w != null && i != null && i.channel == w.channel && i.video && !i.scanning ? _settle(i) : null;
    // grey to RGBA with the display's auto-levels (stretch the 2..98 % range)
    final hist = List<int>.filled(256, 0);
    for (final v in img) {
      hist[v]++;
    }
    var lo = 0, hi = 255, acc = 0;
    final cut = img.length * 2 ~/ 100;
    for (var i = 0; i < 256; i++) {
      acc += hist[i];
      if (acc > cut) {
        lo = i;
        break;
      }
    }
    acc = 0;
    for (var i = 255; i >= 0; i--) {
      acc += hist[i];
      if (acc > cut) {
        hi = i;
        break;
      }
    }
    final span = (hi - lo) < 16 ? 16 : hi - lo;
    final rgba = Uint8List(fpvW * fpvH * 4);
    for (var i = 0; i < img.length; i++) {
      final v = ((img[i] - lo) * 255 ~/ span).clamp(0, 255);
      rgba[i * 4] = v;
      rgba[i * 4 + 1] = v;
      rgba[i * 4 + 2] = v;
      rgba[i * 4 + 3] = 255;
    }
    ui.decodeImageFromPixels(rgba, fpvW, fpvH, ui.PixelFormat.rgba8888, (img) {
      frame?.dispose();
      frame = img;
      if (record) _saveFrame(img);
      if (find != null) _snap(find);
      notifyListeners();
    });
  }

  Future<Directory> _dir(String sub) async {
    final d = Directory('${(await appOwnDir()).path}/fpv/$sub');
    await d.create(recursive: true);
    return d;
  }

  /// The current picture as a PNG, named by [channel] (default: the tuned one); returns its path.
  /// It goes first in [snaps]; a lock snap with its [find].
  Future<String?> snapshot({int? channel, FpvDet? find}) async {
    final f = frame;
    if (f == null) return null;
    final png = await f.toByteData(format: ui.ImageByteFormat.png);
    if (png == null) return null;
    final now = timeNow();
    final ts = now.toIso8601String().replaceAll(':', '-').split('.').first;
    final i = info;
    final ch = channel ?? (i == null || i.channel >= 48 ? -1 : i.channel);
    final name = channel != null ? fpvChannelName(channel) : (i?.channelName ?? 'ch');
    final file = File('${(await _dir('snapshots')).path}/fpv-$name-$ts.png');
    await file.writeAsBytes(png.buffer.asUint8List());
    _addSnap(FpvSnap(file.path, ch, DateTime(now.year, now.month, now.day, now.hour, now.minute, now.second), find: find));
    return file.path;
  }

  /// Recording keeps every frame as a numbered PNG in a folder of its own.
  Future<void> setRecord(bool on) async {
    record = on;
    if (on) {
      final ts = timeNow().toIso8601String().replaceAll(':', '-').split('.').first;
      _rec = await _dir('recordings/$ts');
      _recN = 0;
    } else {
      _rec = null;
    }
    notifyListeners();
  }

  Future<void> _saveFrame(ui.Image img) async {
    final d = _rec;
    if (d == null) return;
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    if (png == null) return;
    await File('${d.path}/${(_recN++).toString().padLeft(6, '0')}.png').writeAsBytes(png.buffer.asUint8List());
  }

  void setSnapOnLock(bool on) {
    snapOnLock = on;
    notifyListeners();
  }

  /// Hunting (on by default): the receiver is kept looking. Whenever it sits with no
  /// picture for [fpvHuntIdleS] (a lock lost, a transmitter gone, just plugged in) it is sent
  /// back to scanning, so the next transmitter is found without a tap. Tuning, stepping or
  /// stopping by hand parks it (you want that channel); Scan, Hop and Sweep resume it.
  bool hunt = true;
  double? _idleSince;
  double _huntSent = 0;
  double _parkUntil = 0; // a hand-tuned channel holds the hunt this long (0: parked by the switch)

  void _huntTick(FpvInfo i) {
    final now = _wall;
    if (!hunt && _parkUntil > 0 && now >= _parkUntil) {
      hunt = true; // a hand-tuned channel holds it for [fpvParkS], then the hunt goes on
      _parkUntil = 0;
      notifyListeners();
    }
    // anything on the channel (a drone too weak to lock still lifts the power well over the
    // receiver's own 1-2) keeps it there, streaming what it sees: only an empty one is left
    if (i.scanning || i.video || i.power >= fpvQuietPower) {
      _idleSince = null;
      return;
    }
    _idleSince ??= now;
    if (hunt && now - _idleSince! >= fpvHuntIdleS && now - _huntSent >= fpvHuntIdleS) {
      _huntSent = now;
      _say('fpv scan');
    }
  }

  void setHunt(bool on) {
    _hopOnReport = false;
    hunt = on;
    _parkUntil = 0;
    _idleSince = null;
    notifyListeners();
    _say('fpv auto ${on ? 1 : 0}'); // the receiver hunts by itself too (a Recon's display passes it on)
    if (on && !(info?.scanning ?? false) && !(info?.video ?? false)) scan();
  }

  void _park() {
    _hopOnReport = false;
    if (!hunt && _parkUntil == 0) return; // parked by the switch: stays parked
    hunt = false;
    _parkUntil = _wall + fpvParkS;
    notifyListeners();
  }

  void _resume() {
    _hopOnReport = false;
    _idleSince = null;
    _parkUntil = 0;
    if (hunt) return;
    hunt = true;
    notifyListeners();
  }

  // ---- control: the text verbs the display takes (docs/FIRMWARE-NEEDS.md)
  Future<bool> _say(String l) async => await _b?.sendLine(l) ?? false;
  Future<bool> tune(int ch) {
    _park();
    return _say('fpv chan ${fpvChannelName(ch)}');
  }

  Future<bool> step(int n) {
    _park();
    return _say('fpv step $n');
  }

  Future<bool> scan() {
    _resume();
    return _say('fpv scan');
  }

  Future<bool> sweep() {
    _resume();
    return _say('fpv survey');
  }

  Future<bool> hop() {
    _resume();
    return _say('fpv hop');
  }

  Future<bool> stop() {
    _park();
    return _say('fpv stop');
  }
  Future<bool> mode(int m) => _say('fpv mode ${const ['auto', 'fine', 'raw'][m.clamp(0, 2)]}');
  Future<bool> smooth(bool on) => _say('fpv smooth ${on ? 1 : 0}');
  Future<bool> stream(bool on) => _say('fpv stream ${on ? 1 : 0}');

  /// Over Bluetooth: the picture's frame rate cap (0: the readout and signal views only). The
  /// Recon sends the newest frame the link can take, up to this.
  int bleFps = 20;
  bool get overBle => _b is LocalMesh && (_b as LocalMesh).label == 'ble';
  Future<bool> setBleFps(int fps) {
    bleFps = fps;
    notifyListeners();
    return _say('fpv ble $fps');
  }
}
