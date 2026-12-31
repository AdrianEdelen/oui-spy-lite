part of 'wardrive.dart';

// When a drive begins and ends in a car (car mode: [Wardrive.oneDrive]).
//
// On a phone a board unplugged ends its wardrive. In a car the plug is loose, the engine goes off at a pump, the
// radio starts again when it likes, and the Recon goes on hearing by its battery wherever the car stands. So there:
//
// - a drive goes on through all of that, and is over after [wdSessionGapS] without a live line of the Recon's,
//   whatever it still has to send. The next line begins another. In MANUAL only STOP ends one;
// - what the Recon kept and sends now ([_tripKept]) goes to the drive it was heard in: this one from when the radio
//   came on (five minutes back at most), else the one before, whose end moves only as far as this radio knew where
//   it was. So no drive begins the evening before, and nothing that was found is lost;
// - STOP holds, over a power cut too, until START or the next trip: the Recon itself silent for [wdTripGapS] (its
//   link alone says nothing, USB and Bluetooth come and go). What it hears meanwhile is in no drive;
// - a pause is over with its drive: the Recon silent for [wdSessionGapS];
// - a radio that does not know what day it is waits a moment for somebody who does ([_dated]), or begins a new
//   drive; and what was stamped by a wrong clock is dated anew when the clock is put right ([Wardrive.clockSet]).

/// The Recon silent this long in a car (s): the next trip. A shorter time is a loose plug, or a stop at a pump.
const wdTripGapS = 300.0;

extension _WdTrip on Wardrive {
  /// When the Recon was last heard, as far as that is known.
  double get _said => math.max(_boardSaid, math.max(paused ? _pausedAt : 0, _heldAt));

  /// A line of the Recon's came at [t], any line: its report every few seconds as much as what it hears.
  void _tripLine(double t) {
    if (Wardrive.oneDrive()) {
      final quiet = t - _said;
      if (_held && quiet > wdTripGapS) _freeAt = _tripSince(t);
      final c = current;
      if (c != null && paused && !c.remote && mode == WdMode.always && quiet > wdSessionGapS) _end(c, c.last);
      if (_held || paused) _stateChanged(); // (within half a minute: how long it was silent is known after a power cut)
    }
    _boardSaid = math.max(_boardSaid, t);
  }

  bool get _held => _heldAt > _freeAt;

  /// The drive [c] is over at [t]: AUTO, and the Recon silent too long.
  bool _tripOver(WdSession c, double t) => mode == WdMode.always && t - (paused ? math.max(c.last, _said) : c.last) > wdSessionGapS;

  /// Where a trip that is noticed at [now] began at the earliest: the radio came on, a few minutes ago at most.
  double _tripSince(double now) => math.max(math.max(now - wdTripGapS, now - SteadyClock.I.awake), _freeAt);

  /// The drive a line heard live at [now] goes to.
  WdSession? _tripLive(double now) {
    var c = current;
    if (c != null && (c.remote || _tripOver(c, now))) {
      _end(c, c.last);
      c = null;
    }
    if (c != null) return paused ? null : c;
    return mode == WdMode.always && !_held ? _newRun(now) : null;
  }

  /// The drive a line goes to that the Recon kept, heard at [at].
  WdSession? _tripKept(double at) {
    final now = _now();
    var c = current;
    if (c != null && (c.remote || _tripOver(c, now))) {
      _end(c, c.last);
      c = null;
    }
    if (_heldAt > 0 && at >= _heldAt && (_held || at < _freeAt)) return null; // after a STOP
    if (c != null && at >= c.start) return paused && at >= _pausedAt ? null : c;
    if (mode != WdMode.always) return null; // before START
    if (c != null && at >= (_tripFrom ?? c.start)) {
      c.start = at;
      return c;
    }
    if (c == null && !_held && at >= _tripSince(now)) return _newRun(at);
    return _tripBefore(at);
  }

  /// The last drive of this radio's that had begun by [at], and is over.
  WdSession? _tripBefore(double at) {
    final was = _before;
    if (was != null && at >= was.$1.start && at < was.$2 && was.$1.ended && identical(sessions[was.$1.id], was.$1)) return was.$1;
    WdSession? b;
    var till = double.infinity;
    for (final s in sessions.values) {
      if (s.remote) continue;
      if (s.start > at) {
        till = math.min(till, s.start);
      } else if (s.ended && (b == null || s.start > b.start)) {
        b = s;
      }
    }
    if (b == null) return null;
    _before = (b, till);
    _late.add(b.id);
    return b;
  }

  /// A line heard at [at] is in [s].
  void _lastOf(WdSession s, double at) {
    if (!s.ended) {
      s.last = math.max(s.last, at);
      return;
    }
    // one that is over: its end moves as far as this radio was on and knew where it was. What the Recon heard with
    // the car parked is no part of its time
    if (at > s.last && whereAt(at) != null) {
      s.last = at;
      s.end = math.max(s.end!, at);
    }
    _dirty.add(s.id);
  }

  /// A catch-up is over: the files of the drives before that got something from it are written again.
  void _tripCaught() {
    if (_late.isEmpty || replay.pending) return;
    for (final id in [..._late]) {
      if (sessions[id] case final s? when s.ended) unawaited(_backupSaved(s));
    }
    _late.clear();
    _before = null;
  }

  // ---- the day

  /// The time is known, or nobody could tell it in time ([Wardrive.dayWait]): then a new drive begins, and a STOP holds
  /// no longer. (What the Recon says meanwhile is in the console, or asked for again: wd_replay.dart.)
  Future<void> _dated(Console c, int gen) async {
    final clock = SteadyClock.I;
    if (_dayAsked || !clock.car || clock.known != null) return;
    final since = Stopwatch();
    while (gen == _gen && clock.car) {
      if (clock.known != null) {
        _dayAsked = true;
        clock.now(); // (put right now: what was stamped before this line is dated anew)
        checkIdle();
        return;
      }
      if (!since.isRunning && c.ring.any((l) => l.src != 'phone')) since.start();
      if (since.elapsed >= Wardrive.dayWait) {
        _dayAsked = true;
        final s = current;
        if (s != null && !s.remote && mode == WdMode.always) _end(s, s.last);
        if (_held) _freeAt = _now();
        _stateChanged(now: true);
        return;
      }
      await Future<void>.delayed(const Duration(milliseconds: 200));
    }
  }

  // ---- the clock put right

  /// What [Wardrive.clockSet] says, of everything kept: at once what the drive goes by, then the devices and their
  /// sightings, in the writer's turn, once what was pending is written.
  void _redate(double from, double to, double by) {
    double at(double t) => t >= from && t <= to ? t + by : t;
    final moved = <String>{?currentId};
    for (final s in sessions.values) {
      if (s.remote) continue;
      final was = (s.start, s.last, s.end);
      s
        ..start = at(s.start)
        ..last = at(s.last);
      if (s.end case final e?) s.end = at(e);
      if ((s.start, s.last, s.end) == was) continue;
      moved.add(s.id);
      _runChanged(s);
      if (s.ended) _dirty.add(s.id);
    }
    _before = null;
    for (var i = 0; i < trailTs.length; i++) {
      trailTs[i] = at(trailTs[i]);
    }
    for (var i = 0; i < _hist.length; i++) {
      final (t, f) = _hist[i];
      if (at(t) != t) _hist[i] = (at(t), f);
    }
    fixTs = at(fixTs);
    boardTs = at(boardTs);
    phoneLiveTs = at(phoneLiveTs);
    lastLine = at(lastLine);
    _goodTs = at(_goodTs);
    _phAt = at(_phAt);
    _offAt = at(_offAt);
    _pausedAt = at(_pausedAt);
    _heldAt = at(_heldAt);
    _freeAt = at(_freeAt);
    _boardSaid = at(_boardSaid);
    if (_tripFrom case final t?) _tripFrom = at(t);
    _lastConsoleTs = at(_lastConsoleTs);
    for (final m in [nodeLast, _byNode]) {
      m.updateAll((_, t) => at(t));
    }
    replay.redate(at);
    miles._redate(at);
    _stateChanged(now: true);
    _notify();

    final db = _db;
    if (db == null) {
      _redateDevices(at);
      for (final s in sessions.values) {
        for (var i = 0; i < s.obs.length; i++) {
          final t = at(s.obs[i].ts);
          if (t != s.obs[i].ts) s.obs[i] = s.obs[i].at(t);
        }
      }
      return _mapsAgain();
    }
    unawaited(
      db
          .flush()
          .then(
            (_) => db.run((x) async {
              final b = x.batch(), w = [from, to];
              String col(String c) => '$c = CASE WHEN $c BETWEEN ? AND ? THEN $c + ? ELSE $c END';
              final set = [col('first_ts'), col('last_ts'), col('rnow_ts')].join(', '), args = [...w, by, ...w, by, ...w, by];
              b.rawUpdate('UPDATE wd_dev SET $set WHERE last_ts >= ?', [...args, from]);
              b.rawUpdate('UPDATE wd_obs SET ts = ts + ? WHERE ts BETWEEN ? AND ?', [by, ...w]);
              for (final id in moved) {
                b.rawUpdate('UPDATE wd_run_dev SET $set WHERE run = ? AND last_ts >= ?', [...args, id, from]);
                // (in two steps: one point may move to where the next one still is)
                b.rawUpdate('UPDATE wd_track SET ts = -(ts + ?) WHERE run = ? AND ts BETWEEN ? AND ?', [by, id, ...w]);
                b.rawUpdate('UPDATE wd_track SET ts = -ts WHERE run = ? AND ts < 0', [id]);
              }
              await b.commit(noResult: true);
              _redateDevices(at); // (all that was pending is written: nothing is made up from a line of before)
            }),
          )
          .then((_) => _mapsAgain(), onError: (Object e) => debugPrint('wardrive: the clock put right: $e')),
    );
  }

  /// The devices in memory, each once.
  void _redateDevices(double Function(double t) at) {
    for (final d in <WdDevice>{...devices.values, ...flagged.values, for (final s in sessions.values) ...s.devices.values}) {
      d
        ..first = at(d.first)
        ..last = at(d.last)
        ..rssiNowTs = at(d.rssiNowTs);
    }
  }
}
