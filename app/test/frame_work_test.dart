// The app keeps its frames for what is on screen (the user: "scrolling settings or in general in
// the app seems laggy, zooming on maps too"):
// - a tab out of sight runs no animation: a map left following you on a hidden tab glided and
//   was built again every frame while you were on another tab;
// - the header's pulse runs only while something on screen pulses with it (a red status dot, the
//   alert banner), each on its own layer, so a pulse step draws the dot or the banner again, not
//   the whole screen; a steady amber status asks for no frames at all;
// - Settings is built again when what it shows of the model changes, not with every line a
//   connected Recon sends.
import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'dart:math' as math;

import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/devices_view.dart' show DevicesView, kthNewest;
import 'package:ouispy_mesh/views/settings_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// A page with an animation running for as long as it is built.
class _Spinner extends StatefulWidget {
  const _Spinner(this.name);
  final String name;
  @override
  State<_Spinner> createState() => _SpinnerState();
}

class _SpinnerState extends State<_Spinner> with SingleTickerProviderStateMixin {
  late final AnimationController c;
  @override
  void initState() {
    super.initState();
    c = AnimationController(vsync: this, duration: const Duration(seconds: 10))..repeat();
  }

  @override
  void dispose() {
    c.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Center(child: Text(widget.name));
}

Model _up() {
  SharedPreferences.setMockInitialValues({});
  FlutterSecureStorage.setMockInitialValues({});
  final m = Model();
  final s = Settings();
  App.I = App.forTest(m, s, Dashboard(m, s));
  return m;
}

void _phone(WidgetTester t) {
  t.view.physicalSize = const Size(412 * 2.625, 915 * 2.625);
  t.view.devicePixelRatio = 2.625;
  addTearDown(t.view.reset);
}

const _pages = [_Spinner('devices page'), _Spinner('map page'), Text('drones page'), Text('fpv page'), Text('fleet page')];

/// The pulse (or anything else) asks for frames.
bool _animating(WidgetTester t) => SchedulerBinding.instance.transientCallbackCount > 0;

/// The nearest layer of its own round [f].
Size _layerOf(WidgetTester t, Finder f) => t.getSize(find.ancestor(of: f, matching: find.byType(RepaintBoundary)).first);

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  test('the Devices list finds its newest wardrive rows without sorting them all: the k-th newest time is the sort\'s', () {
    final r = math.Random(7);
    for (final n in [1, 2, 3, 10, 101, 5000]) {
      for (var round = 0; round < 20; round++) {
        // ties too: whole seconds, many the same
        final times = [for (var i = 0; i < n; i++) (r.nextInt(n ~/ 3 + 1)).toDouble()];
        final sorted = [...times]..sort((a, b) => b.compareTo(a));
        final k = 1 + r.nextInt(n);
        expect(kthNewest([...times], k), sorted[k - 1], reason: 'n $n, k $k');
      }
    }
  });

  testWidgets('a tab out of sight runs no animation; shown again it runs on', (t) async {
    _up().conn('ble').link = Link.up; // live: the header holds still
    _phone(t);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Shell(pages: _pages)));
    await t.pump(const Duration(milliseconds: 200));
    AnimationController ctl(String name) => t.state<_SpinnerState>(find.ancestor(of: find.text(name, skipOffstage: false), matching: find.byType(_Spinner))).c;
    final devices = ctl('devices page');
    final v0 = devices.value;
    await t.pump(const Duration(milliseconds: 500));
    expect(devices.value, greaterThan(v0), reason: 'on view: it runs');

    await t.tap(find.text('MAP').last);
    await t.pump(const Duration(milliseconds: 100));
    final hidden = devices.value;
    for (var i = 0; i < 10; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(devices.value, hidden, reason: 'out of sight: it holds still');
    expect(ctl('map page').value, greaterThan(0), reason: 'the tab on view runs');

    await t.tap(find.text('DEVICES').last);
    await t.pump(const Duration(milliseconds: 100));
    await t.pump(const Duration(milliseconds: 500));
    expect(devices.value, greaterThan(hidden), reason: 'shown again: it runs on');
    await t.pumpWidget(const SizedBox());
  });

  testWidgets('the header\'s pulse: only while the status dot is red or an alert is up, each on its own layer; a steady status asks for no frames', (t) async {
    final m = _up();
    _phone(t);
    const quiet = [Text('devices page'), Text('map page'), Text('drones page'), Text('fpv page'), Text('fleet page')];
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Shell(pages: quiet)));
    await t.pump(const Duration(milliseconds: 200));

    // offline: the red dot pulses, on a layer of its own the size of the dot
    expect(find.text('OFFLINE'), findsOneWidget);
    await t.pump(const Duration(milliseconds: 100));
    expect(_animating(t), isTrue, reason: 'the red dot pulses');
    final dot = _layerOf(t, find.byType(Dot));
    expect(dot.width, lessThan(20));
    expect(dot.height, lessThan(20));

    // home down: amber and steady, nothing to pulse, no frames asked for
    m.conn('ble')
      ..homeAlive = false
      ..link = Link.up;
    for (var i = 0; i < 4; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    expect(find.text('HOME DOWN'), findsOneWidget);
    expect(_animating(t), isFalse, reason: 'a steady amber status asks for no frames');
    expect(t.binding.hasScheduledFrame, isFalse);

    // live: nothing pulses either
    m.conn('ble').homeAlive = true;
    m.changed();
    for (var i = 0; i < 8; i++) {
      await t.pump(const Duration(milliseconds: 100)); // (the header's mountains fade in, 400 ms)
    }
    expect(find.text('HOME DOWN'), findsNothing);
    expect(_animating(t), isFalse);

    // a signature hit (an Axon by its OUI): the alert banner pulses, on its own layer the size of the banner
    m.ingestDet({'mac': '00:25:DF:28:06:92', 'ts': m.now, 'node': '49709C', 'type': 'OUI', 'descr': 'Axon Body Camera', 'dom': 'ble', 'rssi': -61, 'name': 'Axon Body 3', 'source': 'ble'});
    for (var i = 0; i < 4; i++) {
      await t.pump(const Duration(milliseconds: 100));
    }
    if (m.alertsUnacked > 0) {
      expect(find.text('Signature hit'), findsOneWidget);
      expect(_animating(t), isTrue, reason: 'the banner pulses');
      final banner = _layerOf(t, find.text('Signature hit'));
      expect(banner.height, lessThan(120), reason: 'its own layer: the banner, not the screen');
      m.ackAlerts();
      for (var i = 0; i < 4; i++) {
        await t.pump(const Duration(milliseconds: 100));
      }
      expect(_animating(t), isFalse, reason: 'dismissed: no more pulse');
    }
    await t.pumpWidget(const SizedBox());
  });

  testWidgets('the Devices list holds still under a finger: no redraw for new sightings while it scrolls, caught up when it stops; its unchanged rows kept', (t) async {
    final m = _up();
    _phone(t);
    var n = 0;
    void sight() {
      final i = n++;
      m.ingestSighting({
        'mac': '02:33:00:00:${(i >> 8 & 255).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}'.toUpperCase(),
        'ts': m.now,
        'dom': i.isEven ? 'ble' : 'wifi',
        'name': 'dev $i',
        'seen_by': [
          ['49709C', -50 - i % 40, 1],
        ],
      });
    }

    for (var i = 0; i < 80; i++) {
      sight();
    }
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Shell(pages: [DevicesView(), Text('map'), Text('drones'), Text('fpv'), Text('fleet')])));
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 200));
    }
    String count() => t.widget<Text>(find.textContaining(' LIVE  ·  ')).data!;
    List<Widget> rows() => t.widgetList(find.byWidgetPredicate((w) => w.runtimeType.toString() == '_HistRow')).toList();
    expect(count(), contains('80'));

    // a redraw with nothing new about the rows on screen: the same rows
    final before = rows();
    m.changed();
    for (var i = 0; i < 3; i++) {
      await t.pump(const Duration(milliseconds: 200));
    }
    final after = rows();
    expect(after.where((r) => before.any((b) => identical(b, r))).length, after.length, reason: 'every row kept');

    // a finger on the list: sightings come in, the list holds still until it stops
    final list = find.ancestor(of: find.byWidgetPredicate((w) => w.runtimeType.toString() == '_HistRow').first, matching: find.byType(Scrollable)).first;
    final g = await t.startGesture(t.getCenter(list));
    // off the top first (the list holds its rows still there: that one redraw is its own)
    for (var f = 0; f < 10; f++) {
      await g.moveBy(const Offset(0, -12));
      await t.pump(const Duration(milliseconds: 16));
    }
    final held = count();
    for (var f = 0; f < 60; f++) {
      if (f % 6 == 0) sight();
      await g.moveBy(Offset(0, f.isEven ? -3 : 3));
      await t.pump(const Duration(milliseconds: 16));
    }
    expect(count(), held, reason: 'no redraw under the finger');
    await g.up();
    for (var i = 0; i < 6; i++) {
      await t.pump(const Duration(milliseconds: 200));
    }
    expect(count(), isNot(held), reason: 'caught up once the list stopped');
    expect(count(), contains('90'));
    await t.pumpWidget(const SizedBox());
  });

  testWidgets('Settings is built again when what it shows of the model changes, not with every line', (t) async {
    final m = _up();
    _phone(t);
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const SettingsView()));
    await t.pump(const Duration(milliseconds: 300));
    // the page's list (the one holding its sections)
    final list = find.ancestor(of: find.text('CONNECTIONS'), matching: find.byType(ListView)).first;
    final list0 = t.widget<ListView>(list);
    // a Recon's lines: the model changes, nothing Settings shows does
    for (var i = 0; i < 10; i++) {
      m.changed();
      await t.pump(const Duration(milliseconds: 150));
    }
    expect(identical(t.widget<ListView>(list), list0), isTrue, reason: 'not built again');
    // the board over Bluetooth connecting: that it shows
    m.conn('ble').link = Link.connecting;
    m.changed();
    await t.pump(const Duration(milliseconds: 150));
    await t.pump(const Duration(milliseconds: 150));
    expect(identical(t.widget<ListView>(list), list0), isFalse, reason: 'built again for what it shows');
    await t.pumpWidget(const SizedBox());
  });
}
