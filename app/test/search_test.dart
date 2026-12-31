// The shared search: every word must match somewhere, in any field, nested or not; a MAC
// matches with or without its colons, in either case.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/views/search_view.dart';

void main() {
  final drone = haystack({
    'mac': '60:60:1F:AA:BB:CC',
    'id': '1581F5FKD229400Z',
    'op': 'FA3ABC123',
    'faa': {
      'data': {
        'items': [
          {'makeName': 'DJI', 'modelName': 'Mini 4 Pro'},
        ],
      },
    },
  });

  test('any field, nested ones too', () {
    expect(hits(drone, 'mini 4'), isTrue);
    expect(hits(drone, 'FA3ABC'), isTrue);
    expect(hits(drone, 'dji pro'), isTrue);
    expect(hits(drone, 'autel'), isFalse);
  });

  test('every word must match', () {
    expect(hits(drone, 'dji autel'), isFalse);
  });

  test('a MAC with or without colons, any case', () {
    expect(hits(drone, '60:60:1f:aa'), isTrue);
    expect(hits(drone, '60601FAABBCC'), isTrue);
    expect(hits(drone, 'aabbcc'), isTrue);
    expect(hits(drone, 'aa-bb-cc'), isTrue);
  });

  test('an empty query matches everything', () {
    expect(hits(drone, ''), isTrue);
    expect(hits(drone, '   '), isTrue);
  });

  testWidgets('the bar shows a query set from elsewhere, and keeps what is typed', (t) async {
    addTearDown(() => searchQuery.value = '');
    await t.pumpWidget(const MaterialApp(home: Scaffold(body: SearchStrip())));
    String bar() => t.widget<TextField>(find.byType(TextField)).controller!.text;
    searchQuery.value = 'Starbucks WiFi'; // Probes > Most asked for: Filter
    await t.pump();
    expect(bar(), 'Starbucks WiFi');
    await t.enterText(find.byType(TextField), 'home ');
    await t.pump();
    expect(searchQuery.value, 'home');
    expect(bar(), 'home ');
    searchQuery.value = '';
    await t.pump();
    expect(bar(), '');
  });
}
