import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/cell_rx.dart';
import 'package:ouispy_mesh/data/lte_broadcast.dart';

void main() {
  const mib = 0x969a800, si = '58280565ae0a1c040862130f';
  test('Public replay broadcast independently identifies the network', () {
    final b = LteBroadcast.read(mib, si)!;
    expect(b.ports, 2);
    expect(b.width, '10');
    expect(b.frame, 425);
    expect(b.tac, 0x5828);
    expect(b.eci, 0x565ae0a);
    expect(b.band, 28);
    expect(b.networks, ['621-30']);
    expect(b.carriers, contains('MTN'));
    expect(b.detail, contains('-124 dBm'));
    expect(LteBroadcast.read(mib, '${si}001001')!.networks, [
      '621-30',
      '001-001',
    ]);
  });
  test('Malformed and older packets cannot create a stale network', () {
    final r = CellRx();
    final row = [0, 2140000, 63, 32, 43, 2, 99, 0, 46, 55, 10];
    r.line({'row': row, 'mib': mib, 'sib': si});
    expect(r.csv(), contains('621-30'));
    r.line({'row': row});
    expect(r.rows[0]!.broadcast, isNull);
    expect(LteBroadcast.read(0, si), isNull);
    for (final bad in [
      'a',
      '${si}zzzzzz',
      '5828ff65ae0a1c040862130f',
      '58280565ae0a00040862130f',
    ]) {
      expect(LteBroadcast.read(mib, bad)!.identified, isFalse);
    }
  });
}
