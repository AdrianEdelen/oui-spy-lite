import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/icons.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/map_layers.dart';
import 'package:ouispy_mesh/views/map_view.dart' show ArtPin;

void main() {
  testWidgets("every self and node icon draws, from the board's art", (t) async {
    await t.pumpWidget(
      MaterialApp(
        home: Wrap(children: [for (final id in meIcons.keys) MeBadge(icon: id, size: 30)]),
      ),
    );
    expect(t.takeException(), isNull);
    expect(find.byType(ArtPin), findsNWidgets(meIcons.length));
    expect(meIconId('dot'), 'hawk'); // no plain dot any more
    expect(meIconId('ninja'), 'hawk');
    expect(meIconId('ghost'), 'hawk');
    expect(meIconId('car'), 'car'); // an old car pick is the board-art car now
    expect(nodeIconId('ninja'), 'skull');
  });

  test('labels have icons', () {
    expect(iconFor('Firmware'), Ph.cpu);
    expect(iconFor(' mac '), Ph.fingerprint);
    expect(iconFor('nothing like this'), isNull);
  });
}
