// The moon held in the header steps through the Recon's twelve themes, as the Recon's bottom
// button held on its main menu does: the next one at once, another every 0.6 s while held, none
// once let go, each picked as in Settings > Theme (kept for the next launch, on the whole app at
// once), a light tick each; round from the last to the first; a tap changes nothing. While the
// app follows the Recon each step goes to it too, and its answers to the steps are let go by for
// a moment (each would come back after the next step and pull the app back a theme).
import 'package:flutter/gestures.dart' show kLongPressTimeout;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/theme_picker.dart';
import 'package:shared_preferences/shared_preferences.dart';

Future<Settings> _settings() async {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final s = Settings();
  await s.load();
  return s;
}

/// The header on a phone; the ticks the moon asks of the phone go into [ticks].
Future<Settings> _frame(WidgetTester t, List<String> ticks) async {
  t.view.physicalSize = const Size(1236, 2400);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  late Settings s;
  await t.runAsync(() async => s = await _settings());
  final m = Model();
  App.I = App.forTest(m, s, Dashboard(m, s));
  t.binding.defaultBinaryMessenger.setMockMethodCallHandler(SystemChannels.platform, (call) async {
    if (call.method == 'HapticFeedback.vibrate') ticks.add(call.arguments as String);
    return null;
  });
  addTearDown(() => t.binding.defaultBinaryMessenger.setMockMethodCallHandler(SystemChannels.platform, null));
  await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(backgroundColor: C.bg, body: ReconFrame(pulse: const AlwaysStoppedAnimation(0), body: const SizedBox()))));
  await t.pump();
  return s;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  tearDown(() {
    applyReconTheme(0);
    themeClock = DateTime.now;
  });

  testWidgets('held, the moon steps through the themes: the next at once, another every 0.6 s, none once let go', (t) async {
    final ticks = <String>[];
    final s = await _frame(t, ticks);
    expect(reconTheme.value, 0);
    // a finger's room round the moon, the moon at its middle
    expect(t.getSize(find.byType(MoonHold)), const Size(48, 48));
    expect(t.getCenter(find.byType(MoonHold)), t.getCenter(find.byType(Moon)));
    final g = await t.startGesture(t.getCenter(find.byType(Moon)));
    await t.pump(kLongPressTimeout);
    expect(reconTheme.value, 1, reason: 'the next one as soon as it is held');
    expect(s.theme, 'NEON', reason: 'kept, as a Settings pick');
    expect(C.accent, reconThemes[1].accent, reason: 'on the whole app at once');
    expect(ticks, ['HapticFeedbackType.selectionClick']);
    await t.pump(MoonHold.every);
    expect(reconTheme.value, 2);
    await t.pump(MoonHold.every);
    expect(reconTheme.value, 3);
    expect(s.theme, 'GRID');
    await g.up();
    await t.pump(const Duration(seconds: 3));
    expect(reconTheme.value, 3, reason: 'let go: no more steps');
    expect(ticks, hasLength(3), reason: 'a light tick each step, nothing else');
    expect(find.byType(Dialog), findsNothing);
    expect(find.byType(SnackBar), findsNothing);
    await t.pump(const Duration(seconds: 5)); // the model's change timers run out
  });

  testWidgets('a tap on the moon changes nothing', (t) async {
    final ticks = <String>[];
    final s = await _frame(t, ticks);
    await t.tap(find.byType(Moon));
    await t.pump(const Duration(seconds: 2));
    expect(reconTheme.value, 0);
    expect(s.theme, 'RECON');
    expect(ticks, isEmpty);
    await t.pump(const Duration(seconds: 5));
  });

  testWidgets('a screen reader: the moon says the theme and how to step it; its long press steps once', (t) async {
    final h = t.ensureSemantics();
    final ticks = <String>[];
    await _frame(t, ticks);
    final moon = find.bySemanticsLabel('Theme RECON');
    expect(moon, findsOneWidget);
    expect(t.getSemantics(moon), matchesSemantics(label: 'Theme RECON', hint: 'Hold the moon to step through the themes', hasLongPressAction: true));
    t.semantics.longPress(find.semantics.byLabel('Theme RECON'));
    await t.pump(const Duration(seconds: 2));
    expect(reconTheme.value, 1);
    expect(find.bySemanticsLabel('Theme NEON'), findsOneWidget, reason: 'it says the new one');
    h.dispose();
    await t.pump(const Duration(seconds: 5));
  });

  test('round from the last theme to the first', () async {
    final s = await _settings();
    applyReconTheme(reconThemes.length - 1);
    stepAppTheme(s, send: (_) async => true);
    expect(reconTheme.value, 0);
    expect(s.theme, 'RECON');
  });

  test("following the Recon: each step goes to it, its answers to the steps let go by for a moment; off, nothing goes", () async {
    final s = await _settings();
    var now = DateTime(2026, 12, 8, 21);
    themeClock = () => now;
    final sent = <String>[];
    Future<bool> recon(String line) async {
      sent.add(line);
      return true;
    }

    stepAppTheme(s, send: recon);
    stepAppTheme(s, send: recon);
    expect(sent, ['theme 2', 'theme 3']);
    expect(reconTheme.value, 2);
    // the Recon's answer to the first step, after the second
    now = now.add(const Duration(milliseconds: 700));
    followReconTheme(s, 'NEON');
    expect(reconTheme.value, 2, reason: 'not pulled back a theme');
    // past the quiet: the Recon's word is followed again (its own button, its Settings)
    now = now.add(stepQuiet);
    followReconTheme(s, 'NEON');
    expect(reconTheme.value, 1);
    // not following: a step stays in the app
    s.themeFollow = false;
    stepAppTheme(s, send: recon);
    expect(reconTheme.value, 2);
    expect(sent, hasLength(2));
  });
}
