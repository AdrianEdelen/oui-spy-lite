// A long press on a device's row in the foxhunt area (Devices > Hunt's Detections, Wardrive and
// Probes, and the Probes live page; a right-click on a computer): the user, "add long press to
// give the option to delete any foxhunt device, or the option to delete them all". Its sheet:
// Delete it, Delete all in that list with how many, Cancel; the tap there the one step. A delete
// destroys nothing (data/hunt_deletes.dart): the device is off the hunt's lists till it is heard
// again, Delete all empties that list alone, and Detect, the Feed, the wardrives and the device's
// page keep everything. The device hunted: deleting it stops its hunt first, Delete all leaves
// it. Kept across a restart. The main lists keep their own long press. Made-up devices, networks
// and places throughout.
import 'dart:async';
import 'dart:convert';
import 'dart:io';

import 'package:flutter/gestures.dart' show PointerDeviceKind, kSecondaryMouseButton;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/hunt_deletes.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart' show allDetections;
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/fox_app_hunt.dart';
import 'package:ouispy_mesh/views/foxhunt_view.dart';
import 'package:ouispy_mesh/views/probes_live_view.dart' show ProbesLiveView;
import 'package:ouispy_mesh/views/probes_view.dart';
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

// made-up devices: a camera a node caught, a doorbell, a wardriven access point, a phone heard
// probing, and one heard every way (caught, wardriven, probing)
const _cam = 'D4:11:22:33:44:01', _bell = 'D4:11:22:33:44:05', _ap = 'D4:11:22:33:44:02', _phone = 'DA:11:22:33:44:03', _all = 'DA:11:22:33:44:09';
const _camWhat = 'Hallway body camera', _apNet = 'Garden Shed Net', _asked = 'Bluebird Lab';
const _lat0 = 40.0, _lon0 = -74.0;

late Model m;
late LocalMesh mesh;
late FakeBackend fake;

double get _wall => DateTime.now().millisecondsSinceEpoch / 1000;

/// The app on a phone ([w] x [h]) with a Recon on its link ([board]: none, nothing that hunts);
/// nothing deleted.
Future<void> _app(WidgetTester t, {double w = 412, double h = 915, bool board = true}) async {
  t.view.physicalSize = Size(w * 3, h * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  m = Model();
  final st = Settings();
  await st.load();
  mesh = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = mesh;
  HuntDeletes.I = HuntDeletes();
  Wardrive.I.devices.clear();
  Probes.I.live.clear();
  ProbeBoard.reset();
  ProbesLiveView.reset();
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

/// Gone, with every timer run out (the lists' ticks, the model's and the stores' saves).
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  Board.I.detach();
  Board.I.reset();
  Probes.I.live.clear();
  Wardrive.I.devices.clear();
  await t.runAsync(() => HuntDeletes.I.saved);
  await t.pump(const Duration(seconds: 6));
}

/// A sheet in or out, frame by frame (the lists' timers never let it settle).
Future<void> _frames(WidgetTester t, [int n = 10]) async {
  for (var i = 0; i < n; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

/// A detection of [mac] as the phone's board link records one: in the store's list, its
/// device's record, the feed, the alerts.
void _caught(String mac, double ts, {String descr = _camWhat, String node = '49709C'}) {
  final row = {'id': (ts * 10).round() + mac.hashCode % 1000, 'ts': ts, 'node': node, 'mac': mac, 'type': 'OUI', 'descr': descr, 'dom': 'ble', 'rssi': -60, 'source': 'ble'};
  mesh.store.intel(mac, ts, dom: 'ble', type: 'OUI', descr: descr, name: '', node: node, rssi: -60);
  mesh.store.addDet(row, ts);
  m.ingestDet(row);
}

/// A wardriven access point, heard last at [last].
WdDevice _wd(String mac, double last, {String name = _apNet}) {
  final d = WdDevice(mac, 'wifi')
    ..name = name
    ..band = '2.4'
    ..ch = 6
    ..sec = 'WPA2'
    ..rssi = -64
    ..lat = _lat0 + 0.001
    ..lon = _lon0
    ..first = last - 300
    ..last = last
    ..seen = 3;
  Wardrive.I.devices[d.key] = d;
  return d;
}

/// A probe request from [mac] at [ts].
void _probe(String mac, double ts, {String ssid = _asked}) => Probes.I.live.add(ProbeHeard(mac, ssid, -61, 6, ProbeDev.band24, ts));

Widget _page(Widget body, {double text = 1}) => MaterialApp(
  debugShowCheckedModeBanner: false,
  theme: buildTheme(),
  builder: (context, child) => MediaQuery(data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(text)), child: child!),
  home: Scaffold(backgroundColor: C.bg, body: SafeArea(child: body)),
);

final _sheet = find.byKey(const ValueKey('huntDel-sheet'));
final _one = find.byKey(const ValueKey('huntDel-one'));
final _allIn = find.byKey(const ValueKey('huntDel-all'));
final _cancel = find.byKey(const ValueKey('huntDel-cancel'));

/// [mac]'s row held: a long press on its MAC.
Future<void> _hold(WidgetTester t, String mac) async {
  final f = find.text(mac).first;
  await t.ensureVisible(f);
  await t.pump();
  await t.longPress(f);
  await _frames(t, 6);
}

/// A tab of the hunt's (DETECTIONS, WARDRIVE, PROBES), whatever its count.
Future<void> _tab(WidgetTester t, String name) async {
  await t.tap(find.textContaining(RegExp('^$name \\d+\$')).first);
  await _frames(t, 4);
}

/// The hunt's tabs' counts, as they read.
(int, int, int) _counts(WidgetTester t) {
  int of(String name) {
    final w = t.widget<Text>(find.textContaining(RegExp('^$name \\d+\$')).first);
    return int.parse(w.data!.split(' ').last);
  }

  return (of('DETECTIONS'), of('WARDRIVE'), of('PROBES'));
}

/// A line of the sheet, and what it says (its title).
ListTile _tile(Finder f) => f.evaluate().single.widget as ListTile;
String _title(Finder f) => (_tile(f).title as Text).data!;

/// No text in [f] ends in an ellipsis, fades or is clipped; a MAC kept to a line shrinks to fit.
void _nothingCut(Finder f) {
  for (final e in find.descendant(of: f, matching: find.byType(Text)).evaluate()) {
    final w = e.widget as Text;
    final words = w.data ?? w.textSpan?.toPlainText() ?? '';
    expect(const [TextOverflow.ellipsis, TextOverflow.clip, TextOverflow.fade].contains(w.overflow), isFalse, reason: '"$words"');
    if (w.maxLines != null && words.length > 12) expect(e.findAncestorWidgetOfExactType<FittedBox>(), isNotNull, reason: '"$words" kept to ${w.maxLines} lines');
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  late Directory tmp;
  setUpAll(() async {
    await _fonts();
    await Lookup.I.load();
    tmp = Directory.systemTemp.createTempSync('huntdel');
    PathProviderPlatform.instance = _Paths(tmp);
  });
  tearDownAll(() => tmp.deleteSync(recursive: true));

  testWidgets('a long press on a row of each hunt list opens its sheet: Delete it, Delete all in that list with how many, Cancel; a right-click the same; Cancel changes nothing', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    _caught(_bell, m.now - 40, descr: 'Doorbell camera');
    _wd(_ap, _wall - 5);
    _probe(_phone, _wall - 20);
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    expect(_counts(t), (2, 1, 1));
    // Detections
    await _hold(t, _cam);
    expect(_sheet, findsOneWidget);
    expect(find.descendant(of: _sheet, matching: find.text(_camWhat)), findsOneWidget, reason: 'which device: its name');
    expect(find.descendant(of: _sheet, matching: find.text(_cam)), findsOneWidget, reason: 'and its MAC');
    expect(find.descendant(of: _sheet, matching: find.text('In Detections')), findsOneWidget, reason: 'and which list');
    expect(_title(_one), 'Delete $_camWhat');
    expect(_title(_allIn), 'Delete all in Detections (2)');
    expect(_title(_cancel), 'Cancel');
    expect(_tile(_one).enabled && _tile(_allIn).enabled, isTrue);
    await t.tap(_cancel);
    await _frames(t, 6);
    expect(_sheet, findsNothing);
    expect(_counts(t), (2, 1, 1), reason: 'Cancel: nothing deleted');
    expect(HuntDeletes.I.rev, 0);
    // Wardrive: a right-click, as on a Mac or Linux
    await _tab(t, 'WARDRIVE');
    final ap = find.text(_ap).first;
    await t.tap(ap, buttons: kSecondaryMouseButton, kind: PointerDeviceKind.mouse);
    await _frames(t, 6);
    expect(_sheet, findsOneWidget, reason: 'a right-click opens it too');
    expect(_title(_one), 'Delete $_apNet');
    expect(_title(_allIn), 'Delete all in Wardrive (1)');
    await t.tap(_cancel);
    await _frames(t, 6);
    // Probes
    await _tab(t, 'PROBES');
    await _hold(t, _phone);
    expect(_sheet, findsOneWidget);
    expect(_title(_one), 'Delete $_phone', reason: 'no name: its MAC');
    expect(_title(_allIn), 'Delete all in Probes (1)');
    await t.tap(_cancel);
    await _frames(t, 6);
    await t.pumpWidget(const SizedBox());
    // the Probes live page
    await t.pumpWidget(_page(ProbesLiveView(live: Probes.I.live, know: (_) => (alias: '', detected: ''))));
    await t.pump(const Duration(milliseconds: 500));
    await _hold(t, _phone);
    expect(_sheet, findsOneWidget);
    expect(find.descendant(of: _sheet, matching: find.text('In Probes live')), findsOneWidget);
    expect(_title(_allIn), 'Delete all in Probes live (1)');
    await t.tap(_cancel);
    await _frames(t, 6);
    expect(HuntDeletes.I.rev, 0, reason: 'nothing deleted anywhere');
    await _done(t);
  });

  testWidgets('the main lists keep their own long press: never the hunt\'s sheet', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    final d = _wd(_ap, _wall - 5);
    final p = Probes(persist: false)..add(_phone, _asked, -61, _wall - 20, band: ProbeDev.band24, ch: 6);
    Future<void> plain(String what) async {
      expect(_sheet, findsNothing, reason: '$what: not the hunt\'s sheet');
      await t.pumpWidget(const SizedBox());
      await _frames(t, 2);
    }

    // the Feed
    await t.pumpWidget(_page(const DevicesView()));
    await t.pump(const Duration(seconds: 2));
    await t.longPress(find.text(_cam).first);
    await _frames(t, 6);
    await plain('the Feed');
    // Detect
    await t.pumpWidget(_page(const WatchView()));
    await t.pump(const Duration(seconds: 1));
    await t.longPress(find.text(_cam).first);
    await _frames(t, 6);
    await plain('Detect');
    // Wardrive's list of networks
    await t.pumpWidget(_page(ListView(children: [WdNetworkList(title: 'Networks', devices: [d], shared: true)])));
    await t.pump(const Duration(milliseconds: 500));
    await t.longPress(find.text(_ap).first);
    await _frames(t, 6);
    await plain('Wardrive');
    // PCAP's Probes by device
    await t.pumpWidget(_page(ListView(children: [ProbesView(q: '', probes: p)])));
    await t.pump(const Duration(milliseconds: 500));
    await t.tap(find.descendant(of: find.descendant(of: find.byType(ProbesView), matching: find.byType(Seg<int>)), matching: find.text('DEVICES')).first);
    await _frames(t, 4);
    await t.longPress(find.text(_phone).first);
    await _frames(t, 6);
    await plain('PCAP\'s Probes');
    expect(HuntDeletes.I.rev, 0);
    await _done(t);
  });

  testWidgets('Delete one: off every hunt list at once, the tabs\' counts following, the sheet the one step; back on a list once heard again there', (t) async {
    await _app(t);
    _caught(_all, m.now - 30, descr: 'Lobby tracker');
    _caught(_cam, m.now - 40);
    _wd(_all, _wall - 5, name: 'Lobby tracker net');
    _wd(_ap, _wall - 6);
    _probe(_all, _wall - 20);
    _probe(_phone, _wall - 25);
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    expect(_counts(t), (2, 2, 2));
    await _hold(t, _all);
    expect(_title(_one), 'Delete Lobby tracker');
    await t.tap(_one);
    await _frames(t, 6);
    expect(_sheet, findsNothing);
    expect(find.byType(AlertDialog), findsNothing, reason: 'no question after the sheet');
    expect(_counts(t), (1, 1, 1), reason: 'off every one of the hunt\'s lists, the counts with it');
    expect(find.text(_all), findsNothing);
    expect(find.text(_cam), findsOneWidget, reason: 'the rest stay');
    await _tab(t, 'WARDRIVE');
    expect(find.text(_all), findsNothing);
    expect(find.text(_ap), findsOneWidget);
    await _tab(t, 'PROBES');
    expect(find.text(_all), findsNothing);
    expect(find.text(_phone), findsOneWidget);
    // heard again: back on the list that heard it, the others till they hear it too
    _probe(_all, _wall + 1);
    await t.pump(const Duration(milliseconds: 500));
    expect(find.text(_all), findsOneWidget, reason: 'probing again: back in Probes');
    expect(_counts(t), (1, 1, 2));
    _caught(_all, _wall + 5, descr: 'Lobby tracker');
    await t.pump(const Duration(milliseconds: 500));
    expect(_counts(t), (2, 1, 2), reason: 'detected again: back in Detections');
    // wardriven again (its record heard since), the page drawn anew
    Wardrive.I.devices['wifi|$_all']!.last = _wall + 1;
    await t.pumpWidget(const SizedBox());
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    expect(_counts(t), (2, 2, 2), reason: 'wardriven again: back in Wardrive');
    await _done(t);
  });

  testWidgets('Delete all empties that list alone; the Probes live page\'s its own', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    _caught(_bell, m.now - 40, descr: 'Doorbell camera');
    _wd(_ap, _wall - 5);
    _wd('D4:11:22:33:44:06', _wall - 7, name: 'Pantry Net');
    _probe(_phone, _wall - 20);
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    await _tab(t, 'WARDRIVE');
    await _hold(t, _ap);
    expect(_title(_allIn), 'Delete all in Wardrive (2)');
    expect((_tile(_allIn).subtitle as Text).data, 'Every device in it till each is heard again. The other lists keep theirs.');
    await t.tap(_allIn);
    await _frames(t, 6);
    expect(_counts(t), (2, 0, 1), reason: 'Wardrive emptied, Detections and Probes as they were');
    expect(find.text(_ap), findsNothing);
    expect(find.text('Deleted from this list: a device shows again once it is heard again.'), findsOneWidget, reason: 'said so');
    await t.pumpWidget(const SizedBox());
    // the Probes live page: emptied, said so; the hunt's Probes keeps its own
    await t.pumpWidget(_page(ProbesLiveView(live: Probes.I.live, know: (_) => (alias: '', detected: ''))));
    await t.pump(const Duration(milliseconds: 500));
    await _hold(t, _phone);
    expect((_tile(_allIn).subtitle as Text).data, contains('The hunt\'s Probes keeps its own.'));
    await t.tap(_allIn);
    await _frames(t, 6);
    expect(find.text(_phone), findsNothing);
    expect(find.text('Deleted from this page'), findsOneWidget);
    // a new probe request: on the page again
    _probe(_phone, _wall + 1);
    await _frames(t, 3);
    expect(find.text(_phone), findsOneWidget, reason: 'probing again: on the page again');
    await t.pumpWidget(const SizedBox());
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    expect(_counts(t), (2, 0, 1), reason: 'the hunt\'s Probes kept its own');
    await _done(t);
  });

  testWidgets('a search narrowing the list: Delete all greyed, with why; Delete still the one tap', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    _caught(_bell, m.now - 40, descr: 'Doorbell camera');
    searchQuery.value = _cam;
    addTearDown(() => searchQuery.value = '');
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    expect(_counts(t).$1, 1, reason: 'the search: one');
    await _hold(t, _cam);
    expect(_tile(_allIn).enabled, isFalse, reason: 'greyed, never hidden');
    expect((_tile(_allIn).subtitle as Text).data, 'Clear the search first: Delete all takes the whole list.');
    expect(_tile(_one).enabled, isTrue);
    await t.tap(_one);
    await _frames(t, 6);
    expect(_counts(t).$1, 0);
    searchQuery.value = '';
    await _frames(t, 3);
    expect(_counts(t).$1, 1, reason: 'the search cleared: the other device, never deleted');
    expect(find.text(_bell), findsOneWidget);
    await _done(t);
  });

  testWidgets('scrolled down, the rows held still: what was deleted goes from them at once', (t) async {
    await _app(t, h: 700);
    for (var i = 0; i < 14; i++) {
      _wd('D4:11:22:33:55:${(i + 16).toRadixString(16).toUpperCase()}', _wall - 10 - i, name: 'Shed Net $i');
    }
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    await _tab(t, 'WARDRIVE');
    expect(_counts(t).$2, 14);
    // down the list: the rows hold still under the finger
    await t.drag(find.byType(ListView).first, const Offset(0, -400));
    await _frames(t, 4);
    const gone = 'D4:11:22:33:55:1A';
    await _hold(t, gone);
    await t.tap(_one);
    await _frames(t, 6);
    expect(find.text(gone), findsNothing, reason: 'out of the rows held too');
    expect(find.text('D4:11:22:33:55:1B'), findsOneWidget, reason: 'the rows round it held as they were');
    await t.drag(find.byType(ListView).first, const Offset(0, 800));
    await _frames(t, 4);
    expect(_counts(t).$2, 13);
    await _done(t);
  });

  testWidgets('what Detect, the Feed, the wardrives and the device\'s page keep is untouched by any delete', (t) async {
    await _app(t);
    _caught(_all, m.now - 30, descr: 'Lobby tracker');
    final d = _wd(_all, _wall - 5, name: 'Lobby tracker net');
    _probe(_all, _wall - 20);
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    await _hold(t, _all);
    await t.tap(_one);
    await _frames(t, 6);
    expect(_counts(t), (0, 0, 0));
    // every record as it was
    expect(allDetections(m).where((x) => x.mac == _all), isNotEmpty, reason: 'its detections');
    expect(Wardrive.I.devices[d.key], same(d), reason: 'its wardrive record');
    expect(Probes.I.live.asker(_all), isNotNull, reason: 'its probe requests');
    expect(Probes.I.live.all.where((h) => h.mac == _all), isNotEmpty);
    await t.pumpWidget(const SizedBox());
    // Detect and the Feed list it as ever
    await t.pumpWidget(_page(const WatchView()));
    await t.pump(const Duration(seconds: 1));
    expect(find.text(_all), findsWidgets, reason: 'Detect');
    await t.pumpWidget(const SizedBox());
    await t.pumpWidget(_page(const DevicesView()));
    await t.pump(const Duration(seconds: 2));
    expect(find.text(_all), findsWidgets, reason: 'the Feed');
    await _done(t);
  });

  testWidgets('the device hunted: Delete stops its hunt first, then it goes; Delete all leaves it, and says so', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    _caught(_bell, m.now - 40, descr: 'Doorbell camera');
    _caught(_all, m.now - 50, descr: 'Lobby tracker');
    await t.runAsync(() async {
      fake.feed(_foxOn(_cam));
      await pump();
    });
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    // Delete all: the one hunted stays
    await _hold(t, _bell);
    expect(_title(_allIn), 'Delete all in Detections (2)', reason: 'the one hunted not counted');
    expect((_tile(_allIn).subtitle as Text).data, contains('The device hunted stays while you hunt it.'));
    await t.tap(_allIn);
    await _frames(t, 6);
    expect(_counts(t).$1, 1);
    expect(find.text(_cam), findsOneWidget, reason: 'the device hunted, left');
    expect(fake.sent.where((l) => l.startsWith('fox target')), isEmpty, reason: 'its hunt untouched');
    // Delete on it: its hunt stops first
    await _hold(t, _cam);
    expect(find.descendant(of: _sheet, matching: find.text('In Detections, hunted now')), findsOneWidget);
    expect(_title(_one), 'Stop the hunt and delete $_camWhat');
    fake.sent.clear();
    await t.tap(_one);
    await _frames(t, 4);
    expect(fake.sent, contains('fox target -'), reason: 'the hunt stopped');
    await t.runAsync(() async {
      fake.feed(_foxIdle);
      await pump();
    });
    await _frames(t, 4);
    expect(find.text(_cam), findsNothing, reason: 'no longer hunted: gone, as asked');
    expect(_counts(t).$1, 0);
    await _done(t);
  });

  testWidgets('the app\'s own hunt (no board that hunts): Delete on its device stops it, then it goes', (t) async {
    await _app(t, board: false);
    addTearDown(FoxAppHunt.I.reset);
    _caught(_cam, m.now - 30);
    FoxAppHunt.I.start(_cam);
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    await _hold(t, _cam);
    expect(_title(_one), 'Stop the hunt and delete $_camWhat');
    await t.tap(_one);
    await _frames(t, 6);
    expect(FoxAppHunt.I.running, isFalse, reason: 'its hunt stopped');
    expect(find.text(_cam), findsNothing);
    expect(fake.sent.where((l) => l.startsWith('fox')), isEmpty, reason: 'nothing sent: no board hunts');
    await _done(t);
  });

  testWidgets('kept across a restart: the store read back gives the same lists', (t) async {
    await _app(t);
    _caught(_cam, m.now - 30);
    _caught(_bell, m.now - 40, descr: 'Doorbell camera');
    _wd(_ap, _wall - 5);
    _probe(_phone, _wall - 20);
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    await _hold(t, _cam);
    await t.tap(_one);
    await _frames(t, 6);
    await _tab(t, 'WARDRIVE');
    await _hold(t, _ap);
    await t.tap(_allIn);
    await _frames(t, 6);
    expect(_counts(t), (1, 0, 1));
    final was = HuntDeletes.I;
    await t.runAsync(() => was.saved);
    await t.pumpWidget(const SizedBox());
    // the app again: the store as it starts, read from the phone
    HuntDeletes.I = HuntDeletes();
    expect(HuntDeletes.I.none(HuntList.wardrive), isTrue, reason: 'nothing before it is read');
    await t.runAsync(HuntDeletes.I.load);
    expect(HuntDeletes.I.cut(_cam, HuntList.detections), was.cut(_cam, HuntList.detections));
    expect(HuntDeletes.I.cut(_ap, HuntList.wardrive), was.cut(_ap, HuntList.wardrive));
    expect(HuntDeletes.I.cut(_phone, HuntList.probes), 0, reason: 'nothing deleted from Probes');
    await t.pumpWidget(_page(const FoxhuntView()));
    await t.pump(const Duration(milliseconds: 500));
    expect(_counts(t), (1, 0, 1), reason: 'the same lists after a restart');
    expect(find.text(_cam), findsNothing);
    expect(find.text(_bell), findsOneWidget);
    await _done(t);
  });

  test('the store: a device\'s delete covers every list, a Delete all one; heard after, shown; kept small', () async {
    var now = 1000.0;
    final s = HuntDeletes(clock: () => now);
    expect(s.shows(_cam, HuntList.detections, 0), isTrue, reason: 'never deleted: shown, whatever its time');
    s.delete(_cam.toLowerCase());
    for (final l in HuntList.values) {
      expect(s.shows(_cam, l, 999), isFalse, reason: '$l: heard before');
      expect(s.shows(_cam, l, 1001), isTrue, reason: '$l: heard after');
    }
    now = 2000;
    s.deleteAll(HuntList.wardrive);
    expect(s.shows(_ap, HuntList.wardrive, 1500), isFalse);
    expect(s.shows(_ap, HuntList.detections, 1500), isTrue, reason: 'the other lists keep theirs');
    // every list emptied after a device's delete: its own says nothing more
    for (final l in HuntList.values) {
      s.deleteAll(l);
    }
    expect(s.devices, 0);
    final cap = HuntDeletes.cap;
    HuntDeletes.cap = 40;
    addTearDown(() => HuntDeletes.cap = cap);
    for (var i = 0; i < HuntDeletes.cap + 10; i++) {
      now += 1;
      s.delete('D4:11:22:${(i >> 16 & 255).toRadixString(16).padLeft(2, '0')}:${(i >> 8 & 255).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}');
    }
    expect(s.devices, HuntDeletes.cap, reason: 'the oldest go past the cap');
    expect(s.cut('D4:11:22:00:00:00', HuntList.probes), 2000, reason: 'the oldest gone: only the list\'s Delete all left for it');
    expect(s.cut('D4:11:22:00:00:31', HuntList.probes), greaterThan(2000), reason: 'a newer one kept');
    await s.saved;
  });

  testWidgets('a narrow phone at 1.6x text: the sheet whole, its name and MAC never cut, every line on the screen', (t) async {
    await _app(t, w: 360, h: 780);
    const long = 'Hallway body camera by the north stairwell and the loading dock';
    _caught(_cam, m.now - 30, descr: long);
    await t.pumpWidget(_page(const FoxhuntView(), text: 1.6));
    await t.pump(const Duration(milliseconds: 500));
    await _hold(t, _cam);
    expect(_sheet, findsOneWidget);
    _nothingCut(_sheet);
    final mac = find.descendant(of: _sheet, matching: find.text(_cam));
    final style = t.widget<Text>(mac).style!;
    expect(t.getSize(mac).height, lessThan(style.fontSize! * 1.6 * (style.height ?? 1.2) * 1.5), reason: 'its MAC on one line');
    expect(find.descendant(of: _sheet, matching: find.text(long)), findsOneWidget, reason: 'its name whole');
    for (final f in [_one, _allIn, _cancel]) {
      await t.ensureVisible(f);
      await t.pump();
      final r = t.getRect(f);
      expect(r.left, greaterThanOrEqualTo(-0.5));
      expect(r.right, lessThanOrEqualTo(360.5), reason: 'on the screen');
    }
    expect(t.takeException(), isNull, reason: 'nothing overflows');
    await t.tap(_cancel);
    await _frames(t, 6);
    await _done(t);
  });
}
