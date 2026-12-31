// FIND IT: the Tab5's proximity mode on the phone, and the app's foxhunt (foxhunt_view.dart).
// One device's signal drives a pulse that quickens as it gets stronger (the Tab5's curve:
// 1400 ms at -95 dBm down to 90 ms at -35), felt as a buzz and, if wanted, heard (the pulse and
// its buzz are fox_buzz.dart's, the foxhunt map's strip's too). The
// signal is the Recon's own foxhunter when a Recon on this phone hunts the device (its RSSI
// lines, and `fox` asked every 1.5 s), else the mesh node that hears it best, else a live
// wardrive sighting, else a probe request it sent lately (those come through the board's probe
// gate, the same ask at most once a minute; the Recon's foxhunter listens for its every frame).
// A Recon can be set hunting it from here, and with a yagi fitted it can spin-sweep for a
// bearing (fox_sweep_panel.dart). While the board on this phone hunts it, the walk goes on a
// map (fox_map.dart): where the target was heard each second, coloured by how loud, where it
// most likely is, and the sweeps' lines; its FULL, or Open the foxhunt map, puts the hunt on a
// map of its own, the whole screen (fox_hunt_map.dart).
//
// FIND IT on a network ([ProximityView.probe]: a probe hunt, probe_hunt.dart) hunts the device
// probing for it by name, whatever MAC it probes from: the signal is the board's last probe for
// it while it hunts it, else the live probe list's newest ask for it (the probe gate's, once a
// minute a device at most). Its probes come in bursts, so the reading is held with its age between
// them (the pulse and its buzz only beat on a fresh one); the MACs heard probing for it are
// listed under it.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/car_screen.dart' show CarScreen;
import '../data/fox_buzz.dart';
import '../data/fox_meter.dart' show foxAgeText, foxLiveS;
import '../data/probes.dart';
import '../data/sounds.dart';
import '../data/steady.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'fox_hunt_map.dart';
import 'fox_map.dart';
import 'fox_sweep_panel.dart';
import 'hunt_stop.dart';
import 'probe_hunt.dart';
import 'wardrive_view.dart' show mapGrab;
import '../data/desk.dart' show deskBuild, thisMachine;

class ProximityView extends StatefulWidget {
  const ProximityView({super.key, this.mac = '', required this.title, this.probe = ''});
  final String mac, title;

  /// A network's name: FIND IT hunts the device asking for it (a probe hunt, probe_hunt.dart),
  /// whatever MAC it asks from; '' for a device's hunt by its [mac].
  final String probe;
  @override
  State<ProximityView> createState() => _ProximityViewState();
}

class _ProximityViewState extends State<ProximityView> with SingleTickerProviderStateMixin {
  final _hist = <(double, int)>[]; // (ts, rssi)
  // the beat: quicker as the signal rises (fox_buzz.dart), the ring pulsing, the phone buzzing and
  // the tick heard with it
  late final _pulse = FoxPulse(() => _beat, (r) {
    if (!mounted) return;
    ring.forward(from: 0);
    if (buzz) foxBuzz(r);
    if (beep) Sounds.I.proxTick();
  });
  bool buzz = !deskBuild; // a computer has nothing to vibrate: its Buzz is greyed out
  late bool beep = App.I.s.proxBeep;
  double _lastBest = 0;
  late final AnimationController ring = AnimationController(vsync: this, duration: const Duration(milliseconds: 700));

  Timer? _poll;
  late final _any = Listenable.merge([App.I.m, Board.I, Wardrive.I, Probes.I.live]);

  static double get _wall => clockNow();

  /// The device asking for a network is hunted (a probe hunt), not a MAC.
  bool get _byNet => widget.probe.isNotEmpty;

  /// A Recon on this phone is hunting this device (the device asking for this network).
  bool get reconHunting => _byNet ? reconHuntsProbe(widget.probe) : reconHunts(widget.mac);

  /// The signal, where it came from ('recon' | 'mesh' | 'wardrive' | 'probe' | ''), and when it
  /// was heard.
  (int?, String, double) get reading {
    if (_byNet) return _probeReading;
    final b = Board.I;
    if (reconHunting) {
      final w = _wall;
      if (b.fox.rssi != null && w - b.fox.last < 5) return (b.fox.rssi, 'recon', b.fox.last);
      if (b.ctl.foxTracking && b.ctl.foxRssi != 0 && w - b.ctl.foxTs < 5) return (b.ctl.foxRssi, 'recon', b.ctl.foxTs);
    }
    final m = App.I.m;
    final t = m.targets[widget.mac];
    if (t != null && t.best != null && m.now - t.last <= 20) return (t.best, 'mesh', t.last); // 20 s quiet: gone
    // a Foxhunter elsewhere on the mesh hunting it: its echo's signal (hunt_echo.dart)
    final e = m.echoOf(widget.mac);
    if (e != null && e.rssi != null && m.now - e.ts <= 20) return (e.rssi, 'mesh', e.ts);
    // its wardrive records (one per radio), looked up rather than searched for
    for (final kind in const ['ble', 'wifi', 'zigbee']) {
      final d = Wardrive.I.devices['$kind|${widget.mac.toUpperCase()}'];
      // the latest sighting's signal, not the strongest ever (that only ever rises)
      if (d != null && d.rssiNow != null && m.now - d.rssiNowTs <= 20) return (d.rssiNow, 'wardrive', d.rssiNowTs);
    }
    // its newest probe request, heard by the board on this phone (on the phone's own time)
    final p = Probes.I.live.asker(widget.mac)?.last;
    if (p != null && p.rssi != null && _wall - p.ts <= 20) return (p.rssi, 'probe', p.ts);
    return (null, '', 0);
  }

  /// A probe hunt's signal: the board's last probe for the network while it hunts it (or its state
  /// line's reading, when newer), else the live probe list's newest ask for it; either held, with
  /// its age, for [foxProbeHoldS] (they come in bursts).
  (int?, String, double) get _probeReading {
    final b = Board.I, w = _wall;
    (int?, String, double) out = (null, '', 0.0);
    if (reconHunting) {
      final ph = b.ctl.probeHunt;
      final n = probeSame(widget.probe, ph.ssid) ? ph.newest : null;
      if (n != null && w - n.$1 < foxProbeHoldS) out = (n.$2, 'recon', n.$1);
      final c = b.ctl;
      if (c.foxTracking && c.foxRssi != 0) {
        final at = c.foxTs - c.foxAgoMs / 1000;
        if (w - at < foxProbeHoldS && at > out.$3 + 0.5) out = (c.foxRssi, 'recon', at);
      }
    }
    if (out.$1 != null) return out;
    final h = Probes.I.live.lastAsk(widget.probe, since: w - foxProbeHoldS);
    if (h != null && h.rssi != null) return (h.rssi, 'probe', h.ts);
    return out;
  }

  int? get rssi => reading.$1;

  // the name it had when FIND IT opened (its title was it, or another): cleared since, the title
  // goes back to the device's own name or its MAC, never the old one
  String _openAlias = '';

  /// What FIND IT calls the device hunted by its MAC, as of now: the name you gave it (named or
  /// renamed from here, its row or its page), else the title it opened with, else its own name or
  /// its MAC. A probe hunt's title is its network.
  String get _title {
    if (_byNet) return widget.title;
    final m = App.I.m;
    final a = m.aliasOf(widget.mac);
    if (a.isNotEmpty) return a;
    if (_openAlias.isNotEmpty && widget.title == _openAlias) {
      final n = m.nameOf(widget.mac);
      return n.isNotEmpty ? n : widget.mac;
    }
    return widget.title;
  }

  /// Names the device hunted, or names it again, as its page does (common.dart): FIND IT, its
  /// row and the Recon's screen have the new name at once.
  Future<void> _rename() => askRenameDevice(context, widget.mac);

  /// What the pulse beats with: the signal, a probe hunt's only while fresh (a held one is not the
  /// signal now).
  int? get _beat {
    final (r, _, ts) = reading;
    if (r == null || !_byNet) return r;
    return _wall - ts < foxLiveS ? r : null;
  }

  @override
  void initState() {
    super.initState();
    _openAlias = App.I.m.aliasOf(widget.mac);
    _any.addListener(_heard);
    _pulse.start();
    // the Recon's own reading, fresh while it hunts this device
    _poll = Timer.periodic(const Duration(milliseconds: 1500), (_) {
      if (reconHunting) Board.I.foxStatus();
    });
  }

  @override
  void dispose() {
    _any.removeListener(_heard);
    _pulse.stop();
    _poll?.cancel();
    ring.dispose();
    super.dispose();
  }

  void _heard() {
    final (r, _, ts) = reading;
    if (r == null || ts == _lastBest) return;
    _lastBest = ts;
    setState(() {
      _hist.add((App.I.m.now - (_wall - ts).clamp(0, 30), r));
      if (_hist.length > 120) _hist.removeAt(0);
    });
  }

  /// Hunt it on the board here, at once and never asked (hunt_stop.dart huntStart): Foxhunter
  /// whatever mode ran, a running hunt giving way (one hunt at a time), a toast saying so.
  Future<void> _huntOnRecon() async {
    final b = Board.I;
    if (_byNet) {
      await huntStart(b, 'any device probing for ${widget.probe}', () => b.foxHuntProbe(widget.probe));
    } else {
      await huntStart(b, huntWho(widget.mac), () => b.foxHunt(widget.mac));
    }
  }

  /// The hunt on the board, for a probe hunt: its state (hunting it, refused, switching, or Hunt
  /// it), what it last said to it, and the honest word on its bursts.
  Widget _probeControls(Board b) {
    final refused = probeRefusalText(b);
    final pending = b.ctl.foxPendingProbe.isNotEmpty && probeSame(b.ctl.foxPendingProbe, widget.probe);
    final err = b.ctl.probeErr;
    final said = err.isNotEmpty && refused.isEmpty && probeSame(b.ctl.probeAsked, widget.probe);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        if (reconHunting) ...[
          Text(
            '${b.whoCap} is hunting any device probing for it${b.ctl.foxBuzzer ? ' and beeps closer as it gets nearer' : ''}.',
            textAlign: TextAlign.center,
            style: T.meta.copyWith(color: C.green),
          ),
          const SizedBox(height: 10),
          Btn('Stop hunting', icon: Ph.stop, color: C.red, expand: true, onTap: () => stopHunt(name: widget.probe)),
        ] else ...[
          // greyed, never hidden, on a board that refused probe hunts
          Btn(
            pending ? '${b.named} switching to Foxhunter...' : 'Hunt it on ${b.who}',
            art: huntArt,
            expand: true,
            onTap: pending || refused.isNotEmpty ? null : _huntOnRecon,
          ),
          if (refused.isNotEmpty) ...[
            const SizedBox(height: 8),
            Text(refused, key: const ValueKey('probeRefused'), textAlign: TextAlign.center, style: T.meta.copyWith(fontSize: 13, height: 1.4, color: C.amber)),
          ],
        ],
        if (said) ...[
          const SizedBox(height: 8),
          Text('${b.whoCap} said: $err', textAlign: TextAlign.center, style: T.meta.copyWith(fontSize: 13, height: 1.4, color: C.red)),
        ],
      ],
    );
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    return ReconPage(
      title: 'FIND IT',
      actions: const [],

      body: ListenableBuilder(
        listenable: _any,
        builder: (_, _) {
          final (r, from, heardTs) = reading;
          final t = _byNet ? null : m.targets[widget.mac];
          final b = Board.I;
          final recon = b.unified; // the board here hunts (a Recon, or the OUI SPY build of its firmware)
          final c = C.rssi(r);
          final near = t?.seen.isNotEmpty == true ? m.nodeName(t!.seen.first.node) : null;
          // a probe hunt's reading held between its bursts: its age, said
          final age = _wall - heardTs;
          final held = _byNet && r != null && age >= foxLiveS;
          final ph = b.ctl.probeHunt;
          final macs = _byNet && probeSame(widget.probe, ph.ssid) && (reconHunting || ph.macs.isNotEmpty);
          final car = CarSplit.of(context);
          final two = CarScreen.I.on; // the words in the ring on two lines, clear of it
          final side = car ? 0.0 : 20.0;
          final named = Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              // a probe hunt: the network, whole (it wraps), under what it is
              if (_byNet) ...[Text('ANY DEVICE PROBING FOR', style: T.silk), const SizedBox(height: 4)],
              // a device hunted by its MAC: its name, a tap (or its pencil) to change it
              if (_byNet)
                Text(widget.title, style: T.title)
              else
                Row(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Flexible(
                      child: InkWell(key: const ValueKey('findItName'), onTap: _rename, child: Text(_title, style: T.title)),
                    ),
                    const SizedBox(width: 4),
                    RenamePencil(onTap: _rename, named: App.I.m.aliasOf(widget.mac).isNotEmpty, size: 19, color: C.soft),
                  ],
                ),
              if (!_byNet) ...[const SizedBox(height: 4), Text(widget.mac, style: T.code.copyWith(fontSize: 13))],
              if (from.isNotEmpty) ...[
                const SizedBox(height: 8),
                Tag(
                  switch (from) {
                    'recon' => '${b.named} foxhunter',
                    'mesh' => 'Mesh nodes',
                    'probe' => 'Probe requests',
                    _ => 'Wardrive',
                  },
                  color: switch (from) {
                    'recon' => C.green,
                    'probe' => C.amber,
                    _ => C.cyan,
                  },
                ),
              ],
            ],
          );
          // the readout: a ring that pulses with the beat, the dBm in its middle
          // (in a car, where it is lower, both no larger than the ring has room for)
          Widget inRing(double height, Widget says) =>
              two ? SizedBox.square(dimension: height * 0.61, child: FittedBox(fit: BoxFit.scaleDown, child: says)) : says;
          Widget readout(double height) => SizedBox(
            height: height,
            child: AnimatedBuilder(
              animation: ring,
              builder: (_, _) => CustomPaint(
                painter: _Ring(ring.value, r == null ? C.silk : c),
                child: Center(
                  child: inRing(
                    height,
                    Column(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        Text(r == null ? '--' : '$r', style: T.num.copyWith(fontSize: 64, color: r == null ? C.silk : c, letterSpacing: -2)),
                        Text(
                          r == null
                              ? (_byNet ? (two ? 'NO PROBE\nHEARD' : 'NO PROBE HEARD') : (two ? 'NOT HEARD\nFOR 20 S' : 'NOT HEARD FOR 20 S'))
                              : (held ? 'DBM${two ? '\n' : '  \u00b7  '}${foxAgeText(age).toUpperCase()} AGO' : 'DBM'),
                          textAlign: TextAlign.center,
                          style: T.silk.copyWith(color: held ? C.amber : null),
                        ),
                      ],
                    ),
                  ),
                ),
              ),
            ),
          );
          final say = Text(
            _byNet
                ? (r == null
                      ? (reconHunting ? '${b.whoCap} is listening for a probe for it.' : 'Waiting for a probe for it.')
                      : held
                      ? 'Its last probe came ${foxAgeText(age)} ago: walk on, and the next says more.'
                      : (from == 'recon' ? '${b.whoCap} in your hand hears it. Walk toward the faster pulse.' : 'Heard probing for it just now. Walk toward the stronger signal.'))
                : r == null
                ? (reconHunting ? '${b.whoCap} is listening for it.' : 'Waiting for a node to hear it again.')
                : from == 'recon'
                ? '${b.whoCap} in your hand hears it. Walk toward the faster pulse.'
                : (near != null && from == 'mesh' ? 'Strongest at $near. Walk toward the faster pulse.' : 'Walk toward the faster pulse.'),
            textAlign: TextAlign.center,
            style: T.body,
          );
          final asks = [
            if (_byNet && recon) Padding(padding: car ? EdgeInsets.zero : const EdgeInsets.fromLTRB(16, 14, 16, 0), child: _probeControls(b)),
            if (_byNet && !recon)
              Padding(
                padding: EdgeInsets.fromLTRB(side, car ? 0 : 14, side, 0),
                child: Text('A Recon on $thisMachine hunts any device probing for this network, whatever MAC it probes from.', textAlign: TextAlign.center, style: T.meta.copyWith(fontSize: 13, height: 1.4)),
              ),
          ];
          final heard = [
            // the honest word on a probe hunt: bursts, and a common name's many askers
            if (_byNet)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 12, 20, 0),
                child: Text(probeHuntHint(widget.probe), key: const ValueKey('probeHint'), style: T.meta.copyWith(fontSize: 12.5, height: 1.4)),
              ),
            if (macs) ...[
              SectionHead('Heard probing for it', icon: Ph.broadcast, trailing: Text('${ph.total} MAC${ph.total == 1 ? '' : 'S'}', style: T.code)),
              ProbeMacList(ph, now: _wall),
            ],
          ];
          final hunt = [
            if (recon && !_byNet)
              Padding(
                padding: car ? EdgeInsets.zero : const EdgeInsets.fromLTRB(16, 14, 16, 0),
                child: reconHunting
                    ? Column(
                        crossAxisAlignment: CrossAxisAlignment.stretch,
                        children: [
                          Text(
                            '${b.whoCap} is hunting it${b.ctl.foxBuzzer ? ' and beeps closer as it gets nearer' : ''}.',
                            textAlign: TextAlign.center,
                            style: T.meta.copyWith(color: C.green),
                          ),
                          const SizedBox(height: 10),
                          Btn('Stop hunting', icon: Ph.stop, color: C.red, expand: true, onTap: () => stopHunt(name: _title)),
                        ],
                      )
                    : Btn(
                        b.ctl.foxPending == widget.mac ? '${b.named} switching to Foxhunter...' : 'Hunt it on ${b.who}',
                        art: huntArt,
                        expand: true,
                        onTap: b.ctl.foxPending == widget.mac ? null : _huntOnRecon,
                      ),
              ),
          ];
          final openMap = Btn('Open the foxhunt map', key: const ValueKey('openFoxMap'), icon: Ph.arrowsOut, kind: BtnKind.ghost, expand: true, onTap: () => openFoxHuntMap(context));
          final walk = [
            // the walk on a map while the board here hunts it (fox_map.dart): where it was heard,
            // how loud, where it most likely is, and the sweeps' lines with where they cross
            // (FULL on it, or Open the foxhunt map: the same, the whole screen, with the meter,
            // BUZZ and HEAT: fox_hunt_map.dart)
            if (reconHunting) ...[
              const SectionHead('Hunt map', icon: Ph.mapTrifold),
              FoxMap(who: b.who, onOpen: () => openFoxHuntMap(context)),
              if (!car) Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 0), child: openMap),
            ],
            // with a yagi on the Recon: turn once in place for a bearing (fox_sweep_panel.dart); it
            // turns with the Recon's IMU, so on a board with none it is there greyed out
            if (reconHunting && b.family == BoardFamily.recon) ...[const SectionHead('Spin sweep', icon: Ph.arrowClockwise), const FoxSweepPanel()]
            else if (reconHunting)
              ...[
                const SectionHead('Spin sweep', icon: Ph.arrowClockwise),
                const Padding(
                  padding: EdgeInsets.symmetric(horizontal: 16),
                  child: Btn('Spin sweep: needs the Recon\'s motion sensor', icon: Ph.arrowClockwise, expand: true),
                ),
              ],
          ];
          final trace = [
            const SectionHead('Last two minutes'),
            Panel(
              margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
              padding: const EdgeInsets.fromLTRB(12, 12, 12, 8),
              child: SizedBox(
                height: 90,
                child: CustomPaint(painter: FindItTrace(_hist, m.now), size: Size.infinite),
              ),
            ),
          ];
          final by = [
            if (t != null && t.seen.length > 1)
              Group(
                title: 'Heard by',
                children: [for (final s in t.seen) KV(m.nodeName(s.node), '${s.rssi} dBm', color: C.rssi(s.rssi))],
              ),
          ];
          final told = [
            deskBuild
                ? ('Buzz off', Ph.vibrate, C.off, null)
                : (buzz ? 'Buzz on' : 'Buzz off', Ph.vibrate, buzz ? C.accent : C.silk, () => setState(() => buzz = !buzz)),
            (beep ? 'Beep on' : 'Beep off', beep ? Ph.speakerHigh : Ph.speakerSlash, beep ? C.accent : C.silk, () => setState(() => beep = !beep)),
          ];
          // while a finger is on the hunt map the page holds still: the map gets the drag
          return ValueListenableBuilder<int>(
            valueListenable: mapGrab,
            builder: (context, grab, _) {
              final still = grab > 0 ? const NeverScrollableScrollPhysics() : null;
              if (!car) {
                return ListView(
                  physics: still,
                  padding: const EdgeInsets.only(bottom: 30),
                  children: [
                    Padding(padding: const EdgeInsets.fromLTRB(20, 4, 20, 0), child: named),
                    const SizedBox(height: 18),
                    readout(260),
                    Padding(padding: const EdgeInsets.symmetric(horizontal: 20), child: say),
                    ...asks,
                    ...heard,
                    ...hunt,
                    ...walk,
                    ...trace,
                    ...by,
                    Padding(
                      padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
                      child: ActionStrip([...told, ('Stop', Ph.x, C.text, () => Navigator.pop(context))]),
                    ),
                  ],
                );
              }
              // a car's low, wide screen: what it is and what is asked of it in a column, the readout as
              // high as the screen lets it be with its last two minutes under it
              return CarSplit(
                side: [named, ...asks, ...hunt, if (reconHunting) openMap, CarKeys(told)],
                child: LayoutBuilder(
                  builder: (context, box) => ListView(
                    physics: still,
                    padding: const EdgeInsets.only(bottom: 16),
                    children: [
                      readout(math.max(190, box.maxHeight - 206)),
                      Padding(padding: const EdgeInsets.fromLTRB(14, 0, 14, 0), child: say),
                      ...trace,
                      ...heard,
                      ...walk,
                      ...by,
                    ],
                  ),
                ),
              );
            },
          );
        },
      ),
    );
  }
}

class _Ring extends CustomPainter {
  _Ring(this.t, this.c);
  final double t;
  final Color c;
  @override
  void paint(Canvas canvas, Size s) {
    final o = s.center(Offset.zero);
    final r0 = math.min(s.width, s.height) * 0.36;
    canvas.drawCircle(
      o,
      r0,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 1.2
        ..color = C.silkLine,
    );
    for (var k = 0; k < 2; k++) {
      final p = (t + k * 0.5) % 1.0;
      canvas.drawCircle(
        o,
        r0 + p * r0 * 0.4,
        Paint()
          ..style = PaintingStyle.stroke
          ..strokeWidth = 2
          ..color = c.withValues(alpha: (1 - p) * 0.6),
      );
    }
    canvas.drawCircle(
      o,
      r0,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2
        ..color = c.withValues(alpha: 0.8),
    );
  }

  @override
  bool shouldRepaint(_Ring o) => o.t != t || o.c != c;
}

/// The last two minutes of the signal ([h]: (s, dBm)), -100 to -30 dBm up its height, with rules
/// at -90, -70 and -50: FIND IT's, and the foxhunt map's strip opened (fox_strip.dart).
class FindItTrace extends CustomPainter {
  FindItTrace(this.h, this.now);
  final List<(double, int)> h;
  final double now;
  @override
  void paint(Canvas c, Size s) {
    double y(int r) => s.height - ((r + 100) / 70).clamp(0.0, 1.0) * s.height;
    for (final g in [-90, -70, -50]) {
      c.drawLine(
        Offset(0, y(g)),
        Offset(s.width, y(g)),
        Paint()
          ..color = C.silkLine
          ..strokeWidth = 1,
      );
    }
    final pts = [
      for (final (ts, r) in h)
        if (now - ts <= 120) Offset(s.width * (1 - (now - ts) / 120), y(r)),
    ];
    if (pts.length < 2) return;
    final path = Path()..moveTo(pts.first.dx, pts.first.dy);
    for (final p in pts.skip(1)) {
      path.lineTo(p.dx, p.dy);
    }
    c.drawPath(
      path,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2
        ..color = C.accent,
    );
  }

  @override
  bool shouldRepaint(FindItTrace o) => true;
}
