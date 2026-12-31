// The app wears the Recon's screen themes (the user: "we want themes in the app that match all
// recon color themes too. so the app has the color themes as well"): the Recon's twelve, by its
// names, in its order, each in its two colours. As on the Recon the accent draws the lines and
// what is lit and the title colour the names; everything else keeps its own colour (white data,
// the alert red, a detection's hot pink, a map's marks). Picked in Settings > Theme, in place,
// kept across a restart, and put on the whole app at once, each screen staying where it is.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:ouispy_mesh/views/theme_picker.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// The Recon's own table of its themes: the firmware's, in this repository.
final _fw = File('../firmware/oui-spy-recon-blue/lib/recon_shell/src/ui_theme.cpp');

/// The app's own fonts, so a name's width is the phone's.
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

/// WCAG's contrast ratio of two colours: text reads at 4.5 and over.
double _contrast(Color a, Color b) {
  final x = a.computeLuminance(), y = b.computeLuminance();
  return (math.max(x, y) + 0.05) / (math.min(x, y) + 0.05);
}

/// The colour a Text is drawn in.
Color? _ink(WidgetTester t, Finder text) => t.widget<RichText>(find.descendant(of: text, matching: find.byType(RichText)).first).text.style?.color;

/// The app as it starts: its settings read (a pick saves them), RECON on.
Future<Settings> _app(WidgetTester t) async {
  late Settings s;
  await t.runAsync(() async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
  });
  applyReconTheme(reconThemeIndex(s.theme));
  addTearDown(() => applyReconTheme(0));
  return s;
}

void _phone(WidgetTester t) {
  t.view.physicalSize = const Size(824, 1830);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
}

Future<void> _settle(WidgetTester t) async {
  for (var i = 0; i < 8; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

/// A page with what a theme must leave as it is: what is typed, and a scroll.
class _Notes extends StatefulWidget {
  const _Notes();
  @override
  State<_Notes> createState() => _NotesState();
}

class _NotesState extends State<_Notes> {
  final typed = TextEditingController();
  final scroll = ScrollController();
  @override
  void dispose() {
    typed.dispose();
    scroll.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Column(
    children: [
      Padding(padding: const EdgeInsets.all(16), child: TextField(key: const ValueKey('notes'), controller: typed)),
      Btn('Save', icon: Ph.floppyDisk, onTap: () {}),
      Expanded(
        child: ListView(
          controller: scroll,
          children: [for (var i = 0; i < 40; i++) Tile(title: 'Row $i', onTap: () {})],
        ),
      ),
    ],
  );
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);

  test('the themes are the Recon\'s: its names in its order, its two colours each (ui_theme.cpp k_themes)', () {
    final src = _fw.readAsStringSync();
    final table = RegExp(r'k_themes\[UI_THEMES\]\s*=\s*\{(.*?)\n\};', dotAll: true).firstMatch(src)!.group(1)!;
    final row = RegExp(r'\{\s*"(\w+)",\s*\{\s*(\d+),\s*(\d+),\s*(\d+)\s*\},\s*\{\s*(\d+),\s*(\d+),\s*(\d+)\s*\}\s*\}');
    Color rgb(RegExpMatch r, int at) => Color.fromARGB(255, int.parse(r[at]!), int.parse(r[at + 1]!), int.parse(r[at + 2]!));
    final recon = [for (final r in row.allMatches(table)) (r[1]!, rgb(r, 2), rgb(r, 5))];
    expect(recon, hasLength(12));
    expect([for (final th in reconThemes) th.name], [for (final r in recon) r.$1]);
    for (final (i, (name, accent, title)) in recon.indexed) {
      expect(reconThemes[i].accent.toARGB32(), accent.toARGB32(), reason: '$name: its lines');
      expect(reconThemes[i].title.toARGB32(), title.toARGB32(), reason: '$name: its names');
    }
  }, skip: _fw.existsSync() ? false : 'no firmware beside the app here');

  test('RECON, the first, is the app\'s own look and the default: the teal it always had, white names', () {
    expect(reconThemes.first.name, 'RECON');
    expect(reconThemes.first.accent, C.teal);
    expect(reconThemes.first.title, C.text);
    expect(reconTheme.value, 0);
    expect(C.accent, C.teal);
    expect(C.title, C.text);
    expect(T.title.color, C.text);
    expect(T.item, T.row, reason: 'a menu row\'s label in RECON is the row it always was');
  });

  test('a theme is found by its name in any case; a name it does not know is RECON; so is a place out of range', () {
    expect(reconThemeIndex('NEON'), 1);
    expect(reconThemeIndex('blacklight'), 11);
    expect(reconThemeIndex(' Synth '), 2);
    expect(reconThemeIndex('VAPOR'), 0);
    expect(reconThemeIndex(''), 0);
    addTearDown(() => applyReconTheme(0));
    applyReconTheme(12);
    expect(reconTheme.value, 0);
    expect(C.accent, C.teal);
    applyReconTheme(-1);
    expect(reconTheme.value, 0);
  });

  test('every theme reads on the app\'s grounds: its lines and names on each panel and lit, the near black on its filled button', () {
    const grounds = {'ground': C.bg, 'panel': C.panel, 'raised panel': C.panel2};
    for (final th in reconThemes) {
      for (final MapEntry(key: where, value: g) in grounds.entries) {
        expect(_contrast(th.accent, g), greaterThanOrEqualTo(4.5), reason: '${th.name}: its accent on the $where');
        expect(_contrast(th.title, g), greaterThanOrEqualTo(4.5), reason: '${th.name}: its names on the $where');
        // lit (an "on" chip, a chosen segment, a tonal button): a tenth of the accent under it
        final lit = Color.alphaBlend(th.accent.withValues(alpha: 0.1), g);
        expect(_contrast(th.accent, lit), greaterThanOrEqualTo(4.5), reason: '${th.name}: lit on the $where');
        expect(_contrast(C.text, lit), greaterThanOrEqualTo(4.5), reason: '${th.name}: white on lit $where');
      }
      // a filled button's label, a switch's thumb, a badge's count: the ground's near black on the accent
      expect(_contrast(C.bg, th.accent), greaterThanOrEqualTo(4.5), reason: '${th.name}: its filled button');
    }
  });

  test('Settings keeps the theme: RECON at first, the one picked after a restart', () async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final s = Settings();
    await s.load();
    expect(s.theme, 'RECON');
    s.theme = 'SYNTH';
    await s.save();
    final again = Settings();
    await again.load();
    expect(again.theme, 'SYNTH');
    expect(reconThemeIndex(again.theme), 2);
  });

  testWidgets('the picker: all twelve by the Recon\'s names in their colours, the one in use lit, a tap picks; '
      'nothing cut short or run over on a small phone, a phone, a desktop, or in large text', (t) async {
    final sem = t.ensureSemantics();
    addTearDown(t.view.reset);
    for (final (width, scale, picked) in [(320.0, 1.0, 0), (412.0, 1.0, 3), (412.0, 2.0, 11), (760.0, 1.0, 5), (1100.0, 1.6, 7)]) {
      final at = '$width wide, text x$scale';
      int? got;
      t.view.physicalSize = Size(width * 2, 3600);
      t.view.devicePixelRatio = 2;
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: Builder(
            builder: (context) => MediaQuery(
              data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(scale)),
              child: Scaffold(
                body: SingleChildScrollView(
                  padding: const EdgeInsets.all(16),
                  child: ThemePicker(picked: picked, onPick: (i) => got = i),
                ),
              ),
            ),
          ),
        ),
      );
      expect(t.takeException(), isNull, reason: at);
      final box = t.getRect(find.byType(ThemePicker));
      for (final (i, th) in reconThemes.indexed) {
        final cell = find.byKey(ValueKey('theme-${th.name}'));
        expect(cell, findsOneWidget, reason: '${th.name}, $at');
        final r = t.getRect(cell);
        expect(r.left >= box.left - 0.01 && r.right <= box.right + 0.01, isTrue, reason: '${th.name} runs past the edge, $at');
        final name = find.descendant(of: cell, matching: find.text(th.name));
        expect(_ink(t, name), th.title, reason: '${th.name}: its name in its title colour');
        final p = t.renderObject<RenderParagraph>(find.descendant(of: name, matching: find.byType(RichText)));
        expect(p.getMaxIntrinsicWidth(double.infinity) <= p.size.width + 0.01, isTrue, reason: '${th.name} broken over two lines, $at');
        expect(t.widget<Container>(find.byKey(ValueKey('theme-${th.name}-accent'))).color, th.accent, reason: '${th.name}: its rule in its accent');
        final m = t.widget<Material>(cell);
        expect(m.color, i == picked ? th.accent.withValues(alpha: 0.1) : C.bg.withValues(alpha: 0.72), reason: '${th.name}: lit only when in use, $at');
        expect(t.getSemantics(cell), isSemantics(label: 'Theme ${th.name}', isButton: true, isSelected: i == picked, hasTapAction: true), reason: at);
      }
      // same size cells, rows of the same count but the last
      final rows = <double, int>{};
      for (final th in reconThemes) {
        final r = t.getRect(find.byKey(ValueKey('theme-${th.name}')));
        rows[r.top] = (rows[r.top] ?? 0) + 1;
      }
      final per = rows.values.first;
      expect(rows.values.take(rows.length - 1).every((n) => n == per) && rows.values.last <= per, isTrue, reason: 'rows $rows, $at');
      await t.tap(find.byKey(const ValueKey('theme-NEON')));
      expect(got, 1, reason: at);
    }
    // a phone at the normal size: three across; a desktop: six across
    t.view.physicalSize = const Size(824, 3600);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: Padding(padding: const EdgeInsets.all(28), child: ThemePicker(picked: 0, onPick: (_) {})))));
    expect(t.getRect(find.byKey(const ValueKey('theme-SYNTH'))).top, t.getRect(find.byKey(const ValueKey('theme-RECON'))).top);
    t.view.physicalSize = const Size(2400, 3600);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: Padding(padding: const EdgeInsets.all(28), child: ThemePicker(picked: 0, onPick: (_) {})))));
    expect(t.getRect(find.byKey(const ValueKey('theme-ICE'))).top, t.getRect(find.byKey(const ValueKey('theme-RECON'))).top, reason: 'six to a row');
    expect(t.getRect(find.byKey(const ValueKey('theme-PLASMA'))).top, greaterThan(t.getRect(find.byKey(const ValueKey('theme-RECON'))).top), reason: 'the seventh on the next');
    sem.dispose();
  });

  testWidgets('in RECON, NEON, SYNTH and BLACKLIGHT: lines and what is lit in the accent, names in the title colour; '
      'data, alerts and what says what something is in their own colours', (t) async {
    _phone(t);
    addTearDown(() => applyReconTheme(0));
    for (final name in ['RECON', 'NEON', 'SYNTH', 'BLACKLIGHT']) {
      final th = reconThemes[reconThemeIndex(name)];
      applyReconTheme(reconThemeIndex(name));
      // in the app's own root, as the app draws it
      await t.pumpWidget(
        OuiSpyApp(
          home: Scaffold(
            body: ListView(
              children: [
                Text('Settings', style: T.title),
                Text('Nearby', style: T.h2),
                Group(
                  title: 'Alerts',
                  children: [
                    Tile(icon: Ph.bell, color: C.accent, title: 'Notifications', onTap: () {}),
                    const Padding(padding: EdgeInsets.all(16), child: Text('Back porch', style: T.row)),
                    const ListTile(title: Text('Rename')),
                  ],
                ),
                Wrap(
                  children: [
                    Btn('Connect', icon: Ph.plug, onTap: () {}),
                    Btn('Start', kind: BtnKind.filled, onTap: () {}),
                    Chip2('Live', on: true, onTap: () {}),
                    Chip2('All', onTap: () {}),
                    Chip2('Hits', on: true, color: C.red, onTap: () {}),
                  ],
                ),
                Seg<int>(items: const [(0, 'One'), (1, 'Two')], value: 0, onChanged: (_) {}),
                Switch(value: true, onChanged: (_) {}),
                const Text('Hostile drone', style: TextStyle(color: C.red)),
                const Tag('location', color: C.hot),
                const Text('-61 dBm', style: T.num),
              ],
            ),
          ),
        ),
      );
      // a sheet's choice fades to its new colour as Material's list rows do (a fifth of a second)
      await t.pump(const Duration(milliseconds: 300));
      expect(t.takeException(), isNull, reason: name);
      final ctx = t.element(find.byType(ListView));
      // the lines and what is lit
      expect(Theme.of(ctx).colorScheme.primary, th.accent, reason: name);
      expect(Theme.of(ctx).switchTheme.trackColor!.resolve({WidgetState.selected}), th.accent, reason: '$name: a switch that is on');
      expect(_ink(t, find.text('Connect')), th.accent, reason: '$name: a button');
      expect(_ink(t, find.text('LIVE')), th.accent, reason: '$name: a chip that is on');
      expect(_ink(t, find.text('ONE')), th.accent, reason: '$name: the chosen segment');
      expect(t.widget<Icon>(find.byIcon(Ph.bell)).color, th.accent, reason: '$name: a lit icon');
      final filled = t.widget<Material>(find.ancestor(of: find.text('Start'), matching: find.byType(Material)).first);
      expect(filled.color, th.accent, reason: '$name: a filled button');
      expect(_ink(t, find.text('Start')), C.bg, reason: '$name: its label');
      // the names
      expect(_ink(t, find.text('Settings')), th.title, reason: '$name: a heading');
      expect(_ink(t, find.text('Nearby')), th.title, reason: '$name: a heading');
      expect(_ink(t, find.text('Notifications')), th.title, reason: '$name: a menu row\'s label');
      expect(_ink(t, find.text('Rename')), th.title, reason: '$name: a sheet\'s choice');
      // what keeps its colour
      expect(_ink(t, find.text('Back porch')), C.text, reason: '$name: data');
      expect(_ink(t, find.text('-61 dBm')), C.text, reason: '$name: a number');
      expect(_ink(t, find.text('ALL')), C.soft, reason: '$name: a chip that is off');
      expect(_ink(t, find.text('TWO')), C.silk, reason: '$name: a segment not chosen');
      expect(_ink(t, find.text('ALERTS')), C.silk, reason: '$name: a group\'s printed head');
      expect(_ink(t, find.text('HITS')), C.red, reason: '$name: a chip in its own colour');
      expect(_ink(t, find.text('Hostile drone')), C.red, reason: '$name: an alert');
      expect(_ink(t, find.text('LOCATION')), C.hot, reason: '$name: a detection\'s location');
    }
  });

  testWidgets('Settings > Theme: a tap puts it on the page at once and keeps it; the page stays where it was', (t) async {
    _phone(t);
    final s = await _app(t);
    await t.pumpWidget(const OuiSpyApp(home: SettingsView()));
    await _settle(t);
    final list = find.descendant(of: find.byType(SettingsView), matching: find.byWidgetPredicate((w) => w is Scrollable && w.axisDirection == AxisDirection.down)).first;
    // the group in place in Settings, no menu to open: its head at the top, the twelve under it
    await t.scrollUntilVisible(find.text('THEME'), 300, scrollable: list);
    await t.pump();
    expect(find.text('THEME').hitTestable(), findsOneWidget);
    for (final th in reconThemes) {
      expect(find.byKey(ValueKey('theme-${th.name}')).hitTestable(), findsOneWidget, reason: '${th.name} on screen');
    }
    final scroll = t.state<ScrollableState>(list);
    final at = scroll.position.pixels;
    expect(at, greaterThan(0));
    final update = find.ancestor(of: find.text('Check for update'), matching: find.byType(Tile));
    for (final name in ['NEON', 'SYNTH', 'BLACKLIGHT', 'ICE', 'RECON']) {
      final th = reconThemes[reconThemeIndex(name)];
      await t.tap(find.byKey(ValueKey('theme-$name')));
      await t.pump();
      expect(reconTheme.value, reconThemeIndex(name));
      expect(s.theme, name, reason: 'kept for the next launch');
      expect(C.accent, th.accent);
      // the page drawn in it at once, where it was
      expect(identical(t.state<ScrollableState>(list), scroll), isTrue, reason: '$name: the same page');
      expect(scroll.position.pixels, at, reason: '$name: where it was');
      expect(Theme.of(t.element(update)).colorScheme.primary, th.accent, reason: name);
      expect(_ink(t, find.text('Check for update')), th.title, reason: '$name: a row\'s label');
      expect(t.widget<Icon>(find.descendant(of: update, matching: find.byType(Icon)).first).color, th.accent, reason: '$name: its icon');
      expect(t.widget<Material>(find.byKey(ValueKey('theme-$name'))).color, th.accent.withValues(alpha: 0.1), reason: '$name: lit as the one in use');
      expect(_ink(t, find.textContaining('As on the Recon')), C.muted, reason: '$name: a note keeps its grey');
      expect(t.takeException(), isNull, reason: name);
    }
    // Follow the Recon, under the twelve: on at first; its switch turns it off and on again
    final follow = find.ancestor(of: find.text('Follow the Recon'), matching: find.byType(Row)).first;
    final sw = find.descendant(of: follow, matching: find.byType(Switch));
    expect(sw.hitTestable(), findsOneWidget);
    expect(t.widget<Switch>(sw).value, isTrue);
    await t.tap(sw);
    await t.pump(const Duration(milliseconds: 200)); // past the model's 120 ms change notice
    expect(s.themeFollow, isFalse);
    expect(t.widget<Switch>(sw).value, isFalse);
    await t.tap(sw);
    await t.pump(const Duration(milliseconds: 200));
    expect(s.themeFollow, isTrue);
    // saved, as a restart reads it
    await t.tap(find.byKey(const ValueKey('theme-OUTRUN')));
    await t.pump();
    late String kept;
    late bool follows;
    await t.runAsync(() async {
      final again = Settings();
      await again.load();
      kept = again.theme;
      follows = again.themeFollow;
    });
    expect(kept, 'OUTRUN');
    expect(follows, isTrue);
    await t.pump(const Duration(seconds: 3)); // (Settings > Car asks Android about the car, a 2 s wait nobody answers here)
  });

  testWidgets('a theme picked while the app runs: the frame and the page in it take it at once, each as it was '
      '(the tab, what is typed, the keyboard, a scroll)', (t) async {
    _phone(t);
    await _app(t);
    await t.pumpWidget(
      OuiSpyApp(
        home: Shell(
          pages: [
            const Center(child: Text('Devices page')),
            const _Notes(),
            for (final n in ['Drones', 'FPV', 'Talk', 'Fleet']) Center(child: Text('$n page')),
          ],
        ),
      ),
    );
    await _settle(t);
    await t.tap(find.byIcon(Ph.mapTrifold));
    await _settle(t);
    await t.enterText(find.byKey(const ValueKey('notes')), 'kept as typed');
    final notes = t.state<_NotesState>(find.byType(_Notes));
    notes.scroll.jumpTo(400);
    await t.pump();
    final shell = t.state(find.byType(Shell));
    for (final name in ['NEON', 'SYNTH', 'BLACKLIGHT', 'RECON']) {
      final th = reconThemes[reconThemeIndex(name)];
      pickReconTheme(reconThemeIndex(name));
      await t.pump();
      expect(identical(t.state(find.byType(Shell)), shell), isTrue, reason: '$name: the same frame');
      expect(identical(t.state(find.byType(_Notes)), notes), isTrue, reason: '$name: the same page');
      expect(notes.typed.text, 'kept as typed', reason: name);
      expect(t.widget<EditableText>(find.descendant(of: find.byType(_Notes), matching: find.byType(EditableText))).focusNode.hasFocus, isTrue, reason: '$name: still typing');
      expect(notes.scroll.offset, 400, reason: name);
      expect(t.widget<Icon>(find.byIcon(PhF.mapTrifold)).color, th.accent, reason: '$name: the lit tab');
      expect(t.widget<Image>(find.byWidgetPredicate((w) => w is Image && w.image is AssetImage && (w.image as AssetImage).assetName == 'assets/art/marker-mavic.png')).color, C.silk, reason: '$name: a tab not lit');
      expect(_ink(t, find.text('Save')), th.accent, reason: '$name: a button');
      expect(_ink(t, find.text('Row 10')), th.title, reason: '$name: a row\'s label');
      expect(Theme.of(t.element(find.byType(_Notes))).colorScheme.primary, th.accent, reason: name);
      expect(t.takeException(), isNull, reason: name);
    }
  });
}
