// Section heads with large text: on a small phone with big text, Sensors > MESH's heads ran off
// the screen (MESH SENSORS ———— NONE HEARD). Now nothing runs off and nothing is cut short: the
// title wraps onto more lines and its rule gives way, and a tag with no room beside the title goes
// under it, at the far edge. At the normal size a head is laid out as before: the title at its own
// width, the rule from 10 past it to 10 short of the tag. In a dialog (IntrinsicWidth) and an
// IntrinsicHeight too.
import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/theme.dart';

// the heads on Sensors (MESH and the Grove port), the widest tags among them
final _heads = [
  SectionHead('Mesh sensors', icon: Ph.broadcast, trailing: const Tag('NONE HEARD', color: C.silk)),
  SectionHead('Caught by mesh sensors', icon: Ph.broadcast, trailing: const Tag('12', color: C.person)),
  SectionHead('Grove port', icon: Ph.plug, trailing: const Tag('NOTHING PLUGGED IN', color: C.silk)),
  const SectionHead('On the port', icon: Ph.plug),
];

Widget _app(Widget body, double text) => MaterialApp(
  theme: buildTheme(),
  builder: (context, child) => MediaQuery(data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(text)), child: child!),
  home: Scaffold(body: body),
);

void _size(WidgetTester t, double w, double h) {
  t.view.physicalSize = Size(w * 2, h * 2);
  t.view.devicePixelRatio = 2;
  addTearDown(t.view.reset);
}

RenderParagraph _para(WidgetTester t, String s) => t.renderObject<RenderParagraph>(find.text(s));
RenderSectionLine _line(WidgetTester t, String s) => t.renderObject<RenderSectionLine>(find.ancestor(of: find.text(s), matching: find.byType(SectionLine)));
Rect _tag(WidgetTester t, String label) => t.getRect(find.ancestor(of: find.text(label), matching: find.byType(Tag)).first);

// one line of the title: its height laid out with all the room it wants
double _oneLine(RenderParagraph p) => p.getMaxIntrinsicHeight(double.infinity);

// every head inside [left]..[right]: no title cut short, and a tag either clear of its title on
// the line or under it
void _fits(WidgetTester t, double left, double right) {
  for (final h in _heads) {
    final title = h.title.toUpperCase();
    final p = _para(t, title);
    expect(p.didExceedMaxLines, isFalse, reason: '$title is never cut short');
    final r = t.getRect(find.text(title));
    expect(r.left, greaterThanOrEqualTo(left - 0.01));
    expect(r.right, lessThanOrEqualTo(right + 0.01), reason: '$title stays on the screen');
    final line = _line(t, title);
    if (h.trailing case Tag(:final label)) {
      final tag = _tag(t, label);
      expect(tag.left, greaterThanOrEqualTo(left - 0.01));
      expect(tag.right, moreOrLessEquals(right, epsilon: 0.01), reason: '$label at the far edge');
      if (line.trailingUnder) {
        expect(tag.top, greaterThanOrEqualTo(r.bottom + RenderSectionLine.underGap - 0.01), reason: '$label under $title');
      } else {
        expect(r.right, lessThanOrEqualTo(tag.left - 10 + 0.01), reason: '$title stops short of $label');
      }
    }
    // a rule only where there is room for one, never over the title
    if (line.rule case final rule?) {
      final origin = line.localToGlobal(Offset.zero);
      expect(origin.dx + rule.left, greaterThanOrEqualTo(r.right + RenderSectionLine.ruleGap - 0.01));
      expect(rule.width, greaterThan(0));
    }
  }
}

void main() {
  for (final text in [1.3, 1.6, 2.0]) {
    testWidgets('a small phone at ${text}x text: every head fits, nothing cut short', (t) async {
      _size(t, 360, 780);
      await t.pumpWidget(_app(ListView(children: _heads), text));
      expect(t.takeException(), isNull, reason: 'no head runs off the screen');
      _fits(t, 18, 360 - 16);
    });
  }

  testWidgets('a narrow column: a long title wraps, a wide tag goes under its title', (t) async {
    _size(t, 412, 915);
    await t.pumpWidget(_app(Align(alignment: Alignment.topLeft, child: SizedBox(width: 260, child: Column(children: _heads))), 1));
    expect(t.takeException(), isNull);
    _fits(t, 18, 260 - 16);
    final caught = _para(t, 'CAUGHT BY MESH SENSORS');
    expect(caught.size.height, greaterThan(_oneLine(caught) + 1), reason: 'the long title wraps');
    expect(_line(t, 'CAUGHT BY MESH SENSORS').trailingUnder, isFalse, reason: 'its count still fits beside it');
    expect(_line(t, 'GROVE PORT').trailingUnder, isTrue, reason: 'NOTHING PLUGGED IN has no room beside it');
    expect(_line(t, 'GROVE PORT').rule, isNotNull, reason: 'the title keeps its rule, the tag under it');
  });

  testWidgets('the normal size: as before, the title at its own width, the rule from 10 past it to 10 short of the tag', (t) async {
    _size(t, 412, 915);
    await t.pumpWidget(_app(ListView(children: _heads), 1));
    expect(t.takeException(), isNull);
    _fits(t, 18, 412 - 16);
    var sideBySide = 0;
    for (final h in _heads) {
      final title = h.title.toUpperCase();
      final line = _line(t, title);
      // where its parts fit side by side, a head is laid out just as the Row laid it out (the test
      // font is wider than the app's, so not every head fits a phone here)
      if (line.getMaxIntrinsicWidth(double.infinity) > line.size.width) continue;
      sideBySide++;
      final p = _para(t, title);
      expect(p.size.height, moreOrLessEquals(_oneLine(p), epsilon: 0.01), reason: '$title on one line');
      expect(p.size.width, closeTo(p.getMaxIntrinsicWidth(double.infinity), 1), reason: '$title at its own width');
      expect(line.trailingUnder, isFalse);
      final rule = line.rule!;
      final origin = line.localToGlobal(Offset.zero);
      final r = t.getRect(find.text(title));
      // the icon, 7, the title
      expect(r.left, moreOrLessEquals(origin.dx + 15 + RenderSectionLine.leadGap, epsilon: 0.01));
      expect(origin.dx + rule.left, moreOrLessEquals(r.right + 10, epsilon: 0.01));
      expect(rule.height, 1);
      expect(rule.center.dy, moreOrLessEquals(line.size.height / 2, epsilon: 0.01));
      final trailing = h.trailing;
      final end = trailing is Tag ? _tag(t, trailing.label).left - 10 : 412 - 16.0;
      expect(origin.dx + rule.right, moreOrLessEquals(end, epsilon: 0.01));
    }
    expect(sideBySide, greaterThanOrEqualTo(3));
  });

  testWidgets('in a dialog (IntrinsicWidth) and an IntrinsicHeight, at 2x text', (t) async {
    _size(t, 360, 780);
    await t.pumpWidget(
      _app(
        Builder(
          builder: (context) => Center(
            child: TextButton(
              onPressed: () => showDialog<void>(
                context: context,
                builder: (_) => AlertDialog(content: Column(mainAxisSize: MainAxisSize.min, children: [_heads[0], _heads[2], _heads[3]])),
              ),
              child: const Text('open'),
            ),
          ),
        ),
        2,
      ),
    );
    await t.tap(find.text('open'));
    await t.pumpAndSettle();
    expect(t.takeException(), isNull, reason: 'heads in a dialog lay out');
    for (final s in ['MESH SENSORS', 'NONE HEARD', 'GROVE PORT', 'NOTHING PLUGGED IN', 'ON THE PORT']) {
      expect(find.text(s), findsOneWidget);
    }
    final dialog = t.getRect(find.byType(AlertDialog));
    for (final s in ['NONE HEARD', 'NOTHING PLUGGED IN']) {
      expect(dialog.contains(_tag(t, s).topLeft) && dialog.contains(_tag(t, s).bottomRight - const Offset(0.01, 0.01)), isTrue, reason: '$s inside the dialog');
    }

    // a new app, not the one with the dialog still open on its navigator
    await t.pumpWidget(const SizedBox());
    await t.pumpWidget(_app(Align(alignment: Alignment.topLeft, child: SizedBox(width: 220, child: IntrinsicHeight(child: _heads[2]))), 2));
    expect(t.takeException(), isNull, reason: 'a head in an IntrinsicHeight lays out');
    final line = _line(t, 'GROVE PORT');
    final head = t.getRect(find.byType(SectionHead));
    expect(head.bottom, greaterThanOrEqualTo(_tag(t, 'NOTHING PLUGGED IN').bottom + 8 - 0.01), reason: 'the head is as tall as its title and the tag under it');
    expect(line.size.height, moreOrLessEquals(line.getMaxIntrinsicHeight(line.size.width), epsilon: 0.01), reason: 'its intrinsic height is the height it lays out to');
  });
}
