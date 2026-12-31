// Drones > Rotor mic: the Recon's microphone and its own rotor detector (the Recon's ROTOR MIC
// module, mic_rotor.c), shown on the phone. The phone's microphone is never used (the user, 2026-11-25:
// "it should rely on the recon mic"; "the recon already has a module/logic to detect").
// Listen switches the Recon's microphone on (`mic on`: it listens whatever its screen shows) and
// asks how it is every 2 s (`mic`: MIC {state, level, rotor: {hz, harm, rise, for}}). The Recon
// keeps a mark 3 s after the comb last held, so no rotor it marks goes unseen here. While a rotor
// holds it is the mark, ROTOR? and its blade-pass frequency, as the Recon says it (never "drone":
// a fan or a motor is steady and harmonic too); each one is a detection, kept on the phone (the
// newest 200), with where it was heard if there was a fix. The Recon's module is ROTOR MIC (its
// tile a drone prop). A Recon only: an OUI SPY has no microphone, and the switch is greyed out
// with no board or an OUI SPY connected. Listen stays on through a reconnect: the Recon is asked
// again. While the panel is on screen the Recon also streams its waterfall and waveform (`mic
// live`, data/mic_live.dart), drawn as on its own screen.
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'blue_modes.dart';
import 'steady.dart';
import 'wardrive.dart';

/// One rotor the Recon marked: from when its mark came on to when the comb last held, its
/// blade-pass frequency (the last the mark gave), the most harmonics and rise it had, and where
/// it was heard.
class RotorDet {
  RotorDet(this.start, this.end, this.hz, this.harmonics, this.rise, {this.lat, this.lon});
  final double start; // wall clock, s
  double end;
  double hz;
  int harmonics;
  double rise; // dB over their sides
  double? lat, lon;

  Map<String, dynamic> toJson() => {
    's': start,
    'e': end,
    'hz': double.parse(hz.toStringAsFixed(1)),
    'h': harmonics,
    'r': double.parse(rise.toStringAsFixed(1)),
    'lat': ?lat,
    'lon': ?lon,
  };

  static RotorDet? fromJson(Object? j) {
    if (j is! Map) return null;
    double? n(Object? v) => v is num ? v.toDouble() : null;
    final s = n(j['s']), e = n(j['e']), hz = n(j['hz']);
    if (s == null || e == null || hz == null) return null;
    return RotorDet(s, e, hz, (j['h'] as num?)?.toInt() ?? 0, n(j['r']) ?? 0, lat: n(j['lat']), lon: n(j['lon']));
  }
}

/// The Recon's mark as of its last answer.
class RotorMark {
  const RotorMark({this.on = false, this.hz = 0, this.harmonics = 0, this.rise = 0});
  final bool on;
  final double hz;
  final int harmonics;
  final double rise;
  static const none = RotorMark();
}

class RotorMic extends ChangeNotifier {
  RotorMic._();
  static final I = RotorMic._();

  static const _key = 'rotor.dets.v1', _listenKey = 'rotor.listen';
  static const keep = 200;

  /// How often the Recon is asked (s): its mark lasts 3 s after the comb last held.
  static const askS = 2;

  /// What the app does when the Recon marks a new rotor (main.dart: a toast); a test sets its own.
  void Function(RotorDet d)? onNew;

  /// What the Recon is asked (a test sets its own): quietly, not into the console.
  Future<bool> Function(String line) ask = (l) => Board.I.local ? Board.I.sendQuiet(l) : Board.I.send(l);

  /// A board is connected that can have the microphone: a Recon, or one not told apart yet (a
  /// Recon is named a moment after it links: the switch never waits on that). Only an OUI SPY,
  /// which has no microphone, is greyed out.
  bool get supported => Board.I.attached && !Board.I.ouiSpy;

  /// Listen is on (kept between runs: switched on again when a Recon comes back).
  bool listening = false;

  /// The Recon's microphone runs (its last answer said so).
  bool running = false;

  /// What is wrong, if anything ('' when all is well).
  String state = '';

  /// The Recon's microphone level, dBFS.
  double level = -140;

  /// The live view's span (Hz): the Recon's own, 1.5 to 16 kHz (6 kHz, as its screen opens).
  static const spans = [1500, 3000, 6000, 12000, 16000];
  int span = 6000;

  /// The Rotor mic panels on screen: while one is and Listen is on, the Recon streams its
  /// waterfall and waveform (`mic live`, asked again every [leaseS] s; it stops by itself after
  /// [leaseFor] s unasked: the phone gone, the app closed).
  int _viewers = 0;
  static const leaseS = 5, leaseFor = 12;
  double _leaseAt = 0; // when it was last asked (wall clock, s); 0: not streaming
  double _leaseSince = 0; // when this stream was first asked for; 0: not streaming

  /// Asked for the live view a while ago and nothing came: the Recon's firmware predates it.
  bool get liveQuiet => _leaseSince > 0 && clock() - _leaseSince > 8 && Board.I.ctl.micLive.ts < _leaseSince;
  double Function() clock = () => clockNow();
  RotorMark mark = RotorMark.none;
  final dets = <RotorDet>[];
  RotorDet? _cur; // the rotor the mark is on now
  Timer? _timer;
  int _seen = 0; // the MIC answer last read (ReconCtl.micN)
  bool _was = false; // [supported] when the board last changed
  bool _loaded = false;

  /// Whether [d] is the rotor the Recon marks now.
  bool isLive(RotorDet d) => identical(d, _cur) && mark.on;

  Future<void> load() async {
    if (_loaded) return;
    _loaded = true;
    try {
      final p = await SharedPreferences.getInstance();
      final l = jsonDecode(p.getString(_key) ?? '[]');
      if (l is List) {
        dets
          ..clear()
          ..addAll([for (final j in l) ?RotorDet.fromJson(j)]);
      }
      listening = p.getBool(_listenKey) ?? false;
    } catch (_) {}
    _was = supported;
    Board.I.addListener(_onBoard);
    if (listening) _start();
    notifyListeners();
  }

  Future<void> _save() async {
    try {
      final p = await SharedPreferences.getInstance();
      await p.setString(_key, jsonEncode([for (final d in dets) d.toJson()]));
    } catch (_) {}
  }

  /// A Rotor mic panel came on screen ([on]) or went.
  void view(bool on) {
    _viewers = math.max(0, _viewers + (on ? 1 : -1));
    _lease(force: true);
  }

  /// The live view's span (one of [spans]).
  void setSpan(int hz) {
    if (hz == span) return;
    span = hz;
    _lease(force: true);
    notifyListeners();
  }

  /// Keeps the Recon streaming while a panel shows and Listen is on; stops it otherwise.
  void _lease({bool force = false}) {
    if (!supported) {
      _leaseAt = _leaseSince = 0;
      return;
    }
    if (listening && _viewers > 0) {
      final now = clock();
      if (force || _leaseAt == 0 || now - _leaseAt >= leaseS) {
        if (_leaseAt == 0) _leaseSince = now;
        _leaseAt = now;
        unawaited(ask('mic live $leaseFor $span bin')); // every row, binary (an older Recon: MICW lines)
      }
    } else if (_leaseAt > 0) {
      _leaseAt = _leaseSince = 0;
      unawaited(ask('mic live 0'));
    }
  }

  /// Switches the Recon's listening on or off.
  Future<void> listen(bool on) async {
    listening = on;
    try {
      final p = await SharedPreferences.getInstance();
      await p.setBool(_listenKey, on);
    } catch (_) {}
    if (on) {
      _start();
    } else {
      _timer?.cancel();
      _timer = null;
      _lease();
      if (supported) await ask('mic off');
      _end();
      mark = RotorMark.none;
      running = false;
      level = -140;
      state = '';
    }
    notifyListeners();
  }

  void _start() {
    _timer?.cancel();
    _tick(first: true);
    _timer = Timer.periodic(const Duration(seconds: askS), (_) => _tick());
  }

  void _tick({bool first = false}) {
    if (!listening || !supported) return;
    // its microphone on again after a reconnect or a restart of the Recon
    if (first || !running) unawaited(ask('mic on'));
    unawaited(ask('mic'));
    _lease(force: first);
  }

  void _onBoard() {
    // the Recon came, went or was named: the switch follows at once (the panel listens here,
    // not to the board), and Listen, if on, asks it to listen straight away
    final s = supported;
    if (s != _was) {
      _was = s;
      if (!s) {
        running = false;
        mark = RotorMark.none;
        level = -140;
        state = '';
        _leaseAt = _leaseSince = 0; // a new link asks again
        _end();
      } else if (listening) {
        _tick(first: true);
      }
      notifyListeners();
    }
    final c = Board.I.ctl;
    if (c.micN == _seen || c.mic.isEmpty) return;
    _seen = c.micN;
    status(c.mic, c.micTs);
  }

  /// The Recon's answer [j] (MIC {...}), at [t] (wall clock, s); a test calls it.
  @visibleForTesting
  void status(Map<String, dynamic> j, double t) {
    running = j['state'] == 'run';
    level = (j['level'] as num?)?.toDouble() ?? -140;
    final err = '${j['err'] ?? ''}'.trim();
    state = running || !listening ? '' : (err.isNotEmpty ? "The Recon's microphone: $err" : "The Recon's microphone is starting");
    final r = j['rotor'];
    if (running && r is Map) {
      final hz = (r['hz'] as num?)?.toDouble() ?? 0;
      final harm = (r['harm'] as num?)?.toInt() ?? 0;
      final rise = (r['rise'] as num?)?.toDouble() ?? 0;
      final held = ((r['for'] as num?)?.toDouble() ?? 0) / 1000; // since its mark came on, to its last hold
      mark = RotorMark(on: true, hz: hz, harmonics: harm, rise: rise);
      final c = _cur;
      // a new rotor: none on, or this one a new mark (it began well after the one on did)
      if (c == null || t - held > c.end + 1) {
        if (c != null) _end();
        final f = Wardrive.I.fix;
        final fresh = f != null && (t - Wardrive.I.fixTs).abs() < 30;
        final d = RotorDet(t - held, t, hz, harm, rise, lat: fresh ? f.lat : null, lon: fresh ? f.lon : null);
        _cur = d;
        dets.insert(0, d);
        if (dets.length > keep) dets.removeRange(keep, dets.length);
        onNew?.call(d);
      } else {
        c
          ..end = math.max(c.end, c.start + held) // its last hold, not the 3 s the mark stays after
          ..hz = hz
          ..harmonics = math.max(c.harmonics, harm)
          ..rise = math.max(c.rise, rise);
      }
    } else {
      mark = RotorMark.none;
      _end();
    }
    notifyListeners();
  }

  /// The rotor under way is over (its mark went, or listening stopped), and is kept.
  void _end() {
    if (_cur == null) return;
    _cur = null;
    unawaited(_save());
  }

  /// Deletes [d] off the phone.
  Future<void> forget(RotorDet d) async {
    if (identical(d, _cur)) _cur = null;
    dets.remove(d);
    await _save();
    notifyListeners();
  }
}
