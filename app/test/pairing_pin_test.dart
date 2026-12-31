// Settings > Pairing PIN (views/pairing_pin.dart): the PIN of the board linked here, a Recon's or an
// OUI SPY's, whichever is connected. What each says of it (`blepin`), firmware from before it too; one
// set goes quietly and is believed only once the board has answered; back to the board's own way; three
// wrong ones typed; nothing to set with no board, or through the dashboard; the PIN never in the app's
// console; nothing cut short on a small phone with large letters.
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/console_view.dart' as console;
import 'package:ouispy_mesh/views/pairing_pin.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;
import 'ouispy_board_test.dart' show blueTlm, reconTlm;

/// The app's own fonts, so "cut short" means what it means on a phone.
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

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);

  late Model m;
  late FakeLink link;
  final said = <String>[];

  setUp(() {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    said.clear();
    m.toasts.listen(said.add);
    link = FakeLink();
  });
  tearDown(() {
    Board.I.detach();
    Board.I.reset();
  });

  LocalMesh on(String tlm) {
    final mesh = LocalMesh(m, link, store: MeshStore.test(null, false));
    Board.I.attach(mesh);
    Board.I.feed(tlm);
    return mesh;
  }

  Future<void> show(WidgetTester t, {double w = 412, double h = 900, double text = 1}) async {
    t.view.physicalSize = Size(w * 2, h * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: MediaQuery(
          data: MediaQueryData(size: Size(w, h), textScaler: TextScaler.linear(text)),
          child: Scaffold(body: ListView(children: const [PairingPinSettings()])),
        ),
      ),
    );
    await t.pump(const Duration(milliseconds: 50));
  }

  Future<void> heard(WidgetTester t, String line) async {
    Board.I.feed(line);
    await t.pump(const Duration(milliseconds: 300));
  }

  Future<void> done(WidgetTester t) async {
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 4));
  }

  final field = find.byKey(const ValueKey('pairing-pin-field'));
  List<String> pinLines() => [for (final l in link.sent) if (l.startsWith('blepin')) l];
  // greyed out: the field takes no taps
  bool off(WidgetTester t) => t.widgetList<IgnorePointer>(find.ancestor(of: field, matching: find.byType(IgnorePointer))).any((w) => w.ignoring);

  void nothingCut(WidgetTester t) {
    expect(t.takeException(), isNull);
    for (final p in t.renderObjectList<RenderParagraph>(find.byType(RichText))) {
      expect(p.didExceedMaxLines, isFalse, reason: 'cut short: "${p.text.toPlainText()}"');
    }
  }

  test("what a board says of its PIN, read: the owner's own, the board's, held; firmware from before it", () {
    BlePin p(String l) => BlePin.parse(l)!;
    expect((p('OK blepin 246810 own').pin, p('OK blepin 246810 own').own, p('OK blepin 246810 own').held), ('246810', true, false));
    expect((p('OK blepin 246810 own held').own, p('OK blepin 246810 own held').held), (true, true));
    expect((p('OK blepin 123456 default').pin, p('OK blepin 123456 default').own), ('123456', false));
    expect((p('OK blepin screen').pin, p('OK blepin screen').own), ('', false));
    expect((p('OK blepin 123456').own, p('OK blepin 246810').own), (false, true), reason: 'an OUI SPY from before: the number alone');
    for (final l in ['ERR blepin: 6 digits, not starting with 0', 'OK blepin', 'OK blepin 12345', 'OK blepin 1234567 own', 'OK blename hidden "x"', 'OK blepin 246810 theirs']) {
      expect(BlePin.parse(l), isNull, reason: l);
    }
    expect(BlePin.why('246810'), '');
    expect([for (final s in ['', '12345', '1234567', '12345a', '-12345']) BlePin.why(s)], everyElement('A PIN is 6 digits'));
    expect(BlePin.why('012345'), 'A PIN cannot start with 0');

    final b = Board();
    b.feed('OK blepin 246810 own');
    expect((b.ctl.blePin!.pin, b.ctl.blePinHeard), ('246810', 1));
    b.feed('ERR blepin: 6 digits, not starting with 0');
    expect((b.ctl.blePin!.pin, b.ctl.blePinErr, b.ctl.blePinHeard), ('246810', '6 digits, not starting with 0', 2), reason: 'refused: what it had stays');
    b.feed('OK blepin screen');
    expect((b.ctl.blePin!.pin, b.ctl.blePinErr), ('', ''));
    b.reset();
    expect(b.ctl.blePin, isNull, reason: "another link: not the last board's");
  });

  test("the PIN is in no line of the app's console", () {
    final b = Board();
    for (final l in ['OK blepin 246810 own', 'OK blepin 246810 own held', 'OK blepin 246810', 'blepin 246810']) {
      b.feed(l);
      expect(b.lines.last!.line, isNot(contains('246810')), reason: l);
      expect(console.redact(l), isNot(contains('246810')), reason: l);
      expect(console.redact('> $l'), isNot(contains('246810')), reason: l);
    }
    expect(console.redact('OK blepin screen'), 'OK blepin screen');
    expect(console.redact('ERR blepin: 6 digits, not starting with 0'), 'ERR blepin: 6 digits, not starting with 0');
  });

  testWidgets('no board: greyed out, nothing sent', (t) async {
    await show(t);
    expect(find.text('No board connected'), findsOneWidget);
    expect(off(t), isTrue);
    expect(find.byType(IconButton), findsNothing);
    nothingCut(t);
    await t.pump(const Duration(seconds: 12));
    expect(link.sent, isEmpty);
    await done(t);
  });

  testWidgets('a Recon: asked once, a new one each time; its own set quietly, hidden until asked for, and back', (t) async {
    final mesh = on(reconTlm);
    await show(t);
    expect(pinLines(), ['blepin']);
    expect(find.text('Asking the Recon'), findsOneWidget);
    expect(off(t), isTrue, reason: 'nothing to set before it has said');
    await heard(t, 'OK blepin screen');
    expect(find.text('A new one each time'), findsOneWidget);
    expect(find.text('Recon 49709C'), findsOneWidget, reason: 'which board it is');
    expect(off(t), isFalse);
    expect(find.text('Back to a new one each time'), findsNothing, reason: 'it has none of its own');

    // no PIN: said, and nothing sent
    for (final (bad, why) in [('', 'A PIN is 6 digits'), ('12345', 'A PIN is 6 digits'), ('012345', 'A PIN cannot start with 0')]) {
      await t.enterText(field, bad);
      await t.tap(find.text('Set'));
      await t.pump();
      expect(said.last, why, reason: bad);
    }
    await t.enterText(field, '');
    await t.enterText(field, '24x68-109');
    expect(t.widget<TextField>(field).controller!.text, '246810', reason: 'digits alone, six of them');
    expect(pinLines(), ['blepin']);

    await t.tap(find.text('Set'));
    await t.pump();
    expect(pinLines(), ['blepin', 'blepin 246810']);
    expect(find.text('A new one each time'), findsOneWidget, reason: 'not believed before the Recon has answered');
    await heard(t, 'OK blepin 246810 own');
    await t.pump(const Duration(milliseconds: 200));
    expect(said.last, 'PIN set. Phones paired already stay paired');
    expect(t.widget<TextField>(field).controller!.text, '');
    expect(find.text('Your own'), findsOneWidget);
    expect(find.textContaining('246810'), findsNothing, reason: 'hidden until asked for');
    await t.tap(find.byTooltip('Show it'));
    await t.pump();
    expect(find.text('Your own: 246810'), findsOneWidget);
    await t.tap(find.byTooltip('Hide it'));
    await t.pump();
    expect(find.textContaining('246810'), findsNothing);
    expect(mesh.console.ring.where((c) => c.line.contains('246810')), isEmpty, reason: 'the line that set it is not in the console');
    nothingCut(t);

    await t.tap(find.text('Back to a new one each time'));
    await t.pump();
    expect(pinLines().last, 'blepin -');
    await heard(t, 'OK blepin screen');
    await t.pump(const Duration(milliseconds: 200));
    expect(find.text('A new one each time'), findsOneWidget);
    expect(said.last, 'The Recon shows a new PIN for every pairing again');
    await done(t);
  });

  testWidgets('an OUI SPY: 123456 until its own is set, and back to it', (t) async {
    on(blueTlm);
    await show(t);
    expect(find.text('Asking the OUI SPY'), findsOneWidget);
    await heard(t, 'OK blepin 123456 default');
    expect(find.text('123456'), findsOneWidget);
    expect(find.text('OUI SPY 759A74'), findsOneWidget);
    expect(find.textContaining('until you set your own'), findsOneWidget);
    expect(find.textContaining('Back to'), findsNothing);
    await t.enterText(field, '908172');
    await t.testTextInput.receiveAction(TextInputAction.done);
    await t.pump();
    expect(pinLines().last, 'blepin 908172');
    await heard(t, 'OK blepin 908172 own');
    await t.pump(const Duration(milliseconds: 200));
    expect(find.text('Your own'), findsOneWidget);
    await t.tap(find.text('Back to 123456'));
    await t.pump();
    expect(pinLines().last, 'blepin 123456', reason: 'firmware from before takes the number, not "none"');
    await heard(t, 'OK blepin 123456 default');
    await t.pump(const Duration(milliseconds: 200));
    expect(said.last, 'The PIN is 123456 again');
    expect(find.text('123456'), findsOneWidget);
    await done(t);
  });

  testWidgets('three wrong ones typed: said, in amber, what happens until then and what to do', (t) async {
    on(reconTlm);
    await show(t);
    await heard(t, 'OK blepin 246810 own held');
    expect(find.textContaining('the Recon shows a new one on its screen until a phone pairs. Set yours again'), findsOneWidget);
    expect(off(t), isFalse);
    nothingCut(t);
    await done(t);
    Board.I.detach();
    Board.I.reset();
    link = FakeLink();
    on(blueTlm);
    await show(t);
    await heard(t, 'OK blepin 246810 own held');
    expect(find.textContaining('no new phone can pair. Set the PIN again, or restart the OUI SPY'), findsOneWidget);
    await done(t);
  });

  testWidgets('firmware from before: asked three times, then what to do; a board that has none is not asked', (t) async {
    on(reconTlm);
    await show(t);
    for (var i = 0; i < 4; i++) {
      await t.pump(const Duration(seconds: 3));
    }
    expect(pinLines(), ['blepin', 'blepin', 'blepin']);
    expect(find.text('Needs newer firmware'), findsOneWidget);
    expect(find.textContaining('Update it on the Firmware page to set your own'), findsOneWidget);
    expect(off(t), isTrue);
    await t.pump(const Duration(seconds: 12));
    expect(pinLines().length, 3, reason: 'no more asks on that link');
    nothingCut(t);
    // the link again, on newer firmware: asked afresh
    Board.I.detach();
    link = FakeLink();
    on(reconTlm);
    await t.pump(const Duration(milliseconds: 300));
    expect(pinLines(), ['blepin']);
    await heard(t, 'OK blepin screen');
    expect(find.text('A new one each time'), findsOneWidget);
    await done(t);

    Board.I.detach();
    Board.I.reset();
    link = FakeLink();
    on('TLM {"v":1,"id":"AD5484","role":"remote","mode":"scan","mesh":1,"ch":4,"n":2,"kind":"detector","nodes":[]}');
    await show(t);
    await t.pump(const Duration(seconds: 12));
    expect(find.text('No PIN on this board'), findsOneWidget);
    expect(pinLines(), isEmpty);
    await done(t);
  });

  testWidgets('refused, or no answer: said, and what it had stays', (t) async {
    on(reconTlm);
    await show(t);
    await heard(t, 'OK blepin screen');
    await t.enterText(field, '246810');
    await t.tap(find.text('Set'));
    await t.pump();
    await heard(t, 'ERR blepin: not saved');
    await t.pump(const Duration(milliseconds: 200));
    expect(said.last, 'PIN not set: not saved');
    expect(t.widget<TextField>(field).controller!.text, '246810', reason: 'typed once is enough');
    await t.tap(find.text('Set'));
    for (var i = 0; i < 40; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(said.last, 'No answer from the Recon: the PIN may not be set');
    expect(find.text('A new one each time'), findsOneWidget);
    await done(t);
  });

  testWidgets('nothing cut short or run over on a small phone with large letters, whatever it says', (t) async {
    for (final (tlm, lines) in [
      (reconTlm, ['', 'OK blepin screen', 'OK blepin 246810 own', 'OK blepin 246810 own held']),
      (blueTlm, ['', 'OK blepin 123456 default', 'OK blepin 246810 own', 'OK blepin 246810 own held']),
    ]) {
      on(tlm);
      for (final (w, text) in [(320.0, 1.0), (320.0, 1.6), (412.0, 1.3)]) {
        await show(t, w: w, h: 1200, text: text);
        for (final l in lines) {
          if (l.isNotEmpty) await heard(t, l);
          nothingCut(t);
        }
        if (find.byTooltip('Show it').evaluate().isNotEmpty) {
          await t.tap(find.byTooltip('Show it'));
          await t.pump();
          nothingCut(t);
        }
        await done(t);
      }
      Board.I.detach();
      Board.I.reset();
    }
  });

  testWidgets('it is in Settings itself, under the connections', (t) async {
    on(reconTlm);
    t.view.physicalSize = const Size(412 * 2, 2400 * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const SettingsView()));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('PAIRING PIN'), findsOneWidget);
    expect(t.getTopLeft(find.text('PAIRING PIN')).dy, greaterThan(t.getTopLeft(find.text('Board over Bluetooth')).dy));
    expect(t.getTopLeft(find.text('PAIRING PIN')).dy, lessThan(t.getTopLeft(find.text('RECON GPS')).dy));
    await done(t);
  });
}
