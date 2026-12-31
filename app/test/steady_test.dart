// The app's clock in a car (data/steady.dart): it never goes back while the app runs, a date from before the app was
// made is none, and a fix is as old as it took to come, whatever the radio's clock says. On a phone it is the
// phone's clock, as ever.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/steady.dart';

const day = 86400.0, hour = 3600.0;
const right = 1797222340.0; // 2026-12-13

/// A radio: [off], its clock less the right time; [t], the right time less [right]; asleep the time it runs stands still,
/// unless it can tell how long it slept ([boot]: Android).
class Radio {
  Radio({this.boot = false, this.up = 100});
  final bool boot;
  final double up; // how long it had been on at [t] 0
  double t = 0, off = 0, slept = 0;
  late final c = SteadyClock(
    wall: () => DateTime.fromMillisecondsSinceEpoch(((right + t + off) * 1000).round()),
    run: () => (boot ? t : t - slept) + up,
    awakeRun: () => t - slept + up,
  )..car = true;

  void sleep(double s) {
    t += s;
    slept += s;
  }

  /// A fix every second for [n], each [lag] late (the first is the next second's); the times given to them, less the right ones.
  List<double> fixes(int n, {double lag = 0.3}) {
    final out = <double>[];
    for (var i = 0; i < n; i++) {
      t = t.floorToDouble() + 1 + lag;
      out.add(c.took(right + t - lag) - (right + t - lag) - off);
    }
    return out;
  }
}

void main() {
  test('a phone goes by its own clock, set back or not, and a fix by its own time', () {
    final r = Radio()..c.car = false;
    expect(r.c.now(), right);
    r.off = -hour;
    expect(r.c.now(), right - hour);
    expect(r.c.took(right - 400), right - 400);
    r.off = -10 * 365 * day; // a phone with no date: what it says
    expect(r.c.now(), right - 10 * 365 * day);
  });

  test('in a car the time goes on when the clock is set back, and follows it ahead and over a sleep', () {
    final r = Radio();
    expect(r.c.now(), right);
    r.t = 60;
    r.off = -hour; // set back an hour
    expect(r.c.now(), right + 60);
    r.t = 70;
    expect(r.c.now(), right + 70);
    r.off = 0; // put right
    expect(r.c.now(), right + 70);
    r.off = hour; // set ahead
    expect(r.c.now(), right + 70 + hour);
    r.off = 0;
    r.t = 80;
    expect(r.c.now(), right + 80 + hour); // never back
    r.sleep(2 * hour); // the engine off: the clock has caught up
    expect(r.c.now(), right + 80 + 2 * hour);
  });

  test('never back, in any order of things', () {
    final r = Radio();
    var last = 0.0, x = 7;
    for (var i = 0; i < 5000; i++) {
      x = (x * 1103515245 + 12345) & 0x7fffffff;
      switch (x >> 8 & 15) {
        case 0:
          r.off = ((x >> 12 & 1023) - 512) * 60.0;
        case 1:
          r.off = -9.0 * 365 * day;
        case 2:
          r.off = 0;
        case 3:
          r.sleep((x >> 12 & 255) * 60.0);
        case 4:
          r.fixes(3);
        default:
          r.t += (x >> 12 & 63) / 10;
      }
      final t = r.c.now();
      expect(t, greaterThanOrEqualTo(last), reason: 'step $i');
      last = t;
    }
  });

  test('with no date at the start it goes on from the last time it knew, then by the satellites, then by the clock put right', () {
    final r = Radio()
      ..off = -9.0 * 365 * day
      ..c.knew(right - 10 * hour); // last night
    expect(r.c.now(), closeTo(right - 10 * hour, 1));
    expect(r.c.known, isNull); // nothing to keep yet
    final before = r.c.now();
    r.t = 12;
    expect(r.c.now() - before, closeTo(12, 0.01)); // and the time passes
    r.fixes(2);
    expect(r.c.now(), closeTo(right + r.t, 0.5));
    expect(r.c.known, closeTo(right + r.t, 0.5));
    r.off = 0.4; // the radio's clock put right
    expect(r.c.now(), closeTo(right + r.t, 0.5));
  });

  test('the first start of all with no date: the day the app was made', () {
    final r = Radio()..off = -9.0 * 365 * day;
    expect(r.c.now(), closeTo(SteadyClock.madeS, 1));
    r.c.knew(1514782873); // a 2018 kept by mistake is none
    expect(r.c.now(), closeTo(SteadyClock.madeS, 1));
  });

  test("a date of its maker's from after the app was made, but before the last time known, is none either, at any start", () {
    double? odd;
    for (var start = 0; start < 5; start++) {
      final knew = right - (10 - start) * hour, up = 40.0 + start * 7;
      final r = Radio(up: up)..off = -90 * day + up; // (its clock starts at the same day each time)
      r.c.knew(knew, odd);
      expect(r.c.now(), closeTo(knew, 1), reason: 'start $start');
      r.t = 60;
      odd = r.c.odd ?? odd;
      r.fixes(2); // the satellites' comes, and the date is put right
      expect(r.c.now(), closeTo(right + r.t, 0.5), reason: 'start $start');
      r.off = 0;
      expect(r.c.odd, isNull);
    }
  });

  test('a last time known that was wrong, a year ahead, is gone by for one start only', () {
    final a = Radio()..c.knew(right + 365 * day);
    expect(a.c.now(), closeTo(right + 365 * day, 1));
    final odd = a.c.odd, keep = a.c.toKeep;
    expect(odd, isNotNull);
    // the next day: that clock has gone on, as a maker's does not
    final b = Radio()
      ..t = 20 * hour - 100
      ..c.knew(keep, odd);
    final c = SteadyClock(wall: () => DateTime.fromMillisecondsSinceEpoch(((right + 20 * hour) * 1000).round()), run: () => 100)
      ..car = true
      ..knew(keep, odd);
    expect(c.now(), closeTo(right + 20 * hour, 1));
    expect(c.toKeep, closeTo(right + 20 * hour, 1));
    expect(b.c.odd, isNotNull, reason: 'the same start as before is not a day later');
    // set back an hour by hand, or by a network: believed at once
    final d = Radio()..c.knew(right + hour);
    expect(d.c.now(), right);
  });

  test("the Recon's clock, when the radio has none; the satellites' before it", () {
    final r = Radio()
      ..off = -9.0 * 365 * day
      ..c.knew(right - 10 * hour);
    final before = r.c.now();
    r.t = 2;
    r.c.told(right + r.t);
    expect(r.c.now(), closeTo(right + 2, 0.01));
    expect(r.c.known, closeTo(right + 2, 0.01));
    expect(before, lessThan(right - 9 * hour));
    r.t = 5;
    r.fixes(3);
    expect(r.c.now(), closeTo(right + r.t, 0.5));
    // nor one of its own from before the last time known, nor one with no date
    final q = Radio()
      ..off = -9.0 * 365 * day
      ..c.knew(right - 10 * hour)
      ..c.told(right - 60 * day)
      ..c.told(1767225600);
    expect(q.c.now(), closeTo(right - 10 * hour, 1));
    // a radio with a date goes by its own
    final p = Radio()
      ..off = 300
      ..c.told(right);
    expect(p.c.now(), right + 300);
  });

  test('put right while it runs it says what was stamped by the wrong time, and how far off', () {
    final r = Radio(boot: true)
      ..off = -9.0 * 365 * day
      ..c.knew(right - 10 * hour);
    final said = <(double, double, double)>[];
    late double inside;
    r.c.onSet.add((from, to, by) {
      inside = r.c.now(); // (whoever is told may ask for the time)
      said.add((from, to, by));
    });
    final first = r.c.now();
    r.t = 30;
    final last = r.c.now();
    r.t = 40;
    r.c.told(right + r.t);
    final now = r.c.now();
    expect(now, closeTo(right + 40, 0.01));
    expect(inside, now);
    expect(said, hasLength(1));
    final (from, to, by) = said.single;
    expect(first, inInclusiveRange(from, to));
    expect(last, inInclusiveRange(from, to));
    expect(now, greaterThan(to));
    expect(last + by, closeTo(right + 30, 0.01));
    expect(from, closeTo(first, 0.02));

    // a clock an hour slow, put right by a network: the same; a second's worth is nothing to tell
    said.clear();
    final s = Radio(boot: true)
      ..off = -hour
      ..c.onSet.add((from, to, by) => said.add((from, to, by)));
    final a = s.c.now();
    s.t = 600;
    final b = s.c.now();
    s.off = 0;
    s.c.now();
    expect(said.single.$3, closeTo(hour, 0.01));
    expect((a >= said.single.$1, b <= said.single.$2), (true, true));
    expect(b + said.single.$3, closeTo(right + 600, 0.01));
    s.off = 5;
    s.c.now();
    s.off = -2 * hour; // back: the time goes on as it is
    s.c.now();
    expect(said, hasLength(1));
    // set ahead again: only what was stamped since the last time it was put right
    s.t = 700;
    final c = s.c.now();
    s.off = 3 * hour;
    s.c.now();
    expect(said, hasLength(2));
    expect(said.last.$1, closeTo(right + 600, 0.1));
    expect(said.last.$2, closeTo(c, 0.1));
  });

  test('a night asleep is no clock put right, and what was heard since it woke can be told', () {
    final r = Radio(boot: true, up: 30);
    final said = <double>[];
    r.c.onSet.add((_, _, by) => said.add(by));
    r.c.now();
    expect(r.c.awake, 30);
    r.t = 1000;
    r.c.now();
    expect(r.c.awake, 1030);
    r.sleep(9 * hour);
    r.t += 1;
    expect(r.c.now(), right + 1001 + 9 * hour);
    expect(said, isEmpty);
    expect(r.c.awake, lessThan(2));
    r.t += 50;
    r.c.now();
    expect(r.c.awake, closeTo(50, 2));
    // with no date it goes on over the sleep as well
    final q = Radio(boot: true)
      ..off = -9.0 * 365 * day
      ..c.knew(right - 10 * hour);
    final a = q.c.now();
    q.sleep(3 * hour);
    expect(q.c.now() - a, closeTo(3 * hour, 0.01));
    expect(said, isEmpty);
  });

  test('going on from the last time it knew, it is after all that the app had kept', () {
    final r = Radio(boot: true)
      ..off = -9.0 * 365 * day
      ..c.knew(right - 10 * hour);
    r.c.now();
    r.t = 3;
    r.c.seen(right - 10 * hour + 50); // a line written after the clock was kept
    final a = r.c.now();
    expect(a, closeTo(right - 10 * hour + 51, 0.1));
    (double, double, double)? said;
    r.c.onSet.add((from, to, by) => said = (from, to, by));
    r.t = 8;
    r.c.told(right + 8);
    r.c.now();
    expect(said!.$1, greaterThan(right - 10 * hour + 50));
    expect(a, inInclusiveRange(said!.$1, said!.$2));
    // a clock that is right takes no notice
    final s = Radio();
    final t = s.c.now();
    s.c.seen(right + 5 * hour);
    expect(s.c.now(), t);
  });

  test('a fix is as old as it took to come, whatever the clock', () {
    for (final off in [0.0, 12.0, -12.0, 40.0, -7 * hour, 13 * hour]) {
      final r = Radio()..off = off;
      final got = r.fixes(20);
      // told from the second one on, to a fifth of a second
      for (final g in got.skip(1)) {
        expect(g, closeTo(0, 0.2), reason: 'clock $off s off');
      }
      // one that came three seconds late is three seconds old
      final late = r.fixes(1, lag: 3.3).single;
      expect(late, closeTo(0, 0.3), reason: 'clock $off s off');
    }
  });

  test("a place kept from before is not taken for now, and another's time does not throw the satellites' off", () {
    final r = Radio();
    final old = r.c.took(right - 600); // the last place known, ten minutes old
    expect(r.c.now() - old, closeTo(600, 1));
    expect(r.fixes(5).skip(1), everyElement(closeTo(0, 0.2)));

    // a radio ten hours ahead, whose network places are timed by its own clock
    final n = Radio()..off = 10 * hour;
    for (var i = 0; i < 4; i++) {
      n.t += 1;
      n.c.took(right + n.t + n.off); // the network's alone at first
    }
    final gps = n.fixes(6);
    expect(gps.skip(1), everyElement(closeTo(0, 0.2)), reason: 'told by the second of them');
    n.t += 0.1;
    n.c.took(right + n.t + n.off); // one of the network's between
    expect(n.fixes(4), everyElement(closeTo(0, 0.2)));
  });

  test('after a sleep the second fix is right again', () {
    final r = Radio()..off = 25;
    r.fixes(10);
    r.sleep(9 * hour);
    final got = r.fixes(5);
    expect(got.skip(1), everyElement(closeTo(0, 0.2)));
  });

  test('the same fix on two streams counts once', () {
    final r = Radio()..off = -50;
    r.t = 1.3;
    r.c.took(right + 1);
    r.t = 1.31;
    expect(r.c.took(right + 1), right + 1); // (not two in step: one)
    r.t = 2.3;
    expect(r.c.took(right + 2), closeTo(right + 2 - 50, 0.2));
  });
}
