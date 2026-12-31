// The wardrive map locked on you while you drive, its glide in step with the screen (the user:
// "the lock on me as we drive is ending up choppy"). Every frame the work of something else
// takes holds up is a frame the camera does not move, so on a busy wardrive:
// - the page's own rebuilds (its lists and counts, a few times a second) leave the map alone;
// - devices heard build again only the layers that draw them, never the map with its tiles;
// - the networks list builds again only the rows whose device changed;
// - your dot rides the wardrive's track, the one the finds are placed on (the user: "It's so weird
//   how it plots things not where it shows us on the map"); the phone's own GPS stands in only
//   while that track is quiet.
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show HeadingCone, MeBadge, MeCaret, MeDot;
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';
import 'package:ouispy_mesh/views/wd_map_layer.dart';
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

const _lat0 = 36.9741, _lon0 = -122.0308;

Map<String, dynamic> _dev(int n, double la, double lo, {int rssi = -70}) => {
  't': 'wifi',
  'mac': '02:10:00:00:${(n >> 8 & 255).toRadixString(16).padLeft(2, '0')}:${(n & 255).toRadixString(16).padLeft(2, '0')}'.toUpperCase(),
  'rssi': rssi,
  'ssid': 'NET$n',
  'ch': 6,
  'sec': 'WPA2',
  'lat': la,
  'lon': lo,
};

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

FlutterMap _map(WidgetTester t) => t.widget<FlutterMap>(find.byType(FlutterMap).first);

/// Where your dot is drawn.
LatLng _dot(WidgetTester t) {
  for (final l in t.widgetList<MarkerLayer>(find.byType(MarkerLayer))) {
    for (final m in l.markers) {
      final c = m.child;
      if (c is GestureDetector && c.child is MeDot) return m.point;
    }
  }
  throw StateError('no dot');
}

double _m(LatLng a, LatLng b) => const Distance().as(LengthUnit.Meter, a, b);

// the list is under the map, built but off the screen
List<Widget> _rows(WidgetTester t) => t.widgetList(find.byWidgetPredicate((w) => w.runtimeType.toString() == '_Row', skipOffstage: false)).toList();

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();
  SharedPreferences.setMockInitialValues({});

  late Directory tmp;
  late double now;
  late void Function(FlutterErrorDetails)? onError;

  Future<void> down(WidgetTester t) async {
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    // MacDb.run is one future chain, and a read started during a pumped frame only finishes on a
    // later pump: let real time and frames run first, or the teardown's settle() below, waiting on
    // that chain inside runAsync with no pump to come, hangs until the 10-minute timeout
    await _settle(t);
    FlutterError.onError = onError;
    t.view.reset();
    Wardrive.I.phoneLive.value = null;
    Wardrive.I.boardFix = null;
    await t.runAsync(() async {
      Wardrive.I.stopSession();
      await Wardrive.I.settle();
      await MacDb.reset();
    });
    MacDb.factory = null;
    MacDb.pathOverride = null;
  }

  Future<void> up(WidgetTester t) async {
    final m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    tmp = Directory.systemTemp.createTempSync('wdfollow');
    PathProviderPlatform.instance = _Paths(tmp);
    now = DateTime.now().millisecondsSinceEpoch / 1000;
    await t.runAsync(() async {
      if (Wardrive.I.current != null) Wardrive.I.stopSession(); // a test before that failed
      await MacDb.reset();
      MacDb.factory = databaseFactoryFfi;
      MacDb.pathOverride = '${tmp.path}/ouispy.db';
      await Wardrive.I.load();
      await Wardrive.I.startSession(at: now - 120);
      for (var i = 0; i < 40; i++) {
        Wardrive.I.gotFixAt(WdFix(_lat0, _lon0 + i * 0.0001, 4), now - 120 + i * 2);
        Wardrive.I.ingest(_dev(i, _lat0 + 0.0002, _lon0 + i * 0.0001), ts: now - 120 + i * 2);
      }
      await Wardrive.I.settle();
    });
    onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;
    WdMapPrefs.I.set((p) {
      p.lock = true;
      p.allWd = false;
    });
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: WardriveView())));
    await _settle(t);
  }

  testWidgets('driving with the map locked on you: the page\'s rebuilds and the devices heard never build the map again, only the layers that draw them; the list\'s unchanged rows are kept; your dot rides the phone\'s own GPS while it is fresh, a board\'s only when the phone has none', (t) async {
    await up(t);
    final map0 = _map(t);
    final dots0 = t.widget<WdLayer>(find.byType(WdLayer)).dots.count;
    expect(_m(_map(t).mapController!.camera.center, _dot(t)), lessThan(2), reason: 'locked on you');
    var rows0 = _rows(t);
    expect(rows0, isNotEmpty, reason: 'the networks list is built under the map');

    // three seconds at 15 m/s: a fix a second, a device heard five times a second
    var lo = _lon0 + 0.004, n = 1000;
    for (var f = 0; f < 3 * 60; f++) {
      if (f % 60 == 0) {
        now += 1;
        lo += 0.00017;
        Wardrive.I.gotFixAt(WdFix(_lat0, lo, 4, 15, 90), now);
      }
      if (f % 12 == 0) Wardrive.I.ingest(_dev(n++, _lat0 + 0.0003, lo), ts: now);
      await t.pump(const Duration(milliseconds: 16));
      expect(identical(_map(t), map0), isTrue, reason: 'frame $f: the map itself is not built again');
    }
    await t.pump(const Duration(milliseconds: 700));
    expect(identical(_map(t), map0), isTrue);
    expect(t.widget<WdLayer>(find.byType(WdLayer)).dots.count, dots0 + 15, reason: 'the devices heard are on it, each a dot');
    // you: your icon, its cone outlined along the GPS's course (no heading from a Recon); no caret
    final you = find.descendant(of: find.byType(FlutterMap), matching: find.byType(MeDot));
    expect(find.descendant(of: you, matching: find.byType(MeBadge)), findsOneWidget, reason: 'your icon');
    final cone = find.descendant(of: you, matching: find.byWidgetPredicate((w) => w is CustomPaint && w.painter is HeadingCone));
    expect(cone, findsOneWidget, reason: 'east at 15 m/s: its cone');
    final hc = t.widget<CustomPaint>(cone).painter as HeadingCone;
    expect((hc.deg, hc.solid), (90.0, false), reason: 'outlined along the GPS\'s course');
    expect(find.byWidgetPredicate((w) => w is CustomPaint && w.painter is MeCaret), findsNothing, reason: 'the caret is the foxhunt map\'s alone');

    // the list asked again (it follows the database itself): its rows are the same rows,
    // but for a device heard louder
    await _settle(t, 45); // the list has the devices just heard
    rows0 = _rows(t);
    Wardrive.I.ingest(_dev(3, _lat0 + 0.0002, _lon0 + 3 * 0.0001, rssi: -40), ts: now);
    await _settle(t, 45); // past the list's two seconds between asks
    final rows1 = _rows(t);
    expect(rows1, hasLength(rows0.length));
    final kept = [for (final r in rows1) if (rows0.any((o) => identical(o, r))) r];
    expect(kept.length, greaterThanOrEqualTo(rows0.length - 1), reason: 'every row but the changed one kept');
    expect(kept.length, lessThan(rows1.length), reason: 'the louder device\'s row is built again');
    expect(identical(_map(t), map0), isTrue);

    // your dot rides the track the finds are placed on; the phone's own GPS only while the track is
    // quiet (not locked on you here: the camera stays put, no tiles to ask for at each jump)
    WdMapPrefs.I.set((p) => p.lock = false);
    await _settle(t, 2);
    final w = Wardrive.I;
    // kilometres apart, so the dot goes straight to each (a glide's run-ahead would read the
    // test's fixes, a second of wall clock apart, as a car at hundreds of km/h)
    const a = LatLng(_lat0, _lon0 + 0.03), b = LatLng(_lat0 + 0.03, _lon0 + 0.03);
    w.boardFix = WdFix(a.latitude, a.longitude, 3);
    w.boardTs = DateTime.now().millisecondsSinceEpoch / 1000;
    w.gotFixAt(w.boardFix!, w.boardTs);
    await _settle(t, 12);
    expect(_m(_dot(t), a), lessThan(2), reason: 'the track: the board\'s');
    // the phone's own fix while the track is fresh: the dot stays on the track, where the finds go
    w.phoneLiveTs = DateTime.now().millisecondsSinceEpoch / 1000;
    w.phoneLive.value = WdFix(b.latitude, b.longitude, 4);
    await _settle(t, 12);
    expect(_m(_dot(t), a), lessThan(2), reason: 'the track fresh: the phone\'s fix does not pull you off it');
    // the track quiet: the phone's stands in
    w.fixTs -= 10;
    const c = LatLng(_lat0 - 0.03, _lon0 + 0.03);
    w.phoneLiveTs = DateTime.now().millisecondsSinceEpoch / 1000;
    w.phoneLive.value = WdFix(c.latitude, c.longitude, 4);
    await _settle(t, 12);
    expect(_m(_dot(t), c), lessThan(2), reason: 'the track quiet: the phone\'s');
    await down(t);
  });
}
