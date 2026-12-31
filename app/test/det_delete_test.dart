// A long press on a detection's row offers to delete it (views/det_menu.dart), in every list:
// the Feed, Detect, Alerts, the Drones tab and the FPV tab. A detected device takes every
// detection of it (the store, the feed, the alerts, its map fixes); a Remote ID drone its log,
// its flights and its other radios too, its name staying; an FPV find itself, and a row that
// stands for its channel every find there; a wardrive's detection goes off the list until it
// is heard again. A plain wardrive device is no detection: the sheet says so, Delete greyed.
import 'dart:async';
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/data/watch.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart';
import 'package:ouispy_mesh/views/det_menu.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/drones_view.dart';
import 'package:ouispy_mesh/views/fpv_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';
import 'package:shared_preferences/shared_preferences.dart';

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
}

const _axon = '00:25:DF:28:06:92', _other = 'AA:BB:CC:00:11:22';
const _drone = '60:60:1F:12:34:56', _droneWifi = '60:60:1F:12:34:57';

late Model m;
late LocalMesh mesh;

Future<void> _app(WidgetTester t) async {
  // a tall phone, so a list builds every row at once
  t.view.physicalSize = const Size(412 * 3, 2400 * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  m = Model();
  final st = Settings();
  await st.load(); // as the app does at start (its saves need it)
  mesh = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = mesh;
  Wardrive.I.devices.clear();
  Fpv.I.dets.clear();
  Fpv.I.contacts.clear();
  Fpv.I.snaps.clear();
}

/// A detection as the phone's board link records one: folded into its device's record, kept
/// in the store's list, and in the feed.
void _caught(String mac, double ts, {String type = 'OUI', String descr = 'Axon Body Camera', String dom = 'ble', String node = '49709C'}) {
  final row = {'id': ts.round(), 'ts': ts, 'node': node, 'mac': mac, 'type': type, 'descr': descr, 'dom': dom, 'rssi': -60, 'source': 'ble'};
  mesh.store.intel(mac, ts, dom: dom, type: type, descr: descr, name: '', node: node, rssi: -60);
  mesh.store.addDet(row, ts);
  m.ingestDet(row);
}

Widget _host(Widget body) => MaterialApp(theme: buildTheme(), home: Scaffold(body: body));

/// Long-presses [row], checks the sheet, and taps its Delete.
Future<void> _delete(WidgetTester t, Finder row) async {
  await t.longPress(row);
  await t.pumpAndSettle();
  expect(find.text('Delete this detection'), findsOneWidget);
  await t.tap(find.text('Delete this detection'));
  await t.pumpAndSettle();
}

/// The saves a delete starts (the store's, the finds') and the model's coalesced notify.
Future<void> _drain(WidgetTester t) => t.pump(const Duration(seconds: 6));

/// The app's own fonts: rows are measured as on a phone, not in the tests' block font.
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

FpvDet _find(int ch, double ts) => FpvDet(ts: ts, mhz: 5658 + ch, channel: ch, level: 0.6);

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  setUpAll(_fonts);

  testWidgets('a long press on a detection deletes every detection of it, nothing else', (t) async {
    await _app(t);
    _caught(_axon, m.now - 30);
    _caught(_axon, m.now - 20);
    _caught(_other, m.now - 10, descr: 'Flagged tracker');
    expect(m.targets.containsKey(_axon), isTrue);
    final det = m.dets.firstWhere((d) => d.mac == _axon);
    var dropped = 0;
    await t.pumpWidget(_host(DetRow(det, onDeleted: () => dropped++)));
    await t.longPress(find.byType(DetRow));
    await t.pumpAndSettle();
    // the sheet says which one, and what Delete takes
    expect(find.text(_axon), findsWidgets);
    expect(find.textContaining('Every detection of it goes from this phone for good'), findsOneWidget);
    await t.tap(find.text('Delete this detection'));
    await t.pumpAndSettle();
    expect(dropped, 1);
    expect(m.dets.where((d) => d.mac == _axon), isEmpty);
    expect(m.alerts.where((a) => a.det.mac == _axon), isEmpty);
    expect(m.targets.containsKey(_axon), isFalse);
    expect(mesh.store.dets.where((d) => d['mac'] == _axon), isEmpty);
    expect(mesh.store.devices.containsKey(_axon), isFalse);
    // the other device is as it was
    expect(m.dets.where((d) => d.mac == _other), hasLength(1));
    expect(mesh.store.devices.containsKey(_other), isTrue);
    await _drain(t);
  });

  testWidgets('a wardrive’s detection in Detect goes off the list until it is heard again', (t) async {
    await _app(t);
    final rule = Rule('MAC', _axon.replaceAll(':', ''), 'Axon body camera');
    await Watch.I.add([rule]);
    addTearDown(() => Watch.I.remove([rule]));
    final wd = WdDevice(_axon, 'ble')
      ..band = 'ble'
      ..rssi = -60
      ..first = m.now - 60
      ..last = m.now - 5
      ..node = '49709C';
    Wardrive.I.devices[wd.key] = wd;
    final why = wdFlag(wd);
    expect(why, isNotNull);
    final det = allDetections(m).firstWhere((d) => d.mac == _axon);
    expect(det.source, 'wardrive');
    await t.pumpWidget(_host(DetRow(det)));
    await t.longPress(find.byType(DetRow));
    await t.pumpAndSettle();
    expect(find.textContaining('no detection until it is heard again'), findsOneWidget);
    expect(t.widget<ListTile>(find.byKey(const ValueKey('det-delete'))).enabled, isTrue);
    await t.tap(find.text('Delete this detection'));
    await t.pumpAndSettle();
    expect(wdFlag(wd), isNull);
    expect(allDetections(m).where((d) => d.mac == _axon), isEmpty);
    expect(App.I.s.wdGone[wd.key], wd.last);
    expect(Wardrive.I.devices.containsKey(wd.key), isTrue); // the device stays in its wardrives
    // heard again: a detection again
    wd.last = m.now;
    expect(wdFlag(wd), why);
    await _drain(t);
  });

  testWidgets('a plain wardrive device in the Feed is no detection: its Delete is greyed out and says why', (t) async {
    await _app(t);
    _caught(_other, m.now - 10);
    await t.pumpWidget(_host(Builder(builder: (c) => TextButton(onPressed: () => deviceDetMenu(c, _axon, wardrive: true), child: const Text('hold')))));
    await t.tap(find.text('hold'));
    await t.pumpAndSettle();
    expect(find.textContaining('goes when the wardrives that heard it are deleted'), findsOneWidget);
    expect(t.widget<ListTile>(find.byKey(const ValueKey('det-delete'))).enabled, isFalse);
    await t.tap(find.text('Delete this detection'), warnIfMissed: false);
    await t.pumpAndSettle();
    expect(m.dets, hasLength(1));
    await _drain(t);
  });

  testWidgets('a long press on a drone deletes it: its log, its flights, its other radio; its name stays', (t) async {
    await _app(t);
    final now = m.now;
    final s = mesh.store;
    s.droneLast[_drone] = {'mac': _drone, 'last': now - 30, 'first': now - 300, 'lat': 40.0, 'lon': -75.0, 'alt': 80.0};
    s.droneReports[_drone] = [
      {'ts': now - 60, 'lat': 40.0, 'lon': -75.0},
      {'ts': now - 30, 'lat': 40.001, 'lon': -75.0},
    ];
    s.droneMeta[_drone] = {'alias': 'Porch quad'};
    s.droneLink(_drone, _droneWifi, 'wifi', now - 50);
    m.ingestDrone({'mac': _drone, 'alias': 'Porch quad', 'last': now - 30, 'first': now - 300, 'lat': 40.0, 'lon': -75.0, 'alt': 80.0}, notify: false);
    _caught(_drone, now - 30, type: 'RID', descr: 'DRONE Porch quad');
    _caught(_droneWifi, now - 25, type: 'RID', descr: 'DRONE Porch quad', dom: 'wifi');
    _caught(_other, now - 10);
    await t.pumpWidget(_host(const DronesView()));
    await t.pump(const Duration(seconds: 2));
    expect(find.text('Porch quad'), findsWidgets);
    await t.longPress(find.text('Porch quad').first);
    await t.pumpAndSettle();
    expect(find.textContaining('The drone goes from this phone for good'), findsOneWidget);
    await t.tap(find.text('Delete this detection'));
    await t.pumpAndSettle();
    expect(m.drones.containsKey(_drone), isFalse);
    expect(s.droneLast.containsKey(_drone), isFalse);
    expect(s.droneReports.containsKey(_drone), isFalse);
    expect(s.droneMeta[_drone]?['alias'], 'Porch quad'); // named again when it is heard again
    expect(m.dets.where((d) => d.mac == _drone || d.mac == _droneWifi), isEmpty);
    expect(s.devices.containsKey(_drone) || s.devices.containsKey(_droneWifi), isFalse);
    expect(m.dets.where((d) => d.mac == _other), hasLength(1));
    await t.pump(const Duration(seconds: 2));
    expect(find.text('Porch quad'), findsNothing);
    await _drain(t);
  });

  testWidgets('a long press on an FPV find deletes that find; a channel’s row every find on it', (t) async {
    await _app(t);
    final now = m.now;
    final f = Fpv.I;
    // newest first, as they come in: two finds on one channel, one on another
    f.dets.addAll([_find(4, now - 10), _find(9, now - 20), _find(4, now - 40)]);
    await t.pumpWidget(_host(ListenableBuilder(listenable: f, builder: (_, _) => Column(children: [for (final d in f.dets) FpvDetRow(d)]))));
    await _delete(t, find.byType(FpvDetRow).first);
    expect([for (final d in f.dets) (d.channel, d.ts)], [(9, now - 20), (4, now - 40)]);
    // its channel's transmitter, made again from the find left there
    expect(f.contacts.where((c) => c.channel == 4).single.last, now - 40);
    // a row that stands for its channel (the Feed's): every find there
    await t.pumpWidget(_host(FpvDetRow(_find(4, now - 40), channel: true)));
    await t.longPress(find.byType(FpvDetRow));
    await t.pumpAndSettle();
    expect(find.textContaining('Every find on ${fpvChannelName(4)} goes'), findsOneWidget);
    await t.tap(find.text('Delete this detection'));
    await t.pumpAndSettle();
    expect([for (final d in f.dets) d.channel], [9]);
    expect(f.contacts.where((c) => c.channel == 4), isEmpty);
    await _drain(t);
  });

  testWidgets('the Feed: a long press deletes a detected device’s row, and an FPV channel’s', (t) async {
    await _app(t);
    final now = m.now;
    _caught(_axon, now - 30);
    _caught(_other, now - 10, descr: 'Flagged tracker');
    Fpv.I.dets.addAll([_find(4, now - 15), _find(4, now - 45)]);
    await t.pumpWidget(_host(const DevicesView()));
    await t.pump(const Duration(seconds: 2));
    final axonRow = find.text(deviceTitle(_axon, 'Axon Body Camera'));
    final fpvRow = find.text('FPV  ${fpvChannelName(4)}');
    expect(axonRow, findsOneWidget);
    expect(fpvRow, findsOneWidget);
    await _delete(t, axonRow);
    await t.pump(const Duration(seconds: 2));
    expect(find.text(deviceTitle(_axon, 'Axon Body Camera')), findsNothing);
    expect(find.text(deviceTitle(_other, 'Flagged tracker')), findsOneWidget);
    expect(mesh.store.devices.containsKey(_axon), isFalse);
    await _delete(t, find.text('FPV  ${fpvChannelName(4)}'));
    await t.pump(const Duration(seconds: 2));
    expect(find.text('FPV  ${fpvChannelName(4)}'), findsNothing);
    expect(Fpv.I.dets, isEmpty);
    await _drain(t);
  });

  test('a list held still drops a deleted row at once', () {
    final h = ScrollHold<int>();
    expect(h.holdNow([1, 2, 3]).$1, [1, 2, 3]);
    h.drop((x) => x == 2);
    expect(h.holdNow([1, 3, 4]).$1, [1, 3]); // held, without the deleted one
    h.dispose();
  });
}
