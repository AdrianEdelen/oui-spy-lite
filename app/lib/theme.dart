// The look: a dark instrument panel. Quiet surfaces and hairlines carry the layout; neon is
// kept for what it means (live, alert, signal, a node's own color), never for chrome.
// Type is Inter, with JetBrains Mono for MACs, IDs and numbers. Icons are Phosphor.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:phosphor_flutter/phosphor_flutter.dart';

import 'car_side.dart';
import 'data/car_screen.dart' show CarScreen;
import 'icons.dart';

export 'car_side.dart';

typedef Ph = PhosphorIconsRegular;
typedef PhF = PhosphorIconsFill;

/// Someone a mesh sensor sees (a radar's person): a person in a focus frame, wherever they show
/// (the user: "someone there icon has to be something else"); filled while they are there.
const IconData senseIcon = PhosphorIconsRegular.userFocus;
const IconData senseIconOn = PhosphorIconsFill.userFocus;

/// Someone a mesh sensor sees, drawn: Bigfoot mid-stride, inked as the board's silkscreen art
/// (the user: "for the someone there icon i want bigfoot"; tool/make_markers.py). Where a picture
/// fits (a row's tile, the someone-there banner, the map) it stands in for [senseIcon].
const String senseArt = 'assets/art/marker-bigfoot.png';

/// One of the Recon's twelve screen themes, as its firmware has them (ui_theme.cpp k_themes): by
/// the Recon's names, in its order, each of two colours. As on the Recon, the accent draws the
/// lines (an outline, an icon, the lit tab, a button, a switch, what is on) and the title colour
/// the names (a heading, a menu row's label, OUI SPY in the header). Everything else keeps its
/// colour in every theme: white text, the alert red, amber, the good green, and every colour that
/// says what something is (a detection's location, a kind, a map's marks).
class ReconTheme {
  const ReconTheme(this.name, this.accent, this.title);
  final String name;
  final Color accent, title;
}

/// Five restrained, mature dark-mode palettes (no neon or hacker-toy styling).
const reconThemes = [
  ReconTheme('SLATE', Color(0xFF3B82F6), Color(0xFFF1F5F9)), // clean modern blue
  ReconTheme('SAGE', Color(0xFF2DD4BF), Color(0xFFF1F5F9)), // muted teal
  ReconTheme('AMBER', Color(0xFFF59E0B), Color(0xFFF8FAFC)), // warm instrument amber
  ReconTheme('MONO', Color(0xFFCBD5E1), Color(0xFFF8FAFC)), // monochrome minimal
  ReconTheme('NIGHT', Color(0xFFEF4444), Color(0xFFF1E4E4)), // low-glare night red
];

/// The theme in use, by its place in [reconThemes] (0, SLATE, until one is picked in Settings).
/// The app's ThemeData follows it (main.dart OuiSpyApp).
final reconTheme = ValueNotifier<int>(0);

/// The place in [reconThemes] of the theme called [name] (any case), as Settings keeps it; SLATE's
/// for a name it does not know.
int reconThemeIndex(String name) {
  final i = reconThemes.indexWhere((t) => t.name == name.trim().toUpperCase());
  return i < 0 ? 0 : i;
}

/// Puts theme [i] in place: [C.accent], [C.title] and the styles drawn in them. At launch, before
/// anything is drawn, this is all it takes; while the app runs, [pickReconTheme].
void applyReconTheme(int i) {
  final k = i < 0 || i >= reconThemes.length ? 0 : i;
  C._theme = reconThemes[k];
  reconTheme.value = k;
}

/// Picks theme [i] while the app runs: every screen is drawn again in it at once, each keeping
/// where it is (the tab, the pages opened over it, a scroll, what is typed). The colours are read
/// as each part is built and painted, so every part is built and painted again.
void pickReconTheme(int i) {
  if (i == reconTheme.value || i < 0 || i >= reconThemes.length) return;
  applyReconTheme(i);
  redrawAll();
}

/// Every part of every screen built and painted again (a theme picked): what is open stays open,
/// as it is. Not for use while a frame is being built.
void redrawAll() {
  final root = WidgetsBinding.instance.rootElement;
  if (root == null) return;
  void build(Element e) {
    e.markNeedsBuild();
    e.visitChildren(build);
  }

  build(root);
  // what reads a colour as it paints (a painter told nothing new) paints again too
  void paint(RenderObject r) {
    r.markNeedsPaint();
    r.visitChildren(paint);
  }

  for (final v in RendererBinding.instance.renderViews) {
    paint(v);
  }
}

class C {
  // ground and surfaces
  static const bg = Color(0xFF0E1116);
  static const panel = Color(0xFF161B22);
  static const panel2 = Color(0xFF1F2630);
  static const line = Color(0xFF262E3A);
  static const line2 = Color(0xFF343F4F);
  // text
  static const text = Color(0xFFF1F5F9);
  static const soft = Color(0xFFCBD5E1);
  static const muted = Color(0xFF8B949E);
  static const faint = Color(0xFF586372);
  /// What cannot be used with the board on the phone: greyed out, and it takes no taps.
  static const off = Color(0x70586372);
  // the brand accent and the meaning colors
  static Color get accent => _theme.accent;
  static Color get title => _theme.title;
  static ReconTheme _theme = reconThemes.first;

  // restrained semantic colors (no neon cyberpunk hues)
  static const teal = Color(0xFF2DD4BF);
  static const cyan = Color(0xFF38BDF8);
  static const green = Color(0xFF34D399);
  static const lime = Color(0xFFA3E635);
  static const amber = Color(0xFFF59E0B);
  static const orange = Color(0xFFFB923C);
  static const red = Color(0xFFF87171);
  static const hot = Color(0xFFEC4899);
  static const pink = Color(0xFFF472B6);
  static const violet = Color(0xFF818CF8);
  static const purple = Color(0xFFA78BFA);
  static const sky = Color(0xFF60A5FA);
  static const bt = Color(0xFF3B82F6);

  static const person = Color(0xFFA78BFA);
  static const meDefault = Color(0xFF3B82F6);
  static Color me = meDefault;

  static const mePalette = [meDefault, teal, cyan, sky, green, lime, amber, orange, red, hot, pink, violet, purple];
  // muted divider / metadata neutrals (legacy names preserved for call-site compatibility)
  static const silk = Color(0xFF8B949E);
  static const silkLine = Color(0xFF262E3A);
  static const silkMark = Color(0xFF64748B);

  static Color hue(int? h, [int i = 0]) {
    if (h == null || h < 0) return [sky, teal, amber, violet, green][i % 5];
    return HSLColor.fromAHSL(1, h.toDouble() % 360, 0.55, 0.62).toColor();
  }

  static Color dom(String? d) => d == 'ble' ? violet : (d == 'sense' ? person : sky);

  static Color rssi(int? r) {
    if (r == null) return muted;
    if (r >= -60) return green;
    if (r >= -75) return lime;
    if (r >= -85) return amber;
    return red;
  }

  static Color droneTag(String? t) => switch (t) {
    'friendly' => green,
    'neutral' => sky,
    'suspicious' => amber,
    'hostile' => red,
    _ => muted,
  };
}

const sans = 'Inter';
const mono = 'JetBrainsMono';

class T {
  static TextStyle get title => _title.copyWith(color: C.title);
  static TextStyle get h2 => _h2.copyWith(color: C.title);
  static const _title = TextStyle(fontFamily: sans, color: C.text, fontSize: 22, fontWeight: FontWeight.w600, letterSpacing: -0.4, height: 1.2);
  static const _h2 = TextStyle(fontFamily: sans, color: C.text, fontSize: 17, fontWeight: FontWeight.w600, letterSpacing: -0.2);
  static const row = TextStyle(fontFamily: sans, color: C.text, fontSize: 15, fontWeight: FontWeight.w500, letterSpacing: -0.1);
  static TextStyle get item => row.copyWith(color: C.title);
  static const body = TextStyle(fontFamily: sans, color: C.soft, fontSize: 14, height: 1.45);
  static const meta = TextStyle(fontFamily: sans, color: C.muted, fontSize: 12.5);
  static const label = TextStyle(fontFamily: sans, color: C.muted, fontSize: 12.5, fontWeight: FontWeight.w600, letterSpacing: 0.2);
  static const silk = TextStyle(fontFamily: sans, color: C.muted, fontSize: 12, fontWeight: FontWeight.w500, letterSpacing: 0.1);
  static const code = TextStyle(fontFamily: mono, color: C.muted, fontSize: 12, letterSpacing: -0.2);
  static const num = TextStyle(
    fontFamily: sans,
    color: C.text,
    fontSize: 24,
    fontWeight: FontWeight.w600,
    letterSpacing: -0.6,
    fontFeatures: [FontFeature.tabularFigures()],
  );
}

const carKeyWord = TextStyle(fontFamily: sans, fontSize: 12, fontWeight: FontWeight.w600, letterSpacing: 0.1, height: 1.2);

ThemeData buildTheme() {
  final base = ThemeData.dark(useMaterial3: true);
  return base.copyWith(
    scaffoldBackgroundColor: C.bg,
    canvasColor: C.bg,
    colorScheme: ColorScheme.dark(primary: C.accent, onPrimary: C.bg, secondary: C.accent, surface: C.panel, onSurface: C.text, error: C.red),
    textTheme: base.textTheme.apply(fontFamily: sans, bodyColor: C.text, displayColor: C.text),
    dividerColor: C.line,
    dividerTheme: const DividerThemeData(color: C.line, thickness: 1, space: 1),
    splashFactory: InkSparkle.splashFactory,
    appBarTheme: AppBarTheme(
      backgroundColor: C.bg,
      surfaceTintColor: Colors.transparent,
      elevation: 0,
      scrolledUnderElevation: 0,
      foregroundColor: C.text,
      titleTextStyle: T.h2,
    ),
    inputDecorationTheme: InputDecorationTheme(
      filled: true,
      fillColor: C.panel2,
      isDense: true,
      contentPadding: const EdgeInsets.symmetric(horizontal: 12, vertical: 11),
      labelStyle: T.meta,
      hintStyle: const TextStyle(color: C.faint, fontFamily: sans),
      border: OutlineInputBorder(borderRadius: BorderRadius.circular(4), borderSide: BorderSide.none),
      enabledBorder: OutlineInputBorder(
        borderRadius: BorderRadius.circular(4),
        borderSide: const BorderSide(color: C.line),
      ),
      focusedBorder: OutlineInputBorder(
        borderRadius: BorderRadius.circular(4),
        borderSide: BorderSide(color: C.accent),
      ),
    ),
    snackBarTheme: SnackBarThemeData(
      backgroundColor: C.panel2,
      contentTextStyle: const TextStyle(fontFamily: sans, color: C.text, fontWeight: FontWeight.w500),
      actionTextColor: C.accent,
      behavior: SnackBarBehavior.floating,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(4),
        side: const BorderSide(color: C.line2),
      ),
    ),
    dialogTheme: DialogThemeData(
      backgroundColor: C.panel,
      surfaceTintColor: Colors.transparent,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(6),
        side: const BorderSide(color: C.line),
      ),
      titleTextStyle: T.h2,
    ),
    bottomSheetTheme: const BottomSheetThemeData(
      backgroundColor: C.panel,
      surfaceTintColor: Colors.transparent,
      showDragHandle: true,
      dragHandleColor: C.line2,
      shape: RoundedRectangleBorder(borderRadius: BorderRadius.vertical(top: Radius.circular(8))),
    ),
    listTileTheme: ListTileThemeData(iconColor: C.muted, titleTextStyle: T.item, subtitleTextStyle: T.meta),
    switchTheme: SwitchThemeData(
      thumbColor: WidgetStateProperty.resolveWith((s) => s.contains(WidgetState.selected) ? C.text : C.muted),
      trackColor: WidgetStateProperty.resolveWith((s) => s.contains(WidgetState.selected) ? C.accent : C.panel2),
      trackOutlineColor: WidgetStateProperty.resolveWith((s) => s.contains(WidgetState.selected) ? C.accent : C.line2),
    ),
    sliderTheme: SliderThemeData(
      activeTrackColor: C.accent,
      inactiveTrackColor: C.line2,
      thumbColor: C.text,
      overlayColor: C.accent.withValues(alpha: 0.16),
    ),
    progressIndicatorTheme: ProgressIndicatorThemeData(color: C.accent, linearTrackColor: C.line),
  );
}

/// A dark edge behind an icon over a map, so it reads on any tile ([c] the background). Never a
/// coloured glow: the user wants none, ever.
List<Shadow> edgeOf(Color c, [double r = 8]) => [Shadow(color: c.withValues(alpha: 0.7), blurRadius: r)];

/// A toast at the bottom of the screen, for now only. None is kept while the app is out of
/// sight: raised then (a board's link dropping with the phone in a pocket) it would wait in
/// the queue and play on return, long after, one after another. And a new one takes the
/// place of any still up or waiting, so a burst ends on its last word rather than playing for
/// minutes. (The user, 2026-11-25: back from a while away, the Recon linked again and the
/// popups at the bottom kept coming.)
void showToast(BuildContext context, SnackBar bar, {bool drive = false}) {
  final st = WidgetsBinding.instance.lifecycleState;
  if (st == AppLifecycleState.paused || st == AppLifecycleState.hidden || st == AppLifecycleState.detached) return;
  final at = carToast(context, drive: drive); // a car's screen: beside its keys (car_side.dart)
  final of = ScaffoldMessenger.of(context)..clearSnackBars();
  // (one with a key on it would stay till it is touched: persist)
  final shown = of.showSnackBar(SnackBar(content: bar.content, action: bar.action, duration: bar.duration, margin: at, persist: false));
  if (at != null) CarToast(of, shown);
}

/// A clean flat card with crisp corners.
class Panel extends StatelessWidget {
  const Panel({
    super.key,
    required this.child,
    this.padding = const EdgeInsets.all(16),
    this.onTap,
    this.onLongPress,
    this.margin = const EdgeInsets.symmetric(horizontal: 16, vertical: 6),
    this.edge,
  });
  final Widget child;
  final EdgeInsets padding;
  final EdgeInsets margin;
  final VoidCallback? onTap;
  final VoidCallback? onLongPress;
  final Color? edge;
  @override
  Widget build(BuildContext context) => Padding(
    padding: carMargin(context, margin),
    child: Material(
      color: C.panel,
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(4),
        side: BorderSide(color: edge?.withValues(alpha: 0.45) ?? C.line),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: onTap,
        onLongPress: onLongPress,
        onSecondaryTap: onLongPress,
        child: Padding(padding: padding, child: child),
      ),
    ),
  );
}

/// A titled group of rows in one clean rounded card.
class Group extends StatelessWidget {
  const Group({super.key, this.title, this.trailing, required this.children, this.edge, this.top = 20, this.icon});
  final String? title;
  final Widget? trailing;
  final List<Widget> children;
  final Color? edge;
  final double top;
  final IconData? icon;
  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      if (title != null) SectionHead(title!, trailing: trailing, top: top, icon: icon),
      Panel(
        padding: EdgeInsets.zero,
        edge: edge,
        margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
        child: Column(
          children: [
            for (final (i, c) in children.indexed) ...[if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.line), c],
          ],
        ),
      ),
    ],
  );
}

const firstHeadTop = 8.0;

/// A clean modern section header.
class SectionHead extends StatelessWidget {
  const SectionHead(this.title, {super.key, this.trailing, this.icon, this.mark, this.top = 20});
  final String title;
  final Widget? trailing;
  final IconData? icon;
  final String? mark;
  final double top;
  @override
  Widget build(BuildContext context) => Padding(
    padding: carMargin(context, EdgeInsets.fromLTRB(20, top, 20, 8)),
    child: Row(
      children: [
        if (icon != null) ...[Icon(icon, size: 15, color: C.muted), const SizedBox(width: 6)],
        Expanded(child: Text(title, style: T.label)),
        if (trailing != null) trailing!,
      ],
    ),
  );
}

/// What a line ends with that is pressed ("+ ADD PART"), its words in [child]: on a car's screen a key with
/// room for a finger, anywhere else the words alone.
class HeadKey extends StatelessWidget {
  const HeadKey({super.key, required this.onTap, required this.child});
  final VoidCallback? onTap;
  final Widget child;
  @override
  Widget build(BuildContext context) => !CarScreen.I.on
      ? GestureDetector(onTap: onTap, child: child)
      : Material(
          color: C.bg.withValues(alpha: 0.72),
          shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: const BorderSide(color: C.silkLine)),
          clipBehavior: Clip.antiAlias,
          child: InkWell(
            onTap: onTap,
            child: ConstrainedBox(
              constraints: const BoxConstraints(minWidth: carKeyH, minHeight: carKeyH),
              child: Padding(padding: const EdgeInsets.symmetric(horizontal: 12), child: Center(widthFactor: 1, heightFactor: 1, child: child)),
            ),
          ),
        );
}

/// The parts of a [SectionLine].
enum SectionSlot { lead, title, trailing }

/// A [SectionHead]'s line: its icon ([lead]), its title, the rule, and what the line ends with
/// ([trailing]). Where they fit they sit as a [Row] put them: the icon, 7, the title at its own
/// width, 10, the rule out to 10 short of the trailing, the trailing at the far edge. Where they
/// don't (large text on a phone, a narrow column) nothing runs off the screen and nothing is cut
/// short: the title wraps onto more lines and the rule gives way, and a trailing with no room even
/// beside the title's longest word goes under the title, at the far edge. Its intrinsic sizes come
/// from its children's, so it lays out inside an [AlertDialog] (whose IntrinsicWidth a
/// LayoutBuilder would break) and an [IntrinsicHeight].
class SectionLine extends SlottedMultiChildRenderObjectWidget<SectionSlot, RenderBox> {
  const SectionLine({super.key, this.lead, required this.title, this.trailing});
  final Widget? lead;
  final Widget title;
  final Widget? trailing;

  @override
  Iterable<SectionSlot> get slots => SectionSlot.values;

  @override
  Widget? childForSlot(SectionSlot slot) => switch (slot) {
    SectionSlot.lead => lead,
    SectionSlot.title => title,
    SectionSlot.trailing => trailing,
  };

  @override
  RenderSectionLine createRenderObject(BuildContext context) => RenderSectionLine(Directionality.of(context));

  @override
  void updateRenderObject(BuildContext context, RenderSectionLine renderObject) => renderObject.textDirection = Directionality.of(context);
}

/// Where a [RenderSectionLine]'s parts go in some constraints.
typedef _Placed = ({Size size, BoxConstraints titleBox, Offset lead, Offset title, Offset trailing, Rect? rule, bool under});

class RenderSectionLine extends RenderBox with SlottedContainerRenderObjectMixin<SectionSlot, RenderBox> {
  RenderSectionLine(this._dir);

  /// After the icon; between the title and its rule; before the trailing; over the trailing when it
  /// goes under the title.
  static const leadGap = 7.0, ruleGap = 10.0, trailGap = 10.0, underGap = 4.0;

  TextDirection _dir;
  set textDirection(TextDirection d) {
    if (d == _dir) return;
    _dir = d;
    markNeedsLayout();
  }

  RenderBox? get _lead => childForSlot(SectionSlot.lead);
  RenderBox? get _title => childForSlot(SectionSlot.title);
  RenderBox? get _trailing => childForSlot(SectionSlot.trailing);

  /// Where the rule is drawn, in this box; null when the title leaves no room for one.
  @visibleForTesting
  Rect? get rule => _rule;
  Rect? _rule;

  /// Whether the trailing went under the title, for want of room beside it.
  @visibleForTesting
  bool get trailingUnder => _under;
  bool _under = false;

  // Where everything goes in [c]. [measure] lays a child out in the constraints given (or works out
  // the size it would take there) and gives its size. The icon and the trailing are laid out as a
  // Row lays out what doesn't flex, at their own widths; a trailing wider than the room is laid out
  // again in the room.
  _Placed _place(BoxConstraints c, Size Function(RenderBox child, BoxConstraints c) measure) {
    final w = c.maxWidth, bounded = c.hasBoundedWidth;
    final lead = _lead, title = _title, trailing = _trailing;
    final own = BoxConstraints(maxHeight: c.maxHeight);
    final ls = lead == null ? Size.zero : measure(lead, own);
    final leadW = lead == null ? 0.0 : ls.width + leadGap;
    final room = bounded ? math.max(0.0, w - leadW) : double.infinity;
    var ts = trailing == null ? Size.zero : measure(trailing, own);
    if (trailing != null && ts.width > room) ts = measure(trailing, BoxConstraints(maxWidth: room, maxHeight: c.maxHeight));
    final trailW = trailing == null ? 0.0 : ts.width + trailGap;
    // under the title only when there is no room for it beside even the title's longest word
    final under = trailing != null && bounded && leadW + (title?.getMinIntrinsicWidth(double.infinity) ?? 0) + ruleGap + trailW > w;
    final titleBox = BoxConstraints(maxWidth: bounded ? math.max(0.0, room - ruleGap - (under ? 0 : trailW)) : double.infinity, maxHeight: c.maxHeight);
    final tts = title == null ? Size.zero : measure(title, titleBox);
    final line = math.max(math.max(ls.height, tts.height), under ? 0.0 : ts.height);
    final box = c.constrain(Size(bounded ? w : leadW + tts.width + ruleGap + trailW, under ? line + underGap + ts.height : line));
    final mid = under ? line : box.height; // what the line's parts are centred in
    // left to right, mirrored for right to left
    final rtl = _dir == TextDirection.rtl;
    Offset at(double x, double y, Size s) => Offset(rtl ? box.width - x - s.width : x, y);
    final from = leadW + tts.width + ruleGap, to = box.width - (under ? 0 : trailW);
    return (
      size: box,
      titleBox: titleBox,
      lead: at(0, (mid - ls.height) / 2, ls),
      title: at(leadW, (mid - tts.height) / 2, tts),
      trailing: at(box.width - ts.width, under ? line + underGap : (mid - ts.height) / 2, ts),
      rule: to > from ? Rect.fromLTWH(rtl ? box.width - to : from, (mid - 1) / 2, to - from, 1) : null,
      under: under,
    );
  }

  // The height in a width, from the children's intrinsic sizes, placed as [_place] places them.
  double _height(double w) {
    final lead = _lead, title = _title, trailing = _trailing;
    final lw = lead?.getMaxIntrinsicWidth(double.infinity) ?? 0.0;
    final leadW = lead == null ? 0.0 : lw + leadGap;
    final room = w.isFinite ? math.max(0.0, w - leadW) : double.infinity;
    final tw = trailing == null ? 0.0 : math.min(trailing.getMaxIntrinsicWidth(double.infinity), room);
    final th = trailing?.getMaxIntrinsicHeight(tw) ?? 0.0;
    final trailW = trailing == null ? 0.0 : tw + trailGap;
    final under = trailing != null && w.isFinite && leadW + (title?.getMinIntrinsicWidth(double.infinity) ?? 0) + ruleGap + trailW > w;
    final ttw = title == null ? 0.0 : math.min(title.getMaxIntrinsicWidth(double.infinity), w.isFinite ? math.max(0.0, room - ruleGap - (under ? 0 : trailW)) : double.infinity);
    final line = math.max(math.max(lead?.getMaxIntrinsicHeight(lw) ?? 0.0, title?.getMaxIntrinsicHeight(ttw) ?? 0.0), under ? 0.0 : th);
    return under ? line + underGap + th : line;
  }

  @override
  double computeMinIntrinsicWidth(double height) {
    final leadW = _lead == null ? 0.0 : _lead!.getMinIntrinsicWidth(double.infinity) + leadGap;
    return leadW + math.max((_title?.getMinIntrinsicWidth(double.infinity) ?? 0) + ruleGap, _trailing?.getMinIntrinsicWidth(double.infinity) ?? 0);
  }

  @override
  double computeMaxIntrinsicWidth(double height) {
    final leadW = _lead == null ? 0.0 : _lead!.getMaxIntrinsicWidth(double.infinity) + leadGap;
    final trailW = _trailing == null ? 0.0 : _trailing!.getMaxIntrinsicWidth(double.infinity) + trailGap;
    return leadW + (_title?.getMaxIntrinsicWidth(double.infinity) ?? 0) + ruleGap + trailW;
  }

  @override
  double computeMinIntrinsicHeight(double width) => _height(width);

  @override
  double computeMaxIntrinsicHeight(double width) => _height(width);

  @override
  Size computeDryLayout(BoxConstraints constraints) => _place(constraints, (child, c) => child.getDryLayout(c)).size;

  @override
  double? computeDryBaseline(BoxConstraints constraints, TextBaseline baseline) {
    final title = _title;
    if (title == null) return null;
    final p = _place(constraints, (child, c) => child.getDryLayout(c));
    final b = title.getDryBaseline(p.titleBox, baseline);
    return b == null ? null : b + p.title.dy;
  }

  @override
  double? computeDistanceToActualBaseline(TextBaseline baseline) {
    final title = _title;
    if (title == null) return null;
    final b = title.getDistanceToActualBaseline(baseline);
    return b == null ? null : b + (title.parentData! as BoxParentData).offset.dy;
  }

  @override
  void performLayout() {
    final p = _place(constraints, (child, c) {
      child.layout(c, parentUsesSize: true);
      return child.size;
    });
    size = p.size;
    _rule = p.rule;
    _under = p.under;
    for (final (child, at) in [(_lead, p.lead), (_title, p.title), (_trailing, p.trailing)]) {
      if (child != null) (child.parentData! as BoxParentData).offset = at;
    }
  }

  @override
  void paint(PaintingContext context, Offset offset) {
    if (_rule case final r?) context.canvas.drawRect(r.shift(offset), Paint()..color = C.silkLine);
    for (final child in children) {
      context.paintChild(child, offset + (child.parentData! as BoxParentData).offset);
    }
  }

  @override
  bool hitTestChildren(BoxHitTestResult result, {required Offset position}) {
    for (final child in children) {
      final at = (child.parentData! as BoxParentData).offset;
      if (result.addWithPaintOffset(offset: at, position: position, hitTest: (result, p) => child.hitTest(result, position: p))) return true;
    }
    return false;
  }
}

/// A list row: optional pad icon, title, subtitle, trailing.
class Tile extends StatelessWidget {
  const Tile({super.key, this.icon, this.art, this.color = C.muted, required this.title, this.subtitle, this.trailing, this.onTap, this.titleColor, this.off = false, this.onLongPress});
  final IconData? icon;

  /// A picture in place of [icon] in its ring (the hunt's raccoon for what is hunted).
  final String? art;
  final Color color;
  final String title;
  final Widget? subtitle;
  final Widget? trailing;
  final VoidCallback? onTap;
  final Color? titleColor;

  /// Greyed out and takes no taps (its switch neither): what the board on the phone cannot do.
  final bool off;

  /// A long press, and a right-click on a computer (the hunt's lists: views/hunt_delete.dart).
  final VoidCallback? onLongPress;
  @override
  Widget build(BuildContext context) => off ? IgnorePointer(child: Opacity(opacity: 0.38, child: _tile())) : _tile();

  Widget _tile() => InkWell(
    onTap: onTap,
    onLongPress: onLongPress,
    onSecondaryTap: onLongPress,
    child: Padding(
      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
      child: Row(
        children: [
          if (icon != null || art != null) ...[IconTile(icon ?? Ph.circle, color, art: art), const SizedBox(width: 12)],
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                // a menu row's label, in the theme's title colour; wraps, never cut short
                Text(title, style: T.item.copyWith(color: titleColor)),
                if (subtitle != null) ...[const SizedBox(height: 3), subtitle!],
              ],
            ),
          ),
          if (trailing != null) ...[const SizedBox(width: 10), trailing!],
          if (onTap != null && trailing == null) const Icon(Ph.caretRight, size: 15, color: C.silkMark),
        ],
      ),
    ),
  );
}

/// A picture in one colour, as an icon is ([art], a white silhouette of assets/art). On a car's screen it is
/// drawn without its outermost pixel: where a radio's graphics cannot clamp a texture to a border
/// (GL_EXT_texture_border_clamp), the renderer draws that pixel from the picture's smallest copy, a faint
/// line along its edges. It is drawn that much larger to lose nothing of what it shows, and the one that
/// reaches its own edge (the car) from a copy with room round it.
class Tinted extends StatelessWidget {
  const Tinted(this.art, {super.key, this.width, this.height, this.fit, required this.color, this.quality = FilterQuality.high, this.grown});
  final String art;
  final double? width, height;
  final BoxFit? fit;
  final Color color;
  final FilterQuality quality;

  /// Drawn so many times larger than its box by what it is in, with a dark edge behind it (a map's pin): as it is.
  final double? grown;

  static const _car = 'assets/art/car.png', _room = 'assets/art/car-room.png', _wide = 280 / 93, _more = 280 / 256;

  @override
  Widget build(BuildContext context) {
    final on = CarScreen.I.on, car = on && art == _car;
    final img = Image.asset(car ? _room : art, width: width, height: height, fit: fit, color: color, colorBlendMode: BlendMode.srcIn, filterQuality: quality);
    if (!on) return img;
    final by = 1.5 / (MediaQuery.devicePixelRatioOf(context) * (grown ?? 1));
    final cut = ClipRect(clipper: _Inside(by, car ? _wide : 1), child: img);
    final k = car ? _more : (grown != null || width == null ? 1.0 : 1 + 2 * by / width!);
    return k == 1 ? cut : Transform.scale(scale: k, child: cut);
  }
}

/// [by] inside a picture [wide] times as wide as it is high, where it is in its box.
class _Inside extends CustomClipper<Rect> {
  const _Inside(this.by, this.wide);
  final double by, wide;
  @override
  Rect getClip(Size size) =>
      Alignment.center.inscribe(applyBoxFit(BoxFit.contain, Size(wide, 1), size).destination, Offset.zero & size).deflate(by);
  @override
  bool shouldReclip(_Inside old) => old.by != by || old.wide != wide;
}

/// A clean understated vector icon tile with crisp corners.
class IconTile extends StatelessWidget {
  const IconTile(this.icon, this.color, {super.key, this.size = 36, this.art});
  final IconData icon;
  final Color color;
  final double size;
  final String? art; // ignored in OUI-SPY Lite: always render crisp vector icons
  @override
  Widget build(BuildContext context) => Container(
    width: size,
    height: size,
    decoration: BoxDecoration(
      color: color.withValues(alpha: 0.10),
      borderRadius: BorderRadius.circular(4),
      border: Border.all(color: color.withValues(alpha: 0.25), width: 1),
    ),
    child: Icon(icon, size: size * 0.52, color: color),
  );
}

/// A compact understated status label with crisp corners.
class Tag extends StatelessWidget {
  const Tag(this.label, {super.key, this.color = C.silk, this.icon});
  final String label;
  final Color color;
  final IconData? icon;
  @override
  Widget build(BuildContext context) => Container(
    padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
    decoration: BoxDecoration(
      color: color.withValues(alpha: 0.12),
      borderRadius: BorderRadius.circular(3),
      border: Border.all(color: color.withValues(alpha: 0.30)),
    ),
    child: Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        if (icon != null) ...[Icon(icon, size: 11, color: color), const SizedBox(width: 4)],
        Flexible(
          child: Text(
            label,
            style: TextStyle(fontFamily: sans, color: color, fontSize: 11, fontWeight: FontWeight.w500, height: 1.15),
          ),
        ),
      ],
    ),
  );
}

/// A flat toggle chip with crisp corners and clean sans-serif text.
class Chip2 extends StatelessWidget {
  const Chip2(this.label, {super.key, this.on = false, this.onTap, Color? color, this.icon, this.count, this.off = false}) : _color = color;
  final String label;
  final bool on;
  final VoidCallback? onTap;
  Color get color => _color ?? C.accent;
  final Color? _color;
  final IconData? icon;
  final int? count;
  final bool off;
  @override
  Widget build(BuildContext context) {
    final chip = CarSide.of(context) ? _key() : _chip();
    return off ? IgnorePointer(child: Opacity(opacity: 0.4, child: chip)) : chip;
  }

  Widget _key() => Material(
    color: on ? color.withValues(alpha: 0.14) : C.panel,
    shape: RoundedRectangleBorder(
      borderRadius: BorderRadius.circular(4),
      side: BorderSide(color: on ? color.withValues(alpha: 0.55) : C.line),
    ),
    clipBehavior: Clip.antiAlias,
    child: InkWell(
      onTap: onTap,
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 9, vertical: 9),
        child: Row(
          mainAxisAlignment: MainAxisAlignment.center,
          children: [
            if (icon != null) ...[Icon(icon, size: 16, color: on ? color : C.muted), const SizedBox(width: 6)],
            Flexible(
              child: FittedBox(
                fit: BoxFit.scaleDown,
                child: Text(label, maxLines: 1, softWrap: false, style: carKeyWord.copyWith(color: on ? color : C.soft)),
              ),
            ),
            if (count != null) ...[const SizedBox(width: 6), Text('$count', style: carKeyWord.copyWith(color: on ? color : C.muted))],
          ],
        ),
      ),
    ),
  );

  Widget _chip() => Material(
    color: on ? color.withValues(alpha: 0.14) : C.panel,
    shape: RoundedRectangleBorder(
      borderRadius: BorderRadius.circular(4),
      side: BorderSide(color: on ? color.withValues(alpha: 0.55) : C.line),
    ),
    clipBehavior: Clip.antiAlias,
    child: InkWell(
      onTap: onTap,
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 11, vertical: 7),
        child: Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            if (icon != null) ...[Icon(icon, size: 14, color: on ? color : C.muted), const SizedBox(width: 6)],
            Text(
              label,
              style: TextStyle(fontFamily: sans, color: on ? color : C.soft, fontSize: 13, fontWeight: FontWeight.w500),
            ),
            if (count != null) ...[
              const SizedBox(width: 6),
              Text(
                '$count',
                style: TextStyle(fontFamily: mono, color: on ? color : C.muted, fontSize: 11.5, fontWeight: FontWeight.w500),
              ),
            ],
          ],
        ),
      ),
    ),
  );
}

/// A segmented control: printed cells, the chosen one lit with an accent rule under it.
/// [stacked] puts each cell's icon over its label: six tabs on a phone (the feed's modes)
/// then keep their labels readable instead of shrinking them to fit beside the icon.
class Seg<V> extends StatelessWidget {
  const Seg({super.key, required this.items, required this.value, required this.onChanged, Color? color, this.stacked = false, this.off = const {}, this.icons = const {}}) : _color = color;
  final List<(V, String)> items;
  final V value;
  final ValueChanged<V> onChanged;

  /// The chosen cell's colour: the theme's accent unless given one.
  Color get color => _color ?? C.accent;
  final Color? _color;
  final bool stacked;

  /// An item's icon, where the one its label would pick (icons.dart) says something else.
  final Map<V, IconData> icons;

  /// Items shown greyed out ([C.off]) that take no taps: what the board on the phone cannot do.
  final Set<V> off;
  @override
  Widget build(BuildContext context) {
    if (CarSide.of(context)) return _keys(context);
    final s = MediaQuery.sizeOf(context);
    return CarScreen.I.on && s.height > s.width && items.length > 1 ? _keys(context, page: true) : _bar(); // (one alone: as wide as its word)
  }

  /// In the column beside a list on a car's screen: side by side where every item fits whole, else one
  /// under another, each the column's width, its count at its right. Across a [page] of a radio built
  /// upright: two to a row as well, and a few that nearly fit made smaller together, so none is smaller
  /// than the next.
  Widget _keys(BuildContext context, {bool page = false}) => LayoutBuilder(
    builder: (context, box) {
      final scaler = MediaQuery.textScalerOf(context);
      double wide(String s) {
        if (s.isEmpty) return 0;
        final t = TextPainter(text: TextSpan(text: s, style: carKeyWord), textDirection: TextDirection.ltr, textScaler: scaler, maxLines: 1)..layout();
        final w = t.width;
        t.dispose();
        return w;
      }

      final cells = [
        for (final (v, l) in items)
          () {
            final c = off.contains(v) ? C.off : (v == value ? color : C.silk);
            final count = RegExp(r'^(.*\S)\s+(\d[\d,.]*[kKM]?\+?)$').firstMatch(l);
            final word = (count?.group(1) ?? l).toUpperCase(), n = count?.group(2) ?? '';
            final mark = labelMark(l, 17, c, icon: icons[v]);
            return (v, c, word, n, mark, (mark == null ? 0.0 : 30.0) + wide(word) + (n.isEmpty ? 0 : 8 + wide(n)) + 20);
          }(),
      ];
      final all = cells.fold(-1.0, (w, c) => w + c.$6 + 1);
      // short words, four or more of them: rows of three or four rather than one under another
      final widest = cells.fold(0.0, (w, c) => math.max(w, c.$6));
      final most = all <= box.maxWidth || cells.length < 4 ? 1 : math.min(cells.length, ((box.maxWidth + 1) / (widest + 1)).floor());
      final rows = most < (page ? 2 : 3) ? 0 : (cells.length / most).ceil();
      final each = rows == 0 ? 1 : (cells.length / rows).ceil(); // (five: three and two, not four and one)
      final room = cells.length * 21.0 - 1; // (the edges of the cells and the lines between them)
      final nearly = all <= box.maxWidth ? 1.0 : (page && rows == 0 ? (box.maxWidth - room) / (all - room) : 0.0);
      final across = nearly >= 0.7, k = across ? nearly : 1.0;
      final say = carKeyWord.copyWith(fontSize: carKeyWord.fontSize! * k);
      Widget cell((V, Color, String, String, Widget?, double) it) {
        final (v, c, word, n, mark, _) = it;
        // (every cell has the line's room: the lit one's word stands level with the others)
        final lit = BorderSide(color: v == value ? color : Colors.transparent, width: 3);
        return Semantics(
          button: true,
          selected: v == value,
          child: InkWell(
            onTap: off.contains(v) ? null : () => onChanged(v),
            child: Container(
              constraints: const BoxConstraints(minHeight: carKeyH),
              padding: const EdgeInsets.symmetric(horizontal: 9, vertical: 8),
              decoration: BoxDecoration(
                color: v == value ? color.withValues(alpha: 0.08) : null,
                border: across || rows > 0 ? Border(bottom: lit) : Border(left: lit),
              ),
              alignment: Alignment.center,
              child: Row(
                mainAxisAlignment: across || rows > 0 ? MainAxisAlignment.center : MainAxisAlignment.start,
                children: [
                  // (the marks in a column of their own, the words lined up beside them)
                  if (mark != null) ...[SizedBox(width: 23 * k, height: 20 * k, child: FittedBox(fit: BoxFit.scaleDown, child: mark)), SizedBox(width: 7 * k)],
                  Flexible(
                    fit: across || rows > 0 ? FlexFit.loose : FlexFit.tight, // (one under another: the counts at the right)
                    child: FittedBox(
                      fit: BoxFit.scaleDown,
                      alignment: Alignment.centerLeft,
                      child: Text(word, maxLines: 1, softWrap: false, style: say.copyWith(color: c)),
                    ),
                  ),
                  if (n.isNotEmpty) ...[SizedBox(width: 8 * k), Text(n, style: say.copyWith(color: c))],
                ],
              ),
            ),
          ),
        );
      }

      Widget row(List<(V, Color, String, String, Widget?, double)> of, {bool even = false}) => IntrinsicHeight(
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            for (final (i, c) in of.indexed) ...[if (i > 0) Container(width: 1, color: C.silkLine), Expanded(flex: even ? 1 : c.$6.ceil(), child: cell(c))],
          ],
        ),
      );

      return Material(
        color: C.bg.withValues(alpha: 0.72),
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: const BorderSide(color: C.silkLine)),
        clipBehavior: Clip.antiAlias,
        child: across
            ? row(cells)
            : rows > 0
            ? Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  for (var r = 0; r < rows; r++) ...[
                    if (r > 0) Container(height: 1, color: C.silkLine),
                    row(cells.sublist(r * each, math.min(cells.length, (r + 1) * each)), even: true),
                  ],
                ],
              )
            : Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  for (final (i, c) in cells.indexed) ...[if (i > 0) Container(height: 1, color: C.silkLine), cell(c)],
                ],
              ),
      );
    },
  );

  Widget _bar() => Container(
    padding: const EdgeInsets.all(2),
    decoration: BoxDecoration(
      color: C.panel,
      borderRadius: BorderRadius.circular(4),
      border: Border.all(color: C.line),
    ),
    child: IntrinsicHeight(
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          for (final (v, l) in items)
            Expanded(
              child: GestureDetector(
                behavior: HitTestBehavior.opaque,
                onTap: off.contains(v) ? null : () => onChanged(v),
                child: AnimatedContainer(
                  duration: const Duration(milliseconds: 140),
                  padding: stacked ? const EdgeInsets.fromLTRB(4, 7, 4, 6) : const EdgeInsets.symmetric(vertical: 8, horizontal: 8),
                  decoration: BoxDecoration(
                    color: v == value ? C.panel2 : Colors.transparent,
                    borderRadius: BorderRadius.circular(3),
                  ),
                  alignment: Alignment.center,
                  child: stacked
                      ? Column(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            if (icons[v] case final ic?) ...[Icon(ic, size: 18, color: off.contains(v) ? C.off : (v == value ? C.text : C.muted)), const SizedBox(height: 3)],
                            FittedBox(
                              fit: BoxFit.scaleDown,
                              child: Text(
                                l,
                                maxLines: 1,
                                softWrap: false,
                                style: TextStyle(fontFamily: sans, fontSize: 12, fontWeight: FontWeight.w600, color: off.contains(v) ? C.off : (v == value ? C.text : C.muted)),
                              ),
                            ),
                          ],
                        )
                      : FittedBox(
                          fit: BoxFit.scaleDown,
                          child: Row(
                            mainAxisSize: MainAxisSize.min,
                            children: [
                              if (icons[v] case final ic?) ...[Icon(ic, size: 14, color: off.contains(v) ? C.off : (v == value ? C.text : C.muted)), const SizedBox(width: 5)],
                              Text(
                                l,
                                maxLines: 1,
                                softWrap: false,
                                style: TextStyle(
                                  fontFamily: sans,
                                  fontSize: 13,
                                  fontWeight: v == value ? FontWeight.w600 : FontWeight.w500,
                                  color: off.contains(v) ? C.off : (v == value ? C.text : C.muted),
                                ),
                              ),
                            ],
                          ),
                        ),
                ),
              ),
            ),
        ],
      ),
    ),
  );
}

enum BtnKind { filled, tonal, ghost }

/// A clean flat button with crisp corners.
class Btn extends StatelessWidget {
  const Btn(this.label, {super.key, this.icon, this.art, this.onTap, Color? color, this.kind = BtnKind.tonal, this.expand = false}) : _color = color;
  final String label;
  final IconData? icon;
  final String? art; // ignored in OUI-SPY Lite: always render crisp vector icons
  final VoidCallback? onTap;
  Color get color => _color ?? C.accent;
  final Color? _color;
  final BtnKind kind;
  final bool expand;
  @override
  Widget build(BuildContext context) {
    final fg = kind == BtnKind.filled ? C.bg : color;
    final bg = switch (kind) {
      BtnKind.filled => color,
      BtnKind.tonal => color.withValues(alpha: 0.12),
      BtnKind.ghost => Colors.transparent,
    };
    final side = switch (kind) {
      BtnKind.filled => BorderSide.none,
      BtnKind.tonal => BorderSide(color: color.withValues(alpha: 0.35)),
      BtnKind.ghost => const BorderSide(color: C.line),
    };
    final car = CarSide.of(context);
    return Opacity(
      opacity: onTap == null ? 0.45 : 1,
      child: Material(
        color: bg,
        shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(4), side: side),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: onTap,
          child: Padding(
            padding: EdgeInsets.symmetric(horizontal: car ? 8 : 14, vertical: 10),
            child: Row(
              mainAxisSize: expand ? MainAxisSize.max : MainAxisSize.min,
              mainAxisAlignment: MainAxisAlignment.center,
              children: [
                if (icon != null) Icon(icon, size: 17, color: fg),
                if (icon != null && label.isNotEmpty) const SizedBox(width: 7),
                if (label.isNotEmpty)
                  Flexible(
                    child: Text(
                      label,
                      textAlign: CarScreen.I.on ? TextAlign.center : null,
                      overflow: CarScreen.I.on ? null : TextOverflow.ellipsis,
                      style: TextStyle(fontFamily: sans, color: fg, fontSize: 14, height: car ? 1.15 : null, fontWeight: FontWeight.w600),
                    ),
                  ),
              ],
            ),
          ),
        ),
      ),
    );
  }
}

/// A sheet over the page: up from the bottom, as [showModalBottomSheet] has it. A car's low, wide screen
/// has no height to give one there: it stands at the right with all of the height, the page it belongs
/// to beside it; the key at its edge or a touch on that page closes it, as back does.
Future<V?> showSheet<V>({
  required BuildContext context,
  required WidgetBuilder builder,
  bool isScrollControlled = false,
  bool useSafeArea = false,
  bool enableDrag = true,
  Color? backgroundColor,
}) {
  final nav = Navigator.of(context); // (its room is the screen's; a page's own may be what is beside a column)
  if (!CarSplit.ofPage(nav.context)) {
    return showModalBottomSheet<V>(
      context: context,
      builder: builder,
      isScrollControlled: isScrollControlled,
      useSafeArea: useSafeArea,
      enableDrag: enableDrag,
      backgroundColor: backgroundColor,
    );
  }
  return showGeneralDialog<V>(
    context: context,
    useRootNavigator: false,
    barrierDismissible: true,
    barrierLabel: MaterialLocalizations.of(context).modalBarrierDismissLabel,
    transitionDuration: const Duration(milliseconds: 160),
    transitionBuilder: (context, at, _, child) =>
        SlideTransition(position: Tween(begin: const Offset(0.4, 0), end: Offset.zero).animate(CurvedAnimation(parent: at, curve: Curves.easeOutCubic)), child: FadeTransition(opacity: at, child: child)),
    pageBuilder: (context, _, _) => CarSheet(color: backgroundColor, child: Builder(builder: builder)),
  );
}

/// What a sheet is typed into: above the keyboard, or above the phone's own bar along the bottom when it is
/// closed; where the two leave less than it takes (a car's screen, a phone on its side) it scrolls.
class SheetForm extends StatelessWidget {
  const SheetForm({super.key, this.bottom = 16, required this.child});
  final double bottom;
  final Widget child;
  @override
  Widget build(BuildContext context) => Padding(
    padding: EdgeInsets.only(bottom: MediaQuery.viewInsetsOf(context).bottom + MediaQuery.paddingOf(context).bottom),
    child: SingleChildScrollView(padding: EdgeInsets.fromLTRB(16, 0, 16, bottom), child: child),
  );
}

/// A box over the app that asks: its name, what it says or is typed into, its keys. A phone and a desktop
/// have Flutter's own. A car's screen is low and the keyboard takes half of it: there the words and the
/// field have all of the height at the left, and the keys stand beside them, the main one on top.
class AskBox extends StatelessWidget {
  const AskBox({super.key, required this.title, required this.content, required this.actions, this.mainFirst = false});
  final Widget title, content;

  /// Its keys, the main one last as a phone has it, or first ([mainFirst]).
  final List<Widget> actions;
  final bool mainFirst;

  @override
  Widget build(BuildContext context) {
    if (!CarSplit.ofPage(context)) return AlertDialog(scrollable: true, title: title, content: content, actions: actions);
    final theme = Theme.of(context);
    return Dialog(
      // at once: a field is scrolled to in the frame the keyboard moves in, the box has to be there by then
      insetAnimationDuration: Duration.zero,
      child: SizedBox(
        width: 540,
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Expanded(
              child: SingleChildScrollView(
                padding: const EdgeInsets.fromLTRB(18, 14, 14, 14),
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    DefaultTextStyle(style: theme.dialogTheme.titleTextStyle ?? T.h2, child: title),
                    const SizedBox(height: 10),
                    DefaultTextStyle(style: theme.dialogTheme.contentTextStyle ?? T.body, child: content),
                  ],
                ),
              ),
            ),
            TextButtonTheme(
              data: TextButtonThemeData(
                style: (theme.textButtonTheme.style ?? const ButtonStyle()).copyWith(
                  shape: WidgetStatePropertyAll(RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: const BorderSide(color: C.line2))),
                ),
              ),
              child: ConstrainedBox(
                constraints: const BoxConstraints(minWidth: 124, maxWidth: 200),
                child: IntrinsicWidth(
                  child: SingleChildScrollView(
                    padding: const EdgeInsets.fromLTRB(0, 12, 12, 12),
                    child: Column(
                      mainAxisSize: MainAxisSize.min,
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        for (final (i, a) in (mainFirst ? actions : actions.reversed).indexed) ...[if (i > 0) const SizedBox(height: 8), a],
                      ],
                    ),
                  ),
                ),
              ),
            ),
          ],
        ),
      ),
    );
  }
}

/// One of [items] picked: its value, its word and what more there is to say of it (under the word, or after
/// it when [beside]); the one it is [now] lit. A list in a box; on a car's screen keys in the panel at its
/// side ([showSheet]), each with its colour's dot if it has one ([dots]).
Future<V?> askOne<V>(BuildContext context, String title, List<(V, String, String?)> items, {V? now, bool beside = false, Color? Function(V v)? dots}) {
  if (!CarSplit.ofPage(Navigator.of(context).context)) {
    return showDialog<V>(
      context: context,
      builder: (c) => SimpleDialog(
        title: Text(title),
        children: [
          for (final (v, word, more) in items)
            SimpleDialogOption(
              onPressed: () => Navigator.pop(c, v),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(beside && more != null ? '$word   $more' : word, style: T.item.copyWith(color: v == now ? C.accent : null)),
                  if (more != null && !beside) ...[const SizedBox(height: 2), Text(more, style: T.meta)],
                ],
              ),
            ),
        ],
      ),
    );
  }
  return showSheet<V>(
    context: context,
    builder: (c) => SingleChildScrollView(
      padding: const EdgeInsets.fromLTRB(14, 4, 14, 14),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(title.toUpperCase(), style: T.label),
          const SizedBox(height: 12),
          CarWrap(
            gap: 8,
            children: [
              for (final (v, word, more) in items)
                Material(
                  color: v == now ? C.accent.withValues(alpha: 0.12) : C.bg.withValues(alpha: 0.72),
                  shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: BorderSide(color: v == now ? C.accent : C.line2)),
                  clipBehavior: Clip.antiAlias,
                  child: InkWell(
                    onTap: () => Navigator.pop(c, v),
                    child: Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 9),
                      child: Column(
                        mainAxisAlignment: MainAxisAlignment.center,
                        children: [
                          Text.rich(
                            TextSpan(
                              children: [
                                if (dots?.call(v) case final c?) WidgetSpan(alignment: PlaceholderAlignment.middle, child: Padding(padding: const EdgeInsets.only(right: 8), child: Dot(c, size: 8))),
                                TextSpan(text: word),
                              ],
                            ),
                            textAlign: TextAlign.center,
                            style: T.item.copyWith(color: v == now ? C.accent : null),
                          ),
                          if (more != null) ...[const SizedBox(height: 2), Text(more, textAlign: TextAlign.center, style: T.meta)],
                        ],
                      ),
                    ),
                  ),
                ),
            ],
          ),
        ],
      ),
    ),
  );
}

/// How tall a sheet that is a list may get: [part] of the screen, all of it on a car's ([showSheet]).
double sheetHeight(BuildContext context, double part) => MediaQuery.sizeOf(context).height * (CarSheet.of(context) ? 1 : part);

/// What [showSheet] puts over a page on a car's screen.
class CarSheet extends StatelessWidget {
  const CarSheet({super.key, required this.child, this.color});
  final Widget child;
  final Color? color;

  static bool of(BuildContext context) => context.findAncestorWidgetOfExactType<CarSheet>() != null;

  @override
  Widget build(BuildContext context) {
    final mq = MediaQuery.of(context), wide = (mq.size.width * 0.66).clamp(300.0, 479.0);
    return Row(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        // (the rest of this room is the page's: a touch there closes it)
        Expanded(
          child: Align(
            alignment: Alignment.topRight,
            child: SafeArea(
              child: Padding(
                padding: const EdgeInsets.all(10),
                child: Semantics(
                  button: true,
                  label: 'Close',
                  child: Material(
                    key: const ValueKey('car-sheet-close'),
                    color: C.panel,
                    shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: const BorderSide(color: C.line2)),
                    clipBehavior: Clip.antiAlias,
                    child: InkWell(
                      onTap: () => Navigator.of(context).maybePop(),
                      child: const SizedBox.square(dimension: 48, child: Icon(Ph.x, size: 24, color: C.text)),
                    ),
                  ),
                ),
              ),
            ),
          ),
        ),
        SizedBox(
          width: wide + mq.padding.right,
          child: DecoratedBox(
            decoration: const BoxDecoration(border: Border(left: BorderSide(color: C.line2))),
            child: Padding(
              padding: const EdgeInsets.only(left: 1),
              child: Material(
                color: color ?? C.panel,
                // told the room it has, above the keyboard when that is up: what is in it lays itself
                // out as on a phone this wide
                child: MediaQuery(
                  data: mq.copyWith(size: Size(wide, mq.size.height - mq.viewInsets.bottom), padding: mq.padding.copyWith(left: 0), viewInsets: EdgeInsets.zero),
                  child: Padding(padding: EdgeInsets.only(top: 8, bottom: mq.viewInsets.bottom), child: SafeArea(child: child)),
                ),
              ),
            ),
          ),
        ),
      ],
    );
  }
}

/// A step of a page that goes by steps ('STEP 1 OF 2  ·  PLACE') in a car's column: on one line.
Widget carStep(String step, Color color) => FittedBox(
  fit: BoxFit.scaleDown,
  alignment: Alignment.centerLeft,
  child: Text(step.replaceFirst('  ·  ', ' · '), maxLines: 1, softWrap: false, style: T.label.copyWith(letterSpacing: 0.4, color: color)),
);

/// A strip of actions ([ActionStrip]'s items) as keys in a car's column: the picture and the word of each
/// side by side, as many in a row as fit.
class CarKeys extends StatelessWidget {
  const CarKeys(this.items, {super.key});
  final List<(String, IconData, Color, VoidCallback?)> items;

  @override
  Widget build(BuildContext context) => CarWrap(
    children: [
      for (final (l, ic, c, f) in items)
        Opacity(
          opacity: f == null ? 0.45 : 1,
          child: Material(
            color: C.bg.withValues(alpha: 0.72),
            shape: RoundedRectangleBorder(
              borderRadius: BorderRadius.circular(3),
              side: BorderSide(color: c == C.text ? C.silkLine : c.withValues(alpha: 0.5)),
            ),
            clipBehavior: Clip.antiAlias,
            child: InkWell(
              onTap: f,
              child: Padding(
                padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 9),
                child: Row(
                  mainAxisAlignment: MainAxisAlignment.center,
                  children: [
                    Icon(ic, size: 18, color: c),
                    const SizedBox(width: 6),
                    Flexible(
                      child: FittedBox(
                        fit: BoxFit.scaleDown,
                        child: Text(l.toUpperCase(), maxLines: 1, softWrap: false, style: carKeyWord.copyWith(color: c)),
                      ),
                    ),
                  ],
                ),
              ),
            ),
          ),
        ),
    ],
  );
}

/// What a page runs, switched on and off in a car's column: its state with a dot in [color] over its name
/// ([what]), the switch at the right; the whole key switches it.
class CarSwitch extends StatelessWidget {
  const CarSwitch(this.what, {super.key, required this.state, required this.color, required this.on, required this.onChanged});
  final String what, state;
  final Color color;
  final bool on;
  final ValueChanged<bool>? onChanged;

  @override
  Widget build(BuildContext context) => Material(
    color: on ? color.withValues(alpha: 0.08) : C.bg.withValues(alpha: 0.72),
    shape: RoundedRectangleBorder(
      borderRadius: BorderRadius.circular(3),
      side: BorderSide(color: on ? color.withValues(alpha: 0.6) : C.silkLine),
    ),
    clipBehavior: Clip.antiAlias,
    child: InkWell(
      onTap: onChanged == null ? null : () => onChanged!(!on),
      child: Padding(
        padding: const EdgeInsets.fromLTRB(9, 3, 2, 3),
        child: Row(
          children: [
            Expanded(
              child: Column(
                mainAxisSize: MainAxisSize.min,
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Row(
                    children: [
                      Dot(color, size: 7),
                      const SizedBox(width: 5),
                      Flexible(child: FittedBox(fit: BoxFit.scaleDown, child: Text(state, maxLines: 1, softWrap: false, style: T.silk.copyWith(color: color)))),
                    ],
                  ),
                  const SizedBox(height: 2),
                  FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: Text(what, maxLines: 1, softWrap: false, style: carKeyWord.copyWith(color: C.text))),
                ],
              ),
            ),
            Switch(value: on, onChanged: onChanged, materialTapTargetSize: MaterialTapTargetSize.shrinkWrap),
          ],
        ),
      ),
    ),
  );
}

/// A status dot, flat: its bright colour says it (the user: no glow, ever; the live ones' halo
/// went in 0.2.322).
class Dot extends StatelessWidget {
  const Dot(this.color, {super.key, this.size = 8});
  final Color color;
  final double size;
  @override
  Widget build(BuildContext context) => Container(
    width: size,
    height: size,
    decoration: BoxDecoration(color: color, shape: BoxShape.circle),
  );
}

/// A label / value row for detail pages: the label printed in silk.
class KV extends StatelessWidget {
  const KV(this.k, this.v, {super.key, this.color = C.text, this.monoValue = false, this.icon});
  final String k;
  final String v;
  final Color color;
  final bool monoValue;

  /// Its icon; by default the one for its key (icons.dart).
  final IconData? icon;

  /// On a car's screen, where its letters are larger, a key that would run up to its value on one line is set a
  /// little smaller; one too long for that goes on in a second line, as everywhere.
  TextStyle _key(BuildContext context, double room) {
    if (!CarScreen.I.on) return T.silk;
    final style = DefaultTextStyle.of(context).style.merge(T.silk), size = T.silk.fontSize!;
    for (var by = 1.0; by > 0.84; by -= 0.04) {
      final st = by == 1 ? T.silk : T.silk.copyWith(fontSize: size * by);
      final p = TextPainter(text: TextSpan(text: k.toUpperCase(), style: style.merge(st)), textDirection: TextDirection.ltr, textScaler: MediaQuery.textScalerOf(context))..layout();
      final w = p.width;
      p.dispose();
      if (w <= room) return st;
    }
    return T.silk;
  }

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 11),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        SizedBox(
          width: 124,
          child: Padding(
            padding: const EdgeInsets.only(top: 2),
            child: Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                if (labelMark(k, 13, C.silk, icon: icon) case final i?) ...[i, const SizedBox(width: 6)],
                Flexible(child: Text(k.toUpperCase(), style: _key(context, labelMark(k, 13, C.silk, icon: icon) == null ? 116 : 97))),
              ],
            ),
          ),
        ),
        Expanded(
          child: SelectableText(
            v,
            style: monoValue
                ? TextStyle(fontFamily: mono, color: color, fontSize: 13, height: 1.4)
                : TextStyle(fontFamily: sans, color: color, fontSize: 14, height: 1.4),
          ),
        ),
      ],
    ),
  );
}

/// What a field asks for, all of it on its one line: smaller where the field is too narrow.
Widget wholeHint(String s) => Builder(
  builder: (c) => FittedBox(
    fit: BoxFit.scaleDown,
    alignment: Alignment.centerLeft,
    child: Text(s, maxLines: 1, softWrap: false, style: T.row.merge(Theme.of(c).inputDecorationTheme.hintStyle)),
  ),
);

/// [style], smaller ([least] at the most) where the longest word of [text] is wider than a line [width] wide
/// (the space between its letters stays as it is, so it is measured at each size, not worked out).
TextStyle wholeWords(String text, TextStyle style, double width, TextScaler scaler, {double least = 0.75}) {
  final size = style.fontSize;
  if (size == null) return style;
  bool fits(TextStyle st) {
    for (final word in text.split(' ')) {
      final p = TextPainter(text: TextSpan(text: word, style: st), textDirection: TextDirection.ltr, textScaler: scaler)..layout();
      final w = p.width;
      p.dispose();
      if (w > width) return false;
    }
    return true;
  }

  var k = 1.0;
  while (k > least && !fits(k == 1 ? style : style.copyWith(fontSize: size * k))) {
    k = math.max(least, k - 0.04);
  }
  return k == 1 ? style : style.copyWith(fontSize: size * k);
}

/// A name that breaks between its words, not inside one: on a car's screen, where its longest word is
/// wider than the line, all of it is set a little smaller ([wholeWords]).
class WholeWords extends StatelessWidget {
  const WholeWords(this.text, {super.key, required this.style, this.least = 0.75});
  final String text;
  final TextStyle style;
  final double least;

  @override
  Widget build(BuildContext context) {
    if (!CarScreen.I.on) return Text(text, style: style);
    return LayoutBuilder(
      builder: (context, box) =>
          Text(text, style: wholeWords(text, DefaultTextStyle.of(context).style.merge(style), box.maxWidth, MediaQuery.textScalerOf(context), least: least)),
    );
  }
}

/// A readout: a silk label over a big number.
class Stat extends StatelessWidget {
  const Stat(this.label, this.value, {super.key, this.color = C.text, this.icon, this.sub});
  final String label, value;
  final Color color;
  final IconData? icon;
  final String? sub;

  /// Wider than its cell: smaller, not cut.
  static Widget _whole(String s, TextStyle style) => FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: Text(s, maxLines: 1, softWrap: false, style: style));

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(14, 12, 10, 12),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      mainAxisSize: MainAxisSize.min,
      children: [
        _whole(label.toUpperCase(), T.silk),
        const SizedBox(height: 6),
        _whole(value, T.num.copyWith(color: color)),
        if (sub != null) _whole(sub!, T.meta.copyWith(fontSize: 11.5)),
      ],
    ),
  );
}

/// Signal bars colored by strength.
class RssiBar extends StatelessWidget {
  const RssiBar(this.rssi, {super.key});
  final int? rssi;
  @override
  Widget build(BuildContext context) {
    final r = rssi ?? -127;
    final n = r >= -60
        ? 4
        : r >= -72
        ? 3
        : r >= -84
        ? 2
        : r > -127
        ? 1
        : 0;
    final c = C.rssi(rssi);
    return Row(
      mainAxisSize: MainAxisSize.min,
      crossAxisAlignment: CrossAxisAlignment.end,
      children: [for (var i = 0; i < 4; i++) Container(width: 3, height: 4.0 + i * 2.5, margin: const EdgeInsets.only(left: 1.5), color: i < n ? c : C.silkLine)],
    );
  }
}

/// An empty or error state: icon, title, a line of help, an optional action.
class Empty extends StatelessWidget {
  const Empty(this.title, {super.key, this.body, this.icon = Ph.circlesThree, this.color = C.muted, this.action, this.art});
  final String title;
  final String? body;
  final IconData icon;
  final Color color;
  final Widget? action;
  final String? art; // a picture instead of the icon (SDR: the yagis)
  @override
  Widget build(BuildContext context) {
    final low = CarTyping.of(context); // (the keyboard has the other half of a car's screen)
    final says = Padding(
      padding: EdgeInsets.symmetric(horizontal: low ? 16 : 36, vertical: low ? 8 : 40),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          if (!low) ...[IconTile(icon, color, size: 56, art: art), const SizedBox(height: 14)],
          Text(title, textAlign: TextAlign.center, style: T.h2.copyWith(fontSize: 16)),
          if (body != null) ...[const SizedBox(height: 6), Text(body!, textAlign: TextAlign.center, style: T.meta.copyWith(fontSize: 13.5, height: 1.45))],
          if (action != null) ...[const SizedBox(height: 16), action!],
        ],
      ),
    );
    return Center(child: low ? SingleChildScrollView(primary: false, child: says) : says);
  }
}

/// A row of actions as one printed strip: icon over a silk label, cells split by rules. When the
/// labels do not all fit one row at their full width, the cells go on in more rows of equal cells
/// (eight on a phone: two rows of four), so no label is ever cut (the user, 2026-12-07, of the
/// map's drone card: "all cut off"). A label too long even for a whole row wraps.
class ActionStrip extends StatelessWidget {
  const ActionStrip(this.items, {super.key});
  final List<(String, IconData, Color, VoidCallback?)> items;

  static const _padH = 6.0;
  static TextStyle get _label => T.silk.copyWith(fontSize: 9.5, letterSpacing: 0.8);

  /// How many cells go in each row at [width]: as many as fit their longest label, balanced
  /// over the rows (eight that fit five go four and four).
  static int perRow(BuildContext context, List<String> labels, double width) {
    final n = labels.length;
    if (n == 0) return 0;
    final style = DefaultTextStyle.of(context).style.merge(_label);
    final scaler = MediaQuery.textScalerOf(context);
    var need = 0.0;
    for (final l in labels) {
      final tp = TextPainter(text: TextSpan(text: l.toUpperCase(), style: style), textDirection: TextDirection.ltr, textScaler: scaler, maxLines: 1)..layout();
      need = math.max(need, tp.width);
      tp.dispose();
    }
    final cell = need.ceilToDouble() + 1 + 2 * _padH + 1; // the label, its air, the rule
    if (!width.isFinite) return n;
    final fit = ((width - 2) / cell).floor().clamp(1, n); // inside the border
    final rows = (n / fit).ceil();
    return (n / rows).ceil();
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final n = items.length, car = CarScreen.I.on; // (a car's screen: pictures to be found at arm's length)
      if (n == 0) return const SizedBox.shrink();
      final per = perRow(context, [for (final it in items) it.$1], box.maxWidth);
      final rows = (n / per).ceil();
      return Container(
        decoration: BoxDecoration(
          color: C.bg.withValues(alpha: 0.72),
          borderRadius: BorderRadius.circular(3),
          border: Border.all(color: C.silkLine),
        ),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            for (var r = 0; r < rows; r++) ...[
              if (r > 0) Container(height: 1, color: C.silkLine),
              IntrinsicHeight(
                child: Row(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    for (var i = r * per; i < (r + 1) * per; i++) ...[
                      if (i > r * per) Container(width: 1, color: C.silkLine),
                      // the last row's empty cells keep the rows' cells lined up
                      Expanded(child: i < n ? _cell(items[i], car: car) : const SizedBox.shrink()),
                    ],
                  ],
                ),
              ),
            ],
          ],
        ),
      );
    },
  );

  Widget _cell((String, IconData, Color, VoidCallback?) it, {bool car = false}) {
    final (l, ic, c, f) = it;
    return InkWell(
      onTap: f,
      child: Padding(
        padding: const EdgeInsets.symmetric(vertical: 10, horizontal: _padH),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Icon(ic, size: car ? 26 : 19, color: f == null ? C.faint : c),
            const SizedBox(height: 5),
            Text(l.toUpperCase(), textAlign: TextAlign.center, style: _label.copyWith(color: c == C.text ? C.silk : c)),
          ],
        ),
      ),
    );
  }
}

/// Readouts in one printed row: number over a silk label, cells split by rules. The compact
/// way to show a handful of counts (the feed's overview, the drones' KPIs).
class ReadoutStrip extends StatelessWidget {
  const ReadoutStrip(this.items, {super.key, this.footer, this.margin = const EdgeInsets.fromLTRB(16, 4, 16, 0), this.compact = false});
  final List<(String, String, Color)> items;
  final Widget? footer;
  final EdgeInsets margin;
  /// Smaller figures and less air: the feed's strip, so the mode tabs above it have the room.
  final bool compact;
  @override
  Widget build(BuildContext context) => CarSide.of(context) ? _grid() : _strip();

  /// In the column beside a list on a car's screen: two or three figures across.
  Widget _grid() {
    final across = items.length < 5 ? 2 : 3, rows = (items.length / across).ceil();
    // (two words one under the other: no caption smaller than the next)
    Widget cell((String, String, Color) it) => Padding(
      padding: const EdgeInsets.symmetric(horizontal: 5, vertical: 6),
      child: Column(
        children: [
          FittedBox(fit: BoxFit.scaleDown, child: Text(it.$2, maxLines: 1, style: T.num.copyWith(fontSize: 18, letterSpacing: -0.3, color: it.$3))),
          const SizedBox(height: 1),
          FittedBox(
            fit: BoxFit.scaleDown,
            child: Text(it.$1.toUpperCase().replaceFirst(' ', '\n'), textAlign: TextAlign.center, softWrap: false, style: T.silk.copyWith(letterSpacing: 0, height: 1.1)),
          ),
        ],
      ),
    );
    return Panel(
      margin: EdgeInsets.zero,
      padding: EdgeInsets.zero,
      child: Column(
        children: [
          for (var r = 0; r < rows; r++) ...[
            if (r > 0) Container(height: 1, color: C.silkLine),
            IntrinsicHeight(
              child: Row(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  for (var i = r * across; i < (r + 1) * across; i++) ...[
                    if (i > r * across) Container(width: 1, color: C.silkLine),
                    Expanded(child: i < items.length ? cell(items[i]) : const SizedBox.shrink()),
                  ],
                ],
              ),
            ),
          ],
          if (footer != null) ...[Container(height: 1, color: C.silkLine), footer!],
        ],
      ),
    );
  }

  Widget _strip() => Panel(
    margin: margin,
    padding: EdgeInsets.zero,
    child: Column(
      children: [
        Row(
          children: [
            for (final (i, (k, v, c)) in items.indexed) ...[
              if (i > 0) Container(width: 1, height: compact ? 22 : 30, color: C.silkLine),
              Expanded(
                child: Padding(
                  // room at the sides: a long figure (MACS in the thousands) shrinks to fit
                  // inside its cell instead of running into the panel edge
                  padding: EdgeInsets.symmetric(vertical: compact ? 4 : 8, horizontal: compact ? 4 : 6),
                  child: Column(
                    children: [
                      FittedBox(
                        fit: BoxFit.scaleDown,
                        child: Text(v, maxLines: 1, style: T.num.copyWith(fontSize: compact ? 13.5 : 16, color: c)),
                      ),
                      SizedBox(height: compact ? 1 : 2),
                      // (a caption too long for a narrow screen shrinks, as its figure does)
                      FittedBox(
                        fit: BoxFit.scaleDown,
                        child: Text(k.toUpperCase(), maxLines: 1, softWrap: false, style: T.silk.copyWith(fontSize: compact ? 7.5 : 8.5, letterSpacing: compact ? 0.6 : 0.8)),
                      ),
                    ],
                  ),
                ),
              ),
            ],
          ],
        ),
        if (footer != null) ...[Container(height: 1, color: C.silkLine), footer!],
      ],
    ),
  );
}
