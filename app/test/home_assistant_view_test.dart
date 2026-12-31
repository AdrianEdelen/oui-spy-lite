// Home Assistant in Settings itself, on a phone-sized screen and the Mac's: no page of its own
// (the user, 2026-11-27: "connectors should not be its own kindof menu. all that in main
// settings"). Off by default, its switch right there and the rest only while it is on; on, it
// asks for a broker when there is none, keeps the password out of sight (in secure storage, the
// field emptied), lets TLS move the port, asks before Positions goes on, greys out geofence
// crossings without Positions, says how the link is going (connected, refused, a certificate not
// trusted, with a way to trust it), lists what Home Assistant gets, and cuts no text short.
// With MCP_PNG_DIR set, each state is saved there as a PNG in the app's own fonts.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/home_assistant.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/mqtt_lite.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

final _shot = GlobalKey();
final _pngDir = Platform.environment['MCP_PNG_DIR'];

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

void _screen(WidgetTester t, {double width = 412, double height = 915, double dpr = 2.625}) {
  t.view.physicalSize = Size(width * dpr, height * dpr);
  t.view.devicePixelRatio = dpr;
  addTearDown(t.view.reset);
  if (_pngDir != null) debugDisableShadows = false; // drawn as on the phone ([_done] puts it back)
}

/// Everything in [_shot] (or the part of it in [crop]) as a PNG in MCP_PNG_DIR.
Future<void> _snap(WidgetTester t, String name, {Rect? crop}) async {
  final dir = _pngDir;
  if (dir == null) return;
  await t.pump(const Duration(milliseconds: 300));
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    var img = await b.toImage(pixelRatio: 2);
    // the part asked for, inside what was drawn
    final c = crop?.intersect(Offset.zero & b.size);
    if (c != null) {
      final src = Rect.fromLTRB(c.left * 2, c.top * 2, c.right * 2, c.bottom * 2);
      final rec = ui.PictureRecorder();
      Canvas(rec).drawImageRect(img, src, Rect.fromLTWH(0, 0, src.width, src.height), Paint()..filterQuality = FilterQuality.high);
      img = await rec.endRecording().toImage(src.width.round(), src.height.round());
    }
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// The header's art, loaded before a snapshot.
Future<void> _art(WidgetTester t) async {
  if (_pngDir == null) return;
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    for (final a in ['header', 'title', 'moon', 'mtns', 'mtns-land', 'topo']) {
      await precacheImage(AssetImage('assets/art/$a.png'), ctx);
    }
  });
  await t.pump();
}

Widget _frame(Widget home) => RepaintBoundary(
  key: _shot,
  child: MaterialApp(debugShowCheckedModeBanner: false, theme: buildTheme(), home: home),
);

/// The app, and a connector of its own never attached to a model: it never connects, so the
/// page's states are set by hand.
Future<HomeAssistant> _app() async {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  final h = HomeAssistant.I = HomeAssistant();
  await h.load();
  return h;
}

Finder _sw(String id) => find.byKey(ValueKey('ha-switch-$id'));
Switch _switch(WidgetTester t, String id) => t.widget<Switch>(_sw(id));

/// Every text on screen drew all of itself: none cut short or ellipsized.
void _nothingCut(WidgetTester t) {
  for (final p in t.renderObjectList<RenderParagraph>(find.byType(RichText))) {
    expect(p.didExceedMaxLines, isFalse, reason: 'cut short: "${p.text.toPlainText()}"');
  }
}

Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 2));
  debugDisableShadows = true;
}


/// Settings' own list.
Finder get _list => find.byType(Scrollable).first;

/// Settings, as the app opens it.
Future<void> _settings(WidgetTester t) async {
  await t.pumpWidget(_frame(const SettingsView()));
  await t.pump(const Duration(milliseconds: 300));
  await _art(t);
}

/// [f] scrolled onto the screen, the list at rest there: while a list moves its rows take no taps.
Future<void> _to(WidgetTester t, Finder f) async {
  final pos = t.state<ScrollableState>(_list).position;
  for (var i = 0; i < 3 && f.hitTestable().evaluate().isEmpty; i++) {
    await t.scrollUntilVisible(f, 300, scrollable: _list);
    for (var j = 0; j < 20 && pos.isScrollingNotifier.value; j++) {
      await t.pump(const Duration(milliseconds: 100));
    }
  }
  await t.pump(const Duration(milliseconds: 300));
}

/// [text] typed into the field [key], then the field left, as a tap on the next thing leaves it
/// (a focused field keeps scrolling the list back to its caret).
Future<void> _type(WidgetTester t, String key, String text) async {
  final f = find.byKey(ValueKey(key));
  await _to(t, f);
  await t.enterText(f, text);
  FocusManager.instance.primaryFocus?.unfocus();
  await t.pump(const Duration(milliseconds: 300));
}

/// From the top of [a] to the bottom of [b], the screen's width.
Rect _span(WidgetTester t, Finder a, Finder b, {double over = 20, double under = 20}) =>
    Rect.fromLTRB(0, t.getRect(a).top - over, t.view.physicalSize.width / t.view.devicePixelRatio, t.getRect(b).bottom + under);

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);

  testWidgets('Settings has Home Assistant in place, off by default: its switch, what it is, the rest only while on; no page of its own', (t) async {
    _screen(t, height: 1300);
    await _app();
    await _settings(t);
    await _to(t, _sw('on'));
    expect(find.text('HOME ASSISTANT'), findsOneWidget, reason: 'its own section of Settings');
    expect(_switch(t, 'on').value, isFalse, reason: 'off by default');
    expect(find.text('Off: nothing leaves this phone for Home Assistant.'), findsOneWidget);
    expect(find.textContaining('under one device: OUI SPY Recon phone.'), findsOneWidget, reason: 'what it does, said while off');
    for (final k in ['ha-host', 'ha-user', 'ha-pass']) {
      expect(find.byKey(ValueKey(k)), findsNothing, reason: '$k: the broker only while on');
    }
    expect(_sw('positions'), findsNothing);
    expect(find.text('Connectors and data'), findsNothing, reason: 'no connectors page to open either');
    await t.drag(_list, const Offset(0, 200));
    await t.pump(const Duration(milliseconds: 600));
    _nothingCut(t);
    await _snap(t, 'settings-home-assistant-entry', crop: _span(t, find.text('HOME ASSISTANT'), find.textContaining('under one device'), over: 150, under: 40));
    await _done(t);
  });

  testWidgets('Home Assistant in Settings: off until switched on, then the broker and its login, Positions asked for, the states', (t) async {
    _screen(t, height: 2400);
    final h = await _app();
    await _settings(t);
    await _to(t, _sw('on'));
    expect(_switch(t, 'on').value, isFalse);
    expect(find.textContaining('Off: nothing goes to Home Assistant.'), findsNothing, reason: 'the switch says it; no status line while off');

    // on with no broker: it says what is missing, and the rest of it is there
    await t.tap(_sw('on'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 300));
    expect(h.on, isTrue);
    expect(h.state, HaState.setup);
    expect(find.textContaining('On, with no broker yet: type its address below.'), findsOneWidget);
    expect(find.text('HOME ASSISTANT BROKER'), findsOneWidget);
    expect(_switch(t, 'positions').value, isFalse, reason: 'positions off until asked for');
    for (final k in ['alerts', 'drones', 'fpv']) {
      expect(_switch(t, k).value, isTrue, reason: k);
    }
    expect(_switch(t, 'mesh').value, isFalse, reason: 'the mesh is no detection: off until asked for');
    // a crossing says where something is: greyed out, no taps, without Positions
    expect(_switch(t, 'geofence').onChanged, isNull);
    expect(_switch(t, 'geofence').value, isFalse);
    expect(find.textContaining('switch Positions on for it'), findsOneWidget);
    expect(find.textContaining('Never the wardrive'), findsOneWidget);
    await _to(t, find.text('HOME ASSISTANT'));
    _nothingCut(t);
    await _snap(t, 'settings-ha-on', crop: _span(t, find.text('HOME ASSISTANT'), find.textContaining('Never the wardrive')));

    // the broker: TLS moves the port (and back); the password goes to secure storage, the field empties
    await _type(t, 'ha-host', 'homeassistant.local');
    await _to(t, _sw('tls'));
    await t.tap(_sw('tls'));
    await t.pump();
    expect(find.widgetWithText(TextField, '8883'), findsOneWidget);
    await t.tap(_sw('tls'));
    await t.pump();
    expect(find.widgetWithText(TextField, '1883'), findsOneWidget);
    await _type(t, 'ha-user', 'ouispy');
    await _type(t, 'ha-pass', 'a-long-secret-1');
    await _to(t, find.text('Save and connect'));
    await t.tap(find.text('Save and connect'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 300));
    expect((h.host, h.port, h.tls, h.user, h.hasPassword), ('homeassistant.local', 1883, false, 'ouispy', true));
    expect(await const FlutterSecureStorage().read(key: 'ha.pass'), 'a-long-secret-1');
    expect(t.widget<TextField>(find.byKey(const ValueKey('ha-pass'))).controller!.text, isEmpty, reason: 'never shown back');
    expect(find.text('Saved: type a new one to replace it'), findsOneWidget);
    expect(find.text('Forget the login'), findsOneWidget);
    final prefs = await SharedPreferences.getInstance();
    expect(prefs.getKeys().map((k) => '${prefs.get(k)}'), isNot(contains('a-long-secret-1')));

    // Positions asks first: cancelled, nothing changes; granted, the geofence can go
    await _to(t, _sw('positions'));
    await t.tap(_sw('positions'));
    await t.pump();
    expect(find.text('Send positions to Home Assistant?'), findsOneWidget);
    await _snap(t, 'settings-ha-positions-confirm', crop: t.getRect(find.byType(AlertDialog)).inflate(24));
    await t.tap(find.text('Cancel'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 400)); // the dialog gone
    expect(h.positions, isFalse);
    await t.tap(_sw('positions'));
    await t.pump();
    await t.tap(find.text('Send positions'));
    await t.pump();
    await t.pump(const Duration(milliseconds: 300));
    expect(h.positions, isTrue);
    expect(_switch(t, 'geofence').onChanged, isNotNull);
    expect(_switch(t, 'geofence').value, isTrue);

    // connected, with what it has sent
    h
      ..state = HaState.connected
      ..events = 12
      ..notifyListeners();
    await t.pump();
    expect(find.textContaining('Connected to homeassistant.local:1883. 12 events sent.'), findsOneWidget);
    expect(find.text('OUI SPY Recon phone'), findsOneWidget);
    expect(find.textContaining('Detection, Drone, FPV video, Geofence: each fires on a new one'), findsOneWidget);
    expect(find.textContaining('Alert active, Tracker nearby, Drone nearby, FPV video on the air, Board linked'), findsOneWidget);
    expect(find.textContaining('Devices detected, Alerts in the last hour, Drones in the air, Last detection'), findsOneWidget);
    await _to(t, find.textContaining('Rate limits'));
    _nothingCut(t);
    await _snap(t, 'settings-ha-connected', crop: _span(t, find.text('IN HOME ASSISTANT'), find.textContaining('Rate limits')));

    // refused: the reason in words, and when it tries again
    h
      ..state = HaState.refused
      ..error = 'wrong user name or password'
      ..retryAt = DateTime.now().millisecondsSinceEpoch / 1000 + 300
      ..notifyListeners();
    await t.pump();
    expect(find.textContaining('Refused by homeassistant.local:1883: wrong user name or password. Trying again in 5 minutes, or on Save.'), findsOneWidget);
    await _to(t, find.text('HOME ASSISTANT'));
    _nothingCut(t);
    await _snap(t, 'settings-ha-refused', crop: _span(t, find.text('HOME ASSISTANT'), find.textContaining('Refused by')));

    // a TLS broker with a certificate of its own: what it is, and a way to trust it
    h
      ..state = HaState.untrusted
      ..error = 'the broker\'s certificate is not one this phone trusts'
      ..untrusted = const MqttUntrusted(
        '3F:A2:9C:11:5B:07:E4:D8:22:90:6A:C1:4E:7B:33:0D:9F:58:A6:12:C7:E3:41:B8:6D:2A:95:F0:0C:7E:18:B4',
        'CN=homeassistant.local',
      )
      ..notifyListeners();
    await t.pump();
    expect(find.text('Trust this certificate'), findsOneWidget);
    expect(find.textContaining('SHA-256 3F:A2:9C'), findsOneWidget);
    await _to(t, find.text('Trust this certificate'));
    _nothingCut(t);
    await _snap(t, 'settings-ha-untrusted', crop: _span(t, find.text('HOME ASSISTANT BROKER'), find.text('Trust this certificate'), under: 30));
    await _done(t);
  });

  testWidgets('the Mac: its own words, and no text cut short on a wide window', (t) async {
    _screen(t, width: 1100, height: 2200, dpr: 2);
    final h = await _app();
    h
      ..on = true
      ..host = '100.101.102.103'
      ..state = HaState.connected
      ..events = 3
      ..notifyListeners();
    await _settings(t);
    await _to(t, find.text('OUI SPY Recon Mac'));
    expect(find.text('On: the kinds switched on below go to Home Assistant as they happen.'), findsOneWidget);
    expect(find.textContaining('secure storage on this Mac'), findsOneWidget);
    _nothingCut(t);
    await _done(t);
  }, variant: TargetPlatformVariant.only(TargetPlatform.macOS));
}
