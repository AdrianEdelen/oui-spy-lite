// The motion tracker: a radar's people drawn as the user's motion tracker picture (their words:
// "mimic exactly, meteres have to show right where it says meteres"), real data in its bar's two
// fields. The Grove radar's (Sensors > GROVE), and a mesh radar's in place of its cone, by the tab
// over it (the user: "where our cone is regularly, we want a tab to switch to space marine mode there
// too"). Navy; light blue line art (two rings, the inner one with two brackets, three spokes, five
// joints, a baseline); a wave going out from under the base bar on each knock; each person a soft
// white contact, lit as the wave reaches them and fading after; the metres to the nearest in coral in
// the bar's notch; heart rate and breathing in the bar's two fields.
//
// Drawn to the picture's own measures (1566 x 984), taken off it pixel by pixel, so laid over it the
// two match: its rings are a little wider than tall and the inner one sits a touch off the others,
// its wave is taller than wide, as there. Scaled by the canvas's height, the fan in the middle; the
// bar and the baseline reach the canvas's sides. The contacts' soft edge is the one soft thing on
// it: no glow, no shadow.
//
// It moves only while on view with the app in front, and its sound (tracker_sound.dart) with it, as the
// user's reference has it (the user: "has to match exactly"): a knock every 0.7 s whoever is there, its
// wave going out on it; while someone is, the contact tone, over the radar's own range: every 1.4 s and
// low at its edge, quickening to every knock and climbing as the nearest closes.
// A speaker in its corner mutes it (the user: "have options to mute sound on phone or recon itself").
//
// Real time (the user: "it has to be realtime"): each reading taken as it comes (a mesh radar's TRACK
// lines, up to ten a second; the Grove's each reading), and its people eased toward it every frame
// ([TrackerFollow], as the Recon's own tracker), so a contact is where the person is now and glides
// there rather than jumping a step a reading.
import 'dart:async';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart' show Ticker;

import '../data/app_front.dart';
import '../data/blue_modes.dart' show Board;
import '../data/grove_radar.dart';
import '../data/mesh_sensors.dart' show MeshSensor, SensePerson;
import '../data/tracker_sound.dart';
import '../main.dart' show App;
import '../theme.dart' show C, Ph, T, sans;
import 'shown.dart';

/// The picture's size: the tracker keeps its proportions.
const trackerRefW = 1566.0, trackerRefH = 984.0, trackerAspect = trackerRefW / trackerRefH;

// its colours, as the picture has them
const _navy = Color(0xFF001959);
const _artC = Color(0xFF55B2FD);
const _barC = Color(0xFF3586FF);
const _coral = Color(0xFFF2837A);
const _fieldC = Color(0xFFC0DAFD);
const _blobC = Color(0xFFE5E8EE);
const _waveC = Color(0x80AED9E7); // half see-through: (87, 121, 160) over the navy

/// The line art's width.
const _stroke = 12.25;

/// The base bar's top.
const _barTop = 810.1;

/// An ellipse of the picture: its middle and its half widths across and down.
class _Oval {
  const _Oval(this.cx, this.cy, this.a, this.b);
  final double cx, cy, a, b;

  /// The point at [t] (radians, from its right, clockwise as the canvas turns).
  Offset at(double t) => Offset(cx + a * math.cos(t), cy + b * math.sin(t));

  /// [p]'s place round it, as [at] takes it.
  double tOf(Offset p) => math.atan2((p.dy - cy) / b, (p.dx - cx) / a);

  /// Where its right side is at the height [y] (its left side: pi less this).
  double tAt(double y) => math.asin(((y - cy) / b).clamp(-1.0, 1.0));

  /// Where the line through [p] along [d] meets it, the meeting nearer [p].
  Offset hit(Offset p, Offset d) {
    final ux = (p.dx - cx) / a, uy = (p.dy - cy) / b, vx = d.dx / a, vy = d.dy / b;
    final qa = vx * vx + vy * vy, qb = 2 * (ux * vx + uy * vy), qc = ux * ux + uy * uy - 1;
    final r = math.sqrt(math.max(0.0, qb * qb - 4 * qa * qc));
    final s1 = (-qb - r) / (2 * qa), s2 = (-qb + r) / (2 * qa);
    return p + d * (s1.abs() < s2.abs() ? s1 : s2);
  }
}

// The rings: each an ellipse fitted to the middle of its stroke.
const _ringA = _Oval(779.88, 756.58, 746.13, 722.05); // the far ring: the radar's reach
const _ringB = _Oval(778.89, 756.01, 701.06, 676.37); // inside it, in three pieces
const _ringD = _Oval(783.02, 762.94, 353.46, 342.21); // the inner ring
const _ringK = _Oval(778.29, 757.96, 399.96, 385.73); // the inner brackets' arcs

// The ticks closing ring B's pieces (out to the far ring) and the brackets (in to the inner ring):
// a point on each one's middle and its heading (degrees, x right, y down), left to right.
const _tickB = [(Offset(110.51, 489.68), 21.45), (Offset(502.6, 110.3), 66.93), (Offset(1058.49, 111.99), 116.99), (Offset(1449.31, 492.03), 158.17)];
const _tickK = [(Offset(432.89, 620.53), 21.9), (Offset(638.96, 423.08), 66.73), (Offset(924.51, 424.11), 113.13), (Offset(1128.39, 620.68), 158.36)];

// The joints: the middle one, the two at 45 degrees, the baseline's two; a ring round each, its
// middle this far out and this wide (a hole of 7.4, out to 19.9).
const _joints = [Offset(778.26, 586.42), Offset(514.39, 504.29), Offset(1045.37, 502.83), Offset(602.33, 759.82), Offset(957.39, 752.18)];
const _jointR = 13.65, _jointW = 12.45;

// The spokes: the upright one from near the top down into the middle joint; the two at 45 degrees
// from just past the far ring (their outer ends, and a point further in on each) into their joints.
const _spokeTop = Offset(777.57, 3.95);
const _spokes = [(Offset(225.8, 221.8), Offset(471.76, 460.2)), (Offset(1332.0, 224.4), Offset(1087.57, 460.56))];

// The baseline's two runs (the right one a little higher, as there) and their gaps to the sides.
const _baseL = 757.45, _baseR = 752.95, _baseLx = 5.7, _baseRx = 12.6;

// The bar's notch, left to right: straight down, then in to its floor (by its edges, on the canvas).
const _notch = [Offset(613.8, _barTop), Offset(613.8, 832.5), Offset(707.11, 898.2), Offset(856.65, 898.2), Offset(950.1, 832.57), Offset(950.1, _barTop)];

// The wave: an ellipse taller than wide round a middle under the canvas, its band thicker across
// than down. Its size is its middle line's half width across.
const _waveO = Offset(783.5, 1039.3);
const _waveK = 1.1677; // its height over its width
const _waveHx = 16.13, _waveHy = 14.17; // its band's half thickness across and down

/// The wave's size as it starts (just under the bar's top) and where it ends (past the far ring
/// everywhere and off the top). The picture's moment has it at 657.26.
const trackerWave0 = 184.0, trackerWaveEnd = 905.0;

// A contact: solid out to 36, then a Gaussian edge (half at 51, gone by 80); its size goes with the
// canvas's width.
const _blobIn = 36.0, _blobSig = 13.5, _blobOut = 80.0;

// The metres in the notch: the whole metres' capitals (top, height), the decimals' (raised), the m's
// x-height and its foot (low); the group's middle; the gaps between glyphs in a run (of their
// capitals), from the whole metres to the decimals, and from the decimals to the m.
const _bigTop = 808.0, _bigCap = 58.0, _smallTop = 816.0, _smallCap = 31.0, _mXh = 18.0, _mFoot = 876.0;
const _readX = 781.0, _gapRun = 0.26, _gapSmall = 0.20, _gapBig = 7.0, _gapM = 12.0; // the decimals tight on the big digits, as there

// The bar's fields: capitals, baseline, where each one's ink starts (where the picture's two start).
const _fieldCap = 45.0, _fieldBase = 955.0, _fieldL = 79.0, _fieldR = 1107.0;

// Inter (assets/fonts): its capitals and x-height (of its 2048 units), and the glyphs the metres use,
// their advance and their ink's left and right (Inter-Regular.ttf's own numbers), to space by ink.
const _em = 2048.0, _capEm = 1490 / _em, _xhEm = 1118 / _em;
const trackerInk = <String, (int, int, int)>{
  '0': (1292, 122, 1170),
  '1': (833, 96, 653),
  '2': (1249, 154, 1103),
  '3': (1265, 125, 1143),
  '4': (1323, 120, 1205),
  '5': (1215, 128, 1093),
  '6': (1270, 122, 1148),
  '7': (1159, 98, 1061),
  '8': (1267, 122, 1145),
  '9': (1270, 122, 1148),
  '.': (590, 160, 430),
  '-': (942, 144, 798),
  'm': (1794, 158, 1636),
};
const _boldInkH = 135; // Inter Bold's "H" and "B": their ink's left

/// Where [p] shows on the tracker (the picture's pixels): its bearing off straight ahead, out from
/// the fan's middle in proportion to [range], the far ring.
Offset trackerSpot(SensePerson p, double range) {
  final b = math.atan2(p.x, p.y), f = range > 0 ? (p.range / range).clamp(0.0, 1.0) : 0.0;
  return Offset(_ringA.cx + _ringA.a * f * math.sin(b), _ringA.cy - _ringA.b * f * math.cos(b));
}

/// The wave's size when its middle line passes [p] (the picture's pixels).
double trackerReach(Offset p) {
  final dx = p.dx - _waveO.dx, dy = (p.dy - _waveO.dy) / _waveK;
  return math.sqrt(dx * dx + dy * dy);
}

/// The time between waves (s): the knock's, whoever is there and however near (the reference keeps
/// its beat as its contact closes in; only its tone climbs).
const trackerKnockEvery = TrackerSound.knockEvery;

/// The notch's metres: the whole metres and the decimals ("0", ".84"); null for none (a big "--").
(String, String)? trackerMetres(double? m) {
  if (m == null || !m.isFinite || m < 0 || m > 99.99) return null;
  final cm = (m * 100).round();
  return ('${cm ~/ 100}', '.${(cm % 100).toString().padLeft(2, '0')}');
}

/// What the tracker shows at one moment.
class TrackerScene {
  const TrackerScene({this.contacts = const [], this.wave, this.dist, this.hr, this.br});

  /// Each contact: where (the picture's pixels, [trackerSpot]) and how lit (0 to 1).
  final List<(Offset, double)> contacts;

  /// The wave's size ([trackerWave0] to [trackerWaveEnd]); null: none out.
  final double? wave;

  /// The metres to the nearest; heart rate and breathing a minute. Null: not known ("--").
  final double? dist;
  final int? hr, br;
}

/// A [TrackerScene] drawn.
class MotionTrackerPainter extends CustomPainter {
  const MotionTrackerPainter(this.scene);
  final TrackerScene scene;
  @override
  void paint(Canvas canvas, Size size) => paintTracker(canvas, size, scene);
  @override
  bool shouldRepaint(MotionTrackerPainter old) => old.scene != scene;
}

/// [sc] on [canvas], filling [size].
void paintTracker(Canvas canvas, Size size, TrackerScene sc) {
  if (size.isEmpty) return;
  final s = size.height / trackerRefH, ox = size.width / 2 - trackerRefW / 2 * s;
  final left = -ox / s, right = (size.width - ox) / s; // the canvas's sides, in the picture's pixels
  canvas.save();
  canvas.clipRect(Offset.zero & size);
  canvas.drawRect(Offset.zero & size, Paint()..color = _navy);
  canvas.translate(ox, 0);
  canvas.scale(s);
  // the shapes were measured by the middles of the picture's pixels: half a pixel on, on the canvas
  canvas.save();
  canvas.translate(0.5, 0.5);
  // the contacts, in a layer of their own: where two meet, brighter
  final lit = [for (final c in sc.contacts) if (c.$2 > 0) c];
  if (lit.isNotEmpty) {
    final k = size.width / trackerRefW / s; // their size goes with the canvas's width
    canvas.saveLayer(Rect.fromLTRB(left - 1, -1, right, trackerRefH), Paint());
    for (final (p, a) in lit) {
      canvas.drawCircle(p, _blobOut * k, Paint()
        ..shader = _blob(p, k, a)
        ..blendMode = BlendMode.screen);
    }
    canvas.restore();
  }
  // the wave: over the contacts, under the line art, above the bar only
  final w = sc.wave;
  if (w != null) {
    canvas.save();
    canvas.clipRect(Rect.fromLTRB(left - 1, -1, right, _barTop - 0.5));
    canvas.drawPath(_wavePath(w), Paint()..color = _waveC);
    canvas.restore();
  }
  canvas.drawPicture(_lineArt(left - 0.5, right - 0.5));
  // the metres in the notch (the bar is cut away round them)
  _metres(canvas, sc.dist, s);
  canvas.restore();
  canvas.drawPath(_bar(left, right), Paint()..color = _barC);
  final f = _fieldCap / _capEm;
  _text(canvas, 'H.R. ${sc.hr ?? '--'}', _fieldL, _fieldBase, f, FontWeight.w700, _fieldC, _boldInkH);
  _text(canvas, 'B.R. ${sc.br ?? '--'}', _fieldR, _fieldBase, f, FontWeight.w700, _fieldC, _boldInkH);
  canvas.restore();
}

/// A contact's shader at [c], [k] times its size, [lit] its light.
Shader _blob(Offset c, double k, double lit) {
  const n = 14;
  final colors = [_blobC.withValues(alpha: lit), _blobC.withValues(alpha: lit)];
  final stops = [0.0, _blobIn / _blobOut];
  for (var i = 1; i <= n; i++) {
    final r = _blobIn + (_blobOut - _blobIn) * i / n, e = (r - _blobIn) / _blobSig;
    colors.add(_blobC.withValues(alpha: i == n ? 0 : lit * math.exp(-0.5 * e * e)));
    stops.add(r / _blobOut);
  }
  return ui.Gradient.radial(c, _blobOut * k, colors, stops);
}

/// The wave's band at size [a].
Path _wavePath(double a) {
  final b = a * _waveK;
  return Path()
    ..fillType = PathFillType.evenOdd
    ..addOval(Rect.fromCenter(center: _waveO, width: 2 * (a + _waveHx), height: 2 * (b + _waveHy)))
    ..addOval(Rect.fromCenter(center: _waveO, width: 2 * math.max(0.0, a - _waveHx), height: 2 * math.max(0.0, b - _waveHy)));
}

/// The base bar, side to side, its notch cut out.
Path _bar(double left, double right) {
  final p = Path()..moveTo(left - 1, _barTop);
  for (final q in _notch) {
    p.lineTo(q.dx, q.dy);
  }
  return p
    ..lineTo(right + 1, _barTop)
    ..lineTo(right + 1, trackerRefH + 1)
    ..lineTo(left - 1, trackerRefH + 1)
    ..close();
}

/// [path] on along [o] from [t0] to [t1] (from its point at [t0], where the path is), a point every
/// half degree.
Path _arc(Path path, _Oval o, double t0, double t1) {
  final n = math.max(1, ((t1 - t0).abs() / (math.pi / 360)).ceil());
  for (var i = 1; i <= n; i++) {
    final q = o.at(t0 + (t1 - t0) * i / n);
    path.lineTo(q.dx, q.dy);
  }
  return path;
}

Offset _dir(double deg) => Offset(math.cos(deg * math.pi / 180), math.sin(deg * math.pi / 180));

// The line art changes only with the canvas's sides (the baseline's runs reach them): drawn once.
String _artKey = '';
ui.Picture? _art;

ui.Picture _lineArt(double left, double right) {
  final key = '${left.toStringAsFixed(1)} ${right.toStringAsFixed(1)}';
  final had = _art;
  if (had != null && key == _artKey) return had;
  final rec = ui.PictureRecorder();
  final c = Canvas(rec);
  final p = Paint()
    ..color = _artC
    ..style = PaintingStyle.stroke
    ..strokeWidth = _stroke
    ..strokeJoin = StrokeJoin.miter;
  Path from(Offset q) => Path()..moveTo(q.dx, q.dy);
  // the rings run on under the bar, which covers their ends
  const low = _barTop + 20;
  // the far ring and the inner ring, side to side over the top
  for (final o in [_ringA, _ringD]) {
    final t = o.tAt(low);
    c.drawPath(_arc(from(o.at(math.pi - t)), o, math.pi - t, 2 * math.pi + t), p);
  }
  // ring B's three pieces, each end closed by a tick out to the far ring
  final tb = [for (final (q, d) in _tickB) (_ringA.hit(q, _dir(d)), _ringB.hit(q, _dir(d)))];
  final tl = _ringB.tAt(low);
  c.drawPath(_arc(from(tb[0].$1)..lineTo(tb[0].$2.dx, tb[0].$2.dy), _ringB, _ringB.tOf(tb[0].$2), -math.pi - tl), p);
  final top = _arc(from(tb[1].$1)..lineTo(tb[1].$2.dx, tb[1].$2.dy), _ringB, _ringB.tOf(tb[1].$2), _ringB.tOf(tb[2].$2));
  c.drawPath(top..lineTo(tb[2].$1.dx, tb[2].$1.dy), p);
  c.drawPath(_arc(from(tb[3].$1)..lineTo(tb[3].$2.dx, tb[3].$2.dy), _ringB, _ringB.tOf(tb[3].$2), tl), p);
  // the two brackets: arcs closed by ticks in to the inner ring
  final tk = [for (final (q, d) in _tickK) (_ringD.hit(q, _dir(d)), _ringK.hit(q, _dir(d)))];
  for (final (i, j) in [(0, 1), (2, 3)]) {
    final b = _arc(from(tk[i].$1)..lineTo(tk[i].$2.dx, tk[i].$2.dy), _ringK, _ringK.tOf(tk[i].$2), _ringK.tOf(tk[j].$2));
    c.drawPath(b..lineTo(tk[j].$1.dx, tk[j].$1.dy), p);
  }
  // the spokes, each into its joint's ring (its hole stays clear)
  c.drawLine(_spokeTop, Offset(_spokeTop.dx, _joints[0].dy - _jointR), p);
  for (final (i, (o, q)) in _spokes.indexed) {
    final d = (q - o) / (q - o).distance, j = _joints[1 + i];
    final along = (j.dx - o.dx) * d.dx + (j.dy - o.dy) * d.dy;
    c.drawLine(o, o + d * (along - _jointR), p);
  }
  final jp = Paint()
    ..color = _artC
    ..style = PaintingStyle.stroke
    ..strokeWidth = _jointW;
  for (final j in _joints) {
    c.drawCircle(j, _jointR, jp);
  }
  // the baseline: in from each side of the canvas to its joint
  c.drawLine(Offset(left + _baseLx, _baseL), Offset(_joints[3].dx - _jointR, _baseL), p);
  c.drawLine(Offset(_joints[4].dx + _jointR, _baseR), Offset(right - _baseRx, _baseR), p);
  final pic = rec.endRecording();
  had?.dispose();
  _art = pic;
  _artKey = key;
  return pic;
}

// Laid-out text, kept: the same few strings come each frame.
final _tps = <String, TextPainter>{};

TextPainter _tp(String t, double size, FontWeight w, Color color) {
  final key = '$t|${size.toStringAsFixed(2)}|${w.value}|${color.toARGB32()}';
  final had = _tps[key];
  if (had != null) return had;
  if (_tps.length > 96) {
    for (final p in _tps.values) {
      p.dispose();
    }
    _tps.clear();
  }
  return _tps[key] = TextPainter(
    text: TextSpan(
      text: t,
      style: TextStyle(fontFamily: sans, fontSize: size, fontWeight: w, color: color, height: 1),
    ),
    textDirection: TextDirection.ltr,
  )..layout();
}

/// [t] at [size] with its first glyph's ink ([ink] of 2048 from its origin) at [x], its baseline at
/// [base].
void _text(Canvas c, String t, double x, double base, double size, FontWeight w, Color color, int ink) {
  final tp = _tp(t, size, w, color);
  tp.paint(c, Offset(x - ink / _em * size, base - tp.computeDistanceToActualBaseline(TextBaseline.alphabetic)));
}

/// A run's width by its ink: its glyphs at [size], [gap] between them.
double _runW(String t, double size, double gap) {
  var w = 0.0;
  for (var i = 0; i < t.length; i++) {
    final g = trackerInk[t[i]];
    if (g == null) continue;
    w += (g.$3 - g.$2) / _em * size + (i < t.length - 1 ? gap : 0);
  }
  return w;
}

/// A run drawn glyph by glyph, each [gap] from the last by their ink, from [x]; where it ends.
double _run(Canvas c, String t, double x, double base, double size, double gap) {
  for (var i = 0; i < t.length; i++) {
    final g = trackerInk[t[i]];
    if (g == null) continue;
    _text(c, t[i], x, base, size, FontWeight.w400, _coral, g.$2);
    x += (g.$3 - g.$2) / _em * size + (i < t.length - 1 ? gap : 0);
  }
  return x;
}

/// The metres in the notch, as the picture has them ("41" ".71" "m"): the whole metres big, the
/// decimals raised, a small m sitting low, the three centred; "--" with none. On a small canvas
/// the decimals stay 6 px tall at least and the m 4 px ([s]: the canvas's scale).
void _metres(Canvas c, double? d, double s) {
  final m = trackerMetres(d);
  final capB = math.max(_bigCap, 9 / s), capS = math.max(_smallCap, 6 / s), xhM = math.max(_mXh, 4 / s);
  final fB = capB / _capEm, fS = capS / _capEm, fM = xhM / _xhEm;
  final big = m?.$1 ?? '--', baseB = _bigTop + _bigCap;
  if (m == null) {
    _run(c, big, _readX - _runW(big, fB, _gapRun * capB) / 2, baseB, fB, _gapRun * capB);
    return;
  }
  final k = capS / _smallCap; // the gaps grow with the small run on a small canvas
  final wB = _runW(big, fB, _gapRun * capB), wS = _runW(m.$2, fS, _gapSmall * capS), wM = _runW('m', fM, 0);
  var x = _readX - (wB + _gapBig * k + wS + _gapM * k + wM) / 2;
  x = _run(c, big, x, baseB, fB, _gapRun * capB) + _gapBig * k;
  x = _run(c, m.$2, x, _smallTop + capS, fS, _gapSmall * capS) + _gapM * k;
  _run(c, 'm', x, _mFoot, fM, 0);
}

/// How the tracker follows its people between readings, as the Recon's does (firmware tracker_core.h
/// tracker_follow): each reading's people matched to those shown, the closest pair first, within
/// [trackerFollowGate] metres; each eased toward its new place (most of the way in [trackerFollowTau]
/// s, there in the end); one the reading no longer has held where it was for [trackerFollowHold] s,
/// then gone; a new one put straight where it is. Metres from the radar, as it places them.
const trackerFollowGate = 1.5, trackerFollowTau = 0.060, trackerFollowHold = 0.400;

/// The most it follows at once (a radar places 3).
const trackerFollowMax = 4;

/// A reading older than this (s) is never drawn or pinged, whatever the radar says: its own limit
/// ([MeshSensor.peopleS]) is shorter, this is the last word (firmware tracker_view.h TRACKER_STALE_MS).
const trackerStaleS = 4.0;

/// One followed: [id] its number (0: nobody; a new number for each new one), shown at ([x], [y]),
/// going to ([tx], [ty]), last placed at [seen] (s).
class TrackerSlot {
  int id = 0;
  double x = 0, y = 0, tx = 0, ty = 0, seen = 0;
}

class TrackerFollow {
  final slots = List<TrackerSlot>.generate(trackerFollowMax, (_) => TrackerSlot());
  int _ids = 0;

  /// Anyone followed.
  bool get any => slots.any((s) => s.id != 0);

  /// Nobody there: all gone.
  void clear() {
    for (final s in slots) {
      s.id = 0;
    }
  }

  /// A reading at [now] (s): the [people] it places.
  void read(List<SensePerson> people, double now) {
    final n = math.min(people.length, trackerFollowMax);
    final took = List<bool>.filled(n, false), got = List<bool>.filled(trackerFollowMax, false);
    // the closest pair of all, then the next, each within the gate: someone shown and someone placed
    for (;;) {
      var best = trackerFollowGate * trackerFollowGate;
      var bi = -1, bj = -1;
      for (var i = 0; i < trackerFollowMax; i++) {
        final s = slots[i];
        if (s.id == 0 || got[i]) continue;
        for (var j = 0; j < n; j++) {
          if (took[j]) continue;
          final dx = people[j].x - s.tx, dy = people[j].y - s.ty, d = dx * dx + dy * dy;
          if (d < best) {
            best = d;
            bi = i;
            bj = j;
          }
        }
      }
      if (bi < 0) break;
      got[bi] = took[bj] = true;
      final s = slots[bi];
      s.tx = people[bj].x;
      s.ty = people[bj].y;
      s.seen = now;
    }
    // those shown that it no longer has: held a moment where they were, then gone
    for (var i = 0; i < trackerFollowMax; i++) {
      final s = slots[i];
      if (s.id != 0 && !got[i] && now - s.seen > trackerFollowHold) s.id = 0;
    }
    // the rest new: put straight where it placed them, in a free place (else the one longest unplaced)
    for (var j = 0; j < n; j++) {
      if (took[j]) continue;
      var k = slots.indexWhere((s) => s.id == 0);
      if (k < 0) {
        for (var i = 0; i < trackerFollowMax; i++) {
          if (!got[i] && (k < 0 || slots[i].seen < slots[k].seen)) k = i;
        }
      }
      if (k < 0) break;
      final s = slots[k];
      _ids = _ids >= 0xffff ? 1 : _ids + 1;
      s.id = _ids;
      s.x = s.tx = people[j].x;
      s.y = s.ty = people[j].y;
      s.seen = now;
      got[k] = true;
    }
  }

  /// Each placed last by a reading more than [maxAge] s before [now]: gone, every frame, whether readings
  /// come or not (a radar gone quiet: no one shown from an old reading). How many it still follows.
  int expire(double now, double maxAge) {
    var on = 0;
    for (final s in slots) {
      if (s.id == 0) continue;
      if (now - s.seen > maxAge) {
        s.id = 0;
      } else {
        on++;
      }
    }
    return on;
  }

  /// [dt] s on: each eased toward where it was last placed, there once within a millimetre.
  void step(double dt) {
    final a = dt >= 2 ? 1.0 : 1 - math.exp(-math.max(0.0, dt) / trackerFollowTau);
    for (final s in slots) {
      if (s.id == 0) continue;
      s.x += (s.tx - s.x) * a;
      s.y += (s.ty - s.y) * a;
      if ((s.tx - s.x).abs() < 0.001 && (s.ty - s.y).abs() < 0.001) {
        s.x = s.tx;
        s.y = s.ty;
      }
    }
  }
}

/// The wave and the contacts' light, stepped each frame: a wave out on each knock, every
/// [trackerKnockEvery] (on the speaker's own beat while the tracker sounds: [step]'s since), crossing
/// over 85 % of it; each contact lit as the wave reaches it, fading out over a second (while their
/// readings are fresh: a stale contact is not lit).
class TrackerSweep {
  double _t = 0, _at = -1;
  final _litAt = <int, double>{};
  final _reached = <int>{};

  /// The wave now; null between waves.
  double? wave;

  /// [dt] s on, the contacts at [spots] (the picture's pixels; null: nobody in that place); [since]: the
  /// speaker's time since its last knock while the tracker sounds (the wave keeps to what is heard),
  /// else its own beat.
  void step(double dt, List<Offset?> spots, {bool fresh = true, double? since}) {
    _t += dt;
    final at = since != null ? _t - since : (_at < 0 || _t - _at >= trackerKnockEvery ? _t : _at);
    if (_at < 0 || at - _at > trackerKnockEvery / 2) _reached.clear(); // a new wave
    _at = at;
    final k = (_t - _at) / (trackerKnockEvery * 0.85);
    final w = wave = k >= 0 && k <= 1 ? trackerWave0 + k * (trackerWaveEnd - trackerWave0) : null;
    if (w != null && fresh) {
      for (final (i, p) in spots.indexed) {
        if (p == null || _reached.contains(i) || w < trackerReach(p)) continue;
        _reached.add(i);
        _litAt[i] = _t;
      }
    }
  }

  /// How lit the contact [i] is now: 1 as the wave reaches it, nothing a second after.
  double lit(int i) {
    final at = _litAt[i];
    return at == null ? 0 : (1 - (_t - at)).clamp(0.0, 1.0);
  }

  /// The contact [i] is someone else now, or nobody: unlit, and lit anew as the wave reaches it.
  void forget(int i) {
    _litAt.remove(i);
    _reached.remove(i);
  }
}

/// A radar's tracker: the Grove radar's (Sensors > GROVE), or a mesh radar's in place of its cone
/// (its page, its card in Sensors > MESH), its own readings. As wide as it is given, the picture's
/// proportions, no taller than [maxHeight] (wider then, more navy at the sides); moving while on
/// view, the app in front. It sounds where [sound]: the Grove view, a radar's own page, and a card in
/// Sensors > MESH once its speaker turns it on (one card at a time, so a list of them does not play
/// over itself). Its corner's speaker mutes it.
class MotionTracker extends StatefulWidget {
  const MotionTracker(this.radar, {super.key, this.clock, this.sound = true, this.onSound, this.maxHeight});

  /// The radar: a mesh radar, or the Grove's ([GroveRadar] is one, fresher sooner).
  final MeshSensor radar;

  /// The clock its readings are on (s): the board's for the Grove's, the fleet's for a mesh radar's.
  final double Function()? clock;

  final bool sound;

  /// A sound of its own (a card's in Sensors > MESH, muted until its speaker turns it on): its speaker
  /// shows [sound] and asks for it on or off by this. Without it, the speaker is the Sound page's
  /// Motion tracker switch.
  final ValueChanged<bool>? onSound;

  final double? maxHeight;

  /// What the tracker on view drew last (kept in a debug build only, for a test).
  @visibleForTesting
  static TrackerScene? debugScene;

  @override
  State<MotionTracker> createState() => _MotionTrackerState();
}

class _MotionTrackerState extends State<MotionTracker> with SingleTickerProviderStateMixin {
  late final Ticker _ticker;
  final _sweep = TrackerSweep();
  final _follow = TrackerFollow();
  final _litId = List<int>.filled(trackerFollowMax, 0);
  double _readAt = -1; // the reading the follow last took
  final _frame = ValueNotifier<int>(0);
  final _silent = ValueNotifier<bool>(false); // its radar gone quiet: the corner says so
  Duration _last = Duration.zero;
  bool _shown = false, _running = false, _holding = false;
  late TrackerScene _scene = _sceneNow();

  double _now() => widget.clock?.call() ?? (widget.radar is GroveRadar || !App.ready ? Board.I.now : App.I.m.now);

  @override
  void initState() {
    super.initState();
    _ticker = createTicker(_tick); // here, not on first use: never made in dispose, off the tree
    AppFront.I.addListener(_apply);
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    _shown = pageShown(context);
    _apply();
  }

  @override
  void didUpdateWidget(MotionTracker old) {
    super.didUpdateWidget(old);
    if (old.radar != widget.radar) _restart();
    if (old.sound != widget.sound) _apply();
  }

  /// Its people put straight where the next reading has them (another radar, or back on view: never a
  /// glide from where they were before).
  void _restart() {
    _follow.clear();
    _readAt = -1;
  }

  /// Moving while on view with the app in front; holding the sound then too, where it sounds and the
  /// Sound page lets it (muted, it lets the speaker go).
  void _apply() {
    if (!mounted) return;
    final run = _shown && AppFront.I.value;
    if (run != _running) {
      _running = run;
      if (run) {
        _last = Duration.zero;
        _restart();
        _ticker.start();
      } else {
        _ticker.stop();
      }
    }
    final hold = run && widget.sound && TrackerSound.I.allowed();
    if (hold != _holding) {
      _holding = hold;
      hold ? TrackerSound.I.hold() : TrackerSound.I.release();
    }
  }

  /// Its sound on or off from here: Settings > Sound > Motion tracker, saved, so the two agree. One
  /// with a sound of its own ([MotionTracker.onSound]) asks for its own on or off instead; turned on,
  /// the Sound page's switch comes on with it if it was off (sound asked for here).
  void _mute() {
    final s = App.I.s, own = widget.onSound;
    if (own != null) {
      final on = !(widget.sound && s.sndMotion);
      if (on && !s.sndMotion) {
        s.sndMotion = true;
        unawaited(s.save());
        App.I.m.changed();
      }
      own(on);
      _apply();
      return;
    }
    setState(() => s.sndMotion = !s.sndMotion);
    unawaited(s.save());
    App.I.m.changed();
    _apply();
  }

  void _tick(Duration el) {
    final dt = _last == Duration.zero ? 0.0 : math.min((el - _last).inMicroseconds / 1e6, 0.25);
    _last = el;
    final r = widget.radar, now = _now();
    // its people only while a line has said them lately ([MeshSensor.peopleAt]): never old ones
    final contacts = r.contacts(now);
    // its people followed: each reading taken as it comes, on its own time, each person eased toward it
    // every frame; none shown from a reading past [trackerStaleS], readings or none
    if (contacts.isEmpty) {
      _follow.clear();
    } else if (r.readAt != _readAt || !_follow.any) {
      _follow.read(contacts, r.readAt > 0 ? r.readAt : now);
    }
    _readAt = r.readAt;
    _follow.expire(now, trackerStaleS);
    _follow.step(dt);
    // a place someone else is in now (or nobody): its light goes with them
    for (final (i, s) in _follow.slots.indexed) {
      if (s.id == _litId[i]) continue;
      _litId[i] = s.id;
      _sweep.forget(i);
    }
    final spots = [for (final s in _follow.slots) s.id == 0 ? null : trackerSpot(SensePerson(s.x, s.y, 0), r.range)];
    // the contact tone only while someone is shown: never for a word with no one placed, nor an old one
    // (the user: "i walked away and the alien one kept on beeping")
    final nearest = _follow.any ? r.nearest(now) : null;
    if (_holding) TrackerSound.I.beat(contact: nearest != null, metres: nearest, range: r.range);
    _sweep.step(dt, spots, fresh: r.peopleAt(now), since: _holding ? TrackerSound.I.sinceKnock() : null);
    _silent.value = r.silentAt(now);
    _scene = _sceneNow(spots);
    assert(() {
      MotionTracker.debugScene = _scene;
      return true;
    }());
    _frame.value++;
  }

  TrackerScene _sceneNow([List<Offset?>? spots]) {
    final r = widget.radar, now = _now(), on = r.peopleAt(now);
    final at = spots ?? [for (final p in r.contacts(now)) trackerSpot(p, r.range)];
    return TrackerScene(
      contacts: [
        for (final (i, p) in at.indexed)
          if (p != null) (p, _sweep.lit(i)),
      ],
      wave: _sweep.wave,
      dist: r.distanceAt(now),
      hr: on ? r.heartRate?.round() : null,
      br: on ? r.breathRate?.round() : null,
    );
  }

  @override
  void dispose() {
    AppFront.I.removeListener(_apply);
    if (_holding) TrackerSound.I.release();
    _holding = _running = false;
    _ticker.dispose();
    _frame.dispose();
    _silent.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    // between frames (not moving): the readings as they are now
    if (!_running) _scene = _sceneNow();
    final muted = App.ready && !(App.I.s.sndMotion && (widget.onSound == null || widget.sound));
    return LayoutBuilder(
      builder: (context, box) {
        final w = box.maxWidth, h = math.min(math.min(w / trackerAspect, widget.maxHeight ?? double.infinity), box.maxHeight);
        return SizedBox(
          width: w,
          height: h,
          child: Stack(
            children: [
              Positioned.fill(
                child: RepaintBoundary(
                  child: CustomPaint(painter: _Live(this), isComplex: true, willChange: true),
                ),
              ),
              Positioned(
                top: 0,
                left: 0,
                child: ValueListenableBuilder<bool>(
                  valueListenable: _silent,
                  builder: (context, silent, _) => silent ? const TrackerSilent() : const SizedBox.shrink(),
                ),
              ),
              if (App.ready) Positioned(top: 0, right: 0, child: TrackerMute(muted: muted, onTap: _mute)),
            ],
          ),
        );
      },
    );
  }
}

class _Live extends CustomPainter {
  _Live(this.s) : super(repaint: s._frame);
  final _MotionTrackerState s;
  @override
  void paint(Canvas canvas, Size size) => paintTracker(canvas, size, s._scene);
  @override
  bool shouldRepaint(_Live old) => old.s != s;
}

/// RADAR SILENT in the tracker's other corner: its radar gone quiet (no line has said who is there for
/// its [MeshSensor.peopleS], or it is not heard): nobody shown, nothing pinged, never its old people. A
/// printed box as [TrackerMute]'s, flat, no glow, in the app's amber for what has gone stale.
class TrackerSilent extends StatelessWidget {
  const TrackerSilent({super.key});
  @override
  Widget build(BuildContext context) => Semantics(
    liveRegion: true,
    label: 'Radar silent: no report from it',
    child: Padding(
      padding: const EdgeInsets.all(7),
      child: Container(
        height: 30,
        padding: const EdgeInsets.symmetric(horizontal: 8),
        alignment: Alignment.center,
        decoration: BoxDecoration(
          color: C.bg.withValues(alpha: 0.72),
          borderRadius: BorderRadius.circular(3),
          border: Border.all(color: C.amber.withValues(alpha: 0.55)),
        ),
        child: ExcludeSemantics(
          child: Text('RADAR SILENT', softWrap: false, style: T.code.copyWith(color: C.amber, fontWeight: FontWeight.w600, letterSpacing: 0.6)),
        ),
      ),
    ),
  );
}

/// The tracker's speaker in its corner: on, or crossed out and red while muted. A printed box as the
/// app's tags are, flat, no glow; its touch wider than it looks.
class TrackerMute extends StatelessWidget {
  const TrackerMute({super.key, required this.muted, required this.onTap});
  final bool muted;
  final VoidCallback onTap;
  @override
  Widget build(BuildContext context) {
    final c = muted ? C.red : C.accent;
    return Semantics(
      button: true,
      label: muted ? 'Motion tracker muted: sound on' : 'Mute the motion tracker',
      child: GestureDetector(
        behavior: HitTestBehavior.opaque,
        onTap: onTap,
        child: Padding(
          padding: const EdgeInsets.all(7),
          child: Container(
            width: 30,
            height: 30,
            alignment: Alignment.center,
            decoration: BoxDecoration(
              color: C.bg.withValues(alpha: 0.72),
              borderRadius: BorderRadius.circular(3),
              border: Border.all(color: c.withValues(alpha: 0.55)),
            ),
            child: Icon(muted ? Ph.speakerSlash : Ph.speakerHigh, size: 17, color: c),
          ),
        ),
      ),
    );
  }
}
