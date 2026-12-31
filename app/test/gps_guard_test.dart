import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/gps_guard.dart';
import 'package:ouispy_mesh/data/mesh_pluto.dart';

void main() {
  test('hold after loss, ignore spikes and confirm a real relocation', () {
    final g = GpsGuard();
    expect(g.take(40, -70, 1, 5, 0), isTrue);
    expect(g.take(41, -70, 2, 4, 0), isFalse);
    expect(g.take(40, -70, 3, 5, 0), isTrue);
    expect(g.take(41, -70, 25, 90, 0), isFalse);
    expect(g.take(41, -70, 26, 5, 0), isFalse);
    expect(g.take(41, -70, 26, 5, 0), isFalse);
    expect(g.take(41.00001, -70, 27, 5, 0), isTrue);
  });
  testWidgets('multiple Cardputers expire independently', (t) async {
    MeshPluto.report('111111', 2);
    MeshPluto.report('222222', 1);
    MeshPluto.report('111111', 0);
    expect(MeshPluto.available.value, isTrue);
    await t.pump(const Duration(seconds: 8));
    expect(MeshPluto.available.value, isFalse);
  });
}
