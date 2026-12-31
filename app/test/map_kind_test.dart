// The MAP tab's filter, in MORE's row at its top (views/map_view.dart, map_layers.dart MapKind): what the
// map shows of what was wardriven, everything as it starts, a tap going round: Wi-Fi, Bluetooth, Zigbee, the
// open networks, then FREEDRIVER's whose internet works with no sign-in page first. The user: "we have room
// for a toggle there that will cycle through wifi/bluetooth/zigbee/open/and freedrive confirmed no captive
// portal networks", "it must default to everyhting, then we can cycle throuhg". Each step: the dots drawn, the
// WD chip's icon and count, FREEDRIVER's pins, the filter's own look; WD comes on with a kind; what was
// picked is there again after a restart.
// MAPKIND_PNG_DIR=<dir> writes each step as a PNG. Every position and name here is made up.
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
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/net_finder.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/freedriver_view.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:ouispy_mesh/views/wd_map_layer.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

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

const _id = '49709C';
const _lat0 = 40.0, _lon0 = -100.0;
final _shot = GlobalKey();
final _pngDir = Platform.environment['MAPKIND_PNG_DIR'];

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
  for (var i = 0; i < 8; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

String _net(int i, String ssid, String res) =>
    'NET ${jsonEncode({'mac': 'aa:bb:cc:00:00:${i.toRadixString(16).padLeft(2, '0')}', 'ssid': ssid, 'ch': 6, 'rssi': -61, 'res': res, 'ms': 2100, 'tries': 1, 'lat': _lat0 + 0.0004 * i, 'lon': _lon0 - 0.0007, 'age': 20})}';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();

  test('the kinds go round, each with its own devices; what was picked is kept', () {
    WdDevice d(String kind, [String sec = '']) => WdDevice('02:00:00:00:00:01', kind)..sec = sec;
    final wpa = d('wifi', 'WPA2'), open = d('wifi', 'open'), ble = d('ble'), zb = d('zigbee');
    final got = <String, List<bool>>{};
    var k = MapKind.all;
    do {
      got[k.word.toUpperCase()] = [for (final x in [wpa, open, ble, zb]) k.has(x)];
      k = k.next;
    } while (k != MapKind.all);
    expect(got, {
      'EVERYTHING': [true, true, true, true],
      'WI-FI': [true, true, false, false],
      'BLUETOOTH': [false, false, true, false],
      'ZIGBEE': [false, false, false, true],
      'OPEN': [false, true, false, false],
      'INTERNET': [false, false, false, false], // FREEDRIVER's own pins, not WD's dots
    });
    for (final v in MapKind.values) {
      final j = jsonDecode(jsonEncode((MapPrefs()..kind = v).toJson())) as Map<String, dynamic>;
      expect((MapPrefs()..fromJson(j)).kind, v);
    }
    expect((MapPrefs()..fromJson({'wd': 2})).kind, MapKind.all, reason: "an older app's saved toggles");
    expect((MapPrefs()..fromJson({'kind': 'gone'})).kind, MapKind.all);
  });

  testWidgets('on the map: the dots, the count and the pins of the kind picked; WD comes on with one', (t) async {
    final tmp = Directory.systemTemp.createTempSync('mapkind');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    MacDb.factory = databaseFactoryFfi;
    MacDb.pathOverride = inMemoryDatabasePath;
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    final w = Wardrive.I;
    final t0 = DateTime.now().millisecondsSinceEpoch / 1000 - 600;
    await t.runAsync(() async {
      await _fonts();
      await w.load();
      await w.startSession(at: t0);
      // 12 with security, 5 open, 9 Bluetooth, 4 Zigbee
      var n = 0;
      void hear(String kind, int count, [String sec = '']) {
        for (var i = 0; i < count; i++, n++) {
          w.ingest({
            't': kind,
            'mac': '02:00:00:00:01:${n.toRadixString(16).padLeft(2, '0').toUpperCase()}',
            'rssi': -70,
            if (kind == 'wifi') ...{'ssid': 'net$n', 'ch': 6, 'sec': sec},
            'lat': _lat0 + 0.0002 * (n % 11) - 0.001,
            'lon': _lon0 + 0.0003 * (n ~/ 11) - 0.0004,
          }, ts: t0 + n);
        }
      }

      hear('wifi', 12, 'WPA2');
      hear('wifi', 5, 'open');
      hear('ble', 9);
      hear('zigbee', 4);
      await w.settle();
    });
    final m = Model(), s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    m.conn('ble')
      ..device = 'recon'
      ..link = Link.up;
    Board.I.nodeId = _id;
    addTearDown(() => Board.I.nodeId = '');
    m.nodes[_id] = FleetNode({'id': _id, 'alias': 'Recon', 'lat': _lat0, 'lon': _lon0, 'online': true, 'age': 0});
    final f = NetFinder.I;
    addTearDown(f.nets.clear);

    Future<void> settle([int n = 8]) async {
      for (var i = 0; i < n; i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
        await t.pump(const Duration(milliseconds: 60));
      }
    }

    Future<void> open() async {
      await t.pumpWidget(
        RepaintBoundary(
          key: _shot,
          child: MaterialApp(debugShowCheckedModeBanner: false, theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())),
        ),
      );
      await settle();
    }

    t.view.physicalSize = const Size(412 * 2, 760 * 2);
    t.view.devicePixelRatio = 2;
    addTearDown(t.view.reset);
    await open();

    // MORE's row, under the toggles: the filter is the fifth of its six
    final more = find.byKey(const ValueKey('mapRow:more')), toggles = find.byKey(const ValueKey('mapRow:toggles'));
    Finder chipsOf(Finder row) => find.descendant(of: row, matching: find.byType(InkWell));
    Finder button() => chipsOf(more).at(4);
    int dots() => t.widgetList<WdLayer>(find.byType(WdLayer)).fold(0, (n, l) => n + l.dots.count);
    String pins() => ([for (final p in t.widgetList<NetMark>(find.byType(NetMark))) p.group]..sort()).join(' ');
    // a chip as it is drawn: its words (a count first), its icon or its picture, and whether it is lit
    (String, Object, bool) drawn(Finder f) {
      final words = [for (final x in t.widgetList<Text>(find.descendant(of: f, matching: find.byType(Text)))) x.data!].join(' ');
      final art = find.descendant(of: f, matching: find.byType(Image)), icon = find.descendant(of: f, matching: find.byType(Icon));
      final lit = icon.evaluate().isNotEmpty ? t.widget<Icon>(icon.first).color == C.accent : t.widget<Image>(art.first).color == C.accent;
      for (final p in t.renderObjectList<RenderParagraph>(find.descendant(of: f, matching: find.byType(RichText)))) {
        expect(p.didExceedMaxLines, isFalse, reason: '$words whole');
      }
      return (words, art.evaluate().isNotEmpty ? 'car' : t.widget<Icon>(icon.first).icon!, lit);
    }

    (String, Object, bool) look() => drawn(button());
    (String, Object, bool) chip() => drawn(chipsOf(toggles).first);

    Future<void> tap() async {
      await t.tap(button());
      await settle(10);
    }

    // as the app starts: MORE closed, nothing along the bottom but the buttons that were there; opened, the
    // filter is at everything, with WD off nothing of a wardrive on the map
    expect(find.descendant(of: find.byKey(const ValueKey('map-buttons')), matching: find.byType(Material)), findsNWidgets(6));
    expect(more, findsNothing);
    await t.tap(find.text('MORE'));
    await settle();
    expect(chipsOf(more), findsNWidgets(6));
    expect((look(), dots(), chip()), (('EVERYTHING', Ph.funnel, false), 0, ('WD OFF', Ph.wifiHigh, false)));
    await _snap(t, '0-everything');

    // one kind at a time, WD on with the first
    await tap();
    expect((look(), dots(), chip()), (('WI-FI', Ph.wifiHigh, true), 17, ('17 WD SESSION', Ph.wifiHigh, true)));
    await _snap(t, '1-wifi');
    await tap();
    expect((look(), dots(), chip()), (('BLUETOOTH', Ph.bluetooth, true), 9, ('9 WD SESSION', Ph.bluetooth, true)));
    await _snap(t, '2-bluetooth');
    await tap();
    expect((look(), dots(), chip()), (('ZIGBEE', Ph.hexagon, true), 4, ('4 WD SESSION', Ph.hexagon, true)));
    await _snap(t, '3-zigbee');
    await tap();
    expect((look(), dots(), chip()), (('OPEN', Ph.lockOpen, true), 5, ('5 WD SESSION', Ph.lockOpen, true)));
    await _snap(t, '4-open');

    // INTERNET with none found yet: said, with the way to FREEDRIVER
    await tap();
    expect((look(), dots(), chip()), (('INTERNET', 'car', true), 0, ('WD SESSION', 'car', true)));
    expect(pins(), isEmpty);
    final none = find.byKey(const ValueKey('map-no-inet'));
    expect(none, findsOneWidget);
    await _snap(t, '5-internet-none');
    await t.tap(none);
    await settle(6);
    expect(find.byType(FreedriverView), findsOneWidget);
    Navigator.of(t.element(find.byType(FreedriverView))).pop();
    await settle(6);

    // then found: the ones with internet alone, not a sign-in page's nor a dead one's, and the note gone
    f
      ..line(_net(1, 'Cafe Guest', 'inet'))
      ..line(_net(2, 'Hotel Lobby', 'portal'))
      ..line(_net(3, 'Old Router', 'nouplink'));
    await settle(10);
    expect((look(), pins(), none.evaluate().length), (('1 INTERNET', 'car', true), '0', 0));
    expect(t.widget<NetMark>(find.byType(NetMark)).color, C.lime);
    await _snap(t, '5-internet');

    // round again: everything, WD still on, and all of FREEDRIVER's pins
    await tap();
    expect((look(), dots(), chip(), pins()), (('EVERYTHING', Ph.funnel, false), 30, ('30 WD SESSION', Ph.wifiHigh, true), '0 1 2'));
    await _snap(t, '6-everything');
    await tap();
    expect((dots(), pins()), (17, '0 1 2'), reason: "FREEDRIVER's are Wi-Fi too");
    await tap();
    expect((dots(), pins()), (9, ''), reason: 'Bluetooth alone');

    // MORE closed: the WD chip's icon still says which
    await t.tap(find.text('MORE'));
    await settle();
    expect((more.evaluate().length, chip()), (0, ('9 WD SESSION', Ph.bluetooth, true)));
    await _snap(t, '7-closed');

    // the app started again: as it was left
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(milliseconds: 100));
    await open();
    expect((chip(), dots()), (('9 WD SESSION', Ph.bluetooth, true), 9));

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 11)); // (FREEDRIVER's save, 10 s)
    await t.runAsync(() async {
      w.stopSession();
      await w.settle();
      await MacDb.reset();
    });
    MacDb.factory = null;
    MacDb.pathOverride = null;
    FlutterError.onError = onError;
  });
}
