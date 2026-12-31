// The Radiacode's gamma spectrum: the plot on a keV axis, its bars in a colour for their energy.
// Every nuclide (data/isotopes.dart) has its lines on it, thin, with a small name; those found are
// shaded and their names filled in, by themselves. A tap on a found one says what it is. Also the
// surroundings taken away and the spectrum handed on as a CSV. The plot is always on this screen,
// empty until the first read: nothing takes its place.
import 'dart:async';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/gestures.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:path_provider/path_provider.dart';

import '../data/isotopes.dart';
import '../data/radiacode.dart';
import '../data/share_out.dart';
import '../data/steady.dart';
import '../main.dart' show App, desktopApp;
import '../theme.dart';

/// Fewer counts than this and nothing is named yet.
const _enough = 1000;

/// The nuclide's colour: its place in [nuclides], so it keeps it from one read to the next.
Color nuclideColor(Nuclide n) {
  const c = [C.hot, C.green, C.amber, C.violet, C.red, C.lime, C.pink, C.sky, C.orange, C.person];
  return c[math.max(0, nuclides.indexOf(n)) % c.length];
}

/// The bars' colour at [keV]: red at the bottom of the range round to violet at the top.
Color energyColor(double keV) => HSVColor.fromAHSV(1, 280 * math.sqrt((keV / 3000).clamp(0.0, 1.0)), 0.85, 1).toColor();

/// How the spectrum is drawn, here and full screen alike.
class SpectrumLook extends ChangeNotifier {
  bool log = true;
  bool live = true; // LIVE, the default: only what has come in since it started
  // the keV on view while zoomed in; both 0: the whole range
  double from = 0, to = 0;
  bool get zoomed => to > 0;
  static const narrowest = 60.0;

  /// The window on a spectrum that ends at [full] keV.
  (double, double) window(double full) => zoomed && to - from < full ? (from.clamp(0.0, full - (to - from)).toDouble(), math.min(full, math.max(0.0, from) + (to - from))) : (0.0, full);

  /// [factor] over 1 zooms in, keeping the energy [at] (0..1 across the plot) where it is.
  void zoom(double factor, double full, {double at = 0.5}) {
    final (a, b) = window(full);
    _show(a + (b - a) * at - (b - a) / factor * at, (b - a) / factor, full);
  }

  /// The window moved along by [part] of its own width.
  void pan(double part, double full) {
    final (a, b) = window(full);
    _show(a + (b - a) * part, b - a, full);
  }

  void _show(double start, double span, double full) {
    final w = math.max(narrowest, span);
    if (w >= full) {
      from = to = 0;
    } else {
      from = start.clamp(0.0, full - w).toDouble();
      to = from + w;
    }
    notifyListeners();
  }

  void whole() {
    from = to = 0;
    notifyListeners();
  }
  Nuclide? picked;
  void set({bool? log, bool? live}) {
    this.live = live ?? this.live;
    this.log = log ?? this.log;
    notifyListeners();
  }

  void pick(Nuclide n) {
    picked = picked == n ? null : n;
    notifyListeners();
  }
}

final spectrumLook = SpectrumLook();

/// What the spectrum on hand says: its peaks, and the nuclides they look like.
(List<Peak>, List<Match>) _read(Radiacode r) {
  final s = r.spectrum;
  if (s == null || s.counts.length < 3 || s.total < _enough) return (const [], const []);
  // the last channel holds everything above the range: not a peak, not drawn
  final peaks = findPeaks(s, background: r.background).where((p) => p.keV < s.energy(s.counts.length - 2)).toList();
  return (peaks, identify(peaks));
}

/// The axis of a Radiacode's spectrum with nothing on it yet.
final _nothing = RcSpectrum(0, 0, 3, 0, List.filled(1024, 0));

/// Reads the spectrum from the detector while one of its screens is on view.
mixin _Watching<W extends StatefulWidget> on State<W> {
  @override
  void initState() {
    super.initState();
    Radiacode.I.spectrumViews++;
  }

  @override
  void dispose() {
    Radiacode.I.spectrumViews--;
    super.dispose();
  }
}

class RadiacodeSpectrumView extends StatefulWidget {
  const RadiacodeSpectrumView({super.key});
  @override
  State<RadiacodeSpectrumView> createState() => _State();
}

class _State extends State<RadiacodeSpectrumView> with _Watching {
  double? _at; // keV under the finger
  double _scale = 1, _x = 0; // the pinch so far, and where the fingers were

  /// Taps, drags, pinches and the wheel on a plot [width] wide of a spectrum ending at [full].
  Widget _handled(Widget child, double width, double full) {
    final look = spectrumLook;
    double part(double dx) => (dx / width).clamp(0.0, 1.0).toDouble();
    void read(Offset p) {
      final (a, b) = look.window(full);
      setState(() => _at = a + (b - a) * part(p.dx));
    }

    return Listener(
      onPointerSignal: (e) {
        if (e is PointerScrollEvent) look.zoom(e.scrollDelta.dy < 0 ? 1.25 : 0.8, full, at: part(e.localPosition.dx));
      },
      child: GestureDetector(
        behavior: HitTestBehavior.opaque,
        onTapUp: (d) => read(d.localPosition),
        onScaleStart: (d) {
          _scale = 1;
          _x = d.localFocalPoint.dx;
        },
        onScaleUpdate: (d) {
          final moved = d.localFocalPoint.dx - _x;
          _x = d.localFocalPoint.dx;
          if (d.scale != _scale) {
            look.zoom(d.scale / _scale, full, at: part(_x));
            _scale = d.scale;
          }
          // zoomed in a drag moves along; on the whole range it reads under the finger
          if (look.zoomed) {
            if (_at != null) setState(() => _at = null);
            look.pan(-moved / width, full);
          } else if (d.pointerCount == 1) {
            read(d.localFocalPoint);
          }
        },
        child: child,
      ),
    );
  }

  // listens itself: its parent makes it once
  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([Radiacode.I, spectrumLook]),
    builder: (context, _) => LayoutBuilder(builder: (context, box) => _body(box.maxHeight)),
  );

  Widget _body(double height) {
    final r = Radiacode.I, read = r.spectrum, bg = r.background, look = spectrumLook;
    final none = read == null || read.counts.length < 3;
    // the whole of it says what is there (the nuclides found); LIVE plots what came since it started
    final s = none ? _nothing : read;
    final live = look.live && !r.allTime;
    final shows = live ? (r.liveSpectrum ?? _nothing) : s;
    final coming = r.state == RcState.up && r.spectrumHeard != null && timeNow().difference(r.spectrumHeard!) < const Duration(seconds: 6);
    final wait = r.unheard ? 'Not heard' : (r.state == RcState.up ? 'Reading the spectrum...' : 'Connect the detector to read it');
    final scale = MediaQuery.textScalerOf(context).scale(14) / 14;
    final (net, _) = netCounts(shows, none || shows.seconds == 0 ? null : bg);
    final (peaks, found) = _read(r);
    final named = {for (final m in found) ...m.peaks};
    final room = height / scale;
    int channel(double keV) {
      var lo = 0, hi = s.counts.length - 1;
      while (lo < hi) {
        final mid = (lo + hi) >> 1;
        s.energy(mid) < keV ? lo = mid + 1 : hi = mid;
      }
      return lo;
    }

    final at = _at;
    final full = s.energy(s.counts.length - 2);
    final (start, end) = look.window(full);
    final picked = found.any((m) => m.nuclide == look.picked) ? look.picked : null;
    return _keys(full, LayoutBuilder(
      builder: (context, outer) {
        final shown = found.take(outer.maxWidth > 700 ? 6 : 3).toList();
        return Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            // what the finger is on, what the one tapped is, or how much has come in; on a
            // computer the zoom's buttons beside it
            if (room >= 220 || desktopApp || (live && room >= 110))
              Padding(
                padding: const EdgeInsets.only(bottom: 4),
                child: Row(
                  children: [
                    // reads coming in show in the count and time ticking; a stop is said
                    if (!coming) ...[const Tag('Waiting', color: C.amber), const SizedBox(width: 8)],
                    Expanded(
                      child: Text(
                        none
                            ? wait
                            : at != null
                            ? '${at.round()} keV: ${net[channel(at)].round()} counts'
                            : (picked != null
                                ? '${picked.name}, ${picked.what}: ${picked.lines.map((l) => '${l.$1.round()}').join(', ')} keV'
                                : (look.zoomed ? '${start.round()} to ${end.round()} keV' : '${shows.total} counts${live ? ' in' : ','} ${_span(shows.seconds)}${bg == null ? '' : ', less background'}')),
                        style: T.code.copyWith(color: C.soft),
                      ),
                    ),
                    if (live) ...[
                      const SizedBox(width: 6),
                      // a short pane has it as a tag, so the plot keeps its height
                      if (room >= 220 || desktopApp)
                        IntrinsicWidth(child: Seg<int>(items: const [(0, 'Restart')], value: -1, onChanged: (_) => r.restartLive()))
                      else
                        InkWell(onTap: r.restartLive, child: Tag('Restart', color: C.accent)),
                    ],
                    if (desktopApp) ...[
                      const SizedBox(width: 6),
                      _ZoomButton(Ph.minus, 'Zoom out', look.zoomed ? () => look.zoom(1 / 1.5, full) : null),
                      const SizedBox(width: 6),
                      _ZoomButton(Ph.plus, 'Zoom in', () => look.zoom(1.5, full)),
                    ],
                  ],
                ),
              ),
            Expanded(
              child: Panel(
                margin: EdgeInsets.zero,
                padding: const EdgeInsets.fromLTRB(4, 4, 4, 2),
                child: Stack(
                  fit: StackFit.expand,
                  children: [
                    LayoutBuilder(
                      builder: (context, box) => _handled(
                        CustomPaint(painter: SpectrumPlot(shows, net, start, end, look.log, at, found, picked, [for (final p in peaks) if (!named.contains(p)) p.keV], zoomed: look.zoomed), child: const SizedBox.expand()),
                        box.maxWidth,
                        full,
                      ),
                    ),
                    // no height for a line over the plot: LIVE's count and restart sit on its
                    // right, past where the peaks are
                    if (live && room < 110 && !desktopApp && !none)
                      Positioned(
                        top: 0,
                        right: 0,
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.end,
                          children: [
                            Text('${shows.total} in ${_span(shows.seconds)}', style: T.code.copyWith(color: C.soft, fontSize: 10)),
                            const SizedBox(height: 2),
                            InkWell(onTap: r.restartLive, child: Tag('Restart', color: C.accent)),
                          ],
                        ),
                      ),
                  ],
                ),
              ),
            ),
            // what was found, by itself (the smallest pane has it on the plot alone)
            if (room >= 110) const SizedBox(height: 6),
            if (room < 110) const SizedBox() else if (shown.isEmpty)
              Text(
                r.unheard ? Radiacode.notHeard : none ? wait : s.total < _enough ? 'Collecting: ${s.total} of $_enough counts' : (peaks.isEmpty ? 'No peak stands out yet' : 'No known nuclide matches the peaks'),
                style: T.meta,
              )
            else
              Seg<Nuclide?>(
                items: [for (final m in shown) (m.nuclide, '${m.nuclide.name.split(' ').first} ${(m.score * 100).round()}%')],
                value: picked,
                color: picked == null ? C.accent : nuclideColor(picked),
                onChanged: (n) => look.pick(n!),
              ),
            if (room >= 230) ...[
              const SizedBox(height: 6),
              Seg<int>(
                items: [(0, live ? 'Live' : (r.allTime ? 'All time' : 'Since reset')), (1, look.log ? 'Log' : 'Linear'), (2, 'All keV')],
                value: look.zoomed ? -1 : 2,
                onChanged: (v) {
                  switch (v) {
                    case 0:
                      // live, since reset, all time, round
                      if (r.allTime) {
                        r.showAllTime(false);
                        look.set(live: true);
                      } else if (look.live) {
                        look.set(live: false);
                      } else {
                        r.showAllTime(true);
                      }
                    case 1:
                      look.set(log: !look.log);
                    default:
                      look.whole();
                  }
                },
              ),
            ],
            if (room >= 360) ...[
              const SizedBox(height: 6),
              Seg<int>(
                items: const [(0, 'Background'), (1, 'Export CSV')],
                value: bg == null ? -1 : 0,
                onChanged: (v) {
                  if (v == 0 && bg != null) return unawaited(r.setBackground(null));
                  if (none) return; // nothing read yet to keep or hand on
                  unawaited(v == 0 ? r.setBackground(s) : _export(s));
                },
              ),
            ],
          ],
        );
      },
    ));
  }

  /// Ctrl or Cmd with + and - zoom as the buttons do, with 0 the whole range.
  Widget _keys(double full, Widget child) {
    if (!desktopApp) return child;
    final look = spectrumLook;
    return CallbackShortcuts(
      bindings: {
        for (final meta in [false, true]) ...{
          for (final k in [LogicalKeyboardKey.equal, LogicalKeyboardKey.add, LogicalKeyboardKey.numpadAdd]) SingleActivator(k, control: !meta, meta: meta): () => look.zoom(1.5, full),
          for (final k in [LogicalKeyboardKey.minus, LogicalKeyboardKey.numpadSubtract]) SingleActivator(k, control: !meta, meta: meta): () => look.zoom(1 / 1.5, full),
          SingleActivator(LogicalKeyboardKey.digit0, control: !meta, meta: meta): look.whole,
        },
      },
      child: Focus(autofocus: true, child: child),
    );
  }

  /// Seconds as they tick: 42 s, 10:02, 3:05:09.
  static String _span(int s) {
    String two(int v) => '$v'.padLeft(2, '0');
    if (s < 120) return '$s s';
    return s < 3600 ? '${s ~/ 60}:${two(s % 60)}' : '${s ~/ 3600}:${two(s ~/ 60 % 60)}:${two(s % 60)}';
  }

  Future<void> _export(RcSpectrum s) => shareCsv('radiacode-spectrum', [
    '# seconds ${s.seconds}, a0 ${s.a0}, a1 ${s.a1}, a2 ${s.a2}',
    'channel,keV,counts',
    for (var i = 0; i < s.counts.length; i++) '$i,${s.energy(i).toStringAsFixed(2)},${s.counts[i]}',
  ]);
}

/// [lines] as a CSV file named for now, handed on.
Future<void> shareCsv(String name, List<String> lines) async {
  try {
    final stamp = timeNow().toIso8601String().substring(0, 19).replaceAll(':', '-');
    final f = File('${(await getTemporaryDirectory()).path}/$name-$stamp.csv');
    await f.writeAsString('${lines.join('\n')}\n');
    await shareFile(f.path);
  } catch (e) {
    App.I.m.toast("couldn't export ($e)");
  }
}

/// A line's name on the plot: whose, its energy, where its line stands and where the name does.
class LineName {
  const LineName(this.nuclide, this.keV, this.line, this.at);
  final Nuclide nuclide;
  final double keV, line, at;
}

/// Flat colour throughout: no gradient, no glow.
class SpectrumPlot extends CustomPainter {
  SpectrumPlot(this.s, this.y, this.start, this.end, this.log, this.at, this.found, this.picked, this.unnamed, {this.zoomed = false});
  final bool zoomed;

  /// Peaks no nuclide claims (keV).
  final List<double> unnamed;
  final RcSpectrum s;
  final List<double> y;
  final double start, end; // keV at the left and right edges
  final bool log;
  final double? at;
  final List<Match> found;
  final Nuclide? picked;


  TextPainter _word(String t, Color color, {bool bold = false, double size = 10}) => TextPainter(
    text: TextSpan(text: t, style: T.code.copyWith(fontSize: size, color: color, fontWeight: bold ? FontWeight.w700 : FontWeight.w400, height: 1)),
    textDirection: TextDirection.ltr,
  )..layout();

  /// A name's width along the axis: they stand upright, side by side.
  static const _pitch = 10.5;

  /// Where names wanting [want] (in order along the axis) stand: as near as they can with
  /// [_pitch] between them, in the same order, so leaders never cross. Null: they don't all fit.
  static List<double>? _spread(List<double> want, double width) {
    if (want.length * _pitch > width) return null;
    // runs of names that touch, each centred on what its own want
    final runs = <(double, int)>[]; // sum of (want - place in run), how many
    double start((double, int) r) => (r.$1 / r.$2).clamp(_pitch / 2, width - _pitch / 2 - (r.$2 - 1) * _pitch).toDouble();
    for (final x in want) {
      var run = (x, 1);
      while (runs.isNotEmpty && start(runs.last) + runs.last.$2 * _pitch > start(run)) {
        final before = runs.removeLast();
        run = (before.$1 + run.$1 - run.$2 * before.$2 * _pitch, before.$2 + run.$2);
      }
      runs.add(run);
    }
    return [
      for (final r in runs)
        for (var i = 0; i < r.$2; i++) start(r) + i * _pitch,
    ];
  }

  /// The names on a plot [width] wide showing [start] to [end] keV. Every line of a nuclide in
  /// [found], and each other one's strongest line on view; [zoomed] in, every line on view. The
  /// ones that matter are taken first (found, then strongest lines, then the rest by strength);
  /// one that would not fit, or would push a name too far from its line, is left out, so no two
  /// ever sit on each other. [every] false (a very short plot): the found ones alone.
  static List<LineName> names(double start, double end, double width, Set<Nuclide> found, {bool zoomed = false, bool every = true}) {
    final all = <(int, double, Nuclide, double)>[]; // rank, strength, whose, keV
    for (final n in nuclides) {
      final main = home(n, end, start);
      for (final (e, strength) in n.lines) {
        if (e < start || e > end) continue;
        final here = found.contains(n);
        if (!here && (!every || (!zoomed && e != main))) continue;
        all.add((here ? 0 : (e == main ? 1 : 2), strength, n, e));
      }
    }
    all.sort((a, b) => a.$1 != b.$1 ? a.$1.compareTo(b.$1) : b.$2.compareTo(a.$2));
    double line(double e) => width * (e - start) / (end - start);
    // how far a name may be from its line: a found one's anywhere it has to
    double reach(int rank) => rank == 0 ? width : (rank == 1 ? 110 : 40);
    var taken = <(int, double, Nuclide, double)>[];
    var places = <double>[];
    for (final one in all) {
      final next = [...taken, one]..sort((a, b) => a.$4.compareTo(b.$4));
      final at = _spread([for (final n in next) line(n.$4)], width);
      if (at == null || [for (var i = 0; i < next.length; i++) (at[i] - line(next[i].$4)).abs() <= reach(next[i].$1)].contains(false)) continue;
      taken = next;
      places = at;
    }
    return [for (var i = 0; i < taken.length; i++) LineName(taken[i].$3, taken[i].$4, line(taken[i].$4), places[i])];
  }

  /// A nuclide's strongest line on view.
  static double? home(Nuclide n, double end, [double start = 0]) {
    (double, double)? best;
    for (final l in n.lines) {
      if (l.$1 >= start && l.$1 <= end && (best == null || l.$2 > best.$2)) best = l;
    }
    return best?.$1;
  }

  @override
  void paint(Canvas canvas, Size size) {
    // a short plot gives its axis and its names less room, and names only what was found
    final every = size.height >= 110;
    final axis = size.height < 90 ? 12.0 : 16.0, labels = math.min(46.0, size.height * 0.38);
    final w = size.width, base = size.height - axis, h = base - labels;
    final n = y.length - 1; // not the overflow channel
    double x(double keV) => w * (keV - start) / (end - start);
    canvas.clipRect(Offset.zero & size);
    double scaled(double v) => v <= 0 ? 0 : (log ? math.log(1 + v) : v);

    // one bar a pixel column: the most of the channels in it
    final cols = math.max(1, w.floor());
    final col = List<double>.filled(cols, 0);
    var top = 1.0;
    for (var c = 0; c < n; c++) {
      final a = x(s.energy(c)), b = x(s.energy(c + 1));
      if (b < 0 || a >= cols) continue;
      for (var i = math.max(0, a.floor()); i <= math.min(cols - 1, math.max(a.floor(), b.ceil() - 1)); i++) {
        col[i] = math.max(col[i], y[c]);
      }
      top = math.max(top, y[c]);
    }

    final grid = Paint()..color = C.line2;
    // round numbers, as many as fit
    final step = const [10, 20, 50, 100, 250, 500, 1000].firstWhere((v) => (end - start) / v <= math.max(2, w / 70), orElse: () => 1000);
    for (var e = (start / step).ceil() * step; e < end; e += step) {
      canvas.drawLine(Offset(x(e.toDouble()), labels), Offset(x(e.toDouble()), base), grid);
      final p = _word('$e', C.muted);
      p.paint(canvas, Offset((x(e.toDouble()) - p.width / 2).clamp(0.0, math.max(0.0, w - p.width)), base + 3));
    }

    // the peaks that belong to a nuclide found
    final bands = <(double, double, Nuclide)>[
      for (final m in found)
        if (picked == null || m.nuclide == picked)
          for (final p in m.peaks) (p.keV - peakWidth(p.keV) / 2, p.keV + peakWidth(p.keV) / 2, m.nuclide),
    ];
    for (final (a, b, nuc) in bands) {
      canvas.drawRect(Rect.fromLTRB(x(a), labels, x(b), base), Paint()..color = nuclideColor(nuc).withValues(alpha: 0.18));
    }
    final bar = Paint();
    for (var i = 0; i < cols; i++) {
      final keV = start + (end - start) * (i + 0.5) / cols;
      Nuclide? in_;
      for (final (a, b, nuc) in bands) {
        if (keV >= a && keV <= b) {
          in_ = nuc;
          break;
        }
      }
      bar.color = in_ != null ? nuclideColor(in_) : energyColor(keV).withValues(alpha: 0.7);
      final bh = h * scaled(col[i]) / scaled(top);
      canvas.drawRect(Rect.fromLTWH(i.toDouble(), base - bh, 1.2, bh), bar);
    }

    // every nuclide's lines, thin; those of one found stronger
    final here = {for (final m in found) m.nuclide};
    for (final nuc in nuclides) {
      final strong = nuc == picked || (picked == null && here.contains(nuc));
      final paint = Paint()..color = nuclideColor(nuc).withValues(alpha: strong ? 1 : 0.5);
      for (final (e, _) in nuc.lines) {
        if (e >= start && e <= end) canvas.drawRect(Rect.fromLTWH(x(e), labels, strong ? 1.6 : 0.7, h), paint);
      }
    }
    // and small upright names over them
    for (final LineName(nuclide: nuc, line: lx, at: cx) in names(start, end, w, here, zoomed: zoomed, every: every)) {
      final strong = nuc == picked || (picked == null && here.contains(nuc));
      final c = nuclideColor(nuc);
      final p = _word(nuc.name.split(' ').first, strong ? C.bg : c, bold: strong, size: 9);
      final deep = math.min(p.width + 4, labels - 3);
      // a leader only where the name had to move off its line
      if ((cx - lx).abs() > 1) {
        canvas.drawLine(Offset(cx, deep), Offset(lx, labels), Paint()
          ..color = c.withValues(alpha: strong ? 1 : 0.5)
          ..strokeWidth = 0.7);
      }
      canvas.save();
      canvas.translate(cx - 5, deep);
      canvas.rotate(-math.pi / 2);
      // a short plot draws the name smaller rather than cut
      final fit = math.min(1.0, (deep - 2) / p.width);
      if (strong) canvas.drawRect(Rect.fromLTWH(0, 0, p.width * fit + 4, 10), Paint()..color = c);
      canvas.translate(2, 0.5);
      canvas.scale(fit);
      p.paint(canvas, Offset.zero);
      canvas.restore();
    }
    for (final e in unnamed) {
      if (e >= start && e <= end) canvas.drawRect(Rect.fromLTWH(x(e) - 1, base - 5, 2, 5), Paint()..color = C.text);
    }
    canvas.drawRect(Rect.fromLTWH(0, base, w, 1), Paint()..color = C.line2);
    if (at case final a? when a >= start && a <= end) canvas.drawRect(Rect.fromLTWH(x(a), labels, 1, h), Paint()..color = C.text);
  }

  @override
  bool shouldRepaint(SpectrumPlot old) => true;
}

/// A small square button of the app's (sense_max.dart's full screen one).
class _ZoomButton extends StatelessWidget {
  const _ZoomButton(this.icon, this.tip, this.onTap);
  final IconData icon;
  final String tip;
  final VoidCallback? onTap;
  @override
  Widget build(BuildContext context) => Tooltip(
    message: tip,
    child: Material(
      color: C.panel2,
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(8), side: const BorderSide(color: C.line)),
      clipBehavior: Clip.antiAlias,
      child: InkWell(onTap: onTap, child: Padding(padding: const EdgeInsets.all(6), child: Icon(icon, size: 16, color: onTap == null ? C.faint : C.text))),
    ),
  );
}
