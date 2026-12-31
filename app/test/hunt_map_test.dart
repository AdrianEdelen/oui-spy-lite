// Foxhunting on its own map and the Recon's direction on the maps: the Recon's HDG line
// (recon_ctl.dart), the heatmap's switch (its hexagons: fox_heat_test.dart), the
// meter's trend and strongest (fox_meter.dart), the buzz's pace and strength (fox_buzz.dart, FIND
// IT's and the strip's), the walk kept on the maps when the hunt ends (fox_hunt.dart), the cone on
// you (MeDot: solid for the Recon's heading, an outline for the GPS's course) and its line on your
// card, the caret you are on the foxhunt map alone (MeCaret: solid, outlined, or a dot in a ring),
// and the foxhunt map (fox_hunt_map.dart): nothing hunted said plainly with the way to start
// a hunt; while one runs its strip (fox_strip.dart) snug over the map, BUZZ greyed on a computer,
// HEAT the heatmap's switch, both kept for this map; STOP, and the walk staying with Hunt again.
// Made-up places throughout.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart' show LatLng;
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fox_buzz.dart';
import 'package:ouispy_mesh/data/fox_hunt.dart';
import 'package:ouispy_mesh/data/fox_meter.dart';
import 'package:ouispy_mesh/data/fox_track.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart' show RenamePencil;
import 'package:ouispy_mesh/views/fox_heat.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/fox_map.dart' show FoxMap, FoxWalkLayer, foxCaretSize;
import 'package:ouispy_mesh/views/fox_strip.dart';
import 'package:ouispy_mesh/views/hunt_stop.dart' show huntArt;
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'fox_map_test.dart' show lat0, loopLines, lon0;
import 'recon_ctl_test.dart' show FakeBackend, pump;

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

/// The wall's clock (s), as the console stamps its lines.
double _wall() => DateTime.now().millisecondsSinceEpoch / 1000;
final _kx = 111320 * math.cos(lat0 * math.pi / 180);

String _pt(int h, int i, {int ago = 0, double rssi = -70, double x = 0, double y = 0, int max = -60}) =>
    'FOXPT {"h":$h,"i":$i,"ago":$ago,"src":"ble","rssi":$rssi,"max":$max,"n":4,"lat":${lat0 + y / FoxBins.ky},"lon":${lon0 + x / _kx},"acc":3,"gsrc":"phone"}';

const _fox = 'FOX {"target":"aa:bb:cc:dd:ee:ff","rssi":-61,"ago":800,"tracking":true,"buzzer":false,"led":true}';
const _foxOff = 'FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":false,"led":true}';

/// A Recon on the link (made up): Foxhunter its mode, so a hunt goes straight to it.
const _recon = 'TLM {"v":1,"id":"A1B2C3","role":"solo","mode":"scan","mesh":0,"ch":6,"kind":"reconblue","app":"foxhunter","nodes":[]}';

Future<void> _settle(WidgetTester t, [int n = 6]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

/// The app as the tests draw it (its settings, its toasts), on a phone's screen.
Model _app(WidgetTester t) {
  final m = Model();
  final st = Settings();
  App.I = App.forTest(m, st, Dashboard(m, st));
  final tmp = Directory.systemTemp.createTempSync('huntmap');
  addTearDown(() => tmp.deleteSync(recursive: true));
  PathProviderPlatform.instance = _Paths(tmp);
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final onError = FlutterError.onError;
  FlutterError.onError = (d) {
    if (d.library == 'image resource service') return; // no tiles in a test
    onError?.call(d);
  };
  addTearDown(() => FlutterError.onError = onError);
  t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
  return m;
}

/// Board.I hunting the transmitter at (lat0, lon0) with Foxhunter, its walk round it taken; the
/// board answers each later ask with nothing new.
Future<FakeBackend> _hunting(WidgetTester t) async {
  final b = Board.I;
  final fake = FakeBackend();
  b.attach(fake);
  final lines = loopLines(4);
  fake.onSend = (l) {
    if (l.startsWith('fox track since')) fake.feed('OK fox track 4 0 ${lines.length} 0 0');
  };
  await t.runAsync(() async {
    fake.feed(_fox);
    await b.foxTrackAsk();
    for (final l in lines) {
      fake.feed(l);
    }
    fake.feed('OK fox track 4 ${lines.length} ${lines.length} 0 0');
    await Future<void>.delayed(const Duration(milliseconds: 20));
  });
  return fake;
}

Finder _walk() => find.byWidgetPredicate((w) => w is CustomPaint && w.painter.runtimeType.toString() == '_FoxPainter');

HeadingCone? _cone(WidgetTester t) {
  final f = find.byWidgetPredicate((w) => w is CustomPaint && w.painter is HeadingCone);
  return f.evaluate().isEmpty ? null : t.widget<CustomPaint>(f.first).painter as HeadingCone;
}

/// You on the foxhunt map: the caret (its way, solid or outlined), or the dot in its ring (no way).
MeCaret? _caret(WidgetTester t) {
  final f = find.byWidgetPredicate((w) => w is CustomPaint && w.painter is MeCaret);
  return f.evaluate().isEmpty ? null : t.widget<CustomPaint>(f.first).painter as MeCaret;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('HDG: the way the Recon points', () {
    test('no north yet: no degrees, and the north it lacks said', () {
      final c = ReconCtl();
      expect(c.parse('HDG {"deg":null,"rel":12.5,"north":"none","age":-1,"still":true}', 100), '', reason: 'it proves no mode');
      expect(c.hdgDeg, isNull);
      expect(c.hdgRel, 12.5);
      expect(c.hdgNorth, 'none');
      expect(c.hdgAge, -1);
      expect(c.hdgStill, isTrue);
      expect(c.hdgTs, 100);
      expect(c.headingAt(101), isNull);
    });

    test('a true heading: fresh for 5 s, and a full turn is north', () {
      final c = ReconCtl();
      c.parse('HDG {"deg":245.3,"rel":-80.2,"north":"walk","age":42,"still":false}', 100);
      expect(c.hdgDeg, 245.3);
      expect(c.hdgRel, -80.2);
      expect(c.hdgNorth, 'walk');
      expect(c.hdgAge, 42);
      expect(c.hdgStill, isFalse);
      expect(c.headingAt(104.9), 245.3);
      expect(c.headingAt(100 + hdgFreshS), isNull, reason: 'stale: the maps go back to the GPS\'s course');
      c.parse('HDG {"deg":360,"rel":0,"north":"set","age":5,"still":true}', 200);
      expect(c.hdgDeg, 0);
      expect(c.hdgNorth, 'set');
    });

    test('a new link forgets it; once a second, it stays out of the console', () async {
      final b = Board(clock: () => 1000);
      final fake = FakeBackend();
      b.attach(fake);
      fake.feed('HDG {"deg":12,"rel":3,"north":"set","age":5,"still":true}');
      await pump();
      expect(b.ctl.hdgDeg, 12);
      expect(b.ctl.hdgNorth, 'set');
      expect(b.modeId, isEmpty);
      expect(b.lines.oldestFirst.where((l) => l.line.startsWith('HDG')), isEmpty);
      b.reset();
      expect((b.ctl.hdgDeg, b.ctl.hdgRel, b.ctl.hdgNorth, b.ctl.hdgAge, b.ctl.hdgStill, b.ctl.hdgTs), (null, null, '', -1.0, false, 0.0));
      b.detach();
    });

    test('your card\'s line: the way it points and its north; with none, how to give it one', () {
      final c = ReconCtl();
      expect(headingNoteText(c, 100), isNull, reason: 'no HDG on this link: nothing said');
      c.parse('HDG {"deg":null,"rel":0,"north":"none","age":-1,"still":true}', 100);
      expect(headingNoteText(c, 101), 'The Recon has no north yet: walk a few steps with the Recon pointing ahead.');
      c.parse('HDG {"deg":225.4,"rel":0,"north":"walk","age":3,"still":false}', 102);
      expect(headingNoteText(c, 103), 'The solid arrow on your icon is the way the Recon points: 225° south west, north from a straight walk.');
      c.parse('HDG {"deg":2,"rel":0,"north":"set","age":3,"still":false}', 104);
      expect(headingNoteText(c, 105), contains('north set by hand'));
      expect(headingNoteText(c, 104 + hdgFreshS), contains('GPS course'));
      expect(compassOf(359), 'north');
      expect(compassOf(90), 'east');
    });
  });

  group('the meter: the signal now, the strongest so far, which way it goes', () {
    List<(double, double)> series(double Function(double t) f) => [for (var t = 1.0; t <= 15; t++) (t, f(t))];

    test('rising, falling, steady', () {
      expect(foxTrend(series((t) => t <= 10 ? -80 : -70), now: 15.5), FoxTrend.rising);
      expect(foxTrend(series((t) => t <= 10 ? -60 : -72), now: 15.5), FoxTrend.falling);
      expect(foxTrend(series((t) => t.toInt().isEven ? -69 : -71), now: 15.5), FoxTrend.steady);
      expect(foxTrend(series((t) => t <= 10 ? -70 : -68), now: 15.5), FoxTrend.steady, reason: 'under 3 dB');
    });

    test('a change within its readings\' own scatter is steady', () {
      // a signal swinging 12 dB from one reading to the next: the last five 3.2 dB over the ten
      // before, by chance
      final prior = [for (var t = 1; t <= 10; t++) (t.toDouble(), t.isEven ? -64.0 : -76.0)];
      final recent = [for (var t = 11; t <= 15; t++) (t.toDouble(), t.isOdd ? -62.0 : -74.0)];
      expect(foxTrend([...prior, ...recent], now: 15.2), FoxTrend.steady);
      // the same change with the readings holding still is called
      final calm = [for (var t = 1; t <= 10; t++) (t.toDouble(), -70.0), for (var t = 11; t <= 15; t++) (t.toDouble(), -66.8)];
      expect(foxTrend(calm, now: 15.2), FoxTrend.rising);
    });

    test('unknown: too few readings, or none lately', () {
      expect(foxTrend(const [], now: 0), FoxTrend.unknown);
      expect(foxTrend(const [(14.0, -70.0), (15.0, -60.0)], now: 15), FoxTrend.unknown, reason: 'nothing before them');
      expect(foxTrend(series((t) => t <= 10 ? -80 : -70), now: 15 + foxLiveS), FoxTrend.unknown, reason: 'the newest too old');
    });

    test('the signal while fresh; the strongest of the readings or of the walk', () {
      final m = foxMeter(const [(10.0, -75.0), (11.0, -68.0)], now: 12, best: -60);
      expect((m.dbm, m.ago, m.best), (-68.0, 1.0, -60.0));
      expect(foxMeter(const [(10.0, -75.0), (11.0, -58.0)], now: 12, best: -60).best, -58.0);
      final stale = foxMeter(const [(10.0, -75.0)], now: 10 + foxLiveS);
      expect((stale.dbm, stale.best), (null, -75.0));
      expect(foxMeter(const [], now: 0).dbm, isNull);
      expect(const FoxMeterRead(dbm: -60.2, best: -50.4).sameAs(const FoxMeterRead(dbm: -59.9, best: -49.6)), isTrue, reason: 'the same to the dB');
    });
  });

  group('the buzz: faster and stronger as the signal rises (FIND IT\'s and the strip\'s)', () {
    test('the pace and the buzz from the signal', () {
      expect((foxNear(-95), foxNear(-65), foxNear(-35), foxNear(-120), foxNear(-10)), (0.0, 0.5, 1.0, 0.0, 1.0));
      expect(foxBeatEvery(null), const Duration(milliseconds: 2000), reason: 'nothing heard: it looks again in 2 s');
      expect(foxBeatEvery(-95), const Duration(milliseconds: 1400));
      expect(foxBeatEvery(-65), const Duration(milliseconds: 1073), reason: 'the curve squared: slow until close');
      expect(foxBeatEvery(-35), const Duration(milliseconds: 90));
      var last = foxBeatEvery(-100);
      for (var d = -99; d <= -30; d++) {
        expect(foxBeatEvery(d) <= last, isTrue, reason: 'never slower as it rises ($d dBm)');
        last = foxBeatEvery(d);
      }
      expect(foxBuzzOf(-95), (ms: 25, amp: 60), reason: 'a light tick far off');
      expect(foxBuzzOf(-65), (ms: 58, amp: 158));
      expect(foxBuzzOf(-35), (ms: 90, amp: 255), reason: 'a full-strength buzz on top of it');
    });

    testWidgets('the beat at the signal\'s pace, none while nothing is heard', (t) async {
      num? dbm = -35;
      final beats = <num>[];
      final p = FoxPulse(() => dbm, beats.add)..start();
      await t.pump(const Duration(milliseconds: 1000));
      expect(beats.length, 11, reason: 'on top of it: every 90 ms');
      dbm = -95;
      beats.clear();
      await t.pump(const Duration(milliseconds: 2700));
      expect(beats.length, 2, reason: 'far off: every 1.4 s');
      dbm = null;
      beats.clear();
      await t.pump(const Duration(seconds: 5));
      expect(beats, isEmpty);
      p.stop();
      expect(p.on, isFalse);
      await t.pump(const Duration(seconds: 3));
    });
  });

  group('the walk stays on the maps when the hunt ends, till a new one begins', () {
    late Board b;
    late FakeBackend fake;
    late FoxHunt h;

    // the hunt's i-th second 35 - i s ago (a page sent again has its seconds where they were)
    Future<void> walk(int hunt, int n, {int from = 1}) async {
      await b.foxTrackAsk(from: from == 1 ? 0 : from - 1);
      for (var i = from; i < from + n; i++) {
        fake.feed(_pt(hunt, i, ago: (35 - i) * 1000, rssi: -80 + i * 0.5, x: i * 1.3));
      }
      fake.feed('OK fox track $hunt $n ${from + n - 1} 0 0');
      await pump();
    }

    setUp(() async {
      b = Board(clock: _wall);
      fake = FakeBackend();
      b.attach(fake);
      h = FoxHunt(board: b, where: (_) => null)..fitInline = true;
      fake.feed(_fox);
      await pump();
      h.watch(true);
      await walk(4, 30);
      expect(h.running, isTrue);
      expect(h.scene.pts, hasLength(30));
      expect(h.scene.ended, isFalse);
    });

    tearDown(() {
      h.watch(false);
      b.detach();
    });

    test('STOP: the walk stays, as it was; a new target is a new walk', () async {
      fake.feed(_foxOff);
      await pump();
      expect(h.running, isFalse, reason: 'the target let go');
      expect(h.hunting, isTrue, reason: 'the board\'s walk still has its number till its next answer');
      expect(h.scene.ended, isTrue);
      expect(h.scene.pts, hasLength(30));
      h.tag(); // (the app's own seconds go with the target)
      await b.foxTrackAsk();
      fake.feed('OK fox track 0 0 0 0 0');
      await pump();
      expect(b.ctl.foxTrack.board, isEmpty, reason: 'the board\'s walk is gone');
      expect(h.scene.pts, hasLength(30), reason: 'but not from the maps');
      expect(h.meter.dbm, isNull, reason: 'no hunt: nothing on the meter');
      fake.feed('FOX {"target":"11:22:33:44:55:66","rssi":-70,"ago":100,"tracking":true,"buzzer":false,"led":true}');
      await pump();
      expect(h.running, isTrue);
      expect(h.scene.pts, isEmpty, reason: 'a new target: its own walk');
      expect(h.keptWalk, isNull);
    });

    test('a hunt with no MAC ends with its walk too (an FPV channel on the Recon\'s screen)', () async {
      fake.feed(_foxOff);
      await pump();
      await b.foxTrackAsk();
      fake.feed('OK fox track 0 0 0 0 0');
      await pump();
      // an FPV hunt started on the Recon: a new number
      await b.foxTrackAsk();
      fake.feed('FOXPT {"h":9,"i":1,"ago":0,"src":"fpv","rssi":-55,"max":-50,"n":1,"lat":$lat0,"lon":$lon0,"acc":3,"gsrc":"phone"}');
      fake.feed('OK fox track 9 1 1 0 0');
      await pump();
      expect(h.running, isTrue);
      expect(h.source, 'fpv');
      expect(h.scene.pts, hasLength(1), reason: 'the FPV hunt\'s walk, not the last one\'s');
      // it ends: its number gone from the board's answer
      await b.foxTrackAsk();
      fake.feed('OK fox track 0 0 0 0 0');
      await pump();
      expect(h.running, isFalse);
      expect((h.scene.ended, h.scene.pts.length), (true, 1));
    });

    test('the link goes and comes back on the same hunt: it carries on from the walk', () async {
      b.reset(); // (the link went: a new attach forgets the board)
      await pump();
      expect(h.running, isFalse);
      expect((h.scene.ended, h.scene.pts.length), (true, 30));
      fake.feed(_fox); // back, still on it
      await pump();
      expect(h.running, isTrue);
      expect(h.scene.pts, hasLength(30), reason: 'the walk before, while the board sends it again');
      expect(h.scene.ended, isFalse);
      await walk(4, 10); // its first page again
      expect(h.scene.pts, hasLength(30), reason: 'nothing twice');
      await walk(4, 25, from: 11); // the rest, and five new seconds
      expect(h.scene.pts, hasLength(35));
      expect(h.keptWalk, isNull, reason: 'all of it back from the board: nothing more kept');
    });

    test('Clear walk clears it from the maps as well', () async {
      fake.feed(_foxOff);
      await pump();
      expect(h.scene.pts, hasLength(30));
      fake.feed(_fox);
      await pump();
      await b.foxTrackClear();
      fake.feed('OK fox track clear');
      await pump();
      expect(h.scene.pts, isEmpty);
      fake.feed(_foxOff);
      await pump();
      expect(h.scene.pts, isEmpty, reason: 'nothing walked since the clear');
    });

    test('the meter: the walk\'s newest second, its loudest, and Foxhunter\'s lines', () async {
      final m = h.meter;
      // the FOX line's reading (800 ms before it came) is the newest
      expect(m.dbm, -61);
      expect(m.best, -60, reason: 'the walk\'s loudest second');
      expect(h.meterReads().length, greaterThan(30 - 1));
      b.feed('RSSI: -52 dBm', ts: _wall() - 0.2);
      expect(h.meter.dbm, -52);
      expect(h.meter.best, -52);
    });
  });

  group('MeDot: the cone the way you face', () {
    testWidgets('solid for the Recon\'s heading, an outline for the GPS\'s course, none standing', (t) async {
      _app(t);
      var now = 1000.0;
      final b = Board(clock: () => now);
      final hd = ReconHeading(board: b);
      Future<void> dot({double? course}) async {
        await t.pumpWidget(MaterialApp(home: Center(child: SizedBox(width: 44, height: 44, child: MeDot(course: course, heading: hd)))));
        await t.pump(const Duration(milliseconds: 300));
      }

      await dot();
      expect(_cone(t), isNull, reason: 'standing, no heading from the Recon: no cone');
      await dot(course: 90);
      expect((_cone(t)!.deg, _cone(t)!.solid), (90.0, false), reason: 'the GPS\'s course: an outline');
      b.feed('HDG {"deg":200.4,"rel":11,"north":"walk","age":4,"still":false}', ts: now - 1);
      await t.pump(const Duration(milliseconds: 300));
      expect((_cone(t)!.deg, _cone(t)!.solid), (200.0, true), reason: 'the Recon\'s heading wins, solid');
      // its lines stop: 5 s on, the GPS's course again by itself
      now += hdgFreshS;
      await t.pump(const Duration(seconds: 5));
      expect((_cone(t)!.deg, _cone(t)!.solid), (90.0, false));
      // no north yet: the GPS's course
      b.feed('HDG {"deg":null,"rel":11,"north":"none","age":-1,"still":false}', ts: now);
      await t.pump(const Duration(milliseconds: 300));
      expect(_cone(t)!.solid, isFalse);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 6));
    });

    testWidgets('on a map turned by hand, the cone (and the foxhunt map\'s caret) turns with it (its marker kept upright)', (t) async {
      _app(t);
      final hd = ReconHeading(board: Board(clock: () => 1000));
      Future<void> map({bool caret = false}) => t.pumpWidget(
        MaterialApp(
          home: FlutterMap(
            options: const MapOptions(initialCenter: LatLng(lat0, lon0), initialZoom: 16, initialRotation: 30),
            children: [
              MarkerLayer(
                rotate: true,
                markers: [Marker(point: const LatLng(lat0, lon0), width: 44, height: 44, child: MeDot(course: 90, heading: hd, caret: caret))],
              ),
            ],
          ),
        ),
      );
      await map();
      await t.pump();
      expect(_cone(t)!.deg, closeTo(120, 1e-9), reason: 'east on a map turned 30 degrees');
      await t.pumpWidget(const SizedBox());
      await map(caret: true);
      await t.pump();
      expect(_caret(t)!.deg, closeTo(120, 1e-9), reason: 'the caret too');
      await t.pumpWidget(const SizedBox());
    });

    testWidgets('the foxhunt map\'s you, the caret alone, read at a glance: a plain dot with no way known, a big filled caret for the Recon\'s heading, a thick outlined one for the GPS\'s course; its lock a faint ring well out', (t) async {
      _app(t);
      var now = 1000.0;
      final b = Board(clock: () => now);
      final hd = ReconHeading(board: b);
      Future<void> dot({double? course, bool locked = true}) async {
        await t.pumpWidget(
          MaterialApp(
            home: Center(child: SizedBox(width: 44, height: 44, child: MeDot(course: course, heading: hd, locked: locked, caret: true, size: foxCaretSize))),
          ),
        );
        await t.pump(const Duration(milliseconds: 300));
      }

      final paint = find.byWidgetPredicate((w) => w is CustomPaint && w.painter is MeCaret);
      RenderObject drawn() => t.renderObject(paint);
      const r = foxCaretSize / 2;
      // the other maps' lock ring (a green circle round the icon): never on this one
      final ring = find.descendant(
        of: find.byType(MeDot),
        matching: find.byWidgetPredicate((w) {
          final d = w is Container ? w.decoration : null;
          return d is BoxDecoration && d.shape == BoxShape.circle && d.border != null;
        }),
      );
      // (a pattern checks the calls of a kind in the order they come: each one listed)
      PaintPattern lock() => paints..circle(radius: MeCaret.lockR, strokeWidth: MeCaret.lockW, style: PaintingStyle.stroke, color: C.green.withValues(alpha: MeCaret.lockA));
      PaintPattern plain(PaintPattern p) => p..circle(radius: r * MeCaret.dotK + MeCaret.dotEdge, color: C.bg)..circle(radius: r * MeCaret.dotK, color: C.me);

      // no way known: one plain dot in your colour, a dark edge; nothing that points, no ring
      await dot(locked: false);
      expect(find.byType(MeBadge), findsNothing, reason: 'the caret in place of your icon');
      expect(paint, findsOneWidget, reason: 'one mark');
      expect(_caret(t)!.deg, isNull, reason: 'no way known: never a caret pointing a way made up');
      expect(t.getSize(paint), const Size.square(foxCaretSize));
      expect(drawn(), plain(paints));
      expect(drawn(), paintsExactlyCountTimes(#drawPath, 0), reason: 'nothing that points');
      expect(drawn(), paintsExactlyCountTimes(#drawCircle, 2), reason: 'the dot and its edge, no ring: nothing like the hunt\'s rings and marks');
      // locked on you (FOLLOW): a faint thin ring well out, painted first, never the other maps' ring
      await dot();
      expect(ring, findsNothing, reason: 'not the other maps\' lock ring');
      expect(drawn(), plain(lock()));
      expect(drawn(), paintsExactlyCountTimes(#drawCircle, 3), reason: 'the faint ring, then the dot and its edge');
      expect(MeCaret.lockR, greaterThan(r + MeCaret.outEdge), reason: 'well out past the caret, never a target with it');
      expect(MeCaret.lockA, lessThan(0.6), reason: 'faint');
      // the GPS's course: outlined, a thick line of your colour round a dark inside, a dark edge
      await dot(course: 45, locked: false);
      expect((_caret(t)!.deg, _caret(t)!.solid), (45.0, false), reason: 'the GPS\'s course: outlined');
      expect(
        drawn(),
        paints
          ..path(style: PaintingStyle.stroke, strokeWidth: MeCaret.outEdge, color: C.bg)
          ..path(style: PaintingStyle.fill, color: C.bg)
          ..path(style: PaintingStyle.stroke, strokeWidth: MeCaret.outLine, color: C.me),
      );
      expect(MeCaret.outLine, greaterThanOrEqualTo(3), reason: 'thick enough to read on a satellite picture');
      expect(drawn(), paintsExactlyCountTimes(#drawCircle, 0), reason: 'not locked: no lock ring');
      expect(_cone(t), isNull, reason: 'no cone besides');
      // the Recon's heading: filled in your colour, a dark edge
      b.feed('HDG {"deg":300,"rel":1,"north":"set","age":2,"still":false}', ts: now);
      await t.pump(const Duration(milliseconds: 300));
      expect((_caret(t)!.deg, _caret(t)!.solid), (300.0, true), reason: 'the Recon\'s heading: solid');
      expect(drawn(), paints..path(style: PaintingStyle.stroke, strokeWidth: MeCaret.solidEdge, color: C.bg)..path(style: PaintingStyle.fill, color: C.me));
      // its lines stop: 5 s on, the GPS's course again by itself
      now += hdgFreshS;
      await t.pump(const Duration(seconds: 5));
      expect((_caret(t)!.deg, _caret(t)!.solid), (45.0, false));
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 6));
    });

    testWidgets('FIND IT\'s map: your icon and its cone, as on every map but the foxhunt map', (t) async {
      _app(t);
      final b = Board(clock: _wall);
      final h = FoxHunt(board: b, where: (_) => null)..fitInline = true;
      await t.runAsync(() async {
        Wardrive.I.gotFixAt(const WdFix(lat0, lon0, 4, 2, 60), _wall()); // walking north east
        await Future<void>.delayed(const Duration(milliseconds: 20));
      });
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: ListView(children: [FoxMap(hunt: h)]))));
      for (var i = 0; i < 6; i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
        await t.pump(const Duration(milliseconds: 100));
      }
      expect(find.byType(MeDot), findsOneWidget);
      expect(find.descendant(of: find.byType(MeDot), matching: find.byType(MeBadge)), findsOneWidget, reason: 'your icon');
      expect((_cone(t)!.deg, _cone(t)!.solid), (60.0, false), reason: 'its cone outlined along the GPS\'s course');
      expect(_caret(t), isNull, reason: 'no caret');
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 2));
    });

    testWidgets('your Recon on the node maps (a device\'s, the drones\', a detection\'s, FPV\'s, triangulation\'s): your icon, no caret; the mesh\'s other nodes their badges', (t) async {
      final m = _app(t);
      m.ingestFleet({
        'nodes': [
          {'id': 'A1B2C3', 'alias': 'Recon', 'lat': lat0, 'lon': lon0, 'online': true, 'age': 1, 'color': 190},
          {'id': 'D4E5F6', 'alias': 'Relay', 'lat': lat0 + 0.0005, 'lon': lon0, 'online': true, 'age': 1, 'color': 30},
        ],
      }, src: 'ble');
      Board.I.nodeId = 'A1B2C3'; // the Recon on this phone: that node is you
      addTearDown(() {
        Board.I.nodeId = '';
      });
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: FlutterMap(options: const MapOptions(initialCenter: LatLng(lat0, lon0), initialZoom: 17), children: [nodeMarkers()]),
        ),
      );
      await t.pump();
      expect(find.byType(MeBadge), findsOneWidget, reason: 'your Recon: your icon');
      expect(_caret(t), isNull, reason: 'no caret');
      expect(find.byType(NodeBadge), findsOneWidget, reason: 'the other node: its badge');
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 1)); // the model's change, sent on
    });
  });

  group('the foxhunt map: the hunt on a map of its own', () {
    testWidgets('nothing hunted: said so, with the way to start a hunt; the board asked while it shows', (t) async {
      _app(t);
      expect(FoxHunt.I.scene.isEmpty, isTrue, reason: 'no hunt yet in this run');
      final fake = FakeBackend();
      Board.I.attach(fake);
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const FoxHuntMapPage()));
      await _settle(t, 4);
      expect(find.text('FOXHUNT MAP'), findsOneWidget, reason: 'its title');
      expect(find.text('Nothing is hunted'), findsOneWidget);
      expect(find.textContaining('Start a hunt from the Devices page: HUNT on a device'), findsOneWidget);
      expect(find.text('Back to the hunt'), findsOneWidget);
      expect(find.byType(FlutterMap), findsNothing);
      expect(find.byKey(const ValueKey('mapRow:hunt')), findsNothing);
      expect(FoxHunt.I.watchers, 1, reason: 'a hunt begun on the Recon\'s own screen shows up here');
      await t.pumpWidget(const SizedBox());
      expect(FoxHunt.I.watchers, 0);
      Board.I.detach();
      Board.I.reset();
      await t.pump(const Duration(seconds: 6)); // (the work a reset sets off)
    });

    testWidgets('a hunt: its strip snug over the map, the target by its MAC with its pencil, the meter, BUZZ and HEAT kept for this map, you the caret; STOP: the walk stays, Hunt again', (t) async {
      _app(t);
      FoxHunt.I.fitInline = true;
      final fake = await _hunting(t);
      await t.runAsync(() async {
        fake.feed(_recon);
        await Future<void>.delayed(const Duration(milliseconds: 20));
      });
      await t.runAsync(FoxHunt.I.refit);
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const FoxHuntMapPage()));
      await _settle(t, 6);
      final strip = find.byKey(const ValueKey('mapRow:hunt'));
      expect(strip, findsOneWidget, reason: 'a hunt runs: its strip');
      // snug with the top of the map, the map's own strip right under it; on a phone its width
      final map = t.getRect(find.byType(FlutterMap));
      final r = t.getRect(find.byType(FoxHuntStrip)); // (the hunt's row, WALK / SPIN under it)
      expect(r.bottom, closeTo(map.top, 0.5));
      expect(t.getRect(find.byKey(const ValueKey('foxRow'))).top, closeTo(map.top, 0.5));
      expect((r.left, r.width), (map.left, map.width), reason: 'a phone: the map\'s width');
      // what is hunted: its MAC, whole (no name yet), with the pencil to name it
      expect(t.widget<Text>(find.byKey(const ValueKey('huntMeterName'))).data, 'AA:BB:CC:DD:EE:FF');
      expect(find.descendant(of: strip, matching: find.byType(RenamePencil)), findsOneWidget);
      // the meter: the signal now and the strongest so far
      final mr = FoxHunt.I.meter;
      expect(mr.dbm, isNotNull);
      expect(find.descendant(of: strip, matching: find.text('${mr.dbm!.round()}')), findsOneWidget);
      expect(find.descendant(of: strip, matching: find.text('DBM')), findsOneWidget);
      expect(find.descendant(of: strip, matching: find.text('BEST ${mr.best!.round()}')), findsOneWidget);
      final bar = find.byWidgetPredicate((w) => w is CustomPaint && w.painter is FoxMeterBar);
      expect(bar, findsOneWidget);
      expect((t.widget<CustomPaint>(bar).painter as FoxMeterBar).best, mr.best, reason: 'the strongest so far marked on the bar');
      // a reading: the strip redrawn alone, never the map built again
      final fm = t.widget<FlutterMap>(find.byType(FlutterMap));
      await t.runAsync(() async {
        fake.feed('FOX {"target":"aa:bb:cc:dd:ee:ff","rssi":-55,"ago":200,"tracking":true,"buzzer":false,"led":true}');
        await Future<void>.delayed(const Duration(milliseconds: 20));
      });
      await _settle(t, 2);
      expect(identical(t.widget<FlutterMap>(find.byType(FlutterMap)), fm), isTrue, reason: 'the map as it was');
      // BUZZ on a phone: on, and taps
      expect(t.widget<Text>(find.text('BUZZ')).style!.color, C.text);
      await t.tap(find.text('BUZZ'));
      await _settle(t, 2);
      expect(t.widget<Text>(find.text('BUZZ')).style!.color, C.silk, reason: 'off');
      // HEAT: the heatmap under the walk; off and on again, kept for this map
      expect(find.byType(FoxHeatLayer), findsOneWidget);
      expect(_walk(), findsOneWidget);
      await t.tap(find.text('HEAT'));
      await _settle(t, 2);
      expect(find.byType(FoxHeatLayer), findsNothing);
      expect(_walk(), findsOneWidget, reason: 'the walk stays');
      var p = FoxMapPrefs();
      await t.runAsync(p.load);
      expect((p.heat, p.buzz), (false, false), reason: 'kept');
      await t.tap(find.text('HEAT'));
      await _settle(t, 2);
      expect(find.byType(FoxHeatLayer), findsOneWidget);
      p = FoxMapPrefs();
      await t.runAsync(p.load);
      expect(p.heat, isTrue);
      // you on the map, standing, no way known yet: the plain dot, and on the map how to give it
      // one
      await t.runAsync(() async {
        Wardrive.I.gotFixAt(const WdFix(lat0 - 0.0002, lon0 + 0.0001, 4), _wall());
        await Future<void>.delayed(const Duration(milliseconds: 20));
      });
      await t.pump(const Duration(milliseconds: 300));
      await _settle(t, 2);
      expect(_caret(t)!.deg, isNull);
      final noWay = find.byKey(const ValueKey('foxNoWay'));
      expect(noWay, findsOneWidget, reason: 'no way known: said on the map');
      expect(find.descendant(of: noWay, matching: find.text('No direction yet: walk a few steps with the Recon pointing ahead')), findsOneWidget);
      final mapBox = t.getRect(find.byType(FlutterMap));
      expect(mapBox.contains(t.getRect(noWay).center), isTrue, reason: 'on the map itself');
      expect(t.getRect(noWay).bottom, greaterThan(mapBox.center.dy), reason: 'near its bottom');
      // you over the heat, the walk and the hunt's marks: drawn after them
      final order = [
        for (final e in find.byWidgetPredicate((w) => w is FoxHeatLayer || w is FoxWalkLayer || w is MeDot).evaluate()) e.widget.runtimeType,
      ];
      expect(order, [FoxHeatLayer, FoxWalkLayer, MeDot], reason: 'the heat, then the walk, then you on top');
      expect(t.widget<MeDot>(find.byType(MeDot)).size, foxCaretSize, reason: 'big on this map');
      // the caret the way your Recon points, once it says (this map alone: no icon, no cone); the
      // line gone
      await t.runAsync(() async {
        fake.feed('HDG {"deg":135,"rel":2,"north":"walk","age":8,"still":false}');
        await Future<void>.delayed(const Duration(milliseconds: 20));
      });
      await t.pump(const Duration(milliseconds: 300));
      await _settle(t, 2);
      expect(noWay, findsNothing, reason: 'a way known: the line gone');
      final caret = _caret(t);
      expect(caret, isNotNull, reason: 'you on the map, facing the way your Recon points');
      expect(caret!.solid, isTrue);
      expect(caret.deg, closeTo(135, 1e-9));
      expect(find.byType(MeBadge), findsNothing, reason: 'the caret in place of your icon');
      expect(_cone(t), isNull);
      // STOP on the page: the board told; once it stops, the strip goes, the walk and its heat
      // stay with what it was of, and Hunt again
      fake.sent.clear();
      await t.tap(find.byKey(const ValueKey('foxMapStop')));
      await _settle(t, 2);
      expect(fake.sent, contains('fox target -'));
      await t.runAsync(() async {
        fake.feed(_foxOff);
        await Future<void>.delayed(const Duration(milliseconds: 20));
      });
      await _settle(t, 3);
      expect(find.byKey(const ValueKey('mapRow:hunt')), findsNothing);
      expect(find.byKey(const ValueKey('foxMapStop')), findsNothing);
      expect(t.widget<Text>(find.byKey(const ValueKey('foxMapEnded'))).data, 'The hunt of AA:BB:CC:DD:EE:FF ended: its walk stays here till a new hunt begins.');
      expect(_walk(), findsOneWidget, reason: 'what was walked stays');
      expect(find.byType(FoxHeatLayer), findsOneWidget);
      expect(FoxHunt.I.scene.ended, isTrue);
      // HEAT still its own to switch while the walk stays
      await t.tap(find.text('HEAT'));
      await _settle(t, 2);
      expect(find.byType(FoxHeatLayer), findsNothing);
      expect(_walk(), findsOneWidget);
      // Hunt again, the hunt's raccoon on it: the same device, by its MAC
      expect(t.widget<Btn>(find.byKey(const ValueKey('foxMapAgain'))).art, huntArt);
      fake.sent.clear();
      await t.tap(find.byKey(const ValueKey('foxMapAgain')));
      await _settle(t, 2);
      expect(fake.sent, contains('fox target AA:BB:CC:DD:EE:FF'));
      expect(t.takeException(), isNull);
      await t.pumpWidget(const SizedBox());
      expect(FoxHunt.I.watchers, 0);
      Board.I.detach();
      Board.I.reset();
      await t.pump(const Duration(seconds: 6));
    });

    testWidgets('on a computer BUZZ is greyed and takes no taps; a wide window keeps the strip a phone\'s width, at the left', (t) async {
      _app(t);
      t.view.physicalSize = const Size(1400, 900);
      t.view.devicePixelRatio = 1;
      debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
      FoxHunt.I.fitInline = true;
      await _hunting(t);
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const FoxHuntMapPage()));
      await _settle(t, 6);
      final strip = find.byKey(const ValueKey('mapRow:hunt'));
      expect(strip, findsOneWidget);
      final map = t.getRect(find.byType(FlutterMap));
      final r = t.getRect(find.byType(FoxHuntStrip)); // (the hunt's row, WALK / SPIN under it)
      expect(r.width, closeTo(foxStripMaxW, 0.5), reason: 'not stretched over the map\'s width');
      expect(r.left, closeTo(map.left, 0.5), reason: 'at the left');
      expect(r.bottom, closeTo(map.top, 0.5), reason: 'snug with the top of the map');
      expect(t.widget<Text>(find.text('BUZZ')).style!.color, C.off);
      await t.tap(find.text('BUZZ'), warnIfMissed: false);
      await _settle(t, 2);
      final p = FoxMapPrefs();
      await t.runAsync(p.load);
      expect(p.buzz, isTrue, reason: 'untouched: a computer has nothing to vibrate');
      expect(t.widget<Text>(find.text('BUZZ')).style!.color, C.off);
      debugDefaultTargetPlatformOverride = null;
      await t.pumpWidget(const SizedBox());
      Board.I.detach();
      Board.I.reset();
      await t.pump(const Duration(seconds: 6));
    });

    test('HEAT and BUZZ: as the MAP tab kept them (map.prefs.v1) till this map keeps its own', () async {
      SharedPreferences.setMockInitialValues({'map.prefs.v1': jsonEncode({'wd': 1, 'heat': false, 'buzz': false})});
      var p = FoxMapPrefs();
      await p.load();
      expect((p.heat, p.buzz), (false, false), reason: 'what the MAP tab had');
      p.heat = true;
      await p.save();
      p = FoxMapPrefs();
      await p.load();
      expect((p.heat, p.buzz), (true, false), reason: 'its own from now on');
      final mp = MapPrefs();
      await mp.load();
      expect(mp.wd, 1, reason: 'the MAP tab keeps the rest');
      expect(mp.toJson().keys, isNot(anyOf(contains('heat'), contains('buzz'), contains('fox'))), reason: 'none of the hunt kept by the MAP tab');
    });
  });

  testWidgets('the main MAP tab while a hunt runs: no hunt strip, no walk, no heatmap; your Recon\'s cone the way it points', (t) async {
    final m = _app(t);
    FoxHunt.I.fitInline = true;
    m.ingestFleet({
      'nodes': [
        {'id': 'A1B2C3', 'alias': 'Recon', 'lat': lat0 - 0.0002, 'lon': lon0 + 0.0001, 'online': true, 'age': 1, 'color': 190},
      ],
    }, src: 'ble');
    final fake = await _hunting(t);
    Board.I.nodeId = 'A1B2C3'; // the Recon on this phone: the node on the map is you
    m.changed();
    await t.runAsync(FoxHunt.I.refit);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t, 6);
    expect(FoxHunt.I.running, isTrue, reason: 'a hunt runs');
    expect(find.byKey(const ValueKey('mapRow:toggles')), findsOneWidget);
    expect(find.byKey(const ValueKey('mapRow:hunt')), findsNothing, reason: 'the hunt has a map of its own');
    expect(find.text('BUZZ'), findsNothing);
    expect(find.text('HEAT'), findsNothing);
    expect(find.text('FOX'), findsNothing);
    expect(_walk(), findsNothing);
    expect(find.byType(FoxHeatLayer), findsNothing);
    expect(FoxHunt.I.watchers, 0, reason: 'the walk never asked for here');
    // your Recon's marker: the cone the way it points, once it says
    await t.runAsync(() async {
      fake.feed('HDG {"deg":135,"rel":2,"north":"walk","age":8,"still":false}');
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await t.pump(const Duration(milliseconds: 300));
    await _settle(t, 2);
    final cone = _cone(t);
    expect(cone, isNotNull, reason: 'your Recon on the map, facing the way it points');
    expect(cone!.solid, isTrue);
    expect(cone.deg, closeTo(135, 1e-9));
    expect(find.descendant(of: find.byType(MeDot), matching: find.byType(MeBadge)), findsOneWidget, reason: 'your icon, the cone on it');
    expect(_caret(t), isNull, reason: 'the caret is the foxhunt map\'s alone');
    await t.pumpWidget(const SizedBox());
    Board.I.detach();
    Board.I.reset();
    await t.pump(const Duration(seconds: 6));
  });
}
