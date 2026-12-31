// A list's caption stays on the title line at phone widths, with room for both words and the page below.
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'car_town.dart' show loadAppFonts;

void main() {
  testWidgets('right-hand caption above the list on a small phone', (t) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    await t.runAsync(loadAppFonts);
    final m = Model(), s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s));
    addTearDown(t.view.reset);
    t.view.devicePixelRatio = 1;
    for (final (width, scale) in [(320.0, 1.0), (360.0, 1.3), (390.0, 1.5), (320.0, 2.0)]) {
      t.view.physicalSize = Size(width, 740);
      await t.pumpWidget(
        MaterialApp(
          theme: buildTheme(),
          builder: (context, child) => MediaQuery(
            data: MediaQuery.of(context).copyWith(textScaler: TextScaler.linear(scale)),
            child: child!,
          ),
          home: const ReconPage(
            title: 'FREEDRIVER',
            mark: 'freedriver',
            caption: 'Drive Slow Homie',
            body: SizedBox(key: ValueKey('list')),
          ),
        ),
      );
      await t.pump();
      final title = t.getRect(find.text('FREEDRIVER'));
      final caption = t.getRect(find.text('Drive Slow Homie'));
      expect(caption.center.dy, closeTo(title.center.dy, 1));
      expect(caption.left, greaterThan(title.right));
      expect(caption.right, closeTo(width - 16, 1));
      expect(caption.height, greaterThanOrEqualTo(11), reason: 'at $width x $scale');
      expect(caption.bottom, lessThan(t.getTopLeft(find.byKey(const ValueKey('list'))).dy));
    }
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });
}
