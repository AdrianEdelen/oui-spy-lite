// The car layout on every shape of screen a car or a phone in a mount has: small and large, wide, very wide and upright,
// half of one beside the navigation, with strips at its sides and cut corners, coarse and fine, with large text. On each:
// nothing under a strip, run over or cut short; every key a finger's size at arm's length and touched where it is drawn;
// you in the middle of the map; and the same drive, map and page through all of it, the screen turned or resized as it runs.
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/views/car_view.dart';

import 'car_harness.dart';

/// Pixels, how many of them to a dp, what the car's own strips and corners take of each side, the size of its words.
typedef _Shape = ({String name, double w, double h, double dpr, EdgeInsets cut, double text});

_Shape _s(String name, double w, double h, {double dpr = 1, EdgeInsets cut = EdgeInsets.zero, double text = 1}) => (name: name, w: w, h: h, dpr: dpr, cut: cut, text: text);

final _shapes = [
  _s('800x480', 800, 480),
  _s('1024x600', 1024, 600),
  _s('1280x720', 1280, 720),
  _s('1280x720-fine', 1280, 720, dpr: 1.5),
  _s('1280x800', 1280, 800, dpr: 1.33),
  _s('1920x720', 1920, 720),
  _s('2400x900', 2400, 900, dpr: 1.5),
  _s('1920x1080', 1920, 1080, dpr: 1.5),
  _s('1920x1080-coarse', 1920, 1080),
  _s('half-of-1280', 640, 720),
  _s('half-of-1920', 960, 720),
  _s('768x1024', 768, 1024),
  _s('1080x1920', 1080, 1920, dpr: 2),
  _s('strip-left', 1280, 720, cut: const EdgeInsets.only(left: 96)),
  _s('strips-top-bottom', 1280, 720, cut: const EdgeInsets.only(top: 40, bottom: 72)),
  _s('round', 1280, 720, cut: const EdgeInsets.all(48)),
  _s('phone', 2400, 1080, dpr: 2.625, cut: const EdgeInsets.only(left: 110, bottom: 55)),
  _s('large-text', 1280, 720, text: 1.3),
];

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('every shape of a car\'s screen', (r) async {
    final t = r.t;
    Future<void> shape(_Shape s) async {
      final cut = FakeViewPadding(left: s.cut.left, top: s.cut.top, right: s.cut.right, bottom: s.cut.bottom);
      t.view
        ..devicePixelRatio = s.dpr
        ..physicalSize = Size(s.w, s.h)
        ..padding = cut
        ..viewPadding = cut;
      t.platformDispatcher.textScaleFactorTestValue = s.text;
      await r.settle();
    }

    Rect free(_Shape s) => Rect.fromLTRB(s.cut.left / s.dpr, s.cut.top / s.dpr, (s.w - s.cut.right) / s.dpr, (s.h - s.cut.bottom) / s.dpr);

    // the keys on view: whole, out of every strip, a finger's size, and theirs where a finger goes
    void keys(_Shape s, String page) {
      final room = free(s).inflate(0.5), all = r.on(page == 'menu' ? find.descendant(of: find.byType(CarMenu), matching: find.byType(InkWell)) : find.byType(CarKey));
      if (all.evaluate().isEmpty) r.bad.add('${s.name} $page: no keys');
      for (final e in all.evaluate()) {
        final one = find.byElementPredicate((x) => identical(x, e)), at = t.getRect(one);
        final word = e.widget is CarKey ? (e.widget as CarKey).word : t.widget<Text>(find.descendant(of: one, matching: find.byType(Text)).last).data;
        if (at.bottom <= 0 || at.top >= s.h / s.dpr) continue; // (further down a list)
        if (at.left < room.left || at.right > room.right || at.top < room.top || at.bottom > room.bottom) r.bad.add('${s.name} $page: $word at $at is out of $room');
        if (at.width < 72 || at.height < 48) r.bad.add('${s.name} $page: $word is ${at.width.round()} x ${at.height.round()}');
        if (one.hitTestable().evaluate().isEmpty) r.bad.add('${s.name} $page: a finger on $word does not reach it');
      }
    }

    Future<void> see(_Shape s, String page) async {
      for (final w in r.wrong()) {
        r.bad.add('${s.name} $page: $w');
      }
      keys(s, page);
      await r.picture('shape-$page-${s.name}');
    }

    MapCamera cam() => t.widget<FlutterMap>(r.on(find.byType(FlutterMap)).first).mapController!.camera;
    final w = Wardrive.I, drive = w.currentId;
    final me = LatLng(w.fix!.lat, w.fix!.lon);

    await r.open('DRIVE');
    await r.settle(12);
    final zoom = cam().zoom;
    for (final s in _shapes) {
      await shape(s);
      await see(s, 'drive');
      final map = r.on(find.byType(FlutterMap)).first, box = t.getRect(map);
      final at = t.getTopLeft(map) + cam().latLngToScreenOffset(me) * (box.width / cam().nonRotatedSize.width);
      if ((at - box.center).distance > 3) r.bad.add('${s.name}: you are at $at, not in the middle of $box');
      if ((cam().zoom - zoom).abs() > 0.01) r.bad.add('${s.name}: how close in went from $zoom to ${cam().zoom}');
      if (w.currentId != drive) r.bad.add('${s.name}: another drive');
      // the last key of all, in its corner, opens what it says
      await t.tapAt(t.getRect(r.key('car-menu').hitTestable().first).bottomRight - const Offset(8, 8));
      await r.settle(4);
      if (r.on(find.byType(CarMenu)).evaluate().isEmpty) {
        r.bad.add('${s.name}: MENU did not open');
        continue;
      }
      await see(s, 'menu');
      await r.open('DRIVE');
    }

    // one page open through all of them: the same one, all of it there
    await shape(_shapes.first);
    await r.open('DETECT');
    await r.tap(find.text('Axon body cam'));
    final deep = r.depth;
    for (final s in _shapes) {
      await shape(s);
      await see(s, 'device');
      if (r.depth != deep) r.bad.add('${s.name}: the page went');
    }
    t.view
      ..resetPadding()
      ..resetViewPadding()
      ..devicePixelRatio = 1;
    await r.home();
  });
}
