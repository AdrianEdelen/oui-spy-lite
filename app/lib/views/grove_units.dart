// The Grove port's units, each on a panel of its own over its other readings (the Grove view,
// sensors_view.dart, lays them out): a thermal camera's picture, a distance across its range, a
// weight with its tare, a temperature, the air with what it means, light and the meters, presence
// and motion, a level, a compass, a colour, a joystick, a clock. M5Stack's UnitV2 camera has a
// view of its own (GroveCamView): what its function finds over its picture's frame, and its
// functions to pick from; so have its MIDI units, the Unit Synth and the Unit MIDI (grove_midi.dart):
// keys and pads to play. The Recon's SENSORS screen draws each unit the same way
// (app_sensors.cpp), so the two read alike.
//
// A thermal frame comes as one SENSOR line (the Recon's sensors.cpp, thermal_img.h):
//   {"s":"mlx90640","a":51,"tmax":34.80,"tmin":21.45,"tc":29.10,"amb":24.30,"cols":32,"rows":24,"px":"<base64>"}
// px: cols * rows bytes, row by row from the top left, 0 at tmin and 255 at tmax.
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart' show TargetPlatform, defaultTargetPlatform, setEquals;
import 'package:flutter/gestures.dart' show kPrimaryButton;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:url_launcher/url_launcher.dart';

import '../data/blue_modes.dart' show Board;
import '../data/car_screen.dart' show CarScreen, layoutBars;
import '../data/desk.dart' show DeskWindow, thisMachine;
import '../data/midi_names.dart';
import '../data/recon_ctl.dart';
import '../data/steady.dart';
import '../data/temp_unit.dart';
import '../main.dart' show App, desktopApp;
import '../theme.dart';
import 'sense_max.dart' show SenseMaxButton;
import 'shown.dart';

part 'grove_midi.dart';

// ---------------------------------------------------------------- thermal palettes

/// The heat palette, cold to hot: indigo, violet, hot pink, orange, yellow, near white. The
/// Recon's own SENSORS screen draws with the same stops (thermal_img.h).
const thermalStops = <(int, Color)>[
  (0, Color(0xFF0C0630)),
  (64, Color(0xFF6010C8)),
  (128, Color(0xFFFF208C)),
  (192, Color(0xFFFF9614)),
  (232, Color(0xFFFFE63C)),
  (255, Color(0xFFFFFFE6)),
];

/// The rainbow palette: deep blue through cyan, green, yellow and red to hot pink, the most
/// colours to a degree (app_sensors.cpp, k_rainbow).
const rainbowStops = <(int, Color)>[
  (0, Color(0xFF100060)),
  (42, Color(0xFF2828FF)),
  (85, Color(0xFF00C8FF)),
  (128, Color(0xFF1EFF64)),
  (170, Color(0xFFFFEB00)),
  (213, Color(0xFFFF3C00)),
  (255, Color(0xFFFF28C8)),
];

/// The thermal pictures' palettes, in the Recon's order: heat, white hot (cold black to hot
/// white, the camera's own look), rainbow.
const thermalPalettes = <String>['Heat', 'White hot', 'Rainbow'];

/// The palette the thermal pictures are drawn in, kept while the app runs (as the Recon keeps
/// its own while it is on).
final thermalPalette = ValueNotifier<int>(0);

/// What a thermal view is drawn by besides its frames: its palette, °F or °C.
final _thermalLook = Listenable.merge([thermalPalette, tempFahrenheit]);

/// A byte's colour on [stops], worked out exactly as the Recon works it out (whole numbers,
/// each channel from the stop below toward the stop above).
Color _onStops(List<(int, Color)> stops, int v) {
  v = v.clamp(0, 255);
  var k = 0;
  while (k < stops.length - 2 && v > stops[k + 1].$1) {
    k++;
  }
  final (a, ca) = stops[k];
  final (z, cz) = stops[k + 1];
  final span = math.max(1, z - a), f = (v - a).clamp(0, span);
  int ch(double x, double y) {
    final p = (x * 255).round(), q = (y * 255).round();
    return p + ((q - p) * f) ~/ span;
  }

  return Color.fromARGB(255, ch(ca.r, cz.r), ch(ca.g, cz.g), ch(ca.b, cz.b));
}

/// A pixel byte's color on [thermalStops], worked out exactly as the Recon works it out.
Color thermalColor(int v) => _onStops(thermalStops, v);

/// A pixel byte's colour in palette [pal] (0 heat, 1 white hot, 2 rainbow).
Color paletteColor(int pal, int v) {
  final b = v.clamp(0, 255);
  return switch (pal) {
    1 => Color.fromARGB(255, b, b, b),
    2 => _onStops(rainbowStops, b),
    _ => thermalColor(b),
  };
}

final _luts = <int, Int32List>{};

/// Palette [pal]'s 256 colours (ARGB), worked out once.
Int32List paletteLut(int pal) =>
    _luts[pal] ??= Int32List.fromList([for (var i = 0; i < 256; i++) paletteColor(pal, i).toARGB32()]);

// ---------------------------------------------------------------- a thermal frame

/// One thermal frame, from a chip's latest SENSOR line.
class ThermalFrame {
  ThermalFrame(this.w, this.h, this.px, this.lo, this.hi, {this.center, this.amb});
  final int w, h;
  final Uint8List px;

  /// The coldest and the hottest pixel, °C (byte 0 and byte 255).
  final double lo, hi;
  final double? center, amb;

  /// The frame in a chip's values, or null when they hold no whole picture.
  static ThermalFrame? of(Map<String, dynamic> vals) {
    final w = vals['cols'], h = vals['rows'], p = vals['px'], lo = vals['tmin'], hi = vals['tmax'];
    if (w is! num || h is! num || p is! String || lo is! num || hi is! num) return null;
    final wi = w.toInt(), hi2 = h.toInt();
    if (wi < 2 || hi2 < 2 || wi > 64 || hi2 > 64) return null;
    final Uint8List px;
    try {
      px = base64Decode(p);
    } on FormatException {
      return null;
    }
    if (px.length != wi * hi2) return null;
    double? n(Object? v) => v is num && v.isFinite ? v.toDouble() : null;
    return ThermalFrame(wi, hi2, px, lo.toDouble(), hi.toDouble(), center: n(vals['tc']), amb: n(vals['amb']));
  }

  /// A pixel's temperature, °C, from its byte (to within a 255th of the frame's span).
  double at(int x, int y) => lo + px[y * w + x] * (hi - lo) / 255;

  /// The hottest pixel (the first byte of 255).
  (int, int) get hottest {
    var best = 0;
    for (var i = 1; i < px.length; i++) {
      if (px[i] > px[best]) best = i;
    }
    return (best % w, best ~/ w);
  }

  /// The coldest pixel (the first byte of 0).
  (int, int) get coldest {
    var best = 0;
    for (var i = 1; i < px.length; i++) {
      if (px[i] < px[best]) best = i;
    }
    return (best % w, best ~/ w);
  }
}

// ---------------------------------------------------------------- which unit gets which panel

/// The readings a unit's own panel shows ([groveUnitPanel]): the tiles under it leave them out.
Set<String> groveUnitKeys(String unit) => switch (unit) {
  'THERMAL' || 'THERMAL2' => const {'tmax', 'tmin', 'tc', 'amb'},
  'TOF' || 'TOF4M' || 'SONIC' => const {'mm'},
  'WEIGHT' => const {'wt'},
  'NCIR' || 'NCIR2' => const {'obj', 'amb'},
  'KMETER' => const {'tp', 'amb'},
  'CO2' => const {'co2', 't', 'h'},
  'TVOC' => const {'tvoc', 'eco2'},
  'DLIGHT' => const {'lux'},
  'VMETER' => const {'v'},
  'AMETER' => const {'i'},
  'ADC' => const {'adc'},
  'KEY' => const {'pressed', 'presses', 'holdms'},
  'GESTURE' => const {'gest', 'gcnt'},
  'TMOS PIR' => const {'pres', 'mot', 'amb'},
  'IMU' => const {'ax', 'ay', 'az', 't'},
  'COMPASS' => const {'hdg'},
  'COLOR' => const {'rgb'},
  'JOYSTICK' => const {'jx', 'jy', 'btn'},
  'RTC' => const {'time', 'date'},
  'PM2.5' => const {'pm1', 'pm25', 'pm10', 'n03', 'n05', 'n10', 'n25', 'n50', 'n100'},
  'ASR' => const {'cmd', 'cid', 'hn'},
  '4RELAY' => const {'rl'},
  'DAC' || 'DAC2' => const {'vo', 'vo2', 'rng'},
  '8SERVOS' => const {'s1', 's2', 's3', 's4', 's5', 's6', 's7', 's8'},
  'ROLLER' => const {'on', 'mode', 'rpm', 'pos', 'i', 'vin', 't'},
  'OLED' || 'MINI OLED' || 'GLASS' || 'GLASS2' || 'MINI / GLASS2' || 'LCD' || 'DIGI-CLOCK' => const {'txt'},
  'ID' => const {'sn'},
  'EXT.IO' => const {'io', 'dir'},
  'LASER RX' => const {'beam', 'brk', 'brkms'},
  'LASER TX' => const {'laser', 'blink', 'link'},
  _ => const {},
};

/// A unit's own panel: what it reads, shown as what it is. Null: nothing read from it yet, or a
/// unit whose readings are tiles only (the ENV units). [ch]: its PaHub channel (-1 the port's).
Widget? groveUnitPanel(SensorPort s, String unit, int ch) => switch (unit) {
  'THERMAL' || 'THERMAL2' => _thermal(s, ch),
  'TOF' || 'TOF4M' || 'SONIC' => _distance(s, unit, ch),
  'WEIGHT' => _weight(s, ch),
  'NCIR' || 'NCIR2' || 'KMETER' => _temperature(s, unit, ch),
  'CO2' || 'TVOC' => _air(s, unit, ch),
  'DLIGHT' || 'VMETER' || 'AMETER' || 'ADC' => _meter(s, unit, ch),
  'KEY' => _keyPanel(s, ch),
  'GESTURE' => _gesture(s, ch),
  'TMOS PIR' => _presence(s, ch),
  'IMU' => _level(s, ch),
  'COMPASS' => _compass(s, ch),
  'COLOR' => _colour(s, ch),
  'JOYSTICK' => _stick(s, ch),
  'RTC' => _clock(s, ch),
  'PM2.5' => _dust(s, ch),
  'ASR' => _asr(s, ch),
  '4RELAY' => _relays(s, ch),
  'DAC' || 'DAC2' => _dac(s, unit, ch),
  '8SERVOS' => _servos(s, ch),
  'ROLLER' => _roller(s, ch),
  'OLED' || 'MINI OLED' || 'GLASS' || 'GLASS2' || 'MINI / GLASS2' || 'LCD' || 'DIGI-CLOCK' => _screen(s, unit, ch),
  'ID' => _ident(s, ch),
  'EXT.IO' => _pins(s, ch),
  'LASER RX' => _laserRx(s, ch),
  'LASER TX' => _laserTx(s, ch),
  _ => null,
};

/// A reading's (text, unit) where the plain number would mislead; null: the number as it is.
(String, String)? groveValue(String key, num v) => switch (key) {
  _ when tempKeys.contains(key) => (tempIn(v.toDouble()).toStringAsFixed(1), tempUnit()),
  'mm' when v < 0 => ('Far', ''),
  'mm' when v >= 1000 => ((v / 1000).toStringAsFixed(2), 'm'),
  'wt' when v.abs() >= 1000 => ((v / 1000).toStringAsFixed(3), 'kg'),
  'pres' || 'mot' => (v != 0 ? 'Yes' : 'No', ''),
  'on' || 'laser' || 'link' => (v != 0 ? 'On' : 'Off', ''),
  'beam' => (v != 0 ? 'Received' : 'Broken', ''),
  _ => null,
};

/// Where the units that work on the Grove port are listed (the public repository).
const groveUnitsUrl = 'https://github.com/colonelpanichacks/oui-spy-recon';

String _trim(double v) => v.toStringAsFixed(v % 1 == 0 ? 0 : 1);

String _since(Duration d) {
  if (d.inSeconds < 60) return '${math.max(1, d.inSeconds)} s';
  if (d.inMinutes < 60) return '${d.inMinutes} min';
  return '${d.inHours} h';
}

// ---------------------------------------------------------------- the panels' parts

/// A unit's main reading, large, with what it means, its range, its trace and its other readings
/// under it: the shape of the Recon's own screens for the units with one number.
class _Hero extends StatelessWidget {
  const _Hero({
    required this.label,
    required this.value,
    this.unit = '',
    this.color = C.text,
    this.state,
    this.stateColor = C.silk,
    this.note,
    this.band,
    this.bar,
    this.barEnd = '',
    this.trace,
    this.traceSpan = 1,
    this.traceText,
    this.traceColor,
    this.cells = const [],
    this.action,
    this.edge,
  });
  final String label, value, unit;
  final Color color;

  /// What the reading means now (GOOD, STEADY, NOTHING IN RANGE): a tag by the label.
  final String? state;
  final Color stateColor;

  /// A line under the number.
  final String? note;

  /// Where the reading sits among its bands (the air's good, fair and poor).
  final Widget? band;

  /// The reading across its range, 0 to 1, and the range's end.
  final double? bar;
  final String barEnd;

  /// Its last readings, oldest first (NaN: none then, a gap), the least span the trace shows, and
  /// how its top and bottom read.
  final List<double>? trace;
  final double traceSpan;
  final String Function(double)? traceText;
  final Color? traceColor;
  final List<(String, String, Color)> cells;
  final Widget? action;
  final Color? edge;

  @override
  Widget build(BuildContext context) {
    final tr = trace;
    final traced = tr != null && tr.where((v) => v.isFinite).length >= 2;
    return Panel(
      edge: edge,
      margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
      padding: const EdgeInsets.fromLTRB(16, 14, 16, 14),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Text(label.toUpperCase(), style: T.label),
              if (state != null) ...[
                const SizedBox(width: 8),
                // its words wrap in the room left, never run past the edge
                Expanded(child: Align(alignment: Alignment.centerRight, child: Tag(state!, color: stateColor))),
              ],
            ],
          ),
          const SizedBox(height: 4),
          FittedBox(
            fit: BoxFit.scaleDown,
            alignment: Alignment.centerLeft,
            child: Row(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.baseline,
              textBaseline: TextBaseline.alphabetic,
              children: [
                Text(value, maxLines: 1, softWrap: false, style: T.num.copyWith(fontSize: 54, height: 1.15, color: color)),
                if (unit.isNotEmpty) ...[
                  const SizedBox(width: 8),
                  Text(unit, maxLines: 1, softWrap: false, style: T.h2.copyWith(color: C.muted)),
                ],
              ],
            ),
          ),
          if (note != null) Text(note!, style: T.meta.copyWith(color: stateColor)),
          if (band != null) ...[const SizedBox(height: 8), band!],
          if (bar != null) ...[
            const SizedBox(height: 8),
            Row(
              children: [
                Expanded(child: _Bar(bar!)),
                if (barEnd.isNotEmpty) ...[const SizedBox(width: 10), Text(barEnd, style: T.code)],
              ],
            ),
          ],
          if (traced) ...[
            const SizedBox(height: 12),
            SizedBox(
              height: 64,
              child: _Trace(tr, span: traceSpan, text: traceText ?? _trim, color: traceColor ?? C.accent),
            ),
          ],
          if (cells.isNotEmpty) ...[const SizedBox(height: 12), _Cells(cells)],
          if (action != null) ...[const SizedBox(height: 12), action!],
        ],
      ),
    );
  }
}

/// A reading across its range: a track, filled to it.
class _Bar extends StatelessWidget {
  const _Bar(this.f, {this.color});
  final double f;
  final Color? color;
  @override
  Widget build(BuildContext context) => Container(
    height: 6,
    alignment: Alignment.centerLeft,
    decoration: BoxDecoration(color: C.silkLine, borderRadius: BorderRadius.circular(2)),
    child: FractionallySizedBox(
      widthFactor: f.isFinite ? f.clamp(0.0, 1.0) : 0,
      child: Container(decoration: BoxDecoration(color: color ?? C.accent, borderRadius: BorderRadius.circular(2))),
    ),
  );
}

/// Readings in one printed row: a silk label over each value, cells split by rules. Each fits
/// its cell whole (a long one shrinks), never cut short.
class _Cells extends StatelessWidget {
  const _Cells(this.items);
  final List<(String, String, Color)> items;
  @override
  Widget build(BuildContext context) => Container(
    decoration: BoxDecoration(borderRadius: BorderRadius.circular(3), border: Border.all(color: C.silkLine)),
    child: IntrinsicHeight(
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          for (final (i, (l, v, c)) in items.indexed) ...[
            if (i > 0) Container(width: 1, color: C.silkLine),
            Expanded(
              child: Padding(
                padding: const EdgeInsets.fromLTRB(10, 8, 10, 9),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    FittedBox(
                      fit: BoxFit.scaleDown,
                      alignment: Alignment.centerLeft,
                      child: Text(l.toUpperCase(), maxLines: 1, softWrap: false, style: T.silk),
                    ),
                    const SizedBox(height: 4),
                    FittedBox(
                      fit: BoxFit.scaleDown,
                      alignment: Alignment.centerLeft,
                      child: Text(v, maxLines: 1, softWrap: false, style: T.num.copyWith(fontSize: 19, color: c)),
                    ),
                  ],
                ),
              ),
            ),
          ],
        ],
      ),
    ),
  );
}

/// The top and bottom of a trace of [v]: its lowest to its highest, at least [span] apart.
(double, double) _traceRange(List<double> v, double span) {
  var lo = double.infinity, hi = double.negativeInfinity;
  for (final x in v) {
    if (!x.isFinite) continue;
    lo = math.min(lo, x);
    hi = math.max(hi, x);
  }
  if (hi - lo < span) {
    final m = (hi + lo) / 2;
    lo = m - span / 2;
    hi = m + span / 2;
  }
  return (lo, hi);
}

/// A reading's last readings, the newest at the right, with its top and bottom beside it.
class _Trace extends StatelessWidget {
  const _Trace(this.v, {required this.span, required this.text, required this.color});
  final List<double> v;
  final double span;
  final String Function(double) text;
  final Color color;
  @override
  Widget build(BuildContext context) {
    final (lo, hi) = _traceRange(v, span);
    return Row(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Expanded(child: CustomPaint(painter: _TracePainter(List.of(v), lo, hi, color))),
        const SizedBox(width: 8),
        Column(
          crossAxisAlignment: CrossAxisAlignment.end,
          mainAxisAlignment: MainAxisAlignment.spaceBetween,
          children: [Text(text(hi), style: T.code), Text(text(lo), style: T.code)],
        ),
      ],
    );
  }
}

class _TracePainter extends CustomPainter {
  _TracePainter(this.v, this.lo, this.hi, this.color);
  final List<double> v;
  final double lo, hi;
  final Color color;

  @override
  void paint(Canvas canvas, Size size) {
    final rule = Paint()
      ..color = C.silkLine
      ..strokeWidth = 1;
    canvas.drawLine(const Offset(0, 0.5), Offset(size.width, 0.5), rule);
    canvas.drawLine(Offset(0, size.height - 0.5), Offset(size.width, size.height - 0.5), rule);
    final n = v.length;
    final dx = size.width / (SensorChip.histMax - 1);
    final r = hi - lo > 0 ? hi - lo : 1.0;
    Offset at(int i) => Offset(size.width - (n - 1 - i) * dx, size.height - 2 - (v[i] - lo) / r * (size.height - 4));
    final path = Path();
    var on = false;
    for (var i = 0; i < n; i++) {
      if (!v[i].isFinite) {
        on = false;
        continue;
      }
      final p = at(i);
      if (on) {
        path.lineTo(p.dx, p.dy);
      } else {
        path.moveTo(p.dx, p.dy);
      }
      on = true;
    }
    canvas.drawPath(
      path,
      Paint()
        ..color = color
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2
        ..strokeJoin = StrokeJoin.round
        ..strokeCap = StrokeCap.round,
    );
    if (n > 0 && v.last.isFinite) canvas.drawCircle(at(n - 1), 3.5, Paint()..color = color);
  }

  @override
  bool shouldRepaint(_TracePainter o) => true;
}

/// A reading among its bands (the air's good, fair and poor): the bands, their edges named under
/// them, and where the reading is.
class _BandBar extends StatelessWidget {
  const _BandBar(this.v, this.good, this.fair);
  final double v, good, fair;
  @override
  Widget build(BuildContext context) {
    final top = fair * 1.5;
    return LayoutBuilder(
      builder: (context, box) {
        final w = box.maxWidth;
        double x(double t) => (t / top).clamp(0.0, 1.0) * w;
        return SizedBox(
          height: 34,
          child: Stack(
            clipBehavior: Clip.none,
            children: [
              Positioned(left: 0, top: 6, width: x(good) - 2, height: 6, child: _band(C.green)),
              Positioned(left: x(good), top: 6, width: x(fair) - x(good) - 2, height: 6, child: _band(C.amber)),
              Positioned(left: x(fair), top: 6, right: 0, height: 6, child: _band(C.red)),
              Positioned(left: (x(v) - 1.5).clamp(0.0, w - 3), top: 0, width: 3, height: 18, child: Container(color: C.text)),
              Positioned(left: x(good) - 20, width: 40, top: 20, child: Text(_trim(good), textAlign: TextAlign.center, style: T.code)),
              Positioned(left: x(fair) - 20, width: 40, top: 20, child: Text(_trim(fair), textAlign: TextAlign.center, style: T.code)),
            ],
          ),
        );
      },
    );
  }

  static Widget _band(Color c) => Container(
    decoration: BoxDecoration(color: c.withValues(alpha: 0.45), borderRadius: BorderRadius.circular(2)),
  );
}

/// A square picture (a level, a dial, a swatch, a pad) beside its readings.
class _Square extends StatelessWidget {
  const _Square({required this.picture, required this.side, this.edge});
  final Widget picture, side;
  final Color? edge;
  @override
  Widget build(BuildContext context) => Panel(
    edge: edge,
    margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
    padding: const EdgeInsets.all(14),
    child: LayoutBuilder(
      builder: (context, box) {
        final d = math.min(190.0, box.maxWidth * 0.42);
        return Row(
          children: [
            SizedBox.square(dimension: d, child: picture),
            const SizedBox(width: 14),
            Expanded(child: side),
          ],
        );
      },
    ),
  );
}

/// A dark edge under a mark drawn over a picture, so it reads on any colour.
void _edged(Canvas canvas, void Function(Paint p) draw, Color c, double width) {
  draw(Paint()
    ..style = PaintingStyle.stroke
    ..strokeWidth = width + 2.5
    ..color = const Color(0xC0000000));
  draw(Paint()
    ..style = PaintingStyle.stroke
    ..strokeWidth = width
    ..color = c);
}

// ---------------------------------------------------------------- thermal

Widget? _thermal(SensorPort s, int ch) {
  SensorChip? pic, any;
  for (final c in s.chipsOn(ch)) {
    if (c.vals.containsKey('px')) pic = c;
    if (c.vals.containsKey('tmax') || c.vals.containsKey('tc')) any = c;
  }
  final c = pic ?? any;
  if (c == null) return null;
  return ThermalPanel(key: ValueKey('thermal $ch'), frame: pic == null ? null : ThermalFrame.of(pic.vals), vals: c.vals);
}

/// A thermal camera's picture: smooth between its pixels, in the palette picked (heat, white
/// hot, rainbow), the hottest ringed hot pink and the coldest sky blue, the centre marked. A tap
/// reads that spot (the same spot again: the centre); Freeze holds the picture. Its temperatures
/// in °F or °C (data/temp_unit.dart): the pick here goes to the linked Recon's screen too.
class ThermalPanel extends StatefulWidget {
  const ThermalPanel({super.key, required this.frame, this.vals = const {}});
  final ThermalFrame? frame;

  /// Its chip's latest values: its hottest, coldest, centre and ambient while no picture is whole.
  final Map<String, dynamic> vals;

  @override
  State<ThermalPanel> createState() => _ThermalPanelState();
}

class _ThermalPanelState extends State<ThermalPanel> {
  (int, int)? _spot;
  ThermalFrame? _held;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: _thermalLook,
    builder: (context, _) {
      final pal = thermalPalette.value;
      final f = _held ?? widget.frame;
      final spot = f != null && _spot != null && _spot!.$1 < f.w && _spot!.$2 < f.h ? _spot : null;
      double? n(String k) {
        final v = widget.vals[k];
        return v is num && v.isFinite ? v.toDouble() : null;
      }

      String t(double? v) => tempText(v);
      final mid = spot != null ? f!.at(spot.$1, spot.$2) : (f != null ? f.center : n('tc'));
      final cells = [
        ('Hottest', t(f?.hi ?? n('tmax')), C.hot),
        (spot != null ? 'Spot' : 'Center', t(mid), C.text),
        ('Coldest', t(f?.lo ?? n('tmin')), C.sky),
        ('Ambient', t(f != null ? f.amb : n('amb')), C.text),
      ];
      final look = [
        Seg<bool>(
          items: const [(true, '°F'), (false, '°C')],
          value: tempFahrenheit.value,
          onChanged: (v) => pickTempUnit(App.ready ? App.I.s : null, v),
        ),
        if (f != null) ...[
          const SizedBox(height: 10),
          Seg<int>(
            items: [for (final (i, p) in thermalPalettes.indexed) (i, p)],
            value: pal,
            onChanged: (v) => thermalPalette.value = v,
          ),
          const SizedBox(height: 10),
          Row(
            children: [
              Expanded(
                child: Text(
                  spot != null ? 'Spot ${spot.$1 + 1}, ${spot.$2 + 1}. Tap it again for the centre.' : 'Tap the picture to read a spot.',
                  style: T.meta,
                ),
              ),
              const SizedBox(width: 10),
              Btn(
                _held != null ? 'Unfreeze' : 'Freeze',
                icon: _held != null ? Ph.play : Ph.pause,
                color: _held != null ? C.amber : C.accent,
                onTap: () => setState(() => _held = _held == null ? widget.frame : null),
              ),
            ],
          ),
        ],
      ];
      final picture = f == null ? _noPicture() : _picture(f, spot, pal);
      return Panel(
        padding: const EdgeInsets.all(12),
        margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
        child: LayoutBuilder(
          builder: (context, box) {
            // a car's low screen: the whole picture on it with its temperatures, and on a wide one what
            // it is looked at with beside it
            final car = CarList.of(context), beside = car && box.maxWidth >= 560;
            final high = MediaQuery.sizeOf(context).height - (beside ? 92 : 164);
            final wide = !car ? 560.0 : math.max(200.0, high) * (f == null ? 4 / 3 : f.w / f.h);
            final seen = [
              Center(
                child: ConstrainedBox(constraints: BoxConstraints(maxWidth: math.min(560, wide)), child: picture),
              ),
              if (f != null) ...[const SizedBox(height: 10), _Legend(f, pal)],
            ];
            if (beside) {
              return Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  SizedBox(width: math.min(wide, box.maxWidth - 250), child: Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: seen)),
                  const SizedBox(width: 14),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [_Cells(cells.sublist(0, 2)), const SizedBox(height: 6), _Cells(cells.sublist(2)), const SizedBox(height: 10), ...look],
                    ),
                  ),
                ],
              );
            }
            return Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [...seen, const SizedBox(height: 10), _Cells(cells), const SizedBox(height: 10), ...look],
            );
          },
        ),
      );
    },
  );

  Widget _picture(ThermalFrame f, (int, int)? spot, int pal) => AspectRatio(
    aspectRatio: f.w / f.h,
    child: LayoutBuilder(
      builder: (context, box) => GestureDetector(
        behavior: HitTestBehavior.opaque,
        onTapDown: (d) {
          final x = (d.localPosition.dx / box.maxWidth * f.w).floor().clamp(0, f.w - 1);
          final y = (d.localPosition.dy / box.maxHeight * f.h).floor().clamp(0, f.h - 1);
          setState(() => _spot = _spot == (x, y) ? null : (x, y));
        },
        child: Stack(
          fit: StackFit.expand,
          children: [
            ClipRRect(
              borderRadius: BorderRadius.circular(2),
              child: CustomPaint(painter: ThermalPainter(f, spot: spot, pal: pal), size: Size.infinite),
            ),
            if (_held != null) const Positioned(left: 8, top: 8, child: Tag('Frozen', color: C.amber)),
          ],
        ),
      ),
    ),
  );

  Widget _noPicture() => Container(
    height: 120,
    alignment: Alignment.center,
    decoration: BoxDecoration(borderRadius: BorderRadius.circular(2), border: Border.all(color: C.silkLine)),
    child: Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        Text('No picture yet', style: T.h2),
        const SizedBox(height: 4),
        const Text('Up to four frames a second', style: T.meta),
      ],
    ),
  );
}

/// The picture: a mesh through the pixel centres, each vertex its pixel's colour, so the colours
/// blend between pixels as the temperatures do.
class ThermalPainter extends CustomPainter {
  ThermalPainter(this.f, {this.spot, this.pal = 0});
  final ThermalFrame f;
  final (int, int)? spot;
  final int pal;

  @override
  void paint(Canvas canvas, Size size) {
    final w = f.w, h = f.h;
    final lut = paletteLut(pal);
    final pos = Float32List(w * h * 2);
    final col = Int32List(w * h);
    for (var y = 0; y < h; y++) {
      for (var x = 0; x < w; x++) {
        final i = y * w + x;
        pos[2 * i] = x * size.width / (w - 1);
        pos[2 * i + 1] = y * size.height / (h - 1);
        col[i] = lut[f.px[i]];
      }
    }
    final idx = Uint16List((w - 1) * (h - 1) * 6);
    var k = 0;
    for (var y = 0; y < h - 1; y++) {
      for (var x = 0; x < w - 1; x++) {
        final a = y * w + x, b = a + 1, c = a + w, d = c + 1;
        idx.setAll(k, [a, b, c, b, d, c]);
        k += 6;
      }
    }
    canvas.drawVertices(
      ui.Vertices.raw(VertexMode.triangles, pos, colors: col, indices: idx),
      BlendMode.dst,
      Paint(),
    );
    Offset at(int x, int y) => Offset(x * size.width / (w - 1), y * size.height / (h - 1));
    final r = math.max(6.0, size.width / w * 0.75);
    if (f.hi > f.lo) {
      final (cx, cy) = f.coldest;
      _edged(canvas, (p) => canvas.drawCircle(at(cx, cy), r, p), C.sky, 2);
      final (hx, hy) = f.hottest;
      _edged(canvas, (p) => canvas.drawCircle(at(hx, hy), r, p), C.hot, 2);
    }
    // the centre, where the CENTER reading is from
    final c = Offset(size.width / 2, size.height / 2);
    const g = 4.0, l = 9.0;
    _edged(canvas, (p) {
      canvas.drawLine(c.translate(-g - l, 0), c.translate(-g, 0), p);
      canvas.drawLine(c.translate(g, 0), c.translate(g + l, 0), p);
      canvas.drawLine(c.translate(0, -g - l), c.translate(0, -g), p);
      canvas.drawLine(c.translate(0, g), c.translate(0, g + l), p);
    }, C.text, 1.5);
    if (spot case final s?) {
      _edged(canvas, (p) => canvas.drawRect(Rect.fromCenter(center: at(s.$1, s.$2), width: r * 2, height: r * 2), p), C.teal, 2);
    }
  }

  @override
  bool shouldRepaint(ThermalPainter o) => o.f != f || o.spot != spot || o.pal != pal;
}

/// The palette from the frame's coldest to its hottest, with both.
class _Legend extends StatelessWidget {
  const _Legend(this.f, this.pal);
  final ThermalFrame f;
  final int pal;

  @override
  Widget build(BuildContext context) => Row(
    children: [
      Text(tempText(f.lo), style: T.code),
      const SizedBox(width: 8),
      Expanded(
        child: Container(
          height: 8,
          decoration: BoxDecoration(
            borderRadius: BorderRadius.circular(2),
            gradient: LinearGradient(colors: [for (var i = 0; i <= 16; i++) paletteColor(pal, math.min(255, i * 16))]),
          ),
        ),
      ),
      const SizedBox(width: 8),
      Text(tempText(f.hi), style: T.code),
    ],
  );
}

// ---------------------------------------------------------------- one number

(String, String) _mmText(double mm) => mm < 1000 ? ((mm / 10).toStringAsFixed(1), 'cm') : ((mm / 1000).toStringAsFixed(2), 'm');

Widget? _distance(SensorPort s, String unit, int ch) {
  final c = s.chipWith('mm', ch);
  final v = c?.vals['mm'];
  if (c == null || v is! num) return null;
  final range = unit == 'TOF4M' ? 4000.0 : unit == 'SONIC' ? 4500.0 : 2000.0;
  final far = v < 0;
  final (n, u) = far ? ('Far', '') : _mmText(v.toDouble());
  String mm(double? x) {
    if (x == null) return '--';
    final (a, b) = _mmText(x);
    return '$a $b';
  }

  return _Hero(
    label: 'Distance',
    value: n,
    unit: u,
    color: far ? C.muted : C.text,
    state: far ? 'Nothing in range' : null,
    bar: far ? null : v / range,
    barEnd: '${_trim(range / 1000)} m',
    trace: c.hist['mm'],
    traceSpan: 20,
    traceText: (x) => '${x.round()} mm',
    cells: [('Nearest', mm(c.lo['mm']), C.text), ('Farthest', mm(c.hi['mm']), C.text)],
  );
}

(String, String) _gText(double g) => g.abs() < 1000 ? (g.toStringAsFixed(1), 'g') : ((g / 1000).toStringAsFixed(3), 'kg');

Widget? _weight(SensorPort s, int ch) {
  final c = s.chipWith('wt', ch);
  final v = s.numOn('wt', ch);
  if (c == null || v == null) return null;
  final (n, u) = _gText(v);
  String? state;
  var sc = C.silk;
  String? note;
  // steady: its last four readings within a gram
  final h = c.hist['wt'] ?? const <double>[];
  final last = [for (final x in h.length >= 4 ? h.sublist(h.length - 4) : const <double>[]) if (x.isFinite) x];
  if (last.length == 4) {
    final spread = last.reduce(math.max) - last.reduce(math.min);
    state = spread <= 1 ? 'Steady' : 'Settling';
    sc = spread <= 1 ? C.green : C.amber;
  }
  if (timeNow().difference(s.tareAt) < const Duration(seconds: 3)) {
    state = s.tareOk ? 'Zeroed' : 'Not zeroed';
    sc = s.tareOk ? C.green : C.red;
    if (!s.tareOk && s.tareWhy.isNotEmpty) note = s.tareWhy;
  }
  final peak = c.hi['wt'];
  return _Hero(
    label: 'Weight',
    value: n,
    unit: u,
    state: state,
    stateColor: sc,
    note: note,
    trace: h,
    traceSpan: 2,
    traceText: (x) => '${x.toStringAsFixed(1)} g',
    cells: [('Peak', peak == null ? '--' : '${_gText(peak).$1} ${_gText(peak).$2}', C.text)],
    action: const _TareButton(),
  );
}

/// The weight unit zeroed with what is on it now (the Recon's `grove tare`); its answer shows on
/// the panel (ZEROED, NOT ZEROED).
class _TareButton extends StatelessWidget {
  const _TareButton();
  @override
  Widget build(BuildContext context) => Btn(
    'Tare',
    icon: Ph.scales,
    expand: true,
    onTap: () async {
      final ok = await Board.I.send('grove tare');
      if (!ok && context.mounted) showToast(context, const SnackBar(content: Text('Not zeroed: the Recon is not linked')));
    },
  );
}

Widget? _temperature(SensorPort s, String unit, int ch) {
  final km = unit == 'KMETER';
  final key = km ? 'tp' : 'obj';
  final c = km ? (s.chipWith('tp', ch) ?? s.chipWith('probe', ch)) : s.chipWith('obj', ch);
  if (c == null) return null;
  // the thermocouple's fault is its latest word: no reading with it
  final fault = km && c.vals['probe'] == 'FAULT';
  final v = c.vals[key];
  final t = !fault && v is num && v.isFinite ? v.toDouble() : null;
  final amb = s.numOn('amb', ch);
  final peak = c.hi[key];
  return _Hero(
    label: km ? 'Probe' : 'Object',
    value: fault ? 'Fault' : t == null ? '--' : tempIn(t).toStringAsFixed(1),
    unit: fault ? '' : tempUnit(),
    color: fault ? C.red : C.text,
    state: fault ? 'Check the thermocouple' : null,
    stateColor: C.red,
    edge: fault ? C.red : null,
    trace: c.hist[key]?.map((x) => tempIn(x)).toList(),
    traceSpan: tempSpan(1),
    traceText: (x) => '${x.toStringAsFixed(1)} ${tempUnit()}',
    traceColor: C.hot,
    cells: [
      if (amb != null) (km ? 'Inside' : 'Ambient', tempText(amb), C.text),
      ('Peak', tempText(peak), C.hot),
    ],
  );
}

Widget? _air(SensorPort s, String unit, int ch) {
  final co2 = unit == 'CO2';
  final key = co2 ? 'co2' : 'tvoc';
  // warming up (the TVOC unit's first 15 s after the C5 sets it up, again whenever it sets it up
  // again): no reading, what it read before no longer what it reads, and how long until one
  final warm = s.warmupOn(ch);
  final c = warm != null ? s.chipWith('warmup', ch) : s.chipWith(key, ch);
  final v = warm != null ? null : s.numOn(key, ch);
  if (c == null || (v == null && warm == null)) return null;
  final good = co2 ? 1000.0 : 220.0, fair = co2 ? 2000.0 : 660.0;
  final (band, bc) = v == null
      ? ('Warming up', C.silk)
      : v < good ? ('Good', C.green) : v < fair ? ('Fair', C.amber) : ('Poor', C.red);
  String n(String k, int d, String u) {
    final x = warm != null ? null : s.numOn(k, ch);
    return x == null ? '--' : '${x.toStringAsFixed(d)} $u';
  }

  final peak = c.hi[key];
  return _Hero(
    label: co2 ? 'CO2' : 'TVOC',
    value: v == null ? '--' : v.toStringAsFixed(0),
    unit: co2 ? 'ppm' : 'ppb',
    state: band,
    stateColor: bc,
    note: warm == null ? null : 'A reading in $warm s',
    edge: v != null && v >= fair ? C.red : null,
    band: v == null ? null : _BandBar(v, good, fair),
    trace: c.hist[key],
    traceSpan: co2 ? 50 : 20,
    traceText: (x) => x.toStringAsFixed(0),
    cells: co2
        ? [('Temp', tempText(warm != null ? null : s.numOn('t', ch)), C.text), ('Humidity', n('h', 0, '%'), C.text)]
        : [('eCO2', n('eco2', 0, 'ppm'), C.text), ('Peak', peak == null ? '--' : '${peak.toStringAsFixed(0)} ppb', C.text)],
  );
}

Widget? _meter(SensorPort s, String unit, int ch) {
  final (key, label, d, u, span) = switch (unit) {
    'DLIGHT' => ('lux', 'Light', 0, 'lx', 10.0),
    'VMETER' => ('v', 'Volts', 3, 'V', 0.05),
    'AMETER' => ('i', 'Current', 3, 'A', 0.01),
    _ => ('adc', 'ADC', 0, '', 10.0),
  };
  final c = s.chipWith(key, ch);
  final v = s.numOn(key, ch);
  if (c == null || v == null) return null;
  String f(double? x) => x == null ? '--' : '${x.toStringAsFixed(d)}${u.isEmpty ? '' : ' $u'}';
  final band = unit != 'DLIGHT'
      ? null
      : v < 10
      ? 'Dark'
      : v < 200
      ? 'Dim'
      : v < 1000
      ? 'Indoor'
      : v < 10000
      ? 'Bright'
      : 'Sunlight';
  return _Hero(
    label: label,
    value: v.toStringAsFixed(d),
    unit: u,
    state: band,
    trace: c.hist[key],
    traceSpan: span,
    traceText: (x) => x.toStringAsFixed(d),
    cells: [('Lowest', f(c.lo[key]), C.text), ('Highest', f(c.hi[key]), C.text)],
  );
}

Widget? _clock(SensorPort s, int ch) {
  final c = s.chipWith('time', ch);
  if (c == null) return null;
  final time = '${c.vals['time']}', date = c.vals['date'];
  final unset = time == 'NOT SET';
  return _Hero(
    label: 'Time',
    value: unset ? 'Not set' : time,
    color: unset ? C.muted : C.text,
    note: unset ? 'Its clock has not been set: it keeps no time yet.' : null,
    cells: [if (date != null) ('Date', '$date', C.text)],
  );
}

// ---------------------------------------------------------------- presence and motion

Widget? _presence(SensorPort s, int ch) {
  final c = s.chipWith('pres', ch) ?? s.chipWith('mot', ch);
  if (c == null) return null;
  return _PresencePanel(c, amb: s.numOn('amb', ch));
}

Widget _keyPanel(SensorPort s, int ch) {
  final v = s.chipWith('pressed', ch)?.vals;
  return _Hero(
    label: 'Unit Key',
    value: v == null ? 'Waiting' : v['pressed'] == 1 ? 'Pressed' : 'Released',
    state: "${v?['presses'] ?? 0} presses",
    note: "Last hold ${v?['holdms'] ?? 0} ms",
  );
}

Widget _gesture(SensorPort s, int ch) {
  final sample = s.chipWith('gest', ch);
  return _Hero(
    label: 'Last gesture',
    value: sample?.vals['gest']?.toString() ?? 'Ready',
    state: "${sample?.vals['gcnt'] ?? 0} total",
    note: sample == null ? 'Swipe, rotate or wave above the sensor.' : '${_since(timeNow().difference(sample.at))} ago',
  );
}

/// TMOS PIR: someone there, something moving, each with when it last was; a timeline of both.
class _PresencePanel extends StatelessWidget {
  const _PresencePanel(this.c, {this.amb});
  final SensorChip c;
  final double? amb;

  bool _on(String k) => (c.vals[k] is num) && (c.vals[k] as num) > 0;

  Widget _block(String label, String k) {
    final yes = _on(k);
    final seen = c.onAt[k];
    final sub = yes ? 'Now' : seen != null ? 'Last ${_since(timeNow().difference(seen))} ago' : 'Not yet';
    return Container(
      padding: const EdgeInsets.fromLTRB(12, 10, 12, 10),
      decoration: BoxDecoration(
        borderRadius: BorderRadius.circular(3),
        border: Border.all(color: yes ? C.hot : C.silkLine, width: yes ? 2 : 1),
      ),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          FittedBox(fit: BoxFit.scaleDown, child: Text(label.toUpperCase(), maxLines: 1, softWrap: false, style: T.label)),
          const SizedBox(height: 2),
          FittedBox(
            fit: BoxFit.scaleDown,
            child: Text(yes ? 'Yes' : 'No', maxLines: 1, softWrap: false, style: T.num.copyWith(fontSize: 40, height: 1.15, color: yes ? C.hot : C.muted)),
          ),
          Text(sub, style: T.meta.copyWith(color: yes ? C.hot : C.muted)),
        ],
      ),
    );
  }

  @override
  Widget build(BuildContext context) => Panel(
    edge: _on('pres') || _on('mot') ? C.hot : null,
    margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
    padding: const EdgeInsets.all(14),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            Expanded(child: _block('Presence', 'pres')),
            const SizedBox(width: 10),
            Expanded(child: _block('Motion', 'mot')),
          ],
        ),
        const SizedBox(height: 12),
        SizedBox(
          height: 46,
          child: Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              const Column(
                mainAxisAlignment: MainAxisAlignment.spaceAround,
                children: [Text('P', style: T.code), Text('M', style: T.code)],
              ),
              const SizedBox(width: 8),
              Expanded(child: CustomPaint(painter: _TimelinePainter(c.hist['pres'] ?? const [], c.hist['mot'] ?? const []))),
            ],
          ),
        ),
        if (amb != null) ...[const SizedBox(height: 12), _Cells([('Ambient', tempText(amb), C.text)])],
      ],
    ),
  );
}

/// Presence over motion, a mark for each reading that was a yes, the newest at the right.
class _TimelinePainter extends CustomPainter {
  _TimelinePainter(this.p, this.m);
  final List<double> p, m;

  @override
  void paint(Canvas canvas, Size size) {
    final rh = size.height / 2 - 4;
    const slots = SensorChip.histMax;
    final dx = size.width / slots;
    for (final (k, v) in [p, m].indexed) {
      final y = k == 0 ? 1.0 : size.height / 2 + 3;
      canvas.drawRect(Rect.fromLTWH(0, y + rh - 1, size.width, 1), Paint()..color = C.silkLine);
      final paint = Paint()..color = k == 0 ? C.hot : C.teal;
      for (var i = 0; i < v.length; i++) {
        if (!(v[i] > 0)) continue;
        final x = size.width - (v.length - i) * dx;
        canvas.drawRect(Rect.fromLTWH(x, y, math.max(1, dx - 1), rh), paint);
      }
    }
  }

  @override
  bool shouldRepaint(_TimelinePainter o) => true;
}

// ---------------------------------------------------------------- the units drawn as what they are

Widget? _level(SensorPort s, int ch) {
  final ax = s.numOn('ax', ch), ay = s.numOn('ay', ch), az = s.numOn('az', ch);
  if (ax == null || ay == null || az == null) return null;
  final pitch = math.atan2(ax, math.sqrt(ay * ay + az * az)) * 180 / math.pi;
  final roll = math.atan2(ay, az) * 180 / math.pi;
  final level = pitch.abs() < 2 && roll.abs() < 2;
  final t = s.numOn('t', ch);
  return _Square(
    edge: level ? C.green : null,
    picture: CustomPaint(painter: _LevelPainter(ax, ay, level)),
    side: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      mainAxisSize: MainAxisSize.min,
      children: [
        _Cells([
          ('Pitch', '${pitch.toStringAsFixed(1)}°', level ? C.green : C.text),
          ('Roll', '${roll.toStringAsFixed(1)}°', level ? C.green : C.text),
        ]),
        const SizedBox(height: 10),
        if (level) ...[const Align(alignment: Alignment.centerLeft, child: Tag('Level', color: C.green)), const SizedBox(height: 8)],
        Text('Accel X ${ax.toStringAsFixed(2)}  Y ${ay.toStringAsFixed(2)}  Z ${az.toStringAsFixed(2)} g', style: T.code),
        if (t != null) Text('Its chip ${tempText(t)}', style: T.code),
      ],
    ),
  );
}

/// A bubble level: the bubble out from the centre as the unit tips (45 degrees to the rim).
class _LevelPainter extends CustomPainter {
  _LevelPainter(this.ax, this.ay, this.level);
  final double ax, ay;
  final bool level;

  @override
  void paint(Canvas canvas, Size size) {
    final c = size.center(Offset.zero);
    final r = size.shortestSide / 2 - 2;
    final rule = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.5
      ..color = C.silkLine;
    canvas.drawCircle(c, r, rule..strokeWidth = 2);
    canvas.drawCircle(c, r / 2, rule..strokeWidth = 1);
    canvas.drawLine(c.translate(-r + 4, 0), c.translate(r - 4, 0), rule);
    canvas.drawLine(c.translate(0, -r + 4), c.translate(0, r - 4), rule);
    canvas.drawCircle(
      c,
      13,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 1.5
        ..color = C.silk,
    );
    var bx = ax, by = ay;
    final m = math.sqrt(bx * bx + by * by);
    const lim = 0.7071;
    if (m > lim) {
      bx *= lim / m;
      by *= lim / m;
    }
    final b = c.translate(bx / lim * (r - 14), by / lim * (r - 14));
    final col = level ? C.green : C.accent;
    canvas.drawCircle(b, 11, Paint()..color = col.withValues(alpha: 0.25));
    canvas.drawCircle(
      b,
      11,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2
        ..color = col,
    );
  }

  @override
  bool shouldRepaint(_LevelPainter o) => o.ax != ax || o.ay != ay || o.level != level;
}

const _cardinals = ['North', 'North east', 'East', 'South east', 'South', 'South west', 'West', 'North west'];

String _cardinal(double d) => _cardinals[(((d + 22.5) % 360 + 360) % 360 ~/ 45) & 7];

Widget? _compass(SensorPort s, int ch) {
  final hdg = s.numOn('hdg', ch);
  if (hdg == null) return null;
  return _Square(
    picture: CustomPaint(painter: _CompassPainter(hdg)),
    side: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      mainAxisSize: MainAxisSize.min,
      children: [
        const Text('HEADING', style: T.label),
        FittedBox(
          fit: BoxFit.scaleDown,
          alignment: Alignment.centerLeft,
          child: Text('${hdg.round()}°', maxLines: 1, softWrap: false, style: T.num.copyWith(fontSize: 48, height: 1.15)),
        ),
        Text(_cardinal(hdg), style: T.h2.copyWith(color: C.accent)),
        const SizedBox(height: 6),
        const Text('From magnetic north, as the unit points.', style: T.meta),
      ],
    ),
  );
}

/// A compass dial, north up, the unit's heading the needle.
class _CompassPainter extends CustomPainter {
  _CompassPainter(this.hdg);
  final double hdg;

  @override
  void paint(Canvas canvas, Size size) {
    final c = size.center(Offset.zero);
    final r = size.shortestSide / 2 - 2;
    canvas.drawCircle(
      c,
      r,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2
        ..color = C.silkLine,
    );
    final tick = Paint()
      ..strokeWidth = 1.5
      ..color = C.silk;
    for (var d = 0; d < 360; d += 30) {
      final a = d * math.pi / 180;
      final inner = d % 90 == 0 ? r - 12 : r - 7;
      canvas.drawLine(c.translate(math.sin(a) * inner, -math.cos(a) * inner), c.translate(math.sin(a) * (r - 2), -math.cos(a) * (r - 2)), tick);
    }
    for (final (i, l) in ['N', 'E', 'S', 'W'].indexed) {
      final a = i * math.pi / 2;
      final tp = TextPainter(
        text: TextSpan(text: l, style: T.label.copyWith(fontSize: 13, letterSpacing: 0, color: i == 0 ? C.red : C.silk)),
        textDirection: TextDirection.ltr,
      )..layout();
      final p = c.translate(math.sin(a) * (r - 24), -math.cos(a) * (r - 24));
      tp.paint(canvas, p - Offset(tp.width / 2, tp.height / 2));
      tp.dispose();
    }
    final a = hdg * math.pi / 180;
    final tip = c.translate(math.sin(a) * (r - 9), -math.cos(a) * (r - 9));
    final tail = c.translate(-math.sin(a) * 18, math.cos(a) * 18);
    canvas.drawLine(
      tail,
      c,
      Paint()
        ..strokeWidth = 3
        ..strokeCap = StrokeCap.round
        ..color = C.silk,
    );
    canvas.drawLine(
      c,
      tip,
      Paint()
        ..strokeWidth = 3
        ..strokeCap = StrokeCap.round
        ..color = C.hot,
    );
    canvas.drawCircle(c, 4, Paint()..color = C.text);
  }

  @override
  bool shouldRepaint(_CompassPainter o) => o.hdg != hdg;
}

Widget? _colour(SensorPort s, int ch) {
  final c = s.chipWith('rgb', ch);
  final hex = '${c?.vals['rgb'] ?? ''}';
  final v = hex.length == 6 ? int.tryParse(hex, radix: 16) : null;
  if (c == null || v == null) return null;
  final rgb = [(v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF];
  const cols = [C.red, C.green, Color(0xFF508CFF)];
  return _Square(
    picture: Container(
      decoration: BoxDecoration(
        color: Color(0xFF000000 | v),
        borderRadius: BorderRadius.circular(3),
        border: Border.all(color: C.silkLine),
      ),
    ),
    side: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      mainAxisSize: MainAxisSize.min,
      children: [
        const Text('COLOR', style: T.label),
        SelectableText('#${hex.toUpperCase()}', style: T.num.copyWith(fontSize: 22)),
        const SizedBox(height: 8),
        for (final (i, l) in ['R', 'G', 'B'].indexed)
          Padding(
            padding: const EdgeInsets.symmetric(vertical: 4),
            child: Row(
              children: [
                SizedBox(width: 14, child: Text(l, style: T.code)),
                Expanded(child: _Bar(rgb[i] / 255, color: cols[i])),
                SizedBox(width: 36, child: Text('${rgb[i]}', textAlign: TextAlign.right, style: T.code.copyWith(color: C.text))),
              ],
            ),
          ),
      ],
    ),
  );
}

Widget? _stick(SensorPort s, int ch) {
  final jx = s.numOn('jx', ch), jy = s.numOn('jy', ch);
  if (jx == null || jy == null) return null;
  final down = (s.numOn('btn', ch) ?? 0) > 0;
  return _Square(
    edge: down ? C.hot : null,
    picture: CustomPaint(painter: _PadPainter(jx, jy, down)),
    side: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      mainAxisSize: MainAxisSize.min,
      children: [
        _Cells([('X', jx.toStringAsFixed(0), C.text), ('Y', jy.toStringAsFixed(0), C.text)]),
        const SizedBox(height: 10),
        _Cells([('Button', down ? 'Pressed' : 'Up', down ? C.hot : C.text)]),
      ],
    ),
  );
}

/// The joystick's pad: where the stick is (0 to 255 each way), hot pink while it is pressed.
class _PadPainter extends CustomPainter {
  _PadPainter(this.jx, this.jy, this.down);
  final double jx, jy;
  final bool down;

  @override
  void paint(Canvas canvas, Size size) {
    final rule = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1.5
      ..color = C.silkLine;
    final box = (Offset.zero & size).deflate(2);
    canvas.drawRRect(RRect.fromRectAndRadius(box, const Radius.circular(3)), rule);
    final c = size.center(Offset.zero);
    canvas.drawLine(Offset(box.left + 6, c.dy), Offset(box.right - 6, c.dy), rule);
    canvas.drawLine(Offset(c.dx, box.top + 6), Offset(c.dx, box.bottom - 6), rule);
    canvas.drawCircle(c, 14, rule);
    final p = Offset(box.left + 12 + jx / 255 * (box.width - 24), box.top + 12 + jy / 255 * (box.height - 24));
    canvas.drawLine(
      c,
      p,
      Paint()
        ..strokeWidth = 2
        ..color = C.silk,
    );
    final col = down ? C.hot : C.teal;
    canvas.drawCircle(p, 11, Paint()..color = col.withValues(alpha: 0.25));
    canvas.drawCircle(
      p,
      11,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2
        ..color = col,
    );
  }

  @override
  bool shouldRepaint(_PadPainter o) => o.jx != jx || o.jy != jy || o.down != down;
}

// ---------------------------------------------------------------- the UnitV2 camera

/// The UnitV2's web page on its own Wi-Fi (M5UV2_...): its picture, live.
final _uv2Page = Uri.parse('http://10.254.239.1');

const _fnIcons = <String, IconData>{
  'Object Recognition': Ph.cube,
  'Face Detector': Ph.smiley,
  'Motion Tracker': Ph.personSimpleRun,
  'Code Detector': Ph.qrCode,
  'Shape Detector': Ph.shapes,
  'Color Tracker': Ph.palette,
  'Target Tracker': Ph.crosshair,
  'Camera Stream': Ph.videoCamera,
  'Face Recognition': Ph.userFocus,
  'Online Classifier': Ph.tagSimple,
  'Shape Matching': Ph.polygon,
  'Lane Line Tracker': Ph.roadHorizon,
  'Audio FFT': Ph.waveform,
};

bool _personLike(String t) {
  final l = t.toLowerCase();
  return l == 'person' || l == 'face' || l == 'unidentified';
}

/// Asks the Grove port's serial unit for UnitV2 function [fn] (the Recon's `grove cam`). False:
/// not sent (the Recon is not linked), said on the camera's view.
Future<bool> groveCamRun(SensorPort s, String fn) async {
  s.cam.ask(fn);
  final ok = await Board.I.send('grove cam $fn');
  if (!ok) {
    s.cam
      ..want = ''
      ..reply = 'the Recon is not linked'
      ..replyErr = true
      ..replyAt = timeNow();
  }
  return ok;
}

/// The UnitV2's functions as a grid of buttons: the one running lit, the one asked for amber.
Widget groveCamFunctions(SensorPort s, void Function(String fn) onPick) => ActionStrip([
  for (final (fn, label) in GroveCam.fns)
    (
      label,
      _fnIcons[fn] ?? Ph.camera,
      s.cam.pending && s.cam.want == fn
          ? C.amber
          : s.camOn && s.cam.fn == fn
          ? C.accent
          : C.text,
      () => onPick(fn),
    ),
]);

/// The functions in a sheet: the one picked is asked of the camera.
Future<void> pickGroveCam(BuildContext context, SensorPort s) => showSheet<void>(
  context: context,
  builder: (c) => SafeArea(
    child: ListView(
      shrinkWrap: true,
      padding: const EdgeInsets.only(bottom: 12),
      children: [
        const SectionHead('UnitV2 function', icon: Ph.camera),
        Padding(
          padding: const EdgeInsets.symmetric(horizontal: 16),
          child: groveCamFunctions(s, (fn) {
            Navigator.pop(c);
            unawaited(groveCamRun(s, fn));
          }),
        ),
      ],
    ),
  ),
);

/// M5Stack's UnitV2 camera on the Grove port: what its function finds over its picture's frame
/// (each thing boxed where it is; a person or a face hot pink), what it runs and how many it
/// found, a code's content to copy, and its functions to pick from. Its picture itself is on its
/// own Wi-Fi: its page opens from here. Then the port ([port]).
class GroveCamView extends StatefulWidget {
  const GroveCamView(this.s, {super.key, this.port, this.lead = const []});
  final SensorPort s;
  final Widget? port;

  /// What stands at the top of the column on a car's low, wide screen.
  final List<Widget> lead;
  @override
  State<GroveCamView> createState() => _GroveCamViewState();
}

class _GroveCamViewState extends State<GroveCamView> {
  Timer? _tick;
  bool _shown = true;

  @override
  void initState() {
    super.initState();
    // its findings go stale, and a switch's wait ends, while nothing comes
    _tick = Timer.periodic(const Duration(seconds: 1), (_) {
      if (mounted && _shown) setState(() {});
    });
  }

  @override
  void dispose() {
    _tick?.cancel();
    super.dispose();
  }

  Future<void> _open() async {
    final ok = await launchUrl(_uv2Page, mode: LaunchMode.externalApplication);
    if (!ok && mounted) showToast(context, const SnackBar(content: Text('Join the camera\'s Wi-Fi (M5UV2_...) first, then open its page.')));
  }

  /// What it says of what it found, or how a switch goes, and its colour.
  (String, Color) _detail(GroveCam k, bool video, bool audio) {
    final now = timeNow();
    if (k.pending) return ('Starting ${GroveCam.label(k.want)}', C.amber);
    if (k.replyErr && now.difference(k.replyAt) < const Duration(seconds: 10)) return ('Not started: ${k.reply}', C.red);
    if (video) return ('The picture is on its own Wi-Fi', C.sky);
    if (audio) return ('Its sound, as a spectrum, is on its web page', C.sky);
    if (!k.heard) return ('Nothing from it yet', C.muted);
    if (!k.fresh) return ('Quiet for ${_since(now.difference(k.at))}', C.amber);
    if (k.lk != null && k.lx != null && k.ly != null) return ('Lane line, slope ${k.lk!.toStringAsFixed(2)}', C.text);
    if (k.txt.isNotEmpty && k.fn != 'Code Detector') return ('${k.txt}${k.sc >= 0 ? ', score ${k.sc}' : ''}', C.text);
    if (k.txt.isNotEmpty) return ('Code read', C.green);
    if (k.obj.isEmpty) return ('Nothing in view', C.muted);
    return (k.obj.take(2).map((b) => b.p >= 0 ? '${b.type} ${b.p}%' : b.type).join(', '), C.text);
  }

  @override
  Widget build(BuildContext context) {
    _shown = pageShown(context);
    final s = widget.s, k = s.cam;
    final video = k.fn == 'Camera Stream', audio = k.fn == 'Audio FFT';
    final stale = !k.fresh;
    final Tag state;
    if (k.pending) {
      state = const Tag('Starting', color: C.amber);
    } else if (video || audio) {
      state = const Tag('On its Wi-Fi', color: C.sky);
    } else if (k.fresh) {
      state = const Tag('Live', color: C.green);
    } else {
      state = Tag(k.heard ? 'Quiet' : 'Waiting', color: C.amber);
    }
    final (detail, dc) = _detail(k, video, audio);
    final found = video || audio || k.n < 0 ? '--' : '${k.n}';
    final people = k.obj.where((b) => _personLike(b.type)).length;
    final car = CarSplit.of(context);
    final frame = AspectRatio(
      aspectRatio: GroveCam.w / GroveCam.h,
      child: Stack(
        fit: StackFit.expand,
        children: [
          ClipRRect(
            borderRadius: BorderRadius.circular(2),
            child: CustomPaint(painter: _CamPainter(k, stale: stale, boxes: !video && !audio)),
          ),
          if (video || audio)
            Center(
              child: Padding(
                padding: const EdgeInsets.all(16),
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Icon(video ? Ph.videoCamera : Ph.waveform, size: 34, color: C.sky),
                    const SizedBox(height: 8),
                    Text(video ? 'Video only' : 'Audio FFT', style: T.title),
                    const SizedBox(height: 4),
                    Text(
                      video ? 'Its picture is on its own Wi-Fi, M5UV2_...' : 'Its spectrum is on its own Wi-Fi, M5UV2_...',
                      textAlign: TextAlign.center,
                      style: T.body,
                    ),
                  ],
                ),
              ),
            )
          else if (!k.heard || (!stale && k.obj.isEmpty && k.lk == null && k.txt.isEmpty))
            Center(child: Text(k.heard ? 'Nothing in view' : 'Nothing from it yet', style: T.h2.copyWith(color: C.muted))),
        ],
      ),
    );
    final said = [
      _Cells([
        ('Running', k.fn.isEmpty ? '--' : GroveCam.label(k.fn), C.text),
        ('Found', found, stale ? C.muted : (k.n > 0 ? (people > 0 ? C.hot : C.teal) : C.text)),
      ]),
      const SizedBox(height: 10),
      Text(detail, style: T.row.copyWith(color: dc)),
    ];
    const fixed = Text('A UnitV: its function is its V-Function firmware. Burn another with M5Burner to change it.', style: T.meta);
    final rest = [
      if (k.txt.isNotEmpty && (k.fn == 'Code Detector' || k.fn.startsWith('FIND ') || k.fn.startsWith('TAG READER'))) _code(k),
      if (!video && !audio && k.obj.isNotEmpty && !stale) _found(k),
      const SectionHead('Wiring', icon: Ph.plug),
      Padding(
        padding: const EdgeInsets.fromLTRB(18, 0, 16, 0),
        child: Text(
          'The UnitV2 runs on its own USB-C (5 V, 500 mA): the Recon\'s red pin is 3.3 V. Three wires to the '
          'Grove port, GND, yellow and white, either way round, at 115200 baud; leave the red one out, or the '
          'camera\'s 5 V goes into the Recon. Its page: join its Wi-Fi (M5UV2_...) on $thisMachine, then Its page. '
          'Its Wi-Fi\'s password is published: change it on its page.',
          style: T.meta,
        ),
      ),
      if (widget.port != null) ...[const SectionHead('On the port', icon: Ph.plug), widget.port!],
    ];
    // a car's low, wide screen: what it runs and found in the column, the whole frame beside it
    if (car) {
      return CarSplit(
        side: [
          ...widget.lead,
          Align(alignment: Alignment.centerLeft, child: state),
          Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: said),
          if (s.camFixed)
            fixed
          else
            CarKeys([('Function', Ph.sliders, C.accent, () => pickGroveCam(context, s)), ('Its page', Ph.arrowSquareOut, C.accent, _open)]),
        ],
        child: LayoutBuilder(
          builder: (context, box) => ListView(
            padding: const EdgeInsets.only(top: 8, bottom: 16),
            children: [
              Center(
                child: ConstrainedBox(
                  constraints: BoxConstraints(maxWidth: math.max(200, (box.maxHeight - 34) * GroveCam.w / GroveCam.h + 34)),
                  child: Panel(margin: const EdgeInsets.fromLTRB(16, 0, 16, 8), padding: const EdgeInsets.all(8), child: frame),
                ),
              ),
              ...rest,
            ],
          ),
        ),
      );
    }
    return ListView(
      padding: const EdgeInsets.only(bottom: 16),
      children: [
        SectionHead('UnitV2 camera', mark: 'sensors', trailing: state),
        Panel(
          margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          padding: const EdgeInsets.all(8),
          child: Center(
            child: ConstrainedBox(constraints: const BoxConstraints(maxWidth: 640), child: frame),
          ),
        ),
        Panel(
          margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          padding: const EdgeInsets.all(12),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              ...said,
              const SizedBox(height: 12),
              if (s.camFixed)
                fixed
              else
                Row(
                  children: [
                    Expanded(child: Btn('Function', icon: Ph.sliders, kind: BtnKind.filled, expand: true, onTap: () => pickGroveCam(context, s))),
                    const SizedBox(width: 10),
                    Expanded(child: Btn('Its page', icon: Ph.arrowSquareOut, expand: true, onTap: _open)),
                  ],
                ),
            ],
          ),
        ),
        ...rest,
      ],
    );
  }

  /// A code it read, whole, to copy.
  Widget _code(GroveCam k) => Panel(
    margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Row(
          children: [
            const Expanded(child: Text('CODE READ', style: T.label)),
            Btn(
              'Copy',
              icon: Ph.copy,
              kind: BtnKind.ghost,
              onTap: () {
                unawaited(Clipboard.setData(ClipboardData(text: k.txt)));
                showToast(context, const SnackBar(content: Text('Copied')));
              },
            ),
          ],
        ),
        const SizedBox(height: 8),
        SelectableText(k.txt, style: T.body.copyWith(color: C.text)),
        if (k.more) ...[
          const SizedBox(height: 6),
          const Text('The camera read more than the Recon carries: this is its start.', style: T.meta),
        ],
      ],
    ),
  );

  /// What it found, each with its confidence and where.
  Widget _found(GroveCam k) => Panel(
    margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
    padding: const EdgeInsets.fromLTRB(14, 10, 14, 10),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        for (final b in k.obj)
          Padding(
            padding: const EdgeInsets.symmetric(vertical: 4),
            child: Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Padding(padding: const EdgeInsets.only(top: 6), child: Dot(_personLike(b.type) ? C.hot : C.teal)),
                const SizedBox(width: 10),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(b.p >= 0 ? '${b.type}  ${b.p}%' : b.type, style: T.row),
                      Text('${b.w} x ${b.h} px at ${b.x}, ${b.y}', style: T.code),
                    ],
                  ),
                ),
              ],
            ),
          ),
      ],
    ),
  );
}

/// The camera's frame: thirds, then each thing it found boxed where it is (in its 640 x 480),
/// named on a tab over the box; a lane line through its point at its slope. Stale findings dim.
class _CamPainter extends CustomPainter {
  _CamPainter(this.k, {required this.stale, required this.boxes});
  final GroveCam k;
  final bool stale, boxes;

  @override
  void paint(Canvas canvas, Size size) {
    canvas.drawRect(Offset.zero & size, Paint()..color = const Color(0xFF05070A));
    final rule = Paint()
      ..color = C.silkLine
      ..strokeWidth = 1;
    for (var i = 1; i < 3; i++) {
      canvas.drawLine(Offset(size.width * i / 3, 6), Offset(size.width * i / 3, size.height - 6), rule);
      canvas.drawLine(Offset(6, size.height * i / 3), Offset(size.width - 6, size.height * i / 3), rule);
    }
    if (!boxes) return;
    final sx = size.width / GroveCam.w, sy = size.height / GroveCam.h;
    for (final b in k.obj) {
      final r = Rect.fromLTWH(b.x * sx, b.y * sy, b.w * sx, b.h * sy).intersect((Offset.zero & size).deflate(1));
      if (r.width < 4 || r.height < 4) continue;
      final col = stale ? C.faint : _personLike(b.type) ? C.hot : C.teal;
      canvas.drawRect(
        r,
        Paint()
          ..style = PaintingStyle.stroke
          ..strokeWidth = 2
          ..color = col,
      );
      final tp = TextPainter(
        text: TextSpan(
          text: (b.p >= 0 ? '${b.type} ${b.p}' : b.type).toUpperCase(),
          style: const TextStyle(fontFamily: mono, fontSize: 11, fontWeight: FontWeight.w700, color: C.bg),
        ),
        textDirection: TextDirection.ltr,
      )..layout(maxWidth: math.max(20, size.width - r.left - 4));
      final th = tp.height + 2;
      final ty = r.top - th >= 0 ? r.top - th : r.top + 1;
      canvas.drawRect(Rect.fromLTWH(r.left, ty, tp.width + 6, th), Paint()..color = col);
      tp.paint(canvas, Offset(r.left + 3, ty + 1));
      tp.dispose();
    }
    final lx = k.lx, ly = k.ly, lk = k.lk;
    if (lx != null && ly != null && lk != null && !stale) {
      final x0 = lx - lk * ly, x1 = lx + lk * (GroveCam.h - ly);
      canvas.drawLine(
        Offset(x0 * sx, 0),
        Offset(x1 * sx, size.height),
        Paint()
          ..strokeWidth = 3
          ..color = C.teal,
      );
      canvas.drawCircle(
        Offset(lx * sx, ly * sy),
        6,
        Paint()
          ..style = PaintingStyle.stroke
          ..strokeWidth = 2
          ..color = C.hot,
      );
    }
  }

  @override
  bool shouldRepaint(_CamPainter o) => true;
}

// ---------------------------------------------------------------- M5Stack's air, voice, outputs and screens

/// The US EPA's band for a PM2.5 reading (µg/m³, its 2024 breakpoints), as the Recon names it
/// (the firmware's pms_core.h pms_band).
(String, Color) pmBand(double pm25) => pm25 < 9.05
    ? ('Good', C.green)
    : pm25 < 35.45
    ? ('Moderate', C.amber)
    : pm25 < 55.45
    ? ('Unhealthy for some', C.amber)
    : pm25 < 125.45
    ? ('Unhealthy', C.red)
    : pm25 < 225.45
    ? ('Very unhealthy', C.red)
    : ('Hazardous', C.red);

/// M5Stack's PM2.5 unit (a PMSA003 on the serial pins): fine dust, its band, its trace.
Widget? _dust(SensorPort s, int ch) {
  final c = s.chipWith('pm25', ch);
  final v = s.numOn('pm25', ch);
  if (c == null || v == null) return null;
  final (band, bc) = pmBand(v);
  String ug(String k) {
    final x = s.numOn(k, ch);
    return x == null ? '--' : '${x.toStringAsFixed(0)} µg/m³';
  }

  final n03 = s.numOn('n03', ch);
  return _Hero(
    label: 'PM2.5',
    value: v.toStringAsFixed(0),
    unit: 'µg/m³',
    state: band,
    stateColor: bc,
    edge: v >= 55.45 ? C.red : null,
    band: _BandBar(v, 9, 35.4),
    trace: c.hist['pm25'],
    traceSpan: 5,
    traceText: (x) => x.toStringAsFixed(0),
    note: n03 == null ? null : '${n03.toStringAsFixed(0)} particles over 0.3 µm in 0.1 L of air',
    cells: [('PM1.0', ug('pm1'), C.text), ('PM10', ug('pm10'), C.text)],
  );
}

/// M5Stack's ASR unit (offline voice commands on the serial pins): the newest command heard large,
/// the ones before it under it.
Widget? _asr(SensorPort s, int ch) {
  final c = s.chipWith('hn', ch);
  if (c == null) return null;
  final heard = s.asrHeard;
  final last = heard.isEmpty ? null : heard.last;
  final n = (c.vals['hn'] as num?)?.toInt() ?? heard.length;
  return _Hero(
    label: 'Heard',
    value: last?.$1 ?? 'Nothing yet',
    color: last == null ? C.muted : C.text,
    state: '$n heard',
    note: last == null ? 'Say its wake word, then a command.' : '${_since(timeNow().difference(last.$2))} ago',
    cells: [
      for (final h in heard.reversed.skip(1).take(3)) ('${_since(timeNow().difference(h.$2))} ago', h.$1, C.text),
    ],
  );
}

/// `grove set` to the Recon: a command for a unit it drives; told when the Recon is not linked.
Future<void> groveSet(BuildContext context, String cmd) async {
  final ok = await Board.I.send('grove set $cmd');
  if (!ok && context.mounted) showToast(context, const SnackBar(content: Text('Not sent: the Recon is not linked')));
}

String _on(int ch) => ch >= 0 ? '@$ch ' : '';

/// A number asked for on the phone's number pad: [title], at most [max] (and [min] at least),
/// [unit] after it. Null: cancelled, or out of range.
Future<int?> _askNumber(BuildContext context, String title, String unit, int min, int max, {int? now, bool signed = false}) async {
  final c = TextEditingController(text: now == null ? '' : '$now');
  final v = await showDialog<int>(
    context: context,
    builder: (ctx) => AskBox(
      title: Text(title),
      content: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          TextField(
            controller: c,
            autofocus: true,
            keyboardType: TextInputType.numberWithOptions(signed: signed), // the number pad, never the full keyboard
            inputFormatters: [FilteringTextInputFormatter.allow(RegExp(signed ? r'^-?\d*' : r'^\d*'))],
            decoration: InputDecoration(labelText: unit),
            onSubmitted: (t) => Navigator.of(ctx).pop(int.tryParse(t.trim())),
          ),
          const SizedBox(height: 10),
          Text('$min to $max $unit', style: T.meta),
        ],
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(ctx).pop(), child: const Text('Cancel')),
        TextButton(onPressed: () => Navigator.of(ctx).pop(int.tryParse(c.text.trim())), child: const Text('Set')),
      ],
    ),
  );
  return v != null && v >= min && v <= max ? v : null;
}

/// The C5's word that it could not do the last command, for 5 s.
Widget? _setErr(SensorPort s) => timeNow().difference(s.setErrAt) < const Duration(seconds: 5) && s.setErr.isNotEmpty
    ? Padding(padding: const EdgeInsets.only(top: 8), child: Text('Not done: ${s.setErr}', style: T.meta.copyWith(color: C.red)))
    : null;

/// A panel of big buttons, two to a row, under a title: the Recon's grids of buttons, as the app has them.
class _Buttons extends StatelessWidget {
  const _Buttons({required this.title, required this.buttons, this.note, this.foot});
  final String title;
  final String? note;
  final List<Widget> buttons;
  final Widget? foot;
  @override
  Widget build(BuildContext context) => Panel(
    margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
    padding: const EdgeInsets.fromLTRB(16, 14, 16, 14),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Text(title.toUpperCase(), style: T.label),
        if (note != null) ...[const SizedBox(height: 4), Text(note!, style: T.meta)],
        const SizedBox(height: 10),
        for (var i = 0; i < buttons.length; i += 2)
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: Row(
              children: [
                Expanded(child: buttons[i]),
                const SizedBox(width: 8),
                Expanded(child: i + 1 < buttons.length ? buttons[i + 1] : const SizedBox()),
              ],
            ),
          ),
        ?foot,
      ],
    ),
  );
}

/// M5Stack's 4-Relay unit: each relay a button, on in the accent, off plain; a tap switches it.
Widget? _relays(SensorPort s, int ch) {
  final m = s.numOn('rl', ch);
  if (m == null) return null;
  final mask = m.toInt();
  return Builder(
    builder: (context) => _Buttons(
      title: 'Relays',
      note: 'A tap switches a relay; its light follows it.',
      buttons: [
        for (var i = 0; i < 4; i++)
          Btn(
            'Relay ${i + 1}: ${mask >> i & 1 == 1 ? 'on' : 'off'}',
            icon: Ph.power,
            kind: mask >> i & 1 == 1 ? BtnKind.filled : BtnKind.tonal,
            expand: true,
            onTap: () => groveSet(context, 'relay ${_on(ch)}${mask ^ (1 << i)}'),
          ),
        Btn('All off', icon: Ph.stop, expand: true, onTap: () => groveSet(context, 'relay ${_on(ch)}0')),
        Btn('All on', icon: Ph.lightning, expand: true, onTap: () => groveSet(context, 'relay ${_on(ch)}15')),
      ],
      foot: _setErr(s),
    ),
  );
}

/// M5Stack's DAC (MCP4725, 0 to 3.3 V) and DAC2 (GP8413, two outputs, 0 to 10 V): what each is set to,
/// and a number to set it to.
Widget? _dac(SensorPort s, String unit, int ch) {
  final v = s.numOn('vo', ch);
  if (v == null) return null;
  final two = unit == 'DAC2';
  final v2 = s.numOn('vo2', ch);
  final maxMv = two ? 10000 : 3300;
  return Builder(
    builder: (context) => Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        _Hero(
          label: two ? 'Output 1' : 'Output',
          value: v.toStringAsFixed(2),
          unit: 'V',
          bar: v * 1000 / maxMv,
          barEnd: '${_trim(maxMv / 1000)} V',
          cells: [if (two) ('Output 2', v2 == null ? '--' : '${v2.toStringAsFixed(2)} V', C.text)],
        ),
        _Buttons(
          title: 'Set',
          buttons: [
            Btn(two ? 'Output 1' : 'Volts', icon: Ph.sliders, expand: true, onTap: () async {
              final mv = await _askNumber(context, two ? 'Output 1' : 'Output', 'mV', 0, maxMv, now: (v * 1000).round());
              if (mv != null && context.mounted) groveSet(context, 'dac ${_on(ch)}$mv${two && v2 != null ? ' ${(v2 * 1000).round()}' : ''}');
            }),
            if (two)
              Btn('Output 2', icon: Ph.sliders, expand: true, onTap: () async {
                final mv = await _askNumber(context, 'Output 2', 'mV', 0, maxMv, now: v2 == null ? null : (v2 * 1000).round());
                if (mv != null && context.mounted) groveSet(context, 'dac ${_on(ch)}${(v * 1000).round()} $mv');
              }),
            Btn('0 V', icon: Ph.stop, expand: true, onTap: () => groveSet(context, 'dac ${_on(ch)}0${two ? ' 0' : ''}')),
          ],
          foot: _setErr(s),
        ),
      ],
    ),
  );
}

/// M5Stack's 8Servos unit: each servo's angle on a button; a tap asks for a new one.
Widget? _servos(SensorPort s, int ch) {
  final a = [for (var i = 1; i <= 8; i++) s.numOn('s$i', ch)];
  if (a.every((x) => x == null)) return null;
  return Builder(
    builder: (context) => _Buttons(
      title: 'Servos',
      note: 'A tap sets a servo\'s angle, 0 to 180°. They want 5 V of their own: the Recon\'s port gives 3.3 V.',
      buttons: [
        for (var i = 0; i < 8; i++)
          Btn('Servo ${i + 1}: ${a[i] == null ? '--' : '${a[i]!.toStringAsFixed(0)}°'}', icon: Ph.arrowsClockwise, expand: true, onTap: () async {
            final d = await _askNumber(context, 'Servo ${i + 1}', '°', 0, 180, now: a[i]?.round());
            if (d != null && context.mounted) groveSet(context, 'servo ${_on(ch)}${i + 1} $d');
          }),
      ],
      foot: _setErr(s),
    ),
  );
}

/// M5Stack's Roller485 / RollerCAN (over I2C): its speed, where it is, what it draws; off, a speed, a position.
Widget? _roller(SensorPort s, int ch) {
  final c = s.chipWith('rpm', ch);
  final rpm = s.numOn('rpm', ch);
  if (c == null || rpm == null) return null;
  final on = (s.numOn('on', ch) ?? 0) != 0;
  final mode = '${c.vals['mode'] ?? ''}';
  String n(String k, int d, String u) {
    final x = s.numOn(k, ch);
    return x == null ? '--' : '${x.toStringAsFixed(d)} $u';
  }

  return Builder(
    builder: (context) => Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        _Hero(
          label: 'Speed',
          value: rpm.toStringAsFixed(0),
          unit: 'rpm',
          state: on ? (mode == 'pos' ? 'On, to a position' : mode == 'spd' ? 'On, at a speed' : 'On') : 'Off',
          stateColor: on ? C.green : C.silk,
          trace: c.hist['rpm'],
          traceSpan: 20,
          traceText: (x) => x.toStringAsFixed(0),
          cells: [('Position', n('pos', 1, '°'), C.text), ('Current', n('i', 3, 'A'), C.text), ('Supply', n('vin', 1, 'V'), C.text)],
        ),
        _Buttons(
          title: 'Drive',
          buttons: [
            Btn('Off', icon: Ph.stop, kind: on ? BtnKind.tonal : BtnKind.filled, expand: true, onTap: () => groveSet(context, 'roller ${_on(ch)}off')),
            Btn('Speed', icon: Ph.gauge, expand: true, onTap: () async {
              final r = await _askNumber(context, 'Speed', 'rpm', -2100, 2100, now: rpm.round(), signed: true);
              if (r != null && context.mounted) groveSet(context, 'roller ${_on(ch)}spd $r');
            }),
            Btn('Position', icon: Ph.arrowsClockwise, expand: true, onTap: () async {
              final p = await _askNumber(context, 'Position', '°', -36000, 36000, now: s.numOn('pos', ch)?.round(), signed: true);
              if (p != null && context.mounted) groveSet(context, 'roller ${_on(ch)}pos $p');
            }),
          ],
          foot: _setErr(s),
        ),
      ],
    ),
  );
}

/// A small screen on the port (Unit OLED, Mini OLED, LCD, Digi-Clock): what the Recon
/// put on it.
Widget? _screen(SensorPort s, String unit, int ch) {
  final c = s.chipWith('txt', ch);
  final t = '${c?.vals['txt'] ?? ''}';
  return _Hero(
    label: 'On its screen',
    value: t.isEmpty ? 'Nothing yet' : t.split('|').join('  '),
    color: t.isEmpty ? C.muted : C.text,
    note: unit == 'OLED' || unit == 'GLASS' || unit == 'GLASS2' || unit == 'MINI / GLASS2'
        ? 'On Recon, choose Mirror, 1:1, Alerts or Clock in Sensors. Swipe up from the bottom bar in an app to pin it, or from Home to unpin.'
        : unit == 'DIGI-CLOCK'
        ? 'The first number another unit on the port reads, else the Recon\'s clock (UTC).'
        : 'The first reading of another unit on the port, else the Recon\'s clock (UTC).',
  );
}

/// M5Stack's ID unit (an ATECC608B secure element): its serial number.
Widget? _ident(SensorPort s, int ch) {
  final c = s.chipWith('sn', ch);
  if (c == null) return null;
  return _Hero(
    label: 'Serial number',
    value: '${c.vals['sn']}',
    note: 'Its ATECC608B answers and is asleep again between looks.',
  );
}

/// `grove mode` to the Recon: the port's mode ('auto', 'laser-rx', 'laser-tx', 'synth', 'midi').
Future<void> grovePortMode(BuildContext context, String mode) async {
  final ok = await Board.I.send('grove mode $mode');
  if (!ok && context.mounted) showToast(context, const SnackBar(content: Text('Not sent: the Recon is not linked')));
}

/// The port's mode: AUTO finds units by themselves; M5Stack's Laser RX and TX are picked here, and its
/// Unit Synth and Unit MIDI can be (the Unit MIDI is found at its first note: picked, it plays with no
/// keyboard on it).
class GrovePortMode extends StatelessWidget {
  const GrovePortMode(this.s, {super.key});
  final SensorPort s;
  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final icons = btnIconFits(context, 'Laser RX', (box.maxWidth - 74) / 2);
      Widget b(String label, String mode, IconData icon) => Btn(
        label,
        icon: icons ? icon : null,
        kind: s.mode == mode ? BtnKind.filled : BtnKind.tonal,
        expand: true,
        onTap: () => grovePortMode(context, mode),
      );
      return _Buttons(
        title: 'Port mode',
        note: 'Auto finds units by themselves, the Unit MIDI at the first note played into it. M5Stack\'s Laser RX, Laser TX and Key use manual selection. Key reads the button only.',
        buttons: [
          b('Auto', 'auto', Ph.plug),
          b('Laser RX', 'laser-rx', Ph.target),
          b('Laser TX', 'laser-tx', Ph.broadcast),
          b('Synth', 'synth', Ph.pianoKeys),
          b('MIDI', 'midi', Ph.musicNotes),
          b('Key', 'key', Ph.keyboard),
        ],
      );
    },
  );
}

/// How the unit on the port is wired: its pins on the Recon's C5, its rate.
String groveWiring(SensorPort s) {
  String pin(int g) => g == 8 ? 'GPIO8 (yellow)' : g == 9 ? 'GPIO9 (white)' : 'GPIO$g';
  if (s.midiIn) return 'MIDI, ${s.baud} baud · played in on ${pin(s.rx)} · its synthesizer on ${pin(s.tx)}';
  if (s.midi) return 'MIDI, 31250 baud · its synthesizer on ${pin(s.rx)}';
  if (s.serial) {
    final rate = s.baud > 0 ? '${s.baud} baud · ' : '';
    return 'Serial ${rate}its TX to ${pin(s.rx)} · its RX to ${pin(s.tx)}';
  }
  if (s.laser) return 'Picked by the port mode · its signal on ${pin(s.rx)}';
  if (s.sda < 0) return 'I2C';
  return 'I2C 100 kHz · SDA ${pin(s.sda)} · SCL ${pin(s.scl)}';
}

/// The port's modes to pick from over a unit's own page, and how it is wired.
Future<void> pickGrovePortMode(BuildContext context, SensorPort s) => showSheet<void>(
  context: context,
  isScrollControlled: true,
  useSafeArea: true,
  builder: (c) => SafeArea(
    child: ListenableBuilder(
      listenable: Board.I,
      builder: (context, _) => ListView(
        shrinkWrap: true,
        padding: const EdgeInsets.only(bottom: 12),
        children: [
          GrovePortMode(s),
          if (s.unit.isNotEmpty) Padding(padding: const EdgeInsets.fromLTRB(18, 2, 16, 0), child: Text(groveWiring(s), style: T.meta)),
        ],
      ),
    ),
  ),
);

/// M5Stack's Laser RX: the beam, received or broken (a tripwire), the breaks counted, how long the last
/// lasted, when the last few were.
Widget? _laserRx(SensorPort s, int ch) {
  final c = s.chipWith('beam', ch);
  if (c == null) return null;
  final beam = (c.vals['beam'] as num?) != 0;
  final n = (c.vals['brk'] as num?)?.toInt() ?? 0, ms = (c.vals['brkms'] as num?)?.toInt() ?? 0;
  final b = s.laserBreaks;
  return Column(
    mainAxisSize: MainAxisSize.min,
    children: [
      _Hero(
        label: 'Beam',
        value: beam ? 'Received' : 'Broken',
        color: beam ? C.text : C.red,
        state: '$n ${n == 1 ? 'break' : 'breaks'}',
        note: b.isEmpty ? 'A break is counted once the beam is gone 20 ms; the Recon beeps.' : 'Last break ${_since(timeNow().difference(b.last))} ago',
        cells: [
          ('Last length', ms > 0 ? '$ms ms' : '--', C.text),
          for (final t in b.reversed.skip(1).take(2)) ('Before', '${_since(timeNow().difference(t))} ago', C.text),
        ],
      ),
      GrovePortMode(s),
    ],
  );
}

/// M5Stack's Laser TX: on, off, blinking, or lent to a serial link over the beam (9600 baud).
Widget? _laserTx(SensorPort s, int ch) {
  final c = s.chipWith('laser', ch);
  if (c == null) return null;
  final on = (c.vals['laser'] as num?) != 0, blink = (c.vals['blink'] as num?)?.toInt() ?? 0;
  final link = (c.vals['link'] as num?) == 1;
  final steady = blink == 0 && !link;
  return Builder(
    builder: (context) => Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        _Buttons(
          title: 'Laser',
          note: link
              ? 'Lent to a serial link at 9600 baud: messages sent on the Grove page go over the beam.'
              : 'Never aim it at eyes. It wants 5 V of its own: the Recon\'s port gives 3.3 V.',
          buttons: [
            Btn('On', icon: Ph.power, kind: steady && on ? BtnKind.filled : BtnKind.tonal, expand: true, onTap: () => groveSet(context, 'laser on')),
            Btn('Off', icon: Ph.stop, kind: steady && !on ? BtnKind.filled : BtnKind.tonal, expand: true, onTap: () => groveSet(context, 'laser off')),
            Btn(
              blink > 0 ? 'Blink: $blink ms' : 'Blink',
              icon: Ph.pulse,
              kind: blink > 0 ? BtnKind.filled : BtnKind.tonal,
              expand: true,
              onTap: () async {
                final ms = await _askNumber(context, 'Blink period', 'ms', 50, 10000, now: blink > 0 ? blink : 500);
                if (ms != null && context.mounted) await groveSet(context, 'laser blink $ms');
              },
            ),
            Btn(
              link ? 'Serial link: on' : 'Serial link',
              icon: Ph.linkSimple,
              kind: link ? BtnKind.filled : BtnKind.tonal,
              expand: true,
              onTap: () => groveSet(context, link ? 'laser link off' : 'laser link on'),
            ),
          ],
          foot: _setErr(s),
        ),
        GrovePortMode(s),
      ],
    ),
  );
}

/// M5Stack's EXT.IO unit (a PCA9554): its eight pins, high or low, input or output.
Widget? _pins(SensorPort s, int ch) {
  final io = s.numOn('io', ch), dir = s.numOn('dir', ch);
  if (io == null) return null;
  final m = io.toInt(), d = (dir ?? 255).toInt();
  String pin(int i) => '${m >> i & 1 == 1 ? 'High' : 'Low'}${d >> i & 1 == 1 ? '' : ', out'}';
  return Panel(
    margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
    padding: const EdgeInsets.fromLTRB(16, 14, 16, 14),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        const Text('PINS', style: T.label),
        const SizedBox(height: 10),
        _Cells([for (var i = 0; i < 4; i++) ('Pin $i', pin(i), m >> i & 1 == 1 ? C.accent : C.text)]),
        const SizedBox(height: 8),
        _Cells([for (var i = 4; i < 8; i++) ('Pin $i', pin(i), m >> i & 1 == 1 ? C.accent : C.text)]),
      ],
    ),
  );
}
