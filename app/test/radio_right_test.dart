import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/watch.dart';
import 'package:ouispy_mesh/views/common.dart';

void main() {
  test('a Bluetooth device is never called a network', () {
    expect(descrFor('Axon (hidden network)', 'ble'), 'Axon');
    expect(descrFor('Axon hidden Wi-Fi', 'ble'), 'Axon');
    expect(descrFor('Axon Enterprise OUI (IEEE)', 'ble'), 'Axon Enterprise OUI (IEEE)');
  });
  test('a Wi-Fi device is never called Bluetooth', () {
    expect(descrFor('Axon body cam (BLE)', 'wifi'), 'Axon body cam');
    expect(descrFor('Axon (hidden network)', 'wifi'), 'Axon (hidden network)');
    expect(descrFor('Axon (BLE)', 'wifi'), 'Axon');
  });
  test('a maker prefix carries no radio tag; a probe is Wi-Fi', () {
    expect(Rule('OUI', '0025DF', 'AXON (BLE)').radioFixed.d, 'AXON');
    expect(Rule('PROBE', '0025DF', 'AXON (BLE)').radioFixed.d, 'AXON (WiFi)');
    expect(Rule('OUI', 'D42DC5', 'I-PRO body cam (BLE OUI)').radioFixed.d, 'I-PRO body cam');
    expect(Rule('CID', '034D', 'TASER (BLE)').radioFixed.d, 'TASER (BLE)');
  });
  test('each radio gets its own rule', () {
    final rules = [Rule('OUI', '0025DF', 'AXON'), Rule('PROBE', '0025DF', 'AXON (WiFi)'), Rule('BEACON', '0025DF', 'AXON (WiFi)')];
    expect(matchWdRules(rules, mac: '00:25:DF:11:22:33', wifi: true), 'AXON (WiFi)');
    expect(matchWdRules(rules, mac: '00:25:DF:11:22:33', wifi: false), 'AXON');
    expect(matchWdRules([Rule('BEACON', '0025DF', 'AXON (WiFi)')], mac: '00:25:DF:11:22:33', wifi: false), isNull);
  });
}
