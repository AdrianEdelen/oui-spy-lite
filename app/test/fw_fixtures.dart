// What the firmware run tests share: a Recon on the phone's link that answers the console's
// firmware verbs the way its firmware does (fwstatus, fwbegin / fwdata / fwend, fwsend with
// its CMD line and its OTA lines, fwabort, status and rstatus with RST lines), the nodes it
// sends to, and switches for what goes wrong on a real link: a lost answer, a refusal,
// firmware from before this release, a node that never takes the offer or goes back to its
// old build.
import 'dart:async';
import 'dart:convert';
import 'dart:typed_data';

import 'package:ouispy_mesh/data/firmware.dart';
import 'package:ouispy_mesh/data/usb_link.dart';

/// An app image the app takes: a [kind] build of [build] (nodes report it as
/// "Nov05 20:55:40S"), [size] bytes, for [chip] (a mesh sensor's: chipEsp32c6).
Uint8List fwImage({String kind = 'skyspy', int size = 64 * 1024 + 300, String build = 'Nov  5 2026 20:55:40', int chip = chipEsp32s3}) {
  final b = Uint8List(size);
  final d = ByteData.sublistView(b);
  b[0] = 0xE9;
  d.setUint16(12, chip, Endian.little);
  d.setUint32(32, appDescMagic, Endian.little);
  void put(int at, String s) => b.setRange(at, at + s.length, latin1.encode(s));
  put(48, 'v1.0');
  put(80, 'ouispy');
  put(112, build.substring(12));
  put(128, build.substring(0, 11));
  put(4000, 'Jan  2 2025 10:00:00'); // the core's build date: older
  put(9000, build); // FW_BUILD: the newest
  put(12000, 'OUISPY-KIND=$kind\u0000');
  return b;
}

/// An image for the Recon's C5 as its builds make one: the scanner (an Arduino build, its app
/// description the library's, its kind and build in markers) or C5VRX (an ESP-IDF build, its
/// app name c5vrx3), each with the first 4 bytes of its ELF's SHA-256 at 0xB0.
Uint8List fwC5Image({String kind = 'reconrid', String elf = 'bd84e44d', int size = 64 * 1024 + 300}) {
  final b = Uint8List(size);
  final d = ByteData.sublistView(b);
  b[0] = 0xE9;
  d.setUint16(12, chipEsp32c5, Endian.little);
  d.setUint32(32, appDescMagic, Endian.little);
  void put(int at, String s) => b.setRange(at, at + s.length, latin1.encode(s));
  final vrx = kind == 'reconvrx';
  put(48, vrx ? 'mobile-v0.2.273' : '14a0af9');
  put(80, vrx ? 'c5vrx3' : 'arduino-lib-builder');
  put(112, vrx ? '10:52:27' : '11:44:16');
  put(128, vrx ? 'Nov 29 2026' : 'Mar 31 2026');
  for (var i = 0; i < 4; i++) {
    b[0xB0 + i] = int.parse(elf.substring(2 * i, 2 * i + 2), radix: 16);
  }
  if (!vrx) put(9000, 'OUISPY-BUILD=Nov 29 2026 11:30:00');
  put(12000, 'OUISPY-KIND=$kind\u0000');
  return b;
}

/// A node the Recon sends to.
class FwNode {
  FwNode(this.id, {required this.fw, this.alias = '', this.boots = 4, this.then = 'keep', this.holdAt});
  final String id;
  String fw, alias, rr = 'SW';
  int boots;

  /// What it does with an update: keep (restarts into it and keeps it), rollback (runs it for
  /// [ReconBoard.rollbackAfter], then goes back to its old build), crash (its old build back
  /// at once, after a PANIC), silent (not heard again), no-offer (never takes the offer: the
  /// send fails as the board's 60 s run out).
  String then;

  /// The send stops reporting at this percent (frozen mid-send, for a picture).
  int? holdAt;

  /// Answers its status (not while it restarts).
  bool up = true;
  bool restarted = false;
}

class ReconBoard implements LineLink {
  ReconBoard({this.id = '49709C', this.alias = 'Recon', this.role = 'remote', this.step = const Duration(milliseconds: 10)});
  final String id, alias;
  String role;

  /// The time between a send's OTA lines (every 2 s on a Recon).
  Duration step;

  /// Its fwstatus names the staged image's SHA-256 and c5 (this release's firmware).
  bool shaInStatus = true;
  bool loseFwendOk = false, loseFwsendCmd = false, loseOffered = false, loseDone = false;

  /// fwsend refused: `ERR fwsend: <refuse>`; [busyOnce]: the first one only, as mesh busy
  /// (another command's rounds still going out).
  String? refuse;
  bool busyOnce = false;

  /// Bytes a send step carries (null: a quarter of the image), and the steps an offer stands
  /// before the board gives up on a node that never takes it (60 s on a Recon).
  int? bytesPerStep;
  int offerSteps = 6;
  int kbps = 96, direct = 1;

  /// How long a node takes to restart, and a rolling-back one runs its new build.
  Duration restartFor = const Duration(milliseconds: 30), rollbackAfter = const Duration(milliseconds: 250);

  /// The build a node reports once it runs the update.
  String newFw = 'Nov05 20:55:40S';

  /// Verbs it misses once (the line lost on the way to it).
  final dropOnce = <String>{};

  /// How long each fwdata line takes to answer (null: at once): the link's own pace.
  Duration? dataDelay;

  final nodes = <String, FwNode>{};
  int staged = 0, stagedSize = 0;
  String stagedSha = '';
  Uint8List? stagedBytes;

  /// Its C5: the slot it runs, each slot's build (the first 4 bytes of its ELF's SHA-256), whether
  /// its firmware says them, whether it answers at all, and how long a c5boot takes.
  int c5Run = 1;
  final c5Sha = ['c5c5c5c0', 'c5c5c5c1', 'c5c5c5c2'];
  bool c5SaysSha = true, c5Answers = true;
  Duration c5BootFor = const Duration(milliseconds: 20);
  final c5Boots = <int>[];
  int fwdataLines = 0;
  final sent = <String>[];
  final _l = StreamController<String>.broadcast();
  final _st = StreamController<bool>.broadcast();
  final _timers = <Timer>[];
  int _size = 0, _got = 0, _cmd = 0;
  String _sha = '';
  final _buf = BytesBuilder();
  Map<String, dynamic>? _report; // the last send's report line
  bool _sending = false;

  void add(FwNode n) => nodes[n.id] = n;

  /// Its telemetry, with every node in its roster ([role] home or remote).
  String tlm() =>
      'TLM ${jsonEncode({
        'v': 1,
        'id': id,
        'role': role,
        'mode': 'scan',
        'mesh': 1,
        'ch': 4,
        'n': nodes.length,
        'kind': 'reconblue',
        'nodes': [
          for (final n in nodes.values) {'id': n.id, 'role': 'remote', 'last': 1, 'pkts': 20, 'rssi': -64},
        ],
      })}';

  String rst(FwNode n) => 'RST ${jsonEncode({'node': n.id, 'role': 'remote', 'mode': 'scan', 'ch': 4, 'fw': n.fw, 'alias': n.alias, 'up': n.restarted ? 5 : 3600, 'boots': n.boots, 'rr': n.rr})}';
  String _own() => 'RST ${jsonEncode({'node': id, 'role': role, 'mode': 'scan', 'ch': 4, 'fw': 'Nov13 20:29:55R', 'alias': alias, 'up': 3600, 'boots': 7, 'rr': 'SW'})}';

  /// Says hello: its telemetry and every node's status, as the app has them after a while.
  void hello() {
    feed(tlm());
    feed(_own());
    for (final n in nodes.values) {
      feed(rst(n));
    }
  }

  @override
  String get name => 'OUI-SPY Recon $id';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _st.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {
    for (final t in _timers) {
      t.cancel();
    }
  }

  void feed(String l) => _l.add(l);

  @override
  Future<void> send(String line) async {
    sent.add(line);
    scheduleMicrotask(() => _answer(line));
  }

  void _after(Duration d, void Function() f) => _timers.add(Timer(d, f));

  String _ota(Map<String, dynamic> o) => 'OTA ${jsonEncode(o)}';

  void _answer(String line) {
    final w = line.split(' ');
    if (dropOnce.remove(w.first)) return;
    switch (w.first) {
      case 'fwstatus':
        if (_report != null) feed(_ota(_report!));
        if (_sending) return; // while it sends: the report line alone
        feed(_ota({'state': 'idle', 'staged': staged, 'size': stagedSize, if (shaInStatus) 'sha': stagedSha, if (shaInStatus) 'c5': 0, 'running': 'app0', 'pending': 0}));
      case 'fwbegin':
        _size = int.parse(w[1]);
        _sha = w[2];
        _got = 0;
        _buf.clear();
        staged = 0;
        feed('OK fwbegin');
      case 'fwdata':
        fwdataLines++;
        final off = int.parse(w[1]);
        if (off != _got) return feed('ERR fwdata: expected offset $_got');
        final h = w[2];
        _buf.add([for (var i = 0; i < h.length; i += 2) int.parse(h.substring(i, i + 2), radix: 16)]);
        _got += h.length ~/ 2;
        final ok = 'OK fwdata $_got';
        if (dataDelay == null) return feed(ok);
        _after(dataDelay!, () => feed(ok));
      case 'fwend':
        if (_got != _size || sha256Hex(_buf.toBytes()) != _sha) return feed('ERR fwend: SHA-256 mismatch');
        staged = 1;
        stagedSize = _size;
        stagedSha = _sha;
        stagedBytes = _buf.toBytes();
        if (!loseFwendOk) feed('OK fwend staged $_size bytes');
      case 'fwsend':
        _fwsend(w[1].toUpperCase());
      case 'fwabort':
        feed('OK fwabort');
        if (_sending) _finish(_report!['node'] as String, 'failed', err: 'aborted');
      case 'status':
        feed(_own());
      case 'c5':
        if (!c5Answers) return feed('C5 {"ok":0,"err":"no answer from the C5: its firmware predates link updates (flash it once over USB) or the link is down"}');
        feed('C5 ${jsonEncode({
          'ok': 1,
          'age': 0,
          'c5': {
            'run': c5Run,
            'pend': 0,
            's0': {'kind': 'reconvrx', 'app': 'c5vrx3'},
            's1': {'kind': 'reconrid', 'app': 'arduino-lib-buil'},
            's2': {'kind': '', 'app': 'esp_sdr'},
            if (c5SaysSha) 'sha': c5Sha.join(','),
          },
        })}');
      case 'c5boot':
        final slot = int.parse(w[1]);
        c5Boots.add(slot);
        feed('OK c5boot');
        _after(c5BootFor, () => c5Run = slot);
      case 'fwc5':
        // as c5_ota.cpp: the staged image into its own kind's slot, never the one running
        final img = stagedBytes;
        if (staged != 1 || img == null) return feed('ERR fwc5: nothing staged (fwbegin / fwdata / fwend first)');
        final slot = latin1.decode(img).contains('OUISPY-KIND=reconrid') ? 1 : 0;
        if (slot == c5Run) return feed("ERR fwc5: no C5 slot for it: its own kind's slot is the one running, or none is free (c5boot another first)");
        feed('OK fwc5 sending the staged firmware to the C5 (C5OTA lines follow)');
        String line(String st, int pct) => 'C5OTA ${jsonEncode({'state': st, 'pct': pct, 'bytes': img.length * pct ~/ 100, 'size': img.length, 'kbps': 497, 'err': ''})}';
        _after(const Duration(milliseconds: 10), () => feed(line('erasing', 0)));
        _after(const Duration(milliseconds: 20), () => feed(line('sending', 50)));
        _after(const Duration(milliseconds: 30), () {
          c5Sha[slot] = [for (var i = 0xB0; i < 0xB4; i++) img[i].toRadixString(16).padLeft(2, '0')].join();
          feed(line('done', 100));
        });
      case 'mesh':
        feed('OK mesh ${w.skip(1).join(' ')} (restart to take it)');
      case 'reboot':
        feed('OK rebooting');
      case 'rstatus':
        final t = w[1].toUpperCase();
        feed('CMD {"op":"rstatus","id":${++_cmd},"target":"$t","cmd":2}');
        for (final n in nodes.values) {
          if ((t == 'ALL' || n.id == t) && n.up) feed(rst(n));
        }
    }
  }

  void _fwsend(String t) {
    if (refuse != null) return feed('ERR fwsend: $refuse');
    if (busyOnce) {
      busyOnce = false;
      return feed('ERR fwsend: mesh busy (transfer in progress) or down');
    }
    if (staged != 1) return feed('ERR fwsend: nothing staged (fwbegin / fwdata / fwend first)');
    if (_sending) return feed('ERR fwsend: an update is already running');
    final n = nodes[t];
    if (n == null) return feed('ERR fwsend: target must be one node ID');
    _sending = true;
    _report = {'node': t, 'state': 'offered', 'pct': 0, 'bytes': 0, 'size': stagedSize, 'kbps': 0, 'direct': direct, 'proto': 2, 'err': ''};
    if (!loseFwsendCmd) feed('CMD {"op":"fwsend","id":${++_cmd},"target":"$t","cmd":21}');
    if (!loseOffered) feed(_ota(_report!));
    var bytes = 0, steps = 0;
    void tick() {
      if (!_sending) return;
      steps++;
      if (n.then == 'no-offer') {
        if (steps < offerSteps) {
          feed(_ota(_report!..['state'] = 'sending'));
          return _after(step, tick);
        }
        return _finish(t, 'failed', err: 'target never answered the offer');
      }
      bytes = (bytes + (bytesPerStep ?? (stagedSize / 4).ceil())).clamp(0, stagedSize);
      final pct = bytes * 100 ~/ stagedSize;
      if (n.holdAt != null && pct >= n.holdAt!) {
        // frozen here: the line at this percent, then nothing more
        _report!.addAll({'state': 'sending', 'pct': n.holdAt, 'bytes': stagedSize * n.holdAt! ~/ 100, 'kbps': kbps});
        return feed(_ota(_report!));
      }
      if (bytes >= stagedSize) return _finish(t, 'done');
      _report!.addAll({'state': 'sending', 'pct': pct, 'bytes': bytes, 'kbps': kbps});
      feed(_ota(_report!));
      _after(step, tick);
    }

    _after(step, tick);
  }

  void _finish(String t, String state, {String err = ''}) {
    _sending = false;
    _report!.addAll({'state': state, if (state == 'done') 'pct': 100, if (state == 'done') 'bytes': stagedSize, 'err': err});
    if (!(state == 'done' && loseDone)) feed(_ota(_report!));
    if (state != 'done') return;
    // the node restarts into the image it has
    final n = nodes[t]!;
    final old = n.fw;
    n.up = false;
    _after(restartFor, () {
      n.boots++;
      n.restarted = true;
      switch (n.then) {
        case 'silent':
          return;
        case 'crash':
          n.rr = 'PANIC';
        case 'rollback':
          n.fw = newFw;
          _after(rollbackAfter, () {
            n.fw = old;
            n.boots++;
          });
        default:
          n.fw = newFw;
      }
      n.up = true;
    });
  }
}
