// The foxhunt map maximized, its HUD over it (views/fox_hud.dart; the user: "make the foxhunt map
// screen maximizable. If it's maximized, it has a sweet HUD display on map with the foxhunting
// goodies"). MAX fills the screen with the map (no header, no strip, the phone's bars hidden);
// RESTORE, Back, or the hunt ending put the page back. The HUD: what is hunted, the big dBm with
// its pulse, the trend and BEST; WALK / SPIN with the spin's progress; BUZZ and HEAT; FOLLOW and
// FIT; the best guess and the strongest; the line while no way is known; STOP. Nothing of it over
// the middle where you are, on a phone held up or sideways, at 1.6x text; the map under it the very
// same map, nothing of it built again. Made-up devices and places throughout.
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart' show FlutterMap;
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fox_hunt.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/fox_app_hunt.dart';
import 'package:ouispy_mesh/views/fox_heat.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/fox_map.dart' show FoxMap, foxNoWayText;
import 'package:ouispy_mesh/views/fox_strip.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'fox_map_test.dart' show lat0, loopLines, lon0;
import 'recon_ctl_test.dart' show FakeBackend, pump;

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

const _mac = 'AA:BB:CC:DD:EE:FF';
const _reconTlm = 'TLM {"v":1,"id":"A1B2C3","role":"solo","mode":"scan","mesh":0,"ch":6,"kind":"reconblue","app":"foxhunter","nodes":[]}';
const _foxOn = 'FOX {"target":"aa:bb:cc:dd:ee:ff","rssi":-61,"ago":800,"tracking":true,"buzzer":false,"led":true}';
const _foxOff = 'FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":false,"led":true}';

double get _wall => DateTime.now().millisecondsSinceEpoch / 1000;

late FakeBackend fake;

/// The system's calls (the bars hidden and shown).
final _sys = <MethodCall>[];

/// The app on a phone ([w] x [h]): a Recon on the link hunting the transmitter at (lat0, lon0)
/// with Foxhunter, its walk round it taken; you standing on the map.
Future<void> _app(WidgetTester t, {double w = 412, double h = 915}) async {
  t.view.physicalSize = Size(w * 3, h * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  final m = Model();
  final st = Settings();
  App.I = App.forTest(m, st, Dashboard(m, st));
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final tmp = Directory.systemTemp.createTempSync('foxhud');
  addTearDown(() => tmp.deleteSync(recursive: true));
  PathProviderPlatform.instance = _Paths(tmp);
  final onError = FlutterError.onError;
  FlutterError.onError = (d) {
    if (d.library == 'image resource service') return; // no tiles in a test
    onError?.call(d);
  };
  addTearDown(() => FlutterError.onError = onError);
  _sys.clear();
  TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(SystemChannels.platform, (c) async {
    _sys.add(c);
    return null;
  });
  addTearDown(() => TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(SystemChannels.platform, null));
  Wardrive.I.devices.clear();
  FoxAppHunt.I.reset();
  addTearDown(FoxAppHunt.I.reset);
  FoxHunt.I.fitInline = true;
  fake = FakeBackend();
  Board.I.attach(fake);
  final lines = loopLines(4);
  fake.onSend = (l) {
    if (l.startsWith('fox track since')) fake.feed('OK fox track 4 0 ${lines.length} 0 0');
  };
  await t.runAsync(() async {
    fake.feed(_reconTlm);
    fake.feed(_foxOn);
    await Board.I.foxTrackAsk();
    for (final l in lines) {
      fake.feed(l);
    }
    fake.feed('OK fox track 4 ${lines.length} ${lines.length} 0 0');
    Wardrive.I.gotFixAt(const WdFix(lat0 - 0.0001, lon0 + 0.0001, 4), _wall);
    await pump();
  });
  await t.runAsync(FoxHunt.I.refit);
  fake.sent.clear();
}

Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  Board.I.detach();
  Board.I.reset();
  await t.pump(const Duration(seconds: 6));
}

Future<void> _frames(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

Future<void> _feed(WidgetTester t, List<String> lines) => t.runAsync(() async {
  for (final l in lines) {
    fake.feed(l);
  }
  await pump();
});

Widget _page({double text = 1}) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  builder: (context, child) => MediaQuery(data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(text)), child: child!),
  home: const FoxHuntMapPage(),
);

/// The HUD's panels.
const _panels = ['hudMeter', 'hudTopEnd', 'hudModes', 'hudMapControls'];

/// The system bars as last asked for: 'immersiveSticky' (hidden) or 'edgeToEdge'.
String? _bars() {
  final c = _sys.where((c) => c.method == 'SystemChrome.setEnabledSystemUIMode').lastOrNull;
  return c == null ? null : '${c.arguments}'.split('.').last;
}

Future<void> _max(WidgetTester t) async {
  await t.tap(find.byKey(const ValueKey('foxMapMax')));
  await _frames(t);
}

/// The app's own fonts: the HUD measured as on a phone, not in the tests' block font.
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

/// No text in [f] ends in an ellipsis, fades or is clipped; one kept to a line shrinks to fit.
void _nothingCut(Finder f) {
  for (final e in find.descendant(of: f, matching: find.byType(Text)).evaluate()) {
    final w = e.widget as Text;
    final words = w.data ?? w.textSpan?.toPlainText() ?? '';
    expect(const [TextOverflow.ellipsis, TextOverflow.clip, TextOverflow.fade].contains(w.overflow), isFalse, reason: '"$words"');
    if (w.maxLines != null && words.length > 12) expect(e.findAncestorWidgetOfExactType<FittedBox>(), isNotNull, reason: '"$words" kept to ${w.maxLines} lines');
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);

  testWidgets('MAX fills the screen with the map, the HUD over it, the bars hidden; RESTORE and Back put the page back, the very same map, nothing of it built again', (t) async {
    await _app(t);
    await t.pumpWidget(_page());
    await _frames(t);
    expect(find.text('FOXHUNT MAP'), findsOneWidget, reason: 'the page, its header');
    expect(find.byKey(const ValueKey('mapRow:hunt')), findsOneWidget);
    final map0 = t.state(find.byType(FoxMap)), fm0 = t.state(find.byType(FlutterMap)), strip0 = t.state(find.byType(FoxHuntStrip));
    final heat = foxHeatOf(FoxHunt.I.scene), builds = heat.builds;
    expect(find.byType(FoxHeatLayer), findsOneWidget, reason: 'HEAT on');
    // MAX
    await _max(t);
    expect(find.text('FOXHUNT MAP'), findsNothing, reason: 'no header');
    expect(find.byKey(const ValueKey('mapRow:hunt')), findsNothing, reason: 'no strip round it');
    expect(find.byKey(const ValueKey('foxRow')), findsNothing);
    expect(find.byKey(const ValueKey('foxMapStop')), findsNothing, reason: 'no buttons under it');
    expect(find.byKey(const ValueKey('foxWords')), findsNothing);
    for (final k in _panels) {
      expect(find.byKey(ValueKey(k)), findsOneWidget, reason: k);
    }
    expect(_bars(), 'immersiveSticky', reason: 'the phone\'s bars hidden');
    final screen = Offset.zero & t.view.physicalSize / t.view.devicePixelRatio;
    expect(t.getRect(find.byType(FlutterMap)), screen, reason: 'the map the whole screen');
    expect(identical(t.state(find.byType(FoxMap)), map0), isTrue, reason: 'the very same map, moved');
    expect(identical(t.state(find.byType(FlutterMap)), fm0), isTrue);
    expect(identical(t.state(find.byType(FoxHuntStrip)), strip0), isTrue, reason: 'the strip too: its pulse and spin as they were');
    expect(foxHeatOf(FoxHunt.I.scene), same(heat));
    expect(heat.builds, builds, reason: 'no grid worked out again');
    expect(find.byType(FoxHeatLayer), findsOneWidget, reason: 'the heat drawn as ever');
    // RESTORE
    await t.tap(find.byKey(const ValueKey('foxMapRestore')));
    await _frames(t);
    expect(find.text('FOXHUNT MAP'), findsOneWidget, reason: 'the page as it was');
    expect(find.byKey(const ValueKey('mapRow:hunt')), findsOneWidget);
    expect(find.byKey(const ValueKey('hudMeter')), findsNothing);
    expect(_bars(), 'edgeToEdge', reason: 'the bars back');
    expect(identical(t.state(find.byType(FlutterMap)), fm0), isTrue);
    // MAX, then Back: the page back, not away from it
    await _max(t);
    expect(find.byKey(const ValueKey('hudMeter')), findsOneWidget);
    await t.state<NavigatorState>(find.byType(Navigator)).maybePop();
    await _frames(t);
    expect(find.byType(FoxHuntMapPage), findsOneWidget, reason: 'Back: still on the page');
    expect(find.text('FOXHUNT MAP'), findsOneWidget, reason: 'as it was');
    expect(_bars(), 'edgeToEdge');
    expect(identical(t.state(find.byType(FlutterMap)), fm0), isTrue);
    expect(heat.builds, builds);
    await _done(t);
  });

  testWidgets('the HUD\'s goodies: what is hunted, the big dBm and its pulse, BEST; WALK / SPIN with the spin\'s progress; BUZZ and HEAT; FOLLOW and FIT; the best guess and the strongest; the line while no way is known; STOP puts the page back', (t) async {
    await _app(t);
    await t.pumpWidget(_page());
    await _frames(t);
    await _max(t);
    final meter = find.byKey(const ValueKey('hudMeter'));
    expect(find.descendant(of: meter, matching: find.text(_mac)), findsOneWidget, reason: 'what is hunted');
    expect(find.descendant(of: meter, matching: find.byKey(const ValueKey('huntMeterDbm'))), findsOneWidget, reason: 'the big dBm');
    expect(t.widget<Text>(find.byKey(const ValueKey('huntMeterDbm'))).style!.fontSize, greaterThanOrEqualTo(26));
    expect(find.descendant(of: meter, matching: find.byKey(const ValueKey('huntPulse'))), findsOneWidget, reason: 'the pulse ring');
    expect(find.descendant(of: meter, matching: find.textContaining('BEST')), findsOneWidget);
    final beats = FoxHuntStrip.debugBeats;
    await t.pump(const Duration(seconds: 2));
    expect(FoxHuntStrip.debugBeats, greaterThan(beats), reason: 'the pulse beating in the HUD');
    // the line while no way is known (standing, no heading yet)
    expect(find.byKey(const ValueKey('foxNoWay')), findsOneWidget);
    expect(find.descendant(of: find.byKey(const ValueKey('foxNoWay')), matching: find.text(foxNoWayText())), findsOneWidget);
    expect(foxNoWayText(), 'No direction yet: walk a few steps with the Recon pointing ahead');
    await _feed(t, ['HDG {"deg":135,"rel":2,"north":"walk","age":8,"still":false}']);
    await _frames(t, 3);
    expect(find.byKey(const ValueKey('foxNoWay')), findsNothing, reason: 'a heading: the line gone');
    // the best guess and the strongest
    final controls = find.byKey(const ValueKey('hudMapControls'));
    expect(find.descendant(of: controls, matching: find.text('STRONGEST')), findsOneWidget);
    expect(find.descendant(of: controls, matching: find.textContaining(RegExp('ESTIMATE|ROUGH|NO FIX'))), findsOneWidget);
    // FOLLOW and FIT
    expect(find.descendant(of: controls, matching: find.text('FOLLOW')), findsOneWidget);
    await t.tap(find.descendant(of: controls, matching: find.text('FIT')));
    await _frames(t, 3);
    await t.tap(find.descendant(of: controls, matching: find.text('FOLLOW')));
    await _frames(t, 3);
    await t.tap(find.descendant(of: controls, matching: find.text('FOLLOW')));
    await _frames(t, 3);
    // BUZZ and HEAT
    final modes = find.byKey(const ValueKey('hudModes'));
    Color? textOf(String l) => t.widget<Text>(find.descendant(of: modes, matching: find.text(l))).style!.color;
    expect(textOf('BUZZ'), C.text, reason: 'on');
    final fm = t.widget<FlutterMap>(find.byType(FlutterMap));
    await t.tap(find.descendant(of: modes, matching: find.text('BUZZ')));
    await _frames(t, 2);
    expect(textOf('BUZZ'), C.silk, reason: 'off');
    expect(identical(t.widget<FlutterMap>(find.byType(FlutterMap)), fm), isTrue, reason: 'BUZZ: the map not built again');
    await t.tap(find.descendant(of: modes, matching: find.text('HEAT')));
    await _frames(t, 2);
    expect(find.byType(FoxHeatLayer), findsNothing, reason: 'HEAT off');
    await t.tap(find.descendant(of: modes, matching: find.text('HEAT')));
    await _frames(t, 2);
    expect(find.byType(FoxHeatLayer), findsOneWidget);
    // WALK / SPIN, the spin's progress
    fake.sent.clear();
    await t.tap(find.descendant(of: modes, matching: find.text('SPIN')));
    await _frames(t, 2);
    expect(fake.sent, contains('fox sweep start'));
    await _feed(t, [
      'FOXSWEEP {"state":"sweeping","imu":true,"fix":false,"bearing":0,"peak":-50,"floor":-80,"width":30,"contrast":30,"quality":"GOOD","cover":20,"turned":90,"n":40,"rel":90,"turn":0,"rate":20,"bin_deg":5,"bins":[],"smooth":[]}',
    ]);
    await _frames(t, 2);
    expect(find.descendant(of: modes, matching: find.byKey(const ValueKey('spinProgress'))), findsOneWidget, reason: 'the turn so far');
    expect(find.descendant(of: modes, matching: find.textContaining('90° of 360°')), findsOneWidget);
    fake.sent.clear();
    await t.tap(find.descendant(of: modes, matching: find.text('WALK')));
    await _frames(t, 2);
    expect(fake.sent, contains('fox sweep stop'));
    // STOP: the hunt ends, the page as it was, with Hunt again
    fake.sent.clear();
    await t.tap(find.byKey(const ValueKey('foxHudStop')));
    await _frames(t, 2);
    expect(fake.sent, contains('fox target -'));
    await _feed(t, [_foxOff]);
    await _frames(t);
    expect(find.byKey(const ValueKey('hudMeter')), findsNothing, reason: 'the hunt over: the page back');
    expect(find.byKey(const ValueKey('foxMapAgain')), findsOneWidget);
    expect(_bars(), 'edgeToEdge');
    // Hunt again: at once, never asked, said
    fake.sent.clear();
    await t.tap(find.byKey(const ValueKey('foxMapAgain')));
    await _frames(t, 2);
    expect(find.byType(AlertDialog), findsNothing);
    expect(fake.sent.where((l) => l.toLowerCase() == 'fox target ${_mac.toLowerCase()}'), hasLength(1));
    expect(App.I.m.toastedLately('Hunting $_mac'), isTrue);
    await _done(t);
  });

  for (final (w, h, text) in [(412.0, 915.0, 1.0), (360.0, 780.0, 1.6), (800.0, 360.0, 1.0), (780.0, 360.0, 1.6)]) {
    testWidgets('${w.round()} x ${h.round()} at ${text}x text: the HUD on the screen, nothing cut, nothing over the middle where you are', (t) async {
      // sideways: maximized held up, then turned
      final sideways = w > h;
      await _app(t, w: sideways ? h : w, h: sideways ? w : h);
      await t.pumpWidget(_page(text: text));
      await _frames(t);
      await _max(t);
      if (sideways) {
        t.view.physicalSize = Size(w * 3, h * 3);
        await _frames(t, 3);
      }
      expect(t.takeException(), isNull, reason: 'nothing runs off');
      final screen = Offset.zero & Size(w, h);
      final middle = Rect.fromCenter(center: screen.center, width: 120, height: 120);
      for (final k in [..._panels, 'foxNoWay']) {
        final f = find.byKey(ValueKey(k));
        expect(f, findsOneWidget, reason: k);
        final r = t.getRect(f);
        expect(screen.inflate(0.5).contains(r.topLeft) && screen.inflate(0.5).contains(r.bottomRight), isTrue, reason: '$k on the screen: $r');
        expect(r.overlaps(middle), isFalse, reason: '$k clear of the middle: $r');
        _nothingCut(f);
      }
      // no two panels on one another
      final rects = {for (final k in [..._panels, 'foxNoWay']) k: t.getRect(find.byKey(ValueKey(k)))};
      for (final a in rects.entries) {
        for (final b in rects.entries) {
          if (a.key.compareTo(b.key) < 0) expect(a.value.overlaps(b.value), isFalse, reason: '${a.key} and ${b.key}');
        }
      }
      await _done(t);
    });
  }
}
