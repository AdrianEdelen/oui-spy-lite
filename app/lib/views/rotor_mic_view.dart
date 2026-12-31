// Drones > Rotor mic: the Recon's microphone and its own rotor detector (data/rotor_mic.dart;
// the Recon's ROTOR MIC module, mic_rotor.c). The panel under the Drones filter: Listen (the Recon's
// microphone on or off), its level, and the mark while a rotor holds, said as the Recon says it
// (ROTOR? and its blade-pass frequency: never "drone", a fan or a motor is harmonic and steady
// too). Each rotor the Recon marks is a row in the Drones lists, a hold to delete it.
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart' show ValueListenable;
import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart' show Ticker;

import '../data/blue_modes.dart' show Board;
import '../data/desk.dart' show thisMachine;
import '../data/mic_live.dart';
import '../data/rotor_mic.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart' show agoText, clock;

/// Listen, the level, the live mark and, while Listen is on, the Recon's waveform and waterfall
/// as its own ROTOR MIC screen draws them.
class RotorMicPanel extends StatefulWidget {
  const RotorMicPanel({super.key});

  @override
  State<RotorMicPanel> createState() => _RotorMicPanelState();
}

class _RotorMicPanelState extends State<RotorMicPanel> {
  @override
  void initState() {
    super.initState();
    // on screen: the Recon streams its rows while Listen is on (asked after this frame, not in it)
    WidgetsBinding.instance.addPostFrameCallback((_) => RotorMic.I.view(true));
  }

  @override
  void dispose() {
    Future.microtask(() => RotorMic.I.view(false));
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: RotorMic.I,
    builder: (context, _) {
      final r = RotorMic.I;
      final off = !r.supported;
      final mark = r.mark;
      final status = !r.supported
          ? (Board.I.attached ? 'An OUI SPY has no microphone: connect the Recon' : 'Connect the Recon to listen')
          : r.state.isNotEmpty
          ? r.state
          : !r.listening
          ? 'Off'
          : mark.on
          ? 'ROTOR? ${mark.hz.round()} Hz'
          : 'Listening';
      final sc = r.state.isNotEmpty ? C.amber : (mark.on ? C.hot : (r.listening ? C.green : C.muted));
      // grey out, never hide: with no Recon connected it shows, off
      return Opacity(
        opacity: off ? 0.38 : 1,
        child: Panel(
          margin: const EdgeInsets.fromLTRB(16, 6, 16, 4),
          padding: const EdgeInsets.fromLTRB(14, 10, 8, 12),
          edge: mark.on ? C.hot : null,
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Row(
                children: [
                  IconTile(Ph.waveform, r.listening ? C.accent : C.muted),
                  const SizedBox(width: 12),
                  Expanded(
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Text("Listen with the Recon's mic", style: T.item),
                        const SizedBox(height: 2),
                        Text(status, style: T.meta.copyWith(color: sc, fontWeight: mark.on ? FontWeight.w700 : null)),
                      ],
                    ),
                  ),
                  Switch(
                    key: const ValueKey('rotor-listen'),
                    value: r.listening,
                    onChanged: off ? null : (v) => r.listen(v),
                  ),
                ],
              ),
              if (r.listening) ...[
                const SizedBox(height: 10),
                _Level(r.level, hot: mark.on),
                if (!off) ...[const SizedBox(height: 10), const RotorMicLive()],
                if (mark.on) ...[
                  const SizedBox(height: 8),
                  Text(
                    '${mark.harmonics} harmonics, ${mark.rise.toStringAsFixed(0)} dB',
                    style: T.code.copyWith(fontSize: 11.5, color: C.hot),
                  ),
                ],
              ],
              const SizedBox(height: 8),
              Text("The Recon listens for a rotor's hum. Nothing is recorded.", style: T.meta.copyWith(height: 1.4)),
            ],
          ),
        ),
      );
    },
  );
}

/// The Recon's ROTOR MIC screen on the phone: the span (its own five), the waveform (triggered,
/// scaled as the Recon scales it), a kHz scale with the rotor's harmonics ticked and ROTOR? over
/// its line, and the waterfall, newest on top, in the Recon's colours: black 4 dB under each row's
/// floor through blue, cyan, green, amber and pink to white 46 dB over it; the rotor's line down
/// it. Drawn from the MICW lines the Recon sends while this shows (data/mic_live.dart).
class RotorMicLive extends StatefulWidget {
  const RotorMicLive({super.key});

  @override
  State<RotorMicLive> createState() => _RotorMicLiveState();
}

class _RotorMicLiveState extends State<RotorMicLive> with SingleTickerProviderStateMixin {
  final _imgs = MicRowImages();

  // The waterfall scrolls at the rate the rows come, every frame, a couple of rows behind the
  // newest: a burst of rows over Bluetooth glides in instead of jumping, a gap slows it a little.
  final _pos = ValueNotifier<double>(0); // rows scrolled in (the newest drawn, and the part of the next)
  late final Ticker _ticker;
  Duration _last = Duration.zero;
  MicLive get _live => Board.I.ctl.micLive;

  @override
  void initState() {
    super.initState();
    _ticker = createTicker(_tick); // here, not on first use: never made in dispose, off the tree
    _pos.value = _live.received.toDouble();
    _live.addListener(_onLive);
  }

  void _onLive() {
    if (!_ticker.isActive && _live.received > _pos.value) {
      _last = Duration.zero;
      _ticker.start();
    }
  }

  void _tick(Duration el) {
    final dt = _last == Duration.zero ? 1 / 60 : (el - _last).inMicroseconds / 1e6;
    _last = el;
    final live = _live, target = live.received.toDouble();
    var pos = _pos.value;
    if (pos > target) pos = target;
    final behind = target - pos;
    if (behind > 8) pos = target - 2; // far behind (the view was away): close to now at once
    final k = (1 + 0.5 * (behind - 2)).clamp(0.3, 2.5); // about two rows in hand
    pos = math.min(target, pos + live.rowRate * k * dt);
    _pos.value = pos;
    if (pos >= target && live.idleFor > 1) _ticker.stop(); // nothing coming: nothing to draw
  }

  @override
  void dispose() {
    _live.removeListener(_onLive);
    _ticker.dispose();
    _pos.dispose();
    _imgs.dispose();
    super.dispose();
  }

  // its own listener: the panel above builds it const, so a span picked here (RotorMic notifies)
  // would otherwise leave the segment where it was
  @override
  Widget build(BuildContext context) => ListenableBuilder(listenable: RotorMic.I, builder: (context, _) => _build());

  Widget _build() {
    final r = RotorMic.I, live = Board.I.ctl.micLive;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        Seg<int>(
          key: const ValueKey('rotor-span'),
          items: [for (final s in RotorMic.spans) (s, micSpanLabel(s))],
          value: r.span,
          onChanged: r.setSpan,
        ),
        const SizedBox(height: 8),
        ClipRRect(
          borderRadius: BorderRadius.circular(3),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              RepaintBoundary(child: CustomPaint(size: const Size.fromHeight(64), painter: MicWavePainter(live))),
              RepaintBoundary(child: CustomPaint(size: const Size.fromHeight(22), painter: MicAxisPainter(live, r.span))),
              RepaintBoundary(
                child: CustomPaint(
                  size: const Size.fromHeight(170),
                  painter: MicWaterfallPainter(live, _imgs, pos: _pos, waiting: r.liveQuiet ? "This Recon's firmware has no live view: update it" : null),
                ),
              ),
            ],
          ),
        ),
      ],
    );
  }
}

/// 1.5K, 3K, 6K, 12K, 16K.
String micSpanLabel(int hz) => hz % 1000 == 0 ? '${hz ~/ 1000}K' : '${(hz / 1000).toStringAsFixed(1)}K';

/// A frequency as the Recon's scale labels it: 500, 1K, 1.5K, 2.25K.
String micHzLabel(int hz) {
  if (hz < 1000) return '$hz';
  if (hz % 1000 == 0) return '${hz ~/ 1000}K';
  if (hz % 100 == 0) return '${hz ~/ 1000}.${hz % 1000 ~/ 100}K';
  return '${hz ~/ 1000}.${(hz % 1000 ~/ 10).toString().padLeft(2, '0')}K';
}

const micBg = Color(0xFF05070A);

/// The Recon's waterfall colours (app_mic.cpp, the SDR's): 256 steps.
final List<Color> micPalette = () {
  const k = [(0, 7, 9, 12), (40, 14, 22, 70), (90, 24, 90, 220), (140, 46, 230, 214), (185, 61, 255, 154), (220, 255, 214, 71), (245, 255, 61, 168), (255, 255, 255, 255)];
  return List<Color>.generate(256, (i) {
    var j = 0;
    while (j < 6 && i > k[j + 1].$1) {
      j++;
    }
    final a = k[j], b = k[j + 1], span = b.$1 - a.$1;
    final t = span > 0 ? (i - a.$1) / span : 0.0;
    int mix(int x, int y) => (x + (y - x) * t).round();
    return Color.fromARGB(255, mix(a.$2, b.$2), mix(a.$3, b.$3), mix(a.$4, b.$4));
  });
}();

/// A code's colour step: 4 dB under the row's floor black, 46 dB over it white (as the Recon).
int micStep(int code, int floor) => ((code - (floor - 8)) * 255 ~/ 100).clamp(0, 255);

/// The waveform: each column from its lowest to its highest sample, the accent on black.
class MicWavePainter extends CustomPainter {
  MicWavePainter(this.live) : super(repaint: live);
  final MicLive live;

  @override
  void paint(Canvas canvas, Size size) {
    canvas.drawRect(Offset.zero & size, Paint()..color = micBg);
    final mid = size.height / 2;
    final dot = Paint()..color = C.line;
    for (var x = 0.0; x < size.width; x += 4) {
      canvas.drawRect(Rect.fromLTWH(x, mid, 1.5, 1), dot);
    }
    final w = live.wave;
    if (w == null || w.length < 4) return;
    final n = w.length ~/ 2, cw = size.width / n;
    double y(int v) => mid - v / 127 * (mid - 1);
    final top = Path(), p = Paint()..color = C.accent;
    top.moveTo(0, y(w[1]));
    for (var i = 0; i < n; i++) {
      top.lineTo((i + 0.5) * cw, y(w[2 * i + 1]));
    }
    for (var i = n - 1; i >= 0; i--) {
      top.lineTo((i + 0.5) * cw, y(w[2 * i]) + 1);
    }
    top.close();
    canvas.drawPath(top, p);
  }

  @override
  bool shouldRepaint(covariant MicWavePainter old) => old.live != live;
}

/// The kHz scale: a tick and a label every 250 Hz to 2 kHz (as the span), the rotor's harmonics
/// ticked hot pink and ROTOR? and its frequency over its line.
class MicAxisPainter extends CustomPainter {
  MicAxisPainter(this.live, this.want) : super(repaint: live);
  final MicLive live;
  final int want;

  @override
  void paint(Canvas canvas, Size size) {
    canvas.drawRect(Offset.zero & size, Paint()..color = micBg);
    final span = live.rows.isNotEmpty ? live.span : want;
    if (span <= 0) return;
    final w = size.width;
    final step = span <= 1500 ? 250 : span <= 3000 ? 500 : span <= 6000 ? 1000 : 2000;
    final tick = Paint()..color = C.muted;
    for (var f = step; f < span; f += step) {
      final x = f / span * w;
      canvas.drawRect(Rect.fromLTWH(x - 0.5, 0, 1, 4), tick);
      final tp = _tp(micHzLabel(f), C.muted, 9.5);
      if (x - tp.width / 2 > 0 && x + tp.width / 2 < w) tp.paint(canvas, Offset(x - tp.width / 2, 6));
    }
    final rot = live.rotHz;
    if (rot > 0) {
      final hot = Paint()..color = C.hot;
      for (var h = 1; h <= 16; h++) {
        if (live.rotMask & (1 << (h - 1)) == 0) continue;
        final x = h * rot / span * w;
        if (x >= w) break;
        canvas.drawRect(Rect.fromLTWH(x - 1, 0, 2, 6), hot);
      }
      final tp = _tp('ROTOR? ${rot.round()} HZ', C.hot, 10, bold: true);
      final x = (rot / span * w - tp.width / 2).clamp(0.0, math.max(0.0, w - tp.width)).toDouble();
      canvas.drawRect(Rect.fromLTWH(x - 2, 5, tp.width + 4, tp.height + 1), Paint()..color = micBg);
      tp.paint(canvas, Offset(x, 6));
    }
  }

  @override
  bool shouldRepaint(covariant MicAxisPainter old) => old.live != live || old.want != want;
}

/// The waterfall: a row a line from the Recon, newest on top, each the Recon's colours against
/// its own floor; the rotor's line down it, dashed hot pink.
class MicWaterfallPainter extends CustomPainter {
  MicWaterfallPainter(this.live, this.images, {this.pos, this.waiting}) : super(repaint: pos == null ? live : Listenable.merge([live, pos]));
  final MicLive live;
  final MicRowImages images;

  /// Rows scrolled in (the view's smooth scroll); null: the newest row at the top.
  final ValueListenable<double>? pos;

  /// Said while no row has come (null: the waterfall is on its way).
  final String? waiting;

  @override
  void paint(Canvas canvas, Size size) {
    try {
      _paint(canvas, size);
    } finally {
      images.keep(live.rows);
    }
  }

  void _paint(Canvas canvas, Size size) {
    canvas.drawRect(Offset.zero & size, Paint()..color = micBg);
    final rows = live.rows;
    if (rows.isEmpty) {
      final tp = _tp(waiting ?? "The Recon's waterfall comes in here", waiting != null ? C.amber : C.muted, 11);
      tp.paint(canvas, Offset((size.width - tp.width) / 2, (size.height - tp.height) / 2));
      return;
    }
    final rh = size.height / MicLive.keep, p = Paint()..filterQuality = FilterQuality.none;
    // the newest row is number received - 1; at scroll position s, row g sits (s - 1 - g) rows down
    final s = pos?.value ?? live.received.toDouble(), newest = live.received - 1;
    canvas.save();
    canvas.clipRect(Offset.zero & size);
    for (var i = 0; i < rows.length; i++) {
      final top = (s - 1 - (newest - i)) * rh;
      if (top <= -rh) continue; // not scrolled in yet
      if (top >= size.height) break;
      final row = rows[i], img = images.of(row), dst = Rect.fromLTRB(0, top, size.width, top + rh + 0.4);
      if (img != null) {
        canvas.drawImageRect(img, Rect.fromLTWH(0, 0, img.width.toDouble(), 1), dst, p);
      } else {
        final cw = size.width / row.d.length;
        for (var k = 0; k < row.d.length; k++) {
          canvas.drawRect(Rect.fromLTWH(k * cw, top, cw + 0.4, rh + 0.4), Paint()..color = micPalette[micStep(row.d[k], row.floor)]);
        }
      }
    }
    canvas.restore();
    final rot = live.rotHz;
    if (rot > 0 && rot < live.span) {
      final x = rot / live.span * size.width, hot = Paint()..color = C.hot;
      for (var y = 0.0; y < size.height; y += 6) {
        canvas.drawRect(Rect.fromLTWH(x - 1, y, 2, 3), hot);
      }
    }
  }

  @override
  bool shouldRepaint(covariant MicWaterfallPainter old) => old.live != live || old.pos != pos || old.waiting != waiting;
}

/// Each waterfall row as an image one pixel high, made the first time it is drawn; a row gone
/// from the waterfall has its image disposed then and there.
class MicRowImages {
  final _img = <MicRow, ui.Image>{};
  final _none = <MicRow>{};

  ui.Image? of(MicRow r) {
    final have = _img[r];
    if (have != null || _none.contains(r)) return have;
    try {
      final rec = ui.PictureRecorder();
      final c = Canvas(rec);
      for (var k = 0; k < r.d.length; k++) {
        c.drawRect(Rect.fromLTWH(k.toDouble(), 0, 1, 1), Paint()..color = micPalette[micStep(r.d[k], r.floor)]);
      }
      final pic = rec.endRecording();
      final img = pic.toImageSync(r.d.length, 1);
      pic.dispose();
      return _img[r] = img;
    } catch (_) {
      _none.add(r); // drawn as rectangles instead
      return null;
    }
  }

  /// Lets go of every row not in [rows].
  void keep(List<MicRow> rows) {
    if (_img.length + _none.length <= rows.length + 16) return;
    final live = Set<MicRow>.identity()..addAll(rows);
    _img.removeWhere((r, img) {
      if (live.contains(r)) return false;
      img.dispose();
      return true;
    });
    _none.removeWhere((r) => !live.contains(r));
  }

  void dispose() {
    for (final img in _img.values) {
      img.dispose();
    }
    _img.clear();
    _none.clear();
  }
}

final _laid = <String, TextPainter>{};

TextPainter _tp(String t, Color c, double size, {bool bold = false}) {
  final k = '$t|${c.toARGB32()}|$size|$bold';
  final have = _laid[k];
  if (have != null) return have;
  if (_laid.length > 200) _laid.clear();
  return _laid[k] = TextPainter(
    text: TextSpan(
      text: t,
      style: TextStyle(fontFamily: mono, fontSize: size, color: c, fontWeight: bold ? FontWeight.w800 : FontWeight.w500, letterSpacing: 0.4),
    ),
    textDirection: TextDirection.ltr,
  )..layout();
}

/// The microphone's level, -100 to 0 dBFS, as a bar.
class _Level extends StatelessWidget {
  const _Level(this.db, {required this.hot});
  final double db;
  final bool hot;
  @override
  Widget build(BuildContext context) {
    final f = ((db + 100) / 100).clamp(0.0, 1.0);
    return Row(
      children: [
        Text('LEVEL', style: T.silk.copyWith(fontSize: 9.5)),
        const SizedBox(width: 8),
        Expanded(
          child: ClipRRect(
            borderRadius: BorderRadius.circular(2),
            child: LinearProgressIndicator(value: f, minHeight: 6, color: hot ? C.hot : C.accent, backgroundColor: C.line),
          ),
        ),
        const SizedBox(width: 8),
        SizedBox(width: 64, child: Text('${db.round()} dBFS', textAlign: TextAlign.right, style: T.code.copyWith(fontSize: 11))),
      ],
    );
  }
}

/// One rotor heard: its blade-pass frequency, its harmonics, when and how long; a hold (a right
/// click on a desktop) deletes it.
class RotorDetRow extends StatelessWidget {
  const RotorDetRow(this.d, {super.key});
  final RotorDet d;

  Future<void> _menu(BuildContext context) async {
    final pick = await showSheet<bool>(
      context: context,
      builder: (c) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          padding: const EdgeInsets.only(bottom: 8),
          children: [
            Padding(
              padding: const EdgeInsets.fromLTRB(20, 18, 20, 0),
              child: Text('ROTOR? ${d.hz.round()} Hz', style: T.title.copyWith(fontSize: 20)),
            ),
            Padding(
              padding: const EdgeInsets.fromLTRB(20, 4, 20, 0),
              child: Text(clock(d.start, date: true), style: T.code.copyWith(fontSize: 13)),
            ),
            const SizedBox(height: 8),
            ListTile(
              key: const ValueKey('rotor-delete'),
              leading: const Icon(Ph.trash, color: C.red),
              title: const Text('Delete this detection', style: TextStyle(fontFamily: sans, color: C.red, fontWeight: FontWeight.w600)),
              subtitle: Text('Off $thisMachine. A rotor heard again is listed again.', style: T.meta.copyWith(fontSize: 13)),
              onTap: () => Navigator.pop(c, true),
            ),
          ],
        ),
      ),
    );
    if (pick != true) return;
    await RotorMic.I.forget(d);
    App.I.m.toast('Deleted ROTOR? ${d.hz.round()} Hz');
  }

  @override
  Widget build(BuildContext context) {
    final live = RotorMic.I.isLive(d);
    final secs = (d.end - d.start).round();
    return InkWell(
      onLongPress: () => _menu(context),
      onSecondaryTap: () => _menu(context),
      child: Padding(
        padding: const EdgeInsets.fromLTRB(14, 10, 14, 10),
        child: Row(
          children: [
            Icon(Ph.waveform, size: 19, color: live ? C.hot : C.orange),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text('ROTOR? ${d.hz.round()} Hz', style: T.row.copyWith(fontSize: 14)),
                  const SizedBox(height: 2),
                  Text(
                    [
                      '${d.harmonics} harmonics',
                      '${secs}s',
                      if (d.lat != null) 'placed',
                      live ? 'NOW' : agoText(d.end),
                    ].join('  ·  '),
                    style: T.code.copyWith(fontSize: 11, color: live ? C.hot : C.muted),
                  ),
                ],
              ),
            ),
          ],
        ),
      ),
    );
  }
}
