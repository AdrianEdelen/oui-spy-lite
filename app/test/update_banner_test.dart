// The new version's banner at the top of the screen (update_banner.dart): the alert's shape in green, INSTALL on
// it, what the download does under its name, a cross that puts it away; none on a car's screen.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/release_manifest.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/updater.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';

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
  final shot = GlobalKey();
  final u = Updater.I;
  final r = FoundRelease(ReleaseManifest(app: appId, version: '0.2.999', build: 99999, channel: publicRepo, files: [ReleaseFile('oui-spy-recon-0.2.999.apk', 3, 'a' * 64)]), {});

  Future<void> up(WidgetTester t, {bool alert = false, double scale = 1}) async {
    t.view.physicalSize = const Size(1236, 1500);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    final m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    m.conn('ble')
      ..device = 'recon'
      ..link = Link.up;
    if (alert) m.ingestDet({'mac': '00:25:DF:11:22:33', 'ts': m.now, 'node': 'EE0001', 'type': 'OUI', 'descr': 'Axon Body Camera', 'dom': 'ble', 'rssi': -61, 'name': 'Axon Body 3', 'source': 'ble'});
    await t.pumpWidget(
      MaterialApp(
        theme: buildTheme(),
        builder: (c, w) => MediaQuery(data: MediaQuery.of(c).copyWith(textScaler: TextScaler.linear(scale)), child: w!),
        home: RepaintBoundary(key: shot, child: Scaffold(backgroundColor: C.bg, body: ReconFrame(pulse: const AlwaysStoppedAnimation(0), banner: true, body: const SizedBox()))),
      ),
    );
    await t.pump();
  }

  tearDown(() => u
    ..found = null
    ..said = null
    ..later = null
    ..state = '');

  testWidgets('it comes up with a newer version, says what the download does, and the cross puts it away', (t) async {
    await up(t);
    expect(find.text('INSTALL'), findsNothing);
    u.found = r;
    u.notifyListeners();
    await t.pump();
    expect(find.text('Version 0.2.999 is out'), findsOneWidget);
    expect(find.text('INSTALL'), findsOneWidget);
    u.said = 'downloading 43%';
    u.notifyListeners();
    await t.pump();
    expect(find.text('downloading 43%'), findsOneWidget);
    await t.tap(find.byTooltip('Later'));
    await t.pump();
    expect(find.text('Version 0.2.999 is out'), findsNothing);
    await t.pump(const Duration(seconds: 5));
  });

  testWidgets('it fits at the largest text, under an alert', (t) async {
    await t.runAsync(_fonts);
    u
      ..found = r
      ..said = 'allow installs from this app (Android asks once), then tap to install: it is downloaded';
    await up(t, alert: true, scale: 1.6);
    expect(t.takeException(), isNull);
    expect(find.text('INSTALL'), findsOneWidget);
    await t.pump(const Duration(seconds: 5));
  });

  final to = Platform.environment['SHOT'];
  testWidgets('picture', skip: to == null, (t) async {
    await t.runAsync(_fonts);
    u.found = r;
    await up(t, alert: true);
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 500)));
    await t.pump();
    await t.runAsync(() async {
      final im = await (shot.currentContext!.findRenderObject()! as RenderRepaintBoundary).toImage(pixelRatio: 3);
      File(to!).writeAsBytesSync((await im.toByteData(format: ui.ImageByteFormat.png))!.buffer.asUint8List());
    });
    await t.pump(const Duration(seconds: 5));
  });
}
