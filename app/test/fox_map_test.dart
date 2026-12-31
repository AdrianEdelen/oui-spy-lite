// The hunt on a map (fox_map.dart), drawn without golden images: the walk's layer with its marks
// at a street's zoom and zoomed in close (a dot a second), FIND IT's map (its strip snug with the
// top of the map; FOLLOW the lock on you, which a drag never lets go of; FIT; Clear walk), the
// foxhunt map (fox_hunt_map.dart), which shows the hunt's walk and asks the board for it while it
// shows, and the main MAP tab with nothing of the hunt on it. Made-up places throughout.
// FOXMAP_PNG_DIR=<dir> writes FIND IT's map as PNGs (fox_map*.png).
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart' show LatLng;
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fox_hunt.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/fox_map.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'recon_ctl_test.dart' show FakeBackend;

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

const lat0 = 10.0, lon0 = 20.0;
final kx = 111320 * math.cos(lat0 * math.pi / 180), ky = 110540.0;

/// A loop round a transmitter at (lat0, lon0), its corners 40 m east and west and 30 m north and
/// south, a second at a time: the board's FOXPT lines of hunt [h] (newest last, ago from [ago0]).
List<String> loopLines(int h, {int ago0 = 0}) {
  const legs = [(-40.0, -30.0), (40.0, -30.0), (40.0, 30.0), (-40.0, 30.0), (-40.0, -30.0)];
  final pts = <(double, double)>[];
  for (var k = 1; k < legs.length; k++) {
    final (ax, ay) = legs[k - 1];
    final (bx, by) = legs[k];
    final steps = (math.sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay)) / 1.3).ceil();
    for (var s = 0; s < steps; s++) {
      pts.add((ax + (bx - ax) * s / steps, ay + (by - ay) * s / steps));
    }
  }
  return [
    for (final (i, (x, y)) in pts.indexed)
      'FOXPT ${jsonEncode({'h': h, 'i': i + 1, 'ago': ago0 + (pts.length - i) * 1000, 'src': 'ble', 'rssi': -55 - 27 * math.log(math.max(1.0, math.sqrt(x * x + y * y))) / math.ln10, 'max': -50, 'n': 4, 'lat': lat0 + y / ky, 'lon': lon0 + x / kx, 'acc': 3, 'gsrc': 'phone'})}',
  ];
}

const _fox = 'FOX {"target":"aa:bb:cc:dd:ee:ff","rssi":-61,"ago":800,"tracking":true,"buzzer":false,"led":true}';

/// The board's sweeps: two lines and where they cross.
final _geo = 'FOXGEO ${jsonEncode({
  'pos': true,
  'lat': lat0 - 0.0004,
  'lon': lon0 + 0.0004,
  'north': true,
  'how': 'walk',
  'north_age': 10,
  'true_bearing': 315,
  'est': {'lat': lat0 + 0.00002, 'lon': lon0 - 0.00003, 'err': 18, 'n': 2, 'dist': 60, 'brg': 315},
  'lines': [
    {'lat': lat0 - 0.0004, 'lon': lon0 + 0.0004, 'brg': 315, 'width': 70, 'q': 'GOOD', 'ago': 30},
    {'lat': lat0 - 0.0004, 'lon': lon0 - 0.0004, 'brg': 45, 'width': 70, 'q': 'GOOD', 'ago': 0},
  ],
})}';

Future<void> _settle(WidgetTester t, [int n = 6]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

/// The app as the tests draw it (its tiles' settings, its toasts), on a phone's screen.
Model _app(WidgetTester t) {
  final m = Model();
  final st = Settings();
  App.I = App.forTest(m, st, Dashboard(m, st));
  final tmp = Directory.systemTemp.createTempSync('foxmap');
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

/// A board hunting the transmitter, its walk round it taken.
Future<(Board, FakeBackend)> _hunting(WidgetTester t, {Board? into}) async {
  final b = into ?? Board(clock: () => DateTime.now().millisecondsSinceEpoch / 1000);
  final fake = FakeBackend();
  b.attach(fake);
  await t.runAsync(() async {
    fake.feed(_fox);
    await b.foxTrackAsk();
    final lines = loopLines(4);
    for (final l in lines) {
      fake.feed(l);
    }
    fake.feed('OK fox track 4 ${lines.length} ${lines.length} 0 0');
    fake.feed(_geo);
    await Future<void>.delayed(const Duration(milliseconds: 20));
  });
  return (b, fake);
}

final _shot = GlobalKey();
final _pngDir = Platform.environment['FOXMAP_PNG_DIR'];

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
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    for (final a in ['raccoon', 'hawk']) {
      await precacheImage(AssetImage('assets/art/marker-$a.png'), ctx);
      await precacheImage(AssetImage('assets/art/marker-$a-halo.png'), ctx);
    }
  });
  await _settle(t, 2);
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2.625);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

Finder _painted() => find.byWidgetPredicate((w) => w is CustomPaint && w.painter.runtimeType.toString() == '_FoxPainter');

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('the signal colours as one ramp: red far off, green on top of it', () {
    expect(foxRssiColor(-100), C.red);
    expect(foxRssiColor(-92), C.red);
    expect(foxRssiColor(-80), C.amber);
    expect(foxRssiColor(-67.5), C.lime);
    expect(foxRssiColor(-50), C.green);
    final mid = foxRssiColor(-86);
    expect(mid, isNot(anyOf(C.red, C.amber)), reason: 'between them, not a step');
  });

  testWidgets('the walk\'s layer: its line, its dots zoomed in, the marks, the rings', (t) async {
    final b = Board(clock: () => DateTime.now().millisecondsSinceEpoch / 1000);
    final (_, fake) = await _hunting(t, into: b);
    final h = FoxHunt(board: b, where: (_) => null)..fitInline = true;
    await t.runAsync(h.refit);
    final s = h.scene;
    expect(s.pts.length, greaterThan(150));
    expect(s.est.fix, isNotNull);
    expect(s.est.fix!.rough, isFalse);
    expect(s.lines, hasLength(2));
    expect(s.crossing, isNotNull);
    final ctl = MapController();
    await t.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: FlutterMap(
            mapController: ctl,
            options: const MapOptions(initialCenter: LatLng(lat0, lon0), initialZoom: 16),
            children: foxLayers(s),
          ),
        ),
      ),
    );
    await t.pump();
    expect(_painted(), findsOneWidget);
    // the walk's fit and the sweeps' crossing agree here: one best guess, the raccoon (each would
    // have its own where they did not)
    expect(s.together, isNotNull);
    expect(find.byType(ArtPin), findsOneWidget, reason: 'where it most likely is (the hunted device\'s picture), the walk and the spins together');
    expect(t.widgetList<ArtPin>(find.byType(ArtPin)).where((p) => p.art == ArtPin.raccoon), isNotEmpty, reason: 'the raccoon, not the fox');
    expect(find.byIcon(PhF.cellSignalFull), findsOneWidget, reason: 'where it was loudest');
    expect(find.byType(PolylineLayer), findsOneWidget, reason: 'the sweeps\' lines');
    // zoomed in close (a dot a second) and right out (the walk thinned to a few points): no error
    for (final z in [19.5, 21.0, 9.0, 16.0]) {
      ctl.move(const LatLng(lat0, lon0), z);
      await t.pump();
      expect(t.takeException(), isNull, reason: 'zoom $z');
    }
    expect(foxExtent(s), hasLength(2));
    b.detach();
    expect(fake.sent, contains('fox track'));
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets('FIND IT\'s map: its strip snug with the top, FOLLOW the lock no drag lets go of, FIT, Clear walk', (t) async {
    _app(t);
    final (b, fake) = await _hunting(t);
    final h = FoxHunt(board: b, where: (_) => null)..fitInline = true;
    await t.runAsync(h.refit);
    if (_pngDir != null) await t.runAsync(_fonts);
    await t.pumpWidget(
      RepaintBoundary(
        key: _shot,
        child: MaterialApp(
          debugShowCheckedModeBanner: false,
          theme: buildTheme(),
          home: Scaffold(backgroundColor: C.bg, body: ListView(children: [FoxMap(hunt: h, who: 'the Recon')])),
        ),
      ),
    );
    await _settle(t);
    await _snap(t, 'fox_map');
    // snug with the top of the map, its cells in one row
    final map = t.getRect(find.byType(FlutterMap));
    final row = t.getRect(find.byKey(const ValueKey('foxRow')));
    expect(row.top, closeTo(map.top, 0.5), reason: 'the strip ${row.top - map.top} under the top of the map');
    final cells = [for (final l in ['FOLLOW', 'FIT', 'ESTIMATE', 'STRONGEST']) t.getRect(find.text(l))];
    expect({for (final c in cells) c.center.dy.round()}, hasLength(1), reason: 'one row');
    expect(find.textContaining('±'), findsOneWidget, reason: 'how far round it the target is');
    expect(find.textContaining('Most likely within'), findsOneWidget);
    expect(h.watchers, 1, reason: 'on view: the board asked for its walk');
    expect(fake.sent.where((l) => l.startsWith('fox track since')), isNotEmpty);
    // you on the map: the lock on you holds (it zooms and turns about you; nothing drags it off)
    await t.runAsync(() async {
      Wardrive.I.gotFixAt(const WdFix(lat0 - 0.0002, lon0 + 0.0001, 4), DateTime.now().millisecondsSinceEpoch / 1000);
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await _settle(t);
    FlutterMap fm() => t.widget<FlutterMap>(find.byType(FlutterMap));
    expect(fm().options.interactionOptions.flags, lockedFlags(true));
    final me = const LatLng(lat0 - 0.0002, lon0 + 0.0001);
    double off() => distM(fm().mapController!.camera.center.latitude, fm().mapController!.camera.center.longitude, me.latitude, me.longitude);
    expect(off(), lessThan(1), reason: 'centred on you');
    await t.drag(find.byType(FlutterMap), const Offset(-120, 60));
    await _settle(t, 3);
    expect(off(), lessThan(1), reason: 'a drag does not move it off you');
    expect(fm().options.interactionOptions.flags, lockedFlags(true), reason: 'nor lets go of you');
    // FIT, locked: by zoom alone, you staying in the middle (zoomed right in first)
    final z0 = fm().mapController!.camera.zoom;
    fm().mapController!.move(me, 21);
    await _settle(t, 2);
    await t.tap(find.text('FIT'));
    await _settle(t, 2);
    expect(off(), lessThan(1));
    expect(fm().mapController!.camera.zoom, closeTo(z0, 0.01), reason: 'the walk and you in view again');
    expect(fm().mapController!.camera.zoom, lessThan(19));
    // only FOLLOW lets go
    await _snap(t, 'fox_map_locked');
    await t.tap(find.text('FOLLOW'));
    await _settle(t, 2);
    expect(fm().options.interactionOptions.flags, InteractiveFlag.all);
    if (_pngDir != null) {
      fm().mapController!.move(LatLng(lat0 - 30 / ky, lon0), 20.5);
      await _settle(t, 2);
      await _snap(t, 'fox_map_close');
    }
    await t.tap(find.text('FIT'));
    await _settle(t, 2);
    expect(t.takeException(), isNull);
    await t.tap(find.text('FOLLOW')); // (back on, for the next FIND IT)
    await _settle(t, 2);
    // Clear walk: the board told, the app's own seconds gone
    await t.scrollUntilVisible(find.text('Clear walk'), 100);
    await t.tap(find.text('Clear walk'));
    await _settle(t, 2);
    expect(fake.sent, contains('fox track clear'));
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    expect(h.watchers, 0, reason: 'gone from view: no more asks');
    b.detach();
  });

  testWidgets('the foxhunt map: the hunt\'s walk on it, the board asked for it every 2 s while it shows, no more once gone', (t) async {
    _app(t);
    FoxHunt.I.fitInline = true;
    final (b, fake) = await _hunting(t, into: Board.I);
    // the board answers each ask (nothing new since)
    final n = loopLines(4).length;
    fake.onSend = (l) {
      if (l.startsWith('fox track since')) fake.feed('OK fox track 4 0 $n 0 0');
    };
    await t.runAsync(FoxHunt.I.refit);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const FoxHuntMapPage()));
    await _settle(t, 8);
    expect(_painted(), findsOneWidget, reason: 'the hunt\'s walk on its own map');
    expect(find.byType(ArtPin).evaluate().length, greaterThanOrEqualTo(1));
    expect(FoxHunt.I.watchers, greaterThanOrEqualTo(1));
    // asked again every 2 s while it shows
    final asked = fake.sent.where((l) => l.startsWith('fox track')).length;
    for (var i = 0; i < 8; i++) {
      await t.pump(const Duration(milliseconds: 500));
    }
    expect(fake.sent.where((l) => l.startsWith('fox track')).length, inInclusiveRange(asked + 1, asked + 3), reason: 'every 2 s while it shows');
    fake.onSend = null;
    await t.pumpWidget(const SizedBox());
    expect(FoxHunt.I.watchers, 0, reason: 'gone: no more asks');
    b.detach();
    b.reset();
    await t.pump(const Duration(seconds: 2)); // (the work a reset sets off)
  });

  testWidgets('the main MAP tab: no hunt on it (no FOX, no walk), the board never asked for the walk', (t) async {
    final m = _app(t);
    FoxHunt.I.fitInline = true;
    final (b, fake) = await _hunting(t, into: Board.I);
    m.ingestFleet({
      'nodes': [
        {'id': 'A1B2C3', 'alias': 'Node', 'lat': lat0 + 0.0005, 'lon': lon0 - 0.0005, 'online': true, 'age': 1, 'color': 190},
      ],
    }, src: 'ble');
    await t.runAsync(FoxHunt.I.refit);
    fake.sent.clear();
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t, 8);
    // the toggles as ever, TRACK right after WD: no FOX between them
    Rect cell(String l) => t.getRect(find.ancestor(of: find.text(l), matching: find.byType(InkWell)).first);
    final wd = cell('WD OFF'), track = cell('TRACK SESSION');
    expect((track.top, track.height), (wd.top, wd.height));
    expect(track.left, closeTo(wd.right + 1, 0.5), reason: 'right after WD');
    expect(find.text('FOX'), findsNothing, reason: 'the hunt has a map of its own');
    expect(find.text('BUZZ'), findsNothing);
    expect(find.text('HEAT'), findsNothing);
    expect(_painted(), findsNothing);
    expect(FoxHunt.I.watchers, 0);
    for (var i = 0; i < 8; i++) {
      await t.pump(const Duration(milliseconds: 500));
    }
    expect(fake.sent.where((l) => l.startsWith('fox track')), isEmpty, reason: 'nothing of the hunt asked for here');
    await t.pumpWidget(const SizedBox());
    b.detach();
    b.reset();
    await t.pump(const Duration(seconds: 2));
  });
}
