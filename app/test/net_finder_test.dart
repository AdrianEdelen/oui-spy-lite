// FREEDRIVER (data/net_finder.dart, views/freedriver_view.dart): the Recon's NET and NETST lines (firmware
// freedriver.h), a check step by step and its result, CHECK NOW and how a press ends, one network to a name,
// their order, what is kept on the phone; and the page (its cards: net_cards_test.dart), a network's sheet with
// how its result is known (net_how_test.dart has the words), the Board's row, the wardrive settings' button and
// the map's pins. CHECK is off at every start of the Recon and only ever on by hand, and `net one` is a person's
// press: nothing here sends either by itself.
// FREEDRIVER_PNG_DIR=<dir> writes pictures of them all, in the app's own fonts, of made-up networks.
// README_SHOT_DIR=<dir> writes the README's two (35-freedriver, 36-freedriver-network), and where their marks go.
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/backend.dart';
import 'package:ouispy_mesh/data/blue_modes.dart' show Board, C5Gate;
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/net_finder.dart';
import 'package:ouispy_mesh/data/net_how.dart';
import 'package:ouispy_mesh/data/recon_ctl.dart';
import 'package:ouispy_mesh/data/recon_sync.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/icons.dart' show artFor;
import 'package:ouispy_mesh/main.dart' show App;
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/board_view.dart' show BoardBody;
import 'package:ouispy_mesh/views/firmware_view.dart' show FirmwareView;
import 'package:ouispy_mesh/views/freedriver_view.dart';
import 'package:ouispy_mesh/views/map_layers.dart' show LabelLayer, mapChip;
import 'package:ouispy_mesh/views/map_view.dart';
import 'package:ouispy_mesh/views/wardrive_view.dart' show wdRecordingSettings;
import 'package:path_provider_platform_interface/path_provider_platform_interface.dart';
import 'package:plugin_platform_interface/plugin_platform_interface.dart';
import 'package:shared_preferences/shared_preferences.dart';

/// A NET line: access point [i] of made-up ones.
String _net(
  int i,
  String ssid, {
  int ch = 6,
  int rssi = -61,
  String res = '',
  String adv = '',
  String? ant,
  String? host,
  String? why,
  int? ms,
  int? tries,
  String? how,
  String? last,
  int? lastage,
  bool dh = false,
  double? lat,
  double? lon,
  int age = 0,
  int? seen,
}) =>
    'NET ${jsonEncode({'mac': _mac(i).toLowerCase(), 'ssid': ssid, 'ch': ch, 'rssi': rssi, 'res': res, 'adv': adv, 'ant': ?ant, 'host': ?host, 'why': ?why, 'ms': ?ms, 'tries': ?tries, 'how': ?how, 'last': ?last, 'lastage': ?lastage, if (dh) 'dh': 1, 'lat': ?lat, 'lon': ?lon, 'age': age, 'seen': ?seen})}';

String _mac(int i) => 'AA:BB:CC:00:00:${i.toRadixString(16).padLeft(2, '0').toUpperCase()}';

// the first with the steps of its check, the others from a Recon that does not tell them
final _cafe = _net(1, 'Cafe Guest', res: 'inet', ms: 890, tries: 1, how: 'h1j3a2d0o2d0o2', lat: 33.1201, lon: -112.6401);
final _hotel = _net(2, 'Hotel Lobby', ch: 44, rssi: -55, res: 'portal', adv: 'portal', ant: 'paid public', host: 'login.hotel.example', ms: 1800);
final _dead = _net(3, 'Old Router', ch: 1, rssi: -70, res: 'nouplink', why: 'DNS does not answer', ms: 4000);
final _noJoin = _net(4, 'Grumpy', ch: 11, rssi: -72, res: 'nojoin', why: 'join refused (203)', tries: 3);
final _farInet = _net(5, 'Library', ch: 36, rssi: -60, res: 'inet', lat: 33.13, lon: -112.64);

/// A NETST line.
String _st({int on = 1, String st = 'idle', String? who, int at = 0, String ssid = '', int tries = 0, int open = 3, int rssi = -90, String err = ''}) =>
    'NETST ${jsonEncode({'on': on, 'st': st, 'who': ?who, 'ssid': ssid, if (at > 0) 'mac': _mac(at).toLowerCase(), if (tries > 0) 'try': tries, 'n': 7, 'inet': 2, 'portal': 1, 'fail': 2, 'open': open, 'rssi': rssi, 'retry': 30, if (err.isNotEmpty) 'err': err})}';

/// A finder on a clock of its own, and what was sent to its Recon.
class _Bench {
  double now = 1790000000;
  late final f = NetFinder(persist: false, clock: () => now);
  final sent = <String>[];
  bool up = true;
  Future<bool> send(String l) async {
    sent.add(l);
    return up;
  }

  void say(List<String> ls) => ls.forEach(f.line);

  LiveAt get at => f.live().at;

  /// The live part's words, a Recon on the link.
  (String, String, String) get says {
    final s = fdSays(f, FdLink.recon, f.networks());
    return (s.big, s.net?.ssid ?? s.line, s.more);
  }

  /// What was sent by a tap: all but the pages' own asks (its state, and `net look` while one is open).
  List<String> get tapped => [for (final l in sent) if (l != 'net' && !l.startsWith('net look ')) l];
}

void _app() => App.I = App.forTest(Model(), Settings(), Dashboard(Model(), Settings()));

Widget _page(Widget body) => RepaintBoundary(
  key: _shot,
  child: MaterialApp(
    debugShowCheckedModeBanner: false,
    theme: buildTheme(),
    home: Scaffold(backgroundColor: C.bg, body: SafeArea(child: body)),
  ),
);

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

Future<void> _snap(WidgetTester t, String name, {String? into}) async {
  final dir = into ?? _pngDir;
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

/// The README's picture [name], with where its marks go (tool/readme_callouts.py draws them): only with README_SHOT_DIR
/// set.
Future<void> _readme(WidgetTester t, String name, List<Rect> marks) async {
  final dir = Platform.environment['README_SHOT_DIR'];
  if (dir == null) return;
  File('$dir/$name.json').writeAsStringSync(jsonEncode({'marks': [for (final r in marks) [r.left * 2, r.top * 2, r.right * 2, r.bottom * 2]]}));
  await _snap(t, '$name-raw', into: dir);
}

/// Nothing run over, nothing cut short, no letters made smaller to fit.
void _whole(WidgetTester t, String where) {
  expect(t.takeException(), isNull, reason: where);
  for (final p in t.renderObjectList<RenderParagraph>(find.byType(RichText))) {
    expect(p.didExceedMaxLines, isFalse, reason: '$where: cut short: "${p.text.toPlainText()}"');
  }
  for (final s in find.byType(NetSteps).evaluate()) {
    for (final e in find.descendant(of: find.byWidget(s.widget), matching: find.byType(FittedBox)).evaluate()) {
      final box = e.renderObject! as RenderFittedBox;
      expect(box.child!.size.width, lessThanOrEqualTo((box.parent! as RenderBox).size.width + 0.5), reason: '$where: a step\'s word made smaller');
    }
  }
}

/// A sheet in or out: its animation run through, frame by frame.
Future<void> _frames(WidgetTester t) async {
  for (var i = 0; i < 12; i++) {
    await t.pump(const Duration(milliseconds: 50));
  }
}

class _Paths extends Fake with MockPlatformInterfaceMixin implements PathProviderPlatform {
  _Paths(this.d);
  final Directory d;
  @override
  Future<String?> getApplicationSupportPath() async => d.path;
  @override
  Future<String?> getApplicationDocumentsPath() async => d.path;
  @override
  Future<String?> getTemporaryPath() async => d.path;
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  group('the lines', () {
    test('each check\'s result and the check\'s state; the bench\'s own lines change nothing, others are not taken', () {
      final b = _Bench(), f = b.f;
      expect(f.line(_cafe), isTrue);
      expect(f.line(_hotel), isTrue);
      expect(f.line('NETDONE {"n":2}'), isTrue);
      final rev = f.rev;
      expect(f.line('NETLOG {"res":"nojoin","why":"it is full","ms":9012,"rssi":-84,"ch":6,"tries":3,"age":12}'), isTrue);
      expect(f.line('NETAIR {"rssi":-84,"ch":6,"res":"","weak":1,"age":2}'), isTrue);
      expect(f.rev, rev);
      expect(f.line('NETWORK nothing'), isFalse);
      expect(f.line('WD {"mac":"aa:bb:cc:00:00:09"}'), isFalse);
      expect(f.nets, hasLength(2));
      final c = f.nets[_mac(1)]!;
      expect((c.ssid, c.ch, c.rssi, c.res, c.ms, c.tries, c.placed), ('Cafe Guest', 6, -61, NetRes.inet, 890, 1, true));
      expect(c.checked, 1790000000, reason: 'told as it was checked: by the phone\'s clock, the Recon\'s may not be set');
      final h = f.nets[_mac(2)]!;
      expect((h.host, h.ant, h.placed), ('login.hotel.example', 'paid public', false));
      expect(f.known, isFalse, reason: 'no NETST yet');
      f.line(_st(st: 'join', at: 1, ssid: 'Cafe Guest', tries: 2, open: 9, rssi: -75));
      expect((f.known, f.on, f.st, f.checking, f.cur, f.tries, f.open, f.minRssi), (true, true, 'join', 'Cafe Guest', _mac(1), 2, 9, -75));
      f.line(_st(on: 0, st: 'off'));
      expect((f.on, f.old, f.canCheck), (false, false, true));
      f.line(_st(on: 0, st: 'old'));
      expect((f.known, f.old, f.canCheck), (true, true, false), reason: 'its C5 is from before FREEDRIVER');
    });

    test('a check, step by step: connecting (try 2), connected, the page loading, then its result for 12 s', () {
      final b = _Bench(), f = b.f;
      b.say([_st()]);
      expect(b.at, LiveAt.look);
      // a network only ever heard, not told of before: its check is shown all the same
      b.say([_st(st: 'join', at: 7, ssid: 'Ferry', tries: 1)]);
      expect((b.at, f.live().net!.ssid, f.tries), (LiveAt.join, 'Ferry', 1));
      expect(b.says, ('Connecting to', 'Ferry', ''));
      expect(f.live().steps, [StepIs.now, StepIs.not, StepIs.not]);
      b.now += 3;
      b.say([_st(st: 'join', at: 7, ssid: 'Ferry', tries: 2)]);
      expect(f.tries, 2);
      b.say([_st(st: 'dhcp', at: 7, ssid: 'Ferry')]);
      expect(b.says, ('Connected to', 'Ferry', ''));
      expect(f.live().steps, [StepIs.yes, StepIs.now, StepIs.not]);
      for (final st in ['dns', 'http']) {
        b.say([_st(st: st, at: 7, ssid: 'Ferry')]);
        expect(f.live().steps, [StepIs.yes, StepIs.yes, StepIs.now], reason: st);
      }
      b.now += 1;
      b.say([_net(7, 'Ferry', res: 'inet', ms: 4100, tries: 2)]);
      expect((b.at, f.live().res, f.live().net!.ssid), (LiveAt.done, NetRes.inet, 'Ferry'));
      expect(b.says, ('Internet works', 'Ferry', ''));
      b.say([_st()]); // its next word: between checks again
      b.now += 11;
      expect(b.at, LiveAt.done, reason: 'a result is there to read for 12 s');
      b.now += 2;
      expect(b.at, LiveAt.look);
      // the next check takes its place at once
      b.say([_net(7, 'Ferry', res: 'inet'), _st(st: 'join', at: 1, ssid: 'Cafe Guest', tries: 1)]);
      expect((b.at, f.live().net!.ssid), (LiveAt.join, 'Cafe Guest'));
      // nothing said for long: it is not under way any more
      b.now += 30;
      expect(b.at, LiveAt.look);
    });

    test('how far each result\'s check got', () {
      const yes = StepIs.yes, no = StepIs.no, not = StepIs.not;
      expect(stepsOf(NetRes.inet), [yes, yes, yes]);
      expect(stepsOf(NetRes.portal), [yes, yes, StepIs.ask], reason: 'connected, and a sign-in page in the internet\'s place');
      expect(stepsOf(NetRes.nouplink), [yes, yes, no]);
      expect(stepsOf(NetRes.nodhcp), [yes, no, not]);
      expect(stepsOf(NetRes.nojoin), [no, not, not]);
      expect(stepsOf(NetRes.none), [not, not, not]);
    });

    test('the same words as the Recon\'s own screen', () {
      final h = File('../firmware/oui-spy-recon-blue/lib/recon_shell/src/freedriver_words.h').readAsStringSync();
      final core = File('../firmware/oui-spy-recon-blue/lib/recon_shell/src/netcheck_core.h').readAsStringSync();
      final weak = core.contains('NC_WHY_WEAK'); // (a Recon before that has no word for a signal too weak: the app then never hears it)
      for (final (c, r) in [('INET', NetRes.inet), ('PORTAL', NetRes.portal), ('NOUPLINK', NetRes.nouplink), ('NODHCP', NetRes.nodhcp), ('NOJOIN', NetRes.nojoin)]) {
        expect(RegExp('case NC_$c: return "([^"]+)"').firstMatch(h)![1], netResult(r).toUpperCase());
      }
      final b = _Bench(), f = b.f;
      String word(int i) => netWord(f, f.netOf(_mac(i))!, f.live());
      b.say([
        _net(1, 'Near', rssi: -60, seen: 0),
        _net(2, 'Faint', rssi: -93, seen: 0),
        _net(3, 'Inn', adv: 'portal', seen: 0),
        _st(st: 'join', at: 1, ssid: 'Near'),
      ]);
      expect([word(1), word(2), word(3)], ['Checking now', 'Too weak to check', 'Asks for sign-in']);
      b.say([_st(on: 0, st: 'off')]);
      expect([word(1), word(2)], ['Not checked yet', 'Not checked yet'], reason: 'CHECK off: none is tried');
      for (final w in ['CHECKING NOW', 'TOO WEAK TO CHECK', 'ASKS FOR SIGN-IN', 'NOT CHECKED YET', netCut(drovePast).toUpperCase(), netCut(ranOut).toUpperCase(), if (weak) netCut(tooFaint).toUpperCase()]) {
        expect(h, contains('"$w"'));
      }
      // why a check was cut short, in the C5's own words, and whose the C5 is, by the Recon's keys and names
      expect([for (final w in ['PAST', 'LATE', if (weak) 'WEAK']) RegExp('NC_WHY_$w +"([^"]+)"').firstMatch(core)?[1]], [drovePast, ranOut, if (weak) tooFaint]);
      final fd = File('../firmware/oui-spy-recon-blue/lib/recon_shell/src/freedriver.cpp').readAsStringSync();
      if (weak) {
        expect(int.parse(RegExp(r'NC_WEAK_DBM +\((-\d+)\)').firstMatch(core)![1]!), weakDbm);
        expect(int.parse(RegExp(r's_minRssi = (-\d+)').firstMatch(fd)![1]!), NetFinder(persist: false).minRssi, reason: 'MIN SIGNAL, until the Recon says its own');
        expect(File('../firmware/oui-spy-recon-blue/lib/recon_shell/src/app_freedriver.cpp').readAsStringSync(), contains('"${freedriverPage().caption!.toUpperCase()}"'));
      }
      final table = RegExp(r'k_who\[FDW_N\] = \{.*?\n\};', dotAll: true).firstMatch(fd)![0]!;
      final who = {for (final m in RegExp(r'\{ "([^"]+)", "([^"]+)" \}').allMatches(table)) m[2]!: m[1]!};
      expect(who, hasLength(9));
      for (final MapEntry(key: k, value: name) in who.entries) {
        expect(c5User(k).toUpperCase(), k == 'talkapp' ? 'TALK IN THE APP' : name, reason: k);
      }
    });

    test('a later check that did not get on does not undo what was found; one that did says it anew', () {
      final b = _Bench(), f = b.f;
      b.say([_st(), _cafe]);
      b.now += 3600;
      b.say([_st(st: 'join', at: 1, ssid: 'Cafe Guest', tries: 3)]);
      b.now += 9;
      b.say([_net(1, 'Cafe Guest', rssi: -84, res: 'inet', ms: 2310, tries: 1, last: 'nojoin', lastage: 0, why: 'not heard any more', age: 3609)]);
      final c = f.nets[_mac(1)]!;
      expect((c.res, c.checked, c.why), (NetRes.inet, 1790000000, ''), reason: 'its internet worked: that stands');
      expect((c.miss, c.missWhy, c.missed), (NetRes.nojoin, 'not heard any more', 1790003609));
      expect((b.at, f.live().res), (LiveAt.done, NetRes.nojoin), reason: 'what came of this check, all the same');
      final facts = {for (final (_, k, v) in openNetFacts(f, c, f.netOf(c.mac)!, null)) k: v};
      expect(facts['Last try'], 'Did not connect: not heard any more, just now');
      expect(netHow(c).last.$2, startsWith('The test page and Google\'s check both loaded'), reason: 'how its internet is known, not the later try');
      // told again by the Recon's list, the same
      b.now += 60;
      b.say([_net(1, 'Cafe Guest', rssi: -84, res: 'inet', ms: 2310, last: 'nojoin', lastage: 60, why: 'not heard any more', age: 3669)]);
      expect((c.miss, c.missed, c.checked), (NetRes.nojoin, 1790003609, 1790000000));
      b.now += 60;
      b.say([_net(1, 'Cafe Guest', res: 'portal', host: 'pay.example')]);
      expect((c.res, c.host, c.miss, c.missWhy), (NetRes.portal, 'pay.example', NetRes.none, ''));
    });

    test('a check cut short on the move: no answer of the network\'s, which stays as it was and is tried again', () {
      final b = _Bench(), f = b.f;
      const yes = StepIs.yes, not = StepIs.not;
      Map<String, String> facts(int i) => {for (final (_, k, v) in openNetFacts(f, f.nets[_mac(i)]!, f.netOf(_mac(i))!, null)) k: v};
      b.say([_st(), _net(1, 'Ferry', seen: 0)]);
      b.say([_st(st: 'join', at: 1, ssid: 'Ferry', tries: 1)]);
      b.now += 1;
      b.say([_net(1, 'Ferry', last: 'nojoin', lastage: 0, why: 'drove past it', ms: 400, age: 1, seen: 1)]);
      final n = f.nets[_mac(1)]!;
      expect((n.res, n.group, n.miss, n.missWhy, n.checked), (NetRes.none, 5, NetRes.nojoin, drovePast, 0));
      expect(b.says, ('Drove past it', 'Ferry', ''));
      expect(b.at, LiveAt.done);
      expect(f.live().steps, [not, not, not], reason: 'nothing of it failed');
      expect(NetFinder.tally(f.networks()), (0, 0), reason: 'it is not one that was checked');
      expect(netWord(f, f.netOf(_mac(1))!, f.live()), 'Not checked yet', reason: 'heard: it is tried again');
      expect(netHow(n), [(StepIs.not, 'Drove past it: nothing learned')]);
      expect(facts(1).containsKey('Last try'), isFalse, reason: 'said once');
      b.now += 60;
      expect(netWord(f, f.netOf(_mac(1))!, f.live()), 'Drove past it', reason: 'and out of range');
      // it took us in, and time ran out on the way: as far as it got, and what was found of it before stands
      b.say([_net(2, 'Cafe Guest', res: 'inet', ms: 2310, age: 600), _st(st: 'dhcp', at: 2, ssid: 'Cafe Guest')]);
      b.now += 3;
      b.say([_net(2, 'Cafe Guest', res: 'inet', ms: 2310, age: 603, last: 'nojoin', lastage: 0, why: 'no answer in time')]);
      expect(b.says, ('Ran out of time', 'Cafe Guest', ''));
      expect(f.live().steps, [yes, not, not]);
      expect((f.nets[_mac(2)]!.res, netWord(f, f.netOf(_mac(2))!, f.live())), (NetRes.inet, 'Internet works'));
      expect(facts(2)['Last try'], 'Ran out of time, just now');
      expect(freedriverState(f, FdLink.recon), 'Ran out of time: Cafe Guest.');
      // one that did answer, with no: told as it is
      b.now += 60;
      b.say([_st(st: 'join', at: 3, ssid: 'Old Router', tries: 3)]);
      b.now += 9;
      b.say([_net(3, 'Old Router', res: 'nojoin', why: 'join refused (203)', tries: 3)]);
      expect(b.says, ('Did not connect', 'Old Router', ''));
      expect(f.live().steps, [StepIs.no, not, not]);
      // so faint that its silence may be the distance: so it says while it is, heard or not
      final (checked, _) = NetFinder.tally(f.networks());
      String word() => netWord(f, f.netOf(_mac(6))!, f.live());
      b.say([_net(6, 'Far Pier', rssi: -84, seen: 0), _st()]);
      expect(word(), 'Not checked yet', reason: 'faint, and tried all the same');
      b.say([_st(st: 'dhcp', at: 6, ssid: 'Far Pier')]);
      b.now += 9;
      b.say([_net(6, 'Far Pier', rssi: -84, last: 'nojoin', lastage: 0, why: 'signal too weak', how: 'h1j3A90', ms: 12000, age: 1, seen: 1)]);
      expect(b.says, ('Signal too weak', 'Far Pier', ''));
      expect(f.live().steps, [yes, not, not], reason: 'nothing of it failed');
      expect((word(), NetFinder.tally(f.networks()).$1), ('Signal too weak', checked), reason: 'nothing learned of it');
      expect(netHow(f.nets[_mac(6)]!).last, (StepIs.not, 'Signal too weak: nothing learned'));
      b.say([_net(6, 'Far Pier', rssi: -70, last: 'nojoin', lastage: 5, why: 'signal too weak', age: 0, seen: 0)]);
      expect(word(), 'Not checked yet', reason: 'loud enough now: it is tried again');
      b.say([_net(6, 'Far Pier', rssi: -84, last: 'nojoin', lastage: 6, why: 'signal too weak', age: 0, seen: 0)]);
      b.now += 60;
      expect(word(), 'Signal too weak', reason: 'and out of range');
    });

    test('why a later try did not get on: not said where it is only its result again', () {
      final b = _Bench(), f = b.f;
      Map<String, String> facts(int i) => {for (final (_, k, v) in openNetFacts(f, f.nets[_mac(i)]!, f.netOf(_mac(i))!, null)) k: v};
      b.say([_net(5, 'Library', res: 'inet', last: 'nodhcp', lastage: 60, why: 'gave no address', age: 600), _net(3, 'Old Router', res: 'inet', last: 'nodhcp', lastage: 60, why: 'dropped us (7)', age: 600)]);
      expect(facts(5)['Last try'], 'No address given, 1 min ago');
      expect(facts(3)['Last try'], 'No address given: dropped us (7), 1 min ago');
    });

    test('the steps of a check stay with its result: another check\'s take their place, a try that did not get on does not', () {
      final b = _Bench(), f = b.f;
      String last() => netHow(f.nets[_mac(1)]!).last.$2.replaceAll('\u00A0', ' ');
      b.say([_st(), _net(1, 'Harbor', adv: 'portal', last: 'nojoin', lastage: 0, why: 'drove past it', how: 'h1j3A39')]);
      final n = f.nets[_mac(1)]!;
      expect((n.how, n.missHow, last()), ('', 'h1j3A39', 'Drove past it: nothing learned'));
      b.now += 60;
      b.say([_net(1, 'Harbor', adv: 'portal', res: 'portal', host: 'login.example', how: 'h1j3a2d0r3d0r2')]);
      expect((n.how, n.missHow, last()), ('h1j3a2d0r3d0r2', '', 'Sent to login.example instead after 0.3 s, for Google\'s check too: a sign-in page'));
      // the same check told again, by a line without them
      b.now += 60;
      b.say([_net(1, 'Harbor', adv: 'portal', res: 'portal', host: 'login.example', age: 60)]);
      expect(n.how, 'h1j3a2d0r3d0r2');
      // a later try that did not get on: the Recon goes on telling the steps of what it found
      b.now += 60;
      b.say([_net(1, 'Harbor', adv: 'portal', res: 'portal', host: 'login.example', how: 'h1j3a2d0r3d0r2', last: 'nojoin', lastage: 0, why: 'not heard any more', age: 120)]);
      expect((n.how, n.missHow, n.miss, last()), ('h1j3a2d0r3d0r2', '', NetRes.nojoin, 'Sent to login.example instead after 0.3 s, for Google\'s check too: a sign-in page'));
      // signed in since: the next check finds the internet, from a Recon that does not tell the steps
      b.now += 60;
      b.say([_net(1, 'Harbor', adv: 'portal', res: 'inet')]);
      expect((n.how, last()), ('', 'The test page came back as it should: internet'), reason: 'never another check\'s steps under this result');
    });

    test('a beacon\'s word never wipes a check\'s result', () {
      final b = _Bench(), f = b.f;
      b.say([_cafe]);
      b.now += 5;
      // heard again, its beacon saying a sign-in step comes first: the check already got through
      b.say([_net(1, 'Cafe Guest', rssi: -80, adv: 'portal')]);
      final c = f.nets[_mac(1)]!;
      expect((c.res, c.adv, c.rssi, c.group), (NetRes.inet, 'portal', -80, 0));
      // never checked, its beacon's word alone: one that names a sign-in goes with the sign-in pages; one that does
      // not promise the internet is not "no internet" (only a check says that), so it waits with the unchecked
      b.say([_net(6, 'Campus', adv: 'unsure'), _net(7, 'Ferry', adv: 'portal')]);
      expect([f.nets[_mac(6)]!.group, f.nets[_mac(7)]!.group], [5, 1]);
    });

    test('the Recon\'s list told again (a reconnect) keeps when each was checked, and an older check never takes a newer one\'s place', () {
      final b = _Bench(), f = b.f;
      b.say([_cafe]);
      b.now += 7200;
      b.say([_net(1, 'Cafe Guest', res: 'inet', ms: 2310, age: 7200)]);
      final c = f.nets[_mac(1)]!;
      expect((c.first, c.checked, c.last), (1790000000, 1790000000, 1790000000), reason: 'two hours old, not just now');
      expect(b.at, LiveAt.off, reason: 'nor a check that just ended');
      // another Recon's list: it checked the same network a day before, and found a sign-in page
      b.now = 1790000600;
      b.say([_net(1, 'Cafe Guest', rssi: -80, res: 'portal', host: 'pay.example', age: 86400)]);
      expect((c.res, c.host, c.rssi, c.checked), (NetRes.inet, '', -61, 1790000000));
      // heard for the first time from a list: found when the Recon found it
      b.say([_net(9, 'Ferry', adv: 'portal', age: 300)]);
      final p = f.nets[_mac(9)]!;
      expect((p.first, p.last, p.checked), (1790000300, 1790000300, 0));
    });

    test('another board: its check, what it hears and what was pressed are learned again; what was found stays', () {
      final b = _Bench(), f = b.f;
      b.say([_cafe, _net(2, 'Faint', rssi: -84, seen: 0), _st(st: 'join', at: 2, ssid: 'Faint')]);
      f.checkNow(_mac(2), b.send);
      f.attach(Console());
      expect((f.known, f.on, f.tellsHeard, f.asked(_mac(2)), b.at), (false, false, false, false, LiveAt.off));
      expect(f.nets, hasLength(2));
      f.attach(null);
    });
  });

  group('the networks', () {
    test('one row to a name near here, whatever its access points: the one that got furthest speaks, the loudest heard gives the signal', () {
      final b = _Bench(), f = b.f;
      b.say([
        _net(1, 'Campus', rssi: -70, res: 'nojoin', seen: 0),
        _net(2, 'Campus', rssi: -50, seen: 0),
        _net(3, 'Campus', rssi: -66, res: 'inet', seen: 0),
        _net(4, 'Cafe Guest', rssi: -60, seen: 0),
      ]);
      final ws = f.networks();
      expect([for (final w in ws) (w.by.ssid, w.aps.length)], [('Campus', 3), ('Cafe Guest', 1)]);
      expect((ws.first.by.mac, f.loudest(ws.first)!.rssi), (_mac(3), -50));
      expect(NetFinder.tally(ws), (1, 1));
      expect(f.openNow(ws), (2, false), reason: 'networks, not access points');
      // no name: never one with another that has none
      b.say([_net(8, '', seen: 0), _net(9, '', seen: 0)]);
      expect(f.networks(), hasLength(4));
      // the same name in two towns is two networks; across the road, one
      final g = _Bench();
      g.say([
        _net(1, 'Chain Cafe', res: 'inet', lat: 33.12, lon: -112.64),
        _net(2, 'Chain Cafe', res: 'inet', lat: 33.14, lon: -112.64),
        _net(3, 'Chain Cafe', res: 'portal', lat: 33.1205, lon: -112.64),
      ]);
      g.now += 3600;
      expect([for (final w in g.f.networks(lat: 33.12, lon: -112.64)) (w.by.mac, w.aps.length)], [(_mac(1), 2), (_mac(2), 1)]);
    });

    test('one name at thousands of places: those near each other still one, the rest apart, and quickly', () {
      for (final (lat, lon) in [(33.12, -112.64), (-33.9, 151.2), (68.4, 17.4), (0.0, 0.0)]) {
        final b = _Bench(), f = b.f, r = math.Random(7);
        for (var i = 0; i < 4000; i++) {
          final mac = 'AA:BB:CC:00:${(i >> 8).toRadixString(16).padLeft(2, '0')}:${(i & 255).toRadixString(16).padLeft(2, '0')}'.toUpperCase();
          f.nets[mac] = OpenNet(mac)
            ..ssid = 'Chain Guest'
            ..res = NetRes.values[1 + r.nextInt(5)]
            ..checked = b.now - 600.0 * r.nextInt(9000)
            ..lat = lat + r.nextDouble() * .3 - .15
            ..lon = lon + r.nextDouble() * .3 - .15;
          if (i % 400 == 0) f.nets[mac]!.lat = null; // (no fix when it was checked)
          if (i % 500 == 0) f.nets[mac]!.heard = b.now;
        }
        f.networks();
        final w = Stopwatch()..start();
        final all = f.networks(lat: lat, lon: lon);
        expect(w.elapsedMilliseconds, lessThan(400));
        expect(all.fold(0, (n, w) => n + w.aps.length), 4000, reason: 'each in one');
        bool one(OpenNet x, OpenNet y) => f.heardNow(x) && f.heardNow(y)
            ? true
            : x.placed && y.placed
            ? metresBetween(x.lat!, x.lon!, y.lat!, y.lon!) <= 300
            : (x.newest - y.newest).abs() <= 600;
        for (final w in all) {
          expect(w.aps.skip(1).every((a) => one(w.by, a)), isTrue);
        }
        for (var i = 0; i < all.length; i++) {
          for (var k = 0; k < i; k++) {
            if (one(all[i].by, all[k].by)) fail('one network told as two, at $lat, $lon');
          }
        }
      }
    });

    test('the list: the internet first, then a sign-in page, no internet, no address, no connection, not checked; heard now first, the strongest of them, then the nearest', () {
      final b = _Bench(), f = b.f;
      b.say([_noJoin, _dead, _farInet, _hotel, _cafe, _net(6, 'Campus', adv: 'unsure'), _net(7, 'Ferry', adv: 'portal', rssi: -75), _net(8, 'Attic', res: 'nodhcp')]);
      b.now += 600;
      List<String> names({double? lat, double? lon}) => [for (final w in f.networks(lat: lat, lon: lon)) w.by.ssid];
      expect(names(lat: 33.1301, lon: -112.64), ['Library', 'Cafe Guest', 'Hotel Lobby', 'Ferry', 'Old Router', 'Attic', 'Grumpy', 'Campus']);
      expect(names(lat: 33.12, lon: -112.64).take(2), ['Cafe Guest', 'Library']);
      // one heard now goes before one near here that is not
      b.say([_net(5, 'Library', rssi: -79, res: 'inet', lat: 33.13, lon: -112.64, age: 600, seen: 1)]);
      expect(names(lat: 33.12, lon: -112.64).take(2), ['Library', 'Cafe Guest']);
      expect(metresBetween(33.12, -112.64, 33.13, -112.64), closeTo(1112, 2));
    });

    test('heard now: 20 s, and the time a check held the scan is not counted', () {
      final b = _Bench(), f = b.f;
      b.say([_st(), _net(1, 'Near', seen: 0), _net(2, 'Faint', rssi: -84, seen: 4)]);
      final near = f.nets[_mac(1)]!, faint = f.nets[_mac(2)]!;
      expect((f.heardNow(near), f.heardNow(faint)), (true, true));
      b.now += 10;
      b.say([_st(st: 'join', at: 1, ssid: 'Near')]);
      b.now += 14;
      b.say([_st(st: 'http', at: 1, ssid: 'Near')]);
      expect(f.heardNow(faint), isTrue, reason: '28 s ago, 14 of them with the scan standing still');
      b.say([_net(1, 'Near', res: 'inet')]);
      expect((f.heardNow(near), f.heardNow(faint)), (true, true));
      b.now += 7;
      expect((f.heardNow(near), f.heardNow(faint)), (true, false));
      b.now += 14;
      expect(f.heardNow(near), isFalse);
    });

    test('one open network and that one under MIN SIGNAL: it says so, and how to try it anyway', () {
      final b = _Bench(), f = b.f;
      // a Recon that does not say which networks it hears: how many, and how loud one has to be
      b.say([_st(open: 1)]);
      expect(b.says, ('Looking', '1 open heard now.', 'It tries those at -90 dBm or louder.'));
      b.say([_net(1, 'Faint', rssi: -93, seen: 0)]);
      expect(b.says, ('Looking', '1 open, too weak to try.', 'Tap it, then Check now.'));
      b.say([_net(2, 'Fainter', rssi: -95, seen: 0)]);
      expect(b.says, ('Looking', '2 open, too weak to try.', 'Tap one, then Check now.'));
      expect([for (final w in f.networks()) f.tooWeak(w)], [true, true]);
      b.say([_net(3, 'Near', rssi: -60, seen: 0)]);
      expect(b.says, ('Looking', '3 open heard now.', ''));
      b.say([_net(3, 'Near', rssi: -60, res: 'nouplink', seen: 0)]);
      b.now += 13;
      expect(b.says, ('Looking', '3 open heard now.', '0 of 1 has internet.'));
      b.now += 30;
      b.say([_st(open: 0)]);
      expect(b.says, ('Looking', 'No open network here now.', '0 of 1 has internet.'));
      // CHECK off: what it does, and what was found
      b.say([_st(on: 0, st: 'off')]);
      expect(b.says, ('Check is off', 'Turn it on: it tries each open network and says if its internet really works.', '0 of 1 has internet.'));
      expect([for (final w in f.networks()) f.tooWeak(w)], [false, false, false]);
      // one heard and no more is gone from the list 10 min after; what was found of one stays
      b.now += 600;
      expect([for (final w in f.networks()) w.by.ssid], ['Near']);
      expect(_Bench().f.networks(), isEmpty);
    });

    test('the C5 not free, or at fault: which, and never told as a network\'s', () {
      final b = _Bench();
      for (final (st, big, line) in [
        ('busy', 'Paused', 'A mode is using the C5.'),
        ('noc5', 'C5 busy', 'FPV, the SDR or an update is using it.'),
        ('silent', 'C5 silent', 'It does not answer. If it stays so, restart the Recon.'),
        ('old', 'Update the C5', 'Its firmware has no FREEDRIVER yet.'),
      ]) {
        b.say([_st(st: st)]);
        expect(b.says, (big, line, ''), reason: st);
      }
      // whose the C5 is, from a Recon that says it: CHECK on, the checks go on by themselves; off, they do not
      for (final (who, name) in [
        ('talk', 'TALK'),
        ('talkapp', 'TALK in the app'),
        ('siggen', 'SIGGEN'),
        ('pcap', 'PCAP'),
        ('fox', 'FOXHUNTER'),
        ('skyspy', 'SKY SPY'),
        ('fpv', 'FPV'),
        ('sdr', 'The SDR'),
        ('update', 'An update'),
        ('wobble', 'WOBBLE'),
      ]) {
        b.say([_st(st: 'busy', who: who)]);
        expect(b.says, ('Paused', '$name has the C5.', 'The checks go on when it is done.'), reason: who);
        b.say([_st(st: 'noc5', who: who)]);
        expect(b.says, ('Paused', '$name has the C5.', 'The checks go on when it is done.'), reason: who);
        b.say([_st(on: 0, st: 'noc5', who: who)]);
        expect(b.says, ('C5 busy', '$name has the C5.', ''), reason: who);
      }
      b.say([_st(st: 'busy', who: '')]);
      expect(b.says, ('Paused', 'A mode is using the C5.', ''), reason: 'nobody\'s known');
      b.say([_st(st: 'noc5', who: '')]);
      expect(b.says, ('C5 busy', 'Its scanner is not up yet.', ''), reason: 'nobody has it: it is starting');
      b.say([_st()]);
      expect(b.at, LiveAt.look);
      b.say([_st(st: 'fault', err: 'radio: 3007')]);
      expect(b.says, ('C5 fault', 'Its Wi-Fi failed (radio: 3007).', 'Tries again in a minute.'));
      b.say([_st(on: 0, st: 'mac', err: 'mac: 3001')]);
      expect(b.says, ('C5 fault', 'Its Wi-Fi failed (mac: 3001).', 'Press Check now again.'));
      b.say([_st(on: 0, st: 'fault')]);
      expect(b.says.$2, 'Its Wi-Fi failed.', reason: 'a Recon that does not say what');
    });

    test('the map: one pin to a network, where it was checked; those that gave no address or did not connect have none', () async {
      final b = _Bench(), f = b.f;
      b.say([
        _cafe,
        _net(11, 'Cafe Guest', res: 'portal', lat: 33.1202, lon: -112.6401),
        _farInet,
        _hotel,
        _net(3, 'Old Router', res: 'nouplink', lat: 33.121, lon: -112.64),
        _net(4, 'Grumpy', res: 'nojoin', lat: 33.121, lon: -112.64),
        _net(8, 'Attic', res: 'nodhcp', lat: 33.121, lon: -112.64),
        _net(9, 'Plain', lat: 33.121, lon: -112.64, seen: 0),
      ]);
      await Future<void>.delayed(const Duration(milliseconds: 400));
      expect([for (final w in f.onMap) (w.by.ssid, w.by.group)], unorderedEquals([('Cafe Guest', 0), ('Library', 0), ('Old Router', 2)]));
      expect(identical(f.onMap, f.onMap), isTrue, reason: 'worked out once, until one of them changes');
    });

    test('the map\'s pins hear of a network found or changed, never of the check\'s state, nor of one only heard', () async {
      final b = _Bench(), f = b.f;
      var pins = 0, page = 0;
      f.found.addListener(() => pins++);
      f.addListener(() => page++);
      Future<void> told() => Future<void>.delayed(const Duration(milliseconds: 400));
      b.say([_st(st: 'join', at: 1, ssid: 'Cafe Guest'), _net(2, 'Plain', seen: 0)]);
      await told();
      expect((pins, page), (0, 1), reason: 'the page shows them; the map has nothing to draw again');
      b.say([_cafe, _st()]);
      await told();
      expect((pins, page), (1, 2));
      b.now += 10;
      b.say([_net(1, 'Cafe Guest', rssi: -50, res: 'inet', ms: 2310, lat: 33.1201, lon: -112.6401, age: 10, seen: 0)]);
      await told();
      expect((pins, page), (1, 3), reason: 'heard again: its signal alone');
    });
  });

  group('CHECK NOW', () {
    test('one press sends net one for that network alone, CHECK left as it is; next, then its steps, then its result', () async {
      final b = _Bench(), f = b.f;
      b.say([_st(on: 0, st: 'off'), _net(1, 'Faint', rssi: -84, seen: 0)]);
      expect(await f.checkNow(_mac(1), b.send), isTrue);
      expect(b.sent, ['net one aa:bb:cc:00:00:01']);
      expect((b.at, f.live().net!.ssid, f.asked(_mac(1)), f.on), (LiveAt.next, 'Faint', true, false));
      b.now += 1;
      b.say([_st(on: 0, st: 'idle')]);
      expect(b.at, LiveAt.next);
      b.say([_st(on: 0, st: 'join', at: 1, ssid: 'Faint', tries: 1)]);
      expect(b.at, LiveAt.join);
      b.now += 18; // (three tries to join, at the edge of its reach)
      b.say([_st(on: 0, st: 'join', at: 1, ssid: 'Faint', tries: 3)]);
      b.now += 10;
      b.say([_st(on: 0, st: 'dhcp', at: 1, ssid: 'Faint')]);
      expect((b.at, f.missOf(_mac(1))), (LiveAt.address, NetMiss.none), reason: '29 s on, it is still at it');
      b.say([_net(1, 'Faint', rssi: -84, res: 'nodhcp', why: 'gave no address'), _st(on: 0, st: 'off')]);
      expect((b.at, f.live().res, f.asked(_mac(1))), (LiveAt.done, NetRes.nodhcp, false));
      b.now += 13;
      expect((b.at, f.missOf(_mac(1))), (LiveAt.off, NetMiss.none));
      expect(b.sent, hasLength(1), reason: 'nothing more was sent');
    });

    test('pressed again while its last result is still up: next, at once', () async {
      final b = _Bench(), f = b.f;
      b.say([_st(on: 0, st: 'off'), _cafe]);
      expect(b.at, LiveAt.done);
      b.now += 3;
      await f.checkNow(_mac(1), b.send);
      expect(b.at, LiveAt.next);
    });

    test('the C5 never got to it: not heard, said for a few seconds', () async {
      final b = _Bench(), f = b.f;
      b.say([_st(on: 0, st: 'off'), _cafe]);
      b.now += 60;
      await f.checkNow(_mac(1), b.send);
      b.now += 21;
      expect((f.asked(_mac(1)), f.missOf(_mac(1))), (true, NetMiss.none));
      b.now += 2;
      expect((f.asked(_mac(1)), f.missOf(_mac(1)), b.at), (false, NetMiss.notHeard, LiveAt.off));
      b.now += 8;
      expect(f.missOf(_mac(1)), NetMiss.none);
      expect(f.nets[_mac(1)]!.res, NetRes.inet, reason: 'what was found of it stands');
    });

    test('a fault of the C5\'s own ends the press; one told right after it may be from before', () async {
      final b = _Bench(), f = b.f;
      b.say([_st(st: 'fault', err: 'radio: 3007'), _net(1, 'Near', seen: 0)]);
      await f.checkNow(_mac(1), b.send);
      b.now += 1;
      b.say([_st(st: 'fault', err: 'radio: 3007')]);
      expect((b.at, f.missOf(_mac(1))), (LiveAt.next, NetMiss.none), reason: 'the C5 may not have had the press yet');
      b.say([_st(st: 'join', at: 1, ssid: 'Near', tries: 1)]);
      expect(b.at, LiveAt.join);
      b.now += 2;
      b.say([_st(st: 'fault', err: 'start: 12289')]);
      expect((b.at, f.asked(_mac(1)), f.missOf(_mac(1))), (LiveAt.fault, false, NetMiss.fault));
      // at once, and no other word after it: the press's own, said so once no other comes
      final c = _Bench();
      c.say([_st(on: 0, st: 'off'), _net(1, 'Near', seen: 0)]);
      await c.f.checkNow(_mac(1), c.send);
      c.now += 1;
      c.say([_st(on: 0, st: 'fault', err: 'mac: 3001')]);
      expect(c.f.missOf(_mac(1)), NetMiss.none);
      c.now += 3;
      expect((c.f.missOf(_mac(1)), c.f.asked(_mac(1))), (NetMiss.fault, false));
      c.now += 5;
      c.say([_st(on: 0, st: 'off')]);
      expect(c.at, LiveAt.off, reason: 'and not next again');
    });

    test('a mode has the C5: paused, the press over', () async {
      final b = _Bench(), f = b.f;
      b.say([_st(on: 0, st: 'off'), _net(1, 'Near', seen: 0)]);
      await f.checkNow(_mac(1), b.send);
      b.say([_st(on: 0, st: 'busy')]);
      expect((b.at, f.asked(_mac(1)), f.missOf(_mac(1)), f.missWho), (LiveAt.paused, false, NetMiss.paused, null));
      await f.checkNow(_mac(1), b.send);
      b.say([_st(on: 0, st: 'busy', who: 'talk')]);
      expect((f.missOf(_mac(1)), f.missWho), (NetMiss.paused, 'talk'));
      b.say([_st(on: 0, st: 'off')]);
      expect((f.who, f.missWho), (null, 'talk'), reason: 'let go since: why that press came to nothing all the same');
    });

    test('the link down: nothing was pressed', () async {
      final b = _Bench()..up = false, f = b.f;
      b.say([_st(on: 0, st: 'off'), _cafe]);
      b.now += 60;
      expect(await f.checkNow(_mac(1), b.send), isFalse);
      expect((f.asked(_mac(1)), b.at), (false, LiveAt.off));
      expect(await f.checkNow(_mac(1), (_) => throw StateError('the link went')), isFalse);
    });

    test('an access point not heard now: the loudest of its network that is; none heard, none to check', () {
      final b = _Bench(), f = b.f;
      b.say([_st(on: 0, st: 'off'), _net(1, 'Campus', res: 'inet', age: 300)]);
      final n = f.nets[_mac(1)]!;
      expect(f.toCheck(n), n, reason: 'a Recon that does not say which are heard: it is tried');
      b.say([_net(2, 'Campus', rssi: -70, seen: 0), _net(3, 'Campus', rssi: -60, seen: 0), _net(4, 'Other', rssi: -40, seen: 0)]);
      expect(f.toCheck(n)!.mac, _mac(3));
      b.say([_net(1, 'Campus', rssi: -85, res: 'inet', age: 300, seen: 0)]);
      expect(f.toCheck(n), n, reason: 'itself, while it is heard');
      b.now += 60;
      expect(f.toCheck(n), isNull);
    });
  });

  group('kept on the phone', () {
    test('back after a restart, with a later try that did not get on; one heard and no more is not kept', () async {
      final tmp = Directory.systemTemp.createTempSync('netfinder');
      addTearDown(() => tmp.deleteSync(recursive: true));
      final f = NetFinder(dir: tmp)
        ..line(_cafe)
        ..line(_hotel)
        ..line(_net(3, 'Library', res: 'inet', tries: 2, last: 'nodhcp', lastage: 5, why: 'gave no address', age: 600))
        ..line(_net(4, 'Plain', seen: 0))
        ..line(_net(5, 'Ferry', adv: 'portal', last: 'nojoin', lastage: 5, why: 'drove past it', how: 'h1j3A39', age: 600));
      await f.flush();
      expect(File('${tmp.path}/freedriver.json').existsSync(), isTrue);
      expect(File('${tmp.path}/freedriver.json.tmp').existsSync(), isFalse);
      final g = NetFinder(dir: tmp);
      await g.load();
      expect(g.nets.keys, unorderedEquals([_mac(1), _mac(2), _mac(3), _mac(5)]));
      expect((g.nets[_mac(2)]!.host, g.nets[_mac(1)]!.lat), ('login.hotel.example', 33.1201));
      for (final (i, steps) in [(1, 5), (2, 3), (3, 3), (5, 4)]) {
        expect(netHow(g.nets[_mac(i)]!), allOf(hasLength(steps), netHow(f.nets[_mac(i)]!)), reason: 'how each is known, as it was');
      }
      final l = g.nets[_mac(3)]!, was = f.nets[_mac(3)]!;
      expect((l.res, l.tries, l.miss, l.missWhy, l.missed, l.checked), (NetRes.inet, 2, NetRes.nodhcp, 'gave no address', was.missed, was.checked));
      expect(g.heardNow(l), isFalse, reason: 'heard is now\'s alone');
      // a new board's line for a network known from before keeps when it was first found
      final first = g.nets[_mac(1)]!.first;
      g.line(_cafe, ts: first + 100);
      expect(g.nets[_mac(1)]!.first, first);
      await g.flush();
    });

    test('none of it goes into the wardrive, so its WiGLE export stays as it was', () async {
      final w = Wardrive(persist: false);
      final c = Console();
      w.attachSide(c);
      for (final l in [_cafe, _hotel, _dead, _net(9, 'Plain', seen: 0), _st()]) {
        c.add(l);
      }
      await Future<void>.delayed(Duration.zero);
      expect(w.devices.values.where((d) => d.mac.toUpperCase().startsWith('AA:BB:CC:00:00:')), isEmpty);
      w.attachSide(null);
    });
  });

  test('the check is only ever switched on by hand: the link-up asks its state, never `net on` or `net one`', () {
    for (final mode in ['detector', 'foxhunter', 'pcap', 'skyspy', 'wardrive']) {
      final asks = ReconSync.asks(mode, ReconCtl());
      expect(asks, containsAllInOrder(['net', 'net list']), reason: mode);
      expect(asks.where((l) => l.startsWith('net on')), isEmpty, reason: mode);
      expect(ReconSync.asks(mode, ReconCtl(), recon: false).where((l) => l.startsWith('net')), isEmpty, reason: 'an OUI SPY has no C5 to check with');
    }
  });

  group('the page', () {
    Future<void> show(WidgetTester t, _Bench b, {Size size = const Size(412, 915), double scale = 1, FdLink? link}) async {
      _app();
      t.view.physicalSize = size * 2;
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      await t.pumpWidget(
        MediaQuery(
          data: MediaQueryData(size: size, textScaler: TextScaler.linear(scale)),
          child: _page(FreedriverView(key: ValueKey((b, size, scale, link)), finder: b.f, send: b.send, link: link)),
        ),
      );
      await t.pump(const Duration(milliseconds: 400)); // (the finder's batched word to its listeners)
    }

    Future<void> say(WidgetTester t, _Bench b, List<String> ls) async {
      b.say(ls);
      await t.pump(const Duration(milliseconds: 400));
    }

    Future<void> wait(WidgetTester t, _Bench b, int s) async {
      for (var i = 0; i < s; i++) {
        b.now += 1;
        await t.pump(const Duration(seconds: 1));
      }
    }

    String live(WidgetTester t) => [for (final x in t.widgetList<Text>(find.descendant(of: find.byKey(const ValueKey('fd-live')), matching: find.byType(Text)))) x.data].join(' / ');
    String why(WidgetTester t) => t.widget<Text>(find.byKey(const ValueKey('fd-why'))).data!;
    String word(WidgetTester t) => t.widget<Text>(find.byKey(const ValueKey('fd-word'))).textSpan!.toPlainText();
    List<String> how(WidgetTester t) => [for (final x in t.widgetList<Text>(find.descendant(of: find.byType(NetHow), matching: find.byType(Text)))) x.data!.replaceAll('\u00A0', ' ')];
    bool ready(WidgetTester t) => t.widget<Btn>(find.byKey(const ValueKey('fd-check'))).onTap != null;
    Switch check(WidgetTester t) => t.widget<Switch>(find.byKey(const ValueKey('fd-switch')));

    testWidgets('on a small phone with large text: the check, the counts and the list all fit, the list scrolling in its own box', (t) async {
      final b = _Bench()..say([_noJoin, _dead, _farInet, _hotel, _cafe, _st()]);
      b.now += 13;
      await show(t, b, size: const Size(360, 640), scale: 1.3);
      expect(t.takeException(), isNull, reason: 'nothing overflows');
      final list = find.byKey(const ValueKey('fd-list'));
      expect(t.getBottomLeft(list).dy, lessThanOrEqualTo(640), reason: 'the list inside the page');
      expect(t.getSize(list).height, greaterThan(200), reason: 'room for the networks');
      expect(find.text('Cafe Guest'), findsOneWidget, reason: 'the internet ones first, on view');
      expect(live(t), 'Looking / 3 open heard now.');
      expect(find.text('2 of 5 have internet.'), findsOneWidget);
    });

    testWidgets('the switch sends net on and net off, and the live part says the Recon\'s own word for the check', (t) async {
      final b = _Bench();
      await show(t, b);
      // no NETST yet: the Recon not heard from, the switch takes no taps
      expect((live(t), check(t).onChanged), ('Check open networks / It tries each open network and says if its internet really works.', null));
      await t.tap(find.byKey(const ValueKey('fd-switch')), warnIfMissed: false);
      await t.pump();
      expect(b.tapped, isEmpty, reason: 'nothing switched on before the Recon says what it has');
      await say(t, b, [_st(on: 0, st: 'off')]);
      expect(live(t), 'Check is off / Turn it on: it tries each open network and says if its internet really works.');
      await t.tap(find.byKey(const ValueKey('fd-switch')));
      await t.pump(const Duration(milliseconds: 400));
      expect(b.tapped, ['net on']);
      expect((live(t), check(t).value), ('Looking / 3 open heard now.', true));
      await say(t, b, [_st(st: 'join', at: 1, ssid: 'Cafe Guest', tries: 2)]);
      expect(live(t), 'Connecting to / Cafe Guest');
      expect([for (final s in ['TRY 2', 'ADDRESS', 'INTERNET']) find.text(s).evaluate().length], [1, 1, 2], reason: 'and the counts\' INTERNET');
      await say(t, b, [_st(st: 'dhcp', at: 1, ssid: 'Cafe Guest')]);
      expect(live(t), 'Connected to / Cafe Guest');
      await say(t, b, [_cafe, _st()]);
      expect(live(t), 'Internet works / Cafe Guest');
      await wait(t, b, 13);
      expect(live(t), 'Looking / 3 open heard now.');
      await t.tap(find.byKey(const ValueKey('fd-switch')));
      await t.pump(const Duration(milliseconds: 400));
      expect(b.tapped, ['net on', 'net off']);
    });

    testWidgets('the panel keeps its height from check to check, so the list under it stays where it is', (t) async {
      final b = _Bench()..say([_cafe, _hotel]);
      b.now += 60;
      await show(t, b);
      final tops = <double>{};
      for (final ls in [
        [_st()],
        [_st(st: 'join', at: 1, ssid: 'Cafe Guest', tries: 1)],
        [_st(st: 'http', at: 1, ssid: 'Cafe Guest')],
        [_cafe, _st()],
      ]) {
        await say(t, b, ls);
        tops.add(t.getTopLeft(find.byKey(const ValueKey('fd-list'))).dy);
      }
      await wait(t, b, 13);
      tops.add(t.getTopLeft(find.byKey(const ValueKey('fd-list'))).dy);
      expect(tops, hasLength(1));
    });

    testWidgets('the one network here is too weak for CHECK: it says so; a tap and CHECK NOW try it, and the sheet follows the check to its end', (t) async {
      final b = _Bench()..say([_net(1, 'Faint', rssi: -93, seen: 0), _st(open: 1)]);
      await show(t, b);
      expect(live(t), 'Looking / 1 open, too weak to try.');
      expect(find.text('Tap it, then Check now.'), findsOneWidget);
      expect((find.text('NOT CHECKED').evaluate().length, find.text('Too weak to check: tap it, then Check now').evaluate().length), (1, 1));
      await t.tap(find.text('Faint'));
      await _frames(t);
      expect((word(t), ready(t)), ('Too weak to check  ·  heard now', true));
      expect(b.tapped, isEmpty);
      await t.tap(find.byKey(const ValueKey('fd-check')));
      await t.pump(const Duration(milliseconds: 400));
      expect(b.tapped, ['net one aa:bb:cc:00:00:01'], reason: 'that one alone');
      expect((word(t), ready(t)), ('Next', false));
      await say(t, b, [_st(st: 'join', at: 1, ssid: 'Faint', tries: 3)]);
      expect(word(t), 'Checking now');
      expect(find.descendant(of: find.byType(OpenNetSheet), matching: find.text('TRY 3')), findsOneWidget);
      expect(how(t), isEmpty, reason: 'nothing known yet');
      await say(t, b, [_net(1, 'Faint', rssi: -84, res: 'nojoin', why: 'did not answer (2)', tries: 3, how: 'h1J2', seen: 0), _st()]);
      expect((word(t), ready(t)), ('Did not connect  ·  just now', true), reason: 'the sheet is still there, with what came of it');
      expect(how(t), ['HOW IT KNOWS', 'Heard again in 0.1 s', 'It did not answer the join (2), 3 tries: no connection']);
      expect(find.descendant(of: find.byType(OpenNetSheet), matching: find.bySemanticsLabel('Connect: failed')), findsOneWidget);
      expect(b.tapped, hasLength(1));
      Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
      await _frames(t);
    });

    testWidgets('a tap on a network: all that is known of it; on the live part, the one it names', (t) async {
      final b = _Bench()..say([_hotel, _st(on: 0, st: 'off')]);
      b.now += 300;
      await show(t, b);
      await t.tap(find.text('Hotel Lobby'));
      await _frames(t);
      final sheet = find.byType(OpenNetSheet);
      for (final s in ['Paid public, sign in first', '-55 dBm, channel 44', '5 min ago', 'No GPS fix when heard: not on the map', _mac(2)]) {
        expect(find.descendant(of: sheet, matching: find.text(s)), findsOneWidget, reason: s);
      }
      expect(word(t), 'Sign-in page  ·  5 min ago');
      // how that is known: from a Recon with older firmware, as much as it said
      expect(how(t), ['HOW IT KNOWS', '1.8 s', 'Joined', 'Got an address', 'The test page led to login.hotel.example instead: a sign-in page']);
      Navigator.of(t.element(sheet)).pop();
      await _frames(t);
      await say(t, b, [_st(st: 'join', at: 2, ssid: 'Hotel Lobby')]);
      await t.tap(find.descendant(of: find.byKey(const ValueKey('fd-live')), matching: find.text('Hotel Lobby')));
      await _frames(t);
      expect((find.byType(OpenNetSheet).evaluate().length, word(t)), (1, 'Checking now'));
      Navigator.of(t.element(sheet)).pop();
      await _frames(t);
      expect(b.tapped, isEmpty, reason: 'looked at, nothing pressed');
    });

    testWidgets('how it knows that a network has internet, or that it has not: each step of its check, the last what decided it', (t) async {
      final b = _Bench();
      for (final (i, (res, line, came, steps)) in <(String, String, String, List<String>)>[
        (
          'Internet works',
          _net(1, 'Net 0', res: 'inet', ms: 890, tries: 1, how: 'h1j3a2d1o2d1o2'),
          'yyyyy',
          ['0.9 s', 'Heard again in 0.1 s', 'Joined in 0.3 s', 'Got an address in 0.2 s', 'DNS found the test page in 0.1 s', 'The test page and Google\'s check both loaded in 0.2 s: internet'],
        ),
        (
          'Sign-in page',
          _net(2, 'Net 1', res: 'portal', host: 'portal.example.net', how: 'h1j3a2d0r3d0r2'),
          'yyyy?',
          ['Heard again in 0.1 s', 'Joined in 0.3 s', 'Got an address in 0.2 s', 'DNS found the test page at once', 'Sent to portal.example.net instead after 0.3 s, for Google\'s check too: a sign-in page'],
        ),
        (
          'Sign-in page',
          _net(3, 'Net 2', res: 'portal', host: 'login.example', how: 'h1j3a2d0S503d0o3d0r3'),
          'yyyyny?',
          [
            'Heard again in 0.1 s',
            'Joined in 0.3 s',
            'Got an address in 0.2 s',
            'DNS found the test page at once',
            'The test page came back as an error (503)',
            'Google\'s check said yes in 0.3 s',
            'The second test page was sent to login.example instead after 0.3 s: a sign-in page',
          ],
        ),
        (
          'No internet',
          _net(4, 'Net 3', res: 'nouplink', why: 'DNS does not answer', how: 'h1j3a2N30N30'),
          'yyynn',
          ['Heard again in 0.1 s', 'Joined in 0.3 s', 'Got an address in 0.2 s', 'DNS did not answer in 3.0 s', 'DNS did not answer for Google\'s check either, in 3.0 s: no internet behind it'],
        ),
        (
          'No address given',
          _net(5, 'Net 4', res: 'nodhcp', why: 'gave no address', how: 'h1j3A90'),
          'yyn',
          ['Heard again in 0.1 s', 'Joined in 0.3 s', 'No address given in 9.0 s: it lets you on but gives no connection'],
        ),
        ('Did not connect', _net(6, 'Net 5', res: 'nojoin', why: 'join refused (203)', tries: 3, how: 'h1J203'), 'yn', ['Heard again in 0.1 s', 'It refused the join (203), 3 tries: no connection']),
        ('Internet works', _net(7, 'Net 6', res: 'inet', ms: 1900), 'yyy', ['1.9 s', 'Joined', 'Got an address', 'The test page came back as it should: internet']), // (older firmware)
        (
          'Internet for sure', // (CHECK NOW)
          _net(8, 'Net 7', res: 'inet', ms: 1190, tries: 1, how: 'h1j3a2d1o2d1o2s3'),
          'yyyyyy',
          [
            '1.2 s',
            'Heard again in 0.1 s',
            'Joined in 0.3 s',
            'Got an address in 0.2 s',
            'DNS found the test page in 0.1 s',
            'The test page and Google\'s check both loaded in 0.2 s',
            'Secure connection in 0.3 s, the server proved who it is: internet for sure',
          ],
        ),
      ].indexed) {
        b.say([line, _st(on: 0, st: 'off')]);
        b.now += 60;
        await show(t, b);
        final list = find.descendant(of: find.byKey(const ValueKey('fd-list')), matching: find.byType(Scrollable));
        t.state<ScrollableState>(list).position.jumpTo(0);
        await t.pump();
        await t.scrollUntilVisible(find.text('Net $i'), 150, scrollable: list);
        await t.pump(const Duration(milliseconds: 400));
        await t.tap(find.text('Net $i'));
        await _frames(t);
        expect(word(t), '$res  ·  1 min ago', reason: 'Net $i');
        expect(how(t), ['HOW IT KNOWS', ...steps], reason: 'Net $i');
        final rows = find.descendant(of: find.byType(NetHow), matching: find.byType(Icon));
        expect([for (final x in t.widgetList<Icon>(rows)) const {'Done': 'y', 'Failed': 'n', 'Sign-in page': '?'}[x.semanticLabel]].join(), came, reason: 'Net $i: how each came out');
        final bold = [for (final x in t.widgetList<Text>(find.descendant(of: find.byType(NetHow), matching: find.byType(Text)))) if (x.style!.fontWeight == FontWeight.w600 && x.style!.fontSize == 13.5) x.data!.replaceAll('\u00A0', ' ')];
        expect(bold, [steps.last], reason: 'Net $i: what decided it stands out');
        _whole(t, 'Net $i');
        Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
        await _frames(t);
      }
      expect(b.tapped, isEmpty);
    });

    testWidgets('while a network is checked again the steps under it are of the check before, and say so; after one cut short too', (t) async {
      final b = _Bench()..say([_net(1, 'Harbor', res: 'portal', host: 'login.example', how: 'h1j3a2d0r3d0r2', seen: 0), _net(2, 'Ferry', seen: 0), _st()]);
      b.now += 900;
      b.say([_net(1, 'Harbor', res: 'portal', host: 'login.example', how: 'h1j3a2d0r3d0r2', age: 900, seen: 0), _net(2, 'Ferry', seen: 0)]);
      for (final small in [false, true]) {
        final found = 'Sent to login.example instead after 0.3 s${small ? '' : ', for Google\'s check too'}: a sign-in page';
        await show(t, b, size: small ? const Size(360, 640) : const Size(412, 915), scale: small ? 1.3 : 1);
        await t.tap(find.text('Harbor').last);
        await _frames(t);
        final bar = find.descendant(of: find.byType(OpenNetSheet), matching: find.byType(NetSteps));
        expect((how(t).first, how(t).last), ('HOW IT KNOWS', found));
        expect(bar, small ? findsNothing : findsOneWidget, reason: 'where room is short the steps alone');
        await say(t, b, [_st(st: 'join', at: 1, ssid: 'Harbor', tries: 1)]);
        expect(word(t), 'Checking now');
        expect(bar, findsOneWidget, reason: 'how far it is');
        expect(how(t), small ? isEmpty : allOf(contains('SIGN-IN PAGE, 15 MIN AGO'), contains(found)));
        await say(t, b, [_net(1, 'Harbor', res: 'portal', host: 'login.example', how: 'h1j3a2d0r3d0r2', last: 'nojoin', lastage: 0, why: 'drove past it', age: 902 + (small ? 60 : 0), seen: 0), _st()]);
        expect(word(t), 'Drove past it  ·  just now');
        expect((how(t).first, how(t).last), ('SIGN-IN PAGE, 15 MIN AGO', found), reason: 'what was found before stands');
        Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
        await _frames(t);
        await wait(t, b, 13);
      }
      // one never checked before: nothing of it while it is tried for the first time, then how far that got
      b.say([_net(2, 'Ferry', seen: 0), _st(st: 'dhcp', at: 2, ssid: 'Ferry')]);
      await show(t, b);
      await t.tap(find.text('Ferry').last);
      await _frames(t);
      expect(word(t), 'Checking now');
      expect(how(t), isEmpty);
      await say(t, b, [_net(2, 'Ferry', last: 'nojoin', lastage: 0, why: 'no answer in time', how: 'h1j3A39', seen: 0), _st()]);
      expect(word(t), 'Ran out of time  ·  just now');
      expect(how(t), ['LAST TRY, JUST NOW', 'Heard again in 0.1 s', 'Joined in 0.3 s', 'No address given in 3.9 s', 'Ran out of time: nothing learned']);
      Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
      await _frames(t);
    });

    testWidgets('for sure only while the check that proved it is the last one', (t) async {
      const proved = 'h1j3a2d0o2d0o2s3', sure = 'Secure connection in 0.3 s, the server proved who it is: internet for sure';
      final b = _Bench()..say([_net(1, 'Harbor', res: 'inet', how: proved, seen: 0), _st()]);
      b.now += 120;
      b.say([_net(1, 'Harbor', res: 'inet', how: proved, age: 120, seen: 0)]);
      await show(t, b);
      await t.tap(find.text('Harbor').last);
      await _frames(t);
      expect((word(t), how(t).first, how(t).last), ('Internet for sure  ·  2 min ago', 'HOW IT KNOWS', sure));
      await say(t, b, [_st(st: 'join', at: 1, ssid: 'Harbor', tries: 1)]);
      expect(word(t), 'Checking now');
      await say(t, b, [_net(1, 'Harbor', res: 'inet', how: proved, last: 'nojoin', lastage: 0, why: 'drove past it', age: 122, seen: 0), _st()]);
      expect((word(t), how(t).first, how(t).last), ('Drove past it  ·  just now', 'INTERNET WORKS, 2 MIN AGO', sure), reason: 'what was found before stands');
      await wait(t, b, 13);
      expect(word(t), 'Internet for sure  ·  2 min ago');
      await say(t, b, [_st(st: 'http', at: 1, ssid: 'Harbor')]);
      await say(t, b, [_net(1, 'Harbor', res: 'inet', how: 'h1j3a2d0o2d0o2', seen: 0), _st()]);
      expect((word(t), how(t).first), ('Internet works  ·  just now', 'HOW IT KNOWS'), reason: 'on the way: no server asked');
      await wait(t, b, 60);
      await say(t, b, [_st(st: 'http', at: 1, ssid: 'Harbor')]);
      await say(t, b, [_net(1, 'Harbor', res: 'inet', how: 'h1j3a2d0o2d0o2K2s2', seen: 0), _st()]);
      expect((word(t), how(t).first), ('Internet for sure  ·  just now', 'HOW IT KNOWS'), reason: 'by the second server');
      Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
      await _frames(t);
    });

    testWidgets('CHECK NOW that came to nothing says why, in red only for the C5\'s own fault', (t) async {
      final b = _Bench()..say([_hotel, _st(on: 0, st: 'off')]);
      b.now += 300;
      await show(t, b);
      await t.tap(find.text('Hotel Lobby'));
      await _frames(t);
      expect(why(t), 'A new random name and address, never a sign-in.');
      Color? ink() => t.widget<Text>(find.byKey(const ValueKey('fd-why'))).style!.color;
      await t.tap(find.byKey(const ValueKey('fd-check')));
      await wait(t, b, 23);
      expect((why(t), ready(t)), ('Not heard: it may be out of range.', true));
      expect(ink(), isNot(C.red));
      await t.tap(find.byKey(const ValueKey('fd-check')));
      await wait(t, b, 2);
      await say(t, b, [_st(on: 0, st: 'fault', err: 'radio: 3007')]);
      expect((why(t), ink(), ready(t)), ('C5 fault: its Wi-Fi failed (radio: 3007). Press Check now again.', C.red, true));
      for (final (st, s) in [
        ('busy', 'Paused. A mode is using the C5.'),
        ('noc5', 'C5 busy: FPV, the SDR or an update is using it.'),
        ('silent', 'C5 silent. It does not answer. If it stays so, restart the Recon.'),
      ]) {
        await say(t, b, [_st(on: 0, st: st)]);
        expect((why(t), ready(t)), (s, false), reason: st);
      }
      await say(t, b, [_st(on: 0, st: 'noc5', who: 'fpv')]);
      expect((why(t), ready(t)), ('C5 busy: FPV has the C5.', false));
      // the press a module put an end to: which one, for a moment after it let go too
      await say(t, b, [_st(on: 0, st: 'off')]);
      await t.tap(find.byKey(const ValueKey('fd-check')));
      await wait(t, b, 1);
      await say(t, b, [_st(on: 0, st: 'busy', who: 'talkapp')]);
      expect((why(t), ready(t)), ('Paused. TALK in the app has the C5.', false));
      await say(t, b, [_st(on: 0, st: 'off')]);
      expect((why(t), ready(t)), ('Paused. TALK in the app has the C5.', true));
      // a Recon that says which networks it hears: this one is not there now
      await say(t, b, [_st(on: 0, st: 'off'), _net(9, 'Other', seen: 0)]);
      await wait(t, b, 9);
      expect((why(t), ready(t)), ('Not heard now: it has to be in range.', false));
      Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
      await _frames(t);
    });

    testWidgets('a tap on a count shows those alone', (t) async {
      final b = _Bench()..say([_noJoin, _dead, _farInet, _hotel, _cafe, _st()]);
      b.now += 60;
      await show(t, b, size: const Size(412, 2000)); // (a list builds the cards that are on view)
      List<String> names() => [for (final r in t.widgetList<OpenNetCard>(find.byType(OpenNetCard))) r.w.by.ssid];
      expect(names(), hasLength(5));
      for (final (i, want) in [(1, {'Cafe Guest', 'Library'}), (2, {'Hotel Lobby'}), (3, {'Old Router', 'Grumpy'}), (0, {'Cafe Guest', 'Library', 'Hotel Lobby', 'Old Router', 'Grumpy'})]) {
        await t.tap(find.byKey(ValueKey('fd-show-$i')));
        await t.pump(const Duration(milliseconds: 400));
        expect(names().toSet(), want);
      }
    });

    testWidgets('while it is on view the C5 listens, CHECK left off; covered or closed, it is asked no more', (t) async {
      final b = _Bench(), sent = b.sent;
      await show(t, b);
      expect(sent, ['net'], reason: 'its state first');
      expect(find.textContaining('has no FREEDRIVER yet'), findsNothing, reason: 'no verdict before it had time to answer');
      await wait(t, b, 11);
      expect(sent, ['net', 'net'], reason: 'asked again all the same');
      sent.clear();
      await say(t, b, [_st(on: 0, st: 'off')]);
      expect(sent, ['net look 30'], reason: 'at once, as it answers');
      await wait(t, b, 45);
      expect(sent, ['net look 30', 'net look 30', 'net look 30'], reason: 'again before the 30 s are over');
      // another page over it: nothing asked; back on view, asked again
      final nav = Navigator.of(t.element(find.byType(FreedriverView)));
      nav.push(MaterialPageRoute<void>(builder: (_) => const Scaffold()));
      await _frames(t);
      sent.clear();
      await wait(t, b, 60);
      expect(sent, isEmpty, reason: 'out of sight');
      nav.pop();
      await _frames(t);
      await wait(t, b, 2);
      expect(sent, ['net look 30']);
      // a network's sheet over it, and over the map alone: the same ask, not twice
      sent.clear();
      await say(t, b, [_cafe]);
      await t.tap(find.text('Cafe Guest').last);
      await _frames(t);
      await wait(t, b, 40);
      expect(sent, ['net look 30', 'net look 30']);
      Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
      await _frames(t);
      sent.clear();
      await t.pumpWidget(const SizedBox());
      await wait(t, b, 60);
      expect(sent, isEmpty, reason: 'closed');
    });

    testWidgets('a Recon from before FREEDRIVER, or its C5: which to update, the way there, and nothing to switch', (t) async {
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      final b = _Bench()..say([_hotel]); // known from another drive
      b.now += 600;
      await show(t, b);
      await wait(t, b, 6);
      expect(live(t), 'Update the Recon / Its firmware has no FREEDRIVER yet.', reason: 'a Recon without it never answers');
      expect(check(t).onChanged, isNull, reason: 'greyed');
      await say(t, b, [_st(on: 0, st: 'old')]);
      expect(live(t), 'Update the C5 / Its firmware has no FREEDRIVER yet.');
      expect(check(t).onChanged, isNull);
      await wait(t, b, 60);
      expect(live(t), 'Update the C5 / Its firmware has no FREEDRIVER yet.', reason: 'a minute on, the same');
      expect(b.tapped, isEmpty);
      // the networks known from before are still there to look at; nothing can check one
      await t.tap(find.text('Hotel Lobby'));
      await _frames(t);
      expect(why(t), 'Update the C5: its firmware has no FREEDRIVER yet.');
      expect(find.byKey(const ValueKey('fd-check')), findsNothing);
      final button = find.descendant(of: find.byType(OpenNetSheet), matching: find.byKey(const ValueKey('fd-firmware')));
      await t.tap(button);
      await _frames(t);
      expect((find.byType(FirmwareView).evaluate().length, find.byType(OpenNetSheet).evaluate().length), (1, 0));
      Navigator.of(t.element(find.byType(FirmwareView))).pop();
      await _frames(t);
      await t.tap(find.byKey(const ValueKey('fd-firmware')));
      await _frames(t);
      expect(find.byType(FirmwareView), findsOneWidget);
      Navigator.of(t.element(find.byType(FirmwareView))).pop();
      await _frames(t);
      // the C5 updated: the Recon says so, and the switch is live
      await say(t, b, [_st(on: 0, st: 'off')]);
      await t.tap(find.byKey(const ValueKey('fd-switch')));
      await t.pump(const Duration(milliseconds: 400));
      expect(b.tapped, ['net on']);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 2));
    });

    testWidgets('just linked, a Recon is not called old for an answer still on its way', (t) async {
      final b = _Bench();
      b.f.attach(Console());
      await show(t, b);
      await wait(t, b, 12);
      expect((b.f.settled, find.textContaining('has no FREEDRIVER yet').evaluate().length), (false, 0));
      await wait(t, b, 4);
      expect(live(t), startsWith('Update the Recon'));
      b.f.attach(null);
    });

    testWidgets('an OUI SPY, or no board: said plainly, nothing to press, nothing asked; what was found is still there', (t) async {
      final b = _Bench()..say([_cafe]);
      b.now += 600;
      for (final (link, big, line) in [
        (FdLink.ouispy, 'Needs a Recon / An OUI SPY has no C5 to check networks with.', 'An OUI SPY has no C5 to check it with.'),
        (FdLink.none, startsWith('No Recon connected / Connect one over '), 'Connect a Recon to check it.'),
      ]) {
        await show(t, b, link: link);
        await wait(t, b, 12);
        expect(live(t), big);
        expect((check(t).value, check(t).onChanged), (false, null));
        await t.tap(find.text('Cafe Guest'));
        await _frames(t);
        expect((why(t), ready(t)), (line, false));
        Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
        await _frames(t);
      }
      expect(b.sent, isEmpty);
    });

    test('no state of the check is a wait: none says asking the Recon, starting, or waiting for the C5', () {
      final b = _Bench(), f = b.f;
      final all = [for (final l in FdLink.values) freedriverState(f, l)];
      for (final st in ['off', 'listen', 'idle', 'join', 'dhcp', 'dns', 'http', 'busy', 'mac', 'fault', 'silent', 'old', 'noc5', 'new one']) {
        for (final on in [0, 1]) {
          f.line(_st(on: on, st: st, at: 1, ssid: 'Cafe Guest'));
          all.add(freedriverState(f, FdLink.recon));
          for (final who in st == 'busy' || st == 'noc5' ? ['', 'talk', 'update'] : const <String>[]) {
            f.line(_st(on: on, st: st, who: who));
            all.add(freedriverState(f, FdLink.recon));
          }
        }
      }
      for (final s in all) {
        expect(s, isNot(matches(RegExp(r'asking|starting|wait|\.\.', caseSensitive: false))));
      }
      expect(all, containsAll(['Connecting to Cafe Guest.', 'Connected to Cafe Guest.', 'Paused. A mode is using the C5.', 'Paused. TALK has the C5. The checks go on when it is done.']));
    });

    testWidgets('an ask sent as the link goes is lost in silence', (t) async {
      _app();
      final b = _Bench()..say([_st(on: 0, st: 'off')]);
      var asked = 0;
      await t.pumpWidget(_page(FreedriverView(finder: b.f, send: (l) async {
        asked++;
        throw StateError('the link went');
      })));
      await wait(t, b, 45);
      expect(asked, 3);
      expect(t.takeException(), isNull);
    });

    testWidgets('the Board\'s row and the wardrive settings\' button: greyed for an OUI SPY, never hidden', (t) async {
      _app();
      addTearDown(Board.I.reset);
      addTearDown(() => C5Gate.I.value = true);
      Future<void> board(String kind) async {
        await t.pumpWidget(const SizedBox());
        Board.I.reset();
        Board.I.feed('TLM {"v":1,"id":"A1B2C3","role":"solo","mesh":0,"ch":1,"rate":"off","kind":"$kind","app":"detector","mstate":"off","nodes":[]}');
        await t.pumpWidget(_page(const BoardBody()));
        await t.pump(const Duration(milliseconds: 400));
        await t.scrollUntilVisible(find.byKey(const ValueKey('board-freedriver')), 200, scrollable: find.byType(Scrollable).first);
        await t.pump(const Duration(milliseconds: 400));
      }

      final row = find.byKey(const ValueKey('board-freedriver'));
      await board('reconblue');
      expect(t.widget<Tile>(row).off, isFalse);
      expect(find.descendant(of: row, matching: find.text(freedriverText)), findsOneWidget);
      await board('ouispyblue');
      expect(Board.I.ouiSpy, isTrue);
      expect(t.widget<Tile>(row).off, isTrue);
      expect(find.descendant(of: row, matching: find.text('Needs a Recon. An OUI SPY has no C5 to check networks with.')), findsOneWidget);

      for (final c5 in [true, false]) {
        C5Gate.I.value = c5;
        await t.pumpWidget(_page(Builder(builder: (context) => TextButton(onPressed: () => wdRecordingSettings(context), child: const Text('gear')))));
        await t.tap(find.text('gear'));
        await _frames(t);
        final b = t.widget<Btn>(find.byKey(const ValueKey('wd-freedriver')));
        expect((b.onTap != null, b.color), (c5, C.accent), reason: 'the theme\'s colour');
        expect(find.text(c5 ? freedriverText : 'Needs a Recon: an OUI SPY has no C5 to check networks with.'), findsOneWidget);
        Navigator.of(t.element(find.byKey(const ValueKey('wd-freedriver')))).pop();
        await _frames(t);
      }
    });

    testWidgets('its mark is the car wherever it is named: the page\'s title, the Board\'s section, the map\'s button', (t) async {
      await t.runAsync(_fonts);
      final car = find.byWidgetPredicate((w) => w is Image && w.image is AssetImage && (w.image as AssetImage).assetName == artFor('freedriver'));
      _app();
      Board.I.feed('TLM {"v":1,"id":"A1B2C3","role":"solo","mesh":0,"ch":1,"rate":"off","kind":"reconblue","app":"detector","mstate":"off","nodes":[]}');
      addTearDown(Board.I.reset);
      for (final (name, size, scale) in [('small', const Size(360, 640), 1.3), ('phone', const Size(412, 915), 1.0)]) {
        t.view.physicalSize = size * 2;
        t.view.devicePixelRatio = 2;
        addTearDown(t.view.reset);
        Widget scaled(Widget w) => MediaQuery(data: MediaQueryData(size: size, textScaler: TextScaler.linear(scale)), child: w);
        // the page as it is opened, with the app's header over it
        await t.pumpWidget(scaled(_page(freedriverPage())));
        await t.pump(const Duration(milliseconds: 400));
        _whole(t, name);
        expect(find.text('FREEDRIVER'), findsOneWidget);
        expect(car, findsAtLeastNWidgets(1), reason: '$name: beside the title');
        expect(t.getBottomLeft(find.textContaining('It never signs in')).dy, lessThanOrEqualTo(size.height), reason: '$name: what it does is all on view, nothing to scroll');
        await _snap(t, 'page-$name');
        // the Board's section: its head wears it
        await t.pumpWidget(scaled(_page(const BoardBody())));
        await t.pump(const Duration(milliseconds: 400));
        await t.scrollUntilVisible(find.byKey(const ValueKey('board-freedriver')), 200, scrollable: find.byType(Scrollable).first);
        await t.pump(const Duration(milliseconds: 400));
        expect(t.takeException(), isNull, reason: name);
        expect(find.text('FREEDRIVER'), findsOneWidget);
        expect(find.descendant(of: find.ancestor(of: find.text('FREEDRIVER'), matching: find.byType(SectionHead)), matching: car), findsOneWidget, reason: '$name: on the section\'s head');
        await _snap(t, 'board-$name');
        // the map's button, beside two others, as tall as they are
        await t.pumpWidget(
          scaled(
            _page(
              Align(
                alignment: Alignment.topCenter,
                child: Row(
                  children: [
                    Expanded(child: mapChip('Nodes', Ph.graph, false, () {}, n: 12)),
                    Expanded(child: mapChip('FREEDRIVER', Ph.wifiHigh, true, () {}, n: 12, art: artFor('freedriver'))),
                    Expanded(child: mapChip('Track all', Ph.path, true, () {}, n: 12)),
                  ],
                ),
              ),
            ),
          ),
        );
        await t.pump(const Duration(milliseconds: 400));
        expect(t.takeException(), isNull, reason: name);
        expect(car, findsOneWidget);
        final chips = [for (final l in ['NODES', 'FREEDRIVER', 'TRACK ALL']) t.getSize(find.ancestor(of: find.text(l), matching: find.byType(InkWell)).first).height];
        expect(chips.toSet(), hasLength(1), reason: '$name: one height, the car no taller than an icon');
        await _snap(t, 'chip-$name');
        await t.pumpWidget(const SizedBox());
      }
    });

    testWidgets('as it looks: on phones and a desktop window, in the app\'s own fonts, nothing is cut short', (t) async {
      await t.runAsync(_fonts);
      // where we are, for how far off each is: the wardrive's place
      Wardrive.I.fix = const WdFix(33.12, -112.64, 6);
      Wardrive.I.fixTs = DateTime.now().millisecondsSinceEpoch / 1000;
      addTearDown(() => Wardrive.I.fix = null);
      const harbor = 'The Harbor Master Guest WiFi 32c';
      final b = _Bench();
      b.say([_net(5, 'Library', ch: 36, rssi: -60, res: 'inet', ms: 1900, lat: 33.123, lon: -112.64), _net(10, 'Bus Station Free', res: 'nouplink', rssi: -77, why: 'DNS does not answer', ms: 7930, tries: 1, how: 'h1j4a14N30N30', lat: 33.126, lon: -112.642)]);
      b.now += 1500;
      b.say([_dead, _net(8, 'Attic', rssi: -79, res: 'nodhcp', why: 'gave no address')]);
      b.now += 600;
      b.say([
        _net(9, harbor, ch: 161, rssi: -74, res: 'portal', adv: 'portal', ant: 'free public', host: 'captive-portal.login.harbormaster.marina.example.com', dh: true, ms: 6120, tries: 1, how: 'h1j11a39l1r8l1r9', lat: 33.1206, lon: -112.6403, seen: 0),
        _net(15, 'Station Free', ch: 1, rssi: -68, res: 'portal', host: 'login.example', ms: 1620, tries: 1, how: 'h1j3a2d0S503d0o3d0r3', lat: 33.1208, lon: -112.6402, seen: 0),
        _net(16, 'Station Cafe', ch: 1, rssi: -69, res: 'portal', host: 'login.example', ms: 980, tries: 1, how: 'h1j3a2d0r2d0o2', lat: 33.1208, lon: -112.6402, seen: 0),
        _net(17, 'Trailhead Box', ch: 1, rssi: -70, res: 'portal', dh: true, why: 'sent no page', ms: 980, tries: 1, how: 'h1j3a2d0R1d0o2l0o2', lat: 33.1208, lon: -112.6402, seen: 0),
        _noJoin,
        _net(12, 'Campus', rssi: -66, adv: 'unsure', ant: 'guest', seen: 1),
        _net(13, 'Campus', rssi: -71, seen: 2),
        _net(14, 'Back Office', rssi: -92, seen: 3),
        _hotel,
        _cafe,
        _st(open: 6),
      ]);
      b.now += 14;
      b.say([for (final (i, s, r) in [(1, 'Cafe Guest', -61), (12, 'Campus', -66), (13, 'Campus', -71), (14, 'Back Office', -92)]) _net(i, s, rssi: r, res: i == 1 ? 'inet' : '', ms: 2310, adv: i == 12 ? 'unsure' : '', lat: i == 1 ? 33.1201 : null, lon: i == 1 ? -112.6401 : null, age: i == 1 ? 14 : 0, seen: 0)]);
      const small = ('small', Size(360, 640), 1.3), phone = ('phone', Size(412, 915), 1.0), side = ('side', Size(915, 412), 1.0), desktop = ('desktop', Size(1200, 800), 1.0);
      Future<void> page((String, Size, double) on, String what, _Bench b, {FdLink? link}) async {
        final (name, size, scale) = on;
        _app();
        if (link != FdLink.none) App.I.m.conn('ble')..device = link == FdLink.ouispy ? 'ouispy' : 'recon'..link = Link.up;
        t.view.physicalSize = size * 2;
        t.view.devicePixelRatio = 2;
        addTearDown(t.view.reset);
        await t.pumpWidget(
          MediaQuery(
            data: MediaQueryData(size: size, textScaler: TextScaler.linear(scale)),
            child: _page(freedriverPage(body: FreedriverView(key: UniqueKey(), finder: b.f, send: b.send, link: link))),
          ),
        );
        await t.pump(const Duration(milliseconds: 400));
        _whole(t, '$name, $what');
        await _snap(t, '$name-$what');
      }

      Future<void> sheet(String name, OpenNet n, {_Bench? of}) async {
        showOpenNet(t.element(find.byType(FreedriverView)), n, finder: (of ?? b).f, send: (of ?? b).send);
        await _frames(t);
        _whole(t, name);
        final over = t.state<ScrollableState>(find.descendant(of: find.byType(OpenNetSheet), matching: find.byType(Scrollable))).position.maxScrollExtent;
        expect(over, 0, reason: '$name: all of it on view');
        await _snap(t, name);
        Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
        await _frames(t);
      }

      // pressed, so a server was to prove who it is: every way that ends, the longest of each too
      final pressed = _Bench();
      final ways = <(String, String, String?, String)>[
        ('sure', 'inet', null, 'h1j3a2d0o2d0o2s3'),
        ('sure-by-google', 'inet', null, 'h1j3a2d0o2d0o2K2s2'),
        ('sure-the-longest', 'inet', null, 'h1j14a12d0S503d0o3d1o4K2s2'),
        ('not-proven', 'inet', null, 'h1j3a2d0o2d0o2M0M0'),
        ('plain-pages', 'nouplink', 'only plain pages', 'h1j3a2d0o2d0o2L30L30'),
        ('plain-pages-each-its-way', 'nouplink', 'only plain pages', 'h1j3a2d0o2d0o2K2L30'),
        ('plain-pages-the-longest', 'nouplink', 'only plain pages', 'h1j14a12d0S503d0o3d1o4K2L30'),
        ('false', 'nouplink', 'false certificate', 'h1j3a2d0o2d0o2I2I2'),
        ('false-and-silent', 'nouplink', 'false certificate', 'h1j3a2d0o2d0o2I2K2'),
        ('false-the-longest', 'nouplink', 'false certificate', 'h1j14a12d0S503d0o3d1o4I2L30D8'),
      ];
      pressed.say([
        for (final (i, (_, res, why, how)) in ways.indexed)
          _net(20 + i, 'Boat House Guest $i', ch: 1, rssi: -68, res: res, why: why, ms: 1620, tries: 1, how: how, lat: 33.1208, lon: -112.6402, seen: 0),
        _st(open: ways.length),
      ]);

      for (final on in [small, phone, side, desktop]) {
        await page(on, 'looking', b);
        for (final (i, (what, _, _, _)) in ways.indexed) {
          await sheet('${on.$1}-sheet-pressed-$what', pressed.f.nets[_mac(20 + i)]!, of: pressed);
        }
        // how each is known is in it: by the two pages at once, with a long name and host, by all three, by the one that
        // Google's does not bear out, by the DNS after all three, by none
        await sheet('${on.$1}-sheet-internet', b.f.nets[_mac(1)]!);
        await sheet('${on.$1}-sheet-sign-in', b.f.nets[_mac(9)]!);
        await sheet('${on.$1}-sheet-double-check', b.f.nets[_mac(15)]!);
        await sheet('${on.$1}-sheet-lets-google', b.f.nets[_mac(16)]!);
        await sheet('${on.$1}-sheet-answers-itself', b.f.nets[_mac(17)]!);
        await sheet('${on.$1}-sheet-no-internet', b.f.nets[_mac(10)]!);
      }
      b.say([_st(st: 'join', at: 12, ssid: 'Campus', tries: 2, open: 6)]);
      for (final on in [small, phone, desktop]) {
        await page(on, 'connecting', b);
      }
      await sheet('desktop-sheet-checking', b.f.nets[_mac(12)]!);
      b.say([_st(st: 'http', at: 12, ssid: 'Campus', open: 6)]);
      await page(phone, 'connected', b);
      addTearDown(() => applyReconTheme(0));
      for (final i in [3, 4]) {
        applyReconTheme(i);
        await page(phone, 'theme-$i', b);
      }
      applyReconTheme(0);
      b.say([_net(12, 'Campus', rssi: -66, res: 'portal', ant: 'guest', host: 'welcome.campus.example', ms: 3100, seen: 0), _st(open: 6)]);
      await page(phone, 'result', b);
      b.now += 2;
      b.say([_net(5, 'Library', ch: 36, rssi: -88, res: 'inet', ms: 1900, lat: 33.123, lon: -112.64, last: 'nojoin', lastage: 600, why: 'did not answer (2)', age: 2116, seen: 300)]);
      await sheet('phone-sheet-last-try', b.f.nets[_mac(5)]!);
      b.say([_st(st: 'fault', err: 'radio: 3007')]);
      await page(phone, 'c5-fault', b);

      // as it is first opened: CHECK off, nothing found yet; then the one network here is too weak
      final n = _Bench()..say([_st(on: 0, st: 'off', open: 0)]);
      for (final on in [small, phone, desktop]) {
        await page(on, 'off', n);
      }
      n.say([_st(open: 1), _net(1, 'Faint', rssi: -93, seen: 0)]);
      for (final on in [small, phone]) {
        await page(on, 'too-weak', n);
      }
      // the C5, or the Recon, from before FREEDRIVER; an OUI SPY; no board
      final o = _Bench()..say([_st(on: 0, st: 'old', open: 0)]);
      for (final on in [small, phone]) {
        await page(on, 'update-c5', o);
      }
      await page(phone, 'oui-spy', b, link: FdLink.ouispy);
      await page(small, 'no-board', _Bench(), link: FdLink.none);
      await t.pumpWidget(const SizedBox());
    });

    testWidgets('the README\'s two pictures: a check under way, and a network\'s page', (t) async {
      await t.runAsync(_fonts);
      Wardrive.I.fix = const WdFix(33.12, -112.64, 6);
      Wardrive.I.fixTs = DateTime.now().millisecondsSinceEpoch / 1000;
      addTearDown(() => Wardrive.I.fix = null);
      final b = _Bench();
      // (the steps of a check as soon as this tree's firmware tells them: what a reader's own Recon shows)
      final how = File('../firmware/oui-spy-recon-blue/lib/recon_shell/src/netcheck_core.h').readAsStringSync().contains('nc_page_step') ? 'h1j3a2d0o2d0o2s3' : null;
      String cafe(int rssi, int ms, {int? seen}) => _net(1, 'Saguaro Cafe Guest', rssi: rssi, res: 'inet', ms: ms, tries: 1, how: how, lat: 33.1206, lon: -112.6395, seen: seen);
      b.say([cafe(-70, 1400)]);
      b.now += 86000;
      b.say([cafe(-64, 1200), _net(10, 'Bus Depot', res: 'nouplink', rssi: -77, why: 'DNS does not answer', lat: 33.126, lon: -112.642)]);
      b.now += 900;
      b.say([
        _net(5, 'Public Library', ch: 36, rssi: -72, res: 'inet', ms: 1900, lat: 33.1187, lon: -112.6376, seen: 1),
        _net(2, 'Cactus Motel', ch: 44, rssi: -75, res: 'portal', adv: 'portal', ant: 'paid public', host: 'login.motel.example', ms: 1800, seen: 2),
        cafe(-58, 990, seen: 1),
        _net(16, 'Saguaro Cafe Guest', ch: 44, rssi: -63, seen: 1),
        _net(12, 'Campus Guest', rssi: -66, seen: 1),
        _net(15, 'Workshop', rssi: -92, seen: 0),
        _st(st: 'http', at: 12, ssid: 'Campus Guest', open: 5),
      ]);
      _app();
      App.I.m.conn('ble')..device = 'recon'..link = Link.up;
      t.view.physicalSize = const Size(720, 1598);
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      await t.pumpWidget(_page(freedriverPage(body: FreedriverView(finder: b.f, send: b.send))));
      await t.pump(const Duration(milliseconds: 400));
      _whole(t, 'the README\'s page');
      Rect key(String k) => t.getRect(find.byKey(ValueKey(k)));
      Rect inCard(Finder f) => t.getRect(find.descendant(of: find.ancestor(of: find.text('Saguaro Cafe Guest'), matching: find.byType(OpenNetCard)), matching: f).first);
      final line = inCard(find.byType(Divider));
      await _readme(t, '35-freedriver', [
        key('fd-live').expandToInclude(t.getRect(find.byType(NetSteps))),
        key('fd-switch'),
        key('fd-show-0').expandToInclude(key('fd-show-3')),
        Rect.fromLTRB(line.left - 5, inCard(find.text('GREAT')).top, line.right, inCard(find.textContaining('Should work well')).bottom),
        Rect.fromLTRB(line.left - 5, inCard(find.text('SIGNAL')).top, line.right, inCard(find.text('3 of 3 online')).bottom),
      ]);
      showOpenNet(t.element(find.byType(FreedriverView)), b.f.nets[_mac(1)]!, finder: b.f, send: b.send);
      await _frames(t);
      _whole(t, 'the README\'s sheet');
      Rect inSheet(Finder f) => t.getRect(find.descendant(of: find.byType(OpenNetSheet), matching: f).first);
      final steps = inSheet(find.byType(NetSteps));
      await _readme(t, '36-freedriver-network', [
        inSheet(find.byType(NetMark)).expandToInclude(key('fd-word')),
        steps,
        inSheet(find.byType(NetHow)),
        inSheet(find.text('SIGNAL')).expandToInclude(inSheet(find.text(_mac(1)))).expandToInclude(Offset(steps.left, inSheet(find.text('SIGNAL')).top) & const Size(1, 1)),
        key('fd-check'),
      ]);
      await t.pumpWidget(const SizedBox());
    });

    testWidgets('on the map: a pin to each network, in the list\'s marks, the ones with internet named; a tap opens it', (t) async {
      final tmp = Directory.systemTemp.createTempSync('fdmap');
      addTearDown(() => tmp.deleteSync(recursive: true));
      PathProviderPlatform.instance = _Paths(tmp);
      SharedPreferences.setMockInitialValues({});
      FlutterSecureStorage.setMockInitialValues({});
      final onError = FlutterError.onError;
      FlutterError.onError = (d) {
        if (d.library == 'image resource service') return; // no tiles in a test
        onError?.call(d);
      };
      addTearDown(() => FlutterError.onError = onError);
      await t.runAsync(_fonts);
      Future<void> settle([int n = 8]) async {
        for (var i = 0; i < n; i++) {
          await t.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 60)));
          await t.pump(const Duration(milliseconds: 60));
        }
      }

      t.view.physicalSize = const Size(412 * 2, 915 * 2);
      t.view.devicePixelRatio = 2;
      addTearDown(t.view.reset);
      final m = Model(), s = Settings();
      App.I = App.forTest(m, s, Dashboard(m, s));
      m.conn('ble')
        ..device = 'recon'
        ..link = Link.up;
      Board.I.nodeId = '49709C';
      addTearDown(() => Board.I.nodeId = '');
      m.ingestFleet({
        'nodes': [
          {'id': '49709C', 'alias': 'Recon', 'lat': 33.12, 'lon': -112.64, 'online': true, 'age': 1, 'color': 190},
        ],
      }, src: 'ble');
      final f = NetFinder.I;
      addTearDown(f.nets.clear);
      final now = DateTime.now().millisecondsSinceEpoch / 1000;
      for (final l in [
        _net(1, 'Cafe Guest', res: 'inet', how: 'h1j3a2d0o2d0o2', lat: 33.1206, lon: -112.6404),
        _net(11, 'Cafe Guest', res: 'inet', lat: 33.1207, lon: -112.6404),
        _net(2, 'Hotel Lobby', res: 'portal', lat: 33.1204, lon: -112.6394),
        _net(3, 'Old Router', res: 'nouplink', lat: 33.1195, lon: -112.6405),
        _net(4, 'Grumpy', res: 'nojoin', lat: 33.1195, lon: -112.6395),
      ]) {
        f.line(l, ts: now - 60);
      }
      await t.pump(const Duration(milliseconds: 400));
      await t.pumpWidget(_page(const MapView()));
      await settle();
      final pins = find.byType(NetMark);
      expect([for (final p in t.widgetList<NetMark>(pins)) p.group]..sort(), [0, 1, 2], reason: 'one to a network; one that did not connect is in the list alone');
      // the one with internet stands out as a detection does: lime green, in a ring of its own, its name and
      // signal beside it; the others have their marks alone
      final names = [for (final l in t.widgetList<LabelLayer>(find.byType(LabelLayer))) for (final x in l.labels) (x.text.split('\n').first, x.edge == C.lime)];
      expect([for (final n in ['Cafe Guest', 'Hotel Lobby', 'Old Router']) names.contains((n, true))], [true, false, false]);
      expect([for (final p in t.widgetList<NetMark>(pins)) if (p.color == C.lime) p.group], [0]);
      expect([for (final l in t.widgetList<CircleLayer>(find.byType(CircleLayer))) for (final c in l.circles) if (c.borderColor == C.lime) (c.radius, c.point.latitude)], [(16.0, 33.1206)]);
      await _snap(t, 'map');
      // the map turned or moved with nothing new: the pins are the very same ones
      for (final (group, known) in [(0, 'The test page and Google\'s check both loaded in 0.2 s: internet'), (1, 'Something else came in place of the test page: a sign-in page'), (2, 'The test page did not come back as it should: no internet behind it')]) {
        await t.tap(find.byWidgetPredicate((w) => w is NetMark && w.group == group));
        await settle(6);
        expect(find.byType(OpenNetSheet), findsOneWidget);
        expect(how(t).last, known, reason: 'how that is known, from the map too');
        Navigator.of(t.element(find.byType(OpenNetSheet))).pop();
        await settle(6);
      }
      expect(find.byType(FlutterMap), findsOneWidget);
      await t.pumpWidget(const SizedBox());
      await t.pump(const Duration(seconds: 11)); // (its save's 10 s too)
      FlutterError.onError = onError;
    });
  });
}
