// A drone's whole Remote ID, as the firmware prints it (rid.cpp printBody, extension
// included), through the app into the rows the map card and the drone page show.
import 'dart:async';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/rid_facts.dart';
import 'package:ouispy_mesh/data/usb_link.dart';

class _Link implements LineLink {
  final _l = StreamController<String>.broadcast();
  @override
  String get name => 'fake';
  @override
  bool get open => true;
  @override
  Stream<String> get lines => _l.stream;
  @override
  Stream<bool> get state => const Stream.empty();
  @override
  Future<bool> start() async => true;
  @override
  Future<void> stop() async {}
  @override
  Future<void> send(String line) async {}
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('every field the drone sent becomes a row, with its true reference', () async {
    final m = Model();
    final link = _Link();
    final mesh = LocalMesh(m, link);
    await mesh.start();
    link._l.add(
      'RID {"mac":"60:60:1f:14:97:ae","node":"712CD0","rssi":-71,"src":"wifi","id":"1581F5BKD229H00D376F","idt":1,"uat":2,'
      '"lat":40.1234567,"lon":-74.1234567,"alt":120,"altb":118,"hagl":45,"spd":8.25,"vspd":-1.50,"hdg":271.5,"st":2,'
      '"plat":40.1200000,"plon":-74.1200000,"palt":75,"ploc":1,"href":0,"hacc":10,"vacc":4,"sacc":3,"fts":1234.5,"tsacc":2,'
      '"cls":1,"cat":1,"ecls":2,"opt":0,"op":"FIN87astrdge12k8","id2":"FIN87ASTRDGE12K8","idt2":2,"auth":0}',
    );
    await Future.delayed(const Duration(milliseconds: 20));
    final d = m.drones['60:60:1F:14:97:AE']!;
    final f = {for (final (k, v) in droneFacts(d, m)) k: v};
    expect(f['Height'], '45 m above takeoff'); // not "above ground": the drone said takeoff
    expect(f['Altitude'], '120 m GPS (WGS84)');
    expect(f['Pressure alt'], '118 m');
    expect(f['Speed'], startsWith('8.3 m/s'));
    expect(f['Climb'], '-1.5 m/s');
    expect(f['Heading'], '272°');
    expect(f['Position acc'], '< 10 m');
    expect(f['Height acc'], '< 10 m');
    expect(f['Speed acc'], '< 1 m/s');
    expect(f['Fix time'], startsWith('xx:20:34.5 UTC ±0.2 s'));
    expect(f['Pilot fix'], 'Live GNSS');
    expect(f['Pilot alt'], '75 m GPS (WGS84)');
    expect(f['EU category'], 'Open');
    expect(f['EU class'], 'C1');
    expect(f['Second ID'], startsWith('FIN87ASTRDGE12K8'));
    expect(f['Authentication'], 'None');
    expect(f['Heard over'], 'Wi-Fi beacon');
    // nothing the drone did not send
    expect(f.containsKey('Area'), isFalse);
    expect(f.containsKey('Pressure acc'), isFalse);
  });

  test('a report from older firmware (no extension) shows no reference it never gave', () {
    final m = Model();
    m.ingestDrone({'mac': 'AA:BB:CC:DD:EE:FF', 'hagl': 30.0, 'last': 1.0});
    final f = {for (final (k, v) in droneFacts(m.drones['AA:BB:CC:DD:EE:FF']!, m)) k: v};
    expect(f['Height'], '30 m (reference not sent)');
    expect(f.containsKey('Fix time'), isFalse);
  });
}
