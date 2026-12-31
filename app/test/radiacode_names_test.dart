// The names of the isotope lines on the Radiacode spectrum: every line of those found, every line
// in view when zoomed in, and never two on top of each other.
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/isotopes.dart';
import 'package:ouispy_mesh/views/radiacode_spectrum.dart';

const _full = 3066.0;
const _widths = [280.0, 320.0, 372.0, 868.0, 1340.0]; // plots on phones and desktops

Nuclide _n(String name) => nuclides.firstWhere((n) => n.name.startsWith(name));

void _apart(List<LineName> names, double width, String what) {
  for (var i = 1; i < names.length; i++) {
    expect(names[i].at - names[i - 1].at, greaterThanOrEqualTo(10.4), reason: '$what: ${names[i - 1].nuclide.name} on ${names[i].nuclide.name}');
  }
  for (final n in names) {
    expect(n.at, inInclusiveRange(5, width - 5), reason: what);
  }
}

bool _has(List<LineName> names, Nuclide n, double keV) => names.any((x) => x.nuclide == n && x.keV == keV);

void main() {
  final found = {_n('Co-60'), _n('Th-232'), _n('Cs-137'), _n('K-40'), _n('Am-241')};

  test('the whole range on a phone: every line of each found nuclide is named', () {
    for (final w in _widths) {
      final names = SpectrumPlot.names(0, _full, w, found);
      for (final n in found) {
        for (final (e, _) in n.lines) {
          expect(_has(names, n, e), isTrue, reason: '${n.name} $e at $w');
        }
      }
      expect(_n('Th-232').lines.any((l) => l.$1.round() == 2614 || l.$1.round() == 2615), isTrue);
      _apart(names, w, 'whole at $w');
    }
  });

  test("the whole range: each other nuclide's main line is named too", () {
    for (final w in _widths) {
      final names = SpectrumPlot.names(0, _full, w, const {});
      for (final n in nuclides) {
        expect(_has(names, n, SpectrumPlot.home(n, _full)!), isTrue, reason: '${n.name} at $w');
      }
      _apart(names, w, 'mains at $w');
    }
  });

  test('zoomed in on a region, every line in it is named', () {
    const from = 270.0, to = 400.0;
    for (final w in _widths) {
      final names = SpectrumPlot.names(from, to, w, const {}, zoomed: true);
      for (final n in nuclides) {
        for (final (e, _) in n.lines) {
          if (e >= from && e <= to) expect(_has(names, n, e), isTrue, reason: '${n.name} $e at $w');
        }
      }
      _apart(names, w, 'zoomed at $w');
    }
  });

  test('no two names on each other at any zoom; the found stay when room runs out', () {
    for (final w in [60.0, 120.0, ..._widths]) {
      for (final span in [_full, 1500.0, 600.0, 250.0, SpectrumLook.narrowest]) {
        for (var from = 0.0; from + span <= _full; from += span / 3 + 1) {
          final names = SpectrumPlot.names(from, from + span, w, found, zoomed: span < _full);
          _apart(names, w, '$from+$span at $w');
        }
      }
    }
    // too narrow for them all: only found ones are left
    final few = SpectrumPlot.names(0, _full, 60, found);
    expect(few, isNotEmpty);
    expect(few.every((n) => found.contains(n.nuclide)), isTrue);
    // a very short plot names the found alone
    expect(SpectrumPlot.names(0, _full, 372, found, every: false).every((n) => found.contains(n.nuclide)), isTrue);
  });
}
