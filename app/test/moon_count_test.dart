// The alerts not yet seen, counted on the header's moon and on the app's icon (the user: "was
// there a way to have a number on the moon favicon in the top bar so we know how many
// notifications", "will clear as we clear notifications", "it can show on favicon and the icon
// too, on the icon, red number"):
// - the number moves from the bell to the moon, red, every digit; the bell still rings;
// - it goes down as the alerts' notifications are cleared from the shade (swiped, tapped open,
//   Clear all), and clearing the alerts in the app clears their notifications;
// - the Mac's Dock and an iPhone's home screen wear the same number on the app's icon.
import 'package:flutter/foundation.dart';
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/alerts.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:shared_preferences/shared_preferences.dart';

Model _up() {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  return m;
}

void _size(WidgetTester t, double w, double h, double dpr) {
  t.view.physicalSize = Size(w * dpr, h * dpr);
  t.view.devicePixelRatio = dpr;
  addTearDown(t.view.reset);
}

/// An alert of a made-up device (locally administered addresses).
Alert _alert(Model m, int i) => Alert(
  Det.fromJson({'id': 100 + i, 'ts': m.now, 'node': '5D1E00', 'mac': '02:00:00:00:00:${(10 + i).toRadixString(16).padLeft(2, '0').toUpperCase()}', 'descr': 'AXON', 'type': 'BLE', 'rssi': -63}),
);

Future<void> _settle(WidgetTester t) async {
  await t.pump(const Duration(milliseconds: 200)); // (the model's redraw, 120 ms)
  await t.pump();
}

const _phonePages = [Text('devices page'), Text('map page'), Text('drones page'), Text('fpv page'), Text('fleet page')];

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('a phone: the alerts not yet seen on the moon, red, every digit; the bell rings with no number; cleared, gone', (t) async {
    final m = _up();
    _size(t, 412, 915, 2.625);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Shell(pages: _phonePages)));
    await _settle(t);
    expect(find.byKey(moonCountKey), findsNothing, reason: 'nothing waiting: no number');

    m.alerts.insertAll(0, [for (var i = 0; i < 3; i++) _alert(m, i)]);
    m.alertsUnacked = 3;
    m.changed();
    await _settle(t);
    final count = find.byKey(moonCountKey);
    expect(count, findsOneWidget);
    expect(find.descendant(of: count, matching: find.text('3')), findsOneWidget);
    expect(find.text('3'), findsOneWidget, reason: 'the bell wears no number now');
    expect(find.byWidgetPredicate((w) => w is Icon && w.icon == PhF.bellRinging), findsOneWidget, reason: 'the bell still rings');
    // on the moon's shoulder, over its top right
    final moon = t.getRect(find.byType(Moon));
    final b = t.getRect(count);
    expect(b.overlaps(moon), isTrue);
    expect(b.center.dx, greaterThan(moon.center.dx));
    expect(b.center.dy, lessThan(moon.center.dy));
    expect(b.top, greaterThan(t.getRect(find.byType(TitleArt)).bottom - 8), reason: 'under the title, not over it');
    // red, as the app's icon wears it
    final box = t.widget<Container>(find.descendant(of: count, matching: find.byType(Container)).first);
    expect((box.decoration! as BoxDecoration).color, C.red);

    // every digit, never 99+
    m.alertsUnacked = 1234;
    m.changed();
    await _settle(t);
    expect(find.descendant(of: count, matching: find.text('1234')), findsOneWidget);
    expect(find.text('99+'), findsNothing);

    // cleared in the app: gone
    m.ackAlerts();
    await _settle(t);
    expect(find.byKey(moonCountKey), findsNothing);
    expect(find.byWidgetPredicate((w) => w is Icon && w.icon == Ph.bell), findsOneWidget, reason: 'the bell quiet again');
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });

  testWidgets('a Mac: the number on the moon in the band, inside the window; the rail\'s ALERTS rings with none', (t) async {
    final m = _up();
    _size(t, 1440, 900, 2);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Shell(pages: [for (final n in ['Devices', 'Map', 'Drones', 'FPV', 'Talk', 'Fleet']) Center(child: Text('$n page'))])));
    await _settle(t);
    m.alerts.insertAll(0, [_alert(m, 0), _alert(m, 1)]);
    m.alertsUnacked = 2;
    m.changed();
    await _settle(t);
    final count = find.byKey(moonCountKey);
    expect(find.descendant(of: count, matching: find.text('2')), findsOneWidget);
    expect(find.text('2'), findsOneWidget, reason: 'the rail\'s ALERTS wears none');
    expect(find.byWidgetPredicate((w) => w is Icon && w.icon == PhF.bellRinging), findsOneWidget, reason: 'it still rings');
    final b = t.getRect(count);
    final moon = t.getRect(find.byType(Moon));
    expect(b.top, greaterThanOrEqualTo(0), reason: 'inside the window');
    expect(b.overlaps(moon), isTrue);
    expect(b.center.dx, greaterThan(moon.center.dx));
    m.ackAlerts();
    await _settle(t);
    expect(count, findsNothing);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  }, variant: TargetPlatformVariant.only(TargetPlatform.macOS));

  testWidgets('a pocket window (no moon in its bar): the same red number, every digit, on its bell', (t) async {
    final m = _up();
    _size(t, 480, 320, 2);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Shell(pages: [for (final n in ['Devices', 'Map', 'Drones', 'FPV', 'Talk', 'Fleet']) Center(child: Text('$n page'))])));
    await _settle(t);
    m.alerts.insertAll(0, [_alert(m, 0)]);
    m.alertsUnacked = 150;
    m.changed();
    await _settle(t);
    expect(find.byKey(moonCountKey), findsNothing, reason: 'no moon here');
    expect(find.text('150'), findsOneWidget);
    final box = t.widget<Container>(find.ancestor(of: find.text('150'), matching: find.byType(Container)).first);
    expect((box.decoration! as BoxDecoration).color, C.red);
    m.ackAlerts();
    await _settle(t);
    expect(find.text('150'), findsNothing);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  }, variant: TargetPlatformVariant.only(TargetPlatform.macOS));

  group('the alerts\' notifications in the shade', () {
    late Model m;
    late Set<int> showing;
    late List<int> cancelled;
    late DateTime now;
    late AlertShade shade;
    setUp(() {
      m = _up();
      showing = {};
      cancelled = [];
      now = DateTime(2026, 12, 4, 20);
      shade = AlertShade(m, showing: () async => showing, cancel: (id) async => cancelled.add(id), clock: () => now);
    });
    tearDown(() => shade.acked()); // (its timer stopped)

    test('one swiped away, tapped open or cleared from the shade comes off the count; those still there stay; others\' are no alerts', () async {
      final a = [for (var i = 0; i < 3; i++) _alert(m, i)];
      m.alerts.insertAll(0, a);
      m.alertsUnacked = 3;
      for (var i = 0; i < 3; i++) {
        shade.posted(2001 + i, a[i]);
      }
      showing = {2001, 2002, 2003, 2500}; // 2500: a chat's
      await shade.sweep();
      expect(m.alertsUnacked, 3, reason: 'all still in the shade');
      showing = {2002}; // two alerts' and the chat's cleared there
      await shade.sweep();
      expect(m.alertsUnacked, 1);
      expect(shade.tracked, [2002]);
      expect(cancelled, isEmpty, reason: 'the shade cleared them itself');
      showing = {};
      await shade.sweep();
      expect(m.alertsUnacked, 0);
      expect(shade.tracked, isEmpty);
    });

    test('one the system never listed (notifications blocked, past the cap) is let go after 15 s, never counted', () async {
      final a = _alert(m, 0);
      m.alerts.add(a);
      m.alertsUnacked = 1;
      shade.posted(2001, a);
      await shade.sweep();
      expect(shade.tracked, [2001], reason: 'not yet: it may still come up');
      now = now.add(AlertShade.neverShown);
      await shade.sweep();
      expect(shade.tracked, isEmpty);
      expect(m.alertsUnacked, 1);
    });

    test('cleared in the app: every alert\'s notification leaves the shade, nothing else\'s', () async {
      final a = [_alert(m, 0), _alert(m, 1)];
      m.alerts.insertAll(0, a);
      m.alertsUnacked = 2;
      final sub = m.acked.listen((_) => shade.acked());
      addTearDown(sub.cancel);
      shade.posted(2001, a[0]);
      shade.posted(2002, a[1]);
      showing = {2001, 2002, 2500};
      await shade.sweep();
      m.ackAlerts();
      await pumpEventQueue();
      expect(cancelled..sort(), [2001, 2002]);
      expect(shade.tracked, isEmpty);
      expect(m.alertsUnacked, 0);
    });

    test('one going up while the alerts were being cleared in the app leaves the shade at once', () async {
      final a = _alert(m, 0);
      m.alerts.add(a);
      m.alertsUnacked = 1;
      final mark = shade.mark; // taken before it was posted
      await shade.acked(); // cleared meanwhile
      shade.posted(2001, a, since: mark);
      await pumpEventQueue();
      expect(cancelled, [2001]);
      expect(shade.tracked, isEmpty);
      // one posted after the clear stays
      shade.posted(2002, a, since: shade.mark);
      expect(shade.tracked, [2002]);
    });

    test('an alert cleared on the board takes its notification with it, the count not lowered twice', () async {
      final a = [for (var i = 0; i < 3; i++) _alert(m, i)];
      m.alerts.insertAll(0, a);
      m.alertsUnacked = 3;
      for (var i = 0; i < 3; i++) {
        shade.posted(2001 + i, a[i]);
      }
      showing = {2001, 2002, 2003};
      await shade.sweep();
      m.ingestCleared({'node': '', 'mac': a[1].det.mac});
      expect(m.alertsUnacked, 2);
      await shade.sweep();
      expect(cancelled, [2002]);
      expect(shade.tracked, [2001, 2003]);
      expect(m.alertsUnacked, 2);
    });

    test('Linux, which cannot say what is showing: only clearing in the app counts, and that still clears them', () async {
      shade = AlertShade(m, showing: () async => throw UnimplementedError(), cancel: (id) async => cancelled.add(id), clock: () => now);
      final a = _alert(m, 0);
      m.alerts.add(a);
      m.alertsUnacked = 1;
      shade.posted(2001, a);
      await shade.sweep();
      now = now.add(const Duration(minutes: 1));
      await shade.sweep();
      expect(m.alertsUnacked, 1);
      expect(shade.tracked, [2001]);
      await shade.acked();
      expect(cancelled, [2001]);
    });

    test('the count never goes below none', () {
      m.alertsUnacked = 2;
      m.alertsDismissed(5);
      expect(m.alertsUnacked, 0);
      m.alertsDismissed(1);
      expect(m.alertsUnacked, 0);
    });
  });

  test('the number on the app\'s icon: asked of the Mac\'s Dock and an iPhone, not of Android or Linux', () async {
    const ch = MethodChannel('ouispy/badge');
    final calls = <(TargetPlatform, Object?)>[];
    final bin = TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
    bin.setMockMethodCallHandler(ch, (c) async {
      calls.add((defaultTargetPlatform, c.arguments));
      return null;
    });
    addTearDown(() {
      bin.setMockMethodCallHandler(ch, null);
      debugDefaultTargetPlatformOverride = null;
    });
    for (final p in TargetPlatform.values) {
      debugDefaultTargetPlatformOverride = p;
      await AppBadge.set(4);
    }
    debugDefaultTargetPlatformOverride = null;
    expect([for (final c in calls) c.$1], unorderedEquals([TargetPlatform.iOS, TargetPlatform.macOS]));
    expect([for (final c in calls) c.$2], everyElement({'n': 4}));
  });
}
