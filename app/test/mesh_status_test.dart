// The mesh status page's ESP-NOW card (mesh_status_view.dart). Frames under other keys are
// counted, never an alarm: they lit the whole card red over "wrong key 6968" with 2 of 2 up (the
// user: "Mesh status red box looks like shit. Reset it and make it nicer"). RESET counts again
// from then, kept on this device, void once the board restarts.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/mesh_status_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

const home = 'A1B2C3';

final _shot = GlobalKey();
final _pngDir = Platform.environment['MESH_PNG_DIR'];

/// The page as a PNG in MESH_PNG_DIR (when set), in the app's own fonts.
Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  await t.runAsync(() async {
    final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
    for (final f in manifest.cast<Map<String, dynamic>>()) {
      final loader = FontLoader(f['family'] as String);
      for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
        loader.addFont(rootBundle.load(a['asset'] as String));
      }
      await loader.load();
    }
  });
  await t.pump(const Duration(milliseconds: 200));
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2.5);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('the counts shown', () {
    final at = DateTime(2026, 12, 4, 21, 52);
    final base = MeshCountBase(node: home, up: 1000, auth: 900, rep: 2, lost: 1, at: at);

    test('since the board started with no reset', () {
      final s = meshCountsShown(home, 1200, 950, 2, 1, null);
      expect((s.auth, s.rep, s.lost, s.since), (950, 2, 1, null));
    });

    test('since the reset on the same board, still up', () {
      final s = meshCountsShown(home, 1200, 950, 3, 1, base);
      expect((s.auth, s.rep, s.lost, s.since), (50, 1, 0, at));
    });

    test('a board restarted since, or another board: since it started', () {
      expect(meshCountsShown(home, 30, 950, 2, 1, base).since, isNull); // up lower: restarted
      expect(meshCountsShown(home, 1200, 10, 2, 1, base).since, isNull); // a counter lower
      expect(meshCountsShown('D4E5F6', 1200, 950, 2, 1, base).since, isNull);
      expect(meshCountsShown('', 1200, 950, 2, 1, base).since, isNull);
    });

    test('kept on this device', () async {
      SharedPreferences.setMockInitialValues({});
      expect(await MeshCountBase.load(), isNull);
      await base.save();
      final b = await MeshCountBase.load();
      expect((b!.node, b.up, b.auth, b.rep, b.lost, b.at), (home, 1000, 900, 2, 1, at));
    });
  });

  testWidgets('other keys never light the card; RESET counts from now, kept; a restart voids it', (t) async {
    SharedPreferences.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    m.home = {'id': home, 'alive': true, 'up': 15900, 'ch': 4, 'rate': 'lr250k', 'enc': 1, 'eauth': 6968, 'ereplay': 0, 'dlost': 0};
    m.nodes[home] = FleetNode({'id': home, 'online': true, 'is_home': true, 'age': 1});
    m.nodes['D4E5F6'] = FleetNode({'id': 'D4E5F6', 'alias': 'car', 'online': true, 'age': 1});
    await t.binding.setSurfaceSize(const Size(430, 1600));
    addTearDown(() => t.binding.setSurfaceSize(null));
    await t.pumpWidget(
      MaterialApp(
        debugShowCheckedModeBanner: false,
        theme: buildTheme(),
        home: RepaintBoundary(key: _shot, child: const MeshStatusView()),
      ),
    );
    await t.pump();
    await t.pump();

    bool redCard() => t.widgetList<Panel>(find.byType(Panel)).any((p) => p.edge == C.red);
    Map<String, String> counts() => {for (final x in t.widgetList<Stat>(find.byType(Stat))) x.label: x.value};
    expect(find.text('ESP-NOW MESH'), findsOneWidget);
    expect(find.text('2 of 2 up'), findsOneWidget);
    expect(counts(), {'Other keys': '6968', 'Replays': '0', 'Undelivered': '0'});
    expect(find.text('COUNTED SINCE THE BOARD STARTED'), findsOneWidget);
    expect(redCard(), isFalse);
    await _snap(t, 'mesh_status_before_reset');

    await t.tap(find.byKey(const ValueKey('mesh-counts-reset')));
    await t.pump();
    expect(counts(), {'Other keys': '0', 'Replays': '0', 'Undelivered': '0'});
    expect(find.textContaining('COUNTED SINCE '), findsOneWidget);
    expect(find.text('COUNTED SINCE THE BOARD STARTED'), findsNothing);
    expect(find.byKey(const ValueKey('mesh-counts-reset')), findsNothing); // nothing left to reset
    expect((await SharedPreferences.getInstance()).getString('mesh_count_base'), contains('"auth":6968'));
    await _snap(t, 'mesh_status_after_reset');

    // more frames under another key: counted from the reset
    m.home = {...m.home, 'up': 15960, 'eauth': 6990};
    m.changed();
    await t.pump(const Duration(milliseconds: 200)); // (the model's notices come 120 ms on)
    expect(counts()['Other keys'], '22');

    // the board restarted: its own counts again
    m.home = {...m.home, 'up': 40, 'eauth': 5};
    m.changed();
    await t.pump(const Duration(milliseconds: 200)); // (the model's notices come 120 ms on)
    expect(counts()['Other keys'], '5');
    expect(find.text('COUNTED SINCE THE BOARD STARTED'), findsOneWidget);

    // what is wrong with this mesh still lights it: the home silent
    m.home = {...m.home, 'alive': false};
    m.changed();
    await t.pump(const Duration(milliseconds: 200)); // (the model's notices come 120 ms on)
    expect(find.text('Silent'), findsOneWidget);
    expect(redCard(), isTrue);

    await t.pumpWidget(const SizedBox()); // the page's poll timer goes with it
  });
}
