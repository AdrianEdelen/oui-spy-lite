// The app on a car's screen for a test: a made-up town being driven through (car_town.dart), a
// made-up Recon on the radio's USB saying something in each of its modules (car_board.dart), and what
// a test does with it: open a page as a driver opens it, look at it at the sizes car radios have
// (nothing runs over, nothing is cut short), go back.
//   CAR_PNG_DIR=<dir> writes a picture of each; CAR_PAGES=HUNT,SDR only those; CAR_SIZES=800x480 only
//   those, any size (768x1024 is a radio built upright); CAR_TEXT=1.3 the size of words set on the radio.
import 'dart:async';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_io.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/sounds.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/talk.dart';
import 'package:ouispy_mesh/data/talk_chat.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart' show Ph;
import 'package:ouispy_mesh/views/car_view.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show pillPad;
import 'package:ouispy_mesh/views/search_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

import 'car_board.dart';
import 'car_town.dart';

final _shot = GlobalKey();
final _out = Platform.environment['CAR_PNG_DIR'];

Set<String> _picked(String env) => (Platform.environment[env] ?? '').split(',').where((s) => s.isNotEmpty).toSet();
final _only = _picked('CAR_PAGES'), _sizes = _picked('CAR_SIZES');

/// Whether the test was asked for [page] (all of them unless CAR_PAGES names some).
bool want(String page) => _only.isEmpty || _only.contains(page);

const _all = [Size(800, 480), Size(1024, 600), Size(1280, 720), Size(1920, 720)];
final carScreens = _sizes.isEmpty
    ? _all
    : [
        for (final z in _sizes)
          if (z.split('x') case [final w, final h]) Size(double.parse(w), double.parse(h)),
      ];

/// The sizes asked for are a radio's built upright: the app's own pages, its keys along the bottom.
bool get upright => carScreens.first.height > carScreens.first.width;
String _px(Size z) => '${z.width.toInt()}x${z.height.toInt()}';

/// The widgets an error names: what ran over its room, and what it stands in.
String? _widget(FlutterErrorDetails d) {
  for (final n in d.informationCollector?.call() ?? const <DiagnosticsNode>[]) {
    if (n case DiagnosticsDebugCreator(value: final DebugCreator c)) return c.element.debugGetCreatorChain(14);
  }
  return null;
}

class CarRun {
  CarRun(this.t, this.m, this.s, this.dir);
  final WidgetTester t;
  final Model m;
  final Settings s;

  /// The app's folder for the test.
  final Directory dir;

  /// What was wrong on a page: run over, cut short, thrown.
  final bad = <String>[];
  final errors = <String>[];

  Future<void> settle([int n = 8]) async {
    for (var i = 0; i < n; i++) {
      await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 30)));
      await t.pump(const Duration(milliseconds: 80));
    }
  }

  Finder key(String k) => find.byKey(ValueKey(k));

  /// Words cut short on the page: wider than the room they have, or ended by an ellipsis; or one broken in
  /// two, its end on the next line.
  List<String> _cut() {
    final view = Offset.zero & t.view.physicalSize;
    bool seen(RenderParagraph p) {
      if (!p.hasSize || p.size.isEmpty) return false;
      final r = MatrixUtils.transformRect(p.getTransformTo(null), Offset.zero & p.size);
      return view.contains(r.center);
    }

    return [
      for (final e in find.byType(RichText).evaluate())
        if (e.renderObject case final RenderParagraph p when seen(p))
          if (p.didExceedMaxLines || (p.softWrap ? _longest(p) : p.getMaxIntrinsicWidth(double.infinity)) > p.size.width + 0.5) p.text.toPlainText(),
    ];
  }

  /// The widest word of [p] (a web address goes on on the next line wherever it likes).
  static double _longest(RenderParagraph p) => p.text.toPlainText().contains(RegExp(r'\w/\w')) ? 0 : p.getMinIntrinsicWidth(double.infinity);

  /// The name plates of the map on view that lie on one another.
  List<String> plates() {
    final on = [
      for (final e in find.byWidgetPredicate((w) => w is Container && w.padding == pillPad && w.decoration is BoxDecoration).evaluate())
        if (TickerMode.valuesOf(e).enabled && (ModalRoute.of(e)?.isCurrent ?? true))
          if (e.renderObject case final RenderBox b when b.hasSize)
            (MatrixUtils.transformRect(b.getTransformTo(null), Offset.zero & b.size), find.descendant(of: find.byElementPredicate((x) => identical(x, e)), matching: find.byType(Text))),
    ];
    String words(Finder f) => (t.widget<Text>(f.first).data ?? '').replaceAll('\n', ' ');
    return [
      for (final (i, (a, aw)) in on.indexed)
        for (final (b, bw) in on.skip(i + 1))
          if (a.deflate(1).overlaps(b.deflate(1))) '${words(aw)} on ${words(bw)} ($a, $b)',
    ];
  }

  /// What is wrong on the page on view as it stands, at the size it has: thrown, run over, cut short, one
  /// plate on another.
  List<String> wrong() {
    final out = [...errors, if (t.takeException() case final e?) '$e'.split('\n').first, for (final c in _cut()) 'cut: ${c.replaceAll('\n', ' ')}', for (final p in plates()) 'plates: $p'];
    errors.clear();
    return out;
  }

  /// How many pages, sheets and dialogs are open, the app's own under them.
  int get depth => _routes();

  /// Waits for what was closed to be drawn no more.
  Future<void> gone() => _closed(depth);

  Future<void> picture(String name) => _picture(name);

  Future<void> _picture(String name) async {
    final dir = _out;
    if (dir == null) return;
    await t.runAsync(() async {
      for (final e in find.byType(Image).evaluate()) {
        await precacheImage((e.widget as Image).image, e, onError: (_, _) {}).timeout(const Duration(seconds: 4), onTimeout: () {}); // (one that never comes)
      }
    });
    await settle(4);
    await t.runAsync(() async {
      final b = _shot.currentContext!.findRenderObject()! as RenderRepaintBoundary;
      final img = await b.toImage(pixelRatio: 1);
      final png = await img.toByteData(format: ui.ImageByteFormat.png);
      Directory(dir).createSync(recursive: true);
      File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
    });
  }

  /// The page on view at every size. [say]: what the board says again at each (a reading goes stale
  /// while the pictures are made); [cut] the words a page may fade or end (a name the user gave); [typed]:
  /// with the on-screen keyboard up, which takes the lower half of a radio's screen.
  Future<void> look(String what, {FutureOr<void> Function()? say, Set<String> cut = const {}, bool typed = false}) async {
    for (final z in carScreens) {
      t.view.physicalSize = z;
      if (typed) t.view.viewInsets = FakeViewPadding(bottom: z.height * 0.5);
      if (say != null) await t.runAsync(() async => say());
      await settle();
      for (final e in errors) {
        bad.add('$what ${_px(z)}: $e');
      }
      errors.clear();
      if (t.takeException() case final e?) bad.add('$what ${_px(z)}: $e');
      for (final c in _cut()) {
        if (!cut.any(c.contains)) bad.add('$what ${_px(z)} cut: ${c.replaceAll('\n', ' ')}');
      }
      for (final p in plates()) {
        bad.add('$what ${_px(z)} plates: $p');
      }
      await _picture('$what-${_px(z)}');
    }
    t.view.physicalSize = carScreens.first;
    t.view.resetViewInsets();
    await settle(2);
  }

  /// The page on view gone down to its end, a screen at a time, each list of it: what a first look does not
  /// see is as right as what it does.
  Future<void> down(String what, {Set<String> cut = const {}}) async {
    var list = 0;
    for (final s in on(find.byType(Scrollable, skipOffstage: false)).evaluate().toList()) {
      if (!s.mounted) continue;
      ScrollPosition p() => ((s as StatefulElement).state as ScrollableState).position; // (another at another size)
      if (p().axis != Axis.vertical || p().maxScrollExtent < 24) continue;
      list++;
      var y = 0.0; // (its own: at a larger size the list may fit, and is back at its top)
      for (var n = 1; n < 60 && s.mounted; n++) {
        final at = p();
        if (y >= at.maxScrollExtent - 1) break;
        at.jumpTo(y = math.min(y + at.viewportDimension * 0.8, at.maxScrollExtent));
        await look('$what-$list.$n', cut: cut);
      }
      if (s.mounted) p().jumpTo(0);
      await settle(1);
    }
  }

  /// [field] typed into, the keyboard up: its page looked at ([then] gone on from), and the keyboard down.
  Future<void> typing(String what, Finder field, {Set<String> cut = const {}, Future<void> Function()? then}) async {
    await tap(field);
    await look(what, cut: cut, typed: true);
    // (a box is of use only where it is seen)
    t.view.viewInsets = FakeViewPadding(bottom: carScreens.first.height * 0.5);
    await settle(4);
    final at = on(field);
    if (at.evaluate().isEmpty) {
      bad.add('$what: the box is gone');
    } else {
      final box = t.getRect(at.first);
      if (box.bottom > carScreens.first.height * 0.5 + 1) bad.add('$what: the box is under the keyboard ($box)');
      if (box.top < -1 || at.hitTestable().evaluate().isEmpty) bad.add('$what: the box is out of sight ($box)');
    }
    await then?.call();
    FocusManager.instance.primaryFocus?.unfocus();
    t.view.resetViewInsets();
    await settle(4);
  }

  /// Every box of the page on view typed into, from its top to its end.
  Future<void> boxes(String what, {Set<String> cut = const {}}) async {
    final done = <Element>{};
    var n = 0;
    Future<void> here() async {
      for (final e in on(find.byType(TextField, skipOffstage: false)).evaluate().toList()) {
        if (!e.mounted || !done.add(e) || (e.widget as TextField).enabled == false) continue;
        if (e.findAncestorWidgetOfExactType<IgnorePointer>() case final i? when i.ignoring && e.findAncestorStateOfType<EditableTextState>() == null) continue; // (greyed)
        await typing('$what-${++n}', find.byElementPredicate((x) => identical(x, e), skipOffstage: false), cut: cut);
      }
    }

    await here();
    for (final s in on(find.byType(Scrollable, skipOffstage: false)).evaluate().toList()) {
      if (!s.mounted || s.findAncestorWidgetOfExactType<EditableText>() != null) continue;
      ScrollPosition p() => ((s as StatefulElement).state as ScrollableState).position; // (another at another size)
      if (p().axis != Axis.vertical || p().maxScrollExtent < 24) continue;
      for (var y = 0.0; s.mounted; y += p().viewportDimension * 0.7) {
        p().jumpTo(math.min(y, p().maxScrollExtent));
        await settle(1);
        await here();
        if (!s.mounted || y >= p().maxScrollExtent) break;
      }
    }
    if (n == 0) bad.add('$what: no box to type in');
  }

  Future<void> menu() async {
    if (find.descendant(of: find.byType(CarMenu), matching: find.text('MAP')).hitTestable().evaluate().isNotEmpty) return; // there
    await t.tap((key('car-menu').hitTestable().evaluate().isNotEmpty ? key('car-menu') : key('car-menu-key')).hitTestable());
    await settle(4);
  }

  /// The cable to it: what the app said.
  UpLink wire = UpLink();

  /// The Recon plugged into the radio's USB: it says who it is, and nothing else yet.
  Future<void> plugIn() async {
    final mesh = LocalMesh(m, wire = UpLink(), store: MeshStore.test(null, false));
    App.I.usb = mesh;
    m.conn('usb')
      ..device = 'recon'
      ..link = Link.up;
    App.I.rewire(); // (the app's own: what it says goes to every module, and their orders to it)
    Board.I
      ..attach(mesh)
      ..family = BoardFamily.recon
      ..nodeId = townRecon;
    Board.I.feed('TLM {"v":1,"id":"$townRecon","role":"solo","mode":"scan","mesh":0,"ch":4,"n":0,"kind":"reconblue","nodes":[]}');
    m.changed();
    await settle();
  }

  /// A key of MENU's, from wherever the test is.
  Future<void> open(String page) async {
    await menu();
    await t.tap(find.descendant(of: find.byType(CarMenu), matching: find.text(page)));
    await settle();
  }

  /// What of [f] is on the page on view, scrolled out of sight or not: not on one under it, nor on a tab
  /// behind it.
  Finder on(Finder f) {
    final all = f.evaluate().toSet();
    return find.byElementPredicate((e) => all.contains(e) && (ModalRoute.of(e)?.isCurrent ?? true) && TickerMode.valuesOf(e).enabled, skipOffstage: false);
  }

  /// [f] on the page on view, where need be by going down its lists: one builds only what is near its view.
  Future<Finder> _reach(Finder f) async {
    var at = on(f);
    if (at.evaluate().isNotEmpty) return at;
    for (final s in on(find.byType(Scrollable, skipOffstage: false)).evaluate().toList()) {
      if (!s.mounted) continue;
      final p = ((s as StatefulElement).state as ScrollableState).position;
      if (p.axis != Axis.vertical) continue;
      for (var y = 0.0; ; y += p.viewportDimension * 0.7) {
        p.jumpTo(math.min(y, p.maxScrollExtent));
        await settle(1);
        at = on(f);
        if (at.evaluate().isNotEmpty) return at;
        if (y >= p.maxScrollExtent) break;
      }
      p.jumpTo(0);
      await settle(1);
    }
    return at;
  }

  Future<void> tap(Finder f) async {
    var at = await _reach(f);
    // (one a finger can reach before one on the other half of a page, built and hidden behind it)
    if (at.hitTestable().evaluate().isNotEmpty) at = at.hitTestable();
    await t.ensureVisible(at.first);
    await settle(2);
    await _clear(at);
    await t.tap(at.first);
    await settle();
  }

  /// An alert's strip that lies over what is to be touched is taken away first, as anyone would.
  Future<void> _clear(Finder f) async {
    final strip = find.byKey(const ValueKey('car-alert')).hitTestable(at: Alignment.centerLeft);
    if (strip.evaluate().isEmpty || f.evaluate().isEmpty) return;
    if (find.descendant(of: find.byKey(const ValueKey('car-alert')), matching: f).evaluate().isNotEmpty) return;
    if (!t.getRect(strip.first).contains(t.getCenter(f.first))) return;
    await t.tap(find.byKey(const ValueKey('car-alert-off')).hitTestable().first);
    await settle(4);
  }

  /// Gone down to, not touched.
  Future<void> to(Finder f) async {
    final at = await _reach(f);
    await t.ensureVisible(at.first);
    await settle(2);
  }

  /// Held, as a finger holds a row or a message.
  Future<void> hold(Finder f) async {
    final at = await _reach(f);
    await t.ensureVisible(at.first);
    await settle(2);
    await _clear(at);
    await t.longPress(at.first);
    await settle();
  }

  /// The key with these words on it, scrolled to when the page has it further down.
  Future<void> word(String w) => tap(find.text(w, skipOffstage: false));

  /// The same by a part of its words.
  Future<void> words(Pattern w) => tap(find.textContaining(w, skipOffstage: false));

  /// The module on view over the whole screen: by its word in the column of keys, by its mark on a page
  /// built upright.
  Future<void> full() => upright ? tap(find.byIcon(Ph.arrowsOut, skipOffstage: false)) : word('FULL SCREEN');

  /// What is open closed by its own key: a page's, a whole screen's, a sheet's; else as Android's back does.
  Future<void> back() async {
    for (final k in const ['car-sheet-close', 'car-back', 'senseMaxClose']) {
      final f = key(k).hitTestable();
      if (f.evaluate().isEmpty) continue;
      await t.tap(f.first);
      await settle(6);
      return;
    }
    await nav.maybePop();
    await settle(6);
  }

  /// What [open] opens (a function of the app's, which ends when its sheet closes) looked at ([typed]: with
  /// the keyboard up as well), [then] gone on from, and closed.
  Future<void> sheet(String what, FutureOr<void> Function() open, {Set<String> cut = const {}, bool typed = false, Future<void> Function()? then}) =>
      _opened(what, () async {
        final o = open();
        if (o is Future<void>) unawaited(o.then((_) {}, onError: (Object e) => bad.add('$what: $e'.split('\n').first)));
      }, cut, typed, then);

  /// The same of what a touch opens: [touch] is the test's own ([tap], [word], [hold]).
  Future<void> opens(String what, Future<void> Function() touch, {Set<String> cut = const {}, bool typed = false, Future<void> Function()? then}) =>
      _opened(what, touch, cut, typed, then);

  Future<void> _opened(String what, Future<void> Function() open, Set<String> cut, bool typed, Future<void> Function()? then) async {
    final depth = _routes();
    try {
      await open();
    } catch (e) {
      bad.add('$what: $e'.split('\n').first);
      await _picture('failed-$what');
      return;
    }
    await settle();
    if (_routes() == depth) {
      bad.add('$what: nothing opened');
      await _picture('failed-$what');
      return;
    }
    await look(what, cut: cut);
    if (typed) await look('$what-typed', cut: cut, typed: true);
    await then?.call();
    for (var i = 0; i < 6 && _routes() > depth; i++) {
      nav.pop();
      await _closed(_routes() - 1);
    }
  }

  /// How many pages, sheets and dialogs are open, the app's own under them ([drawn]: and those on their way
  /// out, drawn still).
  int _routes({bool drawn = false}) => find
      .byWidgetPredicate((w) => '${w.runtimeType}'.startsWith('_ModalScope<'), skipOffstage: false)
      .evaluate()
      .where((e) => drawn || ((e.widget as dynamic).route as ModalRoute<dynamic>).isActive)
      .length;

  BuildContext get shell => t.element(find.byType(Shell, skipOffstage: false));
  NavigatorState get nav => Navigator.of(shell);

  /// [page] opened over the app, as a row or a key of it opens it.
  Future<void> push(Widget page) async {
    unawaited(nav.push(MaterialPageRoute<void>(builder: (_) => page)));
    await settle();
  }

  /// What is open over the app closed, to its own pages.
  Future<void> home() async {
    nav.popUntil((r) => r.isFirst);
    await settle(1); // (a page on its way out is no longer in a finger's way)
    await _closed(1);
  }

  /// Waits for what was closed to be gone, its way out drawn: [n] left open.
  Future<void> _closed(int n) async {
    for (var i = 0; i < 12 && _routes(drawn: true) > n; i++) {
      await settle(2);
    }
  }

  /// Each of [pages] whose name was asked for, its failure kept to itself.
  Future<void> each(Map<String, Future<void> Function()> pages) async {
    for (final MapEntry(key: page, value: see) in pages.entries) {
      if (!want(page)) continue;
      try {
        await see();
      } catch (e, at) {
        final says = '$e'.trim().split('\n');
        bad.add(['$page: ${says.first}', if (says.length > 1) says.last.trim(), ...'$at'.split('\n').where((l) => l.contains('_test.dart')).take(1)].join(' < '));
        await _picture('failed-$page');
      }
      searchQuery.value = ''; // (a search left open stands over every tab)
      pocketSearch.value = false;
      await home();
    }
  }
}

/// A test of the app in a car: [drive] while the Recon says what it does on a drive, then [body] with
/// what each of its modules says as well. Nothing may be wrong on any page it looked at. One to a file:
/// a wardrive's files are its process's. [bare]: no Recon there, and nothing ever heard.
void carTest(String name, Future<void> Function(CarRun r) body, {Future<void> Function(CarRun r)? drive, bool bare = false, bool skip = false}) =>
    testWidgets(name, skip: skip, (t) async {
  // (what the app has going every few seconds for as long as it runs is stopped with it)
  var going = <Timer>[];
  Timer keep(Timer x) {
    if (going.length > 2000) going = [for (final g in going) if (g.isActive) g];
    going.add(x);
    return x;
  }

  await runZoned(
    () => _carTest(t, body, drive, bare),
    zoneSpecification: ZoneSpecification(
      createTimer: (_, up, zone, d, f) => keep(up.createTimer(zone, d, f)),
      createPeriodicTimer: (_, up, zone, d, f) => keep(up.createPeriodicTimer(zone, d, f)),
    ),
  );
  for (final g in going) {
    g.cancel();
  }
}, timeout: const Timeout(Duration(minutes: 45))); // (its long pages, at every size, on a busy computer)

Future<void> _carTest(WidgetTester t, Future<void> Function(CarRun r) body, Future<void> Function(CarRun r)? drive, bool bare) async {
  sqfliteFfiInit();
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final tmp = Directory.systemTemp.createTempSync('carpages');
  addTearDown(() => tmp.deleteSync(recursive: true));
  PathProviderPlatform.instance = TestPaths(tmp);
  final m = Model(), s = Settings();
  await t.runAsync(s.load);
  App.I = App.forTest(m, s, Dashboard(m, s));
  BleIo.debugIo = CarBle();
  addTearDown(() => BleIo.debugIo = null);
  Sounds.I
    ..m = m
    ..s = s;
  // (as the app's start joins them: what a wardrive flags alerts, and a Recon gone and back is one drive)
  wireWardrive(m);
  WdDevice.aliasOf = m.aliasOf;
  Wardrive.nodeNameOf = m.nodeName;
  addTearDown(() {
    Wardrive.onHeard = null;
    Wardrive.oneDrive = () => false;
  });
  // (no card reader is plugged into this radio: what the app is told then)
  t.binding.defaultBinaryMessenger.setMockMethodCallHandler(const MethodChannel('ouispy/cards'), (c) async {
    if (c.method == 'usbOpen') throw PlatformException(code: 'gone', message: 'no card reader is plugged in');
    return null;
  });
  final w = Wardrive.I, r = CarRun(t, m, s, tmp);
  await t.runAsync(() async {
    await loadAppFonts();
    await MacDb.reset();
    MacDb.factory = databaseFactoryFfi;
    MacDb.pathOverride = '${tmp.path}/ouispy.db';
    if (_out != null) {
      await townTiles(tmp);
      await townTiles(tmp, layer: 'carto-dark');
    }
    await w.load();
  });
  final onError = FlutterError.onError;
  FlutterError.onError = (d) {
    if (d.library == 'image resource service') return; // (no tiles but its own)
    if (Platform.environment['CAR_LOUD'] != null) debugPrint('FAULT ${d.exception}\n${d.stack}');
    final at = '${d.stack}'.split('\n').where((l) => l.contains('package:ouispy_mesh')).take(3).map((l) => l.replaceFirst(RegExp(r'^#\d+\s+'), '')).join(' < ');
    r.errors.add(['${d.exception}'.split('\n').first, if (at.isNotEmpty) at else ?_widget(d)].join(', '));
  };
  t.view.devicePixelRatio = 1;
  t.view.physicalSize = carScreens.first;
  t.platformDispatcher.textScaleFactorTestValue = double.tryParse(Platform.environment['CAR_TEXT'] ?? '') ?? 1;
  addTearDown(t.platformDispatcher.clearTextScaleFactorTestValue);
  CarScreen.I
    ..facts = const CarFacts(battery: false, wide: true, simple: false, says: 'Android 13, 1024 x 600, arm64-v8a') // a car's radio, in its words too (data/desk.dart)
    ..wear(true);
  // CAR_CAST=1: on a car's own screen (lib/auto), the pages under the lamps, the car's BACK key over their corner
  CarScreen.I.cast = Platform.environment['CAR_CAST'] != null;
  CarScreen.I.key(left: Platform.environment['CAR_CAST'] != 'right', dots: 1);
  addTearDown(
    () => CarScreen.I
      ..cast = false
      ..facts = const CarFacts()
      ..wear(false),
  );
  await t.runAsync(WdMapPrefs.I.load);
  await t.pumpWidget(RepaintBoundary(key: _shot, child: const OuiSpyApp(home: Shell())));
  await r.settle();
  if (!bare) {
    Board.I.ctl
      ..wdOn = true
      ..wd = {'on': true, 'wifi': 41, 'ble': 13, 'zb': 0, 'fix': true, 'c5': 'scan', 'ch': '1,6,11'};
    await r.plugIn();
    townCatches(m);
    await t.runAsync(() => townDrive(w));
    townCatches(m);
    townAir(m);
    m.changed();
    await r.settle();
  }
  // (a failure is told at the end, once the app is closed: a test left open half-way never ends)
  Future<void> run(Future<void> Function(CarRun r)? f) async {
    try {
      await f?.call(r);
    } catch (e, at) {
      r.bad.add(['$e'.split('\n').first, ...'$at'.split('\n').where((l) => l.contains('_test.dart')).take(2)].join(' < '));
    }
  }

  await run(drive);
  if (!bare) {
    await t.runAsync(() async {
      boardFleet(m);
      townCatches(m);
      boardAlerts(m);
      boardMeshSensor(m);
      boardNets();
      boardProbes();
      boardCapture();
      await boardTalkReady(tmp);
      boardTalk(m);
      boardRadiacode();
    });
    m.changed();
    await r.settle();
  }
  await run(body);
  r.bad.addAll([for (final e in r.errors) 'on the way: $e']); // (what no look() has told)
  r.errors.clear();

  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 31));
  await r.settle();
  FlutterError.onError = onError;
  t.view.reset();
  Board.I.detach();
  Board.I.reset();
  Talk.I.resetForTest();
  TalkChat.I.resetForTest();
  var over = false;
  await t.runAsync(() async {
    w.stopSession();
    unawaited(w.settle().then((_) => MacDb.reset()).then((_) => over = true));
  });
  for (var i = 0; i < 200 && !over; i++) {
    await r.settle(1);
  }
  await t.pump(const Duration(seconds: 1)); // (what the board's reset set going)
  MacDb.factory = null;
  MacDb.pathOverride = null;
  expect(r.bad, isEmpty, reason: r.bad.join('\n'));
}
