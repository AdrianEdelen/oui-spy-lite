// THE FOXHUNT MAP'S HUD (the user: "make the foxhunt map screen maximizable. If it's maximized, it
// has a sweet HUD display on map with the foxhunting goodies"). MAX on the foxhunt map
// (fox_hunt_map.dart) fills the whole screen with the map, nothing round it (no header, no strip,
// no buttons, the phone's bars hidden), and lays the hunt over it in small dark panels at its
// edges and corners, nothing over its middle where you are:
//   top left      what is hunted, the big dBm with the pulse ring beating (BUZZ in step), which
//                 way it goes, BEST and its bar (fox_strip.dart's meter)
//   top right     RESTORE (the page as it was; Back does the same) and STOP
//   bottom left   while no way is known, the line how to give it one; WALK / SPIN, the spin's
//                 progress and its line; BUZZ and HEAT (fox_strip.dart lays the HUD out)
//   bottom right  where it most likely is and where it was loudest (a tap shows each), FOLLOW and
//                 FIT (fox_map.dart's own controls, through FoxMapHud)
// The map under it is the very same map, kept as it was: you, the heat, the fans, the arrow and
// the best guess are drawn as ever. Panels dark enough to read over satellite pictures in
// daylight, thin lines, the theme's colours, numbers in the app's monospace. Flat: no glow.
import 'package:flutter/material.dart';

import '../data/fox_hunt.dart';
import '../theme.dart';
import 'fox_map.dart' show FoxMapHud, foxNoWayText, foxPink;
import 'map_layers.dart' show mapChip;

/// The gap round the HUD's panels: from the screen's edges, and between them.
const foxHudGap = 10.0;

/// A chip's width in the HUD's columns.
const foxHudChipW = 64.0;

/// A panel of the HUD: dark and see-through enough to read over satellite pictures in daylight,
/// a thin edge. Flat: no glow.
Widget foxHudPanel(Widget child, {Key? key}) => Container(
  key: key,
  decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.82), borderRadius: BorderRadius.circular(3), border: Border.all(color: C.silkLine)),
  clipBehavior: Clip.antiAlias,
  child: child,
);

/// The screen held sideways (wider than tall): the corners' chips two by two, not one column.
bool foxHudSideways(BuildContext context) {
  final s = MediaQuery.sizeOf(context);
  return s.width > s.height;
}

/// [chips] in a HUD panel: a column of them, or two by two held sideways; a thin line between.
Widget foxHudChips(BuildContext context, List<Widget> chips, {Key? key}) {
  Widget cell(Widget c) => SizedBox(width: foxHudChipW, child: c);
  const line = SizedBox(height: 1, width: foxHudChipW, child: ColoredBox(color: C.silkLine));
  if (!foxHudSideways(context)) {
    return foxHudPanel(
      key: key,
      Column(mainAxisSize: MainAxisSize.min, children: [for (final (i, c) in chips.indexed) ...[if (i > 0) line, cell(c)]]),
    );
  }
  return foxHudPanel(
    key: key,
    Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        for (var i = 0; i < chips.length; i += 2) ...[
          if (i > 0) const SizedBox(height: 1, width: foxHudChipW * 2 + 1, child: ColoredBox(color: C.silkLine)),
          IntrinsicHeight(
            child: Row(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [cell(chips[i]), if (i + 1 < chips.length) ...[const SizedBox(width: 1, child: ColoredBox(color: C.silkLine)), cell(chips[i + 1])]],
            ),
          ),
        ],
      ],
    ),
  );
}

/// What the hunt's strip lays out in the HUD besides its own meter and modes (fox_strip.dart):
/// the page's [topEnd] (RESTORE, STOP), the map's [bottomEnd] (FoxHudMapControls) and [line] (over
/// the modes: FoxHudNoWay).
class FoxHudSlots {
  const FoxHudSlots({required this.topEnd, required this.bottomEnd, this.line});
  final Widget topEnd, bottomEnd;
  final Widget? line;
}

/// The map's own controls in the HUD's bottom right: where it most likely is (±how far) and where
/// it was loudest (its dBm), a tap showing each on the map as the strip's chips do; FOLLOW and FIT.
class FoxHudMapControls extends StatelessWidget {
  const FoxHudMapControls(this.hud, {super.key, required this.hunt});
  final FoxMapHud hud;
  final FoxHunt hunt;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([hud, hunt]),
    builder: (context, _) {
      final f = hud.fix, p = hud.scene.est.peak;
      return foxHudChips(context, key: const ValueKey('hudMapControls'), [
        mapChip(f == null ? 'No fix' : (f.rough ? 'Rough' : 'Estimate'), Ph.crosshairSimple, f != null, hud.showFix, count: f == null ? null : '±${f.err.round()} m', color: foxPink),
        mapChip('Strongest', Ph.cellSignalFull, p != null, hud.showPeak, count: p == null ? null : '${p.rssi.round()}', color: C.green),
        mapChip('Follow', hud.follow ? PhF.navigationArrow : Ph.navigationArrow, hud.follow, hud.toggleFollow, color: C.me),
        mapChip('Fit', Ph.cornersOut, true, hud.fit, lit: false),
      ]);
    },
  );
}

/// While no way is known (no heading from the Recon, no course standing still): the line how to
/// give it one, over the HUD's modes; nothing once there is a way.
class FoxHudNoWay extends StatelessWidget {
  const FoxHudNoWay(this.hud, {super.key});
  final FoxMapHud hud;

  @override
  Widget build(BuildContext context) => ValueListenableBuilder<bool>(
    valueListenable: hud.noWay,
    builder: (context, no, _) => !no
        ? const SizedBox.shrink()
        : Padding(
            padding: const EdgeInsets.only(bottom: 6),
            child: IgnorePointer(
              child: foxHudPanel(
                key: const ValueKey('foxNoWay'),
                Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 7),
                  // (it wraps: never cut short)
                  child: Text(foxNoWayText(), style: T.meta.copyWith(fontSize: 12.5, height: 1.35, color: C.text)),
                ),
              ),
            ),
          ),
  );
}
