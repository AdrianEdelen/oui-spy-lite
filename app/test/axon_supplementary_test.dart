import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/watch.dart';

void main() {
  test('Axon detects on its OUI only: no CID or service rows in the library', () {
    final j = jsonDecode(File('assets/library.json').readAsStringSync()) as Map;
    final rows = [
      for (final g in j['library'] as List)
        for (final r in g['rows'] as List) '${r['t']} ${'${r['id']}'.toUpperCase()}',
    ];
    for (final k in supplementary.keys) {
      expect(rows, isNot(contains(k)));
    }
    final axon = (j['library'] as List).firstWhere((g) => g['key'] == 'axon');
    expect({for (final r in axon['rows'] as List) r['id']}, {'0025DF'});
  });

  test('supporting signals come from the advert info', () {
    expect(supportingSigns({'cid': '034d', 'uuids': ['fc81', '180f']}), hasLength(2));
    expect(supportingSigns({'cid': '08aa', 'uuids': ['fff0']}), isEmpty);
    expect(supportingSigns(null), isEmpty);
  });
}
