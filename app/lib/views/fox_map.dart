import 'air_map.dart';
// The hunt on a map (fox_hunt.dart FoxScene): the walk as a line whose colour follows the signal
// (red far off, through amber and lime, to green on top of it: the RSSI colours as one ramp), a
// dot at each second zoomed in close, where it was loudest (green), where it most likely is
// (hot pink, the ring that holds 68 % of where it could be; dashed while rough), and the board's
// sweeps' bearing lines (amber) with where they cross (the pink fox). FIND IT's own map
// ([FoxMap]) and the foxhunt map (fox_hunt_map.dart: the same map, the whole screen, the HEAT
// heatmap under it) draw the same ([foxLayers]). The main MAP tab has no hunt on it.
//
// You, over all of it: on the foxhunt map a big caret the way you face (MeCaret: filled for the
// Recon's heading, a thick outline for the GPS's course), a plain dot with no way known and a line
// on the map of how to give it one ([foxNoWayText]), FOLLOW's lock a faint ring well out; on
// FIND IT's map your icon and its cone, as on every other map.
//
// The walk is drawn by one painter, the wardrive layer's way (wd_map_layer.dart): the points that
// show at the zoom (each 1.5 px or more from the last, worked out once a zoom and kept), laid
// down as triangles with a colour at each corner ([ui.Vertices.raw], one [Canvas.drawVertices]
// for the black edge and one for the line), the colour running smoothly from second to second,
// and a round join at every bend. A thousand seconds of walk pan and zoom as smoothly as ten.
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart' show LatLng;

import '../data/blue_modes.dart' show Board, BoardFamily;
import '../data/desk.dart' show theMachine, thisMachine;
import '../data/fox_hunt.dart';
import '../data/fox_track.dart';
import '../data/model.dart' show distM;
import '../main.dart' show App;
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'fox_app_hunt.dart' show FoxAppHunt;
import 'fox_heat.dart';
import 'map_glide.dart';
import 'map_layers.dart';
import 'map_view.dart' show ArtPin, MapCredit, dashTiles;
import 'shown.dart';
import 'wardrive_view.dart' show mapGrab;
import 'wd_map_layer.dart' show mercator;
import 'you_feed.dart';

/// Where the target most likely is, and where the sweeps cross: hot pink, as every place a
/// detection is put on the maps.
const foxPink = C.hot;

/// How big you are on the foxhunt map (the caret: [MeCaret]), in its 44 px marker: big enough to
/// read which way it points at a glance.
const foxCaretSize = 38.0;

/// The foxhunt map's line while no way is known (no heading from the Recon, no course standing
/// still): how to give it one. A Recon finds its north from a few steps of steady walking (the
/// phone's course, the firmware's); anything else has only the phone's course, while it walks.
String foxNoWayText() => Board.I.family == BoardFamily.recon
    ? 'No direction yet: walk a few steps with the Recon pointing ahead'
    : 'No direction yet: walk, and the arrow points the way you go';

/// Two seconds of the walk this far apart (s) or more are not joined: the board was out of reach,
/// or nothing was heard, between them.
const foxBreakS = 30.0;

/// Zoomed in till the walk's seconds are this far apart on the screen (px), a dot at every one,
/// as big as their spacing lets them be without running into one another (3.4 px across the
/// middle at most).
const foxDotsPx = 7.0;

/// The RSSI colours ([C.rssi]) as one ramp along the walk: red at -92 dBm and under, amber at
/// -80, lime at -67.5, green from -58 up.
Color foxRssiColor(double dbm) {
  const stops = [(-92.0, C.red), (-80.0, C.amber), (-67.5, C.lime), (-58.0, C.green)];
  if (dbm <= stops.first.$1) return stops.first.$2;
  for (var i = 1; i < stops.length; i++) {
    final (d, c) = stops[i];
    if (dbm <= d) return Color.lerp(stops[i - 1].$2, c, (dbm - stops[i - 1].$1) / (d - stops[i - 1].$1))!;
  }
  return stops.last.$2;
}

/// A walk as a map draws it, worked out once for each walk ([_walkOf]): each second in Web
/// Mercator ([mercator]), its signal, where a run of it starts ([foxBreakS]), and the points that
/// show at each zoom ([at]).
class _Walk {
  _Walk(List<FoxPt> pts) : n = pts.length, xy = Float64List(pts.length * 2), dbm = Float64List(pts.length), runStart = Uint8List(pts.length) {
    final steps = <double>[];
    for (var i = 0; i < n; i++) {
      final (x, y) = mercator(pts[i].lat, pts[i].lon);
      xy[2 * i] = x;
      xy[2 * i + 1] = y;
      dbm[i] = pts[i].rssi;
      runStart[i] = i == 0 || pts[i].ts - pts[i - 1].ts >= foxBreakS ? 1 : 0;
      if (runStart[i] == 0) steps.add(math.sqrt(math.pow(x - xy[2 * i - 2], 2) + math.pow(y - xy[2 * i - 1], 2)));
    }
    steps.sort();
    step = steps.isEmpty ? 0 : steps[steps.length ~/ 2];
  }

  final int n;
  final Float64List xy, dbm;
  final Uint8List runStart;

  /// How far apart its seconds usually are (the middle of their steps, Web Mercator).
  late final double step;
  final _at = <int, (Int32List, Float64List)>{};

  /// The points that show at zoom [z]: each 1.5 px or more on from the last at that zoom (a run's
  /// first and last always), each with the loudest of the seconds it stands for, so the walk's
  /// loud spots stay on it however far out.
  (Int32List, Float64List) at(int z) => _at[z] ??= _thin(z);

  (Int32List, Float64List) _thin(int z) {
    final tol = 1.5 / (256 * math.pow(2, z)), tol2 = tol * tol;
    final idx = <int>[], val = <double>[];
    var lx = 0.0, ly = 0.0, pend = -double.infinity;
    for (var i = 0; i < n; i++) {
      final x = xy[2 * i], y = xy[2 * i + 1];
      final v = math.max(pend, dbm[i]);
      final end = i == n - 1 || runStart[i + 1] == 1;
      if (runStart[i] == 1 || end || (x - lx) * (x - lx) + (y - ly) * (y - ly) >= tol2) {
        idx.add(i);
        val.add(v);
        lx = x;
        ly = y;
        pend = -double.infinity;
      } else {
        pend = v;
      }
    }
    return (Int32List.fromList(idx), Float64List.fromList(val));
  }
}

final _walks = Expando<_Walk>();
_Walk _walkOf(List<FoxPt> pts) => _walks[pts] ??= _Walk(pts);

/// Metres to one pixel at [lat] for a map at [scale] (the world's pixels across).
double _mPerPx(double lat, double scale) => math.cos(lat * math.pi / 180) * 2 * math.pi * 6378137 / scale;

/// Triangles to draw, with a colour at each corner: grown as needed, kept from frame to frame.
class _Tris {
  Float32List pos = Float32List(0);
  Int32List col = Int32List(0);
  int n = 0; // corners

  void _room(int more) {
    if ((n + more) * 2 <= pos.length) return;
    final m = math.max((n + more) * 2, pos.length * 2);
    pos = Float32List(m)..setRange(0, n * 2, pos);
    col = Int32List(m ~/ 2)..setRange(0, n, col);
  }

  void tri(double ax, double ay, double bx, double by, double cx, double cy, int ca, int cb, int cc) {
    _room(3);
    final j = n * 2;
    pos[j] = ax;
    pos[j + 1] = ay;
    pos[j + 2] = bx;
    pos[j + 3] = by;
    pos[j + 4] = cx;
    pos[j + 5] = cy;
    col[n] = ca;
    col[n + 1] = cb;
    col[n + 2] = cc;
    n += 3;
  }

  /// A strip [hw] either side of the step from a to b, its colour running from [ca] to [cb].
  void strip(double ax, double ay, double bx, double by, double hw, int ca, int cb) {
    final dx = bx - ax, dy = by - ay;
    final len = math.sqrt(dx * dx + dy * dy);
    if (len < 1e-6) return;
    final nx = -dy / len * hw, ny = dx / len * hw;
    tri(ax + nx, ay + ny, ax - nx, ay - ny, bx + nx, by + ny, ca, ca, cb);
    tri(bx + nx, by + ny, ax - nx, ay - ny, bx - nx, by - ny, cb, ca, cb);
  }

  static const _sides = 10;
  static final _cos = [for (var k = 0; k <= _sides; k++) math.cos(2 * math.pi * k / _sides)];
  static final _sin = [for (var k = 0; k <= _sides; k++) math.sin(2 * math.pi * k / _sides)];

  /// A round spot [r] across the middle at (x, y), in [c].
  void disc(double x, double y, double r, int c) {
    for (var k = 0; k < _sides; k++) {
      tri(x, y, x + r * _cos[k], y + r * _sin[k], x + r * _cos[k + 1], y + r * _sin[k + 1], c, c, c);
    }
  }

  ui.Vertices? vertices({bool colors = true}) =>
      n == 0 ? null : ui.Vertices.raw(ui.VertexMode.triangles, Float32List.sublistView(pos, 0, n * 2), colors: colors ? Int32List.sublistView(col, 0, n) : null);
}

/// The walk and the rings of where the target is, in a flutter_map's children.
class FoxWalkLayer extends StatelessWidget {
  const FoxWalkLayer(this.scene, {super.key});
  final FoxScene scene;

  @override
  Widget build(BuildContext context) {
    final cam = MapCamera.of(context);
    return MobileLayerTransformer(
      child: IgnorePointer(
        child: CustomPaint(size: cam.size, painter: _FoxPainter(cam, scene)),
      ),
    );
  }
}

class _FoxPainter extends CustomPainter {
  _FoxPainter(this.cam, this.scene);
  final MapCamera cam;
  final FoxScene scene;

  // the walk: its black edge's half width and the line's, a second's dot at its biggest and its ring
  static const _edgeHw = 3.0, _lineHw = 1.8, _dotR = 3.4, _dotRing = 1.2;
  static final _edge = _Tris(), _line = _Tris(), _rings = _Tris(), _dots = _Tris();
  static final _plain = Paint();
  static final _bg = C.bg.toARGB32();

  @override
  void paint(Canvas canvas, Size size) {
    final s = cam.crs.scale(cam.zoom);
    final o = cam.pixelOrigin;
    final view = (Offset.zero & cam.size).inflate(8);
    Offset at(double lat, double lon) {
      final (x, y) = mercator(lat, lon);
      return Offset(x * s - o.dx, y * s - o.dy);
    }

    // under the walk: the walk and the spins together, as one best guess when they agree; else
    // where the sweeps' lines cross, then where the walk puts the target
    if (scene.together case final b?) {
      _ring(canvas, view, at(b.lat, b.lon), b.err / _mPerPx(b.lat, s), fill: foxPink.withValues(alpha: 0.13), width: 2, dashed: false);
    } else {
      if (scene.crossing case final c?) {
        _ring(canvas, view, at(c.lat, c.lon), c.err / _mPerPx(c.lat, s), fill: null, width: 1.5, dashed: false);
      }
      if (scene.est.fix case final f?) {
        _ring(canvas, view, at(f.lat, f.lon), f.err / _mPerPx(f.lat, s), fill: foxPink.withValues(alpha: f.rough ? 0.07 : 0.13), width: 2, dashed: f.rough);
      }
    }
    if (scene.pts.isEmpty) return;
    final w = _walkOf(scene.pts);
    final (idx, val) = w.at(cam.zoom.ceil().clamp(0, 24));
    _edge.n = _line.n = _rings.n = _dots.n = 0;
    final xy = w.xy;
    var px = 0.0, py = 0.0, pc = 0;
    for (var k = 0; k < idx.length; k++) {
      final i = idx[k];
      final x = xy[2 * i] * s - o.dx, y = xy[2 * i + 1] * s - o.dy;
      final c = foxRssiColor(val[k]).toARGB32();
      final on = view.contains(Offset(x, y));
      if (k > 0 && w.runStart[i] == 0) {
        // a step with both ends off the same side of the screen is not on it
        final off = (px < view.left && x < view.left) || (px > view.right && x > view.right) || (py < view.top && y < view.top) || (py > view.bottom && y > view.bottom);
        if (!off) {
          _edge.strip(px, py, x, y, _edgeHw, _bg, _bg);
          _line.strip(px, py, x, y, _lineHw, pc, c);
        }
      }
      if (on) {
        _edge.disc(x, y, _edgeHw, _bg);
        _line.disc(x, y, _lineHw, c);
      }
      px = x;
      py = y;
      pc = c;
    }
    // zoomed in till its seconds stand apart: every second a dot of its own colour, ringed black
    // (every ring, then every dot over them: dots that touch read as one band with one edge)
    final apart = w.step * s;
    if (apart >= foxDotsPx) {
      final r = math.min(_dotR, apart * 0.5 - _dotRing - 0.3);
      for (var i = 0; i < w.n; i++) {
        final x = xy[2 * i] * s - o.dx, y = xy[2 * i + 1] * s - o.dy;
        if (!view.contains(Offset(x, y))) continue;
        _rings.disc(x, y, r + _dotRing, _bg);
        _dots.disc(x, y, r, foxRssiColor(w.dbm[i]).toARGB32());
      }
    }
    for (final t in [_edge, _line, _rings, _dots]) {
      final v = t.vertices();
      if (v == null) continue;
      // each corner's own colour (the paint's is not used)
      canvas.drawVertices(v, BlendMode.dst, _plain);
      v.dispose();
    }
  }

  /// A ring [r] px round [c] in [foxPink] (its fill [fill]), dashed when [dashed]; nothing when
  /// it is off the screen, its edge only where the screen shows it.
  static void _ring(Canvas canvas, Rect view, Offset c, double r, {required Color? fill, required double width, required bool dashed}) {
    if (!r.isFinite || r <= 0) return;
    // wholly off the screen, or the screen wholly inside it (only its fill shows)
    final dx = math.max(view.left - c.dx, math.max(0.0, c.dx - view.right)), dy = math.max(view.top - c.dy, math.max(0.0, c.dy - view.bottom));
    if (dx * dx + dy * dy > r * r) return;
    if (fill != null) canvas.drawCircle(c, r, Paint()..color = fill);
    final far = [view.topLeft, view.topRight, view.bottomLeft, view.bottomRight].every((p) => (p - c).distance < r);
    if (far) return;
    final stroke = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = width
      ..color = foxPink;
    if (!dashed) {
      canvas.drawCircle(c, r, stroke);
      return;
    }
    final n = (2 * math.pi * r / 14).floor().clamp(12, 720), step = 2 * math.pi / n;
    final box = Rect.fromCircle(center: c, radius: r), path = Path();
    for (var k = 0; k < n; k++) {
      path.addArc(box, k * step, step * 0.55);
    }
    canvas.drawPath(path, stroke);
  }

  @override
  bool shouldRepaint(_FoxPainter old) => !identical(old.cam, cam) || !identical(old.scene, scene);
}

/// The point [m] metres from (lat, lon) along [brg] degrees true.
LatLng foxDest(double lat, double lon, double brg, double m) {
  const r = 6371000.0;
  final d = m / r, th = brg * math.pi / 180, p1 = lat * math.pi / 180, l1 = lon * math.pi / 180;
  final p2 = math.asin(math.sin(p1) * math.cos(d) + math.cos(p1) * math.sin(d) * math.cos(th));
  final l2 = l1 + math.atan2(math.sin(th) * math.sin(d) * math.cos(p1), math.cos(d) - math.sin(p1) * math.sin(p2));
  return LatLng(p2 * 180 / math.pi, l2 * 180 / math.pi);
}

/// The way to walk after a spin (the user: "So the idea is we spin then walk"): the newest spin's
/// strongest bearing (true), while the hunt runs and the spin is under 15 minutes old; null else.
double? foxGoBearing(FoxScene s) {
  if (s.ended || s.spins.isEmpty) return null;
  final n = s.spins.first;
  return n.agoS < 900 ? n.brg : null;
}

/// The way to walk, drawn from [me] along [brg]: an amber arrow about 110 px long at the map's
/// zoom (its edge dark, flat: no glow), its head two short strokes back from its tip.
List<Polyline> foxGoArrow(LatLng me, double brg, MapCamera cam) {
  final m = 110 / foxPxPerM(cam.zoom, me.latitude);
  final tip = foxDest(me.latitude, me.longitude, brg, m);
  Polyline stroke(List<LatLng> pts) => Polyline(points: pts, color: C.amber, strokeWidth: 3, borderColor: C.bg, borderStrokeWidth: 1.5);
  return [
    stroke([me, tip]),
    stroke([foxDest(tip.latitude, tip.longitude, brg + 155, m * 0.22), tip, foxDest(tip.latitude, tip.longitude, brg - 155, m * 0.22)]),
  ];
}

/// The sweeps' bearing lines (FOXGEO, fox_sweep_panel.dart): each from where it was taken out to
/// past their crossing (400 m at least), the newest the brightest.
List<Polyline> foxBearingLines(FoxScene s) {
  final lines = s.lines;
  final far = math.max(400.0, (s.geo?.estDist ?? 0) * 1.6);
  return [
    for (final (i, l) in lines.indexed)
      Polyline(
        points: [LatLng(l.lat, l.lon), foxDest(l.lat, l.lon, l.brg!, far)],
        color: i == lines.length - 1 ? C.amber : C.amber.withValues(alpha: 0.55),
        strokeWidth: 2.5,
      ),
  ];
}

/// The hunt's marks on a map: where each sweep was taken, where the walk was loudest, and where
/// the target most likely is (the raccoon, the hunted device's picture): the walk and the spins
/// together when they agree ([FoxScene.together]), else where the sweeps' lines cross and where
/// the walk puts it, each its own. [say]: what a tap on one says (a toast).
List<Marker> foxMarks(FoxScene s, {void Function(String words)? say}) {
  Widget tap(String words, Widget child) => GestureDetector(onTap: say == null ? null : () => say(words), child: Center(child: child));
  final both = s.together;
  final peak = s.est.peak, fix = both == null ? s.est.fix : null, cross = both == null ? s.crossing : null;
  return [
    for (final l in s.lines)
      Marker(
        point: LatLng(l.lat, l.lon),
        width: 12,
        height: 12,
        child: Container(decoration: BoxDecoration(color: C.bg, shape: BoxShape.circle, border: Border.all(color: C.amber, width: 3))),
      ),
    if (peak != null)
      Marker(
        point: LatLng(peak.lat, peak.lon),
        width: 24,
        height: 24,
        child: tap(
          'Strongest here: ${peak.rssi.round()} dBm',
          Container(
            width: 22,
            height: 22,
            decoration: BoxDecoration(color: C.bg, shape: BoxShape.circle, border: Border.all(color: C.green, width: 2)),
            child: const Icon(PhF.cellSignalFull, size: 12, color: C.green),
          ),
        ),
      ),
    if (cross != null)
      Marker(
        point: LatLng(cross.lat, cross.lon),
        width: 22,
        height: 22,
        child: tap('Where the sweeps\' lines cross: within ${cross.err.round()} m', const ArtPin(ArtPin.raccoon, foxPink, size: 18)),
      ),
    if (fix != null)
      Marker(
        point: LatLng(fix.lat, fix.lon),
        width: 28,
        height: 28,
        child: tap(
          fix.rough ? 'Roughly here, within ${fix.err.round()} m: walk on round it to narrow it down' : 'Most likely here, within ${fix.err.round()} m',
          ArtPin(ArtPin.raccoon, foxPink, size: 24),
        ),
      ),
    if (both != null)
      Marker(
        key: const ValueKey('foxTogether'),
        point: LatLng(both.lat, both.lon),
        width: 28,
        height: 28,
        child: tap('Most likely here, within ${both.err.round()} m: the walk and the spins together', ArtPin(ArtPin.raccoon, foxPink, size: 24)),
      ),
  ];
}

/// What a map draws of the hunt [s], in its children: the walk and its rings, the sweeps'
/// lines, and the marks ([marks]: [foxMarks] made once already, or made here).
List<Widget> foxLayers(FoxScene s, {List<Marker>? marks, void Function(String words)? say}) => [
  FoxWalkLayer(s),
  if (s.lines.isNotEmpty) lineLayer(foxBearingLines(s)),
  MarkerLayer(rotate: true, markers: marks ?? foxMarks(s, say: say)),
];

/// The box round what [s] puts on a map, and [me] (null with nothing): its south west and its
/// north east corners. Rings count to their edge.
List<LatLng> foxExtent(FoxScene s, {LatLng? me}) {
  double? so, no, we, ea;
  void add(double la, double lo) {
    so = so == null ? la : math.min(so!, la);
    no = no == null ? la : math.max(no!, la);
    we = we == null ? lo : math.min(we!, lo);
    ea = ea == null ? lo : math.max(ea!, lo);
  }

  void ring(double la, double lo, double m) {
    final dLa = m / 110540, dLo = m / (111320 * math.max(0.01, math.cos(la * math.pi / 180)));
    add(la - dLa, lo - dLo);
    add(la + dLa, lo + dLo);
  }

  for (final p in s.pts) {
    add(p.lat, p.lon);
  }
  if (s.est.fix case final f?) ring(f.lat, f.lon, f.err);
  if (s.est.peak case final p?) add(p.lat, p.lon);
  if (s.crossing case final c?) ring(c.lat, c.lon, c.err);
  if (s.together case final b?) ring(b.lat, b.lon, b.err);
  for (final l in s.lines) {
    add(l.lat, l.lon);
  }
  if (me != null) add(me.latitude, me.longitude);
  return so == null ? const [] : [LatLng(so!, we!), LatLng(no!, ea!)];
}

/// The way from (la1, lo1) to (la2, lo2), degrees from north.
double _bearing(double la1, double lo1, double la2, double lo2) {
  final p1 = la1 * math.pi / 180, p2 = la2 * math.pi / 180, dl = (lo2 - lo1) * math.pi / 180;
  final y = math.sin(dl) * math.cos(p2), x = math.cos(p1) * math.sin(p2) - math.sin(p1) * math.cos(p2) * math.cos(dl);
  return (math.atan2(y, x) * 180 / math.pi + 360) % 360;
}

/// What the walk says, in words ([who]: the board, "the Recon"): where it most likely is and how
/// sure, from where you are ([me]); else what it needs.
String foxWords(FoxScene s, {LatLng? me, String who = 'the board'}) {
  final whoCap = who.isEmpty ? who : who[0].toUpperCase() + who.substring(1);
  final e = s.est, f = e.fix;
  final out = <String>[];
  // the way to walk: the newest spin's strongest bearing, the amber arrow from you (spin, then walk)
  final spin = s.ended || s.spins.isEmpty ? null : s.spins.first;
  final go = spin == null
      ? null
      : 'The last spin points ${spin.brg.round().toString().padLeft(3, '0')}° true (${compassOf(spin.brg)}): walk that way${me == null ? ' from where it was taken' : ', the amber arrow from you'}.';
  String from(double lat, double lon, double err) {
    if (me == null) return '';
    final d = distM(me.latitude, me.longitude, lat, lon);
    return d < math.max(5, err / 2) ? ', about where you are' : ', ${fmtDist(d)} ${compassOf(_bearing(me.latitude, me.longitude, lat, lon))} of you';
  }

  if (s.pts.isEmpty) {
    if (go != null) out.add(go);
    out.add(
      s.kept == false
          ? '$whoCap keeps no walk of its own (older firmware): each second it hears the target is put where $thisMachine is. Walk with $theMachine, its location on.'
          : 'Walk with $who: each second it hears the target goes on the map where you were.',
    );
    if (s.nofixS > 0) out.add('$whoCap has had no position for ${s.nofixS} s: give it a GPS fix, or $thisMachine\'s location.');
    return out.join(' ');
  }
  final both = s.together;
  if (both != null) {
    out.add('Most likely within ${both.err.round()} m of the raccoon, the walk and the spins together${from(both.lat, both.lon, both.err)}.');
  } else if (f == null) {
    out.add(switch (e.why.isEmpty ? FoxWhy.few : e.why.first) {
      FoxWhy.flat => 'The signal has hardly changed as you walked: walk further, toward where it gets stronger.',
      FoxWhy.beyond => 'It is further out than you have walked: keep going toward the stronger signal.',
      FoxWhy.loose => 'It could still be almost anywhere round your walk: walk round where it is strongest.',
      _ => 'Walk on: it takes $foxMinSeconds seconds of walk over $foxMinCells spots or more (${foxCellM.round()} m apart) before it can say where.',
    });
  } else {
    final at = from(f.lat, f.lon, f.err);
    if (!f.rough) {
      out.add('Most likely within ${f.err.round()} m of the raccoon$at.');
    } else {
      final how = [
        if (f.why.contains(FoxWhy.straight)) 'Your walk is nearly straight, so it could be either side of it: walk off to one side.',
        if (f.why.contains(FoxWhy.short)) 'Walk further, ${foxShortM.round()} m or more, round where it is strongest.',
        if (f.why.contains(FoxWhy.wide) && !f.why.contains(FoxWhy.straight) && !f.why.contains(FoxWhy.short)) 'Walk a loop round the strongest spot to narrow it down.',
      ];
      out.add('Rough: within ${f.err.round()} m of the raccoon$at.');
      out.addAll(how);
    }
  }
  if (e.peak case final p?) out.add('Strongest ${p.rssi.round()} dBm at the green mark.');
  if (both == null) {
    if (s.crossing case final c?) out.add('The sweeps\' lines cross within ${c.err.round()} m of the small raccoon.');
  }
  if (go != null) out.add(go);
  if (s.nofixS > 0 && s.kept == true) out.add('$whoCap had no position for ${s.nofixS} s of the walk: $thisMachine\'s location fills in what it can.');
  return out.join(' ');
}

/// The hunt's map, you on it: FIND IT's ([height] tall, in its page), and the foxhunt map's
/// ([full]: as much as its page gives it, fox_hunt_map.dart). The strip snug with its top: FOLLOW
/// (the lock on you: zoom and turning stay about you, nothing moves it off you, and only FOLLOW
/// lets go), FIT (the walk, where it is and you all in view; locked, by zooming alone, about you),
/// where it most likely is and where it was loudest (a tap shows it, the lock off), and with
/// [onOpen] FULL, the foxhunt map. Under it, what the walk says in words, and Clear walk. [heat]:
/// the walk's readings as a heatmap under it (fox_heat.dart). While it is on view the board is
/// asked for its walk (FoxHunt.watch) and the phone's location followed.
class FoxMap extends StatefulWidget {
  const FoxMap({super.key, this.hunt, this.height = 340, this.who = 'the board', this.heat = false, this.full = false, this.onOpen, this.only = '', this.onMax, this.hud, this.side});
  final FoxHunt? hunt; // FoxHunt.I unless given (tests)
  final double height;

  /// MAX: the foxhunt map filling the whole screen, its HUD over it (fox_hunt_map.dart).
  final VoidCallback? onMax;

  /// Filling the screen under the page's HUD: nothing of its own round it or over it (no strip,
  /// no line how to give it a way, no words under it), its controls the HUD's through [hud].
  final FoxMapHud? hud;

  /// A car's low, wide screen: what stands in the column beside the map (car_side.dart CarSplit), over
  /// the map's words and Clear walk.
  final List<Widget>? side;

  /// The board in words ("the Recon").
  final String who;

  /// HEAT: the walk's readings as a heatmap under the walk and its marks.
  final bool heat;

  /// The whole of what its page gives it (an Expanded's), not [height] in a page that scrolls.
  final bool full;

  /// FULL: the foxhunt map, the whole screen (none on it there).
  final VoidCallback? onOpen;

  /// The hunt of this MAC alone ('' whatever the hunt is): a hunt about to start draws nothing
  /// of another device's walk meanwhile (fox_hunt_map.dart).
  final String only;
  @override
  State<FoxMap> createState() => _FoxMapState();
}

/// The foxhunt map's own controls while it fills the screen, for the page's HUD (fox_hud.dart):
/// FOLLOW and FIT, where it most likely is and where it was loudest (a tap shows each, as the
/// strip's chips do), and whether no way is known yet ([noWay]: the line how to give it one). The
/// map they act on is attached while it shows; with none they do nothing.
class FoxMapHud extends ChangeNotifier {
  _FoxMapState? _map;

  /// No heading from the Recon and no course while standing, with you on the map.
  final noWay = ValueNotifier<bool>(false);

  /// Locked on you (FOLLOW).
  bool get follow => _FoxMapState.follow;

  /// What the map draws (the hunt's scene).
  FoxScene get scene => _map?._scene ?? FoxScene.none;

  /// The one best guess (the walk and the spins together when they agree, else the walk's), null
  /// with none yet.
  ({double lat, double lon, double err, bool rough})? get fix => _map?._fixOf(scene);

  void toggleFollow() => _map?._toggleFollow();
  void fit() => _map?._fit();
  void showFix() => _map?._showFix();
  void showPeak() => _map?._showPeak();

  void _changed() => notifyListeners();

  @override
  void dispose() {
    noWay.dispose();
    super.dispose();
  }
}

class _FoxMapState extends State<FoxMap> with TickerProviderStateMixin {
  FoxHunt get h => widget.hunt ?? FoxHunt.I;

  /// What it draws: the hunt's scene, or nothing while it is another device's than [FoxMap.only].
  FoxScene get _scene {
    final s = h.scene;
    return widget.only.isEmpty || s.target == widget.only ? s : FoxScene.none;
  }

  final ctl = MapController();
  final _mapKey = GlobalKey(); // the map kept as it is when MAX takes it out of a car's split page and back
  late final MapGlide _glide = MapGlide(this)..addListener(_glideTick);
  late final _you = YouFeed(_glide, onFix: _onFix);

  /// Locked on you: kept while the app runs, on every FIND IT alike; only FOLLOW changes it.
  static bool follow = true;
  bool _ready = false, _framed = false, _holding = false;

  // on view as of the last build, and whether this map has the hunt watched (and your location
  // followed) for it now: only what it took on is let go
  bool _onView = false, _watching = false;

  void _view(bool on) {
    if (!mounted || on == _watching) return;
    _watching = on;
    h.watch(on);
    if (on) {
      _you.start();
    } else {
      _you.stop();
    }
  }

  LatLng? get _me => _glide.pos;
  bool get _locked => follow && _me != null;

  /// The GPS's course while you move (over 0.8 m/s), null standing.
  double? get _course {
    final f = _you.fix;
    return f != null && (f.mps ?? 0) > 0.8 ? f.crs : null;
  }

  /// With no way known (no heading from the Recon, no course while standing): one line on the
  /// map, how to give it one; nothing once there is a way, nor before you are on the map.
  Widget _noWay() => ListenableBuilder(
    listenable: Listenable.merge([ReconHeading.I, _glide]),
    builder: (context, _) {
      if (_me == null || ReconHeading.I.value != null || _course != null) return const SizedBox.shrink();
      return IgnorePointer(
        child: Container(
          key: const ValueKey('foxNoWay'),
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 7),
          decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.88), borderRadius: BorderRadius.circular(3), border: Border.all(color: C.silkLine)),
          // (it wraps: never cut short)
          child: Text(foxNoWayText(), style: T.meta.copyWith(fontSize: 12.5, height: 1.35, color: C.text)),
        ),
      );
    },
  );

  @override
  void initState() {
    super.initState();
    h.addListener(_onHunt);
    widget.hud?._map = this;
    ReconHeading.I.addListener(_hudSync);
  }

  @override
  void didUpdateWidget(FoxMap old) {
    super.didUpdateWidget(old);
    if (!identical(old.hud, widget.hud)) {
      if (identical(old.hud?._map, this)) old.hud?._map = null;
      widget.hud?._map = this;
      _hudSync();
    }
  }

  @override
  void dispose() {
    h.removeListener(_onHunt);
    ReconHeading.I.removeListener(_hudSync);
    if (identical(widget.hud?._map, this)) widget.hud?._map = null;
    if (_watching) {
      h.watch(false);
      _you.stop();
    }
    _glide.dispose();
    super.dispose();
  }

  /// The HUD told whether no way is known (only when that changes).
  void _hudSync() {
    final hud = widget.hud;
    if (hud == null) return;
    final no = _me != null && ReconHeading.I.value == null && _course == null;
    if (hud.noWay.value != no) hud.noWay.value = no;
  }

  /// FOLLOW: the lock on you, on or off.
  void _toggleFollow() {
    setState(() => follow = !follow);
    _glideTick();
    widget.hud?._changed();
  }

  /// The one best guess: the walk and the spins together when they agree, else the walk's.
  ({double lat, double lon, double err, bool rough})? _fixOf(FoxScene s) {
    final both = s.together, fix = s.est.fix;
    return both != null ? (lat: both.lat, lon: both.lon, err: both.err, rough: false) : (fix == null ? null : (lat: fix.lat, lon: fix.lon, err: fix.err, rough: fix.rough));
  }

  /// Where it most likely is, shown; with no fix yet, what the walk says instead.
  void _showFix() {
    final s = _scene, f = _fixOf(s);
    if (f == null) {
      _say(foxWords(s, me: _me, who: widget.who));
    } else {
      _show(LatLng(f.lat, f.lon), f.err);
    }
  }

  /// Where it was loudest, shown.
  void _showPeak() {
    final p = _scene.est.peak;
    if (p != null) _show(LatLng(p.lat, p.lon), 15);
  }

  void _later(VoidCallback f) => WidgetsBinding.instance.addPostFrameCallback((_) {
    if (mounted) f();
  });

  void _onHunt() {
    if (!_framed) _later(_frameOnce);
  }

  /// Your first fix: the lock takes hold on it, and the map frames you with the walk.
  void _onFix(bool first) {
    if (!first || !mounted) return;
    setState(() {});
    _framed = false;
    _later(_frameOnce);
  }

  void _glideTick() {
    final p = _me;
    if (p != null && _locked && _ready && mounted) ctl.move(p, ctl.camera.zoom);
    _hudSync();
  }

  /// Once, when there is something to show: the walk, where it is and you, in view.
  void _frameOnce() {
    if (!_ready || _framed) return;
    if (_scene.isEmpty && _me == null) return;
    _framed = true;
    _fit();
  }

  /// Everything in view: the walk, where it is, the sweeps' lines and you. Locked on you, by
  /// zooming alone, you staying in the middle (the lock holds: only FOLLOW lets go).
  void _fit() {
    if (!_ready) return;
    final me = _me;
    final box = foxExtent(_scene, me: me);
    if (box.isEmpty) return;
    final size = ctl.camera.nonRotatedSize;
    if (_locked && me != null) {
      final (mx, my) = mercator(me.latitude, me.longitude);
      var d = 0.0;
      for (final c in box) {
        final (x, y) = mercator(c.latitude, c.longitude);
        d = math.max(d, math.max((x - mx).abs(), (y - my).abs()));
      }
      // turned, the walk may lie along either side: its farthest either way within the narrower half
      // (under the HUD, clear of its panels at the top and the bottom)
      final half = math.max(40.0, math.min(size.width / 2 - 24, size.height / 2 - (widget.hud != null ? 150 : _stripH + 16)));
      final z = d <= 0 ? 18.0 : (math.log(half / d / 256) / math.ln2).clamp(3.0, 19.0);
      ctl.move(me, z);
      return;
    }
    if (distM(box.first.latitude, box.first.longitude, box.last.latitude, box.last.longitude) < 3) {
      ctl.move(box.first, 18);
      return;
    }
    ctl.fitCamera(CameraFit.bounds(bounds: LatLngBounds(box.first, box.last), padding: _fitPad, maxZoom: 19));
  }

  /// The camera on [p] and the ring [r] m round it; locked on you it stays (FOLLOW lets go).
  void _show(LatLng p, double r) {
    if (_locked) {
      _say('Locked on you: FOLLOW lets go of you to look round');
      return;
    }
    final dLa = r / 110540, dLo = r / (111320 * math.max(0.01, math.cos(p.latitude * math.pi / 180)));
    if (r < 3) {
      ctl.move(p, 18);
      return;
    }
    ctl.fitCamera(
      CameraFit.bounds(
        bounds: LatLngBounds(LatLng(p.latitude - dLa, p.longitude - dLo), LatLng(p.latitude + dLa, p.longitude + dLo)),
        padding: _fitPad,
        maxZoom: 19,
      ),
    );
  }

  /// What a fit keeps clear: the strip at the top, or under the HUD its panels at the top and
  /// the bottom and its column at the right.
  EdgeInsets get _fitPad => widget.hud != null ? const EdgeInsets.fromLTRB(28, 150, 96, 170) : const EdgeInsets.fromLTRB(28, _stripH + 24, 28, 24);

  void _say(String words) {
    if (App.ready) App.I.m.toast(words);
  }

  static const _stripH = 46.0;

  Widget _strip(FoxScene s) {
    // the one best guess: the walk and the spins together when they agree, else the walk's
    final f = _fixOf(s);
    final p = s.est.peak;
    final open = widget.onOpen, max = widget.onMax;
    return mapStrip(key: const ValueKey('foxRow'), flex: open == null && max == null ? const [4, 3, 5, 5] : const [4, 3, 5, 5, 3], [
      mapChip('Follow', follow ? PhF.navigationArrow : Ph.navigationArrow, follow, _toggleFollow, color: C.me),
      mapChip('Fit', Ph.cornersOut, true, _fit, lit: false),
      mapChip(f == null ? 'No fix yet' : (f.rough ? 'Rough' : 'Estimate'), Ph.crosshairSimple, f != null, _showFix, count: f == null ? null : '±${f.err.round()} m', color: foxPink),
      mapChip('Strongest', Ph.cellSignalFull, p != null, _showPeak, count: p == null ? null : '${p.rssi.round()}', color: C.green),
      // the foxhunt map: this one, the whole screen
      if (open != null) mapChip('Full', Ph.arrowsOut, true, open, lit: false),
      // the foxhunt map itself: filling the screen, its HUD over it
      if (max != null) KeyedSubtree(key: const ValueKey('foxMapMax'), child: mapChip('Max', Ph.arrowsOut, true, max, lit: false)),
    ]);
  }

  @override
  Widget build(BuildContext context) {
    // on view: the board asked for its walk, your location followed; hidden, neither
    final shown = pageShown(context);
    if (shown != _onView) {
      _onView = shown;
      _later(() => _view(_onView));
    }
    final s0 = _scene;
    final start = _me ?? (s0.est.fix == null ? (s0.pts.isEmpty ? null : LatLng(s0.pts.last.lat, s0.pts.last.lon)) : LatLng(s0.est.fix!.lat, s0.est.fix!.lon));
    final map = FlutterMap(
      mapController: ctl,
      options: MapOptions(
        cameraConstraint: worldOnly,
        initialCenter: start ?? const LatLng(0, 0),
        initialZoom: start == null ? 3 : 17,
        maxZoom: 21,
        backgroundColor: const Color(0xFF0A0D12),
        // locked on you: it zooms and turns about you, and nothing moves it off you (lockedFlags)
        interactionOptions: InteractionOptions(flags: lockedFlags(_locked)),
        onMapReady: () {
          _ready = true;
          _later(_frameOnce);
          _glideTick();
        },
        onPositionChanged: (cam, gesture) {
          final me = _me;
          if (!gesture || !_locked || me == null || _holding) return;
          _holding = true;
          ctl.move(me, cam.zoom);
          _holding = false;
        },
      ),
      children: [
        dashTiles(), const AircraftLayer(),
        // HEAT's cells under the walk and its marks (fox_heat.dart), then the walk itself
        ListenableBuilder(
          listenable: h,
          builder: (c, _) {
            final s = _scene;
            return Stack(children: [if (widget.heat && (s.pts.isNotEmpty || s.spins.isNotEmpty)) FoxHeatLayer(s), ...foxLayers(s, say: _say)]);
          },
        ),
        // you, gliding between fixes (its own layer: only it redraws each frame), and after a spin
        // the way to walk from you: its strongest bearing
        AnimatedBuilder(
          animation: Listenable.merge([_glide, h]),
          builder: (c, _) {
            final p = _me;
            if (p == null) return const SizedBox.shrink();
            final go = foxGoBearing(_scene);
            // over the heat, the walk and the hunt's marks (the layers before it): never under them
            final me = MarkerLayer(
              rotate: true,
              markers: [
                Marker(
                  point: p,
                  width: 44,
                  height: 44,
                  // the foxhunt map (its own page: [full]): you are the caret, big; FIND IT's: your
                  // icon and its cone, as on every other map
                  child: MeDot(course: _course, locked: _locked, caret: widget.full, size: widget.full ? foxCaretSize : 26),
                ),
              ],
            );
            if (go == null) return me;
            return Stack(children: [lineLayer(foxGoArrow(p, go, MapCamera.of(c)), key: const ValueKey('foxGo')), me]);
          },
        ),
        const MapCredit(),
      ],
    );
    return ListenableBuilder(
      listenable: h,
      builder: (context, _) {
        final s = _scene;
        // under the page's HUD: the map alone (the HUD has its controls and its line), laid out as
        // ever so the map itself is kept as it is when the HUD comes and goes
        final hud = widget.hud != null;
        final mapped = Stack(
          children: [
            Positioned.fill(child: KeyedSubtree(key: _mapKey, child: map)),
            // snug with the top of the map
            if (!hud) Positioned(top: 0, left: 0, right: 0, child: _strip(s)),
            // the foxhunt map with no way known: how to give it one, on the map, over its credit
            if (!hud && widget.full) Positioned(left: 10, right: 10, bottom: MapCredit.height + 6, child: _noWay()),
          ],
        );
        final side = hud ? null : widget.side;
        final words = Padding(
          padding: side != null ? EdgeInsets.zero : EdgeInsets.fromLTRB(18, 8, 18, widget.full ? 4 : 0),
          child: Text(foxWords(s, me: _me, who: widget.who), key: const ValueKey('foxWords'), style: T.meta.copyWith(fontSize: 12.5, height: 1.4, color: s.est.fix != null ? C.text : C.soft)),
        );
        final clear = Padding(
          padding: side != null ? EdgeInsets.zero : EdgeInsets.fromLTRB(16, widget.full ? 4 : 8, 16, 0),
          child: Btn('Clear walk', icon: Ph.eraser, kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => h is FoxAppHunt ? (h as FoxAppHunt).clearWalk() : h.board.foxTrackClear()),
        );
        if (side != null) return CarSplit(side: [...side, words, if (s.pts.isNotEmpty) clear], child: mapped);
        // the foxhunt map: the map takes what the page gives it, its words and Clear walk under it
        if (widget.full) {
          // a short window (a phone held sideways): the map keeps what room there is, its words
          // and Clear walk left out rather than run off the page
          return LayoutBuilder(
            builder: (context, box) {
              final room = !hud && box.maxHeight >= 260;
              return Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Expanded(child: mapped),
                  // (large text on a small phone: they scroll in what leaves the map its room)
                  if (room)
                    ConstrainedBox(
                      constraints: BoxConstraints(maxHeight: box.maxHeight - 140),
                      child: SingleChildScrollView(
                        child: Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [words, if (s.pts.isNotEmpty) clear]),
                      ),
                    ),
                ],
              );
            },
          );
        }
        return Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Container(
              height: widget.height,
              margin: const EdgeInsets.symmetric(horizontal: 16),
              decoration: BoxDecoration(border: Border.all(color: C.silkLine), borderRadius: BorderRadius.circular(3)),
              clipBehavior: Clip.hardEdge,
              // the page holds still while a finger is on the map (it gets the drag and the pinch)
              child: Listener(
                onPointerDown: (_) => mapGrab.value++,
                onPointerUp: (_) => mapGrab.value = (mapGrab.value - 1).clamp(0, 99),
                onPointerCancel: (_) => mapGrab.value = (mapGrab.value - 1).clamp(0, 99),
                child: mapped,
              ),
            ),
            words,
            if (s.pts.isNotEmpty) clear,
          ],
        );
      },
    );
  }
}
