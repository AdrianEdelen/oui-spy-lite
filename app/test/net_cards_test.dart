// FREEDRIVER's list (views/freedriver_view.dart OpenNetCard, data/net_rate.dart): a card to a network, with how good a
// connection it is in a word and what that word means, and all that is known of it; the best connection first, or by
// the key picked over them the closest, the last heard, the strongest or the last checked. And what its rating goes by:
// how loud a network is or ever was, and what its last checks found (data/net_finder.dart).
// The user: "Long press in freedrive button in app opens up the freedrive list. Remember, lots of info and
// connectivity rating in the card per network"; "Need a way to sort closest, lasr hesrd and so on in that list". (That
// press on the maps: wd_freedriver_test.dart, car_acts_test.dart.)
// Every network and place here is made up, a small town's in the Arizona desert.
// FREEDRIVER_PNG_DIR=<dir> writes pictures of the list, in the app's own fonts.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;
import 'dart:ui' show PointerDeviceKind;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:geolocator/geolocator.dart';
import 'package:ouispy_mesh/data/blue_modes.dart' show Board, BoardFamily;
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/net_finder.dart';
import 'package:ouispy_mesh/data/net_rate.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart' show App;
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/board_view.dart' show BoardBody;
import 'package:ouispy_mesh/views/freedriver_view.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'car_town.dart' show townAt;
import 'recon_ctl_test.dart' show FakeBackend;

String _mac(int i) => '02:5A:33:00:00:${i.toRadixString(16).padLeft(2, '0').toUpperCase()}';

/// A NET line of access point [i], [at] so many metres east and north of us.
String _net(
  int i,
  String ssid, {
  int ch = 6,
  int rssi = -61,
  String res = '',
  String adv = '',
  String? host,
  String? why,
  int? ms,
  String? how,
  String? last,
  int? lastage,
  (double, double)? at,
  int age = 0,
  int? seen,
}) {
  final place = at == null ? null : townAt(at.$1, at.$2);
  return 'NET ${jsonEncode({
    'mac': _mac(i).toLowerCase(), 'ssid': ssid, 'ch': ch, 'rssi': rssi, 'res': res, 'adv': adv, 'host': ?host, 'why': ?why, 'ms': ?ms, 'how': ?how, //
    'last': ?last, 'lastage': ?lastage, 'lat': ?place?.$1, 'lon': ?place?.$2, 'age': age, 'seen': ?seen,
  })}';
}

String _st({int on = 1, String st = 'idle', int at = 0, String ssid = '', int open = 5, int rssi = -90}) =>
    'NETST ${jsonEncode({'on': on, 'st': st, 'ssid': ssid, if (at > 0) 'mac': _mac(at).toLowerCase(), 'open': open, 'rssi': rssi, 'retry': 30})}';

const _day = 86400.0;
const _t0 = 1790000000.0;

/// The app's networks on a clock of its own, and what was sent to the Recon.
class _Bench {
  double now = _t0;
  late final f = NetFinder(persist: false, clock: () => now);
  final sent = <String>[];
  Future<bool> send(String l) async {
    sent.add(l);
    return true;
  }

  void say(List<String> ls) => ls.forEach(f.line);
  OpenNet ap(int i) => f.nets[_mac(i)]!;
  NetRating rate(int i) => rateNet(f, f.netOf(_mac(i))!);

  /// What was sent by a press: all but the page's own asks.
  List<String> get pressed => [for (final l in sent) if (l != 'net' && !l.startsWith('net look ')) l];
}

/// The phone's location, not allowed until it is asked for.
class _Gps extends GeolocatorPlatform with MockPlatformInterfaceMixin {
  int asked = 0;
  final places = StreamController<Position>.broadcast();

  @override
  Future<bool> isLocationServiceEnabled() async => true;
  @override
  Future<LocationPermission> checkPermission() async => asked > 0 ? LocationPermission.whileInUse : LocationPermission.denied;
  @override
  Future<LocationPermission> requestPermission() async {
    asked++;
    return LocationPermission.whileInUse;
  }

  @override
  Stream<ServiceStatus> getServiceStatusStream() => const Stream.empty();
  @override
  Stream<Position> getPositionStream({LocationSettings? locationSettings}) => places.stream;
}

final _shot = GlobalKey();
final _pngDir = Platform.environment['FREEDRIVER_PNG_DIR'];

Future<void> _fonts() async {
  final manifest = jsonDecode(await rootBundle.loadString('FontManifest.json')) as List;
  for (final f in manifest.cast<Map<String, dynamic>>()) {
    final loader = FontLoader(f['family'] as String);
    for (final a in (f['fonts'] as List).cast<Map<String, dynamic>>()) {
      loader.addFont(rootBundle.load(a['asset'] as String));
    }
    await loader.load();
  }
}

Future<void> _snap(WidgetTester t, String name) async {
  final dir = _pngDir;
  if (dir == null) return;
  final ctx = t.element(find.byType(Scaffold).first);
  await t.runAsync(() async {
    for (final a in ['car', 'header', 'title', 'moon', 'mtns', 'topo']) {
      await precacheImage(AssetImage('assets/art/$a.png'), ctx);
    }
  });
  await t.pump();
  await t.runAsync(() async {
    final b = _shot.currentContext!.findRenderObject()! as RenderRepaintBoundary;
    final img = await b.toImage(pixelRatio: 2);
    final png = await img.toByteData(format: ui.ImageByteFormat.png);
    Directory(dir).createSync(recursive: true);
    File('$dir/$name.png').writeAsBytesSync(png!.buffer.asUint8List());
  });
}

/// A sheet or a page in or out: its animation run through, frame by frame.
Future<void> _frames(WidgetTester t) async {
  for (var i = 0; i < 12; i++) {
    await t.pump(const Duration(milliseconds: 50));
  }
}

/// A drive through the town, and what it found: some of it on days before, one of every kind.
_Bench _town() {
  const proved = 'h1j3a2d0o2d0o2s3', found = 'h1j3a2d0o2d0o2';
  final b = _Bench();
  b.say([
    _net(1, 'Saguaro Cafe Guest', rssi: -70, res: 'inet', ms: 1600, at: (30, 40)),
    _net(4, 'Canyon Diner', rssi: -71, res: 'inet', ms: 2400, at: (-700, 900)),
    _net(6, 'Laundromat Free', rssi: -76, res: 'inet', ms: 7100, at: (260, -420)),
  ]);
  b.now += 2 * _day;
  b.say([
    _net(1, 'Saguaro Cafe Guest', rssi: -66, res: 'inet', ms: 1300, at: (30, 40)),
    _net(6, 'Laundromat Free', rssi: -78, res: 'nouplink', why: 'DNS does not answer', ms: 6100, at: (260, -420)),
  ]);
  b.now += _day - 1500;
  b.say([_net(6, 'Laundromat Free', rssi: -74, res: 'inet', ms: 6800, at: (260, -420))]);
  b.now += 600;
  b.say([
    _net(7, 'Bus Depot', ch: 11, rssi: -69, res: 'nouplink', why: 'DNS does not answer', ms: 5100, at: (120, -900)),
    _net(8, 'Old Router', ch: 1, rssi: -72, res: 'nodhcp', why: 'gave no address', at: (500, 350)),
    _net(9, 'Grumpy', ch: 11, rssi: -70, res: 'nojoin', why: 'join refused (203)', at: (-600, -200)),
  ]);
  b.now += 720;
  for (final age in [0, 40]) {
    b.now += age;
    b.say([
      _net(1, 'Saguaro Cafe Guest', rssi: -58, res: 'inet', ms: 1100, how: proved, at: (30, 40), age: age, seen: 0),
      _net(2, 'Saguaro Cafe Guest', ch: 44, rssi: -63, seen: 0),
      _net(3, 'Public Library', ch: 36, rssi: -72, res: 'inet', ms: 1900, how: found, at: (210, -160), age: age, seen: 0),
      _net(5, 'Cactus Motel', ch: 149, rssi: -79, res: 'portal', adv: 'portal', host: 'login.motel.example', ms: 1800, at: (-130, 90), age: age, seen: 0),
      _net(10, 'Trailhead Visitor Center', rssi: -83, res: 'inet', ms: 2600, at: (380, 260), age: age, seen: 0),
      _net(11, 'Barber Guest', ch: 1, rssi: -77, seen: 0),
      if (age == 0) _st(open: 5),
    ]);
  }
  return b;
}

/// ... the networks of it, the best connection first.
const _best = [
  ('Saguaro Cafe Guest', 'GREAT', 'Should work well: strong signal, quick to connect, online at every check'),
  ('Public Library', 'GOOD', 'Should work: the signal could be stronger'),
  ('Trailhead Visitor Center', 'POOR', 'A last resort: very weak signal'),
  ('Canyon Diner', 'GOOD', 'Should work: the signal could be stronger, checked 2 days ago'),
  ('Laundromat Free', 'FAIR', "Don't count on it: slow to connect, online at 2 of 3 checks"),
  ('Cactus Motel', 'SIGN-IN', 'A sign-in page comes first: login.motel.example'),
  ('Bus Depot', 'NO INTERNET', 'It lets you on, but the internet is not there: DNS does not answer'),
  ('Old Router', 'NO ADDRESS', 'It lets you on, but gives no address'),
  ('Grumpy', 'NO CONNECTION', 'It did not let the Recon on: join refused (203)'),
  ('Barber Guest', 'NOT CHECKED', 'Open, but not checked yet'),
];

/// ... in each other order: the name that is lit on its cards, the networks, and what each says there.
const _orders = {
  NetSort.closest: ('WHERE', [
    ('Saguaro Cafe Guest', '50 m north east'),
    ('Cactus Motel', '158 m north west'),
    ('Public Library', '264 m south east'),
    ('Trailhead Visitor Center', '461 m north east'),
    ('Laundromat Free', '496 m south east'),
    ('Old Router', '611 m north east'),
    ('Grumpy', '632 m west'),
    ('Bus Depot', '913 m south'),
    ('Canyon Diner', '1.1 km north west'),
    ('Barber Guest', 'No place yet'),
  ]),
  NetSort.heard: ('LAST HEARD', [
    ('Saguaro Cafe Guest', 'Now'),
    ('Public Library', 'Now'),
    ('Trailhead Visitor Center', 'Now'),
    ('Cactus Motel', 'Now'),
    ('Barber Guest', 'Now'),
    ('Bus Depot', '12 min ago'),
    ('Old Router', '12 min ago'),
    ('Grumpy', '12 min ago'),
    ('Laundromat Free', '22 min ago'),
    ('Canyon Diner', '2 days ago'),
  ]),
  NetSort.signal: ('SIGNAL', [
    ('Saguaro Cafe Guest', '-58 dBm'),
    ('Public Library', '-72 dBm'),
    ('Barber Guest', '-77 dBm'),
    ('Cactus Motel', '-79 dBm'),
    ('Trailhead Visitor Center', '-83 dBm'),
    ('Bus Depot', '-69 dBm'), // (out of range from here: the best it ever was)
    ('Grumpy', '-70 dBm'),
    ('Canyon Diner', '-71 dBm'),
    ('Old Router', '-72 dBm'),
    ('Laundromat Free', '-74 dBm'),
  ]),
  NetSort.checked: ('LAST CHECK', [
    ('Saguaro Cafe Guest', 'Just now'),
    ('Public Library', 'Just now'),
    ('Trailhead Visitor Center', 'Just now'),
    ('Cactus Motel', 'Just now'),
    ('Bus Depot', '12 min ago'),
    ('Old Router', '12 min ago'),
    ('Grumpy', '12 min ago'),
    ('Laundromat Free', '22 min ago'),
    ('Canyon Diner', '2 days ago'),
    ('Barber Guest', 'Never'),
  ]),
};

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('how good a connection', () {
    /// A network whose internet works, out of range now, as loud ([rssi]), as quick to connect and so on as that.
    NetRating rate({int? rssi = -50, int ms = 1000, String past = 'i', NetRes miss = NetRes.none, String missWhy = '', double days = 0}) {
      final b = _Bench();
      final n = OpenNet(_mac(1))
        ..ssid = 'Public Library'
        ..res = NetRes.inet
        ..loud = rssi
        ..ms = ms
        ..past = past
        ..miss = miss
        ..missWhy = missWhy
        ..checked = b.now - days * _day
        ..last = b.now;
      b.f.nets[n.mac] = n;
      return b.rate(1);
    }

    String said(NetRating r) => '${r.word}: ${r.means}';

    test('its signal: strong, could be stronger, weak, very weak', () {
      for (final (dbm, want) in [
        (-40, 'GREAT: Should work well: strong signal, quick to connect'),
        (-67, 'GREAT: Should work well: strong signal, quick to connect'),
        (-68, 'GOOD: Should work: the signal could be stronger'),
        (-75, 'GOOD: Should work: the signal could be stronger'),
        (-76, "FAIR: Don't count on it: weak signal"),
        (weakDbm, "FAIR: Don't count on it: weak signal"),
        (weakDbm - 1, 'POOR: A last resort: very weak signal'),
        (-95, 'POOR: A last resort: very weak signal'),
        (null, 'GREAT: Should work well: quick to connect'),
      ]) {
        expect(said(rate(rssi: dbm)), want, reason: '$dbm dBm');
      }
    });

    test('its speed, its checks, its last try and how long ago it was checked', () {
      for (final (r, want) in [
        (rate(ms: 3000), 'GREAT: Should work well: strong signal, quick to connect'),
        (rate(ms: 3001), 'GOOD: Should work: not the quickest to connect'),
        (rate(ms: 6001), "FAIR: Don't count on it: slow to connect"),
        (rate(ms: 0), 'GREAT: Should work well: strong signal'), // (a Recon that does not say)
        (rate(past: 'iiii'), 'GREAT: Should work well: strong signal, quick to connect, online at every check'),
        (rate(past: 'iuii'), 'GOOD: Should work: online at 3 of 4 checks'),
        (rate(past: 'juii'), "FAIR: Don't count on it: online at 2 of 4 checks"),
        (rate(past: 'uupi'), 'POOR: A last resort: online at 1 of 4 checks'),
        (rate(miss: NetRes.nojoin, missWhy: 'did not answer (2)'), "FAIR: Don't count on it: the last try did not connect"),
        (rate(miss: NetRes.nodhcp, missWhy: 'gave no address'), "FAIR: Don't count on it: the last try got no address"),
        (rate(miss: NetRes.nojoin, missWhy: drovePast), 'GREAT: Should work well: strong signal, quick to connect'),
        (rate(days: 0.9), 'GREAT: Should work well: strong signal, quick to connect'),
        (rate(days: 1), 'GOOD: Should work: checked a day ago'),
        (rate(days: 14), 'GOOD: Should work: checked 14 days ago'),
        (rate(days: 15), "FAIR: Don't count on it: checked 15 days ago"),
      ]) {
        expect(said(r), want);
      }
    });

    test('no better than its weakest point, and that is what it names; two of them, both', () {
      expect(said(rate(rssi: -78, ms: 4000, past: 'iii', days: 2)), "FAIR: Don't count on it: weak signal");
      expect(said(rate(rssi: -78, ms: 9000, past: 'iii', days: 20)), "FAIR: Don't count on it: weak signal, slow to connect, checked 20 days ago");
      expect(said(rate(rssi: -90, ms: 900, past: 'uuuui')), 'POOR: A last resort: very weak signal, online at 1 of 5 checks');
    });

    test('only one whose internet works is rated; any other is said what it is, the ones never checked why', () {
      final b = _Bench()
        ..say([
          _net(1, 'A', res: 'portal', host: 'login.motel.example'),
          _net(2, 'B', res: 'portal'),
          _net(3, 'C', res: 'nouplink', why: 'DNS does not answer'),
          _net(4, 'D', res: 'nodhcp', why: 'gave no address'),
          _net(5, 'E', res: 'nojoin', why: 'join refused (203)'),
          _net(6, 'F', adv: 'portal'),
          _net(7, 'G', seen: 0),
          _net(8, 'H', rssi: -93, seen: 0),
          for (final (i, why) in [drovePast, tooFaint, ranOut].indexed) _net(9 + i, 'Cut $i', rssi: -85, last: 'nojoin', lastage: 0, why: why, at: (900, 900)),
          _st(),
        ]);
      String of(int i) {
        final r = b.rate(i);
        expect(r.rate, isNull, reason: '$i: no rating for what does not work, or is not known to');
        return said(r);
      }

      expect([for (var i = 1; i <= 8; i++) of(i)], [
        'SIGN-IN: A sign-in page comes first: login.motel.example',
        'SIGN-IN: A sign-in or terms page comes first',
        'NO INTERNET: It lets you on, but the internet is not there: DNS does not answer',
        'NO ADDRESS: It lets you on, but gives no address',
        'NO CONNECTION: It did not let the Recon on: join refused (203)',
        'SIGN-IN: Its beacon says to sign in first. Not checked yet',
        'NOT CHECKED: Open, but not checked yet',
        'NOT CHECKED: Too weak to check: tap it, then Check now',
      ]);
      b.now += 60; // (out of range by now)
      expect([for (var i = 9; i <= 11; i++) of(i)], [
        'NOT CHECKED: Drove past it before its check was over',
        'NOT CHECKED: Its signal was too weak for a check',
        'NOT CHECKED: Its check ran out of time',
      ]);
      b.say([_net(8, 'H', rssi: -93, seen: 0), _st(on: 0, st: 'off')]);
      expect(of(8), 'NOT CHECKED: Open, but not checked yet', reason: 'CHECK off: none is passed by');
    });

    test('in range: as loud as now, held still; driven past: as loud as it ever was, not as it faded', () {
      final b = _Bench()..say([_net(1, 'Public Library', rssi: -58, res: 'inet', ms: 900, at: (0, 30), seen: 0), _st()]);
      final words = <String>[];
      for (final dbm in [-64, -66, -69, -71, -70, -72, -75, -78, -84, -90]) {
        b.now += 5;
        b.say([_net(1, 'Public Library', rssi: dbm, res: 'inet', ms: 900, at: (0, 30), age: (b.now - _t0).round(), seen: 0)]);
        words.add('$dbm ${b.rate(1).word}');
      }
      expect(words, ['-64 GREAT', '-66 GREAT', '-69 GOOD', '-71 GOOD', '-70 GOOD', '-72 GOOD', '-75 GOOD', '-78 GOOD', '-84 POOR', '-90 POOR'], reason: 'a step of 5 dB, not every word of it');
      b.now += 60;
      final w = b.f.netOf(_mac(1))!;
      expect((b.f.loudest(w), w.by.rssi, loudestEver(w)), (null, -90, -58));
      expect(b.rate(1).word, 'GREAT', reason: 'there it is strong');
    });
  });

  group('the last checks', () {
    test('each counted once, told again or not; one cut short found nothing; a try that did not get on counts', () {
      final b = _Bench();
      String after(double s, String line) {
        b.now += s;
        b.say([line]);
        return b.ap(1).past;
      }

      expect(after(0, _net(1, 'A', res: 'inet')), 'i');
      expect(after(100, _net(1, 'A', res: 'inet', age: 100)), 'i', reason: 'the list told again');
      expect(after(40000, _net(1, 'A', res: 'inet', age: 40103)), 'i', reason: '... hours later, by a clock a little off this one');
      expect(after(40000, _net(1, 'A', res: 'inet', age: 80094)), 'i', reason: '... or the other way');
      expect(after(60, _net(1, 'A', res: 'inet')), 'ii', reason: 'checked again');
      expect(after(60, _net(1, 'A', res: 'nouplink')), 'iiu');
      expect(after(60, _net(1, 'A', res: 'nouplink', age: 60, last: 'nojoin', lastage: 0, why: drovePast)), 'iiu', reason: 'driven past: no word of the network');
      expect(after(60, _net(1, 'A', res: 'nouplink', age: 120, last: 'nojoin', lastage: 0, why: 'did not answer (2)')), 'iiuj');
      expect(after(60, _net(1, 'A', res: 'nouplink', age: 180, last: 'nojoin', lastage: 60, why: 'did not answer (2)')), 'iiuj', reason: 'told again');
      expect(after(60, _net(1, 'A', res: 'inet')), 'iiuji');
      for (var i = 0; i < 9; i++) {
        after(60, _net(1, 'A', res: i.isEven ? 'portal' : 'nodhcp'));
      }
      expect(b.ap(1).past, 'ipdpdpdpdp', reason: 'the last ten');
      // those of all its access points together
      b.say([_net(2, 'A', res: 'inet')]);
      expect(checksOf(b.f.netOf(_mac(1))!), (2, 11));
    });

    test('the last of them, whichever of its access points it was on, and what came of it', () {
      final b = _Bench();
      void after(double s, String line) {
        b.now += s;
        b.say([line]);
      }

      List<Object> last() {
        final l = lastChecks(b.f.netOf(_mac(1))!);
        double ago(double t) => t == 0 ? -1 : b.now - t;
        return [ago(l.found), ago(l.other), l.came, ago(l.cut), ago(l.at)];
      }

      after(0, _net(1, 'A', seen: 0));
      expect(last(), [-1, -1, NetRes.none, -1, -1], reason: 'never checked');
      after(60, _net(1, 'A', seen: 0, last: 'nojoin', lastage: 0, why: drovePast));
      expect(last(), [-1, -1, NetRes.none, 0, 0], reason: 'cut short: all there is to tell');
      after(60, _net(1, 'A', res: 'inet'));
      expect(last(), [0, -1, NetRes.none, -1, 0]);
      after(60, _net(2, 'A', res: 'inet'));
      expect(last(), [0, -1, NetRes.none, -1, 0], reason: 'the other one, the same');
      after(60, _net(2, 'A', res: 'nouplink'));
      expect(last(), [120, 0, NetRes.nouplink, -1, 0], reason: '... or not the same');
      after(60, _net(1, 'A', res: 'inet', age: 180, last: 'nojoin', lastage: 0, why: ranOut));
      expect(last(), [180, 60, NetRes.nouplink, 0, 60], reason: 'one cut short found nothing: what its card tells stands');
      after(60, _net(1, 'A', res: 'inet', age: 240, last: 'nojoin', lastage: 0, why: 'did not answer (2)'));
      expect(last(), [240, 0, NetRes.nojoin, -1, 0]);
      after(60, _net(1, 'A', res: 'inet'));
      expect(last(), [0, 180, NetRes.nouplink, -1, 0]);
    });

    test('how long ago its rating says it was checked is of the same one', () {
      final b = _Bench()..say([for (final i in [1, 2]) _net(i, 'A', rssi: -50, res: 'inet', ms: 900, at: (0, 30))]);
      b.now += 3 * _day;
      expect(b.rate(1).means, 'Should work: checked 3 days ago');
      b.say([_net(2, 'A', rssi: -50, res: 'inet', ms: 900, at: (0, 30))]);
      expect(b.rate(1).means, 'Should work well: strong signal, quick to connect, online at every check');
    });

    test('kept on the phone with how loud it ever was; from a file of before they were, as much as that has', () {
      final b = _Bench()..say([_net(1, 'A', rssi: -55, res: 'inet'), _net(1, 'A', rssi: -80, res: 'inet', seen: 0)]);
      b.now += 60;
      b.say([_net(1, 'A', rssi: -82, res: 'nouplink', why: 'DNS does not answer')]);
      final kept = OpenNet.fromJson(jsonDecode(jsonEncode(b.ap(1).toJson())) as Map<String, dynamic>)!;
      expect((kept.past, kept.loud, kept.rssi, kept.level), ('iu', -55, -82, null), reason: 'how loud it is now is not for tomorrow');
      OpenNet old(Map<String, Object?> more) => OpenNet.fromJson({'mac': _mac(3), 'ssid': 'B', 'ch': 6, 'rssi': -71, 'res': 'inet', 'first': 1.0, 'last': 2.0, 'checked': 2.0, ...more})!;
      expect((old({}).past, old({}).loud), ('i', -71));
      expect(old({'miss': 'nojoin', 'missWhy': 'did not answer (2)', 'missed': 3.0}).past, 'ij');
      expect(old({'miss': 'nojoin', 'missWhy': drovePast, 'missed': 3.0}).past, 'i');
      expect(old({'res': 'none'}).past, '');
    });
  });

  test('the best connection first: in range, then the nearer; among them the best rated, then the strongest or the nearest', () {
    final b = _Bench();
    String far(int i, double east) => _net(i, 'Far $i', rssi: i.isEven ? -60 : -72, res: 'inet', ms: 900, at: (east, 0));
    b.say([
      far(1, 400), far(2, 1500), far(3, 300), // the next streets
      far(4, 8000), far(5, 2500), // a few minutes off
      far(6, 30000), far(7, 90000), // another town
      _net(8, 'Nowhere', rssi: -60, res: 'inet', ms: 900),
      _net(9, 'Motel', res: 'portal'), _net(10, 'New', adv: 'unsure', rssi: -50),
    ]);
    b.now += 600;
    b.say([
      for (final (i, dbm) in [(11, -84), (12, -66), (13, -52), (14, -74)]) _net(i, 'Near $i', rssi: dbm, res: 'inet', ms: 900, at: (9000, 0), seen: 0),
      _net(15, 'Near new', rssi: -40, seen: 0),
      _st(),
    ]);
    final (lat, lon) = townAt(0, 0);
    List<String> order({bool here = true}) => [for (final w in bestFirst(b.f, b.f.networks(), lat: here ? lat : null, lon: here ? lon : null)) w.by.ssid];
    expect(order(), [
      'Near 13', 'Near 12', 'Near 14', 'Near 11', // heard now: great, great and not as strong, good, poor
      'Far 2', 'Far 3', 'Far 1', // within 2 km: great, then the two good ones, the nearer first
      'Far 4', 'Far 5', // within 10 km: the same
      'Far 6', 'Nowhere', 'Far 7', // farther, then far off or not known where
      'Motel', 'Near new', 'New',
    ]);
    expect(order(here: false).take(4), order().take(4), reason: 'not knowing where we are, what is heard now still leads');
    expect(order(here: false).toSet(), order().toSet());
    expect(order(here: false).skip(12), ['Motel', 'Near new', 'New']);
  });

  test('each other order by what the cards say, the ones with nothing to say last; two alike, the better connection first', () {
    final b = _town();
    final (lat, lon) = townAt(0, 0);
    List<String> order(NetSort by, {bool here = true}) => [for (final w in inOrder(by, b.f, b.f.networks(), lat: here ? lat : null, lon: here ? lon : null)) w.by.ssid];
    for (final MapEntry(key: by, value: (_, want)) in _orders.entries) {
      expect(order(by), [for (final (n, _) in want) n], reason: by.name);
    }
    expect(order(NetSort.best), [for (final (n, _, _) in _best) n]);
    expect(order(NetSort.closest, here: false), order(NetSort.best, here: false), reason: 'not knowing where we are: the best first, not any order');
    // no signal ever told, no place, never checked: last
    b.say([jsonEncode({'mac': _mac(30), 'ssid': 'Quiet', 'ch': 6, 'res': '', 'adv': 'portal', 'age': 5000}).replaceFirst('{', 'NET {')]);
    expect(order(NetSort.closest).skip(9), ['Quiet', 'Barber Guest'], reason: 'a sign-in page before one nothing is known of, as in the best order');
    expect(order(NetSort.signal).last, 'Quiet');
    expect(order(NetSort.checked).skip(9), ['Quiet', 'Barber Guest']);
    // one whose check was cut short was tried then; one with a later try that did not get on, at that
    b.now += 60;
    b.say([
      _net(11, 'Barber Guest', ch: 1, rssi: -84, last: 'nojoin', lastage: 0, why: drovePast),
      _net(4, 'Canyon Diner', rssi: -80, res: 'inet', ms: 2400, at: (-700, 900), age: (b.now - _t0).round(), last: 'nojoin', lastage: 20, why: 'did not answer (2)'),
    ]);
    expect(order(NetSort.checked).take(3), ['Barber Guest', 'Canyon Diner', 'Saguaro Cafe Guest']);
  });

  group('the list', () {
    setUp(() => SharedPreferences.setMockInitialValues({}));

    void here() {
      final (lat, lon) = townAt(0, 0);
      Wardrive.I.fix = WdFix(lat, lon, 6);
      Wardrive.I.fixTs = DateTime.now().millisecondsSinceEpoch / 1000;
      addTearDown(() => Wardrive.I.fix = null);
    }

    /// The page as the app opens it, the list in the order picked last ([by]: that one; else as it is kept).
    Future<void> page(WidgetTester t, _Bench b, {Size size = const Size(412, 915), double scale = 1, NetSort? by}) async {
      if (by != null) SharedPreferences.setMockInitialValues({'fdSort': by.name});
      final s = Settings();
      await s.load();
      App.I = App.forTest(Model(), s, Dashboard(Model(), s));
      App.I.m.conn('ble')
        ..device = 'recon'
        ..link = Link.up;
      t.view.physicalSize = size * 2;
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      await t.pumpWidget(
        MediaQuery(
          data: MediaQueryData(size: size, textScaler: TextScaler.linear(scale)),
          child: RepaintBoundary(
            key: _shot,
            child: MaterialApp(
              debugShowCheckedModeBanner: false,
              theme: buildTheme(),
              home: Scaffold(
                backgroundColor: C.bg,
                body: SafeArea(child: freedriverPage(body: FreedriverView(key: UniqueKey(), finder: b.f, send: b.send))),
              ),
            ),
          ),
        ),
      );
      await t.pump(const Duration(milliseconds: 400));
    }

    final list = find.byKey(const ValueKey('fd-list'));
    ScrollPosition at(WidgetTester t) => t.state<ScrollableState>(find.descendant(of: list, matching: find.byType(Scrollable))).position;
    List<String> names(WidgetTester t) => [for (final c in t.widgetList<OpenNetCard>(find.byType(OpenNetCard))) c.w.by.ssid];
    Finder card(String name) => find.ancestor(of: find.text(name), matching: find.byType(OpenNetCard));
    Iterable<Text> texts(WidgetTester t, String name) => t.widgetList<Text>(find.descendant(of: card(name), matching: find.byType(Text)));
    List<String> words(WidgetTester t, String name) => [for (final x in texts(t, name)) x.data!];
    Finder key(NetSort by) => find.byKey(ValueKey('fd-sort-${by.name}'));
    String says(WidgetTester t, NetSort by) => t.widget<Text>(find.descendant(of: key(by), matching: find.byType(Text))).textSpan!.toPlainText().replaceAll('\n', ' ');

    /// The keys that are lit.
    List<NetSort> lit(WidgetTester t) => [
      for (final by in NetSort.values)
        if ((t.widget<Material>(key(by)).shape! as RoundedRectangleBorder).side.color == C.accent.withValues(alpha: 0.75)) by,
    ];

    /// What is lit on the card of [name], and what it says there.
    (String, String)? goesBy(WidgetTester t, String name) {
      final all = [...texts(t, name)], i = all.indexWhere((x) => x.style?.color == C.accent);
      return i < 0 ? null : (all[i].data!, all[i + 1].data!);
    }

    final heads = find.descendant(of: list, matching: find.byType(SectionLine));

    /// Nothing run over, cut short or broken inside a word on the page as it stands (a long name or address without a
    /// space in it has to break somewhere).
    void whole(WidgetTester t, String where) {
      expect(t.takeException(), isNull, reason: where);
      final given = {for (final n in names(t)) n};
      for (final p in t.renderObjectList<RenderParagraph>(find.descendant(of: find.byType(FreedriverView), matching: find.byType(RichText)))) {
        final s = p.text.toPlainText();
        expect(p.didExceedMaxLines, isFalse, reason: '$where: cut short: "$s"');
        expect(p.getMaxIntrinsicHeight(p.size.width), lessThanOrEqualTo(p.size.height + 0.5), reason: '$where: its foot cut off: "$s"');
        if (given.contains(s) || s.contains('.example')) continue;
        expect(p.getMinIntrinsicWidth(double.infinity), lessThanOrEqualTo(p.size.width + 0.5), reason: '$where: broken inside a word, or wider than its room: "$s"');
      }
    }

    testWidgets('a card to a network, the best connection first, each part under its head', (t) async {
      here();
      await page(t, _town(), size: const Size(412, 4000));
      expect(names(t), [for (final (n, _, _) in _best) n]);
      for (final (n, word, means) in _best) {
        expect(words(t, n).where((w) => w != 'Internet works' && w != 'Internet for sure').take(3), [n, word, means]);
        final ink = t.widget<Text>(find.descendant(of: card(n), matching: find.text(word))).style!.color;
        expect(ink, switch (word) {
          'GREAT' => C.green,
          'GOOD' => C.lime,
          'FAIR' => C.amber,
          'POOR' => C.orange,
          'SIGN-IN' => C.title,
          'NOT CHECKED' => C.soft,
          _ => C.red,
        }, reason: n);
        expect(t.widget<NetMark>(find.descendant(of: card(n), matching: find.byType(NetMark))).color, ink, reason: '$n: its mark the same');
      }
      final heads = [for (final h in ['INTERNET, IN RANGE', 'INTERNET, OUT OF RANGE', 'SIGN-IN AND OTHER']) t.getTopLeft(find.text(h)).dy];
      double top(String n) => t.getTopLeft(find.text(n)).dy;
      expect(heads[0] < top('Saguaro Cafe Guest') && top('Trailhead Visitor Center') < heads[1], isTrue);
      expect(heads[1] < top('Canyon Diner') && top('Laundromat Free') < heads[2] && heads[2] < top('Cactus Motel'), isTrue);
      // one kind alone: no head over a single part
      await t.tap(find.byKey(const ValueKey('fd-show-2')));
      await t.pump(const Duration(milliseconds: 400));
      expect((names(t).join(), find.text('SIGN-IN AND OTHER').evaluate().length), ('Cactus Motel', 0));
      await t.tap(find.byKey(const ValueKey('fd-show-0')));
      await t.pump(const Duration(milliseconds: 400));
    });

    testWidgets('a key to each order: a tap puts the list in it at once, the key is lit, and so it is the next time', (t) async {
      here();
      final b = _town();
      await page(t, b, size: const Size(412, 4200));
      expect([for (final by in NetSort.values) says(t, by)], ['BEST', 'CLOSEST', 'LAST HEARD', 'SIGNAL', 'LAST CHECKED']);
      expect(lit(t), [NetSort.best], reason: 'the start');
      for (final MapEntry(key: by, value: (cell, want)) in _orders.entries) {
        await t.tap(key(by));
        await t.pump();
        for (final when in ['picked', 'the app started again']) {
          expect(lit(t), [by], reason: '${by.name}, $when');
          expect(names(t), [for (final (n, _) in want) n], reason: '${by.name}, $when');
          expect(heads, findsNothing, reason: '${by.name}: the parts of the best order are none of it');
          for (final (n, said) in want) {
            final (name, says) = goesBy(t, n)!;
            expect((name.replaceFirst('BEST ', ''), says), (cell, said), reason: '$n, ${by.name}: what the list goes by is lit on it');
          }
          if (when == 'picked') await page(t, b, size: const Size(412, 4200));
        }
      }
      await t.tap(key(NetSort.best));
      await t.pump();
      expect(lit(t), [NetSort.best]);
      expect(names(t), [for (final (n, _, _) in _best) n]);
      expect((heads.evaluate().length, goesBy(t, 'Public Library')), (3, null));
      // in any order the counts over it show one kind alone
      await t.tap(key(NetSort.signal));
      await t.tap(find.byKey(const ValueKey('fd-show-1')));
      await t.pump();
      expect(names(t), ['Saguaro Cafe Guest', 'Public Library', 'Trailhead Visitor Center', 'Canyon Diner', 'Laundromat Free']);
      await t.tap(find.byKey(const ValueKey('fd-show-0')));
      await t.pump();
    });

    testWidgets('CLOSEST not knowing where we are: its key says so and the best come first; the moment it is known, the closest', (t) async {
      final gps = _Gps(), before = GeolocatorPlatform.instance;
      GeolocatorPlatform.instance = gps;
      addTearDown(() {
        GeolocatorPlatform.instance = before;
        Wardrive.I
          ..fix = null
          ..trail.clear();
      });
      final b = _town();
      await t.runAsync(_fonts);
      await page(t, b, size: const Size(412, 4200));
      Future<void> wait(int s) async {
        for (var i = 0; i < s; i++) {
          b.now += 1;
          await t.pump(const Duration(seconds: 1));
        }
      }

      await wait(5);
      expect((says(t, NetSort.closest), gps.asked, Wardrive.I.gpsWatchers), ('CLOSEST NO GPS', 0, 1), reason: 'the page follows our place, and asks for nothing by itself');
      final top = t.getTopLeft(find.byType(OpenNetCard).first), was = [for (final by in NetSort.values) t.getRect(key(by))];
      final best = names(t);
      await t.tap(key(NetSort.closest));
      await t.pump();
      await t.pump();
      expect(lit(t), [NetSort.closest]);
      expect((says(t, NetSort.closest), gps.asked), ('CLOSEST NO GPS', 1), reason: 'a press of it may ask');
      expect(names(t), best, reason: 'not by nothing');
      expect((heads.evaluate().length, goesBy(t, best.first)), (3, null));
      await wait(3);
      final (lat, lon) = townAt(0, 0);
      gps.places.add(
        Position(
          latitude: lat, longitude: lon, timestamp: DateTime.now(), accuracy: 5, //
          altitude: 0, altitudeAccuracy: 0, heading: 0, headingAccuracy: 0, speed: 0, speedAccuracy: 0,
        ),
      );
      await wait(3);
      expect(says(t, NetSort.closest), 'CLOSEST');
      expect(names(t), [for (final (n, _) in _orders[NetSort.closest]!.$2) n], reason: 'nothing pressed again');
      expect([for (final by in NetSort.values) t.getRect(key(by))], was, reason: 'no key grows or shrinks with it');
      expect(t.getTopLeft(list).dy, lessThanOrEqualTo(top.dy));
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 1));
      expect(Wardrive.I.gpsWatchers, 0, reason: 'the page gone, our place is followed no longer');
    });

    testWidgets('on it all that is known: signal, channel, access points, when and where, its checks, how sure', (t) async {
      here();
      final b = _town();
      await page(t, b, size: const Size(412, 4000));
      expect(words(t, 'Saguaro Cafe Guest').skip(1), [
        'GREAT', 'Internet for sure', 'Should work well: strong signal, quick to connect, online at every check', //
        'SIGNAL', '-58 dBm', 'CHANNEL', '6, 2.4 GHz', 'ACCESS POINTS', '2', 'LAST HEARD', 'Now', 'WHERE', '50 m north east', 'LAST CHECK', 'Just now', //
        'ONLINE IN', '1.1 s', 'SIGN-IN', 'None, free', 'CHECKS', '3 of 3 online',
      ]);
      expect(words(t, 'Laundromat Free').skip(1), [
        'FAIR', 'Internet works', "Don't count on it: slow to connect, online at 2 of 3 checks", //
        'BEST SIGNAL', '-74 dBm', 'CHANNEL', '6, 2.4 GHz', 'ACCESS POINTS', '1', 'LAST HEARD', '22 min ago', 'WHERE', '496 m south east', 'LAST CHECK', '22 min ago', //
        'ONLINE IN', '6.8 s', 'SIGN-IN', 'None, free', 'CHECKS', '2 of 3 online',
      ]);
      expect(words(t, 'Barber Guest').skip(1), [
        'NOT CHECKED', 'Open, but not checked yet', //
        'SIGNAL', '-77 dBm', 'CHANNEL', '1, 2.4 GHz', 'ACCESS POINTS', '1', 'LAST HEARD', 'Now', 'WHERE', 'No place yet', 'LAST CHECK', 'Never',
      ]);
      expect(find.descendant(of: find.byType(OpenNetCard), matching: find.byType(RssiBar)), findsNWidgets(5), reason: 'bars for what is heard now alone');
      // being checked: that is said, and what is known stays; one never checked has nothing else to say
      b.say([_st(st: 'join', at: 1, ssid: 'Saguaro Cafe Guest')]);
      await t.pump(const Duration(milliseconds: 400));
      expect(words(t, 'Saguaro Cafe Guest').skip(1).take(2), ['GREAT', 'Checking it again']);
      b.say([_st(st: 'dhcp', at: 11, ssid: 'Barber Guest')]);
      await t.pump(const Duration(milliseconds: 400));
      expect(words(t, 'Barber Guest').skip(1).take(2), ['CHECKING', 'Finding out what it gives']);
      // cut short on the way: never checked all the same; a later try that got no connection is told, and what was found stands
      b.now += 30;
      b.say([
        _net(11, 'Barber Guest', ch: 1, rssi: -84, last: 'nojoin', lastage: 0, why: drovePast),
        _net(3, 'Public Library', ch: 36, rssi: -72, res: 'inet', ms: 1900, at: (210, -160), age: 70, seen: 0, last: 'nojoin', lastage: 0, why: 'did not answer (2)'),
        _st(),
      ]);
      b.now += 180;
      await t.pump(const Duration(seconds: 3));
      expect(words(t, 'Barber Guest').last, '3 min ago, cut short');
      expect(
        words(t, 'Public Library'),
        containsAllInOrder(['FAIR', "Don't count on it: the last try did not connect, online at 1 of 2 checks", 'CHECKS', '1 of 2 online', 'LAST TRY', 'Did not connect, 3 min ago']),
      );
    });

    testWidgets('every card whole, on any phone, with large letters, and in a window', (t) async {
      await t.runAsync(_fonts);
      here();
      final b = _town();
      // a name as long as one can be, none at all, and the longest of what else there is to say
      const long = 'Tumbleweed Junction Campground 4';
      b.say([
        _net(20, long, ch: 161, rssi: -100, res: 'inet', ms: 12900, at: (-1390, -950), seen: 0),
        _net(21, 'Feed Store', ch: 100, rssi: -90, res: 'portal', host: 'captive-portal.login.campground.example.com', at: (-139000, -95000), seen: 0),
        _net(22, '', res: 'nouplink', why: 'the gateway does not answer', last: 'nodhcp', lastage: 0, at: (1, 1)),
      ]);
      expect(utf8.encode(long), hasLength(32));
      for (final (size, scales) in [
        (const Size(320, 568), [1.0, 1.3]),
        (const Size(360, 640), [1.0, 1.3, 1.6, 2.0]),
        (const Size(412, 915), [1.0, 1.15, 1.3, 1.6, 2.0]),
        (const Size(915, 412), [1.0, 1.6]),
        (const Size(1200, 800), [1.0, 1.6]),
      ]) {
        for (final scale in scales) {
          await page(t, b, size: size, scale: scale);
          final where = '${size.width.round()} wide, letters x$scale', seen = <String>{}, p = at(t);
          for (var y = 0.0; ; y = math.min(y + p.viewportDimension * 0.8, p.maxScrollExtent)) {
            p.jumpTo(y);
            await t.pump();
            whole(t, where);
            seen.addAll(names(t));
            if (y >= p.maxScrollExtent) break;
          }
          expect(seen, hasLength(13), reason: '$where: every one of them');
          expect(t.getBottomLeft(list).dy, lessThanOrEqualTo(size.height), reason: where);
          // the keys over them too, whichever is lit, and with no place of our own; the cards stay where they are
          final top = t.getTopLeft(list).dy;
          for (final known in [true, false]) {
            known ? here() : Wardrive.I.fix = null;
            for (final by in NetSort.values) {
              await t.tap(key(by));
              await t.pump();
              whole(t, '$where, ${by.name}${known ? '' : ', no place'}');
              expect((lit(t).single, t.getTopLeft(list).dy), (by, top), reason: where);
            }
          }
          here();
          await t.tap(key(NetSort.best));
          final keys = [for (final by in NetSort.values) t.getRect(key(by))];
          for (final (i, k) in keys.indexed) {
            expect(k.height, greaterThanOrEqualTo(36), reason: '$where: a key for a finger');
            expect(k.left >= 0 && k.right <= size.width && k.bottom < top, isTrue, reason: where);
            expect(keys.skip(i + 1).any(k.overlaps), isFalse, reason: where);
          }
        }
      }
      await t.pumpWidget(const SizedBox());
    });

    /// Eight networks whose internet works (or [all]), the strongest [best], the others weaker one by one, each checked twice.
    (_Bench, void Function()) streets({int Function()? best, int Function()? all, Map<int, String> res = const {}}) {
      final b = _Bench();
      void hear() => b.say([
        for (var i = 1; i <= (all?.call() ?? 8); i++)
          _net(i, 'Net $i', rssi: i == (best?.call() ?? 1) ? -50 : -70 - i, res: res[i] ?? 'inet', ms: 900, age: res.containsKey(i) ? 0 : (b.now - _t0).round(), seen: 0),
        _st(),
      ]);
      b.now -= 300;
      hear();
      b.now += 300;
      hear();
      return (b, hear);
    }

    /// The whole list from its top, and back to where it was.
    Future<List<String>> through(WidgetTester t) async {
      final p = at(t), was = p.pixels, out = <String>[];
      for (var y = 0.0; ; y = math.min(y + p.viewportDimension / 2, p.maxScrollExtent)) {
        p.jumpTo(y);
        await t.pump();
        for (final n in names(t)) {
          if (!out.contains(n)) out.add(n);
        }
        if (y >= p.maxScrollExtent) break;
      }
      p.jumpTo(was);
      await t.pump();
      return out;
    }

    testWidgets('no card moves while the list is read, under a finger or left further down; what comes meanwhile is after them', (t) async {
      var best = 1, all = 8;
      final (b, hear) = streets(best: () => best, all: () => all);
      Future<void> wait(int s, {Future<void> Function()? each}) async {
        for (var i = 0; i < s; i++) {
          b.now += 1;
          hear();
          await each?.call();
          await t.pump(const Duration(seconds: 1));
        }
      }

      Map<String, Rect> cards() => {for (final n in names(t)) n: t.getRect(card(n))};
      await t.runAsync(_fonts);
      await page(t, b);
      expect(names(t).first, 'Net 1');
      best = 5;
      await wait(4);
      expect(names(t).first, 'Net 5', reason: 'at its top, left alone: the best is there');
      // a finger down on it: nothing moves, however long, not for a card whose words grow fewer either
      final finger = await t.startGesture(t.getCenter(list));
      final was = cards();
      best = 7;
      all = 9;
      await wait(20);
      expect(cards(), was);
      // moved down, let go and left there: as it was, the new one after them; the counts know of it
      final order = [for (final n in was.keys) n];
      await finger.moveBy(const Offset(0, -40));
      await finger.moveBy(const Offset(0, -60));
      await finger.up();
      await t.pump(const Duration(milliseconds: 400));
      expect(at(t).pixels, greaterThan(20));
      await wait(40);
      final held = await through(t);
      expect(held.take(order.length), order);
      expect((held.length, held.last), (9, 'Net 9'));
      expect(find.descendant(of: find.byKey(const ValueKey('fd-show-0')), matching: find.text('9')), findsOneWidget);
      // back at its top, and at rest there: today's
      at(t).jumpTo(0);
      await t.pump();
      expect(names(t).first, 'Net 5', reason: 'only just let go');
      await wait(5);
      expect(names(t).first, 'Net 7');
      // turned with a mouse's wheel, on a computer: the same; and a tap on its key has it in order at once, from its top
      final mouse = TestPointer(1, PointerDeviceKind.mouse)..hover(t.getCenter(list));
      await t.sendEventToBinding(mouse.scroll(const Offset(0, 100)));
      await t.pump(const Duration(milliseconds: 400));
      expect(at(t).pixels, greaterThan(50));
      final here = names(t);
      best = 3;
      await wait(20);
      expect(names(t), here);
      await t.tap(key(NetSort.best));
      await t.pump();
      expect((names(t).first, at(t).pixels), ('Net 3', 0));
      // a mouse on its way to a card: not under it either
      best = 2;
      var x = 0.0;
      await wait(6, each: () => t.sendEventToBinding(mouse.hover(t.getCenter(list) + Offset(x += 3, 0))));
      expect(names(t).first, 'Net 3');
      await wait(5);
      expect(names(t).first, 'Net 2');
      await t.pumpWidget(const SizedBox());
    });

    testWidgets('read with one kind alone shown: one that is no longer of it stays, one that is now comes after them', (t) async {
      final res = {9: 'nouplink', 10: 'nouplink'};
      final (b, hear) = streets(all: () => 10, res: res);
      Future<void> wait(int s) async {
        for (var i = 0; i < s; i++) {
          b.now += 1;
          hear();
          await t.pump(const Duration(seconds: 1));
        }
      }

      await page(t, b);
      await t.tap(find.byKey(const ValueKey('fd-show-1')));
      await t.pump();
      final was = await through(t);
      expect(was, hasLength(8));
      at(t).jumpTo(60);
      res
        ..[4] = 'nouplink'
        ..[10] = 'inet';
      await wait(10);
      expect(await through(t), [...was, 'Net 10']);
      at(t).jumpTo(0);
      await wait(5);
      expect({...await through(t)}, {...was, 'Net 10'}..remove('Net 4'));
      await t.tap(find.byKey(const ValueKey('fd-show-0')));
      await t.pumpWidget(const SizedBox());
    });

    testWidgets('a tap opens the network; CHECK NOW there is a press of its own', (t) async {
      final b = _town();
      await page(t, b);
      await t.tap(find.text('Saguaro Cafe Guest'));
      await _frames(t);
      expect(find.byType(OpenNetSheet), findsOneWidget);
      expect(b.pressed, isEmpty, reason: 'looked at, nothing checked');
      await t.tap(find.byKey(const ValueKey('fd-check')));
      await t.pump(const Duration(milliseconds: 400));
      expect(b.pressed, ['net one ${_mac(1).toLowerCase()}']);
      Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
      await _frames(t);
    });

    testWidgets('the Board\'s row held, or its switch: the list, and CHECK as it was', (t) async {
      App.I = App.forTest(Model(), Settings(), Dashboard(Model(), Settings()));
      t.view.physicalSize = const Size(824, 1830);
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      final fake = FakeBackend(), f = NetFinder.I;
      Board.I
        ..reset()
        ..attach(fake)
        ..family = BoardFamily.recon
        ..nodeId = '49709C';
      f
        ..attach(fake.console)
        ..line(_st());
      addTearDown(() {
        f.attach(null);
        Board.I
          ..detach()
          ..reset();
      });
      await t.pumpWidget(MaterialApp(theme: buildTheme(), home: const Scaffold(body: SafeArea(child: BoardBody()))));
      await t.pump(const Duration(milliseconds: 400));
      final row = find.byKey(const ValueKey('board-freedriver')), turn = find.descendant(of: row, matching: find.byType(Switch));
      await t.scrollUntilVisible(row, 200, scrollable: find.byType(Scrollable).first);
      await t.pump(const Duration(milliseconds: 400));
      expect((t.widget<Switch>(turn).value, t.widget<Switch>(turn).onChanged != null), (true, true));
      fake.sent.clear();
      for (final on in [find.descendant(of: row, matching: find.text('Check open networks')), turn]) {
        await t.longPress(on);
        await _frames(t);
        expect(find.byType(FreedriverView), findsOneWidget);
        Navigator.of(t.element(find.byType(FreedriverView))).pop();
        await _frames(t);
        expect((f.on, fake.sent.where((l) => l.startsWith('net o')).length), (true, 0));
      }
      await t.tap(turn);
      await t.pump(const Duration(milliseconds: 400));
      expect(fake.sent, contains('net off'), reason: 'a tap on it is the switch');
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 31));
    });

    testWidgets('as it looks', (t) async {
      await t.runAsync(_fonts);
      here();
      final b = _town();
      const phone = Size(412, 915), small = Size(360, 640);
      for (final (name, size, scale, by) in [
        ('phone', phone, 1.0, NetSort.best),
        for (final by in NetSort.values.skip(1)) ('phone-${by.name}', phone, 1.0, by),
        ('phone-no-gps', phone, 1.0, NetSort.closest),
        ('phone-1.3', phone, 1.3, NetSort.best),
        ('phone-1.6', phone, 1.6, NetSort.best),
        ('phone-1.6-closest', phone, 1.6, NetSort.closest),
        ('phone-1.6-no-gps', phone, 1.6, NetSort.closest),
        ('small', small, 1.0, NetSort.best),
        ('small-1.6', small, 1.6, NetSort.best),
        ('narrow', const Size(320, 2400), 1.0, NetSort.checked),
        ('narrow-2.0', const Size(320, 5200), 2.0, NetSort.signal),
        ('desktop', const Size(1200, 800), 1.0, NetSort.best),
        ('desktop-no-gps', const Size(1200, 800), 1.0, NetSort.closest),
        ('tall', const Size(412, 2610), 1.0, NetSort.best),
        ('tall-closest', const Size(412, 2610), 1.0, NetSort.closest),
        ('tall-1.6', const Size(412, 5100), 1.6, NetSort.best),
      ]) {
        name.endsWith('no-gps') ? Wardrive.I.fix = null : here();
        await page(t, b, size: size, scale: scale, by: by);
        whole(t, name);
        await _snap(t, 'cards-$name');
      }
      await t.pumpWidget(const SizedBox());
    });
  });
}
