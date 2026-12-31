// Zooming the MAP tab on a phone with a crowd on it (the user: zooming on the maps is laggy,
// a pinch or a double tap). A Recon in a crowd has hundreds of detections round it, every one a
// pin and a name on the map, and its sightings come in several times a second. The map was
// built again with each of them, every pin and its art built again each time (a frame of 35 to
// 60 ms in a debug build with 600 of them, eight times a second, a zoom stalling with it); and
// at each frame of a zoom every name's pill was built again, and every live drone with its
// tracks, which were projected again point by point. Now:
// - sightings that leave a detection where it was, as it was, leave its pin as it was (the
//   very same widget, which Flutter goes no further into); one that moves it moves it at once;
// - at each frame of a zoom the names on the map are the same pills, moved, and the drones'
//   tracks the same layer, which keeps them worked out for the screen;
// - nothing is left off: a pin for every detection, the names placed, the drones drawn.
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/live_drones.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show LabelLayer;
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _lat0 = 36.9741, _lon0 = -122.0308;

String _mac(int n) => [0x02, 0x33, (n >> 16) & 0xFF, (n >> 8) & 0xFF, n & 0xFF, 0x11].map((x) => x.toRadixString(16).padLeft(2, '0').toUpperCase()).join(':');

/// The detections' pins on the map, in the order drawn: each a tap on the board's art.
List<Marker> _pins(WidgetTester t) => [
  for (final l in t.widgetList<MarkerLayer>(find.byType(MarkerLayer)))
    for (final m in l.markers)
      if (m.child case GestureDetector(child: Center(child: Opacity(child: ArtPin())))) m,
];

/// The names' pills on the map by their text (and which of that text each is).
Map<(String, int), Widget> _pills(WidgetTester t) {
  final out = <(String, int), Widget>{};
  final nth = <String, int>{};
  for (final p in t.widgetList<Positioned>(find.descendant(of: find.byType(LabelLayer), matching: find.byType(Positioned)))) {
    final text = find.descendant(of: find.byWidget(p), matching: find.byType(Text)).evaluate().map((e) => (e.widget as Text).data!).first;
    out[(text, nth[text] = (nth[text] ?? -1) + 1)] = p.child;
  }
  return out;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});

  testWidgets('the MAP tab with a crowd round the Recon: sightings that change nothing build no pin again, a zoom builds no name or drone again, and everything stays on the map', (t) async {
    final m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    Board.I.nodeId = '49709C';
    m.ingestFleet({
      'nodes': [
        {'id': '49709C', 'alias': 'Recon', 'lat': _lat0, 'lon': _lon0, 'online': true, 'age': 1, 'color': 190},
        {'id': 'A1B2C3', 'alias': 'Home', 'is_home': true, 'lat': _lat0 + 0.002, 'lon': _lon0 - 0.002, 'online': true, 'age': 2, 'color': 300},
      ],
    }, src: 'ble');
    // three hundred devices the Recon hears, all round it; two drones in the air with their tracks
    void sight(int i, {String node = '49709C'}) => m.ingestSighting({
      'mac': _mac(i),
      'ts': m.now,
      'descr': i % 7 == 0 ? 'Flock Safety' : '',
      'type': i % 7 == 0 ? 'OUI' : '',
      'dom': i.isEven ? 'ble' : 'wifi',
      'name': 'dev $i',
      'seen_by': [
        [node, -50 - i % 40, 1],
      ],
    });
    for (var i = 0; i < 300; i++) {
      sight(i);
    }
    final now = m.now;
    for (var k = 0; k < 2; k++) {
      m.ingestDrone({
        'mac': '60:60:1F:AA:BB:0$k',
        'id': 'SN$k',
        'alias': 'Mavic $k',
        'lat': _lat0 + 0.0008 * (k + 1),
        'lon': _lon0 + 0.0006,
        'plat': _lat0 - 0.0004,
        'plon': _lon0 + 0.0009 * (k + 1),
        'hdg': 30.0 * k,
        'first': now - 120,
        'last': now - 1,
        'track': [
          for (var i = 0; i < 200; i++) [now - 200 + i, _lat0 + 0.0008 * (k + 1) - i * 0.000004, _lon0 + 0.0006 + i * 0.000003],
        ],
      });
    }
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    for (var i = 0; i < 8; i++) {
      await t.pump(const Duration(milliseconds: 60));
    }
    final ctl = t.widget<FlutterMap>(find.byType(FlutterMap)).mapController!;
    expect(find.byTooltip(RegExp('^Locked on')), findsWidgets, reason: 'locked on the Recon, the crowd round it');
    final pins0 = _pins(t);
    expect(pins0, hasLength(300), reason: 'a pin for every detection');

    // a second of sightings, each device heard again just as it was: the map's layers are built
    // again (the model tells them), never the map itself (the wardrive map's way), and every pin
    // is the very same one
    final map0 = t.widget<FlutterMap>(find.byType(FlutterMap));
    final layer0 = t.widget<CircleLayer>(find.byType(CircleLayer).first);
    for (var f = 0; f < 60; f++) {
      sight(f * 5 % 300);
      await t.pump(const Duration(milliseconds: 16));
    }
    await t.pump(const Duration(milliseconds: 200));
    expect(identical(t.widget<FlutterMap>(find.byType(FlutterMap)), map0), isTrue, reason: 'the map itself is not built again');
    expect(identical(t.widget<CircleLayer>(find.byType(CircleLayer).first), layer0), isFalse, reason: 'the sightings built its layers again');
    final pins1 = _pins(t);
    expect(pins1, hasLength(300));
    for (var i = 0; i < pins0.length; i++) {
      expect(identical(pins1[i], pins0[i]), isTrue, reason: 'pin $i unchanged: the same one, not built again');
    }
    // one heard by another node now: it moves at once (between the two), a new pin where it is
    sight(1, node: 'A1B2C3');
    await t.pump(const Duration(milliseconds: 200));
    final moved = _pins(t);
    expect(moved, hasLength(300));
    expect(moved.where((p) => !pins0.any((q) => identical(p, q))), hasLength(1), reason: 'only the moved one is new');
    expect(moved.any((p) => p.point == const LatLng(_lat0 + 0.002, _lon0 - 0.002)), isTrue, reason: 'at the node that hears it now');

    // a zoom, frame by frame: the names are the same pills, moved; the drones' tracks the same
    // layer; nothing goes
    final c = ctl.camera.center;
    var pills = _pills(t);
    // the tracks' layers (live_drones.dart TrackLayers)
    List<PolylineLayer> trackLayers() => t.widgetList<PolylineLayer>(find.descendant(of: find.byType(TrackLayers), matching: find.byType(PolylineLayer))).toList();
    var tracks = trackLayers();
    expect(tracks, isNotEmpty);
    var kept = 0;
    for (var f = 1; f <= 40; f++) {
      ctl.move(c, 16 + 3 * f / 40);
      await t.pump(const Duration(milliseconds: 16));
      final now = _pills(t);
      expect(now, isNotEmpty, reason: 'names on the map at frame $f');
      for (final e in now.entries) {
        final was = pills[e.key];
        if (was == null) continue;
        expect(identical(e.value, was), isTrue, reason: 'frame $f: "${e.key.$1}" the same pill, moved, not built again');
        kept++;
      }
      pills = now;
      final tr = trackLayers();
      expect(tr, hasLength(tracks.length));
      for (var i = 0; i < tr.length; i++) {
        expect(identical(tr[i], tracks[i]), isTrue, reason: 'frame $f: the drones\' tracks the same layers');
      }
      tracks = tr;
      expect(_pins(t), hasLength(300), reason: 'frame $f: every detection still pinned');
    }
    expect(kept, greaterThan(30), reason: 'names stayed on the map through the zoom, frame after frame');
    // (their lines, not their dark edges under them)
    final drawn = [
      for (final l in tracks)
        for (final p in l.polylines)
          if (p.color != C.bg) p.points.length,
    ];
    expect(drawn.reduce((a, b) => a + b), greaterThanOrEqualTo(400), reason: 'both drones\' whole tracks drawn');

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
  });
}
