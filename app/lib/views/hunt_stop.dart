// Stopping the Recon's hunt from wherever its target shows: the device's row (the alerts, the
// feeds and every list of devices), its hunt page, its device page, the HUNT tab's line and the
// Recon's own panel. One tap and no question (hunting again is one tap too): Foxhunter keeps
// running and listening, the Recon's screen goes back to its list of devices, and the toast can
// put the hunt back.
//
// Starting one never asks either (the user: "This popup is annoying"), from any entry
// ([huntStart]): the board switches to Foxhunter whatever mode ran, a running hunt gives way to
// the new one, and a short toast says what happened.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/car_screen.dart' show CarScreen;
import '../icons.dart' show artFor;
import '../main.dart';
import '../theme.dart';

/// The hunt's mark wherever a hunt starts or shows (the user: "replace fox with raccoon icon"):
/// the raccoon, the Hunt tab's own art (assets/art/marker-raccoon.png), as a picture to tint.
final String huntArt = artFor('hunt')!;

/// [huntArt] at [size] in [color], where an icon would go.
Widget huntMark(double size, Color color) => Tinted(huntArt, width: size + 2, height: size + 2, color: color);

/// The board on this phone hunts: a Recon, or an OUI SPY on the Recon's firmware.
bool canHunt() => Board.I.unified;


/// The Recon on this phone is hunting [mac] (Foxhunter, with it as the target).
bool reconHunts(String mac) {
  final b = Board.I;
  final t = b.ctl.foxTarget;
  return mac.isNotEmpty && t.isNotEmpty && b.unified && b.modeId == 'foxhunter' && t == mac.toUpperCase();
}

/// A device by the name it has here and its MAC ("Lobby tracker (AA:BB:..)"), or its MAC alone.
String huntWho(String mac) {
  final m = App.I.m, name = m.labelOf(mac);
  return name == mac ? mac : '$name ($mac)';
}

/// Starts a hunt of [who] (the target in words) on [b] with [start] (its `fox` verb, or the switch
/// to Foxhunter with the target to come once it is up), never asking: whatever mode ran stops for
/// Foxhunter, a running hunt gives way to the new one. A toast says what happened: hunting it, the
/// mode that stopped for it, or the hunt it took the place of; and, should the Recon answer that it
/// restarts into Foxhunter (older firmware), that too. False when the board was not reached.
Future<bool> huntStart(Board b, String who, Future<bool> Function() start) async {
  final switching = b.modeId != 'foxhunter';
  // (the mode selector is no mode: nothing stopped for it)
  final stopped = switching && b.modeId != 'selector' ? b.modeLabel : '';
  final c = b.ctl, m = App.I.m;
  final was = switching ? '' : (c.foxTarget.isNotEmpty ? huntWho(c.foxTarget) : (c.foxProbe.isNotEmpty ? 'any device probing for ${c.foxProbeName}' : ''));
  final ok = await start();
  if (!ok) {
    m.toast('${b.whoCap} is not connected: nothing hunted');
    return false;
  }
  m.toast(stopped.isNotEmpty ? '$stopped stopped; hunting $who' : (was.isNotEmpty && was != who ? 'Stopped hunting $was; hunting $who' : 'Hunting $who'));
  if (switching) _sayRestart(b, who);
  return true;
}

/// A Recon on older firmware answers the switch by saving the mode and restarting into it: said
/// once it does (its answer looked for 5 s); nothing when it switches in place.
void _sayRestart(Board b, String who) {
  Timer? t;
  void Function()? check;
  check = () {
    final restarts = b.pendingMode == 'foxhunter';
    if (!restarts && b.modeId != 'foxhunter') return;
    b.removeListener(check!);
    t?.cancel();
    if (restarts) App.I.m.toast('${b.whoCap} restarts into Foxhunter, then hunts $who');
  };
  b.addListener(check);
  t = Timer(const Duration(seconds: 5), () => b.removeListener(check!));
}

/// Stop the Recon's hunt; [name] is how the toast names the device (its MAC when none). A probe
/// hunt's toast names its network (probe_hunt.dart), and hunts the device asking for it again.
Future<void> stopHunt({String? name}) async {
  final b = Board.I;
  final mac = b.ctl.foxTarget;
  final probe = mac.isEmpty ? b.ctl.foxProbeName : '';
  b.ctl.foxPending = b.ctl.foxPendingProbe = ''; // a pick still waiting for Foxhunter to come up goes too
  final ok = await b.foxSetTarget('');
  final m = App.I.m;
  if (!ok) {
    m.toast('${Board.I.whoCap} is not connected: the hunt goes on');
    return;
  }
  if (probe.isNotEmpty) {
    m.toastAction('Stopped hunting any device probing for $probe', 'Hunt again', () => b.foxSetProbe(probe));
    return;
  }
  if (mac.isEmpty) return;
  final who = name == null || name.isEmpty || name.toUpperCase() == mac ? mac : '$name ($mac)';
  m.toastAction('Stopped hunting $who', 'Hunt again', () => b.foxSetTarget(mac));
}

/// STOP, small: on a row or a line that says the Recon hunts something.
class StopHuntButton extends StatelessWidget {
  const StopHuntButton({super.key, this.name});
  final String? name;
  @override
  Widget build(BuildContext context) => CarSide.of(context) ? Btn('STOP', icon: Ph.stop, color: C.red, onTap: () => stopHunt(name: name)) : _small();

  Widget _small() => Material(
    color: C.red.withValues(alpha: 0.10),
    shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: BorderSide(color: C.red.withValues(alpha: 0.6))),
    child: InkWell(
      onTap: () => stopHunt(name: name),
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            const Icon(Ph.stop, size: 14, color: C.red),
            const SizedBox(width: 5),
            Text(
              'STOP',
              style: T.silk.copyWith(fontSize: 11, letterSpacing: 1.0, fontWeight: FontWeight.w700, color: C.red),
            ),
          ],
        ),
      ),
    ),
  );
}

/// Under a device's row while the Recon hunts it: it says so, with STOP. Nothing otherwise. It
/// follows the Recon itself, so a row drawn once (the alerts) still shows a hunt start or stop.
class HuntMark extends StatefulWidget {
  const HuntMark(this.mac, {super.key, this.name});
  final String mac;
  final String? name;
  @override
  State<HuntMark> createState() => _HuntMarkState();
}

class _HuntMarkState extends State<HuntMark> {
  late bool _on = reconHunts(widget.mac);

  void _changed() {
    final on = reconHunts(widget.mac);
    if (on != _on && mounted) setState(() => _on = on);
  }

  @override
  void initState() {
    super.initState();
    Board.I.addListener(_changed);
  }

  @override
  void didUpdateWidget(HuntMark old) {
    super.didUpdateWidget(old);
    _on = reconHunts(widget.mac);
  }

  @override
  void dispose() {
    Board.I.removeListener(_changed);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    if (!_on) return const SizedBox.shrink();
    return Padding(
      padding: const EdgeInsets.only(top: 7),
      child: Row(
        children: [
          huntMark(14, C.green),
          const SizedBox(width: 6),
          Expanded(
            child: Text(CarScreen.I.on ? 'Hunting it' : '${Board.I.whoCap} is hunting it', style: T.meta.copyWith(color: C.green)),
          ),
          const SizedBox(width: 8),
          StopHuntButton(name: widget.name),
        ],
      ),
    );
  }
}
