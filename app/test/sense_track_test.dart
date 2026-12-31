// A radar's people in real time (the user: "it has to be realtime"). Its TRACK lines (data/mesh_sensors.dart
// trackIngest; firmware sense_core.h sense_track_line), up to ten a second: the newest taken, a copy or a
// late one let go, any after a quiet spell (a radar started again counts from 0); while they come, its SENSE
// lines (up to a second behind) leave who is there and where to them and bring the rest. Over the link
// (data/local_mesh.dart): kept out of the console's history; the app told only when someone comes or goes,
// or there is one more or one fewer; the cones told five times a second at most (Model.senseMoved). The
// motion tracker's people followed between readings (views/motion_tracker.dart TrackerFollow, as the
// Recon's tracker_follow): matched closest first within the gate, eased, held a moment, a new one put
// straight where it is. Made-up node ids.
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/mesh_sensors.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/views/motion_tracker.dart';

import 'local_mesh_test.dart' show FakeLink;

const radar = '5E2A01';

Map<String, dynamic> track(int seq, {int pres = 1, int n = 1, double? dist, List<List<double>>? tg}) => {
  'node': radar,
  'seq': seq,
  'pres': pres,
  'n': n,
  'dist': ?dist,
  'tg': ?tg,
};

void main() {
  group('its TRACK lines (trackIngest)', () {
    test('the newest taken: who is there and where; its heart rate, light and cone as its SENSE lines said', () {
      final ss = <String, MeshSensor>{};
      senseIngest(ss, {'node': radar, 'seq': 4, 'kind': 'radar', 'pres': 0, 'n': 0, 'hr': 72, 'br': 14, 'lux': 30, 'fov': 100, 'rng': 5.0}, 100);
      final r = trackIngest(ss, track(812, dist: 0.84, tg: [
        [0.12, 0.80, 0.17],
      ]), 100.2)!;
      final s = ss[radar]!;
      expect(r.came, isTrue);
      expect(s.present, isTrue);
      expect(s.presentSince, 100.2);
      expect(s.persons.single.x, 0.12);
      expect(s.persons.single.v, 0.17);
      expect(s.distance, 0.84);
      expect(s.people, 1);
      expect(s.heartRate, 72);
      expect(s.breathRate, 14);
      expect(s.lux, 30);
      expect((s.fov, s.range), (100.0, 5.0));
      expect((s.last, s.readAt, s.trackLast), (100.2, 100.2, 100.2));
      expect((s.trackSeq, s.trackFrames), (812, 1));
      expect(s.seq, 4, reason: 'its SENSE lines number their own');
      expect(s.hist, hasLength(1), reason: 'the graphs keep its SENSE lines');
      expect(s.contacts(100.2).single.y, 0.80);
    });

    test('a copy or a late one let go, counted; the numbers go round', () {
      final ss = <String, MeshSensor>{};
      expect(trackIngest(ss, track(10, tg: [
        [0, 1, 0],
      ]), 100), isNotNull);
      expect(trackIngest(ss, track(10, tg: [
        [0, 2, 0],
      ]), 100.04), isNull, reason: 'its copy');
      expect(trackIngest(ss, track(9, tg: [
        [0, 3, 0],
      ]), 100.1), isNull, reason: 'a late one');
      final s = ss[radar]!;
      expect(s.trackOld, 2);
      expect(s.persons.single.y, 1);
      expect(s.readAt, 100, reason: 'nothing new said');
      expect(trackIngest(ss, track(11, tg: [
        [0, 1.1, 0],
      ]), 100.1), isNotNull);
      expect(s.persons.single.y, 1.1);

      final w = <String, MeshSensor>{};
      for (final (i, q) in [65534, 65535, 0, 1].indexed) {
        expect(trackIngest(w, track(q), 200 + i * 0.1), isNotNull, reason: '$q');
      }
      expect(trackIngest(w, track(65535), 200.5), isNull, reason: 'behind 1, going round');
      expect(senseSeqNewer(0, 65535), isTrue);
      expect(senseSeqNewer(65535, 0), isFalse);
      expect(senseSeqNewer(5, 5), isFalse);
      expect(senseSeqNewer(0x8000, 0), isFalse, reason: 'half way round: not newer');
      expect(senseSeqNewer(0x7fff, 0), isTrue);
    });

    test('none for a moment, then a radar started again counts from 0: taken', () {
      final ss = <String, MeshSensor>{};
      trackIngest(ss, track(5000), 100);
      expect(trackIngest(ss, track(1), 100 + senseTrackHoldS - 0.01), isNull);
      expect(trackIngest(ss, track(1), 100 + senseTrackHoldS + 0.01), isNotNull);
      expect(ss[radar]!.trackSeq, 1);
    });

    test('nobody: no people, no distance, gone', () {
      final ss = <String, MeshSensor>{};
      trackIngest(ss, track(1, n: 2, dist: 1.2, tg: [
        [0, 1.2, 0],
        [1, 2, 0],
      ]), 100);
      expect(ss[radar]!.people, 2);
      final r = trackIngest(ss, track(2, pres: 0, n: 0), 100.1)!;
      final s = ss[radar]!;
      expect(r.went, isTrue);
      expect(s.goneSince, 100.1);
      expect(s.people, 0);
      expect(s.persons, isEmpty);
      expect(s.distance, isNull);
      expect(s.contacts(100.1), isEmpty);
    });

    test('a line naming no node, or with no number or presence: let go, nothing made', () {
      final ss = <String, MeshSensor>{};
      expect(trackIngest(ss, {'seq': 1, 'pres': 1}, 100), isNull);
      expect(trackIngest(ss, {'node': 'XYZ', 'seq': 1, 'pres': 1}, 100), isNull);
      expect(trackIngest(ss, {'node': radar, 'pres': 1}, 100), isNull);
      expect(trackIngest(ss, {'node': radar, 'seq': 1}, 100), isNull);
      expect(ss, isEmpty);
    });

    test('while they come, a SENSE line leaves who is there and where to them and brings the rest; after, all its own', () {
      final ss = <String, MeshSensor>{};
      trackIngest(ss, track(1, dist: 0.9, tg: [
        [0.2, 0.9, 0],
      ]), 100);
      final r = senseIngest(ss, {'node': radar, 'seq': 7, 'kind': 'radar', 'pres': 0, 'n': 0, 'hr': 70, 'br': 12}, 100.6)!;
      final s = ss[radar]!;
      expect(r.went, isFalse, reason: 'its older word: nobody gone');
      expect(s.present, isTrue);
      expect(s.persons.single.x, 0.2);
      expect(s.distance, 0.9);
      expect(s.heartRate, 70, reason: 'its heart rate taken');
      expect(s.breathRate, 12);
      expect(s.readAt, 100, reason: 'where they are: not said again');
      expect(s.last, 100.6, reason: 'heard');
      // the TRACK lines stop: its SENSE lines all its own again
      final q = senseIngest(ss, {'node': radar, 'seq': 8, 'kind': 'radar', 'pres': 0, 'n': 0, 'hr': 70}, 100 + senseTrackHoldS + 0.1)!;
      expect(q.went, isTrue);
      expect(s.present, isFalse);
      expect(s.persons, isEmpty);
      expect(s.distance, isNull);
      expect(s.readAt, 100 + senseTrackHoldS + 0.1);
    });
  });

  group('over the link (local_mesh.dart)', () {
    late Model m;
    late FakeLink link;
    late LocalMesh mesh;

    Future<void> feed(String l) async {
      link.feed(l);
      await Future<void>.delayed(const Duration(milliseconds: 5));
    }

    String line(int seq, {int pres = 1, String tg = '[[0.12,0.80,0.17]]'}) =>
        'TRACK {"node":"$radar","seq":$seq,"pres":$pres,"n":${pres == 1 ? 1 : 0}${pres == 1 ? ',"dist":0.84,"tg":$tg' : ''}}';

    setUp(() async {
      m = Model();
      link = FakeLink();
      mesh = LocalMesh(m, link, store: MeshStore.test(null, false));
      await mesh.start();
      localMeshNow = () => 1800000000.0;
    });
    tearDown(() async {
      localMeshNow = null;
      await mesh.stop();
    });

    test('taken as it comes, and kept out of the console history', () async {
      await feed(line(812));
      final s = m.sensors[radar]!;
      expect(s.persons.single.y, 0.8);
      expect(s.trackFrames, 1);
      expect(s.radar, isTrue);
      await feed('[MESH] something else');
      expect(mesh.console.ring.where((c) => c.line.startsWith('TRACK ')), isEmpty);
      expect(mesh.console.ring.where((c) => c.line.startsWith('[MESH]')), hasLength(1));
    });

    test('the app told when someone comes or goes or there is one more or fewer, not at each step', () async {
      var told = 0;
      m.addListener(() => told++);
      Future<void> settled() => Future<void>.delayed(const Duration(milliseconds: 180));
      await feed(line(1));
      await settled();
      expect(told, 1, reason: 'someone came');
      for (var i = 2; i < 8; i++) {
        await feed(line(i, tg: '[[0.12,${0.80 + i / 100},0.17]]'));
      }
      await settled();
      expect(told, 1, reason: 'the same one moving: the trackers and cones follow it on their own');
      expect(m.sensors[radar]!.persons.single.y, closeTo(0.87, 1e-9));
      await feed(line(8, tg: '[[0.12,0.87,0.17],[-1.0,2.0,0.0]]'));
      await settled();
      expect(told, 2, reason: 'one more');
      await feed(line(9, pres: 0));
      await settled();
      expect(told, 3, reason: 'gone');
    });

    test('the cones told as they move, five times a second at most, the newest always', () async {
      final at = <int>[];
      m.senseMoved.addListener(() => at.add(DateTime.now().millisecondsSinceEpoch));
      final t0 = DateTime.now().millisecondsSinceEpoch;
      for (var i = 1; i <= 30; i++) {
        await feed(line(i, tg: '[[0.12,${0.5 + i / 100},0.0]]'));
      }
      final fed = DateTime.now().millisecondsSinceEpoch - t0;
      await Future<void>.delayed(const Duration(milliseconds: senseMovedMs + 60));
      expect(at, isNotEmpty);
      expect(at.first - t0, lessThan(50), reason: 'the first at once');
      for (var i = 1; i < at.length; i++) {
        expect(at[i] - at[i - 1], greaterThanOrEqualTo(senseMovedMs - 5), reason: 'five a second at most');
      }
      expect(at.length, lessThanOrEqualTo(fed ~/ (senseMovedMs - 5) + 2));
      expect(at.last, greaterThanOrEqualTo(t0 + fed - senseMovedMs - 50), reason: 'the last moves told too');
    });
  });

  group('their age (the user: "i walked away and the alien one kept on beeping")', () {
    test('its people shown only sensePeopleS after a line said them; then silent, never its old people', () {
      final ss = <String, MeshSensor>{};
      trackIngest(ss, track(1, dist: 1.2, tg: [
        [0.1, 1.2, 0],
      ]), 1000);
      final s = ss[radar]!;
      const at = 1000 + sensePeopleS, past = at + 0.01;
      expect(s.peopleAt(at), isTrue);
      expect(s.contacts(at), hasLength(1));
      expect(s.personsAt(at), hasLength(1));
      expect(s.distanceAt(at), 1.2);
      expect(s.silentAt(at), isFalse);
      expect(s.peopleAt(past), isFalse);
      expect(s.contacts(past), isEmpty, reason: 'nobody placed, drawn or pinged');
      expect(s.personsAt(past), isEmpty);
      expect(s.distanceAt(past), isNull);
      expect(s.nearest(past), isNull);
      expect(s.silentAt(past), isTrue, reason: 'the tracker says RADAR SILENT');
      expect(s.presentAt(past), isTrue, reason: 'its words hold their ${senseFreshS.round()} s (the cards); its people do not');
      // a line again: back at once
      trackIngest(ss, track(2, dist: 1.1, tg: [
        [0.1, 1.1, 0],
      ]), past + 1);
      expect(s.contacts(past + 1), hasLength(1));
      expect(s.silentAt(past + 1), isFalse);
    });

    test('a SENSE line its TRACK lines hold back keeps them said if it agrees, never if not; where they are stays the TRACK line\'s', () {
      final ss = <String, MeshSensor>{};
      trackIngest(ss, track(1, dist: 1.2, tg: [
        [0.1, 1.2, 0],
      ]), 1000);
      final s = ss[radar]!;
      senseIngest(ss, {'node': radar, 'seq': 5, 'kind': 'radar', 'pres': 0, 'n': 0}, 1000.5);
      expect(s.saidAt, 1000, reason: 'an older word, nobody: not taken');
      senseIngest(ss, {'node': radar, 'seq': 6, 'kind': 'radar', 'pres': 1, 'n': 1, 'dist': 2.0}, 1001.2);
      expect(s.saidAt, 1001.2, reason: 'someone there still, as its TRACK lines say');
      expect(s.readAt, 1000);
      expect(s.distanceAt(1001.2 + sensePeopleS), 1.2, reason: 'held on its word, at the TRACK line\'s place');
      expect(s.peopleAt(1001.2 + sensePeopleS + 0.01), isFalse);
      // no TRACK line for the hold: its SENSE lines all its own, each saying them
      senseIngest(ss, {'node': radar, 'seq': 7, 'kind': 'radar', 'pres': 1, 'n': 1, 'dist': 2.0}, 1002);
      expect((s.readAt, s.saidAt, s.distanceAt(1002)), (1002.0, 1002.0, 2.0));
    });

    test('said nobody: no people and not silent; not heard: silent; a line from ahead of the app\'s clock never held as now', () {
      final ss = <String, MeshSensor>{};
      trackIngest(ss, track(1, dist: 1.2), 1000);
      final s = ss[radar]!;
      trackIngest(ss, track(2, pres: 0, n: 0), 1000.5);
      expect(s.peopleAt(1000.5), isFalse);
      expect(s.silentAt(1000.5), isFalse, reason: 'it said nobody: not silent');
      expect(s.silentAt(1000.5 + senseLiveS - 0.01), isFalse);
      expect(s.silentAt(1000.5 + senseLiveS), isTrue, reason: 'not heard: silent');
      // the app's clock taken after the line came (Model._clock): the line is ahead of it
      final ahead = <String, MeshSensor>{};
      trackIngest(ahead, track(1, dist: 1.2), 1000);
      expect(ahead[radar]!.contacts(999), isEmpty);
      expect(ahead[radar]!.peopleAt(999), isFalse);
    });

    test('each the tracker follows, placed last by a reading past its limit: gone, every frame, readings or none', () {
      final f = TrackerFollow();
      f.read(const [SensePerson(1, 2, 0), SensePerson(-1, 3, 0)], 1000);
      f.read(const [SensePerson(1, 2, 0)], 1000.3);
      expect(f.expire(1000 + trackerStaleS, trackerStaleS), 2, reason: 'both within it');
      expect(f.expire(1000 + trackerStaleS + 0.01, trackerStaleS), 1, reason: 'the one placed only at 1000 gone');
      expect((f.slots[0].id, f.slots[1].id), (1, 0));
      expect(f.expire(1000.3 + trackerStaleS + 0.01, trackerStaleS), 0);
      expect(f.any, isFalse);
      f.read(const [SensePerson(0, 1, 0)], 2000);
      expect(f.expire(1999, trackerStaleS), 1, reason: 'a clock behind its reading is no age');
    });
  });

  group('the tracker follows its people (TrackerFollow)', () {
    test('a new one put straight there; the same one eased toward each reading, most of the way in a reading, there in the end', () {
      final f = TrackerFollow();
      f.read(const [SensePerson(1, 2, 0)], 1000);
      final a = f.slots[0];
      expect((a.id, a.x, a.y), (1, 1.0, 2.0));
      f.read(const [SensePerson(1.1, 2, 0)], 1000.1);
      expect((a.id, a.tx, a.x), (1, 1.1, 1.0), reason: 'its new place taken, shown where it was');
      f.step(0.033);
      expect(a.x, greaterThan(1.0));
      expect(a.x, lessThan(1.1));
      f.step(0.067);
      expect(a.x, closeTo(1 + 0.1 * (1 - math.exp(-0.1 / trackerFollowTau)), 1e-9));
      expect(a.x - 1, greaterThan(0.75 * 0.1), reason: 'most of the way within a reading\'s gap');
      f.step(0);
      expect(a.x, closeTo(1 + 0.1 * (1 - math.exp(-0.1 / trackerFollowTau)), 1e-9), reason: 'no time, no move');
      f.step(2);
      expect((a.x, a.y), (1.1, 2.0), reason: 'there, exactly');
    });

    test('each keeps its own when the radar swaps them; one past the gate is someone new; one no longer placed held a moment, then gone', () {
      final f = TrackerFollow();
      f.read(const [SensePerson(1.1, 2, 0), SensePerson(-1, 3, 0)], 1000);
      f.read(const [SensePerson(-1.05, 3, 0), SensePerson(1.15, 2, 0)], 1000.1);
      expect((f.slots[0].id, f.slots[0].tx), (1, 1.15));
      expect((f.slots[1].id, f.slots[1].tx), (2, -1.05));
      f.read(const [SensePerson(4, 5, 0)], 1000.2);
      expect((f.slots[2].id, f.slots[2].x, f.slots[2].y), (3, 4.0, 5.0), reason: 'past the gate: someone new, put there');
      expect((f.slots[0].id, f.slots[1].id), (1, 2), reason: 'held a moment, where they were');
      f.read(const [SensePerson(4, 5, 0)], 1000.1 + trackerFollowHold - 0.01);
      expect((f.slots[0].id, f.slots[1].id), (1, 2), reason: 'held for the hold');
      f.read(const [SensePerson(4, 5, 0)], 1000.1 + trackerFollowHold + 0.01);
      expect((f.slots[0].id, f.slots[1].id, f.slots[2].id), (0, 0, 3), reason: 'then gone; the one placed stays');
      expect(f.any, isTrue);
      f.clear();
      expect(f.any, isFalse);
      f.read(const [SensePerson(0, 1, 0)], 1001);
      expect(f.slots[0].id, 4, reason: 'a new number for each new one');
    });

    test('more than it holds: the one longest unplaced makes room', () {
      final f = TrackerFollow();
      f.read(const [SensePerson(4, 5, 0), SensePerson(0, 1, 0), SensePerson(1, 1, 0), SensePerson(-2, 2, 0)], 2000);
      expect(f.slots.where((s) => s.id != 0), hasLength(trackerFollowMax));
      f.read(const [SensePerson(9, 9, 0)], 2000.1);
      expect(f.slots.where((s) => s.id != 0 && s.x == 9 && s.y == 9), hasLength(1), reason: 'a fifth takes a place');
    });

    test('the wave lights a place with someone in it, never an empty one; someone else there is unlit', () {
      final w = TrackerSweep();
      final p = trackerSpot(const SensePerson(0, 1, 0), 6);
      w.step(0, [p, null]);
      for (var i = 0; i < 60 && w.lit(0) < 1; i++) {
        w.step(0.01, [p, null]);
      }
      expect(w.lit(0), 1);
      expect(w.lit(1), 0, reason: 'nobody there');
      w.forget(0);
      expect(w.lit(0), 0, reason: 'someone else: their light is not this one\'s');
    });
  });
}
