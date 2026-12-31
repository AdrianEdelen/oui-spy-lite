// Keep the physical input path in this test. WidgetTester.tap bypasses AutoFinger's
// pixel-to-logical conversion, which matters on a head unit reporting 213 dpi.
import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/auto/auto_finger.dart';
import 'package:ouispy_mesh/auto/auto_keyboard.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/views/car_view.dart';

import 'car_harness.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  carTest('projected MENU and BACK across density and display changes', (r) async {
    final t = r.t;
    final screen = CarScreen.I;
    final prior = (screen.keyLeft, screen.dots);
    addTearDown(() {
      screen.key(left: prior.$1, dots: prior.$2);
      t.view.reset();
    });
    screen.casts(true);
    for (final (size, dpi) in const [
      (Size(1190, 700), 160), // simulator
      (Size(1280, 613), 213), // head unit content area
      (Size(962, 460), 160), // logical display at 1x
      (Size(1280, 613), 213),
    ]) {
      final scale = dpi / 160;
      t.view
        ..devicePixelRatio = scale
        ..physicalSize = size;
      screen.key(left: true, dots: scale);
      await r.settle();
      final menu = r.key('car-menu').hitTestable();
      final point = t.getCenter(menu) * scale;
      AutoFinger.I.take('click', [point.dx.roundToDouble(), point.dy.roundToDouble()]);
      await r.settle();
      expect(find.descendant(of: find.byType(CarMenu), matching: find.text('DRIVE')).hitTestable(), findsOneWidget, reason: '$size $dpi');
      AutoKeyboard.back();
      await r.settle();
      expect(menu, findsOneWidget, reason: '$size $dpi');
    }
  }, bare: true);
}
