// What the keys of a car's screen do, in the whole app (car_harness.dart) with a made-up town: the map's
// switches, the alerts over a page, the search, car mode off and on, and the Recon unplugged and plugged
// in again in the middle of a drive.
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart' show MethodChannel;
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/auto/auto_finger.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/car_mode.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/net_finder.dart';
import 'package:ouispy_mesh/data/updater.dart' show Updater;
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/alerts_view.dart';
import 'package:ouispy_mesh/views/car_view.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/freedriver_view.dart';
import 'package:ouispy_mesh/views/search_view.dart';
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';

import 'car_board.dart';
import 'car_harness.dart';
import 'car_town.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest(
    'what a driver touches does what it says',
    drive: (r) async {
      final w = Wardrive.I, pr = WdMapPrefs.I;
      Future<void> touch(Finder f) async {
        await r.t.tap(f.hitTestable().first);
        await r.settle(4);
      }

      Finder layer(String word) => find.descendant(of: find.byType(CarLayers), matching: find.text(word));
      // whose pictures the map shows, as it says along its foot
      String credit() => (r.t.widget(find.descendant(of: find.byType(WdCarMap), matching: find.textContaining('Esri')).first) as Text).textSpan!.toPlainText();

      await r.each({
        // ---- the map's switches, in the place of the detections
        'LAYERS': () async {
          expect(find.byType(CarDet), findsWidgets);
          await touch(r.key('car-layers'));
          expect(find.byType(CarLayers), findsOneWidget);
          expect(find.byType(CarDet), findsNothing);
          for (final (word, now) in <(String, bool Function())>[
            ('NAMES', () => pr.labels),
            ('WI-FI', () => pr.wifi),
            ('OPEN', () => pr.open),
            ('BLE', () => pr.ble),
            ('OTHER', () => pr.other),
            ('DETECTIONS', () => pr.dets),
          ]) {
            final was = now();
            await touch(layer(word));
            expect(now(), !was, reason: word);
            await touch(layer(word));
            expect(now(), was, reason: '$word and back');
          }
          final track = pr.track;
          for (var i = 1; i <= WdMapPrefs.trackWords.length; i++) {
            await touch(layer('TRACK'));
            expect(pr.track, (track + i) % WdMapPrefs.trackWords.length);
          }
          final all = pr.allWd;
          await touch(layer(all ? 'ALL' : 'SESSION'));
          expect(pr.allWd, !all);
          await touch(layer(all ? 'SESSION' : 'ALL'));
          expect(pr.allWd, all);
          // the map's look, kept for the whole app
          final before = credit(), style = r.s.tileLayer;
          await touch(layer('MAP STYLE'));
          await touch(layer('Dark'));
          expect(r.s.tileLayer, 'esri-dark');
          expect(credit(), isNot(before));
          expect(layer('MAP STYLE'), findsOneWidget, reason: 'the switches again');
          await touch(layer('MAP STYLE'));
          await touch(r.key('car-layers-back'));
          expect(layer('NAMES'), findsOneWidget);
          r.s.tileLayer = style;
          // back: the detections, and not out of the app
          await r.t.binding.handlePopRoute();
          await r.settle(3);
          expect(find.byType(CarLayers), findsNothing);
          expect(find.byType(CarDet), findsWidgets);
          // opened, then MENU: shut when the drive page is back
          await touch(r.key('car-layers'));
          await touch(r.key('car-menu'));
          await r.t.binding.handlePopRoute();
          await r.settle(3);
          expect(find.byType(CarDet).hitTestable(), findsWidgets);
        },

        // ---- FREEDRIVER's key: a tap switches its check, held it opens the networks, the check as it was; on a car's
        // own screen, which tells of taps alone, HOLD and then a tap
        'FREEDRIVER': () async {
          final f = NetFinder.I;
          Finder car() => layer('FREEDRIVER').hitTestable();
          void asItWas(String why) {
            expect(f.on, isTrue, reason: why);
            expect(r.wire.sent.where(RegExp('^net (on|off|one)').hasMatch), isEmpty, reason: why);
          }

          await r.t.runAsync(() async => boardNets());
          await touch(r.key('car-layers'));
          expect((f.canCheck, f.on), (true, true));
          r.wire.sent.clear();
          await r.t.longPress(car());
          await r.settle(6);
          expect(find.byType(FreedriverView), findsOneWidget);
          asItWas('held: not switched');
          await r.back();
          await r.gone();
          expect(find.byType(FreedriverView), findsNothing);
          expect(find.byType(CarLayers), findsOneWidget, reason: 'and back to the switches');
          expect(r.key('car-hold'), findsNothing, reason: 'a radio has fingers of its own');
          await touch(layer('FREEDRIVER'));
          expect(r.wire.sent, contains('net off'), reason: 'a tap is the switch');
          await r.t.runAsync(() async => boardNets());

          CarScreen.I.casts(true);
          addTearDown(() => CarScreen.I.casts(false));
          await r.settle(4);
          for (final z in carScreens) {
            r.t.view.physicalSize = z;
            await r.settle(3);
            for (final w in r.wrong()) {
              r.bad.add('layers with HOLD $z: $w');
            }
            await r.picture('layers-hold-${z.width.round()}x${z.height.round()}');
          }
          r.t.view.physicalSize = carScreens.first;
          await r.settle(3);
          r.wire.sent.clear();
          Future<void> finger(Finder at) async {
            final p = r.t.getCenter(at.hitTestable());
            AutoFinger.I.take('click', [p.dx, p.dy]);
            await r.t.pump(const Duration(milliseconds: 700)); // (as long as a held one is down)
            await r.settle(4);
          }

          final hold = r.key('car-hold');
          await finger(hold);
          expect(AutoFinger.I.holds.value, isTrue);
          await finger(hold);
          expect(AutoFinger.I.holds.value, isFalse, reason: 'pressed again: not the next one after all');
          await finger(hold);
          await finger(car());
          expect(AutoFinger.I.holds.value, isFalse, reason: 'one tap, and it is over');
          expect(find.byType(FreedriverView), findsOneWidget);
          asItWas('HOLD and a tap: not switched');
          CarScreen.I.casts(false);
          await r.settle(3);
          await r.back();
          await r.gone();
          await r.t.binding.handlePopRoute(); // (the switches too)
          await r.settle(3);
          expect(find.byType(CarDet).hitTestable(), findsWidgets);
        },

        // ---- the cable out in the middle of a drive, and in again: one drive, nothing to press
        'UNPLUGGED': () async {
          final run = w.current!, n = w.devices.length;
          expect(w.running, isTrue);
          for (var i = 0; i < 4; i++) {
            r.m.conn('usb').link = Link.off;
            Board.I.detach();
            App.I.usb = null;
            r.m.changed();
            await r.settle(12);
            expect(find.text('RECON'), findsNothing, reason: 'it says so');
            expect(identical(w.current, run), isTrue, reason: 'the drive goes on');
            await r.plugIn();
            expect(find.text('RECON'), findsOneWidget);
            expect(identical(w.current, run), isTrue);
          }
          w.ingest({'t': 'ble', 'mac': '02:10:00:00:AB:01', 'rssi': -60});
          expect(w.devices.length, n + 1);
          expect(r.key('car-stop').hitTestable(), findsOneWidget);
        },
      });
    },
    (r) async {
      Finder strip() => r.key('car-alert').hitTestable(at: Alignment.centerLeft);
      await r.each({
        // ---- an alert over a page: a few seconds, opened or taken away, and the count goes with it
        'ALERT': () async {
          await r.open('FEED');
          await r.settle(110);
          expect(strip(), findsNothing);
          final n = r.m.alertsUnacked;
          boardAlert(r.m);
          await r.settle(4);
          expect(strip(), findsOneWidget);
          expect(r.m.alertsUnacked, n + 1);
          await r.settle(110);
          expect(strip(), findsNothing, reason: 'gone by itself');
          expect(r.m.alertsUnacked, n + 1, reason: 'and still counted');
          boardAlert(r.m);
          await r.settle(4);
          await r.tap(r.key('car-alert-off'));
          expect(strip(), findsNothing);
          expect(r.m.alertsUnacked, n + 1);
          boardAlert(r.m);
          await r.settle(4);
          await r.t.tap(strip());
          await r.settle();
          expect(find.byType(DeviceDetail).hitTestable(), findsOneWidget);
          expect(r.m.alertsUnacked, n + 1);
          await r.back();
          // the page that lists them shows none over it
          await r.open('ALERTS');
          boardAlert(r.m);
          await r.settle(4);
          expect(find.byType(AlertsView).hitTestable(), findsWidgets);
          expect(strip(), findsNothing);
          await r.back();
        },

        // ---- the search from any page, and back to it
        'SEARCH': () async {
          await r.open('PCAP');
          await r.tap(r.key('car-search'));
          final box = r.on(find.byType(TextField));
          expect(box, findsOneWidget);
          await r.t.enterText(box, 'axon');
          await r.settle();
          await r.words(RegExp('^EVERYTHING'));
          expect(r.on(find.descendant(of: find.byType(SearchResults), matching: find.textContaining('Axon', findRichText: true))), findsWidgets);
        },

        // ---- driven past open networks with a drone about: no name plate on the map lies on another
        'DRIVEBY': () async {
          final w = Wardrive.I, t0 = DateTime.now().millisecondsSinceEpoch / 1000;
          await r.open('DRIVE');
          boardNets();
          final mesh = App.I.usb!;
          await r.t.runAsync(mesh.start); // (its lines heard, as from the cable)
          r.wire.say('TLM {"v":1,"id":"$townRecon","role":"solo","mode":"scan","mesh":0,"ch":4,"n":0,"kind":"reconblue","nodes":[]}');
          await r.settle();
          final seen = <String>{};
          for (var i = 0; i < 45; i++) {
            final a = i / 6.0;
            final (la, lo) = townAt(0, -120 + i * 6.0);
            final (da, dO) = townAt(40 + 90 * math.sin(a), 60 + 70 * math.cos(a));
            final (pa, po) = townAt(80, 20);
            w.gotFixAt(WdFix(la, lo, 3, 6, 0), t0 + i);
            r.wire.say(
              'RID ${jsonEncode({'mac': '02:60:1f:aa:bb:cc', 'node': townRecon, 'rssi': -71, 'src': 'wifi', 'id': '1581F0000000000000', 'idt': 1, 'uat': 2, 'op': '', 'desc': '', 'lat': da, 'lon': dO, 'alt': 360, 'altb': 358, 'hagl': 60, 'spd': 6.2, 'vspd': 0.2, 'hdg': 90, 'st': 2, 'plat': pa, 'plon': po, 'palt': 300, 'ploc': 0})}',
            );
            // (its beacon is a Wi-Fi find of the wardriver's like any other)
            w.ingest({'t': 'wifi', 'mac': '02:60:1F:AA:BB:CC', 'ssid': 'RID-1581F0000000000000', 'ch': 6, 'rssi': -71 - (i - 20).abs(), 'sec': 'open'}, ts: t0 + i);
            await r.settle(3);
            seen.addAll([for (final e in find.descendant(of: find.byType(WdCarMap), matching: find.byType(Text)).evaluate()) (e.widget as Text).data ?? '']);
            r.bad.addAll([for (final p in r.plates()) 'DRIVEBY, second $i: $p']);
          }
          // (the drone, its pilot, a network and a device were on it together; which network has the room
          // goes by what else is about)
          for (final w in const ['1581F', 'PILOT', 'Public Library|Corner Cafe', 'Axon|WatchGuard|AirTag']) {
            expect(seen.where(RegExp('^($w)').hasMatch), isNotEmpty, reason: '$w was on the map, of $seen');
          }
          await r.look('driveby', cut: {'1581F'}); // (an ID as long as that goes on in a second line)
          await r.t.runAsync(mesh.stop);
          await r.plugIn();
        },

        // ---- the older way of drawing, by hand: what waits is written, then Android's side is told (it starts the app
        // anew); the row is there only where there is a choice
        'DRAWING': () async {
          const ch = MethodChannel('ouispy/perm');
          final said = <String>[];
          r.t.binding.defaultBinaryMessenger.setMockMethodCallHandler(ch, (c) async {
            if (c.method == 'simpleDrawing') said.add('${c.arguments}');
            return null;
          });
          Updater.beforeRestart = () async => said.add('written');
          addTearDown(() {
            Updater.beforeRestart = null;
            r.t.binding.defaultBinaryMessenger.setMockMethodCallHandler(ch, null);
          });
          final word = find.text('Simple drawing', skipOffstage: false);
          await r.open('SETTINGS');
          await r.to(word);
          await r.look('drawing');
          await r.tap(find.descendant(of: find.ancestor(of: word, matching: find.byType(Row)).first, matching: find.byType(Switch, skipOffstage: false)));
          await r.settle(4);
          expect(said, ['written', 'true']);
          expect((r.t.widget(find.descendant(of: find.ancestor(of: word, matching: find.byType(Row)).first, matching: find.byType(Switch, skipOffstage: false))) as Switch).value, isTrue);
          final was = CarScreen.I.facts;
          addTearDown(() => CarScreen.I.facts = was);
          CarScreen.I.facts = const CarFacts(battery: false, wide: true, says: 'Android 9, 1024 x 600, arm64-v8a');
          await r.home();
          await r.open('SETTINGS');
          expect(find.text('Car mode', skipOffstage: false), findsOneWidget);
          expect(word, findsNothing);
          CarScreen.I.facts = was;
        },

        // ---- car mode off in Settings: the app as it is anywhere; the Recon is told, and on again
        'CARMODE': () async {
          Future<void> flip() async {
            final word = find.text('Car mode', skipOffstage: false);
            await r.to(word);
            await r.tap(find.descendant(of: find.ancestor(of: word, matching: find.byType(Row)).first, matching: find.byType(Switch, skipOffstage: false)));
          }

          Board.onCarMode = (on) => followReconCarMode(r.s, on, id: 'AC5E01'); // (as the app's start has it)
          addTearDown(() => Board.onCarMode = null);
          await r.open('SETTINGS');
          r.wire.sent.clear();
          await flip();
          expect(CarScreen.I.on, isFalse);
          expect(r.s.carMode, isFalse);
          expect(find.byType(CarDrive), findsNothing);
          expect(find.byType(SettingsView).hitTestable(), findsOneWidget, reason: 'still where it was switched');
          expect(r.wire.sent, contains('carmode off'));
          Board.I.feed('OK carmode off');
          await r.settle(40);
          expect(CarScreen.I.on, isFalse);
          // on at the Recon: its word is enough
          Board.I.feed('OK carmode on');
          await r.settle();
          expect(CarScreen.I.on, isTrue);
          expect(r.s.carMode, isTrue);
          expect(find.byType(CarDrive, skipOffstage: false), findsOneWidget);
          Board.I.feed('OK carmode off');
          await r.settle();
          expect(CarScreen.I.on, isFalse);
          // on in the app again, from the phone's own layout: the Recon is told, and the drive page is there
          await r.push(const SettingsView());
          r.wire.sent.clear();
          await flip();
          expect(CarScreen.I.on, isTrue);
          expect(r.wire.sent, contains('carmode on'));
          await r.home();
          await r.menu();
          expect(find.descendant(of: find.byType(CarMenu), matching: find.text('MAP')).hitTestable(), findsOneWidget);
        },
      });
    },
  );
}
