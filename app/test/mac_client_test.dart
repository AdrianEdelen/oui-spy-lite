// The Mac app links to boards over Bluetooth like the phone (flutter_reactive_ble's macOS side)
// and reads the dashboard on this computer first. It leaves Bluetooth alone until it is
// switched on, and switching it on opens the board list instead of taking the closest board
// by itself: a Recon takes one link at a time, so a Mac on automatic would take it whenever
// the phone's link dropped. It links only when asked (switched on, or the board picked):
// off at every launch, no automatic, and a link it loses is let go, never taken back.
// Windows builds have no Bluetooth and never start it; Linux's goes through BlueZ, never this
// plugin, with the Mac's rules (linux_ble_test.dart). A Mac build has no installer to open.
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_link.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/meshtastic_ble.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/updater.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// The Bluetooth plugin's channels (reactive_ble_mobile): every call to them, recorded.
const _bleChannels = [
  'flutter_reactive_ble_method',
  'flutter_reactive_ble_scan',
  'flutter_reactive_ble_status',
  'flutter_reactive_ble_connected_device',
  'flutter_reactive_ble_char_update',
];

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  final calls = <String>[];

  setUp(() {
    calls.clear();
    for (final ch in _bleChannels) {
      TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger.setMockMethodCallHandler(MethodChannel(ch), (c) async {
        calls.add('$ch ${c.method}');
        return null;
      });
    }
  });
  tearDown(() => debugDefaultTargetPlatformOverride = null);

  test('Windows never starts Bluetooth: no scan, no adapter watch, no connect; Linux has it, by pick as on the Mac', () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.linux;
    expect(bleHere, isTrue, reason: 'BlueZ (linux_ble_test.dart)');
    expect(bleByPick, isTrue);
    for (final p in [TargetPlatform.windows]) {
      debugDefaultTargetPlatformOverride = p;
      expect(bleHere, isFalse);
      expect(await scanBoards(wait: const Duration(milliseconds: 50)), isEmpty);
      expect(await bleStatus(), BleStatus.unsupported);
      watchBleAdapter();
      expect(await scanMeshtastic(wait: const Duration(milliseconds: 50)), isEmpty);
      final radio = MtRadio('AA:BB:CC:DD:EE:FF');
      expect(await radio.start(), isFalse);
      expect(radio.failWhy, contains('this build has no Bluetooth'));
      final link = BleLink('AA:BB:CC:DD:EE:FF', 'OUI SPY Recon');
      expect(await link.start(), isFalse);
      await link.stop();
    }
    await Future<void>.delayed(const Duration(milliseconds: 100));
    expect(calls, isEmpty);
  });

  test('the Mac app at rest leaves Bluetooth alone: off, and never the closest board by itself', () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    SharedPreferences.setMockInitialValues({});
    final s = Settings();
    await s.load();
    expect(s.useBle, isFalse, reason: 'off until switched on in Settings');
    expect(s.bleId, isEmpty, reason: 'switching Bluetooth on opens the board list');
    final m = Model();
    App.I = App.forTest(m, s, Dashboard(m, s));
    await App.I.lookBle();
    s.useBle = true; // on, no board picked yet: still nothing by itself
    await App.I.lookBle();
    await Future<void>.delayed(const Duration(milliseconds: 100));
    expect(calls, isEmpty);

    // the Mac app is the dashboard: it reads no other, even with an older setting on
    SharedPreferences.setMockInitialValues({'useDash': true});
    final d = Settings();
    await d.load();
    expect(d.useDash, isFalse);

    // a phone has no automatic either: no board until one is picked, and no scan for one
    debugDefaultTargetPlatformOverride = TargetPlatform.android;
    SharedPreferences.setMockInitialValues({});
    final p = Settings();
    await p.load();
    expect(p.bleId, isEmpty);
    App.I = App.forTest(m, p, Dashboard(m, p));
    await App.I.lookBle();
    await Future<void>.delayed(const Duration(milliseconds: 100));
    expect(calls, isEmpty, reason: 'nothing picked: the phone looks for no board, the closest or any');
  });

  test('the Mac app takes no link by itself: off at every launch and no automatic, whatever it had', () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    expect(bleByPick, isTrue);
    // quit while linked to its Recon, on automatic from an older build
    SharedPreferences.setMockInitialValues({'useBle': true, 'bleId': 'AA:BB:CC:DD:EE:FF', 'bleName': 'OUI-SPY Recon 49709C', 'bleAuto': true});
    final s = Settings();
    await s.load();
    expect(s.useBle, isFalse, reason: 'it links when switched on or picked, not at launch');
    expect(s.bleId, 'AA:BB:CC:DD:EE:FF', reason: 'the board picked is kept for the next ask');
    final m = Model();
    App.I = App.forTest(m, s, Dashboard(m, s));
    // even switched on with nothing picked, the app never scans for a board to take
    s
      ..useBle = true
      ..bleId = '';
    App.I.startBleLook();
    await App.I.lookBle();
    await Future<void>.delayed(const Duration(milliseconds: 100));
    expect(calls, isEmpty);

    // a phone keeps what it had
    debugDefaultTargetPlatformOverride = TargetPlatform.android;
    expect(bleByPick, isFalse);
    final p = Settings();
    await p.load();
    expect(p.useBle, isTrue);
    expect(p.bleId, 'AA:BB:CC:DD:EE:FF', reason: 'the board an older automatic found is its pick now');
  });

  test('the Mac never takes a link back: a lost link is let go, an ask gets three tries; a phone retries', () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    // up, then lost (out of range, the Recon restarted): let go at once, the app told
    var lost = 0;
    final up = BleLink('AA:BB:CC:DD:EE:FF', 'OUI-SPY Recon 49709C')..onLost = () => lost++;
    up.debugDrop(wasUp: true);
    expect(up.wanted, isFalse);
    expect(up.debugRetrying, isFalse);
    expect(lost, 1);
    // back in front, Bluetooth back on: still nothing
    await up.kick();
    await up.resume();
    expect(up.wanted, isFalse);
    expect(up.debugRetrying, isFalse);

    // the person's ask: a try that failed is tried again, twice, then let go
    final ask = BleLink('AA:BB:CC:DD:EE:FF', 'OUI-SPY Recon 49709C')..onLost = () => lost++;
    ask.debugDrop(wasUp: false);
    expect(ask.wanted, isTrue);
    expect(ask.debugRetrying, isTrue);
    ask.debugDrop(wasUp: false);
    expect(ask.debugRetrying, isTrue);
    expect(lost, 1);
    ask.debugDrop(wasUp: false);
    expect(ask.wanted, isFalse);
    expect(ask.debugRetrying, isFalse);
    expect(lost, 2);

    // a phone reconnects by itself, as before
    debugDefaultTargetPlatformOverride = TargetPlatform.android;
    final phone = BleLink('AA:BB:CC:DD:EE:FF', 'OUI-SPY Recon 49709C')..onLost = () => lost++;
    for (var i = 0; i < 6; i++) {
      phone.debugDrop(wasUp: i.isEven);
      expect(phone.wanted, isTrue);
      expect(phone.debugRetrying, isTrue);
    }
    expect(lost, 2);
    await phone.stop();
    expect(phone.debugRetrying, isFalse);
    await Future<void>.delayed(const Duration(milliseconds: 50));
    expect(calls, isEmpty, reason: 'none of it reached the Bluetooth plugin');
  });

  test('the Mac app reads the dashboard on this computer first', () async {
    SharedPreferences.setMockInitialValues({});
    final server = await ServerSocket.bind(InternetAddress.loopbackIPv4, 0);
    server.listen((c) => c.destroy());
    final s = Settings()
      ..host = ''
      ..port = server.port;
    final d = Dashboard(Model(), s);
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    expect(await d.resolveHost(), isTrue);
    expect(d.base, 'http://127.0.0.1:${server.port}');
    // a host set in Settings still wins
    s.host = 'dash.example:5000';
    expect(await d.resolveHost(), isTrue);
    expect(d.base, 'http://dash.example:5000');
    await server.close();
  });

  test("the Mac writes as much as its link allows: the plugin's answer there is CoreBluetooth's longest write, the MTU less 3", () {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    expect(mtuOf(244), 247, reason: "a Recon's 247-byte MTU: 244-byte writes");
    expect(mtuOf(20), 23);
    expect(mtuOf(0), 23, reason: 'no answer: the least');
    // an iPhone's is CoreBluetooth's too: it reads it as the Mac does (ble_link.dart)
    debugDefaultTargetPlatformOverride = TargetPlatform.iOS;
    expect(mtuOf(244), 247);
    expect(mtuOf(20), 23);
    expect(mtuOf(0), 23);
    // Android and BlueZ answer with the MTU itself
    for (final p in [TargetPlatform.android, TargetPlatform.linux]) {
      debugDefaultTargetPlatformOverride = p;
      expect(mtuOf(247), 247);
      expect(mtuOf(23), 23);
      expect(mtuOf(0), 23);
    }
  });

  test('a Mac build says a newer version is out; a phone installs it', () {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    expect(Updater.desktop, isTrue);
    debugDefaultTargetPlatformOverride = TargetPlatform.android;
    expect(Updater.desktop, isFalse);
    debugDefaultTargetPlatformOverride = TargetPlatform.iOS;
    expect(Updater.desktop, isFalse);
  });

  // Last: it starts the plugin, once for the whole run, which the tests above must not see.
  // The plugin builds its channel on a phone or a Mac host only, so this runs where the
  // tests run on the Mac.
  test('the Mac scans like a phone: a board scan reaches the Bluetooth plugin', () async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    expect(bleHere, isTrue);
    if (!Platform.isMacOS) return;
    await scanBoards(wait: const Duration(milliseconds: 50));
    expect(calls, contains('flutter_reactive_ble_method initialize'));
  });
}
