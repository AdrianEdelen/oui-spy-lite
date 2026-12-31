// A radar array as the motion tracker, round (the user: "alien mode too but a circle version"): the
// tracker's own look (motion_tracker.dart: navy, light blue line art, a wave out on each knock, each person
// a soft white contact lit as the wave reaches them and fading after, the metres in coral) drawn as a whole
// circle, the array in the middle and its front up, for a mount whose radars see all the way round. Rings
// with brackets, eight spokes with joints, a mark outside the far ring where each radar faces; the wave
// goes out from the middle every way. The Recon draws the same (firmware array_tracker_core.c).
//
// Its people are the array's (radar_array.dart arrayNow: placings only, one person two radars place one
// contact), followed between readings as the tracker's are ([TrackerFollow]); its sound the tracker's
// ([TrackerSound]), muted by its corner's speaker; RADAR SILENT when none of its radars is heard.
import 'dart:math' as math;
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart' show Ticker;

import '../data/app_front.dart';
import '../data/mesh_sensors.dart' show MeshSensor, SensePerson;
import '../data/radar_array.dart';
import '../data/tracker_sound.dart';
import '../main.dart' show App;
import 'motion_tracker.dart' show TrackerFollow, TrackerMute, TrackerSilent, trackerFollowMax, trackerKnockEvery, trackerMetres, trackerStaleS;
import '../theme.dart' show sans;
import 'shown.dart';

// the tracker's colours (motion_tracker.dart)
const _navy = Color(0xFF001959);
const _artC = Color(0xFF55B2FD);
const _barC = Color(0xFF3586FF);
const _coral = Color(0xFFF2837A);
const _blobC = Color(0xFFE5E8EE);
const _waveC = Color(0x80AED9E7);

/// The wave's farthest, over the far ring's radius.
const arrayWaveEnd = 1.08;

/// What the round tracker shows at one moment.
class ArrayTrackerScene {
  const ArrayTrackerScene({this.facings = const [], this.reach = 6, this.contacts = const [], this.wave, this.dist});

  /// Each radar's facing, degrees clockwise from the array's front.
  final List<double> facings;

  /// Metres to the far ring.
  final double reach;

  /// Each contact: where (metres in the array's frame, + right, + ahead) and how lit (0 to 1).
  final List<(Offset, double)> contacts;

  /// The wave's radius over the far ring's (0 to [arrayWaveEnd]); null: none out.
  final double? wave;

  /// The metres to the nearest; null: nobody ("--").
  final double? dist;
}

/// The circle's middle and far ring's radius in [size].
(Offset, double) arrayTrackerCircle(Size size) {
  final r = math.min(size.width, size.height) / 2 * 0.86;
  return (size.center(Offset.zero), r);
}

/// Where [p] metres sits, [reach] metres to the far ring [r] about [c] (past it: on it).
Offset arraySpot(Offset c, double r, Offset p, double reach) {
  final d = p.distance, f = reach > 0 ? math.min(1.0, d / reach) : 0.0, b = math.atan2(p.dx, p.dy);
  return Offset(c.dx + f * r * math.sin(b), c.dy - f * r * math.cos(b));
}

void paintArrayTracker(Canvas canvas, Size size, ArrayTrackerScene sc) {
  if (size.isEmpty) return;
  canvas.save();
  canvas.clipRect(Offset.zero & size);
  canvas.drawRect(Offset.zero & size, Paint()..color = _navy);
  final (c, r) = arrayTrackerCircle(size);
  final st = math.max(1.6, r * 0.03);
  Offset at(double deg, double rr) => Offset(c.dx + rr * math.sin(deg * math.pi / 180), c.dy - rr * math.cos(deg * math.pi / 180));
  // the contacts: soft white, solid then a Gaussian edge
  final bi = math.max(3.0, r * 0.05), sg = math.max(1.6, r * 0.022), bo = bi + 3.5 * sg;
  for (final (p, lit) in sc.contacts) {
    if (lit <= 0) continue;
    final q = arraySpot(c, r, p, sc.reach);
    const n = 12;
    final colors = [_blobC.withValues(alpha: lit), _blobC.withValues(alpha: lit)];
    final stops = [0.0, bi / bo];
    for (var i = 1; i <= n; i++) {
      final rr = bi + (bo - bi) * i / n, e = (rr - bi) / sg;
      colors.add(_blobC.withValues(alpha: i == n ? 0 : lit * math.exp(-0.5 * e * e)));
      stops.add(rr / bo);
    }
    canvas.drawCircle(q, bo, Paint()..shader = RadialGradient(colors: colors, stops: stops).createShader(Rect.fromCircle(center: q, radius: bo)));
  }
  // the wave, under the line art
  final w = sc.wave;
  if (w != null && w >= 0) {
    final fade = w > 1 ? ((arrayWaveEnd - w) / (arrayWaveEnd - 1)).clamp(0.0, 1.0) : 1.0;
    canvas.drawCircle(c, w * r, Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = math.max(3.2, r * 0.07)
      ..color = _waveC.withValues(alpha: _waveC.a * fade));
  }
  // the line art
  final p = Paint()
    ..style = PaintingStyle.stroke
    ..strokeWidth = st
    ..strokeCap = StrokeCap.butt
    ..color = _artC;
  canvas.drawCircle(c, r, p);
  void arc(double rr, double a0, double a1) =>
      canvas.drawArc(Rect.fromCircle(center: c, radius: rr), (a0 - 90) * math.pi / 180, (a1 - a0) * math.pi / 180, false, p);
  final rb = r * 0.94, rd = r * 0.475, rk = r * 0.54;
  canvas.drawCircle(c, rd, p);
  for (var q = 0; q < 4; q++) {
    final a0 = q * 90 + 14.0, a1 = q * 90 + 76.0;
    arc(rb, a0, a1);
    canvas.drawLine(at(a0, rb - st / 2), at(a0, r + st / 2), p);
    canvas.drawLine(at(a1, rb - st / 2), at(a1, r + st / 2), p);
    final b0 = q * 90 + 21.0, b1 = q * 90 + 69.0;
    arc(rk, b0, b1);
    canvas.drawLine(at(b0, rd), at(b0, rk + st / 2), p);
    canvas.drawLine(at(b1, rd), at(b1, rk + st / 2), p);
  }
  final jo = math.max(2.4, r * 0.035), ji = jo * 0.42;
  final jp = Paint()
    ..style = PaintingStyle.stroke
    ..strokeWidth = jo - ji
    ..color = _artC;
  for (var k = 0; k < 8; k++) {
    final a = k * 45.0, rj = k.isOdd ? r * 0.40 : r * 0.25, rout = k == 0 ? r * 1.10 : r * 1.04;
    canvas.drawLine(at(a, rout), at(a, rj + jo), p);
    canvas.drawCircle(at(a, rj), (jo + ji) / 2, jp);
  }
  canvas.drawCircle(c, (jo + ji) / 2 * 1.3, jp..strokeWidth = (jo - ji) * 1.3);
  // each radar's mark outside the far ring, where it faces: a wedge pointing in
  final mark = Paint()..color = _barC;
  final half = math.max(2.6, r * 0.045), r1 = r + math.max(5.0, r * 0.09);
  for (final f in sc.facings) {
    final tip = at(f, r + 2), base = at(f, r1), s = Offset(math.cos(f * math.pi / 180), math.sin(f * math.pi / 180)) * half;
    canvas.drawPath(Path()
      ..moveTo(tip.dx, tip.dy)
      ..lineTo(base.dx - s.dx, base.dy - s.dy)
      ..lineTo(base.dx + s.dx, base.dy + s.dy)
      ..close(), mark);
  }
  // the metres to the nearest, in coral, low on the left
  final m = trackerMetres(sc.dist);
  final big = math.max(18.0, math.min(size.height * 0.14, 64.0));
  final tp = TextPainter(
    textDirection: TextDirection.ltr,
    text: TextSpan(
      style: TextStyle(fontFamily: sans, color: _coral, fontWeight: FontWeight.w700, fontSize: big, height: 1),
      children: [
        TextSpan(text: m?.$1 ?? '--'),
        if (m != null) TextSpan(text: m.$2, style: TextStyle(fontSize: big * 0.55)),
        if (m != null) TextSpan(text: ' m', style: TextStyle(fontSize: big * 0.4)),
      ],
    ),
  )..layout();
  tp.paint(canvas, Offset(math.max(8, size.width * 0.03), size.height - tp.height - math.max(8, size.height * 0.03)));
  canvas.restore();
}

/// The round tracker's wave and its contacts' light: a wave out from the middle on each knock (the
/// speaker's while it sounds), crossing over 85 % of the knock; each contact lit as it reaches them,
/// fading over a second.
class ArraySweep {
  double _t = 0, _at = -1;
  final _litAt = <int, double>{};
  final _reached = <int>{};
  double? wave;

  /// [dt] s on; [reach] each contact's distance over the far ring's (null: nobody in that place).
  void step(double dt, List<double?> reach, {double? since}) {
    _t += dt;
    final at = since != null ? _t - since : (_at < 0 || _t - _at >= trackerKnockEvery ? _t : _at);
    if (_at < 0 || at - _at > trackerKnockEvery / 2) _reached.clear();
    _at = at;
    final k = (_t - _at) / (trackerKnockEvery * 0.85);
    final w = wave = k >= 0 && k <= 1 ? k * arrayWaveEnd : null;
    if (w == null) return;
    for (final (i, f) in reach.indexed) {
      if (f == null || _reached.contains(i) || w < f) continue;
      _reached.add(i);
      _litAt[i] = _t;
    }
  }

  double lit(int i) {
    final at = _litAt[i];
    return at == null ? 0 : (1 - (_t - at)).clamp(0.0, 1.0);
  }

  void forget(int i) {
    _litAt.remove(i);
    _reached.remove(i);
  }
}

/// An array's round tracker, filling what it is given; moving while on view with the app in front.
class ArrayTracker extends StatefulWidget {
  const ArrayTracker(this.array, {super.key, this.sensors, this.clock});
  final RadarArray array;

  /// The radars (a test's own); else the app's.
  final Map<String, MeshSensor>? sensors;
  final double Function()? clock;

  /// What it drew last (a debug build's, for a test).
  @visibleForTesting
  static ArrayTrackerScene? debugScene;

  @override
  State<ArrayTracker> createState() => _ArrayTrackerState();
}

class _ArrayTrackerState extends State<ArrayTracker> with SingleTickerProviderStateMixin {
  late final Ticker _ticker;
  final _sweep = ArraySweep();
  final _follow = TrackerFollow();
  final _litId = List<int>.filled(trackerFollowMax, 0);
  final _frame = ValueNotifier<int>(0);
  final _silent = ValueNotifier<bool>(false);
  double _readAt = -1;
  Duration _last = Duration.zero;
  bool _shown = false, _running = false, _holding = false;
  late ArrayTrackerScene _scene;

  Map<String, MeshSensor> get _sensors => widget.sensors ?? (App.ready ? App.I.m.sensors : const {});
  double _now() => widget.clock?.call() ?? (App.ready ? App.I.m.now : 0);

  @override
  void initState() {
    super.initState();
    _scene = _sceneNow(); // (before anything listens to _silent: never in the middle of a picture)
    _ticker = createTicker(_tick);
    AppFront.I.addListener(_apply);
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    _shown = pageShown(context);
    _apply();
  }

  @override
  void didUpdateWidget(ArrayTracker old) {
    super.didUpdateWidget(old);
    if (old.array != widget.array) {
      _follow.clear();
      _readAt = -1;
    }
  }

  void _apply() {
    if (!mounted) return;
    final run = _shown && AppFront.I.value;
    if (run != _running) {
      _running = run;
      if (run) {
        _last = Duration.zero;
        _follow.clear();
        _readAt = -1;
        _ticker.start();
      } else {
        _ticker.stop();
      }
    }
    final hold = run && TrackerSound.I.allowed();
    if (hold != _holding) {
      _holding = hold;
      hold ? TrackerSound.I.hold() : TrackerSound.I.release();
    }
  }

  void _mute() {
    final s = App.I.s;
    setState(() => s.sndMotion = !s.sndMotion);
    unawaited(s.save());
    App.I.m.changed();
    _apply();
  }

  /// The newest placing's time among its radars: a new reading when it moves on.
  double _readKey(double now) {
    var k = 0.0;
    for (final r in widget.array.radars) {
      final s = _sensors[r.node];
      if (s == null || s.personsAt(now).isEmpty) continue;
      k = math.max(k, s.saidAt > 0 ? s.saidAt : s.readAt);
    }
    return k;
  }

  void _tick(Duration el) {
    final dt = _last == Duration.zero ? 0.0 : math.min((el - _last).inMicroseconds / 1e6, 0.25);
    _last = el;
    final now = _now(), o = arrayNow(widget.array, _sensors, now);
    final dots = [for (final d in o.dots) if (d.range <= o.reach) SensePerson(d.x, d.y, 0)];
    final key = _readKey(now);
    if (dots.isEmpty) {
      _follow.clear();
    } else if (key != _readAt || !_follow.any) {
      _follow.read(dots, key > 0 ? key : now);
    }
    _readAt = key;
    _follow.expire(now, trackerStaleS);
    _follow.step(dt);
    for (final (i, s) in _follow.slots.indexed) {
      if (s.id == _litId[i]) continue;
      _litId[i] = s.id;
      _sweep.forget(i);
    }
    double? nearest;
    for (final s in _follow.slots) {
      if (s.id == 0) continue;
      final d = math.sqrt(s.x * s.x + s.y * s.y);
      if (nearest == null || d < nearest) nearest = d;
    }
    if (_holding) TrackerSound.I.beat(contact: nearest != null, metres: nearest, range: o.reach);
    _sweep.step(dt, [for (final s in _follow.slots) s.id == 0 ? null : math.min(1.0, math.sqrt(s.x * s.x + s.y * s.y) / o.reach)],
        since: _holding ? TrackerSound.I.sinceKnock() : null);
    _silent.value = o.heard == 0;
    _scene = ArrayTrackerScene(
      facings: [for (final r in widget.array.radars) r.facing.toDouble()],
      reach: o.reach,
      contacts: [
        for (final (i, s) in _follow.slots.indexed)
          if (s.id != 0) (Offset(s.x, s.y), _sweep.lit(i)),
      ],
      wave: _sweep.wave,
      dist: nearest,
    );
    assert(() {
      ArrayTracker.debugScene = _scene;
      return true;
    }());
    _frame.value++;
  }

  ArrayTrackerScene _sceneNow() {
    final now = _now(), o = arrayNow(widget.array, _sensors, now);
    _silent.value = o.heard == 0;
    return ArrayTrackerScene(facings: [for (final r in widget.array.radars) r.facing.toDouble()], reach: o.reach, dist: o.nearest);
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
    if (!_running) _scene = _sceneNow();
    final muted = App.ready && !App.I.s.sndMotion;
    return Stack(
      children: [
        Positioned.fill(
          child: RepaintBoundary(
            child: CustomPaint(key: const ValueKey('array-tracker'), painter: _Live(this), isComplex: true, willChange: true),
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
    );
  }
}

class _Live extends CustomPainter {
  _Live(this.s) : super(repaint: s._frame);
  final _ArrayTrackerState s;
  @override
  void paint(Canvas canvas, Size size) => paintArrayTracker(canvas, size, s._scene);
  @override
  bool shouldRepaint(_Live old) => old.s != s;
}
