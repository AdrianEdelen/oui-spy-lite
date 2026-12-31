// The foxhunt map as the hunt itself, the hybrid (the user: "Why does this open to this mode and
// not the map hybrid. Map hybrid still needs the vibration and pulse too", and "We can easily
// switch between walk and spin modes"): every Foxhunt lands on it with the hunt running, never
// FIND IT; its strip beats a flat pulse faster as the signal rises, BUZZ in step with it, the big
// dBm, the last two minutes on a tap; WALK / SPIN, SPIN a spin sweep on the board with its turn's
// progress and its fan on the map after, back to WALK by itself; greyed with the reason with no
// IMU; with no board that hunts, the app's own readings and walk, said so. A narrow phone with
// large text. Made-up devices and places throughout.
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart' show FlutterMap;
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fox_buzz.dart';
import 'package:ouispy_mesh/data/fox_hunt.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/fox_app_hunt.dart';
import 'package:ouispy_mesh/views/fox_heat.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/fox_map.dart' show foxNoWayText;
import 'package:ouispy_mesh/views/fox_strip.dart';
import 'package:ouispy_mesh/views/foxhunt_view.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show MeCaret;
import 'package:ouispy_mesh/views/proximity_view.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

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

const _mac = 'D4:11:22:33:44:07';
const _lat0 = 10.0, _lon0 = 20.0;
const _reconTlm = 'TLM {"v":1,"id":"A1B2C3","role":"solo","mode":"scan","mesh":0,"ch":6,"kind":"reconblue","app":"foxhunter","nodes":[]}';
const _spyTlm = 'TLM {"v":1,"id":"C0FFEE","role":"solo","mode":"scan","mesh":0,"ch":6,"kind":"ouispyblue","app":"foxhunter","nodes":[]}';
const _foxIdle = 'FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":false,"led":true}';
const _foxOn = 'FOX {"target":"$_mac","rssi":-58,"ago":300,"tracking":true,"buzzer":false,"led":true}';

double get _wall => DateTime.now().millisecondsSinceEpoch / 1000;

late FakeBackend fake;

/// The app on a phone ([w] x [h]); a Recon on the link ([tlm], none with ''), Foxhunter idle.
Future<void> _app(WidgetTester t, {double w = 412, double h = 915, String tlm = _reconTlm}) async {
  t.view.physicalSize = Size(w * 3, h * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  final m = Model();
  final st = Settings();
  App.I = App.forTest(m, st, Dashboard(m, st));
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final tmp = Directory.systemTemp.createTempSync('foxhybrid');
  addTearDown(() => tmp.deleteSync(recursive: true));
  PathProviderPlatform.instance = _Paths(tmp);
  final onError = FlutterError.onError;
  FlutterError.onError = (d) {
    if (d.library == 'image resource service') return; // no tiles in a test
    onError?.call(d);
  };
  addTearDown(() => FlutterError.onError = onError);
  Wardrive.I.devices.clear();
  FoxAppHunt.I.reset();
  addTearDown(FoxAppHunt.I.reset);
  FoxHunt.I.fitInline = true;
  fake = FakeBackend();
  Board.I.attach(fake);
  if (tlm.isNotEmpty) {
    await t.runAsync(() async {
      fake.feed(tlm);
      fake.feed(_foxIdle);
      await pump();
    });
  }
  fake.sent.clear();
}

Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  Board.I.detach();
  Board.I.reset();
  await t.pump(const Duration(seconds: 6));
}

Future<void> _frames(WidgetTester t, [int n = 10]) async {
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

Widget _page(Widget home, {double text = 1}) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  builder: (context, child) => MediaQuery(data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(text)), child: child!),
  home: home,
);

String _sweep(String state, {int turned = 0, bool imu = true}) =>
    'FOXSWEEP {"state":"$state","imu":$imu,"fix":${state == 'done'},"bearing":90,"peak":-50,"floor":-80,"width":30,"contrast":30,"quality":"GOOD","cover":${turned ~/ 4},"turned":$turned,"n":40,"rel":${turned % 360},"turn":0,"rate":20,"bin_deg":5,"bins":[],"smooth":[]}';

String _geo({double? brg}) =>
    'FOXGEO {"pos":true,"lat":$_lat0,"lon":$_lon0,"acc":4,"north":${brg != null},"how":"walk","north_age":30,"true_bearing":${brg ?? 'null'},"est":null,"lines":[{"lat":$_lat0,"lon":$_lon0,"brg":${brg ?? 'null'},"width":30,"q":"GOOD","ago":1}]}';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('every Foxhunt lands on the foxhunt map, the hunt running, never FIND IT', () {
    testWidgets('a wardriven device\'s sheet: Foxhunt hunts it there and then, on its foxhunt map', (t) async {
      await _app(t);
      final d = WdDevice(_mac, 'ble')
        ..name = 'Shed sensor'
        ..lat = _lat0
        ..lon = _lon0
        ..last = _wall;
      await t.pumpWidget(_page(Scaffold(body: Builder(builder: (c) => TextButton(onPressed: () => wardriveDeviceSheet(c, d), child: const Text('open'))))));
      await t.tap(find.text('open'));
      await _frames(t);
      await t.scrollUntilVisible(find.text('Foxhunt'), 200, scrollable: find.descendant(of: find.byType(DraggableScrollableSheet), matching: find.byType(Scrollable)).first);
      await t.drag(find.byType(DraggableScrollableSheet), const Offset(0, -200));
      await _frames(t, 3);
      await t.tap(find.ancestor(of: find.text('Foxhunt'), matching: find.byType(InkWell)).first);
      await _frames(t);
      expect(fake.sent, contains('fox target $_mac'), reason: 'the hunt started');
      expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _mac, reason: 'the foxhunt map on it');
      expect(find.byType(ProximityView), findsNothing, reason: 'not FIND IT');
      await _done(t);
    });

    testWidgets('Devices > Hunt: the line over the tabs while it hunts, and a MAC typed in: the foxhunt map', (t) async {
      await _app(t);
      await _feed(t, [_foxOn]);
      await t.pumpWidget(_page(const Scaffold(body: FoxhuntView())));
      await t.pump(const Duration(milliseconds: 500));
      await t.tap(find.textContaining('hunting $_mac'));
      await _frames(t);
      expect(find.byType(FoxHuntMapPage), findsOneWidget);
      expect(find.byType(ProximityView), findsNothing);
      Navigator.of(t.element(find.byType(FoxHuntMapPage))).pop();
      await _frames(t);
      // a MAC by hand: hunted there and then, never asked (it takes the running hunt's place)
      await t.tap(find.text('MAC'));
      await _frames(t);
      await t.enterText(find.byType(TextField).last, 'd4:11:22:33:44:08');
      await t.tap(find.text('Save'));
      await _frames(t);
      expect(find.byType(AlertDialog), findsNothing, reason: 'no question');
      expect(fake.sent, contains('fox target D4:11:22:33:44:08'));
      expect(App.I.m.toastedLately('Stopped hunting $_mac; hunting D4:11:22:33:44:08'), isTrue);
      expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, 'D4:11:22:33:44:08');
      expect(find.byType(ProximityView), findsNothing);
      await _done(t);
    });
  });

  group('the pulse: faster as the signal rises, BUZZ in step with it', () {
    testWidgets('a beat each foxBeatEvery of the signal, the ring each time, the phone buzzing on each one BUZZ is on, none it is off', (t) async {
      await _app(t, tlm: '');
      var rssi = -50;
      final a = FoxAppHunt(heard: (_) => (rssi, 'mesh', _wall), where: (_) => null)..start(_mac);
      Future<(int, int)> beats(bool buzz, Duration d) async {
        final b0 = FoxHuntStrip.debugBeats, z0 = FoxHuntStrip.debugBuzzes;
        await t.pumpWidget(_page(Scaffold(body: FoxHuntStrip(hunt: a, buzz: buzz, heat: true, onBuzz: () {}, onHeat: () {}))));
        a.watch(true);
        for (var e = Duration.zero; e < d; e += const Duration(milliseconds: 100)) {
          await t.pump(const Duration(milliseconds: 100));
        }
        a.watch(false);
        await t.pumpWidget(const SizedBox());
        return (FoxHuntStrip.debugBeats - b0, FoxHuntStrip.debugBuzzes - z0);
      }

      const span = Duration(seconds: 8);
      final (strong, strongBuzz) = await beats(true, span);
      final every = foxBeatEvery(-50).inMilliseconds;
      expect(strong, inInclusiveRange(span.inMilliseconds ~/ every - 2, span.inMilliseconds ~/ every + 1), reason: 'a beat each $every ms at -50 dBm');
      expect(strongBuzz, strong, reason: 'BUZZ on: a buzz on every beat, in step');
      rssi = -88;
      final (weak, weakBuzz) = await beats(false, span);
      expect(weak, lessThan(strong), reason: 'weaker: slower');
      expect(weak, greaterThan(0));
      expect(weakBuzz, 0, reason: 'BUZZ off: the ring alone');
      await _done(t);
    });
  });

  group('WALK / SPIN', () {
    testWidgets('SPIN asks the board for a spin, shows the turn as it goes, lands its fan on the map, then back to WALK by itself', (t) async {
      await _app(t);
      await _feed(t, [_foxOn]);
      await t.pumpWidget(_page(const FoxHuntMapPage()));
      await _frames(t, 6);
      expect(find.byKey(const ValueKey('huntModes')), findsOneWidget, reason: 'always there while it hunts');
      fake.sent.clear();
      await t.tap(find.text('SPIN'));
      await _frames(t, 2);
      expect(fake.sent, contains('fox sweep start'));
      await _feed(t, [_sweep('sweeping', turned: 180)]);
      await _frames(t, 4);
      expect(fake.sent, contains('fox sweep'), reason: 'its progress asked for, as the sweep panel does');
      expect(find.byKey(const ValueKey('spinProgress')), findsOneWidget);
      expect(t.widget<Text>(find.byKey(const ValueKey('spinLine'))).data, 'Turn slowly round with the yagi: 180° of 360°.');
      // done, north known: its fan on the map, and back to WALK, said so
      await _feed(t, [_sweep('done', turned: 360), _geo(brg: 45)]);
      await _frames(t, 6);
      expect(find.byKey(const ValueKey('spinProgress')), findsNothing, reason: 'back to WALK');
      expect(t.widget<Text>(find.byKey(const ValueKey('spinLine'))).data, startsWith('Spin done: it points 045° true (north east).'));
      expect(FoxHunt.I.scene.spins, isNotEmpty, reason: 'the spin on the map');
      expect(foxHeatOf(FoxHunt.I.scene).at(17).inferred, isNotEmpty, reason: 'its fan in the heat');
      // SPIN again, then WALK while it turns: the spin stopped
      await t.tap(find.text('SPIN'));
      await _frames(t, 2);
      await _feed(t, [_sweep('sweeping', turned: 40)]);
      await _frames(t, 2);
      fake.sent.clear();
      await t.tap(find.text('WALK'));
      await _frames(t, 2);
      expect(fake.sent, contains('fox sweep stop'));
      expect(find.byKey(const ValueKey('spinProgress')), findsNothing);
      await _done(t);
    });

    testWidgets('no IMU (an OUI SPY): SPIN greyed with the reason, never hidden', (t) async {
      await _app(t, tlm: _spyTlm);
      await _feed(t, [_foxOn]);
      await t.pumpWidget(_page(const FoxHuntMapPage()));
      await _frames(t, 6);
      expect(find.text('SPIN'), findsOneWidget, reason: 'there');
      expect(t.widget<Text>(find.byKey(const ValueKey('spinLine'))).data, 'Spins need the Recon\'s IMU: the OUI SPY has none.');
      fake.sent.clear();
      await t.tap(find.text('SPIN'), warnIfMissed: false);
      await _frames(t, 2);
      expect(fake.sent.where((l) => l.startsWith('fox sweep')), isEmpty, reason: 'greyed: it takes no taps');
      await _done(t);
    });
  });

  testWidgets('no board that hunts: the app\'s own readings and walk on the same map, said so, SPIN greyed; nothing sent', (t) async {
    await _app(t, tlm: '');
    var now = _wall;
    final a = FoxAppHunt(heard: (_) => (-62, 'mesh', now), where: (ts) => (lat: _lat0 + (ts - now) * 0.00001, lon: _lon0, acc: 4.0))..start(_mac);
    await t.pumpWidget(_page(FoxHuntMapPage(mac: _mac, hunt: a)));
    for (var i = 0; i < 6; i++) {
      now += 1;
      await t.pump(const Duration(seconds: 1));
    }
    expect(find.byKey(const ValueKey('foxMapAppLine')), findsOneWidget);
    expect(t.widget<Text>(find.byKey(const ValueKey('huntMeterDbm'))).data, '-62', reason: 'the app\'s own reading');
    expect(a.scene.pts, isNotEmpty, reason: 'the walk the app logs from the phone\'s GPS');
    expect(a.scene.pts.every((p) => p.gsrc == 'app'), isTrue);
    expect(t.widget<Text>(find.byKey(const ValueKey('spinLine'))).data, 'Spins need a Recon on this phone, with its yagi.');
    expect(foxNoWayText(), 'No direction yet: walk, and the arrow points the way you go', reason: 'no Recon: the phone\'s course its only way');
    expect(fake.sent, isEmpty, reason: 'nothing sent to a board');
    await _done(t);
  });

  testWidgets('a narrow phone, large text: the strip and WALK / SPIN fit, closed and opened, the dBm big, you the caret, nothing runs off', (t) async {
    await _app(t, w: 360, h: 780);
    await _feed(t, [_foxOn]);
    await t.runAsync(() async {
      Wardrive.I.gotFixAt(const WdFix(_lat0, _lon0, 4), _wall);
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await t.pumpWidget(_page(const FoxHuntMapPage(), text: 1.6));
    await _frames(t, 6);
    expect(t.takeException(), isNull);
    expect(find.byWidgetPredicate((w) => w is CustomPaint && w.painter is MeCaret), findsOneWidget, reason: 'you: the caret, its size its own whatever the text');
    // standing, no way known: the line on the map wraps, whole, inside the map and the screen
    final noWay = find.byKey(const ValueKey('foxNoWay'));
    expect(noWay, findsOneWidget);
    final line = t.widget<Text>(find.descendant(of: noWay, matching: find.byType(Text)));
    expect((line.maxLines, line.overflow), (null, null), reason: 'never cut short');
    final box = t.getRect(noWay), map = t.getRect(find.byType(FlutterMap));
    expect(box.left >= map.left - 0.5 && box.right <= map.right + 0.5 && box.bottom <= map.bottom + 0.5, isTrue, reason: 'on the map');
    expect(box.right, lessThanOrEqualTo(360.5), reason: 'on the screen');
    expect(box.height, greaterThan(30), reason: 'it wraps at 1.6x text rather than run off');
    // walking east: the GPS's course gives the way, the caret outlined along it, the line gone
    await t.runAsync(() async {
      Wardrive.I.gotFixAt(const WdFix(_lat0, _lon0 + 0.00002, 4, 1.6, 90), _wall + 1);
      await Future<void>.delayed(const Duration(milliseconds: 20));
    });
    await _frames(t, 4);
    expect(noWay, findsNothing, reason: 'a way known: the line gone');
    final caret = t.widget<CustomPaint>(find.byWidgetPredicate((w) => w is CustomPaint && w.painter is MeCaret)).painter as MeCaret;
    expect((caret.deg, caret.solid), (90.0, false), reason: 'outlined along the course');
    for (final k in ['huntMeterDbm', 'huntModes']) {
      final r = t.getRect(find.byKey(ValueKey(k)));
      expect(r.right, lessThanOrEqualTo(360.5), reason: '$k on the screen');
    }
    expect(t.widget<Text>(find.byKey(const ValueKey('huntMeterDbm'))).style!.fontSize, greaterThanOrEqualTo(26));
    // opened: the last two minutes under it
    await t.tap(find.byKey(const ValueKey('huntMeter')));
    await _frames(t, 2);
    expect(find.byKey(const ValueKey('huntTrace')), findsOneWidget);
    expect(t.takeException(), isNull, reason: 'opened, still nothing runs off');
    await t.tap(find.byKey(const ValueKey('huntMeter')));
    await _frames(t, 2);
    expect(find.byKey(const ValueKey('huntTrace')), findsNothing);
    await _done(t);
  });
}
