// Point to point ranging on the MAP tab (ruler.dart). The user: "we also need a way to range
// things in the map. bottom of screen point to point ranging". The ruler button, a tap for A, a
// tap for B: the distance and B's bearing from A in the bar at the foot of the map; another tap
// moves B, From me puts A on you, the X puts the ruler away.
import 'dart:io';

import 'package:flutter/material.dart';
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
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:ouispy_mesh/views/ruler.dart';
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

const _lat0 = 35.5950, _lon0 = -82.5510;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('the numbers', () {
    test('A, then B, then B again; clear', () {
      final r = Ruler();
      expect(r.range, isNull);
      r.tap(const LatLng(0, 0));
      expect((r.a, r.b), (const LatLng(0, 0), null));
      expect(r.range, isNull);
      r.tap(const LatLng(0, 0.01));
      expect(r.b, const LatLng(0, 0.01));
      r.tap(const LatLng(0.01, 0));
      expect(r.a, const LatLng(0, 0), reason: 'A stays');
      expect(r.b, const LatLng(0.01, 0), reason: 'B moves');
      r.clear();
      expect((r.a, r.b), (null, null));
    });

    test('distance and bearing', () {
      final r = Ruler()
        ..a = const LatLng(0, 0)
        ..b = const LatLng(0, 0.01); // about 1.11 km due east on the equator
      expect(r.range!.m, closeTo(1113.2, 1));
      expect(r.range!.deg, closeTo(90, 0.01));
      r.b = const LatLng(-0.01, -0.01);
      expect(r.range!.deg, closeTo(225, 0.1));
      expect(bearingDeg(const LatLng(0, 0), const LatLng(0.01, 0)), closeTo(0, 1e-9));
      expect(bearingDeg(const LatLng(0, 0), const LatLng(0, -0.01)), closeTo(270, 1e-9));
    });

    test('the compass, metres and feet', () {
      expect([for (final d in [0.0, 11.0, 12.0, 45.0, 90.0, 180.0, 225.0, 270.0, 315.0, 348.0, 349.0, 360.0]) compass16(d)],
          ['N', 'N', 'NNE', 'NE', 'E', 'S', 'SW', 'W', 'NW', 'NNW', 'N', 'N']);
      expect(fmtRange(42.4), '42 m');
      expect(fmtRange(999.4), '999 m');
      expect(fmtRange(1234), '1.23 km');
      expect(fmtRange(123456), '123 km');
      expect(fmtImperial(100), '328 ft');
      expect(fmtImperial(2000), '1.24 mi');
      expect(fmtImperial(20000), '12.4 mi');
    });
  });

  testWidgets('on the MAP tab: the button, A and B, the bar at the foot, From me, away', (t) async {
    final tmp = Directory.systemTemp.createTempSync('ruler');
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

    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t);
    final map = t.getRect(find.byType(FlutterMap));
    final cam = t.widget<FlutterMap>(find.byType(FlutterMap)).mapController!.camera;
    LatLng at(Offset o) => cam.screenOffsetToLatLng(o - map.topLeft);
    String rangeOf(LatLng a, LatLng b) => fmtRange(const Distance().as(LengthUnit.Meter, a, b));

    // the button: the ruler out, the bar at the foot of the map
    expect(find.text('POINT TO POINT'), findsNothing);
    await t.tap(find.byIcon(Ph.ruler));
    await _settle(t, 3);
    expect(find.text('POINT TO POINT'), findsOneWidget);
    expect(find.text('Tap the map for point A'), findsOneWidget);
    final bar = t.getRect(find.byType(RulerBar));
    expect(bar.bottom, greaterThan(map.top + map.height * 0.7), reason: 'at the foot of the map');

    // A and B: the range and the bearing
    final pa = map.topLeft + const Offset(80, 260), pb = map.topLeft + const Offset(330, 180), pc = map.topLeft + const Offset(300, 420);
    await t.tapAt(pa);
    await _settle(t, 6);
    expect(find.text('Tap the map for point B'), findsOneWidget);
    await t.tapAt(pb);
    await _settle(t, 6);
    final a = at(pa), b = at(pb);
    expect(find.text(rangeOf(a, b)), findsWidgets, reason: 'in the bar, and on the line');
    final deg = bearingDeg(a, b);
    expect(find.text('${deg.round()}° ${compass16(deg)} from A'), findsOneWidget);
    expect(find.text(fmtImperial(const Distance().as(LengthUnit.Meter, a, b))), findsOneWidget);

    // another tap moves B, A stays
    await t.tapAt(pc);
    await _settle(t, 6);
    final c = at(pc);
    expect(find.text(rangeOf(a, c)), findsWidgets);
    expect(find.text(rangeOf(a, b)), findsNothing);

    // From me: A on the Recon (you), B where it was
    await t.tap(find.text('From me'));
    await _settle(t, 3);
    expect(find.text(rangeOf(const LatLng(_lat0, _lon0), c)), findsWidgets);

    // away: the bar and the line gone, and a tap is the map's again
    await t.tap(find.byIcon(Ph.x).last);
    await _settle(t, 3);
    expect(find.text('POINT TO POINT'), findsNothing);
    expect(find.byType(RulerBar), findsNothing);

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
  });
}
