// The Grove radar on the Sensors tab's GROVE view (views/sensors_view.dart): the Seeed MR60BHA2 kit on
// the Recon's Grove port, its SENSOR lines as the C5 prints them, shown as the motion tracker first
// (views/motion_tracker.dart), then what the mesh radars show (someone there, heart rate, breathing,
// distance, people, light), with the tracker's pulse and pings through the speaker while it is on
// view; no alert, no notification. TRACKER_PNG_DIR=<dir> writes pictures (the app's own fonts): the
// phone's view, and the tracker alone at the reference picture's size (1566 x 984), the picture's
// own moment (its contacts, its wave, "41.71"), to lay over it; and the tracker's two sounds as WAVs.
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
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/talk_audio.dart';
import 'package:ouispy_mesh/data/tones.dart';
import 'package:ouispy_mesh/data/tracker_sound.dart';
import 'package:ouispy_mesh/data/tracker_tones.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/motion_tracker.dart';
import 'package:ouispy_mesh/views/sensors_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

final _shot = GlobalKey();
final _pngDir = Platform.environment['TRACKER_PNG_DIR'];

// What the Recon prints for the kit on its Grove port (the C5's port line, then a reading)
const _port = 'SENSOR {"port":"i2c","sda":9,"scl":8,"unit":"MR60BHA2","list":"mr60@6E"}';
const _reading =
    'SENSOR {"s":"mr60","a":110,"id":"198D1C","pres":1,"dist":0.84,"hr":72,"br":14,"n":2,"lux":38,'
    '"tg":[[0.31,0.80,0.05],[-0.50,1.90,0.00]],"rng":6.0,"fov":120,"vr":1.5}';

/// The reference picture's moment: its contacts (fitted off it), its wave, its metres.
const _refBlobs = [
  Offset(502.8, 189.2), Offset(571.0, 303.0), Offset(637.8, 109.0), Offset(751.2, 307.2), Offset(805.2, 312.8), Offset(882.8, 331.0),
  Offset(854.8, 190.2), Offset(967.8, 106.0), Offset(1100.8, 152.0), Offset(1038.0, 300.2), Offset(1079.5, 287.2), Offset(1175.5, 285.0),
];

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

Future<void> _snap(WidgetTester t, String name, double ratio) async {
  final dir = _pngDir;
  if (dir == null) return;
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: ratio);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// The app with a Recon on Bluetooth, the speaker [sp].
Model _app(_Speaker sp) {
  SharedPreferences.setMockInitialValues({});
  final m = Model();
  final st = Settings();
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
  Board.I.reset();
  sensorsTab.value = 0;
  TrackerSound.I
    ..audio = sp
    ..allowed = (() => st.alertSound && st.sndMotion && !m.muteAll)
    ..talking = (() => false);
  return m;
}

void _size(WidgetTester t, double w, double h, double dpr) {
  t.view.physicalSize = Size(w * dpr, h * dpr);
  t.view.devicePixelRatio = dpr;
  addTearDown(t.view.reset);
}

void main() {
  setUpAll(() async {
    TestWidgetsFlutterBinding.ensureInitialized();
    await _fonts();
    // the tracker's sounds, the reference's own, read from the files (the app reads them from its assets)
    TrackerSamples.loadWith((a) => ByteData.sublistView(File(a).readAsBytesSync()));
  });
  tearDown(() {
    Board.I.reset();
    TrackerSound.I.audio = TalkAudio.I;
  });

  testWidgets('the radar on the Grove port: the tracker first, then its readings; its sound while on view; no alert', (t) async {
    final sp = _Speaker();
    final m = _app(sp);
    _size(t, 412, 915, 2.625);
    Board.I.feed(_port);
    Board.I.feed(_reading);
    expect(Board.I.ctl.sensors.radar?.node, '198D1C');
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: RepaintBoundary(key: _shot, child: const Scaffold(body: SensorsView()))));
    await t.pump(const Duration(milliseconds: 100));
    // its art (Bigfoot, someone there) loads off the main loop
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 200)));

    // the tracker first, as wide as the view, the picture's proportions
    final tr = find.byType(MotionTracker);
    expect(tr, findsOneWidget);
    final box = t.getRect(tr);
    expect(box.width, 412);
    expect(box.height, closeTo(412 / trackerAspect, 0.5));
    expect(box.top, lessThan(t.getRect(find.text('2 PEOPLE THERE')).top), reason: 'the tracker over the readings');
    // the readings, as a mesh radar's
    expect(find.text('MR60BHA2'), findsOneWidget);
    expect(find.text('LIVE'), findsOneWidget);
    expect(find.text('2 PEOPLE THERE'), findsOneWidget);
    expect(find.text('HEART RATE'), findsOneWidget);
    expect(find.text('72'), findsOneWidget);
    expect(find.text('BREATHING'), findsOneWidget);
    expect(find.text('14'), findsOneWidget);
    expect(find.text('DISTANCE'), findsOneWidget);
    expect(find.text('0.84'), findsOneWidget);
    expect(find.text('PEOPLE'), findsOneWidget);
    expect(find.text('LIGHT'), findsOneWidget);
    expect(find.text('38'), findsOneWidget);
    expect(find.textContaining('Node 198D1C'), findsOneWidget);
    // the port, as for any unit
    expect(find.text('MR60'), findsOneWidget);
    expect(find.text('0x6E'), findsOneWidget);

    // moving while on view: a pulse as the wave goes out, a ping as it reaches them
    for (var i = 0; i < 60; i++) {
      await t.pump(const Duration(milliseconds: 16));
    }
    expect(sp.starts, greaterThan(0), reason: 'the speaker on for it');
    expect(sp.played, isNotEmpty);
    // nothing for the alerts: no detection, no alert, no notification
    expect(m.dets, isEmpty);
    expect(m.alerts, isEmpty);
    await _snap(t, 'grove-phone-412x915', 2.625);

    // off the view: quiet, the speaker off
    await t.pumpWidget(const SizedBox());
    expect(sp.stops, 1);
    final n = sp.played.length;
    await t.pump(const Duration(seconds: 2));
    expect(sp.played.length, n);
  });

  testWidgets('another unit on the port keeps its view: no tracker', (t) async {
    final sp = _Speaker();
    _app(sp);
    _size(t, 412, 915, 2.625);
    Board.I.feed('SENSOR {"port":"i2c","sda":8,"scl":9,"unit":"ENV III","list":"sht30@44,qmp6988@70"}');
    Board.I.feed('SENSOR {"s":"sht30","a":68,"t":23.41,"h":44.2}');
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: SensorsView())));
    await t.pump(const Duration(milliseconds: 100));
    expect(find.byType(MotionTracker), findsNothing);
    expect(find.text('ENV III'), findsOneWidget);
    expect(find.text('TEMPERATURE'), findsOneWidget);
    await t.pump(const Duration(seconds: 1));
    expect(sp.played, isEmpty);
    await t.pumpWidget(const SizedBox());
  });

  testWidgets('the tracker alone at the picture\'s size, at the picture\'s moment', (t) async {
    _size(t, trackerRefW, trackerRefH, 1);
    final scene = TrackerScene(contacts: [for (final b in _refBlobs) (b, 1.0)], wave: 657.26, dist: 41.71, hr: 72, br: 14);
    await t.pumpWidget(
      RepaintBoundary(
        key: _shot,
        child: CustomPaint(size: const Size(trackerRefW, trackerRefH), painter: MotionTrackerPainter(scene)),
      ),
    );
    await _snap(t, 'tracker-1566x984', 1);
    const nobody = TrackerScene(wave: 400);
    await t.pumpWidget(
      RepaintBoundary(
        key: _shot,
        child: const CustomPaint(size: Size(trackerRefW, trackerRefH), painter: MotionTrackerPainter(nobody)),
      ),
    );
    await _snap(t, 'tracker-1566x984-nobody', 1);
    // a canvas wider than the picture: more navy at the sides, the bar and the baseline out to its
    // edges, the contacts the same part of its width
    _size(t, 1284, 560, 1);
    await t.pumpWidget(
      RepaintBoundary(
        key: _shot,
        child: CustomPaint(size: const Size(1284, 560), painter: MotionTrackerPainter(scene)),
      ),
    );
    await _snap(t, 'tracker-1284x560', 1);
    final dir = _pngDir;
    if (dir != null) {
      for (final k in TrackerTone.values) {
        final pcm = [for (final v in trackerTone(k)!) (v * 0.8 * 32767).round()];
        File('$dir/tracker-${k.name}.wav').writeAsBytesSync(wavOf(pcm, 16000));
      }
    }
  });
}
