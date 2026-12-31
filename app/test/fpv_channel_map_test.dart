// The FPV screen's channel map: every channel in its heat, from what the receiver last measured
// on it, red when it is cold (nothing heard) on one smooth scale up to green when it is hot;
// a flag on each transmitter's channel, the strongest within 20 MHz (its spill onto the channels
// round it none; a stronger one found later takes the flag from those round it; transmitters
// further apart a flag each); a white frame on the tuned one; dark where nothing was measured in
// the last 30 s. On a phone the map is small (low cells, the scale and the marks on one line);
// on a wide window (the Mac app) it sits beside the picture, its cells big enough to name their
// channels and, under the pointer, to say what they heard.
import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/fpv_view.dart';

import 'fpv_fixtures.dart';

var _t = 50000.0;

Widget _body() => MaterialApp(
  theme: buildTheme(),
  debugShowCheckedModeBanner: false,
  home: const Scaffold(body: FpvBody()),
);

/// A channel's cell; [all]: also one built just off screen (a list builds a little past its ends).
Finder _cell(String name, {bool all = false}) => find.byKey(ValueKey('fpv-ch-$name'), skipOffstage: !all);

BoxDecoration _deco(WidgetTester t, String name) => t.widget<Container>(_cell(name)).decoration! as BoxDecoration;

/// A cell's level: the fill up from its foot.
Finder _level(String name) => find.descendant(of: _cell(name), matching: find.byType(ColoredBox));

/// A cell's heat: its level's colour.
Color _heatOf(WidgetTester t, String name) => t.widget<ColoredBox>(_level(name)).color;

/// How high a cell's level stands, of the room inside its frame (0..1).
double _height(WidgetTester t, String name) {
  final frame = (_deco(t, name).border! as Border).top.width;
  return t.getSize(_level(name)).height / (t.getSize(_cell(name)).height - 3 - 2 * frame); // less the margin
}

/// The channels carrying the flag (each cell draws its marks twice: over the dark, over the level).
List<String> _flagged() => [
  for (var ch = 0; ch < 48; ch++)
    if (find.descendant(of: _cell(fpvChannelName(ch), all: true), matching: find.byIcon(PhF.flag)).evaluate().isNotEmpty) fpvChannelName(ch),
];

bool _same(Color a, Color b) => a.toARGB32() == b.toARGB32();

/// A hue on the way from red to green: red's (just under 360) counted from below 0.
double _hue(Color c) {
  final h = HSVColor.fromColor(c).hue;
  return h > 300 ? h - 360 : h;
}

/// Gone, with the receiver's silence timer run out.
Future<void> _done(WidgetTester t) async {
  await t.pumpWidget(const SizedBox());
  await t.pump(const Duration(seconds: 4));
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  final f = Fpv.I;
  late FpvSink sink;
  setUpAll(loadAppFonts);
  void feed(String ch, {int gain = 56, int power = 1, int error = 1, bool scanning = true, int rows = 0, bool survey = false}) =>
      f.feedBytes(linkPacket(linkInfo, 0, 0, fpvInfoPayload(fpvCh(ch), gain: gain, power: power, error: error, scanning: scanning, rows: rows, survey: survey)));
  setUp(() {
    Fpv.debugNow = () => _t;
    Fpv.warmupS = 0; // these feed packets at once: no start-up quiet (its own test below)
    f.survey.clear();
    f.surveyT.clear();
    sink = FpvSink();
    f.attach(sink);
  });
  tearDown(() => Fpv.debugNow = null);

  test('the receiver starting (FPV opened, or packets after a silence) puts only what is cold on the map: its gain settles and it locks on noise for a moment, which flagged a channel with no transmitter', () {
    Fpv.warmupS = fpvWarmupS;
    _t += 60; // a silence: the next packet is the receiver starting
    feed('R2', gain: 20, power: 40, error: 0, rows: 168, scanning: false); // a lock on noise, gain unsettled
    feed('E1', gain: 22, power: 30, error: 0);
    feed('B4', gain: 56, power: 1); // nothing there: shown cold at once
    expect(f.measured(fpvCh('R2')), isNull, reason: 'a strong reading is not kept while it starts');
    expect(f.measured(fpvCh('B4')), isNotNull, reason: 'a cold one is');
    expect(f.flagged(), isEmpty, reason: 'no flag from its first seconds');
    _t += 2;
    feed('R2', gain: 30, power: 30, error: 0);
    expect(f.flagged(), isEmpty, reason: 'still starting');
    _t += fpvWarmupS;
    feed('R2', gain: 56, power: 1);
    expect(f.measured(fpvCh('R2')), isNotNull, reason: 'measured once it has settled');
    expect(f.flagged(), isEmpty, reason: 'and empty: nothing on the air');
    feed('A1', gain: 34, power: 84, error: 0);
    expect([for (final s in f.flagged()) s.channelName], ['A1'], reason: 'a real transmitter after: flagged');
  });

  test('the heat runs red (cold) through orange and yellow (halfway) to green (hot), bright all the way, never through blue', () {
    expect(fpvHeat(0), C.red);
    expect(fpvHeat(1), C.green);
    expect(fpvHeat(-1), C.red);
    expect(fpvHeat(2), C.green);
    expect(fpvHeat(double.nan), C.red);
    expect(_hue(fpvHeat(0.25)), closeTo(27, 3), reason: 'orange a quarter of the way');
    expect(_hue(fpvHeat(0.5)), closeTo(60, 1), reason: 'yellow halfway');
    var last = _hue(C.red);
    for (var k = 1; k <= 100; k++) {
      final c = HSVColor.fromColor(fpvHeat(k / 100));
      final h = _hue(fpvHeat(k / 100));
      expect(h, greaterThan(last), reason: 'warmer at ${k / 100}');
      expect(h, lessThanOrEqualTo(_hue(C.green) + 0.5));
      expect(c.saturation, greaterThan(0.65), reason: 'never greyed out at ${k / 100}');
      expect(c.value, greaterThan(0.9), reason: 'never dimmed at ${k / 100}');
      last = h;
    }
  });

  testWidgets('every channel in its heat: red where nothing was heard, warmer as its signal rises, green where it is strong, filled as high as its signal; the flag on the transmitter\'s channel, not its spill, named over the map; the tuned one framed white; dark where nothing was measured in the last 30 s; a tap tunes', (t) async {
    fpvSize(t, 412, 1600, 2.625); // a phone's width, tall enough for the whole screen
    // L8 measured 40 s ago (stale); then E1 empty, R7 a carrier far off, B8 a neighbour's
    // carrier, and A1 a picture in sync, the receiver stopped there (tuned)
    feed('L8', power: 40, gain: 40);
    _t += 40;
    feed('E1');
    feed('R7', gain: 50, power: 18);
    feed('B8', gain: 36, power: 70, error: 7);
    feed('A1', gain: 34, power: 84, error: 0, scanning: false, rows: 168);
    await t.pumpWidget(_body());
    await t.pump();

    expect(find.text('CHANNEL MAP'), findsOneWidget);
    for (var ch = 0; ch < 48; ch++) {
      expect(_cell(fpvChannelName(ch)), findsOneWidget, reason: 'a cell for ${fpvChannelName(ch)}');
    }
    double sig(String n) => f.measured(fpvCh(n))!.signal;
    // cold: red; then warmer by signal, up to green
    expect(sig('E1'), 0);
    expect(_same(_heatOf(t, 'E1'), C.red), isTrue);
    for (final n in ['R7', 'B8', 'A1']) {
      expect(_same(_heatOf(t, n), fpvHeat(sig(n))), isTrue, reason: '$n in its heat');
    }
    expect(sig('R7'), lessThan(sig('B8')));
    expect(sig('B8'), lessThan(sig('A1')));
    expect(_hue(_heatOf(t, 'E1')), lessThan(_hue(_heatOf(t, 'R7'))));
    expect(_hue(_heatOf(t, 'R7')), lessThan(_hue(_heatOf(t, 'B8'))));
    expect(_hue(_heatOf(t, 'B8')), lessThan(_hue(_heatOf(t, 'A1'))));
    expect(_hue(_heatOf(t, 'A1')), greaterThan(130), reason: 'a strong picture reads green');
    // each filled as high as its signal, a cold one a sliver (its red still shows)
    for (final n in ['R7', 'B8', 'A1']) {
      expect(_height(t, n), closeTo(sig(n), 0.03), reason: '$n filled to its signal');
    }
    expect(_height(t, 'E1'), allOf(greaterThan(0.04), lessThan(0.1)));
    // its signal in percent, white over the dark and dark over the level (one copy each, each
    // clipped to its part); none on a cold one
    for (final n in ['A1', 'R7']) {
      final says = find.descendant(of: _cell(n), matching: find.text('${(sig(n) * 100).round()}'));
      expect({for (final w in t.widgetList<Text>(says)) w.style!.color}, {C.text, C.bg}, reason: '$n says its signal');
    }
    expect(find.descendant(of: _cell('E1'), matching: find.byType(Text)), findsNothing);
    // one flag: A1's, named over the map in its heat (R7, 15 MHz off, is its spill); no other
    // marks at all
    expect(_flagged(), ['A1']);
    final head = t.widget<Text>(find.descendant(of: find.byKey(const ValueKey('fpv-flag-A1')), matching: find.byType(Text)));
    expect(head.data, 'A1  5865 MHz');
    expect(_same(head.style!.color!, fpvHeat(sig('A1'))), isTrue);
    for (final n in ['E1', 'R7', 'B8']) {
      expect(find.descendant(of: _cell(n), matching: find.byType(Icon)), findsNothing, reason: '$n carries no mark');
    }
    // the tuned one framed white; the others in their heat
    final tuned = _deco(t, 'A1').border! as Border;
    expect((tuned.top.color, tuned.top.width), (C.text, 2));
    expect(_same((_deco(t, 'R7').border! as Border).top.color.withValues(alpha: 1), fpvHeat(sig('R7'))), isTrue);
    // not measured (L8 40 s ago, R1 never): dark, no heat
    expect(f.measured(fpvCh('L8')), isNull);
    for (final n in ['L8', 'R1']) {
      expect(_deco(t, n).color, C.panel, reason: '$n not measured');
      expect((_deco(t, n).border! as Border).top.color, C.silkLine);
      expect(_level(n), findsNothing, reason: '$n has no level');
    }
    // the scale and the marks on one line under the map; no hover text on a phone
    expect(find.text('COLD'), findsOneWidget);
    expect(find.text('HOT'), findsOneWidget);
    final marks = find.textContaining(' transmitter  ');
    expect(marks, findsOneWidget);
    expect(t.getRect(marks).center.dy, closeTo(t.getRect(find.text('COLD')).center.dy, 2));
    expect(find.byType(Tooltip), findsNothing);

    await t.ensureVisible(_cell('R7'));
    await t.pump();
    await t.tap(_cell('R7'));
    await t.tap(find.byKey(const ValueKey('fpv-flag-A1')));
    expect(sink.sent, containsAllInOrder(['fpv chan R7', 'fpv chan A1']));
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('a flag on each transmitter\'s channel: its spill round it none; flagged before its own channel is measured, the spill gives the flag to it when a sweep finds it; transmitters further apart a flag each, all named over the map; a channel not measured for 30 s loses it; a neighbour\'s carrier never has it; nothing on the air, no flag', (t) async {
    fpvSize(t, 412, 1600, 2.625);
    await t.pumpWidget(_body());
    // a transmitter on R2: its spill on E1 (10 MHz off) is not flagged
    feed('E1', gain: 53, power: 10);
    feed('R2', gain: 46, power: 30, error: 0);
    await t.pump();
    expect(_flagged(), ['R2']);
    expect(find.text('R2  5695 MHz'), findsOneWidget);
    // a second one, on A1, its own channel not measured yet: its spill on B7 (18 MHz under it) and
    // E5 (20 over), 38 apart, each the strongest round it so far, so each flagged
    feed('B7', gain: 53, power: 11);
    feed('E5', gain: 54, power: 10);
    await t.pump();
    expect(_flagged(), ['R2', 'B7', 'E5']);
    // the sweep finds A1, stronger: the two go and the flag lands on A1; R2 keeps its own, both
    // named over the map, the strongest first; B7 and E5 keep their heat
    feed('A1', gain: 34, power: 84, error: 0, survey: true);
    await t.pump();
    expect(_flagged(), ['R2', 'A1']);
    expect(_level('B7'), findsOneWidget);
    expect([for (final s in f.flagged()) s.channelName], ['A1', 'R2']);
    expect(find.text('A1 5865'), findsOneWidget);
    expect(find.text('R2 5695'), findsOneWidget);
    expect(t.getRect(find.byKey(const ValueKey('fpv-flag-A1'))).left, lessThan(t.getRect(find.byKey(const ValueKey('fpv-flag-R2'))).left));
    // more of A1's spill (F7 5 MHz off, R7 15) changes nothing
    feed('F7', gain: 44, power: 40);
    feed('R7', gain: 50, power: 18);
    await t.pump();
    expect(_flagged(), ['R2', 'A1']);
    // a neighbour's carrier stronger still is not a transmitter's channel: no flag there
    feed('B8', gain: 30, power: 120, error: 7);
    await t.pump();
    expect(f.measured(fpvCh('B8'))!.signal, greaterThan(f.measured(fpvCh('A1'))!.signal));
    expect(_flagged(), ['R2', 'A1']);
    // A1 and what is round it not measured again for over 30 s while R2 is: R2's flag only
    _t += 20;
    feed('R2', gain: 46, power: 30, error: 0);
    _t += 11;
    await t.pump();
    expect(f.measured(fpvCh('A1')), isNull);
    expect(_flagged(), ['R2']);
    expect(find.text('R2  5695 MHz'), findsOneWidget);
    // R2 and E1 gone quiet: nothing on the air, no flag and no name over the map
    feed('R2');
    feed('E1');
    await t.pump();
    expect(_flagged(), isEmpty);
    expect(find.byKey(const ValueKey('fpv-flag-R2')), findsNothing);
    expect(t.takeException(), isNull);
    await _done(t);
  });

  testWidgets('a new measurement glides the heat along the scale, never through a dull mix of red and green', (t) async {
    fpvSize(t, 412, 1600, 2.625);
    feed('F4');
    await t.pumpWidget(_body());
    await t.pump();
    expect(_same(_heatOf(t, 'F4'), C.red), isTrue);
    feed('F4', gain: 34, power: 84, error: 0);
    await t.pump();
    final hues = <double>[];
    final levels = <double>[];
    for (var k = 0; k < 8; k++) {
      await t.pump(const Duration(milliseconds: 50));
      final c = _heatOf(t, 'F4');
      hues.add(_hue(c));
      levels.add(_height(t, 'F4'));
      expect(HSVColor.fromColor(c).saturation, greaterThan(0.65), reason: 'bright on the way');
    }
    for (var k = 1; k < hues.length; k++) {
      expect(hues[k], greaterThanOrEqualTo(hues[k - 1]));
      expect(levels[k], greaterThanOrEqualTo(levels[k - 1]), reason: 'the level rises');
    }
    expect(levels.first, lessThan(levels.last), reason: 'it moved');
    await t.pump(const Duration(milliseconds: 400));
    expect(_same(_heatOf(t, 'F4'), fpvHeat(f.measured(fpvCh('F4'))!.signal)), isTrue, reason: 'it lands on the measurement');
    await _done(t);
  });

  testWidgets('a wide window (the Mac app): the map beside the picture, all of it on screen; each cell names its channel, and says what it heard under the pointer', (t) async {
    debugDefaultTargetPlatformOverride = TargetPlatform.macOS;
    try {
      fpvSize(t, 1348, 820, 1); // a 1440 x 900 window, less the rail and the header
      f.setEnabled(true, watch: true);
      fpvFeedPass(f, (s) => _t += s);
      await t.pumpWidget(_body());
      await t.pump();
      final picture = t.getRect(find.byType(AspectRatio).first);
      final map = t.getRect(find.text('CHANNEL MAP'));
      expect(map.left, greaterThan(picture.right), reason: 'the map beside the picture');
      expect(map.top, lessThan(picture.top), reason: 'level with the top of the picture');
      expect(t.getRect(_cell('L8')).bottom, lessThan(820), reason: 'the whole map on screen');
      expect(t.getSize(_cell('A1')).height, greaterThan(46), reason: 'big cells on a wide window');
      // its name over the dark and over the level, each copy clipped to its part
      expect(find.descendant(of: _cell('A1'), matching: find.text('A1')), findsNWidgets(2));
      expect(find.descendant(of: _cell('L3'), matching: find.text('L3')), findsNWidgets(2));
      final tips = [
        for (var ch = 0; ch < 48; ch++) t.widget<Tooltip>(find.ancestor(of: _cell(fpvChannelName(ch)), matching: find.byType(Tooltip)).first).message!,
      ];
      expect(tips, contains('A1  5865 MHz\nsignal ${(f.measured(fpvCh('A1'))!.signal * 100).round()}%, a transmitter\'s channel'));
      expect(tips, contains('R2  5695 MHz\nsignal ${(f.measured(fpvCh('R2'))!.signal * 100).round()}%, a transmitter\'s channel'));
      expect(tips, contains('B8  5866 MHz\nsignal ${(f.measured(fpvCh('B8'))!.signal * 100).round()}%'));
      expect(tips, contains('L3  5436 MHz\ncold: nothing heard'));
      expect(t.takeException(), isNull);
      f.setEnabled(false, watch: true);
      await _done(t);
    } finally {
      debugDefaultTargetPlatformOverride = null;
    }
  });

  testWidgets('a narrow phone: the map fits, every cell whole, nothing cut short', (t) async {
    fpvSize(t, 360, 780, 3);
    fpvFeedPass(f, (s) => _t += s);
    await t.pumpWidget(_body());
    await t.pump();
    await t.ensureVisible(_cell('L8', all: true));
    await t.pump();
    expect(t.takeException(), isNull, reason: 'no overflow');
    for (var ch = 0; ch < 48; ch++) {
      final r = t.getRect(_cell(fpvChannelName(ch)));
      expect(r.width, greaterThan(30));
      expect(r.right, lessThanOrEqualTo(360 - 16));
    }
    await _done(t);
  });
}
