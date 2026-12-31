// A mesh radar's cone seen from above (mesh_sensors.dart): its field of view out to its presence
// range, the nearer arc where it reads heart and breathing, and each person it tracks where it says
// they are. The Sensors tab's MESH view draws it with the radar at the bottom facing up; the map draws
// the same cone to scale where the radar is placed (map_view.dart senseCones).
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart' show Polygon, Polyline, StrokePattern;
import 'package:latlong2/latlong.dart' show LatLng;

import '../data/mesh_sensors.dart';
import '../theme.dart';

class SenseConePainter extends CustomPainter {
  const SenseConePainter({required this.fov, required this.range, this.vitals, this.persons = const [], this.present = false, this.labels = false});
  final double fov, range;
  final double? vitals;
  final List<SensePerson> persons;
  final bool present;

  /// The big cone (a sensor's own page): its metres along its right edge, its vitals arc named, and
  /// each person numbered as the list under it numbers them.
  final bool labels;

  static void _text(Canvas c, String s, Offset at, Color color, {double size = 10.5, bool bold = false, double alignX = 0.5}) {
    final tp = TextPainter(
      text: TextSpan(
        text: s,
        style: TextStyle(fontFamily: mono, fontSize: size, color: color, fontWeight: bold ? FontWeight.w700 : FontWeight.w500),
      ),
      textDirection: TextDirection.ltr,
    )..layout();
    tp.paint(c, at - Offset(tp.width * alignX, tp.height / 2));
    tp.dispose();
  }

  @override
  void paint(Canvas canvas, Size s) {
    final half = math.min(fov, 359) / 2 * math.pi / 180;
    // the radar at the bottom middle, its range reaching the top (or the sides, for a wide cone);
    // with labels, room at the sides for them
    final across = half >= math.pi / 2 ? 1.0 : math.sin(half);
    final side = labels ? 34.0 : 8.0;
    final scale = math.min((s.height - (labels ? 18 : 10)) / range, (s.width / 2 - side) / (range * across));
    final o = Offset(s.width / 2, s.height - 6);
    Path sector(double r) {
      final p = Path()..moveTo(o.dx, o.dy);
      p.arcTo(Rect.fromCircle(center: o, radius: r * scale), -math.pi / 2 - half, 2 * half, false);
      return p..close();
    }

    final edge = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.4
      ..color = C.person.withValues(alpha: 0.85);
    canvas.drawPath(sector(range), Paint()..color = C.person.withValues(alpha: present ? 0.13 : 0.05));
    canvas.drawPath(sector(range), edge);
    // a metre at a time, faint
    final ring = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 0.8
      ..color = C.silkLine;
    for (var m = 1.0; m < range; m += 1) {
      canvas.drawArc(Rect.fromCircle(center: o, radius: m * scale), -math.pi / 2 - half, 2 * half, false, ring);
    }
    final v = vitals;
    if (v != null && v > 0 && v < range) {
      canvas.drawArc(
        Rect.fromCircle(center: o, radius: v * scale),
        -math.pi / 2 - half,
        2 * half,
        false,
        Paint()
          ..style = PaintingStyle.stroke
          ..strokeWidth = 1.2
          ..color = C.hot.withValues(alpha: 0.75),
      );
    }
    if (labels) {
      // each metre where its arc meets the cone's right edge, just outside it; the vitals arc
      // named at its left end
      final dir = Offset(math.sin(half), -math.cos(half));
      final out = Offset(math.cos(half), math.sin(half)) * 12; // off the edge, away from the cone
      for (var m = 1.0; m <= range + 1e-6; m += 1) {
        _text(canvas, '${m.round()} m', o + dir * (m * scale) + out, C.silk, alignX: 0);
      }
      if (v != null && v > 0 && v < range) {
        final left = Offset(-math.sin(half), -math.cos(half));
        _text(canvas, 'vitals', o + left * (v * scale) + Offset(-math.cos(half), math.sin(half)) * 10, C.hot, alignX: 1);
      }
    }
    // the radar
    canvas.drawCircle(o, 4.5, Paint()..color = C.bg);
    canvas.drawCircle(o, 3.2, Paint()..color = C.person);
    // its people: x across (+ right), y out from it
    for (final (i, p) in persons.indexed) {
      final at = o + Offset(p.x * scale, -p.y * scale);
      final r = labels ? 10.0 : 6.0;
      canvas.drawCircle(at, r + 1.5, Paint()..color = C.bg);
      canvas.drawCircle(at, r, Paint()..color = p.v.abs() > 0.15 ? C.orange : C.person);
      if (labels) _text(canvas, '${i + 1}', at, C.bg, size: 11.5, bold: true);
    }
  }

  @override
  bool shouldRepaint(SenseConePainter o) =>
      o.fov != fov || o.range != range || o.vitals != vitals || o.present != present || o.labels != labels || o.persons.length != persons.length ||
      [for (var i = 0; i < persons.length; i++) persons[i].x != o.persons[i].x || persons[i].y != o.persons[i].y].any((x) => x);
}

/// Someone a mesh sensor caught, on the maps: a small purple circle with a dark edge, its label
/// beside it (map_view.dart; the user: "a person detection on the map shouldnt be a sasquatch, but
/// a dot", "we want a small circle, with its respective label"). Bigfoot stays theirs in the lists
/// and pages, and a node's pick.
class SensePin extends StatelessWidget {
  const SensePin({super.key, this.size = 12});
  final double size;
  @override
  Widget build(BuildContext context) => Container(
    width: size,
    height: size,
    decoration: BoxDecoration(
      color: C.person,
      shape: BoxShape.circle,
      border: Border.all(color: C.bg, width: 2),
    ),
  );
}

LatLng _out(LatLng at, double deg, double m) {
  final (la, lo) = metresFrom(at.latitude, at.longitude, deg, m);
  return LatLng(la, lo);
}

/// The cone's outline on the map, to scale: from the radar at [at] facing [aim] (degrees from true
/// north), [fov] across, out to [range] metres, each point of its arc exactly that far out
/// ([metresFrom]). A radar not aimed yet (aim null; the AIM page's hint): the whole circle round it, the range it covers
/// somewhere.
List<LatLng> senseConeOutline(LatLng at, double? aim, double fov, double range, {int steps = 96}) {
  if (aim == null || fov >= 359) {
    return [for (var i = 0; i < steps * 2; i++) _out(at, i * 360 / (steps * 2), range)];
  }
  return [at, ...senseArc(at, aim, fov, range, steps: steps)];
}

/// The arc [m] metres out across the cone ([senseConeOutline]'s): where it reads heart and
/// breathing, or a metre's ring.
List<LatLng> senseArc(LatLng at, double aim, double fov, double m, {int steps = 96}) => [
  for (var i = 0; i <= steps; i++) _out(at, aim - fov / 2 + fov * i / steps, m),
];

/// Whether [p] is inside the cone (its whole circle while it is not aimed).
bool inSenseCone(LatLng at, double? aim, double fov, double range, LatLng p) {
  final (d, b) = metresTo(at.latitude, at.longitude, p.latitude, p.longitude);
  if (d > range) return false;
  if (aim == null || fov >= 359) return true;
  return ((b - aim + 540) % 360 - 180).abs() <= fov / 2;
}

/// A placed radar on a map, to scale: once it is aimed, its cone ([senseConeOutline]) and the arc it
/// reads heart and breathing inside, pink as on its own page; [rings] adds a faint arc each metre
/// (the AIM page, place_node_page.dart). Not aimed: nothing but its node's mark (the user: "Unaimed
/// shows only its icon or dot"), save a dashed circle of its reach with [hint] (the AIM page, before
/// a finger has pointed it). [s] null (not heard yet): the MR60BHA2's own, 120° across, 6 m, vitals
/// inside 1.5 m.
(Polygon?, List<Polyline>) senseConeShapes(LatLng at, double? aim, MeshSensor? s, {bool live = false, bool present = false, bool rings = false, bool hint = false}) {
  if (aim == null && !hint) return (null, const <Polyline>[]);
  final fov = s?.fov ?? 120, range = s?.range ?? 6, vr = s == null ? 1.5 : s.vitalsRange;
  final cone = Polygon(
    points: senseConeOutline(at, aim, fov, range),
    color: C.person.withValues(alpha: present ? 0.16 : 0.06),
    borderColor: C.person.withValues(alpha: live ? 0.9 : 0.5),
    borderStrokeWidth: present ? 2 : 1.5,
    pattern: aim == null ? StrokePattern.dashed(segments: const [6, 5]) : const StrokePattern.solid(),
  );
  final lines = <Polyline>[
    if (aim != null && rings)
      for (var m = 1.0; m < range - 1e-6; m += 1) Polyline(points: senseArc(at, aim, fov, m), color: C.person.withValues(alpha: 0.35), strokeWidth: 1),
    if (aim != null && vr != null && vr < range) Polyline(points: senseArc(at, aim, fov, vr), color: C.hot.withValues(alpha: 0.85), strokeWidth: 1.8),
  ];
  return (cone, lines);
}
