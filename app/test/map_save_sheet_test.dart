// The MAP tab's save button (lib/views/map_view.dart _download): an area, which opens the page that saves
// maps where this map is, or just this view of the layer picked, greyed out with the reason where its terms
// say no. And a saved map shown on the MAP tab. A made-up place.
// MAP_PNG_DIR=<dir> writes a picture of it.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/map_area.dart';
import 'package:ouispy_mesh/data/map_maker.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/saved_maps.dart';
import 'package:ouispy_mesh/data/sd_card.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_maker_view.dart';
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

class _Cards extends CardReader {
  @override
  bool get finds => true;
  @override
  Future<List<CardInfo>> cards({bool fresh = false}) async => const [];
  @override
  Future<CardInfo?> pick() async => null;
  @override
  CardDisk open(CardInfo c) => FolderDisk(c.id);
}

class _Idle extends MapMaker {
  @override
  Future<void> load() async {}
}

final _shot = GlobalKey();
final _pngDir = Platform.environment['MAP_PNG_DIR'];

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

Future<void> _settle(WidgetTester t, [int n = 6]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('the save button: an area, or just this view, greyed where its layer says no; a saved map shown', (t) async {
    final m = Model(), st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    MapMaker.I = _Idle();
    CardReader.I = _Cards();
    final tmp = Directory.systemTemp.createTempSync('save');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    SavedMaps.I = SavedMaps();
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    await t.runAsync(_fonts);
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    addTearDown(() => FlutterError.onError = onError);
    debugDefaultTargetPlatformOverride = TargetPlatform.android;
    try {
      t.view.physicalSize = const Size(412 * 2, 915 * 2);
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      st.tileLayer = 'esri-sat';
      m.ingestFleet({
        'nodes': [
          {'id': '0A0B0C', 'alias': 'Farm', 'lat': 40.0, 'lon': -100.0, 'online': true, 'age': 1},
        ],
      }, src: 'ble');
      await t.pumpWidget(
        RepaintBoundary(
          key: _shot,
          child: MaterialApp(debugShowCheckedModeBanner: false, theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())),
        ),
      );
      await _settle(t);
      final ctl = t.widget<FlutterMap>(find.byType(FlutterMap).first).mapController!;
      ctl.move(const LatLng(40, -100), 12.5);
      await _settle(t, 2);
      Future<void> save() async {
        await t.tap(find.byIcon(Ph.downloadSimple));
        await _settle(t);
      }

      bool off(String key) => t.widget<Tile>(find.byKey(ValueKey(key))).off;

      await save();
      expect(find.textContaining('map as it is here, on this phone: zoom 12 to 15, up to 4000 tiles.'), findsOneWidget);
      expect((off('save-area'), off('save-here')), (false, false));
      expect(t.takeException(), isNull);
      if (_pngDir case final dir?) {
        await t.runAsync(() async {
          final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
          final png = await (await b.toImage(pixelRatio: 2)).toByteData(format: ui.ImageByteFormat.png);
          Directory(dir).createSync(recursive: true);
          File('$dir/phone-save-sheet.png').writeAsBytesSync(png!.buffer.asUint8List());
        });
      }
      // closed: nothing done
      await t.tapAt(const Offset(200, 60));
      await _settle(t);
      expect(find.byKey(const ValueKey('save-area')), findsNothing);
      expect(find.byType(MapMakerView), findsNothing);

      // a layer whose own terms say no: greyed, and why; an area has pictures of its own, so it stays
      st.tileLayer = 'osm';
      CardReader.I = const NoCards('Not on an iPhone.');
      await save();
      expect((off('save-area'), off('save-here')), (false, true));
      expect(find.text("OpenStreetMap doesn't allow saving areas offline: pick another layer."), findsOneWidget);
      await t.tap(find.byKey(const ValueKey('save-here')), warnIfMissed: false);
      await _settle(t, 3);
      expect(find.byKey(const ValueKey('save-area')), findsOneWidget);
      await t.tapAt(const Offset(200, 60));
      await _settle(t);

      // an area: its page, where the map is, with its own pictures whatever the layer here
      CardReader.I = _Cards();
      await save();
      await t.tap(find.byKey(const ValueKey('save-area')));
      await _settle(t);
      final v = t.widget<MapMakerView>(find.byType(MapMakerView));
      expect(v.at!.latitude, closeTo(40, 1e-6));
      expect(v.at!.longitude, closeTo(-100, 1e-6));
      expect(v.zoom, 12.5);
      expect(find.text('Put the microSD card in a card reader'), findsOneWidget);
      await t.tap(find.byType(BackButton));
      await _settle(t, 10);
      expect(find.byType(MapMakerView), findsNothing);

      // half the world in view is no place to make a map of
      ctl.move(const LatLng(20, 0), 3);
      await _settle(t, 2);
      await save();
      await t.tap(find.byKey(const ValueKey('save-area')));
      await _settle(t);
      final w = t.widget<MapMakerView>(find.byType(MapMakerView));
      expect((w.at, w.zoom), (null, null));
      await t.tap(find.byType(BackButton));
      await _settle(t, 10);

      // a saved map asked for (from its page, or the list): all of it on the map; said once when the layer
      // here does not show it
      final said = <String>[];
      final hear = m.toasts.listen(said.add);
      addTearDown(hear.cancel);
      const field = MapArea(39.9, -100.2, 40.1, -99.9);
      void whole() {
        final b = ctl.camera.visibleBounds;
        expect(b.contains(LatLng(field.south, field.west)) && b.contains(LatLng(field.north, field.east)), isTrue, reason: '$b');
        expect(ctl.camera.zoom, greaterThan(8), reason: 'and little else');
      }

      showArea.value = field;
      await _settle(t, 3);
      whole();
      expect(said, ['Its pictures are on the Satellite layer: pick that with Layer']);
      said.clear();
      st.tileLayer = 'esri-hybrid';
      ctl.move(const LatLng(20, 0), 3);
      await _settle(t, 2);
      showArea.value = field;
      await _settle(t, 3);
      whole();
      expect((said.length, showArea.value), (0, null));

      // asked for before the MAP tab was ever open
      await t.pumpWidget(const SizedBox());
      showArea.value = field;
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
      await _settle(t);
      final b = t.widget<FlutterMap>(find.byType(FlutterMap).first).mapController!.camera.visibleBounds;
      expect(b.contains(LatLng(field.south, field.west)) && b.contains(LatLng(field.north, field.east)), isTrue);
      expect(showArea.value, isNull);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 3));
    } finally {
      debugDefaultTargetPlatformOverride = null;
    }
  });
}
