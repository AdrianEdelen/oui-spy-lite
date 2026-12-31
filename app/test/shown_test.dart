// Out of sight, pages hold still (lib/views/shown.dart): a tab's page that is not the one
// shown, or a page with another pushed over it, does not rebuild on the feed's changes, and
// is drawn once, up to date, when it is shown again; a strip that shows one thing of a model
// rebuilds only when that thing changes; and the header's pulse asks for frames only while
// something on screen pulses (not live, or an alert up), not for as long as the app is open.
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/shown.dart';
import 'package:shared_preferences/shared_preferences.dart';

class _Count extends ChangeNotifier {
  int n = 0;
  void bump() {
    n++;
    notifyListeners();
  }
}

void main() {
  testWidgets('a tab that is not shown does not rebuild; shown again it draws once, up to date', (t) async {
    final c = _Count();
    final built = [0, 0];
    var tab = 0;
    late StateSetter set;
    Widget page(int i) => ShownBuilder(
      listenable: c,
      builder: (_, _) {
        built[i]++;
        return Text('page $i: ${c.n}', textDirection: TextDirection.ltr);
      },
    );
    // the same page widgets each build, as the app's tabs keep theirs
    final pages = [page(0), page(1)];
    await t.pumpWidget(
      StatefulBuilder(
        builder: (context, s) {
          set = s;
          return IndexedStack(textDirection: TextDirection.ltr, index: tab, children: pages);
        },
      ),
    );
    expect(built, [1, 1]);
    for (var k = 0; k < 5; k++) {
      c.bump();
      await t.pump();
    }
    expect(built, [6, 1], reason: 'the hidden page held still');
    set(() => tab = 1);
    await t.pump();
    expect(built[1], 2, reason: 'shown: one build');
    expect(find.text('page 1: 5'), findsOneWidget, reason: 'with everything that changed while hidden');
    expect(built[0], 7, reason: 'page 0 drew once as it went out of sight');
    for (var k = 0; k < 5; k++) {
      c.bump();
      await t.pump();
    }
    expect(built, [7, 7], reason: 'page 0 holds still now, page 1 follows');
  });

  testWidgets('a page with another pushed over it holds still, and catches up when it is back', (t) async {
    final c = _Count();
    var built = 0;
    final nav = GlobalKey<NavigatorState>();
    await t.pumpWidget(
      MaterialApp(
        navigatorKey: nav,
        home: Scaffold(
          body: ShownBuilder(
            listenable: c,
            builder: (_, _) {
              built++;
              return Text('under ${c.n}');
            },
          ),
        ),
      ),
    );
    expect(built, 1);
    nav.currentState!.push(MaterialPageRoute<void>(builder: (_) => const Scaffold(body: Text('over'))));
    await t.pumpAndSettle();
    final at = built;
    for (var k = 0; k < 5; k++) {
      c.bump();
      await t.pump();
    }
    expect(built, at, reason: 'covered: no rebuilds');
    nav.currentState!.pop();
    await t.pumpAndSettle();
    expect(built, at + 1);
    expect(find.text('under 5'), findsOneWidget);
  });

  testWidgets('every: changes within it are drawn together', (t) async {
    final c = _Count();
    var built = 0;
    await t.pumpWidget(
      ShownBuilder(
        listenable: c,
        every: const Duration(milliseconds: 250),
        builder: (_, _) {
          built++;
          return Text('${c.n}', textDirection: TextDirection.ltr);
        },
      ),
    );
    for (var k = 0; k < 10; k++) {
      c.bump();
      await t.pump(const Duration(milliseconds: 20));
    }
    await t.pump(const Duration(milliseconds: 300));
    expect(built, inInclusiveRange(2, 3), reason: '10 changes in 200 ms: one or two draws, not ten');
    expect(find.text('10'), findsOneWidget, reason: 'the last one drawn');
  });

  testWidgets('SelectBuilder rebuilds only when what it shows changes', (t) async {
    final c = _Count();
    var built = 0;
    await t.pumpWidget(
      SelectBuilder<bool>(
        listenable: c,
        select: () => c.n >= 3,
        builder: (_) {
          built++;
          return Text(c.n >= 3 ? 'three' : 'less', textDirection: TextDirection.ltr);
        },
      ),
    );
    c.bump();
    await t.pump();
    c.bump();
    await t.pump();
    expect(built, 1);
    c.bump();
    await t.pump();
    expect(built, 2);
    expect(find.text('three'), findsOneWidget);
  });

  testWidgets('the header pulses (and asks for frames) only while something on screen pulses', (t) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    final pages = [for (final n in ['Devices', 'Map', 'Drones', 'FPV', 'Fleet']) Center(child: Text('$n page'))];
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Shell(pages: pages)));
    await t.pump();
    await t.pump(const Duration(milliseconds: 100));
    // not live: the status dot pulses
    expect(t.binding.hasScheduledFrame, isTrue, reason: 'offline: the red dot pulses');
    // live, no alert: nothing pulses, so no frame is asked for
    m.conn('ble').link = Link.up;
    // (the moon's fade to lit green, 400 ms, runs out first)
    await t.pump(const Duration(milliseconds: 200));
    await t.pump(const Duration(seconds: 1));
    await t.pump(const Duration(seconds: 1));
    expect(isLive(m), isTrue);
    expect(t.binding.hasScheduledFrame, isFalse, reason: 'live and quiet: no frames at the display rate');
    // an alert comes up: the banner pulses
    m.alerts.add(Alert(Det.fromJson({'id': 1, 'ts': m.now, 'node': '5D1E00', 'mac': '00:25:DF:11:22:33', 'descr': 'AXON', 'type': 'BLE', 'rssi': -63})));
    m.alertsUnacked = 1;
    m.changed();
    await t.pump(const Duration(milliseconds: 200));
    await t.pump();
    expect(find.text('Signature hit'), findsOneWidget);
    expect(t.binding.hasScheduledFrame, isTrue, reason: 'the alert banner pulses');
    // dismissed: still again
    m.ackAlerts();
    await t.pump(const Duration(milliseconds: 200));
    await t.pump(const Duration(seconds: 1));
    await t.pump(const Duration(seconds: 1));
    expect(t.binding.hasScheduledFrame, isFalse);
    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 2));
  });
}
