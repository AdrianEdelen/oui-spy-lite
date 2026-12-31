// The app started without a screen, as it is in a car behind what the driver looks at (AppEngine.kt): it runs,
// and its pages are built when there is room for them; and what its start does not wait for.
import 'dart:async';

import 'package:flutter/services.dart';
import 'package:flutter/widgets.dart';
import 'package:flutter_local_notifications/flutter_local_notifications.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/alerts.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:shared_preferences/shared_preferences.dart';

void main() {
  final binding = TestWidgetsFlutterBinding.ensureInitialized();

  testWidgets('nothing is built before there is a screen; then it is, and stays through a screen taken away', (t) async {
    var built = 0;
    final sizes = <Size>[];
    final page = Builder(
      builder: (c) {
        built++;
        sizes.add(MediaQuery.sizeOf(c));
        return const SizedBox.expand();
      },
    );
    addTearDown(t.view.reset);
    t.view.devicePixelRatio = 1;
    t.view.physicalSize = Size.zero;
    await t.pumpWidget(OnceSeen(child: page));
    await t.pump(const Duration(seconds: 5));
    expect(built, 0);
    t.view.physicalSize = const Size(1024, 600);
    await t.pump();
    expect(built, 1);
    expect(sizes, [const Size(1024, 600)]);
    final state = t.state(find.byType(OnceSeen));
    t.view.physicalSize = Size.zero;
    await t.pump();
    expect(find.byWidget(page), findsOneWidget);
    expect(t.state(find.byType(OnceSeen)), same(state));
  });

  test('its alerts sound and post, with the question whether it may post kept for when there is a screen', () async {
    SharedPreferences.setMockInitialValues({});
    AndroidFlutterLocalNotificationsPlugin.registerWith();
    const ch = MethodChannel('dexterous.com/flutter/local_notifications');
    final asked = <String>[], posted = <String>[];
    var screen = false;
    binding.defaultBinaryMessenger.setMockMethodCallHandler(ch, (c) async {
      asked.add(c.method);
      switch (c.method) {
        case 'initialize' || 'areNotificationsEnabled':
          return true;
        case 'requestNotificationsPermission':
          if (!screen) throw PlatformException(code: 'error', message: 'no activity');
          return true;
        case 'show':
          posted.add('${(c.arguments as Map)['title']}');
      }
      return null;
    });
    addTearDown(() => binding.defaultBinaryMessenger.setMockMethodCallHandler(ch, null));
    // as Android has them: one at a time
    void to(List<AppLifecycleState> l) => l.forEach(binding.handleAppLifecycleStateChanged);
    to([AppLifecycleState.inactive, AppLifecycleState.hidden, AppLifecycleState.paused]);
    final m = Model(), s = Settings();
    unawaited(AlertOut(m, s).start());
    await pumpEventQueue();
    m.sightedFlagged(Det.fromJson({'ts': clockNow(), 'mac': '02:10:00:00:CC:01', 'descr': 'Axon body camera', 'type': 'WD', 'dom': 'ble', 'node': 'AC5E01', 'rssi': -60}));
    await pumpEventQueue();
    expect(asked, isNot(contains('requestNotificationsPermission')));
    expect(posted, hasLength(1));
    screen = true;
    to([AppLifecycleState.hidden, AppLifecycleState.inactive, AppLifecycleState.resumed]);
    await pumpEventQueue();
    expect(asked.where((a) => a == 'requestNotificationsPermission'), hasLength(1));
  });

  testWidgets('a device that never answers the search for a dashboard holds nothing up', (t) async {
    const nsd = MethodChannel('com.haberey/nsd');
    final asked = <String>[];
    t.binding.defaultBinaryMessenger.setMockMethodCallHandler(nsd, (c) {
      asked.add(c.method);
      return Completer<Object?>().future;
    });
    addTearDown(() => t.binding.defaultBinaryMessenger.setMockMethodCallHandler(nsd, null));
    List<Discovered>? found;
    unawaited(discoverDashboards().then((l) => found = l));
    await t.pump(const Duration(seconds: 4));
    expect(found, isNull);
    await t.pump(const Duration(seconds: 2));
    expect(found, isEmpty);
    expect(asked, isNotEmpty);
  });
}
