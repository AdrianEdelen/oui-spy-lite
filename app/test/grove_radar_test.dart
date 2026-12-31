// The radar kit on the Recon's Grove port (data/grove_radar.dart, recon_ctl.dart SensorPort): the C5's
// SENSOR lines for the Seeed MR60BHA2 read into a mesh radar of its own; stale after 3 s, nobody after
// 6; gone with the unit. The motion tracker's sums (views/motion_tracker.dart): where a person shows,
// how often the wave goes out, the metres in the notch, the wave lighting and pinging each contact once.
// Its sound (data/tracker_sound.dart): through the speaker only while on view and allowed, never over
// TALK; its two tones (data/tones.dart). And the glyph widths it spaces the metres by, against the font.
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/grove_radar.dart';
import 'package:ouispy_mesh/data/mesh_sensors.dart';
import 'package:ouispy_mesh/data/recon_ctl.dart';
import 'package:ouispy_mesh/data/talk_audio.dart';
import 'package:ouispy_mesh/data/talk_codec.dart' show talkAudioRate;
import 'package:ouispy_mesh/data/tones.dart';
import 'package:ouispy_mesh/data/tracker_tones.dart';
import 'package:ouispy_mesh/data/tracker_sound.dart';
import 'package:ouispy_mesh/views/motion_tracker.dart';
import 'package:ouispy_mesh/views/sensors_view.dart';

// What the Recon prints for the kit (the C5's port line, then readings)
const _port = 'SENSOR {"port":"i2c","sda":9,"scl":8,"unit":"MR60BHA2","list":"mr60@6E"}';
const _two =
    'SENSOR {"s":"mr60","a":110,"id":"198D1C","pres":1,"dist":0.84,"hr":72,"br":14,"n":2,"lux":38,'
    '"tg":[[0.31,0.80,0.05],[-0.50,1.90,0.00]],"rng":6.0,"fov":120,"vr":1.5}';
const _noTg = 'SENSOR {"s":"mr60","a":110,"id":"198D1C","pres":1,"dist":1.2,"n":1,"rng":6.0,"fov":120,"vr":1.5}';
const _nobody = 'SENSOR {"s":"mr60","a":110,"id":"198D1C","pres":0,"n":0,"lux":12,"rng":6.0,"fov":120,"vr":1.5}';

/// A speaker that keeps what it is given.
class _Speaker extends TalkAudio {
  final played = <Int16List>[];
  int starts = 0, stops = 0;
  @override
  bool get supported => true;
  @override
  Future<bool> playStart() async {
    starts++;
    return true;
  }

  @override
  Future<int> play(Int16List pcm) async {
    played.add(pcm);
    return 60;
  }

  @override
  Future<void> playStop() async => stops++;
}

void main() {
  group('readings', () {
    test('the port names the kit; a reading fills it, as a mesh radar\'s', () {
      final c = ReconCtl();
      c.parse(_port, 1000);
      final s = c.sensors;
      expect(s.unit, groveRadarUnit);
      expect(s.radar, isNotNull, reason: 'the port says it before its first reading');
      expect(s.radar!.last, 0);
      c.parse(_two, 1000.2);
      final r = s.radar!;
      expect(r.node, '198D1C');
      expect(r.radar, isTrue);
      expect(r.present, isTrue);
      expect(r.distance, 0.84);
      expect(r.heartRate, 72);
      expect(r.breathRate, 14);
      expect(r.people, 2);
      expect(r.lux, 38);
      expect(r.fov, 120);
      expect(r.range, 6);
      expect(r.vitalsRange, 1.5);
      expect(r.persons.length, 2);
      expect(r.persons.first.x, 0.31);
      expect(r.persons.last.y, 1.9);
      expect(r.presentSince, 1000.2);
      expect(r.v.containsKey('id'), isFalse);
      // the chip is listed on the port as any unit's
      expect(s.chips.values.single.chip, groveRadarChip);
      expect(s.chips.values.single.addr, 0x6E);
    });

    test('its people gone and the radar silent 1.5 s after its last reading; stale after 3 s; after 6 nobody counts as there', () {
      final c = ReconCtl()..parse(_port, 1000)..parse(_two, 1000);
      final r = c.sensors.radar!;
      expect(r.peopleAt(1001.5), isTrue);
      expect(r.contacts(1001.5).length, 2);
      expect(r.personsAt(1001.5).length, 2);
      expect(r.distanceAt(1001.5), isNotNull);
      expect(r.silentAt(1001.5), isFalse);
      // the port quiet: nobody drawn or pinged from its last reading (the user: "i walked away and the
      // alien one kept on beeping")
      expect(r.peopleAt(1001.6), isFalse);
      expect(r.contacts(1001.6), isEmpty);
      expect(r.personsAt(1001.6), isEmpty);
      expect(r.distanceAt(1001.6), isNull);
      expect(r.nearest(1001.6), isNull);
      expect(r.silentAt(1001.6), isTrue, reason: 'the tracker says RADAR SILENT, never its old people');
      expect(r.freshAt(1002.9), isTrue);
      expect(r.readingStale(1002.9), isFalse);
      expect(r.readingStale(1003.5), isTrue);
      expect(r.presentAt(1005.9), isTrue, reason: 'its words: stale, still someone there');
      expect(r.contacts(1005.9), isEmpty);
      // a reading again: its people back at once
      c.parse(_two, 1006);
      expect(r.contacts(1006).length, 2);
      expect(r.silentAt(1006), isFalse);
      expect(r.presentAt(1012.5), isFalse);
      expect(r.contacts(1012.5), isEmpty);
      expect(r.nearest(1012.5), isNull);
      expect(r.staleAt(1012.5), isTrue, reason: 'shown as no report, never as someone there');
    });

    test('someone there at a distance but not placed: one contact straight ahead', () {
      final c = ReconCtl()..parse(_noTg, 1000);
      final r = c.sensors.radar!;
      final p = r.contacts(1000).single;
      expect(p.x, 0);
      expect(p.y, 1.2);
      expect(r.nearest(1000), 1.2);
      c.parse(_nobody, 1001);
      expect(r.contacts(1001), isEmpty);
      expect(r.goneSince, 1001);
      expect(r.lux, 12);
    });

    test('its readings before the port\'s line: the radar from them', () {
      final c = ReconCtl()..parse(_two, 1000);
      expect(c.sensors.radar?.node, '198D1C');
      expect(c.sensors.unit, isEmpty);
    });

    test('another unit, or the port emptied, or another kit: the radar goes or starts again', () {
      final c = ReconCtl()..parse(_port, 1000)..parse(_two, 1000);
      c.parse('SENSOR {"port":"none"}', 1001);
      expect(c.sensors.radar, isNull);
      c.parse(_port, 1002);
      c.parse(_two, 1002);
      c.parse('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"ENV III","list":"sht30@44,qmp6988@70"}', 1003);
      expect(c.sensors.radar, isNull);
      c.parse(_port, 1004);
      c.parse(_two, 1004);
      final first = c.sensors.radar;
      c.parse(_two.replaceFirst('198D1C', '5E2A01'), 1005);
      expect(c.sensors.radar, isNot(same(first)));
      expect(c.sensors.radar!.node, '5E2A01');
      expect(c.sensors.radar!.frames, 1);
      c.clear();
      expect(c.sensors.radar, isNull);
    });

    test('a point a second for its graphs, though it reads five', () {
      final c = ReconCtl();
      for (var i = 0; i < 15; i++) {
        c.parse(_two.replaceFirst('"hr":72', '"hr":${70 + i}'), 1000 + i * 0.2);
      }
      final r = c.sensors.radar!;
      expect(r.frames, 15);
      expect(r.hist.length, 3);
      expect(r.series('hr').last.$2, 84, reason: 'each second\'s newest');
      expect(r.series('fov'), isEmpty, reason: 'its cone is no reading');
    });

    test('a line without a time (older callers) takes the wall clock', () {
      final c = ReconCtl()..parse(_two, 0);
      final now = DateTime.now().millisecondsSinceEpoch / 1000;
      expect((c.sensors.radar!.last - now).abs(), lessThan(5));
    });

    test('the port line names it by unit or by chip', () {
      expect(isGroveRadar('MR60BHA2', ''), isTrue);
      expect(isGroveRadar('', 'mr60@6E'), isTrue);
      expect(isGroveRadar('ENV III', 'sht30@44,qmp6988@70'), isFalse);
      // its light is a reading of the port's as any light unit's
      final c = ReconCtl()..parse(_port, 1000)..parse(_two, 1000);
      expect(sensorValues(c.sensors).map((v) => v.key), contains('lux'));
    });
  });

  group('the tracker', () {
    test('the knock keeps its beat whoever is there and however near, 0.7045 s; the tone comes round every 1.415 s', () {
      expect(trackerKnockEvery, 0.7045);
      expect(TrackerSound.toneEvery, 1.415);
    });

    test('the metres: whole metres big, the hundredths small; none a big "--"', () {
      expect(trackerMetres(0.84), ('0', '.84'));
      expect(trackerMetres(41.71), ('41', '.71'));
      expect(trackerMetres(3), ('3', '.00'));
      expect(trackerMetres(0.999), ('1', '.00'));
      expect(trackerMetres(null), isNull);
      expect(trackerMetres(-1), isNull);
      expect(trackerMetres(double.nan), isNull);
    });

    test('a person shows by their bearing, out in proportion to its reach (the far ring)', () {
      final ahead = trackerSpot(const SensePerson(0, 6, 0), 6);
      expect(ahead.dx, closeTo(779.88, 0.01));
      expect(ahead.dy, closeTo(756.58 - 722.05, 0.01), reason: 'on the far ring, straight up');
      expect(trackerSpot(const SensePerson(0, 0, 0), 6), const Offset(779.88, 756.58));
      final right = trackerSpot(const SensePerson(3, 0, 0), 6);
      expect(right.dx, closeTo(779.88 + 746.13 / 2, 0.01));
      expect(right.dy, closeTo(756.58, 0.01));
      final far = trackerSpot(const SensePerson(0, 9, 0), 6);
      expect(far, ahead, reason: 'nothing past the far ring');
      final left = trackerSpot(const SensePerson(-1, 1, 0), 6);
      expect(left.dx, lessThan(779.88));
    });

    test('a wave out on each knock; it lights each contact once, the near one first, fading in a second', () {
      final w = TrackerSweep();
      final near = trackerSpot(const SensePerson(0, 1, 0), 6), farther = trackerSpot(const SensePerson(0, 4, 0), 6);
      expect(trackerReach(near), lessThan(trackerReach(farther)));
      w.step(0, [near, farther]);
      expect(w.wave, trackerWave0);
      final waves = <double>[0], reached = <(double, int)>[];
      var t = 0.0, last = trackerWave0;
      while (t < 2.2) {
        t += 0.01;
        final before = [w.lit(0), w.lit(1)];
        w.step(0.01, [near, farther]);
        final now = w.wave;
        if (now != null && now < last) waves.add(t);
        if (now != null) last = now;
        for (final i in [0, 1]) {
          if (w.lit(i) > before[i] + 0.5) reached.add((t, i));
        }
      }
      expect(waves[1], closeTo(trackerKnockEvery, 0.011), reason: 'the next wave a knock on');
      expect(waves[2] - waves[1], closeTo(trackerKnockEvery, 0.011));
      for (final (i, from) in waves.indexed) {
        final to = i + 1 < waves.length ? waves[i + 1] : 2.2;
        if (to - from < trackerKnockEvery * 0.85) continue; // the last, cut off
        final r = [for (final (at, c) in reached) if (at > from - 0.005 && at < to - 0.005) c];
        expect(r, [0, 1], reason: 'the wave from $from s: each once, the near one first');
      }
      // lit as reached, faded a second on
      final v = TrackerSweep();
      v.step(0, [near]);
      var lit = 0.0;
      for (var i = 0; i < 40 && lit < 1; i++) {
        v.step(0.01, [near]);
        lit = v.lit(0);
      }
      expect(lit, 1);
      v.step(0.5, [near]);
      expect(v.lit(0), closeTo(0.5, 0.02));
      v.step(0.6, [near]);
      expect(v.lit(0), 0, reason: 'faded a second on');
    });

    test('a stale reading: its contacts not lit; the wave still goes out', () {
      final w = TrackerSweep();
      final p = trackerSpot(const SensePerson(0, 1, 0), 6);
      var waves = 0;
      for (var i = 0; i < 200; i++) {
        w.step(0.01, [p], fresh: false);
        if (w.wave != null) waves++;
      }
      expect(waves, greaterThan(0));
      expect(w.lit(0), 0);
    });

    test('while it sounds, the wave keeps to what is heard: as far out as the time since the knock', () {
      final w = TrackerSweep();
      w.step(0.016, const [], since: 0.3);
      expect(w.wave, closeTo(trackerWave0 + 0.3 / (trackerKnockEvery * 0.85) * (trackerWaveEnd - trackerWave0), 1e-6));
      w.step(0.016, const [], since: 0.65);
      expect(w.wave, isNull, reason: 'past 85 % of the beat: out');
      w.step(0.016, const [], since: 0.01);
      expect(w.wave, closeTo(trackerWave0 + 0.01 / (trackerKnockEvery * 0.85) * (trackerWaveEnd - trackerWave0), 1e-6));
    });

    test('the metres\' glyph widths are the bundled font\'s own (assets/fonts/Inter-Regular.ttf)', () {
      final font = _Ttf(File('assets/fonts/Inter-Regular.ttf').readAsBytesSync());
      expect(font.upm, 2048);
      for (final e in trackerInk.entries) {
        expect(font.glyph(e.key), e.value, reason: e.key);
      }
      final bold = _Ttf(File('assets/fonts/Inter-Bold.ttf').readAsBytesSync());
      expect(bold.glyph('H').$2, 135);
      expect(bold.glyph('B').$2, 135);
    });
  });

  group('its tones, the reference\'s own (assets/sound)', () {
    setUpAll(() => TrackerSamples.loadWith((a) => ByteData.sublistView(File(a).readAsBytesSync())));

    // the pitch of a stretch of samples, by its zero crossings
    double hz(Float64List s, int rate, double from, double to) {
      final a = (from * rate).round(), b = (to * rate).round();
      var n = 0;
      for (var i = a + 1; i < b; i++) {
        if ((s[i - 1] < 0) != (s[i] < 0)) n++;
      }
      return n / 2 / (to - from);
    }

    double loud(Float64List s, double from, double to) {
      var m = 0.0;
      for (var i = (from * 16000).round(); i < math.min(s.length, (to * 16000).round()); i++) {
        m = math.max(m, s[i].abs());
      }
      return m;
    }

    test('the tone over the radar\'s own range: low and slow at its edge, climbing and quickening to every knock close in', () {
      expect(trackerClose(6, 6), 0);
      expect(trackerClose(9, 6), 0);
      expect(trackerClose(null, 6), 0);
      expect(trackerClose(0.5, 6), 1);
      expect(trackerClose(0.1, 6), 1);
      expect(trackerClose(3.25, 6), closeTo(0.5, 1e-9));
      expect(trackerClose(3, 3), 0, reason: 'the edge of a radar that sees 3 m');
      expect(trackerClose(1.75, 3), closeTo(0.5, 1e-9));
      expect(trackerClose(3, null), trackerClose(3, 6), reason: 'no range said: 6 m');
      expect(trackerToneHz(6), 1733);
      expect(trackerToneHz(null), 1733);
      expect(trackerToneHz(0.5), 2250);
      expect(trackerToneHz(3, range: 3), 1733);
      expect(trackerToneHz(0.5, range: 3), 2250);
      expect(trackerToneEvery(6), 1.415);
      expect(trackerToneEvery(0.5), closeTo(0.7045, 1e-12), reason: 'every knock');
      expect(trackerToneEvery(3.25), closeTo((1.415 + 0.7045) / 2, 1e-12));
      expect(trackerToneEvery(3, range: 3), 1.415, reason: 'slow at the edge of what it sees');
      for (var m = 6.0; m > 0.5; m -= 0.25) {
        expect(trackerToneHz(m - 0.25), greaterThan(trackerToneHz(m)), reason: '$m m');
        expect(trackerToneEvery(m - 0.25), lessThan(trackerToneEvery(m)), reason: '$m m');
      }
    });

    test('the knock, a 48 ms low blip built to the reference\'s measurements (tool/make_tracker_knock.py); the tone a swell of about 0.9 s at its pitch, up 0.2 s in', () {
      final k = trackerTone(TrackerTone.pulse)!;
      expect(k.length, 16000 * 0.048, reason: 'a blip, gone 44 ms in');
      expect(loud(k, 0.002, 0.014), greaterThan(loud(k, 0.034, 0.048) * 4), reason: 'loudest at once, then dying away');
      expect(k.first.abs(), lessThan(0.01), reason: 'no click before it');
      expect(k.last.abs(), lessThan(0.01), reason: 'nor after it');
      for (final m in [6.0, 3.0, 1.2, 0.5]) {
        final s = trackerTone(TrackerTone.ping, metres: m)!;
        expect(hz(s, 16000, 0.1, 0.4), closeTo(trackerToneHz(m), 12), reason: 'its pitch at $m m');
        expect(s.length / 16000, inInclusiveRange(0.89, 0.93), reason: 'the swell, near its own length');
        expect(loud(s, 0.18, 0.28), greaterThan(loud(s, 0, 0.03) * 3), reason: 'swelling up');
        expect(loud(s, 0.18, 0.28), greaterThan(loud(s, 0.8, 0.88) * 3), reason: 'and dying away');
      }
      for (final (_, t) in TrackerSamples.tones) {
        expect(t.first.abs(), lessThan(0.01), reason: 'no click as it starts');
        expect(t.last.abs(), lessThan(0.01), reason: 'nor as it ends');
        expect(loud(t, 0, 1), lessThanOrEqualTo(0.701), reason: 'a tone on a knock stays under full');
      }
    });

    test('a WAV reads back as written', () {
      final w = wavOf([0, 16384, -16384], 16000);
      expect(w.length, 44 + 6);
      expect(wavPcm(ByteData.sublistView(w)), [0, 0.5, -0.5]);
    });
  });

  group('its sound', () {
    setUpAll(() => TrackerSamples.loadWith((a) => ByteData.sublistView(File(a).readAsBytesSync())));
    late _Speaker sp;
    late TrackerSound ts;
    var clock = 0.0, allowed = true, talking = false;
    setUp(() {
      sp = _Speaker();
      clock = 10;
      allowed = true;
      talking = false;
      ts = TrackerSound()
        ..audio = sp
        ..allowed = (() => allowed)
        ..talking = (() => talking)
        ..volume = (() => 0.8)
        ..clock = (() => clock);
    });

    Future<void> run(double s, {bool contact = false, double? metres, double? range}) async {
      for (var t = 0.0; t < s; t += 0.016) {
        clock += 0.016;
        ts.beat(contact: contact, metres: metres, range: range);
        await Future<void>.delayed(Duration.zero);
      }
    }

    List<int> at(TrackerTone k) => [for (final (a, t) in ts.placed) if (t == k) a];
    int heard() => sp.played.fold<int>(0, (a, p) => a + p.length);

    test('only while a tracker holds it: a knock every 0.7045 s, whoever is there; it stops with the view', () async {
      ts.beat(contact: false);
      expect(sp.played, isEmpty, reason: 'no tracker on view');
      ts.hold();
      await run(2.5);
      final k = at(TrackerTone.pulse);
      expect(k.length, greaterThanOrEqualTo(3));
      for (var i = 1; i < k.length; i++) {
        expect(k[i] - k[i - 1], closeTo(0.7045 * talkAudioRate, 1), reason: 'knock $i');
      }
      expect(at(TrackerTone.ping), isEmpty, reason: 'nobody there: no tone');
      expect(sp.starts, 1);
      expect(sp.played.expand((p) => p).any((v) => v.abs() > 4000), isTrue, reason: 'heard: at the volume set');
      ts.release();
      await Future<void>.delayed(Duration.zero);
      expect(sp.stops, 1);
      final n = heard();
      await run(0.5);
      expect(heard(), n, reason: 'quiet off the view');
    });

    test('someone there: the tone from the next knock, every 1.415 s at the edge of the range, oftener closer; it stops when they go', () async {
      ts.hold();
      await run(1.0);
      expect(at(TrackerTone.ping), isEmpty);
      await run(4.5, contact: true, metres: 6, range: 6);
      final k = at(TrackerTone.pulse), t = at(TrackerTone.ping);
      expect(t.length, greaterThanOrEqualTo(3));
      expect(k, contains(t.first), reason: 'its round starts on a knock');
      for (var i = 1; i < t.length; i++) {
        expect(t[i] - t[i - 1], closeTo(1.415 * talkAudioRate, 1), reason: 'tone $i, at the edge');
      }
      expect(k.where((x) => x > t.first).take(4).map((x) => x - t.first).toList().last, closeTo(4 * 0.7045 * talkAudioRate, 2),
          reason: 'the knocks keep their own beat round it');
      final n = t.length;
      await run(3.0);
      expect(at(TrackerTone.ping).length, n, reason: 'gone with them');
      expect(at(TrackerTone.pulse).length, greaterThan(k.length), reason: 'the knock carries on');
    });

    test('closer, the tone comes oftener: 2 m in 6, then half a metre, every knock', () async {
      ts.hold();
      await run(4.0, contact: true, metres: 2, range: 6);
      var t = at(TrackerTone.ping);
      expect(t[2] - t[1], (trackerToneEvery(2, range: 6) * talkAudioRate).round());
      await run(3.0, contact: true, metres: 0.5, range: 6);
      t = at(TrackerTone.ping);
      expect(t[t.length - 1] - t[t.length - 2], (0.7045 * talkAudioRate).round(), reason: 'close in, as often as the knock');
      expect(t[t.length - 2] - t[t.length - 3], (0.7045 * talkAudioRate).round());
    });

    test('it streams on between sounds, so each knock plays at its own sample, frames uneven as they come', () async {
      ts.hold();
      final rnd = math.Random(1);
      var t = 0.0;
      while (t < 6) {
        final dt = 0.008 + rnd.nextDouble() * 0.03;
        t += dt;
        clock += dt;
        ts.beat(contact: t > 2, metres: 2);
        await Future<void>.delayed(Duration.zero);
      }
      final y = [for (final p in sp.played) ...p];
      expect(y.length / talkAudioRate, closeTo(t + TrackerSound.lead, 0.05), reason: 'one unbroken stream, silence and all');
      // sample for sample what its knocks and tones make where they were placed: none starts late
      final knock = trackerTone(TrackerTone.pulse)!, tone = trackerTone(TrackerTone.ping, metres: 2)!;
      final k0 = at(TrackerTone.pulse).first, want = Float64List(y.length);
      for (final (a, kind) in ts.placed) {
        final v = kind == TrackerTone.pulse ? knock : tone;
        for (var i = 0; i < v.length && a - k0 + i < want.length; i++) {
          want[a - k0 + i] += v[i];
        }
      }
      int soft(double v) {
        final a = v.abs();
        if (a > 0.8) v = v.sign * (0.8 + 0.2 * (1 - math.exp(-2 * (a - 0.8) / 0.2)) / (1 + math.exp(-2 * (a - 0.8) / 0.2)));
        return (v * 32767).round().clamp(-32768, 32767);
      }

      var off = 0;
      for (var i = 0; i < y.length; i++) {
        off = math.max(off, (soft(want[i] * 0.8) - y[i]).abs());
      }
      expect(off, 0, reason: 'the played stream is the beat, sample for sample');
      expect(at(TrackerTone.ping), isNotEmpty);
    });

    test('the wave keeps to the beat: the time since its last knock', () async {
      expect(ts.sinceKnock(), isNull);
      ts.hold();
      await run(1.0);
      final s = ts.sinceKnock()!;
      expect(s, inInclusiveRange(0, 0.7045));
      final last = at(TrackerTone.pulse).where((x) => x <= (clock * talkAudioRate).floor()).last;
      expect(s, closeTo(((clock * talkAudioRate).floor() - last) / talkAudioRate, 1e-9));
    });

    test('the Sound page off, or TALK on the speaker: nothing; it never stops TALK\'s speaker', () async {
      ts.hold();
      allowed = false;
      await run(0.2);
      expect(sp.played, isEmpty);
      allowed = true;
      talking = true;
      await run(0.2);
      expect(sp.played, isEmpty);
      // started for a knock, then TALK took the speaker: the tracker leaves it on
      talking = false;
      await run(0.05);
      expect(sp.starts, 1);
      talking = true;
      ts.release();
      await Future<void>.delayed(Duration.zero);
      expect(sp.stops, 0);
    });
  });
}

/// Just enough of a TrueType file: its units, and a character's advance and ink left and right.
class _Ttf {
  _Ttf(this.d) : b = ByteData.sublistView(d) {
    for (var i = 0; i < b.getUint16(4); i++) {
      final o = 12 + 16 * i;
      t[String.fromCharCodes(d.sublist(o, o + 4))] = b.getUint32(o + 8);
    }
  }
  final Uint8List d;
  final ByteData b;
  final t = <String, int>{};

  int get upm => b.getUint16(t['head']! + 18);

  int _gid(String ch) {
    final c = ch.codeUnitAt(0), cm = t['cmap']!;
    for (var i = 0; i < b.getUint16(cm + 2); i++) {
      final e = cm + 4 + 8 * i, o = cm + b.getUint32(e + 4);
      if (b.getUint16(o) != 4 || b.getUint16(e) != 3) continue;
      final seg = b.getUint16(o + 6) ~/ 2;
      for (var s = 0; s < seg; s++) {
        final end = b.getUint16(o + 14 + 2 * s), start = b.getUint16(o + 16 + 2 * seg + 2 * s);
        if (c < start || c > end) continue;
        final delta = b.getInt16(o + 16 + 4 * seg + 2 * s), ro = o + 16 + 6 * seg + 2 * s, r = b.getUint16(ro);
        if (r == 0) return (c + delta) & 0xFFFF;
        final g = b.getUint16(ro + r + 2 * (c - start));
        return g == 0 ? 0 : (g + delta) & 0xFFFF;
      }
    }
    return 0;
  }

  (int, int, int) glyph(String ch) {
    final g = _gid(ch), hm = t['hmtx']!, nh = b.getUint16(t['hhea']! + 34);
    final adv = b.getUint16(hm + 4 * math.min(g, nh - 1));
    final long = b.getInt16(t['head']! + 50) == 1, lo = t['loca']!;
    final at = long ? b.getUint32(lo + 4 * g) : b.getUint16(lo + 2 * g) * 2;
    final go = t['glyf']! + at;
    return (adv, b.getInt16(go + 2), b.getInt16(go + 6));
  }
}
