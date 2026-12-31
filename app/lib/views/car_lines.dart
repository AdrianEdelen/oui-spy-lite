// Lines on a car's map. flutter_map strokes a path, whose outline the drawing engine works out again at every
// picture, and the older one (a radio with Android 9) paints it with the processor into a picture of its own
// first: one drone's flight on the map and a slow radio was down to seven pictures a second. Here a line is cut
// into triangles once, when it or the map's zoom changes, and those any chip draws in no time. Their edges fade out
// over one pixel of the screen: a radio has large ones, where a hard edge stands in steps.
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/widgets.dart';
import 'package:flutter_map/flutter_map.dart';

import '../data/car_screen.dart' show CarScreen;
import 'map_layers.dart' show lineOnMap;

/// [polylines] as a layer of a map: flutter_map's own, on a car's screen [CarLines].
Widget lineLayer(List<Polyline> polylines, {Key? key}) => CarScreen.I.on ? CarLines(key: key, polylines: polylines) : PolylineLayer(key: key, polylines: polylines);

/// Lines with round ends and bends, and dots, gathered into triangles and drawn at one go ([draw]), each over the
/// ones before.
class LineMesh {
  /// For a screen of [dpr] pixels to a point.
  LineMesh(double dpr) : _soft = 0.5 / dpr {
    _keptXy = _keptCol = _keptIx = null;
  }

  // half a pixel: an edge fades out from so far inside it to so far outside
  final double _soft;

  // each corner's place and colour, and the triangles by three corners each; kept from one to the next
  static Float32List? _keptXy;
  static Int32List? _keptCol;
  static Uint16List? _keptIx;
  Float32List _xy = _keptXy ?? Float32List(4096);
  Int32List _col = _keptCol ?? Int32List(2048);
  Uint16List _ix = _keptIx ?? Uint16List(8192);
  var _n = 0, _k = 0;
  final _full = <ui.Vertices>[];

  // the line in hand: how far out from its middle it is whole and where it ends, its colour and the same one gone,
  // and how far round a bend goes in one step (no further than a tenth of a pixel off)
  double _on = 0, _out = 0, _step = 1;
  int _c = 0, _c0 = 0;

  void _pen(double width, Color color) {
    final hw = width / 2;
    _on = math.max(0, hw - _soft);
    _out = _on + 2 * _soft;
    _step = (2 * math.acos(1 - 0.2 * _soft / _out)).clamp(0.2, 1.05);
    // (one thinner than a pixel is as much fainter)
    _c = color.withValues(alpha: color.a * math.min(1, hw / _soft)).toARGB32();
    _c0 = _c & 0x00FFFFFF;
  }

  // the triangles' corners are counted in 16 bits: so many, then the next lot. Before anything is added (up to 80
  // corners); [g], the last row across the line in hand, goes along
  int _room([int g = -1]) {
    var at = g;
    if (_n > 65000) {
      final xy = g < 0 ? null : _xy.sublist(g * 2, g * 2 + 8), col = g < 0 ? null : _col.sublist(g, g + 4);
      _close();
      if (xy != null && col != null) {
        _xy.setRange(0, 8, xy);
        _col.setRange(0, 4, col);
        _n = 4;
        at = 0;
      }
    }
    if (_col.length < _n + 80) {
      _xy = Float32List(_xy.length * 2)..setRange(0, _n * 2, _xy);
      _col = Int32List(_col.length * 2)..setRange(0, _n, _col);
    }
    if (_ix.length < _k + 400) _ix = Uint16List(_ix.length * 2)..setRange(0, _k, _ix);
    return at;
  }

  void _close() {
    if (_k > 0) {
      _full.add(
        ui.Vertices.raw(
          ui.VertexMode.triangles,
          Float32List.sublistView(_xy, 0, _n * 2),
          colors: Int32List.sublistView(_col, 0, _n),
          indices: Uint16List.sublistView(_ix, 0, _k),
        ),
      );
    }
    _n = _k = 0;
  }

  int _corner(double x, double y, int c) {
    _xy[_n * 2] = x;
    _xy[_n * 2 + 1] = y;
    _col[_n] = c;
    return _n++;
  }

  void _tri(int a, int b, int c) {
    _ix[_k++] = a;
    _ix[_k++] = b;
    _ix[_k++] = c;
  }

  // the row of four corners across the line at ([x], [y]), ([mx], [my]) the way across
  int _across(double x, double y, double mx, double my) {
    final g = _corner(x + mx * _out, y + my * _out, _c0);
    _corner(x + mx * _on, y + my * _on, _c);
    _corner(x - mx * _on, y - my * _on, _c);
    _corner(x - mx * _out, y - my * _out, _c0);
    return g;
  }

  // the strip between two of them
  void _strip(int a, int b) {
    for (var j = 0; j < 3; j++) {
      if (j == 1 && _on == 0) continue;
      _tri(a + j, a + j + 1, b + j);
      _tri(b + j, a + j + 1, b + j + 1);
    }
  }

  // what is round about ([x], [y]): from the way ([ux], [uy]) on by [turn]
  void _round(double x, double y, double ux, double uy, double turn) {
    final steps = math.max(1, (turn.abs() / _step).ceil());
    final c = math.cos(turn / steps), s = math.sin(turn / steps);
    final mid = _corner(x, y, _c);
    var a = _corner(x + ux * _on, y + uy * _on, _c), b = _corner(x + ux * _out, y + uy * _out, _c0);
    for (var i = 0; i < steps; i++) {
      final vx = ux * c - uy * s, vy = ux * s + uy * c;
      ux = vx;
      uy = vy;
      final a2 = _corner(x + ux * _on, y + uy * _on, _c), b2 = _corner(x + ux * _out, y + uy * _out, _c0);
      if (_on > 0) {
        _tri(mid, a, a2);
        _tri(a, b, a2);
      }
      _tri(a2, b, b2);
      a = a2;
      b = b2;
    }
  }

  /// The points of [p] (x and y in turn) from the [from]th up to the [to]th joined up, [width] wide: at a slight
  /// bend the strip goes on round it, at a sharp one its outer side is filled round.
  void line(Float32List p, int from, int to, double width, Color color) {
    if (to - from < 1) return;
    _pen(width, color);
    var x = p[from * 2], y = p[from * 2 + 1], dx = 0.0, dy = 0.0, g = -1;
    for (var i = from + 1; i < to; i++) {
      final bx = p[i * 2], by = p[i * 2 + 1];
      final vx = bx - x, vy = by - y, len = math.sqrt(vx * vx + vy * vy);
      if (!(len > 1e-3)) continue;
      final ex = vx / len, ey = vy / len;
      g = _room(g);
      if (g < 0) {
        _round(x, y, -ey, ex, math.pi);
        g = _across(x, y, -ey, ex);
      } else {
        final along = dx * ex + dy * ey;
        if (along > 0.9) {
          final k = 1 / (1 + along);
          final h = _across(x, y, -(dy + ey) * k, (dx + ex) * k);
          _strip(g, h);
          g = h;
        } else {
          _strip(g, _across(x, y, -dy, dx));
          final turn = math.atan2(dx * ey - dy * ex, along);
          turn > 0 ? _round(x, y, dy, -dx, turn) : _round(x, y, -dy, dx, turn);
          g = _across(x, y, -ey, ex);
        }
      }
      x = bx;
      y = by;
      dx = ex;
      dy = ey;
    }
    if (g < 0) {
      _room();
      _round(x, y, 1, 0, 2 * math.pi);
      return;
    }
    g = _room(g);
    _strip(g, _across(x, y, -dy, dx));
    _round(x, y, -dy, dx, -math.pi);
  }

  /// A dot, [width] across.
  void dot(double x, double y, double width, Color color) {
    _pen(width, color);
    _room();
    _round(x, y, 1, 0, 2 * math.pi);
  }

  static final _paint = Paint();

  /// All of it on [canvas]; this one is empty then.
  void draw(Canvas canvas) {
    _close();
    for (final v in _full) {
      canvas.drawVertices(v, BlendMode.dst, _paint);
      v.dispose();
    }
    _full.clear();
    _keptXy = _xy;
    _keptCol = _col;
    _keptIx = _ix;
  }
}

/// Lines on a map as [LineMesh]s: solid, dashed or dotted as flutter_map's layer draws them, those alike over all of
/// their edges. One with an edge that is to be seen through is drawn solid, as it shows on its own edge (as the
/// wardrive's tracks are): where it crosses itself it stays one line.
class CarLines extends StatelessWidget {
  const CarLines({super.key, required this.polylines});
  final List<Polyline> polylines;

  @override
  Widget build(BuildContext context) {
    final cam = MapCamera.of(context);
    return MobileLayerTransformer(
      child: RepaintBoundary(
        child: CustomPaint(size: cam.size, painter: _CarLines(cam, polylines, MediaQuery.devicePixelRatioOf(context))),
      ),
    );
  }
}

class _CarLines extends CustomPainter {
  _CarLines(this.cam, this.lines, this.dpr);
  final MapCamera cam;
  final List<Polyline> lines;
  final double dpr;

  // a line's points on the screen, and those of the stretch of it in hand (kept, grown when too small)
  static var _pts = Float32List(1024), _run = Float32List(256);

  @override
  void paint(Canvas canvas, Size size) {
    final mesh = LineMesh(dpr);
    for (var i = 0, j = 0; i < lines.length; i = j) {
      final like = lines[i].renderHashCode;
      while (j < lines.length && lines[j].renderHashCode == like) {
        j++;
      }
      final l = lines[i], edge = l.borderStrokeWidth;
      if (edge > 0) {
        for (var k = i; k < j; k++) {
          _line(mesh, lines[k], size, l.strokeWidth + edge, l.borderColor);
        }
      }
      final color = edge > 0 && l.color.a < 1 ? Color.alphaBlend(l.color, l.borderColor) : l.color;
      for (var k = i; k < j; k++) {
        _line(mesh, lines[k], size, l.strokeWidth, color);
      }
    }
    mesh.draw(canvas);
  }

  void _line(LineMesh mesh, Polyline l, Size size, double width, Color color) {
    final n = _points(l);
    if (n == 0) return;
    // what can be seen of it: a wide line just off the screen still shows its side
    final view = (Offset.zero & size).inflate(width + 1);
    final parts = l.pattern.segments, dots = l.pattern.spacingFactor;
    if (parts != null) {
      _dashes(mesh, n, view, parts, l.pattern.patternFit, width, color);
    } else if (dots != null) {
      _dots(mesh, n, view, dots * l.strokeWidth, l.pattern.patternFit, width, color);
    } else {
      _solid(mesh, n, view, width, color);
    }
  }

  // [l]'s points on the screen into [_pts]: the first on the side of the world the map is on, each of the others
  // as near as can be to the one before; those within a pixel of the last one put down left out, but for its end
  int _points(Polyline l) {
    final xy = lineOnMap(l, cam.crs.projection), n = xy.length ~/ 2;
    if (n == 0) return 0;
    if (_pts.length < n * 2) _pts = Float32List(n * 2 + 256);
    final s = cam.crs.scale(cam.zoom), o = cam.pixelOrigin, w = cam.size.width / 2;
    // (the projection's own units to pixels: so many to one, from the corner on)
    final (cx, cy) = cam.crs.transform(0, 0, s);
    final (fx, fy) = cam.crs.transform(1e7, 1e7, s);
    final kx = (fx - cx) / 1e7, ky = (fy - cy) / 1e7, world = cam.crs.replicatesWorldLongitude ? s : 0.0;
    var k = 0, lx = 0.0, ly = 0.0, px = w;
    for (var i = 0; i < n; i++) {
      var x = xy[i * 2] * kx + cx - o.dx;
      final y = xy[i * 2 + 1] * ky + cy - o.dy;
      if (world > 0 && (x - px).abs() > world / 2) x -= world * ((x - px) / world).roundToDouble();
      px = x;
      if (k > 0 && i < n - 1 && (x - lx).abs() < 1 && (y - ly).abs() < 1) continue;
      _pts[k * 2] = lx = x;
      _pts[k * 2 + 1] = ly = y;
      k++;
    }
    return k;
  }

  // the part of the last step asked about that is on view ([_seen])
  static var _t0 = 0.0, _t1 = 1.0;

  // whether the step from ([ax], [ay]) to ([bx], [by]) comes within [r], and from where to where ([_t0], [_t1])
  static bool _seen(double ax, double ay, double bx, double by, Rect r) {
    if ((ax < r.left && bx < r.left) || (ax > r.right && bx > r.right) || (ay < r.top && by < r.top) || (ay > r.bottom && by > r.bottom)) return false;
    var t0 = 0.0, t1 = 1.0;
    final dx = bx - ax, dy = by - ay;
    if (dx != 0) {
      final a = (r.left - ax) / dx, b = (r.right - ax) / dx;
      t0 = math.max(t0, math.min(a, b));
      t1 = math.min(t1, math.max(a, b));
    }
    if (dy != 0) {
      final a = (r.top - ay) / dy, b = (r.bottom - ay) / dy;
      t0 = math.max(t0, math.min(a, b));
      t1 = math.min(t1, math.max(a, b));
    }
    _t0 = t0;
    _t1 = t1;
    return t0 <= t1;
  }

  void _solid(LineMesh mesh, int n, Rect view, double width, Color color) {
    if (n == 1) {
      if (view.contains(Offset(_pts[0], _pts[1]))) mesh.dot(_pts[0], _pts[1], width, color);
      return;
    }
    // each stretch of it on view; a step that goes far off is cut off out there
    final far = view.inflate(512);
    var m = 0;
    void end() {
      if (m > 0) mesh.line(_run, 0, m, width, color);
      m = 0;
    }

    for (var i = 1; i < n; i++) {
      final ax = _pts[i * 2 - 2], ay = _pts[i * 2 - 1], bx = _pts[i * 2], by = _pts[i * 2 + 1];
      if (!_seen(ax, ay, bx, by, view)) {
        end();
        continue;
      }
      _seen(ax, ay, bx, by, far);
      final t0 = _t0, t1 = _t1;
      if (t0 > 0) end();
      if (m == 0) _put(m++, ax + (bx - ax) * t0, ay + (by - ay) * t0);
      _put(m++, ax + (bx - ax) * t1, ay + (by - ay) * t1);
      if (t1 < 1) end();
    }
    end();
  }

  static void _put(int i, double x, double y) {
    if (_run.length < i * 2 + 2) _run = Float32List(_run.length * 2)..setRange(0, _run.length, _run);
    _run[i * 2] = x;
    _run[i * 2 + 1] = y;
  }

  double _length(int n) {
    var sum = 0.0;
    for (var i = 1; i < n; i++) {
      final x = _pts[i * 2] - _pts[i * 2 - 2], y = _pts[i * 2 + 1] - _pts[i * 2 - 1];
      sum += math.sqrt(x * x + y * y);
    }
    return sum;
  }

  // [first] of the pattern's [whole] comes once more at the end: how much longer than it is the line is taken to be
  static double _fit(double length, double whole, double first, PatternFit? fit) => switch (fit) {
    PatternFit.scaleUp => ((length / whole).floorToDouble() * whole + first) / length,
    PatternFit.scaleDown => ((length / whole).ceilToDouble() * whole + first) / length,
    _ => 1,
  };

  void _dashes(LineMesh mesh, int n, Rect view, List<double> parts, PatternFit? fit, double width, Color color) {
    final whole = parts.fold(0.0, (a, b) => a + b), length = _length(n);
    if (!(whole > 0) || !(length > 0)) return _solid(mesh, math.min(n, 1), view, width, color);
    final f = _fit(length, whole, parts.first, fit);
    var at = 0, left = parts.first, m = 0; // the part it is in, what is left of it, the points of the dash in hand
    void end() {
      if (m > 0) mesh.line(_run, 0, m, width, color);
      m = 0;
    }

    // on along it by [d], nothing drawn
    void skip(double d) {
      var r = d % whole;
      while (r >= left) {
        r -= left;
        at = (at + 1) % parts.length;
        left = parts[at];
      }
      left -= r;
    }

    for (var i = 1; i < n; i++) {
      final ax = _pts[i * 2 - 2], ay = _pts[i * 2 - 1], bx = _pts[i * 2], by = _pts[i * 2 + 1];
      final d = math.sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay)) * f;
      if (d == 0) continue;
      if (!_seen(ax, ay, bx, by, view)) {
        end();
        skip(d);
        continue;
      }
      var t = _t0;
      final t1 = _t1;
      if (t > 0) {
        end();
        skip(d * t);
      }
      void put() => _put(m++, ax + (bx - ax) * t, ay + (by - ay) * t);
      if (at.isEven && m == 0) put();
      while (left < d * (t1 - t)) {
        t += left / d;
        if (at.isEven) {
          put();
          end();
        }
        at = (at + 1) % parts.length;
        left = parts[at];
        if (at.isEven) put();
      }
      left -= d * (t1 - t);
      t = t1;
      if (at.isEven) put();
      if (t1 < 1) {
        end();
        skip(d * (1 - t1));
      }
    }
    end();
  }

  void _dots(LineMesh mesh, int n, Rect view, double step, PatternFit? fit, double width, Color color) {
    void put(double x, double y) {
      if (view.contains(Offset(x, y))) mesh.dot(x, y, width, color);
    }

    put(_pts[0], _pts[1]);
    final length = _length(n);
    if (!(step > 0) || !(length > 0)) return;
    final f = _fit(length, step, step, fit);
    var left = step;
    for (var i = 1; i < n; i++) {
      final ax = _pts[i * 2 - 2], ay = _pts[i * 2 - 1], bx = _pts[i * 2], by = _pts[i * 2 + 1];
      final d = math.sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay)) * f;
      if (d == 0) continue;
      if (_seen(ax, ay, bx, by, view)) {
        // from the first dot on view
        for (var p = left + math.max(0, ((d * _t0 - left) / step).floorToDouble()) * step; p <= d * _t1; p += step) {
          put(ax + (bx - ax) * p / d, ay + (by - ay) * p / d);
        }
      }
      left = d < left ? left - d : step - (d - left) % step;
    }
    // the last one is where the line ends, unless it is there already
    if (fit != PatternFit.none && left < step * 0.75) put(_pts[n * 2 - 2], _pts[n * 2 - 1]);
  }

  @override
  bool? hitTest(Offset position) => false;

  // (only asked when the layer is built anew: the drones' tracks, the long ones, are then the very same layer)
  @override
  bool shouldRepaint(_CarLines old) => true;
}
