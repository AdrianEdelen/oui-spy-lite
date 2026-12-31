// The hunt's walk (fox_track.dart, the board's `fox track`): its FOXPT lines and the OK line that
// ends each page, paging on while there is more, a new hunt starting a new walk, a board that
// keeps none (its usage line), and the fallback: the board's RSSI readings placed where the phone
// was (Wardrive.whereAt), one point a second, marked as the app's. Made-up places throughout.
import 'dart:math' as math;

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/fox_hunt.dart';
import 'package:ouispy_mesh/data/fox_track.dart';
import 'package:ouispy_mesh/data/recon_sync.dart';
import 'package:ouispy_mesh/data/wardrive.dart';

import 'recon_ctl_test.dart' show FakeBackend, pump;

const t0 = 1762250000.0;

String pt(int h, int i, {int ago = 0, double rssi = -70, double lat = 10.0, double lon = 20.0, String gsrc = 'phone', String src = 'ble', int n = 4, double acc = 3}) =>
    'FOXPT {"h":$h,"i":$i,"ago":$ago,"src":"$src","rssi":$rssi,"max":${rssi.round() + 3},"n":$n,"lat":$lat,"lon":$lon,"acc":$acc,"gsrc":"$gsrc"}';

/// The fox verbs a board was sent (the hunt's walk asks among them).
List<String> tracks(FakeBackend f) => [for (final l in f.sent) if (l.startsWith('fox track')) l];

void main() {
  test('FOXPT points wait for their OK line; each at the phone\'s time less its ago; never the verbs\' reply line', () {
    final c = ReconCtl();
    expect(c.foxTrack.asking(100), 0);
    c.parse(pt(3, 1, ago: 4200, rssi: -71.5, lat: 10.0001, lon: 20.0002, acc: 3.5), 1000);
    c.parse(pt(3, 2, ago: 3200, rssi: -66, gsrc: 'onboard', src: 'wifi'), 1000);
    expect(c.foxTrack.board, isEmpty, reason: 'a page is taken whole, with its OK line');
    c.parse('OK fox track 3 2 2 0 0', 1000.2);
    final b = c.foxTrack.board;
    expect(b, hasLength(2));
    expect(b.first.ts, closeTo(995.8, 1e-9));
    expect((b.first.lat, b.first.lon, b.first.rssi, b.first.max, b.first.n, b.first.acc), (10.0001, 20.0002, -71.5, -69, 4, 3.5));
    expect((b.first.gsrc, b.first.src, b.first.i, b.first.byApp), ('phone', 'ble', 1, false));
    expect((b.last.gsrc, b.last.src), ('onboard', 'wifi'));
    expect(c.foxTrack.hunt, 3);
    expect(c.foxTrack.kept, isTrue);
    expect(c.foxTrack.since, 2);
    expect(c.foxTrack.takeNext(), isNull, reason: 'more 0: nothing left to fetch');
    expect(c.foxTrack.out, isFalse);
    expect(c.lastReply, isEmpty, reason: 'asked every few seconds: not the mode verbs\' reply under the controls');
  });

  test('paging: a page that says more asks for the next past its last, quietly on, till more is 0', () async {
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    expect(await b.foxTrackAsk(), isTrue);
    expect(tracks(fake), ['fox track']);
    for (var i = 1; i <= 120; i++) {
      fake.feed(pt(7, i, ago: (150 - i) * 1000, lon: 20 + i * 1e-5));
    }
    fake.feed('OK fox track 7 120 120 1 0');
    await pump();
    expect(b.ctl.foxTrack.board, hasLength(120));
    expect(tracks(fake), ['fox track', 'fox track since 120'], reason: 'the next page asked at once');
    for (var i = 121; i <= 150; i++) {
      fake.feed(pt(7, i, ago: (150 - i) * 1000, lon: 20 + i * 1e-5));
    }
    fake.feed('OK fox track 7 30 150 0 0');
    await pump();
    expect(b.ctl.foxTrack.board, hasLength(150));
    expect(b.ctl.foxTrack.board.map((p) => p.i), [for (var i = 1; i <= 150; i++) i]);
    expect(tracks(fake), hasLength(2), reason: 'no more pages');
    // a page asked again holds nothing new: nothing twice
    await b.foxTrackAsk();
    expect(tracks(fake).last, 'fox track since 150');
    fake.feed(pt(7, 150));
    fake.feed('OK fox track 7 0 150 0 0');
    await pump();
    expect(b.ctl.foxTrack.board, hasLength(150));
    // the walk's lines stay out of the board's console history; its OK line is there
    expect(b.lines.items.where((l) => l.line.startsWith('FOXPT')), isEmpty);
    expect(b.lines.items.where((l) => l.line.startsWith('OK fox track')), isNotEmpty);
    b.detach();
  });

  test('a new hunt is a new walk: the old one goes, and one asked past its start is asked again from it', () async {
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    await b.foxTrackAsk();
    for (var i = 1; i <= 5; i++) {
      fake.feed(pt(3, i));
    }
    fake.feed('OK fox track 3 5 5 0 0');
    await pump();
    expect(b.ctl.foxTrack.board, hasLength(5));
    final v = b.ctl.foxTrack.version;
    // the target changed on the Recon: hunt 4, numbered from 1, none of it past 5 yet... or some
    await b.foxTrackAsk();
    expect(tracks(fake).last, 'fox track since 5');
    fake.feed(pt(4, 6));
    fake.feed('OK fox track 4 1 6 0 0');
    await pump();
    expect(b.ctl.foxTrack.hunt, 4);
    expect(b.ctl.foxTrack.board, isEmpty, reason: 'the old hunt\'s walk went, and the page that skipped the new one\'s start too');
    expect(b.ctl.foxTrack.version, greaterThan(v));
    expect(tracks(fake).last, 'fox track', reason: 'asked again from its start');
    for (var i = 1; i <= 6; i++) {
      fake.feed(pt(4, i));
    }
    fake.feed('OK fox track 4 6 6 0 0');
    await pump();
    expect(b.ctl.foxTrack.board.map((p) => p.i), [1, 2, 3, 4, 5, 6]);
    // no hunt running: no walk
    await b.foxTrackAsk();
    fake.feed('OK fox track 0 0 0 0 0');
    await pump();
    expect(b.ctl.foxTrack.hunt, 0);
    expect(b.ctl.foxTrack.board, isEmpty);
    expect(b.ctl.foxTrack.since, 0);
    b.detach();
  });

  test('a slow page: its ask is waited for while its lines keep arriving, and given up 6 s after the last', () {
    final c = ReconCtl();
    c.foxTrack.asking(100);
    for (var i = 1; i <= 5; i++) {
      // a line every 4 s: the page takes 20 s over a busy link
      c.parse(pt(2, i), 100.0 + i * 4);
      expect(c.foxTrack.waiting(100.0 + i * 4 + 5), isTrue, reason: 'line $i came 5 s ago');
    }
    expect(c.foxTrack.waiting(120.0 + 7), isFalse, reason: '7 s since the last line');
    c.parse('OK fox track 2 5 5 0 0', 121);
    expect(c.foxTrack.board.map((p) => p.i), [1, 2, 3, 4, 5]);
    expect(c.foxTrack.out, isFalse);
  });

  test('a line lost on the way: the same page asked again (and the hole filled), twice at most', () {
    final c = ReconCtl();
    c.foxTrack.asking(1);
    for (final i in [1, 2, 4, 5]) {
      c.parse(pt(2, i), 10);
    }
    c.parse('OK fox track 2 5 5 0 0', 10);
    expect(c.foxTrack.board.map((p) => p.i), [1, 2, 4, 5]);
    expect(c.foxTrack.takeNext(), 0, reason: 'the page again');
    c.foxTrack.asking(2, from: 0);
    for (var i = 1; i <= 5; i++) {
      c.parse(pt(2, i), 11);
    }
    c.parse('OK fox track 2 5 5 0 0', 11);
    expect(c.foxTrack.board.map((p) => p.i), [1, 2, 3, 4, 5], reason: 'the hole filled, in order, nothing twice');
    expect(c.foxTrack.takeNext(), isNull);
  });

  test('nofix: seconds the board had no position for; a cleared walk goes here too', () {
    final c = ReconCtl();
    c.foxTrack.asking(1);
    c.parse(pt(5, 1), 10);
    c.parse('OK fox track 5 1 1 0 42', 10);
    expect(c.foxTrack.nofixS, 42);
    c.foxTrack.app.add(const FoxPt(ts: 9, lat: 10, lon: 20, rssi: -70));
    c.parse('OK fox track clear', 12);
    expect(c.foxTrack.board, isEmpty);
    expect(c.foxTrack.app, isEmpty);
    expect(c.foxTrack.hunt, 5, reason: 'the hunt goes on');
  });

  test('firmware from before `fox track`: its usage line means no walk of its own (and only then)', () async {
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    fake.feed('FOX {"target":"aa:bb:cc:dd:ee:ff","rssi":-61,"ago":800,"tracking":true,"buzzer":false,"led":true}');
    await pump();
    // a usage line with no ask out is another verb's
    fake.feed('ERR usage: fox target <mac> (- clears)');
    await pump();
    expect(b.ctl.foxTrack.kept, isNull);
    await b.foxTrackAsk();
    fake.feed('ERR usage: fox [status|target <mac|->|near [secs]|buzzer 0|1|led 0|1|sweep [start|stop|clear]]');
    await pump();
    expect(b.ctl.foxTrack.kept, isFalse);
    expect(b.ctl.foxTrack.out, isFalse);
    // updated firmware answers: it keeps one after all
    await b.foxTrackAsk();
    fake.feed('OK fox track 1 0 0 0 0');
    await pump();
    expect(b.ctl.foxTrack.kept, isTrue);
    // Foxhunter not running: no hunt, no walk
    fake.feed(pt(1, 1));
    fake.feed('OK fox track 1 1 1 0 0');
    await pump();
    expect(b.ctl.foxTrack.board, hasLength(1));
    fake.feed('ERR fox is not the running mode (blue foxhunter starts it)');
    await pump();
    expect(b.ctl.foxTrack.board, isEmpty);
    expect(b.ctl.foxTrack.hunt, 0);
    b.detach();
  });

  test('at every link-up the board is asked for its walk, whatever it runs (a hunt on its own screen)', () {
    expect(ReconSync.asks('foxhunter', ReconCtl()), containsAllInOrder(['fox', 'fox track']));
    expect(ReconSync.asks('detector', ReconCtl()), contains('fox track'));
    expect(ReconSync.asks('detector', ReconCtl(), recon: false), contains('fox track'), reason: 'the OUI SPY build keeps one too');
  });

  test('older firmware outside Foxhunter: "not the running mode" to the walk\'s ask is its answer, quietly', () async {
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    fake.feed('DET {"filters":1,"devices":0,"live":0,"prev":false,"prev_bytes":0,"presets":{}}');
    await pump();
    await b.foxTrackAsk();
    fake.feed('ERR fox is not the running mode (blue foxhunter starts it)');
    await pump();
    expect(b.ctl.foxTrack.kept, isFalse);
    expect(b.ctl.lastReply, isEmpty, reason: 'not shown under the mode\'s controls');
    b.detach();
  });

  test('a hunt with no MAC (an FPV channel on the Recon\'s own screen): its walk is the hunt', () async {
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    fake.feed('DET {"filters":1,"devices":0,"live":0,"prev":false,"prev_bytes":0,"presets":{}}');
    await pump();
    final h = FoxHunt(board: b, where: (_) => null);
    expect(h.hunting, isFalse);
    await b.foxTrackAsk();
    fake.feed(pt(11, 1, src: 'fpv', rssi: -62));
    fake.feed(pt(11, 2, src: 'fpv', rssi: -58, lat: 10.0001));
    fake.feed('OK fox track 11 2 2 0 0');
    await pump();
    expect(h.hunting, isTrue);
    expect(h.target, isEmpty);
    expect(h.scene.pts, hasLength(2));
    final m = h.model;
    expect((m.p0, m.p0Sd), (-40.0, 20.0), reason: 'an FPV transmitter\'s power is its own: held loosest');
    b.detach();
  });

  testWidgets('asked every 2 s while it hunts, every 10 s while it does not, never while an ask is out', (t) async {
    final b = Board(clock: () => 1000);
    final fake = FakeBackend();
    b.attach(fake);
    var hunt = 0;
    var answer = true;
    fake.onSend = (l) {
      if (answer && l.startsWith('fox track')) fake.feed('OK fox track $hunt 0 0 0 0');
    };
    fake.feed('DET {"filters":1,"devices":0,"live":0,"prev":false,"prev_bytes":0,"presets":{}}');
    await t.pump();
    final h = FoxHunt(board: b, where: (_) => null)..fitInline = true;
    int asks() => tracks(fake).length;
    h.watch(true);
    await t.pump();
    expect(asks(), 1, reason: 'at once, on view');
    for (var s = 0; s < 20; s++) {
      await t.pump(const Duration(seconds: 1));
    }
    expect(asks(), 3, reason: 'nothing hunted: every 10 s');
    hunt = 5; // a hunt started on the Recon's own screen
    for (var s = 0; s < 10; s++) {
      await t.pump(const Duration(seconds: 1));
    }
    expect(h.hunting, isTrue);
    final at = asks();
    for (var s = 0; s < 10; s++) {
      await t.pump(const Duration(seconds: 1));
    }
    expect(asks() - at, 5, reason: 'hunting: every 2 s');
    answer = false; // an ask that is never answered holds the next ones back (6 s)
    final held = asks();
    for (var s = 0; s < 4; s++) {
      await t.pump(const Duration(seconds: 1));
    }
    expect(asks() - held, 1);
    h.watch(false);
    for (var s = 0; s < 6; s++) {
      await t.pump(const Duration(seconds: 1));
    }
    expect(asks() - held, 1, reason: 'off view: none');
    b.detach();
    await t.pump(const Duration(seconds: 2));
  });

  group('the fallback: the board\'s readings placed where the phone was', () {
    FoxPlace? Function(double) whereOf(Wardrive w) => (t) {
      final f = w.whereAt(t);
      return f == null ? null : (lat: f.lat, lon: f.lon, acc: f.acc);
    };

    test('one point a second, its readings averaged in mW, at where the phone was in the middle of it', () {
      final w = Wardrive(persist: false);
      w.gotFixAt(const WdFix(10.0, 20.0, 4), t0);
      w.gotFixAt(const WdFix(10.0, 20.0002, 4), t0 + 10);
      final t = FoxTrack();
      // four readings a second for ten seconds, -70 to -67 each second
      final reads = [for (var k = 0; k < 40; k++) (t0 + k * 0.25, -70 + k % 4)];
      expect(t.tag('AA:BB:CC:DD:EE:FF', reads, whereOf(w), t0 + 13), 10);
      expect(t.app, hasLength(10));
      expect(t.app.every((p) => p.byApp && p.gsrc == 'app'), isTrue);
      final p5 = t.app[5];
      expect(p5.ts, t0 + 5.5);
      expect(p5.lon, closeTo(20.0 + 0.0002 * 0.55, 1e-9), reason: 'between the fixes round it');
      expect(p5.lat, closeTo(10.0, 1e-9));
      expect(p5.n, 4);
      expect(p5.max, -67);
      final mw = [for (final r in [-70, -69, -68, -67]) math.pow(10, r / 10)].reduce((a, b) => a + b) / 4;
      expect(p5.rssi, closeTo(10 * math.log(mw) / math.ln10, 1e-9));
      // a second later: the seconds placed are not placed again, and one still settling waits
      expect(t.tag('AA:BB:CC:DD:EE:FF', [...reads, (t0 + 11.4, -61), (t0 + 12.6, -62)], whereOf(w), t0 + 14), 1);
      expect(t.app.last.ts, t0 + 11.5);
      expect(t.app.last.rssi, closeTo(-61, 1e-9));
      expect(t.points, hasLength(11));
    });

    test('a second with no place is left out; a new target starts afresh', () {
      final w = Wardrive(persist: false);
      w.gotFixAt(const WdFix(10.0, 20.0, 4), t0);
      final t = FoxTrack();
      final reads = [for (var k = 0; k < 8; k++) (t0 + 40 + k * 0.5, -75)]; // 40 s after the only fix
      expect(t.tag('AA:BB:CC:DD:EE:FF', reads, whereOf(w), t0 + 50), 0);
      w.gotFixAt(const WdFix(10.001, 20.0, 4), t0 + 60);
      expect(t.tag('AA:BB:CC:DD:EE:FF', [(t0 + 60.2, -71)], whereOf(w), t0 + 63), 1);
      expect(t.tag('11:22:33:44:55:66', [(t0 + 60.2, -71), (t0 + 64.1, -80)], whereOf(w), t0 + 67, from: t0 + 64), 1);
      expect(t.app.single.rssi, -80, reason: 'the old target\'s seconds went with it, and its readings too');
    });

    test('the board\'s point wins any second both have', () {
      final t = FoxTrack();
      t.asking(1);
      // the board placed second 3 itself
      t.point({'h': 9, 'i': 1, 'ago': 0, 'rssi': -60, 'lat': 10.0, 'lon': 20.0}, t0 + 3.6);
      t.reply('OK fox track 9 1 1 0 0', t0 + 3.6);
      t.tag('AA:BB:CC:DD:EE:FF', [for (var s = 0; s < 6; s++) (t0 + s + 0.1, -70)], (_) => (lat: 10.0001, lon: 20.0, acc: 5.0), t0 + 8);
      expect(t.app, hasLength(6));
      final pts = t.points;
      expect(pts, hasLength(6), reason: 'second 3 is the board\'s');
      expect(pts.where((p) => !p.byApp).single.rssi, -60);
      expect([for (final p in pts) p.ts], orderedEquals([for (final p in pts) p.ts]..sort()));
    });

    test('FoxHunt places what the board read with the phone\'s place, from its RSSI lines', () async {
      final b = Board(clock: () => t0 + 20);
      final fake = FakeBackend();
      b.attach(fake);
      fake.feed('FOX {"target":"aa:bb:cc:dd:ee:ff","rssi":-61,"ago":800,"tracking":true,"buzzer":false,"led":true}');
      await pump();
      for (var k = 0; k < 12; k++) {
        b.feed('DEBUG: Target detected, RSSI: ${-80 + k}', ts: t0 + k * 0.5);
      }
      final w = Wardrive(persist: false);
      w.gotFixAt(const WdFix(10.0, 20.0, 4), t0);
      w.gotFixAt(const WdFix(10.0002, 20.0, 4), t0 + 6);
      final h = FoxHunt(board: b, where: whereOf(w), clock: () => t0 + 9)..fitInline = true;
      expect(h.hunting, isTrue);
      h.tag();
      expect(b.ctl.foxTrack.app, hasLength(6), reason: 'seconds 0 to 5, two readings each');
      expect(h.scene.pts, hasLength(6));
      expect(h.scene.target, 'AA:BB:CC:DD:EE:FF');
      b.detach();
    });
  });

  test('where it is, worked out off the screen\'s thread (an isolate, as in the app)', () async {
    final b = Board(clock: () => t0);
    final fake = FakeBackend();
    b.attach(fake);
    fake.feed('FOX {"target":"aa:bb:cc:dd:ee:ff","rssi":-61,"ago":800,"tracking":true,"buzzer":false,"led":true}');
    await b.foxTrackAsk();
    // a loop round a transmitter at (10, 20): 80 m by 60 m, a point every 1.3 m
    const kx = 109628.0, ky = 110540.0;
    var i = 0;
    for (final (ax, ay, bx, by) in const [(-40.0, -30.0, 40.0, -30.0), (40.0, -30.0, 40.0, 30.0), (40.0, 30.0, -40.0, 30.0), (-40.0, 30.0, -40.0, -30.0)]) {
      final steps = (math.sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay)) / 1.3).ceil();
      for (var s = 0; s < steps; s++) {
        final x = ax + (bx - ax) * s / steps, y = ay + (by - ay) * s / steps;
        final rssi = -55 - 27 * math.log(math.sqrt(x * x + y * y)) / math.ln10;
        fake.feed(pt(2, ++i, ago: (400 - i) * 1000, rssi: double.parse(rssi.toStringAsFixed(1)), lat: 10 + y / ky, lon: 20 + x / kx));
      }
    }
    fake.feed('OK fox track 2 $i $i 0 0');
    await pump();
    final h = FoxHunt(board: b, where: (_) => null); // fitInline off: through compute
    await h.refit();
    final f = h.scene.est.fix!;
    final x = (f.lon - 20) * kx, y = (f.lat - 10) * ky;
    expect(math.sqrt(x * x + y * y), lessThan(6));
    expect(f.rough, isFalse);
    b.detach();
  });
}
