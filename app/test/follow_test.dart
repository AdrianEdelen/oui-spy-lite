// Following us, or staying around (follow.dart, follow_view.dart): a device the Recon we carry hears
// at 3 places 400 m apart, and still hears 10 minutes after it left the first, follows (Medium);
// one heard 30 minutes at one place, in one go or on separate visits, stays around, at a fixed node
// too as Settings > Following picks; the rest passes. A poor fix places nothing, a catch-up never
// alerts, the user's own gear is never logged; one alert a trip; kept across a restart. A kind
// (body cams, 15 s from the first run) or a device with a time of its own stays around once heard
// that long on one visit, wherever we go, or back at a place: told once a visit.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart' show FlutterMap;
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/alerts.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/follow.dart';
import 'package:ouispy_mesh/data/home_assistant.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/tones.dart' show Sfx;
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/follow_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _lat0 = 45.0, _lon0 = 7.0;
const _dev = 'AA:BB:CC:00:00:01', _dev2 = 'AA:BB:CC:00:00:02';

/// [m] metres north of the start.
double _north(double m) => _lat0 + m / 111195.0;

/// A log of its own, its clock at [t] (each sighting moves it on).
class _Log {
  _Log([FollowRules rules = FollowRules.medium]) {
    f
      ..clock = (() => t)
      ..ours = ((n) => n == 'RECON')
      ..onFollowing = ((r, e) => alerts.add((r.mac, e)))
      ..onStaying = ((r, at, ts) => told.add((r.mac, at)));
    f.configure(rules: rules);
  }
  final f = FollowLog.test();
  final alerts = <(String, FollowEpisode)>[];
  final told = <(String, FollowPlace)>[];
  double t = 1.8e9;

  /// The Recon we carry hears [mac] at [ts] with no fix.
  void blind(String mac, double ts) {
    t = math.max(t, ts);
    f.heard(mac, ts, node: 'RECON');
  }

  /// The Recon we carry hears [mac] at [ts], [northM] up the road (fix good to [acc]).
  void ours(String mac, double ts, double northM, {double acc = 8, bool live = true}) {
    t = math.max(t, ts);
    f.heard(mac, ts, node: 'RECON', lat: _north(northM), lon: _lon0, acc: acc, live: live);
  }

  /// A fixed node hears [mac] at [ts].
  void node(String mac, double ts, String node) {
    t = math.max(t, ts);
    f.heard(mac, ts, node: node);
  }

  FollowKind? kind(String mac) => f.verdictOf(mac)?.kind;
}

class _Link implements LineLink {
  final _l = StreamController<String>.broadcast();
  final _s = StreamController<bool>.broadcast();
  @override
  String get name => 'fake';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => _s.stream;
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async {}
  void feed(String l) => _l.add(l);
}

/// The app's own fonts, so "cut short" means what it means on a phone.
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

/// Nothing cut short (the map's credit line, the map's own, aside).
void _nothingCut(WidgetTester t) {
  final onMap = t.renderObjectList<RenderParagraph>(find.descendant(of: find.byType(FlutterMap), matching: find.byType(RichText))).toSet();
  for (final p in t.renderObjectList<RenderParagraph>(find.byType(RichText))) {
    if (onMap.contains(p)) continue;
    expect(p.didExceedMaxLines, isFalse, reason: 'cut short: "${p.text.toPlainText()}"');
  }
}

final _shot = GlobalKey();

/// With FOLLOW_PNG_DIR set, a picture of the screen there (to look at by eye).
Future<void> _snap(WidgetTester t, String name) async {
  final dir = Platform.environment['FOLLOW_PNG_DIR'];
  if (dir == null) return;
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 1.5);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

Widget _app(Widget home) => RepaintBoundary(key: _shot, child: MaterialApp(theme: buildTheme(), home: home));

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(_fonts);
  const t0 = 1.8e9;

  group('following', () {
    test('a drive: 3 places 400 m apart, still heard 10 minutes on: following, one alert', () {
      final l = _Log();
      // 250 m up the road every 30 s, for 15 minutes
      for (var i = 0; i <= 30; i++) {
        l.ours(_dev, t0 + i * 30, i * 250.0);
        // not yet 10 minutes after it left the first place: passing
        if (i * 30 < 600) expect(l.kind(_dev), FollowKind.passing, reason: 'at ${i * 30} s');
      }
      expect(l.kind(_dev), FollowKind.following);
      expect(l.alerts.length, 1);
      expect(l.alerts.single.$1, _dev);
      final v = l.f.verdictOf(_dev)!;
      final e = v.episodes.single;
      expect(e.pathM, closeTo(7500, 5));
      expect(e.places, 16); // every 500 m from 0 to 7.5 km
      expect(e.marks.first.alongM, 0);
      expect(e.marks.last.alongM, closeTo(7500, 5));
      expect(followWhy(v, (n) => n), 'Came 7.5 km with you: heard at 16 places over 15 min.');
      expect(followAlertWords(e), 'came 7.5 km with you, 16 places, 15 min');
    });

    test('3 places in 4 minutes is not enough; heard with us again 10 minutes on, it is', () {
      final l = _Log();
      l.ours(_dev, t0, 0);
      l.ours(_dev, t0 + 120, 450);
      l.ours(_dev, t0 + 240, 900);
      expect(l.kind(_dev), FollowKind.passing);
      expect(l.alerts, isEmpty);
      l.ours(_dev, t0 + 700, 1350);
      expect(l.kind(_dev), FollowKind.following);
      expect(l.alerts.length, 1);
    });

    test('it came 1 km with us, then waited with us where we parked: following', () {
      final l = _Log();
      l.ours(_dev, t0, 0);
      l.ours(_dev, t0 + 60, 500);
      l.ours(_dev, t0 + 120, 1000);
      for (var s = 180; s <= 1500; s += 60) {
        l.ours(_dev, t0 + s, 1000 + (s % 120 == 0 ? 20 : -20));
      }
      expect(l.kind(_dev), FollowKind.following);
      expect(l.alerts.length, 1);
    });

    test('the GPS wandering while we sit still never makes anything follow', () {
      final l = _Log();
      final rnd = math.Random(7);
      for (var s = 0; s <= 7200; s += 10) {
        l.ours(_dev, t0 + s, (rnd.nextDouble() - 0.5) * 120, acc: 20);
      }
      expect(l.kind(_dev), FollowKind.staying);
      expect(l.alerts, isEmpty);
    });

    test('a fix worse than 75 m places nothing: a drive with one is not placed, no alert', () {
      final l = _Log();
      for (var i = 0; i <= 30; i++) {
        l.ours(_dev, t0 + i * 30, i * 250.0, acc: 200);
      }
      expect(l.kind(_dev), FollowKind.unplaced);
      expect(l.f.verdictOf(_dev)!.nodesOnly, isFalse);
      expect(l.alerts, isEmpty);
    });

    test('two trips hours apart: two alerts, one each', () {
      final l = _Log();
      for (var i = 0; i <= 30; i++) {
        l.ours(_dev, t0 + i * 30, i * 250.0);
      }
      for (var i = 0; i <= 30; i++) {
        l.ours(_dev, t0 + 4 * 3600 + i * 30, 6000 - i * 250.0);
      }
      expect(l.f.verdictOf(_dev)!.episodes.length, 2);
      expect(l.alerts.length, 2);
      expect(followWhy(l.f.verdictOf(_dev)!, (n) => n), endsWith('It came with you on 2 trips.'));
    });

    test("a catch-up's lines from before never alert, and neither does a sighting long past", () {
      final l = _Log();
      for (var i = 0; i <= 30; i++) {
        l.ours(_dev, t0 + i * 30, i * 250.0, live: false);
      }
      expect(l.kind(_dev), FollowKind.following);
      expect(l.alerts, isEmpty);
      final l2 = _Log()..t = t0 + 7200;
      for (var i = 0; i <= 30; i++) {
        l2.ours(_dev, t0 + i * 30, i * 250.0);
      }
      expect(l2.kind(_dev), FollowKind.following);
      expect(l2.alerts, isEmpty);
    });

    test('Low needs more, High says it sooner', () {
      for (final (rules, follows, at) in [(FollowRules.low, false, -1), (FollowRules.medium, true, 600), (FollowRules.high, true, 300)]) {
        final l = _Log(rules);
        var first = -1;
        for (var i = 0; i <= 30; i++) {
          l.ours(_dev, t0 + i * 30, i * 250.0);
          if (first < 0 && l.alerts.isNotEmpty) first = i * 30;
        }
        expect(l.kind(_dev) == FollowKind.following, follows, reason: '$rules');
        expect(first, at, reason: '$rules');
      }
      // Low: 4 places 800 m apart over 30 minutes
      final l = _Log(FollowRules.low);
      for (var i = 0; i <= 70; i++) {
        l.ours(_dev, t0 + i * 30, i * 100.0);
      }
      expect(l.kind(_dev), FollowKind.following);
    });
  });

  group('staying around', () {
    test('heard 35 minutes at one place stays around; 20 minutes passes', () {
      final l = _Log();
      for (var s = 0; s <= 2100; s += 60) {
        l.ours(_dev, t0 + s, 0);
      }
      for (var s = 0; s <= 1200; s += 60) {
        l.ours(_dev2, t0 + s, 0);
      }
      expect(l.kind(_dev), FollowKind.staying);
      expect(followWhy(l.f.verdictOf(_dev)!, (n) => n), 'Heard at one place over 35 min.');
      expect(l.kind(_dev2), FollowKind.passing);
      expect(followWhy(l.f.verdictOf(_dev2)!, (n) => n), 'Heard at one place for 20 min.');
    });

    test('back at the same place 40 minutes later: staying around, 2 visits', () {
      final l = _Log();
      l.ours(_dev, t0, 0);
      l.ours(_dev, t0 + 30, 10);
      l.ours(_dev, t0 + 2400, 40);
      final v = l.f.verdictOf(_dev)!;
      expect(v.kind, FollowKind.staying);
      expect(v.place!.visits, 2);
      expect(followWhy(v, (n) => n), 'Heard at one place over 40 min, 2 visits.');
    });

    test('a fixed node: every node, the ones picked, or the Recon alone', () {
      final l = _Log();
      for (var s = 0; s <= 2400; s += 60) {
        l.node(_dev, t0 + s, 'AB12CD');
      }
      expect(l.kind(_dev), FollowKind.staying);
      expect(followWhy(l.f.verdictOf(_dev)!, (n) => n == 'AB12CD' ? 'Back porch' : n), 'Heard by Back porch over 40 min.');
      l.f.configure(nodes: FollowNodes.none);
      expect(l.kind(_dev), FollowKind.unplaced);
      expect(l.f.verdictOf(_dev)!.nodesOnly, isTrue);
      l.f.configure(nodes: FollowNodes.picked, picked: {'ab12cd'});
      expect(l.kind(_dev), FollowKind.staying);
      l.f.configure(picked: {'FF0011'});
      expect(l.kind(_dev), FollowKind.unplaced);
      // a node never makes it follow, however far apart: only the Recon we carry moves with us
      l.f.configure(nodes: FollowNodes.every);
      l.node(_dev2, t0, 'AB12CD');
      l.node(_dev2, t0 + 900, 'FF0011');
      l.node(_dev2, t0 + 1800, '77EE22');
      expect(l.kind(_dev2), isNot(FollowKind.following));
    });
  });

  group('staying around, a time of its own', () {
    _Log told([double after = 15]) => _Log()..f.tellAfter = ((mac) => mac == _dev ? after : 0);

    test('a body cam heard 20 s near us, with no fix: staying around, told once; 10 s is not yet', () {
      final l = told();
      l.blind(_dev, t0);
      l.blind(_dev, t0 + 10);
      expect(l.told, isEmpty);
      expect(l.kind(_dev), FollowKind.unplaced);
      l.blind(_dev, t0 + 20);
      expect(l.told.length, 1);
      expect(l.told.single.$2.node, '');
      expect(followStayWords(l.told.single.$2, (n) => n), 'heard near you over 20 s');
      final v = l.f.verdictOf(_dev)!;
      expect(v.kind, FollowKind.staying);
      expect(v.tell, isTrue);
      expect(v.stayS, 15);
      expect(followWhy(v, (n) => n), 'Heard near you over 20 s.');
      // the same visit says nothing more
      for (var s = 30; s <= 120; s += 10) {
        l.blind(_dev, t0 + s);
      }
      expect(l.told.length, 1);
      // a device with no time of its own: never told, however long
      for (var s = 0; s <= 2400; s += 10) {
        l.blind(_dev2, t0 + s);
      }
      expect(l.f.verdictOf(_dev2)!.kind, FollowKind.staying);
      expect(l.f.verdictOf(_dev2)!.tell, isFalse);
      expect(l.told.length, 1);
    });

    test('heard while we drive: it stays around us, wherever we are', () {
      final l = told();
      // 250 m up the road every 10 s: a new place each time, one visit
      for (var i = 0; i <= 3; i++) {
        l.ours(_dev, t0 + i * 10, i * 250.0);
      }
      expect(l.told.length, 1);
      expect(l.kind(_dev), FollowKind.staying);
      final v = l.f.verdictOf(_dev)!;
      expect(v.visit!.spanS, 30);
      expect(v.visit!.placed.length, 4);
      expect(followWhy(v, (n) => n), 'Heard near you over 30 s.');
    });

    test('a new visit after a gap is told again; 5 s tells at the first report after it', () {
      final l = told(5);
      l.blind(_dev, t0);
      expect(l.told, isEmpty);
      l.blind(_dev, t0 + 10);
      expect(l.told.length, 1);
      l.blind(_dev, t0 + 20);
      // 20 minutes unheard: a visit of its own
      l.blind(_dev, t0 + 1220);
      expect(l.told.length, 1);
      l.blind(_dev, t0 + 1230);
      expect(l.told.length, 2);
    });

    test('a fixed node: told by the node, once even when the Recon hears it too; not with Recon only', () {
      final l = told();
      l.node(_dev, t0, 'AB12CD');
      l.blind(_dev, t0 + 5);
      l.node(_dev, t0 + 10, 'AB12CD');
      l.blind(_dev, t0 + 15);
      l.node(_dev, t0 + 20, 'AB12CD');
      expect(l.told.length, 1);
      expect(followStayWords(l.told.single.$2, (n) => n == 'AB12CD' ? 'Back porch' : n), 'heard by Back porch over 20 s');
      l.blind(_dev, t0 + 25);
      l.node(_dev, t0 + 30, 'AB12CD');
      expect(l.told.length, 1);
      final l2 = told()..f.configure(nodes: FollowNodes.none);
      for (var s = 0; s <= 60; s += 10) {
        l2.node(_dev, t0 + s, 'AB12CD');
      }
      expect(l2.told, isEmpty);
      expect(l2.kind(_dev), FollowKind.unplaced);
    });

    test('back at a place it was heard at before: told on its return', () {
      final l = told();
      l.ours(_dev, t0, 0);
      expect(l.told, isEmpty);
      l.ours(_dev, t0 + 7200, 30);
      expect(l.told.length, 1);
      expect(l.told.single.$2.visits, 2);
      expect(followStayWords(l.told.single.$2, (n) => n), 'back at one place: heard over 2 h, 2 visits');
      expect(followWhy(l.f.verdictOf(_dev)!, (n) => n), 'Heard at one place over 2 h, 2 visits.');
      // somewhere else, once: not yet
      l.ours(_dev2, t0, 0);
      l.f.tellAfter = (_) => 15;
      l.ours(_dev2, t0 + 7200, 5000);
      expect(l.told.length, 1);
    });

    test("a catch-up's lines are never told; kept across a restart, a visit told is not told again", () {
      final l = told();
      for (var s = 0; s <= 30; s += 10) {
        l.t = t0 + 3600;
        l.f.heard(_dev, t0 + s, node: 'RECON', live: false);
      }
      expect(l.told, isEmpty);
      final l2 = told();
      l2.blind(_dev, t0);
      l2.blind(_dev, t0 + 20);
      expect(l2.told.length, 1);
      final l3 = told()..t = l2.t;
      l3.f.fromJson(jsonDecode(jsonEncode(l2.f.toJson())));
      expect(l3.f.recOf(_dev)!.stayTs, l2.f.recOf(_dev)!.stayTs);
      l3.blind(_dev, t0 + 30);
      expect(l3.told, isEmpty);
    });
  });

  group('kept and left out', () {
    test("the user's own gear is never logged, and its record goes when it is called mine", () {
      final l = _Log();
      l.ours(_dev, t0, 0);
      l.ours(_dev2, t0, 0);
      l.f.configure(mine: {_dev.toLowerCase()});
      expect(l.f.recOf(_dev), isNull);
      l.ours(_dev, t0 + 60, 0);
      expect(l.f.recOf(_dev), isNull);
      expect(l.f.recOf(_dev2), isNotNull);
      l.f.configure(mine: {});
      l.ours(_dev, t0 + 120, 0);
      expect(l.f.recOf(_dev), isNotNull);
    });

    test('kept across a restart: the stays and the alert; a device heard before the file is read keeps both', () {
      final l = _Log();
      for (var i = 0; i <= 30; i++) {
        l.ours(_dev, t0 + i * 30, i * 250.0);
      }
      l.node(_dev2, t0, 'AB12CD');
      final j = l.f.toJson();
      final l2 = _Log()..t = l.t;
      l2.node(_dev2, t0 + 600, 'AB12CD'); // heard since the app came up
      l2.f.fromJson(j);
      expect(l2.kind(_dev), FollowKind.following);
      expect(l2.f.recOf(_dev)!.alertTs, l.f.recOf(_dev)!.alertTs);
      expect(l2.f.recOf(_dev2)!.stays.single.spanS, 600);
      // the trip that alerted does not again
      l2.ours(_dev, t0 + 31 * 30, 31 * 250.0);
      expect(l2.alerts, isEmpty);
      // older than two weeks: gone
      final l3 = _Log()..t = t0 + 15 * 86400;
      l3.f.fromJson(j);
      expect(l3.f.recs, isEmpty);
    });

    test('forget and clear', () {
      final l = _Log();
      l.ours(_dev, t0, 0);
      l.ours(_dev2, t0, 0);
      l.f.forget(_dev.toLowerCase());
      expect(l.f.recOf(_dev), isNull);
      l.f.clear();
      expect(l.f.recs, isEmpty);
    });
  });

  group('in the app', () {
    late Model m;
    setUp(() async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      m = Model();
      final s = Settings();
      await s.load();
      App.I = App.forTest(m, s, Dashboard(m, s));
    });

    test("every live sighting of a node's catch reaches the follow log, by the node that heard it", () {
      final got = <(String, String)>[];
      m.onSighted = (mac, ts, node) => got.add((mac, node));
      m.ingestDet({'id': 1, 'ts': m.now, 'node': 'AB12CD', 'mac': _dev, 'type': 'SVC', 'descr': 'Axon body camera', 'dom': 'ble', 'source': 'ble'});
      m.ingestSighting({'mac': _dev, 'ts': m.now + 10, 'node': '49709C', 'descr': 'Axon body camera', 'type': 'SVC', 'dom': 'ble'});
      m.ingestSighting({'mac': _dev, 'ts': m.now + 20, 'descr': 'Axon body camera', 'type': 'SVC', 'dom': 'ble'}); // (no node: none)
      m.ingestDet({'id': 2, 'ts': m.now, 'node': 'AB12CD', 'mac': _dev2, 'type': 'RID', 'descr': 'DRONE x', 'dom': 'ble', 'source': 'ble'});
      m.ingestPast([
        {'id': 3, 'ts': m.now - 900, 'node': 'AB12CD', 'mac': _dev, 'type': 'SVC', 'descr': 'Axon body camera', 'dom': 'ble'},
      ]);
      expect(got, [(_dev, 'AB12CD'), (_dev, '49709C')]);
    });

    test('a board update names the node that heard it', () async {
      final got = <(String, String)>[];
      m.onSighted = (mac, ts, node) => got.add((mac, node));
      final link = _Link();
      final mesh = LocalMesh(m, link, store: MeshStore.test(null, false));
      App.I.ble = mesh;
      await mesh.start();
      link.feed('{"mac":"$_dev","rssi":-60,"type":"OUI","desc":"Axon Body","node":"AD5484","dom":"ble"}');
      link.feed('{"mac":"$_dev","rssi":-55,"type":"OUI","desc":"Axon Body","node":"49709C","dom":"ble","upd":1}');
      await Future<void>.delayed(const Duration(milliseconds: 20));
      expect(got, [(_dev, 'AD5484'), (_dev, '49709C')]);
      await mesh.stop();
    });

    test('the alert: its head, line, title, sound and Home Assistant type; a muted device none', () {
      m.targets[_dev] = Target(_dev)
        ..descr = 'Axon body camera'
        ..dom = 'ble'
        ..type = 'SVC';
      final seen = <Alert>[];
      final sub = m.alertStream.listen(seen.add);
      addTearDown(sub.cancel);
      m.followAlert(_dev, 'came 2.4 km with you, 3 places, 12 min', ts: m.now);
      final a = m.alerts.first;
      expect(a.follow, 'came 2.4 km with you, 3 places, 12 min');
      expect(a.why, 'following you: came 2.4 km with you, 3 places, 12 min');
      expect(alertHead(a), 'Following you');
      expect(alertLine(a, m), contains('came 2.4 km with you, 3 places, 12 min'));
      expect(AlertOut.titleOf(a), 'FOLLOWING YOU');
      expect(alertSfx(a), Sfx.watch);
      expect(haAlertType(a), 'following');
      expect(haAlert(a, m, positions: false)['following'], 'came 2.4 km with you, 3 places, 12 min');
      expect(haEntities.first.events, contains('following'));
      expect(m.alertsUnacked, 1);
      expect(alertsHead(m.alerts, m.alertsUnacked), 'Following you');
      m.followAlert(_dev, 'again', ts: m.now);
      expect(alertsHead(m.alerts, m.alertsUnacked), '2 following you');
      m.toggleMute(_dev);
      m.followAlert(_dev, 'muted', ts: m.now);
      expect(m.alerts.length, 2);
      // a watched one alerts muted or not
      m.watcher = (d) => d.mac == _dev ? 'MAC $_dev' : null;
      m.followAlert(_dev, 'watched', ts: m.now);
      expect(m.alerts.length, 3);
      expect(m.alerts.first.watch, 'MAC $_dev');
      expect(alertHead(m.alerts.first), 'Following you');
    });

    test("a wardrive line says where it was heard, the board on this phone's or not, live or caught up", () async {
      final got = <(String, double?, bool, bool)>[];
      Wardrive.onPlaced = (d, node, ts, at, {required own, required live}) => got.add((d.mac, at?.lat, own, live));
      addTearDown(() => Wardrive.onPlaced = null);
      final w = Wardrive(persist: false);
      w.ingest({'t': 'ble', 'mac': _dev, 'rssi': -60, 'lat': _lat0, 'lon': _lon0, 'acc': 5}, ts: t0);
      w.ingest({'t': 'ble', 'mac': _dev2, 'rssi': -60}, ts: t0, node: 'AB12CD');
      expect(got, [(_dev, _lat0, true, true), (_dev2, null, false, true)]);
    });

    test("a detection's kind, and the time it is told by: its own, its kind's, any detection's; kept", () async {
      expect(followKind('Axon body cam: TASER International CID (Axon body cams)'), 'Axon body cam');
      expect(followKind('I-PRO body cam: I-PRO body cam [mesh A1B2C3]'), 'I-PRO body cam');
      expect(followKind('My own filter'), 'My own filter');
      expect(followKind('  '), isNull);
      final s = App.I.s;
      expect(s.followTell, {'Axon body cam': 15, 'I-PRO body cam': 15});
      m.targets[_dev] = Target(_dev)..descr = 'Axon body cam: Axon Enterprise OUI (IEEE)';
      m.targets[_dev2] = Target(_dev2)..descr = 'Tracker: AirTag, separated';
      expect(followTell(_dev), (s: 15, from: FollowTellFrom.kind, kind: 'Axon body cam'));
      expect(followTell(_dev2), (s: 0, from: FollowTellFrom.none, kind: 'Tracker'));
      expect(followTellOf(_dev2), 0);
      s.followTellAny = 60;
      expect(followTell(_dev2), (s: 60, from: FollowTellFrom.any, kind: 'Tracker'));
      setFollowTellKind('Tracker', -1);
      expect(followTell(_dev2).from, FollowTellFrom.kind);
      expect(followTellOf(_dev2), 0);
      setFollowTellDev(_dev2.toLowerCase(), 5);
      expect(followTell(_dev2), (s: 5, from: FollowTellFrom.device, kind: 'Tracker'));
      setFollowTellDev(_dev, -1);
      expect(followTellOf(_dev), 0);
      setFollowTellDev(_dev, 0);
      expect(s.followTellDev.containsKey(_dev), isFalse);
      expect(followTellOf(_dev), 15);
      // a kind's name in any case is the one kind
      setFollowTellKind('axon BODY cam', 30);
      expect(s.followTell.keys.where((k) => k.toLowerCase() == 'axon body cam').length, 1);
      expect(followTellOf(_dev), 30);
      setFollowTellKind('I-PRO body cam', 0);
      await s.save();
      final s2 = Settings();
      await s2.load();
      expect(s2.followTell, {'axon BODY cam': 30, 'Tracker': -1});
      expect(s2.followTellDev, {_dev2: 5});
      expect(s2.followTellAny, 60);
      // the kinds Settings lists: the Recon's presets first, then what the detections here have
      m.targets['AA:BB:CC:00:00:03'] = Target('AA:BB:CC:00:00:03')..descr = 'Flock: Falcon camera';
      final kinds = followKinds();
      expect(kinds.take(followPresetKinds.length), followPresetKinds);
      expect(kinds.skip(followPresetKinds.length), ['Flock']);
    });

    test('the MAP tab: one following us in red, one told it stays around in amber, a node-only one at its node', () {
      final was = FollowLog.I;
      final l = _Log()..f.tellAfter = ((mac) => 15);
      FollowLog.I = l.f;
      addTearDown(() => FollowLog.I = was);
      const dev3 = 'AA:BB:CC:00:00:03', dev4 = 'AA:BB:CC:00:00:04';
      m.nodes['AB12CD'] = FleetNode({'id': 'AB12CD', 'alias': 'Back porch', 'lat': _lat0, 'lon': _lon0});
      for (var i = 0; i <= 30; i++) {
        l.ours(_dev, t0 + i * 30, i * 250.0); // told it stays at 30 s, then following
      }
      for (var i = 0; i <= 3; i++) {
        l.ours(_dev2, t0 + 1000 + i * 10, i * 250.0); // stays around us as we drive
        l.node(dev3, t0 + 1000 + i * 10, 'AB12CD'); // stays around the back porch
      }
      l.ours(dev4, t0 + 1000, 0); // passing: not on the map
      final r = followOnMap(0, m, onTap: (_) {});
      final texts = [for (final x in r.labels) x.text];
      expect(texts.where((x) => x.endsWith('FOLLOWING')).length, 1);
      expect(texts.where((x) => x.endsWith('STAYING')).length, 2);
      expect(r.lines.length, 2); // the trip, and our way through the stay as we drove
      expect(r.labels.firstWhere((x) => x.text.endsWith('STAYING') && x.point.latitude == _lat0).point.longitude, _lon0);
      // only what went on since the map's start
      expect(followOnMap(t0 + 3600, m, onTap: (_) {}).labels, isEmpty);
      expect(l.told.map((x) => x.$1).toSet(), {_dev, _dev2, dev3});
    });

    test('the staying-around alert: its head, line, title, sound and Home Assistant type', () {
      m.targets[_dev] = Target(_dev)
        ..descr = 'Axon body cam: Axon Enterprise OUI (IEEE)'
        ..dom = 'ble'
        ..type = 'OUI';
      m.followAlert(_dev, 'heard near you over 20 s', ts: m.now, staying: true);
      final a = m.alerts.first;
      expect(a.stay, 'heard near you over 20 s');
      expect(a.follow, isNull);
      expect(a.why, 'staying around: heard near you over 20 s');
      expect(alertHead(a), 'Staying around');
      expect(alertLine(a, m), contains('heard near you over 20 s'));
      expect(AlertOut.titleOf(a), 'STAYING AROUND');
      expect(alertSfx(a), Sfx.watch);
      expect(haAlertType(a), 'staying');
      expect(haAlert(a, m, positions: false)['staying'], 'heard near you over 20 s');
      expect(haAlert(a, m, positions: false)['what'], 'Staying around');
      expect(haEntities.first.events, contains('staying'));
      m.followAlert(_dev, 'heard near you over 30 s', ts: m.now, staying: true);
      expect(alertsHead(m.alerts, m.alertsUnacked), '2 staying around');
      m.followAlert(_dev, 'came 2.4 km with you, 3 places, 12 min', ts: m.now);
      expect(alertsHead(m.alerts, m.alertsUnacked), '3 alerts');
    });

    test('wired up: a body cam the Recon on this phone hears 20 s is a Staying around alert, once', () async {
      final was = FollowLog.I;
      FollowLog.I = FollowLog.test();
      addTearDown(() {
        FollowLog.I = was;
        Wardrive.onPlaced = null;
      });
      wireFollow(m, App.I.s);
      final now = m.now;
      const descr = 'Axon body cam: Axon Enterprise OUI (IEEE)';
      List<Alert> staying() => [for (final a in m.alerts) if (a.stay != null) a];
      m.ingestDet({'id': 1, 'ts': now, 'node': 'LOCAL', 'mac': _dev, 'type': 'OUI', 'descr': descr, 'dom': 'ble', 'source': 'ble'});
      m.ingestSighting({'mac': _dev, 'ts': now + 10, 'node': 'LOCAL', 'descr': descr, 'type': 'OUI', 'dom': 'ble'});
      expect(staying(), isEmpty);
      m.ingestSighting({'mac': _dev, 'ts': now + 20, 'node': 'LOCAL', 'descr': descr, 'type': 'OUI', 'dom': 'ble'});
      expect(staying().length, 1);
      expect(staying().single.stay, 'heard near you over 20 s');
      m.ingestSighting({'mac': _dev, 'ts': now + 30, 'node': 'LOCAL', 'descr': descr, 'type': 'OUI', 'dom': 'ble'});
      expect(staying().length, 1);
      // a tracker has no time of its own: never told
      for (var i = 0; i <= 6; i++) {
        m.ingestSighting({'mac': _dev2, 'ts': now + i * 10, 'node': 'LOCAL', 'descr': 'Tracker: AirTag, separated', 'type': 'MFR', 'dom': 'ble'});
      }
      expect(staying().length, 1);
      // until any detection is given one
      App.I.s.followTellAny = 30;
      await App.I.s.save();
      m.ingestSighting({'mac': _dev2, 'ts': now + 70, 'node': 'LOCAL', 'descr': 'Tracker: AirTag, separated', 'type': 'MFR', 'dom': 'ble'});
      expect(staying().length, 2);
    });
  });

  testWidgets('the device page: following, why, the trip and its places; This is mine', (t) async {
    t.view.physicalSize = const Size(412 * 3, 2600 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    addTearDown(() => FlutterError.onError = onError);
    late Model m;
    late Settings s;
    await t.runAsync(() async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      m = Model();
      s = Settings();
      await s.load();
      App.I = App.forTest(m, s, Dashboard(m, s));
    });
    final was = FollowLog.I;
    final l = _Log();
    FollowLog.I = l.f;
    addTearDown(() => FollowLog.I = was);
    for (final mac in [_dev, _dev2]) {
      m.targets[mac] = Target(mac)
        ..descr = 'Axon body camera'
        ..dom = 'ble'
        ..type = 'SVC'
        ..first = m.now - 60
        ..last = m.now;
    }
    for (var i = 0; i <= 30; i++) {
      l.ours(_dev, t0 + i * 30, i * 250.0);
    }
    l.ours(_dev2, t0, 0);

    await t.pumpWidget(_app(const DeviceDetail(mac: _dev)));
    await t.pump(const Duration(milliseconds: 300));
    _nothingCut(t);
    await _snap(t, 'device_following');
    expect(find.text('AROUND YOU'), findsOneWidget);
    expect(find.text('FOLLOWING'), findsOneWidget);
    expect(find.text('Came 7.5 km with you: heard at 16 places over 15 min.'), findsOneWidget);
    expect(find.text('First heard with you'), findsOneWidget);
    expect(find.text('10 more places'), findsOneWidget);
    expect(find.text('7.5 km on'), findsOneWidget);
    await t.ensureVisible(find.byKey(const ValueKey('followMine')));
    expect(find.text('This is mine'), findsOneWidget);
    await t.tap(find.byKey(const ValueKey('followMine')));
    await t.pump(const Duration(milliseconds: 300));
    expect(s.followMine, {_dev});
    expect(find.text('MINE'), findsOneWidget);
    expect(find.text('Mine'), findsOneWidget);

    // one heard briefly: passing, where and when
    await t.pumpWidget(_app(const DeviceDetail(mac: _dev2)));
    await t.pump(const Duration(milliseconds: 300));
    _nothingCut(t);
    await _snap(t, 'device_passing');
    expect(find.text('PASSING'), findsOneWidget);
    expect(find.text('Heard briefly at one place.'), findsOneWidget);
    expect(find.text('With you'), findsOneWidget);

    // a device never logged: nothing
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: 'AA:BB:CC:00:00:09')));
    await t.pump(const Duration(milliseconds: 300));
    expect(find.byKey(const ValueKey('followPanel')), findsNothing);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 6));
  });

  testWidgets('the device page: a body cam staying around, the way it went, and the time it is told by', (t) async {
    t.view.physicalSize = const Size(412 * 3, 2600 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no tiles in a test
      onError?.call(d);
    };
    addTearDown(() => FlutterError.onError = onError);
    late Model m;
    late Settings s;
    await t.runAsync(() async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      m = Model();
      s = Settings();
      await s.load();
      App.I = App.forTest(m, s, Dashboard(m, s));
    });
    final was = FollowLog.I;
    final l = _Log()..f.tellAfter = followTellOf;
    FollowLog.I = l.f;
    addTearDown(() => FollowLog.I = was);
    m.targets[_dev] = Target(_dev)
      ..descr = 'Axon body cam: Axon Enterprise OUI (IEEE)'
      ..dom = 'ble'
      ..type = 'OUI'
      ..first = m.now - 60
      ..last = m.now;
    // heard while we drove, 250 m every 10 s
    for (var i = 0; i <= 3; i++) {
      l.ours(_dev, t0 + i * 10, i * 250.0);
    }
    expect(l.told.length, 1);

    await t.pumpWidget(_app(const DeviceDetail(mac: _dev)));
    await t.pump(const Duration(milliseconds: 300));
    _nothingCut(t);
    await _snap(t, 'device_staying');
    expect(find.text('STAYING AROUND'), findsOneWidget);
    expect(find.text('Heard near you over 30 s.'), findsOneWidget);
    expect(find.text('Near you'), findsOneWidget);
    expect(find.text('With you'), findsNothing); // (the places passed on the way: the map says them)
    expect(find.text('TELL ME AFTER'), findsOneWidget);
    expect(find.text('THIS ONE'), findsOneWidget);
    expect(find.text('AXON BODY CAM'), findsOneWidget);
    expect(find.text('Tells you when it stays around 15 s, like every Axon body cam.'), findsOneWidget);
    // this one: 5 s
    await t.ensureVisible(find.byKey(const ValueKey('followTellDev')));
    await t.tap(find.byKey(const ValueKey('followTellDev')));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(find.text('5 s').last);
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    expect(s.followTellDev, {_dev: 5});
    expect(find.text('Tells you when it stays around 5 s.'), findsOneWidget);
    // every Axon body cam: off
    await t.tap(find.byKey(const ValueKey('followTellKind')));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(find.text('Off').last);
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    expect(s.followTell.containsKey('Axon body cam'), isFalse);
    expect(find.text('OFF'), findsOneWidget);
    // (this one's own 5 s still says)
    expect(find.text('Tells you when it stays around 5 s.'), findsOneWidget);
    _nothingCut(t);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 6));
  });

  testWidgets('Settings > Following: tell me when it stays, by kind, any detection, and by device', (t) async {
    t.view.physicalSize = const Size(412 * 3, 2000 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    late Model m;
    late Settings s;
    await t.runAsync(() async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      m = Model();
      s = Settings();
      await s.load();
      App.I = App.forTest(m, s, Dashboard(m, s));
    });
    m.targets[_dev] = Target(_dev)..descr = 'Flock: Falcon camera';
    m.targets[_dev2] = Target(_dev2)..descr = 'Tracker: AirTag, separated';
    s.followTellDev[_dev2] = 10;
    await t.pumpWidget(_app(const Scaffold(body: SingleChildScrollView(child: FollowSettings()))));
    await t.pump(const Duration(milliseconds: 200));
    _nothingCut(t);
    await _snap(t, 'settings_staying');
    expect(find.text('Tell me when it stays'), findsOneWidget);
    for (final k in [...followPresetKinds, 'Flock']) {
      expect(find.byKey(ValueKey('followTell-$k')), findsOneWidget, reason: k);
    }
    expect(find.text('ANY DETECTION'), findsOneWidget);
    expect(find.text('OFF'), findsNWidgets(11)); // any detection, every kind but the body cams, and the reminder while it is near
    expect(find.text('15 S'), findsNWidgets(2)); // the body cams
    expect(find.text('Tracker: AirTag, separated'), findsOneWidget);
    expect(find.text('Tells you when it stays around 10 s. $_dev2'), findsOneWidget);
    // police gear: 30 s
    await t.tap(find.byKey(const ValueKey('followTell-Police gear')));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(find.text('30 s').last);
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    expect(s.followTell['Police gear'], 30);
    // any detection: 5 min
    await t.tap(find.byKey(const ValueKey('followTellAny')));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(find.text('5 min').last);
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    expect(s.followTellAny, 300);
    expect(find.text('AS ANY'), findsNWidgets(8)); // every kind with no time of its own
    // with any detection on, a kind can be never
    await t.tap(find.byKey(const ValueKey('followTell-Tracker')));
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(find.text('Never').last);
    await t.pump();
    await t.pump(const Duration(milliseconds: 500));
    expect(s.followTell['Tracker'], -1);
    // the tracker back to its kind's
    await t.tap(find.text('As its kind'));
    await t.pump(const Duration(milliseconds: 300));
    expect(s.followTellDev, isEmpty);
    _nothingCut(t);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
  });

  testWidgets('Settings > Following: how sure, fixed nodes and the nodes picked', (t) async {
    t.view.physicalSize = const Size(412 * 3, 1600 * 3);
    t.view.devicePixelRatio = 3;
    addTearDown(t.view.reset);
    late Model m;
    late Settings s;
    await t.runAsync(() async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      m = Model();
      s = Settings();
      await s.load();
      App.I = App.forTest(m, s, Dashboard(m, s));
    });
    m.nodes['AB12CD'] = FleetNode({'id': 'AB12CD', 'alias': 'Back porch'});
    await t.pumpWidget(_app(const Scaffold(body: SingleChildScrollView(child: FollowSettings()))));
    await t.pump(const Duration(milliseconds: 200));
    _nothingCut(t);
    expect(find.textContaining('heard with you at 3 places 400 m apart, over 10 min'), findsOneWidget);
    await t.tap(find.text('HIGH'));
    await t.pump(const Duration(milliseconds: 200));
    expect(s.followLevel, 2);
    expect(find.textContaining('heard with you at 3 places 300 m apart, over 5 min'), findsOneWidget);
    expect(find.byKey(const ValueKey('followNode-AB12CD')), findsNothing);
    await t.tap(find.text('PICKED'));
    await t.pump(const Duration(milliseconds: 200));
    expect(s.followNodes, 2);
    await t.tap(find.byKey(const ValueKey('followNode-AB12CD')));
    await t.pump(const Duration(milliseconds: 200));
    expect(s.followPicked, {'AB12CD'});
    _nothingCut(t);
    await _snap(t, 'settings_following');
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 1));
  });
}
