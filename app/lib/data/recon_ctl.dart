// The OUI-SPY Recon's mode controls with no AP: the console verbs its firmware answers
// (oui-spy-recon-blue/lib/recon_shell/src/mode_ctl.cpp, MESH.md "Mode control verbs")
// and what they reply. Foxhunter (fox), Detector (det), PCAP (pcap), BLE Sniff (sniff),
// the capture files on its card (capfiles, capget, capdel) and the web UI switch (webui).
//
// Lines read here:
//   FOX {target, rssi, ago, tracking, buzzer, led[, probe, pmac, pago]}   FOXNEAR {mac, rssi, ago, name}
//   FOXPROBE {ssid, mac, rssi, ch}   a probe hunt's: each probe for its network (fox_probe.dart)
//   OK fox target probe <ssid>   ERR fox target: ...   (`fox target probe|probehex`: a probe hunt)
//   FOXSWEEP {state, imu, fix, bearing, peak, floor, width, contrast, quality, cover, turned, n, rel, turn, rate, bins[]}
//   FOXGEO {pos, lat, lon, acc, north, how, north_age, true_bearing, est{lat, lon, err, n, dist, brg}|null, lines[]}
//   FOXPT {h, i, ago, src, rssi, max, n, lat, lon, acc, gsrc}   OK fox track <h> <count> <last i> <more> <nofix s>
//     (`fox track [since <i>]`: the hunt's walk, fox_track.dart; `OK fox track clear`; firmware
//     from before it answers its usage line)
//   DET {filters, devices, live, prev, prev_bytes, presets{}}   DETDEV {mac, rssi, ago, alias, filter}
//   CAP {m, state, total, pps, dropped, bytes, bytes154, cap, chan, sd, saved, cfg{}}
//   CAPFILE {name, size[, ring][, saved]}   OK capfiles n
//   CAPGET {name, size, off, len}  CAPD <off> <base64>  CAPEND {name, off, len, crc}  CAPERR {...}
//   CAPDEL {deleted, left}  once a second while `capdel *` deletes the card's files, then
//   CAPDEL {deleted, left: 0, failed, kept: [{name, why}], done: true}   OK capdel * n deleted ...
//     (firmware from before `capdel *` answers it `ERR usage: capdel <name>`)
//   OK webui on|off
//   LOGST {on, card, session, clock, kinds{}, ...}   the card log (`log`, sd_log.h)
//   LOGSESS {name, now}  LOGFILE {name, size, mtime}  OK logfiles n   (`logfiles [log/NNNN]`)
//   FLOCKOUI {i, oui, on, hits}   OK flock ouis n (k off)      (`flock ouis`, `flock oui on|off <p>`)
//   DETFLT {i, type, id, desc}    OK det filters n             (`det filters`, `det rmfilter <i>`)
//   GPSST {src, use, fix, lat, lon, acc, sats, onboard{present, fix, sats, age}, phone{fix, age}}
//     (`gps`: where its position comes from, rb_gps.h; TLM also says gps / gsrc)
//   OK mcp on|off, irreversible commands allowed|blocked, location shared|off
//     (`mcp`, `mcp on|off`, `mcp danger on|off`, `mcp loc on|off`: its MCP server, rb_mcp.h;
//     SETTINGS > MCP on its own screen prints the same line)
//   MCP {"on", "grants": {devices, drones, wardrive, sensors, loc, mesh, files, control, danger}}
//     (`mcp json`, `mcp grant <key> on|off`: firmware that keeps every grant; older firmware
//     answers them with `ERR usage: mcp ...`)
//   SDR {...}  SDRS {...}  SDRBAND {...}   ESP-SDR on the C5 (sdr.dart); "r":"s3" ones are dropped
//   C5USE {use, off}   the C5 runs the SDR or FPV, never both: the Recon gave it to [use] and
//     switched [off] off (the board's SDR session flips that switch to match, sdr.dart)
//   SIGGEN {...}   OK siggen ...   ERR siggen ...   the C5 as a test signal generator (siggen.dart)
//   MIC {...}   the microphone and its rotor mark (`mic`); MICW {...} its waterfall and waveform,
//     live while the phone asks (`mic live`, mic_live.dart)
//   TALKST {...}  TALK {...}  OK talk ...  ERR talk ...   TALK, the walkie-talkie (talk.dart): who
//     has the floor, on every change while the app's lease is on; passed on as they come
//   CHAT {...}  OK chat ...  ERR chat ...   CHAT, encrypted text over the mesh (talk_chat.dart)
//   SKEY {...}  OK skey ...  ERR skey: ...   the sound key: the fleet key given or taken by sound
//     and radio, on every change of step (sound_key.dart)
//   SDFMT {...}  OK sdfmt: ...  ERR sdfmt: ...   the microSD card in the Recon's slot, and the Recon
//     formatting it (recon_card.dart)
//   HDG {deg, rel, north, age, still}   the Recon's heading, about once a second while the phone is
//     linked: true degrees (null with no north yet), its IMU's own yaw, where its north came from
//     (walk | set | none), its age (s; -1 none) and whether it is held still. The maps draw you
//     facing that way while the line is fresh (map_layers.dart MeDot).
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter/foundation.dart' show ValueNotifier;

import 'fox_probe.dart';
import 'fox_track.dart';
import 'grove_radar.dart';
import 'mic_live.dart';
import 'recon_card.dart';
import 'remote_play.dart';
import 'sdr.dart';
import 'siggen.dart';
import 'cell_rx.dart';
import 'signatures.dart';
import 'sound_key.dart';
import 'steady.dart';

/// An HDG line this old (s) or older is not the way the Recon points now: the maps go back to the
/// GPS's course.
const hdgFreshS = 5.0;

/// The Detector's presets, as `det preset <id>` names them: the one preset list
/// (signatures.dart), less what this firmware has not (Verkada).
final detPresets = [
  for (final p in allPresets)
    if (unifiedPresetIds.contains(p.$1)) p,
];

class FoxNear {
  FoxNear(this.mac, this.rssi, this.agoMs, this.name);
  final String mac, name;
  final int rssi, agoMs;
}

/// The Foxhunter's spin sweep (`fox sweep`): the target's RSSI per 5 deg of heading while the
/// hunter turns in place with a directional antenna, and the bearing it gives. Headings are the
/// Recon IMU's, relative to the way it faced when the sweep started (there is no compass).
class FoxSweep {
  FoxSweep(this.j, this.ts);
  final Map<String, dynamic> j;
  final double ts;
  String get state => '${j['state'] ?? 'idle'}';
  bool get sweeping => state == 'sweeping';
  bool get done => state == 'done';
  bool get imu => j['imu'] == true;
  bool get fix => j['fix'] == true;
  double get bearing => _num(j['bearing']);
  int get peak => _int(j['peak']);
  int get floor => _int(j['floor']);
  int get width => _int(j['width']);
  int get contrast => _int(j['contrast']);
  String get quality => '${j['quality'] ?? ''}';
  int get cover => _int(j['cover']);
  int get turned => _int(j['turned']);
  int get n => _int(j['n']);
  double get rel => _num(j['rel']);
  double get turn => _num(j['turn']);
  double get rate => _num(j['rate']);
  int get binDeg => j['bin_deg'] is num ? (j['bin_deg'] as num).toInt() : 5;
  /// dBm per bin, null where nothing was heard.
  List<int?> get bins => _bins('bins');
  /// The same, smoothed as the Recon's bearing uses them (empty from a build that does not send it).
  List<int?> get smooth => _bins('smooth');
  List<int?> _bins(String k) => [for (final v in (j[k] as List? ?? const [])) (v is num && v != 0) ? v.toInt() : null];
  static double _num(Object? v) => v is num ? v.toDouble() : 0;
}

/// The sweep on the map (`fox sweep` also prints FOXGEO): where the sweep was taken (GPS from
/// the source the settings pick), whether the Recon knows true north (learnt from a short straight
/// walk, or set by hand), the true bearing, each sweep's line, and where the lines cross.
class FoxGeo {
  FoxGeo(this.j, this.ts);
  final Map<String, dynamic> j;
  final double ts;
  bool get pos => j['pos'] == true;
  double get lat => FoxSweep._num(j['lat']);
  double get lon => FoxSweep._num(j['lon']);
  bool get north => j['north'] == true;
  String get how => '${j['how'] ?? ''}';
  int get northAgeS => _int(j['north_age']);
  double? get trueBearing => j['true_bearing'] is num ? (j['true_bearing'] as num).toDouble() : null;
  Map<String, dynamic>? get est => j['est'] is Map ? (j['est'] as Map).cast<String, dynamic>() : null;
  double? get estLat => est == null ? null : FoxSweep._num(est!['lat']);
  double? get estLon => est == null ? null : FoxSweep._num(est!['lon']);
  double get estErr => est == null ? 0 : FoxSweep._num(est!['err']);
  double? get estDist => est?['dist'] is num ? (est!['dist'] as num).toDouble() : null;
  double? get estBrg => est?['brg'] is num ? (est!['brg'] as num).toDouble() : null;
  List<FoxLine> get lines => [
    for (final l in (j['lines'] as List? ?? const []))
      if (l is Map)
        FoxLine(
          FoxSweep._num(l['lat']),
          FoxSweep._num(l['lon']),
          l['brg'] is num ? (l['brg'] as num).toDouble() : null,
          _int(l['width']),
          '${l['q'] ?? ''}',
          _int(l['ago']),
        ),
  ];
}

/// One sweep's bearing line: where it was taken and its true bearing (null without north).
class FoxLine {
  FoxLine(this.lat, this.lon, this.brg, this.width, this.quality, this.agoS);
  final double lat, lon;
  final double? brg;
  final int width, agoS;
  final String quality;
}

class DetDev {
  DetDev(this.mac, this.rssi, this.agoMs, this.alias, this.filter);
  final String mac, alias, filter;
  final int rssi, agoMs;
}

class CapFile {
  CapFile(this.name, this.size, {this.ring = false});
  final String name;
  final int size;
  final bool ring;
  String get mode => ring ? name.substring(5) : name.split('-').first;
}

/// The capture status (`CAP`) of PCAP or BLE Sniff.
class CapState {
  Map<String, dynamic> j = {};
  double ts = 0;
  String get state => '${j['state'] ?? ''}';
  bool get live => state == 'recording' || state == 'paused';
  int get bytes => _int(j['bytes']) + _int(j['bytes154']);
  int get total => _int(j['total']);
  int get pps => _int(j['pps']);
  int get dropped => _int(j['dropped']);
  int get cap => _int(j['cap']);
  String get sd => '${j['sd'] ?? ''}';
  String get saved => '${j['saved'] ?? ''}';
  Map<String, dynamic> get cfg => (j['cfg'] as Map?)?.cast<String, dynamic>() ?? const {};
}

int _int(Object? v) => v is num ? v.toInt() : int.tryParse('$v') ?? 0;

/// What a `capdel *` did, as its last CAPDEL line says: [deleted] (the copies in the board's
/// memory count too), [failed] (files its card would not remove), [kept] (what stays, and why:
/// the running capture's file and its copy in memory). [error] when it did not run ('' it did):
/// the board's ERR, no answer, no connection; [unsupported]: firmware from before `capdel *`.
class CapDelResult {
  const CapDelResult({this.deleted = 0, this.failed = 0, this.kept = const [], this.error = '', this.unsupported = false});
  final int deleted, failed;
  final List<({String name, String why})> kept;
  final String error;
  final bool unsupported;
  bool get ok => error.isEmpty && !unsupported;
}

/// One file coming in over the console (several capget ranges).
class CapDownload {
  CapDownload(this.name);
  final String name;
  int size = 0, got = 0;
  String error = '';
  bool done = false;
  final _bytes = BytesBuilder(copy: false);
  double get progress => size == 0 ? 0 : got / size;
  Uint8List takeBytes() => _bytes.takeBytes();
}

/// One of Flock-You's maker prefixes on the Recon: on or switched off (kept in its NVS),
/// and how often it matched since boot.
class FlockOui {
  FlockOui(this.i, this.oui, this.on, this.hits);
  final int i;
  final String oui;
  final bool on;
  final int hits;
}

/// One of the Detector's filters on the Recon ([type] is the firmware's FilterType).
class DetFilter {
  DetFilter(this.i, this.type, this.id, this.desc);
  final int i, type;
  final String id, desc;
}

/// One chip on the Grove port and its latest reading (a SENSOR line with "s").
class SensorChip {
  SensorChip(this.chip, this.addr, [this.ch = -1]);
  final String chip;
  final int addr;

  /// -1: a unit on the port itself; 0-5: behind M5Stack's PaHub, on that channel.
  final int ch;
  Map<String, dynamic> vals = {};
  DateTime at = DateTime.fromMillisecondsSinceEpoch(0);

  /// Each number's last readings, oldest first ([histMax]; a trace), its lowest and highest
  /// since the unit came, and a yes / no value's last yes (presence, motion).
  final hist = <String, List<double>>{};
  final lo = <String, double>{}, hi = <String, double>{};
  final onAt = <String, DateTime>{};
  static const histMax = 60;

  /// A reading line's values in (its "s", "a" and "ch" left out).
  void take(Map<String, dynamic> j) {
    vals = {for (final e in j.entries) if (e.key != 's' && e.key != 'a' && e.key != 'ch') e.key: e.value};
    at = timeNow();
    for (final e in vals.entries) {
      final v = e.value;
      if (v is! num || !v.isFinite) continue;
      // a distance with nothing in range (-1) is no reading: a gap in its trace
      if (e.key == 'mm' && v < 0) {
        (hist[e.key] ??= []).add(double.nan);
      } else {
        final d = v.toDouble();
        (hist[e.key] ??= []).add(d);
        if (lo[e.key] == null || d < lo[e.key]!) lo[e.key] = d;
        if (hi[e.key] == null || d > hi[e.key]!) hi[e.key] = d;
        if ((e.key == 'pres' || e.key == 'mot') && d != 0) onAt[e.key] = at;
      }
      final h = hist[e.key]!;
      if (h.length > histMax) h.removeRange(0, h.length - histMax);
    }
  }
}

/// One thing M5Stack's UnitV2 camera found: what it is, its confidence (percent, -1 none given)
/// and where, in pixels of its 640 x 480 picture.
class GroveCamBox {
  const GroveCamBox(this.type, this.p, this.x, this.y, this.w, this.h);
  final String type;
  final int p, x, y, w, h;
}

/// M5Stack's UnitV2 camera on the Grove port (a serial unit, "UNITV2"): its function's findings
/// as the C5 sends them ({"s":"unitv2",...}, the firmware's unitv2_core.h), and its answers to a
/// switch.
class GroveCam {
  static const w = 640, h = 480;

  /// Its functions as the Recon offers them: the camera's name, and the button's.
  static const fns = <(String, String)>[
    ('Object Recognition', 'Objects'), ('Face Detector', 'Faces'), ('Motion Tracker', 'Motion'),
    ('Code Detector', 'QR codes'), ('Shape Detector', 'Shapes'), ('Color Tracker', 'Color'),
    ('Target Tracker', 'Target'), ('Camera Stream', 'Video only'), ('Face Recognition', 'Face ID'),
    ('Online Classifier', 'Classify'), ('Shape Matching', 'Shape match'), ('Lane Line Tracker', 'Lane line'),
    ('Audio FFT', 'Audio FFT'),
  ];

  static String label(String fn) {
    for (final f in fns) {
      if (f.$1 == fn) return f.$2;
    }
    return fn;
  }

  String fn = '';
  int n = -1;
  List<GroveCamBox> obj = const [];
  String txt = '';
  bool more = false;
  int sc = -1;
  double? lx, ly, lk;
  DateTime at = DateTime.fromMillisecondsSinceEpoch(0);

  /// Its last answer to a switch, and the function asked for from here until it runs.
  String reply = '';
  bool replyErr = false;
  DateTime replyAt = DateTime.fromMillisecondsSinceEpoch(0);
  String want = '';
  DateTime wantAt = DateTime.fromMillisecondsSinceEpoch(0);

  bool get heard => at.millisecondsSinceEpoch > 0;
  bool get fresh => timeNow().difference(at) < const Duration(seconds: 3);
  bool get pending => want.isNotEmpty && timeNow().difference(wantAt) < const Duration(seconds: 20);

  void ask(String f) {
    want = f;
    wantAt = timeNow();
  }

  void take(Map<String, dynamic> j) {
    final msg = j['msg'], err = j['err'];
    if (msg is String || err is String) {
      reply = '${msg ?? err}';
      replyErr = msg is! String;
      replyAt = timeNow();
      if (replyErr) want = '';
      // "function switched to Camera Stream.": it runs now, findings or not
      final m = RegExp(r'^function switched to (.+?)\.?$').firstMatch(reply);
      if (!replyErr && m != null) {
        fn = m.group(1)!;
        want = '';
        n = -1;
        obj = const [];
        txt = '';
        lx = ly = lk = null;
      }
      return;
    }
    final f = j['fn'];
    if (f is! String || f.isEmpty) return;
    fn = f;
    if (want == f) want = '';
    at = timeNow();
    n = (j['n'] as num?)?.toInt() ?? -1;
    sc = (j['sc'] as num?)?.toInt() ?? -1;
    txt = '${j['txt'] ?? ''}';
    more = j['more'] == 1 || j['more'] == true;
    lx = (j['lx'] as num?)?.toDouble();
    ly = (j['ly'] as num?)?.toDouble();
    lk = (j['lk'] as num?)?.toDouble();
    final o = j['o'];
    obj = [
      if (o is List)
        for (final b in o)
          if (b is List && b.length >= 6 && b[0] is String)
            GroveCamBox(b[0] as String, (b[1] as num?)?.toInt() ?? -1, (b[2] as num?)?.toInt() ?? 0, (b[3] as num?)?.toInt() ?? 0,
                (b[4] as num?)?.toInt() ?? 0, (b[5] as num?)?.toInt() ?? 0),
    ];
  }
}

/// The most a message to the Grove port's serial unit takes, in UTF-8 bytes (the firmware's
/// SENSORS_SEND_MAX).
const groveSendMax = 200;

/// A text line from the Grove port's serial unit (a Meshtastic node's TEXTMSG: its sender's short
/// name and the text), or one sent to it from the Recon (its screen's SEND, the console's
/// `grove send`, this app's Send).
class GroveMsg {
  GroveMsg(this.text, {this.from = '', this.mine = false, this.id = 0});
  final String text, from;
  final bool mine;

  /// Ours: the Recon's number for it, which the C5's answer names.
  final int id;
  final at = timeNow();

  /// Ours: null on its way, true gone to the unit, false not sent ([err] says why).
  bool? sent;
  String err = '';

  /// Ours, on its way with no answer for 20 s: lost (the C5 restarted or was updated), as the
  /// Recon's screen has it.
  bool get lost => mine && sent == null && timeNow().difference(at) > const Duration(seconds: 20);
}

/// The Recon's Grove port, as its C5 finds and reads it (SENSOR lines): which unit is
/// plugged in, on which wiring, and each chip's latest values; a serial unit's messages.
class SensorPort {
  String port = ''; // 'i2c', 'uart', 'laser', 'synth', 'none', or '' before the Recon said anything
  String unit = '';
  String list = '';
  int sda = -1, scl = -1;
  DateTime seen = DateTime.fromMillisecondsSinceEpoch(0);
  final chips = <String, SensorChip>{};

  /// When the unit on the port last changed (one with nothing the C5 reads: named only).
  DateTime unitAt = DateTime.fromMillisecondsSinceEpoch(0);

  /// A serial unit: the C5's pins for it (its RX takes the unit's TX) and the rate.
  int rx = -1, tx = -1, baud = 0;

  /// Its messages and ours to it, oldest first, the newest [maxMsgs].
  final msgs = <GroveMsg>[];
  static const maxMsgs = 100;

  /// Why the Recon refused the last `grove send` (its ERR), '' once one is taken.
  String sendErr = '';

  bool get serial => port == 'uart';

  /// M5Stack's Laser RX or TX, which the port's mode picks (they cannot be found by themselves): its
  /// signal on [rx] (the C5's pin).
  bool get laser => port == 'laser';

  /// The port's mode as the Recon last said it: 'laser-rx', 'laser-tx', 'synth', 'midi', else 'auto'.
  String get mode => laser ? (unit == 'LASER RX' ? 'laser-rx' : 'laser-tx') : (_mode.isEmpty ? 'auto' : _mode);
  String _mode = ''; // a MIDI unit picked by the port's mode: its line says which

  /// M5Stack's Unit Synth, or its Unit MIDI: a synthesizer the Recon plays (views/grove_midi.dart).
  bool get midi => port == 'synth' || midiIn;

  /// The Unit MIDI: what is played into its MIDI IN is read too.
  bool get midiIn => serial && unit == 'MIDI';

  /// A MIDI unit picked by the port's mode: false while it is not plugged in.
  bool midiHere = true;

  /// Goes up with each line of a MIDI unit's (what is played in comes up to ten times a second, sooner
  /// than the board's own word that something changed).
  final midiGen = ValueNotifier<int>(0);

  /// The notes held on the keyboard played into the Unit MIDI (and those struck since the line before).
  Set<int> get midiKeys {
    final k = chipWith('keys', -1)?.vals['keys'];
    return {if (k is List) for (final n in k) if (n is num && n >= 0 && n < 128) n.toInt()};
  }

  /// The Laser RX's beam breaks seen here, newest last (at most [laserKeep]).
  final laserBreaks = <DateTime>[];
  static const laserKeep = 20;

  /// The serial unit has sent a Meshtastic line ("Name: text").
  bool get mesh => serial && unit == 'MESHTASTIC';

  /// A quiet port has no device ID. This hint never enables mesh behavior.
  bool get c6lCandidate =>
      serial && unit == 'SERIAL' && rx == 9 && tx == 8 && baud == 38400 && msgs.every((m) => m.mine);

  /// The radar kit (grove_radar.dart) while it is the unit on the port: made when the port names
  /// it or its first reading comes, and fed each reading; gone with the unit.
  GroveRadar? radar;

  /// M5Stack's PaHub on the port: the unit on each of its six channels and its chips ('' none).
  static const hubChs = 6;
  final hubUnits = List<String>.filled(hubChs, ''), hubLists = List<String>.filled(hubChs, '');
  bool get hub => !serial && unit == 'PAHUB';

  /// M5Stack's UnitV2 camera (a serial unit): what its function finds.
  GroveCam cam = GroveCam();
  bool get camOn => serial && (unit == 'UNITV2' || unit == 'UNITV');

  /// A UnitV (K210, V-Function): its findings as a UnitV2's, but its function is its firmware.
  bool get camFixed => serial && unit == 'UNITV';

  /// The weight unit's answer to the last tare: when, whether it took it, and why not.
  DateTime tareAt = DateTime.fromMillisecondsSinceEpoch(0);
  bool tareOk = false;
  String tareWhy = '';

  /// The C5's last word that it could not do a command (a `grove set`): why, and when.
  String setErr = '';
  DateTime setErrAt = DateTime.fromMillisecondsSinceEpoch(0);

  /// A serial unit whose readings the C5 reads from its frames (M5Stack's PM2.5 and ASR units): a
  /// unit like any other, no messages.
  bool get serialReads => serial && (unit == 'PM2.5' || unit == 'ASR');

  /// The ASR unit's commands heard, newest last (at most [asrKeep]): its words, when.
  final asrHeard = <(String, DateTime)>[];
  static const asrKeep = 20;

  /// The chips of the unit on channel [ch] (-1: the port's own).
  Iterable<SensorChip> chipsOn(int ch) => chips.values.where((c) => c.ch == ch);

  /// [key]'s chip on channel [ch]: the newest that has it.
  SensorChip? chipWith(String key, int ch) {
    SensorChip? best;
    for (final c in chips.values) {
      if (c.ch == ch && c.vals.containsKey(key) && (best == null || c.at.isAfter(best.at))) best = c;
    }
    return best;
  }

  /// [key]'s number on channel [ch]; null none (or text).
  double? numOn(String key, [int ch = -1]) {
    final v = chipWith(key, ch)?.vals[key];
    return v is num && v.isFinite ? v.toDouble() : null;
  }

  /// A chip on channel [ch] warming up, with no reading until then (the TVOC unit's SGP30 its first
  /// 15 s after the C5 sets it up, and again whenever it sets it up again: its line has "warmup",
  /// the seconds until a reading, and no reading): those seconds, counted down since (1 at least);
  /// null when none is. Its lines stopped: no longer said 5 s after it would have ended.
  int? warmupOn([int ch = -1]) {
    final c = chipWith('warmup', ch);
    final w = c?.vals['warmup'];
    if (c == null || w is! num || !w.isFinite) return null;
    final gone = timeNow().difference(c.at).inMilliseconds;
    if (gone >= w * 1000 + 5000) return null;
    final left = w.toInt() - gone ~/ 1000;
    return left < 1 ? 1 : left;
  }

  bool get heard => timeNow().difference(seen) < const Duration(seconds: 30);

  /// A SENSOR line's JSON [j], at [t] (s, the board's clock; the wall clock without one).
  void line(Map<String, dynamic> j, [double t = 0]) {
    final now = t > 0 ? t : clockNow();
    if (j['port'] == 'hub') {
      // the unit on one of the PaHub's channels
      seen = timeNow();
      final ch = (j['ch'] as num?)?.toInt() ?? -1;
      if (ch < 0 || ch >= hubChs) return;
      final u = '${j['unit'] ?? ''}', l = '${j['list'] ?? ''}';
      if (u != hubUnits[ch] || l != hubLists[ch]) {
        hubUnits[ch] = u;
        hubLists[ch] = l;
        chips.removeWhere((k, c) => c.ch == ch);
      }
      return;
    }
    if (j.containsKey('port')) {
      seen = timeNow();
      port = '${j['port']}';
      final u = port == 'none' ? '' : '${j['unit'] ?? ''}';
      final l = port == 'none' ? '' : '${j['list'] ?? ''}';
      _mode = '${j['mode'] ?? ''}';
      midiHere = j['here'] != 0;
      if (u != unit || l != list) {
        // another unit: its own readings from here on
        chips.clear();
        asrHeard.clear();
        laserBreaks.clear();
        radar = null;
        cam = GroveCam();
        tareAt = DateTime.fromMillisecondsSinceEpoch(0);
        unitAt = timeNow();
      }
      // a PaHub's channels with a unit: the others' units are gone
      final on = {for (final c in (j['hub'] is List ? j['hub'] as List : const [])) if (c is num) c.toInt()};
      for (var c = 0; c < hubChs; c++) {
        if (on.contains(c) || (hubUnits[c].isEmpty && hubLists[c].isEmpty)) continue;
        hubUnits[c] = hubLists[c] = '';
        chips.removeWhere((k, x) => x.ch == c);
      }
      unit = u;
      list = l;
      if (isGroveRadar(u, l)) radar ??= GroveRadar('');
      sda = (j['sda'] as num?)?.toInt() ?? -1;
      scl = (j['scl'] as num?)?.toInt() ?? -1;
      rx = (j['rx'] as num?)?.toInt() ?? (j['pin'] as num?)?.toInt() ?? -1;
      tx = (j['tx'] as num?)?.toInt() ?? -1;
      baud = (j['baud'] as num?)?.toInt() ?? 0;
      return;
    }
    final s = '${j['s'] ?? ''}';
    if (s.isEmpty) return;
    if (s == 'uart') {
      _uart(j);
      return;
    }
    if (s == 'unitv2') {
      cam.take(j);
      return;
    }
    if (s == 'grove') {
      // a command the C5 did not know, or could not do (a `grove set` to a unit not there)
      setErr = '${j['err'] ?? ''}';
      setErrAt = timeNow();
      return;
    }
    if (s == 'scales' && (j.containsKey('tare') || j.containsKey('err'))) {
      tareAt = timeNow();
      tareOk = j['tare'] == 1;
      tareWhy = tareOk ? '' : '${j['err'] ?? ''}';
      return;
    }
    final ch = (j['ch'] as num?)?.toInt() ?? -1;
    final c = chips.putIfAbsent(ch >= 0 ? '$s@${j['a']}#$ch' : '$s@${j['a']}', () => SensorChip(s, (j['a'] as num?)?.toInt() ?? 0, ch));
    final heardBefore = c.vals['hn'], brkBefore = c.vals['brk'];
    c.take(j);
    if (s == 'midi' || s == 'synth') midiGen.value++;
    if (s == 'laserrx' && brkBefore is num && j['brk'] is num && (j['brk'] as num) > brkBefore) {
      laserBreaks.add(timeNow());
      if (laserBreaks.length > laserKeep) laserBreaks.removeRange(0, laserBreaks.length - laserKeep);
    }
    if (s == 'asr' && j['hn'] != heardBefore) {
      // a command heard (the C5 says each one again while it is the newest): its words, or its number
      final w = '${j['cmd'] ?? ''}';
      asrHeard.add((w.isNotEmpty ? w : 'Command ${j['cid'] ?? '?'}', timeNow()));
      if (asrHeard.length > asrKeep) asrHeard.removeRange(0, asrHeard.length - asrKeep);
    }
    if (s == groveRadarChip) {
      // its id once it says it (another kit's id: a radar of its own, from nothing)
      final id = '${j['id'] ?? ''}'.toUpperCase();
      var r = radar;
      if (r == null || (id.isNotEmpty && r.node != id)) r = radar = GroveRadar(id);
      r.take(c.vals, now);
    }
  }

  /// A serial unit's line: a message it sent, one sent to it from the Recon (mine), or the C5's
  /// answer for one of those (gone, or not, by its id).
  void _uart(Map<String, dynamic> j) {
    final id = (j['id'] as num?)?.toInt() ?? 0;
    final text = j['text'];
    if (text is String) {
      final mine = j['mine'] == 1 || j['mine'] == true;
      msgs.add(GroveMsg(text, from: mine ? '' : '${j['from'] ?? ''}', mine: mine, id: id));
      if (msgs.length > maxMsgs) msgs.removeRange(0, msgs.length - maxMsgs);
      return;
    }
    for (final m in msgs.reversed) {
      if (!m.mine || m.id != id || m.sent != null) continue;
      m.sent = j.containsKey('sent');
      if (m.sent == false) m.err = '${j['err'] ?? ''}';
      return;
    }
  }

  /// The Recon's word on a `grove send`: OK, or ERR and why.
  void sendReply(String l) {
    sendErr = l.startsWith('ERR') ? l.replaceFirst(RegExp(r'^ERR\s+(grove send:\s*|usage:\s*)?'), '') : '';
  }

  /// The Recon's word on a `grove cam`: its ERR (no serial unit, a function it does not know) ends
  /// the wait for the camera, with why.
  void camReply(String l) {
    if (!l.startsWith('ERR')) return;
    cam
      ..want = ''
      ..reply = l.replaceFirst(RegExp(r'^ERR\s+grove cam:\s*'), '')
      ..replyErr = true
      ..replyAt = timeNow();
  }

  /// The Recon's word on a `grove tare`: its ERR (no weight unit) is the tare's answer.
  void tareReply(String l) {
    if (!l.startsWith('ERR')) return;
    tareAt = timeNow();
    tareOk = false;
    tareWhy = l.replaceFirst(RegExp(r'^ERR\s+grove tare:\s*'), '');
  }

  /// The Recon's word on a `grove set`: its ERR (the C5 not reading the port) is the command's answer.
  void setReply(String l) {
    if (!l.startsWith('ERR')) return;
    setErr = l.replaceFirst(RegExp(r'^ERR\s+grove set:\s*'), '');
    setErrAt = timeNow();
  }

  void clear() {
    port = unit = list = _mode = '';
    midiHere = true;
    sda = scl = -1;
    rx = tx = -1;
    baud = 0;
    seen = DateTime.fromMillisecondsSinceEpoch(0);
    unitAt = DateTime.fromMillisecondsSinceEpoch(0);
    chips.clear();
    msgs.clear();
    sendErr = '';
    setErr = '';
    setErrAt = DateTime.fromMillisecondsSinceEpoch(0);
    asrHeard.clear();
    laserBreaks.clear();
    radar = null;
    hubUnits.fillRange(0, hubChs, '');
    hubLists.fillRange(0, hubChs, '');
    cam = GroveCam();
    tareAt = DateTime.fromMillisecondsSinceEpoch(0);
    tareWhy = '';
  }
}

class ReconCtl {
  // foxhunter
  String foxTarget = '';
  /// The live sweep's length on the Recon (FOX's "sweep"): 'continuous', 'once', or '' from a
  /// firmware without the setting.
  String foxSweepMode = '';
  int foxRssi = 0, foxAgoMs = 0;
  bool foxTracking = false, foxBuzzer = true, foxLed = true;
  double foxTs = 0;
  List<FoxNear> near = [];
  final _nearBuf = <FoxNear>[];
  FoxSweep? sweep;
  FoxGeo? geo;

  /// The hunt's walk: where the board heard its target each second (`fox track`), and the
  /// seconds the app placed itself (fox_track.dart).
  final foxTrack = FoxTrack();

  /// A probe hunt (fox_probe.dart): the network Foxhunter hunts the device asking for (FOX's
  /// "probe", exactly as the board printed it; '' none: a MAC target, or none), the MAC of its last
  /// probe for it (FOX's "pmac"; '' none) and how long before the line that came (FOX's "pago",
  /// ms; -1 never).
  String foxProbe = '', foxPmac = '';
  int foxPagoMs = -1;

  /// What a probe hunt heard (FOXPROBE lines, and FOX's pmac): the MACs asking for its network,
  /// the newest first, and its readings. Kept through a new link (the same hunt carries on).
  final probeHunt = FoxProbes();

  /// The last probe hunt the app asked the board for: its name as picked or typed (exact; ''
  /// none) and when; [_probeOut] while its answer is not in.
  String probeAsked = '';
  double probeAskedTs = 0;
  bool _probeOut = false;

  /// The board refused probe hunts ('' it has not): why, in its words (an OUI SPY: they need a
  /// Recon's C5), or that its firmware hunts a MAC only (from before probe hunts).
  String probeRefused = '';

  /// The board's last ERR to a probe hunt the app asked for ('' none since): the line less its
  /// "ERR fox target:".
  String probeErr = '';

  /// Goes up each time the board took a probe hunt (`OK fox target probe ...`).
  int probeTaken = 0;

  /// The network a probe hunt hunts, as the app shows it: the name it asked for when the board's
  /// is the same (its bytes it could not print aside), else the board's.
  String get foxProbeName => probeAsked.isNotEmpty && probeSame(probeAsked, foxProbe) ? probeAsked : foxProbe;

  /// A `fox target` going out at [t]: [probe] the network of a probe hunt ('' a MAC, or a clear).
  void targetAsked(String probe, double t) {
    _probeOut = probe.isNotEmpty;
    if (probe.isEmpty) return;
    probeAsked = probe;
    probeAskedTs = t;
    probeErr = '';
  }
  double nearTs = 0;
  // detector
  Map<String, dynamic> det = {};
  double detTs = 0;
  List<DetDev> devices = [];
  final _devBuf = <DetDev>[];
  double devTs = 0;
  // the Recon's filters: Flock-You's prefixes and the Detector's list
  List<FlockOui> flockOuis = [];
  final _ouiBuf = <FlockOui>[];
  double flockOuisTs = 0;
  List<DetFilter> detFilterList = [];
  final _fltBuf = <DetFilter>[];
  double detFiltersTs = 0;
  /// The Detector's list could not be read (not running, or older firmware).
  String detFiltersErr = '', flockOuisErr = '';
  // pcap, sniff
  final pcap = CapState(), sniff = CapState();
  // files
  List<CapFile> files = [];
  final _fileBuf = <CapFile>[];
  bool card = false;
  double filesTs = 0;
  // the card log (`log`, `logfiles`): what it keeps, its sessions (newest last) and the files
  // of the session a `logfiles` listed
  Map<String, dynamic> logSt = {};
  double logStTs = 0;
  List<String> logSessions = [];
  String logNow = ''; // the session being written
  List<CapFile> logFiles = [];
  double logFilesTs = 0;
  final _logSessBuf = <String>[], _logFileBuf = <CapFile>[];
  // web UI switch
  bool? webui;
  bool? wifiOn; // the Recon joins its network at all (`OK wifion 0|1`); null: not asked yet
  // the Recon's own Wi-Fi network (`wifi`): for its FAA lookups. Its password
  // is never printed, only whether one is set.
  String? wifiSsid; // null: not asked yet; '': none saved
  bool wifiPass = false;
  String wifiTiles = '', wifiErr = '';
  double wifiTs = 0;
  // the board's name in other people's Bluetooth scans (`blename`): hidden, shown (a pairing
  // window) or always, and the name itself
  String? bleAirState, bleAirName;
  // the PIN a phone types to pair with the board (`blepin`); null until it says
  BlePin? blePin;
  String blePinErr = '';
  int blePinHeard = 0; // its answers, an ERR too: whoever set one waits for the next
  // wardrive (`wd`): WDST {on, wifi, ble, zb, gps, fix, ...}
  bool? wdOn;
  Map<String, dynamic> wd = {};
  double wdTs = 0;
  // GPS (`gps`): the source setting on the Recon (auto | phone | onboard) and the fix it uses
  // (phone | onboard | none), from GPSST or the TLM's gsrc / gps
  String gpsSrc = '', gpsUse = '';
  Map<String, dynamic> gps = {};
  // its own receiver, fix or not, from the TLM's gon {st, used, heard, cn0} (rb_gps.h
  // gpsOnboardJson; -1 = not known); empty from firmware before it said
  Map<String, dynamic> gpsOnb = {};

  /// [gpsOnb] in words (Settings > Recon GPS, a node page): '' before the Recon said. "used" is
  /// the satellites in its fix, "heard" those it hears with a signal, cn0 the best (dBHz).
  String get gpsOnbWords {
    int n(String k) => gpsOnb[k] is num ? (gpsOnb[k] as num).toInt() : -1;
    final used = n('used'), heard = n('heard'), cn0 = n('cn0');
    String sats(int k) => k == 1 ? '1 satellite' : '$k satellites';
    final st = '${gpsOnb['st'] ?? ''}';
    return switch (st) {
      'fix3d' || 'fix2d' || 'fix' => [
        st == 'fix3d' ? '3D fix' : st == 'fix2d' ? '2D fix' : 'fix',
        if (used >= 0) sats(used),
      ].join(', '),
      'settling' => used > 0 ? 'fix found, settling (${sats(used)})' : 'fix found, settling',
      'searching' =>
        heard > 0
            ? ['looking', '${sats(heard)} heard', if (cn0 > 0) 'best $cn0 dBHz'].join(', ')
            : heard == 0
            ? 'looking, no satellites heard yet'
            : 'looking',
      'silent' => 'no data from its GPS module',
      'unheard' => 'not read while the C5 is on FPV or SDR, or starting',
      _ => '',
    };
  }

  // riders (`ride`, rb_gps.cpp): the nodes riding with this board, placed where it is on its map and
  // the mesh's, from RIDE {by, n, max, kept, riders}. [rideKnown] once it said: its firmware has it.
  bool rideKnown = false, rideKept = true;
  List<String> riders = [];
  int rideMax = 8;

  /// The Recon's heading (HDG, about once a second while the phone is linked): [hdgDeg] the way it
  /// points, degrees true (null with no north yet), [hdgRel] its IMU's own yaw, [hdgNorth] where its
  /// north came from ('walk': a short straight walk with GPS, 'set': by hand, 'none'; '' before any
  /// line), [hdgAge] its "age" as the line gives it (s; -1 none), [hdgStill] held still, [hdgTs]
  /// when the line came (0 none: what says whether it is fresh).
  double? hdgDeg, hdgRel;
  String hdgNorth = '';
  double hdgAge = -1;
  bool hdgStill = false;
  double hdgTs = 0;

  /// The way the Recon points as of [now] (degrees true): its last HDG's, while that line is under
  /// [hdgFreshS] old and has one; null otherwise.
  double? headingAt(double now) => hdgDeg != null && hdgTs > 0 && now - hdgTs < hdgFreshS ? hdgDeg : null;

  /// The Recon's microphone (`MIC {...}`, the `mic` command; mic.cpp): its state ('run' while it
  /// listens), level and peak (dBFS), and its rotor detector's mark (rotor: {hz, harm, rise, for}
  /// while a rotor holds, null otherwise), as of [micTs]. Drones > Rotor mic reads it.
  Map<String, dynamic> mic = {};
  double micTs = 0;

  /// Counts the MIC answers: a reader knows a new one by it, whatever the clock says.
  int micN = 0;

  /// The ROTOR MIC's waterfall and waveform, live (MICW lines, while the phone asks: mic_live.dart).
  final micLive = MicLive();

  final cell = CellRx();

  /// The Grove port's sensor unit (SENSOR lines).
  final sensors = SensorPort();
  /// MCP on the Recon, as it reports it (`OK mcp ...`, `MCP {...}`): whether it answers MCP
  /// at all, and what it grants. The Recon is the truth for what it keeps (its own SETTINGS >
  /// MCP changes them too); null until it has said.
  bool? mcpOn, mcpDanger, mcpLoc;
  /// Every grant, from `mcp json` (firmware that keeps them all); null before or without it.
  Map<String, bool>? mcpGrants;
  /// The Recon answers `mcp json` (true) or not (false: older firmware, which keeps only MCP,
  /// LOCATION and IRREVERSIBLE); null until it is known.
  bool? mcpJson;
  /// The Recon has never had its grants set (`"fresh":true` in its MCP line: firmware that has
  /// just started keeping them all): the app's own may be sent to it once.
  bool mcpFresh = false;
  /// Goes up with every MCP line the Recon prints: each answer is applied, even an unchanged one.
  int mcpGen = 0;
  /// When the app last asked (`mcp`), on the board's clock: a Recon that never answers has
  /// firmware from before MCP.
  double mcpAsked = 0;

  /// Whether the Recon keeps [key] ('on' or a grant), so a change goes to it.
  bool mcpKeeps(String key) => switch (key) {
    'on' => mcpOn != null,
    'loc' => mcpJson == true || mcpLoc != null,
    'danger' => mcpJson == true || mcpDanger != null,
    _ => mcpJson == true,
  };

  /// [key] as the Recon last reported it ('on' or a grant), or null when it keeps no such thing.
  bool? mcpReported(String key) => switch (key) {
    'on' => mcpOn,
    'loc' => mcpGrants?['loc'] ?? mcpLoc,
    'danger' => mcpGrants?['danger'] ?? mcpDanger,
    _ => mcpGrants?[key],
  };

  /// The SDR, ESP-SDR on the C5: its state, bands and spectra (SDR, SDRBAND, SDRS lines).
  final sdr = SdrState();

  /// SIGGEN, the C5 as a test signal generator: what the Recon says of it (SIGGEN lines, and its
  /// replies to the siggen verbs).
  final siggen = SiggenState();

  /// The sound key: the fleet key given or taken by sound and radio (SKEY lines, and the replies to
  /// `skey`).
  final skey = SoundKeyState();

  /// The microSD card in the Recon's own slot, and the Recon formatting it (SDFMT lines, and the
  /// replies to `sdfmt`).
  final sdCard = ReconCard();

  /// A C5USE line: the C5 went to [use] and [off] was switched off (the board passes it to its
  /// SDR session, which flips the switch that went off).
  void Function(String use, String off)? onC5Use;

  /// TALK's lines (TALKST, TALK) and the replies to the talk verbs, at [t]: talk.dart takes them.
  void Function(String line, double t)? onTalk;

  /// CHAT's lines and the replies to `chat`, at [t]: talk_chat.dart takes them.
  void Function(String line, double t)? onChat;
  double gpsTs = 0;
  /// A target to set once the Recon runs Foxhunter (picked in the app while it ran another mode).
  /// It is sent only if the mode comes up within [foxPendingSecs] of the pick ([foxPendingTs]), and
  /// dropped at the next link-up: never replayed later (after a reflash, hours on), where it would
  /// take over a target picked on the Recon's own screen. The app shows the Recon's [foxTarget].
  String foxPending = '';
  double foxPendingTs = 0;
  static const foxPendingSecs = 10.0;

  /// The same for a probe hunt: the network picked while the Recon ran another mode ('' none).
  String foxPendingProbe = '';
  // the last OK / ERR a verb printed (for a snackbar)
  String lastReply = '';
  double lastReplyTs = 0;

  // a capget range in flight
  CapDownload? dl;
  int _rangeOff = 0, _rangeLen = 0, _rangeCrc = 0, _rangeGot = 0;
  Completer<String>? _range;

  // a `capdel *` under way: the files it has deleted and has left (its CAPDEL lines), its end
  Completer<CapDelResult>? _delAll;
  void Function()? _delHeard;
  int delDone = 0, delLeft = 0;

  /// A `capdel *` is under way.
  bool get deleting => _delAll != null;

  void clear() {
    foxTarget = '';
    foxSweepMode = '';
    foxPending = '';                     // a new link: a pick made before it is not replayed
    foxPendingProbe = '';
    foxPendingTs = 0;
    foxProbe = foxPmac = '';
    foxPagoMs = -1;
    probeAsked = probeRefused = probeErr = '';
    probeAskedTs = 0;
    _probeOut = false;
    // (what a probe hunt heard stays: the same hunt carries on when the board is back)
    foxRssi = foxAgoMs = 0;
    foxTracking = false;
    foxTs = nearTs = detTs = devTs = filesTs = lastReplyTs = micTs = 0;
    mic = {};
    micLive.clear();
    near = [];
    sweep = null;
    geo = null;
    foxTrack.clear();
    devices = [];
    files = [];
    det = {};
    pcap.j = {};
    sniff.j = {};
    webui = null;
    wifiSsid = null;
    wifiPass = false;
    wifiTiles = wifiErr = '';
    wifiTs = 0;
    wdOn = null;
    wd = {};
    wdTs = 0;
    logSt = {};
    logStTs = logFilesTs = 0;
    logSessions = [];
    logNow = '';
    logFiles = [];
    _logSessBuf.clear();
    _logFileBuf.clear();
    gpsSrc = gpsUse = '';
    gps = {};
    gpsOnb = {};
    rideKnown = false;
    rideKept = true;
    riders = [];
    hdgDeg = hdgRel = null;
    hdgNorth = '';
    hdgAge = -1;
    hdgStill = false;
    hdgTs = 0;
    gpsTs = 0;
    cell.clear();
    sensors.clear();
    mcpOn = mcpDanger = mcpLoc = mcpJson = null;
    mcpGrants = null;
    mcpFresh = false;
    mcpAsked = 0;
    sdr.clear();
    siggen.clear();
    skey.clear();
    sdCard.clear();
    lastReply = '';
    blePin = null;
    blePinErr = '';
  }

  int get detFilters => _int(det['filters']);
  bool presetOn(String id) => ((det['presets'] as Map?)?[id]) == true;

  CapState cap(String m) => m == 'pcap' ? pcap : sniff;

  /// A console line; returns the Unified Blue mode it proves running ('' if none), or null
  /// when the line is not one of these.
  String? parse(String l, double t) {
    if (l.startsWith('CAPD ')) {
      _capd(l);
      return '';
    }
    final sp = l.indexOf(' ');
    if (sp < 0) return null;
    final tag = l.substring(0, sp);
    switch (tag) {
      case 'FOX':
        final j = _json(l, sp);
        foxTarget = '${j['target'] ?? ''}'.toUpperCase();
        // a probe hunt (firmware that has them): its network, its last probe's MAC and age
        final p = j['probe'], pm = '${j['pmac'] ?? ''}'.toUpperCase(), pa = j['pago'];
        foxProbe = foxTarget.isEmpty && p is String ? p : '';
        foxPmac = foxProbe.isNotEmpty && pm.length == 17 ? pm : '';
        foxPagoMs = foxProbe.isNotEmpty && pa is num ? pa.toInt() : -1;
        probeHunt.fox(foxProbe, foxPmac, foxPagoMs, t);
        foxRssi = _int(j['rssi']);
        foxAgoMs = _int(j['ago']);
        foxTracking = j['tracking'] == true;
        foxBuzzer = j['buzzer'] != false;
        foxLed = j['led'] != false;
        if (j['sweep'] != null) foxSweepMode = '${j['sweep']}';
        foxTs = t;
        return 'foxhunter';
      case 'FOXSWEEP':
        sweep = FoxSweep(_json(l, sp), t);
        if (sweep!.j['mode'] != null) foxSweepMode = '${sweep!.j['mode']}';
        return 'foxhunter';
      case 'FOXGEO':
        geo = FoxGeo(_json(l, sp), t);
        return 'foxhunter';
      case 'FOXPT':
        // a page of the walk comes in point by point: kept till its OK line ([_reply])
        foxTrack.point(_json(l, sp), t);
        return '';
      case 'FOXNEAR':
        final j = _json(l, sp);
        _nearBuf.add(FoxNear('${j['mac']}'.toUpperCase(), _int(j['rssi']), _int(j['ago']), '${j['name'] ?? ''}'));
        return 'foxhunter';
      case 'FOXPROBE':
        // a probe hunt's: a probe for its network, heard (the meter's reading, a MAC asking)
        final j = _json(l, sp);
        final r = j['rssi'];
        probeHunt.heard(j['ssid'] is String ? j['ssid'] as String : '', '${j['mac'] ?? ''}'.toUpperCase(), r is num && r != 0 ? r.toInt() : null, _int(j['ch']), t);
        return 'foxhunter';
      case 'DET':
        det = _json(l, sp);
        detTs = t;
        return 'detector';
      case 'DETDEV':
        final j = _json(l, sp);
        _devBuf.add(DetDev('${j['mac']}'.toUpperCase(), _int(j['rssi']), _int(j['ago']), '${j['alias'] ?? ''}', '${j['filter'] ?? ''}'));
        return 'detector';
      case 'FLOCKOUI':
        final j = _json(l, sp);
        _ouiBuf.add(FlockOui(_int(j['i']), '${j['oui'] ?? ''}'.toUpperCase(), j['on'] != false, _int(j['hits'])));
        return '';
      case 'DETFLT':
        final j = _json(l, sp);
        _fltBuf.add(DetFilter(_int(j['i']), _int(j['type']), '${j['id'] ?? ''}', '${j['desc'] ?? ''}'));
        return '';
      case 'CAP':
        final j = _json(l, sp);
        final m = '${j['m']}';
        final c = cap(m);
        c.j = j;
        c.ts = t;
        return m == 'pcap' ? 'pcap' : 'blesniff';
      case 'WDST':
        wd = _json(l, sp);
        wdOn = wd['on'] == true;
        wdTs = t;
        return '';
      case 'SENSOR':
        sensors.line(_json(l, sp), t);
        return '';
      case 'MCP':
        final j = _json(l, sp);
        final g = j['grants'];
        mcpJson = true;
        mcpFresh = j['fresh'] == true;
        if (j['on'] is bool) mcpOn = j['on'] as bool;
        if (g is Map) {
          mcpGrants = {for (final e in g.entries) '${e.key}': e.value == true};
          mcpLoc = mcpGrants!['loc'] ?? mcpLoc;
          mcpDanger = mcpGrants!['danger'] ?? mcpDanger;
        }
        mcpGen++;
        return '';
      case 'SDR':
      case 'SDRS':
      case 'SDRA':
      case 'SDRBAND':
        final j = _json(l, sp);
        // the SDR is the C5's radio: the S3's stays on Bluetooth, and nothing sends its lines now
        if ('${j['r'] ?? 'c5'}'.toLowerCase() != 's3') sdr.line(tag, j, t);
        return '';
      case 'CELL':
        cell.line(_json(l, sp));
        return '';
      case 'SIGGEN':
        siggen.line(_json(l, sp), t);
        return '';
      case 'GAMES': // GAMES in the app: the Recon's games, and the one it plays (remote_play.dart)
        RemotePlay.I.gamesLine(_json(l, sp));
        return '';
      case 'SKEY':
        skey.line(_json(l, sp), t);
        return '';
      case 'SDFMT':
        sdCard.line(_json(l, sp), t);
        return '';
      case 'C5USE':
        final j = _json(l, sp);
        onC5Use?.call('${j['use'] ?? ''}'.toLowerCase(), '${j['off'] ?? ''}'.toLowerCase());
        return '';
      case 'MIC':
        mic = _json(l, sp);
        micTs = t;
        micN++;
        return '';
      case 'MICW':
        micLive.line(_json(l, sp), t);
        return '';
      case 'TALKST':
      case 'TALK':
        onTalk?.call(l, t);
        return '';
      case 'CHAT':
      case 'CHATPIC':
      case 'CHATPICD':
      case 'CHATPICST':
      case 'CHATINFO':
      case 'CHATACK':
      case 'CHATKEY':
      case 'CHATGKEY':
      case 'CHATNOTE':
        onChat?.call(l, t);
        return '';
      case 'GPSST':
        gps = _json(l, sp);
        gpsSrc = '${gps['src'] ?? ''}';
        gpsUse = '${gps['use'] ?? ''}';
        gpsTs = t;
        return '';
      case 'RIDE':
        final j = _json(l, sp);
        riders = [for (final r in (j['riders'] is List ? j['riders'] as List : const [])) '$r'.toUpperCase()];
        rideMax = _int(j['max']) > 0 ? _int(j['max']) : 8;
        rideKept = j['kept'] != false;
        rideKnown = true;
        return '';
      case 'HDG':
        final j = _json(l, sp);
        double? n(Object? v) => v is num && v.isFinite ? v.toDouble() : null;
        final d = n(j['deg']);
        hdgDeg = d == null ? null : d % 360;
        hdgRel = n(j['rel']);
        hdgNorth = '${j['north'] ?? ''}'.toLowerCase();
        hdgAge = n(j['age']) ?? -1;
        hdgStill = j['still'] == true;
        hdgTs = t;
        return '';
      case 'CAPFILE':
        final j = _json(l, sp);
        final f = CapFile('${j['name']}', _int(j['size']), ring: j['ring'] == true);
        if (j['saved'] == true) {
          files = [...files.where((x) => x.name != f.name), f];
        } else {
          _fileBuf.add(f);
        }
        return '';
      case 'LOGST':
        logSt = _json(l, sp);
        logStTs = t;
        return '';
      case 'LOGSESS':
        final j = _json(l, sp);
        _logSessBuf.add('${j['name'] ?? ''}');
        if (j['now'] == 1 || j['now'] == true) logNow = '${j['name'] ?? ''}';
        return '';
      case 'LOGFILE':
        final j = _json(l, sp);
        _logFileBuf.add(CapFile('${j['name']}', _int(j['size'])));
        return '';
      case 'CAPGET':
        final j = _json(l, sp);
        final d = dl;
        if (d != null && '${j['name']}' == d.name) {
          d.size = _int(j['size']);
          _rangeOff = _int(j['off']);
          _rangeLen = _int(j['len']);
          _rangeCrc = 0;
          _rangeGot = 0;
        }
        return '';
      case 'CAPEND':
        final j = _json(l, sp);
        final d = dl;
        if (d != null && '${j['name']}' == d.name) {
          final ok = _rangeGot == _rangeLen && (_int(j['crc']) & 0xFFFFFFFF) == _rangeCrc;
          _range?.complete(ok ? '' : 'range ${j['off']} failed its check (got $_rangeGot of $_rangeLen bytes)');
          _range = null;
        }
        return '';
      case 'CAPERR':
        final j = _json(l, sp);
        if (dl != null && '${j['name']}' == dl!.name) {
          _range?.complete('${j['error'] ?? 'error'}');
          _range = null;
        }
        return '';
      case 'CAPDEL':
        final j = _json(l, sp);
        delDone = _int(j['deleted']);
        delLeft = _int(j['left']);
        if (j['done'] == true) {
          final kept = [
            for (final k in (j['kept'] is List ? j['kept'] as List : const []))
              if (k is Map) (name: '${k['name'] ?? ''}', why: '${k['why'] ?? ''}'),
          ];
          _delEnd(CapDelResult(deleted: delDone, failed: _int(j['failed']), kept: kept));
        } else {
          _delHeard?.call();
        }
        return '';
      case 'OK':
      case 'ERR':
        return _reply(l, t);
    }
    return null;
  }

  String? _reply(String l, double t) {
    final w = l.split(' ');
    if (w.length < 2) return null;
    final verb = w[1];
    // a message to the Grove port's serial unit, taken or refused (sensors_view.dart)
    if (verb == 'grove' && w.length > 2 && w[2].startsWith('send')) sensors.sendReply(l);
    // the UnitV2 asked for a function, the weight unit zeroed: the Recon's ERR is their answer
    if (verb == 'grove' && w.length > 2 && w[2].startsWith('cam')) sensors.camReply(l);
    if (verb == 'grove' && w.length > 2 && w[2].startsWith('tare')) sensors.tareReply(l);
    if (verb == 'grove' && w.length > 2 && w[2].startsWith('set')) sensors.setReply(l);
    // the walk (fox_track.dart): its page's end, or the board's own word on it; asked every few
    // seconds, so never the mode verbs' reply under the controls
    if (verb == 'fox' && w.length > 2 && w[2] == 'track') {
      foxTrack.reply(l, t);
      return '';
    }
    // a target's answer: a probe hunt taken, or refused (fox_probe.dart)
    if (verb == 'fox' && w.length > 2 && w[2].startsWith('target')) _targetReply(l, w, t);
    // firmware from before `fox track` answers it with the fox verb's usage, which has no track
    // (a target's own usage, a MAC's or a probe hunt's, is never the walk's answer)
    if (l.startsWith('ERR usage: fox') && !l.startsWith('ERR usage: fox target') && !l.contains('track') && foxTrack.out) foxTrack.refused(l, t);
    // Foxhunter not running: no hunt, so no walk. Said to the walk's own ask (firmware from before
    // it: the one that has it answers in any mode), it is that ask's answer, not a mode verb's
    if (l.startsWith('ERR fox is not the running mode')) {
      final ours = foxTrack.out;
      if (ours) foxTrack.refused(l, t);
      foxTrack.none();
      if (ours) return '';
    }
    if (tagOkList.contains('${w[0]} $verb') && w.length >= 3) {
      // the end of a list: what was buffered becomes the list
      if (verb == 'fox' && w[2] == 'near') {
        near = List.of(_nearBuf);
        _nearBuf.clear();
        nearTs = t;
      } else if (verb == 'det' && w[2] == 'devices') {
        devices = List.of(_devBuf);
        _devBuf.clear();
        devTs = t;
      }
    }
    if (l.startsWith('OK flock ouis')) {
      flockOuis = List.of(_ouiBuf);
      _ouiBuf.clear();
      flockOuisErr = '';
      flockOuisTs = t;
    } else if (l.startsWith('ERR flock ouis') || (l.startsWith('ERR') && l.contains('flock') && _ouiBuf.isEmpty && flockOuis.isEmpty)) {
      _ouiBuf.clear();
      flockOuisErr = l;
      flockOuisTs = t;
    }
    if (l.startsWith('OK det filters')) {
      detFilterList = List.of(_fltBuf);
      _fltBuf.clear();
      detFiltersErr = '';
      detFiltersTs = t;
    } else if (l.startsWith('ERR det filters') || (l.startsWith('ERR det') && l.contains('not running'))) {
      _fltBuf.clear();
      detFilterList = [];
      detFiltersErr = l;
      detFiltersTs = t;
    }
    if (l.startsWith('OK logfiles') || l.startsWith('ERR logfiles')) {
      if (_logSessBuf.isNotEmpty) logSessions = List.of(_logSessBuf);
      logFiles = List.of(_logFileBuf);
      _logSessBuf.clear();
      _logFileBuf.clear();
      logFilesTs = t;
    }
    if ((l.startsWith('ERR capget') || l.startsWith('ERR logget')) && _range != null) {
      _range?.complete(l.substring(4));
      _range = null;
    }
    // `capdel *` refused: firmware from before it (its usage line), or the board's own reason
    if (_delAll != null && l.startsWith('ERR usage: capdel')) _delEnd(const CapDelResult(unsupported: true));
    if (_delAll != null && l.startsWith('ERR capdel *')) _delEnd(CapDelResult(error: l.substring(l.indexOf('*') + 1).replaceFirst(RegExp(r'^:\s*'), '')));
    if (l.startsWith('OK capfiles') || l.startsWith('ERR capfiles')) {
      files = List.of(_fileBuf);
      _fileBuf.clear();
      card = l.contains('(card)');
      filesTs = t;
    }
    if (l.startsWith('OK webui ')) webui = w.length > 2 && w[2] == 'on';
    if (l.startsWith('OK wifion ')) wifiOn = l.substring(10).trim() == '1';
    if (verb.replaceAll(':', '') == 'wifi' || l.startsWith('ERR ssid ')) _wifi(l, t);
    if (l.startsWith('OK wd ') && w.length > 2) wdOn = w[2] == 'on';
    if (l.startsWith('OK blename ')) {
      final m = _bleNameRe.firstMatch(l);
      if (m != null) {
        bleAirState = m[1];
        bleAirName = m[2];
      }
    }
    if (verb == 'blepin' || verb == 'blepin:') {
      final p = BlePin.parse(l);
      if (p != null) blePin = p;
      blePinHeard++;
      blePinErr = p == null && l.startsWith('ERR') ? l.substring(l.indexOf('blepin') + 6).replaceFirst(RegExp(r'^:\s*'), '') : '';
    }
    if (verb == 'mcp') {
      final m = _mcpRe.firstMatch(l);
      if (m != null) {
        mcpOn = m[1] == 'on';
        mcpDanger = m[2] == 'allowed';
        if (m[3] != null) mcpLoc = m[3] == 'shared';
        // (the grants it keeps, as `mcp json` gave them, follow the same switches)
        if (mcpGrants != null) {
          mcpGrants!['danger'] = mcpDanger!;
          if (m[3] != null) mcpGrants!['loc'] = mcpLoc!;
        }
        mcpGen++;
        return ''; // (seen at once, and not a mode verb's reply)
      }
    }
    // `mcp json` or `mcp grant` on firmware from before them: it keeps only the human line's switches
    if (l.startsWith('ERR usage: mcp')) {
      mcpJson ??= false;
      return '';
    }
    if (verb == 'siggen' || l.startsWith('ERR usage: siggen')) siggen.answer(l, t);
    if (verb.replaceAll(':', '') == 'skey' || l.startsWith('ERR usage: skey')) {
      skey.answer(l, t);
      return ''; // (seen at once by the sound key's sheet, and not a mode verb's reply)
    }
    if (verb.replaceAll(':', '') == 'sdfmt') {
      sdCard.answer(l, t);
      return ''; // (seen at once by its row, and not a mode verb's reply)
    }
    if (verb == 'talk' || verb == 'talk:' || l.startsWith('ERR usage: talk')) onTalk?.call(l, t);
    if (verb == 'chat' || verb == 'chat:' || l.startsWith('ERR usage: chat')) onChat?.call(l, t);
    if (l.startsWith('OK sdr bands')) sdr.bandsDone(w.length > 3 ? int.tryParse(w[3]) : null);
    // a retune says where it went (outside what the receiver hears: the nearest edge)
    if (verb == 'sdr' && w.length > 3 && l.startsWith('OK') && const {'freq', 'step', 'goto'}.contains(w[2])) sdr.tuned(int.tryParse(w[3]) ?? 0);
    // the FPV scan's hop, set (OPTIONS' HOP SPEED lights it before the next state line)
    if (verb == 'sdr' && w.length > 3 && l.startsWith('OK') && w[2] == 'hop') sdr.hopped(int.tryParse(w[3]) ?? 0);
    if (!const {'fox', 'det', 'flock', 'pcap', 'sniff', 'capfiles', 'capget', 'capdel', 'capstop', 'webui', 'wd', 'wifi', 'ssid', 'sdr'}.contains(verb.replaceAll(':', ''))) {
      return null;
    }
    lastReply = l;
    lastReplyTs = t;
    return '';
  }

  /// The board's answer to a `fox target` ([w] its words): `OK fox target probe <ssid>` takes a
  /// probe hunt; an OUI SPY's `ERR fox target: probe hunts need a Recon ...`, or older firmware's
  /// `ERR fox target: not a MAC ...` to a probe hunt asked of it, refuses them.
  void _targetReply(String l, List<String> w, double t) {
    final ours = _probeOut && t - probeAskedTs <= 20;
    _probeOut = false;
    if (w[0] == 'ERR') {
      final why = l.substring(3).trim().replaceFirst(RegExp(r'^fox target:?\s*'), '');
      if (l.contains('probe hunts need')) {
        probeRefused = why;
      } else if (ours && l.contains('not a MAC')) {
        probeRefused = 'its firmware hunts a MAC only (an update hunts by network)';
      }
      if (ours || l.contains('probe hunts need')) probeErr = why;
      return;
    }
    if (w[0] == 'OK' && w.length > 3 && w[3] == 'probe') {
      probeRefused = probeErr = '';
      probeTaken++;
    }
  }

  static const tagOkList = {'OK fox', 'OK det'};
  static final _bleNameRe = RegExp(r'^OK blename (hidden|shown|always)(?: \d+s)? "([^"]*)"');
  static final _mcpRe = RegExp(r'^OK mcp (on|off), irreversible commands (allowed|blocked)(?:, location (shared|off))?');

  /// `OK wifi "<ssid>" (password set|none), tile server <host>`; a forgotten one has no
  /// quoted name; `ERR wifi ...` keeps what was known and shows the error.
  void _wifi(String l, double t) {
    wifiTs = t;
    if (l.startsWith('ERR')) {
      wifiErr = l.substring(3).trim();
      return;
    }
    if (!l.startsWith('OK')) return;
    wifiErr = '';
    final q = RegExp(r'"(.*)"').firstMatch(l);
    wifiSsid = q?.group(1) ?? '';
    // `saved (password not shown)` right after a save: the status asked next says which
    if (!l.contains(' saved')) wifiPass = wifiSsid!.isNotEmpty && l.contains('password set');
    final ts = RegExp(r'tile server\s+(\S+)').firstMatch(l);
    wifiTiles = ts?.group(1) ?? '';
  }

  void _capd(String l) {
    final d = dl;
    if (d == null) return;
    final p = l.split(' ');
    if (p.length < 3) return;
    final off = int.tryParse(p[1]);
    if (off == null || off != _rangeOff + _rangeGot) return; // a gap: the range check fails, it is asked again
    final Uint8List b;
    try {
      b = base64.decode(p[2]);
    } catch (_) {
      return;
    }
    _rangeCrc = crc32(b, _rangeCrc);
    _rangeGot += b.length;
    d._bytes.add(b);
    d.got += b.length;
  }

  Map<String, dynamic> _json(String l, int sp) => (jsonDecode(l.substring(sp + 1)) as Map).cast<String, dynamic>();

  void _delEnd(CapDelResult r) {
    final c = _delAll;
    if (c != null && !c.isCompleted) c.complete(r);
  }

  /// Every capture off the board in one command (`capdel *`, mode_ctl.cpp): its card's files,
  /// the copies in its memory, the modes' stopped sessions; what is being written stays. Waits for
  /// its last CAPDEL line: each progress line (once a second while card files are left) holds the
  /// wait open, and [quiet] with none is no answer.
  Future<CapDelResult> deleteAll(Future<bool> Function(String) send, {Duration quiet = const Duration(seconds: 15)}) async {
    if (_delAll != null) return const CapDelResult(error: 'a delete is running');
    final c = _delAll = Completer<CapDelResult>();
    delDone = delLeft = 0;
    Timer? t;
    void arm() {
      t?.cancel();
      t = Timer(quiet, () => _delEnd(const CapDelResult(error: 'no answer')));
    }
    _delHeard = arm;
    try {
      if (!await send(ReconCmd.capDelAll)) return const CapDelResult(error: 'not connected');
      arm();
      return await c.future;
    } finally {
      t?.cancel();
      _delHeard = null;
      _delAll = null;
    }
  }

  /// Ends the download under way: its range fails now and is not asked again.
  void stopDownload() {
    _range?.complete('stopped');
    _range = null;
  }

  /// A capget answer that asking again cannot change: the console's own refusal (`ERR capget` or
  /// `ERR logget`: no such file, no card, a bad name, no stopped session) or the file deleted while
  /// it was read. Each try at a file that is not there showed on the board's console as one more
  /// ERR line, three for every boot session with nothing caught.
  static bool capFinal(String err) =>
      err.startsWith('capget') || err.startsWith('logget') || err == 'deleted' || err.contains('no such file');

  /// Fetches [name] (a card file, or `ring:pcap`, `ring:pcap154`, `ring:sniff`) in ranges
  /// of [chunk] bytes, each checked by its CRC and asked again, up to three tries, when it fails
  /// its check, times out or the board stops it midway; an answer asking again cannot change
  /// ([capFinal]) ends it at once. From byte [from], at most [max] bytes when given
  /// ([CapDownload.size] says how big the file is).
  Future<Uint8List> download(String name, Future<bool> Function(String) send, {int chunk = 32768, int from = 0, int? max, void Function(CapDownload)? progress}) async {
    if (dl != null) throw StateError('a download is running');
    final d = CapDownload(name);
    dl = d;
    try {
      var off = from;
      while (true) {
        String err = '';
        final want = max == null ? chunk : math.min(chunk, max - (off - from));
        for (var attempt = 0; attempt < 3; attempt++) {
          final mark = d.got;
          final before = d._bytes.length;
          _range = Completer<String>();
          if (!await send('capget $name $off $want')) throw StateError('the console is not connected');
          err = await _range!.future.timeout(const Duration(seconds: 60), onTimeout: () => 'timed out');
          if (err.isEmpty || err == 'stopped' || capFinal(err)) break;
          // drop what this attempt added and ask again
          final all = d._bytes.takeBytes();
          d._bytes.add(Uint8List.sublistView(all, 0, before));
          d.got = mark;
        }
        if (err.isNotEmpty) throw StateError(err);
        off += _rangeLen;
        progress?.call(d);
        if (_rangeLen == 0 || off >= d.size || (max != null && off - from >= max)) break;
      }
      d.done = true;
      return d.takeBytes();
    } catch (e) {
      d.error = '$e';
      rethrow;
    } finally {
      _range = null;
      dl = null;
    }
  }
}

final _crcTable = List<int>.generate(256, (n) {
  var c = n;
  for (var k = 0; k < 8; k++) {
    c = (c & 1) != 0 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
  }
  return c;
});

/// CRC-32 (zlib's), continued from [crc].
int crc32(List<int> data, [int crc = 0]) {
  var c = crc ^ 0xFFFFFFFF;
  for (final b in data) {
    c = _crcTable[(c ^ b) & 0xFF] ^ (c >> 8);
  }
  return (c ^ 0xFFFFFFFF) & 0xFFFFFFFF;
}

/// The PIN a phone types to pair with a board over Bluetooth, as `blepin` says it
/// (firmware: ble_pin_core.h). [pin]: the owner's own ([own]), or an OUI SPY's 123456; '' is a
/// Recon with none of its owner's, which makes a new one for every pairing and shows it on its
/// screen. [held]: three wrong ones were typed, so the owner's own is not asked for until it is
/// set again, a phone pairs (a Recon shows a new one on its screen meanwhile) or the board restarts.
class BlePin {
  const BlePin(this.pin, {this.own = false, this.held = false});
  final String pin;
  final bool own, held;

  static const board = '123456'; // an OUI SPY's, until its owner sets one
  static final _re = RegExp(r'^OK blepin (?:(\d{6})(?: (own|default)( held)?)?|screen)\s*$');

  /// `OK blepin 246810 own [held]`, `OK blepin 123456 default`, `OK blepin screen`; the OUI SPY's
  /// firmware from before says the number alone.
  static BlePin? parse(String l) {
    final m = _re.firstMatch(l);
    if (m == null) return null;
    final p = m[1] ?? '';
    return BlePin(p, own: m[2] == null ? p.isNotEmpty && p != board : m[2] == 'own', held: m[3] != null);
  }

  /// Why [s] cannot be a PIN, '' when it can: six digits, not starting with 0 (the board's rule).
  static String why(String s) => !RegExp(r'^\d{6}$').hasMatch(s)
      ? 'A PIN is 6 digits'
      : s.startsWith('0')
      ? 'A PIN cannot start with 0'
      : '';
}

/// The verbs, as the firmware spells them.
class ReconCmd {
  static const fox = 'fox';
  static String foxTarget(String mac) => 'fox target ${mac.trim().isEmpty ? '-' : mac.trim()}';

  /// A probe hunt of the device asking for the network [ssid] (fox_probe.dart):
  /// `fox target probe <ssid>`, exact, spaces kept; a name a console line cannot carry (a byte
  /// outside printable ASCII, a space at either end) as `fox target probehex <its UTF-8 bytes in
  /// hex>`. Null when it cannot be hunted: empty, or over [foxProbeMaxBytes] bytes.
  static String? foxTargetProbe(String ssid) {
    if (!probeNameOk(ssid)) return null;
    return probePlain(ssid) ? 'fox target probe $ssid' : 'fox target probehex ${probeHex(ssid)}';
  }
  static String foxNear([int secs = 30]) => 'fox near ${secs.clamp(1, 600)}';
  static String foxBuzzer(bool on) => 'fox buzzer ${on ? 1 : 0}';
  static String foxLed(bool on) => 'fox led ${on ? 1 : 0}';
  static String foxSweepMode(bool once) => 'fox sweep mode ${once ? 'once' : 'continuous'}';
  /// The Recon's own name for a device (its dashboard alias table); '-' clears it.
  static String alias(String mac, String name) => 'alias ${mac.toUpperCase()} ${name.trim().isEmpty ? '-' : name.trim()}';
  /// The Recon looks drone serials up in the FAA registry itself (over its own Wi-Fi).
  static String faaAuto(bool on) => 'faa auto ${on ? 1 : 0}';
  /// Its FAA state: `FAA {"auto":0|1,"found","missing","wait","fail"}`.
  static const faa = 'faa';
  /// Its screen theme: `OK theme <n> <NAME> accent #RRGGBB title #RRGGBB (1 RECON 2 NEON ...)`.
  static const theme = 'theme';
  /// Puts theme [n] (1 to 12, the Recon's numbers) on its screen; answered as [theme] is.
  static String themeSet(int n) => 'theme $n';

  /// The Recon's screen: `screen` asks; brightness 0 (100 %) .. 4 (12 %); BATTERY SAVE on or off.
  static const screen = 'screen';
  static String screenBright(int level) => 'screen bright $level';
  static String screenSave(bool on) => 'screen save ${on ? 'on' : 'off'}';
  /// The unit its screen shows temperatures in: `OK tempunit F|C`.
  static const tempUnit = 'tempunit';
  /// Fahrenheit ([f]) or Celsius on its screen; answered as [tempUnit] is.
  static String tempUnitSet(bool f) => 'tempunit ${f ? 'f' : 'c'}';
  /// Its CAR MODE (car_mode.dart): `OK carmode on|off [at <unix>]`, said too when it is switched there.
  static const carMode = 'carmode';
  static String carModeSet(bool on) => 'carmode ${on ? 'on' : 'off'}';
  static const wifi = 'wifi', wifiForget = 'wifi -';
  /// Whether the Recon joins its network at all (FAA lookups): `OK wifion 0|1`.
  static String wifiOnSet(bool on) => 'wifion ${on ? 1 : 0}';
  static const wifiOnAsk = 'wifion';
  /// An FAA answer the phone got, kept on the Recon too (its card): found or not listed.
  static String faaPut(String serial, bool found, {String make = '', String model = '', String status = ''}) {
    String f(String v) => v.replaceAll(RegExp(r'[|\r\n]'), ' ').trim();
    return 'faaput ${serial.trim().toUpperCase()} ${found ? 'found' : 'missing'} ${f(make)}|${f(model)}|${f(status)}';
  }
  /// The microSD card in the Recon's slot (recon_card.dart): what is in it; formatted, and everything
  /// on it gone.
  static const sdfmt = 'sdfmt', sdfmtYes = 'sdfmt yes';
  /// Saves the Recon's network; [pass] '' for an open one. The name may not hold a quote.
  static String wifiSet(String ssid, String pass) => pass.isEmpty ? 'wifi "$ssid"' : 'wifi "$ssid" $pass';
  /// '' = its state; start, stop, clear, lines (forget the bearing lines), north DEG|-.
  static String foxSweep([String op = '']) => op.isEmpty ? 'fox sweep' : 'fox sweep $op';

  /// The hunt's walk, the points numbered past [since] (all of it from 0): FOXPT lines, then
  /// `OK fox track <hunt> <count> <last> <more> <nofix>` (fox_track.dart).
  static String foxTrack([int since = 0]) => since > 0 ? 'fox track since $since' : 'fox track';

  /// The walk so far forgotten (the hunt goes on): `OK fox track clear`.
  static const foxTrackClear = 'fox track clear';
  static const det = 'det';
  static String detPreset(String id, bool on) => 'det ${on ? 'preset' : 'unpreset'} $id';
  static const detDevices = 'det devices';
  static String detAlias(String mac, String name) => 'det alias $mac ${name.trim().isEmpty ? '-' : name.trim()}';
  static const detFilters = 'det filters';
  static String detRmFilter(int i) => 'det rmfilter $i';
  static const flockOuis = 'flock ouis';
  static String flockOui(String prefix, bool on) => 'flock oui ${on ? 'on' : 'off'} $prefix';
  static const detClearDevices = 'det cleardevices', detClearFilters = 'det clearfilters';
  static const detClearLive = 'det clearlive', detClearPrev = 'det clearprev';
  static String cap(String m, String op) => '$m $op';
  static String capSet(String m, String key, String value) => '$m set $key ${value.trim().isEmpty ? '-' : value.trim()}';
  static const capFiles = 'capfiles';
  static String capDel(String name) => 'capdel $name';
  /// Every capture the board keeps: `*` is no file's name (the firmware and FAT refuse it).
  static const capDelAll = 'capdel *';
  static String webui(bool on) => 'webui ${on ? 1 : 0}';
  static const webui0query = 'webui';
  /// The name in other people's Bluetooth scans: `OK blename hidden|shown <s>s|always "<name>"`.
  static const blename = 'blename';
  /// The pairing PIN ([BlePin]): asked, or the owner's own set ('' for none: the board's). Sent
  /// with Board.sendQuiet when it carries one, so the PIN is never in the app's console.
  static const blePin = 'blepin';
  static String blePinSet(String pin) => 'blepin ${pin.isEmpty ? '-' : pin}';
  static const wd = 'wd';
  static String wdSet(bool on) => 'wd ${on ? 'on' : 'off'}';
  static const gps = 'gps';
  static String gpsSrc(String src) => 'gps src $src';
  /// The phone's fix: degrees to 7 places (1 cm), accuracy in metres, the time (sets its clock),
  /// how old the fix is in ms (the Recon back-dates it, so it is placed where it was taken),
  /// then the GPS's own speed (m/s) and heading (degrees; -1 none) so its map runs in real time.
  /// ([t] null: the time is not known, and the Recon keeps its own.)
  static String gpsPhone(double lat, double lon, double acc, DateTime? t, {int? ageMs, double? mps, double? crs}) =>
      'gps phone ${lat.toStringAsFixed(7)} ${lon.toStringAsFixed(7)} ${acc.clamp(0, 99999).toStringAsFixed(1)} ${t == null ? '0' : (t.millisecondsSinceEpoch / 1000).toStringAsFixed(1)}'
      '${ageMs == null ? '' : ' ${ageMs.clamp(0, 30000)}'}'
      '${ageMs == null || mps == null ? '' : ' ${mps.clamp(0, 200).toStringAsFixed(2)} ${crs == null ? '-1' : (crs % 360).toStringAsFixed(1)}'}';
  static const gpsPhoneOff = 'gps phone off';
  /// The nodes riding with the board (rb_gps.cpp `ride`): its list (RIDE {...}), or one put on or
  /// taken off it. They go where it goes: placed by its position on its map and the mesh's.
  static const ride = 'ride';
  static String rideAdd(String id) => 'ride add ${id.toUpperCase()}';
  static String rideDel(String id) => 'ride del ${id.toUpperCase()}';
  /// MCP on the Recon: its state, on or off, and whether irreversible commands may run over
  /// it. Each answers `OK mcp on|off, irreversible commands allowed|blocked`. Sent only on a
  /// person's tap: the Recon refuses them when they come over MCP itself.
  static const mcp = 'mcp';
  static String mcpSet(bool on) => 'mcp ${on ? 'on' : 'off'}';
  static String mcpDanger(bool on) => 'mcp danger ${on ? 'on' : 'off'}';
  static String mcpLoc(bool on) => 'mcp loc ${on ? 'on' : 'off'}';
  /// Every grant as one line (`MCP {...}`), and one grant set; firmware that keeps them all.
  static const mcpJsonAsk = 'mcp json';
  static String mcpGrant(String key, bool on) => 'mcp grant $key ${on ? 'on' : 'off'}';
}
