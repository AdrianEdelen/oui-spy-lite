// Pure helpers behind the audit fixes: the filter CRC on non-ASCII descriptions, the
// console's secret masking, the wardrive plan key and the unknown-board refusal.
import 'dart:convert';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/firmware.dart';
import 'package:ouispy_mesh/data/watch.dart';
import 'package:ouispy_mesh/views/console_view.dart' as console;
import 'package:ouispy_mesh/views/fleet_control_view.dart';
import 'package:ouispy_mesh/views/node_filters_view.dart';

void main() {
  test('encodeFilters takes a non-ASCII description as the node holds it', () {
    final fs = [
      {'t': 'OUI', 'id': '00:25:DF', 'd': 'Axon café'},
    ];
    final b = encodeFilters(fs); // used to throw (ascii.encode)
    final d = utf8.encode('Axon café');
    expect(b.sublist(0, 4), [typeCode['OUI']!, 0, 8, d.length]);
    expect(b.sublist(12), d);
    expect(filtersCrc(fs), hasLength(8));
    // cut at 48 bytes, as the node cuts it for its CRC
    final long = encodeFilters([
      {'t': 'NAME', 'id': 'x', 'd': 'é' * 40},
    ]);
    expect(long[3], 48);
    // control characters the node refuses are dropped; an id that is all non-ASCII is skipped
    expect(encodeFilters([
      {'t': 'NAME', 'id': 'x', 'd': 'a\tb'},
    ])[3], 2);
    expect(encodeFilters([
      {'t': 'NAME', 'id': 'ü', 'd': ''},
    ]), isEmpty);
  });

  test('console masks an MQTT pw=', () {
    expect(console.redact('mqtt en=1 ssid=home pw=hunter2 host=x'), 'mqtt en=1 ssid=home pw=**** host=x');
    expect(console.redact('mqtt pwd=hunter2'), 'mqtt pwd=****');
  });

  test('a wardriver reporting 1-13 is on the "all" plan', () {
    expect(planKey('1-13'), 'all');
    expect(planKey('1, 6, 11'), '1,6,11');
    expect(planKey('1-11'), '1-11');
  });

  test('no image goes on a node whose build is unknown', () {
    expect(boardError('detector', ' ', 'AD5484'), contains('read its status first'));
  });
}
