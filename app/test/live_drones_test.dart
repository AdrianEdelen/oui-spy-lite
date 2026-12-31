import 'package:flutter_test/flutter_test.dart';
import 'package:latlong2/latlong.dart';
import 'package:ouispy_mesh/views/live_drones.dart';

void main() {
  const a = LatLng(35.58, -82.55), b = LatLng(35.5801, -82.55);

  test('a new fix glides in, then the marker sits exactly on it', () {
    final g = Glide(a, a, 0);
    g.retarget(b, 10);
    final mid = g.pos(10 + glideS / 2);
    expect(mid.latitude, closeTo((a.latitude + b.latitude) / 2, 1e-9));
    expect(g.pos(10 + glideS), b);
    expect(g.pos(99), b); // no guessing ahead: it stays on the fix
  });

  test('a far jump is taken at once', () {
    final g = Glide(a, a, 0);
    const far = LatLng(35.6, -82.55);
    g.retarget(far, 10);
    expect(g.pos(10), far);
  });
}
