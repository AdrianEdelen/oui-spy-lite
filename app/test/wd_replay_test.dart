// The wardrive's catch-up with no hardware: a Recon numbers its WD lines per boot and keeps
// them (oui-spy-recon-blue rb_wardrive.cpp); the phone takes each number once, asks for the
// holes (`wd since <boot> <after> <upto>`), and places each WDR line where the phone was when
// the Recon heard it (its age), from the phone's own track.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/data/wd_replay.dart';

const t0 = 1762250000.0;
const boot = 'A1B2C3D4';

String _hex(int v) => v.toRadixString(16).padLeft(2, '0').toUpperCase();

/// A Wi-Fi WD line as the Recon prints it, numbered [seq]; with [age] a WDR line from a
/// catch-up. Each number is its own access point unless [mac] says otherwise.
String wd(int seq, {String b = boot, String? mac, double? lat, double? lon, String gsrc = 'phone', int? age, int rssi = -60}) {
  final m = mac ?? 'AA:BB:CC:00:${_hex(seq >> 8 & 255)}:${_hex(seq & 255)}';
  final pos = lat == null ? '' : ',"lat":$lat,"lon":$lon,"acc":4.0,"gsrc":"$gsrc"';
  return '${age == null ? 'WD' : 'WDR'} {"t":"wifi","mac":"$m","ssid":"net$seq","ch":6,"band":"2g","rssi":$rssi,"sec":"WPA2",'
      '"hidden":0,"wps":0$pos,"new":1,"boot":"$b","seq":$seq${age == null ? '' : ',"age":$age'}}';
}

String since(int from, int to, {int lost = 0, String b = boot}) =>
    'WDSINCE {"boot":"$b","from":$from,"to":$to,"n":${to >= from ? to - from + 1 : 0},"lost":$lost,"same":1}';

String done(int from, int to, {int sent = 0, String b = boot}) => 'WDDONE {"boot":"$b","from":$from,"to":$to,"sent":$sent,"lost":0}';

Future<void> settle() => Future<void>.delayed(Duration.zero);

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('the marks', () {
    test('each number taken once; a hole is asked for, and a catch-up fills it', () {
      final r = WdReplay();
      for (var s = 1; s <= 5; s++) {
        expect(r.take(boot, s, t0 + s), isTrue);
      }
      expect(r.take(boot, 3, t0 + 6), isFalse); // had it
      expect(r.dups, 1);
      expect(r.ask(t0 + 6), isNull); // nothing missing
      expect(r.take(boot, 9, t0 + 7), isTrue); // 6-8 went missing
      expect(r.pending, isTrue);
      expect(r.ask(t0 + 7), 'wd since $boot 5 8');
      expect(r.ask(t0 + 8), isNull, reason: 'one ask at a time');
      r.since({'boot': boot, 'from': 6, 'to': 8, 'n': 3, 'lost': 0}, t0 + 8);
      for (final s in [6, 7, 8]) {
        expect(r.take(boot, s, t0 + 8), isTrue);
      }
      expect(r.take(boot, 7, t0 + 8), isFalse);
      r.done({'boot': boot}, t0 + 9);
      expect(r.marks[boot]!.upTo, 9);
      expect(r.marks[boot]!.runs, isEmpty);
      expect(r.pending, isFalse);
      expect(r.ask(t0 + 20), isNull);
    });

    test('lines too old for the board\'s log are given up and counted, not asked for again', () {
      final r = WdReplay();
      r.take(boot, 5, t0);
      r.take(boot, 1, t0); // 2-4 missing too
      expect(r.ask(t0 + 1), 'wd since $boot 1 4');
      // the board kept only from 4 on
      r.since({'boot': boot, 'from': 4, 'to': 4, 'n': 1, 'lost': 2}, t0 + 2);
      expect(r.marks[boot]!.upTo, 3);
      expect(r.marks[boot]!.lost, 2);
      r.take(boot, 4, t0 + 2);
      r.done({'boot': boot}, t0 + 2);
      expect(r.marks[boot]!.upTo, 5);
      expect(r.ask(t0 + 30), isNull);
    });

    test('a new boot id: the Recon restarted, small numbers are new lines', () {
      final r = WdReplay();
      for (var s = 1; s <= 1000; s++) {
        r.take('11111111', s, t0);
      }
      expect(r.take('22222222', 3, t0 + 60), isTrue);
      expect(r.board, '22222222');
      expect(r.ask(t0 + 60), 'wd since 22222222 0 2'); // everything it kept before line 3
      expect(r.take('11111111', 500, t0 + 61), isFalse, reason: 'the old boot\'s lines are still known');
    });

    test('the TLM\'s newest line shows what is missing when nothing new is heard', () {
      final r = WdReplay();
      for (var s = 1; s <= 10; s++) {
        r.take(boot, s, t0);
      }
      r.tlm(boot, 25, t0 + 5);
      expect(r.ask(t0 + 5), 'wd since $boot 10 25');
    });

    test('many holes are asked for in one span (what is had is skipped on the way)', () {
      final r = WdReplay();
      for (var s = 1; s <= 21; s += 2) {
        r.take(boot, s, t0);
      }
      expect(r.marks[boot]!.runs.length, 10);
      expect(r.ask(t0), 'wd since $boot 1 21');
    });

    test('an ask with no answer is given up after a while, and the next waits longer', () {
      final r = WdReplay();
      r.take(boot, 10, t0);
      expect(r.ask(t0), 'wd since $boot 0 9');
      expect(r.ask(t0 + 11), isNull); // waiting for its answer
      expect(r.ask(t0 + 13), 'wd since $boot 0 9'); // none in 12 s: asked again
      expect(r.ask(t0 + 26), 'wd since $boot 0 9'); // and again
      expect(r.misses, 2);
      expect(r.ask(t0 + 39), isNull); // three unanswered: 20 s between asks now
      expect(r.ask(t0 + 46), 'wd since $boot 0 9');
      // a catch-up that keeps sending is not given up
      r.since({'boot': boot, 'from': 1, 'to': 9}, t0 + 47);
      r.moving(t0 + 58);
      expect(r.ask(t0 + 65), isNull);
    });

    test('owed: the board out of reach within the hold, or lines missing', () {
      final r = WdReplay();
      expect(r.owed(t0), isFalse);
      r.take(boot, 1, t0);
      expect(r.owed(t0 + 5), isFalse); // talking, nothing missing
      expect(r.owed(t0 + 20), isTrue); // quiet: its link is down, it keeps hearing
      expect(r.owed(t0 + WdReplay.holdS + 1), isFalse); // too long ago for its log
      r.tlm(boot, 4, t0 + 30);
      expect(r.owed(t0 + 31), isTrue); // talking again, lines 2-4 missing
    });

    test('more runs than the cap: the oldest hole is given up', () {
      final m = WdMark();
      for (var s = 2; s <= 2 * (WdMark.maxRuns + 5); s += 2) {
        m.add(s);
      }
      expect(m.runs.length, lessThanOrEqualTo(WdMark.maxRuns));
      expect(m.upTo, greaterThan(0));
      expect(m.lost, greaterThan(0));
      expect(m.has(m.upTo), isTrue);
    });

    test('the marks come back after a restart', () {
      final r = WdReplay();
      for (final s in [1, 2, 3, 7, 8]) {
        r.take(boot, s, t0);
      }
      final r2 = WdReplay()..loadJson(r.toJson());
      expect(r2.board, boot);
      expect(r2.marks[boot]!.upTo, 3);
      expect(r2.take(boot, 8, t0 + 1), isFalse);
      expect(r2.take(boot, 5, t0 + 1), isTrue);
      expect(r2.ask(t0 + 2), 'wd since $boot 3 4');
    });

    test('only the latest boots are remembered', () {
      final r = WdReplay();
      for (var i = 0; i < WdReplay.keepBoots + 3; i++) {
        r.take(i.toRadixString(16).padLeft(8, '0'), 1, t0 + i);
      }
      expect(r.marks.length, WdReplay.keepBoots);
      expect(r.marks.containsKey(r.board), isTrue);
    });
  });

  group('the wardrive', () {
    test('a catch-up after a drop: asked for on the console, each line in at the time and place it was heard', () async {
      final w = Wardrive(persist: false);
      final sent = <String>[];
      final c = Console()
        ..quiet = (l) async {
          sent.add(l);
          return true;
        };
      w.attachConsole(c);
      await settle();
      // the phone moves north 0.0001 deg a second, a fix every 10 s
      for (var k = 0; k <= 30; k++) {
        w.gotFixAt(WdFix(35.6 + 0.001 * k, -82.5, 4), t0 + 10 * k);
      }
      c.add(wd(1), ts: t0 + 1);
      c.add(wd(2), ts: t0 + 2);
      await settle();
      expect(sent, isEmpty);
      // the link drops; back at t0 + 200 the Recon is on line 30
      c.add(wd(30), ts: t0 + 200);
      await settle();
      expect(sent, ['wd since $boot 2 29']);
      c.add(since(3, 29), ts: t0 + 201);
      for (var s = 3; s <= 29; s++) {
        final heard = 10.0 + 7 * (s - 3); // t0 + 10 ... t0 + 192
        c.add(wd(s, age: ((201 - heard) * 1000).round()), ts: t0 + 201);
      }
      c.add(done(3, 29, sent: 27), ts: t0 + 202);
      await settle();
      expect(sent.length, 1, reason: 'nothing more to ask');
      expect(w.devices.length, 30);
      for (var s = 3; s <= 29; s++) {
        final heard = 10.0 + 7 * (s - 3);
        final d = w.devices['wifi|AA:BB:CC:00:00:${_hex(s)}']!;
        expect(d.first, closeTo(t0 + heard, 1e-3));
        expect(d.last, closeTo(t0 + heard, 1e-3));
        expect(d.lat, closeTo(35.6 + 0.0001 * heard, 1e-7), reason: 'line $s');
        expect(d.seen, 1);
      }
      final run = w.current!;
      expect(run.obs.length, 3 + 27);
      expect(w.replay.replayed, 27);
      expect(w.replay.pending, isFalse);
    });

    test('live and caught-up copies of a line count once', () {
      final w = Wardrive(persist: false);
      for (var s = 1; s <= 5; s++) {
        expect(w.ingestLine(wd(s), ts: t0 + s), isTrue);
      }
      // a catch-up asked again after a silence brings 1-8: only 6-8 are new
      final got = [for (var s = 1; s <= 8; s++) w.ingestLine(wd(s, age: 1000), ts: t0 + 20)];
      expect(got, [false, false, false, false, false, true, true, true]);
      expect(w.ingestLine(wd(4), ts: t0 + 21), isFalse);
      expect(w.devices.values.every((d) => d.seen == 1), isTrue);
      expect(w.current!.obs, isEmpty, reason: 'no fix anywhere: nothing placed, nothing twice');
      expect(w.devices.length, 8);
      expect(w.replay.dups, 6);
    });

    test('a caught-up line\'s own GPS stands; the Recon\'s copy of the phone\'s fix gives way to the phone\'s track', () {
      final w = Wardrive(persist: false);
      w.gotFixAt(const WdFix(35.60, -82.50, 3), t0);
      w.gotFixAt(const WdFix(35.61, -82.50, 3), t0 + 10);
      // its onboard GPS: as it said
      w.ingestLine(wd(1, lat: 35.7, lon: -82.7, gsrc: 'onboard', age: 5000), ts: t0 + 10);
      expect(w.devices.values.last.lat, 35.7);
      // the phone's fix as the Recon had it: the phone's own track at that time instead
      w.ingestLine(wd(2, lat: 35.9, lon: -82.9, age: 5000), ts: t0 + 10);
      expect(w.devices.values.last.lat, closeTo(35.605, 1e-7));
      // no track then (an hour before it began): the Recon's copy is all there is
      w.ingestLine(wd(3, lat: 35.9, lon: -82.9, age: 3600 * 1000), ts: t0 + 10);
      expect(w.devices.values.last.lat, 35.9);
      // neither: listed, not placed
      w.ingestLine(wd(4, age: 3600 * 1000), ts: t0 + 10);
      expect(w.devices.values.last.placed, isFalse);
      expect(w.devices.values.last.first, closeTo(t0 + 10 - 3600, 1e-3));
    });

    test('a drop that a catch-up fills does not end the wardrive; a real quiet still does', () {
      final w = Wardrive(persist: false);
      w.ingestLine(wd(1), ts: t0);
      w.ingestLine(wd(2), ts: t0 + 1);
      final first = w.current!.id;
      // out of reach for over half an hour: the Recon keeps hearing, so it is not quiet
      w.checkIdle(t0 + 2000);
      expect(w.current?.id, first);
      // back: line 400 shows what is missing, and the wardrive goes on through the gap
      w.ingestLine(wd(400), ts: t0 + 2100);
      expect(w.current?.id, first);
      for (var s = 3; s < 400; s++) {
        w.ingestLine(wd(s, age: ((2100 - 5 * s) * 1000).round()), ts: t0 + 2101);
      }
      expect(w.current?.id, first);
      expect(w.sessions.length, 1);
      expect(w.current!.devices.length, 400);
      // talking, nothing missing, nothing heard for 31 min: that is quiet
      w.replay.tlm(boot, 400, t0 + 3990);
      w.checkIdle(t0 + 4000);
      expect(w.current, isNull);
    });

    test('a caught-up line from before an always-on wardrive began moves its start back', () {
      final w = Wardrive(persist: false);
      w.ingestLine(wd(5), ts: t0 + 100);
      final run = w.current!;
      expect(run.start, t0 + 100);
      w.ingestLine(wd(4, age: 60000), ts: t0 + 101);
      expect(run.start, closeTo(t0 + 41, 1e-3));
      expect(w.current, same(run));
    });

    test('in sessions mode a line heard before Start goes in no wardrive', () async {
      final w = Wardrive(persist: false);
      await w.setMode(WdMode.sessions);
      final s = await w.startSession(at: t0 + 100);
      w.ingestLine(wd(1), ts: t0 + 110);
      w.ingestLine(wd(2, age: 60000), ts: t0 + 111); // heard at t0 + 51
      expect(s.devices.length, 1);
      expect(w.devices.length, 2);
      expect(s.start, t0 + 100);
    });

    test('an app restart asks for what it never saved, places it from the saved track, takes nothing twice', () {
      final w = Wardrive(persist: false);
      for (var k = 0; k <= 20; k++) {
        w.gotFixAt(WdFix(35.6 + 0.001 * k, -82.5, 4), t0 + 10 * k);
      }
      for (var s = 1; s <= 10; s++) {
        w.ingestLine(wd(s), ts: t0 + s);
      }
      final saved = w.toJson();
      final w2 = Wardrive(persist: false)..loadJson(saved);
      expect(w2.track, isNotEmpty);
      expect(w2.whereAt(t0 + 55)!.lat, closeTo(35.6055, 1e-7));
      expect(w2.ingestLine(wd(15), ts: t0 + 300), isTrue);
      expect(w2.replay.ask(t0 + 300), 'wd since $boot 10 14');
      expect(w2.ingestLine(wd(12, age: 250 * 1000), ts: t0 + 300), isTrue); // heard at t0 + 50
      expect(w2.devices['wifi|AA:BB:CC:00:00:0C']!.lat, closeTo(35.605, 1e-7));
      expect(w2.ingestLine(wd(5, age: 1000), ts: t0 + 300), isFalse);
    });

    test('the Recon restarted mid-drive: its new lines are new, and what it kept since is asked for', () {
      final w = Wardrive(persist: false);
      for (var s = 1; s <= 3; s++) {
        w.ingestLine(wd(s, b: '11111111'), ts: t0 + s);
      }
      expect(w.ingestLine(wd(4, b: '22222222', mac: 'AA:BB:CC:00:00:01'), ts: t0 + 100), isTrue);
      expect(w.replay.ask(t0 + 100), 'wd since 22222222 0 3');
      for (var s = 1; s <= 3; s++) {
        expect(w.ingestLine(wd(s, b: '22222222', age: 1000), ts: t0 + 101), isTrue);
      }
      expect(w.devices['wifi|AA:BB:CC:00:00:01']!.seen, 3); // its first boot, the new boot live, caught up
    });

    test('the phone keeps hours of track, thinned, and finds a place by time', () {
      final w = Wardrive(persist: false);
      // two hours, a fix a second, moving east 1e-5 deg a second
      for (var k = 0; k <= 7200; k++) {
        w.gotFixAt(WdFix(35.6, -82.5 + 1e-5 * k, 4), t0 + k);
      }
      expect(w.track.length, lessThan(6001));
      expect(w.track.first.$1, lessThan(t0 + 5), reason: 'the start of the drive is still there');
      for (final at in [3.5, 1800.25, 5000.0, 7190.5]) {
        expect(w.whereAt(t0 + at)!.lon, closeTo(-82.5 + 1e-5 * at, 1e-9), reason: 'at $at s');
      }
      // three hours on, the oldest have gone
      w.gotFixAt(const WdFix(35.6, -82.4, 4), t0 + 7200 + 3 * 3600 + 1);
      for (var k = 1; k < 6000; k++) {
        w.gotFixAt(const WdFix(35.6, -82.4, 4), t0 + 7200 + 3 * 3600 + 1 + k);
      }
      expect(w.track.first.$1, greaterThan(t0 + 7200));
    });

    test('lines from another node, or a board that does not number them, are taken as before', () {
      final w = Wardrive(persist: false);
      const mesh = 'WD {"t":"ble","mac":"DE:AD:BE:EF:00:01","name":"x","rssi":-60,"rnd":1,"new":1,"node":"ABCDEF"}';
      expect(w.ingestLine(mesh, ts: t0), isTrue);
      expect(w.ingestLine(mesh, ts: t0 + 20), isTrue);
      expect(w.devices.values.single.seen, 2);
      expect(w.replay.board, '');
      expect(w.replay.ask(t0 + 30), isNull);
    });
  });
}
