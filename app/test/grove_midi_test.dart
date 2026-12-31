// M5Stack's Unit Synth and Unit MIDI on the Grove port, in the app (views/grove_midi.dart): their lines as
// the Recon's C5 sends them; the names of the instruments, drums, reverbs and notes held to the firmware's
// (midi_core.h); fingers on the keys (one, two, sliding, the octave or the page changed under them) and on
// the pads, with what each sends the Recon; the sound's settings, an instrument by its family and name, the
// port's five modes; and every page, sheet and unit in the app's own frame at phone and desktop sizes, large
// text too: no page scrolls, nothing overflows, no word is cut short. GROVE_MIDI_PNG=<dir> writes pictures.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/midi_names.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/grove_units.dart';
import 'package:ouispy_mesh/views/sensors_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

final _pngDir = Platform.environment['GROVE_MIDI_PNG'];
final _shot = GlobalKey();

// as sky-spy-c5/src/grove.cpp writes them
const _synthPort = 'SENSOR {"port":"synth","pin":8,"unit":"SYNTH","list":"synth"}';
const _synthSet = 'SENSOR {"s":"synth","a":0,"prog":1,"vol":60,"rev":0}';
const _midiPort = 'SENSOR {"port":"uart","rx":9,"tx":8,"baud":31250,"unit":"MIDI"}';
const _midiSet = 'SENSOR {"s":"synth","a":0,"prog":49,"vol":80,"rev":4,"thru":1}';
const _midiIn = 'SENSOR {"s":"midi","a":0,"n":12,"mch":1,"msg":"G4 ON 96","keys":[60,64,67],"bpm":120}';
const _byHand = 'SENSOR {"port":"uart","rx":9,"tx":8,"baud":31250,"unit":"MIDI","mode":"midi","here":0}';

/// What a phone's status bar and gesture bar take; over the whole screen, only the camera's hole.
final _bars = ValueNotifier(EdgeInsets.zero);

class _Link implements LineLink {
  final sent = <String>[];
  final _l = StreamController<String>.broadcast();
  final _s = StreamController<bool>.broadcast();
  @override
  String get name => 'fake';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async => sent.add(line);
}

/// The app's own fonts: the test's stand-in is far wider than they are.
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

/// The whole app at [w] x [h], its text x[scale], on Devices > SENSORS > GROVE with a Recon linked that
/// says [lines]. What the app sends it is the link's `sent`.
Future<_Link> _app(WidgetTester t, List<String> lines, {double w = 412, double h = 915, double scale = 1}) async {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model(), s = Settings(), link = _Link();
  final mesh = LocalMesh(m, link, store: MeshStore.test(null, false));
  App.I = App.forTest(m, s, Dashboard(m, s))..ble = mesh;
  Board.I.attach(mesh);
  t.view.physicalSize = Size(w * 2, h * 2);
  t.view.devicePixelRatio = 2;
  devicesTab.value = 5;
  sensorsTab.value = 0;
  midiPage.value = null;
  midiFirst.value = null;
  _bars.value = w < 600 ? const EdgeInsets.only(top: 32, bottom: 24) : EdgeInsets.zero;
  addTearDown(() {
    Board.I
      ..detach()
      ..reset();
    t.view.reset();
    devicesTab.value = 0;
    sensorsTab.value = 0;
    midiPage.value = null;
    midiFirst.value = null;
  });
  await t.pumpWidget(
    RepaintBoundary(
      key: _shot,
      child: MaterialApp(
        debugShowCheckedModeBanner: false,
        theme: buildTheme(),
        builder: (c, child) => ValueListenableBuilder(
          valueListenable: _bars,
          builder: (c, bars, _) => MediaQuery(data: MediaQuery.of(c).copyWith(textScaler: TextScaler.linear(scale), padding: bars), child: child!),
        ),
        home: const Shell(),
      ),
    ),
  );
  await t.pump(const Duration(milliseconds: 500));
  t.takeException();
  await _say(t, lines);
  link.sent.clear();
  return link;
}

Future<void> _say(WidgetTester t, List<String> lines) async {
  for (final l in lines) {
    Board.I.feed(l);
  }
  await t.pump(const Duration(milliseconds: 300));
  await t.pump();
}

/// A page or a sheet opened or closed.
Future<void> _settle(WidgetTester t) async {
  for (var i = 0; i < 12; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

/// The pages' lines alone (the app asks the board other things of its own accord).
List<String> _synths(_Link l) => [for (final x in l.sent) if (x.startsWith('grove ')) x];

Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 200))); // the art loads off the main loop
  await t.pump();
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// Nothing overflowed, every text inside [pane] and whole, no word of it broken over two lines ([scrolls]: the
/// pane may scroll).
void _fits(WidgetTester t, Finder pane, String what, {bool scrolls = false}) {
  expect(t.takeException(), isNull, reason: what);
  if (!scrolls) expect(find.descendant(of: pane, matching: find.byType(Scrollable)), findsNothing, reason: '$what scrolls');
  final box = t.getRect(pane).inflate(0.5);
  for (final e in find.descendant(of: pane, matching: find.byType(RichText)).evaluate()) {
    final p = e.renderObject! as RenderParagraph;
    final r = MatrixUtils.transformRect(p.getTransformTo(null), Offset.zero & p.size);
    final text = p.text.toPlainText();
    expect(p.didExceedMaxLines, isFalse, reason: '$what: "$text" is cut short');
    expect(box.contains(r.topLeft) && box.contains(r.bottomRight), isTrue, reason: '$what: "$text" at $r outside $box');
    for (final word in RegExp(r'[^\s-]+').allMatches(text)) {
      final lines = {for (final b in p.getBoxesForSelection(TextSelection(baseOffset: word.start, extentOffset: word.end))) b.top.round()};
      expect(lines.length, lessThan(2), reason: '$what: "${word[0]}" of "$text" is broken');
    }
  }
}

/// Where note [n]'s key is on the keyboard [k] (0 the lower one), away from its neighbours.
Offset _keyAt(WidgetTester t, int n, {int k = 0}) {
  final f = find.byKey(ValueKey('midi-keys-$k'));
  final w = t.widget(f) as dynamic;
  final at = t.getTopLeft(f);
  final r = midiKeyboard(t.getSize(f), w.first as int, w.whites as int).firstWhere((x) => x.$1 == n).$2;
  return at + (midiBlack(n) ? r.center : Offset(r.center.dx, r.bottom - 20));
}

/// Phones held upright (and one with large text), desktop windows; then the phones turned sideways.
const _sizes = [(412.0, 915.0, 1.0), (412.0, 915.0, 1.3), (360.0, 640.0, 1.0), (360.0, 640.0, 1.6), (320.0, 568.0, 1.3), (1440.0, 900.0, 1.0), (1000.0, 640.0, 1.0)];
const _sideways = [(915.0, 412.0, 1.0), (915.0, 412.0, 1.3), (640.0, 360.0, 1.0), (568.0, 320.0, 1.3)];

void main() {
  setUpAll(_fonts);

  group('the names are the firmware\'s', () {
    final src = File('../firmware/oui-spy-recon-blue/lib/recon_shell/src/midi_core.h').readAsStringSync();
    List<String> names(String table) {
      final body = RegExp('$table\\(int \\w+\\)\\s*\\{.*?= \\{(.*?)\\};', dotAll: true).firstMatch(src)![1]!;
      return [for (final m in RegExp('"([^"]*)"').allMatches(body)) m[1]!];
    }

    List<String> capitals(Iterable<String> l) => [for (final x in l) x.toUpperCase()];
    test('the instruments, their families, the reverbs', () {
      expect(midiProgs.length, 128);
      expect(capitals(midiProgs), names('midi_prog_name'));
      expect(midiFams.length * 8, midiProgs.length);
      expect(capitals(midiFams), names('midi_fam_name'));
      expect(capitals(midiReverbs), names('midi_reverb_name'));
      expect((midiProg(0), midiProg(1), midiProg(128), midiProg(129)), ('', 'Grand piano', 'Gunshot', ''));
      expect((midiReverb(-1), midiReverb(8), midiReverb(9)), ('', 'Pan delay', ''));
    });
    test('the drum pads, and their notes', () {
      final body = RegExp(r'midi_pad\(int \w+\)\s*\{.*?= \{(.*?)\n    \};', dotAll: true).firstMatch(src)![1]!;
      expect([for (final (n, name) in midiPads) (n, name.toUpperCase())],
          [for (final m in RegExp(r'\{ (\d+), "([^"]+)" \}').allMatches(body)) (int.parse(m[1]!), m[2]!)]);
    });
    test('the notes', () {
      expect((midiNote(60), midiNote(61), midiNote(0), midiNote(127), midiNote(128)), ('C4', 'C#4', 'C-1', 'G9', ''));
      expect([for (var n = 0; n < 128; n++) if (midiBlack(n)) n].length, 53);
      for (var n = 0; n < 128; n++) {
        expect(midiBlack(n), midiNote(n).contains('#'), reason: midiNote(n));
      }
    });
  });

  group('their lines', () {
    test('a Unit Synth: what is set on it; nothing is played into it', () {
      final c = ReconCtl()..parse(_synthPort, 0);
      final s = c.sensors;
      expect((s.midi, s.midiIn, s.serial, s.laser, s.mode, s.rx), (true, false, false, false, 'auto', 8));
      c.parse(_synthSet, 0);
      expect((s.numOn('prog'), s.numOn('vol'), s.numOn('rev'), s.numOn('thru')), (1, 60, 0, null));
      expect(s.midiKeys, isEmpty);
      c.parse('SENSOR {"port":"synth","pin":8,"unit":"SYNTH","list":"synth","mode":"synth"}', 0);
      expect(s.mode, 'synth');
      expect(s.numOn('vol'), 60, reason: 'the same unit: what is set stays');
      c.parse('SENSOR {"port":"none"}', 0);
      expect((s.midi, s.mode, s.chips.isEmpty), (false, 'auto', true));
    });
    test('a Unit MIDI: what is set, what is played in, each line told at once', () {
      final c = ReconCtl()..parse('SENSOR {"port":"uart","rx":9,"tx":8,"baud":31250,"unit":"SERIAL"}', 0);
      final s = c.sensors;
      expect(s.midi, isFalse, reason: 'a serial unit until it sends a note');
      c.parse(_midiPort, 0);
      expect((s.midi, s.midiIn, s.serialReads, s.camOn, s.mesh, s.midiHere), (true, true, false, false, false, true));
      final gen = s.midiGen.value;
      c.parse(_midiSet, 0);
      c.parse(_midiIn, 0);
      expect(s.midiGen.value, gen + 2);
      expect((s.numOn('thru'), s.numOn('n'), s.numOn('mch'), s.numOn('bpm')), (1, 12, 1, 120));
      expect(s.midiKeys, {60, 64, 67});
      c.parse('SENSOR {"s":"midi","a":0,"n":13,"mch":1,"msg":"G4 OFF","keys":[60,"x",-1,200]}', 0);
      expect(s.midiKeys, {60}, reason: 'a note is 0 to 127');
      expect(s.numOn('bpm'), isNull, reason: 'its clock stopped');
    });
    test('picked by the port\'s mode: plugged in or not', () {
      final c = ReconCtl()..parse(_byHand, 0);
      expect((c.sensors.midi, c.sensors.mode, c.sensors.midiHere), (true, 'midi', false));
      c.parse(_byHand.replaceFirst('"here":0', '"here":1'), 0);
      expect(c.sensors.midiHere, isTrue);
      c.parse('SENSOR {"port":"laser","pin":9,"unit":"LASER RX","list":"laserrx"}', 0);
      expect((c.sensors.midi, c.sensors.mode), (false, 'laser-rx'));
      c.sensors.clear();
      expect((c.sensors.midi, c.sensors.mode, c.sensors.midiHere), (false, 'auto', true));
    });
  });

  testWidgets('the longest instrument name is the one its tile is measured by', (t) async {
    double wide(int i) {
      final p = TextPainter(text: TextSpan(text: '$i  ${midiProg(i)}', style: T.row), textDirection: TextDirection.ltr)..layout();
      final w = p.width;
      p.dispose();
      return w;
    }

    final longest = [for (var i = 1; i <= 128; i++) i]..sort((a, b) => wide(b).compareTo(wide(a)));
    expect(longest.first, 120, reason: '${longest.take(3).map(midiProg)}');
  });

  test('a keyboard\'s keys: whole octaves, every key in its place, the black ones over the white', () {
    const size = Size(328, 200);
    final k = midiKeyboard(size, 60, 8);
    expect([for (final (n, _) in k) if (!midiBlack(n)) n], [60, 62, 64, 65, 67, 69, 71, 72]);
    expect([for (final (n, _) in k) if (midiBlack(n)) n], [61, 63, 66, 68, 70]);
    expect(midiBlack(k.last.$1), isTrue);
    expect(k.first.$2.left, 0);
    expect(k[7].$2.right, closeTo(size.width, 1e-9));
    final (_, cs) = k.firstWhere((x) => x.$1 == 61);
    expect(cs.center.dx, closeTo(size.width / 8, 1e-9), reason: 'C sharp over the line between C and D');
    expect(midiKeyboard(size, 0, 75).length, 128, reason: 'the strip has every note there is');
  });

  testWidgets('fingers on the keys: struck, slid, two at once, and let go with the octave, the page and the unit', (t) async {
    final link = await _app(t, [_synthPort, _synthSet]);
    List<String> sent() {
      final l = _synths(link);
      link.sent.clear();
      return l;
    }

    // a phone held upright: two octaves from C3, a keyboard each
    expect(find.byKey(const ValueKey('midi-keys-0')), findsOneWidget);
    expect(find.byKey(const ValueKey('midi-keys-1')), findsOneWidget);
    final a = await t.startGesture(_keyAt(t, 48));
    await t.pump();
    expect(sent(), ['grove set synth on 48 100'], reason: 'as the finger lands');
    await a.moveBy(const Offset(2, 0));
    expect(sent(), isEmpty, reason: 'still the same key');
    await a.moveTo(_keyAt(t, 50));
    expect(sent(), ['grove set synth off 48', 'grove set synth on 50 100']);
    await a.moveTo(_keyAt(t, 49));
    expect(sent(), ['grove set synth off 50', 'grove set synth on 49 100']);
    final b = await t.startGesture(_keyAt(t, 64, k: 1), pointer: 7);
    expect(sent(), ['grove set synth on 64 100']);
    final c = await t.startGesture(_keyAt(t, 49) + const Offset(2, 2), pointer: 8);
    expect(sent(), isEmpty, reason: 'a second finger on a key held: it sounds already');
    await a.up();
    expect(sent(), isEmpty, reason: 'and still does for the other');
    await c.up();
    expect(sent(), ['grove set synth off 49']);
    // off the keys' edge: the nearest key is held on
    await b.moveTo(_keyAt(t, 64, k: 1) + const Offset(0, 600));
    expect(sent(), isEmpty);
    await t.tap(find.widgetWithText(Btn, 'Octave').last);
    await t.pump();
    expect(sent(), ['grove set synth off 64'], reason: 'other keys now lie under it');
    await b.moveBy(const Offset(0, -20));
    expect(sent(), isEmpty, reason: 'a finger left on them plays nothing until it lands again');
    await b.up();
    final d = await t.startGesture(_keyAt(t, 60));
    expect(sent(), ['grove set synth on 60 100'], reason: 'an octave up: the lower keyboard is from C4');
    await t.tap(find.text('PADS'), pointer: 9);
    await t.pump();
    expect(sent(), ['grove set synth off 60'], reason: 'the page left');
    await d.up();
    midiPage.value = MidiPage.keys;
    await t.pump();
    final e = await t.startGesture(_keyAt(t, 62));
    expect(sent(), ['grove set synth on 62 100']);
    await _say(t, ['SENSOR {"port":"none"}']);
    expect(find.byType(GroveMidiView), findsNothing);
    expect(sent(), isEmpty, reason: 'a unit pulled out has nothing to let go');
    await e.up();
    expect(t.takeException(), isNull);
  });

  testWidgets('the octaves stop at C0 and C9', (t) async {
    await _app(t, [_synthPort, _synthSet], w: 1440, h: 900);
    int first() => (t.widget(find.byKey(const ValueKey('midi-keys-0'))) as dynamic).first as int;
    int whites() => (t.widget(find.byKey(const ValueKey('midi-keys-0'))) as dynamic).whites as int;
    expect(find.byKey(const ValueKey('midi-keys-1')), findsNothing, reason: 'a wide window has its octaves in one row');
    expect(whites(), greaterThan(8));
    final down = find.widgetWithText(Btn, 'Octave').first, up = find.widgetWithText(Btn, 'Octave').last;
    for (var i = 0; i < 12; i++) {
      await t.tap(down, warnIfMissed: false);
      await t.pump();
    }
    expect((first(), t.widget<Btn>(down).onTap), (12, null));
    for (var i = 0; i < 12; i++) {
      await t.tap(up, warnIfMissed: false);
      await t.pump();
    }
    expect(first() + 12 * ((whites() - 1) ~/ 7), 120);
    expect(t.widget<Btn>(up).onTap, isNull);
  });

  testWidgets('the keys played on a keyboard plugged into the Unit MIDI light at once', (t) async {
    final link = await _app(t, [_midiPort, _midiSet, _midiIn]);
    expect(find.text('G4 ON 96'), findsOneWidget, reason: 'it opens on what is played in');
    expect(find.text('C4  E4  G4'), findsOneWidget);
    expect(find.text('120 BPM'), findsOneWidget);
    // sooner than the board's own word that something changed (250 ms)
    Board.I.feed('SENSOR {"s":"midi","a":0,"n":13,"mch":10,"msg":"SUSTAIN ON","keys":[]}');
    await t.pump(const Duration(milliseconds: 10));
    expect(find.text('SUSTAIN ON'), findsOneWidget);
    expect(find.text('No key held'), findsOneWidget);
    expect(find.text('No clock'), findsOneWidget);
    await t.tap(find.text('KEYS'));
    await t.pump();
    Board.I.feed('SENSOR {"s":"midi","a":0,"n":14,"mch":1,"msg":"C4 ON 90","keys":[60]}');
    await t.pump(const Duration(milliseconds: 10));
    expect((t.widget(find.byKey(const ValueKey('midi-keys-1'))) as dynamic).lit, {60});
    expect(_synths(link), isEmpty, reason: 'what is played in is the unit\'s own to sound');
    await t.pump(const Duration(milliseconds: 300));
  });

  testWidgets('a pad strikes as the finger lands, and goes dark by itself', (t) async {
    final link = await _app(t, [_synthPort, _synthSet]);
    await t.tap(find.text('PADS'));
    await t.pump();
    for (final (i, (note, name)) in midiPads.indexed) {
      link.sent.clear();
      final g = await t.startGesture(t.getCenter(find.byKey(ValueKey('midi-pad-$i'))));
      expect(_synths(link), ['grove set synth drum $note 115'], reason: name);
      await t.pump();
      expect((t.widget(find.byKey(ValueKey('midi-pad-$i'))) as dynamic).on, isTrue);
      await g.up();
      await t.pump(const Duration(milliseconds: 160));
      expect((t.widget(find.byKey(ValueKey('midi-pad-$i'))) as dynamic).on, isFalse);
    }
    expect(_synths(link).length, 1, reason: 'lifting says nothing');
  });

  testWidgets('the sound: an instrument by its family and name, the volume, the reverb, thru, stop, the port\'s mode', (t) async {
    final link = await _app(t, [_midiPort, _midiSet, _midiIn]);
    List<String> sent() {
      final l = _synths(link);
      link.sent.clear();
      return l;
    }

    await t.tap(find.text('SOUND'));
    await t.pump();
    expect(find.text('49  Strings 1'), findsOneWidget);
    expect(find.text('Hall 1'), findsOneWidget);
    expect(find.text('80 %'), findsOneWidget);

    await t.tap(find.byKey(const ValueKey('midi-instrument')));
    await _settle(t);
    for (final f in midiFams) {
      expect(find.text(f), findsOneWidget);
    }
    expect((t.widget(find.byKey(const ValueKey('midi-fam-6'))) as dynamic).on, isTrue, reason: 'the family of the one now');
    await t.tap(find.text('Synth lead'));
    await t.pump();
    for (var i = 81; i <= 88; i++) {
      expect(find.text('$i  ${midiProg(i)}'), findsOneWidget);
    }
    await t.tap(find.text('82  Saw lead'));
    await t.pump();
    expect(sent(), ['grove set synth prog 82', 'grove set synth note 60 100 600'], reason: 'picked, it is heard');
    expect((t.widget(find.byKey(const ValueKey('midi-prog-82'))) as dynamic).on, isFalse, reason: 'lit once the Recon says so');
    await _say(t, [_midiSet.replaceFirst('"prog":49', '"prog":82')]);
    expect((t.widget(find.byKey(const ValueKey('midi-prog-82'))) as dynamic).on, isTrue, reason: 'the sheet stays, to try another');
    await t.tap(find.text('SYNTH LEAD')); // its head: back to the families
    await t.pump();
    expect(find.text('Sound effects'), findsOneWidget);
    await t.tapAt(const Offset(200, 60)); // over the sheet: closed
    await _settle(t);
    expect(find.text('Sound effects'), findsNothing);
    expect(find.text('82  Saw lead'), findsOneWidget);

    expect(sent(), isEmpty);
    final slider = find.byKey(const ValueKey('midi-volume'));
    await t.drag(slider, const Offset(-60, 0));
    await t.pump();
    final vol = t.widget<Slider>(slider).value.round();
    expect(vol, lessThan(80));
    expect(sent().last, 'grove set synth vol $vol', reason: 'where the finger left it');
    expect(find.text('$vol %'), findsOneWidget, reason: 'held there until the Recon says the same');
    await _say(t, [_midiSet.replaceFirst('"vol":80', '"vol":$vol')]);
    expect(find.text('$vol %'), findsOneWidget);
    await _say(t, [_midiSet.replaceFirst('"vol":80', '"vol":35')]);
    expect(find.text('35 %'), findsOneWidget, reason: 'set on the Recon itself: shown');

    await t.tap(find.byKey(const ValueKey('midi-reverb')));
    await _settle(t);
    for (final r in midiReverbs) {
      expect(find.text(r), r == 'Hall 1' ? findsNWidgets(2) : findsOneWidget);
    }
    await t.tap(find.text('Pan delay'));
    await _settle(t);
    expect(sent(), ['grove set synth reverb 8']);
    expect(find.text('Pan delay'), findsNothing, reason: 'closed; the Recon has not said it yet');

    await t.tap(find.byKey(const ValueKey('midi-thru')));
    expect(sent(), ['grove set synth thru off']);
    await _say(t, [_midiSet.replaceFirst('"thru":1', '"thru":0')]);
    await t.tap(find.byKey(const ValueKey('midi-thru')));
    expect(sent(), ['grove set synth thru on']);
    await t.tap(find.text('Stop all'));
    expect(sent(), ['grove set synth stop']);

    await t.tap(find.text('Port mode'));
    await _settle(t);
    for (final (label, mode) in [('Auto', 'auto'), ('Laser RX', 'laser-rx'), ('Laser TX', 'laser-tx'), ('Synth', 'synth'), ('MIDI', 'midi')]) {
      await t.tap(find.widgetWithText(Btn, label));
      await t.pump();
      expect(sent(), ['grove mode $mode']);
    }
    expect(find.textContaining('played in on GPIO9 (white)'), findsOneWidget);
    await t.tapAt(const Offset(200, 60));
    await _settle(t);

    // what the unit could not do, said for a while and gone by itself
    await _say(t, ['ERR grove set: the C5 is not reading the port']);
    expect(find.text('Not done: the C5 is not reading the port'), findsOneWidget);
    expect(t.takeException(), isNull);
  });

  testWidgets('over the whole screen: opened and left by its button, Esc or the unit pulled out, its keys let go', (t) async {
    final link = await _app(t, [_synthPort, _synthSet]);
    final system = <String>[];
    t.binding.defaultBinaryMessenger.setMockMethodCallHandler(SystemChannels.platform, (c) async {
      system.add('${c.method} ${c.arguments}');
      return null;
    });
    addTearDown(() => t.binding.defaultBinaryMessenger.setMockMethodCallHandler(SystemChannels.platform, null));
    final open = find.byKey(const ValueKey('senseMax')), close = find.byKey(const ValueKey('senseMaxClose'));
    await t.tap(open);
    await _settle(t);
    expect(close, findsOneWidget);
    expect(system, contains('SystemChrome.setEnabledSystemUIMode SystemUiMode.immersiveSticky'));
    expect(system.where((c) => c.startsWith('SystemChrome.setPreferredOrientations')).single, contains('landscapeLeft'), reason: 'turned sideways: more keys');
    // the octave moved here is the tab's too
    await t.tap(find.widgetWithText(Btn, 'Octave').last);
    await t.pump();
    final g = await t.startGesture(_keyAt(t, 62));
    expect(_synths(link), ['grove set synth on 62 100']);
    system.clear();
    await t.sendKeyEvent(LogicalKeyboardKey.escape);
    await _settle(t);
    expect(close, findsNothing);
    expect(_synths(link).last, 'grove set synth off 62', reason: 'the page gone, its key is let go');
    expect(system, contains('SystemChrome.setEnabledSystemUIMode SystemUiMode.edgeToEdge'));
    await g.up();
    expect((t.widget(find.byKey(const ValueKey('midi-keys-0'))) as dynamic).first, 60);
    await t.tap(open);
    await _settle(t);
    await t.tap(close);
    await _settle(t);
    expect((open.evaluate().length, close.evaluate().length), (1, 0));
    // pulled out with its page over the screen
    await t.tap(open);
    await _settle(t);
    await _say(t, ['SENSOR {"port":"none"}']);
    expect(find.text('No MIDI unit on the Grove port'), findsOneWidget);
    await t.tap(find.text('Close'));
    await _settle(t);
    expect(find.byType(GroveMidiView), findsNothing);
    expect(t.takeException(), isNull);
  });

  testWidgets('a serial unit not named yet: PORT MODE for a Unit MIDI with no keyboard', (t) async {
    final link = await _app(t, ['SENSOR {"port":"uart","rx":9,"tx":8,"baud":31250,"unit":"SERIAL"}']);
    await t.tap(find.text('Port mode'));
    await _settle(t);
    await t.tap(find.widgetWithText(Btn, 'MIDI'));
    expect(_synths(link), ['grove mode midi']);
    await _say(t, [_byHand, _midiSet]);
    await t.tapAt(const Offset(200, 60)); // over the sheet: closed
    await _settle(t);
    expect(find.byType(GroveMidiView), findsOneWidget);
    expect(find.text('NOT PLUGGED IN'), findsOneWidget);
    expect(find.byKey(const ValueKey('midi-keys-0')), findsOneWidget, reason: 'it opens on the keys');
    expect(t.takeException(), isNull);
  });

  final many = [for (var i = 0; i < 16; i++) 49 + i * 2].join(',');
  final units = <String, List<String>>{
    'synth': [_synthPort, _synthSet.replaceFirst('"rev":0', '"rev":8')],
    'midi': [_midiPort, _midiSet.replaceFirst('"prog":49', '"prog":120'), _midiIn],
    'midi-full': [_midiPort, _midiSet, 'SENSOR {"s":"midi","a":0,"n":1234567,"mch":16,"msg":"CONTROL 119: 127","keys":[$many],"bpm":300}'],
    'midi-quiet': [_midiPort, _midiSet],
    'midi-away': [_byHand, _midiSet],
  };

  /// Every page of [unit] on view now, whole; the keys and pads big enough for a finger.
  Future<void> pages(WidgetTester t, String unit, String tag) async {
    final view = find.byType(GroveMidiView);
    expect(view, findsOneWidget);
    for (final page in MidiPage.values) {
      if (page == MidiPage.played && unit == 'synth') continue;
      midiPage.value = page;
      await t.pump();
      await t.pump(const Duration(milliseconds: 300));
      await _snap(t, '$tag-$unit-${page.name}');
      _fits(t, view, '$tag $unit ${page.name}');
      if (page == MidiPage.keys) {
        final k = find.byKey(const ValueKey('midi-keys-0'));
        final size = t.getSize(k), whites = (t.widget(k) as dynamic).whites as int;
        expect(size.height, greaterThanOrEqualTo(80), reason: '$tag $unit: a key a finger can play');
        expect(size.width / whites, greaterThanOrEqualTo(34), reason: '$tag $unit: a key a finger can play');
      }
      if (page == MidiPage.pads) {
        for (var i = 0; i < midiPads.length; i++) {
          expect(t.getSize(find.byKey(ValueKey('midi-pad-$i'))).shortestSide, greaterThanOrEqualTo(36), reason: '$tag $unit pad $i');
        }
      }
    }
    // refused: said under the page, which still fits
    await _say(t, ['SENSOR {"s":"grove","err":"no synth unit"}']);
    _fits(t, view, '$tag $unit refused');
    Board.I.ctl.sensors.setErr = '';
    await t.pump(const Duration(seconds: 1));
  }

  for (final (w, h, scale) in _sizes) {
    testWidgets('$w x $h, text x$scale: every page of both units fits whole, in its tab and over the screen, and every sheet', (t) async {
      final tag = '${w.toInt()}x${h.toInt()}${scale > 1 ? 'x$scale' : ''}';
      await _app(t, const [], w: w, h: h, scale: scale);
      for (final MapEntry(key: unit, value: lines) in units.entries) {
        await _say(t, ['SENSOR {"port":"none"}', ...lines]);
        await pages(t, unit, tag);
        // over the whole screen: the same pages, and everything there is to set
        await t.tap(find.byKey(const ValueKey('senseMax')));
        await _settle(t);
        final bars = _bars.value;
        _bars.value = bars.copyWith(bottom: 0);
        await pages(t, unit, '$tag-max');
        for (final k in ['midi-instrument', 'midi-volume', 'midi-reverb', if (unit != 'synth') 'midi-thru']) {
          expect(find.byKey(ValueKey(k)), findsOneWidget, reason: '$tag $unit: $k');
        }
        expect(find.text('Stop all'), findsOneWidget, reason: '$tag $unit');
        expect(find.text('Port mode'), findsOneWidget, reason: '$tag $unit');
        await t.tap(find.byKey(const ValueKey('senseMaxClose')));
        _bars.value = bars;
        await _settle(t);
        expect(find.byKey(const ValueKey('senseMax')), findsOneWidget);
      }
      // the sheets, over the Unit MIDI's sound
      midiPage.value = MidiPage.sound;
      await t.tap(find.byKey(const ValueKey('senseMax')));
      await _settle(t);
      final sheet = find.byType(BottomSheet);
      Future<void> over(Finder on, String name, {bool scrolls = false, Future<void> Function()? more}) async {
        await t.tap(on);
        await _settle(t);
        expect(sheet, findsOneWidget, reason: name);
        await _snap(t, '$tag-sheet-$name');
        _fits(t, sheet, '$tag $name', scrolls: scrolls);
        await more?.call();
        Navigator.of(t.element(sheet)).pop();
        await _settle(t);
        expect(sheet, findsNothing, reason: name);
      }

      await over(find.byKey(const ValueKey('midi-instrument')), 'families', more: () async {
        for (var f = 0; f < midiFams.length; f++) {
          await t.tap(find.byKey(ValueKey('midi-fam-$f')));
          await t.pump(const Duration(milliseconds: 300));
          if (f == 10) {
            await t.pump(const Duration(seconds: 2)); // the last tap's ripple gone
            await _snap(t, '$tag-sheet-family');
          }
          _fits(t, sheet, '$tag ${midiFams[f]}');
          await t.tap(find.text(midiFams[f].toUpperCase()));
          await t.pump(const Duration(milliseconds: 300));
        }
      });
      await over(find.byKey(const ValueKey('midi-reverb')), 'reverb');
      await over(find.text('Port mode'), 'port-mode', scrolls: true);
    });
  }

  for (final (w, h, scale) in _sideways) {
    testWidgets('a phone turned sideways, $w x $h, text x$scale: the pages over the screen fit whole, with more keys', (t) async {
      final tag = '${w.toInt()}x${h.toInt()}${scale > 1 ? 'x$scale' : ''}';
      // opened upright, then turned
      await _app(t, units['midi']!, w: h, h: w, scale: scale);
      await t.tap(find.byKey(const ValueKey('senseMax')));
      await _settle(t);
      t.view.physicalSize = Size(w * 2, h * 2);
      _bars.value = const EdgeInsets.only(left: 32);
      await _settle(t);
      for (final MapEntry(key: unit, value: lines) in units.entries) {
        await _say(t, ['SENSOR {"port":"none"}', ...lines]);
        await pages(t, unit, '$tag-max');
        for (final k in ['midi-instrument', 'midi-volume', 'midi-reverb', if (unit != 'synth') 'midi-thru']) {
          expect(find.byKey(ValueKey(k)), findsOneWidget, reason: '$tag $unit: $k');
        }
        expect(find.text('Stop all'), findsOneWidget, reason: '$tag $unit');
        expect(find.text('Port mode'), findsOneWidget, reason: '$tag $unit');
      }
    });
  }

  testWidgets('its pages in every one of the Recon\'s themes: lit in its accent', (t) async {
    addTearDown(() => applyReconTheme(0));
    await _app(t, [_synthPort, _synthSet]);
    for (final (i, theme) in reconThemes.indexed) {
      pickReconTheme(i);
      midiPage.value = MidiPage.keys;
      await t.pump(const Duration(milliseconds: 300));
      final g = await t.startGesture(_keyAt(t, 60, k: 1));
      await t.pump();
      final paint = t.widget<CustomPaint>(find.descendant(of: find.byKey(const ValueKey('midi-keys-1')), matching: find.byType(CustomPaint)));
      final canvas = TestRecordingCanvas();
      paint.painter!.paint(canvas, const Size(380, 200));
      final inks = {
        for (final call in canvas.invocations)
          for (final a in call.invocation.positionalArguments)
            if (a is Paint) a.color.toARGB32(),
      };
      expect(inks, contains(theme.accent.toARGB32()), reason: theme.name);
      if (i % 4 == 1) await _snap(t, 'theme-${theme.name}');
      await g.up();
      await t.pump();
    }
    pickReconTheme(0);
    await t.pump(const Duration(milliseconds: 300));
  });
}
