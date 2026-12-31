import 'package:ouispy_mesh/views/adsb_module.dart';
// FREEDRIVER on the WARDRIVE page's live map (views/wardrive_view.dart, freedriver_view.dart FreedriverCar):
// the car at its top left, one switch with the Recon's own and its page's. The user: "we can toggle it on in
// wardrive screen top left of map? or if its enabled on the recon itself, it also is on the phone and vice
// versa". A tap sends `net on`, the next `net off`; held, or a right click, it opens its networks and switches
// nothing ("Long press in freedrive button in app opens up the freedrive list"); switched on the Recon, it is lit
// here by itself; with no Recon, an OUI SPY or firmware from before FREEDRIVER it is greyed, and a tap says why. While it is on, its
// networks are pins on the map, SESSION's or every one, and stay if the link drops on the way; one whose
// internet works is lime green in a ring of its own, its name and signal beside it, as a detection has ("the
// open network that has no confirmed portal and is connectible is lime green on map, and has an additional
// ring with some info like how detections is"). A tap on one opens all that is known of it, and how that is known.
// It covers nothing else over the map, on a phone, a small one and a desktop window, nor with the map maximized.
// WDFD_PNG_DIR=<dir> writes each as a PNG. Every position and name here is made up.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/gestures.dart' show kSecondaryButton;
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/net_finder.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/freedriver_view.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

import 'recon_ctl_test.dart' show FakeBackend;

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
}

/// The Recon's link, up or not.
class _Link implements LineLink {
  bool up = true;
  final _l = StreamController<String>.broadcast();
  final _s = StreamController<bool>.broadcast();
  @override
  String get name => 'fake';
  @override
  bool get open => up;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async {}
}

final _shot = GlobalKey();
final _pngDir = Platform.environment['WDFD_PNG_DIR'];
const _lat0 = 33.12, _lon0 = -112.64; // (a made-up town in the desert)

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

Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    for (final a in ['marker-car', 'marker-hawk', 'marker-hawk-halo']) {
      await precacheImage(AssetImage('assets/art/$a.png'), ctx);
    }
  });
  await t.pump();
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// The Recon's word on CHECK, and on a network it checked [age] s ago.
String _st(bool on) => 'NETST ${jsonEncode({'on': on ? 1 : 0, 'st': on ? 'idle' : 'off', 'ssid': '', 'n': 4, 'inet': 2, 'portal': 1, 'fail': 1, 'open': 3, 'rssi': -80, 'retry': 30})}';
String _net(int i, String ssid, String res, double north, double east, int age, {String? how}) =>
    'NET ${jsonEncode({'mac': 'aa:bb:cc:00:00:0$i', 'ssid': ssid, 'ch': 6, 'rssi': -61, 'res': res, 'ms': 2100, 'tries': 1, 'how': ?how, 'lat': _lat0 + north, 'lon': _lon0 + east, 'age': age})}';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();
  SharedPreferences.setMockInitialValues({});

  testWidgets('the car on the wardrive map: one switch with the Recon\'s, its networks on the map while it is on', (t) async {
    final m = Model();
    final s = Settings();
    final link = _Link();
    App.I = App.forTest(m, s, Dashboard(m, s))..ble = LocalMesh(m, link, store: MeshStore.test(null, false));
    final tmp = Directory.systemTemp.createTempSync('wdfd');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    final w = Wardrive.I;
    final now = DateTime.now().millisecondsSinceEpoch / 1000;
    await t.runAsync(() async {
      await _fonts();
      MacDb.factory = databaseFactoryFfi;
      MacDb.pathOverride = inMemoryDatabasePath;
      await w.load();
      await w.startSession(at: now - 1200);
      for (var i = 0; i < 60; i++) {
        final la = _lat0 + i * 0.00005, lo = _lon0 + (i % 7) * 0.00006;
        w.gotFixAt(WdFix(la, _lon0, 4), now - 1200 + i * 4);
        w.ingest({
          't': i % 3 == 0 ? 'ble' : 'wifi',
          'mac': '02:10:00:00:00:${i.toRadixString(16).padLeft(2, '0').toUpperCase()}',
          'rssi': -70,
          if (i % 3 != 0) ...{'ssid': 'net$i', 'ch': 6, 'sec': i % 5 == 0 ? 'open' : 'WPA2'},
          'lat': la,
          'lon': lo,
        }, ts: now - 1200 + i * 4);
      }
      await w.settle();
      await w.miles.settled();
    });
    if (_pngDir != null) debugDisableShadows = false;
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    final fake = FakeBackend();
    Board.I
      ..attach(fake)
      ..family = BoardFamily.recon
      ..nodeId = '49709C'
      ..ctl.wdOn = true
      ..ctl.wd = {'on': true, 'wifi': 400, 'ble': 100, 'zb': 0, 'fix': false, 'c5': 'scan', 'ch': '1,6,11'};
    final f = NetFinder.I;
    addTearDown(f.nets.clear);

    Future<void> settle([int n = 6]) async {
      for (var i = 0; i < n; i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
        await t.pump(const Duration(milliseconds: 80));
      }
    }

    Future<void> recon(List<String> lines) async {
      await t.runAsync(() async {
        lines.forEach(fake.feed);
        await Future<void>.delayed(Duration.zero);
      });
      await settle();
    }

    // the link as the app has it: up with the Recon's console, or gone (or another board's on it)
    Future<void> conn(bool up, {BoardFamily family = BoardFamily.recon}) async {
      link.up = up;
      Board.I.family = family;
      await t.runAsync(() async {
        f.attach(up && family == BoardFamily.recon ? fake.console : null);
        await f.load();
        await Future<void>.delayed(const Duration(milliseconds: 20));
      });
      await settle();
    }

    final car = find.byKey(const ValueKey('wd-car'));
    // as it is drawn: its word, and whether it is lit, there but not on, or greyed
    (String, String) look() {
      final img = t.widget<Image>(find.descendant(of: car, matching: find.byType(Image)));
      final word = t.widget<Text>(find.descendant(of: car, matching: find.byType(Text)));
      return (word.data!, img.color == C.accent ? 'lit' : img.color == C.silk ? 'there' : img.color == C.off ? 'greyed' : 'other');
    }

    String pins() => ([for (final p in t.widgetList<NetMark>(find.descendant(of: find.byType(FlutterMap), matching: find.byType(NetMark)))) p.group]..sort()).join(' ');
    // the ones whose internet works: named beside their pins, all in lime, each in a ring
    List<RedLabel> named() => [for (final l in t.widgetList<RedLabels>(find.byType(RedLabels))) for (final x in l.labels) if (x.color == C.lime) x];
    String names() => ([for (final x in named()) x.text.replaceAll('\n', ' / ')]..sort()).join(', ');
    List<CircleMarker> rings() => [for (final l in t.widgetList<CircleLayer>(find.byType(CircleLayer))) for (final c in l.circles) if (c.borderColor == C.lime) c];
    String sent() => [for (final l in fake.sent) if (l.startsWith('net o')) l].join(', '); // (its page and the link-up ask `net` alone)

    // whole, inside the map at its top left under the bar, and over nothing else
    void clear(String where) {
      final at = t.getRect(car), map = t.getRect(find.byType(FlutterMap)), hud = t.getRect(find.byKey(const ValueKey('wd-miles-hud')));
      expect((at.left - map.left, at.width, at.height), (8.0, 48.0, 48.0), reason: where);
      expect(at.top - map.top, inInclusiveRange(44, 110), reason: 'under the bar ($where)');
      expect(at.overlaps(hud), isFalse, reason: 'clear of the miles ($where)');
      var n = 0;
      for (final e in find.byType(Tooltip).evaluate()) {
        final ro = e.renderObject;
        if (ro is! RenderBox || !ro.hasSize || find.descendant(of: car, matching: find.byWidget(e.widget)).evaluate().isNotEmpty) continue;
        final r = ro.localToGlobal(Offset.zero) & ro.size;
        if (r.isEmpty) continue;
        n++;
        expect(r.overlaps(at), isFalse, reason: '"${(e.widget as Tooltip).message}" clear of the car ($where)');
      }
      expect(n, greaterThan(3), reason: 'the buttons looked at ($where)');
      for (final p in t.renderObjectList<RenderParagraph>(find.descendant(of: car, matching: find.byType(RichText)))) {
        expect(p.didExceedMaxLines, isFalse, reason: where);
      }
    }

    for (final (width, height, headerH, tabBarH, name) in [(360.0, 640.0, 240.0, 70.0, 'small'), (412.0, 915.0, 330.0, 80.0, 'phone'), (1280.0, 800.0, 96.0, 0.0, 'desktop')]) {
      t.view.physicalSize = Size(width * 2, height * 2);
      t.view.devicePixelRatio = 2;
      f.nets.clear();
      await conn(true);
      await recon([_st(false)]);
      await t.pumpWidget(
        RepaintBoundary(
          key: _shot,
          child: MaterialApp(
            key: ValueKey(name),
            debugShowCheckedModeBanner: false,
            theme: buildTheme(),
            home: Scaffold(
              backgroundColor: C.bg,
              body: Column(
                children: [
                  Container(height: headerH, color: C.panel),
                  const Expanded(child: WardriveView()),
                ],
              ),
              bottomNavigationBar: tabBarH > 0 ? Container(height: tabBarH, color: C.panel) : null,
            ),
          ),
        ),
      );
      await settle(8);

      final air=find.byKey(const ValueKey('wd-adsb')).hitTestable();
      final sea=find.byKey(const ValueKey('wd-ais')).hitTestable();
      expect(t.getRect(air).left,t.getRect(car).right+6);
      expect(t.getRect(sea).left,t.getRect(air).right+6);
      expect(t.getRect(sea).overlaps(t.getRect(find.byKey(const ValueKey('wd-miles-hud')))),false);
      if(name=='phone'){
        await t.longPress(air);
        await settle(10);
        expect(find.byType(AdsbModule), findsOneWidget);
        await t.tap(find.text('SETTINGS').last);
        await settle(4);
        expect(find.text('Aircraft on maps'),findsOneWidget);
        Navigator.of(t.element(find.byType(AdsbModule))).pop();
        await settle(10);
      }
      // off, as it is at every start: there, nothing of its on the map, nothing sent by itself
      expect(look(), ('OFF', 'there'), reason: name);
      clear(name);
      // held while off: its networks, and it stays off
      await t.longPress(car);
      await settle();
      expect(find.byType(FreedriverView), findsOneWidget, reason: '$name, held while off');
      Navigator.of(t.element(find.byType(FreedriverView))).pop();
      await settle(8);
      expect((sent(), look()), ('', ('OFF', 'there')), reason: '$name, held while off');
      expect(sent(), '', reason: 'only ever on by hand');
      await _snap(t, '$name-1-off');

      // a tap: on, here at once and on the Recon
      await t.tap(car);
      await settle();
      expect((sent(), look()), ('net on', ('ON', 'lit')), reason: name);
      await recon([
        _st(true),
        _net(1, 'Cafe Guest', 'inet', 0.0023, 0.0007, 40, how: 'h1j3a2d0o2d0o2'),
        _net(2, 'Hotel Lobby', 'portal', 0.0025, -0.0008, 60, how: 'h1j3a2d0r3d0r2'),
        _net(3, 'Old Router', 'nouplink', 0.0033, 0.0011, 80),
        _net(4, 'Cafe Yesterday', 'inet', 0.0035, -0.0009, 80000),
      ]);
      expect(look(), ('ON', 'lit'), reason: name);
      // SESSION: those checked since this wardrive began, the one with internet in lime, ringed, its name and
      // signal beside it; the others in their list's marks alone
      expect((pins(), names()), ('0 1 2', 'Cafe Guest / Internet works · -61 dBm'), reason: name);
      expect([for (final c in rings()) (c.radius, c.borderStrokeWidth, c.point.latitude, c.point.longitude)], [(16.0, 2.5, _lat0 + 0.0023, _lon0 + 0.0007)], reason: name);
      expect([for (final p in t.widgetList<NetMark>(find.descendant(of: find.byType(FlutterMap), matching: find.byType(NetMark)))) if (p.color == C.lime) p.group], [0], reason: name);
      final said = find.text('Cafe Guest\nInternet works · -61 dBm');
      expect(said, findsOneWidget, reason: name);
      for (final p in t.renderObjectList<RenderParagraph>(find.descendant(of: said, matching: find.byType(RichText)))) {
        expect(p.didExceedMaxLines, isFalse, reason: name);
      }
      expect(t.getRect(find.byType(FlutterMap)).contains(t.getRect(said).topLeft) && t.getRect(find.byType(FlutterMap)).contains(t.getRect(said).bottomRight), isTrue, reason: 'on the map ($name)');
      await _snap(t, '$name-2-on');
      // a tap on one: what is known of it, and how
      Finder known(String s) => find.descendant(of: find.byType(NetHow), matching: find.textContaining(s));
      await t.tap(find.byWidgetPredicate((w) => w is NetMark && w.group == 1));
      await settle();
      expect(find.byType(OpenNetSheet), findsOneWidget, reason: name);
      expect(known('a sign-in page'), findsOneWidget, reason: name);
      Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
      await settle();
      // and on the one that works, or its name: the same
      for (final at in [find.byWidgetPredicate((w) => w is NetMark && w.group == 0), said]) {
        await t.tap(at);
        await settle();
        expect(find.byType(OpenNetSheet), findsOneWidget, reason: name);
        expect(known('The test page and Google\'s check both loaded'), findsOneWidget, reason: name);
        Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
        await settle();
      }
      // Labels off: the names go, as the detections' do; the rings stay
      WdMapPrefs.I.set((p) => p.labels = false);
      await settle();
      expect((pins(), names(), rings().length), ('0 1 2', '', 1), reason: name);
      WdMapPrefs.I.set((p) => p.labels = true);
      await settle();
      // ALL: every one
      WdMapPrefs.I.set((p) => p.allWd = true);
      await settle(10);
      expect((pins(), names()), ('0 0 1 2', 'Cafe Guest / Internet works · -61 dBm, Cafe Yesterday / Internet works · -61 dBm'), reason: name);
      expect(rings().length, 2, reason: name);
      WdMapPrefs.I.set((p) => p.allWd = false);
      await settle(10);

      // held, or a right click: its networks, and the check as it was
      fake.sent.clear();
      for (final press in [() => t.longPress(car), () => t.tap(car, buttons: kSecondaryButton)]) {
        await press();
        await settle();
        expect(find.byType(FreedriverView), findsOneWidget, reason: name);
        expect(find.textContaining('hold for the list'), findsNothing, reason: 'the button\'s own words do not come up over it ($name)');
        Navigator.of(t.element(find.byType(FreedriverView))).pop();
        await settle(8);
        expect((sent(), look()), ('', ('ON', 'lit')), reason: name);
      }

      // maximized: the same car
      await t.tap(find.byTooltip('Full screen'));
      await settle(14); // (its page all the way in)
      expect((look(), pins()), (('ON', 'lit'), '0 1 2'), reason: '$name, maximized');
      clear('$name, maximized');
      await _snap(t, '$name-3-full');
      await t.tap(find.byTooltip('Close'));
      await t.pumpAndSettle(const Duration(milliseconds: 100));

      // switched off on the Recon: off here by itself, its networks off the map; and on again
      await recon([_st(false)]);
      expect((look(), pins(), names(), rings().length), (('OFF', 'there'), '', '', 0), reason: name);
      await recon([_st(true)]);
      expect((look(), pins()), (('ON', 'lit'), '0 1 2'), reason: name);

      // the link drops on the way, the board still the one on the phone: greyed at the model's word, and lit
      // again with the link
      link.up = false;
      m.changed();
      await settle();
      expect((look(), pins()), (('OFF', 'greyed'), '0 1 2'), reason: '$name, the link gone');
      link.up = true;
      m.changed();
      await settle();
      expect(look(), ('ON', 'lit'), reason: '$name, the link back');

      // no board at all: greyed, what it found still on the map; a tap opens its page
      await conn(false);
      expect((look(), pins()), (('OFF', 'greyed'), '0 1 2'), reason: name);
      await _snap(t, '$name-4-away');
      await t.tap(car);
      await settle();
      expect(find.byType(FreedriverView), findsOneWidget, reason: name);
      Navigator.of(t.element(find.byType(FreedriverView))).pop();
      await settle();
      // ... held too, near its corner, as a thumb does: the list, never the map's pin
      await t.longPressAt(t.getTopLeft(car) + const Offset(6, 6));
      await settle();
      expect(find.byType(FreedriverView), findsOneWidget, reason: '$name, held at its corner with no board');
      Navigator.of(t.element(find.byType(FreedriverView))).pop();
      await settle();

      // back, and off with a tap here
      await conn(true);
      await recon([_st(true)]);
      fake.sent.clear();
      await t.tap(car);
      await settle();
      expect((sent(), look(), pins()), ('net off', ('OFF', 'there'), ''), reason: name);
      fake.sent.clear();

      // an OUI SPY on the link: greyed
      await conn(true, family: BoardFamily.ouispy);
      expect(look(), ('OFF', 'greyed'), reason: 'an OUI SPY ($name)');
      await conn(false);
    }

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 31));
    await settle();
    FlutterError.onError = onError;
    debugDisableShadows = true;
    t.view.reset();
    Board.I.detach();
    Board.I.reset();
    await t.runAsync(() async {
      w.stopSession();
      await w.settle();
      await MacDb.reset();
    });
    MacDb.factory = null;
    MacDb.pathOverride = null;
  });
}
