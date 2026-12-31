// The wardrive on a map, drawn by one painter: every device a dot in its color (tens of
// thousands at once, only the ones in view each frame) over the wardrives' tracks. A map
// with everything ever wardriven pans and zooms as smoothly as one with a street's worth,
// and nothing is left off for the sake of speed.
import 'dart:collection' show ListBase;
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart' show listEquals;
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';

import '../data/wardrive.dart';
import '../data/watch.dart' show Watch;
import '../main.dart' show App;
import '../theme.dart';
import 'car_lines.dart' show LineMesh;
import 'map_layers.dart' show KeepAsk, Keepout, LineRuns, ScreenPoints, segHitsRect;
import 'wardrive_view.dart' show wdColor, wdDotRadius;
import 'wd_flag.dart' show wdFlag, wdGoneVer;

/// Web Mercator with the whole world 1 across: flutter_map's EPSG:3857 pixels over its scale,
/// so a point drawn at (x, y) times the map's scale, less its pixel origin, sits on the tiles.
(double, double) mercator(double lat, double lon) {
  const maxLat = 85.0511287798066;
  final la = lat.clamp(-maxLat, maxLat) * math.pi / 180;
  return ((lon + 180) / 360, 0.5 - math.log(math.tan(math.pi / 4 + la / 2)) / (2 * math.pi));
}

/// The dots to draw, ready for the painter: each device's place grouped by its color. Built
/// once each time the devices or the filters change, not each frame.
class WdDots {
  WdDots(Iterable<WdDevice> ds) {
    final groups = <int, List<double>>{};
    for (final d in ds) {
      if (!d.placed) continue;
      final m = _part(d, _rulesNow());
      (groups[m.color] ??= <double>[])
        ..add(m.x)
        ..add(m.y);
      count++;
    }
    _take(groups);
  }

  WdDots._groups(Map<int, List<double>> groups, this.count) {
    _take(groups);
  }

  WdDots._made(Map<int, List<DotRun>> groups, this.count) {
    colors = groups.keys.toList()..sort();
    runs = [for (final c in colors) groups[c]!];
  }

  /// The colours drawn one over another in one fixed order, whatever order the devices come
  /// in. They went in the order each colour was first met, which a device heard again (moved in
  /// the set) changed: as the user drove, whole colours of overlapping dots swapped which one
  /// lay on top, back and forth.
  void _take(Map<int, List<double>> groups) {
    colors = groups.keys.toList()..sort();
    runs = [for (final c in colors) DotRun.cut(groups[c]!)];
  }

  late final List<int> colors;

  /// Each colour's dots, in the order they are drawn.
  late final List<List<DotRun>> runs;
  int count = 0;

  /// Each colour's places in one list.
  @visibleForTesting
  List<List<double>> get pts => [for (final c in runs) [for (final r in c) ...r.xy]];

  static final empty = WdDots(const []);
}

/// Some dots of one colour that came one after another, [most] or fewer: their places (Web Mercator, x and y in
/// turn) and the boxes round each sixteen of them and round them all. One out of sight is passed over without looking
/// at its dots; and where a find changed, its own run is made again and the rest stay: all of them in
/// one list was a third of a megabyte new with every find of a long drive, and the collector went through
/// everything the app holds twice a second for it.
class DotRun {
  DotRun(this.xy) : _boxes = Float64List((xy.length + 2 * _few - 1) ~/ (2 * _few) * 4) {
    for (var k = 0; k < _boxes.length; k += 4) {
      var a = double.infinity, b = double.infinity, c = -double.infinity, d = -double.infinity;
      for (var i = k ~/ 4 * 2 * _few, end = math.min(i + 2 * _few, xy.length); i < end; i += 2) {
        final x = xy[i], y = xy[i + 1];
        if (x < a) a = x;
        if (x > c) c = x;
        if (y < b) b = y;
        if (y > d) d = y;
      }
      _boxes[k] = a;
      _boxes[k + 1] = b;
      _boxes[k + 2] = c;
      _boxes[k + 3] = d;
      if (a < x0) x0 = a;
      if (b < y0) y0 = b;
      if (c > x1) x1 = c;
      if (d > y1) y1 = d;
    }
  }

  static List<DotRun> cut(List<double> xy) => [
    for (var a = 0; a < xy.length; a += 2 * most) DotRun(Float64List.fromList(xy.sublist(a, math.min(a + 2 * most, xy.length)))),
  ];

  static const most = 256, _few = 16;
  final Float64List xy, _boxes;
  double x0 = double.infinity, y0 = double.infinity, x1 = -double.infinity, y1 = -double.infinity;

  /// Whether none of them is in the box from ([a], [b]) to ([c], [d]).
  bool off(double a, double b, double c, double d) => x0 > c || x1 < a || y0 > d || y1 < b;

  /// Whether one whose place is in that box is [on] something, as asked of its place.
  bool any(double a, double b, double c, double d, bool Function(double x, double y) on) {
    if (off(a, b, c, d)) return false;
    for (var k = 0; k < _boxes.length; k += 4) {
      if (_boxes[k] > c || _boxes[k + 2] < a || _boxes[k + 1] > d || _boxes[k + 3] < b) continue;
      for (var i = k ~/ 4 * 2 * _few, end = math.min(i + 2 * _few, xy.length); i < end; i += 2) {
        final x = xy[i], y = xy[i + 1];
        if (x < a || x > c || y < b || y > d) continue;
        if (on(x, y)) return true;
      }
    }
    return false;
  }
}

/// One device's part of a map, worked out once and kept with it ([WdDevice.drawn]) while it holds:
/// the device unchanged since ([WdDevice.tick]), the same watch rules and targets ([rules]).
class _Part {
  _Part(this.tick, this.rules, this.why, this.x, this.y, this.color);
  final int tick;
  final Object rules;

  /// Why it is a detection ([wdFlag]), or null.
  final String? why;

  /// Its place in Web Mercator ([mercator]), and its colour.
  final double x, y;
  final int color;
}

(int, int, int) _rulesNow() {
  try {
    return (Watch.I.ver, App.I.m.targets.length, wdGoneVer);
  } catch (_) {
    return (Watch.I.ver, 0, wdGoneVer); // no app around it (a test)
  }
}

_Part _part(WdDevice d, Object rules) {
  final m = d.drawn;
  if (m is _Part && m.tick == d.tick && m.rules == rules) return m;
  final (x, y) = mercator(d.lat!, d.lon!);
  final p = _Part(d.tick, rules, wdFlag(d), x, y, wdColor(d).toARGB32());
  d.drawn = p;
  return p;
}

/// What a wardrive map draws of [devices] (each placed), worked out each time they change: the
/// detections ([wdFlag]: ringed red and named, whatever the toggles cut), the rest that [keep]
/// keeps, and those as dots. Each device's own part (why it is a detection, its place, its
/// colour) is kept with it while it holds, so a map of every wardrive's devices, tens of
/// thousands of them, works out again only the few just heard: working out all of them each
/// time took a frame's time, and the map's glide stuttered with it.
({List<WdDevice> shown, List<(WdDevice, String)> flagged, WdDots dots}) wdDrawn(Iterable<WdDevice> devices, bool Function(WdDevice d) keep) {
  final rules = _rulesNow();
  final shown = <WdDevice>[];
  final flagged = <(WdDevice, String)>[];
  final groups = <int, List<double>>{};
  for (final d in devices) {
    if (!d.placed) continue;
    final m = _part(d, rules);
    if (m.why case final why?) {
      flagged.add((d, why));
    } else if (keep(d)) {
      shown.add(d);
      (groups[m.color] ??= <double>[])
        ..add(m.x)
        ..add(m.y);
    }
  }
  return (shown: shown, flagged: flagged, dots: WdDots._groups(groups, shown.length));
}

/// [wdDrawn] of a map's whole set of devices, kept in the set's runs ([WdMapSet.runs]) while they hold: the few
/// just heard are worked out again with the rest of their runs, the others are as they were, nothing copied. Going
/// through every device each time was a hundredth of a second on a phone with tens of thousands of them, and a stop
/// of a tenth on the chip of a car's radio, twice a second. Heard again and nothing about them drawn otherwise:
/// the very same [WdDots], and the map need not draw them anew.
class WdDrawing {
  List<int>? _of; // the set's runs these are of
  Object? _kept;
  (int, int, int)? _rules;
  var _targets = <String>{};
  final _runs = <_DrawnRun>[];
  WdDots _dots = WdDots.empty;

  /// What is drawn of [set] (null: nothing): the devices [keep] keeps, [kept] telling one such rule from another.
  ({List<WdDevice> shown, List<(WdDevice, String)> flagged, WdDots dots}) of(WdMapSet? set, bool Function(WdDevice d) keep, Object? kept) {
    final rules = _rulesNow(), runs = set?.runs ?? const <int>[], all = set?.devices ?? const <WdDevice>[];
    if (!identical(runs, _of) || kept != _kept || rules.$1 != _rules?.$1 || rules.$3 != _rules?.$3) {
      _runs.clear();
      _targets = {};
    }
    // a target come or gone: only the devices with its address are read again
    if (_runs.isEmpty || rules != _rules) {
      final now = _targetsNow();
      if (set != null) {
        for (final mac in now.difference(_targets).followedBy(_targets.difference(now))) {
          for (final i in set.placesOf(mac)) {
            all[i].drawn = null;
            final r = i ~/ WdMapSet.runN;
            if (r < _runs.length) _runs[r].ver = -1;
          }
        }
      }
      _targets = now;
    }
    _of = runs;
    _kept = kept;
    _rules = rules;
    for (var r = 0; r < runs.length; r++) {
      if (r == _runs.length) {
        _runs.add(_DrawnRun());
      } else if (_runs[r].ver == runs[r]) {
        continue;
      }
      final a = r * WdMapSet.runN;
      _runs[r].take(all, a, math.min(a + WdMapSet.runN, all.length), keep, (rules.$1, 0, rules.$3));
      _runs[r].ver = runs[r];
    }
    var n = 0;
    final by = <int, List<DotRun>>{};
    for (final r in _runs) {
      n += r.shown.length;
      r.groups.forEach((c, l) => (by[c] ??= []).add(l));
    }
    final dots = WdDots._made(by, n);
    if (!_same(dots, _dots)) _dots = dots;
    return (shown: _VisibleRuns(_runs), flagged: [for (final r in _runs) ...r.flagged], dots: _dots);
  }

  static bool _same(WdDots a, WdDots b) {
    if (a.count != b.count || !listEquals(a.colors, b.colors)) return false;
    for (var c = 0; c < a.runs.length; c++) {
      if (!listEquals(a.runs[c], b.runs[c])) return false;
    }
    return true;
  }

  static Set<String> _targetsNow() {
    try {
      return App.I.m.targets.keys.toSet();
    } catch (_) {
      return {}; // no app around it (a test)
    }
  }
}

/// One run of a [WdDrawing].
class _DrawnRun {
  Rect bounds = Rect.zero;
  int ver = -1; // as the set's run was
  List<WdDevice> shown = const [];
  List<(WdDevice, String)> flagged = const [];
  Map<int, DotRun> groups = const {};

  void take(List<WdDevice> all, int a, int b, bool Function(WdDevice d) keep, (int, int, int) rules) {
    final by = <int, List<double>>{};
    shown = [];
    flagged = [];
    for (var i = a; i < b; i++) {
      final d = all[i];
      if (!d.placed) continue;
      final m = _part(d, rules);
      if (m.why case final why?) {
        flagged.add((d, why));
      } else if (keep(d)) {
        final point = Offset(d.lon!, d.lat!);
        bounds = shown.isEmpty ? Rect.fromPoints(point, point) : bounds.expandToInclude(Rect.fromPoints(point, point));
        shown.add(d);
        (by[m.color] ??= <double>[])
          ..add(m.x)
          ..add(m.y);
      }
    }
    final had = groups;
    groups = {
      for (final MapEntry(:key, :value) in by.entries)
        key: switch (had[key]) {
          final r? when listEquals<double>(r.xy, value) => r,
          _ => DotRun(Float64List.fromList(value)),
        },
    };
  }
}

// Capture bounds with each list. A later update replaces only the changed runs.
class _VisibleRuns extends _Joined<WdDevice> {
  _VisibleRuns(List<_DrawnRun> runs)
      : bounds = [for (final r in runs) if (r.shown.isNotEmpty) r.bounds],
        super(runs.map((r) => r.shown));
  final List<Rect> bounds;
}

// Preserve newest-first priority and inclusive edges, even for single-point runs.
Iterable<WdDevice> wdVisibleNames(List<WdDevice> devices, double west, double south, double east, double north) sync* {
  final indexed = devices is _VisibleRuns ? devices : null;
  for (var r = (indexed?._parts.length ?? 1) - 1; r >= 0; r--) {
    if (indexed != null) {
      final b = indexed.bounds[r];
      if (b.right < west || b.left > east || b.bottom < south || b.top > north) continue;
    }
    final part = indexed == null ? devices : indexed._parts[r];
    for (var i = part.length - 1; i >= 0; i--) {
      final d = part[i], lat = d.lat!, lon = d.lon!;
      if (lon >= west && lon <= east && lat >= south && lat <= north) yield d;
    }
  }
}

/// Lists one after another read as one, nothing copied.
class _Joined<E> extends ListBase<E> {
  _Joined(Iterable<List<E>> parts) {
    for (final p in parts) {
      if (p.isEmpty) continue;
      _parts.add(p);
      _at.add(_n);
      _n += p.length;
    }
  }
  final _parts = <List<E>>[];
  final _at = <int>[]; // where each of them starts
  var _n = 0;

  @override
  int get length => _n;
  @override
  set length(int _) => throw UnsupportedError('as it is');
  @override
  void operator []=(int _, E _) => throw UnsupportedError('as it is');
  @override
  E operator [](int i) {
    RangeError.checkValidIndex(i, this, null, _n);
    var a = 0, b = _parts.length - 1;
    while (a < b) {
      final m = (a + b + 1) >> 1;
      _at[m] <= i ? a = m : b = m - 1;
    }
    return _parts[a][i - _at[a]];
  }

  @override
  Iterator<E> get iterator => _parts.expand((p) => p).iterator;
}

/// A track's points, projected once.
final _trackXY = Expando<Float64List>();
// Each thinned track has its own immutable coordinate array.
final _paintRuns = Expando<LineRuns>();

Float64List _project(Float64List latlon) {
  final out = Float64List(latlon.length);
  for (var i = 0; i < latlon.length; i += 2) {
    final (x, y) = mercator(latlon[i], latlon[i + 1]);
    out[i] = x;
    out[i + 1] = y;
  }
  return out;
}

/// The live trail's points, projected as it grows.
class _LiveXY {
  List<WdFix>? src;
  final xy = <double>[];
  var runs = LineRuns(); // (what the names keep off)
  void sync(List<WdFix> l) {
    if (!identical(l, src) || xy.length > l.length * 2) {
      src = l;
      xy.clear();
      runs = LineRuns();
    }
    for (var i = xy.length ~/ 2; i < l.length; i++) {
      final (x, y) = mercator(l[i].lat, l[i].lon);
      xy
        ..add(x)
        ..add(y);
    }
  }
}

final _live = _LiveXY();

/// The wardrive layer as what the names on a map keep off (map_layers.dart MapKeep.more): its
/// dots in view (each at its size at this zoom) and its tracks' lines, the live trail's too. Asked
/// about where a name may go ([KeepAsk]), not put on the screen whole at every frame.
void Function(ScreenPoints on, Keepout k) wdKeep(WdDots dots, List<WdTrack> tracks, List<WdFix>? trail) => (on, k) {
  if (dots.count > 0) k.ask(_DotsAsk(on, dots, k.view));
  if (tracks.isNotEmpty || trail != null) k.ask(_TracksAsk(on, tracks, trail));
};

class _DotsAsk implements KeepAsk {
  _DotsAsk(this.on, WdDots dots, Rect view) : r = wdDotRadius(on.cam.zoom) {
    final (a, b, c, d) = on.mercatorBox(view.inflate(16));
    for (final runs in dots.runs) {
      for (final run in runs) {
        if (!run.off(a, b, c, d)) _near.add(run);
      }
    }
  }
  final ScreenPoints on;
  final double r;
  final _near = <DotRun>[]; // those with a dot that may be in view

  @override
  bool hits(Rect box, Offset? own) {
    final (a, b, c, d) = on.mercatorBox(box.inflate(r));
    bool hit(double x, double y) {
      final dot = Rect.fromCircle(center: on.mercator(x, y), radius: r);
      return dot.overlaps(box) && !(own != null && dot.contains(own));
    }

    for (final run in _near) {
      if (run.any(a, b, c, d, hit)) return true;
    }
    return false;
  }

  // (a crowd of dots past a few thousand in view is left out: no name could keep off them all)
  @override
  void into(Keepout k) {
    final view = k.view.inflate(16);
    var n = 0;
    for (final run in _near) {
      for (var i = 0; i + 1 < run.xy.length; i += 2) {
        final p = on.mercator(run.xy[i], run.xy[i + 1]);
        if (!view.contains(p)) continue;
        k.dots.add(Rect.fromCircle(center: p, radius: r));
        if (++n == 4000) return;
      }
    }
  }
}

final _runsOf = Expando<LineRuns>();

class _TracksAsk implements KeepAsk {
  _TracksAsk(this.on, List<WdTrack> tracks, List<WdFix>? trail) {
    for (final t in tracks) {
      final xy = _trackXY[t] ??= _project(t.pts);
      _lines.add((xy, _trackBox[t] ??= _Box.of(xy), _runsOf[t] ??= LineRuns()..sync(xy)));
    }
    if (trail != null) {
      _live.sync(trail);
      _lines.add((_live.xy, null, _live.runs..sync(_live.xy)));
    }
  }
  final ScreenPoints on;
  final _lines = <(List<double>, _Box?, LineRuns)>[];

  @override
  bool hits(Rect r, Offset? own) {
    final q = r.inflate(Keepout.lineClear), near = on.mercatorBox(q);
    final (x0, y0, x1, y1) = near;
    for (final (xy, b, runs) in _lines) {
      if (b != null && (b.minX > x1 || b.maxX < x0 || b.minY > y1 || b.maxY < y0)) continue;
      if (runs.any(xy, near, (ax, ay, bx, by) => segHitsRect(on.mercator(ax, ay), on.mercator(bx, by), q))) return true;
    }
    return false;
  }

  @override
  void into(Keepout k) {
    final (x0, y0, x1, y1) = on.mercatorBox(k.view.inflate(16));
    for (final (xy, b, _) in _lines) {
      if (b != null && (b.minX > x1 || b.maxX < x0 || b.minY > y1 || b.maxY < y0)) continue;
      Offset? prev;
      for (var i = 0; i + 1 < xy.length; i += 2) {
        final p = on.mercator(xy[i], xy[i + 1]);
        if (prev != null && i + 3 < xy.length && (p - prev).distanceSquared < 4) continue;
        if (prev != null) k.lines.add(prev, p);
        prev = p;
      }
    }
  }
}

/// Dots and tracks on a flutter_map, in its layers. [tracks] (the saved ones) and [live]
/// (the running wardrive's trail) draw in [trackColor] under the dots.
class WdLayer extends StatelessWidget {
  const WdLayer({super.key, required this.dots, this.tracks = const [], this.live, this.trackColor});
  final WdDots dots;
  final List<WdTrack> tracks;
  final List<WdFix>? live;
  final Color? trackColor;

  @override
  Widget build(BuildContext context) {
    final cam = MapCamera.of(context);
    final l = live;
    if (l != null) _live.sync(l);
    return MobileLayerTransformer(
      child: CustomPaint(
        size: cam.size,
        isComplex: true,
        painter: _WdPainter(cam, dots, tracks, l == null ? null : _live.xy, l?.length ?? 0, trackColor ?? C.me, MediaQuery.devicePixelRatioOf(context)),
      ),
    );
  }
}

/// A track's extent in Web Mercator, worked out once: a track nowhere near the screen is
/// passed over without looking at its points.
class _Box {
  _Box(this.minX, this.minY, this.maxX, this.maxY);
  final double minX, minY, maxX, maxY;

  static _Box of(Float64List xy) {
    var a = double.infinity, b = double.infinity, c = -double.infinity, d = -double.infinity;
    for (var i = 0; i < xy.length; i += 2) {
      final x = xy[i], y = xy[i + 1];
      if (x < a) a = x;
      if (x > c) c = x;
      if (y < b) b = y;
      if (y > d) d = y;
    }
    return _Box(a, b, c, d);
  }
}

final _trackBox = Expando<_Box>();

/// A track as drawn at each zoom ([_thin]): worked out the first time it is seen there.
final _trackAt = Expando<Map<int, Float64List>>();

/// [xy] (Web Mercator) with only the points that move the line by half a pixel or more at
/// zoom [z] (Douglas and Peucker's way): a straight road comes down to its two ends, a bend
/// keeps the few that draw it. What a drive looks like is unchanged; the points to draw are
/// a few in a hundred of the GPS's.
Float64List _thin(Float64List xy, int z) {
  final n = xy.length ~/ 2;
  if (n <= 2) return xy;
  final tol = 0.5 / (256 * math.pow(2, z));
  final tol2 = tol * tol;
  final keep = Uint8List(n)
    ..[0] = 1
    ..[n - 1] = 1;
  final stack = <int>[0, n - 1];
  while (stack.isNotEmpty) {
    final b = stack.removeLast(), a = stack.removeLast();
    final ax = xy[a * 2], ay = xy[a * 2 + 1];
    final dx = xy[b * 2] - ax, dy = xy[b * 2 + 1] - ay;
    final len2 = dx * dx + dy * dy;
    var best = -1.0;
    var at = -1;
    for (var i = a + 1; i < b; i++) {
      final px = xy[i * 2] - ax, py = xy[i * 2 + 1] - ay;
      var qx = px, qy = py;
      if (len2 > 0) {
        final t = ((px * dx + py * dy) / len2).clamp(0.0, 1.0);
        qx = px - t * dx;
        qy = py - t * dy;
      }
      final d2 = qx * qx + qy * qy;
      if (d2 > best) {
        best = d2;
        at = i;
      }
    }
    if (best > tol2 && at > 0) {
      keep[at] = 1;
      stack
        ..add(a)
        ..add(at)
        ..add(at)
        ..add(b);
    }
  }
  var k = 0;
  for (final v in keep) {
    k += v;
  }
  final out = Float64List(k * 2);
  var j = 0;
  for (var i = 0; i < n; i++) {
    if (keep[i] == 0) continue;
    out[j++] = xy[i * 2];
    out[j++] = xy[i * 2 + 1];
  }
  return out;
}

/// Round stamps at one size: the ring (the map's black, [r] + 1 across the middle) and each
/// colour's fill ([r], at [alpha]), each in a square of its own, drawn once for that size and
/// kept (the last few sizes): the dots' (the ring round each, 85 % fills) and the tracks'
/// bends (the edge's half width and the line's, solid). Their edges are soft over one pixel of
/// the screen, as a dot drawn on the map itself is.
class _Sheet {
  _Sheet._(this.image, this.cell);
  final ui.Image image;

  /// A stamp's square, in pixels of the sheet (the screen's).
  final double cell;

  static final _kept = <String, _Sheet>{};

  static _Sheet get(double r, double dpr, List<int> colors, {double alpha = 0.85}) {
    final key = '$r $dpr $alpha ${colors.join(',')}';
    final had = _kept.remove(key);
    if (had != null) return _kept[key] = had;
    final cell = ((r + 1) * 2 * dpr).ceilToDouble() + 2;
    final rec = ui.PictureRecorder();
    final cv = Canvas(rec);
    void disc(double cx, double rad, Color col) {
      final c = Offset(cx, cell / 2);
      final out = rad + 0.5;
      cv.drawCircle(
        c,
        out,
        Paint()..shader = ui.Gradient.radial(c, out, [col, col, col.withValues(alpha: 0)], [0, (rad - 0.5) / out, 1]),
      );
    }

    disc(cell / 2, (r + 1) * dpr, C.bg);
    for (var g = 0; g < colors.length; g++) {
      disc((g + 1) * cell + cell / 2, r * dpr, Color(colors[g]).withValues(alpha: alpha));
    }
    final img = rec.endRecording().toImageSync(((colors.length + 1) * cell).toInt(), cell.toInt());
    while (_kept.length >= 10) {
      _kept.remove(_kept.keys.first)!.image.dispose();
    }
    return _kept[key] = _Sheet._(img, cell);
  }
}

// How it draws, and why. A dot drawn as a round point is a circle the GPU's triangles are cut
// for again on every frame, twice (the ring, then the fill), and a track drawn as points
// joined up is a separate line for each step of it. With WD ALL's worth (50,000 devices, 40
// drives) zoomed from a city to a street and back, every frame took 12 to 44 ms to draw on a
// Mac's GPU, none under 8, and a phone's is several times slower: the map lagged. Now each
// dot is a stamp off a small sheet drawn once ([_Sheet]); dots in the same small square
// (half a dot across) are drawn once, the one on top, the others being under it. A track is
// its points that show at this zoom ([_thin]), laid down as straight strips (the edge's,
// then the line's) with a round stamp at every bend and end: the same round-cornered line a
// stroked path is, without the GPU working the path's outline out again each frame (that
// alone was 3 to 12 ms a frame on the Mac).
class _WdPainter extends CustomPainter {
  _WdPainter(this.cam, this.dots, this.tracks, this.live, this.liveLen, this.trackColor, this.dpr);
  final MapCamera cam;
  final WdDots dots;
  final List<WdTrack> tracks;
  final List<double>? live;
  final int liveLen;
  final Color trackColor;
  final double dpr;

  static final _stamp = Paint()..filterQuality = FilterQuality.low;
  static final _edgePaint = Paint()..color = C.bg;

  // the tracks: the edge's half width and the line's
  static const _edgeHw = 2.5, _lineHw = 1.5;

  // kept from frame to frame, grown when too small
  static Float32List _xs = Float32List(0), _ys = Float32List(0), _xf = Float32List(0), _ringR = Float32List(0), _fillR = Float32List(0);
  static Int32List _cells = Int32List(0), _grid = Int32List(0);
  static Uint16List _grp = Uint16List(0);
  static Float32List _tp = Float32List(0), _ev = Float32List(0), _lv = Float32List(0), _txf = Float32List(0), _tre = Float32List(0), _trl = Float32List(0);
  static Int32List _tsAt = Int32List(0);

  static Float32List _grow(Float32List b, int n) => b.length >= n ? b : (Float32List(math.max(n, b.length * 2))..setRange(0, b.length, b));
  static Int32List _growI(Int32List b, int n) => b.length >= n ? b : (Int32List(math.max(n, b.length * 2))..setRange(0, b.length, b));

  @override
  void paint(Canvas canvas, Size size) {
    final s = cam.crs.scale(cam.zoom);
    final o = cam.pixelOrigin;
    final view = Offset.zero & cam.size;
    _paintTracks(canvas, s, o, view);
    _paintDots(canvas, s, o, view);
  }

  void _paintTracks(Canvas canvas, double s, Offset o, Rect view) {
    // the points to draw, in stretches (a track's run on the screen): [_tp] their places,
    // [_tsAt] where each stretch starts
    var np = 0, ns = 0;
    void put(double x, double y) {
      _tp = _grow(_tp, np * 2 + 2);
      _tp[np * 2] = x;
      _tp[np * 2 + 1] = y;
      np++;
    }

    // a line just off the screen still shows its edge
    final v = view.inflate(4);
    void add(List<double> xy, int n) {
      if (n < 2) return;
      final runs = n < 64 ? null : identical(xy, _live.xy)
          ? (_live.runs..sync(xy))
          : (_paintRuns[xy] ??= LineRuns()..sync(xy));
      final left = (o.dx + v.left) / s, right = (o.dx + v.right) / s;
      final top = (o.dy + v.top) / s, bottom = (o.dy + v.bottom) / s;
      var open = false; // a stretch on the screen is being put down
      var lx = 0.0, ly = 0.0; // the last point put down
      var px = xy[0] * s - o.dx, py = xy[1] * s - o.dy; // the one before this
      for (var i = 1; i < n; i++) {
        if (runs != null && (i-1) % LineRuns.run == 0 && runs.outside(i-1, left, top, right, bottom)) {
          i = math.min(n-1, i-1+LineRuns.run);
          px = xy[2*i] * s - o.dx;
          py = xy[2*i+1] * s - o.dy;
          open = false;
          continue;
        }
        final x = xy[i * 2] * s - o.dx, y = xy[i * 2 + 1] * s - o.dy;
        // a step with both ends off the same side of the screen is not on it
        final off = (px < v.left && x < v.left) || (px > v.right && x > v.right) || (py < v.top && y < v.top) || (py > v.bottom && y > v.bottom);
        if (off) {
          open = false;
        } else {
          if (!open) {
            _tsAt = _growI(_tsAt, ns + 1);
            _tsAt[ns++] = np;
            put(px, py);
            lx = px;
            ly = py;
            open = true;
          }
          // points closer than 1.5 px to the last one put down are left out (a long drive seen
          // whole is a few thousand of them), never a track's last
          if (i == n - 1 || (x - lx).abs() >= 1.5 || (y - ly).abs() >= 1.5) {
            put(x, y);
            lx = x;
            ly = y;
          }
        }
        px = x;
        py = y;
      }
    }

    // thinned for the zoom a step closer than this one: never coarser than half a pixel here
    final z = cam.zoom.ceil().clamp(0, 24);
    for (final t in tracks) {
      final all = _trackXY[t] ??= _project(t.pts);
      final box = _trackBox[t] ??= _Box.of(all);
      if (box.maxX * s - o.dx < v.left || box.minX * s - o.dx > v.right || box.maxY * s - o.dy < v.top || box.minY * s - o.dy > v.bottom) continue;
      final xy = (_trackAt[t] ??= <int, Float64List>{})[z] ??= _thin(all, z);
      add(xy, xy.length ~/ 2);
    }
    final lv = live;
    if (lv != null) add(lv, math.min(liveLen, lv.length ~/ 2));
    if (np < 2) return;

    // a screen with large pixels (a car's radio): the strips' edges would stand in steps there
    if (dpr < 2) {
      final mesh = LineMesh(dpr), color = Color.alphaBlend(trackColor.withValues(alpha: 0.8), C.bg);
      for (final edge in [true, false]) {
        for (var k = 0; k < ns; k++) {
          final a = _tsAt[k], b = k + 1 < ns ? _tsAt[k + 1] : np;
          if (b - a > 1) mesh.line(_tp, a, b, 2 * (edge ? _edgeHw : _lineHw), edge ? C.bg : color);
        }
      }
      mesh.draw(canvas);
      return;
    }

    // a strip along each step (two triangles: the edge's, and the line's narrower one), and a
    // round stamp at each point of a stretch of two or more: its bends and ends
    _ev = _grow(_ev, np * 12);
    _lv = _grow(_lv, np * 12);
    _txf = _grow(_txf, np * 4);
    _tre = _grow(_tre, np * 4);
    _trl = _grow(_trl, np * 4);
    // the line's colour as it shows on its black edge, solid, so the tracks crossing and
    // doubling back read as one road and never darker where they meet
    final lineC = Color.alphaBlend(trackColor.withValues(alpha: 0.8), C.bg);
    final sheet = _Sheet.get(_lineHw, dpr, [lineC.toARGB32()], alpha: 1);
    final cs = sheet.cell, half = cs / 2 / dpr, sc = 1 / dpr;
    final tp = _tp, ev = _ev, lvb = _lv, txf = _txf, tre = _tre, trl = _trl;
    var nv = 0, nk = 0;
    for (var k = 0; k < ns; k++) {
      final a = _tsAt[k], b = k + 1 < ns ? _tsAt[k + 1] : np;
      if (b - a < 2) continue;
      for (var i = a; i < b; i++) {
        final x = tp[i * 2], y = tp[i * 2 + 1];
        final q = nk * 4;
        txf[q] = sc;
        txf[q + 1] = 0;
        txf[q + 2] = x - half;
        txf[q + 3] = y - half;
        tre[q] = 0;
        tre[q + 1] = 0;
        tre[q + 2] = cs;
        tre[q + 3] = cs;
        trl[q] = cs;
        trl[q + 1] = 0;
        trl[q + 2] = cs * 2;
        trl[q + 3] = cs;
        nk++;
        if (i == a) continue;
        final x0 = tp[i * 2 - 2], y0 = tp[i * 2 - 1];
        final dx = x - x0, dy = y - y0;
        final len = math.sqrt(dx * dx + dy * dy);
        if (len < 1e-6) continue;
        final nx = -dy / len, ny = dx / len;
        void strip(Float32List out, double hw) {
          final ax = nx * hw, ay = ny * hw;
          final j = nv * 2;
          out[j] = x0 + ax;
          out[j + 1] = y0 + ay;
          out[j + 2] = x0 - ax;
          out[j + 3] = y0 - ay;
          out[j + 4] = x + ax;
          out[j + 5] = y + ay;
          out[j + 6] = x + ax;
          out[j + 7] = y + ay;
          out[j + 8] = x0 - ax;
          out[j + 9] = y0 - ay;
          out[j + 10] = x - ax;
          out[j + 11] = y - ay;
        }

        strip(ev, _edgeHw);
        strip(lvb, _lineHw);
        nv += 6;
      }
    }
    if (nv == 0) return;
    final at = Float32List.sublistView(txf, 0, nk * 4);
    // (each strip set let go once drawn: the picture keeps what it needs)
    final edges = ui.Vertices.raw(ui.VertexMode.triangles, Float32List.sublistView(ev, 0, nv * 2));
    canvas.drawVertices(edges, BlendMode.dst, _edgePaint);
    edges.dispose();
    canvas.drawRawAtlas(sheet.image, at, Float32List.sublistView(tre, 0, nk * 4), null, null, null, _stamp);
    final lines = ui.Vertices.raw(ui.VertexMode.triangles, Float32List.sublistView(lvb, 0, nv * 2));
    canvas.drawVertices(lines, BlendMode.dst, Paint()..color = lineC);
    lines.dispose();
    canvas.drawRawAtlas(sheet.image, at, Float32List.sublistView(trl, 0, nk * 4), null, null, null, _stamp);
  }

  void _paintDots(Canvas canvas, double s, Offset o, Rect view) {
    final n = dots.count;
    if (n == 0 || dots.colors.isEmpty) return;
    // the radius in quarter pixels: a sheet of stamps for each (zooming goes through a few)
    final r = (wdDotRadius(cam.zoom) * 4).round() / 4;
    final sheet = _Sheet.get(r, dpr, dots.colors);
    final m = r + 2;
    final w = view.width, h = view.height;
    final c = math.max(1.0, r / 2);
    // the squares are the map's, not the screen's: a dot shares one with the same others
    // wherever the camera is. Squares cut on the screen moved under the dots with the camera, so
    // as it glided along a drive, two dots nearly on one another fell in one square, then in
    // two, then in one: one of them blinked out and in, frame after frame
    final gx0 = ((o.dx - m) / c).floor(), gy0 = ((o.dy - m) / c).floor();
    final gw = ((w + 2 * m) / c).ceil() + 2, gh = ((h + 2 * m) / c).ceil() + 2;
    if (_grid.length < gw * gh) _grid = Int32List(gw * gh);
    final grid = _grid..fillRange(0, gw * gh, -1);
    if (_xs.length < n) {
      _xs = Float32List(n);
      _ys = Float32List(n);
      _cells = Int32List(n);
      _grp = Uint16List(n);
    }
    final xs = _xs, ys = _ys, cells = _cells, grp = _grp;
    // every dot on the screen, in the order drawn (its colour's, then as it came into the set):
    // the last one in each square is the one on top there
    var k = 0;
    final vx0 = (o.dx - m) / s, vy0 = (o.dy - m) / s, vx1 = (o.dx + w + m) / s, vy1 = (o.dy + h + m) / s;
    for (var g = 0; g < dots.runs.length; g++) {
      for (final run in dots.runs[g]) {
        if (run.off(vx0, vy0, vx1, vy1)) continue;
        final xy = run.xy;
        // Reject groups of 16 before projecting. Keep the original paint order.
        final boxes = run._boxes;
        for (var j = 0; j < boxes.length; j += 4) {
          if (boxes[j] > vx1 || boxes[j+2] < vx0 || boxes[j+1] > vy1 || boxes[j+3] < vy0) continue;
          final start = j ~/ 4 * 2 * DotRun._few;
          final end = math.min(start + 2 * DotRun._few, xy.length);
          for (var i = start; i < end; i += 2) {
            final wx = xy[i] * s, wy = xy[i + 1] * s;
            final x = wx - o.dx, y = wy - o.dy;
            if (x < -m || x > w + m || y < -m || y > h + m) continue;
            final cell = ((wy / c).floor() - gy0) * gw + (wx / c).floor() - gx0;
            grid[cell] = k;
            xs[k] = x;
            ys[k] = y;
            cells[k] = cell;
            grp[k] = g;
            k++;
          }
        }
      }
    }
    if (k == 0) return;
    if (_xf.length < k * 4) {
      _xf = Float32List(k * 4);
      _ringR = Float32List(k * 4);
      _fillR = Float32List(k * 4);
    }
    final xf = _xf, ringR = _ringR, fillR = _fillR;
    final half = sheet.cell / 2 / dpr, sc = 1 / dpr, cs = sheet.cell;
    var j = 0;
    for (var i = 0; i < k; i++) {
      if (grid[cells[i]] != i) continue;
      final b = j * 4;
      xf[b] = sc;
      xf[b + 1] = 0;
      xf[b + 2] = xs[i] - half;
      xf[b + 3] = ys[i] - half;
      ringR[b] = 0;
      ringR[b + 1] = 0;
      ringR[b + 2] = cs;
      ringR[b + 3] = cs;
      final l = (grp[i] + 1) * cs;
      fillR[b] = l;
      fillR[b + 1] = 0;
      fillR[b + 2] = l + cs;
      fillR[b + 3] = cs;
      j++;
    }
    final t = Float32List.sublistView(xf, 0, j * 4);
    // every ring, then every fill over them: dots that touch read as one patch with one edge
    canvas.drawRawAtlas(sheet.image, t, Float32List.sublistView(ringR, 0, j * 4), null, null, null, _stamp);
    canvas.drawRawAtlas(sheet.image, t, Float32List.sublistView(fillR, 0, j * 4), null, null, null, _stamp);
  }

  @override
  bool shouldRepaint(_WdPainter old) =>
      !identical(old.cam, cam) ||
      !identical(old.dots, dots) ||
      !identical(old.tracks, tracks) ||
      old.liveLen != liveLen ||
      old.trackColor != trackColor ||
      old.dpr != dpr;
}
