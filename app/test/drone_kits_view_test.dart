// A drone's page with its other radio, its kit and a suggestion; the page of one of its other
// addresses naming the drone (drone_kit_view.dart, drones_view.dart, device_detail.dart).
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/device_detail.dart';
import 'package:ouispy_mesh/views/drones_view.dart' show DroneDetail;
import 'package:shared_preferences/shared_preferences.dart';

import 'local_mesh_test.dart' show FakeLink;

const self = '49709C';
const ble = '60:60:1F:14:97:AE', wifi = '60:60:1F:14:97:AF', rc = '4C:43:F6:00:00:01', goggles = '4C:43:F6:00:00:09';
const serial = '1581F5BKD229H00D376F';

String rid(String mac, String src, {double? lat}) =>
    'RID {"mac":"${mac.toLowerCase()}","node":"$self","rssi":-70,"src":"$src","id":"$serial","idt":1,"uat":2'
    '${lat == null ? '' : ',"lat":${lat.toStringAsFixed(7)},"lon":-74.0000000,"alt":120,"hagl":40,"spd":5.00,"hdg":90.0,"st":2'}}';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  SharedPreferences.setMockInitialValues({});

  late Model m;
  late MeshStore store;
  late LocalMesh mesh;
  late FakeLink link;
  var t = 1800000000.0;

  setUp(() async {
    m = Model();
    final s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    store = MeshStore.test(null, false);
    link = FakeLink();
    t += 100000;
    localMeshNow = () => t;
    mesh = LocalMesh(m, link, store: store);
    App.I.ble = mesh;
    await mesh.start();
    mesh.selfId = self;
  });
  tearDown(() async {
    localMeshNow = null;
    await mesh.stop();
  });

  Future<void> feed(String l, {double after = 1}) async {
    t += after;
    link.feed(l);
    await Future<void>.delayed(Duration.zero);
  }

  /// A device the Detector caught at [ts]: its record and its detection.
  void heard(String mac, String name, double ts) {
    store.intel(mac, ts, dom: 'ble', type: 'CID', descr: 'Drones: DJI CID', name: name, node: self, rssi: -60, info: {'name': name, 'cid': '08AA'});
    store.addDet({'id': 1, 'ts': ts, 'node': self, 'mac': mac, 'rssi': -60, 'type': 'CID', 'descr': 'Drones: DJI CID', 'dom': 'ble'}, ts);
  }

  Future<void> page(WidgetTester tt, Widget w) async {
    tt.view.physicalSize = const Size(412 * 2.625, 3000 * 2.625);
    tt.view.devicePixelRatio = 2.625;
    addTearDown(tt.view.reset);
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // no map tiles in a test
      onError?.call(d);
    };
    addTearDown(() => FlutterError.onError = onError);
    await tt.pumpWidget(MaterialApp(theme: buildTheme(), home: w));
    await tt.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
    await tt.pump();
  }

  testWidgets("the drone's page: its other radio, its kit, a suggestion and its reasons", (tt) async {
    await tt.runAsync(() async {
      heard(goggles, 'DJI Goggles', t - 120); // switched on two minutes before take-off
      await feed(rid(ble, 'ble', lat: 40.0));
      await feed(rid(wifi, 'wifi', lat: 40.0002));
      await feed(rid(ble, 'ble', lat: 40.0004), after: 60);
    });
    store.kitAdd(ble, rc, 'controller');
    expect(m.drones.keys, [ble]);
    await page(tt, const DroneDetail(mac: ble));

    expect(find.text('ALSO HEARD AS'), findsOneWidget);
    expect(find.text(wifi), findsWidgets);
    expect(find.text('Wi-Fi beacon, the same ID'), findsOneWidget);
    // the kit: its controller
    expect(find.text('KIT'), findsOneWidget);
    expect(find.text('CONTROLLER'), findsOneWidget);
    expect(find.text(rc), findsOneWidget);
    // the goggles suggested, with why
    expect(find.text('SUGGESTED PARTS'), findsOneWidget);
    expect(find.text(goggles), findsOneWidget);
    expect(find.text('a DJI device, like the drone'), findsOneWidget);
    expect(find.text('first heard 2 min before take-off'), findsOneWidget);
    expect(find.text('Add to kit'), findsOneWidget);

    // not part of it: gone, and never suggested again
    await tt.tap(find.text('Not part of it'));
    for (var i = 0; i < 4; i++) {
      await tt.pump(const Duration(milliseconds: 20));
    }
    expect(store.kitNos(ble), {goggles});
    expect(find.text(goggles), findsNothing);
    await tt.pump(const Duration(seconds: 6)); // the store's save, a few seconds after the change
    await tt.pumpWidget(const SizedBox());
  });

  testWidgets("the page of one of its other addresses names the drone; a part's page names its kit", (tt) async {
    await tt.runAsync(() async {
      await feed(rid(ble, 'ble', lat: 40.0));
      await feed(rid(wifi, 'wifi'));
    });
    await mesh.droneMeta(ble, {'alias': 'Porch quad'});
    await page(tt, const DeviceDetail(mac: wifi));
    expect(find.text('DRONE'), findsOneWidget);
    expect(find.text('Porch quad'), findsWidgets);
    expect(find.text('its Wi-Fi beacon  ·  kept under $ble'), findsOneWidget);
    expect(find.text('ADD TO A DRONE'), findsNothing, reason: "the drone's own radio is no part of a kit");

    // a device whose own network names it: what it is, before any kit
    const sc = '90:03:B7:00:00:01';
    m.targets[sc] = Target(sc)
      ..name = 'SkyController2-123456'
      ..dom = 'wifi';
    store.intel(sc, t, dom: 'wifi', type: 'BEACON', descr: 'Parrot', name: 'SkyController2-123456', node: self, rssi: -60);
    await page(tt, const DeviceDetail(mac: sc));
    expect(find.text('WHAT IT IS'), findsOneWidget);
    expect(find.text('CONTROLLER'), findsOneWidget);
    expect(find.text('Its network "SkyController2-123456" is a Parrot SkyController'), findsOneWidget);
    expect(find.text('ADD TO A DRONE'), findsOneWidget);

    store.kitAdd(ble, rc, 'goggles');
    heard(rc, 'DJI Goggles 3', t);
    await page(tt, const DeviceDetail(mac: rc));
    expect(find.text('DRONE KIT'), findsOneWidget);
    expect(find.text('GOGGLES'), findsOneWidget);
    expect(find.text('of Porch quad'), findsOneWidget);
    await tt.pumpWidget(const SizedBox());
  });
}
