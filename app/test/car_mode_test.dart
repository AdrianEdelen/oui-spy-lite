// Car mode (data/car_mode.dart): off until it is switched on, in the app or on the Recon; one switch on a
// car's radio, whichever of the two was used and whether or not the other was there, for each Recon that comes; a
// phone by its own alone.
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/car_mode.dart';
import 'package:ouispy_mesh/data/car_screen.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/recon_sync.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/steady.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/views/wd_flag.dart' show WdMapPrefs, wireWardrive;
import 'package:shared_preferences/shared_preferences.dart';

/// A Recon's side of it: its switch, and what it answers.
class _Recon {
  _Recon([this.id = 'AC5E01']);
  final String id;
  bool on = false;
  final said = <String>[], got = <String>[];
  Future<bool> send(String line) async {
    got.add(line);
    if (line == 'carmode on' || line == 'carmode off') on = line.endsWith('on');
    said.add('OK carmode ${on ? 'on' : 'off'}');
    return true;
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  const radio = CarFacts(battery: false, wide: true), phone = CarFacts();
  late Settings s;
  late _Recon r;
  var now = 5000.0;

  setUp(() async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    s = Settings();
    await s.load();
    r = _Recon();
    carClock = () => now;
    now += 3600;
    reconCarModeAsked();
    CarScreen.I
      ..wear(false)
      ..facts = radio;
  });
  tearDown(() {
    carClock = () => SteadyClock.I.ran;
    CarScreen.I
      ..wear(false)
      ..facts = const CarFacts();
  });

  // what the Recon said since, in the app's ears
  Future<void> hear({bool cable = false}) async {
    while (r.said.isNotEmpty) {
      final l = r.said.removeAt(0);
      followReconCarMode(s, l.endsWith('on'), id: r.id, cable: cable, send: r.send);
      await Future<void>.value();
    }
  }

  // the link comes up: the Recon is asked
  Future<void> link({bool cable = false}) async {
    reconCarModeAsked();
    await r.send('carmode');
    await hear(cable: cable);
  }

  test('off out of the box, and kept as it is switched', () async {
    expect(s.carMode, isFalse);
    expect(CarScreen.I.on, isFalse);
    await CarScreen.I.load(s.carMode);
    expect(CarScreen.I.on, isFalse, reason: 'a radio too');
    pickCarMode(s, true, send: r.send);
    expect(CarScreen.I.on, isTrue);
    await s.save();
    final again = Settings();
    await again.load();
    expect(again.carMode, isTrue);
    CarScreen.I.wear(false);
    await CarScreen.I.load(again.carMode);
    expect(CarScreen.I.on, isTrue, reason: 'from the first frame of the next start');
  });

  test('what is a car\'s radio, and what is not', () {
    expect(phone.radio(), isFalse);
    expect(phone.radio(cable: true), isFalse, reason: 'a phone with the Recon on its USB');
    expect(const CarFacts(wide: true).radio(), isFalse, reason: 'a tablet');
    expect(const CarFacts(wide: true).radio(cable: true), isTrue, reason: 'a wide screen with the Recon on its USB');
    expect(const CarFacts(wide: true, power: false).radio(cable: true), isFalse, reason: 'a tablet or a folding phone, the Recon in its one port');
    expect(CarFacts.of(const {'wide': true, 'power': false}).radio(cable: true), isFalse);
    expect(CarFacts.of(const {'wide': true}).radio(cable: true), isTrue);
    expect(const CarFacts(automotive: true).radio(), isTrue);
    expect(radio.radio(), isTrue);
    expect(const CarFacts(battery: false, tv: true, wide: true).radio(cable: true), isFalse, reason: 'a TV box');
    expect(const CarFacts(battery: false, touch: false).radio(), isFalse);
    expect(CarFacts.of(const {}).radio(cable: true), isFalse);
    expect(CarFacts.of(const {'battery': false, 'wide': true}).radio(), isTrue);
    expect(CarFacts.of(const {'automotive': true}).radio(), isTrue);
    expect(CarFacts.of(const {'says': 'Android 13, 1024 x 600, arm64-v8a'}).says, 'Android 13, 1024 x 600, arm64-v8a');
    expect(CarFacts.of(const {}).says, isEmpty);
    expect([for (final v in [null, false, true]) CarFacts.of({'simple': v}).simple], [null, false, true], reason: 'Flutter\'s older way of drawing: no choice, not in use, in use');
  });

  test('switched on the Recon: the radio goes into car mode and out of it', () async {
    await link();
    expect(CarScreen.I.on, isFalse);
    expect(r.got, ['carmode'], reason: 'both off: nothing to tell');
    await r.send('carmode on'); // (pressed there: it says so)
    await hear();
    expect(CarScreen.I.on, isTrue);
    expect(s.carMode, isTrue);
    await r.send('carmode off');
    await hear();
    expect(CarScreen.I.on, isFalse);
    expect(s.carMode, isFalse);
  });

  test('switched in the app on a radio: the Recon has it too, and off there is off here', () async {
    await link();
    pickCarMode(s, true, send: r.send);
    await hear();
    expect(r.on, isTrue);
    now += 5;
    await r.send('carmode off');
    await hear();
    expect(CarScreen.I.on, isFalse);
    pickCarMode(s, true, send: r.send);
    await hear();
    pickCarMode(s, false, send: r.send);
    await hear();
    expect(r.on, isFalse);
    expect(CarScreen.I.on, isFalse);
  });

  test('switched while the other was away: the one that changed counts', () async {
    // on in the app before any Recon was there
    pickCarMode(s, true, send: (_) async => false);
    now += 5;
    await link();
    expect(CarScreen.I.on, isTrue);
    expect(r.on, isTrue, reason: 'told');
    // off on the Recon at home
    r.on = false;
    await link();
    expect(CarScreen.I.on, isFalse);
    // on again at home
    r.on = true;
    await link();
    expect(CarScreen.I.on, isTrue);
    // off in the app with the Recon away
    pickCarMode(s, false, send: (_) async => false);
    now += 5;
    await link();
    expect(r.on, isFalse);
    expect(CarScreen.I.on, isFalse);
    // and all of it over an app that started anew
    await s.save();
    final again = Settings();
    await again.load();
    expect(again.carMode, isFalse);
    expect(again.carRecons, {'AC5E01': false});
  });

  test('two Recons, each with its own switch: the other one changes nothing that nobody switched', () async {
    final a = r, b = _Recon('AC5E02');
    await link();
    pickCarMode(s, true, send: r.send);
    await hear();
    now += 5;
    expect(a.on, isTrue);
    expect(s.carRecons, {'AC5E01': true});
    // the second one for the first time: on here, so on there
    r = b;
    await link();
    expect((b.on, CarScreen.I.on), (true, true));
    // switched off here with it linked; the first one hears of that when it is back
    now += 5;
    pickCarMode(s, false, send: r.send);
    await hear();
    expect((a.on, b.on), (true, false));
    now += 5;
    r = a;
    await link();
    expect((a.on, b.on, CarScreen.I.on), (false, false, false));
    // switched on at home, on the second
    b.on = true;
    r = b;
    await link();
    expect(CarScreen.I.on, isTrue);
    r = a;
    await link();
    expect((a.on, CarScreen.I.on), (true, true));
    expect(s.carRecons, {'AC5E01': true, 'AC5E02': true});
    // one never met that is on switches the radio on
    CarScreen.I.wear(false);
    s
      ..carMode = false
      ..carRecons = {};
    r = _Recon('AC5E03')..on = true;
    await link();
    expect(CarScreen.I.on, isTrue);
  });

  test('a radio without a date: switching car mode sets the app\'s clock years on or back, and the Recon is followed all the same', () async {
    final was = SteadyClock.I;
    addTearDown(() => SteadyClock.I = was);
    var run = 20.0;
    SteadyClock.I = SteadyClock(wall: () => DateTime.utc(2018).add(Duration(milliseconds: (run * 1000).round())), run: () => run)..knew(1797200000);
    carClock = () => SteadyClock.I.ran;
    await link();
    for (final on in [true, false]) {
      pickCarMode(s, on, send: r.send);
      await hear();
      run += 2;
      await r.send('carmode ${on ? 'off' : 'on'}'); // (pressed there)
      await hear();
      expect(CarScreen.I.on, !on);
      run += 2;
    }
  });

  test('twice in a hurry: the last one stands, on both', () async {
    await link();
    pickCarMode(s, true, send: r.send);
    pickCarMode(s, false, send: r.send);
    expect(r.said, ['OK carmode on', 'OK carmode off']);
    final seen = <bool>[];
    void note() => seen.add(CarScreen.I.on);
    CarScreen.I.addListener(note);
    await hear();
    CarScreen.I.removeListener(note);
    expect(seen, isEmpty, reason: 'the answer to the first one switches nothing back');
    expect(CarScreen.I.on, isFalse);
    expect(r.on, isFalse);
  });

  test('a Recon that does not take it is told once a link, and the app stays as it was switched', () async {
    var told = 0;
    Future<bool> deaf(String line) async {
      told++;
      return true;
    }

    pickCarMode(s, true, send: deaf);
    now += 5;
    told = 0;
    reconCarModeAsked();
    for (var i = 0; i < 5; i++) {
      followReconCarMode(s, false, id: r.id, send: deaf);
    }
    expect(told, 1);
    expect(CarScreen.I.on, isTrue);
  });

  test('a phone goes by its own switch: a Recon left on for the car changes nothing in the hand', () async {
    CarScreen.I.facts = phone;
    r.on = true;
    await link();
    await link(cable: true);
    expect(CarScreen.I.on, isFalse);
    pickCarMode(s, true, send: r.send);
    expect(CarScreen.I.on, isTrue, reason: 'in a mount');
    pickCarMode(s, false, send: r.send);
    await hear();
    expect(CarScreen.I.on, isFalse);
    expect(r.on, isTrue, reason: 'nor does the phone\'s switch change the Recon\'s');
    pickReconCarMode(false, send: r.send); // (its own row in Settings does)
    expect(r.on, isFalse);
  });

  test('the Recon\'s word, read off its console; asked first at every link', () {
    final got = <bool>[];
    Board.onCarMode = got.add;
    addTearDown(() => Board.onCarMode = null);
    final b = Board();
    expect(Board.reconCarMode.value, isNull);
    for (final l in ['OK carmode on', 'OK carmode off', 'OK carmode', 'ERR usage: carmode [on|off]', 'OK carmode on']) {
      b.feed(l);
    }
    expect(got, [true, false, true]);
    expect(Board.reconCarMode.value, isTrue);
    b.reset();
    expect(Board.reconCarMode.value, isNull, reason: 'another board');
    expect(ReconSync.asks('detector', ReconCtl()).first, ReconCmd.carMode);
    expect(ReconSync.asks('detector', ReconCtl(), recon: false), isNot(contains(ReconCmd.carMode)));
  });

  test('the Recon says the time with it, once it has one: a radio that lost its own goes by it', () {
    final was = SteadyClock.I;
    addTearDown(() => SteadyClock.I = was);
    // switched on without a date, and the app last ran yesterday
    var run = 20.0;
    SteadyClock.I = SteadyClock(wall: () => DateTime.utc(2018).add(Duration(milliseconds: (run * 1000).round())), run: () => run)
      ..car = true
      ..knew(1797200000);
    expect((SteadyClock.I.known, clockNow()), (null, 1797200000));
    final got = <bool>[], b = Board();
    Board.onCarMode = got.add;
    addTearDown(() => Board.onCarMode = null);
    // an older Recon, or one that has no time either
    b.feed('OK carmode on');
    expect(SteadyClock.I.known, isNull);
    // nor is anything else on the line a time
    for (final l in ['OK carmode on at', 'OK carmode on at now', 'OK carmode on at 12', 'OK carmode on at 1797250000 x']) {
      b.feed(l);
    }
    expect(got, [true]);
    expect(SteadyClock.I.known, isNull);
    b.feed('OK carmode off at 1797250000');
    expect(got, [true, false]);
    expect(Board.reconCarMode.value, isFalse);
    expect(SteadyClock.I.known, 1797250000);
    expect(clockNow(), 1797250000);
    run += 60;
    expect(clockNow(), 1797250060);
    b.reset();
  });

  test('the maps turn with you from the moment the car layout is on, and a car\'s choice is its own', () async {
    final pr = WdMapPrefs.I;
    await pr.load();
    pr.set((p) => p.drive = false); // a phone's maps, north up
    CarScreen.I.wear(true);
    expect(pr.drive && pr.lock, isTrue, reason: 'on from the first moment');
    pr.set((p) => p.drive = false);
    CarScreen.I.wear(false);
    pr.set((p) => p.drive = true);
    CarScreen.I.wear(true);
    expect(pr.drive, isFalse, reason: 'as it was left in the car');
    CarScreen.I.wear(false);
    expect(pr.drive, isTrue, reason: 'as it was left on the phone');
    // and both kept
    await pumpEventQueue();
    final p = await SharedPreferences.getInstance();
    expect((p.getBool('wdmap.drive'), p.getBool('wdmap.drive.car')), (true, false));
    pr.set((p) => p.drive = false);
  });

  test('in a car a loose plug or a petrol stop is one drive; on a phone the cable out ends it', () async {
    final m = Model();
    wireWardrive(m);
    Wardrive.onHeard = null; // (what it alerts is another test's)
    addTearDown(() {
      Wardrive.nodePlace = null;
      Wardrive.oneDrive = () => false;
    });
    final w = Wardrive(persist: false);
    var t = DateTime.now().millisecondsSinceEpoch / 1000;
    void heard(int n) => w.ingest({'t': 'ble', 'mac': '02:10:00:00:AA:0$n', 'rssi': -60}, ts: t);

    // on a phone, as ever: the cable out, and the drive is saved
    heard(1);
    final a = w.current!;
    w.sourceGone();
    expect(w.running, isFalse);
    expect(a.ended, isTrue);

    // in a car: the cable out and in (the app turns to its dashboard's side in between: [all]), and on
    CarScreen.I.wear(true);
    heard(2);
    final b = w.current!;
    expect(b.id, isNot(a.id));
    w.sourceGone();
    w.sourceGone(all: true);
    expect(w.current, same(b));
    t += 12 * 60; // a petrol stop
    w.checkIdle(t);
    heard(3);
    expect(w.current, same(b));
    expect(b.devices.length, 2);
    // paused stays paused
    w.pause();
    w.sourceGone(all: true);
    expect(w.paused, isTrue);
    expect(w.current, same(b));
    w.resume();
    // parked and gone: saved, its end the last that was heard
    final last = t;
    heard(4);
    t += wdSessionGapS + 60;
    w.checkIdle(t);
    expect(w.running, isFalse);
    expect(b.ended, isTrue);
    expect(b.end, last);
    expect(w.past.map((s) => s.id), containsAll([a.id, b.id]));
  });

  test("STOP holds in a car, until START or the next trip (its rules: wd_trip_test.dart); on a phone the next find begins another", () async {
    wireWardrive(Model());
    Wardrive.onHeard = null; // (what it alerts is another test's)
    addTearDown(() {
      Wardrive.nodePlace = null;
      Wardrive.oneDrive = () => false;
    });
    final w = Wardrive(persist: false);
    var n = 0;
    void heard() => w.ingest({'t': 'ble', 'mac': '02:10:00:00:BB:${(++n).toString().padLeft(2, '0')}', 'rssi': -60});
    heard();
    w.stopSession();
    heard();
    expect((w.held, w.running), (false, true));
    CarScreen.I.wear(true);
    w.stopSession();
    heard();
    expect((w.held, w.running), (true, false));
    // the layout taken off again: a phone's rules at once
    CarScreen.I.wear(false);
    expect(w.held, isFalse);
    heard();
    expect(w.running, isTrue);
    CarScreen.I.wear(true);
    w.stopSession();
    await w.startSession();
    expect((w.held, w.running), (false, true));
  });
}
