// Settings > Connections lists the board over Bluetooth first, then the board on USB, then the
// dashboard (the user, 2026-12-07: "board over bluetooth is first listed in connections, then
// board on usb, then dasboard link"), as the header lists the live ones (Model.liveConns).
// With README_SHOT_DIR set, the screen as the README's tour shows it (02-connections), and where
// its marks go (tool/readme_callouts.py draws them).
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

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

  testWidgets('Settings > Connections: Board over Bluetooth, then Board on USB, then Dashboard; nothing cut short', (t) async {
    // a phone 412 wide, as the tour's other pictures (720 x 1600 pixels)
    const dpr = 720 / 412;
    t.view.physicalSize = const Size(720, 1600);
    t.view.devicePixelRatio = dpr;
    addTearDown(t.view.reset);
    late Settings s;
    await t.runAsync(() async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      final m = Model();
      s = Settings();
      await s.load();
      App.I = App.forTest(m, s, Dashboard(m, s));
    });
    final nav = GlobalKey<NavigatorState>();
    await t.pumpWidget(RepaintBoundary(key: _shot, child: MaterialApp(navigatorKey: nav, debugShowCheckedModeBanner: false, theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg))));
    // opened from the tabs, as the tour shows it: with its back button
    nav.currentState!.push(MaterialPageRoute<void>(builder: (_) => const SettingsView()));
    await t.pump();
    await t.pump(const Duration(seconds: 1));
    final bt = find.text('Board over Bluetooth'), usb = find.text('Board on USB'), dash = find.text('Dashboard').first;
    final y = [for (final f in [bt, usb, dash]) t.getRect(f).top];
    expect(y[0] < y[1] && y[1] < y[2], isTrue, reason: 'top to bottom: $y');
    for (final p in t.renderObjectList<RenderParagraph>(find.byType(RichText))) {
      expect(p.didExceedMaxLines, isFalse, reason: 'cut short: "${p.text.toPlainText()}"');
    }
    final dir = Platform.environment['README_SHOT_DIR'];
    if (dir == null) return;
    // the title art and the moon, loaded as on the phone
    await t.runAsync(() async {
      for (final e in find.byType(Image).evaluate()) {
        await precacheImage((e.widget as Image).image, e);
      }
    });
    await t.pump(const Duration(milliseconds: 100));
    // its link state: the chip on Board over Bluetooth's line
    final row = t.getRect(bt);
    final chip = find.byWidgetPredicate((w) => w is Text && (w.data == 'OFF' || w.data == 'WAITING' || w.data == 'NOT CONNECTED'));
    Rect rectOf(Element e) {
      final b = e.renderObject! as RenderBox;
      return b.localToGlobal(Offset.zero) & b.size;
    }

    final chips = [for (final e in chip.evaluate()) rectOf(e)]..sort((a, b) => (a.center.dy - row.center.dy).abs().compareTo((b.center.dy - row.center.dy).abs()));
    // its back button: the round one round the arrow at the top left
    final arrow = t.getRect(find.byIcon(Ph.arrowLeft).first);
    final ring = find.ancestor(of: find.byIcon(Ph.arrowLeft).first, matching: find.byType(Material));
    final backAt = ring.evaluate().isEmpty ? arrow.inflate(12) : rectOf(ring.evaluate().first);
    List<double> r(Rect x) => [x.left * dpr, x.top * dpr, x.right * dpr, x.bottom * dpr];
    File('$dir/02-connections.json').writeAsStringSync(
      jsonEncode({
        'marks': [r(t.getRect(bt)), r(t.getRect(usb)), r(t.getRect(dash)), r(chips.first), r(backAt)],
      }),
    );
    await t.runAsync(() async {
      final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
      final img = await b.toImage(pixelRatio: dpr);
      final png = await img.toByteData(format: ui.ImageByteFormat.png);
      File('$dir/02-connections-raw.png').writeAsBytesSync(png!.buffer.asUint8List());
    });
  });
}
