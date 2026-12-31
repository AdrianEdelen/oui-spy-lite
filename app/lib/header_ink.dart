// The header's art in the theme's two colours (C.title and C.accent), lit by the moon:
//   the moon       a sphere lit from its upper left: the title colour's light on its face,
//                  turning to the accent round its limb (live); the pale moon's own grey,
//                  shaded alike, while nothing is live
//   the rings      brightest at the moon (the title colour into the accent), darker out to the edges
//   the mountains  the crests near the moon in the title colour, the accent farther out along the
//                  ridge, darker down to their foot
//   the strip      the live connections' names, black on the accent, lit along its top
//   the title      OUI SPY in the title colour, RECON in the accent, each lit along its top
// Every tone lies on the art's own pixels (its alpha), so the art keeps all its detail, and
// nothing is blurred or glows round anything. The art itself is white on clear
// (tool/make_header_art.py, make_title_art.py): any theme, the firmware's later ones too, wears it.
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/painting.dart';

import 'theme.dart';

abstract final class HeaderInk {
  static const _white = Color(0xFFFFFFFF);

  /// [c] lit toward white by [t] (0 to 1).
  static Color lit(Color c, double t) => Color.lerp(c, _white, t)!;

  /// [c] gone toward the background by [t] (0 to 1).
  static Color deep(Color c, double t) => Color.lerp(c, C.bg, t)!;

  static Color mix(Color a, Color b, double t) => Color.lerp(a, b, t)!;

  /// The pale moon's own grey: the moon while nothing is live.
  static const moonGrey = Color(0xFFB4BAC2);

  /// The moon's tones from the light on its face to its limb ([moonStops]): live, the title
  /// colour turning to the accent; not, the grey with a breath of the title colour in it.
  static List<Color> moon({required bool live}) {
    if (!live) {
      final g = mix(moonGrey, C.title, 0.08);
      return [lit(g, 0.5), lit(g, 0.12), g, deep(g, 0.22), deep(g, 0.5)];
    }
    final a = C.accent, t = C.title;
    return [lit(t, 0.6), lit(t, 0.12), mix(t, a, 0.5), a, deep(a, 0.4)];
  }

  static const moonStops = [0.0, 0.2, 0.46, 0.74, 1.0];

  /// The moon's light over its square [r]: from its upper left.
  static Shader moonShader(Rect r, {required bool live}) =>
      RadialGradient(center: const Alignment(-0.38, -0.44), radius: 0.9, colors: moon(live: live), stops: moonStops).createShader(r);

  /// How far out the rings' tones run (mm of the art): its last ring (make_header_art.py R_END).
  static const ringReach = 31.0;

  /// How much of the rings shows: the art's own opacity, carried in their tones (a layer fewer
  /// to draw than an opacity of its own).
  static const ringAlpha = 0.6;

  /// The rings' tones out from the moon ([ringStops], over [ringReach]).
  static List<Color> rings() {
    final a = C.accent, t = C.title;
    return [for (final c in [mix(t, a, 0.35), deep(a, 0.12), deep(a, 0.4), deep(a, 0.7)]) c.withValues(alpha: ringAlpha)];
  }

  static const ringStops = [0.09, 0.25, 0.55, 1.0];

  /// The rings lit by the moon at [centre], [ppm] px to the art's mm.
  static Shader ringShader(Offset centre, double ppm) => ui.Gradient.radial(centre, ringReach * ppm, rings(), ringStops);

  /// The mountains' light: an ellipse round the moon, [mtnReachX] mm along the ridge and
  /// [mtnReachY] down to the foot, so the crests stay lit far along and the foot goes dark.
  static const mtnReachX = 30.0, mtnReachY = 14.0;

  /// How much of the mountains' dots shows, carried in their tones as for the rings.
  static const mtnAlpha = 0.8;

  /// The mountains' tones out from the moon ([mtnStops]).
  static List<Color> mountains() {
    final a = C.accent, t = C.title;
    return [for (final c in [lit(t, 0.1), t, mix(t, a, 0.55), a, deep(a, 0.3), deep(a, 0.45)]) c.withValues(alpha: mtnAlpha)];
  }

  static const mtnStops = [0.0, 0.12, 0.3, 0.55, 0.8, 1.0];

  /// The mountains lit by the moon at [centre], [ppm] px to the art's mm.
  static Shader mountainShader(Offset centre, double ppm) {
    // the circle of [mtnReachY] stretched along x round the moon (column-major 4 x 4)
    const s = mtnReachX / mtnReachY;
    final m = Float64List.fromList([s, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, centre.dx * (1 - s), 0, 0, 1]);
    return ui.Gradient.radial(centre, mtnReachY * ppm, mountains(), mtnStops, TileMode.clamp, m);
  }

  /// The live connections' strip, top to bottom: the accent, lit along its top.
  static LinearGradient strip() {
    final a = C.accent;
    return LinearGradient(begin: Alignment.topCenter, end: Alignment.bottomCenter, colors: [lit(a, 0.35), a, deep(a, 0.12)], stops: const [0, 0.5, 1]);
  }

  /// What the strip's names are printed in.
  static const stripInk = Color(0xFF000000);

  /// A part of the title in [c], top to bottom: lit along its top, a shade at its foot.
  static LinearGradient letters(Color c) => LinearGradient(
    begin: Alignment.topCenter,
    end: Alignment.bottomCenter,
    colors: [lit(c, 0.55), c, c, deep(c, 0.25)],
    stops: const [0, 0.3, 0.7, 1],
  );
}
