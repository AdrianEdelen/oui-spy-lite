// Miles driven on the WARDRIVE page (views/wardrive_view.dart): the small, low-key HUD at the top
// right of the live map, under its bar, this session's miles over the total, each whole and clear
// of every button, on a 360 px phone and a desktop window, and on the maximized map; built again
// from the miles alone (the map is not); the past wardrives' rows and a wardrive's own page say
// how far it drove. With WDMAP_PNG_DIR set, each is saved there as a PNG in the app's fonts.
// Every position here is made up.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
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
}

final _shot = GlobalKey();
final _pngDir = Platform.environment['WDMAP_PNG_DIR'];
const _hud = ValueKey('wd-miles-hud');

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
  await t.pump();
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

const lat0 = 40.0, lon0 = -100.0;
const mPerDeg = 6371008.8 * 3.141592653589793 / 180;

String _mac(int n) => [0x02, 0x10, (n >> 16) & 0xFF, (n >> 8) & 0xFF, n & 0xFF, 0x42].map((x) => x.toRadixString(16).padLeft(2, '0').toUpperCase()).join(':');

var _n = 0;

/// [fixes] fixes 10 m apart, [dt] s apart, north from [from] m along, a device heard at each.
void _leg(Wardrive w, {required double at, required double from, required int fixes, double dt = 4, double east = 0}) {
  for (var i = 0; i < fixes; i++) {
    final la = lat0 + (from + i * 10) / mPerDeg, lo = lon0 + east / mPerDeg;
    final t = at + i * dt;
    w.gotFixAt(WdFix(la, lo, 4), t);
    final wifi = _n % 3 != 0;
    w.ingest({
      't': wifi ? 'wifi' : 'ble',
      'mac': _mac(_n),
      'rssi': -60 - _n % 30,
      if (wifi) 'ssid': 'net${_n % 40}',
      if (wifi) 'ch': [1, 6, 11][_n % 3],
      if (wifi) 'sec': 'WPA2',
      'lat': la + 0.0001,
      'lon': lo,
    }, ts: t);
    _n++;
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();
  SharedPreferences.setMockInitialValues({});

  testWidgets('miles: the HUD on the live map, a phone and a desktop window, the maximized map, the past rows and a wardrive\'s page', (t) async {
    final m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    final tmp = Directory.systemTemp.createTempSync('wdmiles');
    PathProviderPlatform.instance = _Paths(tmp);
    final w = Wardrive.I;
    late final String morning, today;
    await t.runAsync(() async {
      await _fonts();
      await MacDb.reset();
      MacDb.factory = databaseFactoryFfi;
      MacDb.pathOverride = '${tmp.path}/ouispy.db';
      await w.load();
      final now = DateTime.now().millisecondsSinceEpoch / 1000;
      // the morning's: 200 fixes, 1990 m; saved
      morning = (await w.startSession(at: now - 4 * 3600)).id;
      _leg(w, at: now - 4 * 3600, from: 0, fixes: 200);
      w.stopSession(at: now - 3.5 * 3600);
      // the one going on now: 300 fixes, 2990 m
      today = (await w.startSession(at: now - 1200)).id;
      _leg(w, at: now - 1200, from: 0, fixes: 300, east: 3000);
      await w.settle();
      await w.miles.settled();
    });
    expect(w.sessions[morning]!.metres, closeTo(1990, 1e-6));
    expect(w.sessions[today]!.metres, closeTo(2990, 1e-6));
    expect(w.miles.allM, closeTo(4980, 1e-6));
    final morningMi = wdMilesText(w.sessions[morning]!.metres);
    if (_pngDir != null) debugDisableShadows = false;
    // no map tiles in a test (no network): their failures are not this test's
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return;
      onError?.call(d);
    };
    final b = Board.I;
    b.family = BoardFamily.recon;
    b.nodeId = '49709C';
    b.ctl.wdOn = true;
    b.ctl.wd = {'on': true, 'wifi': 400, 'ble': 100, 'zb': 0, 'fix': false, 'c5': 'scan', 'ch': '1,6,11'};

    Future<void> settle() async {
      for (var i = 0; i < 6; i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 150)));
        await t.pump(const Duration(milliseconds: 100));
      }
    }

    // the HUD: both figures, whole (never cut, never shrunk to fit), at the top right of the map
    // under its bar, inside the map and the window, over no button; the words in the bar's
    // SESSION and ALL colours, flat (no glow)
    void hudOk(double width, String where) {
      final hud = find.byKey(_hud);
      expect(hud, findsOneWidget, reason: where);
      final p = t.renderObject<RenderParagraph>(find.descendant(of: hud, matching: find.byType(RichText)));
      final text = p.text.toPlainText();
      final lines = text.split('\n');
      expect(lines, hasLength(2), reason: 'two lines ($where)');
      expect(lines[0], startsWith('SESSION'), reason: where);
      expect(lines[0], endsWith(wdMilesText(w.miles.session?.metres)), reason: "this session's miles ($where)");
      expect(lines[1], startsWith('TOTAL'), reason: where);
      expect(lines[1], endsWith(wdMilesText(w.miles.allM)), reason: "every wardrive's miles ($where)");
      expect(lines[0].length, lines[1].length, reason: 'the figures lined up ($where)');
      expect(p.didExceedMaxLines, isFalse, reason: 'never cut short ($where)');
      expect(p.textSize.width, lessThanOrEqualTo(p.size.width + 0.01), reason: 'never cut short ($where)');
      expect(p.textSize.height, lessThanOrEqualTo(p.size.height + 0.01), reason: 'never cut short ($where)');
      final spans = <TextSpan>[];
      p.text.visitChildren((s) {
        if (s is TextSpan && s.text != null) spans.add(s);
        return true;
      });
      expect(spans.firstWhere((s) => s.text == 'SESSION').style!.color, C.red, reason: where);
      expect(spans.firstWhere((s) => s.text!.startsWith('TOTAL')).style!.color, C.accent, reason: where);
      // low key: small type, no frame, flat (no glow)
      final own = (p.text as TextSpan).children!.single as TextSpan; // Text.rich's span, in the page's default style
      expect(own.style!.fontSize, lessThanOrEqualTo(10), reason: 'small ($where)');
      final box = t.widget<Container>(hud).decoration! as BoxDecoration;
      expect(box.border, isNull, reason: 'no frame ($where)');
      expect(box.boxShadow, isNull, reason: 'flat, no glow ($where)');
      final at = t.getRect(hud);
      expect(at.width, closeTo(t.getSize(hud).width, 0.01), reason: 'full size, never shrunk to fit ($where)');
      final map = t.getRect(find.byType(FlutterMap));
      final bar = t.getRect(find.byTooltip(find.byTooltip('Close').evaluate().isEmpty ? 'Full screen' : 'Close'));
      expect(at.top, greaterThan(bar.bottom), reason: 'under the bar ($where)');
      expect(at.right, closeTo(map.right - 8, 0.5), reason: 'at the right ($where)');
      expect(at.top - map.top, lessThan(110), reason: 'at the top ($where)');
      expect(at.left, greaterThanOrEqualTo(map.left), reason: 'inside the map ($where)');
      expect(at.bottom, lessThanOrEqualTo(map.bottom), reason: 'inside the map ($where)');
      expect(at.right, lessThanOrEqualTo(width), reason: 'inside the window ($where)');
      expect(at.width, lessThan(140), reason: 'small ($where)');
      expect(at.height, lessThan(34), reason: 'two short lines ($where)');
      for (final e in find.byType(Tooltip).evaluate()) {
        final ro = e.renderObject;
        if (ro is! RenderBox || !ro.hasSize) continue;
        final r = ro.localToGlobal(Offset.zero) & ro.size;
        if (r.isEmpty) continue;
        expect(r.overlaps(at), isFalse, reason: '"${(e.widget as Tooltip).message}" clear of the HUD ($where)');
      }
    }

    // as in the app: the header, the search and the tabs above the page (a phone's tab bar
    // under it)
    for (final (width, height, headerH, tabBarH, name) in [(360.0, 800.0, 330.0, 80.0, 'phone'), (1280.0, 800.0, 96.0, 0.0, 'desktop')]) {
      t.view.physicalSize = Size(width * 2.625, height * 2.625);
      t.view.devicePixelRatio = 2.625;
      await t.pumpWidget(
        RepaintBoundary(
          key: _shot,
          child: MaterialApp(
            key: ValueKey(name), // each window its own page, from the top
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
      await settle();
      // the bar's SESSION / ALL and Track's SESSION: the HUD is neither
      expect(find.text('SESSION'), findsNWidgets(2), reason: name);
      hudOk(width, 'the $name');
      await _snap(t, 'miles_${name}_1_hud');

      // the wardrivers' box, opened from their pill: clear of the HUD
      final pill = find.descendant(of: find.byKey(const ValueKey('map-live')), matching: find.byIcon(Ph.carProfile));
      await t.tap(pill);
      await settle();
      expect(t.getRect(find.byKey(const ValueKey('wd-drivers-box'))).overlaps(t.getRect(find.byKey(_hud))), isFalse, reason: 'the wardrivers clear of the HUD ($name)');
      await t.tap(pill);
      await settle();

      // the drive goes on: the HUD with it at once
      final s0 = w.sessions[today]!.metres!;
      final last = w.trail.last, lastTs = w.trailTs.last;
      for (var i = 1; i <= 25; i++) {
        w.gotFixAt(WdFix(last.lat + i * 10 / mPerDeg, last.lon, 4), lastTs + i);
      }
      expect(w.sessions[today]!.metres, closeTo(s0 + 250, 1e-6));
      await t.pump();
      hudOk(width, 'the $name, driven on');
      await settle();
      // and the map is not built again for its miles
      final map0 = t.widget(find.byType(FlutterMap));
      // ignore: invalid_use_of_protected_member, invalid_use_of_visible_for_testing_member
      w.miles.notifyListeners();
      await t.pump();
      expect(identical(t.widget(find.byType(FlutterMap)), map0), isTrue, reason: 'the map not built again for its miles ($name)');

      // maximized: the same HUD
      await t.tap(find.byTooltip('Full screen'));
      await settle();
      expect(find.byTooltip('Close'), findsOneWidget);
      hudOk(width, 'the $name, maximized');
      await _snap(t, 'miles_${name}_2_full');
      await t.tap(find.byTooltip('Close'));
      await t.pumpAndSettle(const Duration(milliseconds: 100));

      // the past wardrives: each row says how far it drove, whole
      final row = find.textContaining(morningMi, skipOffstage: false);
      await Scrollable.ensureVisible(t.element(row), alignment: 0.3);
      await settle();
      expect(row, findsOneWidget, reason: "the morning's row ($name)");
      final rp = t.renderObject<RenderParagraph>(row);
      expect(rp.didExceedMaxLines, isFalse, reason: "the row's miles never cut ($name)");
      expect(rp.textSize.height, lessThanOrEqualTo(rp.size.height + 0.01), reason: name);
      await _snap(t, 'miles_${name}_3_past');

      // and its own page: under its date, how far it drove
      await t.tap(row);
      await settle();
      final head = find.textContaining(morningMi);
      expect(head, findsOneWidget, reason: "the wardrive's page ($name)");
      expect(find.byKey(_hud), findsNothing, reason: "the HUD is the live map's ($name)");
      final hp = t.renderObject<RenderParagraph>(head);
      expect(hp.didExceedMaxLines, isFalse, reason: "the page's miles never cut ($name)");
      expect(hp.textSize.height, lessThanOrEqualTo(hp.size.height + 0.01), reason: name);
      await _snap(t, 'miles_${name}_4_page');
      Navigator.of(t.element(head)).pop();
      await settle();
      await t.pumpAndSettle(const Duration(milliseconds: 100));
    }
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 31));
    await settle();
    FlutterError.onError = onError;
    debugDisableShadows = true;
    t.view.reset();
    await t.runAsync(() async {
      w.stopSession();
      await w.settle();
      await MacDb.reset();
    });
    MacDb.factory = null;
    MacDb.pathOverride = null;
  });
}
