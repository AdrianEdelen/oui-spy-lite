// HUNT on a device's row in the foxhunt area: Devices > Hunt's Detections, Wardrive and Probes,
// and the Probes live page. One small printed square with the raccoon in it (the user: "I only
// wanted the foxhunt breakouts on foxhunt not the main list ... we don't need the map icon, the
// fox one goes to map already. Also replace fox with raccoon icon"). A tap hunts that device on
// the board here at once, by its MAC (`fox target <mac>`, Foxhunter switched to as ever, a
// running hunt giving way; never asked, a toast says so), and opens the foxhunt map on it
// (foxhunt_view.dart startDeviceHunt); back is the list. Green while the board hunts it. With no
// board that hunts here it opens the same map, the app hunting the device by what the phone and
// its mesh hear of it (fox_app_hunt.dart). The main lists have none: a device there breaks out
// into its hunt from its page.
//
// A fixed square (its mark does not grow with the text), so a row keeps its text's room on a
// narrow phone with large text.
import 'package:flutter/material.dart';

import '../data/blue_modes.dart' show Board;
import '../data/car_screen.dart' show CarScreen;
import '../data/desk.dart' show thisMachine;
import '../data/mesh_sensors.dart' show senseNodeOf;
import '../theme.dart';
import 'foxhunt_view.dart' show normMac, startDeviceHunt;
import 'hunt_stop.dart' show canHunt, huntMark, reconHunts;

class RowHunt extends StatefulWidget {
  const RowHunt(this.mac, {super.key, this.title = '', this.onHunt, this.hunted});

  /// The device, by its MAC.
  final String mac;

  /// What the foxhunt map calls it ('' its name, else its MAC).
  final String title;

  /// What a tap does in place of [startDeviceHunt] (a list's own, with its title).
  final VoidCallback? onHunt;

  /// Whether it shows the board hunting it, in place of asking the board (a list with a row for
  /// each of a device's probe requests marks only its newest).
  final bool? hunted;

  /// How wide (and tall) it stands.
  static double get side => CarScreen.I.on ? 40 : 30;

  @override
  State<RowHunt> createState() => _RowHuntState();
}

class _RowHuntState extends State<RowHunt> {
  late bool _hunted = _huntedNow, _can = canHunt();

  bool get _huntedNow => widget.hunted ?? reconHunts(widget.mac);

  void _changed() {
    final hunted = _huntedNow, can = canHunt();
    if ((hunted != _hunted || can != _can) && mounted) {
      setState(() {
        _hunted = hunted;
        _can = can;
      });
    }
  }

  @override
  void initState() {
    super.initState();
    Board.I.addListener(_changed);
  }

  @override
  void didUpdateWidget(RowHunt old) {
    super.didUpdateWidget(old);
    _hunted = _huntedNow;
    _can = canHunt();
  }

  @override
  void dispose() {
    Board.I.removeListener(_changed);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    // no MAC (an FPV channel's), or someone a mesh sensor caught (a person: no radio of their
    // own, they are where the sensor puts them): nothing to hunt by
    if (normMac(widget.mac) == null || senseNodeOf(widget.mac) != null) return const SizedBox.shrink();
    final c = _hunted ? C.green : C.accent;
    final tip = _hunted ? 'Hunting it: its foxhunt map' : (_can ? 'Hunt it' : 'Hunt it: $thisMachine hunts it by what it hears');
    return Tooltip(
      message: tip,
      child: Semantics(
        button: true,
        label: tip,
        child: Material(
          color: c.withValues(alpha: _hunted ? 0.16 : 0.08),
          shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: BorderSide(color: c.withValues(alpha: 0.6))),
          clipBehavior: Clip.antiAlias,
          child: InkWell(
            key: const ValueKey('rowHunt'),
            onTap: widget.onHunt ?? () => startDeviceHunt(context, widget.mac, title: widget.title),
            child: SizedBox(width: RowHunt.side, height: RowHunt.side, child: Center(child: huntMark(16, c))),
          ),
        ),
      ),
    );
  }
}
