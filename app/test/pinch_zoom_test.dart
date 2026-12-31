// The Feed's pinch: two fingers step the rows bigger or smaller; one finger still scrolls.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/views/pinch_zoom.dart';

void main() {
  testWidgets('two fingers apart grow the rows a step, together shrink them; one finger scrolls', (t) async {
    var level = 1;
    final sc = ScrollController();
    await t.pumpWidget(
      MaterialApp(
        home: StatefulBuilder(
          builder: (context, setState) => PinchZoom(
            level: level,
            onChanged: (z) => setState(() => level = z),
            child: ListView(controller: sc, children: [for (var i = 0; i < 100; i++) SizedBox(height: 50, child: Text('row $i'))]),
          ),
        ),
      ),
    );
    Future<void> twoFingers(double from, double to) async {
      final a = await t.startGesture(Offset(200 - from / 2, 300), pointer: 1);
      final b = await t.startGesture(Offset(200 + from / 2, 300), pointer: 2);
      for (var k = 1; k <= 6; k++) {
        final d = from + (to - from) * k / 6;
        await a.moveTo(Offset(200 - d / 2, 300));
        await b.moveTo(Offset(200 + d / 2, 300));
        await t.pump();
      }
      await a.up();
      await b.up();
      await t.pump();
    }

    await twoFingers(100, 160); // spread: one step bigger
    expect(level, 2);
    await twoFingers(100, 260); // already the biggest: stays
    expect(level, 2);
    await twoFingers(260, 100); // pinch hard: two steps smaller
    expect(level, 0);
    await twoFingers(200, 150); // under a step's worth: nothing
    expect(level, 0);
    final before = sc.offset;
    await t.drag(find.byType(ListView), const Offset(0, -300)); // one finger: the list scrolls
    await t.pump();
    expect(sc.offset, greaterThan(before));
    expect(level, 0);
  });

  test('the steps: compact shows more rows, large fewer', () {
    expect(RowZoom.of(0).padV < RowZoom.of(1).padV && RowZoom.of(1).padV < RowZoom.of(2).padV, isTrue);
    expect(RowZoom.of(0).text < 1 && RowZoom.of(2).text > 1, isTrue);
    expect(RowZoom.of(9).icon, RowZoom.of(2).icon); // clamped
  });
}
