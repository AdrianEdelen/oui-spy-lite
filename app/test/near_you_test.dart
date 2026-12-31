// Near you now (near_you.dart): a device the user was told stays around or follows us is kept in
// view while it is near: a notification that stays up with its clock (Android), brought up to
// date as the reports come; unheard 90 s, it comes down and a note says it went and after how
// long; heard again on the same visit, near again with its clock as it was; swiped away, it stays
// away; Silence everything takes them down; the reminder knock (Settings > Following). With it, the
// switch that sounds the alert tones on silent (sounds.dart), and the order the links are listed
// in (Model.liveConns).
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/follow.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/near_you.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/sounds.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/follow_view.dart';
import 'package:ouispy_mesh/views/sound_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _dev = 'AA:BB:CC:00:00:01', _dev2 = 'AA:BB:CC:00:00:02';
const _cam = 'Axon body cam: Axon Enterprise OUI (IEEE)';
const _t0 = 1.8e9;
const _lat0 = 45.0, _lon0 = 7.0;

/// [m] metres north of the start.
double _north(double m) => _lat0 + m / 111195.0;

/// [ts] (s) as the notification's clock has it.
DateTime _at(double ts) => DateTime.fromMillisecondsSinceEpoch((ts * 1000).round());

/// "14:05" for [ts], as the gone note says it.
String _hm(double ts) {
  final at = _at(ts);
  return '${at.hour.toString().padLeft(2, '0')}:${at.minute.toString().padLeft(2, '0')}';
}

/// A phone's notifications: what went up, what came down, what the system lists now (the shade:
/// a test swipes one away by taking it out), the reminders, and the clock.
class _Phone {
  _Phone(Model m, {bool keepsUp = true, ({bool following, double since})? Function(String mac)? told}) {
    n = NearYou(
      m,
      post: (x) async {
        posts.add(x);
        shade.add(x.id);
      },
      cancel: (id) async {
        cancels.add(id);
        shade.remove(id);
      },
      showing: () async => {...shade},
      remind: (title, body) => reminds.add('$title: $body'),
      told: told ?? ((mac) => toldOf[mac]),
      on: () => allowed,
      live: () => linked,
      keepsUp: keepsUp,
      clock: () => t,
    );
  }
  late final NearYou n;
  double t = _t0;
  bool allowed = true, linked = true;
  final posts = <NearNote>[];
  final cancels = <int>[];
  final shade = <int>{};
  final reminds = <String>[];

  /// What the follow log says of each device (a test's own).
  final toldOf = <String, ({bool following, double since})>{};

  /// [s] s on, and the app's tick.
  Future<void> at(double s) async {
    t = s;
    await n.tick();
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('near you', () {
    late Model m;
    late _Phone p;
    setUp(() {
      m = Model();
      m.targets[_dev] = Target(_dev)..descr = _cam;
      p = _Phone(m)..toldOf[_dev] = (following: false, since: _t0 - 300);
    });

    test('told: up at once, silent and staying up, its clock from the first sighting of the visit', () {
      p.n.toldNow(_dev.toLowerCase());
      final n = p.posts.single;
      expect(n.id, nearIdBase);
      expect(n.title, 'STAYING AROUND');
      expect(n.ongoing, isTrue);
      expect(n.following, isFalse);
      expect(n.since, _at(_t0 - 300));
      expect(n.body, _cam);
      expect(p.n.nearNow.single.mac, _dev);
      // told again on the same visit (a node tells it too): brought up to date, no second one
      p.n.toldNow(_dev);
      expect(p.posts.length, 2);
      expect(p.shade, {nearIdBase});
    });

    test('a device with no entry in the list: named as its newest detection, as its alert was', () {
      m.ingestDet({'id': 1, 'ts': m.now, 'node': 'AB12CD', 'mac': _dev2, 'type': 'SVC', 'descr': 'Flock: Falcon camera', 'dom': 'ble', 'source': 'ble'});
      m.targets.remove(_dev2);
      p.toldOf[_dev2] = (following: false, since: _t0);
      p.n.toldNow(_dev2);
      expect(p.posts.single.body, 'Flock: Falcon camera');
    });

    test('brought up to date as the reports come: its node and signal at once, then at most every 10 s, and again every minute', () {
      p.n.toldNow(_dev);
      p.t = _t0 + 1;
      p.n.heard(_dev, node: 'ab12cd', rssi: -70); // the first with its node and signal: at once
      expect(p.posts.length, 2);
      expect(p.posts.last.body, '$_cam  ·  -70 dBm  ·  heard by AB12CD');
      p.t = _t0 + 5;
      p.n.heard(_dev, node: 'AB12CD', rssi: -60); // louder, 4 s on: not yet
      expect(p.posts.length, 2);
      p.t = _t0 + 11;
      p.n.heard(_dev, node: 'AB12CD', rssi: -60); // 10 s on: the new words
      expect(p.posts.length, 3);
      expect(p.posts.last.body, '$_cam  ·  -60 dBm  ·  heard by AB12CD');
      expect(p.posts.last.since, _at(_t0 - 300), reason: 'its clock as it was');
      p.t = _t0 + 30;
      p.n.heard(_dev, node: 'AB12CD', rssi: -60); // nothing new
      expect(p.posts.length, 3);
      p.t = _t0 + 71;
      p.n.heard(_dev, node: 'AB12CD', rssi: -60); // a minute on: up again, so it never times out
      expect(p.posts.length, 4);
      expect(p.posts.every((n) => n.id == nearIdBase && n.ongoing), isTrue);
    });

    test('a node with a name is named', () {
      m.nodes['AB12CD'] = FleetNode({'id': 'AB12CD', 'alias': 'Back porch'});
      p.n.toldNow(_dev);
      p.n.heard(_dev, node: 'AB12CD', rssi: -70);
      expect(p.posts.last.body, '$_cam  ·  -70 dBm  ·  heard by Back porch');
    });

    test('unheard 90 s: down, and a note how long it stayed, when and by which node it was last heard', () async {
      p.n.toldNow(_dev);
      p.n.heard(_dev, node: 'AB12CD', rssi: -70);
      await p.at(_t0 + 80);
      expect(p.n.nearNow, isNotEmpty, reason: '80 s unheard: still near');
      expect(p.shade, {nearIdBase});
      await p.at(_t0 + 91);
      expect(p.n.nearNow, isEmpty);
      expect(p.cancels, contains(nearIdBase));
      final g = p.posts.last;
      expect(g.id, nearGoneBase);
      expect(g.ongoing, isFalse);
      expect(g.since, isNull);
      expect(g.title, 'GONE AFTER 5 MIN');
      expect(g.body, '$_cam  ·  was staying around  ·  last heard ${_hm(_t0)} by AB12CD');
      expect(p.shade, {nearGoneBase}, reason: 'the note stays in the shade, the live one is down');
      // nothing more while it is gone
      final n = p.posts.length;
      await p.at(_t0 + 600);
      expect(p.posts.length, n);
    });

    test('gone with no board linked: the note says so', () async {
      p.n.toldNow(_dev);
      p.linked = false;
      await p.at(_t0 + 100);
      expect(p.posts.last.body, '$_cam  ·  was staying around  ·  last heard ${_hm(_t0)}  ·  no board linked now');
    });

    test('heard again on the same visit: near again, its clock as it was, the gone note down', () async {
      p.n.toldNow(_dev);
      await p.at(_t0 + 100);
      expect(p.shade, {nearGoneBase});
      p.t = _t0 + 200;
      p.n.heard(_dev, node: 'AB12CD', rssi: -65);
      expect(p.n.nearNow.single.mac, _dev);
      expect(p.shade, {nearIdBase});
      expect(p.posts.last.id, nearIdBase);
      expect(p.posts.last.since, _at(_t0 - 300));
    });

    test('a new visit the follow log has not told yet: nothing, until it tells it', () async {
      p.n.toldNow(_dev);
      await p.at(_t0 + 100);
      p.toldOf.remove(_dev);
      p.t = _t0 + 2000;
      p.n.heard(_dev, node: 'AB12CD');
      expect(p.n.near, isEmpty);
      expect(p.shade, {nearGoneBase}, reason: "the last visit's note stays until this one is told");
      p.toldOf[_dev] = (following: false, since: _t0 + 2000);
      p.t = _t0 + 2020;
      p.n.toldNow(_dev);
      expect(p.shade, {nearIdBase}, reason: 'the same id as before, the old note down');
      expect(p.posts.last.since, _at(_t0 + 2000));
    });

    test('a report from a catch-up (heard minutes ago) brings nothing back', () {
      p.n.heard(_dev, ts: m.now - 120);
      expect(p.n.near, isEmpty);
      expect(p.posts, isEmpty);
      p.n.heard(_dev, ts: m.now - 5);
      expect(p.posts.single.id, nearIdBase);
    });

    test('following: FOLLOWING YOU; one staying around found to follow us turns to following', () {
      p.toldOf[_dev2] = (following: true, since: _t0 - 1200);
      p.n.toldNow(_dev2);
      expect(p.posts.single.title, 'FOLLOWING YOU');
      expect(p.posts.single.following, isTrue);
      expect(p.posts.single.since, _at(_t0 - 1200));
      p.n.toldNow(_dev);
      expect(p.posts.last.title, 'STAYING AROUND');
      p.toldOf[_dev] = (following: true, since: _t0 - 900);
      p.t = _t0 + 1;
      p.n.toldNow(_dev);
      expect(p.posts.last.id, nearIdBase + 1);
      expect(p.posts.last.title, 'FOLLOWING YOU');
    });

    test('swiped away: it stays away while it is near, and no note when it goes; gone and back, up again', () async {
      p.n.toldNow(_dev);
      await p.at(_t0 + 1); // the system lists it
      p.shade.remove(nearIdBase); // the user swipes it away
      await p.at(_t0 + 5);
      expect(p.n.near[_dev]!.dismissed, isTrue);
      final n = p.posts.length;
      for (var s = 10; s <= 80; s += 10) {
        p.t = _t0 + s;
        p.n.heard(_dev, node: 'AB12CD', rssi: -50);
        await p.n.tick();
      }
      expect(p.shade, isEmpty);
      expect(p.posts.length, n);
      await p.at(_t0 + 175); // 95 s unheard: gone, and no note
      expect(p.n.nearNow, isEmpty);
      expect(p.shade, isEmpty);
      expect(p.posts.length, n);
      p.t = _t0 + 300; // back: up again
      p.n.heard(_dev, node: 'AB12CD');
      expect(p.shade, {nearIdBase});
    });

    test('Silence everything or Notifications off: all down, none while off; on again, up again', () async {
      p.n.toldNow(_dev);
      p.allowed = false;
      await p.at(_t0 + 5);
      expect(p.shade, isEmpty);
      p.t = _t0 + 30;
      p.n.heard(_dev, rssi: -60);
      expect(p.shade, isEmpty);
      p.allowed = true;
      await p.at(_t0 + 35);
      expect(p.shade, {nearIdBase});
      // it goes while all is silenced: no note
      p.allowed = false;
      final n = p.posts.length;
      await p.at(_t0 + 200);
      expect(p.shade, isEmpty);
      expect(p.posts.length, n);
    });

    test('the reminder: none until set; then the knock every 2 minutes while any is near, naming what is', () async {
      p.n.toldNow(_dev);
      for (var s = 5; s <= 300; s += 5) {
        p.t = _t0 + s;
        p.n.heard(_dev);
        await p.n.tick();
      }
      expect(p.reminds, isEmpty);
      p.n.remindMin = () => 2;
      for (var s = 305; s <= 550; s += 5) {
        p.t = _t0 + s;
        p.n.heard(_dev);
        await p.n.tick();
      }
      // set at 305 s: at 425 and 545
      expect(p.reminds, ['STILL NEAR: $_cam  ·  12 min', 'STILL NEAR: $_cam  ·  14 min']);
      m.targets[_dev2] = Target(_dev2)..descr = 'Tracker: Tile';
      p.toldOf[_dev2] = (following: true, since: _t0 + 500);
      p.n.toldNow(_dev2);
      for (var s = 555; s <= 670; s += 5) {
        p.t = _t0 + s;
        p.n.heard(_dev);
        p.n.heard(_dev2);
        await p.n.tick();
      }
      expect(p.reminds.last, 'STILL NEAR: 2 still near: $_cam, Tracker: Tile');
      expect(p.reminds.length, 3);
      // both gone: none
      for (var s = 700; s <= 1200; s += 5) {
        await p.at(_t0 + s);
      }
      expect(p.reminds.length, 3);
      expect(p.n.nearNow, isEmpty);
    });

    test('on an iPhone or a computer: no notification stays up; the gone note and the reminder still come', () async {
      final q = _Phone(m, keepsUp: false)..toldOf[_dev] = (following: false, since: _t0 - 300);
      q.n.remindMin = () => 1;
      q.n.toldNow(_dev);
      expect(q.posts, isEmpty);
      for (var s = 5; s <= 70; s += 5) {
        q.t = _t0 + s;
        q.n.heard(_dev, node: 'AB12CD', rssi: -60);
        await q.n.tick();
      }
      expect(q.posts, isEmpty);
      expect(q.reminds.length, 1);
      await q.at(_t0 + 200);
      expect(q.posts.single.id, nearGoneBase);
      expect(q.posts.single.title, 'GONE AFTER 6 MIN');
      expect(q.cancels, isNot(contains(nearIdBase)));
    });

    test('started again: a notification the last run left up comes down, nothing else', () async {
      p.shade.addAll({nearIdBase + 3, nearGoneBase + 1, 2001});
      await p.n.start();
      p.n.stop();
      expect(p.shade, {nearGoneBase + 1, 2001});
    });

    test("forgotten (its detections deleted, or it is the user's own gear): its notifications go", () async {
      p.toldOf[_dev2] = (following: false, since: _t0);
      p.n.toldNow(_dev);
      p.n.toldNow(_dev2);
      await p.at(_t0 + 100); // both gone: their notes up
      p.t = _t0 + 110;
      p.n.heard(_dev2); // back
      expect(p.shade, {nearGoneBase, nearIdBase + 1});
      p.n.forget(_dev.toLowerCase());
      expect(p.shade, {nearIdBase + 1});
      p.n.clear();
      expect(p.shade, isEmpty);
      expect(p.n.near, isEmpty);
    });
  });

  group('with the follow log', () {
    late Model m;
    late FollowLog f;
    late _Phone p;
    var t = _t0;

    setUp(() {
      m = Model();
      m.targets[_dev] = Target(_dev)..descr = _cam;
      m.targets[_dev2] = Target(_dev2)..descr = 'Tracker: AirTag, separated';
      t = _t0;
      f = FollowLog.test()
        ..clock = (() => t)
        ..ours = ((n) => n == 'RECON')
        ..tellAfter = ((mac) => mac == _dev ? 15 : 0);
      f.configure(rules: FollowRules.medium);
      p = _Phone(m, told: f.toldNow);
      // as the app has it (follow_view.dart wireFollow): told, then near
      f.onStaying = (r, at, ts) => p.n.toldNow(r.mac);
      f.onFollowing = (r, e) => p.n.toldNow(r.mac);
    });

    /// The Recon we carry hears [mac] at [ts] ([northM] up the road, or no fix): the log, then
    /// the phone, as the app's sighting does.
    void hear(String mac, double ts, {double? northM}) {
      t = ts;
      p.t = ts;
      f.heard(mac, ts, node: 'RECON', lat: northM == null ? null : _north(northM), lon: northM == null ? null : _lon0, acc: 8);
      p.n.heard(mac, node: 'RECON');
    }

    test('a body cam heard 20 s near us: STAYING AROUND, its clock from its first sighting', () {
      hear(_dev, _t0);
      hear(_dev, _t0 + 10);
      expect(p.posts, isEmpty);
      hear(_dev, _t0 + 20);
      expect(p.posts.last.title, 'STAYING AROUND');
      expect(p.posts.last.since, _at(_t0));
      expect(f.toldNow(_dev), (following: false, since: _t0));
    });

    test('gone, then a new visit 20 minutes on: nothing until it has stayed again, then a fresh clock', () async {
      for (var s = 0; s <= 60; s += 10) {
        hear(_dev, _t0 + s);
      }
      await p.at(_t0 + 160);
      expect(p.posts.last.title, 'GONE AFTER 1 MIN');
      expect(p.shade, {nearGoneBase});
      hear(_dev, _t0 + 1260);
      expect(f.toldNow(_dev), isNull);
      expect(p.n.near, isEmpty);
      hear(_dev, _t0 + 1270);
      expect(p.n.near, isEmpty);
      hear(_dev, _t0 + 1280); // 20 s: told again
      expect(p.shade, {nearIdBase});
      expect(p.posts.last.title, 'STAYING AROUND');
      expect(p.posts.last.since, _at(_t0 + 1260));
    });

    test('the app started again, the log kept: the next report brings it back with the clock of its visit', () {
      for (var s = 0; s <= 60; s += 10) {
        hear(_dev, _t0 + s);
      }
      final q = _Phone(m, told: f.toldNow)..t = _t0 + 70;
      q.n.heard(_dev, node: 'RECON');
      expect(q.posts.single.title, 'STAYING AROUND');
      expect(q.posts.single.since, _at(_t0));
      // one never told: nothing
      q.n.heard(_dev2, node: 'RECON');
      expect(q.posts.length, 1);
    });

    test('a drive: following, told once on the trip, FOLLOWING YOU from where the trip began', () {
      for (var i = 0; i <= 30; i++) {
        hear(_dev2, _t0 + i * 30, northM: i * 250.0);
      }
      expect(f.verdictOf(_dev2)!.kind, FollowKind.following);
      final e = f.verdictOf(_dev2)!.episodes.last;
      expect(p.posts.where((n) => n.id == nearIdBase).first.title, 'FOLLOWING YOU');
      expect(p.posts.last.since, _at(e.from));
      expect(f.toldNow(_dev2), (following: true, since: e.from));
    });

    test('a body cam that stays around us as we drive, then turns out to follow: FOLLOWING YOU, its clock as it was', () {
      for (var i = 0; i <= 30; i++) {
        hear(_dev, _t0 + i * 30, northM: i * 250.0);
      }
      expect(p.posts.first.title, 'STAYING AROUND');
      expect(p.posts.last.title, 'FOLLOWING YOU');
      expect(p.posts.last.since, _at(_t0));
      expect({for (final n in p.posts) n.id}, {nearIdBase});
    });
  });

  group('sound on silent', () {
    test("an alert's tone has a channel of its own at the alarm's volume; a node's jingle never", () async {
      expect(Sounds.channelOf(Sfx.hit, 80, true), 'sfx_hit_80_v');
      expect(Sounds.channelOf(Sfx.hit, 80, true, alarm: true), 'sfx_hit_80_v_a');
      expect(Sounds.channelOf(Sfx.watch, 40, false, alarm: true), 'sfx_watch_40_q_a');
      SharedPreferences.setMockInitialValues({});
      final s = Settings();
      await s.load();
      Sounds.I
        ..s = s
        ..m = Model();
      expect(Sfx.values.where(Sounds.I.alarmFor), isEmpty, reason: 'off until set');
      s.alarmSound = true;
      expect(Sfx.values.where((e) => !Sounds.I.alarmFor(e)), [Sfx.nodeDown, Sfx.nodeUp]);
    });

    test('Sound on silent and the reminder are kept; a reminder time the app does not offer reads as off', () async {
      SharedPreferences.setMockInitialValues({});
      final s = Settings();
      await s.load();
      expect(s.alarmSound, isFalse);
      expect(s.nearRemindMin, 0);
      s
        ..alarmSound = true
        ..nearRemindMin = 2;
      await s.save();
      final s2 = Settings();
      await s2.load();
      expect(s2.alarmSound, isTrue);
      expect(s2.nearRemindMin, 2);
      SharedPreferences.setMockInitialValues({'nearRemindMin': 7});
      final s3 = Settings();
      await s3.load();
      expect(s3.nearRemindMin, 0);
    });
  });

  test('the links are listed board over Bluetooth first, then board on USB, then the dashboard', () {
    final m = Model();
    for (final k in ['dash', 'usb', 'ble']) {
      m.conn(k).link = Link.up;
    }
    expect([for (final c in m.liveConns) c.key], ['ble', 'usb', 'dash']);
    m.conn('ble').link = Link.off;
    expect([for (final c in m.liveConns) c.key], ['usb', 'dash']);
  });

  group('the screens', () {
    late Model m;
    late Settings s;
    Future<void> setUpApp(WidgetTester t) async {
      t.view.physicalSize = const Size(412 * 3, 2400 * 3);
      t.view.devicePixelRatio = 3;
      addTearDown(t.view.reset);
      await t.runAsync(() async {
        SharedPreferences.setMockInitialValues({});
        FlutterSecureStorage.setMockInitialValues({});
        m = Model();
        s = Settings();
        await s.load();
        App.I = App.forTest(m, s, Dashboard(m, s));
        Sounds.I
          ..s = s
          ..m = m;
      });
    }

    Widget app(Widget home) => MaterialApp(theme: buildTheme(), home: home);

    Future<void> settle(WidgetTester t) async {
      await t.pump();
      await t.pump(const Duration(milliseconds: 500));
    }

    testWidgets('Sound: Sound on silent on an Android phone, a TEST and a switch', (t) async {
      await setUpApp(t);
      await t.pumpWidget(app(const SoundView()));
      await settle(t);
      expect(find.text('Sound on silent'), findsOneWidget);
      expect(find.text('Alert tones at the alarm volume: heard with the phone on silent or vibrate'), findsOneWidget);
      expect(find.textContaining('played as notification sounds'), findsOneWidget);
      final row = find.ancestor(of: find.text('Sound on silent'), matching: find.byType(Row)).first;
      expect(find.descendant(of: row, matching: find.text('TEST')), findsOneWidget);
      await t.tap(find.descendant(of: row, matching: find.byType(Switch)));
      await settle(t);
      expect(s.alarmSound, isTrue);
      expect(find.textContaining("play at the phone's alarm volume"), findsOneWidget);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 1));
    });

    testWidgets('Sound: on an iPhone, Sound on silent is greyed out, and says why', (t) async {
      await setUpApp(t);
      await t.pumpWidget(app(const SoundView()));
      await settle(t);
      expect(find.text('An iPhone lets no app sound while it is on silent'), findsOneWidget);
      final row = find.ancestor(of: find.text('Sound on silent'), matching: find.byType(Row)).first;
      expect(find.descendant(of: row, matching: find.text('TEST')), findsNothing);
      expect(t.widget<Switch>(find.descendant(of: row, matching: find.byType(Switch))).onChanged, isNull);
      expect(t.widget<Text>(find.text('Sound on silent')).style?.color, C.off);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 1));
    }, variant: TargetPlatformVariant.only(TargetPlatform.iOS));

    testWidgets('Settings > Following: the reminder while it is still near, off until set', (t) async {
      await setUpApp(t);
      await t.pumpWidget(app(const Scaffold(body: SingleChildScrollView(child: FollowSettings()))));
      await settle(t);
      expect(find.text('While it is still near'), findsOneWidget);
      expect(find.textContaining('keeps a notification up'), findsOneWidget);
      expect(find.byKey(const ValueKey('nearRemind')), findsOneWidget);
      await t.ensureVisible(find.text('EVERY 2 MIN'));
      await t.tap(find.text('EVERY 2 MIN'));
      await settle(t);
      expect(s.nearRemindMin, 2);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 1));
    });
  });
}
