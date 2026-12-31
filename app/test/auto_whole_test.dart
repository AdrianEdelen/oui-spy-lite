// The whole app on a car's own screen through Android Auto (AutoWhole.kt): what the car tells of fingers made fingers again
// (auto_finger.dart), the keys to type with (auto_keyboard.dart), the windows on the drive's map (car_windows.dart), and no
// moving picture while the car rolls (car_parked.dart).
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/auto/auto_finger.dart';
import 'package:ouispy_mesh/auto/auto_keyboard.dart';
import 'package:ouispy_mesh/data/car_parked.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/car_view.dart';
import 'package:ouispy_mesh/views/car_windows.dart';

import 'car_harness.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a tap, a drag, a throw and a pinch', (t) async {
    t.view
      ..devicePixelRatio = 2
      ..physicalSize = const Size(1600, 960);
    addTearDown(t.view.reset);
    var taps = 0;
    final list = ScrollController(), scales = <double>[];
    var pinch = false;
    late StateSetter set;
    await t.pumpWidget(
      MaterialApp(
        home: StatefulBuilder(
          builder: (_, s) {
            set = s;
            return pinch
                ? GestureDetector(onScaleUpdate: (d) => scales.add(d.scale), child: const ColoredBox(color: Colors.black))
                : ListView(controller: list, children: [for (var i = 0; i < 99; i++) SizedBox(height: 60, child: TextButton(onPressed: () => taps += i, child: Text('$i')))]);
          },
        ),
      ),
    );
    final f = AutoFinger.I;
    f.take('click', [800, 2 * 150]); // (row 2, in the car's dots)
    await t.pump();
    expect(taps, 2);
    f.take('scroll', [0, 100]);
    f.take('scroll', [0, 100]);
    await t.pump();
    expect(list.offset, closeTo(100, 22), reason: 'it goes as far as the finger did');
    await t.pump(const Duration(milliseconds: 200));
    final at = list.offset;
    await t.pumpAndSettle();
    expect(list.offset, closeTo(at, 1), reason: 'the finger came off standing');
    f.take('scroll', [0, 60]);
    f.take('fling', [0, -4000]);
    await t.pumpAndSettle();
    expect(list.offset, greaterThan(at + 200), reason: 'thrown on');
    expect(taps, 2, reason: 'no drag is a tap');
    set(() => pinch = true);
    await t.pump();
    f.take('scale', [800, 480, 1.5]);
    f.take('scale', [800, 480, 1.4]);
    await t.pump(const Duration(milliseconds: 300));
    expect(scales.reduce(math.max), greaterThan(1.1));
  });

  testWidgets('a hold, and a drag in the list that can go', (t) async {
    t.view
      ..devicePixelRatio = 1
      ..physicalSize = const Size(1280, 720);
    addTearDown(t.view.reset);
    final left = ScrollController(), right = ScrollController();
    var taps = 0, holds = 0;
    Widget list(ScrollController c, int n) => ListView(
      controller: c,
      children: [for (var i = 0; i < n; i++) InkWell(onTap: () => taps++, onLongPress: () => holds++, child: SizedBox(height: 60, child: Text('$i')))],
    );
    await t.pumpWidget(
      MaterialApp(
        home: Material(child: Row(children: [SizedBox(width: 500, child: list(left, 40)), Expanded(child: list(right, 16))])),
      ),
    );
    final f = AutoFinger.I;
    Future<void> drag(double dy) async {
      f.take('scroll', [0, dy]);
      await t.pump(const Duration(milliseconds: 200));
      await t.pumpAndSettle();
    }

    f.holds.value = true;
    f.take('click', [900, 300]);
    await t.pump(const Duration(seconds: 1));
    expect((taps, holds, f.holds.value), (0, 1, false));
    f.take('click', [900, 300]);
    await t.pump();
    expect((taps, holds), (1, 1));
    await drag(100);
    expect((left.offset, right.offset > 50), (0, true), reason: 'the list last tapped in');
    await drag(400);
    expect(right.offset, right.position.maxScrollExtent);
    await drag(100);
    expect(left.offset, greaterThan(50), reason: 'the other one is at its end');
    f.take('click', [200, 300]);
    await t.pump();
    await drag(-60);
    expect(left.offset, lessThan(90));
    expect(right.offset, right.position.maxScrollExtent);
  });

  testWidgets('the keys type where the cursor is, and go with the field', (t) async {
    t.view
      ..devicePixelRatio = 1
      ..physicalSize = const Size(1280, 720);
    addTearDown(t.view.reset);
    AutoKeyboard.put();
    addTearDown(AutoKeyboard.take);
    final c = TextEditingController(), n = TextEditingController();
    var sent = '';
    await t.pumpWidget(
      MaterialApp(
        builder: (_, child) => AutoKeys(child: child!),
        home: Scaffold(
          body: Column(
            children: [
              TextField(key: const ValueKey('a'), controller: c, onSubmitted: (s) => sent = s),
              TextField(key: const ValueKey('n'), controller: n, keyboardType: TextInputType.number),
            ],
          ),
        ),
      ),
    );
    Future<void> press(String k) async {
      await t.tap(find.text(k).last);
      await t.pump();
    }

    await t.tap(find.byKey(const ValueKey('a')));
    await t.pump();
    expect(AutoKeyboard.I.open, isTrue);
    await t.tap(find.byKey(const ValueKey('key-shift')));
    await t.pump();
    await press('H');
    await press('i');
    await t.tap(find.byKey(const ValueKey('key-space')));
    await t.pump();
    await press('x');
    await t.tap(find.byKey(const ValueKey('key-rub')));
    await t.pump();
    await press('7');
    expect(c.text, 'Hi 7');
    c.selection = const TextSelection.collapsed(offset: 2);
    await t.pump();
    await press('#+=');
    await press('!');
    expect(c.text, 'Hi! 7');
    await t.tap(find.byKey(const ValueKey('key-done')));
    await t.pump();
    expect(sent, 'Hi! 7');
    await t.tap(find.byKey(const ValueKey('n')));
    await t.pump();
    expect(find.text('q'), findsNothing, reason: 'a number has a number pad');
    await press('4');
    expect(n.text, '4');
    // between two keys: one of them
    final k5 = t.getRect(find.text('5')).center, k6 = t.getRect(find.text('6')).center;
    await t.tapAt(Offset((k5.dx + k6.dx) / 2 - 1, k5.dy));
    await t.pump();
    expect(n.text, '45');
    expect(t.takeException(), isNull);
    AutoKeyboard.back();
    await t.pump();
    await t.pump();
    expect(AutoKeyboard.I.open, isFalse);
  });

  carTest('the windows on the map, and the FPV picture whenever it is opened, rolling or parked', (r) async {
    final t = r.t;
    expect(carParked(), isFalse, reason: 'it rolls');
    expect(carPictureOk(), isTrue, reason: 'the picture shows anyway');
    for (final s in const [Size(800, 480), Size(1280, 720), Size(1920, 720), Size(768, 1024)]) {
      t.view
        ..devicePixelRatio = 1
        ..physicalSize = s;
      App.I.s.carWindows = const [];
      for (var i = 0; i < carWindows.length; i++) {
        carWindowPick(carWindows[i]);
        if (i % 4 != 3) continue;
        await r.settle();
        expect(carWindowsOn().length, 4);
        final map = t.getRect(r.on(find.byType(CarWindows)));
        for (final w in carWindowsOn()) {
          final at = t.getRect(r.on(find.byKey(ValueKey('car-window-${w.word}'))));
          if (!map.contains(at.topLeft) || !map.contains(at.bottomRight)) r.bad.add('$s ${w.word} at $at is out of $map');
          if (at.height < 48 || at.width < 110) r.bad.add('$s ${w.word} is $at');
        }
        for (final w in r.wrong()) {
          r.bad.add('$s: $w');
        }
        await r.picture('windows-$i-${s.width.round()}x${s.height.round()}');
      }
    }
    carWindowPick(carWindows[0]); // FEED: the oldest goes
    expect(carWindowsOn().length, 4);
    expect(carWindowsOn().last.word, 'FEED');
    await r.settle();
    expect(r.on(find.byType(FlutterMap)), findsWidgets);
    await t.tap(r.on(find.byKey(const ValueKey('car-window-FEED'))));
    await r.settle();
    expect(find.byType(CarPage), findsWidgets);
    // every one has its page in MENU
    App.I.s.carWindows = const [];
    CarScreen.I.casts(true);
    expect(CarScreen.I.on, isTrue);
    CarScreen.I.casts(false);
  });
}
