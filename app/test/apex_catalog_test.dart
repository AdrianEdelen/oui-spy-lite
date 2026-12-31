import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/watch.dart';
import 'package:shared_preferences/shared_preferences.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  test('APEX adds unique opt-in rules and keeps radio scope', () async {
    SharedPreferences.setMockInitialValues({});
    final w = Watch.I;
    await w.load();
    expect(w.rules, isEmpty);
    final m = jsonDecode(File('assets/apex.json').readAsStringSync());
    final apex = w.library.where((v) => v.key.startsWith('apex-'));
    expect(apex.length, m['library'].length);
    expect(apex.length, greaterThan(0));
    final prefixes = <String>{};
    final ids = <String>{};
    for (final g in w.library.where((g) => !g.key.startsWith('apex-'))) {
      for (final r in g.rows) {
        ids.add('${r.t} ${r.id.toUpperCase()}');
        if (['BEACON', 'PROBE', 'OUI', 'MAC'].contains(r.t)) {
          prefixes.add(r.id.substring(0, 6));
        }
      }
    }
    for (final g in apex) {
      expect(w.vendorState(g), 0);
      for (final r in g.rows) {
        expect(ids.add('${r.t} ${r.id.toUpperCase()}'), isTrue, reason: r.id);
        if (r.t == 'OUI') expect(prefixes.add(r.id), isTrue);
        if (r.forNodes) {
          expect(Rule.parse(r.t, r.id, r.d).$2, isNull, reason: r.id);
        } else if (r.t == 'WIFI-SET') {
          for (final String prefix in m['wifi'][r.id]) {
            expect(prefixes.add(prefix), isTrue);
            expect(r.localHit(true, prefix, ''), isTrue);
            expect(r.localHit(false, prefix, ''), isFalse);
          }
        } else {
          r.localHit(r.t.startsWith('WIFI'), '', 'test');
        }
      }
    }
    final r = Rule('BLE-WORD', 'buds', 'brand');
    expect(r.localHit(false, '', 'Buds2'), isTrue);
    expect(r.localHit(true, '', 'buds'), isFalse);
    expect(r.localHit(false, '', 'earbuds'), isFalse);
    expect(
      Rule('WIFI-GLOB', 'Net.*', 'brand').localHit(true, '', 'NetX3'),
      isFalse,
    );
    final v = apex.first;
    await w.add(v.rows);
    expect(w.vendorState(v), 2);
    await w.remove(v.rows);
    expect(w.rules, isEmpty);
  });
}
