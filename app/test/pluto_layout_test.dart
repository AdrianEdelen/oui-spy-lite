import 'dart:isolate';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/views/pluto_direct.dart';
import 'package:ouispy_mesh/views/pluto_bench.dart';
import 'package:ouispy_mesh/theme.dart';

final _shot = GlobalKey();
Future<void> _fonts() async {
  final manifest =
      jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

final _pngDir = Platform.environment['SDR_PNG_DIR'];
Future<void> _snap(WidgetTester t, String name, {double ratio = 2}) async {
  final dir = _pngDir;
  if (dir == null) return;
  await t.pump(const Duration(milliseconds: 300));
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: ratio);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

void main() {
  for (final size in [
    const Size(390, 760),
    const Size(800, 396),
    const Size(480, 280),
    const Size(1024, 520),
  ]) {
    testWidgets('Pluto preview and pinned action at $size', (t) async {
      t.view.devicePixelRatio = 1;
      t.view.physicalSize = size;
      addTearDown(t.view.reset);
      await t.runAsync(_fonts);
      CarScreen.I.casts(size.width > size.height);
      addTearDown(() => CarScreen.I.casts(false));
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: Scaffold(
            body: RepaintBoundary(key: _shot, child: const PlutoBench()),
          ),
        ),
      );
      await t.pumpAndSettle();
      await t.ensureVisible(find.text('Square'));
      await t.pumpAndSettle();
      await t.tap(find.text('Square'));
      await t.pumpAndSettle();
      expect(find.text('Transmit burst').hitTestable(), findsOneWidget);
      await _snap(t, 'tx-${size.width.toInt()}', ratio: 1);
    });
    testWidgets('Live Pluto spectrum and ADS-B controls at $size', (t) async {
      t.view.devicePixelRatio = 1;
      t.view.physicalSize = size;
      addTearDown(t.view.reset);
      await t.runAsync(_fonts);
      final car = size.width > size.height;
      CarScreen.I.casts(car);
      addTearDown(() => CarScreen.I.casts(false));
      final r = PlutoRx.shared;
      final fake = ReceivePort();
      addTearDown(fake.close);
      r.worker = fake.sendPort;
      final random = math.Random(13);
      for (int n = 0; n < 120; n++) {
        final row = Uint8List.fromList(
          List.generate(512, (x) {
            double peak(double a, double w) =>
                math.exp(-math.pow((x - a) / w, 2));
            return (68 +
                    random.nextInt(18) +
                    108 * peak(140, 5) +
                    85 * peak(382, 9) +
                    50 * peak(300 + 25 * math.sin(n * .07), 4) +
                    72 * peak(180, 2))
                .round();
          }),
        );
        r.remember(row);
        r.data = (
          bins: row,
          requested: r.tuning,
          meta: [100000000, 10000000, 70000000, 6000000000, 10000000, 0, 70, 0],
        );
      }
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: Scaffold(
            body: RepaintBoundary(key: _shot, child: const PlutoDirect()),
          ),
        ),
      );
      await t.pumpAndSettle();
      final scope = find.byKey(const ValueKey('pluto-scope'));
      final bounds = t.getRect(scope);
      expect(bounds.bottom, lessThanOrEqualTo(size.height));
      expect(find.byTooltip('Maximize').hitTestable(), findsOneWidget);
      if (car) {
        expect(find.byType(CarSplit), findsOneWidget);
        expect(bounds.height, greaterThan(size.height * .9));
        expect(
          bounds.left,
          greaterThan(t.getRect(find.byType(TextField)).right),
        );
      }
      await _snap(t, 'pluto-${size.width.toInt()}', ratio: 1);
      await t.tap(find.text('ADS-B'));
      await t.pumpAndSettle();
      expect(find.text('Map filters'), findsOneWidget);
      await _snap(t, 'air-${size.width.toInt()}', ratio: 1);
      await t.tap(find.text('SPECTRUM'));
      await t.pumpAndSettle();
      expect(t.takeException(), isNull);
      await t.pumpWidget(const SizedBox());
    });
  }
}
