// The app's MAP on a car's screen (car_harness.dart), key by key and pin by pin: what each toggle shows,
// the ruler, a pin and an area put on it, what a node, a drone and you open there and what each of their
// keys does to the map, a flight of a while ago, a lock that holds, the map's look, saving it. The place
// and everything on it is made up.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart' show LatLng;
import 'package:ouispy_mesh/data/tiles.dart' show layerById;
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/map_view.dart';

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('the map, key by key', (r) async {
    final m = r.m;
    Finder here(Finder f) => r.on(find.descendant(of: find.byType(MapView), matching: f));
    Finder inMap(Finder f) => here(f).hitTestable();
    Rect field() => r.t.getRect(here(find.byType(FlutterMap)).first);

    /// A finger on the map [x] of the way across and [y] of the way down.
    Future<void> at(double x, double y, {bool hold = false}) async {
      final p = Offset(field().left + field().width * x, field().top + field().height * y);
      await (hold ? r.t.longPressAt(p) : r.t.tapAt(p));
      await r.settle(10);
    }

    /// One of its toggles, by its word; one of its buttons, by its mark.
    Future<void> chip(String word) async {
      await r.t.tap(inMap(find.text(word)).first);
      await r.settle(4);
    }

    Future<void> button(IconData i) async {
      await r.t.tap(inMap(find.descendant(of: r.key('map-buttons'), matching: find.byIcon(i))).first);
      await r.settle(4);
    }

    bool more() => inMap(find.text('LAYER')).evaluate().isNotEmpty;
    Future<void> second(bool open) async {
      if (more() != open) await chip('MORE');
      expect(more(), open);
    }

    await r.each({
      // ---- every toggle through what it has to show, and back to where it was
      'TOGGLES': () async {
        await r.open('MAP');
        for (final words in const [
          ['WD OFF', 'WD SESSION', 'WD ALL'],
          ['TRACK OFF', 'TRACK SESSION', 'TRACK ALL'],
          ['DRONES OFF', 'DRONES', 'DRONES HIST'],
          ['DETS OFF', 'DETS SESSION', 'DETS ALL'],
        ]) {
          String now() => words.lastWhere((w) => inMap(find.text(w)).evaluate().isNotEmpty);
          final was = now();
          for (var i = 1; i <= words.length; i++) {
            await chip(now());
            expect(now(), words[(words.indexOf(was) + i) % words.length]);
          }
        }
        for (var i = 0; i < 2; i++) {
          await chip('FPV');
        }
        await r.look('map');
        await second(true);
        await r.look('map-more');
        for (final w in const ['MARKS', 'NODES', 'TRIANGULATION']) {
          await chip(w);
          await r.look('map-no-${w.toLowerCase()}');
          await chip(w);
        }
        for (final w in const ['HOME', 'MESH', 'MESH OFF', 'HOME', 'MESH', 'MESH OFF']) {
          if (inMap(find.text(w)).evaluate().isEmpty) continue;
          await chip(w);
          await r.look('map-links');
        }
        // one kind alone, going round: every one of them says itself on the key
        for (final k in MapKind.values) {
          expect(inMap(find.text(k.word.toUpperCase())), findsOneWidget, reason: '$k');
          await r.look('map-kind-${k.name}');
          await chip(k.word.toUpperCase());
        }
        expect(inMap(find.text(MapKind.values.first.word.toUpperCase())), findsOneWidget);
        await second(false);
      },

      // ---- everything off: the map alone with what it always shows
      'OFF': () async {
        await r.open('MAP');
        final was = [for (final w in const ['WD SESSION', 'WD ALL', 'TRACK SESSION', 'TRACK ALL', 'DRONES', 'DRONES HIST', 'DETS SESSION', 'DETS ALL']) if (inMap(find.text(w)).evaluate().isNotEmpty) w];
        for (final (off, on) in const [('WD OFF', 'WD'), ('TRACK OFF', 'TRACK'), ('DRONES OFF', 'DRONES'), ('DETS OFF', 'DETS')]) {
          for (var i = 0; i < 3 && inMap(find.text(off)).evaluate().isEmpty; i++) {
            await r.t.tap(inMap(find.textContaining(RegExp('^$on'))).first);
            await r.settle(3);
          }
          expect(inMap(find.text(off)), findsOneWidget);
        }
        await r.look('map-off');
        for (final w in was) {
          final head = w.split(' ').first;
          for (var i = 0; i < 3 && inMap(find.text(w)).evaluate().isEmpty; i++) {
            await r.t.tap(inMap(find.textContaining(RegExp('^$head'))).first);
            await r.settle(3);
          }
          expect(inMap(find.text(w)), findsOneWidget);
        }
      },

      // ---- an alert meanwhile: over its keys, never on them
      'ALERT': () async {
        await r.open('MAP');
        await r.settle(110);
        final keys = r.t.getRect(r.key('map-buttons'));
        boardAlert(m);
        await r.settle(6);
        final strip = r.t.getRect(r.key('car-alert').hitTestable(at: Alignment.centerLeft));
        expect(strip.bottom, lessThanOrEqualTo(keys.top), reason: 'the strip on the keys');
        await r.look('map-alert');
        await button(Ph.ruler);
        boardAlert(m);
        await r.settle(6);
        expect(r.t.getRect(r.key('car-alert').hitTestable(at: Alignment.centerLeft)).bottom, lessThanOrEqualTo(r.t.getRect(inMap(find.text('From me')).first).top));
        await r.look('map-ruler-alert');
        await r.tap(r.key('car-alert-off'));
        await button(Ph.ruler);
      },

      // ---- how far from here to there
      'RULER': () async {
        await r.open('MAP');
        await button(Ph.ruler);
        await r.look('map-ruler');
        await at(0.12, 0.42); // (clear of the pins: one tapped opens what it is)
        await at(0.9, 0.58);
        expect(inMap(find.textContaining('from A')), findsOneWidget);
        await r.look('map-ruler-ab');
        await at(0.9, 0.25); // B moved, A stays
        await r.t.tap(inMap(find.text('From me')).first, warnIfMissed: false);
        await r.settle();
        await r.look('map-ruler-me');
        await r.t.tap(inMap(find.descendant(of: find.byType(Btn), matching: find.byIcon(Ph.arrowCounterClockwise))).first);
        await r.settle();
        expect(inMap(find.textContaining('from A')), findsNothing);
        await r.t.tap(inMap(find.descendant(of: find.byType(Btn), matching: find.byIcon(Ph.x))).first);
        await r.settle();
        expect(inMap(find.text('POINT TO POINT')), findsNothing);
      },

      // ---- a pin put down, named, opened again and taken away
      'PIN': () async {
        await r.open('MAP');
        await button(Ph.mapPin);
        await r.look('map-pin-where');
        await at(0.35, 0.62);
        await r.look('map-pin-new');
        await r.typing('map-pin-name', find.byType(TextField));
        await r.back();
        await at(0.35, 0.62, hold: true); // (the same by holding the spot)
        await r.look('map-pin-held');
        await r.back();
        // and one given up before it was put anywhere
        await button(Ph.mapPin);
        await r.t.tap(inMap(find.descendant(of: find.byType(Btn), matching: find.byIcon(Ph.x))).first);
        await r.settle();
        expect(inMap(find.text('Tap where the pin goes')), findsNothing);
      },

      // ---- an area drawn by its corners
      'AREA': () async {
        await r.open('MAP');
        await button(Ph.selection);
        await r.look('map-area-where');
        for (final (x, y) in const [(0.12, 0.42), (0.9, 0.25), (0.9, 0.58), (0.12, 0.6)]) {
          await at(x, y);
        }
        expect(inMap(find.text('4 corners')), findsOneWidget);
        await r.look('map-area-4');
        await r.t.tap(inMap(find.descendant(of: find.byType(Btn), matching: find.byIcon(Ph.arrowCounterClockwise))).first);
        await r.settle();
        expect(inMap(find.text('3 corners')), findsOneWidget);
        await r.t.tap(inMap(find.text('Done')).first);
        await r.settle(10);
        await r.look('map-area-new');
        await r.back();
        expect(inMap(find.textContaining('corner')), findsNothing);
      },

      // ---- a node tapped: its card, and the map locked on it till its cross
      'NODE': () async {
        await r.open('MAP');
        await button(Ph.crosshair);
        await r.settle(20);
        await r.look('map-fit');
        await r.t.tap(inMap(find.text('North ridge')).first);
        await r.settle(10);
        await r.look('map-node');
        await r.words(RegExp('^lock', caseSensitive: false));
        await r.settle(10);
        expect(r.key('mapRow:lock').hitTestable(), findsOneWidget);
        await r.look('map-locked');
        await r.t.tap(find.descendant(of: r.key('mapRow:lock'), matching: find.byIcon(Ph.x)).hitTestable().first);
        await r.settle(6);
        expect(r.key('mapRow:lock').hitTestable(), findsNothing);
      },

      // ---- a node just over the keys at the foot, or just under the rows at the top: its name goes where
      // it can be read, not under them
      'UNDER': () async {
        await r.open('MAP');
        await button(Ph.crosshair);
        await r.settle(20);
        final ctl = r.t.widget<FlutterMap>(here(find.byType(FlutterMap)).first).mapController!;
        final n = m.nodes.values.firstWhere((n) => m.labelOf(n.id, '') == 'North ridge' || n.label == 'North ridge');
        final at0 = LatLng(n.lat!, n.lon!);
        final k = field().width / ctl.camera.size.width; // (the page is drawn larger than it thinks)
        final foot = r.t.getRect(r.key('map-buttons')), top = r.t.getRect(r.key('mapRow:toggles'));
        final under = <String>[];
        Future<void> stand(String where, Offset want) async {
          final cam = ctl.camera, size = cam.size;
          final to = (want - field().topLeft) / k;
          final c = cam.projectAtZoom(at0) + Offset(size.width / 2, size.height / 2) - to;
          ctl.move(cam.unprojectAtZoom(c), cam.zoom);
          await r.settle(3);
          final name = find.ancestor(of: here(find.text('North ridge')), matching: find.byWidgetPredicate((w) => w is Container && w.padding == pillPad)).first;
          final plate = r.t.getRect(name).deflate(1);
          if (plate.overlaps(foot) || plate.overlaps(top)) under.add('$where: $plate');
        }

        for (var d = 22.0; d <= 78; d += 8) {
          for (final x in const [0.3, 0.5, 0.7]) {
            await stand('$d over the keys', Offset(foot.left + foot.width * x, foot.top - d * k));
            await stand('$d under the rows', Offset(top.left + top.width * x, top.bottom + d * k));
          }
        }
        expect(under, isEmpty);
        await stand('', Offset(foot.left + foot.width * 0.5, foot.top - 30 * k));
        await r.look('map-under');
        await button(Ph.crosshair);
        await r.settle(20);
      },

      // ---- the drone overhead: its card, the map on it, then on its pilot; its track off and on; a
      // flight of a while ago drawn and taken away
      'DRONE': () async {
        final st = App.I.usb!.store, now = DateTime.now().millisecondsSinceEpoch / 1000;
        final (pa, po) = townAt(60, 30);
        for (final (day, size) in const [(1, 120.0), (3, 210.0)]) {
          st.droneReports.putIfAbsent(st.droneHome(townDrone), () => []).insertAll(0, [
            for (var i = 0; i < 90; i++)
              () {
                final (la, lo) = townAt(size * math.sin(i / 12), 40 + size * 0.6 * math.cos(i / 9));
                return {'ts': now - day * 86400 + i * 2, 'ft': now - day * 86400 + i * 2, 'lat': la, 'lon': lo, 'hagl': 40 + i * 0.5, 'spd': 7.5, 'plat': pa, 'plon': po};
              }(),
          ]);
        }
        Future<void> card() async {
          townAir(m);
          m.changed();
          await r.settle(4);
          await r.t.tap(inMap(find.textContaining('DJI Mavic 3')).first);
          await r.settle(10);
        }

        await r.open('MAP');
        await button(Ph.crosshair);
        await r.settle(20);
        await card();
        await r.look('map-drone');
        await r.down('map-drone');
        await r.words(RegExp('^Lock on the drone|^Lock on it|^Follow the drone|^Lock', caseSensitive: false));
        await r.settle(8);
        expect(r.key('mapRow:lock').hitTestable(), findsOneWidget);
        await r.look('map-drone-locked', say: () => townAir(m));
        await r.t.tap(find.descendant(of: r.key('mapRow:lock'), matching: find.byIcon(Ph.x)).hitTestable().first);
        await r.settle(6);
        await card();
        await r.words(RegExp('flights', caseSensitive: false));
        await r.settle(10);
        await r.look('map-flights');
        await r.t.tap(r.on(find.textContaining('reports')).hitTestable().first);
        await r.settle(14);
        expect(r.key('mapRow:flight').hitTestable(), findsOneWidget);
        await r.look('map-flight');
        await r.t.tap(r.key('mapRow:flight').hitTestable());
        await r.settle(6);
        expect(r.key('mapRow:flight').hitTestable(), findsNothing);
      },

      // ---- you: the lock's three steps, the map turned your way in the second, and let go
      'ME': () async {
        await r.open('MAP');
        final w = Wardrive.I, t0 = DateTime.now().millisecondsSinceEpoch / 1000;
        for (final (i, want) in const ['LOCK', 'DRIVE', 'LOCK'].indexed) {
          await r.t.tap(inMap(find.byTooltip('Lock on me')).first);
          for (var k = 0; k < 6; k++) {
            final (la, lo) = townAt(k * 9.0 + i * 60, k * 5.0);
            w.gotFixAt(WdFix(la, lo, 3, 11, 60), t0 + i * 10 + k);
            await r.settle(3);
          }
          expect(inMap(find.descendant(of: r.key('map-buttons'), matching: find.text(want))), findsOneWidget, reason: 'step ${i + 1}');
          await r.look('map-me-${i + 1}');
        }
        expect(r.key('mapRow:lock').hitTestable(), findsNothing);
      },

      // ---- the map's look, its pictures kept only, and an area to keep
      'LAYER': () async {
        await r.open('MAP');
        await second(true);
        final was = r.s.tileLayer;
        await chip('LAYER');
        await r.look('map-layer');
        await r.down('map-layer');
        await r.word('Dark');
        await r.settle(6);
        expect(r.s.tileLayer, 'esri-dark');
        await chip('LAYER');
        await r.tap(find.byType(Switch, skipOffstage: false));
        await r.settle(6);
        expect(r.s.tilesOnline, isFalse);
        await r.look('map-saved-only');
        await chip('LAYER');
        await r.tap(find.byType(Switch, skipOffstage: false));
        await r.settle(6);
        expect(r.s.tilesOnline, isTrue);
        await chip('LAYER');
        await r.word(layerById(was).name);
        await r.settle(6);
        expect(r.s.tileLayer, was);
        await second(false);
        await button(Ph.downloadSimple);
        await r.look('map-save');
        await r.tap(r.key('save-area'));
        await r.look('map-save-area');
      },

      // ---- a device the wardrive found, under a finger
      'FIND': () async {
        await r.open('MAP');
        for (var i = 0; i < 3 && inMap(find.text('WD SESSION')).evaluate().isEmpty; i++) {
          await r.t.tap(inMap(find.textContaining(RegExp('^WD'))).first);
          await r.settle(4);
        }
        final cam = MapCamera.of(r.t.element(here(find.byType(MarkerLayer)).first)), k = field().width / cam.size.width;
        // (one at the edge of the drive, away from the pins in the middle)
        Offset on(WdDevice d) => cam.latLngToScreenOffset(LatLng(d.lat!, d.lon!));
        bool clear(Offset p) => p.dx > 40 && p.dx < cam.size.width * 0.3 && p.dy > cam.size.height * 0.4 && p.dy < cam.size.height * 0.75;
        final d = Wardrive.I.devices.values.lastWhere((d) => d.placed && d.isWifi && clear(on(d)));
        await r.t.tapAt(field().topLeft + on(d) * k);
        await r.settle(12);
        expect(r.on(find.textContaining(RegExp('^([0-9A-F]{2}:){5}[0-9A-F]{2}'))), findsWidgets, reason: 'its sheet');
        await r.look('map-find');
        await r.down('map-find');
      },
    });
  });
}
