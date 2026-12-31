// The Feed on a wide window (the Mac app): each device's intel in columns that line up under
// their names, what caught it first; a phone's rows as they were. FEED_PNG_DIR=<dir> writes a
// picture of each (the app's own fonts).
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/feed_wide.dart';
import 'package:shared_preferences/shared_preferences.dart';

final _shot = GlobalKey();
final _pngDir = Platform.environment['FEED_PNG_DIR'];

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
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject() as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

const axon = '00:25:DF:28:06:92', drone = '60:60:1F:A1:B2:C3', person = '02:53:4E:5E:2A:01';

/// A fleet of two nodes, a filter catch with its broadcast intel, a drone and what the Recon's
/// wardriver heard: access points (one hidden on a random address) and Bluetooth devices.
/// The records go straight into memory, as the store and the wardrive keep them.
const _info = {'name': 'Axon Body 3', 'cid': '0x034D', 'uuids': ['0xFE6C'], 'tx': 4, 'rnd': 0, 'conn': 1};
late Map<String, Map<String, dynamic>> _records;

/// The catch's and the drone's records as the store folds their sightings (made once, off the
/// test clock: the store saves a few seconds after a change).
void _fold() {
  final now = DateTime.now().millisecondsSinceEpoch / 1000;
  final st = MeshStore.test(null, false);
  st.intel(axon, now - 900, dom: 'ble', type: 'OUI', descr: 'Axon Body Camera', name: 'Axon Body 3', node: '8D04A8', rssi: -78, info: _info);
  st.intel(axon, now - 20, dom: 'ble', type: 'OUI', descr: 'Axon Body Camera', name: 'Axon Body 3', node: '49709C', rssi: -61, info: _info);
  st.intel(drone, now - 40, dom: 'wifi', type: 'RID', descr: 'DRONE DJI', name: '', node: '49709C', rssi: -70);
  _records = st.devices;
}

void _seed() {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  final now = m.now;
  m.ingestFleet({
    'nodes': [
      {'id': '49709C', 'alias': 'Recon', 'online': true, 'color': 190, 'age': 1},
      {'id': '8D04A8', 'alias': 'Back porch', 'online': true, 'color': 320, 'age': 2},
      {'id': '5E2A01', 'alias': 'Hall radar', 'online': true, 'color': 60, 'age': 3},
    ],
  });
  MeshStore.I.devices
    ..clear()
    ..addAll(_records);
  m.ingestDet({'mac': axon, 'ts': now - 20, 'node': '49709C', 'type': 'OUI', 'descr': 'Axon Body Camera', 'dom': 'ble', 'rssi': -61, 'name': 'Axon Body 3', 'source': 'ble'});
  m.ingestSighting({'mac': axon, 'ts': now - 10, 'descr': 'Axon Body Camera', 'type': 'OUI', 'dom': 'ble', 'name': 'Axon Body 3', 'info': _info, 'seen_by': [['49709C', -61, 1], ['8D04A8', -80, 3]]});
  m.ingestDrone({'mac': drone, 'id': '1581F5FKD223400A7', 'ua_type': 'Multirotor / helicopter', 'status': 'Airborne', 'alt': 412.0, 'hagl': 61.0, 'spd': 7.4, 'pilot_dist_m': 240, 'last': now - 40, 'first': now - 300});
  m.ingestDet({'mac': drone, 'ts': now - 40, 'node': '49709C', 'type': 'RID', 'descr': 'DRONE DJI', 'dom': 'wifi', 'rssi': -70, 'source': 'ble'});
  // someone a mesh radar saw (made-up node 5E2A01): no radio, no signal
  m.ingestDet({'mac': person, 'ts': now - 30, 'node': '5E2A01', 'type': 'SENSE', 'match': 'radar', 'descr': 'PERSON 0.8m HR72 BR14', 'dom': 'sense', 'rssi': null, 'source': 'mesh'});
  final w = Wardrive.I.devices..clear();
  void put(WdDevice d) {
    d.maker = Wardrive.makerOf(d) ?? '';
    w[d.key] = d;
  }

  put(WdDevice('AC:8F:A9:5D:68:54', 'wifi')
    ..band = '2.4'
    ..name = 'doinkz'
    ..ch = 2
    ..rssi = -47
    ..sec = 'WPA2'
    ..std = 'n'
    ..cc = 'US'
    ..vend = ['0050F2', '00904C']
    ..wps = true
    ..first = now - 7200
    ..last = now - 5
    ..seen = 6316
    ..sessions = {'r1', 'r2'}
    ..node = '49709C'
    ..by = {'49709C', '8D04A8'});
  put(WdDevice('3E:78:95:2F:85:22', 'wifi')
    ..band = '5'
    ..ch = 149
    ..rssi = -66
    ..sec = 'WPA2/WPA3'
    ..std = 'ax'
    ..hidden = true
    ..first = now - 3600
    ..last = now - 8
    ..seen = 412
    ..node = '8D04A8'
    ..by = {'8D04A8'});
  put(WdDevice('F4:9D:8A:8A:9D:F4', 'ble')
    ..band = 'ble'
    ..name = 'Anker SOLIX C200 DC'
    ..rssi = -53
    ..mfr = 0x004C
    ..svc = ['FF09']
    ..tx = 6
    ..first = now - 600
    ..last = now - 12
    ..seen = 716
    ..node = '49709C'
    ..by = {'49709C'});
  put(WdDevice('52:7E:A2:A2:7E:52', 'ble')
    ..band = 'ble'
    ..rssi = -36
    ..mfr = 0x004C
    ..rnd = true
    ..first = now - 300
    ..last = now - 15
    ..seen = 52
    ..node = '49709C'
    ..by = {'49709C'});
}

Widget _feed() => MaterialApp(
  theme: buildTheme(),
  home: RepaintBoundary(
    key: _shot,
    child: const Scaffold(body: DevicesView()),
  ),
);

void _size(WidgetTester t, double w, double h) {
  t.view.physicalSize = Size(w * 2, h * 2);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
}

/// A column's name in the header (the Radio drop-down chip says RADIO too).
Finder _head(String h) => find.descendant(of: find.byType(FeedHead), matching: find.text(h));

/// The left edge of the Text in a row that holds [s] (a span of a rich text too).
double _left(WidgetTester t, String s) => t.getRect(find.descendant(of: find.byType(FeedWideRow), matching: find.textContaining(s)).first).left;

double _headLeft(WidgetTester t, String h) => t.getRect(_head(h)).left;

/// The left edges of every Text in a row that holds [s].
List<double> _lefts(WidgetTester t, String s) => [
  for (final e in find.descendant(of: find.byType(FeedWideRow), matching: find.textContaining(s)).evaluate()) t.getRect(find.byWidget(e.widget)).left,
];

/// The row whose title is [title].
Finder _rowOf(String title) => find.ancestor(of: find.text(title).first, matching: find.byType(FeedWideRow)).first;

void main() {
  setUpAll(() async {
    TestWidgetsFlutterBinding.ensureInitialized();
    await Lookup.I.load();
    await _fonts();
    _fold();
  });

  testWidgets('a wide window: its name, what it is, its radio, its IEs, who heard it, in columns under their names', (t) async {
    _seed();
    _size(t, 1284, 1100); // a Mac window about 1370 wide, less its rail
    await t.pumpWidget(_feed());
    await t.pump(const Duration(milliseconds: 400));

    for (final h in ['NAMES / NETWORKS', 'WHAT IT IS', 'RADIO', 'IES / SERVICES', 'HEARD BY', 'SEEN', 'SIGNAL']) {
      expect(_head(h), findsOneWidget, reason: 'the column $h is named over the list');
    }
    // no column of names of its own: it said each row's name over again (the user: "names/networks
    // is now a useless tab cuz its the same as what it is")
    expect(_head('DEVICE'), findsNothing);
    expect(find.descendant(of: _rowOf('doinkz'), matching: find.textContaining('doinkz')), findsOneWidget, reason: 'its name once');
    expect(find.descendant(of: _rowOf('Anker SOLIX C200 DC'), matching: find.textContaining('Anker SOLIX')), findsOneWidget);
    // what caught it first, then the maker, then what backs the catch up
    expect(find.textContaining('Axon Body Camera'), findsWidgets);
    expect(find.textContaining(Lookup.I.vendor(axon)!), findsOneWidget);
    expect(find.byWidgetPredicate((w) => w is Tooltip && (w.message ?? '').contains('Axon / TASER service FE6C')), findsOneWidget, reason: 'the signs that back the catch up, named in full on hover');
    // its radio and what it says
    expect(find.textContaining('TASER International'), findsWidgets);
    expect(find.textContaining('Axon Body 3'), findsWidgets);
    // an access point: band, channel, security, standard, WPS, its vendor IEs, its SSID
    expect(find.textContaining('2.4 GHz'), findsWidgets);
    expect(find.textContaining('ch 2'), findsOneWidget);
    expect(find.textContaining('Wi-Fi 4'), findsOneWidget);
    expect(find.textContaining('WPS on'), findsOneWidget);
    expect(find.textContaining('doinkz'), findsWidgets);
    expect(find.textContaining('Nokia Solutions and Networks'), findsOneWidget);
    // a hidden one on a random address: hidden in its name and its radio, not a third time
    expect(find.textContaining('(hidden)'), findsNothing);
    expect(find.descendant(of: _rowOf('Hidden Wi-Fi'), matching: find.textContaining('hidden')), findsOneWidget);
    expect(find.text('RANDOM MAC'), findsWidgets);
    // the drone: Remote ID, its serial, how it flies
    expect(find.text('REMOTE ID'), findsOneWidget);
    expect(find.textContaining('1581F5FKD223400A7'), findsOneWidget);
    expect(find.textContaining('pilot 240 m away'), findsOneWidget);
    // who heard it
    expect(find.text('Back porch'), findsWidgets);

    // the columns line up: each row's cell starts where its column's name does
    expect(_left(t, 'Nokia Solutions'), closeTo(_headLeft(t, 'WHAT IT IS'), 0.5));
    expect(_left(t, Lookup.I.vendor(axon)!), closeTo(_headLeft(t, 'WHAT IT IS'), 0.5));
    expect(_left(t, 'Wi-Fi 4'), closeTo(_headLeft(t, 'RADIO'), 0.5));
    expect(_left(t, 'TX 4 dBm'), closeTo(_headLeft(t, 'RADIO'), 0.5));
    expect(_lefts(t, 'MICROSOFT'), contains(closeTo(_headLeft(t, 'IES / SERVICES'), 0.5)));
    expect(_lefts(t, 'Anker SOLIX'), contains(closeTo(_headLeft(t, 'NAMES / NETWORKS'), 0.5)));
    expect(_lefts(t, 'doinkz'), contains(closeTo(_headLeft(t, 'NAMES / NETWORKS'), 0.5)));
    // a drone's Remote ID (its frame a vendor IE): its serial under IES / SERVICES
    expect(_left(t, '1581F5FKD223400A7'), closeTo(_headLeft(t, 'IES / SERVICES'), 0.5));
    // every row the same height: two lines, the intel laid across
    final h = {for (final s in ['doinkz', 'Hidden Wi-Fi', 'Axon Body 3', 'Anker SOLIX C200 DC', 'Apple', 'DJI', 'Presence detected']) t.getSize(_rowOf(s)).height};
    expect(h, hasLength(1), reason: 'rows of the same shape are the same height: $h');
    expect(h.single, lessThan(70));
    await _snap(t, 'feed-1284');
  });

  testWidgets('someone a mesh radar saw: presence detected, the radar and their pulse for a radio, how far for a signal', (t) async {
    _seed();
    _size(t, 1284, 1100);
    await t.pumpWidget(_feed());
    await t.pump(const Duration(milliseconds: 400));
    final row = _rowOf('Presence detected');
    Finder inRow(String s) => find.descendant(of: row, matching: find.textContaining(s));
    expect(inRow('SENSE'), findsOneWidget);
    expect(inRow('Presence detected'), findsWidgets);
    expect(inRow('Person'), findsNothing);
    expect(inRow('mmWave radar'), findsOneWidget);
    expect(inRow('72 bpm'), findsOneWidget);
    expect(inRow('14 breaths/min'), findsOneWidget);
    expect(inRow('0.8 m'), findsOneWidget, reason: 'how far, where a signal would be');
    // heard by its radar (no node heard them over the air)
    expect(_lefts(t, 'Hall radar'), contains(closeTo(_headLeft(t, 'HEARD BY') + 11, 1.5)));
    // nothing a radio has: no random address, no maker, no dBm, no signature
    expect(inRow('RANDOM MAC'), findsNothing);
    expect(inRow('Unregistered'), findsNothing);
    expect(inRow('dBm'), findsNothing);
    expect(inRow('Signature catch'), findsNothing);
    expect(_lefts(t, '0.8 m'), isNotEmpty);
  });

  testWidgets('a narrower window: the IEs go under the radio, the nodes after the MAC', (t) async {
    _seed();
    _size(t, 1040, 1100);
    await t.pumpWidget(_feed());
    await t.pump(const Duration(milliseconds: 400));
    expect(_head('RADIO'), findsOneWidget);
    expect(_head('HEARD BY'), findsNothing);
    expect(_head('IES / SERVICES'), findsNothing);
    expect(find.textContaining('AC:8F:A9:5D:68:54  ·  Recon'), findsOneWidget);
    expect(_left(t, 'Nokia Solutions'), closeTo(_headLeft(t, 'WHAT IT IS'), 0.5));
    expect(_left(t, 'Wi-Fi 4'), closeTo(_headLeft(t, 'RADIO'), 0.5));
    expect(_lefts(t, 'MICROSOFT'), contains(closeTo(_headLeft(t, 'RADIO'), 0.5)));
    await _snap(t, 'feed-1040');
  });

  testWidgets('a phone keeps its rows: name, MAC and node, time and signal, no columns', (t) async {
    _seed();
    _size(t, 412, 915);
    await t.pumpWidget(_feed());
    await t.pump(const Duration(milliseconds: 400));
    expect(find.byType(FeedWideRow), findsNothing);
    expect(find.byType(FeedHead), findsOneWidget); // there, and empty
    expect(_head('WHAT IT IS'), findsNothing);
    expect(find.text('Nokia Solutions and Networks GmbH & Co. KG'), findsNothing);
    // its MAC whole on one line, the node that heard it beside it
    expect(find.text('AC:8F:A9:5D:68:54'), findsOneWidget);
    expect(find.text('·  Recon'), findsWidgets);
    expect(find.textContaining('-47 dBm'), findsOneWidget);
    await _snap(t, 'feed-412');
  });

  testWidgets('under the side rail the Devices bar along the top is not drawn (its tabs are on the rail)', (t) async {
    _seed();
    _size(t, 1348, 900);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const RailTabs(child: Scaffold(body: DevicesView()))));
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('DETECT'), findsNothing);
    expect(find.text('WARDRIVE'), findsNothing);
    expect(find.byType(FeedHead), findsOneWidget, reason: 'the Feed is on view');
    devicesTab.value = 2; // the rail picks Wardrive
    await t.pump(const Duration(milliseconds: 400));
    expect(find.byType(FeedHead), findsNothing);
    devicesTab.value = 0;
    await t.pump(const Duration(milliseconds: 400));
    // a phone keeps its bar
    _size(t, 412, 915);
    await t.pumpWidget(_feed());
    await t.pump(const Duration(milliseconds: 400));
    expect(find.text('DETECT'), findsOneWidget);
  });

  test('the columns: none on a phone, five in between, seven on a wide window', () {
    expect(FeedCols.of(412), isNull);
    expect(FeedCols.of(959), isNull);
    expect(FeedCols.of(1000)!.labels, hasLength(5));
    expect(FeedCols.of(1348)!.labels, hasLength(7));
    expect(FeedCols.of(1348)!.labels.first, 'Names / networks');
  });
}
