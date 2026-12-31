// The car layout (views/car_view.dart) on the screens car radios have, 800x480, 1024x600, 1280x720 and
// 1920x720, and one built upright: the app fills the screen, nothing runs over or is cut short, every
// key is a finger's size at arm's length, and the keys do what they say.
//   CAR_PNG_DIR=<dir> writes a picture of every screen, of a made-up town with made-up devices
//   (car_town.dart).
import 'dart:async';
import 'dart:io';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/app_front.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/auto/auto_finger.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/local_mesh.dart';
import 'package:ouispy_mesh/data/macdb.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/store.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/views/car_view.dart';
import 'package:ouispy_mesh/views/devices_view.dart';
import 'package:ouispy_mesh/views/search_view.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart';
import 'package:ouispy_mesh/views/wd_flag.dart';
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';
import 'package:sqflite_common_ffi/sqflite_ffi.dart';

import 'car_town.dart';
import 'recon_ctl_test.dart' show FakeBackend;

final _shot = GlobalKey();
final _out = Platform.environment['CAR_PNG_DIR'];

const _screens = [Size(800, 480), Size(1024, 600), Size(1280, 720), Size(1920, 720)];

// a radio built upright, and a phone in a mount, on its side and upright
const _others = [Size(768, 1024), Size(892, 412), Size(412, 892)];

/// Words cut short: wider than the room they have (they run off without a word from Flutter), or
/// ended by an ellipsis. On the car's own pages there are none.
List<String> _cut(WidgetTester t, Finder under) => [
  for (final e in find.descendant(of: under, matching: find.byType(RichText)).evaluate())
    if (e.renderObject case final RenderParagraph p when p.hasSize)
      if (p.didExceedMaxLines || (!p.softWrap && p.getMaxIntrinsicWidth(double.infinity) > p.size.width + 0.5)) p.text.toPlainText(),
];

Future<void> _settle(WidgetTester t, [int n = 8]) async {
  for (var i = 0; i < n; i++) {
    await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 50)));
    await t.pump(const Duration(milliseconds: 80));
  }
}

Future<void> _picture(WidgetTester t, String name) async {
  expect(t.takeException(), isNull, reason: name);
  final dir = _out;
  if (dir == null) return;
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    for (final a in [
      'topo', 'topo-rail', 'fpv', 'eye', 'car', 'car-room', 'handheld-radio', 'marker-crow', 'title', 'header', 'moon', 'mtns', 'mtns-land',
      for (final k in ['hawk', 'skull', 'quad', 'spider', 'marmot', 'raccoon', 'squirrel', 'jar', 'bear', 'mavic', 'car']) ...['marker-$k', 'marker-$k-halo'],
    ]) {
      await precacheImage(AssetImage('assets/art/$a.png'), ctx, onError: (_, _) {});
    }
  });
  await _settle(t, 6);
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 1);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  sqfliteFfiInit();

  test('the scale: the same part of every radio\'s screen, more room on a wide one', () {
    expect(carScale(const Size(800, 480)), 1);
    expect(carScale(const Size(1024, 600)), 1.25);
    expect(carScale(const Size(1280, 720)), 1.5);
    expect(carScale(const Size(1920, 720)), 1.5);
    expect(carScale(const Size(768, 1024)), closeTo(1.28, 0.001)); // built upright
    expect(carScale(const Size(853, 400)), lessThan(1)); // a phone in a mount
    expect(carScale(Size.zero), 1);
  });

  testWidgets('a long drive\'s figures have their room on the smallest radio', (t) async {
    await t.runAsync(loadAppFonts);
    for (final items in const [
      [('59:59', 'PAUSED', null), ('123,456', 'FOUND', null), ('1,234', 'MILES', null)],
      [('12:34', 'HOURS', null), ('88,888', 'FOUND', null), ('888.8', 'MILES', null)],
      [('1,234,567', 'FOUND IN ALL', null), ('123,456', 'MILES IN ALL', null)],
    ]) {
      await t.pumpWidget(
        Directionality(
          textDirection: TextDirection.ltr,
          child: Center(
            child: SizedBox(width: 264, child: CarFigures([for (final (a, b, _) in items) (a, b, null)])),
          ),
        ),
      );
      expect(t.takeException(), isNull, reason: '$items');
      expect(_cut(t, find.byType(CarFigures)), isEmpty);
    }
    expect(carCount(1234567), '1,234,567');
    expect(carCount(0), '0');
  });

  testWidgets('every screen of it, at the sizes car radios have', (t) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final tmp = Directory.systemTemp.createTempSync('carview');
    addTearDown(() => tmp.deleteSync(recursive: true));
    PathProviderPlatform.instance = TestPaths(tmp);
    final m = Model(), s = Settings();
    App.I = App.forTest(m, s, Dashboard(m, s))..usb = LocalMesh(m, UpLink(), store: MeshStore.test(null, false));
    final w = Wardrive.I;
    await t.runAsync(() async {
      await loadAppFonts();
      await MacDb.reset();
      MacDb.factory = databaseFactoryFfi;
      MacDb.pathOverride = '${tmp.path}/ouispy.db';
      if (_out != null) await townTiles(tmp);
      await w.load();
    });
    final onError = FlutterError.onError;
    FlutterError.onError = (d) {
      if (d.library == 'image resource service') return; // (no tiles but its own)
      onError?.call(d);
    };
    t.view.devicePixelRatio = 1;
    t.view.physicalSize = _screens.first;
    CarScreen.I.wear(true);
    addTearDown(() => CarScreen.I.wear(false));
    await t.runAsync(WdMapPrefs.I.load);
    expect(WdMapPrefs.I.lock && WdMapPrefs.I.drive, isTrue, reason: 'a car starts in Drive, you in the middle');

    Finder key(String k) => find.byKey(ValueKey(k));
    String px(Size z) => '${z.width.toInt()}x${z.height.toInt()}';

    // on each screen: whole, filling it, every key a finger's size
    Future<void> each(String what, {List<Size> on = _screens}) async {
      for (final z in on) {
        t.view.physicalSize = z;
        await _settle(t, 8);
        expect(t.takeException(), isNull, reason: '$what at ${px(z)}');
        expect(t.getRect(find.byType(CarScale)), Offset.zero & z, reason: '$what fills ${px(z)}');
        for (final own in [find.byType(CarDrive), find.byType(CarMenu)]) {
          expect(_cut(t, own), isEmpty, reason: '$what at ${px(z)}');
        }
        await _picture(t, '$what-${px(z)}');
      }
    }

    // ---- nothing plugged in
    await t.pumpWidget(RepaintBoundary(key: _shot, child: const OuiSpyApp(home: Shell())));
    await _settle(t);
    expect(find.text('Plug in the Recon'), findsOneWidget);
    expect(find.text('NO RECON'), findsOneWidget);
    await each('no-recon');

    // ---- the Recon plugged in, before the drive
    final fake = FakeBackend();
    Board.I
      ..attach(fake)
      ..family = BoardFamily.recon
      ..nodeId = townRecon
      ..ctl.wdOn = true
      ..ctl.wd = {'on': true, 'wifi': 41, 'ble': 13, 'zb': 0, 'fix': true, 'c5': 'scan', 'ch': '1,6,11'};
    townCatches(m);
    w.setMode(WdMode.sessions); // Manual: nothing recorded until START
    await t.runAsync(() => townDrive(w, running: false));
    m.changed();
    await _settle(t);
    expect(find.text('RECON'), findsOneWidget);
    expect(key('car-start'), findsOneWidget);
    expect(key('car-stop'), findsNothing);
    await each('ready');

    // ---- driving
    await t.runAsync(() => townDrive(w));
    townCatches(m);
    townAir(m);
    m.changed();
    await _settle(t);
    expect(key('car-start'), findsNothing);
    expect(find.text('DRIVE'), findsWidgets);
    townCatches(m);
    await each('driving');
    await each('driving', on: _others);
    for (final z in _screens) {
      t.view.physicalSize = z;
      await _settle(t, 4);
      for (final k in ['car-stop', 'car-pause', 'car-style', 'car-camera-pan', 'car-camera-lock', 'car-camera-drive', 'car-scope', 'car-full', 'car-layers', 'car-menu']) {
        final r = t.getRect(key(k));
        expect(r.width >= z.height / 480 * 76 - 0.1 && r.height >= z.height / 480 * 64 - 0.1, isTrue, reason: '$k at ${px(z)}: $r');
      }
      // Camera keys sit on the map without taking away any of its width.
      final map = t.getRect(find.byType(WdCarMap));
      expect(map.height, moreOrLessEquals(z.height, epsilon: 0.01));
      expect(map.width / z.width, greaterThan(0.5), reason: px(z));
    }

    // ---- the keys, each at one tap
    t.view.physicalSize = _screens.first;
    await _settle(t, 2);
    await t.tap(key('car-pause'));
    await t.pump(const Duration(milliseconds: 100)); // shown at once
    expect(w.paused, isTrue);
    expect(find.text('PAUSED'), findsOneWidget);
    expect(find.text('RESUME'), findsOneWidget);
    await each('paused', on: [_screens.first]);
    await t.tap(key('car-pause'));
    await t.pump(const Duration(milliseconds: 100));
    expect(w.paused, isFalse);
    expect(find.text('PAUSED'), findsNothing);

    MapCamera cam() => MapCamera.of(t.element(find.descendant(of: find.byType(WdCarMap), matching: find.byType(TileLayer)).first));
    final z0 = cam().zoom;
    // two fingers closer and farther, as the car tells of them (auto_finger.dart) and as the glass does
    final mid = t.getCenter(find.byType(WdCarMap)), dpr = t.view.devicePixelRatio;
    Future<void> told(List<double> by) async {
      for (final k in by) {
        AutoFinger.I.take('scale', [mid.dx * dpr, mid.dy * dpr, k]);
        await t.pump(const Duration(milliseconds: 16));
      }
      await t.pump(const Duration(milliseconds: 400));
      await _settle(t, 6);
    }

    await told([for (var i = 0; i < 12; i++) 1.1]);
    final z1 = cam().zoom;
    expect(z1, greaterThan(z0 + 0.8));
    expect(CarScreen.I.zoom, closeTo(z1, 0.01), reason: 'kept for the next drive');
    expect(cam().center.latitude, closeTo(w.fix!.lat, 1e-6), reason: 'still on you');
    expect(cam().center.longitude, closeTo(w.fix!.lon, 1e-6));
    expect((WdMapPrefs.I.lock, WdMapPrefs.I.drive), (true, true), reason: 'the lock stays');
    await told([for (var i = 0; i < 12; i++) 1 / 1.1]);
    expect(cam().zoom, lessThan(z1 - 0.8));
    final z2 = cam().zoom;
    await told([2]);
    expect(cam().zoom, greaterThan(z2 + 0.5), reason: 'a double tap, which the car tells of as one leap');
    final z3 = cam().zoom;
    // (begun over the panel beside the map, as over a window on it)
    final z = cam().zoom;
    for (final (k, more) in const [(1.1, true), (1 / 1.1, false)]) {
      for (var i = 0; i < 12; i++) {
        AutoFinger.I.take('scale', [t.getRect(find.byType(WdCarMap)).right * dpr + 60, mid.dy * dpr, k]);
        await t.pump(const Duration(milliseconds: 16));
      }
      await t.pump(const Duration(milliseconds: 400));
      await _settle(t, 6);
      expect(cam().zoom, more ? greaterThan(z + 0.8) : lessThan(z + 0.8));
    }
    final a = await t.startGesture(mid - const Offset(0, 120)), b = await t.startGesture(mid + const Offset(0, 120));
    for (var i = 0; i < 10; i++) {
      await a.moveBy(const Offset(0, 8));
      await b.moveBy(const Offset(0, -8));
      await t.pump(const Duration(milliseconds: 16));
    }
    await a.up();
    await b.up();
    await _settle(t, 6);
    expect(cam().zoom, lessThan(z3 - 0.5));
    expect(CarScreen.I.zoom, closeTo(cam().zoom, 0.01));

    // Each mode gets a direct button.
    final pr = WdMapPrefs.I;
    expect((pr.lock, pr.drive), (true, true));
    await t.tap(key('car-camera-pan'));
    await _settle(t, 3);
    expect(pr.lock, isFalse);
    expect(find.text('LOCK'), findsOneWidget);
    await t.tap(key('car-camera-lock'));
    await _settle(t, 3);
    expect((pr.lock, pr.drive), (true, false));
    await t.tap(key('car-camera-drive'));
    await _settle(t, 3);
    expect((pr.lock, pr.drive), (true, true));

    // ---- what does not fit beside the map: the app's own list, and Android's back to the map
    await t.tap(key('car-more'));
    await _settle(t);
    expect(find.byType(DevicesView).hitTestable(), findsOneWidget);
    await t.binding.handlePopRoute();
    await _settle(t, 3);
    expect(key('car-stop').hitTestable(), findsOneWidget);

    // ---- the menu
    await t.tap(key('car-menu'));
    await _settle(t);
    await each('menu');
    await each('menu', on: _others);

    // ---- the app's own pages, every one of which car_pages_test.dart looks at: whole on a radio built
    // upright and on a phone in a mount as well, and back leads to the drive page
    for (final tab in ['DETECT', 'MAP', 'DRONES', 'FPV', 'TALK', 'FLEET', 'ALERTS', 'SETTINGS']) {
      t.view.physicalSize = _screens.first;
      await _settle(t, 2);
      await t.tap(find.descendant(of: find.byType(CarMenu), matching: find.text(tab)));
      await _settle(t);
      expect(find.byType(CarMenu).hitTestable(), findsNothing, reason: tab);
      await each(tab.toLowerCase(), on: _others);
      t.view.physicalSize = _screens.first;
      await _settle(t, 2);
      await t.binding.handlePopRoute();
      await _settle(t, 8);
      if (tab == 'ALERTS' || tab == 'SETTINGS') {
        // (a page over the one it was opened from: the menu)
        expect(find.descendant(of: find.byType(CarMenu), matching: find.text(tab)).hitTestable(), findsOneWidget, reason: 'back from $tab');
        await t.binding.handlePopRoute();
        await _settle(t, 3);
      }
      expect(key('car-stop').hitTestable(), findsOneWidget, reason: 'back from $tab');
      await t.tap(key('car-menu'));
      await _settle(t, 3);
    }
    await t.binding.handlePopRoute();
    await _settle(t, 3);
    // a detection opened from beside the map
    for (final (name, page) in [('Axon body cam', 'device'), ('DJI Mavic 3', 'drone')]) {
      await t.tap(find.descendant(of: find.byType(CarDet), matching: find.text(name)));
      await _settle(t);
      await each(page, on: _others);
      t.view.physicalSize = _screens.first;
      await _settle(t, 2);
      await t.binding.handlePopRoute();
      await _settle(t, 8);
      expect(key('car-stop').hitTestable(), findsOneWidget, reason: 'back from $name');
    }

    // ---- STOP: one tap, kept, no question, nothing over the map; the drive's figures stay a while
    w.setMode(WdMode.always); // Auto, as the app comes
    wireWardrive(m);
    addTearDown(() {
      Wardrive.onHeard = null;
      Wardrive.nodePlace = null;
      Wardrive.oneDrive = () => false;
    });
    final run = w.current!, stop = t.getCenter(key('car-stop'));
    await t.tap(key('car-stop'));
    await t.pump(const Duration(milliseconds: 100));
    expect(w.running, isFalse);
    // a second tap in a hurry is not for the START that came in its place
    await t.tapAt(stop);
    await t.pump(const Duration(milliseconds: 100));
    expect(w.running, isFalse);
    expect(w.sessions[run.id], isNotNull);
    expect(find.text('SAVED'), findsOneWidget);
    expect(find.text('MILES'), findsOneWidget);
    expect(find.byType(AlertDialog), findsNothing);
    expect(find.byType(SnackBar), findsNothing);
    await each('stopped', on: [..._screens, ..._others]);
    // stopped is stopped, on Auto too: what is heard now begins no new one
    bool heard(int n) => w.ingest({'t': 'ble', 'mac': '02:10:00:00:AA:0$n', 'rssi': -60});
    expect(w.held, isTrue);
    heard(1);
    expect(w.running, isFalse);
    await t.pump(const Duration(seconds: 70));
    await _settle(t, 3);
    expect(find.text('SAVED'), findsNothing);
    expect(find.text('MILES IN ALL'), findsOneWidget);
    // START again (nor is a second tap on it for the STOP or the PAUSE that came in its place)
    await t.tap(key('car-start'));
    await t.pump(const Duration(milliseconds: 100));
    expect(w.running, isTrue);
    expect(w.held, isFalse);
    expect(key('car-stop'), findsOneWidget);
    await t.tap(key('car-stop'));
    await t.tap(key('car-pause'));
    await t.pump(const Duration(milliseconds: 100));
    expect((w.running, w.paused), (true, false));
    // one with nothing heard is not kept, and says so
    await t.pump(const Duration(milliseconds: 800));
    final empty = w.current!;
    await t.tap(key('car-stop'));
    await t.pump(const Duration(milliseconds: 100));
    expect(w.sessions[empty.id], isNull);
    expect(find.text('NOTHING\nHEARD'), findsOneWidget);
    await each('nothing', on: [..._screens, ..._others]);
    // (until when STOP holds, whatever comes and goes meanwhile: wd_trip_test.dart)
    expect(w.held, isTrue);
    heard(2);
    expect(w.running, isFalse);
    await t.pump(const Duration(milliseconds: 800));
    await t.tap(key('car-start'));
    await t.pump(const Duration(milliseconds: 100));
    heard(3);
    expect(w.running, isTrue);

    // ---- the radio's storage full: said where the wardriver's lamp is, and what it means at a tap
    void stays() => MacDb.full.value = true; // (a write that goes through, as here, takes it back)
    stays();
    MacDb.full.addListener(stays);
    for (final z in [..._screens, ..._others]) {
      await each('no-space', on: [z]);
      expect(find.text('NO SPACE'), findsOneWidget, reason: px(z));
    }
    t.view.physicalSize = _screens.first;
    await _settle(t, 2);
    await t.tap(find.text('NO SPACE'));
    await _settle(t, 4);
    await _picture(t, 'no-space-said-${px(_screens.first)}');
    // ... beside the map, as wide as what is there
    final said = t.getRect(find.ancestor(of: find.textContaining('No room left'), matching: find.byType(Material)).first);
    expect(said.left, greaterThanOrEqualTo(t.getRect(find.byType(WdCarMap)).right));
    expect(said.width, greaterThan(230));
    MacDb.full
      ..removeListener(stays)
      ..value = false;
    await t.pump(const Duration(seconds: 12));
    await _settle(t, 4);
    expect(find.text('NO SPACE'), findsNothing);
    expect(key('car-stop').hitTestable(), findsOneWidget);
    // a worn storage that takes nothing more
    void worn() => MacDb.lost.value = true;
    worn();
    MacDb.lost.addListener(worn);
    for (final z in [..._screens, ..._others]) {
      await each('not-kept', on: [z]);
      expect(find.text('NOT KEPT'), findsOneWidget, reason: px(z));
    }
    t.view.physicalSize = _screens.first;
    await _settle(t, 2);
    await t.tap(find.text('NOT KEPT'));
    await _settle(t);
    expect(find.textContaining('takes nothing more'), findsOneWidget);
    MacDb.lost
      ..removeListener(worn)
      ..value = false;
    await t.pump(const Duration(seconds: 12));
    await _settle(t);
    expect(find.byType(SnackBar), findsNothing);
    // the database broken as the power went, and its copy in its place: said once, with the app in sight, and beside
    // the map as whatever else the app says by itself
    AppFront.I.value = false;
    MacDb.mended.value = clockNow() - 720;
    await _settle(t);
    expect(find.textContaining('restored'), findsNothing);
    AppFront.I.value = true;
    await _settle(t);
    expect(find.text('Saved data was damaged: restored from 12m ago'), findsOneWidget);
    expect(MacDb.mended.value, isNull);
    for (final z in _screens) {
      t.view.physicalSize = z;
      await _settle(t, 2);
      App.I.m.toast('L12 saved');
      await _settle(t, 12); // (the one before it goes, it comes)
      final said = t.getRect(find.ancestor(of: find.text('L12 saved'), matching: find.byType(Material)).first);
      final map = t.getRect(find.byType(WdCarMap));
      expect((said.left >= map.right, said.right <= z.width / t.view.devicePixelRatio + 0.1), (true, true), reason: '${px(z)}: $said beside $map');
      if (z == _screens.first) await _picture(t, 'said-${px(z)}');
      await t.pump(const Duration(seconds: 12));
      await _settle(t);
      expect(find.text('L12 saved'), findsNothing);
    }
    t.view.physicalSize = _screens.first;
    await _settle(t, 2);

    // ---- the layout put off in Settings: the app as it is anywhere else; on again
    CarScreen.I.wear(false);
    t.view.physicalSize = const Size(412, 892);
    await _settle(t, 4);
    expect(find.byType(CarDrive), findsNothing);
    expect(find.byType(SearchStrip), findsOneWidget);
    expect(t.takeException(), isNull);
    CarScreen.I.wear(true);
    t.view.physicalSize = _screens.first;
    await _settle(t, 4);
    expect(find.byType(CarDrive), findsOneWidget);
    expect(t.takeException(), isNull);

    await t.pumpWidget(const SizedBox());
    await t.pump(const Duration(seconds: 31));
    await _settle(t);
    FlutterError.onError = onError;
    t.view.reset();
    Board.I.detach();
    Board.I.reset();
    var over = false;
    await t.runAsync(() async {
      w.stopSession();
      unawaited(w.settle().then((_) => MacDb.reset()).then((_) => over = true));
    });
    for (var i = 0; i < 200 && !over; i++) {
      await _settle(t, 1);
    }
    expect(over, isTrue, reason: 'the wardrive kept');
    MacDb.factory = null;
    MacDb.pathOverride = null;
  });
}
