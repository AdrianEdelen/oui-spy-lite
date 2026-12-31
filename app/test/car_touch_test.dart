// A finger on the app's maps and plots on a car's screen (car_harness.dart), where all of it is drawn
// larger than on a phone: what it was put down on stays under it while it goes, two fingers zoom about the
// place they are at, a flick goes on as fast as the finger went. On every map the app has, at every size.
// Made-up places and devices throughout.
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart' show LatLng;
import 'package:ouispy_mesh/data/radar_array.dart';
import 'package:ouispy_mesh/theme.dart' show Ph;
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/map_maker_view.dart';
import 'package:ouispy_mesh/views/place_array_page.dart';
import 'package:ouispy_mesh/views/place_node_page.dart';
import 'package:ouispy_mesh/views/sdr_view.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest(
    'a finger on the maps and the plots',
    drive: (r) async {
      final on = _Touch(r);
      await r.each({
        'DRIVE': () async {
          await r.t.tap(r.key('car-camera-pan').hitTestable());
          await r.settle(4);
          await on.map('the drive page', find.byType(WdCarMap));
        },
      });
    },
    (r) async {
      final on = _Touch(r);
      const cam = '02:7A:62:0C:44:19';
      final (lat, lon) = townAt(0, 0);
      await r.each({
        'MAP': () async {
          await r.open('MAP');
          await on.locked('MAP');
          await r.t.tap(find.descendant(of: r.key('mapRow:lock'), matching: find.byIcon(Ph.x)).hitTestable().first);
          await r.settle();
          await on.map('MAP');
        },
        'WARDRIVE': () async {
          WdMapPrefs.I.lock = false; // (locked on you otherwise, as the drive page's is)
          await r.open('WARDRIVE');
          if (!upright) await r.word('MAP'); // (a page built upright has it over the list)
          await r.look('wardrive-touched');
          await on.map('WARDRIVE');
        },
        'DETECT': () async {
          await r.open('DETECT');
          await r.word('MAP');
          await on.map('DETECT');
        },
        'HUNT': () async {
          await r.t.runAsync(boardHunt);
          await r.push(const FoxHuntMapPage(mac: cam, title: 'Axon body cam'));
          await on.locked('the hunt');
          await r.word('FOLLOW');
          await on.map('the hunt');
        },
        'PLACE': () async {
          await r.push(const PlaceNodePage(node: 'A2C402'));
          await on.map('a node');
        },
        'ARRAY': () async {
          final was = RadarArrays.I;
          RadarArrays.I.put(const [
            RadarArray(name: 'Ranch', radars: [ArrayRadar('A2C404', 0), ArrayRadar('A2C402', 120)]),
          ]);
          try {
            await r.push(const PlaceArrayPage(index: 0));
            await r.word('Next: place it');
            await on.map('an array');
          } finally {
            await r.home();
            RadarArrays.I = was;
          }
        },
        'MAKER': () async {
          await r.push(MapMakerView(at: LatLng(lat, lon), zoom: 13));
          await on.map('a map for the card');
        },
        'SDR': () async {
          await r.open('SDR');
          await r.word('RX');
          boardSdr();
          await r.settle();
          await on.plots('SDR');
          await r.full();
          await on.plots('the whole screen');
          await r.look('sdr-full-touched');
        },
      });
    },
  );
}

class _Touch {
  _Touch(this.r);
  final CarRun r;
  WidgetTester get t => r.t;

  /// At every size of a car's screen.
  Future<void> _sizes(Future<void> Function(String at) f) async {
    try {
      for (final z in carScreens) {
        t.view.physicalSize = z;
        await r.settle();
        await f('${z.width.round()}x${z.height.round()}');
      }
    } finally {
      t.view.physicalSize = carScreens.first;
      await r.settle(2);
    }
  }

  // ---------------------------------------------------------------- maps

  /// The map on view, how it looks at the world, and a place on it where a finger has the map: no key is
  /// there, nor a plate.
  (RenderBox, MapCamera Function(), Offset) _field(String what, [Finder? within]) {
    final f = r.on(within == null ? find.byType(FlutterMap) : find.descendant(of: within, matching: find.byType(FlutterMap))).hitTestable();
    expect(f, findsWidgets, reason: what);
    final box = t.renderObject<RenderBox>(f.first);
    final field = MatrixUtils.transformRect(box.getTransformTo(null), Offset.zero & box.size);
    return (
      box,
      () => MapCamera.of(t.element(find.descendant(of: f.first, matching: find.byType(TileLayer)).first)),
      field.center + Offset(field.width * 0.12, field.height * 0.08),
    );
  }

  /// A map locked on you: no finger takes it away.
  Future<void> locked(String what) => _sizes((at) async {
    final (_, cam, mid) = _field('$what $at');
    final was = cam().center;
    await t.timedDragFrom(mid, const Offset(-120, 40), const Duration(milliseconds: 160));
    await r.settle(8);
    expect((cam().latLngToScreenOffset(was) - cam().latLngToScreenOffset(cam().center)).distance, lessThan(2), reason: '$what $at: the lock holds');
  });

  Future<void> map(String what, [Finder? within]) => _sizes((at) async {
    final (box, cam, mid) = _field('$what $at', within);
    LatLng under(Offset p) => cam().screenOffsetToLatLng(box.globalToLocal(p));
    Offset where(LatLng ll) => box.localToGlobal(cam().latLngToScreenOffset(ll));

    // one finger: what it has hold of stays under it
    var p = mid;
    final g = await t.startGesture(p);
    Future<void> go(Offset by, int n) async {
      for (var i = 0; i < n; i++) {
        await g.moveBy(by);
        p += by;
        await t.pump(const Duration(milliseconds: 16));
      }
    }

    final from = cam().center;
    await go(const Offset(-6, -4), 10); // (past what may still be a tap)
    final held = under(p);
    await go(const Offset(-5, 3), 14);
    expect((where(held) - p).distance, lessThan(2), reason: '$what $at: the place stays under the finger');
    expect(cam().center, isNot(from), reason: '$what $at: it moved');
    await g.up();
    await r.settle(6);

    // two fingers spread: nearer, about the place between them; and back
    for (final (a, b) in const [(40.0, 90.0), (90.0, 40.0)]) {
      final z = cam().zoom;
      final g1 = await t.startGesture(mid - Offset(a, 0), pointer: 21), g2 = await t.startGesture(mid + Offset(a, 0), pointer: 22);
      const n = 20;
      final by = (b - a) / n;
      LatLng? at0;
      for (var i = 0; i < n; i++) {
        await g1.moveBy(Offset(-by, 0));
        await g2.moveBy(Offset(by, 0));
        await t.pump(const Duration(milliseconds: 16));
        if (i == n ~/ 2) at0 = under(mid);
      }
      expect(b > a ? cam().zoom - z : z - cam().zoom, greaterThan(0.3), reason: '$what $at: ${b > a ? 'nearer' : 'farther'}');
      expect((where(at0!) - mid).distance, lessThan(4), reason: '$what $at: about the place between the fingers');
      await g1.up();
      await g2.up();
      await r.settle(6);
    }

    // a flick: it goes on that way by itself, and comes to rest
    final before = cam().center;
    final f2 = await t.startGesture(mid, pointer: 23);
    var ms = 0;
    for (var i = 0; i < 8; i++) {
      ms += 16;
      await f2.moveBy(const Offset(-14, 0), timeStamp: Duration(milliseconds: ms));
      await t.pump(const Duration(milliseconds: 16));
    }
    await f2.up(timeStamp: Duration(milliseconds: ms + 4));
    final lift = cam().center;
    expect(lift.longitude, greaterThan(before.longitude), reason: '$what $at: it goes with the flick');
    await r.settle(20);
    expect(cam().center.longitude, greaterThan(lift.longitude), reason: '$what $at: and on after it');
    final rest = cam().center;
    await r.settle(6);
    expect((where(rest) - where(cam().center)).distance, lessThan(1.5), reason: '$what $at: at rest');
    expect(t.takeException(), isNull, reason: '$what $at');
  });

  // ---------------------------------------------------------------- the SDR's plots

  List<int> _freqs() => [
    for (final l in r.wire.sent)
      if (l.startsWith('sdr freq ')) int.parse(l.substring(9)),
  ];

  Future<void> plots(String what) => _sizes((at) async {
    boardSdr(spectra: 60);
    await r.settle(3);
    Finder plot(String k) => r.on(r.key(k)).hitTestable();
    RenderBox box(String k) => t.renderObject<RenderBox>(plot(k).first);
    SdrSpectrumPainter painter() => t.widget<CustomPaint>(find.descendant(of: plot('sdr-spectrum').first, matching: find.byType(CustomPaint)).first).painter! as SdrSpectrumPainter;
    final spec = box('sdr-spectrum');
    final larger = spec.getTransformTo(null).getMaxScaleOnAxis(); // (than the page's own pixels)
    final rect = MatrixUtils.transformRect(spec.getTransformTo(null), Offset.zero & spec.size);
    final ppm = (spec.size.width - SdrPlot.left - SdrPlot.right) * larger / 80; // px of the glass a MHz

    // held: a marker at the frequency the finger is on; and again, gone
    final on = Offset(rect.left + (SdrPlot.left * larger) + 20 * ppm, rect.center.dy);
    await t.longPressAt(on);
    await r.settle(2);
    expect(painter().marker, isNotNull, reason: '$what $at');
    expect(painter().marker!, closeTo(2442 - 40 + 20, 0.2), reason: '$what $at: the marker under the finger');
    await t.longPressAt(on);
    await r.settle(2);
    expect(painter().marker, isNull, reason: '$what $at');

    // a slow drag: the signal stays under the finger, the Recon tuned as it goes
    r.wire.sent.clear();
    final g = await t.startGesture(rect.center);
    for (var i = 0; i < 24; i++) {
      await g.moveBy(const Offset(5, 0));
      await t.pump(const Duration(milliseconds: 16));
    }
    final want = 2442 - 120 / ppm;
    expect(painter().view.value, closeTo(want, 0.05), reason: '$what $at: the signal under the finger');
    expect(_freqs(), isNotEmpty, reason: '$what $at: tuned as it goes');
    await g.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(_freqs().last, want.round(), reason: '$what $at: where it was let go');
    for (var i = 0; i < 8; i++) {
      await t.pump(const Duration(milliseconds: 500)); // (nothing comes from there: the Recon's own again)
    }
    expect(painter().view.value, isNull, reason: '$what $at');

    // a flick: on at the finger's own speed, which is worked out in the plot's pixels
    final f = await t.startGesture(rect.center, pointer: 31);
    var ms = 0;
    for (var i = 0; i < 8; i++) {
      ms += 16;
      await f.moveBy(const Offset(-16, 0), timeStamp: Duration(milliseconds: ms));
      await t.pump(const Duration(milliseconds: 16));
    }
    await f.up(timeStamp: Duration(milliseconds: ms + 4));
    final lift = painter().view.value!;
    expect(lift, closeTo(2442 + 128 / ppm, 0.05), reason: '$what $at');
    await t.pump(const Duration(milliseconds: 300));
    await t.pump(const Duration(milliseconds: 400));
    // (an ease-out of 600 ms that leaves at the finger's 1000 px a second: a third of that way)
    expect((painter().view.value ?? _freqs().last.toDouble()) - lift, closeTo(1000 * 0.6 / 3 / ppm, 2.5), reason: '$what $at: no faster than the finger');
    for (var i = 0; i < 8; i++) {
      await t.pump(const Duration(milliseconds: 500));
    }

    // two fingers spread: half the span
    r.wire.sent.clear();
    final a = await t.startGesture(rect.center - const Offset(40, 0), pointer: 41), b = await t.startGesture(rect.center + const Offset(40, 0), pointer: 42);
    final apart = 30.0 * larger;
    await a.moveBy(Offset(-apart, 0));
    await b.moveBy(Offset(apart, 0));
    await t.pump();
    await a.up();
    await b.up();
    await t.pump(const Duration(milliseconds: 300));
    expect(r.wire.sent.where((l) => l.startsWith('sdr rate')), ['sdr rate 40'], reason: '$what $at');
    expect(_freqs(), isEmpty, reason: '$what $at: a pinch never tunes');

    // the waterfall dragged up: back through what it showed; LIVE brings the newest
    final wf = box('sdr-waterfall');
    final w = await t.startGesture(MatrixUtils.transformRect(wf.getTransformTo(null), Offset.zero & wf.size).center, pointer: 51);
    for (var i = 0; i < 12; i++) {
      await w.moveBy(const Offset(0, -8));
      await t.pump(const Duration(milliseconds: 16));
    }
    await w.up();
    await r.settle(2);
    final live = r.on(find.text('LIVE')).hitTestable();
    expect(live, findsOneWidget, reason: '$what $at: back in its history');
    await t.tap(live);
    await r.settle(2);
    expect(r.on(find.text('LIVE')), findsNothing, reason: '$what $at');
    expect(t.takeException(), isNull, reason: '$what $at');
  });
}
