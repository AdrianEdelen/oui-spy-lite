// How often a car's screen is drawn (car_pace.dart): every picture where the chip keeps up, fewer and evenly where it
// does not, with time left for the rest.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/car_pace.dart';

void main() {
  const hz = 1 / 60;

  CarPace after(double build, double raster, {CarPace? from, int n = 40}) {
    final p = from ?? CarPace();
    for (var i = 0; i < n; i++) {
      p.took(build, raster);
    }
    return p;
  }

  test('a chip that keeps up draws every picture', () {
    expect(after(0.002, 0.003).each, 1);
    expect(after(0.009, 0.009).each, 1);
    // (a raster thread waiting for the screen is not a slow one)
    expect(after(0.004, 0.0165).each, 1);
  });

  test('a slower one draws fewer, with two fifths of its time left over', () {
    for (final build in [0.012, 0.02, 0.035, 0.05]) {
      final p = after(build, 0.01);
      expect(p.each, greaterThan(1), reason: '$build s');
      expect(build / (p.each * hz), lessThanOrEqualTo(0.66), reason: 'the share of its time for $build s');
      expect(build / ((p.each - 1) * hz), greaterThan(0.55), reason: 'and no fewer than it must: $build s');
    }
    expect(after(0.004, 0.030).each, 3, reason: 'slow graphics count as well');
    expect(after(0.5, 0.5).each, CarPace.most, reason: 'never fewer than about eight a second are asked for');
  });

  test('one slow picture (a page opening) changes nothing', () {
    final p = after(0.004, 0.005);
    p.took(0.4, 0.1);
    for (var i = 0; i < 30; i++) {
      p.took(i == 9 ? 0.2 : 0.004, 0.005);
      expect(p.each, 1);
    }
  });

  test('it finds its step and keeps it, and goes back as the work does', () {
    final p = after(0.019, 0.01);
    final at = p.each;
    expect(at, 2);
    // its work a little more, a little less, for a minute
    for (var i = 0; i < 1800; i++) {
      p.took(0.019 + (i % 7 - 3) * 0.0006, 0.01);
      expect(p.each, at);
    }
    after(0.045, 0.01, from: p);
    expect(p.each, 5);
    after(0.004, 0.005, from: p, n: 80);
    expect(p.each, 1);
  });

  test('when the next one is due: with the screen\'s own, counted from the last', () {
    final p = after(0.035, 0.01);
    expect(p.each, 4);
    // asked for half a picture of the screen before it
    expect(p.next(10), closeTo(10 + 3.5 * hz, 1e-9));
    expect(CarPace().next(10), 10, reason: 'at once');
  });
}
