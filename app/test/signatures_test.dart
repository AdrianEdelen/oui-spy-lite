// A node's signatures are its filters. The user, 2026-12-08: "filters per node vs detections is
// confusing", and "if we are doing the recon, detectoin signatures ARE the filters", then "go
// ahead with what you think is least confusing and we are able to do what is proper on each node
// without confusing users". Every node, device and address here is made up.
//
// One preset list, and what each way of reaching a node can do with it (data/signatures.dart):
// - the Recon on the phone switches presets on and off;
// - a node behind a Recon home takes only the four presets the home relays;
// - the mesh carries no Meshtastic preset;
// - the Recon's firmware has no Verkada preset.
// Signature types a node cannot use are greyed with why; a signature names the detections it
// caught. The pages:
// - the Signatures page for the Recon on the phone, a remote Recon, an OUI SPY and the older
//   detector firmware;
// - the node page's Signatures section;
// - the Detections rows saying which signature caught each one;
// - Flock-You's prefixes in its own panel on Board, off the Signatures page (the Detector's list
//   alone; the user's call through the parent session, 2026-12-08);
// - the page fits a phone's screen.
import 'dart:convert';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/signatures.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/board_view.dart';
import 'package:ouispy_mesh/views/fleet_view.dart';
import 'package:ouispy_mesh/views/node_dets_view.dart';
import 'package:ouispy_mesh/views/node_filters_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;

// the fleet: the Recon on the phone (the home), a Recon and an OUI SPY on the mesh, a node on the
// older detector firmware, a wardriver
const _recon = 'C0DE01', _remote = 'B0A7ED', _spy = '5A1A70', _old = 'D3AD01', _wd = 'A1B2C3';

// what they caught
const _axon1 = '00:25:DF:3C:41:7A', _axon2 = '00:25:DF:10:20:30', _tag = 'F2:2C:9A:33:0D:5E';

const _axonSig = {'t': 'OUI', 'id': '0025DF', 'd': 'Axon body camera'};
const _tagSig = {'t': 'MFR', 'id': '004C:121910/FFFF18', 'd': 'AirTag'};

/// The board link: every node command it is given, answered at once as taken.
class _Mesh extends LocalMesh {
  _Mesh(Model m, MeshStore st) : super(m, FakeLink(), store: st);
  final calls = <(String, String, Map<String, dynamic>?)>[];
  @override
  Future<Map<String, dynamic>?> nodeCmd(String id, String op, [Map<String, dynamic>? args]) async {
    calls.add((id, op, args));
    return {'ok': true};
  }
}

/// The board on the phone as Board hears it: its console lines in, what the app sends kept.
class _Board implements Backend {
  @override
  final console = Console();
  final sent = <String>[];
  @override
  String get label => 'fake';
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    return true;
  }

  void feed(String l) => console.add(l);
  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

late Model m;
late MeshStore st;
late _Mesh _mesh;

void _app({String self = _recon}) {
  m = Model();
  final s = Settings();
  st = MeshStore.test(null, false);
  _mesh = _Mesh(m, st)..selfId = self;
  App.I = App.forTest(m, s, Dashboard(m, s))..ble = _mesh;
}

/// The fleet, its home's firmware [homeFw] (a Recon's by default).
void _fleet({String homeFw = 'Dec08 09:17:21R', String home = _recon, int remoteFilters = 3}) {
  m.ingestFleet({
    'home': {'id': home},
    'nodes': [
      {'id': home, 'alias': 'Pocket Recon', 'is_home': true, 'role': 'home', 'online': true, 'age': 1, 'cfg': {'fw': homeFw, 'filters': 2}},
      if (home != _recon) {'id': _recon, 'alias': 'Pocket Recon', 'role': 'remote', 'online': true, 'age': 1, 'cfg': {'fw': 'Dec08 09:17:21R'}},
      {'id': _remote, 'alias': 'Gate Recon', 'role': 'remote', 'online': true, 'age': 2, 'cfg': {'fw': 'Dec08 09:17:21R', 'filters': remoteFilters}},
      {'id': _spy, 'alias': 'Porch spy', 'role': 'remote', 'online': true, 'age': 2, 'cfg': {'fw': 'Dec08 09:17:40U', 'filters': 4}},
      {'id': _old, 'alias': 'Shed detector', 'role': 'remote', 'online': true, 'age': 2, 'cfg': {'fw': 'Nov05 20:55:34', 'filters': 1}},
      {'id': _wd, 'alias': 'Car wardriver', 'role': 'remote', 'online': true, 'age': 2, 'cfg': {'fw': 'Nov20 10:00:00W'}},
    ],
  }, src: 'ble');
}

/// A detection the board link keeps: the device's record and its row.
void _caught(String mac, String node, double ts, String type, String match, String descr) {
  st.intel(mac, ts, dom: 'ble', type: type, descr: descr, name: '', node: node, rssi: -60);
  st.addDet({'id': 0, 'ts': ts, 'node': node, 'mac': mac, 'rssi': -60, 'type': type, 'match': match, 'descr': descr, 'dom': 'ble', 'source': 'ble'}, ts);
}

/// The Recon on the phone, in [mode], with [presets] on.
_Board _board({String mode = 'detector', Map<String, bool> presets = const {'axon': true, 'trackers': true}}) {
  final b = _Board();
  Board.I.attach(b);
  addTearDown(() {
    Board.I.detach();
    Board.I.reset();
  });
  b.feed('TLM {"v":1,"id":"$_recon","role":"home","mode":"scan","mesh":1,"ch":4,"n":3,"kind":"reconblue","app":"$mode","mstate":"on","nodes":[]}');
  // (a DET status comes from a running Detector alone: Board takes it as the mode)
  if (mode == 'detector') b.feed('DET {"filters":2,"devices":3,"live":3,"prev":false,"prev_bytes":0,"presets":${jsonEncode(presets)}}');
  return b;
}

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

Future<void> _settle(WidgetTester t, [int n = 3]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 20)));
    await t.pump(const Duration(milliseconds: 450));
  }
}

Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 6)); // the store's save and the model's tick
}

Future<void> _page(WidgetTester t, String id, {String tab = 'list'}) async {
  await t.pumpWidget(MaterialApp(theme: buildTheme(), home: NodeFiltersView(id: id, tab: tab)));
  await _settle(t);
}

Future<void> _tab(WidgetTester t, String label) async {
  await t.tap(find.text(label));
  await _settle(t, 2);
}

/// A preset's or type's chip: greyed (no taps) or live.
bool _off(WidgetTester t, String key) => t.widget<Chip2>(find.byKey(ValueKey(key))).off;

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  setUpAll(() => Lookup.I.load());

  group('one preset list, and what each way to a node takes', () {
    Map<String, String> whys(List<PresetOffer> o) => {for (final p in o) p.id: p.why};

    test('the Recon on the phone: every preset but Verkada, switched on and off itself', () {
      final w = whys(presetOffers(unified: true, onPhone: true, homeUnified: true));
      expect([for (final e in w.entries) if (e.value.isEmpty) e.key], unifiedPresetIds);
      expect(w['verkada'], presetWhyWifiOnly);
      expect(allPresets.length, 11, reason: 'one list for every page');
    });

    test('a Recon behind a Recon home: the three the home relays and the Recon takes', () {
      final o = presetOffers(unified: true, onPhone: false, homeUnified: true, home: 'Pocket Recon');
      final w = whys(o);
      expect([for (final e in w.entries) if (e.value.isEmpty) e.key], ['axon', 'meta', 'ipro']);
      expect(w['verkada'], presetWhyWifiOnly, reason: 'relayed, but nothing this Detector matches');
      expect(w['meshtastic'], presetWhyMesh);
      expect(w['trackers'], presetWhyHome('Pocket Recon'));
      expect(presetWhyLines(o), [
        'Verkada: $presetWhyWifiOnly.',
        'Trackers, Flipper, Police gear, Drones, Wearable cams, Vehicles: Pocket Recon sends only Axon, Meta glasses, I-PRO and Verkada over the mesh.',
        'Meshtastic: $presetWhyMesh.',
      ]);
    });

    test('the older detector firmware: Verkada yes, Meshtastic never; behind a Recon home the four', () {
      expect([for (final p in presetOffers(unified: false, onPhone: false, homeUnified: false)) if (p.ok) p.id], meshPresetIds);
      expect(whys(presetOffers(unified: false, onPhone: true, homeUnified: false))['meshtastic'], presetWhyOld);
      expect([for (final p in presetOffers(unified: false, onPhone: false, homeUnified: true)) if (p.ok) p.id], unifiedHomePresetIds);
    });

    test('a Recon behind an older home: all the mesh carries but Verkada', () {
      expect([for (final p in presetOffers(unified: true, onPhone: false, homeUnified: false)) if (p.ok) p.id], [
        for (final id in meshPresetIds)
          if (id != 'verkada') id,
      ]);
    });

    test("a home on the Recon's firmware is a Recon or an OUI SPY on its build", () {
      _app();
      _fleet();
      expect(homeIsRecon(m), isTrue);
      _fleet(homeFw: 'Dec08 09:17:40U');
      expect(homeIsRecon(m), isTrue, reason: 'an OUI SPY home relays the same four');
      _fleet(homeFw: 'Nov05 20:55:34');
      expect(homeIsRecon(m), isFalse);
    });
  });

  group('signatures in words, and what each caught', () {
    test('the types a node cannot use, and why', () {
      for (final t in ['PROBE', 'BEACON']) {
        expect(sigTypeWhy('recon', t), 'a Recon matches Wi-Fi network names with "Name contains", and Wi-Fi gear by maker prefix');
        expect(sigTypeWhy('OUI SPY', t), 'an OUI SPY hears Bluetooth only');
        expect(sigTypeWhy('detector', t), isEmpty);
      }
      for (final (t, _) in sigTypes.where((s) => s.$1 != 'PROBE' && s.$1 != 'BEACON')) {
        expect(sigTypeWhy('OUI SPY', t), isEmpty, reason: t);
      }
    });

    test('a signature in words: its type, its id in pairs or with the name the tables give it', () {
      expect(sigText(_axonSig), 'maker prefix 00:25:DF');
      expect(sigName(_axonSig), 'Axon body camera');
      expect(sigName({'t': 'MAC', 'id': '0025DF3C417A', 'd': ''}), 'exact address 00:25:DF:3C:41:7A');
      expect(sigText({'t': 'NAME', 'id': 'Flipper', 'd': ''}), 'name contains "Flipper"');
      final apple = Lookup.I.companyName(0x004C);
      expect(sigText({'t': 'CID', 'id': '004C', 'd': ''}), 'company ID 0x004C${apple == null ? '' : ' ($apple)'}');
      expect(sigText(_tagSig), 'company data 004C:121910/FFFF18${apple == null ? '' : ' ($apple)'}');
      // a 128-bit UUID in its 8-4-4-4-12 form, free to wrap after each dash on a narrow row
      final uuid = sigText({'t': 'UUID', 'id': '6BA1B21815A8461F9FA85DCAE273EAFD', 'd': ''});
      expect(uuid.replaceAll('\u200B', ''), '128-bit service UUID 6BA1B218-15A8-461F-9FA8-5DCAE273EAFD');
      expect('\u200B'.allMatches(uuid), hasLength(4));
      expect(sigText({'t': 'UUID', 'id': '6BA1B21815A8461F9', 'd': ''}), '128-bit service UUID 6BA1B21815A8461F9', reason: 'a part of one as it is');
    });

    test('which signature caught a detection: by type and what matched, cut short or not', () {
      expect(sigCaught(_axonSig, 'OUI', '0025DF'), isTrue);
      expect(sigCaught(_axonSig, 'OUI', '00:25:df'), isTrue);
      expect(sigCaught(_axonSig, 'MAC', '0025DF'), isFalse, reason: 'another type');
      expect(sigCaught(_axonSig, 'OUI', '0025DE'), isFalse);
      expect(sigCaught(_tagSig, 'MFR', '004C:121910/FFFF1'), isTrue, reason: 'the mesh carries 17 characters');
      expect(sigCaught({'t': 'UUID', 'id': '6BA1B21815A8461F9FA85DCAE273EAFD', 'd': ''}, 'UUID', '6BA1B21815A8461F9'), isTrue);
      expect(sigCaught(_axonSig, 'OUI', '0'), isFalse, reason: 'too short to tell');
      expect(sigOf([_tagSig, _axonSig], 'OUI', '0025DF'), _axonSig);
      expect(sigOf([_tagSig], 'OUI', '0025DF'), isNull);
    });
  });

  group('the Signatures page', () {
    late double now;
    setUp(() {
      _app();
      now = m.now;
    });

    testWidgets('Detect shows the connected tracker preset and live count independently of cached lists', (t) async {
      _fleet();
      final b = _board();
      st.filters[_recon] = [];
      m.nodes[_recon]!.raw['cfg']['filters'] = 0;
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: ConnectedPresets())));
      await _settle(t);
      b.feed('DET {"filters":61,"presets":{"trackers":true}}');
      await _settle(t);
      expect(find.text('Pocket Recon · 61 signatures'), findsOneWidget);
      expect(find.textContaining('Trackers on'), findsOneWidget);
      b.feed('DET {"filters":51,"presets":{"trackers":false}}');
      await _settle(t);
      expect(find.text('Pocket Recon · 51 signatures'), findsOneWidget);
      expect(find.textContaining('Trackers off'), findsOneWidget);
      b.feed('DET {"filters":51,"presets":{}}');
      await _settle(t);
      expect(find.text('Waiting for board presets'), findsOneWidget);
      b.feed('TLM {"id":"$_recon","kind":"reconblue","app":""}');
      await _settle(t);
      expect(Board.I.ctl.det, isEmpty);
      expect(SigNode(_recon).idle, isTrue);
      expect(find.byKey(const ValueKey('connectedPresets')), findsNothing);
      await _done(t);
    });

    testWidgets('the Recon on the phone: its list in words, what each caught, presets on and off; the Detector\'s list alone', (t) async {
      t.view.physicalSize = const Size(412 * 3, 1400 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      _fleet();
      final b = _board();
      st.filters[_recon] = [_axonSig, _tagSig];
      _caught(_axon1, _recon, now - 600, 'OUI', '0025DF', 'Axon body camera');
      _caught(_axon2, _recon, now - 300, 'OUI', '00:25:DF', 'Axon body camera');
      _caught(_tag, _recon, now - 100, 'MFR', '004C:121910/FFFF1', 'AirTag');
      m.nodes[_recon]!.raw['cfg']['fcrc'] = filtersCrc([_axonSig, _tagSig]);
      await _page(t, _recon);
      expect(find.text('SIGNATURES'), findsOneWidget);
      expect(find.descendant(of: find.byKey(const ValueKey('sigsHead')), matching: find.text('Pocket Recon')), findsOneWidget);
      expect(find.text('2 signatures'), findsOneWidget);
      expect(find.textContaining('In step with the node'), findsOneWidget);
      for (final l in ['LIST 2', 'PRESETS', 'ADD', 'SAME AS']) {
        expect(find.text(l), findsOneWidget, reason: l);
      }
      expect(find.text('Filters on the node'), findsNothing);
      // the list in words, and what each caught here
      final axon = find.byKey(const ValueKey('sig:OUI:0025DF'));
      expect(find.descendant(of: axon, matching: find.text('Axon body camera')), findsOneWidget);
      expect(find.descendant(of: axon, matching: find.text('maker prefix 00:25:DF')), findsOneWidget);
      expect(find.descendant(of: axon, matching: find.text('Caught 2 devices here')), findsOneWidget);
      expect(find.descendant(of: find.byKey(const ValueKey('sig:MFR:004C:121910/FFFF18')), matching: find.text('Caught 1 device here')), findsOneWidget);
      expect(find.text('Take them all off'), findsOneWidget);
      // a tap on what it caught: those devices alone
      await t.tap(find.descendant(of: axon, matching: find.text('Caught 2 devices here')));
      await _settle(t);
      expect(find.byType(NodeDetsView), findsOneWidget);
      expect(find.text('Only what Axon body camera caught: 2 of 3 devices'), findsOneWidget);
      expect(find.byKey(const ValueKey('nodeDet:$_axon1')), findsOneWidget);
      expect(find.byKey(const ValueKey('nodeDet:$_tag')), findsNothing);
      // each row says the signature that caught it
      expect(find.descendant(of: find.byKey(const ValueKey('nodeDet:$_axon1')), matching: find.text('Caught by Axon body camera  ·  maker prefix 00:25:DF')), findsOneWidget);
      await t.tap(find.byTooltip('Show them all'));
      await _settle(t, 1);
      expect(find.byKey(const ValueKey('nodeDet:$_tag')), findsOneWidget);
      Navigator.of(t.element(find.byType(NodeDetsView))).pop();
      await _settle(t, 3);
      // presets: on and off, Verkada greyed with why
      await _tab(t, 'PRESETS');
      expect(t.widget<Chip2>(find.byKey(const ValueKey('preset:axon'))).on, isTrue);
      expect(t.widget<Chip2>(find.byKey(const ValueKey('preset:trackers'))).on, isTrue);
      expect(t.widget<Chip2>(find.byKey(const ValueKey('preset:meta'))).on, isFalse);
      expect(_off(t, 'preset:verkada'), isTrue);
      expect(_off(t, 'preset:meshtastic'), isFalse);
      expect(find.text('Verkada: $presetWhyWifiOnly.'), findsOneWidget);
      await t.tap(find.byKey(const ValueKey('preset:meta')));
      await _settle(t, 1);
      expect(b.sent, contains('det preset meta'));
      await t.tap(find.byKey(const ValueKey('preset:axon')));
      await _settle(t, 1);
      expect(b.sent, contains('det unpreset axon'));
      // the Detector's list alone: Flock-You's prefixes are in Flock-You's panel on Board
      expect(find.text('FLOCK-YOU'), findsNothing);
      expect(find.byKey(const ValueKey('flockPrefixes')), findsNothing);
      await _done(t);
    });

    testWidgets('Flock-You\'s prefixes: in its panel on Board while it runs, the noisiest first, one off and all back on', (t) async {
      t.view.physicalSize = const Size(412 * 3, 4000 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      _fleet();
      final b = _board(mode: 'flock-wifi');
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: BoardBody())));
      await _settle(t);
      expect(b.sent, contains('flock ouis'), reason: 'it asks the board for them');
      b.feed('FLOCKOUI {"i":0,"oui":"3c:91:80","on":false,"hits":0}');
      b.feed('FLOCKOUI {"i":1,"oui":"70:c9:4e","on":true,"hits":12}');
      b.feed('OK flock ouis 2 (1 off)');
      await _settle(t, 2);
      final panel = find.byKey(const ValueKey('flockPanelPrefixes'));
      expect(panel, findsOneWidget);
      Finder inPanel(String s) => find.descendant(of: panel, matching: find.text(s));
      expect(inPanel('1 on, 1 off'), findsOneWidget);
      expect(inPanel('12 hits since boot'), findsOneWidget);
      expect(t.getRect(inPanel('70:C9:4E')).top, lessThan(t.getRect(inPanel('3C:91:80')).top), reason: 'the noisiest first');
      // one off, in a short list: all of them back on
      await t.tap(inPanel('Switch all back on'));
      await _settle(t, 1);
      expect(b.sent, contains('flock oui on all'));
      await _done(t);
    });

    testWidgets('the Recon on the phone in another mode: says why the list is empty, and runs the Detector', (t) async {
      t.view.physicalSize = const Size(412 * 3, 915 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      _fleet();
      final b = _board(mode: 'foxhunter');
      await _page(t, _recon);
      expect(find.text('Its Detector is not running: its signatures show and change only while it runs.'), findsOneWidget);
      expect(_mesh.calls.where((c) => c.$2 == 'filters_get'), isEmpty, reason: 'nothing to read until it runs');
      await _tab(t, 'PRESETS');
      expect(_off(t, 'preset:axon'), isTrue);
      await t.tap(find.text('Run the Detector'));
      await _settle(t, 1);
      expect(b.sent, contains('blue detector'));
      await t.pump(const Duration(seconds: 4));
      await _done(t);
    });

    testWidgets("a Recon behind a Recon home: the presets the home sends, the rest greyed with why; no beacon or probe prefixes", (t) async {
      t.view.physicalSize = const Size(412 * 3, 1400 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      _fleet();
      st.filters[_remote] = [_axonSig];
      await _page(t, _remote, tab: 'presets');
      expect(find.text('A Recon lists and takes signatures only while its Detector runs.'), findsOneWidget);
      for (final id in ['axon', 'meta', 'ipro']) {
        expect(_off(t, 'preset:$id'), isFalse, reason: id);
      }
      for (final id in ['verkada', 'trackers', 'flipper', 'police', 'drones', 'wearables', 'vehicles', 'meshtastic']) {
        expect(_off(t, 'preset:$id'), isTrue, reason: id);
      }
      expect(find.text('Trackers, Flipper, Police gear, Drones, Wearable cams, Vehicles: Pocket Recon sends only Axon, Meta glasses, I-PRO and Verkada over the mesh.'), findsOneWidget);
      expect(find.text('Meshtastic: $presetWhyMesh.'), findsOneWidget);
      await t.tap(find.byKey(const ValueKey('preset:ipro')));
      await _settle(t, 1);
      expect(_mesh.calls.where((c) => c.$1 == _remote && c.$2 == 'preset' && c.$3?['name'] == 'ipro'), hasLength(1));
      // one by hand: no Wi-Fi beacon or probe prefix on a Recon
      await _tab(t, 'ADD');
      expect(_off(t, 'type:BEACON'), isTrue);
      expect(_off(t, 'type:PROBE'), isTrue);
      expect(_off(t, 'type:OUI'), isFalse);
      expect(find.text('Wi-Fi probe prefix and Wi-Fi beacon prefix: a Recon matches Wi-Fi network names with "Name contains", and Wi-Fi gear by maker prefix.'), findsOneWidget);
      await t.enterText(find.byKey(const ValueKey('sigAddId')), 'B4E3F9');
      await t.enterText(find.byKey(const ValueKey('sigAddDesc')), 'Gate camera');
      await t.tap(find.text('Add to Gate Recon'));
      await _settle(t, 2);
      final add = _mesh.calls.where((c) => c.$2 == 'filters_add').single;
      expect(add.$1, _remote);
      expect(add.$3!['filters'], [
        {'t': 'OUI', 'id': 'B4E3F9', 'd': 'Gate camera'},
      ]);
      await _done(t);
    });

    testWidgets('an OUI SPY: Bluetooth only, said once, its Wi-Fi types greyed', (t) async {
      t.view.physicalSize = const Size(412 * 3, 1400 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      _fleet();
      st.filters[_spy] = [_axonSig];
      await _page(t, _spy, tab: 'add');
      expect(find.text('An OUI SPY hears Bluetooth only: its signatures match Bluetooth devices.'), findsOneWidget);
      expect(_off(t, 'type:BEACON'), isTrue);
      expect(_off(t, 'type:PROBE'), isTrue);
      expect(find.text('Wi-Fi probe prefix and Wi-Fi beacon prefix: an OUI SPY hears Bluetooth only.'), findsOneWidget);
      for (final t0 in ['OUI', 'MAC', 'NAME', 'CID', 'MFR', 'SVC', 'UUID']) {
        expect(_off(t, 'type:$t0'), isFalse, reason: t0);
      }
      await _done(t);
    });

    testWidgets('the older detector firmware behind an older home: every type, the mesh presets, Meshtastic greyed; taking one off', (t) async {
      t.view.physicalSize = const Size(412 * 3, 1400 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      _app(self: 'D3AD00');
      m.ingestFleet({
        'home': {'id': 'D3AD00'},
        'nodes': [
          {'id': 'D3AD00', 'alias': 'Kitchen detector', 'is_home': true, 'role': 'home', 'online': true, 'age': 1, 'cfg': {'fw': 'Nov05 20:55:34'}},
          {'id': _old, 'alias': 'Shed detector', 'role': 'remote', 'online': true, 'age': 2, 'cfg': {'fw': 'Nov05 20:55:34', 'filters': 1}},
        ],
      }, src: 'ble');
      st.filters[_old] = [_axonSig];
      await _page(t, _old, tab: 'presets');
      expect(find.textContaining('lists and takes signatures only while'), findsNothing, reason: 'its Detector is all it runs');
      for (final id in meshPresetIds) {
        expect(_off(t, 'preset:$id'), isFalse, reason: id);
      }
      expect(_off(t, 'preset:meshtastic'), isTrue);
      expect(find.text('Meshtastic: $presetWhyOld.'), findsOneWidget);
      await _tab(t, 'ADD');
      for (final (ty, _) in sigTypes) {
        expect(_off(t, 'type:$ty'), isFalse, reason: ty);
      }
      await _tab(t, 'LIST 1');
      await t.tap(find.byTooltip('Take off'));
      await _settle(t, 1);
      expect(find.text('Take this signature off?'), findsOneWidget);
      await t.tap(find.text('Take off'));
      await _settle(t, 2);
      final del = _mesh.calls.where((c) => c.$2 == 'filters_del').single;
      expect(del.$1, _old);
      expect(del.$3!['filters'], [
        {'t': 'OUI', 'id': '0025DF', 'd': ''},
      ]);
      await _done(t);
    });

    testWidgets("same as another node: its list in place of this one's", (t) async {
      t.view.physicalSize = const Size(412 * 3, 1400 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      _fleet();
      st.filters[_remote] = [_axonSig];
      st.filters[_spy] = [_axonSig, _tagSig];
      await _page(t, _remote, tab: 'same');
      await t.tap(find.text('Another node'));
      await _settle(t, 3); // the sheet up
      await t.tap(find.text('Porch spy'));
      await _settle(t, 1);
      expect(find.text('Make it the same as Porch spy?'), findsOneWidget);
      await t.tap(find.text('Replace'));
      await _settle(t, 2);
      final set = _mesh.calls.where((c) => c.$2 == 'filters_set').single;
      expect(set.$1, _remote);
      expect(set.$3!['filters'], [_axonSig, _tagSig]);
      await _done(t);
    });

    testWidgets("the node page: Signatures under its Detections for a node with a Detector, the old filter rows gone", (t) async {
      t.view.physicalSize = const Size(412 * 3, 1600 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      _fleet();
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const NodeDetail(id: _remote)));
      await _settle(t);
      final sigs = find.byKey(const ValueKey('nodeSigs'));
      expect(sigs, findsOneWidget);
      expect(find.descendant(of: sigs, matching: find.text('3 signatures')), findsOneWidget);
      expect(t.getTopLeft(sigs).dy, greaterThan(t.getTopLeft(find.text('DETECTIONS')).dy), reason: 'right under what it detected');
      for (final gone in ['Filters on the node', 'Install a filter preset', 'FILTER CRC', 'FILTERS']) {
        expect(find.text(gone), findsNothing, reason: gone);
      }
      await t.tap(find.byKey(const ValueKey('nodeSigs')));
      await _settle(t);
      expect(find.byType(NodeFiltersView), findsOneWidget);
      await _done(t);
      // a wardriver records everything: no signatures to show
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const NodeDetail(id: _wd)));
      await _settle(t);
      expect(find.byKey(const ValueKey('nodeSigs')), findsNothing);
      expect(find.text('DETECTIONS'), findsOneWidget);
      await _done(t);
    });

    testWidgets('the page fits a phone: its head and tabs stay, controls never scroll, a long list scrolls in its own box', (t) async {
      await t.runAsync(_fonts);
      t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
      t.view.devicePixelRatio = 2.625;
      addTearDown(t.view.reset);
      _fleet();
      _board();
      st.filters[_recon] = [for (var i = 0; i < 40; i++) {'t': 'OUI', 'id': (0x0025D0 + i).toRadixString(16).toUpperCase().padLeft(6, '0'), 'd': 'Body camera maker $i'}];
      for (final tab in ['presets', 'add', 'same']) {
        await _page(t, _recon, tab: tab);
        final key = {'presets': 'sigsPresets', 'add': 'sigsAdd', 'same': 'sigsSame'}[tab]!;
        final pos = t.state<ScrollableState>(find.descendant(of: find.byKey(ValueKey(key)), matching: find.byType(Scrollable)).first).position;
        expect(pos.maxScrollExtent, 0, reason: '$tab needs no scrolling');
        expect(t.takeException(), isNull, reason: '$tab: nothing runs off the screen');
        await t.pumpWidget(const SizedBox());
      }
      await _page(t, _recon);
      final head = t.getRect(find.byKey(const ValueKey('sigsHead')));
      final list = t.state<ScrollableState>(find.descendant(of: find.byKey(const ValueKey('sigsList')), matching: find.byType(Scrollable)).first).position;
      expect(list.maxScrollExtent, greaterThan(0), reason: 'forty signatures scroll');
      await t.drag(find.byKey(const ValueKey('sigsList')), const Offset(0, -600));
      await _settle(t, 1);
      expect(t.getRect(find.byKey(const ValueKey('sigsHead'))), head, reason: 'the head holds still');
      expect(find.text('PRESETS'), findsOneWidget);
      await _done(t);
    });
  });
}
