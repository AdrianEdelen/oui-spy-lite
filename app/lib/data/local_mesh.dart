import 'mesh_pluto.dart';
import 'gps_guard.dart';
// The app as the dashboard: a node's console (USB now, BLE next) read straight into the
// model, doing what home-dashboard does with the same lines (fleet.py, drones.py, tri.py,
// commands.py), so every view works with no Mac anywhere. Names, groups, notes, tags,
// node placements, marks, detections and drone reports are kept on the phone (store.dart).
//
// Lines (src/main.cpp, mesh.cpp, rid.cpp): a detection JSON {mac, rssi, type, desc, node,
// dom, upd, info}, `TLM {..}` every 5 s with the roster, `RST {..}` a node's status, `RFL`
// its filters, `RID {..}` Remote ID, `POS`/`GPS` positions, `OTA`, `CMD`/`ACK`/`OK`/`ERR`
// command replies, and the legacy `[MESH] node X joined|offline` text.
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/foundation.dart' show visibleForTesting;

import 'backend.dart';
import 'det_kinds.dart' show isSensed;
import 'dev_intel.dart';
import 'drone_links.dart';
import 'exp_flags.dart';
import 'firmware.dart';
import 'hunt_echo.dart';
import 'lookup.dart';
import 'mcp.dart';
import 'mesh_sensors.dart' show SenseCfgClear, SenseCfgGive, SenseCfgTake, senseCfgStep, sensePlaceLine;
import 'model.dart';
import 'odid.dart' show dsBridge, dsBridgeTitle, dsPing, dsRelayAddr;
import 'recon_gps.dart';
import 'signatures.dart' show meshPresetIds;
import 'steady.dart' show SteadyClock;
import 'store.dart';
import 'tri.dart';
import 'usb_link.dart';
import 'wardrive.dart';
import 'watch.dart';

// fleet.py
const _homeTimeout = 15.0, _nodeStale = 45.0, _legacyStale = 600.0, _dedupS = 6.0, _seenWindow = 60.0;
// drones.py (and the drones the phone hears itself: dronescout.dart)
const ridUaTypes = [
  'None',
  'Aeroplane',
  'Multirotor / helicopter',
  'Gyroplane',
  'Hybrid lift (VTOL)',
  'Ornithopter',
  'Glider',
  'Kite',
  'Free balloon',
  'Captive balloon',
  'Airship',
  'Parachute',
  'Rocket',
  'Tethered powered aircraft',
  'Ground obstacle',
  'Other',
];
const ridStatuses = ['Undeclared', 'Ground', 'Airborne', 'Emergency', 'Remote ID system failure'];
const droneTags = ['unknown', 'friendly', 'neutral', 'suspicious', 'hostile'];
const _flightGap = 300.0, _flightAirGap = 1500.0, _flightAirM = 10.0;
// A drone's live track and its pilot's: the whole flight. Past this many points (33 minutes of a
// drone heard ten times a second) it is thinned to three quarters of it (_thin): the newest
// [_wholeS] whole, older points fewer the older they are.
const _trackMax = 20000, _wholeS = 300.0;
// A drone's RID lines this recent: its Sky-Spy JSON lines (the same drone, fewer fields) are left
// to them.
const _ridLineHoldS = 30.0;
// A drone's fix time (its Location message's, seconds after the UTC hour: ridFixTime) is taken as
// the time on its track while it agrees with the phone's clock: up to a minute ahead of it (two
// clocks a little apart), up to two minutes behind (any path through the mesh, and a node that
// repeats a fix it holds while it hears the drone's other messages: the boards keep a drone a
// minute, rid.cpp RID_EXPIRE_MS). A drone whose clock is further out is drawn as its reports come.
const _aheadS = 60.0, _lateS = 120.0;
// A report out of step with the phone's clock this soon after one of the same drone in step: a
// slow path's or a stale node's, never news (a clock set back is followed once this has passed).
const _clockHoldS = 10.0;
// The same fix again: its time to the tenth the drones send it in.
const _sameFixS = 0.05;
// A point at the same place this soon after a fix's time: that fix, come first without its time
// (a board whose C5 sends none), put at its own time.
const _noTimeS = 2.0;
// What a report's fix is to its drone's track (_placeFix): a new point on the end, the drone's
// newest; the newest point's place again, later (the drone holding still); a point put in among
// the older ones (a fix that came late); or one the track has (the same fix again, from another
// node or radio, or a stale one).
const _fixNew = 0, _fixHold = 1, _fixLate = 2, _fixSame = 3;
// What a report says about where the drone is: a fix that is not its newest says none of it.
const _fixKeys = ['lat', 'lon', 'alt', 'altb', 'hagl', 'href', 'spd', 'vspd', 'hdg', 'st', 'fts', 'fts_rx', 'hacc', 'vacc', 'bacc', 'sacc', 'tsacc'];
// What it says about where the pilot is: a position the pilot has left says none of it (_pilotNews).
const _pilotKeys = ['plat', 'plon', 'palt', 'ploc', 'sts'];
// A System message's time this far from the phone's clock: a drone's clock never set, which says
// nothing of which pilot position is newer.
const _stsNearS = 86400.0;

/// The UTC time (seconds since the epoch) of a drone's fix [fts] seconds after the hour (Remote
/// ID's Location timestamp as the lines carry it: rb_detlog.cpp prints the wire's tenths as
/// seconds, odid.dart the same), heard at [now]: this hour's, unless that is well ahead of now (a
/// fix taken before the hour turned, heard after: the last hour's), or close to an hour behind
/// (the drone's clock just past the hour, the phone's not yet: the next hour's).
double ridFixTime(double fts, double now) {
  var t = (now / 3600).floorToDouble() * 3600 + fts;
  if (t > now + _aheadS) {
    t -= 3600;
  } else if (t <= now + _aheadS - 3600) {
    t += 3600;
  }
  return t;
}
final _meshTag = RegExp(r'\s*\[mesh ([0-9A-F]{6})\]\s*$');
final _joined = RegExp(r'\[MESH\] node ([0-9A-F]{6}) joined(?: \((home|remote)\))?');
final _offline = RegExp(r'\[MESH\] node ([0-9A-F]{6}) offline');

/// Tests: the clock the console's lines are read by (seconds since the epoch); null, the wall's.
@visibleForTesting
double Function()? localMeshNow;
double _now() => localMeshNow?.call() ?? clockNow();
double? _num(Object? v, {List<num> bad = const [], double? lo, double? hi}) {
  final d = v is num ? v.toDouble() : (v is String ? double.tryParse(v) : null);
  if (d == null || bad.contains(d) || (lo != null && d < lo) || (hi != null && d > hi)) return null;
  return d;
}

String _s(Object? v) => v == null ? '' : '$v';

class _Node {
  _Node(this.id);
  final String id;
  String role = 'unknown';
  bool online = false;
  double lastSeen = 0, since = 0, offAt = 0;
  int pkts = 0;
  int? rssi;
  Map<String, dynamic> cfg = {}, ota = {}, tlm = {};
}

/// What a job does with a reply (or a timeout): send the next line, finish, or fail.
class _Step {
  const _Step.send(this.line) : result = null, error = null, later = false;
  const _Step.done(this.result) : line = null, error = null, later = false;
  const _Step.fail(this.error) : line = null, result = null, later = false;

  /// The line in flight was answered, and the job waits on for more (a node's ACK).
  const _Step.wait() : line = null, result = null, error = null, later = false;

  /// The line in flight was answered "not now", and the board keeps what it was sent for a
  /// retry: [line] again in a moment ([LocalMesh.notNowGap]).
  const _Step.again(String this.line) : result = null, error = null, later = true;
  bool get waiting => line == null && result == null && error == null;
  final String? line;
  final Map<String, dynamic>? result;
  final String? error;
  final bool later;
}

class _PlanError implements Exception {
  _PlanError(this.msg);
  final String msg;
}

/// What a job that got no answer settles with: the line or its reply was lost on the way.
const noAnswer = 'no answer from the node';

class _Job {
  _Job(this.lines, this.want, this.label, {this.wants, this.silent = false, this.customWait});
  final List<String> lines;
  final String want; // OK, CMD, RST, RFL
  final List<String>? wants; // per line, when they differ (a filter transfer)
  final String label;
  final Duration? customWait;

  /// Settles without a toast: its caller says what came of it (a filter install over nodes).
  final bool silent;
  final done = Completer<({Map<String, dynamic>? r, String? err})>();
  int at = 0; // the line in flight
  String sent = '';
  int _notNow = 0; // the times mfend went again for "not now"

  /// How long the line in flight may wait for its answer.
  Duration get wait => customWait ?? const Duration(seconds: 4);

  /// Settles without a toast (the status reads the app makes by itself, [silent] ones).
  bool get quiet => label == 'status' || silent;
  String first() => lines[0];

  /// A filter transfer's mfend answered "not now", the board keeping the list for a retry of
  /// mfend (rb_mesh.cpp, and the older detector firmware's main.cpp: "keep the staged list, so the
  /// dashboard's retry of mfend can send it"): the mesh still sending another command's rounds
  /// (about 4 s after each command, whenever its node answered: "ERR fadd: mesh busy (transfer
  /// in progress) or down", named for the command, not mfend), or the board's Detector scan that
  /// would not stop for it ("ERR mfend: ... nothing changed: mfend again").
  static final _notNowRe = RegExp(r"^ERR (mfend|filters|fadd|fdel): (mesh busy|the Detector's scan would not stop)");

  /// The answer to the line in flight: null when the line is not ours.
  _Step? reply(String l) {
    final verb = sent.split(' ').first;
    // the Recon's MCP switches answer the app's own `mcp` lines, never a job's
    if (verb != 'mcp' && (l.startsWith('OK mcp ') || l.startsWith('ERR usage: mcp'))) return null;
    if (verb == 'mfend' && _notNowRe.hasMatch(l)) {
      // again in a moment, for as long as another command's rounds take; then it is the answer
      if (_notNow++ < 8) return const _Step.again('mfend');
      return _Step.fail(l.substring(3).trim());
    }
    if (l.startsWith('ERR')) {
      // an error about some other verb is not ours (commands.py)
      // (`ERR usage: ...` names no verb: it is about the line just sent)
      final other = RegExp(r'^ERR (\w+):').firstMatch(l)?.group(1);
      if (other != null && other != verb && other != 'usage') return null;
      return _Step.fail(l.substring(3).trim());
    }
    final ok = switch (wants?[at] ?? want) {
      'OK' => l.startsWith('OK') || l.startsWith('CMD '),
      'OK_BLUE' => l.startsWith('OK blue '),
      'CMD' => l.startsWith('CMD '),
      'RST' => l.startsWith('RST '),
      'RFL' => l.startsWith('RFL '),
      'WIPE' => l.startsWith('WIPE ') || l.startsWith('OK'), // a local wipe announces itself, then erases
      'C5' => l.startsWith('C5 {'), // what the Recon's C5 holds and runs (`c5`)
      _ => false,
    };
    if (!ok) return null;
    if (at + 1 < lines.length) return _Step.send(lines[++at]);
    return _Step.done({'ok': true, 'reply': l});
  }

  _Step timeout() => const _Step.fail(noAnswer);
}

class _ConfirmJob extends _Job {
  _ConfirmJob(
    String cmd, {
    required this.matchOk,
    this.matchErr,
    this.waitOverride = const Duration(milliseconds: 2500),
    this.suppressEcho = false,
  }) : cmdVerb = cmd.trim().split(RegExp(r'\s+')).first.toLowerCase(),
       super([cmd], 'OK', cmd.trim().split(RegExp(r'\s+')).first, silent: true);

  final bool Function(String line) matchOk;
  final bool Function(String line)? matchErr;
  final Duration waitOverride;
  final bool suppressEcho;
  final String cmdVerb;

  @override
  Duration get wait => waitOverride;

  @override
  bool get quiet => true;

  @override
  _Step? reply(String l) {
    final trimmed = l.trim();
    if (trimmed.isEmpty) return null;
    if (matchOk(trimmed)) return _Step.done({'ok': true, 'reply': trimmed});
    final isErr = matchErr != null ? matchErr!(trimmed) : _matchesVerbErr(trimmed);
    if (isErr) {
      final msg = trimmed.replaceFirst(RegExp(r'^ERR\s+'), '').trim();
      return _Step.fail(msg.isEmpty ? 'Board rejected command' : msg);
    }
    return null;
  }

  bool _matchesVerbErr(String l) {
    if (!l.startsWith('ERR')) return false;
    final m = RegExp(r'^ERR\s+(\w+)(?::|\s|$)').firstMatch(l);
    final errVerb = m?.group(1)?.toLowerCase();
    if (errVerb == null || errVerb == 'usage' || errVerb == 'unknown' || errVerb == cmdVerb) {
      return true;
    }
    return false;
  }
}

/// What a node's refusal of a filter command means (its ACK's status 1): the firmware takes
/// filters only into a running Detector (MESH.md: "In any other mode these commands are refused");
/// a Detector whose scan would not stop for it, or a list it cannot read, refuses too.
const filtersRefused = 'refused: its Detector is not running (or was busy)';

/// A node's refusal of filters taken off (status 1): as [filtersRefused], and the older detector
/// firmware keeps its last filter (main.cpp: "it would leave no filters"; the Recon's lets it go).
const delRefused = 'refused: its Detector is not running or was busy (the older detector firmware keeps its last signature)';

/// A node's refusal of a command for the fleet key (its ACK's status 2, mesh.cpp
/// meshDeliverCommand): signed and the node has no key or another, or unsigned and it needs one.
const keyRefused = 'refused: the fleet key does not match (the node has none, or another)';

/// The node's answer did not come back over the mesh: it may have taken them, or never heard.
const noAck = 'sent, but no answer from the node';

/// Why a node refused a command, by its ACK's status (mesh.cpp meshSendAck): 1 the command
/// itself, 2 the fleet key, 3 a replay (a counter older than one it has seen).
String ackRefusal(int? st) => switch (st) {
  1 => filtersRefused,
  2 => keyRefused,
  3 => 'refused as a replay (an old counter): send it again',
  _ => 'refused (status $st)',
};

/// A command the home sends on to a remote node over the mesh ([node]), done when the node's own
/// answer comes back (`ACK {"node","cmd","id","st","n"}`, the id of the home's `CMD` line), not
/// when the home has sent it: a node outside its Detector refuses filters, and only its answer
/// says so (st 1). The answer comes over the mesh, a few seconds at most.
class _AckJob extends _Job {
  _AckJob(super.lines, super.want, super.label, {super.wants, super.silent, required this.node, this.refused = filtersRefused});
  final String node;

  /// What the node's refusal of the command itself (its ACK's status 1) means.
  final String refused;
  int? _cmd; // the home's CMD line's id, once it sent the command on

  @override
  Duration get wait => _cmd == null ? super.wait : const Duration(seconds: 12);

  @override
  _Step? reply(String l) {
    if (_cmd == null) {
      final st = super.reply(l);
      // a line to send next, a failure, or not ours: as any job
      if (st == null || st.result == null) return st;
      // the home sent it on: now the node's answer to that command
      Object? j;
      try {
        j = jsonDecode(l.substring(4));
      } catch (_) {}
      final id = j is Map ? (j['id'] as num?)?.toInt() : null;
      if (id == null) return st; // a CMD line with no id (older firmware): as before
      _cmd = id;
      return const _Step.wait();
    }
    if (!l.startsWith('ACK ')) return null;
    Object? j;
    try {
      j = jsonDecode(l.substring(4));
    } catch (_) {}
    if (j is! Map || '${j['node']}'.toUpperCase() != node || (j['id'] as num?)?.toInt() != _cmd) return null;
    final st = (j['st'] as num?)?.toInt();
    if (st != 0) return _Step.fail(st == 1 ? refused : ackRefusal(st));
    return _Step.done({'ok': true, 'reply': l, 'n': (j['n'] as num?)?.toInt() ?? 0});
  }

  @override
  _Step timeout() => _cmd == null ? super.timeout() : const _Step.fail(noAck);
}

/// An `OTA {..}` line's JSON, or null for a torn one.
Map<String, dynamic>? _otaOf(String l) {
  if (!l.startsWith('OTA ')) return null;
  try {
    final j = jsonDecode(l.substring(4));
    return j is Map ? j.cast<String, dynamic>() : null;
  } catch (_) {
    return null;
  }
}

/// The idle line of `fwstatus` (no "node" in it): {state idle, staged, size, sha, c5, ...}.
bool _otaIdle(Map<String, dynamic> o) => '${o['node'] ?? ''}'.isEmpty && o['state'] == 'idle';

/// Whether the idle line says the board holds the image of [size] bytes. [strict] (skipping
/// the upload): its SHA-256 named and equal, and the image for the S3 itself (c5 0); firmware
/// from before this release names neither, so it is uploaded afresh. Not strict (fwend's
/// answer lost): the right size, and the right SHA-256 when the line has one.
bool fwStagedIs(Map<String, dynamic> idle, int size, String sha, {required bool strict}) {
  if ((idle['staged'] as num?)?.toInt() != 1 || (idle['size'] as num?)?.toInt() != size) return false;
  final s = '${idle['sha'] ?? ''}'.toLowerCase(), c5 = (idle['c5'] as num?)?.toInt();
  if (strict) return s == sha.toLowerCase() && c5 == 0;
  return (s.isEmpty || s == sha.toLowerCase()) && c5 != 1;
}

/// Firmware staging on the board on the link (commands.py _stage_firmware). First
/// `fwstatus`: a board that already holds this very image (its SHA-256, for the S3, the
/// size) is not sent it again. Then `fwbegin <size> <sha256>`, `fwdata <offset> <hex>` 512
/// bytes a line (the Recon's Bluetooth input queue is 2048 bytes: a longer line would not
/// fit), each answered `OK fwdata <end>` (or `ERR fwdata: expected offset N`, where it picks
/// up again), then `fwend`: the board checks the SHA-256 and writes the image to its spare
/// slot, 10 to 30 s with its loop blocked, and answers `OK fwend staged <size> bytes`. That
/// answer can be lost (the board's own output piles up while it writes): with none in
/// [LocalMesh.fwEndWait] it asks `fwstatus`, and the image staged with the right size (and
/// SHA-256, when the line has it) is staged; not staged, `fwend` is sent once more.
/// [onPhase] hears each step: probe, skip, begin, data, end, verify.
class _FwStageJob extends _Job {
  _FwStageJob(this.img, this.sha, this.progress, this.onPhase, {this.usb = false})
    : chunk = (ExpFlags.fastUsbFlash && usb) ? usbHexChunk : bleHexChunk,
      super(const [], 'OK', 'stage firmware');
  final List<int> img;
  final String sha;
  final void Function(int done, int size)? progress;
  final void Function(String phase)? onPhase;
  final bool usb;
  static const bleHexChunk = 512;
  static const fallbackHexChunk = 256;
  static const usbHexChunk = 1024;
  static const bleB64Chunk = 1024;
  static const usbB64Max = 4096;
  int chunk;
  bool useB64 = false;
  String phase = 'probe'; // probe, begin, data, end, verify
  int off = 0, misses = 0, ends = 1, asks = 0;

  @override
  Duration get wait => switch (phase) {
    'probe' || 'verify' => LocalMesh.fwStatusWait,
    'begin' => LocalMesh.fwBeginWait,
    'data' => LocalMesh.fwDataWait,
    _ => LocalMesh.fwEndWait,
  };

  @override
  String first() {
    onPhase?.call(phase);
    return 'fwstatus';
  }

  void _to(String p) {
    phase = p;
    onPhase?.call(p);
  }

  _Step _begin() {
    _to('begin');
    return _Step.send('fwbegin ${img.length} $sha');
  }

  int get _end => math.min(off + chunk, img.length);
  String _data() {
    final slice = img.sublist(off, _end);
    return (ExpFlags.fastUsbFlash && useB64) ? 'fwdata64 $off ${base64Encode(slice)}' : 'fwdata $off ${hexOf(slice)}';
  }

  bool _downgrade() {
    if (!ExpFlags.fastUsbFlash) return false;
    if (useB64) {
      useB64 = false;
      chunk = usb ? usbHexChunk : bleHexChunk;
      return true;
    }
    if (chunk > bleHexChunk) {
      chunk = bleHexChunk;
      return true;
    }
    if (chunk > fallbackHexChunk) {
      chunk = fallbackHexChunk;
      return true;
    }
    return false;
  }

  _Step _next() {
    progress?.call(off, img.length);
    if (off >= img.length) {
      _to('end');
      return const _Step.send('fwend');
    }
    return _Step.send(_data());
  }

  _Step _staged(String l, {bool skipped = false, bool recovered = false}) =>
      _Step.done({'ok': true, 'reply': l, 'size': img.length, 'sha256': sha, if (skipped) 'skipped': true, if (recovered) 'recovered': true});

  static bool _isTornFwDataErr(String l) {
    if (l.contains('no fwbegin') || l.contains('past the announced size') || l.contains('flash write failed')) {
      return false;
    }
    return l.contains('expected off') ||
        l.contains('TLM {') ||
        l.contains('RST {') ||
        l.contains('GPS {') ||
        l.contains('DET {') ||
        l.contains('OTA {');
  }

  @override
  _Step? reply(String l) {
    final o = _otaOf(l);
    if (o == null && !l.startsWith('OK fw') && !l.startsWith('ERR fw') && !(useB64 && l.startsWith('ERR usage'))) {
      if (ExpFlags.fastUsbFlash) {
        final okIdx = l.indexOf('OK fw');
        final errIdx = l.indexOf('ERR fw');
        final idx = (okIdx >= 0 && errIdx >= 0) ? math.min(okIdx, errIdx) : math.max(okIdx, errIdx);
        if (idx < 0) return null;
        l = l.substring(idx);
      } else {
        return null;
      }
    }
    switch (phase) {
      case 'probe':
        // the last send's report line comes first: only the idle line says what is staged
        if (o == null || !_otaIdle(o)) return null;
        if (fwStagedIs(o, img.length, sha, strict: true)) {
          progress?.call(img.length, img.length);
          onPhase?.call('skip');
          return _staged(l, skipped: true);
        }
        if (ExpFlags.fastUsbFlash) {
          final b64Cap = (o['b64'] as num?)?.toInt() ?? 0;
          if (b64Cap >= bleHexChunk) {
            useB64 = true;
            chunk = usb ? math.min(b64Cap, usbB64Max) : math.min(b64Cap, bleB64Chunk);
          } else {
            useB64 = false;
            chunk = usb ? usbHexChunk : bleHexChunk;
          }
        }
        return _begin();
      case 'begin':
        if (o != null) return null; // a late fwstatus answer, or a send's report
        if (l.startsWith('OK fwbegin')) {
          _to('data');
          return _next();
        }
        if (l.startsWith('ERR fwbegin')) return _Step.fail(l.substring(4));
        return null;
      case 'data':
        if (o != null) return null;
        final ok = (ExpFlags.fastUsbFlash ? RegExp(r'^OK fwdata (\d+)(?:$|[^0-9])') : RegExp(r'^OK fwdata (\d+)$')).firstMatch(l);
        if (ok != null) {
          if (int.parse(ok.group(1)!) != _end) return null; // a stale reply to a resent line
          off = _end;
          misses = 0;
          return _next();
        }
        final exp = (ExpFlags.fastUsbFlash ? RegExp(r'expected offset (\d+)(?:\s|$)') : RegExp(r'expected offset (\d+)')).firstMatch(l);
        if (exp != null) {
          // the node has a different byte count than we think: carry on from there
          final n = int.parse(exp.group(1)!);
          if (n > img.length) return _Step.fail(l.substring(4));
          off = n;
          if (++misses > 20) return _Step.fail('the board keeps asking for byte $off');
          return _next();
        }
        if (l.startsWith('ERR fwdata') || (useB64 && l.startsWith('ERR usage'))) {
          if (ExpFlags.fastUsbFlash && _isTornFwDataErr(l)) {
            if (++misses > 20) return _Step.fail('the board kept returning torn replies at byte $off');
            return _Step.send(_data());
          }
          if (!l.contains('bad b64') && !l.contains('bad hex') && !(useB64 && l.contains('usage'))) {
            return _Step.fail(l.substring(4));
          }
          _downgrade();
          if (++misses > 20) return _Step.fail('the board stopped taking data at byte $off');
          return _Step.send(_data());
        }
        return null;
      default: // end, verify: a late answer to fwend still counts
        if (l.startsWith('OK fwend')) return _staged(l);
        if (l.startsWith('ERR fwend')) return _Step.fail(l.substring(4));
        if (phase != 'verify' || o == null || !_otaIdle(o)) return null;
        if (fwStagedIs(o, img.length, sha, strict: false)) return _staged(l, recovered: true);
        // not staged: fwend itself may have been lost on the way, so once more
        if (ends < 2) {
          ends++;
          _to('end');
          return const _Step.send('fwend');
        }
        final what = (o['staged'] as num?)?.toInt() == 1 ? 'another image (${o['size']} bytes)' : 'nothing';
        return _Step.fail('fwend got no answer, and fwstatus says $what is staged');
    }
  }

  @override
  _Step timeout() {
    switch (phase) {
      case 'probe':
        useB64 = false;
        chunk = bleHexChunk;
        return _begin(); // no fwstatus on this board, or it is busy: upload as ever
      case 'begin':
        return const _Step.fail('no answer to fwbegin');
      case 'end' || 'verify':
        // fwend's answer lost (or late): ask the board what it has staged, for as long as fwend
        // was ever given (90 s in all: a board still writing answers once it is done)
        if (++asks > 8) return const _Step.fail('no answer to fwend or fwstatus');
        _to('verify');
        return const _Step.send('fwstatus');
      default:
        // a lost line or reply: downgrade on first-chunk drop or repeated mid-stream timeouts
        if (off == 0 || (ExpFlags.fastUsbFlash && misses >= 1)) _downgrade();
        if (++misses > 20) return _Step.fail('the board stopped answering at byte $off');
        return _Step.send(_data());
    }
  }
}

/// The staged image to one node (`fwsend <id>`): its CMD line says the board took it on, an
/// `ERR fwsend: ...` says why not, in the firmware's words. A lost CMD line does not fail
/// it: an OTA line for the node saying it is offered or sending settles it as well, and with
/// neither in [LocalMesh.fwSendWait] it asks `fwstatus`. A send to the node under way is the
/// answer; the board idle, fwsend went missing, and goes once more.
class _FwSendJob extends _Job {
  _FwSendJob(this.target, String label) : super(const [], 'CMD', label);
  final String target;
  bool asking = false;
  int tries = 1, asks = 0;

  @override
  Duration get wait => asking ? LocalMesh.fwStatusWait : LocalMesh.fwSendWait;

  @override
  String first() => 'fwsend $target';

  @override
  _Step? reply(String l) {
    if (l.startsWith('ERR fwsend') || (!asking && l.startsWith('ERR usage'))) return _Step.fail(l.substring(3).trim());
    if (l.startsWith('CMD ')) {
      try {
        final j = jsonDecode(l.substring(4));
        if (j is! Map) return null;
        // a late answer to another line (an rstatus that timed out) is not this one's
        if (j['op'] != null && j['op'] != 'fwsend') return null;
        if (j['target'] != null && '${j['target']}'.toUpperCase() != target) return null;
      } catch (_) {
        return null;
      }
      return _Step.done({'ok': true, 'reply': l});
    }
    final o = _otaOf(l);
    if (o == null) return null;
    if ('${o['node'] ?? ''}'.toUpperCase() == target && const ['offered', 'sending'].contains(o['state'])) {
      return _Step.done({'ok': true, 'reply': l, 'ota': o});
    }
    if (!asking || !_otaIdle(o)) return null;
    // the board is sending nothing: the line (or its refusal) was lost on the way
    if (tries < 2) {
      tries++;
      asking = false;
      return _Step.send(first());
    }
    return const _Step.fail('no answer to fwsend, and the board is not sending');
  }

  @override
  _Step timeout() {
    if (++asks > 3) return const _Step.fail('no answer to fwsend or fwstatus');
    asking = true;
    return const _Step.send('fwstatus');
  }
}

/// What the board's sender is doing (`fwstatus`): settled by the idle line (after the last
/// send's report line, kept as 'report') or, while it sends, by the report line alone.
class _FwStatusJob extends _Job {
  _FwStatusJob() : super(const ['fwstatus'], 'OTA', 'firmware status');
  Map<String, dynamic>? report;

  @override
  Duration get wait => LocalMesh.fwStatusWait;

  @override
  bool get quiet => true;

  @override
  _Step? reply(String l) {
    final o = _otaOf(l);
    if (o == null) return null;
    if (_otaIdle(o)) return _Step.done({'ok': true, 'idle': o, 'report': ?report});
    if ('${o['node'] ?? ''}'.isEmpty) return null;
    report = o;
    return const ['offered', 'sending'].contains(o['state']) ? _Step.done({'ok': true, 'report': o}) : null;
  }
}

String hexOf(List<int> b) {
  const d = '0123456789abcdef';
  final s = StringBuffer();
  for (final x in b) {
    s
      ..write(d[(x >> 4) & 15])
      ..write(d[x & 15]);
  }
  return s.toString();
}

/// The firmware's presets, in its PRESETS[] order (the index is what the mesh carries): the
/// one preset list's mesh part (signatures.dart).
const presetNames = meshPresetIds;

class LocalMesh implements Backend {
  LocalMesh(this.m, this.link, {MeshStore? store}) : store = store ?? MeshStore.I {
    tri = Tri(_pos);
    console.quiet = sendQuiet; // the wardrive asks the board for lines it missed (`wd since`)
  }
  final Model m;
  final LineLink link;

  /// The board's MCP server on this console (a Recon's: mcp.dart). Its answers are taken off
  /// the line stream before the console and its parsers see them, and its requests go out as
  /// quiet lines, so none of it shows in the console views.
  late final mcp = McpClient(sendQuiet);

  /// This connection's own state (the model sums every connection's).
  late final Conn c = m.conn(label);
  final MeshStore store;
  late final Tri tri;

  final _nodes = <String, _Node>{};
  Map<String, dynamic> _home = {};

  /// The mesh's home, when the board on the link is it (or a solo board, or a mesh link,
  /// which speak for the mesh the same way). Empty for a remote on the link.
  String homeId = '';

  /// The board on the link itself (its TLM id, whatever its role): commands for it run
  /// on its console; everyone else's go over the air.
  String selfId = '';
  double _spokeAt = 0; // when the board first spoke on this link (up before its first TLM)
  double _lastLine = 0; // the last line of any kind: a board that talks is up
  bool _selfHub = false; // the board on the link is the home, a solo board or a mesh link
  bool _running = false;
  double _homeSeen = 0, _lastTlm = 0, _feedAsked = 0, _openAt = 0;

  /// Since when the phone hears its board (the link open and its lines coming), 0 while it
  /// does not: a node is aged off only while it hears, and given its whole timeout from then.
  double _hearAt = 0;
  bool _feedSet = false; // `feed always` sent on this link (_tlm), again after it drops
  final _boots = <String, int>{}; // each node's boot count (TLM / RST boots): when it climbs, it restarted
  final _sightings = <String, Map<String, (int, double)>>{}; // mac -> node -> (rssi, ts)
  final _dedup = <String, double>{};

  /// Every drone's live state (its track, its pilot's, who heard it), one for the whole app: the
  /// board on USB, the one over Bluetooth and the phone's own Remote ID ([phoneRid]) keep each
  /// drone's together, so a drone heard by more than one is one drone with one track, its fixes
  /// in one order.
  static final _live = Expando<Map<String, Map<String, dynamic>>>('drones');
  Map<String, Map<String, dynamic>> get _drones => _live[m] ??= {};
  final _ridLineAt = <String, double>{}; // a drone's last RID line (mac -> when)
  StreamSubscription<String>? _sub;
  StreamSubscription<bool>? _st;
  Timer? _tick;
  int _detId = 0;
  final _q = <_Job>[];
  _Job? _job;
  final _jobWatch = Stopwatch();
  Duration _jobBackoff = Duration.zero;
  Timer? _jobTimer; // the line in flight's timeout, to the moment
  final _ota = StreamController<Map<String, dynamic>>.broadcast();
  final _c5ota = StreamController<Map<String, dynamic>>.broadcast();
  final _rstOut = StreamController<Map<String, dynamic>>.broadcast();

  /// How long the firmware exchanges wait for each answer (tests shorten them): a
  /// `fwstatus`, `fwbegin`, one `fwdata` line, `fwend` (the Recon checks and writes the
  /// image, 10 to 30 s with its loop blocked) and `fwsend`'s CMD line.
  static Duration fwStatusWait = const Duration(seconds: 6),
      fwBeginWait = const Duration(seconds: 15),
      fwDataWait = const Duration(seconds: 5),
      fwEndWait = const Duration(seconds: 40),
      fwSendWait = const Duration(seconds: 6);

  /// How long a filter transfer's mfend waits before it goes again for "not now" (another
  /// command's rounds over the mesh, about 4 s, or the Detector's scan; tests shorten it).
  static Duration notNowGap = const Duration(milliseconds: 700);

  /// Every `OTA {..}` line about a node, as it comes (the board on the link, or the home,
  /// sending it an update).
  Stream<Map<String, dynamic>> get otaLines => _ota.stream;

  /// Every `RST {..}` status line, as it comes (a node's build is its "fw").
  Stream<Map<String, dynamic>> get rstLines => _rstOut.stream;

  /// The board on the link has said which node it is, and its status has had time to come:
  /// firmware.dart's ReconFw checks a Recon's builds against the app's (main.dart).
  static void Function(LocalMesh mesh)? onSelf;
  static Duration onSelfAfter = const Duration(seconds: 4);

  /// Every `C5OTA {..}` line, as it comes: the Recon on the link writing its C5 (`fwc5`): its
  /// state (erasing, sending, done, failed), pct, kbps, err.
  Stream<Map<String, dynamic>> get c5otaLines => _c5ota.stream;
  DateTime _lastPoll = DateTime(0);

  @override
  String get label => link is UsbLink ? 'usb' : (link is _PhoneLink ? 'phone' : 'ble');
  @override
  bool get connected => link.open;

  /// A bare FPV receiver (C5 VRX) on USB: link packets and never a TLM. It has no mesh, no
  /// filters and no settings of its own, so it takes the FPV controls and nothing else. A
  /// Recon display passes the same packets through, but it sends TLM.
  bool get isVrx => link is UsbLink && (link as UsbLink).sawLinkPacket && _lastTlm == 0;
  String get _via => link is UsbLink ? 'USB' : 'BLE';

  (double, double)? _pos(String id) {
    final n = store.nodes[id];
    final lat = n?['lat'], lon = n?['lon'];
    return lat is num && lon is num ? (lat.toDouble(), lon.toDouble()) : null;
  }

  @override
  Future<void> start() async {
    if (_running) return;
    _running = true;
    await store.load();
    _droneLinksIn();
    _detId = store.dets.isEmpty ? 0 : (store.dets.last['id'] as num? ?? 0).toInt();
    c.mode = label;
    c.link = Link.connecting;
    c.target = '$_via  ${link.name}';
    // named from the start by what it advertises (OUI-SPY Recon ..., OUI-SPY Mesh Link ...),
    // not "Board" until its first telemetry says what it is
    final nm = link.name.toLowerCase();
    if (c.device.isEmpty) {
      if (nm.contains('recon')) {
        c.device = 'recon';
      } else if (nm.contains('mesh link') || nm.contains('meshlink')) {
        c.device = 'meshlink';
      }
    }
    c.lastError = 'waiting for the node on $_via';
    _sub = link.lines.listen(_line);
    _st = link.state.listen((up) {
      if (!up) {
        mcp.reset(); // a new link starts its MCP session afresh
        c.link = Link.connecting;
        c.lastError = link is UsbLink ? 'node unplugged or silent' : 'node out of range or silent';
      }
      m.changed();
    });
    await fetchState();
    if (!await link.start()) {
      final l = link;
      c.lastError = l is UsbLink
          ? (l.board is AndroidUsbBoard ? 'could not open the node on USB (allow it when Android asks)' : 'could not open the node on USB: ${l.status}')
          : 'could not reach the node over Bluetooth (in range? paired?)';
      m.changed();
    }
    if (!_running) return; // stopped while it was starting
    _tick?.cancel();
    _tick = Timer.periodic(const Duration(seconds: 1), (_) => _second());
  }

  @override
  Future<void> stop() async {
    MeshPluto.clear();
    _running = false;
    _tick?.cancel();
    _tick = null;
    _jobTimer?.cancel();
    // whatever was waiting on the board fails now (a firmware upload must not hang on staging)
    final waiting = [?_job, ..._q];
    _job = null;
    _q.clear();
    _jobWatch.stop();
    link.suppressWatchdog = false;
    mcp.reset('disconnected');
    for (final j in waiting) {
      if (!j.done.isCompleted) j.done.complete((r: null, err: 'disconnected'));
    }
    if (_gpsForLink) {
      _gpsForLink = false;
      Wardrive.I.watchGps(false);
    }
    await _sub?.cancel();
    await _st?.cancel();
    _sub = null;
    _st = null;
    await link.stop();
    await store.flush();
    c.link = Link.off;
    m.dropFleet(label);
  }

  // ------------------------------------------------------------ lines

  @override
  final console = Console();

  @override
  Future<bool> sendLine(String line) async {
    if (!link.open) return false;
    try {
      assertSingleLineCmd(line);
      console.add(line, src: 'phone');
      await link.send(line);
      return true;
    } catch (_) {
      return false;
    }
  }

  /// A line that is not echoed into the console: the phone's GPS fix or secret commands (blepin).
  Future<bool> sendQuiet(String line) async {
    if (!link.open) return false;
    if (ExpFlags.fastUsbFlash && (staging || FwRun.I.running)) return false;
    try {
      assertSingleLineCmd(line);
      await link.send(line);
      return true;
    } catch (_) {
      return false;
    }
  }

  /// Sends a single command through the shared FIFO wire queue and waits for an explicit
  /// reply matching [matchOk] (or verb-scoped [matchErr]).
  Future<({String? reply, String? err})> runConfirm(
    String cmd, {
    required bool Function(String line) matchOk,
    bool Function(String line)? matchErr,
    Duration timeout = const Duration(milliseconds: 2500),
    bool quiet = false,
  }) async {
    if (!link.open) return (reply: null, err: 'Board is offline');
    if (staging) return (reply: null, err: 'Firmware update in progress');
    try {
      assertSingleLineCmd(cmd);
    } catch (_) {
      return (reply: null, err: 'Invalid command characters');
    }
    final j = _ConfirmJob(
      cmd,
      matchOk: matchOk,
      matchErr: matchErr,
      waitOverride: timeout,
      suppressEcho: quiet,
    );
    _q.add(j);
    _pump();
    final res = await j.done.future;
    if (res.err != null) return (reply: null, err: res.err);
    final rep = res.r?['reply'];
    return (reply: rep is String ? rep : '', err: null);
  }

  /// Back in front after a while away: the time away is not silence (a frozen app hears
  /// nothing), so the header does not drop to Connecting while the link answers.
  void resumed() => _lastLine = _now();

  void _line(String l) {
    // an MCP message (JSON-RPC, one a line): the MCP client's alone, never the console's or
    // its parsers' (a reply can run to 24 KB)
    if (mcp.feed(l)) {
      _lastLine = _now();
      return;
    }
    // a radar's people, up to ten times a second: data, kept out of the console's history (as the Blue
    // modes keep their spectra and heading)
    if (!l.startsWith('TRACK ')) console.add(l);
    // up the moment the board speaks (its status comes as soon as the link is secure), not
    // at its next telemetry, seconds later: data was flowing before the app said connected
    _lastLine = _now();
    if (c.link != Link.up && l.trim().isNotEmpty) {
      c.link = Link.up;
      c.lastError = '';
      c.target = '$_via  ${selfId.isEmpty ? link.name : selfId}';
      _spokeAt = _now(); // the no-telemetry check counts from here until the first TLM
      m.changed();
    }
    // (OTA lines too: fwstatus answers with them, and a send's progress settles a fwsend
    // whose CMD line was lost; every other job lets them by, and they still go to _otaLine)
    if (l.startsWith('OK') ||
        l.startsWith('ERR') ||
        l.startsWith('CMD ') ||
        l.startsWith('ACK ') ||
        l.startsWith('RST ') ||
        l.startsWith('RFL ') ||
        l.startsWith('WIPE ') ||
        l.startsWith('OTA ') ||
        l.startsWith('ALIAS ') ||
        l.startsWith('C5 {') ||
        (ExpFlags.fastUsbFlash && staging && (l.contains('OK fw') || l.contains('ERR fw')))) {
      _reply(l);
    }
    try {
      if (l.startsWith('TLM ')) return _tlm(_json(l.substring(4)));
      // a node reported lost tried to talk on the mesh: refused by every node (never
      // relayed), and raised here as the dashboard does (alerts.dart: sound and notice)
      if (l.startsWith('DENIED ')) return _denied(_json(l.substring(7)));
      if (l.startsWith('RST ')) return _rst(_json(l.substring(4)));
      if (l.startsWith('RFL ')) return _rfl(_json(l.substring(4)));
      if (l.startsWith('RID ')) return _rid(_json(l.substring(4)));
      if (l.startsWith('OTA ')) return _otaLine(_json(l.substring(4)));
      if (l.startsWith('C5OTA ')) return _c5ota.add(_json(l.substring(6)));
      if (l.startsWith('POS ')) return _posLine(_json(l.substring(4)));
      if (l.startsWith('GPS ')) return _gpsLine(_json(l.substring(4)));
      if (l.startsWith('SENSE ')) return _sense(_json(l.substring(6)));
      if (l.startsWith('TRACK ')) return _track(_json(l.substring(6)));
      final body = l.startsWith('DET ') ? l.substring(4) : l;
      if (body.startsWith('{')) {
        final j = _json(body);
        if (j.containsKey('drone_lat')) return _rid(j);
        if (j.containsKey('mac')) return _det(j);
        return;
      }
      final jn = _joined.firstMatch(l);
      if (jn != null) return _seen(jn.group(1)!, role: jn.group(2));
      final off = _offline.firstMatch(l);
      if (off != null) {
        _nodes[off.group(1)!]?.online = false;
        return _pushFleet();
      }
    } catch (_) {
      // a torn or foreign line: skip it
    }
  }

  Map<String, dynamic> _json(String s) => (jsonDecode(s) as Map).cast<String, dynamic>();

  _Node _n(String id) => _nodes.putIfAbsent(id, () => _Node(id));

  void _seen(String id, {String? role, double? last, int? pkts, int? rssi}) {
    if (id.isEmpty) return;
    final now = _now();
    final n = _n(id);
    if (role != null && role.isNotEmpty && role != 'unknown') n.role = role;
    final t = now - (last ?? 0);
    if (t > n.lastSeen) n.lastSeen = t;
    if (pkts != null) n.pkts = pkts;
    if (rssi != null && rssi != 0) n.rssi = rssi;
    if (!n.online) {
      n.online = true;
      // said only when it was really away (a minute or more), not for every node the link
      // reports when it first comes up, and never twice in five minutes for one node
      final back = n.offAt > 0 && now - n.offAt > 60;
      n.since = now;
      // (said by the model, from the fleet flag, once a drop lasted: model._nodeFlip)
      if (back) _joinSaid[id] = now;
      // read its status shortly after it shows up (commands.py), the link still there
      Future.delayed(const Duration(seconds: 4), () {
        if (link.open) nodeCmd(id, 'status');
      });
    }
  }

  void _tlm(Map<String, dynamic> t) {
    final now = _now();
    final id = _s(t['id']).toUpperCase();
    final role = _s(t['role']);
    final first = _lastTlm == 0;
    _lastTlm = now;
    if (first && link is UsbLink && (link as UsbLink).sawLinkPacket) UsbLink.onRoleChange?.call();
    if (id.isNotEmpty && selfId != id) {
      selfId = id;
      Future.delayed(const Duration(seconds: 1), () {
        if (link.open) nodeCmd(id, 'status');
      });
      // then what it runs against what the app carries (a Recon: its S3 and its C5's slots)
      Future.delayed(onSelfAfter, () {
        if (link.open && selfId == id) onSelf?.call(this);
      });
    }
    // the board on the link speaks for the mesh: the home, a solo board, or a mesh link
    // (a remote that is the phone's own node; its TLM carries the roster all the same)
    _selfHub = role == 'home' || role == 'solo' || _s(t['kind']) == 'meshlink';
    // what the board is, whatever its role: a Recon that is a remote on the mesh is still the
    // Recon on this phone (its header art, its controls)
    final kind0 = _s(t['kind']);
    if (kind0.isNotEmpty) c.device = deviceOfKind(kind0);
    // A Recon, or an OUI SPY on its firmware, with its mesh off (solo, as a fresh one is) prints
    // its catches live only with its feed on (rb_mesh.cpp printDetection: the feed or the mesh),
    // while over Bluetooth its TLM comes whatever the feed (emitTelemetry), so the ask for a
    // silent board (_second) never came: a lone board's catches came only through the catch-up,
    // which never alerts. Once a link: `feed always` (kept on the board), queued as a job so its
    // OK is never taken for another command's.
    if (role == 'solo' && !_feedSet && (kind0 == 'reconblue' || isOuispyUnifiedKind(kind0)) && !(ExpFlags.fastUsbFlash && (staging || FwRun.I.running))) {
      _feedSet = true;
      _q.add(_Job(['feed always'], 'OK', 'feed', silent: true));
      _pump();
    }
    if (_selfHub) {
      homeId = id;
      _homeSeen = now;
      _bootCount(id, t);
      _home = {...t, 'id': id, 'source': label}; // the link in use: usb or ble
      final kind = _s(t['kind']);
      if (kind.isNotEmpty) c.device = deviceOfKind(kind);
      final n = _n(id);
      n.role = role;
      n.tlm = t;
      _seen(id, role: role);
      final roster = <String>{id};
      for (final r in (t['nodes'] as List? ?? const [])) {
        if (r is! Map) continue;
        final rid = _s(r['id']).toUpperCase();
        roster.add(rid);
        _seen(rid, role: _s(r['role']), last: _num(r['last']), pkts: (r['pkts'] as num?)?.toInt(), rssi: (r['rssi'] as num?)?.toInt());
      }
      // A node missing from one roster has not necessarily gone: the board drops a node
      // it has not heard for 8 s, and a Sky-Spy is off the mesh channel most of the time.
      // It goes offline when it has been unheard past [_nodeStale] (_second).
    } else {
      // a remote on the link: the home is somewhere else on the mesh
      if (homeId == id) homeId = '';
      _seen(id, role: role);
      _n(id).tlm = t;
      // ... but a remote that carries the roster (a Recon) still says who is on the mesh:
      // read without it, mesh status counted only the nodes heard joining since connect
      for (final r in (t['nodes'] as List? ?? const [])) {
        if (r is! Map) continue;
        final rid = _s(r['id']).toUpperCase();
        if (rid.isEmpty) continue;
        _seen(rid, role: _s(r['role']), last: _num(r['last']), pkts: (r['pkts'] as num?)?.toInt(), rssi: (r['rssi'] as num?)?.toInt());
      }
    }
    if (c.link != Link.up) {
      c.link = Link.up;
      c.lastError = '';
      c.target = '$_via  ${selfId.isEmpty ? link.name : selfId}';
    }
    _pushFleet();
  }

  final _joinSaid = <String, double>{};

  final _deniedSaid = <String, double>{};

  void _denied(Map<String, dynamic> j) {
    final id = _s(j['node']).toUpperCase();
    if (id.isEmpty) return;
    final now = _now();
    if (now - (_deniedSaid[id] ?? -1e9) < 60) return; // the board says it once a minute
    _deniedSaid[id] = now;
    final via = _s(j['via']);
    m.lostNode({
      'node': id,
      'how': 'tried to rejoin the mesh and was refused${via.isEmpty ? '' : ' (heard via $via, channel ${j['ch'] ?? '?'})'}',
      'note': _s(store.nodes[id]?['notes']),
    });
  }

  void _offlineNode(_Node n) {
    if (!n.online) return;
    n.online = false;
    n.offAt = _now();
  }

  void _rst(Map<String, dynamic> c) {
    final id = _s(c['node']).toUpperCase();
    if (id.isEmpty) return;
    final n = _n(id);
    if (selfId.isEmpty && _lastTlm == 0 && _nodes.length <= 1) {
      selfId = id;
    }
    n.cfg = c;
    _bootCount(id, c);
    // (RST says home|remote from the mesh setting even with the mesh off: a solo board stays solo)
    if (_s(c['role']).isNotEmpty && n.role != 'solo') n.role = _s(c['role']);
    // every node prints RST for each status it hears: only the board's own says it is the home
    if (homeId.isEmpty && id == selfId && c['role'] == 'home') homeId = id;
    final a = _s(c['alias']);
    if (a.isNotEmpty && _s(store.nodes[id]?['alias']).isEmpty) {
      store.nodes.putIfAbsent(id, () => {})['alias'] = a;
      store.dirty();
    }
    _seen(id);
    _pushFleet();
    _rstOut.add({...c, 'node': id});
  }

  /// A node's boot count from its TLM or status: when it climbs, says it restarted and why.
  void _bootCount(String id, Map<String, dynamic> j) {
    final boots = (j['boots'] as num?)?.toInt();
    if (boots == null) return;
    final was = _boots[id];
    if (was != null && boots > was) {
      final why = resetReasonText(j['rr']) ?? '${j['rr'] ?? 'no reason given'}';
      m.toast('${m.nodeName(id)} restarted: $why');
      console.add('[app] ${m.nodeName(id)} restarted (boot $boots): $why', src: 'phone');
    }
    _boots[id] = boots;
  }

  void _rfl(Map<String, dynamic> f) {
    final id = _s(f['node']).toUpperCase();
    if (id.isEmpty) return;
    store.filters[id] = f['filters'] is List ? f['filters'] as List : [];
    store.dirty();
    m.toast('${m.nodeName(id)}: ${store.filters[id]!.length} signatures');
  }

  void _otaLine(Map<String, dynamic> o) {
    final id = _s(o['node']).toUpperCase();
    if (id.isEmpty) return;
    final ota = {...o, 'node': id, 'ts': _now()};
    _n(id).ota = ota;
    _ota.add(ota);
    _pushFleet();
  }

  void _posLine(Map<String, dynamic> p) {
    final id = _s(p['node']).toUpperCase();
    _place(id, _num(p['lat'], lo: -90, hi: 90), _num(p['lon'], lo: -180, hi: 180));
  }

  final _positionGuard=GpsGuard();
  void _gpsLine(Map<String, dynamic> p) {
    if(selfId.isEmpty || p['fix']==0 || p['fix']==false || p['src']=='none')return;
    final lat=_num(p['lat'],lo:-90,hi:90),lon=_num(p['lon'],lo:-180,hi:180);
    final age=p['age']==null ? 0.0 : _num(p['age'],lo:0,hi:2999);
    if(lat==null || lon==null || age==null || !_positionGuard.take(lat,lon,_now()-age/1000,
        _num(p['acc'],lo:0,hi:100000),_num(p['spd'],lo:0,hi:200))) {
      return;
    }
    _place(selfId,lat,lon);
  }

  /// A mesh sensor's readings (mesh_sensors.dart): its node heard, its readings to the model; its
  /// cfg frame, its place and facing for the maps ([_senseCfg]).
  void _sense(Map<String, dynamic> o) {
    final id = _s(o['node']).toUpperCase();
    if (id.isEmpty) return;
    _seen(id);
    m.ingestSense(o, _now());
    if (o['cfg'] == 1) _senseCfg(id, o);
  }

  /// A radar's people, fast (mesh_sensors.dart trackIngest): its node heard, its people to the model.
  void _track(Map<String, dynamic> o) {
    final id = _s(o['node']).toUpperCase();
    if (id.isEmpty) return;
    _seen(id);
    m.ingestTrack(o, _now());
  }

  /// Sensors whose place or facing changed here (or that this app gave its place to) and that have
  /// not said it back yet: given again at each of their cfg frames until they do, so a change made
  /// here is never undone by the sensor's older word.
  final _placeDirty = <String>{};

  /// A mesh sensor's place and facing are the fleet's: it keeps them and says them in its cfg frame
  /// (firmware sense_core.h), and this app takes them, takes it off the map with it, or gives it
  /// this app's when it has none (mesh_sensors.dart senseCfgStep) — the user: "a radar's place and
  /// aim belong to the fleet. Set them once, from any phone or computer, and every app shows the
  /// same cone".
  void _senseCfg(String id, Map<String, dynamic> o) {
    double? d(Object? x) => x is num && x.isFinite ? x.toDouble() : null;
    final mine = store.nodes[id];
    final step = senseCfgStep(o, lat: d(mine?['lat']), lon: d(mine?['lon']), aim: d(mine?['aim']));
    if (step is SenseCfgGive || (step != null && _placeDirty.contains(id))) {
      _placeDirty.add(id);
      if (link.open) nodeRun(id, 'place', {'lat': d(mine?['lat']), 'lon': d(mine?['lon']), 'aim': d(mine?['aim']), 'quiet': true});
      return;
    }
    _placeDirty.remove(id); // it agrees, or its word is taken
    if (step == null) return;
    final e = store.nodes.putIfAbsent(id, () => {});
    switch (step) {
      case SenseCfgTake(:final lat, :final lon, :final aim):
        e['lat'] = lat;
        e['lon'] = lon;
        e['aim'] = aim;
      case SenseCfgClear():
        e['lat'] = null; // null = cleared on purpose (sync.dart)
        e['lon'] = null;
        e['aim'] = null;
      case SenseCfgGive():
        return;
    }
    store.dirty();
    _pushFleet();
  }

  void _place(String id, double? lat, double? lon) {
    if (id.isEmpty || lat == null || lon == null || (lat == 0 && lon == 0)) return;
    final n = store.nodes.putIfAbsent(id, () => {});
    n['lat'] = lat;
    n['lon'] = lon;
    n['pos_ts'] = _now(); // when (a drone heard from its own board is placed by a fresh one only)
    store.dirty();
    _pushFleet();
  }

  // ------------------------------------------------------------ detections

  List<List<Object>> _seenBy(String mac, double now) {
    final per = _sightings[mac] ?? const {};
    final out = [
      for (final e in per.entries)
        if (now - e.value.$2 <= _seenWindow) [e.key, e.value.$1, ((now - e.value.$2) * 10).round() / 10],
    ];
    out.sort((a, b) => (b[1] as int).compareTo(a[1] as int));
    return out;
  }

  void _det(Map<String, dynamic> d) {
    final now = _now();
    final mac = _s(d['mac']).toUpperCase();
    if (mac.isEmpty) return;
    var desc = _s(d['desc']);
    final tag = _meshTag.firstMatch(desc);
    if (tag != null) desc = desc.substring(0, tag.start);
    var node = _s(d['node']).toUpperCase();
    if (node.isEmpty) node = tag?.group(1) ?? (selfId.isEmpty ? 'HOME' : selfId);
    final type = _s(d['type']).toUpperCase();
    final dom = _s(d['dom']).isNotEmpty ? _s(d['dom']) : (type == 'PROBE' || type == 'BEACON' ? 'wifi' : 'ble');
    // a board's report of a DroneScout bridge, a detection as its firmware makes one of it (rid.cpp,
    // the Detector's Remote ID filter: from 0.2.319): a drone made of the address before its name
    // came is a drone no more. A board with older firmware names the bridge by the Detector's drone
    // preset ("Remote ID broadcast (Bluetooth)", service data FFFA): once its address is known as a
    // bridge's, that is the bridge too, never a drone
    if (type == 'SVC' && dsPing(desc) && !_bridges.contains(mac)) _unDrone(mac);
    if (type == 'SVC' && _s(d['match']).toUpperCase() == 'FFFA' && !dsPing(desc) && _bridges.contains(mac)) desc = dsBridgeTitle();
    // a mesh sensor's detection (someone its radar sees): no radio of its own, so no signal to
    // read or triangulate; it is where its sensor is (mesh_sensors.dart senseSpot)
    if (isSensed(type)) return _sensed(d, mac, desc, node, type, now);
    final rssi = (d['rssi'] as num?)?.toInt();
    // FOXHUNTER's echo of the device it hunts (hunt_echo.dart): a hunt, not a detection. Its node
    // is heard; its signal goes to the model as the hunt's reading alone: no device record, no
    // detection row or count, no fix from it
    if (isHuntEcho(desc)) {
      _seen(node);
      m.huntEcho(mac, node, rssi, now);
      return;
    }
    if (rssi != null) _sightings.putIfAbsent(mac, () => {})[node] = (rssi, now);
    _seen(node);
    tri.add(mac, node, rssi, dom, now);
    final info = d['info'] is Map ? (d['info'] as Map).cast<String, dynamic>() : null;
    final name = _s(info?['name']).isNotEmpty ? _s(info!['name']) : (_s(info?['frame']) == 'beacon' || _s(info?['frame']) == 'probe-resp' ? _s(info?['ssid']) : '');
    final dev = store.intel(mac, now, dom: dom, type: type, descr: desc, name: name, node: node, rssi: rssi, info: info);
    final seenBy = _seenBy(mac, now);
    if (d['upd'] == 1 || d['upd'] == true) {
      m.ingestSighting({'mac': mac, 'ts': now, 'node': node, 'descr': desc, 'type': type, 'match': _s(d['match']), 'dom': dom, 'name': name, 'seen_by': seenBy, 'info': ?info});
      return;
    }
    final k = '$node|$mac|$type';
    if (now - (_dedup[k] ?? 0) < _dedupS) return;
    _dedup[k] = now;
    final isNew = dev['hits'] == 1;
    final row = <String, dynamic>{
      'id': ++_detId,
      'ts': now,
      'node': node,
      'mac': mac,
      'alias': store.aliases[mac] ?? _s(d['alias']),
      'rssi': rssi,
      'type': type,
      'match': _s(d['match']),
      'descr': desc,
      'dom': dom,
      'source': label,
      'name': name,
      'group': store.groupName(mac),
      'is_new': isNew,
      'seen_by': seenBy,
      'closest': seenBy.length >= 2 ? seenBy.first[0] : '',
    };
    store.addDet(row, now);
    m.ingestDet(row);
  }

  /// A mesh sensor's detection (type SENSE): a row and a device like any detection, heard by its
  /// sensor alone, with no signal (no reading for the triangulation, no signal bars).
  void _sensed(Map<String, dynamic> d, String mac, String desc, String node, String type, double now) {
    _seen(node);
    final match = _s(d['match']);
    final seenBy = <List<Object>>[];
    final dev = store.intel(mac, now, dom: 'sense', type: type, descr: desc, name: '', node: node, rssi: null, info: null);
    if (d['upd'] == 1 || d['upd'] == true) {
      m.ingestSighting({'mac': mac, 'ts': now, 'descr': desc, 'type': type, 'match': match, 'dom': 'sense', 'name': '', 'seen_by': seenBy});
      return;
    }
    final k = '$node|$mac|$type';
    if (now - (_dedup[k] ?? 0) < _dedupS) return;
    _dedup[k] = now;
    final row = <String, dynamic>{
      'id': ++_detId,
      'ts': now,
      'node': node,
      'mac': mac,
      'alias': store.aliases[mac] ?? _s(d['alias']),
      'rssi': null,
      'type': type,
      'match': match,
      'descr': desc,
      'dom': 'sense',
      'source': label,
      'name': '',
      'group': store.groupName(mac),
      'is_new': dev['hits'] == 1,
      'seen_by': seenBy,
      'closest': node,
    };
    store.addDet(row, now);
    m.ingestDet(row);
  }

  // ------------------------------------------------------------ drones (drones.py)

  /// The phone's own Remote ID (dronescout.dart: the drones a DroneScout bridge relays, a drone's
  /// own Bluetooth, heard by the phone or computer itself): a report of the drone heard on [addr],
  /// in a RID line's names ([r]: odid.dart's line, the bridge's note beside), taken in as a
  /// board's line is, its radio 'phone'. A drone the boards hear too is one drone with one track.
  void phoneRid(String addr, Map<String, Object?> r) => _rid({...r, 'mac': addr, 'src': 'phone'});

  /// The mesh the phone's own Remote ID goes through ([phoneRid]), one for the app ([m]): no
  /// board, its link never open; the drones' live state the boards' ([_live]).
  static LocalMesh phoneOf(Model m) => _phone[m] ??= LocalMesh(m, _PhoneLink());
  static final _phone = Expando<LocalMesh>('phone mesh');

  void _rid(Map<String, dynamic> o) {
    final now = _now();
    if (o.containsKey('drone_lat') || o.containsKey('drone_long')) {
      // Sky-Spy's own line (a board's Sky Spy mode, the Recon's C5 on USB): a Recon sends the same
      // drone as RID lines too, with all of Remote ID in them. While those come, they alone draw
      // it: the two in turn drew every fix twice and put the drone back and forth between them.
      if (now - (_ridLineAt[_s(o['mac']).toUpperCase()] ?? -1e9) < _ridLineHoldS) return;
      o = {
        'mac': o['mac'],
        'rssi': o['rssi'],
        'id': o['basic_id'],
        'lat': o['drone_lat'],
        'lon': o['drone_long'],
        'alt': o['drone_altitude'],
        'plat': o['pilot_lat'],
        'plon': o['pilot_long'],
        'node': o['node'],
        'hagl': o['height_agl'],
        'spd': o['speed'],
        'hdg': o['heading'],
        'op': o['op_id'],
        'idt': o['idt'],
        'src': 'skyspy',
      };
    }
    var mac = _s(o['mac']).toUpperCase();
    if (mac.isEmpty) return;
    // the phone's own Remote ID ([phoneRid]): no node, no Sky-Spy line beside it, not a device in
    // the feed (its page is the bridge's: dronescout_view.dart)
    final phone = o['src'] == 'phone';
    if (o['src'] != 'skyspy' && !phone) _ridLineAt[mac] = now;
    var heardAs = mac; // the address this report came from (the drone may be kept under another)
    var lat = _num(o['lat'], lo: -90, hi: 90), lon = _num(o['lon'], lo: -180, hi: 180);
    if (lat == 0 && lon == 0) lat = lon = null;
    var plat = _num(o['plat'], lo: -90, hi: 90), plon = _num(o['plon'], lo: -180, hi: 180);
    if (plat == 0 && plon == 0) plat = plon = null;
    final n = {
      'node': _s(o['node']).toUpperCase(),
      'rssi': o['rssi'],
      'src': _s(o['src']).isEmpty ? 'rid' : o['src'],
      'id': _s(o['id']).trim(),
      'idt': o['idt'],
      'uat': o['uat'],
      'op': _s(o['op']).trim(),
      'desc': _s(o['desc']).trim(),
      'lat': lat,
      'lon': lon,
      'alt': _num(o['alt'], bad: [-1000]),
      'hagl': _num(o['hagl'], bad: [-1000]),
      'spd': _num(o['spd'], bad: [255, 254.25], lo: 0),
      'vspd': _num(o['vspd'], bad: [63, 62]),
      'hdg': _num(o['hdg'], lo: 0, hi: 360),
      'st': o['st'],
      'plat': plat,
      'plon': plon,
      // the rest of what Remote ID says (rid.cpp printBody; rid_facts.dart reads them)
      'altb': _num(o['altb'], bad: [-1000]),
      'palt': _num(o['palt'], bad: [-1000]),
      'ploc': o['ploc'],
      'href': o['href'],
      'hacc': o['hacc'],
      'vacc': o['vacc'],
      'bacc': o['bacc'],
      'sacc': o['sacc'],
      'fts': o['fts'],
      'fts_rx': o['fts'] == null ? null : now,
      'tsacc': o['tsacc'],
      'cls': o['cls'],
      'cat': o['cat'],
      'ecls': o['ecls'],
      'acnt': o['acnt'],
      'arad': o['arad'],
      'aceil': o['aceil'],
      'aflr': o['aflr'],
      'sts': o['sts'],
      'opt': o['opt'],
      'id2': _s(o['id2']).trim(),
      'idt2': o['idt2'],
      'auth': o['auth'],
      // the phone's own: a DroneScout bridge's note on the drone (how it heard it, how loud, what
      // its checks found), and how loud the phone hears the adverts (dronescout.dart)
      'via': o['via'],
      'vrssi': o['vrssi'],
      'vkind': o['vkind'],
      'verr': o['verr'],
      'prssi': o['prssi'],
    };
    // A DroneScout bridge's own Remote ID (its Relay ping, on as BlueMark ships it: "DroneScout
    // Bridge"): the bridge, a detection as one, never a drone (odid.dart dsBridge). A board with
    // older firmware keeps the drones the bridge relays under the bridge's address too (it sends
    // them all from that one): each such line is the drone its ID names, kept under the address
    // made from its ID, as a board with newer firmware and this phone keep it (dsRelayAddr); a
    // line from it with no ID is no one's to say.
    // (the phone's own listening keeps its bridges apart itself: dronescout.dart)
    if (dsBridge(_s(n['id']), _s(n['desc']))) return phone ? null : _dsBridge(heardAs, n);
    if (_bridges.contains(heardAs)) {
      final id = _s(n['id']);
      if (id.isEmpty) return;
      heardAs = mac = dsRelayAddr(id);
    }
    // One drone on several radios: a report from one of its other addresses, or one whose ID
    // is a drone's already known under another address, is kept under the drone's own
    // (drone_links.dart); the address and its radio are listed on it, its own radio stays.
    final heardSrc = _s(n['src']); // the radio this report came on
    mac = droneHomeFor(mac, _s(n['id']), n['idt'], heardSrc, now);
    if (mac != heardAs) {
      store.droneLink(mac, heardAs, heardSrc, now);
      n.remove('src');
      // a board's drone the phone hears too: the signal the board hears it at stays
      if (phone) n.remove('rssi');
    }
    final fresh = !_drones.containsKey(mac);
    final s = _drones.putIfAbsent(
      mac,
      () => {'mac': mac, 'first': now, 'track': <List<double>>[], 'ptrack': <List<double>>[], 'nodes': <String, Map<String, dynamic>>{}, 'reports': 0},
    );
    if (fresh) {
      _restoreFlight(s, mac, now);
      _seedFlight(s, mac, now);
    }
    final node = n['node'] as String;
    // The drone's fix, in its place on the track by the drone's own time (_placeFix): one the
    // track has (the same fix from another node or radio, a stale one) or one that came late says
    // who heard the drone and how loud, and moves neither the drone nor what it says of itself.
    // The fix goes in the drone's log with its time (a restart puts it back in its place:
    // _restoreFlight), one that came late as well, which moves nothing there either.
    double? ft;
    Map<String, dynamic>? late;
    if (lat != null && lon != null) {
      final alt = n['alt'] as double?, hagl = n['hagl'] as double?;
      final (kind, t) = _placeFix(s, now, _num(n['fts'], lo: 0, hi: 3600), lat, lon, alt ?? 0, hagl ?? 0);
      if (kind != _fixSame) s['fix_last'] = now;
      ft = t;
      if (kind == _fixLate) late = {'lat': lat, 'lon': lon, 'alt': ?alt, 'hagl': ?hagl};
      if (kind != _fixNew && kind != _fixHold) {
        for (final k in _fixKeys) {
          n.remove(k);
        }
      }
    }
    // Its pilot, apart from the fix (a pilot who moved while the drone's fix did not is news all
    // the same): a place the pilot has left, as a node that heard no newer one says it again,
    // moves nothing (_pilotNews). Whose word it is: each node's by the address it heard the drone
    // on (a board keeps each address apart), else the source's (the phone, a Sky-Spy line).
    if (plat != null && plon != null && !_pilotNews(s, '${node.isEmpty ? heardSrc : node} $heardAs', plat, plon, _num(n['sts'], lo: 1), now)) {
      for (final k in _pilotKeys) {
        n.remove(k);
      }
    }
    n.forEach((k, v) {
      if (v != null && v != '') s[k] = v;
    });
    s['last'] = now;
    s['reports'] = (s['reports'] as int) + 1;
    if (node.isNotEmpty) {
      _seen(node);
      final per = (s['nodes'] as Map<String, Map<String, dynamic>>).putIfAbsent(node, () => {'n': 0});
      per['n'] = (per['n'] as int) + 1;
      per['rssi'] = n['rssi'];
      per['last'] = now;
    }
    String closest = '';
    int best = -999;
    (s['nodes'] as Map<String, Map<String, dynamic>>).forEach((k, v) {
      final r = (v['rssi'] as num?)?.toInt() ?? -999;
      if (now - (v['last'] as double) < 30 && r > best) {
        best = r;
        closest = k;
      }
    });
    s['closest'] = closest;
    // Where the phone's own board first heard this flight from: the car, on a drive. The maps
    // mark that spot as heard from (the drone was not there) with a line to where it was then.
    if (s['heard'] == null && (node.isEmpty || node == selfId.toUpperCase())) {
      final at = _whereHeard(now);
      final dl = s['lat'], dn = s['lon'];
      if (at != null) n['heard'] = s['heard'] = [now, at.$1, at.$2, if (dl is double && dn is double) ...[dl, dn]];
    }
    store.addDroneReport(mac, now, n, ft: ft, late: late);
    final pub = _dronePublic(s, now);
    final first = s['reports'] == 1;
    m.ingestDrone(pub);
    if (first) m.toast('Drone: ${m.drones[mac]?.label ?? mac}'); // (as the lists and its alert name it)
    if (phone) return;
    // a drone is a device in the feed like any other (drones.py on_det): under the address
    // heard, the drone's name on it
    _det({
      'mac': heardAs,
      'rssi': n['rssi'],
      'type': 'RID',
      'desc': 'DRONE ${[pub['alias'], n['desc'], n['id'], pub['ua_type']].firstWhere((x) => _s(x).isNotEmpty, orElse: () => mac)}',
      'node': node,
      'dom': heardSrc == 'ble' ? 'ble' : 'wifi',
    });
  }

  /// The addresses a board heard a DroneScout bridge's own Remote ID from (by a board with newer
  /// firmware: a detection of it).
  final _bridges = <String>{};

  /// A DroneScout bridge a board heard ([n]: its RID line as [_rid] reads it): a detection under
  /// its address, titled as the bridge (its label beside), never a drone.
  void _dsBridge(String mac, Map<String, dynamic> n) {
    _unDrone(mac);
    _det({
      'mac': mac,
      'rssi': n['rssi'],
      // what the boards hear it by: Remote ID's service data (UUID FFFA)
      'type': 'SVC',
      'match': 'FFFA',
      'desc': dsBridgeTitle(_s(n['desc'])),
      'node': n['node'],
      'dom': 'ble',
    });
  }

  /// [mac] is a DroneScout bridge's from now on. A drone kept under it (made of the bridge before
  /// its name came, of a drone it relays before its ping did, or by an app from before this) is a
  /// drone no more there: its drone and its drone log go (a drone it relays is kept under the
  /// address made from its ID from now on).
  void _unDrone(String mac) {
    _bridges.add(mac);
    final live = _drones.remove(mac) != null;
    if (m.drones.remove(mac) != null || live || store.droneLast.containsKey(mac)) {
      store.forgetDrone(mac);
      m.changed();
    }
  }

  /// Where the phone was at [ts] (its board heard a drone then): the wardrive's GPS history, else
  /// the phone's fix the Recon is fed, else the board's own GPS of the last minute; null when
  /// none is known (an old place would put the spot where the car is not).
  (double, double)? _whereHeard(double ts) {
    final f = Wardrive.I.whereAt(ts);
    if (f != null && !(f.lat == 0 && f.lon == 0)) return (f.lat, f.lon);
    final p = ReconGps.I.last;
    if (p != null && (ts - p.timestamp.millisecondsSinceEpoch / 1000).abs() < 3) return (p.latitude, p.longitude);
    final n = store.nodes[selfId.toUpperCase()];
    final la = n?['lat'], lo = n?['lon'], at = n?['pos_ts'];
    return la is num && lo is num && at is num && (ts - at).abs() < 3 ? (la.toDouble(), lo.toDouble()) : null;
  }

  /// A drone heard for the first time since the app started, in the middle of a flight: its
  /// flight so far from the reports kept on the phone ([MeshStore.droneReports]), so its line on
  /// the map goes on from where it was instead of starting again at the next fix, as
  /// drone-mesh-mapper's page draws the whole path again when opened anew. Each report's fix goes
  /// on the track again as it did when it came ([_placeAt]), at the time the log keeps with it
  /// (the drone's own: a fix that came late goes back in its place among the others), else as
  /// it came; each pilot position as it came. The flight is drawn as it was: its points in the
  /// same order, its stretches flown unseen the same.
  void _restoreFlight(Map<String, dynamic> s, String mac, double now) {
    final rows = store.droneReports[mac];
    if (rows == null || rows.isEmpty || now - (rows.last['ts'] as num) > _flightGap) return;
    var i = rows.length - 1;
    while (i > 0 && (rows[i]['ts'] as num) - (rows[i - 1]['ts'] as num) <= _flightGap) {
      i--;
    }
    final pt = s['ptrack'] as List<List<double>>;
    for (var k = i; k < rows.length; k++) {
      final r = rows[k], ts = (r['ts'] as num).toDouble(), la = r['lat'], lo = r['lon'], pla = r['plat'], plo = r['plon'], ft = r['ft'];
      if (la is num && lo is num) {
        if (ft is num) s['clock_at'] = ts; // a fix in step with the phone's clock when it came
        _placeAt(s, ts, ft is num ? ft.toDouble() : null, la.toDouble(), lo.toDouble(), ((r['alt'] as num?) ?? 0).toDouble(), ((r['hagl'] as num?) ?? 0).toDouble());
      }
      if (pla is num && plo is num) {
        if (pt.isNotEmpty && ts - seenTo(pt.last) > _flightGap) pt.clear();
        _onEnd(pt, ts, pla.toDouble(), plo.toDouble());
      }
      // where the phone's own board first heard this flight from
      final h = r['heard'];
      if (s['heard'] == null && h is List && h.length >= 3 && h.every((x) => x is num)) s['heard'] = [for (final x in h) (x as num).toDouble()];
    }
    final tr = s['track'] as List<List<double>>; // (a new list once a fix went in among the others)
    if (tr.isNotEmpty) s['fix_last'] = seenTo(tr.last);
  }

  /// A drone the app shows with more of this flight than the phone's log gives back (the app was
  /// given it whole: a home dashboard's, a test's): its flight goes on from that.
  void _seedFlight(Map<String, dynamic> s, String mac, double now) {
    final d = m.drones[mac];
    if (d == null) return;
    for (final k in const ['track', 'ptrack']) {
      final from = d.raw[k], to = s[k] as List<List<double>>;
      if (from is! List || from.length <= to.length) continue;
      // points with their times ([t, lat, lon, ...]), never bare places
      final pts = [
        for (final p in from)
          if (p is List && p.length >= 3 && p.every((x) => x is num) && (p[0] as num) > 1e6) [for (final x in p) (x as num).toDouble()],
      ]..sort((a, b) => a[0].compareTo(b[0]));
      if (pts.length <= to.length || now - pts.last[0] > _flightGap) continue;
      to
        ..clear()
        ..addAll(pts);
      _reflag(to);
      _thin(to);
    }
    final f = d.raw['first'];
    if (f is num && f < (s['first'] as num)) s['first'] = f.toDouble();
  }

  /// The points of a track placed by when their fix came, not by the drone's own time: one the
  /// drone's time of it, come after, puts in its place ([_placeFix]).
  static final _untimed = Expando<bool>('untimed');

  /// A report's fix ([lat], [lon], [alt], [hagl]) on its drone's track ([s]'s), in its place by
  /// the drone's own time ([fts] seconds after the UTC hour: [ridFixTime]) while that agrees with
  /// the phone's clock ([now]); a fix without one, or from a drone whose clock is out, as it comes
  /// ([_untimedFix]). What it is to the track ([_fixNew], [_fixHold], [_fixLate] or [_fixSame]),
  /// and the time it was put at (null: as it came).
  (int, double?) _placeFix(Map<String, dynamic> s, double now, double? fts, double lat, double lon, double alt, double hagl) {
    double? t;
    if (fts != null) {
      final ft = ridFixTime(fts, now);
      if (ft >= now - _lateS && ft <= now + _aheadS) {
        t = ft;
        s['clock_at'] = now;
      } else if (now - ((s['clock_at'] as num?) ?? -1e9) < _clockHoldS) {
        return (_fixSame, null);
      }
    }
    return (_placeAt(s, now, t, lat, lon, alt, hagl), t);
  }

  /// [_placeFix]'s fix at its time [t] (null: none, as it comes at [now]), as a report brings it
  /// or the drone's log gives it back ([_restoreFlight]). The stretch to a point the drone reached
  /// [droneUnseenS] or more after it was last seen is marked ([_flag]), whichever order the fixes
  /// came in.
  int _placeAt(Map<String, dynamic> s, double now, double? t, double lat, double lon, double alt, double hagl) {
    var tr = s['track'] as List<List<double>>;
    if (t == null) return _untimedFix(s, tr, now, lat, lon, alt, hagl);
    // newer than any fix with a time so far: what it says of the drone is the latest word, even
    // where a fix without a time (stamped when it came) has the drone seen past it already
    final newest = t > ((s['fix_t'] as num?) ?? double.negativeInfinity);
    // after every point up to its time
    var i = tr.length;
    while (i > 0 && tr[i - 1][0] > t) {
      i--;
    }
    bool at(int k) => samePlace(tr[k][1], tr[k][2], lat, lon);
    // the same fix again (another node's, another radio's, a node's that holds it): at its time
    for (var k = i - 1; k >= 0 && t - tr[k][0] <= _sameFixS; k--) {
      if (at(k)) return _fixSame;
    }
    for (var k = i; k < tr.length && tr[k][0] - t <= _sameFixS; k++) {
      if (at(k)) return _fixSame;
    }
    // that fix come first without its time (a board whose C5 sends none): put at its own. The
    // track changed within, not on its end, is a new list: the maps keep a track's lines while
    // the list, its length and its last point stay the same (live_drones.dart).
    int? u;
    for (var k = i - 1; u == null && k >= 0 && t - tr[k][0] <= _noTimeS; k--) {
      if (_untimed[tr[k]] == true && at(k)) u = k;
    }
    for (var k = i; u == null && k < tr.length && tr[k][0] - t <= _noTimeS; k++) {
      if (_untimed[tr[k]] == true && at(k)) u = k;
    }
    if (u != null) {
      s['track'] = tr = List.of(tr);
      final q = tr.removeAt(u), held = seenTo(q);
      _untimed[q] = null;
      q[0] = t;
      heldTo[q] = held > t ? held : null;
      var j = tr.length;
      while (j > 0 && tr[j - 1][0] > t) {
        j--;
      }
      tr.insert(j, q);
      _reflag(tr);
      if (j < tr.length - 1) return _fixLate;
      if (newest) s['fix_t'] = t;
      return _fixHold;
    }
    // a new flight after a pause past a flight's gap, heard from where the phone is then
    if (i == tr.length && tr.isNotEmpty && t - seenTo(tr.last) > _flightGap) {
      tr.clear();
      s.remove('heard');
      i = 0;
    }
    final end = i == tr.length;
    if (end && newest) s['fix_t'] = t;
    // the drone where it was before: seen there until then
    if (i > 0 && at(i - 1)) {
      final p = tr[i - 1];
      if (end && newest) {
        if (t > seenTo(p)) heldTo[p] = t;
        return _fixHold;
      }
      if (t <= seenTo(p)) return _fixSame;
      if (!end) s['track'] = tr = List.of(tr);
      heldTo[p] = t;
      if (!end) _flag(tr, i);
      return end ? _fixHold : _fixLate;
    }
    if (!end) s['track'] = tr = List.of(tr);
    tr.insert(i, [t, lat, lon, alt, hagl]);
    _flag(tr, i);
    if (!end) _flag(tr, i + 1);
    _thin(tr);
    return end ? _fixNew : _fixLate;
  }

  /// A fix with no time of its own ([_placeFix]) on its drone's track ([tr], [s]'s), as it comes
  /// ([now]): the place of the track's last point is the drone still there; the place of an
  /// earlier point of the last [_lateS] is a fix the track has, said again (a node that holds it,
  /// a slow path); else a new point on the end, never before the last one (a drone's clock may
  /// run a little ahead of the phone's).
  int _untimedFix(Map<String, dynamic> s, List<List<double>> tr, double now, double lat, double lon, double alt, double hagl) {
    if (tr.isNotEmpty && now - seenTo(tr.last) > _flightGap) {
      tr.clear();
      s.remove('heard'); // the next flight is heard from where the phone is then
    }
    if (tr.isNotEmpty) {
      final last = tr.last;
      if (samePlace(last[1], last[2], lat, lon)) {
        if (now > seenTo(last)) heldTo[last] = now;
        return _fixHold;
      }
      for (var k = tr.length - 2; k >= 0 && now - tr[k][0] <= _lateS; k--) {
        if (samePlace(tr[k][1], tr[k][2], lat, lon)) return _fixSame;
      }
    }
    final p = _onEnd(tr, tr.isEmpty ? now : math.max(now, tr.last[0]), lat, lon, alt, hagl)!;
    _untimed[p] = true;
    return _fixNew;
  }

  /// Whether a report's pilot position ([plat], [plon]) is news to its drone ([s]); news goes on
  /// the pilot's track ([_onEnd], at [now]). With the time of the System message it came in
  /// ([sts], Unix seconds): news unless older than the one shown. Without one: news unless [who]
  /// (a node, by the address it heard the drone on; else the source) says again the place it
  /// said last while the pilot shown has moved on from it (a node that missed the drone's newer
  /// System messages and holds an old one), or says first a place the pilot has left (one on the
  /// pilot's track before its last).
  bool _pilotNews(Map<String, dynamic> s, String who, double plat, double plon, double? sts, double now) {
    final by = (s['pby'] ??= <String, List<double>>{}) as Map<String, List<double>>;
    final said = by[who];
    by[who] = [plat, plon];
    final pt = s['ptrack'] as List<List<double>>;
    // a time far from the phone's clock (a drone's clock never set) says nothing of the order
    double? near(Object? v) => v is num && (v - now).abs() < _stsNearS ? v.toDouble() : null;
    final t = near(sts), shown = near(s['sts']);
    final pl = s['plat'], pn = s['plon'];
    final moved = pl is double && pn is double && !samePlace(pl, pn, plat, plon);
    if (t != null) {
      if (shown != null && t < shown) return false;
    } else if (moved) {
      if (said != null && samePlace(said[0], said[1], plat, plon)) return false;
      if (said == null) {
        for (var k = pt.length - 2; k >= 0; k--) {
          if (samePlace(pt[k][1], pt[k][2], plat, plon)) return false;
        }
      }
    }
    if (pt.isNotEmpty && now - seenTo(pt.last) > _flightGap) pt.clear();
    _onEnd(pt, now, plat, plon);
    return true;
  }

  /// [lat], [lon] at [t] on the end of a track ([tr]: a drone's, its height [alt] and [hagl]
  /// with each point; or its pilot's): at its last point's place, the drone (or pilot) still
  /// there, seen until [t] ([heldTo]); else a new point, the stretch to it marked when reached
  /// unseen ([_flag]). The new point, or null for none.
  static List<double>? _onEnd(List<List<double>> tr, double t, double lat, double lon, [double? alt, double? hagl]) {
    if (tr.isNotEmpty) {
      final last = tr.last;
      if (samePlace(last[1], last[2], lat, lon)) {
        if (t > seenTo(last)) heldTo[last] = t;
        return null;
      }
    }
    final p = [t, lat, lon, if (alt != null || hagl != null) ...[alt ?? 0, hagl ?? 0]];
    tr.add(p);
    _flag(tr, tr.length - 1);
    _thin(tr);
    return p;
  }

  /// [tr] (a drone's track or its pilot's) once past [_trackMax] points, thinned to three
  /// quarters of it in place (the drone's record on the map has the very same list) instead of
  /// losing the start of the flight: its newest [_wholeS] whole, of the older points every other
  /// one, oldest first, and again as needed ([thinPath]); its first point and its last stay, and
  /// so does a stretch reached unseen, its end and the point before it. The whole flight stays,
  /// finer the newer, and every stretch drawn solid or dotted as it was.
  static void _thin(List<List<double>> tr) {
    if (tr.length <= _trackMax) return;
    final n = tr.length, recent = tr.last[0] - _wholeS;
    bool unseen(int i) => i < n && tr[i].length > 5 && tr[i][5] == 1;
    final keep = thinPath(n, _trackMax * 3 ~/ 4, (i) => i == 0 || i == n - 1 || unseen(i) || unseen(i + 1) || tr[i][0] >= recent, [
      (items: List.generate(n, (i) => i), from: (i) => tr[i][0], to: (i) => seenTo(tr[i])),
    ], droneUnseenS);
    for (var j = 0; j < keep.length; j++) {
      tr[j] = tr[keep[j]];
    }
    tr.length = keep.length;
    // more than all that leaves (never a real flight's): the oldest after the first go
    if (tr.length > _trackMax) {
      tr.removeRange(1, tr.length - _trackMax + 1);
      _flag(tr, 1);
    }
  }

  /// [tr]'s point [i] marked as reached unseen (a sixth number, 1: the maps dot the stretch to
  /// it, nobody saw it flown) when it came [droneUnseenS] or more after the drone was last seen
  /// before it ([seenTo]), else not; a track's first point never is.
  static void _flag(List<List<double>> tr, int i) {
    final p = tr[i];
    final unseen = i > 0 && p[0] - seenTo(tr[i - 1]) >= droneUnseenS;
    if (unseen == (p.length > 5 && p[5] == 1)) return;
    if (unseen) {
      while (p.length < 5) {
        p.add(0.0);
      }
      p.add(1.0);
    } else {
      p.length = 5;
    }
  }

  /// Every point of [tr] marked ([_flag]).
  static void _reflag(List<List<double>> tr) {
    for (var i = 0; i < tr.length; i++) {
      _flag(tr, i);
    }
  }

  /// The MAC a drone report from [mac] is kept under: the drone's own address when [mac] is
  /// linked to one; or, once its ID ([id], type [idt]) names an aircraft already known under
  /// another address (heard live or in the phone's drone log), the two become one drone, kept
  /// under the address heard first, the other linked to it (drone_links.dart). Else [mac].
  String droneHomeFor(String mac, String id, Object? idt, String src, double now) {
    mac = mac.toUpperCase();
    final home = store.droneHome(mac);
    if (home != mac || !idNamesOne(id, idt)) return home;
    String? other;
    var otherFirst = double.infinity;
    void consider(String k, Map<String, dynamic> d) {
      if (k == mac || store.droneHome(k) != k || !sameAircraft(id, idt, _s(d['id']), d['idt'])) return;
      final f = ((d['first'] as num?) ?? now).toDouble();
      if (f < otherFirst) {
        other = k;
        otherFirst = f;
      }
    }

    for (final e in _drones.entries) {
      consider(e.key, e.value);
    }
    for (final e in store.droneLast.entries) {
      if (!_drones.containsKey(e.key)) consider(e.key, e.value);
    }
    final o = other;
    if (o == null) return mac;
    final mine = ((_drones[mac]?['first'] ?? store.droneLast[mac]?['first']) as num?)?.toDouble();
    if (mine != null && mine < otherFirst) {
      _foldDrone(mac, o, _s(_drones[o]?['src'] ?? store.droneLast[o]?['src']), now);
      return mac;
    }
    _foldDrone(o, mac, src, now);
    return o;
  }

  /// The drone kept under [gone] is [home] on another radio ([src]): its live state (track,
  /// pilot track, who heard it, where the phone first heard it) joins [home]'s, its reports
  /// and record go with it in the store, and the drone list keeps [home] alone.
  void _foldDrone(String home, String gone, String src, double now) {
    final g = _drones.remove(gone);
    if (g != null) {
      final h = _drones[home];
      if (h == null) {
        _drones[home] = _movedTo(g, home);
      } else {
        _mergeLive(h, g);
      }
    }
    store.foldDrone(home, gone, src: src, ts: now);
    _droneLinksIn();
    m.droneGone(gone, home);
  }

  /// A drone's live state kept under [home] now, its own address's radio [home]'s (the phone's
  /// log has it), not the one it was heard on.
  Map<String, dynamic> _movedTo(Map<String, dynamic> g, String home) {
    g['mac'] = home;
    final src = store.droneLast[home]?['src'];
    if (src != null && src != '') {
      g['src'] = src;
    } else {
      g.remove('src');
    }
    return g;
  }

  /// [g] (the same drone, another radio) into [h]: both tracks in time order, the nodes that
  /// heard each, the reports, the first and last heard, the first place the phone heard it from,
  /// the newer fix, and anything [h] has not said.
  static void _mergeLive(Map<String, dynamic> h, Map<String, dynamic> g) {
    List<List<double>> pts(Object? o) => [
      for (final p in (o as List? ?? const []))
        if (p is List<double>) p else [for (final x in p as List) (x as num).toDouble()],
    ];
    final tr = mergeTracks(pts(h['track']), pts(g['track']));
    final pt = mergeTracks(pts(h['ptrack']), pts(g['ptrack']));
    // the stretches reached unseen as the two together say; past the most a track keeps, thinned
    _reflag(tr);
    _reflag(pt);
    _thin(tr);
    _thin(pt);
    // what each node said of the pilot last (_pilotNews)
    final gb = g['pby'];
    if (gb is Map<String, List<double>>) {
      final hb = (h['pby'] ??= <String, List<double>>{}) as Map<String, List<double>>;
      gb.forEach((k, v) => hb.putIfAbsent(k, () => v));
    }
    final hn = h['nodes'] as Map<String, Map<String, dynamic>>;
    (g['nodes'] as Map<String, Map<String, dynamic>>).forEach((k, v) {
      final c = hn[k];
      if (c == null) {
        hn[k] = v;
      } else {
        c['n'] = ((c['n'] as num?) ?? 0) + ((v['n'] as num?) ?? 0);
        if (((v['last'] as num?) ?? 0) > ((c['last'] as num?) ?? 0)) {
          c['last'] = v['last'];
          c['rssi'] = v['rssi'];
        }
      }
    });
    final newer = ((g['fix_last'] as num?) ?? -1) > ((h['fix_last'] as num?) ?? -1);
    g.forEach((k, v) {
      if (v == null || v == '' || const {'mac', 'track', 'ptrack', 'nodes', 'reports', 'first', 'last', 'heard', 'src', 'pby'}.contains(k)) return;
      if (h[k] == null || h[k] == '' || (newer && _fixKeys.contains(k))) h[k] = v;
    });
    h['track'] = tr;
    h['ptrack'] = pt;
    h['reports'] = ((h['reports'] as num?) ?? 0).toInt() + ((g['reports'] as num?) ?? 0).toInt();
    if (((g['first'] as num?) ?? double.infinity) < ((h['first'] as num?) ?? double.infinity)) h['first'] = g['first'];
    if (((g['last'] as num?) ?? 0) > ((h['last'] as num?) ?? 0)) h['last'] = g['last'];
    final gh = g['heard'], hh = h['heard'];
    if (gh is List && gh.isNotEmpty && (hh is! List || hh.isEmpty || (gh[0] as num) < (hh[0] as num))) h['heard'] = gh;
    for (final k in const ['fix_last', 'clock_at', 'fix_t']) {
      if (((g[k] as num?) ?? -1) > ((h[k] as num?) ?? -1)) h[k] = g[k];
    }
  }

  /// The drones the phone's log kept apart under one aircraft's ID, folded (history from before
  /// the app kept a drone's radios together), and the links where the drone list reads them.
  void _droneLinksIn() {
    for (final (home, gone) in store.foldDronesByID()) {
      final g = _drones.remove(gone);
      if (g != null) {
        final h = _drones[home];
        if (h == null) {
          _drones[home] = _movedTo(g, home);
        } else {
          _mergeLive(h, g);
        }
      }
      m.droneGone(gone, home);
    }
    m.droneLinks
      ..clear()
      ..addAll({for (final e in store.droneLinks.entries) e.key: '${e.value['to']}'});
  }

  Map<String, dynamic> _dronePublic(Map<String, dynamic> s, double now) {
    final meta = store.droneMeta[s['mac']] ?? const {};
    final lat = s['lat'], lon = s['lon'], plat = s['plat'], plon = s['plon'];
    int? pd;
    if (lat is double && lon is double && plat is double && plon is double) pd = _hav(lat, lon, plat, plon).round();
    String label(List<String> t, Object? i) {
      final k = i is num ? i.toInt() : int.tryParse('$i');
      return k != null && k >= 0 && k < t.length ? t[k] : '';
    }

    return {
      ...Map.of(s)
        ..remove('nodes')
        ..remove('pby'),
      'links': _linksOf(s['mac'] as String),
      'ua_type': label(ridUaTypes, s['uat']),
      'status': label(ridStatuses, s['st']),
      'vendor': Lookup.I.vendor(s['mac'] as String) ?? '',
      'pilot_dist_m': pd,
      'alias': meta['alias'] ?? '',
      'tag': meta['tag'] ?? 'unknown',
      'notes': meta['notes'] ?? '',
      'live': now - (s['last'] as double) < droneLiveS,
    };
  }

  static double _hav(double a1, double o1, double a2, double o2) {
    const r = 6371000.0;
    final p1 = a1 * math.pi / 180, p2 = a2 * math.pi / 180, dp = (a2 - a1) * math.pi / 180, dl = (o2 - o1) * math.pi / 180;
    final h = math.sin(dp / 2) * math.sin(dp / 2) + math.cos(p1) * math.cos(p2) * math.sin(dl / 2) * math.sin(dl / 2);
    return 2 * r * math.asin(math.sqrt(h));
  }

  // ------------------------------------------------------------ the clock

  @visibleForTesting
  void tickForTest() => _second();

  void _second() {
    final now = _now();
    _linkGps();
    // The phone hears its board: the link open and its lines coming. Not hearing it (the
    // Recon carried out of reach, its link gone quiet) hears no node at all, and that is not
    // every node dropping off the mesh: none is aged off then, and once it hears again each
    // node has its whole timeout from then to be heard. (The user, 2026-11-25: away from the
    // phone for a while, the Recon linked again and the "dropped off" popups kept coming.)
    final hearing = link.open && c.link == Link.up;
    if (!hearing) {
      _hearAt = 0;
    } else if (_hearAt == 0) {
      _hearAt = now;
    }
    if (hearing) {
      // fleet.py tick: a node goes offline once it has been quiet past its timeout
      final homeQuiet = now - math.max(_homeSeen, _hearAt) > _homeTimeout;
      for (final n in _nodes.values) {
        if (!n.online) continue;
        final legacy = n.cfg['fmt'] != null || _s(n.cfg['fw']).isEmpty;
        final limit = n.id == selfId ? _homeTimeout : ((legacy || homeQuiet) ? _legacyStale : _nodeStale);
        if (now - math.max(n.lastSeen, _hearAt) > limit) _offlineNode(n);
      }
    }
    // A board that never sends its TLM: a Recon prints it only with its mesh on or its
    // feed set to always, and a fresh one has neither, so the link sat on connecting for
    // ever. Ask it to print (Recon: `feed always`, kept; a detector ignores the line).
    if (!link.open) {
      _openAt = 0;
      _feedSet = false;
    }
    if (link.open && _openAt == 0) _openAt = now;
    if (link.open && _openAt > 0 && now - _openAt > 6 && now - _lastTlm > 12 && now - _feedAsked > 30 && !(ExpFlags.fastUsbFlash && (staging || FwRun.I.running))) {
      _feedAsked = now;
      link.send('feed always');
    }
    if (c.link == Link.up && now - math.max(_lastLine, math.max(_lastTlm, _spokeAt)) > 15) {
      c.link = Link.connecting;
      c.lastError = 'no telemetry from the node for ${(now - _lastTlm).round()} s';
    }
    // triangulate what was heard in the last second
    for (final mac in _sightings.keys.toList()) {
      final per = _sightings[mac]!;
      if (per.values.every((v) => now - v.$2 > 2)) continue;
      if (!tri.due(mac, now)) continue;
      final f = tri.fix(mac, now);
      m.noteTriHeard(mac, [for (final n in (f['nodes'] as List? ?? const [])) '${(n as Map)['id']}'], now);
      if (f['ok'] == true || m.targets[mac]?.triOk == true) m.ingestTri(f, notify: false);
    }
    if (now.round() % 30 == 0) {
      _sightings.removeWhere((_, per) => per.values.every((v) => now - v.$2 > 600));
      _dedup.removeWhere((_, t) => now - t > 60);
      tri.forget(now);
      fetchStats();
    }
    // every 2 min, as the dashboard does: the home's status and everyone else's. Only while
    // it hears the board: asked with the link down, each said "the node is not connected" at
    // the bottom of the screen, two every 2 min while the phone was away from its Recon.
    if (hearing && selfId.isNotEmpty && timeNow().difference(_lastPoll).inSeconds >= 120) {
      _lastPoll = timeNow();
      nodeCmd(selfId, 'status');
      nodeCmd('all', 'status');
    }
    _pump();
    _pushFleet();
    m.pruneTargets();
  }

  // A mesh link travels with the phone: it stands where the phone's GPS says (fresh fixes
  // only; with none it has no place rather than an old one).
  bool _gpsForLink = false;
  (double, double)? _linkPos(String id) {
    if (id != selfId || c.device != 'meshlink') return null;
    final f = Wardrive.I.fix;
    if (f == null || clockNow() - Wardrive.I.fixTs > 30) return null;
    return (f.lat, f.lon);
  }

  void _linkGps() {
    final want = c.device == 'meshlink' && link.open;
    if (want == _gpsForLink) return;
    _gpsForLink = want;
    Wardrive.I.watchGps(want);
  }

  void _pushFleet() {
    final now = _now();
    m.ingestFleet(src: label, {
      'ts': now,
      // only a board that is the home (or speaks for it) says how the home is: a remote on
      // the link knows nothing of it, and must not call it down over the dashboard's word
      if (_selfHub) 'home': {..._home, 'alive': now - _homeSeen < _homeTimeout},
      'nodes': [
        for (final n in _nodes.values)
          {
            'id': n.id,
            'alias': store.nodes[n.id]?['alias'] ?? '',
            'role': n.role,
            'online': n.online,
            'is_home': n.id == homeId,
            'rssi': n.rssi,
            'age': n.lastSeen == 0 ? 1e9 : now - n.lastSeen,
            'since': n.since,
            'color': store.nodes[n.id]?['color'],
            'filters_fresh': null,
            'cfg': n.cfg,
            'ota': n.ota,
            'tlm': n.tlm,
            'lat': _linkPos(n.id)?.$1 ?? store.nodes[n.id]?['lat'],
            'lon': _linkPos(n.id)?.$2 ?? store.nodes[n.id]?['lon'],
            'notes': store.nodes[n.id]?['notes'] ?? '',
            'lost': store.nodes[n.id]?['lost'] == true,
            // a mesh sensor's facing, set from its card on the map (degrees from true north)
            'aim': store.nodes[n.id]?['aim'],
          },
      ],
    }, notify: false);
    m.changed();
  }

  // ------------------------------------------------------------ commands (commands.py)

  /// The console lines for an op, and the reply that settles it.
  _Job? _plan(String id, String op, Map<String, dynamic> a) {
    final local = selfId.isNotEmpty && id == selfId;
    final selfHome = local && homeId == selfId;
    final tgt = id;
    int b(Object? v) => (v == true || v == 1) ? 1 : 0;
    String one(String l, String r) => local ? l : r;
    switch (op) {
      case 'status':
        return _Job([one('status', 'rstatus $tgt')], local ? 'RST' : 'CMD', 'status');
      case 'audio':
        // the boot sound (power-on fanfare, ready jingle) only when it is being set
        final bs = a['boot'] == null ? '' : ' ${b(a['boot'])}';
        return _Job([one('audio ${b(a['buzzer'])} ${b(a['led'])}$bs', 'raudio $tgt ${b(a['buzzer'])} ${b(a['led'])}$bs')], local ? 'OK' : 'CMD', 'audio');
      case 'identify':
        final s = ((a['secs'] as num?)?.toInt() ?? 10).clamp(1, 120);
        return _Job([one('ident $s', 'rident $tgt $s 3')], local ? 'OK' : 'CMD', 'identify');
      case 'locate':
        final md = (a['mode'] as num?)?.toInt() ?? 0;
        return _Job([one('locate $md', 'rlocate $tgt $md')], local ? 'OK' : 'CMD', 'locate');
      case 'reboot':
        return _Job([one('reboot', 'rreboot $tgt')], local ? 'OK' : 'CMD', 'reboot');
      case 'count_clear':
        // the link counters on the Fleet card (TLM rx, tx, txf and why) back to 0 from now, no
        // restart (rb_mesh.cpp meshcount clear, then a TLM at once): the board on the link's own
        if (!local) throw _PlanError("the link counters are the board's on the phone's link");
        return _Job(['meshcount clear'], 'OK', 'clear the link counters', silent: true);
      case 'preset':
        final n = _s(a['name']);
        if (!presetNames.contains(n)) return null;
        return _Job([one('preset $n', 'rpreset $tgt $n')], local ? 'OK' : 'CMD', 'preset $n');
      case 'place':
        // a mesh sensor keeps its own place and facing (sensor-node, sense_core.h): its console
        // line here, or over the mesh as a mode verb line to it (rblue); the facing left out keeps its own
        double? d(Object? x) => x is num && x.isFinite ? x.toDouble() : null;
        final w = sensePlaceLine(d(a['lat']), d(a['lon']), aim: d(a['aim']), withAim: a.containsKey('aim'));
        return _Job([one(w, 'rblue $tgt $w')], local ? 'OK' : 'CMD', 'place', silent: a['quiet'] == true);
      case 'gate':
        // a mesh sensor's gate on someone there (sensor-node mr60_core.h): within m metres (6 all it
        // sees), after s seconds; kept on it, said back in its cfg frame
        final gm = (a['m'] as num?)?.toDouble(), gs = (a['s'] as num?)?.toDouble();
        if (gm == null || gs == null || !(gm >= 0.5 && gm <= 6) || !(gs >= 0 && gs <= 30)) return null;
        final gl = 'gate ${gm.toStringAsFixed(1)} ${gs.toStringAsFixed(1)}';
        return _Job([one(gl, 'rblue $tgt $gl')], local ? 'OK' : 'CMD', 'someone there');
      case 'alias':
        final v = _s(a['alias']).replaceAll(RegExp(r'["\\]'), '');
        final w = v.isEmpty ? '-' : (v.length > 32 ? v.substring(0, 32) : v);
        return _Job([one('nodealias $w', 'ralias $tgt $w')], local ? 'OK' : 'CMD', 'name');
      case 'wardrive':
        final words = <String>[
          if (a['on'] != null) (a['on'] == true ? 'on' : 'off'),
          if (a['raw'] != null) (a['raw'] == true ? 'raw on' : 'raw off'),
          if (a['ch'] != null) 'ch ${a['ch']}',
        ];
        if (words.isEmpty) return null;
        return _Job([for (final w in words) one('wd $w', 'rwd $tgt $w')], local ? 'OK' : 'CMD', 'wardrive');
      case 'filters_get':
        return _Job([one('filters', 'rfilters $tgt')], local ? 'RFL' : 'CMD', 'signatures');
      case 'rechan':
        final ch = (a['ch'] as num?)?.toInt() ?? 0;
        if (ch < 1 || ch > 11) return null;
        return _Job(['meshrechan $ch'], 'OK', 'channel $ch');
      case 'meshpush':
        return _Job(['meshpush'], 'CMD', 'signature push');
      case 'filters_set' || 'filters_add' || 'filters_del':
        // the filter transfer (commands.py): mfbegin|mfadd|mfdel <self|id>, mfdata <hex>..., mfend
        final fs = [for (final f in (a['filters'] as List? ?? const [])) (f as Map).cast<String, dynamic>()];
        final buf = encodeFilters(fs);
        if (buf.isEmpty || buf.length > 4000) return null;
        final verb = {'filters_set': 'mfbegin', 'filters_add': 'mfadd', 'filters_del': 'mfdel'}[op]!;
        final hex = [
          for (var i = 0; i < buf.length; i += 96) buf.sublist(i, math.min(buf.length, i + 96)).map((x) => x.toRadixString(16).padLeft(2, '0')).join().toUpperCase(),
        ];
        final lines = ['$verb ${local ? 'self' : tgt}', for (final h in hex) 'mfdata $h', 'mfend'];
        final wants = [for (var i = 0; i < lines.length - 1; i++) 'OK', local ? 'OK' : 'CMD'];
        final silent = a['quiet'] == true;
        // a remote node's own answer settles it (it refuses outside its Detector); the board on
        // the link answers itself (ERR mfend: the Detector is not the running mode)
        return local
            ? _Job(lines, 'OK', '${fs.length} signatures', wants: wants, silent: silent)
            : _AckJob(lines, 'OK', '${fs.length} signatures', wants: wants, silent: silent, node: tgt.toUpperCase(), refused: op == 'filters_del' ? delRefused : filtersRefused);
      case 'raw':
        return _Job([_s(a['line'])], 'OK', _s(a['line']), silent: a['silent'] == true);
      case 'blue_mode':
        if (!local) throw _PlanError('mode switching is for the board on the phone\'s link');
        final mode = _s(a['mode']).trim();
        if (mode.isEmpty) return null;
        final cmd = 'blue $mode';
        assertSingleLineCmd(cmd);
        return _Job([cmd], 'OK_BLUE', 'mode $mode', silent: a['silent'] == true, customWait: const Duration(seconds: 6));
      case 'wipe':
        // erases the node's keys, settings, filters, logs and firmware: the caller echoes the target
        final want = id == 'all' ? 'WIPE ALL' : 'WIPE $id';
        if (_s(a['confirm']).trim().toUpperCase() != want) throw _PlanError('type "$want" to confirm');
        if (id == 'all') {
          // every remote first (one flood), then the home itself
          return _Job(['rwipe all WIPE', if (selfId.isNotEmpty) 'wipe NOW'], 'CMD', 'WIPE ALL', wants: ['CMD', if (selfId.isNotEmpty) 'WIPE']);
        }
        return _Job([one('wipe NOW', 'rwipe $tgt WIPE')], local ? 'WIPE' : 'CMD', 'WIPE $id');
      case 'deny':
        final ids = [
          for (final i in (a['ids'] as List? ?? const []))
            if (RegExp(r'^[0-9A-Fa-f]{6}$').hasMatch('$i')) '$i'.toUpperCase(),
        ];
        return _Job(['rdeny all ${ids.isEmpty ? '-' : ids.join(',')}'], 'CMD', 'lost-node list (${ids.length})');
      case 'fw_stage':
        // the board on the link: the home (it then sends it on), or any board updating itself
        if (!local) throw _PlanError('firmware is staged on the board on the phone\'s link');
        final img = a['image'];
        if (img is! List<int> || img.isEmpty) throw _PlanError('no firmware image to stage');
        final sha = _s(a['sha256']).isNotEmpty ? _s(a['sha256']).toLowerCase() : sha256Hex(img);
        final p = a['progress'], ph = a['phase'];
        return _FwStageJob(img, sha, p is void Function(int, int) ? p : null, ph is void Function(String) ? ph : null, usb: link is UsbLink);
      case 'fw_send':
        if (local || id == 'all') throw _PlanError('pick one remote node (the home updates itself with fw_self)');
        return _FwSendJob(tgt.toUpperCase(), 'firmware to ${m.nodeName(id)}');
      case 'fw_status':
        if (!local) throw _PlanError('fwstatus is for the board on the phone\'s link');
        return _FwStatusJob();
      case 'fw_self':
        if (!local) throw _PlanError('fw_self is for the board on the phone\'s link');
        return _Job(['fwself'], 'OK', selfHome ? 'install firmware on the home' : 'install firmware on ${m.nodeName(id)}');
      case 'fw_abort':
        return _Job(['fwabort'], 'OK', 'firmware abort');
      // the Recon's C5, through the Recon on the link (c5_ota.cpp): what its slots hold and which
      // runs, a slot booted by hand, and the staged C5 image written into its kind's slot
      case 'c5_status':
        if (!local) throw _PlanError("the C5 is the Recon's on the phone's link");
        return _Job(['c5'], 'C5', 'C5 status', silent: true);
      case 'c5_boot':
        if (!local) throw _PlanError("the C5 is the Recon's on the phone's link");
        final slot = a['slot'];
        if (slot is! int || slot < 0 || slot > 2) throw _PlanError('a C5 slot is 0, 1 or 2');
        return _Job(['c5boot $slot'], 'OK', 'the C5 to slot $slot', silent: true);
      case 'fw_c5':
        if (!local) throw _PlanError("the C5 is the Recon's on the phone's link");
        return _Job(['fwc5'], 'OK', "install the staged image on the Recon's C5");
    }
    return null;
  }

  @override
  Future<Map<String, dynamic>?> nodeCmd(String id, String op, [Map<String, dynamic>? args]) async => (await nodeRun(id, op, args)).r;

  /// [nodeCmd] with the reason it failed: (reply, null) or (null, why).
  Future<({Map<String, dynamic>? r, String? err})> nodeRun(String id, String op, [Map<String, dynamic>? args]) async {
    if (!link.open) {
      m.toast('the node is not connected');
      return (r: null, err: 'the node is not connected');
    }
    if (op == 'fw_install') {
      const e = 'the firmware library is on the dashboard: over USB, pick a .bin in Firmware';
      m.toast(e);
      return (r: null, err: e);
    }
    final _Job? j;
    try {
      j = _plan(id, op, args ?? const {});
    } on _PlanError catch (e) {
      m.toast(e.msg);
      return (r: null, err: e.msg);
    }
    if (j == null) {
      m.toast("the node can't do $op");
      return (r: null, err: "the node can't do $op");
    }
    // an abort goes ahead of anything waiting
    if (op == 'fw_abort') {
      _q.insert(0, j);
    } else {
      _q.add(j);
    }
    _pump();
    return j.done.future;
  }

  /// The board on the link made the fleet's home ([home]) or a remote again, on the channel
  /// it is on, so the fleet stays with it: `mesh 1 home|remote <ch>`, then a restart to take
  /// it. Null when it went; else why not.
  Future<String?> setSelfRole({required bool home}) async {
    if (selfId.isEmpty) return 'the board on the link has not said which node it is yet';
    final ch = selfChannel(m.nodes.values, selfId, m.home);
    if (ch == null) return 'its mesh channel is not known yet: read its status first';
    final r = await nodeRun(selfId, 'raw', {'line': 'mesh 1 ${home ? 'home' : 'remote'} $ch'});
    if (r.r == null) return r.err ?? 'no answer';
    final b = await nodeRun(selfId, 'reboot');
    return b.r == null ? (b.err ?? 'it did not restart') : null;
  }

  /// Stops a firmware transfer: the staging upload in flight (if any), a fwsend waiting on
  /// its answer, and the board's send.
  Future<Map<String, dynamic>?> fwAbort() {
    _q.removeWhere((j) {
      if (j is! _FwStageJob && j is! _FwSendJob) return false;
      j.done.complete((r: null, err: 'aborted'));
      return true;
    });
    if (_job is _FwStageJob || _job is _FwSendJob) _settle(null, 'aborted');
    link.suppressWatchdog = staging;
    return nodeCmd(selfId, 'fw_abort');
  }

  /// True while a firmware image is going to the home.
  bool get staging => _job is _FwStageJob || _q.any((j) => j is _FwStageJob);

  void _pump() {
    link.suppressWatchdog = staging || (ExpFlags.fastUsbFlash && FwRun.I.running);
    final j = _job;
    if (j != null) {
      if (_jobWatch.elapsed + _jobBackoff < j.wait) return;
      _apply(j.timeout());
      return;
    }
    if (_q.isEmpty) return;
    final n = _job = _q.removeAt(0);
    link.suppressWatchdog = staging || (ExpFlags.fastUsbFlash && FwRun.I.running);
    _send(n.first());
  }

  void _send(String line) {
    final j = _job!;
    j.sent = line;
    _jobBackoff = Duration.zero;
    _jobWatch..reset()..start();
    // its timeout to the moment (the clock's tick is a second), a little after it is due
    _jobTimer?.cancel();
    _jobTimer = Timer(j.wait + const Duration(milliseconds: 5), _pump);
    if (j is _ConfirmJob && !j.suppressEcho) {
      console.add(line, src: 'phone');
    }
    unawaited(
      Future<void>.sync(() => link.send(line)).catchError((_) {
        if (identical(_job, j)) _settle(null, 'Could not send command to board');
      }),
    );
  }

  void _reply(String l) {
    final j = _job;
    if (j == null) return;
    final st = j.reply(l);
    if (st != null) _apply(st);
  }

  void _apply(_Step st) {
    if (st.later) {
      // the same line in a moment (the job keeps the console meanwhile): its wait runs from then
      final j = _job, line = st.line!;
      _jobBackoff = -notNowGap;
      _jobWatch..reset()..start();
      _jobTimer?.cancel();
      _jobTimer = Timer(notNowGap, () {
        if (identical(_job, j)) _send(line);
      });
      return;
    }
    if (st.line != null) return _send(st.line!);
    if (st.waiting) {
      // waits on from now, for as long as the job now waits
      _jobBackoff = Duration.zero;
      _jobWatch..reset()..start();
      _jobTimer?.cancel();
      _jobTimer = Timer(_job!.wait + const Duration(milliseconds: 5), _pump);
      return;
    }
    _settle(st.result, st.error);
  }

  void _settle(Map<String, dynamic>? r, String? err) {
    final j = _job;
    if (j == null) return;
    _job = null;
    _jobTimer?.cancel();
    _jobWatch.stop();
    link.suppressWatchdog = staging || (ExpFlags.fastUsbFlash && FwRun.I.running);
    if (err != null && !j.quiet) m.toast('${j.label}: $err');
    if (r != null && !j.quiet) m.toast('${j.label} sent');
    j.done.complete((r: r, err: err));
    _pump();
  }

  // ------------------------------------------------------------ fleet records (the node page)

  /// Report a node lost (or found): every node gets the new lost-node list (`rdeny all`).
  Future<Map<String, dynamic>?> setLost(String id, bool lost, {String note = ''}) {
    final n = store.nodes.putIfAbsent(id, () => {});
    if (lost) {
      n['lost'] = true;
      n['lost_note'] = note;
    } else {
      n.remove('lost');
      n.remove('lost_note');
    }
    store.dirty();
    _pushFleet();
    return nodeCmd('all', 'deny', {'ids': lostIds});
  }

  List<String> get lostIds => [
    for (final e in store.nodes.entries)
      if (e.value['lost'] == true) e.key,
  ]..sort();

  /// Forgets an offline node: off the fleet list and the map (its detections stay).
  bool forget(String id) {
    final n = _nodes[id];
    if (n != null && n.online) return false;
    _nodes.remove(id);
    store.nodes.remove(id);
    store.filters.remove(id);
    store.dirty();
    _pushFleet();
    return true;
  }

  /// Moves a node on the map without a toast (a phone carrying it, every 2 s).
  void place(String id, double lat, double lon) => _place(id, lat, lon);

  // ------------------------------------------------------------ the views' reads

  @override
  Future<void> fetchState() async {
    await store.load();
    if (SteadyClock.I.car) store.toPast(_now());
    _droneLinksIn();
    m.ingestAliases({for (final e in store.aliases.entries) e.key: e.value}, fromDash: false);
    m.ingestGroups({'group_of': store.groupOf()});
    m.ingestMarks({'marks': store.marks});
    m.droneTags = droneTags;
    if (m.dets.isEmpty) {
      m.ingestState({
        'mode': 'usb',
        'recent': [for (final d in store.dets.reversed.take(300)) d],
      });
    }
    await fetchStats();
    await fetchDroneWindow();
  }

  @override
  Future<void> fetchStats() async {
    m.stats = store.stats(_now());
    m.hourly = store.hourly(_now());
    m.changed();
  }

  @override
  Future<void> fetchDroneWindow() async {
    final now = _now();
    final w = m.droneWindow;
    final since = w.hours > 0 ? now - w.hours * 3600 : (w.hours == 0 ? w.since : 0.0);
    final until = w.hours == 0 ? w.until : double.infinity;
    for (final e in store.droneLast.entries) {
      final last = (e.value['last'] as num?)?.toDouble() ?? 0;
      if (last < since || last > until) continue;
      final live = _drones[e.key];
      m.ingestDrone(live != null ? _dronePublic(live, now) : {...e.value, 'mac': e.key, ...?store.droneMeta[e.key], 'links': _linksOf(e.key), 'live': false}, notify: false);
    }
    m.droneTags = droneTags;
    m.changed();
  }

  /// Forgets the drone [mac] is (a long press on it, export.dart deleteDetection): its live
  /// state and its log. Returns its addresses (its own and its other radios'), whose
  /// detections go with it.
  Set<String> forgetDrone(String mac) {
    final home = store.droneHome(mac);
    final macs = {home, mac.toUpperCase(), for (final (lm, _) in store.droneLinksOf(home)) lm};
    for (final x in macs) {
      _drones.remove(x);
    }
    store.forgetDrone(home);
    return macs;
  }

  /// One drone's record from the phone's drone log, as [fetchDroneWindow] loads it (its last
  /// report, its name, tag and notes), or null: for the page of a drone older than the window,
  /// which stays out of the window (the map and the Drones tab draw what the window holds).
  Map<String, dynamic>? droneRecord(String mac) {
    final k = store.droneHome(mac);
    final last = store.droneLast[k];
    return last == null ? null : {...last, 'mac': k, ...?store.droneMeta[k], 'links': _linksOf(k), 'live': false};
  }

  /// A drone's other addresses as its record carries them ([Drone.links]).
  List<Map<String, String>> _linksOf(String home) => [
    for (final (lm, ls) in store.droneLinksOf(home)) {'mac': lm, 'src': ls},
  ];

  @override
  Future<List<Flight>> flights(String mac) async {
    final rows = store.droneReports[store.droneHome(mac)] ?? const [];
    final groups = <List<Map<String, dynamic>>>[];
    var cur = <Map<String, dynamic>>[];
    for (final r in rows) {
      if (cur.isNotEmpty) {
        final gap = (r['ts'] as num) - (cur.last['ts'] as num);
        final aloft = ((r['hagl'] as num?) ?? 0) > _flightAirM && ((cur.last['hagl'] as num?) ?? 0) > _flightAirM;
        if (gap > (aloft ? _flightAirGap : _flightGap)) {
          groups.add(cur);
          cur = [];
        }
      }
      cur.add(r);
    }
    if (cur.isNotEmpty) groups.add(cur);
    final out = <Flight>[];
    for (final g in groups.reversed.take(10)) {
      // its path in the order the drone flew it: each fix at its own time where the log keeps
      // one (a fix that came late among the others), else when it came
      final tr = [
        for (var i = 0; i < g.length; i++)
          if (g[i]['lat'] is num && g[i]['lon'] is num) [((g[i]['ft'] ?? g[i]['ts']) as num).toDouble(), (g[i]['lat'] as num).toDouble(), (g[i]['lon'] as num).toDouble(), i.toDouble()],
      ]..sort((a, b) => a[0] != b[0] ? a[0].compareTo(b[0]) : a[3].compareTo(b[3]));
      final pt = [
        for (final r in g)
          if (r['plat'] is num && r['plon'] is num) [(r['ts'] as num).toDouble(), (r['plat'] as num).toDouble(), (r['plon'] as num).toDouble()],
      ];
      var dist = 0.0;
      for (var i = 1; i < tr.length; i++) {
        dist += _hav(tr[i - 1][1], tr[i - 1][2], tr[i][1], tr[i][2]);
      }
      double? pmax;
      if (pt.isNotEmpty) {
        for (final t in tr) {
          pmax = math.max(pmax ?? 0, _hav(pt.first[1], pt.first[2], t[1], t[2]));
        }
      }
      double? mx(String k) {
        final v = [
          for (final r in g)
            if (r[k] is num) (r[k] as num).toDouble(),
        ];
        return v.isEmpty ? null : v.reduce(math.max);
      }

      final hagl = mx('hagl');
      out.add(
        Flight({
          'start': g.first['ts'],
          'end': g.last['ts'],
          'reports': g.length,
          'max_hagl': hagl ?? mx('alt'),
          'agl': hagl != null,
          'max_spd': mx('spd'),
          'dist_m': dist.round(),
          'pilot_max_m': pmax?.round(),
          'pilot': pt.isEmpty ? null : [pt.first[1], pt.first[2]],
          'track': [
            for (final t in tr) [t[1], t[2]],
          ],
          'ptrack': [
            for (final t in pt) [t[1], t[2]],
          ],
        }),
      );
    }
    return out;
  }

  @override
  Future<Map<String, dynamic>?> device(String mac) async {
    mac = mac.toUpperCase();
    final d = await store.deviceOf(mac); // memory, else the database
    if (d == null) return null;
    // the Feed's wide rows read the same (dev_intel.dart)
    final di = DevIntel.record(mac, d);
    final g = store.groupFor(mac);
    return {
      'rows': di.rows(m.nodeName),
      'companions': store.companions(mac),
      'groups': [
        for (final x in store.groups) {'id': x['id'], 'name': x['name'], 'n': (x['members'] as List).length},
      ],
      'group': g == null ? null : {'id': g['id'], 'name': g['name']},
      'alias': store.aliases[mac] ?? '',
      'notes': store.notes[mac] ?? '',
      'name': di.firstName,
    };
  }

  @override
  Future<Map<String, dynamic>?> history({String q = '', String dom = '', int limit = 300, String src = 'det'}) async {
    // every stored device (the database's too), a device only wardriven (kept from the
    // dashboard, mirror.dart) apart from the detections
    final (rows, total) = await store.devicesWhere(q: q, dom: dom, src: src, limit: limit, vendor: Lookup.I.vendor);
    return {
      'rows': [
        for (final e in rows)
          {
            'mac': e.key,
            'dom': e.value['dom'],
            'type': e.value['type'],
            'name': e.value['name'],
            'descr': e.value['descr'],
            'last': e.value['last'],
            'hits': e.value['hits'],
            'best': e.value['best'],
            'nodes': (e.value['nodes'] as Map? ?? const {}).keys.toList(),
            if (e.value['wd'] == true) 'wd': e.value['dom'],
          },
      ],
      'total': total,
    };
  }

  // ------------------------------------------------------------ the views' writes

  @override
  Future<void> setAlias(String mac, String alias) async {
    mac = mac.toUpperCase();
    store.aliases[mac] = alias; // '' = cleared on purpose (the dashboard's name does not come back)
    store.dirty();
    m.ingestAliases({for (final e in store.aliases.entries) e.key: e.value}, fromDash: false);
    m.toast(alias.isEmpty ? 'name cleared' : 'named $alias');
  }

  @override
  Future<void> setNotes(String mac, String notes) async {
    store.notes[mac.toUpperCase()] = notes;
    store.dirty();
    m.toast('notes saved');
  }

  @override
  Future<void> groupAdd(int id, String mac) async {
    store.groupMove(mac.toUpperCase(), id);
    m.ingestGroups({'group_of': store.groupOf()});
    m.toast('added to group');
  }

  @override
  Future<void> groupRemove(int id, String mac) async {
    store.groupMove(mac.toUpperCase(), null);
    m.ingestGroups({'group_of': store.groupOf()});
    m.toast('taken out of group');
  }

  @override
  Future<void> groupNew(String name, String mac) async {
    final id = store.groupCreate(name, timeNow().millisecond % 360);
    store.groupMove(mac.toUpperCase(), id);
    m.ingestGroups({'group_of': store.groupOf()});
    m.toast('group $name made');
  }

  @override
  Future<void> droneMeta(String mac, Map<String, dynamic> body) async {
    mac = store.droneHome(mac);
    final d = store.droneMeta.putIfAbsent(mac, () => {});
    for (final k in const ['alias', 'tag', 'notes']) {
      if (body.containsKey(k)) d[k] = body[k];
    }
    store.dirty();
    m.ingestDrone({'mac': mac, ...d, 'meta': true});
    m.toast('saved');
  }

  @override
  Future<void> nodeSet(String id, Map<String, dynamic> body) async {
    final n = store.nodes.putIfAbsent(id, () => {});
    for (final k in const ['alias', 'color', 'lat', 'lon', 'notes', 'aim']) {
      if (!body.containsKey(k)) continue;
      n[k] = body[k]; // null = cleared on purpose (sync.dart)
    }
    store.dirty();
    // a name goes onto the node too, so the mesh and the Tab5 show it
    if (body['alias'] is String) nodeCmd(id, 'alias', {'alias': body['alias']});
    // a mesh sensor keeps its own place and facing, so every app shows the same cone ([_senseCfg])
    final sensor = m.nodes[id]?.isSensor == true || m.sensors.containsKey(id);
    if (sensor && (body.containsKey('lat') || body.containsKey('aim'))) {
      _placeDirty.add(id);
      if (link.open) nodeRun(id, 'place', {'lat': n['lat'], 'lon': n['lon'], if (body.containsKey('aim')) 'aim': n['aim'], 'quiet': true});
    }
    _pushFleet();
    m.toast('saved');
  }

  @override
  Future<void> addMark(Map<String, dynamic> mark) async {
    final id = _s(mark['id']).isEmpty ? 'p${timeNow().millisecondsSinceEpoch.toRadixString(36)}' : _s(mark['id']);
    store.marks.removeWhere((x) => x['id'] == id);
    if (mark['delete'] != true) store.marks.add({...mark, 'id': id});
    store.dirty();
    m.ingestMarks({'marks': store.marks});
    m.toast(mark['delete'] == true ? 'mark deleted' : 'mark saved');
  }
}

/// The mesh channel the board on the link ([selfId]) is on: what it said of itself, else
/// the home's (a home on the link reports it in its TLM). Null when neither said.
int? selfChannel(Iterable<FleetNode> nodes, String selfId, Map<String, dynamic> home) {
  for (final n in nodes) {
    if (n.id == selfId && n.ch != null && n.ch! >= 1 && n.ch! <= 11) return n.ch;
  }
  final h = home['ch'];
  final c = h is num ? h.toInt() : null;
  return c != null && c >= 1 && c <= 11 ? c : null;
}

/// The other homes heard now ([selfId] aside). A board heard at all is on the same channel
/// (the roster keeps only those), where two homes get along; it is two homes on two channels
/// that split a fleet, the remotes following one and then the other.
List<FleetNode> otherHomes(Iterable<FleetNode> nodes, String selfId) => [
  for (final n in nodes)
    if (n.isHome && n.id != selfId && n.heard) n,
];

/// No board: the link of the mesh the phone's own Remote ID goes through ([LocalMesh.phoneOf]),
/// never open, sending nothing.
class _PhoneLink implements LineLink {
  @override
  String get name => 'phone';
  @override
  bool get open => false;
  @override
  Stream<String> get lines => const Stream.empty();
  @override
  Stream<bool> get state => const Stream.empty();
  @override
  bool get suppressWatchdog => false;
  @override
  set suppressWatchdog(bool v) {}
  @override
  Future<bool> start() async => false;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async {}
}
