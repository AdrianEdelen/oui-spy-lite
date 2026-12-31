// The app's one reading of the clock.
//
// On a phone or a computer it is the device's clock and nothing else. A car's radio is another matter (car
// mode, [SteadyClock.car]): a cheap one forgets the date with the ignition and starts in 2018 until its GPS or
// a network puts it right, one set by hand is seconds or hours off, and either may be put right while you
// drive. So there:
//
// - the time never goes back while the app runs. With the clock set back, what had just been heard lay in the
//   time to come: the drive's track and its miles stood still until that time came round again, a thing
//   heard once stayed "now", and one heard again raised no alert;
// - a date from before this app was made is no date, nor is one from well before the last time the app knew (a
//   radio starts at the day its maker built it, which may lie after this app was made). Until a better one comes it
//   goes on from the last time it knew, then by the Recon's clock ([told]: its battery keeps it) or the
//   satellites' time, so no drive begins in 2018;
// - put right by a minute or more, it says so ([onSet]): what was stamped by the wrong time is dated anew;
// - a fix is as old as it took to get here ([took]), not as old as the radio's clock makes it: by a clock ten
//   seconds off the satellites' each fix reached the Recon too old to use, and it had no GPS at all.
import 'dart:ffi';
import 'dart:io';
import 'dart:math' as math;

import 'package:ffi/ffi.dart';

/// Seconds since 1970, as the app goes by them.
double clockNow() => SteadyClock.I.now();

/// The same as a date and time.
DateTime timeNow() => SteadyClock.I.date();

/// Of a time that was kept: it is yet to come by the clock as it is now ([at]), by more than two clocks differ. The
/// device's clock was ahead when it was kept and has been set back since. (A clock without a date says nothing of it.)
bool toCome(double t, [double? at]) {
  final now = at ?? clockNow();
  return t > now + 120 && now >= SteadyClock.madeS;
}

/// [t], or a quarter of an hour ago if it is yet to come ([toCome]). Left so, a drone long gone flew on the map until
/// its time came round, a drive was never over, and a device heard again raised no alert.
double past(double t, [double? at]) => toCome(t, at) ? (at ?? clockNow()) - 900 : t;

/// The clock put right: what the app stamped [from] .. [to] (by its time till now) was [by] seconds later.
typedef ClockSet = void Function(double from, double to, double by);

class SteadyClock {
  SteadyClock({DateTime Function()? wall, double Function()? run, double Function()? awakeRun})
    : _wall = wall ?? DateTime.now,
      _run = run ?? _running,
      _awakeRun = awakeRun ?? run ?? _awakeRunning,
      _sleepless = run != null || _bootTime != null;

  /// The app's one. (A test may put its own there.)
  static SteadyClock I = SteadyClock();

  // ---- the time that passes

  static final _watch = Stopwatch()..start();
  static double _awakeRunning() => _watch.elapsedMicroseconds / 1e6;
  static double _running() => _bootTime?.call() ?? _awakeRunning();

  /// Android's time since the radio was switched on, its sleep in it (CLOCK_BOOTTIME: a [Stopwatch] stands still
  /// meanwhile, and a night asleep read as the clock set ahead); null anywhere else.
  static final double Function()? _bootTime = () {
    if (!Platform.isAndroid) return null;
    try {
      final f = DynamicLibrary.open('libc.so').lookupFunction<Int Function(Int, Pointer<_Time>), int Function(int, Pointer<_Time>)>('clock_gettime', isLeaf: true);
      final t = calloc<_Time>(); // (the one, for as long as the app runs)
      double read() {
        f(7, t);
        return t.ref.s + t.ref.ns / 1e9;
      }

      return f(7, t) == 0 && read() > 0 ? read : null;
    } catch (_) {
      return null;
    }
  }();

  final DateTime Function() _wall;
  final double Function() _run; // the time that passed, asleep or not (where the device can tell)
  final double Function() _awakeRun; // the same less its sleep
  final bool _sleepless;

  /// The time that has passed since some moment long ago: it goes on alone, whatever the clock is set to.
  double get ran => _run();

  late double _slept = _run() - _awakeRun();
  double _wokeAt = 0; // by [_run]
  void _seeSleep(double run) {
    final slept = run - _awakeRun();
    if (slept - _slept > 20) _wokeAt = run;
    _slept = slept;
  }

  /// How long the radio has been on: since it was switched on, or woke (as [now] is read every second).
  double get awake {
    final run = _run();
    _seeSleep(run);
    return run - _wokeAt;
  }

  // ---- the time of day

  /// Car mode is on (CarScreen, main.dart).
  bool get car => _car;
  bool _car = false;
  set car(bool on) {
    if (on != _car) _off = _from = double.negativeInfinity;
    _car = on;
  }

  /// This was written on 2026-12-01: no date from before it is right, nor one 20 years on.
  static const madeS = 1796083200.0;
  static bool dated(double t) => t >= madeS && t < madeS + 20 * 365 * 86400;

  double _off = double.negativeInfinity; // the app's time less the time that passed
  double _from = double.negativeInfinity; // since when it is what it is
  double _knew = madeS; // the last time known at the start
  double? _oddWas;

  /// The last time the app knew, kept from the run before ([toKeep]), and what it did not believe then ([odd]).
  void knew(double? t, [double? oddWas]) {
    if (t != null && dated(t)) _knew = t;
    _oddWas = oddWas;
  }

  /// [t] was kept by the app too: going on from the last time it knew, it goes on from after that.
  void seen(double t) {
    if (!_car || known != null || !dated(t)) return;
    final at = now();
    if (t + 1 <= at || t > at + 3600) return; // (the time is kept each minute: one well past that is no time that was)
    _knew = t + 1;
    _start = _run();
    _off = _knew - _start!;
    _from = _knew;
  }

  /// Whether the device's clock ([wall]) is to be believed: a date, and none from a day or more before the last time
  /// known, unless it goes with another clock or has gone on since it was not believed: one that starts at the same
  /// day each time is its maker's, one that goes on is right, and the last time known was not.
  bool _sure(double wall) {
    if (!dated(wall)) return false;
    if (wall >= _knew - _day) return true;
    final other = _other;
    if (other != null) return (wall - other).abs() < 90;
    return _oddWas != null && (wall - _run() - _oddWas!).abs() > 600;
  }

  static const _day = 86400.0;

  /// When the device was switched on by its own clock, as long as that has a date that is not believed; else null.
  double? get odd {
    final wall = _s(_wall());
    return dated(wall) && !_sure(wall) ? wall - _run() : null;
  }

  double? get _other => _sky ?? _told;
  double? get _sky {
    final best = _best;
    final t = best == null ? null : best + _lagS + _run();
    return t != null && dated(t) ? t : null;
  }

  double? _toldOff;
  double? get _told => _toldOff == null ? null : _toldOff! + _run();

  /// The Recon's clock says [t] (car_mode.dart): the app's own time from before, or its satellites'.
  void told(double t) {
    if (dated(t) && t >= _knew - _day) _toldOff = t - _run();
  }

  /// The right time as far as it can be told; null when it cannot.
  double? get known {
    final wall = _s(_wall());
    return _sure(wall) ? wall : _other;
  }

  /// The date is right beyond doubt: a phone's, or one another clock agrees with.
  bool get agreed => !_car || switch (_other) {
    final o? => (now() - o).abs() < _day,
    null => false,
  };

  /// The time to keep for a start without a date.
  double get toKeep => known ?? now();

  static double _s(DateTime t) => t.millisecondsSinceEpoch / 1000;

  double now() {
    final wall = _s(_wall()); // read first: whatever comes between the two makes it earlier, never later
    if (!_car) return wall;
    final run = _run(), off = _sure(wall) ? wall - run : (_other ?? _knew + run - (_start ??= run)) - run;
    _seeSleep(run);
    if (off > _off) {
      final was = _off, from = _from;
      _off = off;
      if (from.isInfinite) {
        _from = run + off;
      } else if (off - was >= _setS && _sleepless) {
        _from = run + off;
        final set = (from - 0.01, run + was + 0.01, off - was); // (what was stamped is rounded)
        _sets.add(set);
        for (final f in [...onSet]) {
          f(set.$1, set.$2, set.$3);
        }
      }
    }
    return ((run + _off) * 1000).roundToDouble() / 1000;
  }

  double? _start; // when it began to go on from the last time known, by [_run]

  DateTime date() => _car ? DateTime.fromMillisecondsSinceEpoch((now() * 1000).round()) : _wall();

  /// Told as it is put right by [_setS] or more, before anyone reads the new time.
  final onSet = <ClockSet>[];
  static const _setS = 60.0;
  final _sets = <(double, double, double)>[];

  /// What the app's clock said once ([t], read as a thing happened), as the time it was.
  double right(double t) {
    for (final (from, to, by) in _sets) {
      if (t >= from && t <= to) t += by;
    }
    return t;
  }

  // ---- the satellites' time

  /// Of the last fixes, the satellites' time less the time that had passed when each came: the most is the one
  /// that came quickest.
  final _fixes = <double>[];
  double? _odd; // one that is not in step with them
  double _lastAt = 0;
  static const _keep = 60, _near = 1.5, _inStep = 0.5;

  /// What the quickest fix takes from the satellites' second to the app.
  static const _lagS = 0.2;

  double? get _best => _fixes.isEmpty ? null : _fixes.reduce(math.max);

  /// When, by the app's time, a fix was taken that the satellites timed [at]. Not in a car: [at] itself.
  double took(double at) {
    if (!_car) return at;
    final d = at - _run();
    if ((at - _lastAt).abs() > 0.2) {
      // (the same fix comes on more than one stream)
      _lastAt = at;
      final best = _best;
      if (best != null && (d - best).abs() < _near) {
        _fixes.add(d);
        if (_fixes.length > _keep) _fixes.removeAt(0);
      } else if (_odd != null && (d - _odd!).abs() < _inStep) {
        // two, as far apart as the time that passed between them: not one kept from yesterday, but coming now
        _fixes
          ..clear()
          ..addAll([_odd!, d]);
        _odd = null;
      } else {
        _odd = d;
      }
    }
    final best = _best;
    // (none to go by yet: the next one tells)
    return best == null || d > best + _near ? at : now() - (best + _lagS - d);
  }
}

/// A `struct timespec`.
final class _Time extends Struct {
  @Long()
  external int s;
  @Long()
  external int ns;
}
