// FOXHUNTER's report of the device it hunts (a detection line described FOXHUNT TARGET, once a
// second while it hears its target) is the hunt's echo, never a detection (data/hunt_echo.dart).
// The user: "If we stop hunting a target it shouldn't still have the foxhunt target device". A
// hunt started, its echoes heard, the hunt stopped: no FOXHUNT TARGET on any row (the hunt's
// lists, Detect, the Feed, the device's page), the echo never counted, no device record made of
// it; a real detection of the same device stays as it is, and the echo's signal stays a reading
// of the hunt. What an older app kept of echoes goes when the store is read (memory and the
// database), the hours and the counts less them. Made-up devices throughout.
import 'dart:async';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/hunt_deletes.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/mirror.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/foxhunt_view.dart';
import 'package:ouispy_mesh/views/probes_view.dart' show probeKnown;
import 'package:ouispy_mesh/views/search_view.dart' show searchQuery;
import 'package:ouispy_mesh/views/watch_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

import 'recon_ctl_test.dart' show FakeBackend, pump;

class EchoLink implements LineLink {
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

// a Recon on the link, Foxhunter its mode
const _reconTlm = 'TLM {"v":1,"id":"A1B2C3","role":"solo","mode":"scan","mesh":0,"ch":6,"kind":"reconblue","app":"foxhunter","nodes":[]}';
const _foxIdle = 'FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":false,"led":true}';
String _foxOn(String mac) => 'FOX {"target":"$mac","rssi":-58,"ago":300,"tracking":true,"buzzer":false,"led":true}';

// the device hunted (a camera a node also caught for real) and one only ever hunted, by a
// Foxhunter elsewhere on the mesh
const _cam = 'D4:11:22:33:44:01', _only = 'D4:11:22:33:44:07';
const _camWhat = 'Hallway body camera';

/// The board's echo of its target, as fox_feed sends it.
String _echo(String mac, {int rssi = -58, String node = 'A1B2C3'}) =>
    '{"mac":"$mac","alias":"","rssi":$rssi,"type":"MAC","match":"$mac","desc":"FOXHUNT TARGET","node":"$node","dom":"ble"}';

/// A real catch of [mac] by a node's filters.
String _real(String mac) => '{"mac":"$mac","alias":"","rssi":-61,"type":"OUI","match":"D4:11:22","desc":"$_camWhat","node":"A1B2C3","dom":"ble"}';

late Model m;
late LocalMesh mesh;
late EchoLink link;
late FakeBackend fake;

double get _wall => DateTime.now().millisecondsSinceEpoch / 1000;

Future<void> _app(WidgetTester t) async {
  t.view.physicalSize = const Size(412 * 3, 915 * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  m = Model();
  final st = Settings();
  await st.load();
  link = EchoLink();
  mesh = LocalMesh(m, link, store: MeshStore.test(null, false));
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = mesh;
  HuntDeletes.I = HuntDeletes();
  Wardrive.I.devices.clear();
  Probes.I.live.clear();
  searchQuery.value = '';
  devicesTab.value = 0;
  final onError = FlutterError.onError;
  FlutterError.onError = (d) {
    if (d.library == 'image resource service') return; // no tiles in a test
    onError?.call(d);
  };
  addTearDown(() => FlutterError.onError = onError);
  fake = FakeBackend();
  Board.I.attach(fake);
  await t.runAsync(() async {
    await mesh.start();
    fake.feed(_reconTlm);
    fake.feed(_foxIdle);
    await pump();
  });
}

Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  // (its ticks stop; the rest of its stop runs out with the pumps)
  unawaited(mesh.stop());
  await t.pump(const Duration(seconds: 1));
  Board.I.detach();
  Board.I.reset();
  Probes.I.live.clear();
  await t.pump(const Duration(seconds: 6));
}

/// Lines on the link, taken in.
Future<void> _lines(WidgetTester t, List<String> ls) => t.runAsync(() async {
  for (final l in ls) {
    link.feed(l);
  }
  await Future<void>.delayed(const Duration(milliseconds: 40));
});

Widget _page(Widget body) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  home: Scaffold(backgroundColor: C.bg, body: SafeArea(child: body)),
);

/// No text anywhere on the screen says FOXHUNT TARGET.
void _noTag(String where) => expect(find.textContaining('FOXHUNT TARGET', findRichText: true), findsNothing, reason: where);

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  late Directory tmp;
  setUpAll(() async {
    await Lookup.I.load();
    tmp = Directory.systemTemp.createTempSync('huntecho');
    PathProviderPlatform.instance = _Paths(tmp);
  });
  tearDownAll(() => tmp.deleteSync(recursive: true));

  testWidgets('a hunt started, its echoes heard, stopped: no FOXHUNT TARGET on any row, never counted, no record made of it; a real detection of the device stays', (t) async {
    await _app(t);
    // the hunt on the camera; its echoes once a second, and a Foxhunter elsewhere on the mesh
    // hunting another device; the camera caught for real by a node's filters as well
    await t.runAsync(() async {
      fake.feed(_foxOn(_cam));
      await pump();
    });
    await _lines(t, [for (var i = 0; i < 5; i++) ...[_echo(_cam, rssi: -64 + i), _echo(_only, node: 'B2C3D4')], _real(_cam)]);
    Probes.I.live.add(ProbeHeard(_cam, 'Bluebird Lab', -61, 6, ProbeDev.band24, _wall - 5));
    // during the hunt: the echo no detection, its signal the hunt's reading
    expect([for (final d in m.dets) d.descr], [_camWhat], reason: 'the real catch alone');
    expect(m.echoOf(_cam)?.rssi, -60, reason: 'the newest echo, a reading of the hunt');
    expect(m.echoOf(_only)?.node, 'B2C3D4');
    // the hunt stopped
    await t.runAsync(() async {
      fake.feed(_foxIdle);
      await pump();
    });
    // what the app keeps: nothing of the echo but its signal
    expect(m.dets, hasLength(1));
    expect(m.targets[_cam]!.descr, _camWhat, reason: 'its real description, never the hunt\'s');
    expect(m.targets.containsKey(_only), isFalse, reason: 'a device only hunted: no record, nothing on the maps');
    expect(m.alerts.where((a) => a.det.descr.startsWith('FOXHUNT')), isEmpty);
    expect([for (final d in mesh.store.dets) d['descr']], [_camWhat], reason: 'the store keeps the real catch alone');
    expect(mesh.store.devices[_cam]!['descr'], _camWhat);
    expect(mesh.store.devices.containsKey(_only), isFalse, reason: 'no device record made of an echo');
    expect(probeKnown(_cam).detected, _camWhat, reason: 'the Probes row\'s line: what really caught it');
    // the hunt's lists: DETECTIONS counts the real catch, no row says FOXHUNT TARGET
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    expect(find.text('DETECTIONS 1'), findsOneWidget, reason: 'the echo never counted');
    _noTag('Hunt > Detections');
    await t.tap(find.text('PROBES 1'));
    await t.pump(const Duration(milliseconds: 500));
    expect(find.text(_cam), findsOneWidget);
    expect(find.text(_camWhat), findsOneWidget, reason: 'its real catch, under its MAC');
    _noTag('Hunt > Probes');
    await t.pumpWidget(const SizedBox());
    // Detect, the Feed, the device's page
    await t.pumpWidget(_page(const WatchView()));
    await t.pump(const Duration(seconds: 1));
    _noTag('Detect');
    expect(find.text(_only), findsNothing, reason: 'a device only hunted is no detection');
    await t.pumpWidget(const SizedBox());
    await t.pumpWidget(_page(const DevicesView()));
    await t.pump(const Duration(seconds: 2));
    _noTag('the Feed');
    expect(find.text(_only), findsNothing);
    for (final mac in [_cam, _only]) {
      await t.pumpWidget(const SizedBox());
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: DeviceDetail(mac: mac)));
      await t.pump(const Duration(milliseconds: 500));
      _noTag('$mac\'s page');
    }
    await _done(t);
  });

  test('the dashboard\'s and a card\'s echoes: never a detection, no description on a device record', () {
    final m = Model();
    m.ingestState({
      'recent': [
        {'mac': _only, 'ts': 1000, 'node': 'B2C3D4', 'type': 'MAC', 'descr': 'FOXHUNT TARGET', 'rssi': -55},
        {'mac': _cam, 'ts': 990, 'node': 'A1B2C3', 'type': 'OUI', 'descr': _camWhat, 'rssi': -61},
      ],
    });
    m.ingestPast([
      {'mac': _only, 'ts': 900, 'node': 'B2C3D4', 'type': 'MAC', 'descr': 'FOXHUNT TARGET', 'rssi': -57},
    ]);
    m.ingestSighting({'mac': _cam, 'ts': 1010, 'descr': 'FOXHUNT TARGET', 'type': 'MAC', 'dom': 'ble', 'seen_by': [['A1B2C3', -50, 0]]});
    expect([for (final d in m.dets) d.mac], [_cam]);
    expect(m.targets[_cam]!.descr, _camWhat, reason: 'a sighting carrying the hunt\'s words leaves the record as it was');
    expect(m.targets.containsKey(_only), isFalse);
    expect(m.echoOf(_cam)?.rssi, -50, reason: 'the sighting\'s signal: the hunt\'s reading');
    // the dashboard's copy into the phone's store
    final st = MeshStore.test(null, false);
    Mirror.det(st, {'mac': _only, 'ts': 1000.0, 'node': 'B2C3D4', 'type': 'MAC', 'descr': 'FOXHUNT TARGET', 'rssi': -55});
    Mirror.det(st, {'mac': _cam, 'ts': 1001.0, 'node': 'A1B2C3', 'type': 'OUI', 'descr': _camWhat, 'rssi': -61});
    Mirror.device(st, {'mac': _only, 'first': 900, 'last': 1000, 'descr': 'FOXHUNT TARGET', 'dom': 'ble'});
    expect([for (final d in st.dets) d['mac']], [_cam]);
    expect(st.devices[_only]?['descr'], isNull, reason: 'the dashboard\'s record of it, without the hunt\'s words');
  });

  test('an older app\'s store (memory and its file): the echoes kept then go when it is read, the hours and the total less them; real ones stay', () async {
    final st = MeshStore.test(null, false);
    const h = 1000 ~/ 3600;
    st.dets = [
      {'id': 1, 'ts': 1000.0, 'mac': _cam, 'node': 'A1B2C3', 'type': 'OUI', 'descr': _camWhat},
      for (var i = 0; i < 4; i++) {'id': 2 + i, 'ts': 1001.0 + i, 'mac': _only, 'node': 'B2C3D4', 'type': 'MAC', 'descr': 'FOXHUNT TARGET'},
    ];
    st.devices = {
      _cam: {'first': 1000.0, 'last': 1004.0, 'hits': 2, 'descr': 'FOXHUNT TARGET', 'type': 'MAC'},
      _only: {'first': 1001.0, 'last': 1004.0, 'hits': 4, 'descr': 'FOXHUNT TARGET'},
    };
    st.hours = {'$h': 5};
    st.total = 5;
    await st.load();
    expect([for (final d in st.dets) d['descr']], [_camWhat]);
    expect(st.devices[_cam]!.containsKey('descr'), isFalse, reason: 'the hunt\'s words off the record');
    expect(st.devices[_only]!.containsKey('descr'), isFalse);
    expect((st.hours['$h'], st.total), (1, 1), reason: 'counted once, the real catch');
  });

  test('an older app\'s database: its echoes deleted once, the devices\' records without the hunt\'s words, the count less them; the real detections kept', () async {
    final db = await MacDb.openAt(inMemoryDatabasePath, with_: databaseFactoryFfi);
    addTearDown(() async {
      try {
        await db.db.close();
      } catch (_) {}
    });
    // the store as an older app filled it: echoes kept as detections, a record described by one
    final old = MeshStore.test(db, false);
    await old.load();
    old.intel(_cam, 1000, dom: 'ble', type: 'OUI', descr: _camWhat, name: '', node: 'A1B2C3', rssi: -61);
    old.addDet({'id': 1, 'ts': 1000.0, 'mac': _cam, 'node': 'A1B2C3', 'type': 'OUI', 'dom': 'ble', 'descr': _camWhat, 'rssi': -61}, 1000);
    for (var i = 0; i < 6; i++) {
      old.intel(_only, 1001.0 + i, dom: 'ble', type: 'MAC', descr: 'FOXHUNT TARGET', name: '', node: 'B2C3D4', rssi: -55);
      old.addDet({'id': 2 + i, 'ts': 1001.0 + i, 'mac': _only, 'node': 'B2C3D4', 'type': 'MAC', 'dom': 'ble', 'descr': 'FOXHUNT TARGET', 'rssi': -55}, 1001.0 + i);
    }
    await db.flush();
    await db.flush();
    expect((await db.db.rawQuery("SELECT COUNT(*) AS n FROM mesh_det WHERE descr LIKE 'FOXHUNT%'")).first['n'], 6);
    // (an older app never marked its database cleaned)
    await db.db.rawDelete("DELETE FROM kv WHERE k = 'mesh.huntEchoesGone'");
    // this app reads it
    final st = MeshStore.test(db, false);
    await st.load();
    expect((await db.db.rawQuery("SELECT COUNT(*) AS n FROM mesh_det WHERE descr LIKE 'FOXHUNT%'")).first['n'], 0, reason: 'the echoes deleted');
    expect((await db.db.rawQuery('SELECT descr FROM mesh_det')).map((r) => r['descr']).toList(), [_camWhat], reason: 'the real detection kept');
    final rec = (await db.db.rawQuery('SELECT descr, j FROM mesh_dev WHERE mac = ?', [_only])).single;
    expect(rec['descr'], isNull);
    expect('${rec['j']}'.contains('FOXHUNT'), isFalse, reason: 'its record without the hunt\'s words');
    expect(st.detCount, 1, reason: 'the count less them');
    expect([for (final d in st.dets) d['descr']], [_camWhat], reason: 'memory read from what is left');
    expect(await db.getKv('mesh.huntEchoesGone'), isNotNull, reason: 'done once');
  });
}
