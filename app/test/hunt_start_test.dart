// Starting a hunt never asks (views/hunt_stop.dart huntStart; the user: "This popup is annoying",
// of "Switch the Recon to Foxhunter? ... [Cancel] [Hunt it]"). From the device's page, FIND IT,
// the Foxhunter panel and the foxhunt map's Hunt again (the rows, a typed MAC and the network
// picker: row_hunt_test, fox_hybrid_test, probe_hunt_test): Foxhunter switched to whatever mode
// ran, a running hunt giving way, and a short toast saying what happened: hunting it; the mode that
// stopped for it; the hunt it took the place of; a Recon restarting into Foxhunter (older
// firmware) once it answers so, nothing of it when it switches in place. Made-up devices.
import 'dart:async';
import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/usb_link.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/fox_hunt_map.dart';
import 'package:ouispy_mesh/views/proximity_view.dart';
import 'package:ouispy_mesh/views/recon_ctl_view.dart' show ReconFoxCtl;
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'recon_ctl_test.dart' show FakeBackend, pump;

class StartLink implements LineLink {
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

String _tlm(String app) => 'TLM {"v":1,"id":"A1B2C3","role":"solo","mode":"scan","mesh":0,"ch":6,"kind":"reconblue","app":"$app","nodes":[]}';
const _foxIdle = 'FOX {"target":"","rssi":0,"ago":0,"tracking":false,"buzzer":false,"led":true}';
String _foxOn(String mac) => 'FOX {"target":"$mac","rssi":-58,"ago":300,"tracking":true,"buzzer":false,"led":true}';

// a camera a node caught, and a doorbell (made up)
const _cam = 'D4:11:22:33:44:01', _bell = 'D4:11:22:33:44:05';

late Model m;
late FakeBackend fake;

/// The app with a Recon on its link running [app] ('foxhunter': hunting nothing yet).
Future<void> _app(WidgetTester t, {String app = 'foxhunter'}) async {
  t.view.physicalSize = const Size(412 * 3, 915 * 3);
  t.view.devicePixelRatio = 3;
  addTearDown(t.view.reset);
  m = Model();
  final st = Settings();
  await st.load();
  final mesh = LocalMesh(m, StartLink(), store: MeshStore.test(null, false));
  App.I = App.forTest(m, st, Dashboard(m, st))..ble = mesh;
  final onError = FlutterError.onError;
  FlutterError.onError = (d) {
    if (d.library == 'image resource service') return; // no tiles in a test
    onError?.call(d);
  };
  addTearDown(() => FlutterError.onError = onError);
  fake = FakeBackend();
  Board.I.attach(fake);
  await t.runAsync(() async {
    fake.feed(_tlm(app));
    if (app == 'foxhunter') fake.feed(_foxIdle);
    await pump();
  });
  fake.sent.clear();
}

Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  Board.I.detach();
  Board.I.reset();
  await t.pump(const Duration(seconds: 6));
}

Future<void> _frames(WidgetTester t, [int n = 10]) async {
  for (var i = 0; i < n; i++) {
    await t.pump(const Duration(milliseconds: 100));
  }
}

Future<void> _feed(WidgetTester t, List<String> lines) => t.runAsync(() async {
  for (final l in lines) {
    fake.feed(l);
  }
  await pump();
});

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});
  late Directory tmp;
  setUpAll(() async {
    await Lookup.I.load();
    tmp = Directory.systemTemp.createTempSync('huntstart');
    PathProviderPlatform.instance = _Paths(tmp);
  });
  tearDownAll(() => tmp.deleteSync(recursive: true));

  testWidgets('the device page\'s Hunt it with the Detector running: no question, Foxhunter at once, a toast that the Detector stopped; the Recon answering that it restarts: said too', (t) async {
    await _app(t, app: 'detector');
    expect(Board.I.modeId, 'detector');
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: _cam)));
    await t.pump(const Duration(milliseconds: 500));
    final hunt = find.byKey(const ValueKey('deviceHunt'));
    await t.ensureVisible(hunt);
    await t.pump();
    await t.tap(hunt);
    await _frames(t);
    expect(find.byType(AlertDialog), findsNothing, reason: 'no question');
    expect(find.textContaining('to Foxhunter?'), findsNothing);
    expect(fake.sent, contains('blue foxhunter'), reason: 'Foxhunter switched to at once');
    expect(Board.I.ctl.foxPending, _cam, reason: 'the camera, once Foxhunter is up');
    expect(m.toastedLately('Detector stopped; hunting $_cam'), isTrue);
    expect(t.widget<FoxHuntMapPage>(find.byType(FoxHuntMapPage)).mac, _cam, reason: 'the foxhunt map on it');
    // older firmware: it saves the mode and restarts into it
    await _feed(t, ['OK blue foxhunter']);
    await _frames(t, 2);
    expect(m.toastedLately('The Recon restarts into Foxhunter, then hunts $_cam'), isTrue);
    await _done(t);
  });

  testWidgets('switched in place, no mode running before: "Hunting" alone, nothing of a restart', (t) async {
    await _app(t, app: '');
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const DeviceDetail(mac: _cam)));
    await t.pump(const Duration(milliseconds: 500));
    final hunt = find.byKey(const ValueKey('deviceHunt'));
    await t.ensureVisible(hunt);
    await t.pump();
    await t.tap(hunt);
    await _frames(t);
    expect(find.byType(AlertDialog), findsNothing);
    expect(fake.sent, contains('blue foxhunter'));
    await _feed(t, ['OK blue foxhunter (live)']);
    await _frames(t, 2);
    expect(m.toastedLately('Hunting $_cam'), isTrue, reason: 'no mode ran: nothing stopped for it');
    expect(m.toastedLately('restarts into Foxhunter'), isFalse, reason: 'in place: no restart said');
    await _done(t);
  });

  testWidgets('FIND IT\'s Hunt it on the Recon while another is hunted: no question, the new one takes over, said', (t) async {
    await _app(t);
    await _feed(t, [_foxOn(_bell)]);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const ProximityView(mac: _cam, title: _cam)));
    await t.pump(const Duration(milliseconds: 500));
    final hunt = find.text('Hunt it on the Recon');
    await t.ensureVisible(hunt);
    await t.pump();
    fake.sent.clear();
    await t.tap(hunt);
    await _frames(t);
    expect(find.byType(AlertDialog), findsNothing, reason: 'no question');
    expect(fake.sent, contains('fox target $_cam'));
    expect(m.toastedLately('Stopped hunting $_bell; hunting $_cam'), isTrue);
    await _done(t);
  });

  testWidgets('the Foxhunter panel\'s Type a MAC: hunted at once, no question after the MAC, said', (t) async {
    await _app(t);
    await _feed(t, [_foxOn(_bell)]);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: SingleChildScrollView(child: ReconFoxCtl(Board.I)))));
    await t.pump(const Duration(milliseconds: 500));
    fake.sent.clear();
    await t.tap(find.text('Type a MAC'));
    await _frames(t, 4);
    await t.enterText(find.byType(TextField).last, _cam.toLowerCase());
    await t.tap(find.text('Save'));
    await _frames(t);
    expect(find.byType(AlertDialog), findsNothing, reason: 'the MAC asked for, nothing else');
    expect(fake.sent, contains('fox target ${_cam.toLowerCase()}'));
    expect(m.toastedLately('Stopped hunting $_bell; hunting $_cam'), isTrue);
    await _done(t);
  });
}
