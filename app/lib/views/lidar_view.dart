// A USB LiDAR (data/lidar.dart): its row in Sensors > USB and its own page, opened from that row.
// The page is a round plot, a true polar one: 0 degrees the LiDAR's front at the top, angles
// clockwise as the unit gives them, one scale in metres for every direction (no stretch), range
// rings labelled in metres. Every point is drawn where and when it really came, a point cloud that
// fades over the user's fade time; never a sweep line or a beam (the user: "no sweep bar ever").
// What moves or is new in front of it (off the learned background) is ringed and listed with its
// bearing and distance. A tap on the plot reads out the point there. PAUSE holds the picture, SAVE
// writes the last whole turn as CSV. The user picks the range, the fade, the front's offset, a
// near mask, a far limit, a least intensity, the points' shape, size (fixed, or by intensity or
// nearness) and colour (one, or by intensity), and the detections' colour; all kept. UNIT is the
// unit's own health: its turn rate and how steady it is, points, CRC errors, returns lost.
// Built of the app's own pieces (theme.dart); nothing scrolls, nothing pops up.
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart' show ValueListenable;
import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart';
import 'package:flutter/services.dart';

import '../data/lidar.dart';
import '../data/public_files.dart' show appOwnDir;
import '../data/share_out.dart';
import '../data/steady.dart' show timeNow;
import '../main.dart' show ReconPage;
import '../theme.dart';

/// The colours the points and the detections can take: no grey (grey says off).
const lidarColours = [C.teal, C.cyan, C.sky, C.green, C.lime, C.amber, C.orange, C.red, C.hot, C.pink, C.violet, C.purple];
const lidarColourNames = ['Teal', 'Cyan', 'Sky', 'Green', 'Lime', 'Amber', 'Orange', 'Red', 'Hot pink', 'Pink', 'Violet', 'Purple'];
Color lidarColour(int i) => lidarColours[i.clamp(0, lidarColours.length - 1)];

void openLidar(BuildContext context) => Navigator.of(context).push(
  MaterialPageRoute<void>(builder: (_) => const ReconPage(title: 'USB sensor', body: LidarPane())),
);

Tag lidarTag(Lidar l) => switch (l.state) {
  LidarState.live => const Tag('Live', color: C.green),
  LidarState.quiet => const Tag('No points', color: C.amber),
  LidarState.looking || LidarState.opening => const Tag('Looking', color: C.amber),
  LidarState.failed => const Tag('Not found', color: C.red),
  LidarState.off => const Tag('Off'),
};

/// Its row in Sensors > USB.
class LidarRow extends StatelessWidget {
  const LidarRow({super.key, this.about = true, this.now = true});
  final bool about, now;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Lidar.I,
    builder: (context, _) {
      final l = Lidar.I;
      final live = l.state == LidarState.live;
      return Tile(
        icon: Ph.circleDashed,
        color: live ? lidarColour(l.settings.pointColour) : C.muted,
        title: 'LiDAR',
        subtitle: about || now
            ? Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  if (about) const Text('LDROBOT LD06, LD19 or STL-27L on USB: a round radar, what moves or is new', style: T.meta),
                  if (about && now) const SizedBox(height: 3),
                  if (now) Text(live ? '${l.port} · ${l.hz.toStringAsFixed(1)} Hz · ${l.detector.found.length} found' : 'Open it to start', style: T.code),
                ],
              )
            : null,
        trailing: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (now && l.state != LidarState.off) ...[lidarTag(l), const SizedBox(width: 8)],
            const Icon(Ph.caretRight, size: 15, color: C.silkMark),
          ],
        ),
        onTap: () => openLidar(context),
      );
    },
  );
}

class LidarPane extends StatefulWidget {
  const LidarPane({super.key});
  @override
  State<LidarPane> createState() => _LidarPaneState();
}

/// What a tap on the plot read: the point nearest it, or the spot itself where there is none.
class LidarPick {
  const LidarPick(this.bearing, this.metres, {this.q, required this.at});
  final double bearing, metres;
  final int? q; // a point's intensity; null: a spot with no point
  final Offset at; // where it is on the plot, x right and y forward in metres
}

/// The plot's geometry for a size: its centre, its radius and pixels a metre, the same every way.
class LidarGeo {
  LidarGeo(Size size, this.s) : c = size.center(Offset.zero), r = size.shortestSide / 2 - 22 {
    px = r / s.rangeM;
    off = s.offset * math.pi / 180;
  }
  final LidarSettings s;
  final Offset c;
  final double r;
  late final double px, off;

  /// A place in metres (x right, y forward of the unit) on the screen.
  Offset place(double x, double y) {
    final a = math.atan2(x, y) + off, m = math.sqrt(x * x + y * y);
    return c + Offset(math.sin(a), -math.cos(a)) * m * px;
  }

  Offset ofPoint(LidarPoint p) {
    final t = p.angle * math.pi / 180 + off, d = p.mm / 1000 * px;
    return Offset(c.dx + math.sin(t) * d, c.dy - math.cos(t) * d);
  }

  /// A screen spot as a bearing on the display (degrees clockwise from the top) and metres out.
  (double, double) spot(Offset o) {
    final d = o - c;
    return ((math.atan2(d.dx, -d.dy) * 180 / math.pi + 360) % 360, d.distance / px);
  }
}

class _LidarPaneState extends State<LidarPane> with SingleTickerProviderStateMixin {
  final _frame = ValueNotifier<int>(0);
  final _pick = ValueNotifier<LidarPick?>(null);
  late final Ticker _ticker;
  int _tab = 0;
  bool _saving = false;

  @override
  void initState() {
    super.initState();
    Lidar.I.start();
    _ticker = createTicker((_) => _frame.value++)..start();
  }

  @override
  void dispose() {
    _ticker.dispose();
    _frame.dispose();
    _pick.dispose();
    Lidar.I.stop();
    super.dispose();
  }

  void _tap(Offset at, Size size) {
    final l = Lidar.I, g = LidarGeo(size, l.settings);
    LidarPoint? best;
    var bd = 16.0 * 16;
    for (final p in l.points) {
      if (l.now - p.t > l.settings.fadeMs || p.mm / 1000 > l.settings.rangeM) continue;
      final d = (g.ofPoint(p) - at).distanceSquared;
      if (d < bd) {
        bd = d;
        best = p;
      }
    }
    final b = best;
    if (b != null) {
      _pick.value = LidarPick((b.angle + l.settings.offset) % 360, b.mm / 1000, q: b.q, at: Offset(b.x, b.y));
    } else {
      final (bearing, m) = g.spot(at);
      final a = (bearing - l.settings.offset) * math.pi / 180;
      _pick.value = m > l.settings.rangeM ? null : LidarPick(bearing, m, at: Offset(math.sin(a) * m, math.cos(a) * m));
    }
    setState(() {});
  }

  Future<void> _save() async {
    final l = Lidar.I;
    if (l.lastTurn.isEmpty || _saving) return;
    setState(() => _saving = true);
    try {
      final path = await l.saveTurn((await appOwnDir()).path, timeNow());
      await shareFile(path, subject: 'LiDAR scan', sub: 'LiDAR');
    } catch (_) {
    } finally {
      if (mounted) setState(() => _saving = false);
    }
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final wide = box.maxWidth > box.maxHeight * 1.15;
      final radar = LayoutBuilder(
        builder: (context, b) => GestureDetector(
          onTapDown: (d) => _tap(d.localPosition, b.biggest),
          child: RepaintBoundary(
            child: CustomPaint(painter: LidarPainter(Lidar.I, _frame, _pick), child: const SizedBox.expand()),
          ),
        ),
      );
      final panel = ListenableBuilder(listenable: Lidar.I, builder: (context, _) => _panel(context));
      if (wide) {
        final side = math.min(box.maxHeight, box.maxWidth * 0.6);
        return Row(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            SizedBox(width: side, child: Padding(padding: const EdgeInsets.all(8), child: radar)),
            Expanded(child: Padding(padding: const EdgeInsets.fromLTRB(4, 8, 16, 8), child: panel)),
          ],
        );
      }
      final side = math.min(box.maxWidth, box.maxHeight * 0.5);
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          SizedBox(height: side, child: Padding(padding: const EdgeInsets.all(6), child: radar)),
          Expanded(child: Padding(padding: const EdgeInsets.fromLTRB(16, 4, 16, 8), child: panel)),
        ],
      );
    },
  );

  Widget _panel(BuildContext context) {
    final l = Lidar.I;
    final live = l.state == LidarState.live || l.state == LidarState.quiet;
    final pick = _pick.value;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            l.paused ? const Tag('Paused', color: C.amber) : lidarTag(l),
            const SizedBox(width: 10),
            Expanded(
              child: Text(
                live ? '${l.model} · ${l.hz.toStringAsFixed(1)} Hz · ${l.rate.round()} points/s' : l.status,
                style: T.code,
              ),
            ),
            if (live) ...[
              Btn(l.paused ? 'Resume' : 'Pause', icon: l.paused ? Ph.play : Ph.pause, onTap: () => l.setPaused(!l.paused)),
              const SizedBox(width: 6),
              Btn('Save', icon: Ph.downloadSimple, onTap: l.lastTurn.isEmpty || _saving ? null : _save),
            ] else
              Btn('Retry', icon: Ph.arrowClockwise, onTap: () => l.retry()),
          ],
        ),
        const SizedBox(height: 8),
        Row(
          children: [
            const Icon(Ph.crosshairSimple, size: 15, color: C.silk),
            const SizedBox(width: 8),
            Expanded(
              child: Text(
                pick == null
                    ? 'Tap the plot to read a point'
                    : '${pick.bearing.toStringAsFixed(1)}°  ${pick.metres.toStringAsFixed(3)} m  ${pick.q != null ? 'intensity ${pick.q}' : 'no point here'}',
                style: T.code.copyWith(color: pick == null ? C.muted : C.text),
              ),
            ),
            if (pick != null)
              Btn('Clear', kind: BtnKind.ghost, onTap: () {
                _pick.value = null;
                setState(() {});
              }),
          ],
        ),
        const SizedBox(height: 8),
        Seg<int>(
          items: const [(0, 'Found'), (1, 'View'), (2, 'Points'), (3, 'Colours'), (4, 'Unit')],
          value: _tab,
          onChanged: (v) => setState(() => _tab = v),
        ),
        const SizedBox(height: 10),
        Expanded(
          child: switch (_tab) {
            0 => _found(l),
            1 => _view(l),
            2 => _points(l),
            3 => _colours(l),
            _ => _unit(l),
          },
        ),
      ],
    );
  }

  // what is found, nearest first, as many as fit; the rest counted
  Widget _found(Lidar l) => LayoutBuilder(
    builder: (context, box) {
      if (l.state != LidarState.live && l.state != LidarState.quiet) return Text(l.status, style: T.body);
      if (l.detector.learning) return const Text('Learning what is there: anything that moves or turns up after this is found', style: T.body);
      final all = l.detector.found.toList()..sort((a, b) => a.distance.compareTo(b.distance));
      if (all.isEmpty) return const Text('Nothing moving or new. Something that stays for 20 s becomes part of the background.', style: T.body);
      final row = 34 * MediaQuery.textScalerOf(context).scale(14) / 14;
      var fit = math.max(1, (box.maxHeight / row).floor());
      if (all.length > fit) fit = math.max(1, fit - 1);
      final c = lidarColour(l.settings.detColour);
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          for (final d in all.take(fit))
            SizedBox(
              height: row,
              child: Row(
                children: [
                  Dot(c, size: 10),
                  const SizedBox(width: 10),
                  SizedBox(width: 44, child: Text('#${d.id}', style: T.code.copyWith(color: C.text))),
                  Expanded(child: Text(d.moving ? 'MOVING ${d.speed.toStringAsFixed(1)} m/s' : 'NEW', style: T.label.copyWith(color: d.moving ? c : C.soft))),
                  Text('${((d.bearing + l.settings.offset) % 360).round()}°', style: T.row),
                  const SizedBox(width: 14),
                  SizedBox(width: 70, child: Text('${d.distance.toStringAsFixed(2)} m', textAlign: TextAlign.right, style: T.row)),
                ],
              ),
            ),
          if (all.length > fit) Text('and ${all.length - fit} more', style: T.meta),
        ],
      );
    },
  );

  Widget _grid(List<Widget> cells) => Row(
    children: [
      for (final (i, w) in cells.indexed) ...[if (i > 0) const SizedBox(width: 6), Expanded(child: w)],
    ],
  );

  static String _m(double v) => v == v.roundToDouble() ? '${v.round()}' : v.toStringAsFixed(v * 10 == (v * 10).roundToDouble() ? 1 : 2);

  Widget _labelled(String label, Widget w) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [Text(label, style: T.label), const SizedBox(height: 6), w],
  );

  Widget _view(Lidar l) {
    final s = l.settings;
    void set(VoidCallback f) {
      f();
      l.saveSettings();
    }

    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        _labelled(
          'RANGE SHOWN, METRES',
          _grid([
            for (final r in const [1.0, 2.0, 4.0, 6.0, 8.0, 12.0])
              Btn(_m(r), kind: s.rangeM == r ? BtnKind.filled : BtnKind.tonal, expand: true, onTap: () => set(() => s.rangeM = r)),
            _Num(value: _m(s.rangeM), unit: 'm', decimal: true, onSet: (v) {
              if (v >= 0.2 && v <= 40) set(() => s.rangeM = v);
            }),
          ]),
        ),
        const SizedBox(height: 12),
        _labelled(
          'FADE, SECONDS',
          _grid([
            for (final f in const [250, 500, 1000, 1500, 3000, 6000])
              Btn(_m(f / 1000), kind: s.fadeMs == f ? BtnKind.filled : BtnKind.tonal, expand: true, onTap: () => set(() => s.fadeMs = f)),
            _Num(value: _m(s.fadeMs / 1000), unit: 's', decimal: true, onSet: (v) {
              if (v >= 0.05 && v <= 30) set(() => s.fadeMs = (v * 1000).round());
            }),
          ]),
        ),
        const SizedBox(height: 12),
        _grid([
          _labelled('MASK NEARER', _Num(value: _m(s.minMm / 1000), unit: 'm', decimal: true, onSet: (v) {
            if (v >= 0 && v <= 40) set(() => s.minMm = (v * 1000).round());
          })),
          _labelled('LIMIT, 0 NONE', _Num(value: _m(s.maxM), unit: 'm', decimal: true, onSet: (v) {
            if (v >= 0 && v <= 40) set(() => s.maxM = v);
          })),
          _labelled('LEAST INTENSITY', _Num(value: '${s.minQ}', unit: '/255', onSet: (v) {
            if (v >= 0 && v <= 255) set(() => s.minQ = v.round());
          })),
          _labelled('FRONT OFFSET', _Num(value: '${s.offset}', unit: '°', onSet: (v) => set(() => s.offset = v.round() % 360))),
        ]),
        const SizedBox(height: 12),
        Align(alignment: Alignment.centerLeft, child: Btn('Learn the background again', icon: Ph.arrowClockwise, onTap: l.relearn)),
      ],
    );
  }

  Widget _points(Lidar l) {
    final s = l.settings;
    void set(VoidCallback f) {
      f();
      l.saveSettings();
    }

    final pc = lidarColour(s.pointColour);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        _labelled(
          'SHAPE: ${LidarSettings.shapes[s.shape].toUpperCase()}',
          _grid([
            for (var i = 0; i < LidarSettings.shapes.length; i++)
              _Cell(on: i == s.shape, label: LidarSettings.shapes[i], onTap: () => set(() => s.shape = i), paint: (c, o, on) => drawLidarShape(c, i, [o.dx, o.dy], 9, on ? C.bg : pc)),
          ]),
        ),
        const SizedBox(height: 12),
        _labelled(
          'SIZE',
          _grid([
            for (var i = 0; i < LidarSettings.sizes.length; i++)
              _Cell(on: i == s.size, label: 'Size ${i + 1}', onTap: () => set(() => s.size = i), paint: (c, o, on) => drawLidarShape(c, s.shape, [o.dx, o.dy], LidarSettings.sizes[i], on ? C.bg : pc)),
          ]),
        ),
        const SizedBox(height: 12),
        _labelled('SIZE BY', Seg<int>(items: const [(0, 'Fixed'), (1, 'Intensity'), (2, 'Nearness')], value: s.sizeBy, onChanged: (v) => set(() => s.sizeBy = v))),
        const SizedBox(height: 12),
        _labelled('COLOUR BY', Seg<int>(items: const [(0, 'One colour'), (1, 'Intensity')], value: s.colourBy, onChanged: (v) => set(() => s.colourBy = v))),
        if (s.colourBy == 1) ...[
          const SizedBox(height: 8),
          Row(
            children: [
              for (final (i, w) in const ['faint', 'low', 'good', 'strong'].indexed) ...[
                Dot(lidarHeat[i]),
                const SizedBox(width: 5),
                Text(w, style: T.meta),
                const SizedBox(width: 14),
              ],
            ],
          ),
        ],
      ],
    );
  }

  Widget _swatches(int at, ValueChanged<int> pick) => LayoutBuilder(
    builder: (context, box) {
      final per = box.maxWidth > 520 ? 12 : 6;
      final rows = <Widget>[];
      for (var r = 0; r * per < lidarColours.length; r++) {
        rows.add(
          Padding(
            padding: const EdgeInsets.only(bottom: 6),
            child: _grid([
              for (var i = r * per; i < math.min(lidarColours.length, (r + 1) * per); i++)
                Semantics(
                  label: lidarColourNames[i],
                  selected: i == at,
                  button: true,
                  child: InkWell(
                    onTap: () => pick(i),
                    child: Container(
                      height: 40,
                      decoration: BoxDecoration(
                        color: lidarColours[i].withValues(alpha: i == at ? 1 : 0.25),
                        borderRadius: BorderRadius.circular(3),
                        border: Border.all(color: lidarColours[i], width: i == at ? 2 : 1),
                      ),
                      child: i == at ? const Icon(Ph.check, size: 18, color: C.bg) : null,
                    ),
                  ),
                ),
            ]),
          ),
        );
      }
      return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: rows);
    },
  );

  Widget _colours(Lidar l) {
    final s = l.settings;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text('POINTS: ${lidarColourNames[s.pointColour].toUpperCase()}${s.colourBy == 1 ? ' (COLOUR BY INTENSITY IS ON: POINTS TAB)' : ''}', style: T.label),
        const SizedBox(height: 6),
        _swatches(s.pointColour, (i) {
          s.pointColour = i;
          l.saveSettings();
        }),
        const SizedBox(height: 8),
        Text('DETECTIONS: ${lidarColourNames[s.detColour].toUpperCase()}', style: T.label),
        const SizedBox(height: 6),
        _swatches(s.detColour, (i) {
          s.detColour = i;
          l.saveSettings();
        }),
      ],
    );
  }

  Widget _unit(Lidar l) {
    final p = l.parser;
    String pct(int a, int b) => b == 0 ? '0' : (a * 100 / b).toStringAsFixed(a * 100 / b < 10 ? 2 : 1);
    final turn = l.lastTurn.length;
    final live = l.state == LidarState.live || l.state == LidarState.quiet;
    final rows = <(String, String)>[
      ('Model', live ? l.model : '-'),
      ('Adapter', live ? l.port : '-'),
      ('Link', live ? '${l.baud} baud, 8N1' : '-'),
      ('Turn rate', '${l.hz.toStringAsFixed(2)} Hz, ${(l.hz * 60).round()} rpm'),
      ('Motor steady', l.hzHigh > 0 ? '${l.hzLow.toStringAsFixed(2)} to ${l.hzHigh.toStringAsFixed(2)} Hz over 10 s' : '-'),
      ('Points a second', '${l.rate.round()}'),
      ('Points a turn', '$turn'),
      ('Angle step', turn > 0 ? '${(360 / turn).toStringAsFixed(2)}°' : '-'),
      ('Packets', '${p.good}'),
      ('CRC errors', '${p.bad} (${pct(p.bad, p.good + p.bad)}%)'),
      ('No return', '${pct(p.none, p.returns)}% of returns'),
      ('Mean intensity', turn > 0 ? '${l.meanQ.round()} of 255' : '-'),
      ('Unit clock', '${p.stamp} ms'),
      ('Kept on screen', '${l.points.length} points'),
    ];
    return LayoutBuilder(
      builder: (context, box) {
        final two = box.maxWidth > 420;
        Widget cell((String, String) r) => Padding(
          padding: const EdgeInsets.only(bottom: 7),
          child: Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              SizedBox(width: 118, child: Text(r.$1.toUpperCase(), style: T.silk)),
              Expanded(child: Text(r.$2, style: T.code.copyWith(color: C.text))),
            ],
          ),
        );
        final half = (rows.length / 2).ceil();
        return Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            if (two)
              Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Expanded(child: Column(children: [for (final r in rows.take(half)) cell(r)])),
                  const SizedBox(width: 12),
                  Expanded(child: Column(children: [for (final r in rows.skip(half)) cell(r)])),
                ],
              )
            else
              for (final r in rows) cell(r),
            const SizedBox(height: 6),
            const Text(
              'The LD06, LD19 and STL-27L take no commands over USB: they scan from power on at their own steady rate (about 10 Hz). '
              'Their speed is set only through the motor PWM pin, which the USB adapter does not reach, so there is no speed or scan mode to send.',
              style: T.meta,
            ),
          ],
        );
      },
    );
  }
}

/// A square choice with a picture in it (a shape, a size), lit when on.
class _Cell extends StatelessWidget {
  const _Cell({required this.on, required this.label, required this.onTap, required this.paint});
  final bool on;
  final String label;
  final VoidCallback onTap;
  final void Function(Canvas, Offset, bool on) paint;
  @override
  Widget build(BuildContext context) => Semantics(
    label: label,
    selected: on,
    button: true,
    child: Material(
      color: on ? C.accent : C.accent.withValues(alpha: 0.08),
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: on ? BorderSide.none : BorderSide(color: C.accent.withValues(alpha: 0.5))),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: onTap,
        child: SizedBox(height: 42, child: CustomPaint(painter: _CellPaint(paint, on))),
      ),
    ),
  );
}

class _CellPaint extends CustomPainter {
  _CellPaint(this.f, this.on);
  final void Function(Canvas, Offset, bool) f;
  final bool on;
  @override
  void paint(Canvas canvas, Size size) => f(canvas, size.center(Offset.zero), on);
  @override
  bool shouldRepaint(_CellPaint old) => true;
}

/// A number typed in place, on the number pad.
class _Num extends StatefulWidget {
  const _Num({required this.value, required this.unit, required this.onSet, this.decimal = false});
  final String value, unit;
  final bool decimal;
  final ValueChanged<double> onSet;
  @override
  State<_Num> createState() => _NumState();
}

class _NumState extends State<_Num> {
  late final _c = TextEditingController(text: widget.value);
  final _f = FocusNode();

  @override
  void initState() {
    super.initState();
    _f.addListener(() {
      if (!_f.hasFocus) _set();
    });
  }

  @override
  void didUpdateWidget(_Num old) {
    super.didUpdateWidget(old);
    if (!_f.hasFocus && _c.text != widget.value) _c.text = widget.value;
  }

  void _set() {
    final v = double.tryParse(_c.text.trim());
    if (v != null) widget.onSet(v);
  }

  @override
  void dispose() {
    _c.dispose();
    _f.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => TextField(
    controller: _c,
    focusNode: _f,
    textAlign: TextAlign.center,
    keyboardType: TextInputType.numberWithOptions(decimal: widget.decimal), // the number pad
    inputFormatters: [FilteringTextInputFormatter.allow(RegExp(widget.decimal ? r'^\d*\.?\d*' : r'^\d*'))],
    style: T.row,
    decoration: InputDecoration(suffixText: widget.unit, contentPadding: const EdgeInsets.symmetric(horizontal: 8, vertical: 11)),
    onSubmitted: (_) => _set(),
  );
}

/// A round range ring step for [range] metres: four to six rings.
double ringStep(double range) {
  for (final s in const [0.1, 0.2, 0.25, 0.5, 1.0, 2.0, 2.5, 5.0, 10.0]) {
    if (range / s <= 6) return s;
  }
  return 20;
}

/// Points coloured by intensity, faint to strong: they say how good each return is.
const lidarHeat = [C.sky, C.green, C.amber, C.red];

/// An intensity's class, 0 faint to 3 strong (the LD06 gives about 200 for a good return).
int lidarQClass(int q) => q < 60 ? 0 : (q < 120 ? 1 : (q < 180 ? 2 : 3));

/// Draws [xy] (x, y pairs) as [shape] ([LidarSettings.shapes]) of [size] pixels across, in [colour].
void drawLidarShape(Canvas canvas, int shape, List<double> xy, double size, Color colour) {
  if (xy.isEmpty) return;
  final paint = Paint()..color = colour;
  final h = size / 2;
  switch (shape) {
    case 0 || 1:
      paint
        ..strokeWidth = size
        ..strokeCap = shape == 0 ? StrokeCap.round : StrokeCap.square;
      canvas.drawRawPoints(ui.PointMode.points, Float32List.fromList(xy), paint);
    case 2: // a cross
      final l = Float32List(xy.length * 4);
      final a = h + 0.6;
      for (var i = 0, j = 0; i < xy.length; i += 2, j += 8) {
        final x = xy[i], y = xy[i + 1];
        l
          ..[j] = x - a
          ..[j + 1] = y
          ..[j + 2] = x + a
          ..[j + 3] = y
          ..[j + 4] = x
          ..[j + 5] = y - a
          ..[j + 6] = x
          ..[j + 7] = y + a;
      }
      paint.strokeWidth = math.max(1.2, size / 4);
      canvas.drawRawPoints(ui.PointMode.lines, l, paint);
    case 3 || 4: // a diamond (two triangles) or a triangle pointing up
      final diamond = shape == 3;
      final v = Float32List(xy.length * (diamond ? 6 : 3));
      final a = h + 0.5;
      for (var i = 0, j = 0; i < xy.length; i += 2) {
        final x = xy[i], y = xy[i + 1];
        if (diamond) {
          for (final c in [x, y - a, x + a, y, x - a, y, x, y + a, x + a, y, x - a, y]) {
            v[j++] = c;
          }
        } else {
          for (final c in [x, y - a, x + a, y + a * 0.8, x - a, y + a * 0.8]) {
            v[j++] = c;
          }
        }
      }
      canvas.drawVertices(ui.Vertices.raw(ui.VertexMode.triangles, v), BlendMode.dst, paint);
    default: // a ring
      final path = Path();
      final a = h + 0.6;
      for (var i = 0; i < xy.length; i += 2) {
        path.addOval(Rect.fromCircle(center: Offset(xy[i], xy[i + 1]), radius: a));
      }
      paint
        ..style = PaintingStyle.stroke
        ..strokeWidth = math.max(1, size / 5);
      canvas.drawPath(path, paint);
  }
}

/// The plot: a true polar one, one scale in metres every way. Every point where and when it came,
/// faded by its age; no sweep line, ever.
class LidarPainter extends CustomPainter {
  LidarPainter(this.l, Listenable frame, this.pick) : super(repaint: Listenable.merge([frame, pick]));
  final Lidar l;
  final ValueListenable<LidarPick?> pick;

  static const _fades = 8;

  @override
  void paint(Canvas canvas, Size size) {
    final s = l.settings;
    final g = LidarGeo(size, s);
    final c = g.c, r = g.r;
    if (r <= 10) return;
    final range = s.rangeM, px = g.px, off = g.off;
    final ring = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1
      ..color = C.line2;
    canvas.drawCircle(c, r, Paint()..color = C.panel);
    // spokes every 30 degrees, labelled outside
    for (var a = 0; a < 360; a += 30) {
      final t = a * math.pi / 180;
      final dir = Offset(math.sin(t), -math.cos(t));
      canvas.drawLine(c, c + dir * r, ring..color = a == 0 ? C.silkLine : C.line);
      _text(canvas, '$a°', c + dir * (r + 12), T.silk.copyWith(color: a == 0 ? C.soft : C.silk, fontSize: 10));
    }
    // range rings, labelled in metres along the top spoke
    final step = ringStep(range);
    ring.color = C.line2;
    for (var m = step; m <= range + 1e-6; m += step) {
      canvas.drawCircle(c, m * px, ring);
      _text(canvas, '${_LidarPaneState._m(m)} m', c + Offset(4, -m * px + 2), T.silk.copyWith(color: C.silk, fontSize: 10), left: true);
    }
    canvas.drawCircle(c, r, ring..color = C.silkLine);
    // the masked middle and the far limit, where they show
    if (s.minMm > 0 && s.minMm / 1000 < range) {
      canvas.drawCircle(c, s.minMm / 1000 * px, Paint()..color = C.bg.withValues(alpha: 0.6));
    }
    if (s.maxM > 0 && s.maxM < range) {
      canvas.drawCircle(c, s.maxM * px, Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 1
        ..color = C.amber.withValues(alpha: 0.6));
    }

    // points: grouped by fade step, colour class and size class, each group drawn at once
    final now = l.now, fade = math.max(1, s.fadeMs);
    final base = LidarSettings.sizes[s.size.clamp(0, LidarSettings.sizes.length - 1)];
    const qSize = [0.6, 0.85, 1.15, 1.5], nearSize = [1.6, 1.2, 0.9, 0.65];
    final groups = <int, List<double>>{};
    for (final p in l.points) {
      final age = now - p.t;
      if (age > fade) continue;
      final d = p.mm / 1000;
      if (d > range) continue;
      final qc = lidarQClass(p.q);
      final f = ((1 - age / fade) * _fades).floor().clamp(0, _fades - 1);
      final cc = s.colourBy == 1 ? qc : 0;
      final sc = switch (s.sizeBy) {
        1 => qc,
        2 => (d / range * 4).floor().clamp(0, 3),
        _ => 0,
      };
      final t = p.angle * math.pi / 180 + off;
      (groups[(f * 4 + cc) * 4 + sc] ??= [])
        ..add(c.dx + math.sin(t) * d * px)
        ..add(c.dy - math.cos(t) * d * px);
    }
    final pc = lidarColour(s.pointColour);
    final keys = groups.keys.toList()..sort(); // the faintest first, the newest on top
    for (final k in keys) {
      final sc = k % 4, cc = (k ~/ 4) % 4, f = k ~/ 16;
      final colour = (s.colourBy == 1 ? lidarHeat[cc] : pc).withValues(alpha: (f + 1) / _fades);
      final sz = base * switch (s.sizeBy) {
        1 => qSize[sc],
        2 => nearSize[sc],
        _ => 1.0,
      };
      drawLidarShape(canvas, s.shape, groups[k]!, sz, colour);
    }

    // the LiDAR itself, its front up
    final me = Path()
      ..moveTo(c.dx, c.dy - 8)
      ..lineTo(c.dx - 5, c.dy + 5)
      ..lineTo(c.dx + 5, c.dy + 5)
      ..close();
    canvas.save();
    canvas.translate(c.dx, c.dy);
    canvas.rotate(off);
    canvas.translate(-c.dx, -c.dy);
    canvas.drawPath(me, Paint()..color = C.text);
    canvas.restore();

    // what is found: ringed, a moving one filled with a line to where it will be in a second
    if (l.state == LidarState.live || l.state == LidarState.quiet) {
      final dc = lidarColour(s.detColour);
      final ringP = Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2
        ..color = dc;
      for (final d in l.detector.found) {
        if (d.distance > range) continue;
        final o = g.place(d.x, d.y);
        canvas.drawCircle(o, 11, ringP);
        if (d.moving) {
          canvas.drawCircle(o, 4.5, Paint()..color = dc);
          canvas.drawLine(o, g.place(d.x + d.vx, d.y + d.vy), ringP);
        }
        _text(canvas, '#${d.id}', o + const Offset(14, -14), T.code.copyWith(color: dc, fontSize: 11), left: true);
      }
    }

    // the point read by a tap: a crosshair and its numbers
    final pk = pick.value;
    if (pk != null) {
      final o = g.place(pk.at.dx, pk.at.dy);
      final cross = Paint()
        ..color = C.text
        ..strokeWidth = 1.4
        ..style = PaintingStyle.stroke;
      canvas.drawCircle(o, 7, cross);
      canvas.drawLine(o - const Offset(12, 0), o - const Offset(4, 0), cross);
      canvas.drawLine(o + const Offset(4, 0), o + const Offset(12, 0), cross);
      canvas.drawLine(o - const Offset(0, 12), o - const Offset(0, 4), cross);
      canvas.drawLine(o + const Offset(0, 4), o + const Offset(0, 12), cross);
      _text(canvas, '${pk.bearing.toStringAsFixed(1)}°  ${pk.metres.toStringAsFixed(2)} m', o + const Offset(14, 14), T.code.copyWith(color: C.text, fontSize: 11), left: true);
    }
  }

  void _text(Canvas canvas, String s, Offset at, TextStyle st, {bool left = false}) {
    final tp = TextPainter(text: TextSpan(text: s, style: st), textDirection: TextDirection.ltr)..layout();
    tp.paint(canvas, left ? at - Offset(0, tp.height / 2) : at - Offset(tp.width / 2, tp.height / 2));
    tp.dispose();
  }

  @override
  bool shouldRepaint(LidarPainter old) => false;
}
