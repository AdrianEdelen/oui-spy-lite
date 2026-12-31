// Where a flagged device's name goes on a map (wd_flag.dart redLabelSpots): beside its own ring, and off
// another mark that lies half over that ring.
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  const here = LatLng(33.12, -112.64);
  final cam = MapCamera(crs: const Epsg3857(), center: here, zoom: 16, rotation: 0, nonRotatedSize: const Size(400, 400));
  const mid = Offset(200, 200), ring = 16.0;

  Rect spot(Keepout k) => redLabelSpots(cam, TextScaler.noScaling, const [(here, 'Axon body cam')], keepout: k).single.rect;

  test('alone it is right of its ring', () {
    final r = spot(Keepout(Offset.zero & cam.nonRotatedSize));
    expect(r.left, greaterThan(mid.dx + ring));
    expect(r.center.dy, closeTo(mid.dy, 1));
  });

  test('its own mark, round its own point, is the one it goes beside', () {
    final k = Keepout(Offset.zero & cam.nonRotatedSize)..marks.add(Rect.fromCircle(center: mid, radius: 22));
    expect(spot(k), spot(Keepout(Offset.zero & cam.nonRotatedSize)));
  });

  test('a drone hovering half over it, from any side: the name lies on neither', () {
    for (final d in const [Offset(20, -7), Offset(-20, 4), Offset(3, 19), Offset(-6, -18), Offset(14, 14), Offset(-14, 14), Offset(14, -14), Offset(-14, -14)]) {
      final drone = Rect.fromCircle(center: mid + d, radius: 22);
      final r = spot(Keepout(Offset.zero & cam.nonRotatedSize)..marks.add(drone));
      expect(r.overlaps(drone), isFalse, reason: 'the drone at $d, the name at $r');
      expect(r.overlaps(Rect.fromCircle(center: mid, radius: ring)), isFalse);
    }
  });

  test('near the edge no word of it is broken: over or under its ring where no side has room for the longest', () {
    const name = 'Hidden Wi-Fi \u00b7 WatchGuard Video cam';
    for (final (x, w, ts) in [
      for (final ts in const [TextScaler.noScaling, TextScaler.linear(1.8)])
        for (final w in const [200.0, 400.0])
          for (var x = 8.0; x <= w - 8; x += 8) (x, w, ts),
    ]) {
      final word = pillBox('WatchGuard', ts).width;
      final view = MapCamera(crs: const Epsg3857(), center: here, zoom: 16, rotation: 0, nonRotatedSize: Size(w, 400));
      final p = view.screenOffsetToLatLng(Offset(x, 200));
      final r = redLabelSpots(view, ts, [(p, name)]).single.rect;
      expect(r.width, greaterThanOrEqualTo(word), reason: '$x of $w, $ts');
      expect(r.left, greaterThanOrEqualTo(0));
      expect(r.right, lessThanOrEqualTo(w));
    }
  });

  test('squeezed in between others near the edge it is drawn smaller, no word of it broken', () {
    const name = 'Hidden Wi-Fi \u00b7 WatchGuard Video cam', ts = TextScaler.noScaling;
    final word = pillBox('WatchGuard', ts).width;
    var small = 0;
    for (var x = 60.0; x <= 200; x += 2) {
      LatLng at(double dx, double dy) => cam.screenOffsetToLatLng(Offset(x + dx, 200 + dy));
      for (final side in const [1, -1]) {
        LatLng near(double dx, double dy) => side == 1 ? at(dx, dy) : cam.screenOffsetToLatLng(Offset(400 - x - dx, 200 + dy));
        final all = redLabelSpots(cam, ts, [(near(0, 0), name), (near(22, -38), 'Nothing here at all'), (near(29, 27), 'BLE device \u00b7 AirTag, separated')]);
        final s = all.where((s) => s.i == 0).firstOrNull;
        if (s == null) continue;
        expect(s.rect.width, greaterThanOrEqualTo(word * s.k - 0.01), reason: '$x');
        expect(s.k, inInclusiveRange(0.7, 1));
        expect((Offset.zero & cam.nonRotatedSize).contains(s.rect.topLeft) && (Offset.zero & cam.nonRotatedSize).contains(s.rect.bottomRight), isTrue, reason: '$x $s');
        if (s.k < 1) small++;
        for (final o in all) {
          if (o.i != 0) expect(o.rect.overlaps(s.rect), isFalse);
        }
      }
    }
    expect(small, greaterThan(4));
  });

  testWidgets('drawn smaller it is all there, in its box', (t) async {
    const name = 'Hidden Wi-Fi \u00b7 WatchGuard Video cam';
    final points = [for (final o in const [Offset(100, 200), Offset(122, 162), Offset(129, 227)]) cam.screenOffsetToLatLng(o)];
    await t.pumpWidget(
      Directionality(
        textDirection: TextDirection.ltr,
        child: Align(
          alignment: Alignment.topLeft,
          child: SizedBox(
            width: 400,
            height: 400,
            child: FlutterMap(
              options: const MapOptions(initialCenter: here, initialZoom: 16),
              children: [
                RedLabels([for (final (i, p) in points.indexed) (point: p, text: const [name, 'Nothing here at all', 'AirTag, separated'][i], onTap: null, color: Colors.red)]),
              ],
            ),
          ),
        ),
      ),
    );
    await t.pump();
    final s = redLabelSpots(cam, TextScaler.noScaling, [(points[0], name), (points[1], 'Nothing here at all'), (points[2], 'AirTag, separated')]).first;
    expect(s.k, lessThan(1));
    final shown = find.textContaining('WatchGuard');
    final box = t.getRect(find.ancestor(of: shown, matching: find.byType(FittedBox)));
    expect(box.width, closeTo(s.rect.width, 0.01));
    expect(box.height, closeTo(s.rect.height, 0.01));
    final words = t.getRect(shown);
    expect(box.inflate(0.01).contains(words.topLeft) && box.inflate(0.01).contains(words.bottomRight), isTrue);
    // each word on one line
    final p = t.renderObject<RenderParagraph>(find.descendant(of: shown, matching: find.byType(RichText)));
    final say = p.text.toPlainText();
    for (final w in say.split(' ')) {
      final from = say.indexOf(w);
      expect(p.getBoxesForSelection(TextSelection(baseOffset: from, extentOffset: from + w.length)).map((b) => b.top.round()).toSet(), hasLength(1), reason: w);
    }
  });

  test('marks all round it: a name is better on the edge of one than not there', () {
    final k = Keepout(Offset.zero & cam.nonRotatedSize);
    for (final d in const [Offset(14, 0), Offset(-14, 0), Offset(0, 14), Offset(0, -14)]) {
      k.marks.add(Rect.fromCircle(center: mid + d, radius: 95));
    }
    expect(redLabelSpots(cam, TextScaler.noScaling, const [(here, 'Axon body cam')], keepout: k), hasLength(1));
  });
}
