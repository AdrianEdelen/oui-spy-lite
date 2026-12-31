// The same Flutter engine presents the phone and the Android Auto display.
// Repositioning the host controls is not a new projection session.
import 'dart:typed_data';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/auto/auto_desk.dart';
import 'package:ouispy_mesh/auto/auto_finger.dart';
import 'package:ouispy_mesh/auto/auto_keyboard.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/main.dart' show ReconPage;
import 'package:ouispy_mesh/views/car_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';

import 'car_harness.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('handoff cancels touches without a tap or a delayed release', (t) async {
    t.view
      ..physicalSize = const Size(1280, 613)
      ..devicePixelRatio = 213 / 160;
    addTearDown(t.view.reset);
    final f = AutoFinger.I;
    addTearDown(f.reset);
    var downs = 0, ups = 0, cancels = 0, taps = 0, holds = 0;
    await t.pumpWidget(
      Listener(
        behavior: HitTestBehavior.opaque,
        onPointerDown: (_) => downs++,
        onPointerUp: (_) => ups++,
        onPointerCancel: (_) => cancels++,
        child: GestureDetector(behavior: HitTestBehavior.opaque, onTap: () => taps++, onLongPress: () => holds++),
      ),
    );
    f.holds.value = true;
    f.take('click', [500, 250]);
    f.reset();
    f.take('scroll', [0, 40]);
    f.reset();
    f.take('scale', [500, 250, 2]);
    f.reset();
    f.reset();
    await t.pump(const Duration(seconds: 1));
    expect((downs, ups, cancels, taps, holds), (4, 0, 4, 0, 0));
    f.take('click', [500, 250]);
    await t.pump();
    expect((downs, ups, cancels, taps, holds), (5, 1, 4, 1, 0));
  });

  carTest('corner changes keep the page and camera, handoff resets transient input', (r) async {
    final t = r.t;
    const ch = MethodChannel('test/head-unit');
    final desk = AutoDesk(ch: ch)..start();
    addTearDown(desk.dispose);
    final finger = AutoFinger.I;
    final screen = CarScreen.I;
    const dots = 213 / 160;
    void resize({required bool car}) {
      t.view
        ..physicalSize = car ? const Size(1280, 613) : const Size(1080, 2340)
        ..devicePixelRatio = car ? dots : 3;
    }

    Future<void> send(String name, Object? arg) async {
      await t.binding.defaultBinaryMessenger.handlePlatformMessage(ch.name, ch.codec.encodeMethodCall(MethodCall(name, arg)), (_) {});
      await r.settle(4);
    }

    Future<void> corner(bool left) => send('corner', {'left': left, 'dots': dots});
    Future<void> click(Finder key) async {
      final at = t.getCenter(key.hitTestable()) * dots;
      await send('finger', {
        'what': 'click',
        'at': Float64List.fromList([at.dx, at.dy]),
      });
    }

    final menu = find.descendant(of: find.byType(CarMenu), matching: find.text('DRIVE')).hitTestable();
    final drive = r.key('car-menu').hitTestable();
    // Start on the phone even when the suite was launched with CAR_CAST.
    await send('whole', false);
    screen.wear(false);
    resize(car: false);
    await r.settle();
    expect(drive, findsNothing);
    resize(car: true);
    await corner(true);
    await send('whole', true);
    await click(r.key('car-camera-pan'));
    expect(WdMapPrefs.I.lock, isFalse);
    await click(drive);
    expect(menu, findsOneWidget);
    await corner(false);
    expect(menu, findsOneWidget);
    expect(WdMapPrefs.I.lock, isFalse);
    await send('leave', null);
    expect(drive, findsOneWidget);

    // Going from full width to a shared screen moves the keys below the
    // page. Keep the draft, the cursor and the first BACK for the keyboard.
    const note = ValueKey('draft');
    await r.push(
      const ReconPage(
        title: 'Notes',
        body: Align(
          alignment: Alignment.topCenter,
          child: TextField(key: note),
        ),
      ),
    );
    final field = find.byKey(note);
    final editor = find.descendant(of: field, matching: find.byType(EditableText));
    await click(field);
    expect(AutoKeyboard.I.open, isTrue);
    AutoKeyboard.I.type('test');
    await r.settle(2);
    final before = t.state<EditableTextState>(editor);
    t.view.physicalSize = const Size(640, 720);
    await corner(true);
    expect(t.state<EditableTextState>(editor), same(before));
    expect(before.widget.focusNode.hasFocus, isTrue);
    AutoKeyboard.I.type(' drive');
    resize(car: true);
    await corner(false);
    expect(t.widget<EditableText>(editor).controller.text, 'test drive');
    await send('leave', null);
    expect(AutoKeyboard.I.open, isFalse);
    expect(field, findsOneWidget);
    await send('leave', null);
    await r.settle();
    expect(drive, findsOneWidget);

    await r.open('SETTINGS');
    final back = r.key('car-back').hitTestable();
    expect(back, findsOneWidget);
    await corner(true);
    expect(back, findsOneWidget);
    expect(t.getRect(back).top, greaterThanOrEqualTo(83.99));
    await click(r.key('car-hold'));
    expect(finger.holds.value, isTrue);
    await send('whole', false);
    resize(car: false);
    await r.settle();
    expect(finger.holds.value, isFalse);
    expect(drive, findsNothing);
    // A final BACK from the old surface should not dismiss the phone page.
    final depth = r.depth;
    expect(depth, greaterThan(1));
    await send('leave', null);
    expect(r.depth, depth);
    for (var i = 0; i < 3; i++) {
      resize(car: true);
      await corner(i.isEven);
      await send('whole', true);
      expect(drive, findsOneWidget);
      expect(WdMapPrefs.I.lock, isTrue);
      await click(drive);
      expect(menu, findsOneWidget);
      await send('whole', false);
      resize(car: false);
      await r.settle();
      expect(drive, findsNothing);
      expect(menu, findsNothing);
    }
  }, bare: true);
}
