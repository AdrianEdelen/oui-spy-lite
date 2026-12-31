// Stopping the Recon's hunt from wherever its target shows (views/hunt_stop.dart): the device's
// row (the alerts and every list), the Recon's panel; one tap, no question, `fox target -` to the
// Recon, and a toast that can hunt it again. Rows of other devices, and a Recon running another
// mode, show no stop.
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/common.dart';
import 'package:ouispy_mesh/views/hunt_stop.dart';
import 'package:ouispy_mesh/views/recon_ctl_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

class _Fake implements Backend {
  @override
  final console = Console();
  final sent = <String>[];
  @override
  String get label => 'fake';
  @override
  Future<bool> sendLine(String line) async {
    sent.add(line);
    console.add(line, src: 'phone');
    return true;
  }

  void feed(String l) => console.add(l);

  @override
  dynamic noSuchMethod(Invocation i) => Future.value();
}

const _hunted = 'AA:BB:CC:DD:EE:FF', _other = '11:22:33:44:55:66';

Det _det(String mac) => Det.fromJson({'id': 1, 'ts': 1000.0, 'node': 'AAAAAA', 'mac': mac.toLowerCase(), 'type': 'OUI', 'dom': 'ble', 'descr': 'Tag', 'source': 'usb'});

void main() {
  late _Fake fake;
  late Model m;
  // the fox verbs sent (a Recon first heard is also asked its state: webui, wifi ...)
  List<String> fox() => [for (final l in fake.sent) if (l.startsWith('fox')) l];
  setUp(() async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    m = Model();
    final s = Settings();
    await s.load();
    App.I = App.forTest(m, s, Dashboard(m, s));
    fake = _Fake();
    Board.I.attach(fake);
  });
  tearDown(() {
    Board.I.detach();
    Board.I.reset();
  });

  Future<void> hunting(String target) async {
    fake.feed('FOX {"target":"$target","rssi":-61,"ago":800,"tracking":true,"buzzer":false,"led":true}');
    await Future<void>.delayed(Duration.zero);
  }

  test('reconHunts: the Recon in Foxhunter with that target, whatever the MAC\'s case', () async {
    expect(reconHunts(_hunted), isFalse, reason: 'nothing heard from a Recon yet');
    await hunting(_hunted.toLowerCase());
    expect(reconHunts(_hunted), isTrue);
    expect(reconHunts(_hunted.toLowerCase()), isTrue);
    expect(reconHunts(_other), isFalse);
    expect(reconHunts(''), isFalse);
    await hunting('');
    expect(reconHunts(_hunted), isFalse, reason: 'the target cleared');
  });

  test('stopHunt: fox target - at once, and the toast hunts it again', () async {
    await hunting(_hunted);
    final toasts = <(String, String, void Function())>[];
    final sub = m.actionToasts.listen(toasts.add);
    await stopHunt(name: 'Tag');
    await Future<void>.delayed(Duration.zero);
    expect(fox(), ['fox target -']);
    expect(toasts.single.$1, 'Stopped hunting Tag ($_hunted)');
    expect(toasts.single.$2, 'Hunt again');
    toasts.single.$3();
    await Future<void>.delayed(Duration.zero);
    expect(fox().last, 'fox target $_hunted');
    await sub.cancel();
  });

  test('stopHunt drops a pick still waiting for Foxhunter, so it is not sent later', () async {
    await hunting(_hunted);
    Board.I.ctl.foxPending = _other;
    await stopHunt();
    expect(Board.I.ctl.foxPending, isEmpty);
  });

  Widget rows() => MaterialApp(
    theme: buildTheme(),
    home: Scaffold(
      body: ListView(children: [DetRow(_det(_hunted)), DetRow(_det(_other))]),
    ),
  );

  testWidgets('a device\'s row (the alerts, every list): STOP while the Recon hunts it, one tap', (t) async {
    await t.runAsync(() => hunting(_hunted));
    await t.pumpWidget(rows());
    expect(find.text('The Recon is hunting it'), findsOneWidget, reason: 'on the hunted device\'s row only');
    expect(find.text('STOP'), findsOneWidget);
    await t.tap(find.text('STOP'));
    await t.pump();
    expect(fox(), ['fox target -'], reason: 'no question asked');
    // the Recon says it hunts nothing now: the row's STOP goes
    await t.runAsync(() => hunting(''));
    await t.pump();
    expect(find.text('STOP'), findsNothing);
    // and a hunt started elsewhere (the Recon's screen) shows on the row already drawn
    await t.runAsync(() => hunting(_other));
    await t.pump();
    expect(find.text('The Recon is hunting it'), findsOneWidget);
  });

  testWidgets('another mode on the Recon: no stop on any row', (t) async {
    await t.runAsync(() async {
      fake.feed('MODE {"mode":"detector","state":"up"}');
      await Future<void>.delayed(Duration.zero);
    });
    await t.pumpWidget(rows());
    expect(find.text('STOP'), findsNothing);
  });

  testWidgets('the Recon\'s panel: Stop hunting, one tap', (t) async {
    await t.runAsync(() => hunting(_hunted));
    await t.pumpWidget(MaterialApp(theme: buildTheme(), home: Scaffold(body: SingleChildScrollView(child: ReconFoxCtl(Board.I)))));
    await t.pump();
    fake.sent.clear();
    await t.tap(find.text('Stop hunting'));
    await t.pump();
    expect(find.byType(AlertDialog), findsNothing, reason: 'no question asked');
    expect(fake.sent, contains('fox target -'));
  });
}
