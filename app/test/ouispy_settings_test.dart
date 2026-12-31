// Settings with an OUI SPY on the phone: what is the Recon's alone (its GPS choices, its screen, its Wi-Fi network)
// is there, greyed out; and nothing offers map tiles over the Recon's Wi-Fi, which it does not join for them (maps
// go on its card: map_maker_view.dart).
// With README_SHOT_DIR set, the screen as the README's tour shows it (43-ouispy-settings), and where its marks go
// (tool/readme_callouts.py draws them).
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
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;
import 'ouispy_board_test.dart' show blueTlm;

/// The app's own fonts, so the picture is the phone's.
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

final _shot = GlobalKey();

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);

  testWidgets('Settings with an OUI SPY: the Recon\'s GPS, screen and Wi-Fi greyed out, and no map download', (t) async {
    // a phone 412 wide, as the tour's other pictures (720 x 1600 pixels)
    const dpr = 720 / 412;
    t.view.physicalSize = const Size(720, 1600);
    t.view.devicePixelRatio = dpr;
    t.view.padding = const FakeViewPadding(top: 42); // its status bar
    addTearDown(t.view.reset);
    final m = Model(), s = Settings(), link = FakeLink();
    late final LocalMesh mesh;
    await t.runAsync(() async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      await s.load();
      App.I = App.forTest(m, s, Dashboard(m, s));
      App.I.ble = mesh = LocalMesh(m, link, store: MeshStore.test(null, false));
      await mesh.start();
      Board.I.attach(mesh);
      link.feed(blueTlm);
      await Future<void>.delayed(const Duration(milliseconds: 30));
    });
    addTearDown(() {
      Board.I.detach();
      Board.I.reset();
    });
    m.conn('ble')
      ..device = 'ouispy'
      ..link = Link.up;
    final nav = GlobalKey<NavigatorState>();
    await t.pumpWidget(RepaintBoundary(key: _shot, child: MaterialApp(navigatorKey: nav, debugShowCheckedModeBanner: false, theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg))));
    nav.currentState!.push(MaterialPageRoute<void>(builder: (_) => const SettingsView()));
    await t.pump();
    await t.pump(const Duration(seconds: 1));
    // the GPS choices' title under the page's own
    final gps = find.text('RECON GPS'), list = find.byType(Scrollable).first;
    await t.scrollUntilVisible(gps, 200, scrollable: list);
    await t.pumpAndSettle(const Duration(milliseconds: 100), EnginePhase.sendSemanticsUpdate, const Duration(seconds: 5));
    final at = t.state<ScrollableState>(list).position;
    at.jumpTo(at.pixels + t.getRect(gps).top - t.getRect(list).top - 20);
    await t.pump(const Duration(milliseconds: 300));

    Finder tile(String title) => find.ancestor(of: find.text(title), matching: find.byType(Tile));
    for (final title in ['Phone GPS', 'Onboard GPS', 'Automatic', 'Brightness', 'Network']) {
      expect(tile(title), findsOneWidget, reason: title);
      expect(t.widget<Tile>(tile(title)).off, isTrue, reason: title);
    }
    final now = find.textContaining('OUI SPY on phone GPS');
    expect(now, findsOneWidget);
    for (final gone in ['ownload map', 'map tiles']) {
      expect(find.textContaining(gone), findsNothing, reason: gone);
    }
    final out = Platform.environment['README_SHOT_DIR'];
    if (out != null) {
      // the title art and the moon, loaded as on the phone
      await t.runAsync(() async {
        for (final e in find.byType(Image).evaluate()) {
          await precacheImage((e.widget as Image).image, e);
        }
      });
      await t.pump(const Duration(milliseconds: 100));
      List<double> px(Rect r) => [r.left * dpr, r.top * dpr, r.right * dpr, r.bottom * dpr];
      await t.runAsync(() async {
        final img = await (_shot.currentContext!.findRenderObject()! as RenderRepaintBoundary).toImage(pixelRatio: dpr);
        final png = await img.toByteData(format: ui.ImageByteFormat.png);
        File('$out/43-ouispy-settings-raw.png').writeAsBytesSync(png!.buffer.asUint8List());
      });
      File('$out/43-ouispy-settings.json').writeAsStringSync(jsonEncode({'marks': [px(t.getRect(tile('Onboard GPS'))), px(t.getRect(now)), px(t.getRect(tile('Brightness'))), px(t.getRect(tile('Network')))]}));
    }
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
    await t.runAsync(mesh.stop);
  });
}
