// HUNT, the raccoon, on the foxhunt area's device rows only (views/row_hunt.dart). The user:
// "I only wanted the foxhunt breakouts on foxhunt not the main list. If we select a device from
// the list we can break out into fox hunt. Also we don't need the map icon, the fox one goes to
// map already. Also replace fox with raccoon icon". The main lists (the Feed on a phone and a wide
// window, Detect, the Alerts, Wardrive, the search's results, PCAP's Probes by device) are plain
// rows again, a tap opening the device's page; Devices > Hunt's Detections, Wardrive and Probes
// and the Probes live page give each row one HUNT, the raccoon, which sends `fox target <its
// MAC>` and opens the foxhunt map on it (the hunt starting till the board takes it); back is the
// list. Greyed and taking no taps with no board that hunts; never asked, a running hunt giving
// way to it, a toast saying so. The device's page breaks out into its hunt: HUNT IT, the raccoon, hunts it
// and opens the foxhunt map, back to the page, greyed with why where the board can't hunt; FIND IT
// still there. No fox on any of it, nor on the foxhunt map's own marks and buttons. Every row
// fits a 360 px phone at 1.6x text: the MAC whole on one line, nothing cut short. Made-up
// devices, networks and places throughout.
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/icons.dart' show OuiIcons;
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/alerts_view.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/fox_app_hunt.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/foxhunt_view.dart';
import 'package:ouispy_mesh/views/hunt_stop.dart' show huntArt;
import 'package:ouispy_mesh/views/probes_live_view.dart' show HeardRow, ProbesLiveView;
import 'package:ouispy_mesh/views/probes_view.dart';
import 'package:ouispy_mesh/views/proximity_view.dart';
import 'package:ouispy_mesh/views/row_hunt.dart';
import 'package:ouispy_mesh/views/search_view.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/watch_view.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'recon_ctl_test.dart' show FakeBackend, pump;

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

// a Recon on the link, Foxhunter its mode and nothing hunted yet
const _reconTlm = 'TLM {"v":1,"id":"A1B2C3","role":"solo","mode":"scan","mesh":0,"ch":6,"kind":"reconblue","app":"foxhunter","nodes":[]}';
const _foxIdle = 'FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":false,"led":true}';
String _foxOn(String mac) => 'FOX {"target":"$mac","rssi":-58,"ago":300,"tracking":true,"buzzer":false,"led":true}';

// a node's catch, a wardriven access point and a phone heard probing (made up)
const _cam = 'D4:11:22:33:44:01', _ap = 'D4:11:22:33:44:02', _phone = 'DA:11:22:33:44:03';
const _camWhat = 'Hallway body camera', _apNet = 'Garden Shed Net', _asked = 'Bluebird Lab';
const _lat0 = 40.0, _lon0 = -74.0;

late Model m;
late LocalMesh mesh;
late FakeBackend fake;

double get _wall => DateTime.now().millisecondsSinceEpoch / 1000;

/// The app on a phone ([w] x [h]) with a Recon on its link ([board]: none, nothing that hunts).
Future<void> _app(WidgetTester t, {double w = 412, double h = 915, bool board = true}) async {
  t.view.physicalSize = Size(w * 3, h * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  m = Model();
  final st = Settings();
  await st.load();
  mesh = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = mesh;
  Wardrive.I.devices.clear();
  Probes.I.live.clear();
  ProbeBoard.reset();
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
  if (board) {
    await t.runAsync(() async {
      fake.feed(_reconTlm);
      fake.feed(_foxIdle);
      await pump();
    });
  }
  fake.sent.clear();
}

/// Gone, with every timer run out (the lists' ticks, the model's and the store's saves).
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  Board.I.detach();
  Board.I.reset();
  Probes.I.live.clear();
  Wardrive.I.devices.clear();
  await t.pump(const Duration(seconds: 6));
}

/// A route in or out, frame by frame (the lists' and the maps' timers never let it settle).
Future<void> _frames(WidgetTester t, [int n = 10]) async {
  for (var i = 0; i < n; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

/// A detection of [mac] as the phone's board link records one: in the store's list, its
/// device's record, the feed, the alerts.
void _caught(String mac, double ts, {String descr = _camWhat, String node = '49709C'}) {
  final row = {'id': ts.round(), 'ts': ts, 'node': node, 'mac': mac, 'type': 'OUI', 'descr': descr, 'dom': 'ble', 'rssi': -60, 'source': 'ble'};
  mesh.store.intel(mac, ts, dom: 'ble', type: 'OUI', descr: descr, name: '', node: node, rssi: -60);
  mesh.store.addDet(row, ts);
  m.ingestDet(row);
}

/// A wardriven access point, heard lately, placed where it was loudest.
WdDevice _wd(double now) {
  final d = WdDevice(_ap, 'wifi')
    ..name = _apNet
    ..band = '2.4'
    ..ch = 6
    ..sec = 'WPA2'
    ..rssi = -64
    ..lat = _lat0 + 0.001
    ..lon = _lon0
    ..first = now - 300
    ..last = now - 5
    ..seen = 3;
  Wardrive.I.devices[d.key] = d;
  return d;
}

Widget _page(Widget body, {double text = 1}) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  builder: (context, child) => MediaQuery(data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(text)), child: child!),
  home: Scaffold(backgroundColor: C.bg, body: SafeArea(child: body)),
);

/// [mac]'s HUNT, in whichever list.
Finder _huntOf(String mac) => find.descendant(of: find.byWidgetPredicate((w) => w is RowHunt && w.mac.toUpperCase() == mac).first, matching: find.byKey(const ValueKey('rowHunt')));

/// [mac]'s row in a list: the nearest tap-able box round its MAC.
Finder _rowOf(String mac) => find.ancestor(of: find.text(mac).first, matching: find.byType(InkWell)).first;

/// PCAP's Probes by device (its networks first).
Finder _pcapDevices() => find.descendant(of: find.descendant(of: find.byType(ProbesView), matching: find.byType(Seg<int>)), matching: find.text('DEVICES')).first;

/// The raccoon, drawn as the hunt's mark.
Finder _raccoon() => find.byWidgetPredicate((w) => w is Image && w.image is AssetImage && (w.image as AssetImage).assetName == huntArt);

/// The page's own back, top left.
Future<void> _back(WidgetTester t) async {
  await t.tap(find.byIcon(Ph.arrowLeft).last);
  await _frames(t);
}

/// A main list: no hunt or map control on it at all, the fox nowhere.
void _plain(String what) {
  expect(find.byType(RowHunt), findsNothing, reason: '$what: plain rows');
  expect(find.byKey(const ValueKey('rowHunt')), findsNothing, reason: what);
  expect(find.byKey(const ValueKey('rowMap')), findsNothing, reason: '$what: no MAP anywhere');
  expect(find.byIcon(OuiIcons.fox), findsNothing, reason: what);
}

/// HUNT on [mac]'s row: one control on its row (the raccoon), `fox target <mac>` and the foxhunt
/// map on it, the hunt starting till the board takes it; back: [list] again, its HUNT lit while
/// the board hunts it. The hunt ended after.
Future<void> _hunt(WidgetTester t, String mac, Finder list) async {
  await t.ensureVisible(_huntOf(mac));
  await t.pump();
  final row = _rowOf(mac);
  expect(find.descendant(of: row, matching: find.byType(RowHunt)), findsOneWidget, reason: 'one control on its row');
  expect(find.descendant(of: row, matching: find.byKey(const ValueKey('rowMap'))), findsNothing, reason: 'no MAP');
  expect(find.descendant(of: _huntOf(mac), matching: _raccoon()), findsOneWidget, reason: 'the raccoon');
  expect(find.descendant(of: row, matching: find.byIcon(OuiIcons.fox)), findsNothing, reason: 'no fox');
  fake.sent.clear();
  await t.tap(_huntOf(mac));
  await _frames(t);
  expect(fake.sent, contains('fox target $mac'), reason: 'HUNT: that device, by its MAC');
  expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, mac, reason: 'the foxhunt map on it, not FIND IT');
  expect(find.byKey(const ValueKey('foxMapStarting')), findsOneWidget, reason: 'the hunt starting till the board takes it');
  await t.runAsync(() async {
    fake.feed(_foxOn(mac));
    await pump();
  });
  await _frames(t);
  expect(find.byKey(const ValueKey('foxMapStarting')), findsNothing);
  final strip = find.byKey(const ValueKey('mapRow:hunt'));
  expect(strip, findsOneWidget, reason: 'the board hunts it: its strip');
  expect(find.descendant(of: strip, matching: _raccoon()), findsOneWidget, reason: 'Foxhunter\'s device: the raccoon on the strip');
  expect(find.byIcon(OuiIcons.fox), findsNothing, reason: 'no fox on the foxhunt map');
  await _back(t);
  expect(find.byType(FoxHuntMapPage), findsNothing);
  expect(list, findsOneWidget, reason: 'back: the list');
  await t.pump(const Duration(milliseconds: 300));
  final lit = t.widget<Image>(find.descendant(of: _huntOf(mac), matching: _raccoon()));
  expect(lit.color, C.green, reason: 'its HUNT lit while the board hunts it');
  await t.runAsync(() async {
    fake.feed(_foxIdle);
    await pump();
  });
  await _frames(t, 3);
}

/// No text in [row] ends in an ellipsis, fades or is clipped; a name or a MAC kept to a few
/// lines would be cut short there, so one kept to one line (a MAC) shrinks to fit instead (short
/// counts and ages, kept to a line, never run that long).
void _nothingCut(Finder row) {
  for (final e in find.descendant(of: row, matching: find.byType(Text)).evaluate()) {
    final w = e.widget as Text;
    final words = w.data ?? w.textSpan?.toPlainText() ?? '';
    expect(const [TextOverflow.ellipsis, TextOverflow.clip, TextOverflow.fade].contains(w.overflow), isFalse, reason: '"$words"');
    if (w.maxLines != null && words.length > 12) expect(e.findAncestorWidgetOfExactType<FittedBox>(), isNotNull, reason: '"$words" kept to ${w.maxLines} lines');
  }
}

/// [mac] whole on one line in its row, its row cut nowhere, its HUNT (when it has one) on the
/// screen.
void _whole(WidgetTester t, String mac, {double width = 360, double text = 1.6}) {
  final row = _rowOf(mac);
  final f = find.descendant(of: row, matching: find.text(mac));
  expect(f, findsOneWidget, reason: '$mac in its row');
  final style = t.widget<Text>(f).style!;
  expect(t.getSize(f).height, lessThan(style.fontSize! * text * (style.height ?? 1.2) * 1.5), reason: '$mac on one line');
  _nothingCut(row);
  final hunt = find.descendant(of: row, matching: find.byKey(const ValueKey('rowHunt')));
  if (hunt.evaluate().isNotEmpty) {
    final r = t.getRect(hunt);
    expect(r.right, lessThanOrEqualTo(width + 0.5), reason: 'HUNT on the screen');
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  late Directory tmp;
  setUpAll(() async {
    await _fonts();
    await Lookup.I.load();
    tmp = Directory.systemTemp.createTempSync('rowhunt');
    PathProviderPlatform.instance = _Paths(tmp);
  });
  tearDownAll(() => tmp.deleteSync(recursive: true));

  testWidgets('the main lists are plain rows: no HUNT, no MAP, no fox; a row\'s tap opens the device\'s page', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    final d = _wd(_wall);
    final p = Probes(persist: false)..add(_phone, _asked, -61, _wall - 20, band: ProbeDev.band24, ch: 6);
    // the Feed: a detection's row and a wardriven device's; a tap, the device's page
    await t.pumpWidget(_page(const DevicesView()));
    await t.pump(const Duration(seconds: 2));
    expect(find.text(_cam), findsOneWidget);
    expect(find.text(_ap), findsOneWidget);
    _plain('the Feed');
    await t.tap(find.text(_cam));
    await _frames(t);
    expect(t.widget<DeviceDetail>(find.byType(DeviceDetail)).mac, _cam, reason: 'its page, as ever');
    await t.pumpWidget(const SizedBox());
    // Detect, the Alerts, Wardrive, PCAP's Probes by device, the search's results
    await t.pumpWidget(_page(const WatchView()));
    await t.pump(const Duration(seconds: 1));
    expect(find.text(_cam), findsOneWidget);
    _plain('Detect');
    await t.tap(find.text(_cam));
    await _frames(t);
    expect(find.byType(DeviceDetail), findsOneWidget);
    await t.pumpWidget(const SizedBox()); // (a fresh app: no page left over the next list)
    await t.pumpWidget(_page(const AlertsView()));
    await t.pump(const Duration(seconds: 1));
    _plain('the Alerts');
    await t.pumpWidget(_page(ListView(children: [WdNetworkList(title: 'Networks', devices: [d], shared: true)])));
    await t.pump(const Duration(milliseconds: 500));
    expect(find.text(_ap), findsOneWidget);
    _plain('Wardrive');
    await t.pumpWidget(_page(ListView(children: [ProbesView(q: '', probes: p)])));
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(_pcapDevices());
    await _frames(t, 4);
    expect(find.text(_phone), findsOneWidget);
    _plain('PCAP\'s Probes');
    await t.pumpWidget(_page(const SearchResults(q: 'hallway')));
    await t.pump(const Duration(milliseconds: 500));
    expect(find.text(_cam), findsWidgets);
    _plain('the search');
    await _done(t);
  });

  testWidgets('a wide window\'s Feed: its columns as they were, no column of controls', (t) async {
    await _app(t, w: 1284, h: 900);
    _caught(_cam, m.now - 30);
    await t.pumpWidget(_page(const DevicesView()));
    await t.pump(const Duration(seconds: 2));
    expect(find.textContaining(_cam), findsWidgets);
    _plain('the wide Feed');
    expect(find.text('HEARD BY'), findsOneWidget, reason: 'every column at 1284 px, as before');
    await _done(t);
  });

  testWidgets('the hunt\'s Detections, Wardrive and Probes: one raccoon HUNT a row that hunts it on the foxhunt map, back is the list; the row\'s own tap the same, never FIND IT', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    _wd(_wall);
    Probes.I.live.add(ProbeHeard(_phone, _asked, -61, 6, ProbeDev.band24, _wall - 20));
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    final list = find.byType(FoxhuntView);
    // Detections
    await _hunt(t, _cam, list);
    // Wardrive
    await t.tap(find.text('WARDRIVE 1'));
    await _frames(t, 4);
    await _hunt(t, _ap, list);
    // Probes: the device heard probing
    await t.tap(find.text('PROBES 1'));
    await _frames(t, 4);
    await _hunt(t, _phone, list);
    expect(find.byIcon(OuiIcons.fox), findsNothing, reason: 'the raccoon over the tabs too');
    fake.sent.clear();
    await t.tap(find.text(_phone));
    await _frames(t);
    expect(fake.sent, contains('fox target $_phone'), reason: 'the row\'s own tap hunts it too');
    expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _phone);
    expect(find.byType(ProximityView), findsNothing, reason: 'never FIND IT from a hunt');
    await _done(t);
  });

  testWidgets('the Probes live page: one raccoon HUNT a row, the foxhunt map on its device', (t) async {
    await _app(t);
    Probes.I.live.add(ProbeHeard(_phone, _asked, -61, 6, ProbeDev.band24, _wall - 20));
    await t.pumpWidget(_page(ProbesLiveView(live: Probes.I.live, know: (_) => (alias: '', detected: ''))));
    await t.pump(const Duration(milliseconds: 500));
    expect(find.byType(HeardRow), findsOneWidget);
    await _hunt(t, _phone, find.byType(ProbesLiveView));
    await _done(t);
  });

  testWidgets('no board that hunts: HUNT opens the same foxhunt map, the app hunting it by what it hears, said so; nothing sent', (t) async {
    await _app(t, board: false);
    addTearDown(FoxAppHunt.I.reset);
    _caught(_cam, m.now - 30);
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(_huntOf(_cam));
    await _frames(t);
    final page = t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage));
    expect(page.mac, _cam);
    expect(page.hunt, same(FoxAppHunt.I), reason: 'the app\'s own hunt');
    expect(FoxAppHunt.I.running, isTrue);
    expect(find.byKey(const ValueKey('foxMapAppLine')), findsOneWidget);
    expect(fake.sent.where((l) => l.startsWith('fox')), isEmpty);
    expect(find.byType(ProximityView), findsNothing);
    await _done(t);
  });

  testWidgets('HUNT while another device is hunted: never asked, the new one takes over at once and a toast says so; on the one hunted, the foxhunt map at once with nothing sent again', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    _caught(_ap, m.now - 20, descr: 'Doorbell camera');
    await t.runAsync(() async {
      fake.feed(_foxOn(_ap));
      await pump();
    });
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    fake.sent.clear();
    await t.tap(_huntOf(_cam));
    await _frames(t);
    expect(find.byType(AlertDialog), findsNothing, reason: 'no question');
    expect(fake.sent, contains('fox target $_cam'), reason: 'the new one takes the running hunt\'s place');
    expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _cam);
    expect(m.toastedLately('Stopped hunting $_ap; hunting $_cam'), isTrue, reason: 'said in a toast');
    await _back(t);
    // the one hunted now: its foxhunt map, the hunt as it runs
    await t.runAsync(() async {
      fake.feed(_foxOn(_cam));
      await pump();
    });
    fake.sent.clear();
    await t.tap(_huntOf(_cam));
    await _frames(t);
    expect(fake.sent.where((l) => l.startsWith('fox target')), isEmpty, reason: 'already its target');
    expect(find.byType(FoxHuntMapPage), findsOneWidget);
    expect(find.byKey(const ValueKey('foxMapStarting')), findsNothing);
    expect(find.byKey(const ValueKey('mapRow:hunt')), findsOneWidget);
    await _back(t);
    expect(find.byType(FoxhuntView), findsOneWidget);
    await _done(t);
  });

  testWidgets('HUNT the board never takes: the hunt starting, then that it did not start, and how to start one', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(_huntOf(_cam));
    await _frames(t);
    expect(fake.sent, contains('fox target $_cam'));
    expect(find.byKey(const ValueKey('foxMapStarting')), findsOneWidget);
    // no FOX line back for it, for as long as the page waits
    await t.pump(const Duration(seconds: FoxHuntMapPage.startS));
    await _frames(t);
    expect(find.byKey(const ValueKey('foxMapStarting')), findsNothing);
    expect(find.text('Nothing is hunted'), findsOneWidget);
    expect(_raccoon(), findsWidgets, reason: 'the raccoon, not the fox');
    expect(find.textContaining('The Recon did not start the hunt of '), findsOneWidget);
    expect(find.textContaining('($_cam). Start a hunt from the Devices page'), findsOneWidget);
    await _back(t);
    expect(find.byType(FoxhuntView), findsOneWidget);
    await _done(t);
  });

  testWidgets('the device\'s page breaks out into its hunt: HUNT IT, the raccoon, hunts it on the foxhunt map, back to the page; HUNTING IT while it runs; FIND IT still there', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: _cam)));
    await t.pump(const Duration(milliseconds: 500));
    final hunt = find.byKey(const ValueKey('deviceHunt'));
    await t.ensureVisible(hunt);
    await t.pump();
    expect(t.widget<Btn>(hunt).art, huntArt, reason: 'the raccoon');
    expect(find.descendant(of: hunt, matching: find.text('Hunt it')), findsOneWidget);
    expect(find.byIcon(OuiIcons.fox), findsNothing);
    expect(find.byKey(const ValueKey('deviceNoHunt')), findsNothing);
    fake.sent.clear();
    await t.tap(hunt);
    await _frames(t);
    expect(fake.sent, contains('fox target $_cam'));
    expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _cam);
    await t.runAsync(() async {
      fake.feed(_foxOn(_cam));
      await pump();
    });
    await _frames(t);
    expect(find.byKey(const ValueKey('mapRow:hunt')), findsOneWidget);
    await _back(t);
    expect(find.byType(DeviceDetail), findsOneWidget, reason: 'back: its page');
    await t.pump(const Duration(milliseconds: 300));
    expect(find.descendant(of: hunt, matching: find.text('Hunting it')), findsOneWidget);
    expect(t.widget<Btn>(hunt).color, C.green);
    expect(find.text('STOP HUNT'), findsOneWidget);
    // FIND IT: the hunt by its signal, as the page always had
    await t.ensureVisible(find.text('FIND IT'));
    await t.pump();
    await t.tap(find.text('FIND IT'));
    await _frames(t);
    expect(t.widget<ProximityView>(find.byType(ProximityView)).mac, _cam);
    await _done(t);
  });

  testWidgets('the device\'s page with no board that hunts: HUNT IT still the foxhunt map, the app hunting it, said so', (t) async {
    await _app(t, board: false);
    addTearDown(FoxAppHunt.I.reset);
    _caught(_cam, m.now - 30);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: _cam)));
    await t.pump(const Duration(milliseconds: 500));
    final hunt = find.byKey(const ValueKey('deviceHunt'));
    expect(t.widget<Btn>(hunt).onTap, isNotNull);
    expect(t.widget<Text>(find.byKey(const ValueKey('deviceAppHunt'))).data, 'No board hunts here: the foxhunt map hunts it with what this phone and its mesh hear of it.');
    await t.ensureVisible(hunt);
    await t.pump();
    await t.tap(hunt);
    await _frames(t);
    expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).hunt, same(FoxAppHunt.I));
    await _done(t);
  });

  testWidgets('a narrow phone, large text: every list\'s rows fit, each MAC whole on one line, nothing cut, the hunt\'s HUNT on the screen', (t) async {
    await _app(t, w: 360, h: 780);
    _caught(_cam, m.now - 30);
    final d = _wd(_wall);
    Probes.I.live.add(ProbeHeard(_phone, _asked, -61, 6, ProbeDev.band24, _wall - 20));
    final p = Probes(persist: false)..add(_phone, _asked, -61, _wall - 20, band: ProbeDev.band24, ch: 6);
    Future<void> check(Widget list, List<String> macs, {Future<void> Function()? then}) async {
      await t.pumpWidget(_page(list, text: 1.6));
      await t.pump(const Duration(seconds: 1));
      if (then != null) await then();
      expect(t.takeException(), isNull, reason: 'nothing runs off');
      for (final mac in macs) {
        await t.ensureVisible(find.text(mac).first);
        await t.pump();
        _whole(t, mac);
      }
      await t.pumpWidget(const SizedBox());
    }

    Future<void> tab(String label) async {
      await t.tap(find.text(label));
      await _frames(t, 4);
    }

    // the main lists
    await check(const DevicesView(), [_cam, _ap]);
    await check(const WatchView(), [_cam]);
    await check(ListView(children: [WdNetworkList(title: 'Networks', devices: [d], shared: true)]), [_ap]);
    await check(
      ListView(children: [ProbesView(q: '', probes: p)]),
      [_phone],
      then: () async {
        await t.tap(_pcapDevices());
        await _frames(t, 4);
      },
    );
    await check(const SearchResults(q: 'hallway'), [_cam]);
    // the hunt's, each with its HUNT
    await check(const FoxhuntView(), [_cam]);
    await check(const FoxhuntView(), [_ap], then: () => tab('WARDRIVE 1'));
    await check(const FoxhuntView(), [_phone], then: () => tab('PROBES 1'));
    await _done(t);
  });
}
