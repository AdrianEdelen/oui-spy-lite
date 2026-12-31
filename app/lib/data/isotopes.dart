// Which nuclides a gamma spectrum of a small CsI(Tl) detector looks like (the Radiacode 110's:
// 8.4 % wide at 662 keV). Peaks are found with a filter their own width, then matched against each
// nuclide's gamma lines. This is a field aid, never an assay: lines closer than the detector can
// separate are one peak, and a weak or shielded source shows none.
import 'dart:math' as math;

import 'radiacode.dart';

/// Full width at half maximum (keV) of a peak at [keV].
double peakWidth(double keV) => 0.084 * math.sqrt(662 * math.max(keV, 20));

class Peak {
  const Peak(this.keV, this.net, this.significance);

  /// Its energy, the counts above what is around it, and how many standard deviations that is.
  final double keV, net, significance;
}

class Nuclide {
  const Nuclide(this.name, this.what, this.lines, {this.need = const []});
  final String name, what;

  /// (keV, gammas per decay).
  final List<(double, double)> lines;

  /// Lines of which each must be seen; empty: the strongest.
  final List<double> need;
}

const nuclides = <Nuclide>[
  Nuclide('Am-241', 'smoke detectors', [(59.5, 0.36)]),
  Nuclide('Co-57', 'calibration source', [(122.1, 0.86), (136.5, 0.11)]),
  Nuclide('Tc-99m', 'medical tracer', [(140.5, 0.89)]),
  Nuclide('Ba-133', 'calibration source', [(81, 0.33), (302.9, 0.18), (356, 0.62)], need: [356, 81]),
  Nuclide('Lu-176', 'LSO / LYSO crystals', [(201.8, 0.78), (306.8, 0.94)], need: [201.8, 306.8]),
  Nuclide('I-131', 'medical treatment', [(284.3, 0.06), (364.5, 0.82), (637, 0.07)]),
  Nuclide('Ir-192', 'industrial radiography', [(308, 0.30), (316.5, 0.83), (468, 0.48)], need: [316.5, 468]),
  Nuclide('F-18 / positrons', 'medical tracer, annihilation', [(511, 1.93)]),
  Nuclide('Cs-137', 'sources, fallout', [(661.7, 0.85)]),
  Nuclide('Mn-54', 'activation', [(834.8, 1.0)]),
  Nuclide('Na-22', 'calibration source', [(511, 1.80), (1274.5, 1.0)], need: [511, 1274.5]),
  Nuclide('Co-60', 'industrial source', [(1173.2, 1.0), (1332.5, 1.0)], need: [1173.2, 1332.5]),
  Nuclide('Eu-152', 'calibration source', [(121.8, 0.285), (344.3, 0.266), (778.9, 0.129), (964.1, 0.145), (1112, 0.136), (1408, 0.21)], need: [121.8, 344.3, 1408]),
  Nuclide('K-40', 'potassium: salt, rock, food', [(1460.8, 0.107)]),
  Nuclide('Ra-226 series', 'radium, uranium ore, radon', [(242, 0.073), (295.2, 0.184), (351.9, 0.356), (609.3, 0.455), (1120.3, 0.149), (1764.5, 0.153)], need: [351.9, 609.3]),
  Nuclide('Th-232 series', 'thorium: lantern mantles, old lenses', [(238.6, 0.436), (338.3, 0.113), (583.2, 0.30), (911.2, 0.258), (969, 0.158), (2614.5, 0.36)], need: [238.6, 583.2]),
];

class Match {
  const Match(this.nuclide, this.score, this.peaks);
  final Nuclide nuclide;

  /// 0..1: the share of its lines' expected strength that is there.
  final double score;
  final List<Peak> peaks;
  bool get likely => score >= 0.75;
}

/// The counts with [background] taken away, scaled to the same time; and the variance of each.
(List<double>, List<double>) netCounts(RcSpectrum s, RcSpectrum? background) {
  final k = background == null || background.seconds <= 0 || background.counts.length != s.counts.length ? 0.0 : s.seconds / background.seconds;
  final y = <double>[], v = <double>[];
  for (var i = 0; i < s.counts.length; i++) {
    final b = k == 0 ? 0 : background!.counts[i];
    y.add(s.counts[i] - k * b);
    v.add(s.counts[i] + k * k * b);
  }
  return (y, v);
}

/// The peaks that stand [threshold] standard deviations out.
List<Peak> findPeaks(RcSpectrum s, {RcSpectrum? background, double threshold = 5}) {
  final (y, v) = netCounts(s, background);
  final n = y.length;
  final sig = List<double>.filled(n, 0), net = List<double>.filled(n, 0), width = List<double>.filled(n, 0);
  for (var c = 0; c < n; c++) {
    final e = s.energy(c), per = s.energy(c + 1) - e;
    if (e < 40 || per <= 0) continue;
    final half = peakWidth(e) / per / 2;
    // the middle, as wide as the peak, against a flank each side half as wide: the same number
    // of channels each way, so a level or sloping floor comes to nothing
    final m = math.max(1, half.round()), f = math.max(1, half.round());
    final lo = c - m - 2 * f, hi = c + m + 2 * f;
    if (lo < 0 || hi >= n) continue;
    final weight = (2 * m + 1) / (2 * f);
    var sum = 0.0, variance = 0.0;
    for (var i = c - m; i <= c + m; i++) {
      sum += y[i];
      variance += v[i];
    }
    for (var k = 1; k <= f; k++) {
      for (final i in [c - m - f ~/ 2 - k, c + m + f ~/ 2 + k]) {
        sum -= weight * y[i];
        variance += weight * weight * v[i];
      }
    }
    sig[c] = sum / math.sqrt(variance + 1);
    net[c] = sum;
    width[c] = 2.0 * m;
  }
  final out = <Peak>[];
  for (var c = 1; c < n - 1; c++) {
    if (sig[c] < threshold || net[c] < 20) continue;
    final r = math.max(1, width[c].round());
    var top = true;
    for (var i = math.max(0, c - r); i <= math.min(n - 1, c + r); i++) {
      if (sig[i] > sig[c] || (sig[i] == sig[c] && i < c)) top = false;
    }
    if (!top) continue;
    // where between channels: a parabola over the filter's top
    final d = sig[c - 1] - 2 * sig[c] + sig[c + 1];
    final off = d == 0 ? 0.0 : (0.5 * (sig[c - 1] - sig[c + 1]) / d).clamp(-1.0, 1.0);
    out.add(Peak(s.energy(c + off), net[c], sig[c]));
  }
  return out;
}

/// How far a peak may sit from a line and still be it.
double _slack(double keV) => math.max(8, 0.4 * peakWidth(keV));

Peak? _near(List<Peak> peaks, double keV) {
  Peak? best;
  for (final p in peaks) {
    if ((p.keV - keV).abs() <= _slack(keV) && (best == null || (p.keV - keV).abs() < (best.keV - keV).abs())) best = p;
  }
  return best;
}

/// The nuclides [peaks] look like, best first. A nuclide whose every peak a better one already
/// explains is left out.
List<Match> identify(List<Peak> peaks) {
  // roughly how much of each energy a small crystal catches
  double caught(double e) => math.min(1.0, math.pow(150 / e, 1.1).toDouble());
  final all = <Match>[];
  for (final n in nuclides) {
    final strongest = n.lines.reduce((a, b) => a.$2 * caught(a.$1) >= b.$2 * caught(b.$1) ? a : b).$1;
    final need = n.need.isEmpty ? [strongest] : n.need;
    if (need.any((e) => _near(peaks, e) == null)) continue;
    var seen = 0.0, expected = 0.0;
    final hit = <Peak>[];
    for (final (e, i) in n.lines) {
      final w = i * caught(e);
      expected += w;
      final p = _near(peaks, e);
      if (p != null) {
        seen += w;
        if (!hit.contains(p)) hit.add(p);
      }
    }
    final score = seen / expected;
    if (score >= 0.5) all.add(Match(n, score, hit));
  }
  // more peaks explained first, then the fuller match, then the one nearer its lines
  double miss(Match m) => m.peaks.map((p) => m.nuclide.lines.map((l) => (l.$1 - p.keV).abs() / peakWidth(p.keV)).reduce(math.min)).reduce((a, b) => a + b) / m.peaks.length;
  all.sort((a, b) {
    if (a.peaks.length != b.peaks.length) return b.peaks.length - a.peaks.length;
    final s = b.score.compareTo(a.score);
    return s != 0 ? s : miss(a).compareTo(miss(b));
  });
  final out = <Match>[], used = <Peak>{};
  for (final m in all) {
    if (m.peaks.every(used.contains)) continue;
    out.add(m);
    used.addAll(m.peaks);
  }
  return out;
}
