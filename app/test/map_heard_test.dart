// The MAP tab and a drone heard on a drive (heard_here.dart): a drone that says where it is is
// drawn there, by the drones, and never again as a detection where the Recon hears it (the
// drone's picture riding along with the car looked as if the drone were on the road); one
// that says nowhere yet is marked heard from there, its picture nowhere. A drone the car
// detected earlier on the drive: its detection location in hot pink, the range to it.
// MAPHEARD_PNG_DIR=<dir> writes the screen as a PNG.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/heard_here.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show LabelLayer;
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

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

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

final _shot = GlobalKey();
final _pngDir = Platform.environment['MAPHEARD_PNG_DIR'];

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

const _lat0 = 35.5950, _lon0 = -82.5510;
const _flying = '60:60:1F:AA:BB:CC', _quiet = '60:60:1F:DD:EE:01';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a drone heard by the Recon in the car: drawn where it says it is, never where the car is', (t) async {
    final tmp = Directory.systemTemp.createTempSync('mapheard');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;
    final m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    m.conn('ble')
      ..device = 'recon'
      ..link = Link.up;
    Board.I.nodeId = '49709C';
    m.ingestFleet({
      'nodes': [
        {'id': '49709C', 'alias': 'Recon', 'lat': _lat0, 'lon': _lon0, 'online': true, 'age': 1, 'color': 190},
      ],
    }, src: 'ble');
    final now = m.now;
    // two drones the Recon hears from the car: one sending where it is, one with no fix yet
    for (final mac in [_flying, _quiet]) {
      m.targets[mac] = Target(mac)
        ..descr = mac == _flying ? 'DRONE Mavic 3' : 'DRONE Mini 2'
        ..type = 'RID'
        ..dom = 'ble'
        ..first = now - 60
        ..last = now - 2
        ..hits = 9
        ..seen = [Seen('49709C', -62, 1)];
    }
    m.drones[_flying] = Drone({
      'mac': _flying,
      'alias': 'Mavic 3',
      'lat': _lat0 + 0.0004, // 45 m off, in view at the zoom the map opens at round the Recon
      'lon': _lon0 + 0.0005,
      'first': now - 60,
      'last': now - 1,
      // the car detected it a minute ago, down the road
      'heard': [now - 60, _lat0 - 0.0007, _lon0 - 0.0006, _lat0 + 0.0002, _lon0 + 0.0004],
    });

    if (_pngDir != null) {
      await t.runAsync(_fonts);
      debugDisableShadows = false; // the glows, as on the phone
    }
    await t.pumpWidget(
      RepaintBoundary(key: _shot, child: MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView()))),
    );
    await _settle(t);
    final dir = _pngDir;
    if (dir != null) {
      final ctx = t.element(find.byType(Scaffold).first);
      await t.runAsync(() async {
        for (final a in ['mavic', 'hawk', 'spider']) {
          await precacheImage(AssetImage('assets/art/marker-$a.png'), ctx);
          await precacheImage(AssetImage('assets/art/marker-$a-halo.png'), ctx);
        }
      });
      await _settle(t, 3);
    }
    Future<void> snap(String name) async {
      final dir = _pngDir;
      if (dir == null) return;
      await t.runAsync(() async {
        final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
        final img = await b.toImage(pixelRatio: 2.625);
        final png = await img.toByteData(format: ui.ImageByteFormat.png);
        Directory(dir).createSync(recursive: true);
        File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
      });
    }

    await snap('map_heard');

    // the flying one: its picture once, where it is (the drones' layer), none where the car is
    final pics = [for (final p in t.widgetList<ArtPin>(find.byType(ArtPin))) p.art];
    expect(pics.where((a) => a == ArtPin.mavic).length, 1, reason: 'the drone where it says it is, not again at the Recon');
    // the flying one's detection location down the road, in hot pink, with the range to it
    final range = detRange(const LatLng(_lat0 - 0.0007, _lon0 - 0.0006), const LatLng(_lat0 + 0.0004, _lon0 + 0.0005)); // to its marker
    expect(find.text('Mavic 3 · detection location\n$range to drone'), findsOneWidget);
    // the quiet one: heard from where the car is, its picture nowhere
    expect(find.byType(HeardHere), findsNWidgets(2));
    final texts = [for (final l in t.widgetList<LabelLayer>(find.byType(LabelLayer))) for (final x in l.labels) x.text];
    // the quiet one's box, the same as every detection location's: its frame hot pink
    expect(texts.where((x) => x.contains('detection location')), isEmpty, reason: 'one box, not a map label as well');
    final quietBox = find.text('Mini 2 · detection location\ndrone position unknown');
    expect(quietBox, findsOneWidget);
    final frame = t.widget<Container>(find.ancestor(of: quietBox, matching: find.byType(Container)).first).decoration! as BoxDecoration;
    expect((frame.border! as Border).top.color, detPink);
    expect(texts.where((x) => x.contains('Mavic 3')), isEmpty, reason: 'the flying one is not named as a detection at the Recon');
    expect(find.text('Mavic 3'), findsOneWidget, reason: 'its tag, where it is (the drones layer)');
    final cam = t.widget<FlutterMap>(find.byType(FlutterMap)).mapController!.camera;
    final mapAt = t.getTopLeft(find.byType(FlutterMap));
    Offset on(LatLng p) => mapAt + cam.latLngToScreenOffset(p);
    final marks = [for (var i = 0; i < 2; i++) t.getCenter(find.byType(HeardHere).at(i))];
    int near(LatLng p) => marks.where((c) => (c - on(p)).distance < 2).length;
    // the quiet one: a badge at the top right of the Recon, which hears it (the Recon's own mark
    // whole, the badge over it takes a tap)
    final badge = on(const LatLng(_lat0, _lon0)) + const Offset(25, -25);
    expect(marks.where((c) => (c - badge).distance < 2).length, 1, reason: 'the quiet one: a badge on the Recon, which hears it');
    expect(near(const LatLng(_lat0 - 0.0007, _lon0 - 0.0006)), 1, reason: 'the flying one: where the car detected it');

    // the quiet one's mark: its card, the drone named, its position then not known
    final quiet = [for (var i = 0; i < 2; i++) i].firstWhere((i) => (t.getCenter(find.byType(HeardHere).at(i)) - badge).distance < 2);
    await t.tap(find.byType(HeardHere).at(quiet));
    await _settle(t, 3);
    expect(find.text('DETECTION LOCATION'), findsOneWidget);
    expect(find.descendant(of: find.byType(BottomSheet), matching: find.text('drone position unknown')), findsOneWidget);
    expect(find.text('DRONE Mini 2'), findsOneWidget);
    await snap('map_heard_card_nofix');
    Navigator.of(t.element(find.byType(BottomSheet))).pop();
    await _settle(t, 3);

    // the flying one's mark down the road: its card with the range, where it was, its pilot
    final flying = [for (var i = 0; i < 2; i++) i].firstWhere((i) => i != quiet);
    await t.tap(find.byType(HeardHere).at(flying));
    await _settle(t, 3);
    expect(find.descendant(of: find.byType(BottomSheet), matching: find.text('Mavic 3')), findsOneWidget);
    expect(find.descendant(of: find.byType(BottomSheet), matching: find.textContaining('$range · ')), findsOneWidget);
    await snap('map_heard_card');
    Navigator.of(t.element(find.byType(BottomSheet))).pop();
    await _settle(t, 3);
    debugDisableShadows = true;

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
  });
}
