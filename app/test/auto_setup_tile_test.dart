import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/views/auto_setup_tile.dart';

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  const channel = MethodChannel('ouispy/perm');
  const apk = MethodChannel('ouispy/apk');
  final messenger = TestDefaultBinaryMessengerBinding.instance.defaultBinaryMessenger;
  var enabled = true, service = true, opens = true;
  String? installer, initiating;
  var cars = 0;
  String? carSays;
  var requests = 0;
  setUp(() {
    enabled = service = opens = true;
    installer = CarFacts.storeTag;
    initiating = CarFacts.googleInstaller;
    requests = cars = 0;
    carSays = null;
    messenger.setMockMethodCallHandler(apk, (call) async {
      if (call.method == 'car') {
        cars++;
        return carSays;
      }
      throw MissingPluginException();
    });
    messenger.setMockMethodCallHandler(channel, (call) async {
      if (call.method == 'car') return {'auto': enabled, 'carService': service, 'installer': installer, 'initiating': initiating};
      if (call.method == 'openAutoSettings') {
        requests++;
        return opens;
      }
      throw MissingPluginException();
    });
  });
  tearDown(() {
    messenger.setMockMethodCallHandler(channel, null);
    messenger.setMockMethodCallHandler(apk, null);
    CarScreen.I.facts = const CarFacts();
  });

  Future<void> load(WidgetTester t) async {
    await t.pumpWidget(const MaterialApp(home: Scaffold(body: SizedBox(width: 320, child: AutoSetupTile()))));
    await t.pumpAndSettle();
  }

  testWidgets('one tap opens settings without claiming the launcher accepted Recon', (t) async {
    await load(t);
    expect(find.textContaining('Customize launcher'), findsOneWidget);
    await t.tap(find.text('Set up Android Auto'));
    await t.pumpAndSettle();
    expect(requests, 1);
    expect(find.textContaining('Search phone settings'), findsNothing);
  });

  testWidgets('unavailable shortcut leaves persistent manual directions', (t) async {
    enabled = opens = false;
    await load(t);
    expect(find.textContaining('missing or disabled'), findsOneWidget);
    await t.tap(find.text('Set up Android Auto'));
    await t.pumpAndSettle();
    expect(find.textContaining('Search phone settings'), findsOneWidget);
    enabled = true;
    t.binding.handleAppLifecycleStateChanged(AppLifecycleState.inactive);
    t.binding.handleAppLifecycleStateChanged(AppLifecycleState.resumed);
    await t.pumpAndSettle();
    expect(find.textContaining('Ready for the car'), findsOneWidget);
  });

  testWidgets('missing local service is distinct from a hidden launcher entry', (t) async {
    service = false;
    await load(t);
    expect(find.textContaining('car service'), findsOneWidget);
  });

  // Android Auto lists a Car App Library app only as put on by Google's installer with the store's name
  // (12-15: adb's -i was refused, "failed all other checks"; Unknown sources never covers these apps).
  testWidgets('an update or adb install not done by Google\'s installer offers ADD TO CAR, which reinstalls', (t) async {
    initiating = 'com.android.shell';
    await load(t);
    expect(find.text('ADD TO CAR'), findsOneWidget);
    await t.tap(find.text('ADD TO CAR'));
    await t.pumpAndSettle();
    expect(cars, 1);
    expect(requests, 0);
  });

  testWidgets('no store name at all offers ADD TO CAR too', (t) async {
    installer = 'com.google.android.packageinstaller';
    await load(t);
    expect(find.text('ADD TO CAR'), findsOneWidget);
  });

  testWidgets('ADD TO CAR says why when it could not', (t) async {
    installer = null;
    carSays = 'this app is split in parts: no one file to install again';
    await load(t);
    await t.tap(find.text('ADD TO CAR'));
    await t.pumpAndSettle();
    expect(find.textContaining('split in parts'), findsOneWidget);
  });

  testWidgets('put on the right way: the usual steps, no Unknown sources', (t) async {
    await load(t);
    expect(find.text('Set up Android Auto'), findsOneWidget);
    expect(find.textContaining('Unknown sources'), findsNothing);
  });
}
