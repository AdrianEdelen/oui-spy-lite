// SPIN SWEEP: the Recon's Foxhunter with a directional antenna (the yagi-24). The hunter
// turns once in place; the Recon bins the target's RSSI by its IMU heading (`fox sweep`,
// FOXSWEEP lines, recon_ctl.dart) and gives the bearing: the power-weighted centre of the
// lobe within 3 dB of the peak. Shown as a flat chart, heading left to right, signal up.
// Headings are relative to the way the Recon faced when the sweep started (no compass on
// the board), so afterwards the panel says how far to turn to face the bearing. With GPS (the
// source the settings pick, phone or the Recon's own) the Recon learns true north from a short
// straight walk and crosses the bearings of sweeps from different spots (FOXGEO): the lines and
// where they cross go on FIND IT's map with the walk (fox_map.dart), and this panel says it.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/blue_modes.dart';
import '../theme.dart';

class FoxSweepPanel extends StatefulWidget {
  const FoxSweepPanel({super.key, this.board});
  final Board? board; // Board.I unless given (tests)
  @override
  State<FoxSweepPanel> createState() => _FoxSweepPanelState();
}

class _FoxSweepPanelState extends State<FoxSweepPanel> {
  Board get b => widget.board ?? Board.I;
  Timer? _poll;
  int _tick = 0;
  String _was = '';

  @override
  void initState() {
    super.initState();
    b.foxSweep();
    // fast while it sweeps and while the turn readout matters, slow when idle
    _poll = Timer.periodic(const Duration(milliseconds: 350), (_) {
      final s = b.ctl.sweep;
      _tick++;
      if (s == null || s.sweeping || s.done || _tick % 6 == 0) b.foxSweep();
    });
    b.addListener(_changed);
  }

  @override
  void dispose() {
    _poll?.cancel();
    b.removeListener(_changed);
    super.dispose();
  }

  bool _facing = false;

  void _changed() {
    final s = b.ctl.sweep;
    final st = s?.state ?? '';
    if (st == 'done' && _was == 'sweeping') HapticFeedback.heavyImpact();
    _was = st;
    // after the spin: a buzz each time the Recon comes round to face the best signal
    if (s != null && s.done && s.fix) {
      final a = s.turn.abs();
      if (!_facing && a <= 5) {
        _facing = true;
        HapticFeedback.mediumImpact();
      } else if (_facing && a > 12) {
        _facing = false;
      }
    }
  }

  Future<void> _toggle(FoxSweep? s) async {
    HapticFeedback.selectionClick();
    await b.foxSweep(s?.sweeping == true ? 'stop' : 'start');
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: b,
      builder: (_, _) {
        final s = b.ctl.sweep;
        final g = b.ctl.geo;
        final noImu = s != null && !s.imu;
        final sweeping = s?.sweeping == true, done = s?.done == true;
        final qc = switch (s?.quality) {
          'GOOD' => C.green,
          'FAIR' => C.amber,
          _ => C.red,
        };
        final turn = s == null ? 0 : s.turn.round();
        final onIt = turn.abs() <= 5;
        return Panel(
          edge: sweeping ? C.green : null,
          padding: const EdgeInsets.fromLTRB(12, 12, 12, 12),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SizedBox(
                height: 150,
                child: CustomPaint(painter: _SweepChart(s), size: Size.infinite),
              ),
              const SizedBox(height: 12),
              Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  _Stat(
                    sweeping ? 'TURNED' : 'BEARING',
                    sweeping
                        ? '${s!.turned}/360'
                        : (s?.fix == true
                              ? (g?.trueBearing != null
                                    ? '${g!.trueBearing!.round().toString().padLeft(3, '0')}°T'
                                    : '${s!.bearing.round().toString().padLeft(3, '0')}°')
                              : '--'),
                    sweeping ? C.text : (s?.fix == true ? C.amber : C.muted),
                    sub: !sweeping && s?.fix == true ? '${s!.quality} ${g?.trueBearing != null ? 'TRUE' : 'REL'}' : null,
                    subColor: qc,
                  ),
                  _Stat(
                    sweeping ? (s!.rate.abs() > 60 ? 'SLOWER' : 'ADVERTS') : 'BEST SIGNAL',
                    sweeping
                        ? '${s!.n}'
                        : (done && s!.fix ? (onIt ? 'ON IT' : '${turn > 0 ? 'R' : 'L'} ${turn.abs()}°') : '--'),
                    sweeping
                        ? (s!.rate.abs() > 60 ? C.amber : C.text)
                        : (done && s!.fix ? (onIt ? C.green : C.text) : C.muted),
                  ),
                  _Stat(
                    'LOBE',
                    s?.fix == true ? '${s!.width}°' : '--',
                    s?.fix == true ? C.text : C.muted,
                    sub: s?.fix == true ? '+${s!.contrast} dB' : null,
                  ),
                ],
              ),
              const SizedBox(height: 12),
              Btn(
                noImu ? 'No IMU on this Recon' : (sweeping ? 'Stop sweep' : (done ? 'Sweep again' : 'Start sweep')),
                icon: sweeping ? Ph.stop : Ph.arrowClockwise,
                color: sweeping ? C.red : C.accent,
                kind: sweeping ? BtnKind.tonal : BtnKind.filled,
                expand: true,
                onTap: noImu ? null : () => _toggle(s),
              ),
              const SizedBox(height: 8),
              Text(
                sweeping
                    ? 'Turn once on the spot, slowly (about 30° a second). It stops by itself after a full turn.'
                    : done && s!.fix
                    ? 'The amber line is where the signal was best. ${g?.trueBearing != null ? 'Bearing true (north from the GPS).' : 'Bearing from the way you faced at the start.'} Turn ${onIt ? 'no further: you face it' : '${turn > 0 ? 'right' : 'left'} ${turn.abs()}°'} and walk.${s.quality == 'WEAK' ? ' Weak lobe: the target may be close, behind cover, or the omni is fitted.' : ''}'
                    : 'Fit the yagi, hold it level, start, and turn once in place. The Recon logs the signal against its heading.',
                style: T.meta.copyWith(fontSize: 12),
              ),
              if (g != null) ..._geo(g),
            ],
          ),
        );
      },
    );
  }
}

/// Where the bearings cross: the GPS part of the sweep (FOXGEO), in words (the lines and the
/// crossing are on FIND IT's map, fox_map.dart).
extension on _FoxSweepPanelState {
  List<Widget> _geo(FoxGeo g) {
    final lines = g.lines;
    final drawn = lines.where((l) => l.brg != null).toList();
    final eLat = g.estLat;
    final north = g.north
        ? 'North from ${g.how == 'set' ? 'a set heading' : 'your GPS track'}, ${_age(g.northAgeS)} ago.'
        : (g.pos ? 'No north yet: walk a few steps with the yagi pointing ahead.' : 'No GPS fix: bearings stay relative to where each sweep started.');
    final status = eLat != null
        ? 'Target about ${g.estDist == null ? '' : '${g.estDist!.round()} m at ${g.estBrg!.round()}° true, '}±${g.estErr.round()} m, from ${lines.length} sweeps. The lines and where they cross (the pink fox) are on the hunt map.'
        : (drawn.length >= 2
              ? 'The lines do not cross well: sweep again from a spot well to the side (a third of the distance or more).'
              : (drawn.length == 1 ? 'One line, on the hunt map. Move well to the side (a third of the distance or more) and sweep again for a fix.' : ''));
    return [
      const SizedBox(height: 12),
      Row(
        children: [
          Icon(Ph.compass, size: 15, color: g.north ? C.green : C.amber),
          const SizedBox(width: 8),
          Expanded(child: Text(north, style: T.meta.copyWith(fontSize: 12, color: g.north ? C.soft : C.amber))),
        ],
      ),
      if (status.isNotEmpty) ...[
        const SizedBox(height: 6),
        Text(status, style: T.meta.copyWith(fontSize: 12, color: eLat != null ? C.green : C.muted)),
      ],
      if (lines.isNotEmpty) ...[
        const SizedBox(height: 8),
        Btn('Clear lines', icon: Ph.eraser, kind: BtnKind.ghost, color: C.muted, expand: true, onTap: () => b.foxSweep('lines')),
      ],
    ];
  }

  static String _age(int s) => s < 60 ? '${s}s' : '${(s / 60).round()} min';
}

class _Stat extends StatelessWidget {
  const _Stat(this.label, this.value, this.color, {this.sub, this.subColor = C.muted});
  final String label, value;
  final Color color;
  final String? sub;
  final Color subColor;
  @override
  Widget build(BuildContext context) => Expanded(
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(label, style: T.silk),
        const SizedBox(height: 2),
        Text(value, style: T.num.copyWith(fontSize: 24, color: color)),
        if (sub != null) Text(sub!, style: T.silk.copyWith(color: subColor)),
      ],
    ),
  );
}

/// RSSI against heading on flat axes: bars = the peak per bin, line = smoothed,
/// green bars = the lobe, amber line = the bearing, cyan caret = the way the Recon faces now.
class _SweepChart extends CustomPainter {
  _SweepChart(this.s);
  final FoxSweep? s;
  static const _range = 40; // dB shown, down from the top

  @override
  void paint(Canvas c, Size size) {
    const axisH = 22.0;
    final w = size.width, h = size.height - axisH;
    final grid = Paint()
      ..color = C.silkLine
      ..strokeWidth = 1;
    // frame and the 90 deg lines
    c.drawLine(Offset(0, h), Offset(w, h), grid);
    for (var q = 1; q < 4; q++) {
      final x = w * q / 4;
      for (var y = 0.0; y < h; y += 6) {
        c.drawLine(Offset(x, y), Offset(x, math.min(y + 3, h)), grid);
      }
    }
    for (var q = 0; q <= 4; q++) {
      final tp = TextPainter(
        text: TextSpan(text: '${q * 90}°', style: T.silk.copyWith(fontSize: 9.5)),
        textDirection: TextDirection.ltr,
      )..layout();
      final x = (w * q / 4 - (q == 0 ? 0 : (q == 4 ? tp.width : tp.width / 2)));
      tp.paint(c, Offset(x, h + 9));
    }
    final s = this.s;
    if (s == null || s.state == 'idle') return;
    final bins = s.bins;
    if (bins.isEmpty) return;
    final n = bins.length;
    final heard = bins.whereType<int>();
    final top = (heard.isEmpty ? -40 : heard.reduce(math.max)) + 2;
    final bot = top - _range;
    double y(num v) => h - ((v.clamp(bot, top) - bot) / _range) * h;
    final bw = w / n;
    final fw = s.smooth;
    final sm = fw.length == n ? [for (final v in fw) v?.toDouble()] : _smooth(bins);
    final pk = sm.whereType<double>().fold<double>(-200, math.max);
    final cur = ((s.rel / 360 * n).round()) % n;
    for (var i = 0; i < n; i++) {
      final v = bins[i];
      if (v == null) continue;
      final col = s.sweeping && i == cur
          ? C.text
          : (s.fix && sm[i] != null && sm[i]! >= pk - 3 ? C.green : C.sky.withValues(alpha: 0.55));
      c.drawRect(Rect.fromLTRB(i * bw + bw * 0.15, math.min(y(v), h - 2), (i + 1) * bw - bw * 0.15, h), Paint()..color = col);
    }
    // smoothed line, broken where nothing was heard
    final line = Paint()
      ..color = C.text
      ..strokeWidth = 1.5
      ..style = PaintingStyle.stroke;
    Path? p;
    for (var i = 0; i <= n; i++) {
      final v = sm[i % n];
      if (v == null) {
        if (p != null) c.drawPath(p, line);
        p = null;
        continue;
      }
      final o = Offset((i + 0.5) * bw, y(v));
      p == null ? p = (Path()..moveTo(o.dx, o.dy)) : p.lineTo(o.dx, o.dy);
    }
    if (p != null) c.drawPath(p, line);
    if (s.fix && s.done) {
      final bx = s.bearing / 360 * w;
      final tp = TextPainter(
        text: TextSpan(text: 'BEST', style: T.silk.copyWith(fontSize: 9.5, color: C.amber, fontWeight: FontWeight.w700)),
        textDirection: TextDirection.ltr,
      )..layout();
      tp.paint(c, Offset((bx + 4 + tp.width > w ? bx - 4 - tp.width : bx + 4), 0));
      c.drawLine(
        Offset(bx, 0),
        Offset(bx, h),
        Paint()
          ..color = C.amber
          ..strokeWidth = 2,
      );
    }
    // the way the Recon faces now
    final hx = s.rel / 360 * w;
    final caret = Path()
      ..moveTo(hx, h + 1)
      ..lineTo(hx - 5, h + 8)
      ..lineTo(hx + 5, h + 8)
      ..close();
    c.drawPath(caret, Paint()..color = C.accent);
  }

  /// For a Recon build that sends no smoothed bins: 1-2-1 over heard neighbours, as power.
  static List<double?> _smooth(List<int?> b) {
    final n = b.length;
    return [
      for (var i = 0; i < n; i++)
        if (b[i] == null)
          null
        else
          () {
            var p = 0.0, w = 0.0;
            for (var k = -1; k <= 1; k++) {
              final v = b[(i + k + n) % n];
              if (v == null) continue;
              final wk = k == 0 ? 2.0 : 1.0;
              p += wk * math.pow(10, v / 10);
              w += wk;
            }
            return 10 * math.log(p / w) / math.ln10;
          }(),
    ];
  }

  @override
  bool shouldRepaint(_SweepChart o) => o.s != s;
}
