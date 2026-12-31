// The Devices tabs wear the Recon's creature art: the Feed the groundhog, Detect the spider,
// Wardrive the squirrel, Hunt the raccoon, Sensors the owl, PCAP the jar. The art is tinted the
// tab's colour: the accent on the chosen one, silk on the others.
// With ART_PNG_DIR set, the bar is saved there as a PNG in the app's own fonts.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/icons.dart';
import 'package:ouispy_mesh/theme.dart';

final _shot = GlobalKey();
final _pngDir = Platform.environment['ART_PNG_DIR'];

const _tabs = [(0, 'Feed'), (1, 'Detect'), (2, 'Wardrive'), (3, 'Hunt'), (5, 'Sensors'), (4, 'PCAP')];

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

Widget _bar(int value) => MaterialApp(
  debugShowCheckedModeBanner: false,
  home: Scaffold(
    backgroundColor: C.bg,
    body: Center(
      child: RepaintBoundary(
        key: _shot,
        child: Container(
          color: C.bg,
          width: 412,
          padding: const EdgeInsets.fromLTRB(16, 10, 16, 10),
          child: Seg<int>(stacked: true, items: _tabs, value: value, onChanged: (_) {}),
        ),
      ),
    ),
  ),
);

String? _assetOf(Image i) => i.image is AssetImage ? (i.image as AssetImage).assetName : null;

void main() {
  test('each module names its creature', () {
    expect(artFor('Feed'), 'assets/art/marker-marmot.png');
    expect(artFor('Detect'), 'assets/art/marker-spider.png');
    expect(artFor('Wardrive'), 'assets/art/marker-squirrel.png');
    expect(artFor('Hunt'), 'assets/art/marker-raccoon.png');
    expect(artFor('PCAP'), 'assets/art/marker-jar.png');
    expect(artFor('Sensors'), 'assets/art/marker-owl.png');
  });

  testWidgets('the Devices tabs draw the creatures, tinted as the tab', (t) async {
    if (_pngDir != null) await t.runAsync(_fonts);
    await t.pumpWidget(_bar(0));
    final imgs = t.widgetList<Image>(find.byType(Image)).toList();
    expect(imgs.map(_assetOf).toList(), [
      'assets/art/marker-marmot.png',
      'assets/art/marker-spider.png',
      'assets/art/marker-squirrel.png',
      'assets/art/marker-raccoon.png',
      'assets/art/marker-owl.png',
      'assets/art/marker-jar.png',
    ]);
    expect(imgs.first.color, C.accent); // the Feed is the chosen tab
    expect(imgs.skip(1).every((i) => i.color == C.silk), isTrue);
    expect(imgs.every((i) => i.colorBlendMode == BlendMode.srcIn), isTrue);
    expect(find.byType(Icon), findsNothing); // Sensors had a thermometer

    final dir = _pngDir;
    if (dir != null) {
      final ctx = t.element(find.byType(Scaffold));
      await t.runAsync(() async {
        for (final a in ['marker-marmot', 'marker-spider', 'marker-squirrel', 'marker-raccoon', 'marker-owl', 'marker-jar']) {
          await precacheImage(AssetImage('assets/art/$a.png'), ctx);
        }
      });
      for (final (v, name) in [(0, 'feed'), (3, 'hunt'), (5, 'sensors')]) {
        await t.pumpWidget(_bar(v));
        await t.pump(const Duration(milliseconds: 300));
        await t.runAsync(() async {
          final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
          final img = await b.toImage(pixelRatio: 3);
          final png = await img.toByteData(format: ui.ImageByteFormat.png);
          Directory(dir).createSync(recursive: true);
          File('$dir/devices-tabs-$name.png').writeAsBytesSync(png!.buffer.asUint8List());
        });
      }
    }
  });
}
