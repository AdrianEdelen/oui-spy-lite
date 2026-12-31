// A drone's detection location on the MAP tab and the wardrive map, with the drone live and gone,
// beside a red detection (a Flock camera) of the same family. The user: "make it nice/clean,
// uniform, looking good": the same ring and spider as any detection, in hot pink, flat (no glow);
// one box in the detections' style; the dashed line to the drone's marker, or to its last-seen
// spot marked with the time; then the detection map and the drone's page. No box over another,
// none off the screen or cut short. DETLOC_PNG_DIR=<dir> writes each screen as a PNG.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/adsb_module.dart' show TrafficKeys;
import 'package:ouispy_mesh/views/common.dart' show allDetections;
import 'package:ouispy_mesh/views/detect_map.dart';
import 'package:ouispy_mesh/views/drones_view.dart';
import 'package:ouispy_mesh/views/heard_here.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/wd_map_layer.dart';
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:ouispy_mesh/views/shown.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

import 'local_mesh_test.dart' show FakeLink;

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

final _shot = GlobalKey();
final _pngDir = Platform.environment['DETLOC_PNG_DIR'];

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

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    for (final a in ['mavic', 'spider', 'marmot', 'hawk']) {
      await precacheImage(AssetImage('assets/art/marker-$a.png'), ctx);
      await precacheImage(AssetImage('assets/art/marker-$a-halo.png'), ctx);
    }
  });
  await _settle(t, 3);
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2.625);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

const _lat0 = 36.9741, _lon0 = -122.0308;
const _drone = '60:60:1F:AA:BB:CC';
const _flock = 'B4:E3:F9:01:02:03';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();

  testWidgets('a drone detection location beside a red detection, the drone live then gone, on the MAP tab and the wardrive map', (t) async {
    final m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    final tmp = Directory.systemTemp.createTempSync('detloc');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    await t.runAsync(_fonts); // the app's own type: the boxes are measured and checked as the phone draws them
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;
    if (_pngDir != null) debugDisableShadows = false; // the glows, as on the phone

    m.conn('ble')
      ..device = 'recon'
      ..link = Link.up;
    // the board connected an hour ago, as on a drive: the map's Detections SESSION (since then)
    // has the detections the test makes
    m.boardSince = m.now - 3600;
    Board.I.nodeId = '49709C';
    m.ingestFleet({
      'nodes': [
        {'id': '49709C', 'alias': 'Recon', 'lat': _lat0, 'lon': _lon0, 'online': true, 'age': 1, 'color': 190},
      ],
    }, src: 'ble');
    final now = m.now;
    // the drone in the air north-east, its flight down the road from where the car heard it
    m.drones[_drone] = Drone({
      'mac': _drone,
      'alias': 'Mavic 3',
      'lat': _lat0 + 0.0011,
      'lon': _lon0 + 0.0009,
      'plat': _lat0 + 0.0013,
      'plon': _lon0 + 0.0016,
      'pilot_dist_m': 64,
      'first': now - 200,
      'last': now - 1,
      'track': [
        [now - 120, _lat0 + 0.0002, _lon0 + 0.0003],
        [now - 60, _lat0 + 0.0007, _lon0 + 0.0006],
        [now - 1, _lat0 + 0.0011, _lon0 + 0.0009],
      ],
    });
    // the Recon's detections: the drone (its Remote ID) and a Flock camera
    m.targets[_drone] = Target(_drone)
      ..descr = 'DRONE Mavic 3'
      ..type = 'RID'
      ..dom = 'ble'
      ..first = now - 200
      ..last = now - 2
      ..seen = [Seen('49709C', -58, 1)];
    m.targets[_flock] = Target(_flock)
      ..descr = 'Flock camera'
      ..type = 'WIFI'
      ..dom = 'wifi'
      ..first = now - 200
      ..last = now - 2
      ..seen = [Seen('49709C', -66, 1)];
    // the wardrive running: where the car caught each of them, its fixes on the clock [wall]
    late final double wall;
    await t.runAsync(() async {
      await MacDb.reset();
      MacDb.factory = databaseFactoryFfi;
      MacDb.pathOverride = '${tmp.path}/ouispy.db';
      await Wardrive.I.load();
      wall = DateTime.now().millisecondsSinceEpoch / 1000;
      await Wardrive.I.startSession(at: wall - 120);
      for (var i = 0; i < 40; i++) {
        Wardrive.I.gotFixAt(WdFix(_lat0 - 0.0012 + i * 0.00004, _lon0 - 0.0008 + i * 0.00002, 4), wall - 120 + i * 3);
      }
      // no fresh fix by the time the screens are drawn: the MAP tab goes by where the Recon says it
      // is (a fix over 30 s old gives way to it; this track ends 40 m from it), the wardrive map
      // by the track's end, as ever
      Wardrive.I.fixTs = wall - 60;
      Wardrive.I.ingest({'t': 'ble', 'mac': _drone, 'rssi': -55, 'name': '', 'lat': _lat0 - 0.0006, 'lon': _lon0 - 0.0005}, ts: wall - 60);
      Wardrive.I.ingest({'t': 'wifi', 'mac': _flock, 'rssi': -62, 'ssid': 'Flock-1A2B', 'ch': 6, 'sec': 'WPA2', 'lat': _lat0 - 0.0003, 'lon': _lon0 + 0.0006}, ts: wall - 30);
      for (var i = 0; i < 12; i++) {
        Wardrive.I.ingest({'t': 'wifi', 'mac': '02:10:00:00:00:${(i + 16).toRadixString(16)}', 'rssi': -70, 'ssid': 'net$i', 'ch': 6, 'sec': 'WPA2', 'lat': _lat0 - 0.001 + i * 0.00012, 'lon': _lon0 - 0.0012 + i * 0.0001}, ts: wall - 100 + i * 5);
      }
      await Wardrive.I.settle();
    });

    (int, List<String>) shown() => (
      find.byType(HeardHere).evaluate().length,
      [for (final e in find.textContaining('detection location').evaluate()) (e.widget as Text).data ?? ''],
    );

    // Every name on the map (a detection's box, a drone's, a pilot's, a node's, a place's): whole
    // (not cut short), inside the map, over no other name, no mark and no line; on the detection
    // map ([apart]) every mark whole and apart as well. Returns what it found, for the eye.
    String clean(String what, {bool apart = false}) {
      final map = find.byType(FlutterMap);
      final mapRect = t.getRect(map);
      final cam = MapCamera.of(t.element(find.descendant(of: map, matching: find.byType(MarkerLayer)).first));
      final pts = ScreenPoints(cam);
      Offset on(LatLng p) => mapRect.topLeft + pts.of(p);
      Rect rectOf(Element e) {
        final b = e.renderObject! as RenderBox;
        return b.localToGlobal(Offset.zero) & b.size;
      }

      // the names: each one's text and its frame round it (its pill's padding and border)
      final names = <(String, Rect)>[];
      for (final e in find.descendant(of: map, matching: find.byType(Text)).evaluate()) {
        final text = (e.widget as Text).data ?? '';
        if (text.isEmpty || text.contains('Esri') || RegExp(r'^\d+$').hasMatch(text)) continue;
        final p = e.renderObject! as RenderParagraph;
        expect(p.didExceedMaxLines, isFalse, reason: '$what: "$text" cut short');
        // Toolbar captions are controls, not geographic labels. Still check truncation above.
        if (e.findAncestorWidgetOfExactType<TrafficKeys>() != null) continue;
        // the one look every name has: the detection boxes' type, white, in a frame, flat (no glow,
        // ever: the user, 0.2.322)
        final style = (e.widget as Text).style;
        expect((style?.fontFamily, style?.fontSize, style?.color), (pillStyle.fontFamily, pillStyle.fontSize, pillStyle.color), reason: '$what: "$text" in another type');
        final frame = t.widget<Container>(find.ancestor(of: find.byWidget(e.widget), matching: find.byType(Container)).first).decoration as BoxDecoration?;
        expect(frame?.boxShadow ?? const <BoxShadow>[], isEmpty, reason: '$what: "$text" with a glow');
        expect(frame?.border, isNotNull, reason: '$what: "$text" without its frame');
        final r = rectOf(e);
        names.add((text, Rect.fromLTRB(r.left - 6, r.top - 2.5, r.right + 6, r.bottom + 2.5)));
      }
      // the marks: rings, pins, badges, dots (each as it is drawn), the CircleLayers' rings, the
      // wardriven dots
      final marks = <(String, Rect)>[
        for (final e in find
            .descendant(
              of: map,
              matching: find.byWidgetPredicate(
                (w) =>
                    w is HeardHere ||
                    w is DetEndRing ||
                    w is LiveRing ||
                    w is PilotPin ||
                    w is MeDot ||
                    w is MeBadge ||
                    w is NodeBadge ||
                    w is ArtPin ||
                    w.runtimeType.toString() == '_HitRing' ||
                    (w is DecoratedBox && w.decoration is BoxDecoration && (w.decoration as BoxDecoration).shape == BoxShape.circle),
              ),
            )
            .evaluate())
          (e.widget.runtimeType.toString(), rectOf(e)),
        for (final l in t.widgetList<CircleLayer>(find.descendant(of: map, matching: find.byType(CircleLayer))))
          for (final c in l.circles)
            if (!c.useRadiusInMeter) ('ring', Rect.fromCircle(center: on(c.point), radius: c.radius + c.borderStrokeWidth / 2)),
        for (final l in t.widgetList<WdLayer>(find.descendant(of: map, matching: find.byType(WdLayer))))
          for (final xy in l.dots.pts)
            for (var i = 0; i + 1 < xy.length; i += 2) ('wardriven dot', Rect.fromCircle(center: mapRect.topLeft + pts.mercator(xy[i], xy[i + 1]), radius: wdDotRadius(cam.zoom))),
      ];
      // the lines: every polyline, the wardrive's tracks and trail, a pilot's leader
      final lines = <(String, Offset, Offset)>[
        for (final l in t.widgetList<PolylineLayer>(find.descendant(of: map, matching: find.byType(PolylineLayer))))
          for (final pl in l.polylines)
            for (var i = 1; i < pl.points.length; i++) ('line', on(pl.points[i - 1]), on(pl.points[i])),
        for (final l in t.widgetList<WdLayer>(find.descendant(of: map, matching: find.byType(WdLayer)))) ...[
          for (final tr in l.tracks)
            for (var i = 2; i + 1 < tr.pts.length; i += 2) ('track', mapRect.topLeft + pts.mercator(tr.pts[i - 2], tr.pts[i - 1]), mapRect.topLeft + pts.mercator(tr.pts[i], tr.pts[i + 1])),
          for (var i = 1; i < (l.live?.length ?? 0); i++)
            ('trail', on(LatLng(l.live![i - 1].lat, l.live![i - 1].lon)), on(LatLng(l.live![i].lat, l.live![i].lon))),
        ],
        for (final e in find.descendant(of: map, matching: find.byWidgetPredicate((w) => w is CustomPaint && w.painter?.runtimeType.toString() == '_Leader')).evaluate())
          () {
            final p = (e.widget as CustomPaint).painter as dynamic, o = rectOf(e).topLeft;
            return ('leader', o + (p.a as Offset), o + (p.b as Offset));
          }(),
      ];
      for (final (i, (text, r)) in names.indexed) {
        expect(mapRect.inflate(0.5).contains(r.topLeft) && mapRect.inflate(0.5).contains(r.bottomRight), isTrue, reason: '$what: "$text" off the map at $r');
        for (final (o, q) in names.take(i)) {
          expect(r.overlaps(q), isFalse, reason: '$what: "$text" over the name "$o"');
        }
        for (final (k, q) in marks) {
          expect(r.overlaps(q.deflate(1)), isFalse, reason: '$what: "$text" over a mark ($k at $q)');
        }
        for (final (k, a, b) in lines) {
          expect(segHitsRect(a, b, r), isFalse, reason: '$what: "$text" over a $k ($a to $b)');
        }
      }
      // a detection's name beside its ring (a detection is a ring with its art, a drone's detection
      // location and its last-seen spot rings of their own), never on its own
      const rings = {'ring', '_HitRing', 'HeardHere', 'DetEndRing'};
      for (final (text, r) in names) {
        if (!RegExp('Flock|detection location|last seen').hasMatch(text)) continue;
        final near = marks.where((k) => rings.contains(k.$1) && r.inflate(28).overlaps(k.$2));
        expect(near, isNotEmpty, reason: '$what: "$text" has no ring beside it');
      }
      // a detection location's dashed line ends in a mark: the drone's ring, or its last-seen ring
      for (final l in t.widgetList<PolylineLayer>(find.descendant(of: map, matching: find.byType(PolylineLayer)))) {
        for (final pl in l.polylines) {
          if (pl.color.withValues(alpha: 1) != detPink || pl.points.length != 2) continue;
          final end = on(pl.points.last);
          final into = marks.where((k) => (k.$1 == 'LiveRing' || k.$1 == 'DetEndRing' || k.$1 == 'ArtPin') && k.$2.inflate(1).contains(end));
          expect(into, isNotEmpty, reason: '$what: a detection line ends at $end, in no drone ring or last-seen ring');
        }
      }
      if (apart) {
        // each mark whole: none over another (the art inside a ring, the ring's own box, are the
        // ring's: a mark inside a larger one, or the same, is that one)
        final uniq = <(String, Rect)>[];
        for (final (k, q) in marks) {
          if (k == 'wardriven dot') continue; // the wardrive's cloud of dots: theirs to crowd
          if (!uniq.any((u) => (u.$2.topLeft - q.topLeft).distance < 0.6 && (u.$2.bottomRight - q.bottomRight).distance < 0.6)) uniq.add((k, q));
        }
        final outer = [
          for (final (k, q) in uniq)
            if (!uniq.any((o) => o.$2.width * o.$2.height > q.width * q.height && o.$2.inflate(0.5).contains(q.topLeft) && o.$2.inflate(0.5).contains(q.bottomRight))) (k, q),
        ];
        for (final (i, (k, q)) in outer.indexed) {
          for (final (k2, q2) in outer.take(i)) {
            expect(q.deflate(1).overlaps(q2.deflate(1)), isFalse, reason: '$what: the $k at $q over the $k2 at $q2');
          }
        }
      }
      expect(names, isNotEmpty);
      return '${names.length} names, ${marks.length} marks, ${lines.length} line segments';
    }

    // every name the map should show is there (none left out for want of room)
    void named(String what, List<String> names) {
      for (final n in names) {
        final f = find.descendant(of: find.byType(FlutterMap), matching: find.textContaining(n.startsWith('=') ? RegExp('^${RegExp.escape(n.substring(1))}\$') : RegExp(RegExp.escape(n))));
        expect(f, findsOneWidget, reason: '$what: the name "$n" shown once');
      }
    }

    Future<void> screen(Widget body, String name, {required List<String> live, required List<String> gone}) async {
      await t.pumpWidget(RepaintBoundary(key: _shot, child: MaterialApp(debugShowCheckedModeBanner: false, theme: buildTheme(), home: Scaffold(backgroundColor: C.bg, body: body))));
      await _settle(t);
      await _snap(t, '${name}_live');
      // one mark, one box for the drone; the red detection its own
      expect(shown().$1, 1, reason: '$name live: one mark');
      expect(shown().$2, hasLength(1), reason: '$name live: one box ${shown().$2}');
      expect(shown().$2.single, matches(RegExp(r'^Mavic 3 · detection location\n\d+ m to drone$')));
      expect(find.textContaining('last seen'), findsNothing, reason: '$name live: its line ends at the drone');
      clean('$name live', apart: true);
      named('$name live', live);
      // the drone gone
      m.drones[_drone]!.raw['last'] = m.now - 400;
      m.changed();
      WdMapPrefs.I.set((p) => p.lock = WdMapPrefs.I.lock); // a nudge to the wardrive layers
      await _settle(t, 10); // (the Detect tab draws its changes at most four times a second)
      await _snap(t, '${name}_gone');
      expect(shown().$1, 1, reason: '$name gone: one mark');
      expect(shown().$2, hasLength(1), reason: '$name gone: one box');
      expect(find.textContaining(RegExp(r'^Mavic 3 · last seen \d\d:\d\d:\d\d$')), findsOneWidget, reason: '$name gone: its last-seen spot named');
      clean('$name gone', apart: true);
      named('$name gone', gone);
      m.drones[_drone]!.raw['last'] = m.now - 1;
      m.changed();
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 2));
    }

    await screen(
      const MapView(),
      'map_tab',
      live: ['=Recon', '=Mavic 3', 'detection location'],
      gone: ['=Recon', 'detection location', 'last seen'],
    );
    WdMapPrefs.I.set((p) => p.lock = false);
    await screen(
      const WardriveView(),
      'wardrive_map',
      live: ['=Mavic 3', '=PILOT 64 m', '=Flock-1A2B · Flock camera', 'detection location'],
      gone: ['=Flock-1A2B · Flock camera', 'detection location', 'last seen'],
    );

    // the drone's page: its own map, the drone where it was last, where the car heard it from
    m.drones[_drone]!.raw['heard'] = [m.now - 60, _lat0 - 0.0006, _lon0 - 0.0005, _lat0 + 0.0007, _lon0 + 0.0006];
    m.changed();
    await t.pumpWidget(RepaintBoundary(key: _shot, child: MaterialApp(debugShowCheckedModeBanner: false, theme: buildTheme(), home: const DroneDetail(mac: _drone))));
    await _settle(t);
    await _snap(t, 'drone_page');
    expect(find.byType(HeardHere), findsOneWidget);
    expect(shown().$2.single, matches(RegExp(r'^Mavic 3 · detection location\n\d+ m to drone$')));
    clean('drone page', apart: true);
    named('drone page', ['=Mavic 3', '=PILOT 64 m', '=Recon', 'detection location']);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));

    // the detection map, as the Detect tab hands it every detection: the board in the car (no place
    // of its own, the phone carries it), its hits pinned where the car was when it caught them
    App.I.ble = LocalMesh(m, FakeLink(), store: MeshStore.test(null, false))..selfId = '49709C';
    m.nodes['49709C']!.raw
      ..remove('lat')
      ..remove('lon');
    // caught a little apart on the drive: the drone a minute before the track's clock, the Flock
    // camera since; times on that clock, not the time now, so each is pinned at the same place on
    // the track however long the test has taken to get here (a slow computer took 10 s longer and
    // pinned them elsewhere, 40 s more and the Flock camera's time was past the track's end)
    m.targets[_drone]!.last = wall - 60;
    m.targets[_flock]!.last = wall - 30;
    m.changed();
    // (the Detect tab builds it again as the detections change, at most four times a second)
    await screen(
      ShownBuilder(every: const Duration(milliseconds: 250), listenable: m, builder: (c, _) => DetectMap(hits: allDetections(m))),
      'detection_map',
      live: ['=Mavic 3', '=PILOT 64 m', '=Flock camera', 'detection location'],
      gone: ['=Flock camera', 'detection location', 'last seen'],
    );


    // the maps' last reads answered before the database is waited on (one still out answers only
    // on a pump, and the database's queue would wait for it for good)
    await _settle(t);
    debugDisableShadows = true;
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
    await t.runAsync(() async {
      Wardrive.I.stopSession();
      await Wardrive.I.settle();
      await MacDb.reset();
    });
    MacDb.factory = null;
    MacDb.pathOverride = null;
  });
}
