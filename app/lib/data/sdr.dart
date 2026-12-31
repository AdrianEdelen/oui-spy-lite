// The Recon's SDR (firmware oui-spy-recon-blue/SDR.md): ESP-SDR on the Recon's C5, a spectrum
// analyser over what the C5 really receives, 2095 to 2715 and 4730 to 6000 MHz; or a PlutoSDR on
// the display's USB-C, 70 to 6000 MHz (what the unit says), the C5 left to its scanner
// ([SdrSession.setSource]). Its state, the bands it knows and the spectra it sends while the phone
// asks for them, all over the Recon's console (Bluetooth or USB). The phone only speaks the Recon's
// `sdr` verbs; the Recon speaks ESP-SDR's own protocol to the C5, and the Pluto's own to it. The
// S3's radio is not an SDR (it stays on Bluetooth): a line with "r":"s3" is not this module's
// (recon_ctl.dart drops it).
//
// Lines read here (recon_ctl.dart passes them on):
//   SDR {st, on, by, band, bname, ch, chi, nch, f, rc, rate, bins, gain, gmax, det, hold, bw, lock,
//        slot, card, fps, bad, usb, stream, inst, err, r, span, sw, fx, wch, pass, hop, fpvscan}
//        span: the view's span (MHz); sw: 1 on a sweep band; fx: how many flags; st "watch" with
//        wch: the C5 on its FPV receiver on that channel, the spectrum paused; pass: a sweep's
//        pass, ms; hop: the 5.8 FPV scan's frames a step (4 fast, 8 normal, 16 slow) and fpvscan:
//        1 while it runs (a firmware before them sends neither). At most 4 a second (a retune at
//        most 1 a second, and one every 5 s). r: the receiver in use, "c5" or "pluto"; srcs: those
//        it can use (a firmware with no second one sends none). On the Pluto also usbc, what is on
//        the display's USB-C (off pc wait none pluto dfu node other fail); rx [lo, hi], the MHz the
//        unit tunes; sps, the spans it shows (MHz, the widest first); st "plug" no Pluto there,
//        "start" setting it up; gain and gmax in dB
//   SDRS {seq, f, sr, n, det, fl, d, fx, sw, part, at, pms, r}   d: n power codes, base64, low to
//        high frequency across the span (2 codes a dB); fl the Recon's noise floor in the same
//        codes; sw: 1 a sweep stitched from several tunings (f its centre, sr its whole span,
//        about a row a second); part: 1 (with sw) the sweep's pass still filling in, at the
//        stream's rate: the trace and its flags at once but no waterfall row (the pass's own line,
//        without part, is the row; a firmware before part sends only those); at (with sw): where
//        the scan is, the LO of the step being taken (MHz), and pms how long a pass takes (ms, 0
//        until the first is done; a firmware before them sends neither); fx: flags,
//        [{k, f, l, db, w}] (k fpv | cell | wifi | ble, none: fpv; f MHz; l the channel, or a
//        cell carrier's band; db over the floor; w the occupied width, MHz)
//   SDRBAND {i, id, name, f, rc, ch: [[name, MHz], ...], sw, lo, hi}, then `OK sdr bands <n>`: the
//        bands of the receiver in use, so asked for again when that changes ([SdrState.onReceiver])
//   OK sdr freq <MHz>, OK sdr step <MHz>, OK sdr goto <MHz>   where a retune went (the nearest the
//        receiver hears)
//   OK sdr hop <frames>   the FPV scan's hop now
//   C5USE {use, off}   the C5 runs the SDR or FPV, never both: the Recon gave it to one and
//        switched the other off (SdrSession.c5use)
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter/foundation.dart' show ChangeNotifier, visibleForTesting;

import 'app_front.dart';
import 'fpv.dart' show Fpv, fpvBands, fpvMhz;

class SdrBand {
  SdrBand(this.i, this.id, this.name, this.mhz, this.channels, {this.rc = 0, this.sweep = false, this.lo = 0, this.hi = 0});
  final int i;
  final String id, name;
  final int mhz, rc;
  final List<(String, int)> channels;

  /// A sweep band (the 5.8 monitor): spectra stitched from tunings across [lo] to [hi] MHz.
  final bool sweep;
  final int lo, hi;

  bool get isBle => id == 'ble';
  bool get isWifi => id.startsWith('wifi') || id.startsWith('unii');
  bool get isFpv => id.startsWith('fpv');
}

/// BLE's advertising channels: 37, 38 and 39.
bool sdrBleAdv(String ch) => ch == '37' || ch == '38' || ch == '39';

/// What a flag says is on a channel.
enum SdrFlagKind { fpv, cell, wifi, ble }

/// A flag on a spectrum (SDRS fx): a possible FPV video transmitter (a steady wideband signal on
/// an FPV channel), a cell carrier (a steady wideband signal in a cellular band: a tower's
/// downlink never stops), a busy Wi-Fi channel, a busy BLE channel.
class SdrFlag {
  const SdrFlag(this.kind, this.mhz, this.label, {this.db = 0, this.width = 0});
  final SdrFlagKind kind;
  final double mhz;

  /// The channel: R3, 6, 6E1, 37; a cell carrier's band: B1/66, B30, B40, n41, n79.
  final String label;

  /// Over the noise floor, dB.
  final int db;

  /// The occupied width the Recon measured, MHz (0: not said).
  final double width;

  bool get fpv => kind == SdrFlagKind.fpv;

  /// Drawn as a bracket over its width (a Wi-Fi channel, a cell carrier), not as a tick.
  bool get bracketed => kind == SdrFlagKind.wifi || kind == SdrFlagKind.cell;

  /// FPV R3 5732, CELL n41, WIFI 6, BLE 37.
  String get text => switch (kind) {
    SdrFlagKind.fpv => 'FPV $label ${mhz.round()}',
    SdrFlagKind.cell => 'CELL $label',
    SdrFlagKind.wifi => 'WIFI $label',
    SdrFlagKind.ble => 'BLE $label',
  };

  /// The channel's own width on the spectrum: Wi-Fi's 20 MHz, BLE's 2 MHz, an FPV signal's
  /// measured width (else 20), a cell carrier's measured width (else 10, as the Recon's screen).
  double get channelMhz => switch (kind) {
    SdrFlagKind.wifi => 20,
    SdrFlagKind.ble => 2,
    SdrFlagKind.fpv => width > 0 ? width : 20,
    SdrFlagKind.cell => width > 0 ? width : 10,
  };

  /// An fx entry; null when it is not one.
  static SdrFlag? fromJson(Object? o) {
    if (o is! Map) return null;
    final f = o['f'];
    if (f is! num || f <= 0) return null;
    final kind = switch ('${o['k'] ?? 'fpv'}'.toLowerCase()) {
      'wifi' => SdrFlagKind.wifi,
      'ble' => SdrFlagKind.ble,
      'fpv' => SdrFlagKind.fpv,
      'cell' => SdrFlagKind.cell,
      _ => null,
    };
    if (kind == null) return null;
    final w = o['w'];
    return SdrFlag(kind, f.toDouble(), '${o['l'] ?? ''}'.trim(), db: o['db'] is num ? (o['db'] as num).round() : 0, width: w is num ? w.toDouble() : 0);
  }
}

/// A waterfall row: a spectrum and where it was tuned, so the history is drawn at its own
/// frequencies (a retune shifts it sideways; a narrower span draws narrower).
class SdrRow {
  SdrRow(this.d, this.t, this.mhz, this.rate, this.floor, {this.sweep = false});
  final Uint8List d;

  /// When it came (the clock's seconds).
  final double t;

  /// Its centre (MHz) and span (Hz), and the noise floor then (power code).
  final int mhz, rate, floor;

  /// A sweep's row (about one a second).
  final bool sweep;

  double get lo => mhz - rate / 2e6;
  double get hi => mhz + rate / 2e6;
}

/// How far one transmitter's FPV marks spread, MHz: the Recon's identifier gives a carrier 24
/// MHz (12 each side) and can name its energy on a channel round it, while two transmitters sit
/// 19 MHz apart or more (the channel plans' nearest neighbours).
const sdrFpvSpillMhz = 15.0;

/// The FPV marks the SDR flags, one a transmitter: each one with no stronger FPV mark closer
/// than [sdrFpvSpillMhz] (over the noise floor; of equals, the Recon's first). So the marks a
/// transmitter spills onto the channels round its own are not flagged, a stronger one found
/// later (as a sweep goes on) takes the flag from the ones round it, and transmitters further
/// apart are flagged each. The Recon already leaves out its own mirror images and the board's
/// clock harmonics.
Set<SdrFlag> sdrFpvFlagged(List<SdrFlag> fx) => {
  for (final (i, f) in fx.indexed)
    if (f.fpv &&
        !fx.indexed.any((o) => o.$1 != i && o.$2.fpv && (o.$2.mhz - f.mhz).abs() < sdrFpvSpillMhz && (o.$2.db > f.db || (o.$2.db == f.db && o.$1 < i))))
      f,
};

/// An FPV flag raises the app's alert at most once a channel in this long.
const sdrFpvAlertGapS = 60.0;

/// A channel's flag missing from the spectra this long, then back, is a new flag.
const sdrFlagGoneS = 10.0;

class SdrState {
  Map<String, dynamic> j = {};
  double ts = 0;
  List<SdrBand> bands = [];
  final _bandBuf = <SdrBand>[];

  /// The newest spectrum and what it covers.
  Uint8List? spec;
  int specMhz = 0, specRate = 0, specSeq = 0, specFloor = 0;
  bool specMax = true;
  double specTs = 0;

  /// The newest spectrum is a sweep (stitched from several tunings).
  bool sweep = false;

  /// A sweep's scan, as its newest line says (SDRS at, pms): where it is, the LO of the step being
  /// taken (MHz), and how long a pass takes (ms); 0 when not said (no sweep, a firmware before
  /// them, the first pass not done yet).
  int scanAt = 0, scanPassMs = 0;

  /// +1 each time the scan's place is said (an SDRS line on a sweep, or an SDRA at each step): the line jumps there.
  int scanSeq = 0;

  /// Spectra in since the session started: one more each line, so the view knows a new one came
  /// (the scan line moves on from each).
  int specCount = 0;

  /// The newest spectrum's flags (none when it had none): one FPV flag a transmitter, on its
  /// strongest mark ([sdrFpvFlagged]).
  List<SdrFlag> flags = const [];

  /// The phone's peak hold (what came since it was cleared or the span changed), in the
  /// newest line's bins: slid along when it is retuned.
  Uint8List? peak;

  /// The plot's scale, its bottom power code: fixed, so the grid stays still and a level is
  /// read against the same lines from one spectrum to the next. Worked out from the first
  /// three spectra (the highest of them, so the strongest seen fits), and again only when the
  /// gain, the band or the span changes (the levels move with those); a retune or a scroll
  /// never moves it.
  int scaleBottom(int range) {
    final key = '$gain|$band|$specRate|$sweep';
    final sp = spec;
    if (key != _scaleKey) {
      _scaleKey = key;
      _scaleN = 0;
      _scale = null;
    }
    if (sp != null && _scaleN < 3 && _scaleTs != specTs) {
      _scaleTs = specTs;
      final b = sdrScaleBottom(sp, specFloor, range: range);
      _scale = math.max(_scale ?? 0, b);
      _scaleN++;
    }
    return _scale ?? 0;
  }

  String _scaleKey = '';
  int _scaleN = 0;
  int? _scale;
  double _scaleTs = -1;

  /// The waterfall, newest first: the last few minutes, which the view scrolls back through.
  /// A retune or a new span keeps it: each row says where it was tuned.
  final rows = <SdrRow>[];
  static const maxRows = 600;

  /// Rows added since the waterfall last started over (another board), and how many times it
  /// has: the view keeps a scrolled-back waterfall on the same rows as new ones come in.
  int rowCount = 0, rowEpoch = 0;

  /// How many times the strip's scan has ended (the state's band left [sdrFpvScan], on the Pluto its
  /// sweeps; the other receiver, or another board): SCAN FPV and SWEEP go back only from the scan
  /// they started ([SdrSession.fpvBack]).
  int fpvScanEnds = 0;

  /// The strip's scan runs in [j]: SCAN FPV's on the C5, SWEEP's on the Pluto.
  static bool _stripScanIn(Map<String, dynamic> j) => _fpvScanIn(j) || (j['r'] == 'pluto' && (j['sw'] == 1 || j['sw'] == true));

  /// An FPV flag that alerts: new on its channel (not flagged in the last [sdrFlagGoneS]) and
  /// that channel's last alert [sdrFpvAlertGapS] or more ago. A transmitter's spill onto the
  /// channels round it is not flagged ([sdrFpvFlagged]), so it never alerts. The app raises its
  /// alert (the drone sound and notification; main.dart, Model.sdrFpvFound): no popup with WATCH,
  /// each flag has its own WATCH on the SDR view.
  static void Function(SdrFlag f)? onFpvAlert;

  /// When each channel's flag was last seen, and last alerted: kept only while it still
  /// counts (pruned every [sdrFlagGoneS] of spectra), so a session of hours holds the last
  /// minute's channels, whatever labels it brings.
  final _flagSeen = <String, double>{};
  final _flagAlerted = <String, double>{};
  double _prunedAt = 0;

  /// No band listing comes near this (the Recon has 26 for the C5, 42 for a Pluto): a listing's
  /// lines with no end to them are not kept past it.
  static const _bandBufMax = 128;

  /// What hears for the SDR now: the C5, or the PlutoSDR with what the unit says of itself (the
  /// newest state's r, rx and sps).
  SdrRecv recv = SdrRecv.c5;

  /// The PlutoSDR on the display's USB-C is the one in use; else the C5.
  bool get pluto => recv.pluto;

  /// The Recon's firmware has a receiver to choose (its state's srcs); one before it, the C5 alone.
  bool get canPluto => j['srcs'] is List && (j['srcs'] as List).contains('pluto');

  /// What is on the display's USB-C, for the Pluto: off pc wait none pluto dfu node other fail.
  String get usbc => '${j['usbc'] ?? ''}';

  /// Another receiver than before: its bands are others, to be asked for again (the session asks,
  /// [SdrSession]). The last one's are gone, and so is its spectrum.
  void Function()? onReceiver;

  // the state, as the Recon says it
  String get st => '${j['st'] ?? 'off'}';
  bool get on => j['on'] == 1 || j['on'] == true;
  int get by => _int(j['by']);
  bool get byScreen => (by & 1) != 0;
  String get band => '${j['band'] ?? ''}';
  String get bandName => '${j['bname'] ?? ''}';
  String get ch => '${j['ch'] ?? 'ALL'}';
  int get chi => _int(j['chi']);
  int get nch => _int(j['nch']);
  int get mhz => _int(j['f']);
  int get rateCode => _int(j['rc']);
  int get rateHz => _int(j['rate']);
  int get bins => _int(j['bins']);
  int get gain => j['gain'] is num ? (j['gain'] as num).toInt() : -1;
  int get gainMax => j['gmax'] is num ? (j['gmax'] as num).toInt() : 84;
  bool get detMax => '${j['det'] ?? 'max'}' == 'max';
  bool get hold => j['hold'] == 1 || j['hold'] == true;
  bool get lockable => j['lock'] != 0;
  int get slot => j['slot'] is num ? (j['slot'] as num).toInt() : -1;

  /// The view's span, MHz, as the Recon says it (a channel zooms in: Wi-Fi 20, BLE 4); else
  /// what the sample rate covers.
  int get spanMhz => j['span'] is num ? (j['span'] as num).round() : rateHz ~/ 1000000;

  /// A sweep band is on (the 5.8 monitor).
  bool get sweepBand => j['sw'] == 1 || j['sw'] == true || (bandById(band)?.sweep ?? false);

  /// The span chosen (the sample rate's), MHz: what a sweep is left for, and a pinch steps from.
  int get tuneSpan => rateHz ~/ 1000000;

  /// The 5.8 FPV scan runs: the state's fpvscan, or (a firmware before it) its band.
  bool get fpvScan => _fpvScanIn(j);
  static bool _fpvScanIn(Map<String, dynamic> j) => j['fpvscan'] == 1 || j['fpvscan'] == true || j['band'] == sdrFpvScan;

  /// The FPV scan's hop: frames a step (4 fast, 8 normal, 16 slow); 0 from a firmware before
  /// `sdr hop` (no hop to set).
  int get hop => _int(j['hop']);

  /// A sweep's pass, ms (0: none done yet).
  int get passMs => _int(j['pass']);

  /// How many flags the Recon has now.
  int get flagCount => _int(j['fx']);

  /// The C5 is on its FPV receiver ([watchCh]) for a WATCH, the spectrum paused.
  bool get watching => st == 'watch';
  String get watchCh => '${j['wch'] ?? ''}';

  /// 0 no card, 1 a card without /c5/espsdr-c5.bin, 2 the image on the card.
  int get card => _int(j['card']);
  int get fps => _int(j['fps']);
  int get bad => _int(j['bad']);
  bool get usb => j['usb'] == 1 || j['usb'] == true;
  int get streamHz => _int(j['stream']);

  /// Sending ESP-SDR to the C5: percent, -1 none going.
  int get install => j['inst'] is num ? (j['inst'] as num).toInt() : -1;
  String get err => '${j['err'] ?? ''}';
  bool get heard => ts > 0;
  bool get running => st == 'run';

  /// A line for the phase, as a person would say it.
  String get phaseText => switch (st) {
    'off' => 'Off',
    'look' => 'Asking the radio',
    'noimage' => 'ESP-SDR is not installed',
    'install' => 'Installing ESP-SDR',
    'boot' => 'Starting ESP-SDR',
    'find' => 'Looking for ESP-SDR',
    'run' => 'Receiving',
    'usb' => 'Receiver on USB',
    'watch' => watchCh.isEmpty ? 'Watching FPV' : 'Watching FPV $watchCh',
    'leave' => 'Handing the radio back',
    'back' => 'Radio restarting',
    'fail' => 'Failed',
    'probe' => 'Checking the radio',
    'plug' => 'No Pluto yet',
    'start' => 'Setting up the Pluto',
    _ => st,
  };

  SdrBand? bandById(String id) => bands.where((b) => b.id == id).firstOrNull;

  /// One line; false if it is none of these.
  bool line(String tag, Map<String, dynamic> m, double t) {
    switch (tag) {
      case 'SDR':
        // another span or band: the hold starts over (a retune alone slides it, _spectrum)
        final moved = j.isNotEmpty && (m['rate'] != j['rate'] || m['band'] != j['band'] || m['span'] != j['span']);
        if (_stripScanIn(j) && (!_stripScanIn(m) || m['r'] != j['r'])) fpvScanEnds++;
        final was = pluto, first = j.isEmpty;
        j = m;
        ts = t;
        recv = SdrRecv.of(m);
        if (moved) peak = null;
        if (!first && pluto != was) _otherReceiver();
        return true;
      case 'SDRBAND':
        // a listing starts at band 0: what one before it left with no OK (lost on the way) goes
        if (_int(m['i']) == 0) _bandBuf.clear();
        if (_bandBuf.length >= _bandBufMax) _bandBuf.removeAt(0);
        _bandBuf.add(
          SdrBand(
            _int(m['i']),
            '${m['id'] ?? ''}',
            '${m['name'] ?? ''}',
            _int(m['f']),
            [
              for (final c in (m['ch'] as List? ?? const []))
                if (c is List && c.length >= 2) ('${c[0]}', _int(c[1])),
            ],
            rc: _int(m['rc']),
            sweep: m['sw'] == 1 || m['sw'] == true,
            lo: _int(m['lo']),
            hi: _int(m['hi']),
          ),
        );
        return true;
      case 'SDRS':
        _spectrum(m, t);
        return true;
      case 'SDRA':
        // a sweep's step as the Recon takes it (SDRA {at}): the scan line goes there at once, not only at each line
        final at = _int(m['at']);
        if (sweep && at > 0) {
          scanAt = at;
          scanSeq++;
        }
        return true;
    }
    return false;
  }

  /// Another receiver: the last one's bands, marks and spectrum are not its (its levels are another
  /// radio's too, so the plot is scaled again). The waterfall keeps its rows, each where it was tuned.
  void _otherReceiver() {
    bands = [];
    _bandBuf.clear();
    spec = peak = null;
    flags = const [];
    sweep = false;
    specMhz = specRate = specFloor = scanAt = scanPassMs = 0;
    _scaleKey = '';
    onReceiver?.call();
  }

  /// `OK sdr bands n`: what came before it is the list, bands 0 to [n] - 1, each once (the last
  /// line of each, should a listing cut short be in with it).
  void bandsDone([int? n]) {
    if (_bandBuf.isEmpty) return;
    final byI = {for (final b in _bandBuf) if (n == null || b.i < n) b.i: b};
    bands = byI.values.toList()..sort((a, b) => a.i.compareTo(b.i));
    _bandBuf.clear();
  }

  /// `OK sdr freq <MHz>`, `OK sdr step <MHz>`, `OK sdr goto <MHz>`: where the Recon tuned (the
  /// nearest the receiver hears to what was asked), before its next state line says so.
  void tuned(int mhz) {
    if (mhz > 0 && j.isNotEmpty) j = {...j, 'f': mhz};
  }

  /// `OK sdr hop <frames>`: the FPV scan's hop now, before the next state line says so.
  void hopped(int frames) {
    if (frames > 0 && j.isNotEmpty) j = {...j, 'hop': frames};
  }

  /// How big each of its collections is now (the soak test: none may grow without bound).
  @visibleForTesting
  Map<String, int> get debugSizes => {
    'rows': rows.length,
    'bands': bands.length,
    'bandBuf': _bandBuf.length,
    'flags': flags.length,
    'flagSeen': _flagSeen.length,
    'flagAlerted': _flagAlerted.length,
    'state': j.length,
    'peak': peak?.length ?? 0,
  };

  void _spectrum(Map<String, dynamic> m, double t) {
    final Uint8List d;
    try {
      d = base64.decode('${m['d'] ?? ''}');
    } catch (_) {
      return;
    }
    if (d.isEmpty) return;
    final f = _int(m['f']), sr = _int(m['sr']);
    final sw = m['sw'] == 1 || m['sw'] == true;
    // another span: the hold starts over. Retuned (a scroll): it slides with the frequencies,
    // each peak staying on the frequency it was heard on, as the Recon's does; what the new
    // tuning brings in starts empty. The waterfall keeps its rows, each where it was tuned.
    if (sr != specRate || sw != sweep || (spec != null && spec!.length != d.length)) {
      peak = null;
    } else if (f != specMhz && peak != null) {
      peak = sdrSlide(peak!, (f - specMhz) / (sr / 1e6 / d.length));
    }
    spec = d;
    specMhz = f;
    specRate = sr;
    sweep = sw;
    specSeq = _int(m['seq']);
    specFloor = _int(m['fl']);
    specMax = m['det'] != 0;
    specTs = t;
    specCount++;
    scanAt = sw ? _int(m['at']) : 0;
    scanPassMs = sw ? _int(m['pms']) : 0;
    if (sw) scanSeq++;
    final fx = [for (final o in (m['fx'] as List? ?? const [])) ?SdrFlag.fromJson(o)];
    // one FPV flag a transmitter, on its strongest mark: the Recon holds each mark it named for a
    // while, so the ones a transmitter spills onto round its channel (found before its own, as a
    // sweep goes on) are not flagged; the 5.8 FPV scan: FPV only (a firmware before it marked
    // Wi-Fi, BLE and cell there too, and they cluttered it)
    final tx = sdrFpvFlagged(fx), scan = sw && fpvScan;
    flags = [for (final f in fx) if (f.fpv ? tx.contains(f) : !scan) f];
    _alerts(t);
    final p = peak;
    if (p == null || p.length != d.length) {
      peak = Uint8List.fromList(d);
    } else {
      for (var i = 0; i < d.length; i++) {
        if (d[i] > p[i]) p[i] = d[i];
      }
    }
    // a sweep's pass still filling in: the trace and its flags, but the pass makes one row, with
    // its own line
    if (m['part'] == 1 || m['part'] == true) return;
    rows.insert(0, SdrRow(d, t, f, sr, specFloor, sweep: sw));
    rowCount++;
    if (rows.length > maxRows) rows.removeLast();
  }

  /// The FPV flags that alert now (see [onFpvAlert]), in the order they came.
  void _alerts(double t) {
    for (final f in flags) {
      if (!f.fpv || f.label.isEmpty) continue;
      final k = f.label.toUpperCase();
      final seen = _flagSeen[k];
      _flagSeen[k] = t;
      if (seen != null && t - seen <= sdrFlagGoneS) continue; // still there: not new
      final last = _flagAlerted[k];
      if (last != null && t - last < sdrFpvAlertGapS) continue; // a minute a channel at most
      _flagAlerted[k] = t;
      onFpvAlert?.call(f);
    }
    // a time that no longer counts is as good as none: a flag gone that long is new again, an
    // alert that old lets the next one through
    if ((t - _prunedAt).abs() >= sdrFlagGoneS) {
      _prunedAt = t;
      _flagSeen.removeWhere((_, seen) => t - seen > sdrFlagGoneS);
      _flagAlerted.removeWhere((_, at) => t - at >= sdrFpvAlertGapS);
    }
  }

  void _rowsOver() {
    rows.clear();
    rowCount = 0;
    rowEpoch++;
  }

  void clearHold() => peak = spec == null ? null : Uint8List.fromList(spec!);

  /// Forget the session (another board): the alerts' minute a channel is kept, so a link that
  /// drops and comes back does not raise them again.
  void clear() {
    j = {};
    recv = SdrRecv.c5;
    fpvScanEnds++;
    ts = specTs = 0;
    spec = peak = null;
    specMhz = specRate = specSeq = specFloor = 0;
    scanAt = scanPassMs = 0;
    sweep = false;
    flags = const [];
    _flagSeen.clear();
    _rowsOver();
    _bandBuf.clear();
  }

  static int _int(Object? v) => v is num ? v.toInt() : int.tryParse('$v') ?? 0;
}

/// The Recon's `sdr` verbs (sdr_link.h).
class SdrCmd {
  static const status = 'sdr', bands = 'sdr bands', off = 'sdr off';
  static String on([int secs = 30]) => 'sdr on $secs';
  static String stream(int hz) => hz <= 0 ? 'sdr stream off' : 'sdr stream ${hz.clamp(1, 10)}';
  static String band(String id) => 'sdr band $id';
  static String ch(String name) => 'sdr ch $name';
  static const next = 'sdr ch +', prev = 'sdr ch -';
  static String freq(int mhz) => 'sdr freq $mhz';
  static String rate(int msps) => 'sdr rate $msps';

  /// Free tuning at [mhz], [msps] wide (0: as wide as the receiver goes), in one.
  static String goTo(int mhz, int msps) => msps > 0 ? 'sdr goto $mhz $msps' : 'sdr goto $mhz';

  /// The receiver: the PlutoSDR on the display's USB-C, or the C5.
  static String source(bool pluto) => 'sdr source ${pluto ? 'pluto' : 'c5'}';
  static String bins(int n) => 'sdr bins $n';
  static String gain(int g) => g < 0 ? 'sdr gain auto' : 'sdr gain $g';
  static String det(bool max) => 'sdr det ${max ? 'max' : 'mean'}';
  static String hold(bool on) => 'sdr hold ${on ? 'on' : 'off'}';
  static const holdClear = 'sdr hold clear';
  static String usb(bool on) => 'sdr usb ${on ? 'on' : 'off'}';

  /// The 5.8 FPV scan's hop: `fast`, `normal` or `slow` ([sdrHops]).
  static String hop(String speed) => 'sdr hop $speed';
  static const install = 'sdr install', fpvBack = 'sdr fpv';

  /// After a failure (or ESP-SDR missing): look again.
  static const retry = 'sdr retry';

  /// An FPV flag's WATCH: the Recon's C5 leaves the SDR for its FPV receiver on [ch] and shows
  /// the video over the paused spectrum.
  static String watch(String ch) => 'sdr watch $ch';

  /// Back from a WATCH: `sdr watch off` ends it (a bare `sdr on` only holds the session on the
  /// Recon's firmware), then `sdr on` for the SDR again.
  static const watchOff = 'sdr watch off', resume = 'sdr on';
}

/// The Recon's 5.8 FPV scan (SCAN FPV, the view's strip): a sweep that names every FPV channel
/// it hears along its spectrum, started as the band picker starts it (`sdr band mon58`).
const sdrFpvScan = 'mon58';

/// The FPV scan's hops (OPTIONS, HOP SPEED): frames a step and the word `sdr hop` takes. A slower
/// hop stays longer on each channel, so it names an FPV transmitter in fewer passes.
const sdrHops = [(4, 'fast'), (8, 'normal'), (16, 'slow')];

/// The PlutoSDR's widest sweeps (SWEEP, the view's strip): its whole range in three, each band's id and
/// where it ends (MHz). A unit that hears less has those it hears a part of, cut to it.
const sdrWideSweeps = [('low', 1000), ('mid', 3000), ('high', 6000)];

/// The wide sweep of [bands] that [mhz] is in, or the nearest they have; null when they have none.
String? sdrSweepAt(double mhz, List<SdrBand> bands) {
  final have = [for (final (id, hi) in sdrWideSweeps) if (bands.any((b) => b.id == id)) (id, hi)];
  if (have.isEmpty) return null;
  return have.firstWhere((s) => mhz < s.$2, orElse: () => have.last).$1;
}

/// Where the SDR is, for SCAN FPV and SWEEP to come back to: a band's view and the channel zoomed in
/// on, a sweep, or free tuning (the MANUAL band: its centre, span and FFT bins).
class SdrPlace {
  const SdrPlace(this.band, {this.ch = '', this.chi = 0, this.mhz = 0, this.span = 0, this.bins = 0});
  final String band, ch;
  final int chi, mhz, span, bins;

  /// Where [s] is, [mhz] the view's centre (a scroll may be leading the Recon there); null
  /// before its state is heard.
  static SdrPlace? of(SdrState s, int mhz) =>
      !s.heard || s.band.isEmpty ? null : SdrPlace(s.band, ch: s.ch, chi: s.chi, mhz: s.recv.clamp(mhz), span: s.recv.spanNear(s.tuneSpan), bins: s.bins);

  /// Free tuning (the MANUAL band), not a band's view or a sweep.
  bool get free => band == 'manual';

  /// The verbs back there: free tuning its centre, span and FFT bins (`sdr freq`, `sdr rate`,
  /// `sdr bins`); a band its view and the channel picked (`sdr band`, `sdr ch`); a sweep its band.
  List<String> get verbs => free
      ? [SdrCmd.freq(mhz), SdrCmd.rate(span), if (sdrBins.contains(bins)) SdrCmd.bins(bins)]
      : [SdrCmd.band(band), if (chi > 0) SdrCmd.ch(ch)];

  @override
  String toString() => 'SdrPlace($band${chi > 0 ? ' $ch' : ''} $mhz/$span $bins)';
}

// ------------------------------------------------------------------ the phone's session

/// What the phone says when the C5 goes to one of the two and the other goes off (a C5USE line,
/// or one turned on here), as the Recon's own screen says it; and when SIGGEN's START took it
/// (`C5USE {"use":"siggen",...}`: the Recon's own SIGGEN, or TX here).
const sdrOffForFpv = 'SDR off: FPV has the C5', fpvOffForSdr = 'FPV off: the SDR has the C5';
const sdrOffForSiggen = 'SDR off: SIGGEN has the C5', fpvOffForSiggen = 'FPV off: SIGGEN has the C5';

/// The phone's SDR session on a Recon: the SDR view's Turn on (its OFF card, or SCAN FPV) and
/// Turn the SDR off (OPTIONS), or the view left. While it is on and an SDR view is on screen
/// with the app in front, the phone holds the C5 in ESP-SDR (`sdr on 30`, again every 10 s: the
/// Recon lets it go 30 s after the phone's last word) and asks for its spectra at the
/// waterfall's speed (`sdr stream <hz>`). Out of sight (another tab, a page over it: the app
/// keeps hidden pages built, views/shown.dart; or the app in the background) the spectra stop at
/// once (4 to 10 lines a second over Bluetooth, for nobody) and, [sdrLetGoS] later, the C5 is
/// let go (`sdr off`): it goes back to scanning, so the wardrive finds things again. The session
/// stays on: back on screen, the C5 is taken again by itself. It used to be held for as long as
/// the session was on, wherever the phone was: the SDR switched on, then the map, and the
/// wardrive found nothing until the SDR was switched off again.
///
/// With the PlutoSDR as the receiver ([SdrState.pluto]) the session is the same, over the Pluto: the
/// C5 is left to its scanner, or to FPV, so neither switches the other off.
///
/// A model, not the view's state, so FPV can switch it off while the SDR page is out of sight:
/// the C5 runs the SDR or the FPV receiver, never both, and whichever was switched on last has
/// it. Switched on here, the other goes off first, so the Recon has no contest to settle; a
/// C5USE line (the Recon switched one off for the other: its own screen, or another phone)
/// turns the one that went off off here too, with nothing sent. Either way the app says so
/// ([onToast]), and the SDR view's OFF card says why ([offWhy]).
class SdrSession extends ChangeNotifier {
  SdrSession(this.s, {required Future<bool> Function(String line) send, Object? Function()? link}) : _send = send, _link = link ?? (() => null) {
    AppFront.I.addListener(_viewChanged);
    s.onReceiver = () => _send(SdrCmd.bands); // the other receiver's bands
  }

  final SdrState s;
  final Future<bool> Function(String line) _send;

  /// The connection the session goes over: FPV on the same one is this Recon's C5.
  final Object? Function() _link;

  /// The phone holds a session.
  bool get on => _on;
  bool _on = false;

  /// Why the session is off, when the C5 went to FPV ([sdrOffForFpv]: the Recon's C5USE line, or
  /// FPV switched on here) or to SIGGEN ([sdrOffForSiggen]), for the view's OFF card to say; null
  /// when it is on, or was switched off by hand.
  String? get offWhy => _offWhy;
  String? _offWhy;

  /// Spectra a second asked of the Recon while a view is on screen: the waterfall's rows a second.
  int get spectraHz => _hz;
  int _hz = 4;

  /// The SDR views on screen now ([show]).
  final _shown = <Object>{};
  bool get shown => _shown.isNotEmpty;

  /// An SDR view on screen and the app in front ([AppFront]), and the SDR's RX picked, not TX.
  bool get _onView => shown && AppFront.I.value && !_tx;

  /// TX picked on the SDR's screen (SIGGEN, sdr_module.dart): the C5 must run its scanner for it,
  /// so the SDR's views count as off the screen, and the C5 is let go at once ([setTx]).
  bool get tx => _tx;
  bool _tx = false;

  /// TX picked ([v]) or RX again. TX: the spectra stop and the C5 is let go now (`sdr off`), not
  /// [sdrLetGoS] later, and no keepalive is left running: its `sdr on 30` would take the C5 back
  /// from a SIGGEN on the air (the Recon gives the C5 to whichever was switched on last). The
  /// scanner is back 3.5 to 6 s after. RX: a view on screen takes the C5 back for the SDR, as
  /// after any time away ([show]); the session itself stays as it was (on or off) all along.
  void setTx(bool v) {
    if (v == _tx) return;
    _tx = v;
    _viewChanged(); // nothing for the views to redraw: the SDR's are hidden while TX shows
    if (v) _letGoNow();
  }
  bool _wasOnView = false;

  /// The phone holds the C5 now (`sdr on`, again every 10 s): the session on, and on view or
  /// left less than [sdrLetGoS] ago (or its own WATCH on).
  bool get gripped => _gripped;
  bool _gripped = false;

  Timer? _keep, _letGo;

  /// The sessions switched on now: one in the app (a test's boards each have their own).
  static final _holding = <SdrSession>{};

  /// What went off when the C5 went to the other one, for the app to say (a toast; main.dart).
  static void Function(String text)? onToast;

  /// On or off, by hand. On: FPV off first when it is this Recon's C5 (`fpv stream 0`, when it
  /// was asking for the video), then the session, and its spectra while a view is on screen.
  /// Off: the spectra and the session let go (`sdr stream off`, `sdr off`), both on their way
  /// before anything else is sent (FPV's `fpv stream 1` may come next).
  Future<void> setOn(bool v) async {
    if (v == _on) return;
    if (!v) {
      _held(false);
      final stream = _send(SdrCmd.stream(0)), off = _send(SdrCmd.off);
      await stream;
      await off;
      return;
    }
    if (!s.pluto) _fpvOff();
    _held(true);
    _wasOnView = _onView;
    final start = _send(SdrCmd.on(30));
    final stream = _onView ? _send(SdrCmd.stream(_hz)) : null;
    if (stream == null) _letGoLater();
    await start;
    await stream;
    if (s.bands.isEmpty) await _send(SdrCmd.bands);
  }

  /// The receiver ([pluto]: the PlutoSDR on the display's USB-C, else the C5), the session on or off
  /// as it was: the Recon lets the one go and takes the other. To the C5 while it is on, FPV goes off
  /// first, as when it is switched on ([setOn]).
  Future<void> setSource(bool pluto) async {
    if (pluto == s.pluto) return;
    if (!pluto && _on) _fpvOff();
    await _send(SdrCmd.source(pluto));
    if (_on && _onView) await _send(SdrCmd.stream(_hz));
  }

  /// FPV off when it has this Recon's C5, which the SDR is about to take.
  void _fpvOff() {
    if (!_sameC5 || !Fpv.I.enabled) return;
    Fpv.I.setEnabled(false);
    onToast?.call(fpvOffForSdr);
  }

  /// RESUME after a WATCH: the watch over, the SDR again, and its spectra (RESUME is on the view).
  Future<void> resume() async {
    await _send(SdrCmd.watchOff);
    await _send(SdrCmd.resume);
    _on ? _grip(true) : _held(true);
    await _send(SdrCmd.stream(_hz));
  }

  /// [view] on screen ([on]) or not. The spectra come only while one is (and the app is in
  /// front): the first one back on screen asks for them again, and takes the C5 back when it was
  /// let go; the last one gone stops them, and lets the C5 go [sdrLetGoS] later.
  void show(Object view, bool on) {
    on ? _shown.add(view) : _shown.remove(view);
    _viewChanged();
  }

  void _viewChanged() {
    final v = _onView;
    if (v == _wasOnView) return;
    _wasOnView = v;
    if (!_on) return;
    if (v) {
      _letGo?.cancel();
      _letGo = null;
      if (!_gripped) {
        _grip(true);
        _send(SdrCmd.on(30));
      }
      _send(SdrCmd.stream(_hz));
    } else {
      _send(SdrCmd.stream(0));
      _letGoLater();
    }
  }

  /// The C5 let go [sdrLetGoS] after the last view left, unless one came back meanwhile. Its own
  /// WATCH (the FPV picture of one of its marks, a page over the view) is the SDR's: held on.
  void _letGoLater() {
    _letGo?.cancel();
    _letGo = Timer(const Duration(seconds: sdrLetGoS), () {
      _letGo = null;
      if (!_on || !_gripped || _onView) return;
      if (s.watching) return _letGoLater();
      _grip(false);
      _send(SdrCmd.off);
    });
  }

  /// The C5 let go now (TX picked: [setTx]), the session left on: a view on screen takes it back.
  void _letGoNow() {
    _letGo?.cancel();
    _letGo = null;
    if (!_on || !_gripped || _onView) return;
    _grip(false);
    _send(SdrCmd.off);
  }

  /// Holding the C5 ([gripped]): `sdr on 30` again every 10 s (while it shows an FPV channel,
  /// a WATCH, the status: any sdr verb keeps it, and `sdr on` would bring the SDR back).
  void _grip(bool v) {
    if (v == _gripped) return;
    _gripped = v;
    _keep?.cancel();
    _keep = null;
    if (v) _keep = Timer.periodic(const Duration(seconds: 10), (_) => _send(s.watching ? SdrCmd.status : SdrCmd.on(30)));
  }

  /// The waterfall's speed: spectra a second, asked for at once while they come.
  void setSpeed(int hz) {
    _hz = hz;
    notifyListeners();
    if ((_on && shown) || s.streamHz > 0) _send(SdrCmd.stream(hz));
  }

  /// SCAN FPV (the view's strip; SWEEP, on the PlutoSDR): where the SDR was when it started the 5.8
  /// FPV scan, kept for the scan it started ([SdrState.fpvScanEnds] then); here, so the tab's view
  /// and its full screen share it.
  SdrPlace? _fpvBack;
  int _fpvEnds = -1;

  /// SCAN FPV starting the scan from [here] (null: nowhere to go back to).
  void rememberFpv(SdrPlace? here) {
    _fpvBack = here;
    _fpvEnds = s.fpvScanEnds;
  }

  /// Where SCAN FPV goes back to: the place it started this scan from; none when this scan is not
  /// the one it started (on the Recon's own screen, or left and started again since).
  SdrPlace? get fpvBack => _fpvEnds == s.fpvScanEnds ? _fpvBack : null;

  /// [fpvBack], let go of (SCAN FPV switched off).
  SdrPlace? takeFpvBack() {
    final p = fpvBack;
    _fpvBack = null;
    return p;
  }

  /// A C5USE line: the Recon gave its C5 to [use] and switched [off] off. That one goes off here
  /// to match, with nothing sent (the Recon has done it): "sdr", this session (it ended for
  /// everyone who held it; the OFF card says why, [offWhy]); "fpv", FPV when it is this Recon's
  /// C5 (the Recon stopped the phone's video, and FPV must not ask for it again: that would take
  /// the C5 back from the SDR, and the two would fight).
  void c5use(String use, String off) {
    final siggen = use == 'siggen'; // SIGGEN started (the Recon's own screen, or TX here)
    switch (off) {
      case 'sdr':
        _offWhy = siggen ? sdrOffForSiggen : sdrOffForFpv;
        _on ? _held(false) : notifyListeners();
        onToast?.call(_offWhy!);
      case 'fpv':
        if (!_sameC5) return;
        Fpv.I.sdrTookC5();
        onToast?.call(siggen ? fpvOffForSiggen : fpvOffForSdr);
    }
  }

  /// FPV switched on by hand over [link] (fpv.dart): a session on the same connection goes off
  /// first, so the C5 goes from the SDR to FPV with no contest. One on the PlutoSDR stays: the C5
  /// is not its.
  static void fpvOn(Object? link) {
    if (link == null) return;
    for (final x in [..._holding]) {
      if (!identical(x._link(), link) || x.s.pluto) continue;
      x.setOn(false);
      x._offWhy = sdrOffForFpv;
      x.notifyListeners();
      onToast?.call(sdrOffForFpv);
    }
  }

  bool get _sameC5 {
    final l = _link();
    return l != null && identical(l, Fpv.I.backend);
  }

  /// The session on or off, and the C5 held with it ([_grip]). The Recon lets the session go 30 s
  /// after the phone's last word.
  void _held(bool v) {
    _on = v;
    if (v) _offWhy = null;
    _letGo?.cancel();
    _letGo = null;
    _grip(v);
    if (v) {
      _holding.add(this);
    } else {
      _holding.remove(this);
    }
    notifyListeners();
  }

  @override
  void dispose() {
    _keep?.cancel();
    _letGo?.cancel();
    AppFront.I.removeListener(_viewChanged);
    s.onReceiver = null;
    _holding.remove(this);
    super.dispose();
  }
}

/// How long the phone keeps the C5 in ESP-SDR after the last SDR view left the screen (another
/// tab, a page over it, the app in the background): a quick look elsewhere costs no restart of
/// the C5; past it the C5 goes back to scanning (the wardrive's Wi-Fi), and comes back to the SDR
/// by itself when a view is on screen again.
const sdrLetGoS = 5;

/// The spans ESP-SDR offers on the C5, MS/s (index: the rate code), and the FFT sizes.
const sdrSpans = [80, 40, 20, 10, 8, 4];

/// Where a drag of [dx] px across a plot [w] px wide tunes a span of [rateHz] centred on [mhz]:
/// the picture follows the finger, so a drag to the right brings lower frequencies into view;
/// on the receiver's axis ([SdrRecv.axis]), so on the C5 it goes straight across the gap between
/// its two ranges and stops at 2095 and 6000.
int sdrDragMhz(int mhz, int rateHz, double dx, double w, {SdrRecv recv = SdrRecv.c5}) =>
    w <= 0 ? mhz : recv.fromAxis(recv.axis(mhz.toDouble()) - dx * rateHz / 1e6 / w).round();
const sdrBins = [256, 512, 1024, 2048];

/// The waterfall's speeds: spectra the phone asks of the Recon a second (`sdr stream`), a row
/// each. (The Recon's own screen keeps its own speed; no verb sets it from here.)
const sdrSpeeds = [2, 4, 8, 10];

/// What the C5 really receives, MHz: 2095 to 2715 and 4730 to 6000, nothing else (measured on
/// the board with its own clock harmonics). The Recon tunes nowhere else: a frequency outside
/// them goes to the nearest edge.
const sdr24Lo = 2095, sdr24Hi = 2715, sdr5Lo = 4730, sdr5Hi = 6000;
const sdrCover = [(sdr24Lo, sdr24Hi), (sdr5Lo, sdr5Hi)];

/// What one of the SDR's receivers hears (MHz, its ranges in order) and the spans it shows (MHz,
/// the widest first): the C5's two ranges at ESP-SDR's rates, or a PlutoSDR's one range, as the
/// unit itself says it (70 to 6000 opened up, 325 to 3800 as some are sold).
class SdrRecv {
  const SdrRecv(this.ranges, this.spans, {this.pluto = false});
  final List<(int, int)> ranges;
  final List<int> spans;

  /// The PlutoSDR on the display's USB-C; else the C5.
  final bool pluto;

  static const c5 = SdrRecv(sdrCover, sdrSpans);

  /// A PlutoSDR that has said nothing of itself yet.
  static const anyPluto = SdrRecv([(70, 6000)], [56, 40, 20, 10, 5, 3], pluto: true);

  /// The receiver a state line is about: its r, and on the Pluto rx and sps.
  static SdrRecv of(Map<String, dynamic> j) {
    if (j['r'] != 'pluto') return c5;
    final rx = [for (final v in j['rx'] is List ? j['rx'] as List : const []) if (v is num) v.toInt()];
    final sps = [for (final v in j['sps'] is List ? j['sps'] as List : const []) if (v is num && v > 0) v.toInt()]
      ..sort((a, b) => b.compareTo(a));
    return SdrRecv(
      rx.length == 2 && rx[0] > 0 && rx[1] > rx[0] ? [(rx[0], rx[1])] : anyPluto.ranges,
      sps.isEmpty ? anyPluto.spans : sps,
      pluto: true,
    );
  }

  /// The lowest and the highest it tunes, MHz.
  int get lo => ranges.first.$1;
  int get hi => ranges.last.$2;

  /// What it hears, in words: 2095 to 2715 and 4730 to 6000 MHz.
  String get words => '${ranges.map((r) => '${r.$1} to ${r.$2}').join(' and ')} MHz';

  bool hears(num mhz) => ranges.any((r) => mhz >= r.$1 && mhz <= r.$2);

  /// A frequency's place on the one axis a scroll moves along (the Recon's sdr_recv_axis): the
  /// ranges meet there (the C5's 2715 and 4730 one point), a gap and either end held at the
  /// nearest edge.
  double axis(double mhz) {
    var at = lo.toDouble();
    for (final (a, b) in ranges) {
      if (mhz <= a) return at;
      if (mhz <= b) return at + mhz - a;
      at += b - a;
    }
    return at;
  }

  /// The frequency at [v] on that axis (sdr_recv_from_axis), from one end of it to the other.
  double fromAxis(double v) {
    var at = lo.toDouble();
    for (final (a, b) in ranges) {
      if (v <= at + b - a) return math.max(a.toDouble(), a + v - at);
      at += b - a;
    }
    return hi.toDouble();
  }

  /// Either end of the axis.
  double get axisLo => axis(lo.toDouble());
  double get axisHi => axis(hi.toDouble());

  /// Where the Recon tunes when asked for [mhz]: the nearest edge of the nearer range when it is
  /// outside them.
  int clamp(int mhz) {
    var best = lo;
    for (final (a, b) in ranges) {
      final at = mhz.clamp(a, b);
      if (at == mhz) return mhz;
      if ((at - mhz).abs() <= (best - mhz).abs()) best = at;
    }
    return best;
  }

  /// The span it shows nearest [mhz].
  int spanNear(int mhz) => spans.reduce((a, b) => (b - mhz).abs() < (a - mhz).abs() ? b : a);

  /// The span a pinch steps to from [span]: [narrower] the next one down, else up; null at
  /// either end.
  int? step(int span, bool narrower) {
    final k = spans.indexOf(spanNear(span)) + (narrower ? 1 : -1);
    return k < 0 || k >= spans.length ? null : spans[k];
  }
}

/// The frequency (MHz) at column [c] (0 .. n) of a span of [rateHz] centred on [mhz].
double sdrColMhz(int mhz, int rateHz, int n, double c) => mhz - rateHz / 2e6 + c * rateHz / 1e6 / n;

/// A hold slid by [bins] (a retune [bins] higher: what was at bin i + bins is at i now);
/// the bins the new tuning brings in start at 0.
Uint8List sdrSlide(Uint8List p, double bins) {
  final k = bins.round();
  final out = Uint8List(p.length);
  for (var i = 0; i < p.length; i++) {
    final j = i + k;
    if (j >= 0 && j < p.length) out[i] = p[j];
  }
  return out;
}

/// The plot's bottom (power code) for a spectrum: [sdrFloorRoom] codes under the floor, so the noise
/// sits just over the plot's foot with no empty band under it (it was 16 codes, 8 dB: an eighth of
/// the plot empty under the trace), or higher when the strongest would not fit 10 dB under the top
/// of a [range]-code window.
int sdrScaleBottom(Uint8List? spec, int floor, {int range = 140}) {
  var mx = 0;
  for (final v in spec ?? Uint8List(0)) {
    mx = math.max(mx, v);
  }
  return math.max(0, math.max(floor - sdrFloorRoom, mx + 20 - range));
}

/// The room under the noise floor on the plot: 6 codes, 3 dB.
const sdrFloorRoom = 6;

// ------------------------------------------------------------------ the channels ticked

/// A channel family on the spectrum's ruler (cell: the cellular bands and 4.9 GHz public safety).
enum SdrChanKind { wifi, ble, fpv, cell, other }

/// A channel ticked under the spectrum: the band in view's own, the 5.8 GHz FPV bands', and on a
/// view with no channels of its own (MANUAL) Wi-Fi's numbers and BLE's advertising channels; and
/// the cellular bands, each a bar over its extent ([hi]).
class SdrChan {
  const SdrChan(this.kind, this.name, this.mhz, {this.hi = 0, this.rank = 1, this.named = true, this.row = 0});
  final SdrChanKind kind;
  final String name;

  /// The channel's frequency; a band's bottom.
  final int mhz;

  /// A band's top (MHz): it is ticked as a bar from [mhz] to here. 0: a channel, one tick.
  final int hi;
  bool get isBand => hi > 0;

  /// Which labels stay when they would collide: 0 first (Wi-Fi 1, 6 and 11, BLE 37 to 39,
  /// Raceband), then 1, then 2.
  final int rank;

  /// Whether its name is drawn at all (the FPV bands but Raceband only on a span of 120 MHz or
  /// less); a tick either way.
  final bool named;

  /// The ruler's row: 0 the band's own (or Wi-Fi's and BLE's), 1 the FPV bands', 2 the cellular
  /// bands', 3 a band inside one of those (B30 in B40, PS4.9 in n79).
  final int row;

  @override
  String toString() => isBand ? '$name@$mhz-$hi' : '$name@$mhz';
}

/// The cellular bands, and 4.9 GHz public safety, as the Recon's screen bars them. The C5 hears
/// B1/66 2110 to 2200 (B1's downlink to 2170, B4 and B66's to 2200), B40 2300 to 2400 and B30
/// 2350 to 2360 inside it, n41 2496 to 2690, n79 4400 to 5000 (heard from 4730) and PS4.9 4940
/// to 4990 inside it. A cell flag names its band by these names. The PlutoSDR also the downlinks
/// under them, 617 to 1995, and n77 3300 to 4200 with B48 inside it.
const sdrCellBands = [
  SdrChan(SdrChanKind.cell, 'B71', 617, hi: 652, row: 2),
  SdrChan(SdrChanKind.cell, 'B12', 729, hi: 746, row: 2),
  SdrChan(SdrChanKind.cell, 'B13', 746, hi: 756, row: 2),
  SdrChan(SdrChanKind.cell, 'B14', 758, hi: 768, row: 2),
  SdrChan(SdrChanKind.cell, 'B20', 791, hi: 821, row: 2),
  SdrChan(SdrChanKind.cell, 'B5', 869, hi: 894, row: 2),
  SdrChan(SdrChanKind.cell, 'B8', 925, hi: 960, row: 2),
  SdrChan(SdrChanKind.cell, 'B3', 1805, hi: 1880, row: 2),
  SdrChan(SdrChanKind.cell, 'B2', 1930, hi: 1995, row: 2),
  SdrChan(SdrChanKind.cell, 'B1/66', 2110, hi: 2200, row: 2),
  SdrChan(SdrChanKind.cell, 'B40', 2300, hi: 2400, row: 2),
  SdrChan(SdrChanKind.cell, 'B30', 2350, hi: 2360, row: 3),
  SdrChan(SdrChanKind.cell, 'n41', 2496, hi: 2690, row: 2),
  SdrChan(SdrChanKind.cell, 'n77', 3300, hi: 4200, row: 2),
  SdrChan(SdrChanKind.cell, 'B48', 3550, hi: 3700, row: 3),
  SdrChan(SdrChanKind.cell, 'n79', 4400, hi: 5000, row: 2),
  SdrChan(SdrChanKind.cell, 'PS4.9', 4940, hi: 4990, row: 3),
];

/// The 5.8 GHz FPV bands, Raceband first (it is named first), as fpv.dart has them.
const sdrFpvBands = ['R', 'F', 'A', 'B', 'E', 'L'];

/// The FPV bands are ticked whenever this much (MHz) is in view.
const sdrFpvLo = 5300, sdrFpvHi = 5960;

/// The FPV bands' other than Raceband are named only on a span this narrow (MHz) or narrower.
const sdrFpvNamedSpan = 120;

/// Wi-Fi's channels (2.4 GHz 1 to 14, the 5 GHz numbers, the bottom of 6E: 6E1, 6E5 and 6E9) and
/// BLE's advertising channels: ticked on a view with no channels of its own.
final List<SdrChan> sdrPlainChannels = [
  for (var c = 1; c <= 13; c++) SdrChan(SdrChanKind.wifi, '$c', 2407 + 5 * c, rank: const {1, 6, 11}.contains(c) ? 0 : (c.isOdd ? 1 : 2)),
  const SdrChan(SdrChanKind.wifi, '14', 2484, rank: 2),
  for (final c in [for (var c = 36; c <= 64; c += 4) c, for (var c = 100; c <= 144; c += 4) c, for (var c = 149; c <= 177; c += 4) c])
    SdrChan(SdrChanKind.wifi, '$c', 5000 + 5 * c),
  for (final c in const [1, 5, 9]) SdrChan(SdrChanKind.wifi, '6E$c', 5950 + 5 * c),
  for (final c in const [('37', 2402), ('38', 2426), ('39', 2480)]) SdrChan(SdrChanKind.ble, c.$1, c.$2, rank: 0),
];

/// Every 5.8 GHz FPV channel: R1 .. R8, F1 .. F8, A, B, E, L.
final List<(String, int)> sdrFpvChannels = [
  for (final b in sdrFpvBands)
    for (var i = 0; i < 8; i++) ('$b${i + 1}', fpvMhz[fpvBands.indexOf(b) * 8 + i]),
];

/// The channels ticked on a view from [lo] to [hi] MHz: [band]'s own, named (or, when it has
/// none and is no sweep, Wi-Fi's and BLE's advertising channels in view), on a row of their own
/// the 5.8 GHz FPV bands' whenever 5300 to 5960 MHz is in view, Raceband named first and the
/// others named only on a span of 120 MHz or less, and on rows of their own the cellular bands
/// any part of which is in view.
List<SdrChan> sdrMarked(double lo, double hi, {SdrBand? band, bool sweep = false}) {
  bool inView(num f) => f >= lo && f <= hi;
  final out = <SdrChan>[];
  final own = band?.channels ?? const <(String, int)>[];
  if (own.isNotEmpty) {
    final kind = band!.isBle
        ? SdrChanKind.ble
        : band.isFpv
        ? SdrChanKind.fpv
        : band.isWifi
        ? SdrChanKind.wifi
        : SdrChanKind.other;
    for (final (n, f) in own) {
      if (!inView(f)) continue;
      final rank = switch (kind) {
        SdrChanKind.ble => sdrBleAdv(n) ? 0 : 2,
        SdrChanKind.wifi => band.id == 'wifi24' ? (const {'1', '6', '11'}.contains(n) ? 0 : (n == '14' ? 2 : 1)) : 1,
        _ => 0,
      };
      out.add(SdrChan(kind, n, f, rank: rank));
    }
  } else if (!sweep) {
    out.addAll([for (final c in sdrPlainChannels) if (inView(c.mhz)) c]);
  }
  if (hi >= sdrFpvLo && lo <= sdrFpvHi) {
    final have = {for (final c in out) if (c.kind == SdrChanKind.fpv) c.name};
    final narrow = hi - lo <= sdrFpvNamedSpan;
    for (final (n, f) in sdrFpvChannels) {
      if (!inView(f) || have.contains(n)) continue;
      final race = n.startsWith('R');
      out.add(SdrChan(SdrChanKind.fpv, n, f, rank: race ? 0 : 1, named: race || narrow, row: 1));
    }
  }
  out.addAll([for (final c in sdrCellBands) if (c.hi >= lo && c.mhz <= hi) c]);
  out.sort((a, b) => a.mhz.compareTo(b.mhz));
  return out;
}

/// Which labels to draw where they would collide: [centres] (px) and [widths] of the labels,
/// [ranks] (lower first); each placed one kept [gap] px clear of the others, inside [lo] to
/// [hi]. Then by rank and left to right, so Wi-Fi 1, 6 and 11 stay when 2 to 5 cannot.
List<bool> sdrPlaceLabels(List<double> centres, List<double> widths, List<int> ranks, {double gap = 3, double lo = -double.infinity, double hi = double.infinity}) {
  final n = centres.length;
  final order = List<int>.generate(n, (i) => i)..sort((a, b) => ranks[a] != ranks[b] ? ranks[a].compareTo(ranks[b]) : centres[a].compareTo(centres[b]));
  final placed = <(double, double)>[];
  final out = List<bool>.filled(n, false);
  for (final i in order) {
    final a = centres[i] - widths[i] / 2, b = centres[i] + widths[i] / 2;
    if (a < lo || b > hi) continue;
    if (placed.any((p) => a < p.$2 + gap && b > p.$1 - gap)) continue;
    placed.add((a, b));
    out[i] = true;
  }
  return out;
}
