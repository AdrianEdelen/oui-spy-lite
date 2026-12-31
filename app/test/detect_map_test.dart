// The Detect tab's map (views/detect_map.dart): each detection placed on it is named beside
// its spider in a red frame, as the wardrive map names its detections: its own name and what
// it is, whole, never over another name, a tap opening it. With DETECT_PNG_DIR set, the map is
// saved there as a PNG.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/detect_map.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show MapPrefs;
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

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

final _shot = GlobalKey();
final _pngDir = Platform.environment['DETECT_PNG_DIR'];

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
  SharedPreferences.setMockInitialValues({});

  testWidgets('each detection named beside its spider in red, whole, none over another', (t) async {
    t.view.physicalSize = const Size(412 * 2.625, 700 * 2.625);
    t.view.devicePixelRatio = 2.625;
    addTearDown(t.view.reset);
    await t.runAsync(_fonts);
    PathProviderPlatform.instance = _Paths(Directory.systemTemp.createTempSync('detectmap'));
    final m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    MapPrefs.triOn = true;
    addTearDown(() => MapPrefs.triOn = false);
    // no map tiles in a test (no network): their failures are not this test's
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return;
      onError?.call(d);
    };
    addTearDown(() => FlutterError.onError = onError);
    if (_pngDir != null) debugDisableShadows = false; // the labels' red glow, as on the phone

    final now = m.now;
    // three triangulated detections a few streets apart, and one close beside another
    const lat0 = 40.0, lon0 = -75.0;
    final hits = <Det>[];
    void hit(String mac, String descr, double dLat, double dLon, {String name = '', double ago = 30}) {
      m.targets[mac] = Target(mac)
        ..descr = descr
        ..triOk = true
        ..triLat = lat0 + dLat
        ..triLon = lon0 + dLon
        ..triTs = now - 5;
      hits.add(Det.fromJson({'mac': mac, 'descr': descr, 'name': name, 'ts': now - ago, 'node': 'A1B2C3', 'dom': 'wifi', 'type': 'WIFI'}));
    }

    hit('B4:E3:F9:01:02:03', 'Flock camera', 0, 0, ago: 10);
    hit('00:25:DF:11:22:33', 'Axon body camera, heard on three drives this week', 0.0012, 0.0018, name: 'linksys', ago: 20);
    hit('DRONE-1', 'DRONE DJI Mini 4 Pro', -0.0010, -0.0016, ago: 40);
    hit('B4:E3:F9:01:02:04', 'Flock camera', 0.00002, 0.00003, name: 'Flock-1A2B', ago: 50);

    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        home: RepaintBoundary(
          key: _shot,
          child: Scaffold(backgroundColor: C.bg, body: DetectMap(hits: hits)),
        ),
      ),
    );
    await t.pump(const Duration(milliseconds: 300));

    // each named as the wardrive map names its detections: its name and what it is
    final names = find.descendant(of: find.byType(MarkerLayer), matching: find.byType(RichText));
    final texts = [for (final e in names.evaluate()) (e.renderObject! as RenderParagraph).text.toPlainText()];
    expect(texts, contains('Flock camera'));
    expect(texts, contains('linksys · Axon body camera, heard on three drives this week'));
    expect(texts, contains('DJI Mini 4 Pro'), reason: 'no "DRONE " in front: the art says it');
    // in a red frame, whole, inside the map, none over another
    final boxes = <Rect>[];
    for (final e in names.evaluate()) {
      final p = e.renderObject! as RenderParagraph;
      final box = e.findAncestorRenderObjectOfType<RenderDecoratedBox>()!;
      final deco = box.decoration as BoxDecoration;
      expect((deco.border! as Border).top.color, C.red, reason: p.text.toPlainText());
      expect(p.didExceedMaxLines, isFalse);
      expect(p.textSize.width, lessThanOrEqualTo(p.size.width + 0.01));
      final r = box.localToGlobal(Offset.zero) & box.size;
      expect(r.left, greaterThanOrEqualTo(0));
      expect(r.right, lessThanOrEqualTo(412));
      for (final o in boxes) {
        expect(o.overlaps(r), isFalse, reason: 'never over another name');
      }
      boxes.add(r);
    }
    // the one right beside the newest: named too when there is room round its ring, else it
    // waits for a closer zoom (never drawn over)
    expect(texts.length, inInclusiveRange(3, 4));

    final dir = _pngDir;
    if (dir != null) {
      // the spiders' art decoded and drawn
      for (var i = 0; i < 6; i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 150)));
        await t.pump(const Duration(milliseconds: 100));
      }
      await t.runAsync(() async {
        final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
        final img = await b.toImage(pixelRatio: 2);
        final png = await img.toByteData(format: ui.ImageByteFormat.png);
        File('$dir/detect-map.png').writeAsBytesSync(png!.buffer.asUint8List());
      });
    }
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
    debugDisableShadows = true;
  });
}
