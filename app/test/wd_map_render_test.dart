// The WARDRIVE page on a phone (views/wardrive_view.dart): the map first, its bar across the
// top, the wardrivers and the Labels toggle bottom left, Start / Pause / Stop bottom right, the
// tracks under the dots, the detections ringed red with their names; zoomed in close, each
// device's name beside its dot, small and in a pill, as the detections' are, until Labels hides
// every name; the maximized map the same. Laid out with no overflow, on a 412 px phone and a
// narrow 360 px one. With WDMAP_PNG_DIR set, each state is saved there as a PNG in the app's
// fonts.
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show LabelLayer;
import 'package:ouispy_mesh/views/map_view.dart' show ArtPin;
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/wd_map_layer.dart';
import 'package:ouispy_mesh/views/wd_flag.dart' show WdMapPrefs;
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

/// The smallest Pause and Stop may shrink to on the narrowest phone (still a finger's width).
const _rowMin = 26.0;

String _mac(int n) => [0x02, 0x10, (n >> 16) & 0xFF, (n >> 8) & 0xFF, n & 0xFF, 0x42].map((x) => x.toRadixString(16).padLeft(2, '0').toUpperCase()).join(':');

/// A morning's drive and the drive going on now: streets of Wi-Fi and BLE along each track, a
/// second wardriver on the mesh, the phone's fix at the end of today's track.
Future<void> _drive(Wardrive w) async {
  final now = DateTime.now().millisecondsSinceEpoch / 1000;
  const lat0 = 36.9741, lon0 = -122.0308;
  // the morning's: east along one street, then north
  await w.startSession(at: now - 4 * 3600);
  var n = 0;
  for (var i = 0; i < 400; i++) {
    final la = i < 200 ? lat0 : lat0 + (i - 200) * 0.00006, lo = i < 200 ? lon0 + i * 0.00008 : lon0 + 200 * 0.00008;
    final t = now - 4 * 3600 + i * 3;
    w.gotFixAt(WdFix(la, lo, 4), t);
    for (var k = 0; k < 3; k++) {
      final wifi = (n % 5) != 0;
      w.ingest({
        't': wifi ? 'wifi' : 'ble',
        'mac': _mac(n),
        'rssi': -60 - n % 30,
        if (wifi) 'ssid': ['NETGEAR${n % 90}', 'xfinitywifi', 'HOME-${n % 77}', 'Starbucks WiFi', 'TP-Link_${n % 50}'][n % 5],
        if (wifi) 'ch': [1, 6, 11, 36, 149][n % 5],
        if (wifi) 'sec': ['WPA2', 'WPA2', 'open', 'WPA3', 'WPA'][n % 5],
        if (!wifi) 'name': n % 3 == 0 ? 'Tile' : '',
        'lat': la + (k - 1) * 0.00012,
        'lon': lo + (k.isEven ? 0.0001 : -0.0001),
      }, ts: t);
      n++;
    }
  }
  w.stopSession(at: now - 3.5 * 3600);
  // the one going on now: west along a parallel street, a node of the mesh along too
  await w.startSession(at: now - 1200);
  for (var i = 0; i < 300; i++) {
    final la = lat0 - 0.0016, lo = lon0 + 0.016 - i * 0.00006;
    final t = now - 1200 + i * 4;
    w.gotFixAt(WdFix(la, lo, 4), t);
    for (var k = 0; k < 2; k++) {
      final wifi = (n % 4) != 0;
      w.ingest({
        't': wifi ? 'wifi' : 'ble',
        'mac': _mac(n),
        'rssi': -55 - n % 35,
        if (wifi) 'ssid': ['ATT${n % 99}', 'Spectrum_${n % 40}', 'linksys', 'Guest'][n % 4],
        if (wifi) 'ch': [1, 6, 11, 44][n % 4],
        if (wifi) 'sec': ['WPA2', 'open', 'WPA2', 'WPA2/WPA3'][n % 4],
        'lat': la + (k == 0 ? 0.00015 : -0.00015),
        'lon': lo,
        if (i % 3 == 0) 'node': 'A1B2C3',
      }, ts: t);
      n++;
    }
  }
  // just now
  for (var i = 0; i < 4; i++) {
    w.ingest({'t': 'wifi', 'mac': _mac(90000 + i), 'rssi': -48, 'ssid': ['Pretty Fly for a Wi-Fi', 'Hotel_Guest_5G', 'eero', 'Orbi53'][i], 'ch': 6, 'sec': 'WPA2', 'lat': lat0 - 0.0016, 'lon': lon0 + 0.016 - 300 * 0.00006 + i * 0.00005}, ts: now - 2);
  }
  await w.settle();
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();
  SharedPreferences.setMockInitialValues({});

  testWidgets('the wardrive page and its maximized map: bar, wardrivers, Labels, recording, tracks, names, detections', (t) async {
    final m = Model();
    final st = Settings();
    App.I = App.forTest(m, st, Dashboard(m, st));
    final tmp = Directory.systemTemp.createTempSync('wdmap');
    PathProviderPlatform.instance = _Paths(tmp);
    await t.runAsync(() async {
      await _fonts();
      await MacDb.reset();
      MacDb.factory = databaseFactoryFfi;
      MacDb.pathOverride = '${tmp.path}/ouispy.db';
      await Wardrive.I.load();
      await _drive(Wardrive.I);
    });
    // two of them are detections (the Detections' targets), ringed red and named: one just now
    // beside you, one on the street with a description long enough to wrap
    m.targets[_mac(90001)] = Target(_mac(90001))..descr = 'Flock camera';
    m.targets[_mac(1798)] = Target(_mac(1798))..descr = 'Axon body camera, heard on three drives this week';
    if (_pngDir != null) debugDisableShadows = false;
    // no map tiles in a test (no network): their failures are not this test's
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return;
      onError?.call(d);
    };
    addTearDown(() => FlutterError.onError = onError); // (the last map's may fail once the test is over)
    final b = Board.I;
    b.family = BoardFamily.recon;
    b.nodeId = '49709C';
    b.ctl.wdOn = true;
    b.ctl.wd = {'on': true, 'wifi': 812, 'ble': 233, 'zb': 4, 'fix': false, 'c5': 'scan', 'ch': '1,6,11'};

    Future<void> settle() async {
      for (var i = 0; i < 6; i++) {
        await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 150)));
        await t.pump(const Duration(milliseconds: 100));
      }
    }

    // the bottom row: the wardrivers' pill, Labels beside it (a square as tall as the row, as
    // Pause and Stop are), Detections (the spider, a square), Track (as tall, its word on it)
    // and Lock on me (a square), all level with Labels, then the recording; each clear of the
    // next, all inside the width
    // ([uniform]: Pause and Stop full size; on a 360 phone with a node picked out, the funnel
    // widening the pill, they shrink to fit rather than run off the edge)
    void bottomRow(double w, String where, {bool uniform = true}) {
      final pill = t.getRect(find.ancestor(of: find.byIcon(Ph.carProfile), matching: find.byType(InkWell)).first);
      final labels = t.getRect(find.byTooltip('Labels'));
      final dets = t.getRect(find.byTooltip('Detections'));
      final track = t.getRect(find.byTooltip("Track: this session's. Tap for every drive's"));
      final lock = t.getRect(find.byTooltip('Lock on me'));
      final stop = t.getRect(find.byTooltip('Stop'));
      final rec = t.getRect(find.ancestor(of: find.byTooltip('Stop'), matching: find.byType(Row)).first);
      if (uniform) {
        expect(labels.size, stop.size, reason: 'Labels: a square as tall as the row ($where)');
        expect(labels.bottom, closeTo(stop.bottom, 0.01), reason: 'Labels in the bottom row ($where)');
      } else {
        expect(stop.height, inInclusiveRange(_rowMin, labels.height), reason: 'Stop shrunk to fit, still a button ($where)');
        expect(stop.center.dy, closeTo(labels.center.dy, 0.01), reason: 'Stop level with Labels ($where)');
      }
      expect(labels.left, greaterThan(pill.right), reason: 'Labels beside the wardrivers, never over them ($where)');
      expect(dets.size, labels.size, reason: 'Detections: a square as tall as the row ($where)');
      expect(dets.bottom, closeTo(labels.bottom, 0.01), reason: 'Detections in the bottom row, level with Labels ($where)');
      expect(dets.left, greaterThan(labels.right), reason: 'Detections beside Labels ($where)');
      expect(track.height, closeTo(labels.height, 0.01), reason: 'Track as tall as the row ($where)');
      expect(track.bottom, closeTo(labels.bottom, 0.01), reason: 'Track in the bottom row, level with Labels ($where)');
      expect(track.left, greaterThan(dets.right), reason: 'Track beside Detections ($where)');
      expect(lock.size, labels.size, reason: 'Lock on me: a square as tall as the row ($where)');
      expect(lock.bottom, closeTo(labels.bottom, 0.01), reason: 'Lock on me in the bottom row, level with Labels ($where)');
      expect(lock.left, greaterThan(track.right), reason: 'Lock on me beside Track ($where)');
      expect(rec.left, greaterThan(lock.right), reason: 'the recording clear of Lock on me ($where)');
      expect(pill.left, greaterThanOrEqualTo(0), reason: where);
      expect(rec.right, lessThanOrEqualTo(w), reason: where);
    }

    // Labels lit (its tag and its frame in the accent) or dim, both at once: the frame read
    // from what is drawn (the shape the button's Material paints, which it could animate)
    void labelsLit(bool on, String where) {
      final btn = find.byTooltip('Labels');
      final tag = t.widget<Icon>(find.descendant(of: btn, matching: find.byType(Icon)));
      final drawn = t.widget<PhysicalShape>(find.descendant(of: btn, matching: find.byType(PhysicalShape))).clipper as ShapeBorderClipper;
      expect(tag.color, on ? C.accent : C.silk, reason: 'the tag, Labels ${on ? 'on' : 'off'} ($where)');
      expect((drawn.shape as RoundedRectangleBorder).side.color, on ? C.accent : C.silkLine, reason: 'the frame, Labels ${on ? 'on' : 'off'} ($where)');
    }

    // the red rings of the detections on the map
    int rings() => t
        .widgetList<Widget>(find.byWidgetPredicate((w) => w is CircleLayer))
        .expand((l) => (l as CircleLayer).circles)
        .where((c) => c.borderColor == C.red)
        .length;

    // the detections on the screen: their names' boxes and their red rings
    ({List<Rect> names, List<Rect> rings}) detections() {
      final cam = t.widget<FlutterMap>(find.byType(FlutterMap)).mapController!.camera;
      final o = t.getTopLeft(find.byType(FlutterMap));
      final names = <Rect>[];
      for (final e in find.descendant(of: find.byType(MarkerLayer), matching: find.textContaining('camera')).evaluate()) {
        final b = e.findAncestorRenderObjectOfType<RenderDecoratedBox>()!;
        names.add(b.localToGlobal(Offset.zero) & b.size);
      }
      return (
        names: names,
        rings: [
          for (final l in t.widgetList<Widget>(find.byWidgetPredicate((w) => w is CircleLayer)))
            for (final c in (l as CircleLayer).circles)
              if (c.borderColor == C.red) Rect.fromCircle(center: o + cam.latLngToScreenOffset(c.point), radius: 17),
        ],
      );
    }

    // the detections' names never over one another or over a ring, however close they are
    void detectionsClear(String where) {
      final d = detections();
      for (var i = 0; i < d.names.length; i++) {
        for (final r in d.rings) {
          expect(d.names[i].overlaps(r), isFalse, reason: 'a detection\'s name clear of every ring ($where)');
        }
        for (var j = i + 1; j < d.names.length; j++) {
          expect(d.names[i].overlaps(d.names[j]), isFalse, reason: 'detections\' names never over one another ($where)');
        }
      }
    }

    // zoomed in close by you: each device's name beside its dot, whole, smaller than the other
    // maps' labels and in a pill, none over another, a tap on one opening its device; each
    // detection's name beside its red ring, in its red frame (flat, no glow), as small and as round;
    // Labels hides every name, the dots and rings staying, and shows them again (kept on the
    // phone). Saved as [png] and [png]_off.
    Future<void> names(String png) async {
      final ctl = t.widget<FlutterMap>(find.byType(FlutterMap)).mapController!;
      final was = ctl.camera;
      final fix = Wardrive.I.fix!;
      ctl.move(LatLng(fix.lat, fix.lon), 19);
      await settle();
      expect(ctl.camera.zoom, 19);
      final shown = find.descendant(of: find.byType(LabelLayer), matching: find.byType(RichText));
      expect(shown, findsWidgets, reason: 'names zoomed in close ($png)');
      // each name: its pill (the box round it), where that is on the screen, its text
      final pills = <(RenderDecoratedBox, Rect, String)>[];
      for (final e in shown.evaluate()) {
        final p = e.renderObject! as RenderParagraph;
        final text = p.text.toPlainText();
        final what = '"$text" ($png)';
        expect(p.didExceedMaxLines, isFalse, reason: 'never cut short: $what');
        expect(p.textSize.width, lessThanOrEqualTo(p.size.width + 0.01), reason: 'never cut short: $what');
        expect(p.textSize.height, lessThanOrEqualTo(p.size.height + 0.01), reason: 'never cut short: $what');
        expect(p.text.style!.fontSize, inInclusiveRange(8.5, 9.0), reason: 'smaller than the other maps\' labels (10): $what');
        final box = e.findAncestorRenderObjectOfType<RenderDecoratedBox>()!;
        final r = ((box.decoration as BoxDecoration).borderRadius! as BorderRadius).topLeft;
        expect(r.x, closeTo(box.size.height / 2, 0.01), reason: 'a pill, its corners half its height: $what');
        pills.add((box, box.localToGlobal(Offset.zero) & box.size, text));
      }
      for (var i = 0; i < pills.length; i++) {
        for (var j = i + 1; j < pills.length; j++) {
          expect(pills[i].$2.overlaps(pills[j].$2), isFalse, reason: 'names never over one another ($png)');
        }
      }

      // the detections' names: white in the red frame, flat, smaller than they were
      // (10.5), the short one a pill, the long one wrapped onto more lines with the same round
      // corners; never cut short
      final flags = find.descendant(of: find.byType(MarkerLayer), matching: find.textContaining('camera'));
      expect(flags, findsNWidgets(2), reason: 'each detection named ($png)');
      expect(rings(), 2, reason: 'each detection ringed red ($png)');
      final corners = <double>{}, lines = <int>{};
      final map = t.getRect(find.byType(FlutterMap));
      RenderDecoratedBox? flock;
      for (final e in flags.evaluate()) {
        final p = e.renderObject! as RenderParagraph;
        final style = p.text.style!;
        final what = '"${p.text.toPlainText()}" ($png)';
        expect(p.didExceedMaxLines, isFalse, reason: 'never cut short: $what');
        expect(p.textSize.width, lessThanOrEqualTo(p.size.width + 0.01), reason: 'never cut short: $what');
        expect(p.textSize.height, lessThanOrEqualTo(p.size.height + 0.01), reason: 'never cut short: $what');
        expect(style.fontSize, inInclusiveRange(8.5, 9.0), reason: 'smaller than before (10.5): $what');
        expect(style.color, C.text, reason: what);
        final box = e.findAncestorRenderObjectOfType<RenderDecoratedBox>()!;
        final at = box.localToGlobal(Offset.zero) & box.size;
        expect(at.left, greaterThanOrEqualTo(map.left), reason: 'inside the map, never off its edge: $what');
        expect(at.right, lessThanOrEqualTo(map.right), reason: 'inside the map, never off its edge: $what');
        final dec = box.decoration as BoxDecoration;
        expect((dec.border! as Border).top.color, C.red, reason: 'its red frame: $what');
        expect(dec.boxShadow ?? const <BoxShadow>[], isEmpty, reason: 'flat, no glow (the user, 0.2.322): $what');
        final r = (dec.borderRadius! as BorderRadius).topLeft.x;
        final n = (p.textSize.height / (style.fontSize! * style.height!)).round();
        if (n == 1) expect(r, closeTo(box.size.height / 2, 0.01), reason: 'a pill, its corners half its height: $what');
        if (n > 1) expect(r, lessThan(box.size.height / 2), reason: 'round corners, clear of its text: $what');
        corners.add(r);
        lines.add(n);
        if (p.text.toPlainText().contains('Flock')) flock = box;
      }
      expect(lines, contains(1), reason: 'the short one on a line ($png)');
      expect(lines.any((n) => n > 1), isTrue, reason: 'the long one wrapped ($png)');
      expect(corners, hasLength(1), reason: 'the same round corners however many lines ($png)');
      // the devices' names keep off the detections' rings and names (drawn over them)
      detectionsClear(png);
      final det = detections();
      for (final p in pills) {
        for (final f in [...det.names, ...det.rings]) {
          expect(p.$2.overlaps(f), isFalse, reason: '"${p.$3}" clear of the detections ($png)');
        }
      }
      await _snap(t, png);

      // a tap on a detection's name opens its device too
      final at = flock!.localToGlobal(flock.size.center(Offset.zero));
      expect(t.hitTestOnBinding(at).path.any((h) => h.target == flock), isTrue, reason: 'the Flock camera\'s name in the open ($png)');
      await t.tapAt(at);
      await settle();
      final opened = find.byType(DraggableScrollableSheet);
      expect(opened, findsOneWidget, reason: 'a tap on a detection\'s name opens its device ($png)');
      expect(
        find.descendant(of: opened, matching: find.text('Hotel_Guest_5G')),
        findsWidgets,
        reason: png,
      );
      Navigator.of(t.element(opened)).pop();
      await t.pump();
      await t.pump(const Duration(milliseconds: 400));
      expect(opened, findsNothing);

      // a tap on a name (one in the open: not under the bar, a box or a button) opens its device
      final open = pills.firstWhere(
        (x) => t.hitTestOnBinding(x.$2.center).path.any((h) => h.target == x.$1),
        orElse: () => fail('no name in the open to tap ($png)'),
      );
      await t.tapAt(open.$2.center);
      await t.pump();
      await t.pump(const Duration(milliseconds: 400));
      final sheet = find.byType(DraggableScrollableSheet);
      expect(sheet, findsOneWidget, reason: 'a tap on a name opens its device ($png)');
      expect(
        find.descendant(of: sheet, matching: find.text(open.$3)),
        findsWidgets,
        reason: 'the device named "${open.$3}" ($png)',
      );
      Navigator.of(t.element(sheet)).pop();
      await t.pump();
      await t.pump(const Duration(milliseconds: 400));
      expect(sheet, findsNothing);

      // Labels off: no names at all, the devices' or the detections' (the dots, the red rings
      // and their art stay), and the phone keeps it; on again: back
      labelsLit(true, png);
      await t.tap(find.byTooltip('Labels'));
      await t.pump();
      expect(WdMapPrefs.I.labels, isFalse);
      labelsLit(false, png);
      expect(shown, findsNothing, reason: 'Labels off hides every name ($png)');
      expect(flags, findsNothing, reason: 'and every detection\'s name ($png)');
      expect(rings(), 2, reason: 'the red rings stay ($png)');
      expect(find.byWidgetPredicate((w) => w is ArtPin && w.color == C.red), findsNWidgets(2), reason: 'and the art in them ($png)');
      await t.runAsync(() async => expect((await SharedPreferences.getInstance()).getBool('wdmap.labels'), isFalse));
      await _snap(t, '${png}_off');
      await t.tap(find.byTooltip('Labels'));
      await t.pump();
      expect(WdMapPrefs.I.labels, isTrue);
      labelsLit(true, png);
      expect(shown, findsWidgets, reason: 'Labels on shows them again ($png)');
      expect(flags, findsNWidgets(2), reason: 'the detections\' names too ($png)');
      ctl.move(was.center, was.zoom);
      await t.pump();
    }

    // as in the app: the header, the search and the tabs above the page, the tab bar under it
    const headerH = 330.0, tabBarH = 80.0, screenH = 915.0;
    for (final (w, name) in [(412.0, 'phone'), (360.0, 'narrow')]) {
      t.view.physicalSize = Size(w * 2.625, screenH * 2.625);
      t.view.devicePixelRatio = 2.625;
      await t.pumpWidget(
        RepaintBoundary(
          key: _shot,
          child: MaterialApp(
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
              bottomNavigationBar: Container(height: tabBarH, color: C.panel),
            ),
          ),
        ),
      );
      await settle();
      expect(find.byTooltip('This session: tap for every wardrive'), findsOneWidget, reason: 'SESSION / ALL: one button');
      expect(find.text('SESSION'), findsNWidgets(2), reason: "the dots' SESSION and Track's");
      expect(find.byTooltip('Pause'), findsOneWidget);
      expect(find.byTooltip('Stop'), findsOneWidget);
      expect(find.textContaining('placed'), findsNothing, reason: 'the placed / GPS tag is gone');
      // the map's bottom row sits above the tab bar, never under it, and fits the width
      for (final f in [find.byTooltip('Stop'), find.byTooltip('Pause'), find.byIcon(Ph.carProfile), find.byTooltip('Labels')]) {
        expect(t.getRect(f).bottom, lessThanOrEqualTo(screenH - tabBarH), reason: 'above the tab bar on the $name phone');
      }
      expect(t.getRect(find.byTooltip('Stop')).right, lessThanOrEqualTo(w));
      bottomRow(w, 'the $name phone');
      // Track on its own, whatever the dots show: ALL draws every drive's while the dots stay
      // the session's, OFF none, and back to the session's
      // (the running drive's track is its live trail; the saved drives' are its tracks)
      ({Set<String> runs, bool live}) drawn() {
        final l = t.widget<WdLayer>(find.byType(WdLayer));
        return (runs: {for (final tr in l.tracks) tr.run}, live: l.live?.isNotEmpty ?? false);
      }

      final ours = drawn();
      expect(ours.live || ours.runs.isNotEmpty, isTrue, reason: "Track SESSION: the session's drive ($name)");
      await t.tap(find.byTooltip("Track: this session's. Tap for every drive's"));
      await settle();
      expect(find.text('ALL'), findsOneWidget, reason: 'Track ALL ($name)');
      expect(drawn().runs.difference(ours.runs), isNotEmpty, reason: "Track ALL: every drive's, the morning's too, the dots still the session's ($name)");
      expect(find.byTooltip('This session: tap for every wardrive'), findsOneWidget, reason: 'the dots still SESSION');
      expect(t.getRect(find.byTooltip("Track: every drive's. Tap for none")).bottom, closeTo(t.getRect(find.byTooltip('Labels')).bottom, 0.01));
      await t.tap(find.byTooltip("Track: every drive's. Tap for none"));
      await settle();
      expect(drawn().runs, isEmpty, reason: 'Track OFF ($name)');
      expect(drawn().live, isFalse, reason: 'Track OFF: not the live trail either ($name)');
      expect(find.descendant(of: find.byTooltip("Track: off. Tap for this session's"), matching: find.text('OFF')), findsOneWidget); // (FREEDRIVER's car says OFF too)
      await _snap(t, '${name}_0_track_off');
      await t.tap(find.byTooltip("Track: off. Tap for this session's"));
      await settle();
      expect(drawn().runs, ours.runs, reason: "Track SESSION again ($name)");
      expect(drawn().live, ours.live, reason: "Track SESSION again: the live trail ($name)");
      // Detections (the spider): off, the red rings (their art and names with them) go, the
      // dots stay; on, back
      final r0 = rings();
      expect(r0, greaterThan(0), reason: 'the detections ringed ($name)');
      await t.tap(find.byTooltip('Detections'));
      await settle();
      expect(rings(), 0, reason: 'Detections off ($name)');
      expect(t.widget<WdLayer>(find.byType(WdLayer)).dots.count, greaterThan(0), reason: 'the dots stay ($name)');
      await _snap(t, '${name}_0_dets_off');
      await t.tap(find.byTooltip('Detections'));
      await settle();
      expect(rings(), r0, reason: 'Detections on again ($name)');
      // zoomed out the two detections are a few pixels apart: their names still clear
      detectionsClear('the $name phone, zoomed out');
      await _snap(t, '${name}_1_session');
      // a node picked out elsewhere puts a funnel on the pill: the row still fits
      Wardrive.I.setPick({'A1B2C3'});
      await t.pump(const Duration(milliseconds: 400)); // (the wardrive tells its listeners within 300 ms)
      expect(find.byIcon(Ph.funnel), findsOneWidget);
      bottomRow(w, 'the $name phone, a node picked out', uniform: w >= 400);
      Wardrive.I.setPick({});
      await settle();

      // the wardrivers: folded at the start; their pill's box grows straight up from it,
      // compact, and Hide on its top edge folds it (so does the pill)
      expect(find.text('WARDRIVERS'), findsNothing, reason: 'the wardrivers start folded ($name)');
      await t.tap(find.byIcon(Ph.carProfile));
      await settle();
      expect(find.text('WARDRIVERS'), findsOneWidget);
      final pill = t.getRect(find.ancestor(of: find.byIcon(Ph.carProfile), matching: find.byType(InkWell)).first);
      final box = t.getRect(find.byKey(const ValueKey('wd-drivers-box')));
      expect(box.bottom, closeTo(pill.top + 1, 0.5), reason: 'the box sits on its pill, one edge between them ($name)');
      expect(box.left, closeTo(pill.left, 0.5), reason: 'it grows straight up from the pill ($name)');
      expect(box.width, lessThanOrEqualTo(300), reason: 'compact, never across the map ($name)');
      expect(box.height, lessThanOrEqualTo(t.getRect(find.byType(FlutterMap).first).height * 0.42 + 0.5), reason: 'compact ($name)');
      await _snap(t, '${name}_2_drivers');
      await t.tap(find.byKey(const ValueKey('wd-drivers-hide')));
      await t.pump(const Duration(milliseconds: 300));
      expect(find.text('WARDRIVERS'), findsNothing, reason: 'Hide folds it ($name)');
      await t.tap(find.byIcon(Ph.carProfile));
      await settle();
      expect(find.text('WARDRIVERS'), findsOneWidget);
      await t.tap(find.byIcon(Ph.carProfile));
      await t.pump(const Duration(milliseconds: 300));
      expect(find.text('WARDRIVERS'), findsNothing, reason: 'the pill folds it too ($name)');

      // ALL: every wardrive, the morning's drive too, the map framed on all of it
      await t.tap(find.byTooltip('This session: tap for every wardrive'));
      await settle();
      expect(find.text('ALL'), findsOneWidget, reason: "the dots' ALL (Track still SESSION: its own)");
      await _snap(t, '${name}_3_all');
      // BLE off: the Bluetooth devices go, the rest stay
      await t.tap(find.byTooltip('BLE'));
      await settle();
      await _snap(t, '${name}_4_all_no_ble');
      await t.tap(find.byTooltip('BLE'));
      await t.tap(find.text('ALL'));
      await settle();

      // paused
      await t.tap(find.byTooltip('Pause'));
      await t.pump(const Duration(milliseconds: 300));
      expect(find.byTooltip('Resume'), findsOneWidget);
      expect(find.text('PAUSED'), findsOneWidget);
      await _snap(t, '${name}_5_paused');
      await t.tap(find.byTooltip('Resume'));
      await t.pump(const Duration(milliseconds: 300));

      // the names zoomed in close, and Labels
      await names('${name}_6_labels');

      // maximized: the same row, Labels in it
      await t.tap(find.byTooltip('Full screen'));
      await settle();
      expect(find.byTooltip('Close'), findsOneWidget);
      bottomRow(w, 'the $name phone, maximized');
      expect(t.getRect(find.byTooltip('Labels')).bottom, lessThanOrEqualTo(screenH));
      await _snap(t, '${name}_7_full');
      await names('${name}_8_full_labels');
      await t.tap(find.byTooltip('Close'));
      await t.pumpAndSettle(const Duration(milliseconds: 100));
    }
    await t.pumpWidget(const SizedBox());
    // past the wardrive's 30 s state write (Pause and Resume start one, if none is due): the
    // test must not depend on whether an earlier one happened to fire before them
    await t.pump(const Duration(seconds: 31));
    // the maps' last reads finished and answered before the database is waited on: one still
    // out (a pumped frame's) answers only on a pump, and the database's queue (writes behind
    // it) would wait for it for good
    await settle();
    debugDisableShadows = true;
    t.view.reset();
    await t.runAsync(() async {
      Wardrive.I.stopSession();
      await Wardrive.I.settle();
      await MacDb.reset();
    });
    MacDb.factory = null;
    MacDb.pathOverride = null;
  });
}
