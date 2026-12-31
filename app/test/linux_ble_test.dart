// The Linux app links to boards over Bluetooth through BlueZ (lib/data/bluez.dart), and keeps the
// Mac app's rules (bleByPick): off at launch, a link only when asked, a lost link let go, never
// taken back by itself. These run the app's own code (BleLink, the board scan, MtRadio) against
// a BlueZ on a private D-Bus (fake_bluez.dart) laid out as bluetoothd has it: the adapter, a Recon
// that pairs by its PIN through the app's agent, its Nordic UART console, a Meshtastic radio.
// Nothing here reaches the phones' plugin, a real adapter or a real board.
import 'dart:async';
import 'dart:convert';

import 'package:dbus/dbus.dart';
import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_io.dart';
import 'package:ouispy_mesh/data/ble_link.dart';
import 'package:ouispy_mesh/data/bluez.dart';
import 'package:ouispy_mesh/data/meshtastic_ble.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/views/pin_box.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'fake_bluez.dart';

const _recon = 'AA:BB:CC:00:00:01', _reconName = 'OUI-SPY Recon 49709C';

/// The phones' plugin (reactive_ble_mobile): Linux must never call it.
const _reactiveChannels = [
  'flutter_reactive_ble_method',
  'flutter_reactive_ble_scan',
  'flutter_reactive_ble_status',
  'flutter_reactive_ble_connected_device',
  'flutter_reactive_ble_char_update',
];

/// [ok] comes true within [limit] (checked every 20 ms).
Future<void> _until(FutureOr<bool> Function() ok, {Duration limit = const Duration(seconds: 10), String what = ''}) async {
  final end = DateTime.now().add(limit);
  while (!await ok()) {
    if (DateTime.now().isAfter(end)) fail('not in ${limit.inSeconds} s: $what');
    await Future<void>.delayed(const Duration(milliseconds: 20));
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('BlueZ', () {
    late FakeBluez bz;
    late BluezIo io;
    final plugin = <String>[];
    final asked = <BlePinAsk>[];
    int? typing; // what the person types into the PIN box (null: Cancel)

    void onAsk() {
      final a = blePinAsk.value;
      if (a == null || a.answered || asked.contains(a)) return;
      asked.add(a);
      // the person reads the board's screen and types it, a moment later
      Timer(const Duration(milliseconds: 40), () => a.answer(typing));
    }

    setUp(() async {
      debugDefaultTargetPlatformOverride = TargetPlatform.linux;
      plugin.clear();
      for (final ch in _reactiveChannels) {
        TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(MethodChannel(ch), (c) async {
          plugin.add('$ch ${c.method}');
          return null;
        });
      }
      bz = await FakeBluez.start();
      io = BluezIo(bus: bz.connect);
      BleIo.debugIo = io;
      typing = 123456;
      asked.clear();
      blePinAsk.addListener(onAsk);
    });

    tearDown(() async {
      debugDefaultTargetPlatformOverride = null;
      blePinAsk.removeListener(onAsk);
      BleIo.debugIo = null;
      await io.close();
      await bz.close();
      expect(plugin, isEmpty, reason: "Linux never reaches the phones' Bluetooth plugin");
    });

    test('Linux has Bluetooth, through BlueZ: the adapter on, off, missing, and bluetoothd stopping and coming back', () async {
      expect(bleHere, isTrue);
      expect(bleByPick, isTrue, reason: 'the Mac app\'s rules');
      expect(await bleStatus(), BleStatus.ready);
      await bz.adapter.power(false);
      await _until(() async => await bleStatus() == BleStatus.poweredOff, what: 'powered off');
      await bz.adapter.power(true);
      await _until(() async => await bleStatus() == BleStatus.ready, what: 'powered on');
      // bluetoothd stops: no Bluetooth; it starts again: back by itself
      final seen = <BleStatus>[];
      final sub = BleIo.I.statusStream.listen(seen.add);
      await bz.stop();
      await _until(() => seen.contains(BleStatus.unsupported), what: 'bluetoothd gone');
      await bz.run();
      await _until(() => seen.last == BleStatus.ready, what: 'bluetoothd back');
      await sub.cancel();
      // bluetoothd with no adapter
      await bz.stop();
      await bz.run(adapterless: true);
      await _until(() async => await bleStatus() == BleStatus.unsupported, what: 'no adapter');
    });

    test('the Settings scan lists the boards (a Recon, the OUI SPY build), strongest first, and nothing else', () async {
      bz.addBoard(_recon, _reconName, rssi: -48);
      bz.addBoard('AA:BB:CC:00:00:02', 'OUI-SPY 1A2B3C', rssi: -70);
      bz.addBoard('AA:BB:CC:00:00:03', 'Pixel 9', uuids: ['0000180f-0000-1000-8000-00805f9b34fb'], rssi: -40);
      final found = await scanBoards(wait: const Duration(milliseconds: 600));
      expect([for (final b in found) (b.id, b.name, b.rssi)], [(_recon, _reconName, -48), ('AA:BB:CC:00:00:02', 'OUI-SPY 1A2B3C', -70)]);
      expect(bz.calls, containsAllInOrder(['SetDiscoveryFilter', 'StartDiscovery', 'StopDiscovery']), reason: 'discovery stops with the scan');
      expect(bz.adapter.filter['Transport'], const DBusString('le'));
      expect(bz.adapter.discovering, isFalse);
      // a listen for the console service (a Recon's reconnect): the boards that advertise it
      final heard = <String>{};
      final sub = BleIo.I.scanForDevices(withServices: [nusService]).listen((d) => heard.add(d.id));
      await Future<void>.delayed(const Duration(milliseconds: 400));
      await sub.cancel();
      expect(heard, {_recon, 'AA:BB:CC:00:00:02'});
      // heard by a discovery under way before the scan began (the desktop's own): listed too
      final quiet = bz.addBoard('AA:BB:CC:00:00:04', 'OUI-SPY Recon 77AA01', rssi: -60);
      await quiet.advertise();
      quiet.inRange = false; // advertises no more while this scan runs
      await Future<void>.delayed(const Duration(milliseconds: 100));
      final again = await scanBoards(wait: const Duration(milliseconds: 400));
      expect(again.map((b) => b.id), contains('AA:BB:CC:00:00:04'));
    });

    test('Linux links to the board picked: paired with the PIN typed into the app, its console up both ways, let go when stopped', () async {
      final d = bz.addBoard(_recon, _reconName, pin: 482913);
      typing = 482913;
      final pick = (await scanBoards(wait: const Duration(milliseconds: 500))).single;
      final link = BleLink(pick.id, pick.name);
      final lines = <String>[];
      link.lines.listen(lines.add);
      var lost = 0;
      link.onLost = () => lost++;
      expect(await link.start(), isTrue);
      expect(link.open, isTrue);
      // the app's own agent, the pairing asked for by the app (the Recon's PIN in its box)
      expect(bz.agentCapability, 'KeyboardDisplay');
      expect(asked.map((a) => (a.id, a.name, a.passkey)), [(_recon, _reconName, null)]);
      expect(asked.single.hint, "Type the 6-digit PIN shown on the Recon's screen, or your own if you set one");
      expect(d.paired, isTrue);
      expect(bz.calls, containsAllInOrder(['RegisterAgent', 'Pair $_recon', 'StartNotify 6e400003-b5a3-f393-e0a9-e50e24dcca9e']));
      expect(bz.calls, isNot(contains('Connect $_recon')), reason: 'the pairing made the link');
      expect(blePinAsk.value, isNull, reason: 'the box goes once answered');
      // its first words, status, answered at once: the link is up on that line
      expect(d.lines.first, 'status');
      expect(d.writes.first.$2, 'request');
      await _until(() => lines.contains('[STATUS] mode=DETECTOR ble=1 up=42'), what: 'the status line');
      // a line out: whole in one unanswered write (the MTU BlueZ agreed, 247: a line never goes in
      // pieces that another line's could fall between), a longer one in pieces of 244
      await link.send('blepin show and then some more words');
      await _until(() => d.lines.contains('blepin show and then some more words'), what: 'the line out');
      expect(d.writes.last.$1, utf8.encode('blepin show and then some more words\n'));
      expect(d.writes.last.$2, 'command');
      final big = 'mcp ${'x' * 300}';
      await link.send(big);
      await _until(() => d.lines.contains(big), what: 'the long line out');
      expect([for (final w in d.writes.reversed.take(2)) w.$1.length], [61, 244]);
      // a long line back in pieces, whole again
      final long = 'DEV ${'ab' * 150}';
      for (final part in [for (var i = 0; i < long.length; i += 180) long.substring(i, i + 180 > long.length ? long.length : i + 180)]) {
        await d.notify(utf8.encode(part));
      }
      await d.notify(utf8.encode('\n'));
      await _until(() => lines.contains(long), what: 'the long line');
      // switched off: the link is let go (the Recon's one slot free for the phone)
      await link.stop();
      await _until(() => !d.connected, what: 'let go');
      expect(bz.calls, contains('Disconnect $_recon'));
      expect(lost, 0);
    });

    test('a board paired before only connects: no PIN asked', () async {
      final d = bz.addBoard(_recon, _reconName, paired: true);
      final link = BleLink(_recon, _reconName);
      expect(await link.start(), isTrue);
      expect(asked, isEmpty);
      expect(bz.calls, contains('Connect $_recon'));
      expect(bz.calls, isNot(contains('Pair $_recon')));
      expect(d.lines.first, 'status');
      await link.stop();
    });

    test('lines sent at once over a 20-byte link reach the board whole and in order: a computer, a phone', () async {
      // The board's console reads bytes as they come: two lines whose pieces interleave arrive
      // mixed ("phonestat ble t0 p1 blepin show and then..."). On a link at the least MTU
      // (20-byte writes: a board that agrees to no more than 23, whatever was asked for) every
      // line over 20 bytes goes in pieces; at a Recon's 247 they split only past 244 bytes. (The
      // Mac and an iPhone read CoreBluetooth's answer instead, the MTU less 3: mtuOf,
      // mac_client_test.dart.)
      const sent = ['mcp {"jsonrpc":"2.0","id":7,"method":"tools/list"}', 'blepin show and then some more words', 'fpv scan 5658 5917 all bands', 'status'];
      var n = 0;
      for (final p in [TargetPlatform.linux, TargetPlatform.android]) {
        debugDefaultTargetPlatformOverride = p;
        final addr = 'AA:BB:CC:00:01:0${n++}';
        final d = bz.addBoard(addr, _reconName, paired: true, mtu: 23);
        final link = BleLink(addr, _reconName);
        expect(await link.start(), isTrue, reason: '$p');
        // the app's own line on the link coming up (phonestat), and four more at the same moment
        await Future.wait([for (final l in sent) link.send(l)]);
        await _until(() => d.lines.length >= 2 + sent.length, what: 'the lines on $p');
        expect(d.writes.every((w) => w.$1.length <= 20), isTrue, reason: '$p: the least MTU, 20-byte writes');
        expect(d.lines[0], 'status', reason: "$p: the link's first line");
        expect(d.lines[1], startsWith('phonestat ble '), reason: '$p');
        expect(d.lines.skip(2), sent, reason: '$p: each line whole, in the order sent');
        await link.stop();
      }
    });

    test('a write that never answers costs its own line, not the lines after it', () async {
      final d = bz.addBoard(_recon, _reconName, paired: true);
      final link = BleLink(_recon, _reconName);
      expect(await link.start(), isTrue);
      await _until(() => d.lines.any((l) => l.startsWith('phonestat ble ')), what: 'phonestat');
      d.stallWrites = 1; // the next write is never answered (a stalled stack, a link gone quiet)
      final t0 = DateTime.now();
      final stuck = link.send('fpv scan 5658 5917 all bands');
      final next = link.send('status');
      await expectLater(stuck, throwsA(isA<TimeoutException>()));
      await next;
      expect(DateTime.now().difference(t0), lessThan(const Duration(seconds: 5)), reason: 'the next line waits out the 3 s limit, no more');
      expect(d.lines.where((l) => l == 'status').length, 2, reason: "the link's first line, and the line after the stuck one");
      expect(d.lines, isNot(contains('fpv scan 5658 5917 all bands')));
      await link.stop();
    });

    test("a lost link is let go and never taken back, as on the Mac: no reconnect, not on Bluetooth's return, not back in front", () async {
      final d = bz.addBoard(_recon, _reconName, paired: true);
      final link = BleLink(_recon, _reconName);
      var lost = 0;
      link.onLost = () => lost++;
      expect(await link.start(), isTrue);
      await d.drop(); // out of range, or the Recon restarted
      await _until(() => lost == 1, what: 'onLost');
      expect(link.wanted, isFalse);
      expect(link.open, isFalse);
      final n = bz.calls.length;
      await Future<void>.delayed(const Duration(milliseconds: 1500)); // past the retries a phone makes
      await link.kick();
      await link.resume();
      expect(bz.calls.skip(n).where((c) => c.startsWith('Connect') || c.startsWith('Pair') || c == 'StartDiscovery'), isEmpty);
      expect(d.connected, isFalse);
    });

    test('a wrong PIN: the pick gets three tries (a box each), then it is let go', () async {
      final d = bz.addBoard(_recon, _reconName, pin: 482913);
      typing = 111111;
      final link = BleLink(_recon, _reconName);
      var lost = 0;
      link.onLost = () => lost++;
      expect(await link.start(), isFalse);
      await _until(() => lost == 1, limit: const Duration(seconds: 20), what: 'given up');
      expect(asked.length, 3);
      expect(bz.calls.where((c) => c == 'wrong PIN $_recon').length, 3);
      expect(d.paired, isFalse);
      expect(link.wanted, isFalse);
    });

    test('the board out of reach: the connect gives up in its time and is let go, never left trying', () async {
      final d = bz.addBoard(_recon, _reconName, paired: true);
      d.inRange = false;
      final link = BleLink(_recon, _reconName);
      var lost = 0;
      link.onLost = () => lost++;
      expect(await link.start(), isFalse);
      await _until(() => lost == 1, limit: const Duration(seconds: 20), what: 'given up');
      expect(bz.calls.where((c) => c == 'Connect $_recon').length, 3);
      expect(link.wanted, isFalse);
    });

    test('notifications come whole and in order, however fast they come', () async {
      final d = bz.addBoard(_recon, _reconName, paired: true);
      final link = BleLink(_recon, _reconName);
      final lines = <String>[];
      link.lines.listen(lines.add);
      expect(await link.start(), isTrue);
      // back to back, in bursts: several land in one read of the socket (a cached Value would give
      // the last one each time). Bursts of 20: the test bus is package:dbus's own server, which
      // drops what does not fit its socket's buffer (8 KB on a Mac); the system's bus does not
      for (var burst = 0; burst < 10; burst++) {
        for (var i = burst * 20; i < burst * 20 + 20; i++) {
          unawaited(d.notify(utf8.encode('row $i\n')));
        }
        await _until(() => lines.where((l) => l.startsWith('row ')).length == burst * 20 + 20, what: 'burst $burst');
      }
      expect(lines.where((l) => l.startsWith('row ')), [for (var i = 0; i < 200; i++) 'row $i']);
      await link.stop();
    });

    test('quitting lets go of the links (BlueZ would hold them); a link an earlier run left up is let go at the next launch', () async {
      final d = bz.addBoard(_recon, _reconName, paired: true);
      final link = BleLink(_recon, _reconName);
      expect(await link.start(), isTrue);
      await BleIo.letGoAll();
      expect(d.connected, isFalse);
      expect(bz.calls, contains('Disconnect $_recon'));
      await link.stop();
      // an earlier run killed while linked: BlueZ still holds the link when the app starts again
      final killed = bz.connect();
      await killed.callMethod(destination: 'org.bluez', path: d.path, interface: 'org.bluez.Device1', name: 'Connect');
      expect(d.connected, isTrue);
      final next = BluezIo(bus: bz.connect);
      expect(await next.releaseHeld(''), isFalse, reason: 'no board picked: BlueZ not even asked');
      expect(await next.releaseHeld(_recon), isTrue);
      expect(d.connected, isFalse);
      await pumpEventQueue(); // BlueZ's word that it is down (package:dbus hands on a reply before signals queued ahead of it)
      expect(await next.releaseHeld(_recon), isFalse, reason: 'nothing held now');
      await next.close();
      await killed.close();
    });

    test('at launch Bluetooth to the board is off and not automatic, whatever it was at quit; the board picked is kept', () async {
      SharedPreferences.setMockInitialValues({'useBle': true, 'bleId': _recon, 'bleName': _reconName, 'bleAuto': true});
      final s = Settings();
      await s.load();
      expect(s.useBle, isFalse);
      expect(s.bleId, _recon);
      expect(bz.calls, isEmpty, reason: 'BlueZ is not touched by the settings');
    });

    test('a Meshtastic radio over BlueZ: found by its service, paired with its PIN, its setup read, a text out', () async {
      final r = bz.addBoard('AA:BB:CC:00:00:09', 'Meshtastic_1a2b', radio: true);
      final found = await scanMeshtastic(wait: const Duration(milliseconds: 500));
      expect(found.map((f) => f.id), ['AA:BB:CC:00:00:09']);
      final radio = MtRadio(found.single.id);
      expect(await radio.start(), isTrue, reason: radio.failWhy);
      expect(radio.myNode, 0x0BADF00D);
      expect(asked.single.hint, "Type the radio's PIN: the one on its screen, or 123456 unless it was changed");
      expect(await radio.sendText('hello mesh', channel: 1), isTrue);
      expect(r.writes.last.$2, 'request');
      expect(utf8.decode(r.writes.last.$1, allowMalformed: true), contains('hello mesh'));
      await radio.stop();
      await _until(() => !r.connected, what: 'let go');
    });
  });

  testWidgets('the PIN box: the PIN typed goes to BlueZ; Cancel refuses it; it comes down when BlueZ gives up', (t) async {
    final refused = <BlePinAsk>[];
    late PinBoxes boxes;
    await t.pumpWidget(
      MaterialApp(
        home: Builder(
          builder: (c) {
            boxes = PinBoxes(c, onRefused: refused.add);
            return const SizedBox();
          },
        ),
      ),
    );
    // a Recon's PIN: the box, with where to read it
    final a = BlePinAsk(_recon, _reconName, pinHintFor(_reconName));
    blePinAsk.value = a;
    await t.pumpAndSettle();
    expect(find.text('Pair with $_reconName'), findsOneWidget);
    expect(find.text("Type the 6-digit PIN shown on the Recon's screen, or your own if you set one"), findsOneWidget);
    await t.enterText(find.byType(TextField), '48x2913');
    await t.tap(find.text('Pair'));
    await t.pumpAndSettle();
    expect(a.answered, isTrue);
    expect(await a.reply, 482913, reason: 'digits only');
    blePinAsk.value = null; // (BlueZ's side clears it once answered)
    await t.pumpAndSettle();
    expect(find.byType(AlertDialog), findsNothing);
    // Cancel: refused, so what asked stops asking
    final b = BlePinAsk('AA:BB:CC:00:00:02', 'OUI-SPY 1A2B3C', pinHintFor('OUI-SPY 1A2B3C'));
    blePinAsk.value = b;
    await t.pumpAndSettle();
    expect(find.text("Type the board's 6-digit PIN: 123456, or your own if you set one"), findsOneWidget);
    await t.tap(find.text('Cancel'));
    await t.pumpAndSettle();
    expect(await b.reply, isNull);
    expect(refused, [b]);
    blePinAsk.value = null;
    await t.pumpAndSettle();
    // BlueZ gives up while it is open (or the link went): the box comes down, nothing refused
    final c = BlePinAsk(_recon, _reconName, pinHintFor(_reconName));
    blePinAsk.value = c;
    await t.pumpAndSettle();
    expect(find.byType(AlertDialog), findsOneWidget);
    c.answer(null);
    blePinAsk.value = null;
    await t.pumpAndSettle();
    expect(find.byType(AlertDialog), findsNothing);
    expect(refused, [b]);
    // a number to compare: yes or no
    final n = BlePinAsk(_recon, _reconName, pinHintFor(_reconName), passkey: 4021);
    blePinAsk.value = n;
    await t.pumpAndSettle();
    expect(find.text('Does $_reconName show 004021?'), findsOneWidget);
    await t.tap(find.text('Yes'));
    await t.pumpAndSettle();
    expect(await n.reply, 4021);
    blePinAsk.value = null;
    await t.pumpAndSettle();
    boxes.dispose();
  });
}
