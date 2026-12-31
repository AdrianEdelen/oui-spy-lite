// The MAP tab locked on you while you drive, as smooth as the wardrive map. The user: "the main
// map needs to be just as smooth as the wardreiving one if we are moving. rn its choppy", then
// "why not have it do it the same way the wardrive map does".
//
// Locked on the Recon on this phone (you: the map locks on it by itself), the camera glided after
// the Recon's own word of where it stood, which comes over Bluetooth late and in bursts, and the
// map, built again with every change of a busy mesh (several a second), handed the glide that
// same word each time: read as standing still, the camera stopped dead at each fix and lurched on
// with the next, while the Recon's marker hopped from fix to fix. Now the MAP tab does it the
// wardrive map's way (YouFeed): you ride the phone's own GPS while it is fresh, else the board's
// fix, else the Recon's word, each fix once; your Recon's marker and name glide with you, the
// camera locked on you moves with them each frame, and the mesh's changes build again only the
// layers they draw, never the map itself.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_glide.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _id = '49709C';
const _lat0 = 35.5950, _lon0 = -82.5510;

double _m(LatLng a, LatLng b) => const Distance().as(LengthUnit.Meter, a, b);

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

FlutterMap _map(WidgetTester t) => t.widget<FlutterMap>(find.byType(FlutterMap).first);

/// The Recon on this phone, in the model, where it says it is.
void _recon(Model m, LatLng at) {
  m.nodes[_id] = FleetNode({'id': _id, 'alias': 'Mine', 'lat': at.latitude, 'lon': at.longitude, 'online': true, 'age': 0});
  m.changed();
}

double get _nowS => DateTime.now().millisecondsSinceEpoch / 1000;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});

  late Model m;
  late void Function(FlutterErrorDetails)? onError;

  void clearFixes() {
    final w = Wardrive.I;
    w.phoneLive.value = null;
    w.phoneLiveTs = 0;
    w.boardFix = null;
    w.boardTs = 0;
    w.fix = null;
    w.fixTs = 0;
  }

  Future<void> up(WidgetTester t, {bool recon = true}) async {
    m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    clearFixes();
    if (recon) {
      Board.I.nodeId = _id;
      _recon(m, const LatLng(_lat0, _lon0));
    } else {
      // a node of the mesh's, not on this phone
      m.nodes['A1B2C3'] = FleetNode({'id': 'A1B2C3', 'alias': 'Base', 'lat': _lat0, 'lon': _lon0, 'online': true, 'age': 0});
      m.changed();
    }
    onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())));
    await _settle(t);
  }

  Future<void> down(WidgetTester t) async {
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
    MapGlide.debugNow = null;
    clearFixes();
  }

  /// Driving east at 15 m/s for 6 s, locked on your Recon, on a busy mesh (a change every frame;
  /// the model makes one of each 120 ms). With [phone], the phone's own GPS once a second with its
  /// speed and heading, the Recon's word of where it stood coming 1.5 s behind (over Bluetooth);
  /// without it, only the Recon's word, once a second. Each frame: the map itself is not built
  /// again, the camera's step east (m), and how far your Recon is drawn from the middle (px).
  Future<(List<double>, List<double>)> drive(WidgetTester t, {required bool phone}) async {
    var ms = 0;
    MapGlide.debugNow = () => ms;
    await up(t);
    final ctl = _map(t).mapController!;
    expect(find.byTooltip(RegExp('^Locked on')), findsWidgets, reason: 'locked on the Recon by default');
    expect(_m(ctl.camera.center, const LatLng(_lat0, _lon0)), lessThan(3));
    final map0 = _map(t);
    final mid = t.getCenter(find.byType(FlutterMap).first);
    const v = 15.0, frameMs = 16;
    final mPerLon = 111195 * math.cos(_lat0 * math.pi / 180);
    LatLng at(int ms) => LatLng(_lat0, _lon0 + v * ms / 1000 / mPerLon);
    var fixAt = 0;
    LatLng? prev;
    final steps = <double>[], offs = <double>[];
    for (var f = 0; f < 6000 ~/ frameMs; f++) {
      ms += frameMs;
      if (ms - fixAt >= 1000) {
        fixAt += 1000;
        if (phone) {
          final p = at(fixAt);
          Wardrive.I.phoneLiveTs = _nowS;
          Wardrive.I.phoneLive.value = WdFix(p.latitude, p.longitude, 4, v, 90);
          if (fixAt >= 1500) _recon(m, at(fixAt - 1500));
        } else {
          _recon(m, at(fixAt));
        }
      }
      m.changed();
      await t.pump(const Duration(milliseconds: frameMs));
      expect(identical(_map(t), map0), isTrue, reason: 'frame $f: the map itself is not built again');
      final c = ctl.camera.center;
      if (prev != null) steps.add((c.longitude - prev.longitude) * mPerLon);
      prev = c;
      offs.add((t.getCenter(find.byType(MeBadge).first) - mid).distance);
    }
    await down(t);
    return (steps, offs);
  }

  // once the glide has the speed (after 2.5 s)
  const settled = 2500 ~/ 16;

  testWidgets('driving locked on your Recon, the phone\'s own GPS as on the wardrive map, on a busy mesh: the map itself is not built again, the camera moves 15 m/s\'s step every frame, your Recon in the middle', (t) async {
    final (steps, offs) = await drive(t, phone: true);
    for (var i = settled; i < steps.length; i++) {
      // 15 m/s is 0.24 m a frame
      expect(steps[i], inInclusiveRange(0.16, 0.32), reason: 'frame $i: the camera stepped ${steps[i].toStringAsFixed(3)} m');
    }
    for (var i = settled; i < offs.length; i++) {
      expect(offs[i], lessThan(1.5), reason: 'frame $i: your Recon ${offs[i].toStringAsFixed(1)} px off the middle');
    }
  });

  testWidgets('driving locked on your Recon with no GPS but the Recon\'s own word: the camera still moves on every frame, never back, never a lurch', (t) async {
    final (steps, offs) = await drive(t, phone: false);
    for (var i = settled; i < steps.length; i++) {
      expect(steps[i], greaterThan(0.05), reason: 'frame $i: the camera stood still or went back (${steps[i].toStringAsFixed(3)} m)');
      expect(steps[i], lessThan(0.6), reason: 'frame $i: the camera lurched ${steps[i].toStringAsFixed(2)} m');
    }
    for (var i = settled; i < offs.length; i++) {
      expect(offs[i], lessThan(1.5), reason: 'frame $i: your Recon ${offs[i].toStringAsFixed(1)} px off the middle');
    }
  });

  testWidgets('you ride what the wardrive map\'s dot rides: the phone\'s own GPS while it is fresh, the board\'s fix when it is not; the phone\'s GPS followed only while the map shows you', (t) async {
    await up(t);
    final w = Wardrive.I;
    expect(w.gpsWatchers, 1, reason: 'your Recon on the map: the phone\'s GPS followed, as on the wardrive map');
    final ctl = _map(t).mapController!;
    final mid = t.getCenter(find.byType(FlutterMap).first);
    double off() => (t.getCenter(find.byType(MeBadge).first) - mid).distance;

    // kilometres apart, so you go straight to each (no glide to wait out)
    const b = LatLng(_lat0 + 0.03, _lon0), c = LatLng(_lat0 - 0.03, _lon0), d = LatLng(_lat0, _lon0 + 0.04);
    w.phoneLiveTs = _nowS;
    w.phoneLive.value = WdFix(b.latitude, b.longitude, 4, 0, 0);
    await _settle(t, 6);
    expect(_m(ctl.camera.center, b), lessThan(2), reason: 'the phone\'s own fix');
    expect(off(), lessThan(1.5), reason: 'your Recon there with you');

    // the Recon's word, over Bluetooth, of somewhere else: the phone's fresh fix stands
    _recon(m, c);
    await _settle(t, 6);
    expect(_m(ctl.camera.center, b), lessThan(2), reason: 'the phone\'s fresh: the Recon\'s word passes you by');

    // the phone quiet: the board's own GPS
    w.phoneLiveTs -= 10;
    w.boardFix = WdFix(d.latitude, d.longitude, 3, 0, 0);
    w.boardTs = _nowS;
    w.gotFixAt(w.boardFix!, w.boardTs);
    await _settle(t, 6);
    expect(_m(ctl.camera.center, d), lessThan(2), reason: 'the phone quiet: the board\'s fix');
    expect(off(), lessThan(1.5));

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    expect(w.gpsWatchers, 0, reason: 'the map gone: the phone\'s GPS let go');
    await down(t);

    // no Recon on this phone and the phone's dot off: nothing to follow
    await up(t, recon: false);
    expect(w.gpsWatchers, 0);
    await down(t);
  });

  testWidgets('your Recon: your icon, its cone outlined along the GPS\'s course while you move (no caret: that is the foxhunt map\'s), its tap kept (its card)', (t) async {
    await up(t);
    final w = Wardrive.I;
    // east at 15 m/s, no heading from the Recon
    w.phoneLiveTs = _nowS;
    w.phoneLive.value = const WdFix(_lat0, _lon0, 4, 15, 90);
    await _settle(t, 6);
    expect(find.descendant(of: find.byType(MeDot), matching: find.byType(MeBadge)), findsOneWidget, reason: 'you: your icon');
    final cone = find.descendant(of: find.byType(MeDot), matching: find.byWidgetPredicate((x) => x is CustomPaint && x.painter is HeadingCone));
    expect(cone, findsOneWidget);
    final p = t.widget<CustomPaint>(cone).painter as HeadingCone;
    expect((p.deg, p.solid), (90.0, false), reason: 'outlined, east');
    expect(find.byWidgetPredicate((x) => x is CustomPaint && x.painter is MeCaret), findsNothing);
    expect(find.byType(HeadingNote), findsNothing);
    await t.tap(find.byType(MeDot));
    await t.pump(const Duration(milliseconds: 600));
    expect(find.byType(HeadingNote), findsOneWidget, reason: 'tapped: your Recon\'s card, its line on the cone');
    expect(find.textContaining(_id), findsWidgets, reason: 'the card is your Recon\'s');
    await down(t);
  });
}
