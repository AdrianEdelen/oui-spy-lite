// The desktop's keyboard-focus outline (main.dart FocusOutline): round a focused button, never
// round a text field, which shows its own focus (its border lit, the caret). Drawn inside the
// field's border it read as a stray second box (the user, of Chat's line on the Mac).
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/main.dart' show FocusOutline;

bool _outlined(WidgetTester t) => find
    .descendant(of: find.byType(FocusOutline), matching: find.byType(CustomPaint))
    .evaluate()
    .any((e) => (e.widget as CustomPaint).painter.runtimeType.toString() == '_OutlinePainter');

void main() {
  testWidgets('a focused button is outlined, a focused text field is not', (t) async {
    FocusManager.instance.highlightStrategy = FocusHighlightStrategy.alwaysTraditional;
    addTearDown(() => FocusManager.instance.highlightStrategy = FocusHighlightStrategy.automatic);
    final field = FocusNode(), button = FocusNode();
    addTearDown(field.dispose);
    addTearDown(button.dispose);
    await t.pumpWidget(
      MaterialApp(
        builder: (context, child) => FocusOutline(child: child!),
        home: Scaffold(
          body: Column(
            children: [
              SizedBox(width: 300, child: TextField(focusNode: field)),
              TextButton(focusNode: button, onPressed: () {}, child: const Text('Send')),
            ],
          ),
        ),
      ),
    );
    button.requestFocus();
    await t.pump();
    await t.pump();
    expect(_outlined(t), isTrue);

    field.requestFocus();
    await t.pump();
    await t.pump();
    expect(field.hasFocus, isTrue);
    expect(_outlined(t), isFalse);
  });
}
