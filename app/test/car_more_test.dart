// The car's pages further in (car_harness.dart), where the other car tests do not get by opening them: a
// drive that was saved, with its map; a map being made, stopped and done, and the ones kept; a hunt with
// its walk, for a device and for whoever asks for a network; FPV's pictures; radars in one mount; the
// probes heard live. Made-up places and devices throughout.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart' hide Path;
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/data/map_area.dart';
import 'package:ouispy_mesh/data/map_maker.dart';
import 'package:ouispy_mesh/data/radar_array.dart';
import 'package:ouispy_mesh/data/saved_maps.dart';
import 'package:ouispy_mesh/data/sd_card.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/map_maker_view.dart';
import 'package:ouispy_mesh/views/place_array_page.dart';
import 'package:ouispy_mesh/views/probes_live_view.dart';
import 'package:ouispy_mesh/views/proximity_view.dart';
import 'package:ouispy_mesh/views/radar_array_view.dart';
import 'package:ouispy_mesh/views/saved_maps_view.dart';

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';
import 'map_maker_page_test.dart' show FakeCards, FakeMaker, fresh, maps, odd;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('the pages further in', (r) async {
    final (lat, lon) = townAt(0, 0);
    await r.each({
      // ---- a drive that was saved: in the list, opened, on its map
      'PAST': () async {
        final w = Wardrive.I;
        await r.t.runAsync(() async {
          w.stopSession();
          await w.settle();
        });
        await r.open('WARDRIVE');
        await r.words(RegExp('^PAST WARDRIVES', caseSensitive: false));
        await r.look('past-list');
        await r.tap(find.byWidgetPredicate((x) => x.runtimeType.toString() == '_PastRow', skipOffstage: false));
        await r.look('past-one');
        await r.down('past-one');
      },

      // ---- a map made for a card and for this radio, each step of it
      'MAKER': () async {
        final was = (MapMaker.I, CardReader.I);
        final k = MapMaker.I = FakeMaker();
        final cards = CardReader.I = FakeCards();
        try {
          Future<void> page(String name) async {
            await r.push(MapMakerView(key: UniqueKey(), at: LatLng(lat, lon), zoom: 13));
            await r.look(name);
          }

          await page('maker-no-card');
          await r.home();
          cards.now = [odd];
          await page('maker-format');
          await r.home();
          cards.now = [maps];
          await page('maker-card');
          await r.down('maker-card');
          await r.tap(r.key('map-start'));
          k
            ..wait = 420
            ..put(MakerStage.getting, part: 0.37);
          await r.look('maker-getting');
          k.put(MakerStage.getting, part: 0.37, silent: true);
          await r.look('maker-silent');
          k.put(MakerStage.stopped, part: 0.6);
          await r.look('maker-stopped');
          await r.down('maker-stopped');
          k.put(MakerStage.stopped, part: 0.6, say: 'The map server does not answer.');
          await r.look('maker-problem');
          k.put(MakerStage.stopped, part: 1, by: (maps, CardFail.full), needs: 900000000);
          await r.look('maker-full');
          k.at = true;
          k.put(MakerStage.writing, part: 1);
          await r.look('maker-writing');
          k.at = false;
          k.put(MakerStage.done, part: 1);
          await r.look('maker-done');
          await r.down('maker-done');
          cards.now = [fresh];
          await r.settle(40);
          await r.look('maker-done-else');
          await r.down('maker-done-else');
        } finally {
          await r.home();
          MapMaker.I = was.$1;
          CardReader.I = was.$2;
        }
      },

      // ---- the maps kept on this radio
      'KEPT': () async {
        final was = SavedMaps.I;
        final home = Directory('${r.dir.path}/kept')..createSync();
        final kept = SavedMaps.I = SavedMaps(home: () async => home);
        try {
          await r.t.runAsync(() async {
            for (final (i, n) in const ['Old town', 'The north side and the river', 'Farm roads'].indexed) {
              final j = MapJob(name: n, area: MapArea(lat - 0.02 - i * 0.01, lon - 0.03, lat + 0.02, lon + 0.03), zoom: 15 - i, keep: true);
              final d = Directory('${home.path}/$i')..createSync(), got = i == 1 ? j.plan.tiles ~/ 3 : j.plan.tiles;
              for (final (f, size) in [('tiles.dat', got * 24000), ('tiles.idx', got * 16)]) {
                (File('${d.path}/$f').openSync(mode: FileMode.write)..truncateSync(size)).closeSync();
              }
              File('${d.path}/map.json').writeAsStringSync(jsonEncode({...j.toJson(), 'made': 1797200000000 + i, 'done': i != 1}));
            }
            await kept.load();
          });
          await r.push(const SavedMapsView());
          await r.look('kept-maps');
          await r.down('kept-maps');
        } finally {
          await r.home();
          SavedMaps.I = was;
        }
      },

      // ---- a hunt not begun yet, one for whoever asks for a network, refused and heard
      'FINDIDLE': () async {
        await r.push(const ProximityView(mac: '02:7A:62:0C:44:19', title: 'Axon body cam'));
        await r.look('find-idle');
      },
      'FINDPROBE': () async {
        await r.push(const ProximityView(title: 'CoffeeHouse', probe: 'CoffeeHouse'));
        await r.look('find-probe');
        await r.down('find-probe');
      },

      // ---- the foxhunt map with a walk round what is hunted; filling the screen; ended
      'WALK': () async {
        const mac = '02:7A:62:0C:44:19';
        final walk = _walk(7);
        Future<void> say() async {
          await boardHunt(mac: mac);
          Board.I.feed('HDG {"deg":62,"rel":4,"north":"walk","age":12,"still":false}');
        }

        await r.t.runAsync(say);
        await r.push(const FoxHuntMapPage(mac: mac, title: 'Axon body cam'));
        await r.t.runAsync(() async {
          Board.I.feed('OK fox track 7 0 ${walk.length} 0 0');
          walk.forEach(Board.I.feed);
          Board.I.feed('OK fox track 7 ${walk.length} ${walk.length} 0 0');
          await Future<void>.delayed(const Duration(milliseconds: 30));
        });
        Wardrive.I.gotFixAt(WdFix(townAt(-30, -44).$1, townAt(-30, -44).$2, 3, 1.4, 62), DateTime.now().millisecondsSinceEpoch / 1000);
        await r.settle();
        await r.look('walk', say: say);
        await r.tap(r.key('foxMapMax'));
        await r.look('walk-max', say: say);
        await r.tap(r.key('foxMapRestore'));
        await r.look('walk-back', say: say);
        await r.tap(r.key('foxMapStop'));
        Board.I.feed('OK fox target off');
        Board.I.feed('FOX {"target":"","rssi":null,"ago":-1,"tracking":false,"buzzer":true,"led":true}');
        await r.settle();
        final note = find.text('Hunt again').hitTestable(); // (in the note, and on the page)
        expect(note, findsWidgets);
        await r.look('walk-ended');
        // the note goes by itself
        await r.t.pump(const Duration(seconds: 9));
        await r.settle();
        expect(find.byType(SnackBar), findsNothing);
        await r.look('walk-over');
      },

      // ---- FPV's pictures, opened large and gone through
      'SNAPS': () async {
        final files = [for (final (i, c) in const ['A1', 'R4', 'F7'].indexed) File('${r.dir.path}/fpv-$c-2026-12-13T14-0$i-05.png')];
        await r.t.runAsync(() async {
          for (final (i, f) in files.indexed) {
            f.writeAsBytesSync(await _scene(i));
          }
        });
        Fpv.I.snaps.addAll([for (final f in files) ?FpvSnap.ofFile(f.path)]);
        expect(Fpv.I.snaps.length, greaterThanOrEqualTo(3));
        await r.open('FPV');
        await r.t.runAsync(boardFpv);
        await r.settle(2);
        await r.to(r.key('fpv-snaps'));
        await r.look('snaps', say: boardFpv);
        await r.tap(find.byWidgetPredicate((x) => x.key is ValueKey<String> && (x.key! as ValueKey<String>).value.startsWith('fpv-snap-fpv-'), skipOffstage: false));
        await r.look('snap-large');
        await r.tap(find.byIcon(Icons.close, skipOffstage: false).evaluate().isEmpty ? find.byType(Image, skipOffstage: false) : find.byIcon(Icons.close, skipOffstage: false));
        Fpv.I.snaps.clear();
      },

      // ---- radars in one mount: seen together, set up, placed and aimed on the map
      'ARRAYS': () async {
        final was = RadarArrays.I;
        RadarArrays.I.put(const [
          RadarArray(name: 'Ranch', radars: [ArrayRadar('A2C404', 0), ArrayRadar('A2C402', 120)]),
        ]);
        try {
          await r.push(const RadarArrayPage(index: 0));
          await r.look('array');
          await r.tap(find.byTooltip('Alien look: the motion tracker, round'));
          await r.look('array-alien');
          await r.home();
          await r.push(const RadarArrayEditPage(index: 0));
          await r.look('array-set');
          await r.home();
          await r.push(const PlaceArrayPage(index: 0));
          await r.look('array-place-1');
          await r.word('Next: place it');
          await r.look('array-place-2');
          await r.word('Place here');
          await r.look('array-place-3');
          await r.t.drag(r.key('array-aim-pad'), const Offset(120, 30));
          await r.settle();
          await r.look('array-aimed');
        } finally {
          await r.home();
          RadarArrays.I = was;
        }
      },

      // ---- the probes heard as they come
      'PROBESLIVE': () async {
        unawaited(openProbesLive(r.shell));
        await r.settle();
        boardProbes();
        await r.settle();
        await r.look('probes-live');
        expect(r.key('car-back').hitTestable(), findsOneWidget);
        await r.to(find.text('BY NAME'));
        await r.word('BY NAME');
        await r.look('probes-live-named');
        await r.word('ANY NETWORK');
        await r.look('probes-live-any');
      },
    });
  });
}

/// A walk round the block the car stands at, a second at a time: what the Recon keeps of hunt [h], the
/// transmitter at its north east corner.
List<String> _walk(int h) {
  const legs = [(-66.0, -44.0), (66.0, -44.0), (66.0, 44.0), (-66.0, 44.0), (-66.0, -44.0)];
  final pts = [
    for (var k = 1; k < legs.length; k++)
      for (var s = 0.0; s < 1; s += 1.4 / math.max((legs[k].$1 - legs[k - 1].$1).abs(), (legs[k].$2 - legs[k - 1].$2).abs()))
        (legs[k - 1].$1 + (legs[k].$1 - legs[k - 1].$1) * s, legs[k - 1].$2 + (legs[k].$2 - legs[k - 1].$2) * s),
  ];
  return [
    for (final (i, (e, n)) in pts.indexed)
      'FOXPT ${jsonEncode({
        'h': h,
        'i': i + 1,
        'ago': (pts.length - i) * 1000,
        'src': 'ble',
        'rssi': (-46 - 27 * math.log(math.max(1.0, math.sqrt(math.pow(e - 58, 2) + math.pow(n - 38, 2)))) / math.ln10).round(),
        'max': -50,
        'n': 4,
        'lat': townAt(e, n).$1,
        'lon': townAt(e, n).$2,
        'acc': 3,
        'gsrc': 'phone',
      })}',
  ];
}

/// A picture as FPV goggles show one: a sky, a ground, a horizon that leans.
Future<List<int>> _scene(int i) async {
  final rec = ui.PictureRecorder(), c = Canvas(rec);
  const size = Size(640, 480);
  c.drawRect(Offset.zero & size, Paint()..color = [const Color(0xFF5F86A8), const Color(0xFF9A8F7A), const Color(0xFF3C4A63)][i % 3]);
  c.save();
  c.translate(320, 270);
  c.rotate(0.12 - i * 0.1);
  c.drawRect(const Rect.fromLTWH(-600, 0, 1200, 600), Paint()..color = [const Color(0xFF3E5A36), const Color(0xFF4A4A40), const Color(0xFF27322B)][i % 3]);
  for (var k = 0; k < 9; k++) {
    c.drawRect(Rect.fromLTWH(-420.0 + k * 95, -26.0 - (k * 37) % 30, 46, 60), Paint()..color = const Color(0xFF2B2F33));
  }
  c.restore();
  final img = await rec.endRecording().toImage(640, 480);
  return (await img.toByteData(format: ui.ImageByteFormat.png))!.buffer.asUint8List();
}
