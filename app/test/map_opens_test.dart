// Where a map opens. With nowhere to be yet (no node placed, no fix) the MAP tab shows the whole world;
// the first place there is takes it in to the streets round it, unless it was moved by hand meanwhile. A
// saved wardrive's map opens on what that wardrive found, also when its finds are read from the database
// only after the map is up.
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
}

const _lat = 33.1200, _lon = -112.6400;

double _m(LatLng a, LatLng b) => const Distance().as(LengthUnit.Meter, a, b);

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

MapCamera _cam(WidgetTester t) => t.widget<FlutterMap>(find.byType(FlutterMap).first).mapController!.camera;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();
  SharedPreferences.setMockInitialValues({});

  late Model m;
  late void Function(FlutterErrorDetails)? onError;

  void clearFixes() {
    Wardrive.I
      ..phoneLive.value = null
      ..phoneLiveTs = 0
      ..boardFix = null
      ..boardTs = 0
      ..fix = null
      ..fixTs = 0;
  }

  /// [page] up on a phone with nothing placed and no fix, [recon] the board on it.
  Future<void> up(WidgetTester t, Widget page, {String recon = ''}) async {
    m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    Board.I.nodeId = recon;
    clearFixes();
    onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    t.view
      ..physicalSize = const Size(412 * 2.625, 915 * 2.625)
      ..devicePixelRatio = 2.625;
    // the room a tab has on that phone: between the app's bars
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(backgroundColor: C.bg, body: Center(child: SizedBox(height: 760, child: page)))));
    await _settle(t);
  }

  Future<void> down(WidgetTester t) async {
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    await _settle(t);
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
    clearFixes();
  }

  void placed(String id, double la, double lo) {
    m.nodes[id] = FleetNode({'id': id, 'alias': id, 'lat': la, 'lon': lo, 'online': true, 'age': 0});
    m.changed();
  }

  testWidgets('the MAP tab with nowhere to be: the world, until the first place there is', (t) async {
    await up(t, const MapView());
    expect(_cam(t).zoom, lessThan(5), reason: 'nothing placed, no fix: all of it');
    placed('A1B2C3', _lat, _lon);
    await _settle(t, 20);
    expect(_cam(t).zoom, greaterThan(13), reason: 'in to its streets');
    expect(_m(_cam(t).center, const LatLng(_lat, _lon)), lessThan(400));
    await down(t);
  });

  testWidgets('your Recon\'s first fix with nothing else placed: in to your streets, locked on it as it is', (t) async {
    await up(t, const MapView(), recon: 'C5C5C5');
    expect(_cam(t).zoom, lessThan(5));
    placed('C5C5C5', _lat, _lon);
    await _settle(t, 20);
    expect(_cam(t).zoom, greaterThan(13));
    expect(_m(_cam(t).center, const LatLng(_lat, _lon)), lessThan(50));
    await down(t);
  });

  testWidgets('moved by hand before that, it stays where it was put', (t) async {
    await up(t, const MapView());
    await t.drag(find.byType(FlutterMap).first, const Offset(60, 40));
    await _settle(t, 12);
    final was = _cam(t);
    placed('A1B2C3', _lat, _lon);
    await _settle(t, 20);
    expect(_cam(t).zoom, closeTo(was.zoom, 0.01));
    expect(_m(_cam(t).center, was.center), lessThan(1000));
    await down(t);
  });

  testWidgets('a saved wardrive\'s map opens on what it found', (t) async {
    final tmp = Directory.systemTemp.createTempSync('wdopens');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    final at = DateTime.now().millisecondsSinceEpoch / 1000 - 90 * 86400;
    late String id;
    await t.runAsync(() async {
      await MacDb.reset();
      MacDb.factory = databaseFactoryFfi;
      MacDb.pathOverride = '${tmp.path}/ouispy.db';
      await Wardrive.I.load();
      id = (await Wardrive.I.startSession(at: at)).id;
      for (var i = 0; i < 60; i++) {
        Wardrive.I.gotFixAt(WdFix(_lat + i * 0.0001, _lon, 4), at + i * 2);
        Wardrive.I.ingest({
          't': 'wifi',
          'mac': '02:10:00:00:00:${i.toRadixString(16).padLeft(2, '0')}'.toUpperCase(),
          'rssi': -70,
          'ssid': 'NET$i',
          'ch': 6,
          'sec': 'WPA2',
          'lat': _lat + i * 0.0001,
          'lon': _lon,
        }, ts: at + i * 2);
      }
      Wardrive.I.stopSession(at: at + 200);
      await Wardrive.I.settle();
    });
    await up(t, WardriveDetail(id: id));
    await _settle(t, 20);
    expect(_cam(t).zoom, greaterThan(12), reason: 'its streets, not the world');
    expect(_m(_cam(t).center, const LatLng(_lat + 0.003, _lon)), lessThan(600), reason: 'in the middle of its finds');
    // its whole run is on the map, none of it off the edge
    final b = _cam(t).visibleBounds;
    expect(b.contains(const LatLng(_lat, _lon)), isTrue);
    expect(b.contains(const LatLng(_lat + 0.0059, _lon)), isTrue);
    await down(t);
    await t.runAsync(() async {
      await Wardrive.I.settle();
      await MacDb.reset();
    });
    MacDb.factory = null;
    MacDb.pathOverride = null;
  });
}
