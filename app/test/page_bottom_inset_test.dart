// Nothing ends under the phone's own bar along the bottom. The user, on Android: "bottom is cut
// off in find it", then "look for other places where this is an issue". Android draws apps edge
// to edge: a list or sheet that sets its own bottom padding ran its last row under the
// navigation bar. On a small phone (360 x 640) with the three-button bar (48 dp), scrolled to
// the end: FIND IT's last row (a page, ReconPage), a wardriven device's sheet and Add a rule's
// sheet keep their last buttons above the bar.
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/lookup.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/proximity_view.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/watch_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

const w = 360.0, h = 640.0, bar = 48.0; // a small phone: the lists scroll

void phone(WidgetTester t) {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  t.view.physicalSize = const Size(w * 3, h * 3);
  t.view.devicePixelRatio = 3;
  t.view.padding = const FakeViewPadding(top: 24 * 3, bottom: bar * 3);
  t.view.viewPadding = const FakeViewPadding(top: 24 * 3, bottom: bar * 3);
  addTearDown(t.view.reset);
}

Finder words(String s) => find.textContaining(RegExp(s, caseSensitive: false));

void clears(WidgetTester t, Finder f, String what) {
  final r = t.getRect(f.last);
  expect(r.bottom, lessThanOrEqualTo(h - bar), reason: '$what clears the navigation bar (its bottom ${r.bottom}, the bar from ${h - bar})');
}

/// A screen with one button that opens [open] (a sheet).
Widget opener(void Function(BuildContext) open) => MaterialApp(
  theme: buildTheme(),
  home: Scaffold(body: Builder(builder: (c) => Center(child: TextButton(onPressed: () => open(c), child: const Text('open'))))),
);

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUpAll(Lookup.I.load);

  testWidgets('FIND IT (a page): its last row, Buzz, Beep and Stop, clears the navigation bar', (t) async {
    phone(t);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const ProximityView(mac: '02:4A:11:9C:3E:21', title: 'A tracker')));
    await t.pump(const Duration(milliseconds: 300));
    await t.drag(find.byType(ListView).first, const Offset(0, -4000));
    await t.pump(const Duration(milliseconds: 300));
    for (final word in ['BUZZ', 'BEEP', 'STOP']) {
      clears(t, find.textContaining(word), word);
    }
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });

  // (its list sets no padding of its own, so it keeps clear of the bar by itself: kept that way)
  testWidgets("a wardriven device's sheet: Device page, its last button, clears the navigation bar", (t) async {
    phone(t);
    await t.pumpWidget(opener((c) => wardriveDeviceSheet(c, WdDevice('02:4A:11:9C:3E:21', 'ble'))));
    await t.tap(find.text('open'));
    await t.pump(); // the sheet's route starts on this frame
    await t.pump(const Duration(milliseconds: 600)); // and is up by this one
    // the sheet's own list, scrolled to its end (its last row: Foxhunt and Device page)
    final list = find.descendant(of: find.byType(BottomSheet), matching: find.byType(Scrollable)).first;
    await t.scrollUntilVisible(words('device page'), 200, scrollable: list);
    final pos = t.state<ScrollableState>(list).position; // to the very end (a drag stops short)
    pos.jumpTo(pos.maxScrollExtent);
    await t.pump(const Duration(milliseconds: 300));
    clears(t, words('device page'), 'Device page');
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets("Add a rule's sheet: Watch for it clears the navigation bar", (t) async {
    phone(t);
    await t.pumpWidget(opener((c) => addRule(c)));
    await t.tap(find.text('open'));
    await t.pump(); // the sheet's route starts on this frame
    await t.pump(const Duration(milliseconds: 600)); // and is up by this one
    clears(t, words('watch for it'), 'Watch for it');
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });
}
