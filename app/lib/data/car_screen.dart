// Car mode: the app as a car's screen, on a radio that runs Android itself (an aftermarket head unit,
// Android Automotive) or on a phone or tablet in a mount. It wears its car layout there
// (views/car_view.dart): big keys, the wardrive map with you in the middle, the live detections, the
// Recon's state, everything drawn larger. Off until it is switched on, in Settings or on the Recon
// (car_mode.dart).
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'macdb.dart' show MacDb;
import 'steady.dart';

/// What the device says of itself (Android: CarFacts.kt): whether it is a car's radio, which goes by the
/// Recon's CAR MODE too.
class CarFacts {
  const CarFacts({this.automotive = false, this.tv = false, this.touch = true, this.battery = true, this.power = true, this.wide = false, this.simple, this.auto = false, this.carService, this.installer, this.initiating, this.says = ''});

  CarFacts.of(Map<Object?, Object?> m)
    : this(
        automotive: m['automotive'] == true,
        tv: m['tv'] == true,
        touch: m['touch'] != false,
        battery: m['battery'] != false,
        power: m['power'] != false,
        wide: m['wide'] == true,
        simple: m['simple'] as bool?,
        auto: m['auto'] == true,
        carService: m['carService'] as bool?,
        installer: m['installer'] as String?,
        initiating: m['initiating'] as String?,
        says: '${m['says'] ?? ''}',
      );

  /// Android Automotive: the car's own Android.
  final bool automotive;
  final bool tv, touch;

  /// A battery in it: a phone, a tablet. A radio has none (some say they have one all the same).
  final bool battery;

  /// Power comes in from outside, as it always does to a radio: not to a tablet with the Recon in its one port.
  final bool power;

  /// Its screen is wider than tall as it is built: no phone's is, a tablet's may be.
  final bool wide;

  /// Flutter draws the app by its older way, found out by the app itself or switched on by hand ([CarScreen.drawSimply]);
  /// null: it has only one here.
  final bool? simple;

  /// Android Auto is on this phone.
  final bool auto;

  /// Local service registration only. The Android Auto launcher is controlled by the host.
  final bool? carService;

  /// Who installed the app (Android's own installer after an update from GitHub; null: not told).
  final String? installer;

  /// Android Auto will list the app: the store's name is on it. Unknown sources must be on in Android Auto as well, which
  /// no app can read.
  /// Which app did the install: Android Auto believes [installer] only when this is Google's own installer
  /// (never adb's com.android.shell). Null: not told (before Android 11).
  final String? initiating;

  /// Android Auto lists the app (a Car App Library app: Unknown sources never covers it) only when Google's
  /// installer put it on with the store's name. ADD TO CAR on the phone does that; so does every update since.
  bool get tagged => installer == storeTag && (initiating == null || initiating == googleInstaller);
  static const storeTag = 'com.android.vending';
  static const googleInstaller = 'com.google.android.packageinstaller';

  /// The Android it really runs, its screen and its chip, in a line (Settings > Car).
  final String says;

  /// A car's radio, as far as it can be told: the car's own Android, a screen to touch with no battery
  /// behind it, or one built wide that has power with the Recon on its USB ([cable]). (One built upright that says
  /// it has a battery passes for a phone: it goes by its own switch alone.)
  bool radio({bool cable = false}) => automotive || (!tv && touch && (!battery || (cable && wide && power)));
}

/// Whether the app wears its car layout, followed as it changes.
class CarScreen extends ChangeNotifier {
  CarScreen._();
  static final I = CarScreen._();

  static const _ch = MethodChannel('ouispy/perm');

  Future<bool> openAutoSettings() async {
    try {
      return await _ch.invokeMethod<bool>('openAutoSettings') ?? false;
    } on PlatformException {
      return false;
    } on MissingPluginException {
      return false;
    }
  }

  bool _on = false;
  bool get on => _on || cast;

  /// The whole app stands on a car's own screen, through Android Auto (AutoWhole.kt): its car layout, whatever the switch
  /// says. The phone goes on as it is: its clock, its power and its bars are a phone's.
  bool cast = false;
  void casts(bool on) {
    if (on == cast) return;
    cast = on;
    notifyListeners();
  }

  /// There the car's own BACK key comes up over the app's picture: in which of the two upper corners, and the dots to the dp
  /// ([dots]: the car's own, 1 for 160 to the inch). Google's stands top left, older ones top right.
  final _corner = ValueNotifier((left: true, dots: 1.0));
  bool get keyLeft => _corner.value.left;
  bool get keyOnRight => cast && !keyLeft;
  double get dots => _corner.value.dots;

  /// Moving BACK during a session changes the layout only. Mode listeners
  /// start a new DRIVE page and re-centre the camera, so keep those separate.
  late final Listenable hostLayout = Listenable.merge([this, _corner]);

  void key({required bool left, required double dots}) {
    _corner.value = (left: left, dots: dots);
  }

  /// The room it takes there, the margin round it too, in the units of a place where one is [dpr] dots; none in the other corner.
  double keyRoom(double dpr, {required bool left}) => cast && left == keyLeft ? _keyDp * dots / dpr : 0;
  static const _keyDp = 84.0;

  CarFacts facts = const CarFacts();

  /// The switch as it was kept, and what the device says of itself (Android), before the first frame:
  /// the right layout from the start.
  Future<void> load(bool on) async {
    try {
      final p = await SharedPreferences.getInstance();
      zoom = (p.getDouble('car.zoom') ?? zoom).clamp(3.0, 21.0);
      SteadyClock.I.knew(p.getDouble('car.clock'), p.getDouble('car.oddclock'));
    } catch (_) {}
    if (defaultTargetPlatform == TargetPlatform.android) {
      MacDb.spare.ask = () => _ch.invokeMethod<int>('room');
      MacDb.copy.ask = (path) async => (await _ch.invokeListMethod<String>('dbCheck', path))!;
    }
    _wears(on);
    _sayMode();
    await learn();
  }

  /// What the device says of itself, asked (again: whether it has power may have changed).
  Future<void> learn() async {
    if (defaultTargetPlatform != TargetPlatform.android) return;
    try {
      final m = await _ch.invokeMapMethod<Object?, Object?>('car').timeout(const Duration(seconds: 2));
      if (m != null) facts = CarFacts.of(m);
    } catch (_) {} // (no such call: not a radio)
  }

  /// Flutter's older way of drawing from now on, or the newer one again (Drawing.kt): the app ends and opens again for
  /// it, so what waits to be written is written before ([Updater.beforeRestart]).
  Future<void> drawSimply(bool on) => _ch.invokeMethod<void>('simpleDrawing', on);

  /// Android's side knows of car mode with the app running or not: whether a Recon plugged in brings the app in front
  /// of what the driver looks at (CarTrip.kt).
  void _sayMode() {
    if (defaultTargetPlatform != TargetPlatform.android) return;
    unawaited(_ch.invokeMethod<void>('carMode', {'on': _on}).catchError((_) {}));
  }

  /// The layout put on or off; the switch itself is car_mode.dart's.
  void wear(bool on) {
    if (on == _on) return;
    _wears(on);
    _sayMode();
    _tellCable();
    notifyListeners();
  }

  void _wears(bool on) {
    _on = on;
    SteadyClock.I.car = on; // a radio's clock is not to be trusted as a phone's is
    MacDb.car = on; // ... nor is its power
  }

  /// The time, kept now and then (main.dart): a radio that starts without a date goes on from it.
  void keepClock() {
    if (!_on) return;
    final t = SteadyClock.I.toKeep, odd = SteadyClock.I.odd;
    unawaited(
      SharedPreferences.getInstance()
          .then((p) async {
            await p.setDouble('car.clock', t);
            if (odd != null) await p.setDouble('car.oddclock', odd);
          })
          .catchError((_) {}),
    );
  }

  /// The Recon on the USB, by name, or null: gone (usb_link.dart). While it is there, and for the few minutes in which
  /// one that went and comes back is the same trip's, Android keeps the app running behind whatever else the driver looks
  /// at, its wardrive on or not (LinkService.kt).
  void cable(String? name) {
    if (name == _cable) return;
    _cable = name;
    _tellCable();
  }

  String? _cable;
  bool _cableTold = false;
  Timer? _cableGone;

  void _tellCable() {
    _cableGone?.cancel();
    _cableGone = null;
    if (_on && _cable != null) {
      _cableTold = true;
      _sayCable({'name': _cable});
    } else if (_cableTold && _on) {
      _sayCable({'away': true});
      _cableGone = Timer(const Duration(minutes: 5), () {
        _cableTold = false;
        _sayCable({});
      });
    } else if (_cableTold) {
      _cableTold = false;
      _sayCable({});
    }
  }

  void _sayCable(Map<String, Object?> m) {
    if (defaultTargetPlatform != TargetPlatform.android) return;
    unawaited(_ch.invokeMethod<void>('carCable', m).catchError((_) {}));
  }

  /// How close in the car's map was last put: a radio starts the app afresh with every drive.
  double zoom = 16.5;
  Timer? _keepSoon;
  void keepZoom(double z) {
    zoom = z;
    _keepSoon?.cancel();
    _keepSoon = Timer(const Duration(seconds: 1), () => unawaited(SharedPreferences.getInstance().then((p) => p.setDouble('car.zoom', z)).catchError((_) => false)));
  }

  /// The car's own home screen, the app left running behind it (its way out: the car layout fills
  /// the screen, the system's bars off it).
  Future<void> home() async {
    try {
      await _ch.invokeMethod<void>('carHome');
    } catch (_) {}
  }

  /// The screen kept awake while the car layout is on view (a phone in a mount would go dark).
  Future<void> awake(bool on) async {
    if (defaultTargetPlatform != TargetPlatform.android) return;
    try {
      await _ch.invokeMethod<void>('carAwake', {'on': on && _on});
    } catch (_) {}
  }
}

/// The system's bars as the layout has them: off a car's screen (a swipe from the edge brings them
/// for a moment; MENU has the way to the car's own home), there on a phone.
Future<void> layoutBars() async => CarScreen.I.cast ? null : SystemChrome.setEnabledSystemUIMode(CarScreen.I.on ? SystemUiMode.immersiveSticky : SystemUiMode.edgeToEdge);

/// The ways the screen may turn, after a page that asked for its own: a phone is held upright, a
/// car's screen stays as it is built in (asked for upright, a radio turns the app on its side).
Future<void> layoutTurn() async => CarScreen.I.cast ? null : SystemChrome.setPreferredOrientations(CarScreen.I.on ? const [] : const [DeviceOrientation.portraitUp]);

/// The car's own pages are made for a screen this tall and at least this wide (the smallest radio
/// screen, 800x480); one built upright, the same the other way about.
const carShort = 480.0, carLong = 800.0;

/// How much larger than that a screen of [s] is: everything is drawn so many times larger, so a
/// key is as large a part of a 1280x720 radio as of an 800x480 one. A wider screen (1920x720) has
/// the same scale and more room across.
double carScale(Size s) {
  if (s.isEmpty) return 1;
  return math.min(s.shortestSide / carShort, s.longestSide / carLong);
}

/// The app's own pages, made for a phone in the hand, are drawn this much larger again: a car's
/// screen is read from twice as far.
const carPages = 1.2;

/// In the car's own scale: how wide the keys are down the side, how tall along the bottom of a screen
/// built upright, and how wide what stands beside the drive's map is on a screen [w] wide.
const carKeysW = 96.0, carKeysH = 84.0;
double carPanelW(double w) => (w * 0.33).clamp(264.0, 400.0);
