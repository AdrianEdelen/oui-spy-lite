import 'dart:io';

import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/fpv.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/fpv_view.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  testWidgets('a real C5 scanning fills in every channel it passes, each one cold on the channel map (nothing on the air), and shows no static', (t) async {
    // 6 s of a C5 VRX scanning with nothing on the air (USB capture)
    final bytes = File('test/c5scan.bin').readAsBytesSync();
    final f = Fpv.I;
    f.survey.clear();
    f.surveyT.clear();
    var now = 2000.0;
    Fpv.debugNow = () => now;
    const chunk = 4096;
    for (var o = 0; o < bytes.length; o += chunk) {
      f.feedBytes(bytes.sublist(o, o + chunk > bytes.length ? bytes.length : o + chunk));
      now += 6.0 * chunk / bytes.length;
    }
    expect(f.info, isNotNull);
    expect(f.info!.scanning, isTrue);
    expect(f.survey.length, greaterThanOrEqualTo(40), reason: 'a full pass is ~2.5 s');
    expect(fpvShowPicture(f), isFalse);

    // the channel map: every channel the scan passed lit cold red, a sliver of level and no
    // number; one it did not pass, dark
    t.view.physicalSize = const Size(412 * 2.625, 1600 * 2.625);
    t.view.devicePixelRatio = 2.625;
    addTearDown(t.view.reset);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: FpvBody())));
    await t.pump();
    var lit = 0;
    for (var ch = 0; ch < 48; ch++) {
      final cell = find.byKey(ValueKey('fpv-ch-${fpvChannelName(ch)}'));
      expect(cell, findsOneWidget);
      final level = find.descendant(of: cell, matching: find.byType(ColoredBox));
      final s = f.measured(ch);
      if (s == null) {
        expect(level, findsNothing, reason: '${fpvChannelName(ch)} not passed: dark');
        continue;
      }
      lit++;
      expect(s.signal, 0, reason: '${fpvChannelName(ch)}: nothing on the air');
      expect(t.widget<ColoredBox>(level).color, C.red, reason: '${fpvChannelName(ch)} cold');
      expect(t.getSize(level).height, lessThan(t.getSize(cell).height * 0.12), reason: 'a sliver');
      expect(find.descendant(of: cell, matching: find.byType(Text)), findsNothing, reason: 'no number while nothing is heard');
    }
    expect(lit, greaterThanOrEqualTo(40));
    expect(t.takeException(), isNull);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 4)); // the receiver's silence timer
    Fpv.debugNow = null;
  });
}
