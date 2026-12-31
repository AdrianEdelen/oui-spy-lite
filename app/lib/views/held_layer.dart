// A car's radio has a chip ten or twenty times slower than a phone's, and while you drive the map goes on and
// turns at every frame. What lies still on the ground (the wardrive's dots and tracks, the drones' tracks) is
// drawn once, a good way round the view, and then only moved and turned along with the map as one picture.
import 'dart:math' as math;

import 'package:flutter/widgets.dart';
import 'package:flutter_map/flutter_map.dart';
// (the map hands its layers its camera by this: they are given one that holds still)
// ignore: implementation_imports
import 'package:flutter_map/src/map/inherited_model.dart';

import '../data/car_screen.dart' show CarScreen;

/// [child], map layers that lie still on the ground, drawn on a square larger than the view with the map north up,
/// and moved along as it is while the map moves and turns under it. Drawn again when [child] changes, when the
/// zoom does (a dot and a line are as large at every zoom as they were), and when the view comes to the
/// square's edge. On a phone [child] is a layer of the map as any other.
class HeldLayer extends StatefulWidget {
  const HeldLayer({super.key, required this.child, this.on});
  final Widget child;

  /// Held or not whatever the app is on (tests).
  final bool? on;

  /// How far the map goes before it is drawn again (pixels): more is drawn less often, but more each time.
  static const reach = 96.0;

  @override
  State<HeldLayer> createState() => _HeldLayerState();
}

class _HeldLayerState extends State<HeldLayer> {
  MapCamera? _held;

  @override
  Widget build(BuildContext context) {
    if (!(widget.on ?? CarScreen.I.on)) return widget.child;
    final cam = MapCamera.of(context), size = cam.nonRotatedSize;
    final side = (math.sqrt(size.width * size.width + size.height * size.height) + 2 * HeldLayer.reach).ceilToDouble();
    var held = _held, off = Offset.zero;
    if (held != null && held.zoom == cam.zoom && held.crs == cam.crs && held.nonRotatedSize.width == side) {
      off = cam.latLngToScreenOffset(held.center) - size.center(Offset.zero);
    } else {
      held = null;
    }
    if (held == null || off.distanceSquared > HeldLayer.reach * HeldLayer.reach) {
      // At street zoom a car can cross the cache margin in a few frames.
      // Put spare pixels ahead of travel. The visible camera never moves.
      var anchor = cam.center;
      if (held != null && cam.zoom >= 17 && off.distance < side) {
        final mid = size.center(Offset.zero);
        final ahead = cam.screenOffsetToLatLng(mid - off * (HeldLayer.reach * 0.8 / off.distance));
        final shift = cam.latLngToScreenOffset(ahead) - mid;
        if (shift.distanceSquared <= HeldLayer.reach * HeldLayer.reach) anchor = ahead;
      }
      held = _held = MapCamera(crs: cam.crs, center: anchor, zoom: cam.zoom, rotation: 0, nonRotatedSize: Size.square(side), minZoom: cam.minZoom, maxZoom: cam.maxZoom);
      off = anchor == cam.center ? Offset.zero : cam.latLngToScreenOffset(anchor) - size.center(Offset.zero);
    }
    return IgnorePointer(
      child: OverflowBox(
        minWidth: side,
        maxWidth: side,
        minHeight: side,
        maxHeight: side,
        child: Transform(
          alignment: Alignment.center,
          transform: Matrix4.translationValues(off.dx, off.dy, 0)..rotateZ(cam.rotationRad),
          child: RepaintBoundary(
            child: MapInheritedModel(camera: held, controller: MapController.of(context), options: MapOptions.of(context), child: widget.child),
          ),
        ),
      ),
    );
  }
}
