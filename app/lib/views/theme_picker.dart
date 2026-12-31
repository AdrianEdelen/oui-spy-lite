// SETTINGS > THEME: the Recon's twelve screen themes, for the app (theme.dart reconThemes). Each
// is printed as the Recon draws it: its name in its title colour over a rule in its accent; the
// one in use lit as an "on" chip is, in its accent. A tap puts it on the whole app at once.
// While the app follows the Recon (Settings themeFollow), it wears the linked Recon's theme and a
// pick here goes to the Recon too. The moon held in the header steps through them ([stepAppTheme]).
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/settings.dart';
import '../data/steady.dart';
import '../theme.dart';

/// Theme [i] picked here: on the whole app at once and kept for the next launch; while the app
/// follows the Recon, on the linked Recon too (`theme <n>`), whose answer is then the theme the
/// app already wears. [send] stands in for the linked Recon in a test.
void pickAppTheme(Settings s, int i, {Future<bool> Function(String line)? send}) {
  s.theme = reconThemes[i].name;
  unawaited(s.save());
  pickReconTheme(i);
  if (s.themeFollow) unawaited((send ?? _toRecon)(ReconCmd.themeSet(i + 1)));
}

/// The next theme round from the one in use, picked as in Settings ([pickAppTheme]): the moon
/// held in the header steps through them, as the Recon's bottom button held on its main menu
/// does. For [stepQuiet] after a step the Recon's word is let go by: its answer to each step
/// comes back after the next step and would pull the app back a theme.
void stepAppTheme(Settings s, {Future<bool> Function(String line)? send}) {
  _quietUntil = themeClock().add(stepQuiet);
  pickAppTheme(s, (reconTheme.value + 1) % reconThemes.length, send: send);
}

/// How long after a step the Recon's answers to the steps are let go by.
const stepQuiet = Duration(milliseconds: 1500);

/// The clock the quiet after a step is kept by (a test's stands in).
DateTime Function() themeClock = timeNow;
DateTime _quietUntil = DateTime.fromMillisecondsSinceEpoch(0);

/// The linked Recon wears the theme called [name] (its answer when it links, its word when the
/// theme changes on it): while the app follows it, the app wears it too and keeps it. A theme the
/// app does not have (a later firmware's) changes nothing, and nothing is followed just after a
/// step of the moon's ([stepQuiet]).
void followReconTheme(Settings s, String name) {
  if (!s.themeFollow || themeClock().isBefore(_quietUntil)) return;
  final i = reconThemes.indexWhere((t) => t.name == name.trim().toUpperCase());
  if (i < 0) return;
  if (s.theme != reconThemes[i].name) {
    s.theme = reconThemes[i].name;
    unawaited(s.save());
  }
  pickReconTheme(i);
}

/// Asks the linked Recon which theme it wears; the answer comes back to [followReconTheme].
Future<bool> askReconTheme({Future<bool> Function(String line)? send}) => (send ?? _toRecon)(ReconCmd.theme);

/// A line for the linked board when it is a Recon (an OUI SPY has no screen to theme); false
/// with none.
Future<bool> _toRecon(String line) async => Board.I.family == BoardFamily.recon && await Board.I.send(line);

class ThemePicker extends StatelessWidget {
  const ThemePicker({super.key, required this.picked, required this.onPick});

  /// The theme in use, by its place in [reconThemes].
  final int picked;
  final ValueChanged<int> onPick;

  static const gap = 8.0, padH = 8.0;
  static const _name = TextStyle(fontFamily: mono, fontSize: 12, fontWeight: FontWeight.w700, letterSpacing: 1.2, height: 1.2);

  /// How many themes to a row in [width]: as many as fit the longest name at its full size,
  /// balanced over the rows (twelve that fit five go four to a row), six at most. A name is
  /// never cut or shrunk: with large text the rows are fewer to a line, not the names smaller.
  static int perRow(BuildContext context, double width) {
    final n = reconThemes.length;
    if (!width.isFinite) return n;
    final style = DefaultTextStyle.of(context).style.merge(_name);
    final scaler = MediaQuery.textScalerOf(context);
    var need = 0.0;
    for (final t in reconThemes) {
      final tp = TextPainter(text: TextSpan(text: t.name, style: style), textDirection: TextDirection.ltr, textScaler: scaler, maxLines: 1)..layout();
      need = math.max(need, tp.width);
      tp.dispose();
    }
    final cell = need.ceilToDouble() + 2 * padH + 2; // the name, its air, the outline
    final fit = ((width + gap) / (cell + gap)).floor().clamp(1, 6);
    final rows = (n / fit).ceil();
    return (n / rows).ceil();
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final per = perRow(context, box.maxWidth);
      // whole pixels, so a row of them never comes out a hair too wide and wraps
      final w = ((box.maxWidth - gap * (per - 1)) / per).floorToDouble();
      return Wrap(
        spacing: gap,
        runSpacing: gap,
        children: [
          for (final (i, t) in reconThemes.indexed) SizedBox(width: w, child: _cell(i, t)),
        ],
      );
    },
  );

  Widget _cell(int i, ReconTheme t) {
    final on = i == picked;
    // one button to a screen reader: its name, whether it is the one in use, and its tap
    return Semantics(
      container: true,
      button: true,
      selected: on,
      label: 'Theme ${t.name}',
      onTap: () => onPick(i),
      excludeSemantics: true,
      child: Material(
        key: ValueKey('theme-${t.name}'),
        color: on ? t.accent.withValues(alpha: 0.1) : C.bg.withValues(alpha: 0.72),
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(3),
          side: BorderSide(color: on ? t.accent.withValues(alpha: 0.75) : C.silkLine),
        ),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: () => onPick(i),
          child: Padding(
            padding: const EdgeInsets.fromLTRB(padH, 10, padH, 9),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                // its title colour: the names
                Text(t.name, textAlign: TextAlign.center, style: _name.copyWith(color: t.title)),
                const SizedBox(height: 7),
                // its accent: the lines
                Container(key: ValueKey('theme-${t.name}-accent'), height: 2, color: t.accent),
              ],
            ),
          ),
        ),
      ),
    );
  }
}
