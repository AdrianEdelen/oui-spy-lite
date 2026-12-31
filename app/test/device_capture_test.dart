// A device the phone knows only from the all-radio capture (PCAP) or from its probe requests
// (PCAP > Probes): its page (views/device_detail.dart) has what they heard. The user's
// screenshot, 2026-11-25: a PCAP row, BLE ADV 7F:47:00:1F:67:FF RANDOM -83 dBm 31 B, opened a
// page saying "Unknown device", "- dBm", "-", a "?" tag and a Wi-Fi icon. Now: what its advert
// says it is, Bluetooth, its kind of random address, its signal and time, its packets.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/ble_adv.dart';
import 'package:ouispy_mesh/data/capture.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/probes.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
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

/// A Windows PC's Connected Devices beacon, 31 bytes, from a resolvable private address.
const _mac = '7F:47:00:1F:67:FF';
const _cdp = '1EFF06000109200228F38D7BA0C2E4F6A8B1C3D5E7F90A1B2C3D4E5F607182';

Future<Model> _open(WidgetTester t, String mac) async {
  // a tall phone, so the page's list builds every section at once
  t.view.physicalSize = const Size(412 * 3, 4000 * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  final m = Model();
  final st = Settings();
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = LocalMesh(m, _Link(), store: MeshStore.test(null, false));
  await t.pumpWidget(MaterialApp(theme: buildTheme(), home: DeviceDetail(mac: mac)));
  await t.pump(const Duration(milliseconds: 300)); // the record read, the capture's ping
  return m;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  setUpAll(Lookup.I.load);
  tearDown(() {
    Capture.I.clear();
    Probes.I.devices.clear();
  });

  testWidgets('the screenshot\'s advert: a Windows desktop on Bluetooth, its address, signal, time and packets', (t) async {
    Capture.I.line('PKT {"r":"ble","ch":37,"rssi":-88,"t":"adv","sa":"$_mac","rnd":1,"adv":"$_cdp","len":31}');
    Capture.I.line('PKT {"r":"w2","ch":6,"rssi":-40,"t":"beacon","da":"FF:FF:FF:FF:FF:FF","sa":"CA:C9:A3:5C:06:B3","bss":"CA:C9:A3:5C:06:B3","ssid":"WLED-AP","len":115}');
    Capture.I.line('PKT {"r":"ble","ch":37,"rssi":-83,"t":"adv","sa":"$_mac","rnd":1,"adv":"$_cdp","len":31}');
    await _open(t, _mac);

    expect(find.text('Unknown device'), findsNothing);
    expect(find.text('No record'), findsNothing);
    expect(find.text('Windows desktop'), findsOneWidget);
    expect(find.text('Microsoft Connected Devices beacon: a Windows desktop'), findsNWidgets(2), reason: 'under the title, and Advertises');
    expect(find.byIcon(Ph.bluetooth), findsOneWidget);
    expect(find.byIcon(Ph.wifiHigh), findsNothing);
    expect(find.text('BLUETOOTH'), findsOneWidget);
    expect(find.text('?'), findsNothing);
    expect(find.text('RANDOM MAC'), findsOneWidget);
    // the reading: the newest packet's signal, heard just now
    expect(find.text('-83'), findsOneWidget);
    expect(find.text('now'), findsOneWidget);
    // over the air: what the advert says, whose, the kind of address, no maker for a random one
    expect(find.text('OVER THE AIR'), findsOneWidget);
    expect(find.textContaining('Resolvable private'), findsOneWidget);
    expect(BleAdv.companyLabel(0x0006), contains('Microsoft'));
    expect(find.text(BleAdv.companyLabel(0x0006)), findsOneWidget, reason: 'the company in its data');
    expect(find.text('MAC VENDOR'), findsNothing);
    expect(find.textContaining('1E FF 06 00 01 09'), findsOneWidget, reason: 'the raw advert');
    // its packets, and no other sender's
    expect(find.text('CAPTURED'), findsOneWidget);
    expect(find.text('2 PACKETS'), findsOneWidget);
    expect(find.text('ADV  2x'), findsOneWidget);
    expect(find.text('-88 dBm'), findsOneWidget);
    expect(find.text('BEACON'), findsNothing);
    expect(find.text('CHANNELS'), findsNothing, reason: 'the Bluetooth scan does not say the channel');

    // a newer packet: the page follows
    Capture.I.line('PKT {"r":"ble","ch":37,"rssi":-70,"t":"adv","sa":"$_mac","rnd":1,"adv":"$_cdp","len":31}');
    await t.pump(const Duration(milliseconds: 300));
    expect(find.text('-70'), findsOneWidget);
    expect(find.text('3 PACKETS'), findsOneWidget);
  });

  testWidgets('a board that sends no advert bytes: the name it advertises, a public address and its maker', (t) async {
    Capture.I.line('PKT {"r":"ble","ch":37,"rssi":-53,"t":"adv","sa":"D4:2A:E7:E7:2A:D4","ssid":"AM-243Z-BT-9742","len":38}');
    await _open(t, 'D4:2A:E7:E7:2A:D4');
    expect(find.text('AM-243Z-BT-9742'), findsWidgets);
    expect(find.text('Unknown device'), findsNothing);
    expect(find.text('BLUETOOTH'), findsOneWidget);
    expect(find.text('RANDOM MAC'), findsNothing);
    expect(find.textContaining('Public'), findsOneWidget);
    expect(find.text('MAC VENDOR'), findsOneWidget);
    expect(find.text('-53'), findsOneWidget);
    expect(find.textContaining('1E FF'), findsNothing, reason: 'no bytes, no raw advert');
  });

  testWidgets('a phone known only from its probe requests: Wi-Fi, a random address, the networks it asks for', (t) async {
    const mac = 'DA:A1:19:5E:22:01';
    final now = DateTime.now().millisecondsSinceEpoch / 1000;
    Probes.I.devices[mac] = ProbeDev.fromJson({
      'mac': mac,
      'first': now - 3600,
      'last': now - 5,
      'count': 6,
      'rssi': -61,
      'bands': ProbeDev.band24 | ProbeDev.band5,
      'ssids': {'HomeNet': 4, 'Starbucks WiFi': 1},
      'ssidLast': {'HomeNet': now - 5, 'Starbucks WiFi': now - 600},
    });
    await _open(t, mac);
    expect(find.text('Wi-Fi device'), findsOneWidget);
    expect(find.text('Unknown device'), findsNothing);
    expect(find.text('No record'), findsNothing);
    expect(find.byIcon(Ph.wifiHigh), findsOneWidget);
    expect(find.text('WI-FI'), findsOneWidget);
    expect(find.text('RANDOM MAC'), findsOneWidget);
    expect(find.text('-61'), findsOneWidget);
    expect(find.text('now'), findsOneWidget);
    expect(find.textContaining('Randomised'), findsOneWidget);
    expect(find.text('PROBE REQUESTS'), findsOneWidget);
    expect(find.text('6 PROBES'), findsOneWidget);
    expect(find.text('HomeNet  4x\nStarbucks WiFi'), findsOneWidget);
    expect(find.text('2.4 + 5 GHz'), findsWidgets);
    expect(find.text('CAPTURED'), findsNothing, reason: 'no packets of it in the capture');
  });

  testWidgets('a Wi-Fi access point in the capture: its network names it', (t) async {
    const ap = 'CA:C9:A3:5C:06:B3';
    Capture.I.line('PKT {"r":"w2","ch":1,"rssi":-39,"t":"beacon","da":"FF:FF:FF:FF:FF:FF","sa":"$ap","bss":"$ap","ssid":"WLED-AP","len":115}');
    await _open(t, ap);
    expect(find.text('WLED-AP'), findsWidgets);
    expect(find.text('WI-FI'), findsOneWidget);
    expect(find.text('BEACON'), findsOneWidget);
    expect(find.text('1'), findsOneWidget, reason: 'its channel');
  });

  testWidgets('nothing heard it: still "Unknown device" and no record', (t) async {
    await _open(t, '00:11:22:33:44:55');
    expect(find.text('Unknown device'), findsOneWidget);
    expect(find.text('No record'), findsOneWidget);
    expect(find.text('CAPTURED'), findsNothing);
    expect(find.text('PROBE REQUESTS'), findsNothing);
  });
}
