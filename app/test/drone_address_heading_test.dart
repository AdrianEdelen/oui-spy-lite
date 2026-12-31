// A drone's pilot's street address and the one under the drone, on a tap (the user, 2026-12-07:
// "pilot address lookup here? possible to have a button for that", "we can pull nearest drone
// address to and add those to logs as well"); the drone card's buttons whole at a phone's width
// ("the bottom buttons like track drone and shit are trash per drone pilot. all cut off"); and a
// cone the way each drone and its pilot go ("also heading like on our icon per pilot and drone").
// Every place here is made up (test coordinates in open country, invented streets).
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/drone_export.dart';
import 'package:ouispy_mesh/data/drone_log.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/street_address.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/drones_view.dart' show AddressRow, DroneDetail;
import 'package:ouispy_mesh/views/live_drones.dart';
import 'package:ouispy_mesh/views/map_edit.dart' show droneCard;
import 'package:ouispy_mesh/views/map_layers.dart' show HeadingCone;
import 'package:ouispy_mesh/views/map_view.dart' show droneColor, droneHeading, pilotColor, pilotCourse;
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

/// The app's own fonts, so labels measure as on the phone.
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

final _frame = GlobalKey();

/// With SHOT_DIR set, the screen as a picture there ([name].png), its art loaded: to look at.
Future<void> _shot(WidgetTester t, String name, double dpr) async {
  final dir = Platform.environment['SHOT_DIR'];
  if (dir == null) return;
  await t.runAsync(() async {
    for (final e in find.byType(Image).evaluate()) {
      await precacheImage((e.widget as Image).image, e);
    }
  });
  await t.pump(const Duration(milliseconds: 50));
  await t.runAsync(() async {
    final b = _frame.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: dpr);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

const mac = '60:60:1F:00:AD:01';
const pLat = 40.0000, pLon = -74.0000; // the pilot
const dLat = 40.0020, dLon = -74.0010; // the drone, ~230 m off

/// Nominatim's answer for a made-up house in the US.
Map<String, dynamic> usAnswer(String number) => {
  'place_id': 1,
  'display_name': '$number, Example Street, Testville, Sample County, New Jersey, 08000, United States',
  'address': {
    'house_number': number,
    'road': 'Example Street',
    'town': 'Testville',
    'county': 'Sample County',
    'state': 'New Jersey',
    'postcode': '08000',
    'country': 'United States',
    'country_code': 'us',
  },
};

/// A Nominatim that answers [body] (or [status]) and keeps every request.
(MockClient, List<http.Request>) nominatim(Map<String, dynamic> Function(http.Request r) body, {int status = 200}) {
  final asked = <http.Request>[];
  return (
    MockClient((r) async {
      asked.add(r);
      return http.Response.bytes(utf8.encode(jsonEncode(body(r))), status, headers: {'content-type': 'application/json; charset=utf-8'});
    }),
    asked,
  );
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  final tmp = Directory.systemTemp.createTempSync('addr');
  PathProviderPlatform.instance = _Paths(tmp);
  setUpAll(_fonts);
  tearDownAll(() => tmp.deleteSync(recursive: true));

  group('the address line', () {
    test('a US house: its number first, the town, the state and postcode; no country', () {
      expect(addressText(usAnswer('12')), '12 Example Street, Testville, New Jersey 08000');
    });

    test('in Germany the number goes after the street; a city that is its own state is named once', () {
      expect(
        addressText({
          'address': {'road': 'Beispielweg', 'house_number': '3', 'city': 'Berlin', 'state': 'Berlin', 'postcode': '10115', 'country_code': 'de'},
        }),
        'Beispielweg 3, Berlin, 10115',
      );
      expect(
        addressText({
          'address': {'road': 'Hauptstraße', 'house_number': '5', 'village': 'Musterdorf', 'state': 'Bayern', 'postcode': '12345', 'country_code': 'de'},
        }),
        'Hauptstraße 5, Musterdorf, Bayern 12345',
      );
    });

    test('no street: the place there by name; nothing in its parts: its own full line', () {
      expect(
        addressText({
          'address': {'leisure': 'Example Park', 'town': 'Testville', 'state': 'Ohio', 'country_code': 'us'},
        }),
        'Example Park, Testville, Ohio',
      );
      expect(addressText({'display_name': 'Somewhere, Nowhere', 'address': <String, dynamic>{}}), 'Somewhere, Nowhere');
    });
  });

  group('looking it up', () {
    test('what goes out: one position to Nominatim, the app named, the answer found', () async {
      final (client, asked) = nominatim((_) => usAnswer('12'));
      final s = StreetAddress(client: client, wait: (_) async {});
      expect(s.of(pLat, pLon).state, AddrState.none, reason: 'nothing asked by itself');
      final a = await s.lookup(pLat, pLon, key: '$mac/pilot');
      expect((a.state, a.text), (AddrState.found, '12 Example Street, Testville, New Jersey 08000'));
      final u = asked.single.url;
      expect((u.scheme, u.host, u.path), ('https', 'nominatim.openstreetmap.org', '/reverse'));
      expect(u.queryParameters, {'format': 'jsonv2', 'lat': '40.000000', 'lon': '-74.000000', 'zoom': '18', 'addressdetails': '1', 'layer': 'address'});
      expect(asked.single.headers['User-Agent'], startsWith('OUI-SPY-Recon/'));
      expect(s.foundAt(pLat, pLon), a.text);
      expect(s.lastOf('$mac/pilot')!.text, a.text);
    });

    test('the same spot is not asked again (10 m off); one further off is', () async {
      final (client, asked) = nominatim((r) => usAnswer(r.url.queryParameters['lat'] == '40.000000' ? '12' : '40'));
      final s = StreetAddress(client: client, wait: (_) async {});
      await s.lookup(pLat, pLon);
      final near = await s.lookup(pLat + 0.00009, pLon, key: 'B/pilot'); // ~10 m north
      expect(asked, hasLength(1));
      expect(near.text, startsWith('12 '));
      expect(s.lastOf('B/pilot')!.text, near.text, reason: 'its row shows the answer it was given');
      expect(s.of(pLat + 0.0006, pLon).state, AddrState.none); // ~66 m
      await s.lookup(pLat + 0.0006, pLon);
      expect(asked, hasLength(2));
      expect(s.foundAt(pLat + 0.0006, pLon), startsWith('40 '));
    });

    test('a request a second at most, however many are asked at once', () async {
      final (client, asked) = nominatim((_) => usAnswer('1'));
      final waits = <Duration>[];
      final t0 = DateTime(2026, 12, 7, 12);
      final s = StreetAddress(client: client, now: () => t0, wait: (d) async => waits.add(d));
      await Future.wait([s.lookup(pLat, pLon), s.lookup(pLat + 0.01, pLon), s.lookup(pLat + 0.02, pLon)]);
      expect(asked, hasLength(3));
      expect(waits, [const Duration(seconds: 1), const Duration(seconds: 2)]);
    });

    test('no answer: failed, and asked again on the next tap; no address there: said once', () async {
      final (down, asked) = nominatim((_) => {'error': 'busy'}, status: 503);
      final s = StreetAddress(client: down, wait: (_) async {});
      expect((await s.lookup(pLat, pLon)).state, AddrState.failed);
      await s.lookup(pLat, pLon);
      expect(asked, hasLength(2), reason: 'a failed one is asked again');

      final (none, asked2) = nominatim((_) => {'error': 'Unable to geocode'});
      final s2 = StreetAddress(client: none, wait: (_) async {});
      expect((await s2.lookup(pLat, pLon)).state, AddrState.missing);
      await s2.lookup(pLat, pLon);
      expect(asked2, hasLength(1), reason: 'no address is an answer');

      final s3 = StreetAddress(client: MockClient((_) async => throw const SocketException('offline')), wait: (_) async {});
      expect((await s3.lookup(pLat, pLon)).state, AddrState.failed);
    });
  });

  group('in the log and its exports', () {
    // a flight: the pilot standing at one spot, the drone flying north 11 m a report; both
    // addresses looked up at the fifth report
    List<Map<String, dynamic>> flight() => [
      for (var i = 0; i < 9; i++) {'ts': 1000.0 + i, 'mac': mac, 'lat': dLat + i * 1e-4, 'lon': dLon, 'alt': 120, 'plat': pLat, 'plon': pLon},
    ]
      ..[4]['paddr'] = '12 Example Street, Testville, New Jersey 08000'
      ..[4]['daddr'] = '40 Sample Road, Testville, New Jersey 08000';

    test('reports before the lookup, at the same spot, carry its address; others none', () {
      final rows = withAddresses(flight());
      expect([for (final r in rows) r['paddr'] != null], List.filled(9, true), reason: 'the pilot never moved');
      // the drone: within 25 m of where its address was found
      expect([for (final r in rows) r['daddr'] != null], [false, false, true, true, true, true, true, false, false]);
      expect(flight().first.containsKey('paddr'), isFalse, reason: 'its rows left as they were');
    });

    test('CSV columns, KML pins, GPX waypoints, GeoJSON and JSON all carry them', () {
      final rows = flight();
      final csv = buildCsv(rows).trim().split('\n');
      expect(csv.first, endsWith(',daddr,paddr'));
      expect(csv[1], endsWith(',"12 Example Street, Testville, New Jersey 08000"'));
      final kml = buildKml(rows, 't');
      expect(kml, contains('<name>Pilot</name><description>12 Example Street, Testville, New Jersey 08000 (street address: © OpenStreetMap contributors)</description>'));
      // the drone's address was not at its first or last fix: a pin of its own, named with it; the
      // pilot's is on its pin, not again
      expect(kml, contains('<name>First fix</name><TimeStamp>'));
      expect(kml, contains('<name>40 Sample Road, Testville, New Jersey 08000</name><description>Under the drone (street address: © OpenStreetMap contributors)</description>'));
      expect(kml, isNot(contains('<name>12 Example Street')));
      final gpx = buildGpx(rows, 't');
      expect(gpx.indexOf('<wpt'), lessThan(gpx.indexOf('<trk>')), reason: 'GPX puts waypoints first');
      expect('<wpt'.allMatches(gpx).length, 2);
      expect(gpx, contains('<name>12 Example Street, Testville, New Jersey 08000</name>'));
      final geo = jsonDecode(buildGeoJson(rows)) as Map;
      final pilot = (geo['features'] as List).cast<Map>().firstWhere((f) => f['properties']['kind'] == 'pilot');
      expect(pilot['properties']['addresses'], ['12 Example Street, Testville, New Jersey 08000']);
      expect(pilot['properties']['addresses_source'], StreetAddress.credit);
      final j = jsonDecode(buildJson(rows, 't')) as Map;
      expect(j['addresses_source'], StreetAddress.credit);
      final first = (((j['drones'] as List).single as Map)['flights'] as List).single['reports'][0] as Map;
      expect(first['paddr'], '12 Example Street, Testville, New Jersey 08000');
    });

    test('no address looked up: the exports as they were', () {
      final rows = [
        for (var i = 0; i < 3; i++) {'ts': 1000.0 + i, 'mac': mac, 'lat': dLat, 'lon': dLon, 'plat': pLat, 'plon': pLon},
      ];
      expect(identical(withAddresses(rows), rows), isTrue);
      expect(buildKml(rows, 't'), isNot(contains('<description>12')));
      expect(buildGpx(rows, 't'), isNot(contains('<wpt')));
      expect((jsonDecode(buildJson(rows, 't')) as Map).containsKey('addresses_source'), isFalse);
    });

    test('the log: a report after the lookup carries the address its spot has; the looked-up one is written again', () async {
      final (client, _) = nominatim((r) => usAnswer(r.url.queryParameters['lat'] == '40.000000' ? '12' : '40'));
      StreetAddress.I = StreetAddress(client: client, wait: (_) async {});
      await StreetAddress.I.lookup(pLat, pLon);
      // (today: the log keeps 90 days)
      final ts = (DateTime.now().millisecondsSinceEpoch ~/ 1000 - 3600).toDouble();
      final d = Drone({'mac': '60:60:1F:00:AD:02', 'last': ts, 'lat': dLat, 'lon': dLon, 'plat': pLat, 'plon': pLon});
      DroneLog.I.addAddressed(d);
      await DroneLog.I.flush();
      final rows = await DroneLog.I.query(ts - 10, ts + 10, mac: '60:60:1F:00:AD:02');
      expect(rows.single['ts'], ts);
      expect(rows.single['paddr'], '12 Example Street, Testville, New Jersey 08000');
      expect(rows.single.containsKey('daddr'), isFalse, reason: 'the drone\'s spot was not looked up');
    });
  });

  group('the buttons', () {
    final items = [
      ('Lock drone', Icons.lock, C.hot, null),
      ('Lock pilot', Icons.person, C.amber, null),
      ('Track off', Icons.route, C.text, null),
      ('Flights', Icons.history, C.sky, null),
      ('Color', Icons.palette, C.accent, null),
      ('Rename', Icons.edit, C.accent, null),
      ('Export', Icons.share, C.sky, null),
      ('Details', Icons.info, C.text, null),
    ];

    Future<List<double>> rowsAt(WidgetTester t, double width, {double scale = 1}) async {
      t.view.physicalSize = Size(width + 40, 900);
      t.view.devicePixelRatio = 1;
      addTearDown(t.view.reset);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: MediaQuery(
            data: MediaQueryData(size: Size(width, 900), textScaler: TextScaler.linear(scale)),
            child: Scaffold(
              body: Align(
                alignment: Alignment.topLeft,
                child: SizedBox(width: width, child: ActionStrip(items)),
              ),
            ),
          ),
        ),
      );
      expect(t.takeException(), isNull, reason: 'nothing overflows');
      final tops = <double>{};
      for (final (l, _, _, _) in items) {
        final f = find.text(l.toUpperCase());
        expect(f, findsOneWidget, reason: l);
        tops.add(t.getRect(f).top.roundToDouble());
        final p = t.renderObject<RenderParagraph>(find.descendant(of: f, matching: find.byType(RichText)).first);
        // whole: as wide as it needs, and on one line unless the text is huge
        expect(p.size.width, greaterThanOrEqualTo(p.getMaxIntrinsicWidth(double.infinity) - 0.5), reason: 'cut short: $l at $width');
        if (scale == 1) expect(p.size.height, lessThan(1.5 * p.getFullHeightForCaret(const TextPosition(offset: 0))), reason: '$l on one line');
      }
      return tops.toList()..sort();
    }

    testWidgets('a phone: two rows of four, every label whole on one line', (t) async {
      expect(await rowsAt(t, 380), hasLength(2));
    });

    testWidgets('a desktop: one row of eight', (t) async {
      expect(await rowsAt(t, 1000), hasLength(1));
    });

    testWidgets('huge text on a phone: more rows, labels wrapped, never cut', (t) async {
      final rows = await rowsAt(t, 380, scale: 3);
      expect(rows.length, greaterThan(2));
    });
  });

  group('the drone card', () {
    late Model m;
    late List<http.Request> asked;

    setUp(() {
      m = Model();
      final st = Settings();
      App.I = App.forTest(m, st, Dashboard(m, st));
      final (client, a) = nominatim((r) => usAnswer(r.url.queryParameters['lat'] == '40.000000' ? '12' : '40'));
      asked = a;
      StreetAddress.I = StreetAddress(client: client, wait: (_) async {});
    });

    testWidgets('a phone: the long name whole, PILOT and DRONE ADDRESS with their buttons, the buttons in two rows; a tap finds it', (t) async {
      t.view.physicalSize = const Size(412 * 3, 1500 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      m.ingestDrone({
        'mac': mac,
        'alias': 'The neighbour\'s big quad over the long field',
        'last': m.now - 1,
        'lat': dLat,
        'lon': dLon,
        'alt': 120,
        'hagl': 40,
        'spd': 6.0,
        'hdg': 90.0,
        'plat': pLat,
        'plon': pLon,
      }, notify: false);
      await t.pumpWidget(RepaintBoundary(key: _frame, child: MaterialApp(debugShowCheckedModeBanner: false, theme: buildTheme(), home: const Scaffold(backgroundColor: C.bg))));
      unawaited(droneCard(t.element(find.byType(Scaffold)), m.drones[mac]!, lockedDrone: false, lockedPilot: false, tracking: true));
      await t.pump();
      await t.pump(const Duration(milliseconds: 500));
      final sheet = find.byType(BottomSheet);
      expect(find.descendant(of: sheet, matching: find.text('PILOT ADDRESS')), findsOneWidget);
      expect(find.descendant(of: sheet, matching: find.text('DRONE ADDRESS')), findsOneWidget);
      expect(find.descendant(of: sheet, matching: find.text('Look up address')), findsNWidgets(2));
      expect(asked, isEmpty, reason: 'nothing looked up until a tap');
      // the buttons: two rows of four at a phone's width
      final tops = {for (final l in ['LOCK DRONE', 'LOCK PILOT', 'TRACK ON', 'FLIGHTS', 'COLOR', 'RENAME', 'EXPORT', 'DETAILS']) t.getRect(find.text(l)).top.round()};
      expect(tops, hasLength(2));
      for (final p in t.renderObjectList<RenderParagraph>(find.descendant(of: sheet, matching: find.byType(RichText)))) {
        expect(p.didExceedMaxLines, isFalse, reason: 'cut short: "${p.text.toPlainText()}"');
      }
      // the pilot's: looked up on the tap, shown with OpenStreetMap's mark
      final pilotRow = find.byWidgetPredicate((w) => w is AddressRow && w.pilot);
      await t.tap(find.descendant(of: pilotRow, matching: find.text('Look up address')));
      await t.pump();
      await t.pump(const Duration(milliseconds: 100));
      expect(asked, hasLength(1));
      expect(find.descendant(of: pilotRow, matching: find.text('12 Example Street, Testville, New Jersey 08000')), findsOneWidget);
      expect(find.descendant(of: pilotRow, matching: find.text('© OPENSTREETMAP')), findsOneWidget);
      await _shot(t, 'drone-card', 3);
      expect(find.descendant(of: find.byWidgetPredicate((w) => w is AddressRow && !w.pilot), matching: find.text('Look up address')), findsOneWidget);
      // and in the log with the report it is for
      await t.runAsync(() async {
        await DroneLog.I.flush();
        final rows = await DroneLog.I.query(m.now - 60, m.now + 60, mac: mac);
        expect(rows.last['paddr'], '12 Example Street, Testville, New Jersey 08000');
      });
      // moved on: the address it had, as where it was, and LOOK UP AGAIN
      m.ingestDrone({'mac': mac, 'last': m.now, 'plat': pLat + 0.001, 'plon': pLon}, notify: true);
      await t.pump(const Duration(milliseconds: 200));
      expect(find.descendant(of: pilotRow, matching: find.text('12 Example Street, Testville, New Jersey 08000')), findsOneWidget);
      expect(find.descendant(of: pilotRow, matching: find.textContaining('Where the pilot was at')), findsOneWidget);
      expect(find.descendant(of: pilotRow, matching: find.text('Look up again')), findsOneWidget);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 6));
    });

    testWidgets("the drone's page: DRONE ADDRESS under its position, PILOT ADDRESS under the pilot's", (t) async {
      t.view.physicalSize = const Size(412 * 3, 2400 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      final onError = FlutterError.onError;
      FlutterError.onError = (d) {
        if (d.library == 'image resource service') return; // no map tiles in a test
        onError?.call(d);
      };
      addTearDown(() => FlutterError.onError = onError);
      App.I.ble = LocalMesh(m, FakeLink(), store: MeshStore.test(null, false));
      m.ingestDrone({'mac': mac, 'alias': 'Field quad', 'last': m.now - 1, 'lat': dLat, 'lon': dLon, 'alt': 120, 'hdg': 200.0, 'plat': pLat, 'plon': pLon}, notify: false);
      await t.pumpWidget(RepaintBoundary(key: _frame, child: MaterialApp(debugShowCheckedModeBanner: false, theme: buildTheme(), home: const DroneDetail(mac: mac))));
      await t.pump();
      await t.pump(const Duration(milliseconds: 300));
      double top(String s) => t.getRect(find.text(s)).top;
      expect(top('POSITION') < top('DRONE ADDRESS') && top('DRONE ADDRESS') < top('PILOT AT') && top('PILOT AT') < top('PILOT ADDRESS'), isTrue);
      final droneRow = find.byWidgetPredicate((w) => w is AddressRow && !w.pilot);
      await t.tap(find.descendant(of: droneRow, matching: find.text('Look up address')));
      await t.pump();
      await t.pump(const Duration(milliseconds: 100));
      expect(find.descendant(of: droneRow, matching: find.text('40 Example Street, Testville, New Jersey 08000')), findsOneWidget);
      expect(asked.single.url.queryParameters['lat'], '40.002000', reason: 'the drone\'s own position');
      await t.runAsync(() => DroneLog.I.flush());
      await _shot(t, 'drone-page', 3);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 6));
    });
  });

  group('which way they go', () {
    Drone at({double? hdg, List<List<double>>? ptrack, double last = 1000}) => Drone({
      'mac': mac,
      'last': last,
      'lat': dLat,
      'lon': dLon,
      'plat': pLat,
      'plon': pLon,
      'hdg': ?hdg,
      'ptrack': ?ptrack,
    });

    test('a drone: the heading its Remote ID sent; none when it sent none', () {
      expect(droneHeading(at(hdg: 90)), 90);
      expect(droneHeading(at(hdg: 360)), 0);
      expect(droneHeading(at()), isNull);
      expect(droneHeading(at(hdg: 361)), isNull, reason: 'Remote ID\'s unknown');
    });

    test('a pilot: the way they walked, only while walking', () {
      // 11 m north in 5 s, the last step 2 s before the drone's last report
      final north = pilotCourse(at(ptrack: [[993, pLat, pLon], [998, pLat + 0.0001, pLon]]))!;
      expect(north < 1 || north > 359, isTrue, reason: '$north');
      final east = pilotCourse(at(ptrack: [[993, pLat, pLon], [998, pLat, pLon + 0.00013]]))!;
      expect(east, closeTo(90, 1));
      expect(pilotCourse(at(ptrack: [[993, pLat, pLon], [998, pLat + 0.00002, pLon]])), isNull, reason: '2 m: standing');
      expect(pilotCourse(at(ptrack: [[900, pLat, pLon], [930, pLat + 0.0001, pLon]])), isNull, reason: 'stopped a minute ago');
      expect(pilotCourse(at(ptrack: [[pLat, pLon], [pLat + 0.0001, pLon]])), isNull, reason: 'no times');
    });

    testWidgets('on the map: the drone\'s cone solid in its colour, its walking pilot\'s an outline in theirs', (t) async {
      final m = Model();
      final st = Settings();
      App.I = App.forTest(m, st, Dashboard(m, st));
      final now = m.now;
      m.ingestDrone({
        'mac': mac,
        'last': now - 1,
        'lat': dLat,
        'lon': dLon,
        'hdg': 90.0,
        'plat': pLat + 0.0001,
        'plon': pLon,
        'ptrack': [
          [now - 6, pLat, pLon],
          [now - 2, pLat + 0.0001, pLon],
        ],
      }, notify: false);
      await t.pumpWidget(
        RepaintBoundary(
          key: _frame,
          child: MaterialApp(
            debugShowCheckedModeBanner: false,
            theme: buildTheme(),
            home: Container(
              color: C.bg,
              width: 412,
              height: 700,
              child: FlutterMap(options: const MapOptions(initialCenter: LatLng(40.001, -74.0005), initialZoom: 17), children: const [LiveDroneOverlay()]),
            ),
          ),
        ),
      );
      await t.pump(const Duration(milliseconds: 100));
      await _shot(t, 'drone-cones', 3);
      final cones = [for (final w in t.widgetList<CustomPaint>(find.byWidgetPredicate((w) => w is CustomPaint && w.painter is HeadingCone))) w.painter! as HeadingCone];
      final d = m.drones[mac]!;
      final drone = cones.where((c) => c.solid).single, pilot = cones.where((c) => !c.solid).single;
      expect((drone.deg, drone.color), (90.0, droneColor(d, live: true)));
      expect(pilot.deg < 1 || pilot.deg > 359, isTrue, reason: 'walking north: ${pilot.deg}');
      expect(pilot.color, pilotColor(d));
      await t.pumpWidget(const SizedBox());

      // a drone with no heading, its pilot standing: no cones
      m.drones.clear();
      m.ingestDrone({'mac': mac, 'last': now - 1, 'lat': dLat, 'lon': dLon, 'plat': pLat, 'plon': pLon}, notify: false);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: SizedBox(
            width: 412,
            height: 700,
            child: FlutterMap(options: const MapOptions(initialCenter: LatLng(40.001, -74.0005), initialZoom: 16), children: const [LiveDroneOverlay()]),
          ),
        ),
      );
      await t.pump(const Duration(milliseconds: 100));
      expect(find.byWidgetPredicate((w) => w is CustomPaint && w.painter is HeadingCone), findsNothing);
      await t.pumpWidget(const SizedBox());
    });
  });
}
