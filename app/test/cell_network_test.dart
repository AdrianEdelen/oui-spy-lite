import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/cell_network.dart';
import 'package:ouispy_mesh/data/cell_rx.dart';

void main() {
  final now = DateTime.utc(2026, 12, 18);
  CellNetwork net(int n, {int pci = 351}) => CellNetwork({
    'mcc': '001',
    'mnc': '01',
    'earfcn': n,
    'pci': pci,
    'eci': 12,
    'rsrp': -97,
  }, now);
  test('C5 channels use downlink raster and respect scan limits', () {
    for (final n in [300, 2250, 66736]) {
      expect(net(n).center, 2140000);
    }
    expect(net(2800).center, 2625000);
    expect(net(9820).center, 2355000);
    for (final n in [0, 599, 600, 1950, 2750, 9770, 66436, 67335, 65535]) {
      expect(net(n).center, isNull);
    }
    expect(net(300).plmn, '001-01');
    expect(net(300).details, contains('-97 dBm'));
  });
  test('Only repeated recent matching observations are candidates', () {
    CellHit row(int count, int age) =>
        CellHit([0, 2140000, 351, 76, 58, count, age, age, 76, 58, -20], now);
    expect(net(300).matches(row(2, 0), now), isTrue);
    expect(net(300).matches(row(1, 0), now), isFalse);
    expect(net(300).matches(row(2, 15001), now), isFalse);
    expect(net(301).matches(row(2, 0), now), isFalse);
    expect(net(300, pci: 352).matches(row(2, 0), now), isFalse);
    expect(
      net(300).matches(row(2, 0), now.add(const Duration(seconds: 31))),
      isFalse,
    );
  });
}
