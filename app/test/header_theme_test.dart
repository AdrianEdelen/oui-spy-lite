// The header's art wears the theme (header_ink.dart): the moon, the rings, the mountains, the
// strip naming the live connections and the title, in every one of the Recon's twelve themes; a
// theme picked while the app runs (or followed from the Recon) repaints it at once. The tones are
// checked from the theme's two colours, and the moon and the strip pixel by pixel as drawn.
// HEADER_SHOT_DIR=<dir> writes the pictures: each theme's header on a phone (not connected, an
// OUI SPY live, a Recon live) and in a desktop window, and a sheet of all twelve for each.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/header_ink.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';

final _dir = Platform.environment['HEADER_SHOT_DIR'];
final _shot = GlobalKey();

Future<void> _fonts() async {
  final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

/// The header in theme [i], with [board] live on Bluetooth ('recon' or 'ouispy'), or nothing up.
Future<Model> _frame(WidgetTester t, int i, {String? board}) async {
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  if (board != null) {
    m.conn('ble')
      ..device = board
      ..link = Link.up;
  }
  applyReconTheme(i);
  await t.pumpWidget(const SizedBox()); // a fresh frame: its header listens to this model
  await t.pumpWidget(
    MaterialApp(
      theme: buildTheme(),
      home: Scaffold(
        backgroundColor: C.bg,
        body: RepaintBoundary(
          key: _shot,
          child: ColoredBox(
            color: C.bg,
            child: ReconFrame(pulse: const AlwaysStoppedAnimation(0), body: const SizedBox()),
          ),
        ),
      ),
    ),
  );
  await t.runAsync(() async {
    for (final e in find.byType(Image).evaluate()) {
      await precacheImage((e.widget as Image).image, e);
    }
  });
  await _settle(t);
  return m;
}

Future<void> _settle(WidgetTester t) async {
  for (var k = 0; k < 6; k++) {
    await t.pump(const Duration(milliseconds: 100)); // the mountains fade (400 ms)
  }
}

/// The frame as a picture, [h] logical px of it from the top (all of it without).
Future<ui.Image> _grab(WidgetTester t, double ratio, [double? h]) async {
  late ui.Image img;
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final full = await b.toImage(pixelRatio: ratio);
    if (h == null) {
      img = full;
      return;
    }
    final rec = ui.PictureRecorder();
    final w = full.width.toDouble(), hh = (h * ratio).roundToDouble();
    Canvas(rec).drawImageRect(full, Rect.fromLTWH(0, 0, w, hh), Rect.fromLTWH(0, 0, w, hh), Paint());
    img = await rec.endRecording().toImage(w.toInt(), hh.toInt());
  });
  return img;
}

/// The colour of [img] at logical [p] (drawn at [ratio]).
Future<Color> _at(WidgetTester t, ui.Image img, Offset p, double ratio) async {
  late Color c;
  await t.runAsync(() async {
    final d = (await img.toByteData(format: ui.ImageByteFormat.rawRgba))!;
    final i = ((p.dy * ratio).floor() * img.width + (p.dx * ratio).floor()) * 4;
    c = Color.fromARGB(d.getUint8(i + 3), d.getUint8(i), d.getUint8(i + 1), d.getUint8(i + 2));
  });
  return c;
}

/// [tones] at [stops] where the gradient is [f] of the way along, as the gradient draws it.
Color _along(List<Color> tones, List<double> stops, double f) {
  if (f <= stops.first) return tones.first;
  for (var k = 1; k < stops.length; k++) {
    if (f <= stops[k]) return Color.lerp(tones[k - 1], tones[k], (f - stops[k - 1]) / (stops[k] - stops[k - 1]))!;
  }
  return tones.last;
}

/// The moon's tone at [p] (its own fraction across and down), from [HeaderInk.moonShader].
Color _moonAt(Offset p, {required bool live}) {
  const centre = Offset(0.5 - 0.38 * 0.5, 0.5 - 0.44 * 0.5);
  return _along(HeaderInk.moon(live: live), HeaderInk.moonStops, (p - centre).distance / 0.9);
}

/// Within [tol] of [want] in each channel.
Matcher _near(Color want, {int tol = 6}) => predicate<Color>((c) {
  int ch(Color x, double Function(Color) f) => (f(x) * 255).round();
  final d = [(Color x) => x.r, (Color x) => x.g, (Color x) => x.b].map((f) => (ch(c, f) - ch(want, f)).abs());
  return d.every((v) => v <= tol);
}, 'within $tol of ${want.toARGB32().toRadixString(16)}');

double _luminance(Color c) {
  double ch(double v) => v <= 0.04045 ? v / 12.92 : math.pow((v + 0.055) / 1.055, 2.4).toDouble();
  return 0.2126 * ch(c.r) + 0.7152 * ch(c.g) + 0.0722 * ch(c.b);
}

double _contrast(Color a, Color b) {
  final x = _luminance(a), y = _luminance(b);
  return (math.max(x, y) + 0.05) / (math.min(x, y) + 0.05);
}

/// Points well inside the moon's solid silk (its own fraction across and down), away from its seas.
const _moonSolid = [Offset(0.75, 0.55), Offset(0.85, 0.5), Offset(0.7, 0.72)];

Future<void> _png(WidgetTester t, ui.Image img, String name) => t.runAsync(() async {
  final png = await img.toByteData(format: ui.ImageByteFormat.png);
  Directory(_dir!).createSync(recursive: true);
  File('$_dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
});

/// Rows of pictures, each row under its theme's name, the columns under [heads].
Future<void> _sheet(WidgetTester t, List<List<ui.Image>> rows, String name, List<String> heads, {double scale = 0.5}) async {
  const gap = 20.0, band = 40.0, top = 48.0;
  final widths = [for (final img in rows.first) img.width * scale];
  final h = rows.first.first.height * scale;
  final size = Size(widths.fold(gap, (a, w) => a + w + gap), top + rows.length * (band + h + gap) + gap);
  final rec = ui.PictureRecorder();
  final c = Canvas(rec)..drawRect(Offset.zero & size, Paint()..color = const Color(0xFF000000));
  void text(String s, Offset at, Color color, double size) {
    final p = TextPainter(
      text: TextSpan(
        text: s,
        style: TextStyle(fontFamily: mono, fontSize: size, fontWeight: FontWeight.w700, letterSpacing: 2, color: color),
      ),
      textDirection: TextDirection.ltr,
    )..layout();
    p.paint(c, at);
    p.dispose();
  }

  var x = gap;
  for (final (k, head) in heads.indexed) {
    text(head, Offset(x, 18), const Color(0xFF8C939C), 16);
    x += widths[k] + gap;
  }
  for (final (r, row) in rows.indexed) {
    final th = reconThemes[r];
    final y = top + gap + r * (band + h + gap);
    text(th.name, Offset(gap, y + 6), th.title, 18);
    var x = gap;
    for (final img in row) {
      c.drawRect(Rect.fromLTWH(x, y + band - 6, img.width * scale, 2), Paint()..color = th.accent);
      c.drawImageRect(
        img,
        Rect.fromLTWH(0, 0, img.width.toDouble(), img.height.toDouble()),
        Rect.fromLTWH(x, y + band, img.width * scale, h),
        Paint()..filterQuality = FilterQuality.medium,
      );
      x += img.width * scale + gap;
    }
  }
  final pic = rec.endRecording();
  await t.runAsync(() async {
    final img = await pic.toImage(size.width.ceil(), size.height.ceil());
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    File('$_dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);
  tearDown(() => applyReconTheme(0));

  test('every theme\'s tones come from its two colours; the strip\'s names read on it; the moon not live is grey', () {
    for (var i = 0; i < reconThemes.length; i++) {
      applyReconTheme(i);
      final th = reconThemes[i].name, a = C.accent, ti = C.title;
      // the live moon: the title colour's light on its face, the accent round its limb
      final moon = HeaderInk.moon(live: true);
      expect(moon.first, HeaderInk.lit(ti, 0.6), reason: th);
      expect(moon, contains(a), reason: th);
      expect(_luminance(moon.first), greaterThan(_luminance(moon.last)), reason: '$th: lit on its face, darker at its limb');
      // not live: grey, whatever the theme (a breath of its title colour at most)
      for (final c in HeaderInk.moon(live: false)) {
        final ch = [c.r, c.g, c.b];
        expect(ch.reduce(math.max) - ch.reduce(math.min), lessThan(0.12), reason: '$th: the moon not live is grey');
      }
      // the rings and the mountains: brightest at the moon in the title colour into the accent, at the art's opacity
      final rings = HeaderInk.rings(), mtns = HeaderInk.mountains();
      expect(rings.first, HeaderInk.mix(ti, a, 0.35).withValues(alpha: HeaderInk.ringAlpha), reason: th);
      expect(rings.every((c) => c.a == HeaderInk.ringAlpha), isTrue, reason: th);
      expect(_luminance(rings.last), lessThan(_luminance(a)), reason: '$th: the rings darker out to the edges');
      expect(mtns, contains(ti.withValues(alpha: HeaderInk.mtnAlpha)), reason: th);
      expect(mtns, contains(a.withValues(alpha: HeaderInk.mtnAlpha)), reason: th);
      expect(_luminance(mtns.last), lessThan(_luminance(a)), reason: '$th: the mountains darker at their foot');
      // the strip: the accent at its middle, its names readable over every tone of it (WCAG AA)
      final strip = HeaderInk.strip();
      expect(strip.colors[1], a, reason: th);
      for (final c in strip.colors) {
        expect(_contrast(HeaderInk.stripInk, c), greaterThanOrEqualTo(4.5), reason: '$th: the strip\'s names on ${c.toARGB32().toRadixString(16)}');
      }
      // the title's parts: their own colour through the middle, lit along the top
      for (final c in [ti, a]) {
        final l = HeaderInk.letters(c).colors;
        expect([l[1], l[2]], [c, c], reason: th);
        expect(_luminance(l.first), greaterThan(_luminance(c)), reason: th);
      }
    }
  });

  testWidgets('the title: OUI SPY in the title colour, RECON in the accent, each its own side', (t) async {
    t.view.physicalSize = const Size(824, 600);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await _frame(t, reconThemeIndex('SYNTH'), board: 'recon');
    final title = find.byType(TitleArt);
    final masks = find.descendant(of: title, matching: find.byType(ShaderMask));
    expect(masks, findsNWidgets(2));
    final clips = t.widgetList<ClipRect>(find.descendant(of: title, matching: find.byType(ClipRect))).toList();
    expect(clips, hasLength(2));
    const size = Size(330, 41);
    final sides = [for (final c in clips) c.clipper!.getClip(size)];
    expect(sides[0].left, 0);
    expect(sides[0].right, closeTo(size.width * TitleArt.split, 0.01));
    expect(sides[1].left, closeTo(size.width * TitleArt.split, 0.01));
    expect(sides[1].right, size.width);
    expect(find.bySemanticsLabel('OUI-SPY Recon'), findsOneWidget);
    await t.pump(const Duration(seconds: 5)); // the model's change timers run out
  });

  testWidgets('a short desktop window\'s bar: the live connections in the accent', (t) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    try {
      t.view.physicalSize = const Size(1600, 600);
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      await _frame(t, reconThemeIndex('NEON'), board: 'recon');
      expect(pocketScreen(t.element(find.byType(ReconFrame))), isTrue);
      final names = t.widget<Text>(find.text('OUI-SPY RECON · BLUETOOTH'));
      expect(names.style!.color, C.accent);
      expect(names.style!.color, isNot(const Color(0xFFA3FFC4))); // not the old fixed green
      await t.pump(const Duration(seconds: 5));
    } finally {
      debugDefaultTargetPlatformOverride = null;
    }
  });

  testWidgets('every theme on the header as drawn: the moon and the strip in its colours, a pick repainting them at once', (t) async {
    t.view.physicalSize = const Size(824, 600);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    final m = await _frame(t, 0, board: 'recon');
    final strip = find.ancestor(of: find.text('OUI-SPY RECON · BLUETOOTH'), matching: find.byType(Container)).first;
    for (var i = 0; i < reconThemes.length; i++) {
      // picked while the app runs (Settings > Theme, or followed from the Recon): no new page
      pickReconTheme(i);
      await t.pump();
      final th = reconThemes[i].name;
      final img = await _grab(t, 2);
      final moon = t.getRect(find.byType(Moon));
      for (final p in _moonSolid) {
        final at = moon.topLeft + Offset(p.dx * moon.width, p.dy * moon.height);
        expect(await _at(t, img, at, 2), _near(_moonAt(p, live: true)), reason: '$th: the moon at $p');
      }
      // the strip's middle, in its padding (no letter there): the accent
      final s = t.getRect(strip);
      expect(await _at(t, img, Offset(s.left + 3, s.center.dy), 2), _near(C.accent, tol: 10), reason: '$th: the strip');
    }
    // nothing live: the moon goes grey, in the theme last picked too
    m.conn('ble').link = Link.off;
    await _settle(t);
    final img = await _grab(t, 2);
    final moon = t.getRect(find.byType(Moon));
    for (final p in _moonSolid) {
      final at = moon.topLeft + Offset(p.dx * moon.width, p.dy * moon.height);
      expect(await _at(t, img, at, 2), _near(_moonAt(p, live: false)), reason: 'not live: the moon at $p');
    }
    await t.pump(const Duration(seconds: 5));
  });

  testWidgets('pictures: each theme\'s header on a phone and a desktop', (t) async {
    if (_dir == null) return;
    // a phone 412 wide, its status bar 30 high over the art
    t.view.physicalSize = const Size(1236, 600);
    t.view.devicePixelRatio = 3;
    t.view.padding = const FakeViewPadding(top: 90);
    addTearDown(t.view.reset);
    final phone = <List<ui.Image>>[];
    for (var i = 0; i < reconThemes.length; i++) {
      final row = <ui.Image>[];
      for (final (board, name) in [(null, 'idle'), ('ouispy', 'ouispy'), ('recon', 'recon')]) {
        await _frame(t, i, board: board);
        final img = await _grab(t, 3, 152);
        await _png(t, img, 'phone-${reconThemes[i].name.toLowerCase()}-$name');
        row.add(img);
      }
      phone.add(row);
      await t.pump(const Duration(seconds: 5)); // the model's change timers run out
    }
    await _sheet(t, phone, 'header-phone-sheet', ['NOT CONNECTED', 'AN OUI SPY LIVE', 'A RECON LIVE'], scale: 0.4);
    t.view.reset();
    // a desktop window, 1440 wide
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    try {
      t.view.physicalSize = const Size(2880, 1000);
      t.view.devicePixelRatio = 2;
      final desk = <List<ui.Image>>[];
      for (var i = 0; i < reconThemes.length; i++) {
        await _frame(t, i, board: 'recon');
        final img = await _grab(t, 2, 84);
        await _png(t, img, 'desktop-${reconThemes[i].name.toLowerCase()}-recon');
        desk.add([img]);
        await t.pump(const Duration(seconds: 5));
      }
      await _sheet(t, desk, 'header-desktop-sheet', ['A DESKTOP WINDOW 1440 WIDE, A RECON LIVE']);
    } finally {
      debugDefaultTargetPlatformOverride = null;
    }
  });
}
