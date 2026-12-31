// The spectrum decoding (data/radiacode.dart) and the isotope matching (data/isotopes.dart) on
// made-up spectra: a falling floor with Gaussian peaks of the detector's width, with counting noise.
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/isotopes.dart';
import 'package:ouispy_mesh/data/radiacode.dart';

RcSpectrum _made(List<(double, double)> peaks, {int seed = 1, int seconds = 600, double floor = 1}) {
  final rnd = math.Random(seed);
  const a1 = 3.0;
  final counts = List<int>.generate(1024, (c) {
    final e = c * a1;
    var v = floor * (200 * math.exp(-e / 300) + 3);
    for (final (keV, area) in peaks) {
      final s = peakWidth(keV) / 2.355;
      v += area * a1 / (s * math.sqrt(2 * math.pi)) * math.exp(-0.5 * math.pow((e - keV) / s, 2));
    }
    // counting noise
    final g = math.sqrt(-2 * math.log(1 - rnd.nextDouble())) * math.cos(2 * math.pi * rnd.nextDouble());
    return math.max(0, (v + g * math.sqrt(v)).round());
  });
  return RcSpectrum(seconds, 0, a1, 0, counts);
}

List<String> _names(RcSpectrum s, [RcSpectrum? bg]) => [for (final m in identify(findPeaks(s, background: bg))) m.nuclide.name];

void main() {
  test('one line each', () {
    expect(_names(_made([(661.7, 4000)])), ['Cs-137']);
    expect(_names(_made([(59.5, 8000)])), ['Am-241']);
    expect(_names(_made([(1460.8, 1500)])), ['K-40']);
  });

  test('lines together', () {
    expect(_names(_made([(1173.2, 2500), (1332.5, 2200)])), ['Co-60']);
    expect(_names(_made([(511, 4000), (1274.5, 1500)])), ['Na-22']);
    expect(_names(_made([(238.6, 5000), (583.2, 2000), (911.2, 1200), (2614.5, 600)])), ['Th-232 series']);
    expect(_names(_made([(661.7, 4000), (1460.8, 1500)])), containsAll(['Cs-137', 'K-40']));
  });

  test('a floor with no peaks names nothing', () {
    for (var seed = 1; seed <= 20; seed++) {
      expect(_names(_made(const [], seed: seed)), isEmpty, reason: 'seed $seed');
    }
  });

  test('the background taken away: only what is new', () {
    final bg = _made([(1460.8, 3000)], seed: 2, seconds: 1200, floor: 2);
    final s = _made([(1460.8, 1500), (661.7, 4000)], seed: 3);
    expect(_names(s, bg), ['Cs-137']);
  });

  test('a peak is placed near its energy', () {
    final p = findPeaks(_made([(661.7, 4000)])).single;
    expect(p.keV, closeTo(661.7, 8));
  });

  test('the spectrum string, both codings', () {
    List<int> le(int v, int n) => [for (var i = 0; i < n; i++) v >> (8 * i) & 0xFF];
    List<int> f(double v) => (ByteData(4)..setFloat32(0, v, Endian.little)).buffer.asUint8List();
    final head = [...le(90, 4), ...f(1.5), ...f(2.5), ...f(0)];
    final plain = rcDecodeSpectrum(Uint8List.fromList([...head, ...le(7, 4), ...le(70000, 4)]), 0)!;
    expect(plain.seconds, 90);
    expect(plain.counts, [7, 70000]);
    expect(plain.energy(2), 6.5);
    final runs = [
      ...le(2 << 4 | 0, 2), // two zeros
      ...le(1 << 4 | 1, 2), 200, // a byte
      ...le(1 << 4 | 2, 2), 0xFF, // 1 less
      ...le(1 << 4 | 3, 2), ...le(1000, 2),
      ...le(1 << 4 | 4, 2), ...le(0xFFFFFF, 3), // 1 less, in three bytes
      ...le(1 << 4 | 5, 2), ...le(100000, 4),
    ];
    expect(rcDecodeSpectrum(Uint8List.fromList([...head, ...runs]), 1)!.counts, [0, 0, 200, 199, 1199, 1198, 101198]);
    expect(rcDecodeSpectrum(Uint8List.fromList([...head, ...runs.sublist(0, runs.length - 1)]), 1), isNull);
    expect(rcSpectrumFormat('a=1\nSpecFormatVersion=1\n'), 1);
  });
}
