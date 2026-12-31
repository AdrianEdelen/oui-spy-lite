// Point to point ranging on the map. The user: "we also need a way to range things in the map.
// bottom of screen point to point ranging". The ruler button, then a tap for A and a tap for B:
// the line between them on the map with its length, and the bar at the foot of the map with the
// distance (metres and feet or miles) and which way B lies from A. A tap after that moves B (A
// stays), so one spot ranges one thing after another; From me puts A on you.
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../theme.dart';
import 'car_lines.dart' show lineLayer;

const _c = C.cyan;

/// The two points a ruler ranges, and whether it is out.
class Ruler {
  bool on = false;
  LatLng? a, b;

  /// A tap on the map: A first, then B; after that B moves (A stays).
  void tap(LatLng p) {
    if (a == null) {
      a = p;
    } else {
      b = p;
    }
  }

  void clear() => a = b = null;

  /// Metres from A to B and B's bearing from A (degrees from true north); null until both are
  /// placed.
  ({double m, double deg})? get range {
    final x = a, y = b;
    if (x == null || y == null) return null;
    return (m: const Distance().as(LengthUnit.Meter, x, y), deg: bearingDeg(x, y));
  }
}

/// [b]'s bearing from [a]: 0 to 360 degrees from true north.
double bearingDeg(LatLng a, LatLng b) => (const Distance().bearing(a, b) + 360) % 360;

/// A bearing's point of the 16-point compass.
String compass16(double deg) =>
    const ['N', 'NNE', 'NE', 'ENE', 'E', 'ESE', 'SE', 'SSE', 'S', 'SSW', 'SW', 'WSW', 'W', 'WNW', 'NW', 'NNW'][((deg % 360) / 22.5 + 0.5).floor() % 16];

/// A range: to the metre under a kilometre, else in kilometres to ten metres.
String fmtRange(double m) => m < 1000 ? '${m.round()} m' : '${(m / 1000).toStringAsFixed(m < 100000 ? 2 : 0)} km';

/// The same in feet under a mile, else miles.
String fmtImperial(double m) => m < 1609.344 ? '${(m * 3.28084).round()} ft' : '${(m / 1609.344).toStringAsFixed(m < 16093.44 ? 2 : 1)} mi';

/// The ruler on a map: the line from A to B, its ends lettered, its length on its middle.
List<Widget> rulerLayers(Ruler r) {
  final a = r.a, b = r.b, rg = r.range;
  if (!r.on || a == null) return const [];
  return [
    if (b != null) lineLayer([Polyline(points: [a, b], color: _c, strokeWidth: 3, borderColor: C.bg, borderStrokeWidth: 1.5)]),
    MarkerLayer(
      rotate: true,
      markers: [
        _end(a, 'A'),
        if (b != null) _end(b, 'B'),
        if (b != null && rg != null)
          Marker(
            point: LatLng((a.latitude + b.latitude) / 2, (a.longitude + b.longitude) / 2),
            width: 140,
            height: 24,
            child: IgnorePointer(
              child: Center(
                child: Container(
                  padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
                  decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.88), borderRadius: BorderRadius.circular(3), border: Border.all(color: _c)),
                  child: Text(fmtRange(rg.m), style: const TextStyle(fontFamily: mono, color: _c, fontSize: 11, fontWeight: FontWeight.w700)),
                ),
              ),
            ),
          ),
      ],
    ),
  ];
}

Marker _end(LatLng p, String l) => Marker(
  point: p,
  width: 24,
  height: 24,
  child: IgnorePointer(
    child: Container(
      alignment: Alignment.center,
      decoration: BoxDecoration(
        shape: BoxShape.circle,
        color: C.bg,
        border: Border.all(color: _c, width: 2),
      ),
      child: Text(l, style: const TextStyle(fontFamily: mono, color: _c, fontSize: 11, fontWeight: FontWeight.w700)),
    ),
  ),
);

/// The bar at the foot of the map while the ruler is out: what the next tap does, the range when
/// there is one, From me (A on you; off with no place for you), Clear, and the way out.
class RulerBar extends StatelessWidget {
  const RulerBar({super.key, required this.ruler, required this.onFromMe, required this.onClear, required this.onClose});
  final Ruler ruler;
  final VoidCallback? onFromMe;
  final VoidCallback onClear, onClose;
  @override
  Widget build(BuildContext context) {
    final rg = ruler.range;
    final next = ruler.a == null ? 'Tap the map for point A' : (ruler.b == null ? 'Tap the map for point B' : 'Tap the map to move B');
    return Container(
      padding: const EdgeInsets.fromLTRB(14, 8, 6, 8),
      decoration: BoxDecoration(
        color: C.bg.withValues(alpha: 0.94),
        borderRadius: BorderRadius.circular(3),
        border: Border.all(color: _c.withValues(alpha: 0.75)),
      ),
      child: Row(
        children: [
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              mainAxisSize: MainAxisSize.min,
              children: [
                Text('POINT TO POINT', style: T.meta.copyWith(color: _c, fontSize: 11, fontWeight: FontWeight.w700, letterSpacing: 0.8)),
                const SizedBox(height: 2),
                if (rg != null) ...[
                  Wrap(
                    spacing: 8,
                    crossAxisAlignment: WrapCrossAlignment.end,
                    children: [
                      Text(fmtRange(rg.m), style: T.title.copyWith(fontSize: 22, color: C.text)),
                      Text(fmtImperial(rg.m), style: T.meta.copyWith(fontSize: 13, color: C.soft)),
                    ],
                  ),
                  Text('${rg.deg.round()}° ${compass16(rg.deg)} from A', style: T.code.copyWith(fontSize: 12.5, color: _c)),
                  const SizedBox(height: 2),
                ],
                Text(next, style: rg == null ? T.row.copyWith(fontSize: 14) : T.meta.copyWith(fontSize: 12)),
              ],
            ),
          ),
          Btn('From me', icon: Ph.navigationArrow, kind: BtnKind.ghost, color: C.me, onTap: onFromMe),
          Btn('', icon: Ph.arrowCounterClockwise, kind: BtnKind.ghost, color: C.text, onTap: ruler.a == null ? null : onClear),
          Btn('', icon: Ph.x, kind: BtnKind.ghost, color: C.silk, onTap: onClose),
        ],
      ),
    );
  }
}
