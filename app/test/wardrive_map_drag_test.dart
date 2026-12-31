// The small wardrive map on the scrolling page takes one-finger drags itself: the page
// holds still while a finger is on the map, and scrolls again from outside it.
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart' show mapGrab;

void main() {
  testWidgets('a drag on the in-page map pans the map, not the page', (tester) async {
    final ctl = MapController();
    final scroll = ScrollController();
    await tester.pumpWidget(MaterialApp(
      home: ValueListenableBuilder<int>(
        valueListenable: mapGrab,
        builder: (context, grab, _) => ListView(
          controller: scroll,
          physics: grab > 0 ? const NeverScrollableScrollPhysics() : null,
          children: [
            SizedBox(
              height: 400,
              child: Listener(
                onPointerDown: (_) => mapGrab.value++,
                onPointerUp: (_) => mapGrab.value = (mapGrab.value - 1).clamp(0, 99),
                onPointerCancel: (_) => mapGrab.value = (mapGrab.value - 1).clamp(0, 99),
                child: FlutterMap(
                  mapController: ctl,
                  options: const MapOptions(
                    initialCenter: LatLng(35.6, -82.5),
                    initialZoom: 15,
                    interactionOptions: InteractionOptions(flags: InteractiveFlag.all & ~InteractiveFlag.rotate),
                  ),
                  children: const [],
                ),
              ),
            ),
            const SizedBox(height: 2000),
          ],
        ),
      ),
    ));
    final before = ctl.camera.center;
    await tester.dragFrom(const Offset(400, 200), const Offset(0, -150));
    await tester.pumpAndSettle();
    expect(scroll.offset, 0, reason: 'the page must not scroll under a finger on the map');
    expect(ctl.camera.center == before, isFalse, reason: 'the map pans');
    expect(mapGrab.value, 0);

    await tester.dragFrom(const Offset(400, 500), const Offset(0, -150));
    await tester.pumpAndSettle();
    expect(scroll.offset, greaterThan(0), reason: 'outside the map the page scrolls');
  });
}
