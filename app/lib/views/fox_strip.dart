// The foxhunt map's strip (fox_hunt_map.dart), while the board on this phone hunts (fox_hunt.dart
// FoxHunt.running: Foxhunter's target, an FPV channel or the SDR, hunted from here or on the
// Recon's own screen):
//
// - what is hunted: the device by its name (the name you gave it, its own, else its MAC) with the
//   pencil to name it (as its page does: common.dart askRenameDevice), or Any device probing for
//   <name> for a probe hunt (fox_probe.dart); none for an FPV or SDR hunt;
// - the meter (fox_meter.dart): its signal now in dBm, big, a bar of it on the walk's colour ramp,
//   the strongest so far (its mark on the bar and its number) and which way it is going; a probe
//   hunt's reading held between its bursts with its age, the bar's fill see-through while it is;
// - the pulse (the user: "Map hybrid still needs the vibration and pulse too"): FIND IT's beat
//   (fox_buzz.dart), faster as the signal rises, a flat ring that beats by the dBm, so you can walk
//   toward the faster pulse without reading numbers; BUZZ, when on, vibrates in step with it;
// - a tap on the meter opens the strip a little, the signal's last two minutes under it (FIND
//   IT's trace), and closes it again;
// - WALK / SPIN (the user: "We can easily switch between walk and spin modes"): WALK the walk,
//   its pulse and BUZZ; SPIN a spin sweep on the board (`fox sweep start`, the sweep panel's verbs),
//   its turn's progress while you turn with the yagi, then its fan on the map and back to WALK by
//   itself, saying the spin is done and which way it points. Greyed with the reason where the
//   board has no IMU (an OUI SPY), refused it, or no board hunts here. The Recon's own screen
//   keeps its own SWEEP and WALK (no console verb switches it);
// - BUZZ: the phone vibrates with the signal, faster and stronger as it rises, while the strip
//   is on view. A computer has nothing to vibrate: greyed there, it takes no taps;
// - HEAT: the walk's readings as a heatmap under it (fox_heat.dart).
//
// On a wide window it keeps to a phone's width at the left. It listens to the hunt and the board
// itself, so a reading redraws the strip alone, never the map; hidden (a page over it), it holds
// still and its pulse stops.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/blue_modes.dart' show BoardFamily, FoxSweep;
import '../data/desk.dart' show deskBuild, thisMachine;
import '../data/fox_buzz.dart';
import '../data/fox_hunt.dart';
import '../data/fox_meter.dart';
import '../main.dart' show App;
import '../theme.dart';
import 'common.dart' show RenamePencil, askRenameDevice;
import 'fox_app_hunt.dart' show FoxAppHunt;
import 'fox_hud.dart';
import 'hunt_stop.dart' show huntMark;
import 'fox_map.dart' show foxRssiColor;
import 'map_view.dart' show MapCredit;
import 'map_layers.dart' show compassOf, mapChip, mapStrip;
import 'proximity_view.dart' show FindItTrace;
import 'shown.dart' show pageShown;

/// The strip at most this wide on a wide window (a phone's width): its bar reads as a meter.
const foxStripMaxW = 560.0;

class FoxHuntStrip extends StatefulWidget {
  const FoxHuntStrip({super.key, required this.buzz, required this.heat, required this.onBuzz, required this.onHeat, this.hunt, this.hud});

  /// BUZZ and HEAT on (the map's prefs), and what their taps do.
  final bool buzz, heat;
  final VoidCallback onBuzz, onHeat;

  /// FoxHunt.I unless given (tests).
  final FoxHunt? hunt;

  /// The foxhunt map filling the screen: the strip laid out as its HUD (fox_hud.dart), over the
  /// whole of it, the meter at the top left, the modes at the bottom left, the slots' at the right.
  final FoxHudSlots? hud;

  /// The beats since the app started, and those the phone buzzed (tests: the pulse and BUZZ are
  /// one beat).
  @visibleForTesting
  static int debugBeats = 0, debugBuzzes = 0;

  @override
  State<FoxHuntStrip> createState() => _FoxHuntStripState();
}

class _FoxHuntStripState extends State<FoxHuntStrip> with SingleTickerProviderStateMixin {
  FoxHunt get h => widget.hunt ?? FoxHunt.I;

  FoxMeterRead _m = const FoxMeterRead();
  bool _shown = false;
  Timer? _tick;

  // the beat, with the signal as it is at each (fox_buzz.dart): a fresh reading only, never a
  // probe hunt's held between its bursts; each beat the ring, and with BUZZ on the phone too
  late final _pulse = FoxPulse(() => _shown ? h.meter.live : null, _beat);
  late final _ring = AnimationController(vsync: this, duration: const Duration(milliseconds: 420));

  void _beat(num dbm) {
    FoxHuntStrip.debugBeats++;
    _ring.forward(from: 0);
    if (_buzzing) {
      FoxHuntStrip.debugBuzzes++;
      foxBuzz(dbm);
    }
  }

  // opened: the signal's last two minutes under the meter
  bool _open = false;

  // ---- WALK / SPIN
  // SPIN tapped at [_spinAt] (the board's own clock): a spin of the board's since then runs, or
  // waits for its first line; done, said so with its bearing till [_doneUntil]
  double _spinAt = 0, _doneUntil = 0;
  bool _asked = false;
  Timer? _spinPoll;

  FoxSweep? get _sw {
    final s = h.board.ctl.sweep;
    return s != null && s.ts >= _spinAt ? s : null;
  }

  bool get _spinning => _asked || (_sw?.sweeping ?? false);

  /// Why this board cannot spin (null when it can): no board that hunts here, no IMU (an OUI SPY),
  /// its IMU silent, or it refused the spin.
  String? get _noSpin {
    final b = h.board;
    if (h is FoxAppHunt || !b.unified) return 'Spins need a Recon on $thisMachine, with its yagi';
    if (b.family != BoardFamily.recon) return 'Spins need the Recon\'s IMU: the ${b.named} has none';
    final last = b.ctl.sweep;
    if (last != null && last.j.containsKey('imu') && !last.imu) return 'Spins need the Recon\'s IMU, and it is not answering';
    final r = b.ctl.lastReply;
    if (r.startsWith('ERR fox sweep')) return '${b.whoCap} can\'t spin: ${r.substring(r.indexOf(':') + 1).trim()}';
    return null;
  }

  Future<void> _spin() async {
    if (_noSpin != null || _spinning) return;
    setState(() {
      _asked = true;
      _spinAt = h.board.now;
      _doneUntil = 0;
    });
    await h.board.foxSweep('start');
    _spinPoll ??= Timer.periodic(const Duration(milliseconds: 350), (_) => _pollSpin());
  }

  /// While it spins: its progress asked for (as the sweep panel does), till it is done (back to
  /// WALK, and said so), or never began.
  void _pollSpin() {
    if (!mounted) return;
    final s = _sw, now = h.board.now;
    if (s != null && s.sweeping) _asked = false;
    if (s != null && s.done && !_asked || _asked && now - _spinAt > 6 || !_spinning) {
      _spinPoll?.cancel();
      _spinPoll = null;
      final done = s != null && s.done;
      setState(() {
        _asked = false;
        if (done) _doneUntil = now + 12;
      });
      return;
    }
    unawaited(h.board.foxSweep());
    setState(() {});
  }

  Future<void> _walk() async {
    if (!_spinning) return;
    _spinPoll?.cancel();
    _spinPoll = null;
    // walking: the spin's last line no longer counts (its stop answered or not)
    setState(() {
      _asked = false;
      _spinAt = h.board.now + 0.001;
    });
    await h.board.foxSweep('stop');
  }

  /// Buzzing: on view, BUZZ on, on a phone.
  bool get _buzzing => _shown && widget.buzz && !deskBuild;

  @override
  void initState() {
    super.initState();
    h.addListener(_changed);
    h.board.addListener(_changed);
    _m = h.meter;
  }

  @override
  void didUpdateWidget(FoxHuntStrip old) {
    super.didUpdateWidget(old);
    if (old.buzz != widget.buzz) _sync();
  }

  @override
  void dispose() {
    h.removeListener(_changed);
    h.board.removeListener(_changed);
    _tick?.cancel();
    _spinPoll?.cancel();
    _pulse.stop();
    _ring.dispose();
    super.dispose();
  }

  /// What the strip calls the hunt: a probe hunt's network, or the device hunted by its MAC by
  /// its name (the name you gave it, its own, else the MAC itself); '' for an FPV or SDR hunt.
  String get _name {
    if (h.probe.isNotEmpty) return 'Any device probing for ${h.board.ctl.foxProbeName}';
    final mac = h.target;
    if (mac.isEmpty) return '';
    return App.ready ? App.I.m.labelOf(mac) : mac;
  }

  String _drawnName = '';

  /// The hunt or the board changed (or a second went by): the meter read again, the strip redrawn
  /// only when what it shows changed (its signal, or the name, renamed elsewhere).
  void _changed() {
    if (!mounted || !_shown) return;
    final m = h.meter;
    final same = m.sameAs(_m) && _name == _drawnName;
    _m = m;
    if (!same) setState(() {});
  }

  /// On view or not: the second's tick (a reading goes stale with no line coming) and the beat.
  void _sync() {
    if (!mounted) return;
    if (_shown) {
      _tick ??= Timer.periodic(const Duration(seconds: 1), (_) => _changed());
    } else {
      _tick?.cancel();
      _tick = null;
    }
    // the pulse beats while on view (the ring); BUZZ, when on, rides it ([_beat])
    if (_shown) {
      _pulse.start();
    } else {
      _pulse.stop();
    }
  }

  /// What is hunted, marked: an FPV channel, the SDR, a network's probe hunt; Foxhunter's device
  /// the hunt's raccoon (hunt_stop.dart).
  static Widget _mark(String src, Color c) => switch (src) {
    'fpv' => Icon(Ph.videoCamera, size: 15, color: c),
    'sdr' => Icon(Ph.waveform, size: 15, color: c),
    'probe' => Icon(Ph.wifiHigh, size: 15, color: c),
    _ => huntMark(15, c),
  };

  @override
  Widget build(BuildContext context) {
    final shown = pageShown(context);
    if (shown != _shown) {
      _shown = shown;
      if (shown) _m = h.meter;
      WidgetsBinding.instance.addPostFrameCallback((_) => _sync());
    }
    final m = _m;
    final dbm = m.dbm;
    final c = dbm == null ? C.silk : foxRssiColor(dbm);
    final (trendIcon, trendWord, trendColor) = switch (m.trend) {
      FoxTrend.rising => (Ph.trendUp, 'Rising', C.green),
      FoxTrend.falling => (Ph.trendDown, 'Falling', C.red),
      FoxTrend.steady => (Ph.minus, 'Steady', C.soft),
      FoxTrend.unknown => (null, '', C.silk),
    };
    final best = m.best;
    final name = _drawnName = _name;
    final meter = InkWell(
      key: const ValueKey('huntMeter'),
      // opened a little (the last two minutes) or closed again
      onTap: () => setState(() => _open = !_open),
      child: Padding(
        padding: const EdgeInsets.fromLTRB(10, 6, 10, 7),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            // what is hunted, by its name (it wraps, never cut short), the device's with its pencil
            if (name.isNotEmpty) ...[
              Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  // (an address, where it has no name: one line, whole)
                  Flexible(
                    child: name == h.target
                        ? FittedBox(
                            fit: BoxFit.scaleDown,
                            alignment: Alignment.centerLeft,
                            child: Text(name, key: const ValueKey('huntMeterName'), maxLines: 1, softWrap: false, style: T.row.copyWith(fontSize: 12, height: 1.2, color: C.text)),
                          )
                        : Text(name, key: const ValueKey('huntMeterName'), style: T.row.copyWith(fontSize: 12, height: 1.2, color: C.text)),
                  ),
                  if (h.target.isNotEmpty) ...[
                    const SizedBox(width: 2),
                    RenamePencil(onTap: () => askRenameDevice(context, h.target), named: App.ready && App.I.m.aliasOf(h.target).isNotEmpty, size: 13),
                  ],
                ],
              ),
              const SizedBox(height: 3),
            ],
            // the signal now and which way it goes; never cut short: a narrow cell shrinks it
            FittedBox(
              fit: BoxFit.scaleDown,
              alignment: Alignment.centerLeft,
              child: Row(
                mainAxisSize: MainAxisSize.min,
                crossAxisAlignment: CrossAxisAlignment.center,
                children: [
                  _mark(h.source, dbm == null ? C.silk : c),
                  const SizedBox(width: 6),
                  // the pulse: a flat ring each beat, faster as the signal rises (no glow)
                  SizedBox(
                    key: const ValueKey('huntPulse'),
                    width: 24,
                    height: 24,
                    child: AnimatedBuilder(animation: _ring, builder: (c0, _) => CustomPaint(painter: _BeatRing(_ring.value, dbm == null ? C.silk : c))),
                  ),
                  const SizedBox(width: 6),
                  Text(dbm == null ? '--' : '${dbm.round()}', key: const ValueKey('huntMeterDbm'), style: T.num.copyWith(fontSize: 26, height: 1.0, color: c)),
                  const SizedBox(width: 4),
                  Text(dbm == null ? 'NOT HEARD' : 'DBM', style: T.silk.copyWith(fontSize: 9, letterSpacing: 0.8)),
                  // a probe hunt's last reading, held between its bursts: how old it is
                  if (m.held) ...[
                    const SizedBox(width: 8),
                    Text('${foxAgeText(m.ago).toUpperCase()} AGO', key: const ValueKey('huntMeterAge'), style: T.silk.copyWith(fontSize: 9, letterSpacing: 0.8, color: C.amber)),
                  ],
                  if (trendIcon != null) ...[
                    const SizedBox(width: 12),
                    Icon(trendIcon, size: 15, color: trendColor),
                    const SizedBox(width: 4),
                    Text(trendWord.toUpperCase(), style: T.silk.copyWith(fontSize: 9, letterSpacing: 0.8, color: trendColor)),
                  ],
                ],
              ),
            ),
            const SizedBox(height: 6),
            // its bar, the strongest so far marked on it, and that number
            Row(
              children: [
                Expanded(
                  child: SizedBox(height: 7, child: CustomPaint(painter: FoxMeterBar(dbm, best, held: m.held))),
                ),
                const SizedBox(width: 8),
                Text(best == null ? 'BEST --' : 'BEST ${best.round()}', style: T.silk.copyWith(fontSize: 9, letterSpacing: 0.8, color: best == null ? C.silk : C.text)),
              ],
            ),
            // opened: the signal's last two minutes (FIND IT's trace)
            if (_open) ...[
              const SizedBox(height: 6),
              Text('LAST TWO MINUTES', style: T.silk.copyWith(fontSize: 8.5, letterSpacing: 0.8)),
              const SizedBox(height: 2),
              SizedBox(
                key: const ValueKey('huntTrace'),
                height: 40,
                child: CustomPaint(painter: FindItTrace([for (final (t, v) in h.meterReads(since: 120)) (t, v.round())], h.board.now), size: Size.infinite),
              ),
            ],
          ],
        ),
      ),
    );
    final no = _noSpin, spinning = _spinning && no == null, sw = _sw;
    final done = !spinning && _doneUntil > h.board.now;
    // what the spin is doing, or why there is none, in one line under WALK / SPIN
    final String? line;
    if (no != null) {
      line = '$no.';
    } else if (spinning) {
      final turned = math.min(360, sw?.turned ?? 0);
      line = 'Turn slowly round with the yagi: $turned° of 360°.';
    } else if (done) {
      final g = h.board.ctl.geo, tb = g?.trueBearing;
      line = tb != null
          ? 'Spin done: it points ${tb.round().toString().padLeft(3, '0')}° true (${compassOf(tb)}). Walk that way: the amber arrow from you.'
          : 'Spin done, but no true north yet, so no fan on the map: walk a few steps with the yagi ahead to give it one.';
    } else {
      line = null;
    }
    // a computer has nothing to vibrate: greyed, taking no taps
    final buzz = mapChip('Buzz', Ph.vibrate, widget.buzz, widget.onBuzz, off: deskBuild);
    final heat = mapChip('Heat', Ph.thermometerSimple, widget.heat, widget.onHeat);
    // WALK / SPIN, one tap each, big
    final modes = [
      mapChip('Walk', Ph.footprints, !spinning, _walk, color: C.green),
      mapChip('Spin', Ph.arrowClockwise, spinning, _spin, off: no != null, color: C.amber),
    ];
    // the turn so far
    final progress = !spinning
        ? null
        : SizedBox(
            key: const ValueKey('spinProgress'),
            height: 4,
            child: LinearProgressIndicator(value: math.min(360, sw?.turned ?? 0) / 360, backgroundColor: C.silkLine, color: C.amber),
          );
    final said = line == null
        ? null
        : Container(
            color: C.bg.withValues(alpha: 0.88),
            padding: const EdgeInsets.fromLTRB(10, 5, 10, 6),
            child: Text(line, key: const ValueKey('spinLine'), style: T.meta.copyWith(fontSize: 12, height: 1.3, color: no != null ? C.soft : (spinning ? C.amber : C.text))),
          );
    if (widget.hud case final slots?) return _hudLayout(context, slots, meter, modes, [buzz, heat], progress, said);
    // a car's column: the meter as wide as the column, what is switched under it two by two
    if (CarSide.of(context)) {
      Widget box(Widget w) => DecoratedBox(decoration: BoxDecoration(border: Border.all(color: C.silkLine), borderRadius: BorderRadius.circular(3)), child: w);
      return Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          box(meter),
          const SizedBox(height: 8),
          box(mapStrip(key: const ValueKey('huntModes'), modes)),
          ?progress,
          ?said,
          const SizedBox(height: 8),
          box(mapStrip([buzz, heat])),
        ],
      );
    }
    return ConstrainedBox(
      constraints: const BoxConstraints(maxWidth: foxStripMaxW),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          mapStrip(key: const ValueKey('mapRow:hunt'), flex: const [7, 2, 2], [meter, buzz, heat]),
          mapStrip(key: const ValueKey('huntModes'), modes),
          ?progress,
          ?said,
        ],
      ),
    );
  }

  /// The strip as the foxhunt map's HUD (fox_hud.dart), over the whole screen and nothing over its
  /// middle: the meter at the top left, the page's RESTORE and STOP at the top right; at the
  /// bottom left the line while no way is known, then WALK / SPIN, BUZZ / HEAT, the spin's
  /// progress and its line; the map's own controls at the bottom right. Clear of the phone's
  /// edges (its bars, a notch) and of the map's credit; its gaps let the map take the fingers.
  Widget _hudLayout(BuildContext context, FoxHudSlots slots, Widget meter, List<Widget> modes, List<Widget> toggles, Widget? progress, Widget? said) {
    final pad = MediaQuery.paddingOf(context);
    Widget cells(List<Widget> cs, {Key? key}) => IntrinsicHeight(
      key: key,
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          for (final (i, c) in cs.indexed) ...[if (i > 0) const SizedBox(width: 1, child: ColoredBox(color: C.silkLine)), Expanded(child: c)],
        ],
      ),
    );
    return LayoutBuilder(
      builder: (context, box) {
        const g = foxHudGap;
        final sideways = box.maxWidth > box.maxHeight;
        // the right's chips: one column of them, two side by side held sideways
        final right = sideways ? foxHudChipW * 2 + 3 : foxHudChipW + 2;
        // held sideways the bands at the top and the bottom meet the middle's height: the left's
        // panels then keep to the left of it
        final clear = sideways ? box.maxWidth / 2 - 70 - pad.left - g : double.infinity;
        final w = math.max(120.0, math.min(math.min(sideways ? 340.0 : 320.0, clear), box.maxWidth - pad.left - pad.right - 3 * g - right));
        final bottom = pad.bottom + g + MapCredit.height;
        return Stack(
          children: [
            Positioned(left: pad.left + g, top: pad.top + g, width: w, child: foxHudPanel(key: const ValueKey('hudMeter'), meter)),
            Positioned(right: pad.right + g, top: pad.top + g, child: slots.topEnd),
            // held sideways the screen is short: the line between the top's corners, not over the
            // modes (it would meet the meter)
            if (sideways && slots.line != null)
              Positioned(
                left: pad.left + 2 * g + w,
                right: pad.right + 2 * g + right,
                top: pad.top + g,
                child: Align(alignment: Alignment.topCenter, child: slots.line),
              ),
            Positioned(
              left: pad.left + g,
              bottom: bottom,
              width: w,
              child: Column(
                mainAxisSize: MainAxisSize.min,
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  if (!sideways) ?slots.line,
                  foxHudPanel(
                    key: const ValueKey('hudModes'),
                    Column(
                      mainAxisSize: MainAxisSize.min,
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        cells(modes, key: const ValueKey('huntModes')),
                        const SizedBox(height: 1, child: ColoredBox(color: C.silkLine)),
                        cells(toggles),
                        ?progress,
                        ?said,
                      ],
                    ),
                  ),
                ],
              ),
            ),
            Positioned(right: pad.right + g, bottom: bottom, child: slots.bottomEnd),
          ],
        );
      },
    );
  }
}

/// The pulse's ring at a beat's [t] (0 its start, 1 its end): a dot, and a ring out from it that
/// grows and fades as the beat goes. Flat: no glow.
class _BeatRing extends CustomPainter {
  _BeatRing(this.t, this.c);
  final double t;
  final Color c;

  @override
  void paint(Canvas canvas, Size s) {
    final mid = s.center(Offset.zero), r = s.shortestSide / 2;
    canvas.drawCircle(mid, r * 0.28, Paint()..color = c);
    if (t <= 0 || t >= 1) return;
    canvas.drawCircle(
      mid,
      r * (0.35 + 0.6 * t),
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2
        ..color = c.withValues(alpha: 1 - t),
    );
  }

  @override
  bool shouldRepaint(_BeatRing o) => o.t != t || o.c != c;
}

/// The meter's bar: a track of silk, filled to how close the signal [dbm] puts the hunter
/// ([foxNear]: -95 dBm empty, -35 full) in its colour on the walk's ramp (see-through while it is
/// a reading [held] between a probe hunt's bursts), and a mark of the text's colour where the
/// strongest so far ([best]) would fill it to. Flat: no glow.
class FoxMeterBar extends CustomPainter {
  const FoxMeterBar(this.dbm, this.best, {this.held = false});
  final double? dbm, best;
  final bool held;

  @override
  void paint(Canvas canvas, Size s) {
    final track = RRect.fromRectAndRadius(Offset.zero & s, const Radius.circular(1.5));
    canvas.drawRRect(track, Paint()..color = C.silkLine);
    final d = dbm;
    if (d != null) {
      final w = s.width * foxNear(d);
      final c = foxRssiColor(d);
      if (w > 0) canvas.drawRRect(RRect.fromRectAndRadius(Rect.fromLTWH(0, 0, w, s.height), const Radius.circular(1.5)), Paint()..color = held ? c.withValues(alpha: 0.45) : c);
    }
    final b = best;
    if (b != null) {
      final x = (s.width * foxNear(b)).clamp(1.0, s.width - 1.0);
      canvas.drawRect(Rect.fromLTWH(x - 1, -2, 2, s.height + 4), Paint()..color = C.text);
    }
  }

  @override
  bool shouldRepaint(FoxMeterBar o) => o.dbm != dbm || o.best != best || o.held != held;
}
