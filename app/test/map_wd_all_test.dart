// The MAP tab with WD ALL on: every wardrive's devices on the main map, tens of thousands of them.
// The user (on the Android app): "the map becomes unusable, the main map, when doing wd all. also
// we get not count for wd session wd all there. has to be fixed."
//
// With 30,000 devices in the database and the map locked on the Recon: the set read, a wardrive
// going on (a device heard every 100 ms), the map panned, and the wardrive going on behind another
// tab. The FlutterMap itself (its tiles, every layer) was built again for each page read and each
// change of the wardrive, even behind another tab, and every device's detection worked out again
// each time: on the phone the map stopped being usable. Now none of that builds the map; only the
// layers that draw the dots, with each device's part kept (wdDrawn), and nothing while hidden.
// Each frame's time is printed (build, layout and paint).
// SQLite through sqflite_common_ffi (MacDb's test hooks): Wardrive.I reads its own database.
import 'dart:math' as math;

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
import 'package:ouispy_mesh/views/wd_map_layer.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

const _id = '49709C';
const _lat0 = 35.5950, _lon0 = -82.5510;
const _t0 = 1762250000.0;
const _n = 30000;

String _macOf(int n) {
  final b = [0x02, 0x00, (n >> 24) & 0xFF, (n >> 16) & 0xFF, (n >> 8) & 0xFF, n & 0xFF];
  return b.map((x) => x.toRadixString(16).padLeft(2, '0').toUpperCase()).join(':');
}

Map<String, dynamic> _line(int n, double lat, double lon) => {
  't': n.isEven ? 'wifi' : 'ble',
  'mac': _macOf(n),
  'rssi': -70,
  if (n.isEven) 'ssid': 'net$n',
  if (n.isEven) 'ch': 6,
  if (n.isEven) 'sec': 'WPA2',
  'lat': lat,
  'lon': lon,
};

// (behind another tab the map is offstage: found all the same)
FlutterMap _map(WidgetTester t) => t.widget<FlutterMap>(find.byType(FlutterMap, skipOffstage: false).first);

class _Frames {
  final ms = <double>[];
  int mapBuilds = 0;
  void add(Duration d) => ms.add(d.inMicroseconds / 1000);
  double get max => ms.isEmpty ? 0 : ms.reduce(math.max);
  double get avg => ms.isEmpty ? 0 : ms.reduce((a, b) => a + b) / ms.length;
  double get p95 {
    if (ms.isEmpty) return 0;
    final s = [...ms]..sort();
    return s[(s.length * 0.95).floor().clamp(0, s.length - 1)];
  }

  @override
  String toString() =>
      '${ms.length} frames, avg ${avg.toStringAsFixed(1)} ms, p95 ${p95.toStringAsFixed(1)} ms, max ${max.toStringAsFixed(1)} ms, map built again $mapBuilds times';
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();
  MacDb.factory = databaseFactoryFfi;
  MacDb.pathOverride = inMemoryDatabasePath;
  SharedPreferences.setMockInitialValues({'map.prefs.v1': '{"wd":2}'});

  testWidgets('WD ALL on the MAP tab: every device, a count on its chip, and the map stays smooth', (t) async {
    final w = Wardrive.I;
    // most devices only in the database, as on a phone with months of wardrives
    Wardrive.keepHot = 3000;
    Wardrive.keepRunHot = 2000;
    await t.runAsync(() async {
      await w.load();
      await w.startSession(at: _t0);
      final r = math.Random(7);
      for (var i = 0; i < _n; i++) {
        w.ingest(_line(i, _lat0 + (r.nextDouble() - 0.5) * 0.03, _lon0 + (r.nextDouble() - 0.5) * 0.03), ts: _t0 + i * 0.01);
        if (i % 3000 == 2999) await w.settle();
      }
      w.stopSession(at: _t0 + _n * 0.01 + 1);
      await w.settle();
    });

    final m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    Board.I.nodeId = _id;
    m.nodes[_id] = FleetNode({'id': _id, 'alias': 'Mine', 'lat': _lat0, 'lon': _lon0, 'online': true, 'age': 0});
    m.changed();
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;
    final sw = Stopwatch();

    Future<void> frame(_Frames f, {Duration step = const Duration(milliseconds: 16)}) async {
      final before = _map(t);
      sw
        ..reset()
        ..start();
      await t.pump(step);
      sw.stop();
      f.add(sw.elapsed);
      if (!identical(_map(t), before)) f.mapBuilds++;
    }

    // the MAP tab among the app's tabs (an IndexedStack keeps them all built): on view, or with
    // another tab in front of it
    final tab = ValueNotifier<int>(0);
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: Scaffold(
          backgroundColor: C.bg,
          body: ValueListenableBuilder<int>(
            valueListenable: tab,
            builder: (_, i, _) => IndexedStack(index: i, children: const [MapView(), Center(child: Text('another tab'))]),
          ),
        ),
      ),
    );

    // the set read from the database, a few thousand rows a time (the map fills in as they come)
    final load = _Frames();
    for (var i = 0; i < 60; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 40)));
      await frame(load);
    }
    WdDots dotsNow() => t.widget<WdLayer>(find.byType(WdLayer, skipOffstage: false).first).dots;
    expect(dotsNow().count, _n, reason: 'every placed device of every wardrive a dot, none left off');
    expect(find.text('30.0K'), findsOneWidget, reason: "the WD chip's count, as the wardrive map's ALL button says it");
    expect(load.mapBuilds, lessThanOrEqualTo(1), reason: 'built again once for its saved toggles, never for a page read (it was 9 times)');

    // a wardrive going on: a device heard every 100 ms (the store tells its listeners at most every
    // 300 ms, the map's set takes them in every 600 ms)
    final r = math.Random(9);
    var next = _n;
    Future<void> drive(_Frames f, int devices) async {
      for (var k = 0; k < devices; k++) {
        final i = next++;
        w.ingest(_line(i, _lat0 + (r.nextDouble() - 0.5) * 0.01, _lon0 + (r.nextDouble() - 0.5) * 0.01), ts: _t0 + 5000 + i * 0.1);
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
        for (var j = 0; j < 6; j++) {
          await frame(f);
        }
      }
    }

    // a second for the last ones heard to come in (the store's 300 ms, the set's 600 ms)
    Future<void> settle() async {
      for (var i = 0; i < 70; i++) {
        await t.pump(const Duration(milliseconds: 16));
      }
    }

    final driving = _Frames();
    await t.runAsync(() => w.startSession(at: _t0 + 5000));
    await drive(driving, 50);
    expect(driving.mapBuilds, 0, reason: 'what a wardrive hears builds the layers that draw it, never the map');
    await settle();
    expect(dotsNow().count, _n + 50);

    // panned: the camera moves every frame
    final pan = _Frames();
    final ctl = _map(t).mapController!;
    final c0 = ctl.camera.center, z = ctl.camera.zoom;
    for (var i = 0; i < 90; i++) {
      ctl.move(LatLng(c0.latitude + 0.00005 * i, c0.longitude + 0.00008 * i), z);
      await frame(pan);
    }

    expect(pan.mapBuilds, 0);

    // another tab in front: the wardrive goes on, the hidden map holds still; shown again, it is
    // up to date at once
    tab.value = 1;
    await t.pump();
    final before = dotsNow();
    final hidden = _Frames();
    await drive(hidden, 30);
    expect(hidden.mapBuilds, 0);
    expect(identical(dotsNow(), before), isTrue, reason: 'behind another tab nothing is worked out again');
    tab.value = 0;
    await settle();
    expect(dotsNow().count, _n + 80, reason: 'shown again: what was heard meanwhile is on it');

    // ignore: avoid_print
    print('WD ALL, $_n devices:\n  reading:   $load\n  wardrive:  $driving\n  panning:   $pan\n  hidden:    $hidden');

    w.stopSession(at: _t0 + 9000);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
  });

  // The user: "dots can't be blinking and fighting for layer bla bla bla as we drive". The colours
  // went one over another in the order each was first met among the devices, which a device heard
  // again changed: whole colours of overlapping dots swapped which one lay on top, back and forth.
  test('the dots stack in one order of colours, whatever order the devices come in', () {
    final m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    WdDevice dev(int n, String kind, String sec) => WdDevice(_macOf(n), kind)
      ..lat = _lat0 + n * 1e-5
      ..lon = _lon0
      ..sec = sec;
    final ds = [dev(1, 'wifi', 'WPA2'), dev(2, 'ble', ''), dev(3, 'wifi', 'OPEN'), dev(4, 'wifi', 'WPA3'), dev(5, 'wifi', 'WPA2')];
    final a = wdDrawn(ds, (_) => true).dots;
    final b = wdDrawn(ds.reversed, (_) => true).dots;
    final c = wdDrawn([ds[3], ds[0], ds[4], ds[2], ds[1]], (_) => true).dots;
    expect(a.colors.length, 4);
    expect(b.colors, a.colors);
    expect(c.colors, a.colors);
    expect(WdDots(ds.reversed).colors, a.colors);
  });
}
