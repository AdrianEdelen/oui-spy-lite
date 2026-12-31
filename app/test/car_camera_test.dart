import 'dart:async';
import 'package:ouispy_mesh/data/mesh_pluto.dart';
// Drive page controls on a standalone radio and the recorded projected view.
import 'package:flutter/material.dart';
import 'package:ouispy_mesh/views/air_map.dart';
import 'package:ouispy_mesh/theme.dart' show Ph;
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/auto/auto_finger.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/views/car_view.dart';
import 'package:ouispy_mesh/views/car_windows.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';

import 'car_harness.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('the map, its filters and camera controls fit both drive layouts', (r) async {
    final t = r.t, screen = CarScreen.I, prefs = WdMapPrefs.I;
    final prior = (screen.keyLeft, screen.dots, prefs.lock, prefs.drive, r.s.tileLayer);
    final map = find.byType(WdCarMap);
    final hud = r.key('wd-miles-hud');
    final keys = ['pan', 'lock', 'drive'].map((name) => r.key('car-camera-$name')).toList();
    MapCamera camera() => MapCamera.of(t.element(find.descendant(of: map, matching: find.byType(TileLayer)).first));
    Future<void> tap(Finder button) async {
      final p = t.getCenter(button.hitTestable()) * t.view.devicePixelRatio;
      AutoFinger.I.take('click', [p.dx.roundToDouble(), p.dy.roundToDouble()]);
      await r.settle(4);
    }

    MeshPluto.report("ABC123", 2);
    final refresh = Timer.periodic(const Duration(seconds: 2), (_) => MeshPluto.report('ABC123', 2));
    addTearDown(() { refresh.cancel(); MeshPluto.clear(); });
    screen.casts(true);
    for (final (size, dpi, left) in const [
      (Size(1280, 613), 213, true),
      (Size(800, 480), 160, false),
      (Size(480, 800), 160, true),
      (Size(480, 800), 160, false),
      (Size(1280, 613), 213, false),
    ]) {
      t.view
        ..physicalSize = size
        ..devicePixelRatio = dpi / 160;
      screen.key(left: left, dots: dpi / 160);
      await r.settle();
      final area = t.getRect(map);
      final counter = t.getRect(hud);
      expect(counter.top, greaterThan(area.top));
      expect(counter.right, lessThan(area.right));
      expect(counter.bottom, lessThan(area.center.dy));
      final host = Rect.fromLTWH(left ? 0 : size.width / t.view.devicePixelRatio - 84, 0, 84, 84);
      expect(counter.overlaps(host), isFalse, reason: 'mileage $counter under $host');
      void checkHeader() {
        final filters = r.key('car-map-filters');
        final bar = t.getRect(filters);
        expect(find.descendant(of: filters, matching: find.byType(InkWell)).hitTestable(), findsNWidgets(6));
        expect(bar.overlaps(host), isFalse);
        expect(bar.overlaps(t.getRect(hud)), isFalse);
        expect(bar.bottom, lessThan(t.getRect(map).center.dy));
        expect(r.key('car-zoom-in'), findsNothing);
        expect(r.key('car-zoom-out'), findsNothing);
      }
      checkHeader();
      final air=t.getRect(r.key('car-map-adsb').hitTestable());
      final sea=t.getRect(r.key('car-map-ais').hitTestable());
      final bar = t.getRect(r.key('car-map-filters'));
      expect(bar.contains(air.center) && bar.contains(sea.center), isTrue);
      expect(air.left, greaterThanOrEqualTo(sea.right - 0.01));
      final plane = find.descendant(of:r.key('car-map-filters'),matching:find.byIcon(Ph.airplaneTilt));
      final previous=AirFeed.I.show;
      await tap(plane);
      expect(AirFeed.I.show,!previous);
      await tap(plane);
      expect(AirFeed.I.show,previous);
      expect(r.key('car-drones'), findsNothing);
      expect(r.key('car-detect'), findsNothing);
      final scope = r.key('car-scope'), full = r.key('car-full');
      final all = prefs.allWd;
      expect(t.widget<CarKey>(scope).word, all ? 'WD ALL' : 'WD SESSION');
      await tap(scope);
      expect(t.widget<CarKey>(scope).word, all ? 'WD SESSION' : 'WD ALL');
      expect(prefs.allWd, !all);
      await tap(scope);
      expect(prefs.allWd, all);

      await tap(keys.first);
      final original = camera();
      final element = t.element(map);
      expect(t.widget<CarKey>(full).word, 'MAX MAP');
      await tap(full);
      final expanded = t.getRect(map);
      checkHeader();
      expect(size.width > size.height ? expanded.width > area.width : expanded.height > area.height, isTrue);
      expect(t.widget<CarKey>(full).word, 'RESTORE');
      expect(t.getRect(hud).overlaps(host), isFalse);
      expect(t.element(map), same(element));
      expect((camera().center, camera().zoom), (original.center, original.zoom));
      await tap(r.key('car-style'));
      expect(find.text('MAP STYLE'), findsOneWidget);
      await tap(r.key('car-layers-back'));
      expect(t.getRect(map), expanded);
      await tap(full);
      expect(t.getRect(map), area);
      expect((camera().center, camera().zoom), (original.center, original.zoom));
      for (final k in keys) {
        final b = t.getRect(k.hitTestable());
        expect(b.left, greaterThan(area.left));
        expect(b.right, lessThan(area.right));
        expect(b.top, greaterThan(area.center.dy));
        expect(b.bottom, lessThan(area.bottom));
      }
      for (final i in [0, 2, 1, 0, 1, 2]) {
        await tap(keys[i]);
        expect((prefs.lock, prefs.drive), (i != 0, i == 2), reason: '$size $dpi mode $i');
      }
      await tap(r.key('car-style'));
      expect(find.text('MAP STYLE'), findsOneWidget);
      if (!left && size.width > size.height) {
        final back = t.getRect(r.key('car-layers-back'));
        expect(back.right, lessThanOrEqualTo(host.left + 0.001));
        expect(t.getRect(find.text('Dark')).top, greaterThanOrEqualTo(host.bottom));
      }
      await tap(r.key('car-layers-back'));
      expect(find.byType(CarLayers), findsNothing);
    }
    await tap(r.key('car-style'));
    await tap(find.text('Dark'));
    expect(r.s.tileLayer, 'esri-dark');
    expect(find.byType(CarLayers), findsNothing);
    await tap(r.key('car-style'));
    await t.binding.handlePopRoute();
    await r.settle();
    expect(find.byType(CarLayers), findsNothing);
    expect(map, findsOneWidget);

    final window = carWindows.firstWhere((w) => w.word == 'TALK');
    carWindowPick(window);
    await r.settle();
    for (final size in const [Size(1280, 613), Size(800, 480)]) {
      t.view.physicalSize = size;
      await r.settle();
      final edge = t.getRect(r.key('car-window-TALK')).left;
      for (final f in [hud, ...keys]) {
        expect(t.getRect(f).right, lessThan(edge));
      }
      expect(t.getRect(r.key('car-map-filters')).right, lessThan(edge));
    }
    await tap(keys.first);
    expect(prefs.lock, isFalse);
    await tap(r.key('car-full'));
    expect(r.key('car-window-TALK'), findsNothing);
    await tap(r.key('car-layers'));
    expect(find.byType(CarLayers), findsOneWidget);
    await tap(find.text('ADS-B OPTIONS'));
    expect(find.byType(AirControls), findsOneWidget);
    expect(find.text('Map filters'), findsOneWidget);
    expect(find.text('Aircraft alerts'), findsOneWidget);
    await tap(r.key('car-layers-back'));
    await t.binding.handlePopRoute();
    await r.settle();
    expect(find.byType(CarLayers), findsNothing);
    expect(r.key('car-window-TALK'), findsNothing);
    await t.binding.handlePopRoute();
    await r.settle();
    expect(r.key('car-window-TALK'), findsOneWidget);
    carWindowPick(window);
    await r.settle();
    expect(r.errors, isEmpty);
    screen.key(left: prior.$1, dots: prior.$2);
    prefs.set((p) {
      p.lock = prior.$3;
      p.drive = prior.$4;
    });
    r.s.tileLayer = prior.$5;
  }, bare: true);
}
