// The MAP tab's rows of options sit snug: the toggles flush with the top of the map, and each row
// under them (MORE's, the lock's) flush with the one above, no space between. The user: "on map
// page n oui spy recon app, the options on top fo screen should be snug with the top of the map
// and not have space between top and bottom rows of opetions." ROWS_PNG_DIR=<dir> writes the
// screen as a PNG (map_tab_rows.png).
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_view.dart';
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
final _pngDir = Platform.environment['ROWS_PNG_DIR'];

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

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
    await t.pump(const Duration(milliseconds: 60));
  }
}

Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    await precacheImage(const AssetImage('assets/art/marker-hawk.png'), ctx);
    await precacheImage(const AssetImage('assets/art/marker-hawk-halo.png'), ctx);
  });
  await _settle(t, 3);
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2.625);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('the MAP tab: its rows of options snug with the top of the map and with each other', (t) async {
    final m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    final tmp = Directory.systemTemp.createTempSync('rows');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = _Paths(tmp);
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    await t.runAsync(_fonts);
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
    t.view.devicePixelRatio = 2.625;
    // your Recon on the map: the map locks on it ("Locked on Recon", the row under the toggles)
    m.conn('ble')
      ..device = 'recon'
      ..link = Link.up;
    Board.I.nodeId = '49709C';
    m.ingestFleet({
      'nodes': [
        {'id': '49709C', 'alias': 'Recon', 'lat': 36.9741, 'lon': -122.0308, 'online': true, 'age': 1, 'color': 190},
      ],
    }, src: 'ble');
    await t.pumpWidget(
      RepaintBoundary(
        key: _shot,
        child: MaterialApp(debugShowCheckedModeBanner: false, theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg, body: MapView())),
      ),
    );
    await _settle(t);

    Rect rowOf(String k) => t.getRect(find.byKey(ValueKey('mapRow:$k')));
    void snug(String what, List<String> rows) {
      final top = t.getRect(find.byType(FlutterMap)).top;
      expect(rowOf(rows.first).top, closeTo(top, 0.5), reason: '$what: the ${rows.first} row ${rowOf(rows.first).top - top} under the top of the map');
      for (var i = 1; i < rows.length; i++) {
        final gap = rowOf(rows[i]).top - rowOf(rows[i - 1]).bottom;
        expect(gap, closeTo(0, 0.5), reason: '$what: $gap between the ${rows[i - 1]} row and the ${rows[i]} row');
      }
    }

    // MORE open: its row of options under the toggles, then the lock's
    await t.tap(find.text('MORE'));
    await _settle(t, 3);
    await _snap(t, 'map_tab_rows');
    snug('more open', ['toggles', 'more', 'lock']);
    // MORE closed: the lock's row straight under the toggles
    await t.tap(find.text('MORE'));
    await _settle(t, 3);
    snug('more closed', ['toggles', 'lock']);
    // the toggles' cells as tall as they were (their tap targets kept), all in one row
    final wd = t.getRect(find.ancestor(of: find.text('WD OFF'), matching: find.byType(InkWell)).first);
    expect(wd.height, greaterThanOrEqualTo(40));
    final cells = [for (final l in ['WD OFF', 'TRACK SESSION', 'DRONES', 'FPV', 'DETS SESSION', 'MORE']) t.getRect(find.ancestor(of: find.text(l), matching: find.byType(InkWell)).first)];
    expect({for (final c in cells) c.top.round()}, hasLength(1), reason: 'all in one row');
    expect({for (final c in cells) c.height.round()}, hasLength(1), reason: 'every cell as tall');

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.nodeId = '';
  });
}
