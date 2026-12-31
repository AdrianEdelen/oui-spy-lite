// The app's map on a car's own screen through Android Auto (lib/auto/auto_map.dart), on every shape of screen a car has:
// small and large, wide and upright, coarse and fine, its lists and keys over one side or the other, all of it or a half
// beside the navigation. On each: you in the middle of what is free, nothing of the app's under the car's own, a finger
// on what is drawn there, what a page is about in view; and the screen turned or resized under it. Made-up places throughout.
import 'dart:isolate';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/auto/auto_map.dart';
import 'package:ouispy_mesh/auto/auto_wire.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/data/steady.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show NameRoom, ReconHeading;
import 'package:ouispy_mesh/views/map_view.dart' show MapCredit;
import 'package:ouispy_mesh/views/wd_flag.dart' show WdMapPrefs;
import 'package:ouispy_mesh/views/wd_map_about.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'car_town.dart';

/// A car's screen: its pixels, how fine they are, and what of it the car's own lists and keys leave free.
typedef _Screen = ({String name, int w, int h, int dpi, double l, double t, double r, double b});

_Screen _s(String name, int w, int h, int dpi, [double l = 0.38, double t = 0.12, double r = 0.93, double b = 1]) => (name: name, w: w, h: h, dpi: dpi, l: l, t: t, r: r, b: b);

final _screens = [
  _s('small', 800, 480, 160),
  _s('small, its list right', 800, 480, 160, 0.08, 0.12, 0.6, 1),
  _s('1024', 1024, 600, 160),
  _s('1280', 1280, 720, 160),
  _s('1280, fine', 1280, 720, 240),
  _s('1280x800', 1280, 800, 213),
  _s('full HD', 1920, 1080, 240),
  _s('full HD, coarse', 1920, 1080, 160),
  _s('full HD, finest', 1920, 1080, 320),
  _s('wide', 1920, 720, 160),
  _s('very wide', 2400, 900, 240, 0.3),
  _s('half beside the navigation', 960, 720, 160, 0.45),
  _s('upright', 768, 1024, 160, 0, 0.08, 0.86, 0.5),
  _s('upright, large', 1080, 1920, 240, 0, 0.06, 0.88, 0.55),
  _s('nothing over it', 1280, 720, 160, 0, 0, 1, 1),
  _s('cut corners', 1280, 720, 160, 0.42, 0.14, 0.9, 0.94),
];

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('the map on every screen of a car', (t) async {
    SharedPreferences.setMockInitialValues({});
    final bad = <String>[], up = <Object>[];
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service' || '${d.exception}'.contains('no tile')) return;
      bad.add('${d.exception}'.split('\n').first);
    };
    final from = ReceivePort();
    from.listen((a) => up.add(a as Object));
    final clock = SteadyClock.I, heading = ReconHeading.I;
    final mirror = AutoMirror(app: () => from.sendPort);
    t.binding.defaultBinaryMessenger.setMockMethodCallHandler(const MethodChannel('ouispy/automap'), (_) async => null);
    addTearDown(() {
      mirror.end();
      from.close();
      FlutterError.onError = onError;
      SteadyClock.I = clock;
      ReconHeading.I = heading;
      WdMapSet.beside = null;
      WdTrackSet.beside = null;
      NameRoom.only = null;
      CarScreen.I.wear(false);
      t.view.reset();
    });
    await t.runAsync(loadAppFonts);

    Future<void> settle([int n = 10]) async {
      for (var i = 0; i < n; i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 5)));
        await t.pump(const Duration(milliseconds: 80));
      }
    }

    Future<void> car(String what, Object? a) async {
      await t.binding.defaultBinaryMessenger.handlePlatformMessage('ouispy/automap', const StandardMethodCodec().encodeMethodCall(MethodCall(what, a)), (_) {});
      await settle(2);
    }

    Rect free(_Screen s) => Rect.fromLTRB(s.l * s.w, s.t * s.h, s.r * s.w, s.b * s.h);
    Future<void> screen(_Screen s) async {
      t.view
        ..physicalSize = Size(s.w * 1.0, s.h * 1.0)
        ..devicePixelRatio = s.dpi / 160;
      final f = free(s);
      final l = [f.left.round(), f.top.round(), f.right.round(), f.bottom.round()];
      await car('area', {'w': s.w, 'h': s.h, 'seen': l, 'sure': l});
      await settle();
    }

    final w = Wardrive.I;
    double ts() => SteadyClock.I.now();
    void at(double e, double n, {double mps = 0, double crs = 0}) {
      final (la, lo) = townAt(e, n);
      w
        ..fix = WdFix(la, lo, 3, mps, crs)
        ..fixTs = ts();
    }

    WdDevice device(String mac, double e, double n, {String kind = 'wifi'}) {
      final (la, lo) = townAt(e, n);
      return WdDevice(mac, kind)
        ..name = 'net'
        ..rssi = -60
        ..lat = la
        ..lon = lo
        ..first = ts() - 60
        ..last = ts();
    }

    mirror.begin();
    await t.pumpWidget(AutoMapApp(mirror));
    at(0, 0);
    final dev = device('02:10:00:00:00:01', 60, 45);
    Future<void> answer() async {
      for (final a in up.whereType<AutoWants>().toList()) {
        mirror.take([if (a.tracks) AutoTracks(a.id, const [], live: false, whole: true) else AutoDevices(a.id, 0, [dev], whole: true)]);
        up.remove(a);
      }
      await settle(4);
    }

    mirror.take([
      const AutoSet(
        layer: 'esri-sat', online: false, dash: '', dashHeaders: {}, dashLayers: {}, tiles: '/var/empty/t', maps: '/var/empty/m',
        meIcon: 'bird', meColor: 0xFF4AA3FF, droneHues: {}, droneStaleS: 120, theme: 0, clock: 1796000000, server: 0, names: {},
      ),
      const AutoPrefs(all: true, track: WdMapPrefs.trackSession, wifi: true, ble: true, other: true, open: true, labels: true, dets: true),
      const AutoFlags(rules: [], ver: 1, gone: {}, caught: []),
      const AutoSays(
        [(value: '1:02:17', word: 'TIME', color: null), (value: '19,227', word: 'FOUND', color: null), (value: '111.34', word: 'MILES', color: null)],
        [(icon: Ph.usb, word: 'RECON', color: 0xFF3DFF9A), (icon: Ph.gpsSlash, word: 'NO GPS', color: 0xFFFFB347), (icon: PhF.carProfile, word: 'NO SPACE', color: 0xFFFF4D5E)],
      ),
    ]);
    at(0, 0);
    mirror.take([w.forMap]);
    await screen(_screens.first);
    await answer();

    // where [p] is drawn, in the screen's own pixels
    Offset on(LatLng p) {
      final map = find.byType(FlutterMap), c = t.widget<FlutterMap>(map).mapController!.camera;
      return (t.getTopLeft(map) + c.latLngToScreenOffset(p)) * t.view.devicePixelRatio;
    }

    LatLng pt(double e, double n) => LatLng(townAt(e, n).$1, townAt(e, n).$2);
    final me = pt(0, 0), far = pt(900, -700);
    double? zoom;
    for (final s in _screens) {
      final f = free(s);
      void no(bool wrong, String why) {
        if (wrong) bad.add('${s.name}: $why');
      }

      await screen(s);
      MapCamera cam() => t.widget<FlutterMap>(find.byType(FlutterMap)).mapController!.camera;
      no((on(me) - f.center).distance > 2, 'you are at ${on(me)}, not in the middle of $f');
      no(zoom != null && (cam().zoom - zoom).abs() > 0.01, 'how close in changed with the screen: $zoom to ${cam().zoom}');
      zoom = cam().zoom;
      Rect px(Finder x) {
        final r = t.getRect(x), k = t.view.devicePixelRatio;
        return Rect.fromLTRB(r.left * k, r.top * k, r.right * k, r.bottom * k);
      }

      for (final (what, x) in [('the figures', find.descendant(of: find.byType(AutoHud), matching: find.byType(Container))), ('the credit', find.byType(MapCredit))]) {
        no(x.evaluate().isEmpty, '$what are gone');
        if (x.evaluate().isEmpty) continue;
        final r = px(x.first);
        no(r.left < f.left - 1 || r.top < f.top - 1 || r.right > f.right + 1 || r.bottom > f.bottom + 1, '$what at $r run out of $f');
        no(r.contains(f.center), '$what lie over you');
        if (NameRoom.only case final n? when f.height / t.view.devicePixelRatio > 260) {
          no((t.getTopLeft(find.byType(FlutterMap)).dy + n.bottom) * t.view.devicePixelRatio > r.top + 1, 'names may stand under $what');
        }
      }

      // a finger on what is drawn
      up.clear();
      final p = on(LatLng(dev.lat!, dev.lon!));
      if (f.contains(p)) {
        await car('click', [p.dx, p.dy]);
        no(up.whereType<AutoTouched>().map((a) => a.id).firstOrNull != dev.key, 'a finger on a device finds ${up.whereType<AutoTouched>().map((a) => a.id)}');
      }

      // dragged while it is held on you: it stays; let go of you by the car's own key for it: it goes with the finger
      await car('scroll', [80.0, 30.0]);
      no((on(me) - f.center).distance > 2, 'a drag takes it off you');
      await car('scale', [f.center.dx, f.center.dy, 1.5]);
      no((on(me) - f.center).distance > 2, 'two fingers take it off you');
      await car('scale', [f.center.dx, f.center.dy, 1 / 1.5]);
      mirror.take([const WdMapAbout(free: true)]);
      await settle(2);
      await car('scroll', [80.0, 30.0]);
      no((on(me) - f.center - const Offset(-80, -30)).distance > 2, 'a drag of 80, 30 moved you to ${on(me)} from ${f.center}');
      mirror.take([WdMapAbout.nothing]);
      await settle(6);
      no((on(me) - f.center).distance > 2, 'it does not come back to you');

      // a page about a thing far off: both in view, you in the middle; and as it was after it
      mirror.take([WdMapAbout(at: far, name: 'Axon body cam')]);
      await settle(8);
      no((on(me) - f.center).distance > 2, 'with a thing far off you are at ${on(me)}');
      no(!f.deflate(4).contains(on(far)), 'a thing far off is at ${on(far)}, out of $f');
      mirror.take([WdMapAbout.nothing]);
      await settle(8);
      no((cam().zoom - zoom).abs() > 0.01, 'after that page it stands at ${cam().zoom}, not $zoom');
      if (t.takeException() case final e?) bad.add('${s.name}: $e'.split('\n').first);
    }

    // driving: it turns your way, you stay in the middle
    for (var i = 1; i <= 8; i++) {
      at(0, i * 12.0, mps: 12, crs: 90);
      mirror.take([w.forMap]);
      await settle(12);
    }
    final f = free(_screens.last), moved = on(pt(0, 96));
    // (drawn between one fix and the next, so a little behind the last)
    if ((moved - f.center).distance > 140) bad.add('driving: you are at $moved, not near ${f.center}');
    FlutterError.onError = onError; // (first: a failure is told through it)
    expect(bad, isEmpty);
    await t.pumpWidget(const SizedBox());
    await settle(2);
  });
}
