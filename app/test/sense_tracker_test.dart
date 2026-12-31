// A mesh radar's cone or its motion tracker (views/mesh_sensors_view.dart SenseConeView): the tab over
// the cone on the radar's own page, kept for every radar at once (Settings.senseTracker). The tracker
// shows that radar's own readings, sounding on its page. Sensors > MESH is a list of the radars, a row
// each opening its page: no cone, no tracker and no sound on the list. The speaker on its page (and
// the Grove's, and maximized) is the same switch as Settings > Sound > Motion tracker, saved, and
// muted it draws on and plays nothing. A radar that says someone is there but places nobody: one
// contact straight ahead at its distance. Made-up node 5E2A01 at a made-up place. TRACKER_PNG_DIR=<dir>
// writes pictures (the app's own fonts): the page with its cone, the page with its tracker, the list.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/mesh_sensors.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/talk_audio.dart';
import 'package:ouispy_mesh/data/talk_codec.dart' show talkAudioRate;
import 'package:ouispy_mesh/data/tracker_sound.dart';
import 'package:ouispy_mesh/data/tracker_tones.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/mesh_sensor_page.dart';
import 'package:ouispy_mesh/views/mesh_sensors_view.dart';
import 'package:ouispy_mesh/views/motion_tracker.dart';
import 'package:ouispy_mesh/views/sense_max.dart';
import 'package:ouispy_mesh/views/sense_cone.dart';
import 'package:ouispy_mesh/views/sensors_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

const node = '5E2A01';
final _shot = GlobalKey();
final _pngDir = Platform.environment['TRACKER_PNG_DIR'];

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

class _Link implements LineLink {
  final _l = StreamController<String>.broadcast();
  final _s = StreamController<bool>.broadcast();
  @override
  String get name => 'fake';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async {}
}

Future<void> _fonts() async {
  final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  // the art (Bigfoot, someone there) loads off the main loop
  await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 200)));
  await t.pump();
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2.625);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// A radar on the fleet, placed and aimed, its last minutes of readings, two people in its cone
/// now ([porch]: a second radar, someone there 3.2 m off whom it has not placed); the app's settings
/// loaded (they save), its sound through [sp].
Future<Model> _seed(WidgetTester t, _Speaker sp, {bool tracker = false, bool porch = false}) async {
  SharedPreferences.setMockInitialValues({'senseTracker': tracker});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s))..ble = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
  await t.runAsync(s.load);
  final now = m.now;
  m.ingestFleet({
    'nodes': [
      {'id': node, 'alias': 'Hall radar', 'online': true, 'color': 60, 'age': 1, 'rssi': -61, 'cfg': {'fw': 'Nov30 14:02:11N'}, 'lat': 40.0, 'lon': -75.0, 'aim': 30},
      if (porch) {'id': '5E2A02', 'alias': 'Porch radar', 'online': true, 'age': 1},
    ],
  });
  if (porch) {
    m.ingestSense({'node': '5E2A02', 'seq': 1, 'ev': 0, 'kind': 'radar', 'pres': 1, 'dist': 3.2, 'n': 1, 'fov': 120, 'rng': 6.0, 'vr': 1.5}, now);
  }
  for (var i = 12; i >= 0; i--) {
    m.ingestSense({
      'node': node,
      'seq': 100 - i,
      'ev': 0,
      'kind': 'radar',
      'pres': 1,
      'hr': 70 + (i % 5),
      'br': 13 + (i % 3),
      'dist': 0.84,
      'n': 2,
      'tg': [[0.31, 0.80, 0.0], [-1.2, 2.4, 0.3]],
      'lux': 40 + i,
      'fov': 120,
      'rng': 6.0,
      'vr': 1.5,
    }, now - i * 0.5);
  }
  TrackerSound.I
    ..audio = sp
    ..allowed = (() => s.alertSound && s.sndMotion && !m.muteAll)
    ..talking = (() => false);
  return m;
}

void _size(WidgetTester t, double w, double h) {
  t.view.physicalSize = Size(w * 2.625, h * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
}

Widget _app(Widget home) => MaterialApp(theme: buildTheme(), home: RepaintBoundary(key: _shot, child: home));

/// The SharedPreferences value saved for [k].
Future<bool?> _saved(WidgetTester t, String k) => t.runAsync<bool?>(() async => (await SharedPreferences.getInstance()).getBool(k));

Future<void> _frames(WidgetTester t, int n) async {
  for (var i = 0; i < n; i++) {
    await t.pump(const Duration(milliseconds: 16));
  }
}

int _samples(_Speaker sp) => sp.played.fold<int>(0, (a, p) => a + p.length);

Finder get _cone => find.byWidgetPredicate((w) => w is CustomPaint && w.painter is SenseConePainter);

void main() {
  final allowed0 = TrackerSound.I.allowed, talking0 = TrackerSound.I.talking;
  setUpAll(() async {
    TestWidgetsFlutterBinding.ensureInitialized();
    await _fonts();
    // the tracker's sounds, the reference's own, read from the files (the app reads them from its assets)
    TrackerSamples.loadWith((a) => ByteData.sublistView(File(a).readAsBytesSync()));
  });
  tearDown(() {
    TrackerSound.I
      ..audio = TalkAudio.I
      ..allowed = allowed0
      ..talking = talking0;
    Board.I.reset();
  });

  test('a radar that says someone is there but places nobody: one contact straight ahead at its distance', () {
    final sensors = <String, MeshSensor>{};
    senseIngest(sensors, {'node': node, 'seq': 1, 'kind': 'radar', 'pres': 1, 'dist': 2.1, 'n': 1, 'rng': 6.0}, 1000);
    final s = sensors[node]!;
    expect(s.contacts(1000).single.x, 0);
    expect(s.contacts(1000).single.y, 2.1);
    expect(s.nearest(1000), 2.1);
    expect(s.freshAt(1005.9), isTrue);
    expect(s.freshAt(1006.5), isFalse);
    expect(s.contacts(1006.5), isEmpty, reason: 'no report for 6 s: nobody counts as there');
    // placed: where it says, each of them
    senseIngest(sensors, {'node': node, 'seq': 2, 'kind': 'radar', 'pres': 1, 'dist': 0.9, 'tg': [[0.3, 0.8, 0], [-1.2, 2.4, 0.3]]}, 1001);
    expect(s.contacts(1001).length, 2);
    expect(s.nearest(1001), closeTo(0.854, 0.001));
    // nobody: none, nothing made up
    senseIngest(sensors, {'node': node, 'seq': 3, 'kind': 'radar', 'pres': 0, 'n': 0}, 1002);
    expect(s.contacts(1002), isEmpty);
    expect(s.nearest(1002), isNull);
  });

  testWidgets('the radar\'s page: its cone, then its tracker by the tab, kept for every radar and sounding here, and back', (t) async {
    final sp = _Speaker();
    await _seed(t, sp);
    _size(t, 412, 2700);
    await t.pumpWidget(_app(const MeshSensorPage(node: node)));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('CONE'), findsOneWidget);
    expect(find.text('TRACKER'), findsOneWidget);
    expect(_cone, findsOneWidget);
    expect(find.byType(MotionTracker), findsNothing);
    await _snap(t, 'radar-page-cone');

    await t.tap(find.text('TRACKER'));
    await t.pump();
    expect(find.byType(MotionTracker), findsOneWidget);
    expect(_cone, findsNothing);
    expect(App.I.s.senseTracker, isTrue);
    expect(await _saved(t, 'senseTracker'), isTrue, reason: 'kept');
    // as wide as the panel, the picture's proportions; its people still listed under it
    final box = t.getRect(find.byType(MotionTracker));
    expect(box.height, closeTo(box.width / trackerAspect, 0.5));
    expect(find.textContaining('0.9 m away'), findsOneWidget);
    expect(find.byType(TrackerMute), findsOneWidget);
    // it moves and sounds here: the wave out on the knock, the contact tone for its two people
    await _frames(t, 90);
    expect(sp.starts, 1);
    expect(sp.played, isNotEmpty);
    await _snap(t, 'radar-page-tracker');

    await t.tap(find.text('CONE'));
    await t.pump();
    expect(_cone, findsOneWidget);
    expect(find.byType(MotionTracker), findsNothing);
    expect(sp.stops, 1, reason: 'its sound gone with it');
    expect(await _saved(t, 'senseTracker'), isFalse);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
  });

  testWidgets('Sensors > MESH: the radars listed, a row each with what it reads now, no cone, tracker or sound there; a row opens its page, its tracker sounding there', (t) async {
    final sp = _Speaker();
    await _seed(t, sp, tracker: true, porch: true);
    _size(t, 412, 915);
    await t.pumpWidget(_app(const Scaffold(body: MeshSensorsPane())));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('MESH SENSORS'), findsOneWidget);
    expect(find.text('2 OF 2 LIVE'), findsOneWidget);
    expect([for (final r in t.widgetList<MeshSensorRow>(find.byType(MeshSensorRow))) r.s.node], [node, '5E2A02'], reason: 'live first, then by name');
    expect(find.text('Hall radar'), findsOneWidget);
    expect(find.text('Porch radar'), findsOneWidget);
    expect(find.text('60 GHz radar · node $node'), findsOneWidget);
    expect(find.text('2 people there · 70\u00a0bpm · 13\u00a0breaths/min · 0.8\u00a0m'), findsOneWidget);
    expect(find.text('Someone there · 3.2\u00a0m'), findsOneWidget, reason: 'only what it sent');
    // the list, not a radar: the tracker kept on (the tab) shows on a radar's page, not here
    expect(find.byType(MotionTracker), findsNothing);
    expect(_cone, findsNothing);
    expect(find.byType(TrackerMute), findsNothing);
    expect(find.byKey(const ValueKey('senseMax')), findsNothing);
    await _frames(t, 90);
    expect(sp.starts, 0, reason: 'nothing sounds on the list');
    expect(t.takeException(), isNull);
    await _snap(t, 'mesh-list');

    await t.tap(find.text('Hall radar'));
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.byType(MeshSensorPage), findsOneWidget);
    expect(find.byType(MotionTracker), findsOneWidget, reason: 'the tab kept: its tracker, on its page');
    await _frames(t, 90);
    expect(sp.starts, 1, reason: 'sounding on its page');
    expect(sp.played, isNotEmpty);

    // back: the list again, its sound gone with the page
    await t.tap(find.byIcon(Ph.arrowLeft));
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.byType(MeshSensorPage), findsNothing);
    expect(find.byType(MeshSensorRow), findsNWidgets(2));
    expect(sp.stops, greaterThanOrEqualTo(1), reason: 'the speaker let go');
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
  });

  testWidgets('the page\'s tracker muted plays nothing and lets the speaker go; sound on, it plays again', (t) async {
    final sp = _Speaker();
    await _seed(t, sp, tracker: true);
    _size(t, 412, 2700);
    await t.pumpWidget(_app(const MeshSensorPage(node: node)));
    await t.pump(const Duration(milliseconds: 300));
    await _frames(t, 90);
    expect(sp.played, isNotEmpty);
    await t.tap(find.byType(TrackerMute));
    await t.pump();
    expect(App.I.s.sndMotion, isFalse);
    expect(sp.stops, 1, reason: 'muted: the speaker let go');
    final n = _samples(sp);
    await _frames(t, 150);
    expect(_samples(sp), n, reason: 'nothing more played');
    expect(find.byType(MotionTracker), findsOneWidget);
    await t.tap(find.byType(TrackerMute));
    await t.pump();
    expect(App.I.s.sndMotion, isTrue);
    expect(await _saved(t, 'sndMotion'), isTrue);
    await _frames(t, 150);
    expect(_samples(sp), greaterThan(n), reason: 'it sounds again');
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
  });

  testWidgets('the Grove radar\'s tracker has its speaker too', (t) async {
    final sp = _Speaker();
    await _seed(t, sp);
    _size(t, 412, 915);
    sensorsTab.value = 0;
    Board.I.feed('SENSOR {"port":"i2c","sda":9,"scl":8,"unit":"MR60BHA2","list":"mr60@6E"}');
    Board.I.feed('SENSOR {"s":"mr60","a":110,"id":"198D1C","pres":1,"dist":0.84,"hr":72,"br":14,"n":1,"tg":[[0.31,0.80,0.05]],"rng":6.0,"fov":120,"vr":1.5}');
    await t.pumpWidget(_app(const Scaffold(body: SensorsView())));
    await t.pump(const Duration(milliseconds: 100));
    expect(find.byType(TrackerMute), findsOneWidget);
    await t.tap(find.byType(TrackerMute));
    await t.pump();
    expect(App.I.s.sndMotion, isFalse);
    expect(find.byIcon(Ph.speakerSlash), findsOneWidget);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
  });

  testWidgets('maximized: the tracker or the cone as big as the screen lets it, all its readings live below, sounding as on its page', (t) async {
    final sp = _Speaker();
    final m = await _seed(t, sp, tracker: true);
    SenseMaxPage max() => SenseMaxPage(get: () => App.I.m.sensors[node], listen: App.I.m, clock: () => App.I.m.now, title: 'Hall radar');
    _size(t, 412, 915);
    await t.pumpWidget(_app(max()));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.byType(MotionTracker), findsOneWidget);
    final box = t.getRect(find.byType(MotionTracker));
    expect(box.width, closeTo(412, 1), reason: 'the whole width of a phone');
    expect(box.height, closeTo(412 / trackerAspect, 1));
    // all it reads, below it
    expect(find.text('2 PEOPLE THERE'), findsOneWidget);
    for (final l in ['HEART RATE', 'BREATHING', 'DISTANCE', 'PEOPLE', 'LIGHT']) {
      expect(find.text(l), findsOneWidget, reason: l);
      expect(t.getRect(find.text(l)).top, greaterThan(box.bottom), reason: '$l below the tracker');
    }
    expect(find.textContaining('0.9 m away'), findsOneWidget, reason: 'each person it places');
    expect(find.textContaining('heart and breathing within 1.5 m'), findsOneWidget);
    expect(find.text('LIVE'), findsOneWidget);
    // it sounds here as on its page
    await _frames(t, 90);
    expect(sp.starts, 1);
    expect(sp.played, isNotEmpty);
    await _snap(t, 'max-phone-tracker');
    // live: they go, it says so at once
    m.ingestSense({'node': node, 'seq': 200, 'ev': 0, 'kind': 'radar', 'pres': 0, 'n': 0, 'fov': 120, 'rng': 6.0, 'vr': 1.5}, m.now);
    await _frames(t, 20);
    expect(find.text('NOBODY THERE'), findsOneWidget);
    expect(find.text('2 PEOPLE THERE'), findsNothing);
    // the cone by the same tab, kept
    await t.tap(find.text('CONE'));
    await t.pump();
    expect(_cone, findsOneWidget);
    expect(find.byType(MotionTracker), findsNothing);
    expect(App.I.s.senseTracker, isFalse);
    await _snap(t, 'max-phone-cone-nobody');
    await t.pump(const Duration(seconds: 1));
  });

  testWidgets('maximized on a wide window: the view most of its height, the readings in a row under it', (t) async {
    await _seed(t, _Speaker(), tracker: true);
    _size(t, 1440, 900);
    await t.pumpWidget(_app(SenseMaxPage(get: () => App.I.m.sensors[node], listen: App.I.m, clock: () => App.I.m.now, title: 'Hall radar')));
    await t.pump(const Duration(milliseconds: 300));
    final box = t.getRect(find.byType(MotionTracker));
    expect(box.height, greaterThan(900 * 0.5), reason: 'most of its height');
    final hr = t.getRect(find.text('HEART RATE')), dist = t.getRect(find.text('DISTANCE'));
    expect(hr.top, greaterThan(box.bottom));
    expect((hr.top - dist.top).abs(), lessThan(40), reason: 'side by side');
    await _frames(t, 30);
    await _snap(t, 'max-desktop-tracker');
    await t.tap(find.text('CONE'));
    await t.pump();
    await _snap(t, 'max-desktop-cone');
    await t.pump(const Duration(seconds: 1));
  });

  testWidgets('maximized on a phone: everything on the screen at once, nothing to scroll, on a short phone too', (t) async {
    for (final (w, h) in [(412.0, 915.0), (393.0, 780.0), (360.0, 690.0)]) {
      for (final tracker in [true, false]) {
        final at = '${w.round()}x${h.round()} ${tracker ? 'tracker' : 'cone'}';
        await _seed(t, _Speaker(), tracker: tracker);
        _size(t, w, h);
        await t.pumpWidget(_app(SenseMaxPage(get: () => App.I.m.sensors[node], listen: App.I.m, clock: () => App.I.m.now, title: 'Hall radar')));
        await t.pump(const Duration(milliseconds: 300));
        expect(t.takeException(), isNull, reason: '$at: nothing overflows');
        expect(find.descendant(of: find.byType(SenseMaxPage), matching: find.byType(Scrollable)), findsNothing, reason: '$at: nothing to scroll');
        final view = t.getRect(tracker ? find.byType(MotionTracker) : _cone);
        expect(view.width, closeTo(w, 1), reason: '$at: the whole width');
        // every label on one line, none broken inside a word
        for (final l in ['DISTANCE', 'PEOPLE', 'LIGHT', 'HEART RATE', 'BREATHING']) {
          expect(t.getRect(find.text(l)).height, lessThan(20), reason: '$at: $l on one line');
        }
        for (final f in [
          find.text('2 PEOPLE THERE'),
          for (final l in ['HEART RATE', 'BREATHING', 'DISTANCE', 'PEOPLE', 'LIGHT']) find.text(l),
          find.textContaining('0.9 m away'),
          find.textContaining('2.7 m away'),
          find.textContaining('heart and breathing within 1.5 m'),
        ]) {
          final r = t.getRect(f);
          expect(r.top, greaterThanOrEqualTo(view.bottom - 0.5), reason: '$at: $f under the view');
          expect(r.bottom, lessThanOrEqualTo(h), reason: '$at: $f on the screen');
        }
        if (w == 393) await _snap(t, 'max-phone-short-${tracker ? 'tracker' : 'cone'}');
        await t.pumpWidget(const SizedBox());
        await t.pump(const Duration(seconds: 1));
      }
    }
  });

  testWidgets('the expand button by its tab opens it, on its page; its own button or Esc brings it back', (t) async {
    await _seed(t, _Speaker());
    _size(t, 412, 2700);
    await t.pumpWidget(_app(const MeshSensorPage(node: node)));
    await t.pump(const Duration(milliseconds: 300));
    await t.tap(find.byKey(const ValueKey('senseMax')));
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.byType(SenseMaxPage), findsOneWidget);
    expect(_cone, findsWidgets);
    await t.tap(find.byKey(const ValueKey('senseMaxClose')));
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.byType(SenseMaxPage), findsNothing);
    await t.tap(find.byKey(const ValueKey('senseMax')));
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.byType(SenseMaxPage), findsOneWidget);
    await t.sendKeyEvent(LogicalKeyboardKey.escape);
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.byType(SenseMaxPage), findsNothing, reason: 'Esc');
    await t.pump(const Duration(seconds: 1));
  });

  // last in the file: it runs the sound on a clock of its own, ahead of the other tests'
  testWidgets('walked away: no contact tone once its radar\'s word is old, RADAR SILENT, nobody shown; said again, back; said nobody, quiet and not silent', (t) async {
    final sp = _Speaker();
    await _seed(t, sp);
    _size(t, 430, 900);
    final clock0 = TrackerSound.I.clock;
    var clk = clock0();
    TrackerSound.I.clock = () => clk;
    addTearDown(() => TrackerSound.I.clock = clock0);
    TrackerSound.I.placed.clear();
    const id = '5E2A03';
    final ss = <String, MeshSensor>{};
    var seq = 0;
    void say({bool there = true}) => trackIngest(ss, {
      'node': id,
      'seq': ++seq,
      'pres': there ? 1 : 0,
      'n': there ? 1 : 0,
      if (there) 'dist': 1.2,
      if (there)
        'tg': [
          [0.1, 1.2, 0.0],
        ],
    }, clk);
    say();
    final r = ss[id]!;
    await t.pumpWidget(_app(Scaffold(body: MotionTracker(r, clock: () => clk))));
    // frames 60 a second; while they are there, a TRACK line every 0.1 s
    Future<void> runTo(double until, {bool lines = true}) async {
      var next = clk + 0.1;
      while (clk < until) {
        clk += 1 / 60;
        if (lines && clk >= next) {
          say();
          next += 0.1;
        }
        await t.pump(const Duration(microseconds: 16667));
      }
    }

    int pingsAfter(double at) => TrackerSound.I.placed.where((p) => p.$2 == TrackerTone.ping && p.$1 > (at * talkAudioRate).round()).length;
    List<(Offset, double)> shown() => MotionTracker.debugScene!.contacts;
    final start = clk;
    await runTo(clk + 2);
    expect(pingsAfter(start), greaterThan(0), reason: 'someone there: its contact tone');
    expect(shown(), hasLength(1));
    expect(find.text('RADAR SILENT'), findsNothing);
    // walked away, and the radar went quiet: no line from it at all
    final said = r.saidAt;
    await runTo(said + sensePeopleS - 0.05, lines: false);
    expect(shown(), hasLength(1), reason: 'within its word');
    expect(find.text('RADAR SILENT'), findsNothing);
    await runTo(said + sensePeopleS + 0.05, lines: false);
    expect(shown(), isEmpty, reason: 'past it: nobody drawn from its old reading');
    expect(find.text('RADAR SILENT'), findsOneWidget);
    await runTo(clk + 3, lines: false);
    // a tone is put in at most a frame and its lead ahead: none past the word's end and that
    expect(pingsAfter(said + sensePeopleS + 0.25), 0, reason: 'no tone once its word is old (the user: "i walked away and the alien one kept on beeping")');
    expect(find.text('RADAR SILENT'), findsOneWidget);
    // said again: back at once, the corner clear
    final back = clk;
    await runTo(clk + 2);
    expect(shown(), hasLength(1));
    expect(find.text('RADAR SILENT'), findsNothing);
    expect(pingsAfter(back), greaterThan(0));
    // the radar says nobody: no tone from the next frame on; it said so, so it is not silent
    say(there: false);
    final gone = clk;
    await runTo(clk + 3, lines: false);
    expect(shown(), isEmpty);
    expect(pingsAfter(gone + 0.25), 0);
    expect(find.text('RADAR SILENT'), findsNothing, reason: 'it said nobody: not silent');
    await t.pumpWidget(const SizedBox());
  });
}
