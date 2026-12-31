import 'dart:typed_data';
import 'package:ouispy_mesh/views/aircraft_page.dart';
import 'package:ouispy_mesh/views/map_view.dart' show MapView;
import 'package:ouispy_mesh/views/pluto_direct.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart' show Model;
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart' show App;
import 'package:ouispy_mesh/views/adsb_module.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/pluto_air.dart';
import 'package:ouispy_mesh/views/air_map.dart';
import 'package:ouispy_mesh/views/traffic_roster.dart';
import 'package:ouispy_mesh/theme.dart';

Uint8List packet(String s) => Uint8List.fromList([
  for (int i = 0; i < s.length; i += 2)
    int.parse(s.substring(i, i + 2), radix: 16),
]);

void main() {
  testWidgets(
    'Both main map traffic buttons are hit-testable and independent',
    (t) async {
      t.view.devicePixelRatio = 1;
      t.view.physicalSize = const Size(320, 620);
      addTearDown(t.view.reset);
      final model = Model(), settings = Settings();
      App.I = App.forTest(model, settings, Dashboard(model, settings));
      final a = AirFeed.I, b = AirFeed.sea;
      for (final f in [a, b]) {
        f.show = true;
        f.connected = true;
      }
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: const Scaffold(body: MapView()),
        ),
      );
      await t.pump(const Duration(milliseconds: 200));
      for (final k in ['map-adsb', 'map-ais']) {
        final button = find.byKey(ValueKey(k)).hitTestable();
        expect(button, findsOneWidget);
        await t.tap(button);
        await t.pump();
        expect(a.show, isFalse);
        expect(b.show, k == 'map-adsb');
      }
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 2));
      a.end();
      b.end();
    },
  );
  test(
    'Internet-only selection blocks USB auto-start while the radio is free for SDR',
    () {
      final src = TrafficSource(AirFeed())
        ..enabled = true
        ..webOnly = true;
      src.pending = true;
      src.usbChanged(true, android: true);
      expect(PlutoRx.shared.active, isFalse);
      expect(src.webOnly, isTrue);
      src.dispose();
    },
  );
  for (final sea in [true, false]) {
    test(
      'Tracks follow ${sea ? "AIS" : "ADS-B"} reports, filters and gaps',
      () {
        final f = AirFeed(marine: sea)..show = true;
        final id = sea ? '123456789' : '40621D';
        void report(int ms, double x, {bool network = true}) {
          final t = AirTraffic();
          t.contacts[id] = AirContact(id)
            ..latitude = 39
            ..longitude = x
            ..seen = ms
            ..positionAt = ms;
          f.publish(t, ms, network: network);
        }

        report(100, 2);
        expect(f.lines, isEmpty);
        report(2100, 2.01);
        expect(f.lines.single.points, hasLength(2));
        report(4100, 2.01);
        expect(f.lines.single.points, hasLength(2));
        if (!sea) {
          f.publish(AirTraffic(), 6100, network: true);
          expect(f.lines.single.points, hasLength(2));
        }
        f.trails = false;
        expect(f.lines, isEmpty);
        f.trails = true;
        f.flaggedOnly = true;
        expect(f.lines, isEmpty);
        f.flaggedOnly = false;
        f.show = false;
        expect(f.lines, isEmpty);
        f.show = true;
        report(4100 + f.lifetime, 2.02);
        expect(f.lines, isEmpty);
        report(6200 + f.lifetime, 2.04);
        expect(f.lines.single.points, hasLength(2));
        if (!sea) {
          report(50, 1.5, network: false);
          expect(f.lines, isEmpty);
        }
        f.end();
        expect(f.lines, isEmpty);
      },
    );
  }

  test('Registry matches only the requested aircraft address', () {
    const body =
        '{"response":{"aircraft":{"mode_s":"40621D","registration":"G-STBC","type":"777"}}}';
    expect(aircraftRecord('40621D', body)['Registration'], 'G-STBC');
    expect(() => aircraftRecord('AABBCC', body), throwsFormatException);
  });
  testWidgets(
    'Pluto attachment starts ADS-B without web and SDR returns to it',
    (t) async {
      final rx = PlutoRx.shared;
      final feed = AirFeed.I;
      final src = TrafficSource.air;
      expect(src.enabled, isFalse);
      src.usbChanged(true, android: true);
      expect(rx.connecting, isTrue);
      expect(rx.aircraft, isTrue);
      expect(feed.show, isTrue);
      rx.changeMode(false);
      src.usbChanged(true, android: true);
      expect(rx.aircraft, isFalse);
      rx.leavePanel();
      expect(rx.autoAircraft, isTrue);
      src.usbChanged(false, android: true);
      expect(rx.active, isFalse);
      expect(rx.autoAircraft, isFalse);
      await t.pump();
      rx.changeMode(false);
      feed.show = false;
    },
  );
  testWidgets(
    'Leaving a tuned spectrum resumes automatic aircraft mode unless stopped',
    (t) async {
      final rx = PlutoRx(null)
        ..autoAircraft = true
        ..connecting = true;
      rx.leavePanel();
      await t.pump();
      expect(rx.aircraft, isTrue);
      rx.disconnect();
      expect(rx.active, isFalse);
      expect(rx.autoAircraft, isFalse);
      rx.mhz.dispose();
    },
  );

  test(
    'Airborne GNSS fixes and single-frame updates need a trusted recent reference',
    () {
      final a = AirTraffic();
      final odd = packet('8D40621D58C386435CC412692AD6')..[4] = 20 << 3;
      final even = packet('8D40621D58C382D690C8AC2863A7')..[4] = 20 << 3;
      a.ingest(odd, 100);
      final p = a.contacts.values.single;
      expect(p.latitude, isNull);
      a.ingest(even, 500);
      expect(p.latitude, closeTo(52.2572, .0001));
      expect(p.altitude, (0xc38 / .3048).round());
      a.ingest(even, 12000);
      expect(p.positionAt, 12000);
      expect(p.longitude, closeTo(3.91937, .0001));
      final jump = Uint8List.fromList(even)..[7] ^= 64;
      a.ingest(jump, 12500);
      expect(p.positionAt, 12000);
      a.ingest(even, 43000);
      expect(p.positionAt, 12000);
    },
  );
  testWidgets(
    'Phone opens the selected decoded flight at its actual map position',
    (t) async {
      t.view.devicePixelRatio = 1;
      t.view.physicalSize = const Size(320, 620);
      addTearDown(t.view.reset);
      final model = Model(), settings = Settings();
      App.I = App.forTest(model, settings, Dashboard(model, settings));
      final f = AirFeed.I;
      addTearDown(() {
        f.end();
        f.show = false;
      });
      final air = AirTraffic();
      air.ingest(packet('8D40621D58C386435CC412692AD6'), 100);
      f.publish(air, 100);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: const Scaffold(body: AdsbModule()),
        ),
      );
      expect(find.text('0 with position'), findsOneWidget);
      air.ingest(packet('8D40621D58C382D690C8AC2863A7'), 650);
      f.publish(air, 650);
      await t.pump();
      expect(find.text('1 with position'), findsOneWidget);
      await t.tap(find.byTooltip('Show 40621D on map'));
      await t.pump();
      await t.pump(const Duration(milliseconds: 100));
      final center = t
          .widget<FlutterMap>(find.byType(FlutterMap))
          .mapController!
          .camera
          .center;
      expect(center.latitude, closeTo(52.2572, .0001));
      expect(center.longitude, closeTo(3.91937, .0001));
      expect(
        find.byKey(const ValueKey('traffic-ADS-B-40621D')),
        findsOneWidget,
      );
      f.autoLookup = false;
      addTearDown(() => f.autoLookup = true);
      await t.tap(find.byKey(const ValueKey('traffic-ADS-B-40621D')));
      await t.pump();
      await t.pump(const Duration(milliseconds: 400));
      expect(find.text('ADS-B · 40621D'), findsOneWidget);
      expect(find.text('38000 ft'), findsOneWidget);
      expect(find.text('Look up aircraft'), findsOneWidget);
      expect(find.text('Photos and history on Planespotters'), findsOneWidget);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 2));
    },
  );
  for (final sea in [false, true]) {
    testWidgets('Compact ${sea ? "AIS" : "ADS-B"} at 320px with live updates', (
      t,
    ) async {
      t.view.devicePixelRatio = 1;
      t.view.physicalSize = const Size(320, 520);
      addTearDown(t.view.reset);
      final feed = AirFeed(marine: sea)..connected = true;
      final rows = feed.traffic.contacts;
      for (var i = 0; i < 60; i++) {
        rows['A$i'] = AirContact('A$i')
          ..callsign = sea ? 'NORTHERN SEA EXPLORER $i' : 'UAL$i'
          ..latitude = i == 1 ? null : 52
          ..longitude = 4
          ..speed = 215
          ..track = 312
          ..altitude = 35000;
      }
      String? located;
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          home: Scaffold(
            body: TrafficRoster(feed, locate: (p) => located = p.icao),
          ),
        ),
      );
      final first = find.byKey(const ValueKey('A0'));
      expect(t.getSize(first).height, inInclusiveRange(48, 60));
      expect(find.byKey(const ValueKey('A7')).hitTestable(), findsOneWidget);
      expect(find.byKey(const ValueKey('A50')), findsNothing);
      expect(find.byTooltip('Waiting for position'), findsOneWidget);
      await t.tap(find.byTooltip('Show ${rows['A0']!.label} on map'));
      expect(located, 'A0');
      await t.tap(first);
      await t.pump();
      expect(find.text('Flag'), findsOneWidget);
      final row = rows.remove('A0')!;
      rows['A0'] = row;
      feed.save();
      await t.pump();
      expect(t.getTopLeft(first).dy, lessThan(50));
      await t.tap(find.text('Flag'));
      await t.pump();
      expect(feed.watched, contains('A0'));
      expect(t.takeException(), isNull);
    });
  }
}
