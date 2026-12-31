// FREEDRIVER: the open (no password) networks a Recon's C5 hears, and what each gave when it was
// checked: its internet works, a sign-in page first, no internet, no address given, or it did not let
// the C5 connect; or, never checked, what its beacon's Interworking element says (a sign-in step
// first, or no word of the internet). CHECK runs only while a person has switched it on (the Recon's
// FREEDRIVER, one of this app's switches: its page, the Board page, the car on the wardrive map; or
// `net on`), and it is off at every start of the Recon: nothing here turns it on. It is one switch: the
// Recon says each change (NETST), wherever it was made. CHECK NOW (`net one`) takes one network alone, CHECK on or off: a press too.
// Lines from the board (firmware freedriver.h):
//   NET {"mac","ssid","ch","rssi","res":"inet|portal|nouplink|nojoin|nodhcp|","adv":"portal|unsure|",
//        "ant","host","why","ms","tries","dh","how","last","lastage","lat","lon","age","seen"}
//     age: seconds since the check (never checked: since it was heard). last ("nojoin" or "nodhcp",
//     "why" its reason), lastage: a check since then that did not get on; it does not undo what "res"
//     says ("why":"drove past it", "no answer in time" or "signal too weak": that one learned nothing,
//     [isCut], which is no answer of the network's: with no "res" it is still not checked).
//     how: the steps of the check that found "res", a letter and a number each, with no "res" those of
//     "last"'s (data/net_how.dart puts them in words); not there from firmware before it.
//     seen: seconds since it was last heard, in the lines of a Recon that tells the app of every
//     open network it hears while the app looks; from one that does not, what is heard is a count alone
//     (NETST "open"), and no network is called too weak, or not heard, here.
//   NETST {"on","st","who","ssid","mac","try","n","inet","portal","fail","open","rssi","retry","err"}
//     st: off idle join dhcp dns http busy mac fault silent old noc5; who: with busy and noc5, whose the
//     C5 is ([c5User]; "" nobody's known, not there: a Recon from before it); ssid, mac: the network being
//     checked; try: which try to join it; err: which step of the C5's own failed, never the network's
//   NETDONE {"n"}; NETLOG and NETAIR are the bench's (`net log`)
// "st":"old": the Recon's C5 runs a scanner from before FREEDRIVER, so nothing can be checked until it
// is updated ([old]). A Recon from before it answers `net` with nothing ([missing]).
// What was found is kept on the phone (freedriver.json), so a drive's finds stay. None of it goes into
// the wardrive: its WiGLE export stays as it was.
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:math' as math;

import 'package:flutter/foundation.dart';

import 'backend.dart';
import 'public_files.dart' show appOwnDir;
import 'steady.dart';

/// What a check found, in the board's words.
enum NetRes { none, inet, portal, nouplink, nojoin, nodhcp }

NetRes netResOf(String s) => switch (s) {
  'inet' => NetRes.inet,
  'portal' => NetRes.portal,
  'nouplink' => NetRes.nouplink,
  'nojoin' => NetRes.nojoin,
  'nodhcp' => NetRes.nodhcp,
  _ => NetRes.none,
};

/// The same in words, the Recon's own (freedriver_words.h fd_result).
String netResult(NetRes r) => switch (r) {
  NetRes.inet => 'Internet works',
  NetRes.portal => 'Sign-in page',
  NetRes.nouplink => 'No internet',
  NetRes.nodhcp => 'No address given',
  NetRes.nojoin => 'Did not connect',
  NetRes.none => 'Not checked yet',
};

/// A check that learned nothing, in the C5's own words (netcheck_core.h NC_WHY_PAST, NC_WHY_LATE, NC_WHY_WEAK):
/// no answer of the network's, which is tried again when it is heard.
const drovePast = 'drove past it', ranOut = 'no answer in time', tooFaint = 'signal too weak';
bool isCut(NetRes r, String why) => r == NetRes.nojoin && (why == drovePast || why == ranOut || why == tooFaint);

/// ... and in the Recon's (freedriver_words.h fd_cut).
String netCut(String why) => why == drovePast ? 'Drove past it' : why == tooFaint ? 'Signal too weak' : 'Ran out of time';

/// Fainter than this, a network's silence is put down to its signal (netcheck_core.h NC_WEAK_DBM).
const weakDbm = -80;

/// Whose the Recon's C5 is while no check can run (NETST "who", freedriver.cpp k_who); '' nobody's known.
String c5User(String who) => switch (who) {
  '' => '',
  'talk' => 'TALK',
  'talkapp' => 'TALK in the app',
  'siggen' => 'SIGGEN',
  'pcap' => 'PCAP',
  'fox' => 'FOXHUNTER',
  'skyspy' => 'SKY SPY',
  'fpv' => 'FPV',
  'sdr' => 'The SDR',
  'update' => 'An update',
  _ => who.toUpperCase(),
};

/// The order of the list: the internet works, then a sign-in page (or a beacon that says one), no internet,
/// no address, no connection, the ones not checked yet.
int groupOf(NetRes r, [String adv = '']) => switch (r) {
  NetRes.inet => 0,
  NetRes.portal => 1,
  NetRes.nouplink => 2,
  NetRes.nodhcp => 3,
  NetRes.nojoin => 4,
  NetRes.none => adv == 'portal' ? 1 : 5,
};

/// A check's result as a letter ([OpenNet.past]); '' none.
String _pastOf(NetRes r) => switch (r) {
  NetRes.inet => 'i',
  NetRes.portal => 'p',
  NetRes.nouplink => 'u',
  NetRes.nodhcp => 'd',
  NetRes.nojoin => 'j',
  NetRes.none => '',
};

/// One open network's access point.
class OpenNet {
  OpenNet(this.mac);
  final String mac; // its BSSID, upper case
  String ssid = '';
  int ch = 0;
  int? rssi; // as last heard

  /// The loudest it was ever heard.
  int? loud;

  /// [rssi], held still until that is 5 dB off: what is judged by it does not turn over at each word of it. Now's alone,
  /// never saved.
  int? level;
  NetRes res = NetRes.none;
  String adv = ''; // its beacon: 'portal' (a sign-in step first), 'unsure' (no word of the internet), '' nothing
  String ant = ''; // its beacon's network type ('free public', ...)
  String host = ''; // where a sign-in page is
  String why = ''; // why the check stopped, in the C5's words ("DNS does not answer")
  int ms = 0; // how long the check took
  int tries = 0; // ... and how many tries to join, 0 not said
  bool dh = false; // its DNS answered a public name with a local address
  String how = ''; // the steps of that check, as the C5 wrote them down (net_how.dart), '' not said
  /// A check since then did not get onto it (nojoin or nodhcp), why, and when: [res] stands all the same.
  NetRes miss = NetRes.none;
  String missWhy = '';
  double missed = 0;

  /// The steps of that one, while there is no [res]; '' not said.
  String missHow = '';

  /// What its last checks found (10 at most), a letter each ([_pastOf]), the newest last. One cut short ([isCut]) found
  /// nothing: it is not among them.
  String past = '';
  double? lat, lon; // where it was checked (or heard loudest)
  double first = 0, last = 0; // when it was first and last checked or heard
  double checked = 0; // when it was checked, 0 never
  double heard = 0; // when it was last heard, 0 not said: now's alone, never saved

  bool get placed => lat != null && lon != null;

  /// Heard, and nothing more known of it: never checked, its beacon no word. Kept while it is about, not
  /// saved (the wardrive has every network heard).
  bool get plain => res == NetRes.none && adv.isEmpty;

  int get group => groupOf(res, adv);

  double get newest => math.max(checked, math.max(heard, last));

  Map<String, dynamic> toJson() => {
    'mac': mac,
    'ssid': ssid,
    'ch': ch,
    if (rssi != null) 'rssi': rssi,
    if (loud != null) 'loud': loud,
    'res': res.name,
    if (past.isNotEmpty) 'past': past,
    if (adv.isNotEmpty) 'adv': adv,
    if (ant.isNotEmpty) 'ant': ant,
    if (host.isNotEmpty) 'host': host,
    if (why.isNotEmpty) 'why': why,
    if (ms > 0) 'ms': ms,
    if (tries > 0) 'tries': tries,
    if (dh) 'dh': 1,
    if (how.isNotEmpty) 'how': how,
    if (miss != NetRes.none) ...{
      'miss': miss.name,
      if (missWhy.isNotEmpty) 'missWhy': missWhy,
      if (missHow.isNotEmpty) 'missHow': missHow,
      'missed': missed,
    },
    if (lat != null) 'lat': lat,
    if (lon != null) 'lon': lon,
    'first': first,
    'last': last,
    if (checked > 0) 'checked': checked,
  };

  static OpenNet? fromJson(Map<String, dynamic> j) {
    final mac = '${j['mac'] ?? ''}'.toUpperCase();
    if (mac.length != 17) return null;
    double? d(Object? v) => v is num ? v.toDouble() : null;
    NetRes r(Object? v) => NetRes.values.firstWhere((r) => r.name == v, orElse: () => NetRes.none);
    final res = r(j['res']), miss = r(j['miss']), missWhy = '${j['missWhy'] ?? ''}';
    return OpenNet(mac)
      ..ssid = '${j['ssid'] ?? ''}'
      ..ch = (j['ch'] as num?)?.toInt() ?? 0
      ..rssi = (j['rssi'] as num?)?.toInt()
      ..loud = ((j['loud'] ?? j['rssi']) as num?)?.toInt()
      ..res = res
      // (kept by an app from before its checks were counted: the ones it has the results of)
      ..past = j['past'] is String ? j['past'] as String : '${_pastOf(res)}${isCut(miss, missWhy) ? '' : _pastOf(miss)}'
      ..adv = '${j['adv'] ?? ''}'
      ..ant = '${j['ant'] ?? ''}'
      ..host = '${j['host'] ?? ''}'
      ..why = '${j['why'] ?? ''}'
      ..ms = (j['ms'] as num?)?.toInt() ?? 0
      ..tries = (j['tries'] as num?)?.toInt() ?? 0
      ..dh = j['dh'] == 1 || j['dh'] == true
      ..how = '${j['how'] ?? ''}'
      ..miss = miss
      ..missWhy = missWhy
      ..missHow = '${j['missHow'] ?? ''}'
      ..missed = d(j['missed']) ?? 0
      ..lat = d(j['lat'])
      ..lon = d(j['lon'])
      ..first = d(j['first']) ?? 0
      ..last = d(j['last']) ?? 0
      ..checked = d(j['checked']) ?? 0;
  }
}

/// One network to a person: the access points of one name near each other, as the Recon's rows have them
/// (netcheck_core.h nc_one_net). The one that got furthest speaks for them.
class NetGroup {
  NetGroup(this.by) : aps = [by];
  final OpenNet by;
  final List<OpenNet> aps;

  /// Where it is: where that one was checked, else where another of them was.
  OpenNet? get placed => by.placed ? by : aps.where((a) => a.placed).firstOrNull;
}

/// The networks of one name as [NetFinder.networks] makes them, found by where they are: one name (a chain's, a
/// cable company's) can be at thousands of places, and looking through them all for each is a wait.
class _Like {
  final all = <NetGroup>[];
  final _nowhere = <int>[]; // those with no place, by their number in [all]
  final _at = <(int, int), List<int>>{}; // the others, by squares of some 330 m

  static const _square = .003; // degrees of latitude: what is within 300 m is in this square or one beside it
  static int _row(double lat) => (lat / _square).floor();
  static int _col(double lon, int row) => (lon * math.cos(row * _square * math.pi / 180) / _square).floor();

  void add(NetGroup w) {
    final n = w.by;
    if (n.placed) {
      final r = _row(n.lat!);
      (_at[(r, _col(n.lon!, r))] ??= []).add(all.length);
    } else {
      _nowhere.add(all.length);
    }
    all.add(w);
  }

  /// Those that can be the network of [n], which has a place and is not heard now: near it, or with no place.
  Iterable<NetGroup> near(OpenNet n) {
    final at = [..._nowhere], row = _row(n.lat!);
    for (var r = row - 1; r <= row + 1; r++) {
      final c = _col(n.lon!, r);
      for (var k = c - 1; k <= c + 1; k++) {
        if (_at[(r, k)] case final here?) at.addAll(here);
      }
    }
    return (at..sort()).map((i) => all[i]);
  }
}

/// How far a check got at each of its three steps, CONNECT, ADDRESS and INTERNET: not reached, under way,
/// done, failed there; or a sign-in page came in place of the internet.
enum StepIs { not, now, yes, no, ask }

/// The steps of a check that gave [r].
List<StepIs> stepsOf(NetRes r) => switch (r) {
  NetRes.inet => const [StepIs.yes, StepIs.yes, StepIs.yes],
  NetRes.portal => const [StepIs.yes, StepIs.yes, StepIs.ask],
  NetRes.nouplink => const [StepIs.yes, StepIs.yes, StepIs.no],
  NetRes.nodhcp => const [StepIs.yes, StepIs.no, StepIs.not],
  NetRes.nojoin => const [StepIs.no, StepIs.not, StepIs.not],
  NetRes.none => const [StepIs.not, StepIs.not, StepIs.not],
};

/// What the check does now (freedriver.h FDL_*).
enum LiveAt {
  off, // CHECK is off, nothing pressed
  look, // on, between checks
  next, // the one pressed, as the C5 gets to it
  join, address, web, // connecting to [NetLive.net], an address asked for, a page loading
  done, // its result just came (12 s, or until the next begins)
  paused, // a module has the C5 for itself ([NetFinder.who])
  noc5, silent, old, // no scanner on the C5 (whose it is), one that does not answer, one from before FREEDRIVER
  fault, // a step of the C5's own failed ([NetFinder.err]): no checks for a minute, but a press
}

class NetLive {
  const NetLive(this.at, {this.net, this.res = NetRes.none, this.cut = '', this.got = 0});
  final LiveAt at;
  final OpenNet? net; // join, address, web, next and done: always
  final NetRes res; // done: what came of it
  final String cut; // ... or why that check was cut short ([isCut]): nothing came of it
  final int got; // ... and how many steps it had done

  /// A check is under way.
  bool get busy => at == LiveAt.join || at == LiveAt.address || at == LiveAt.web;

  List<StepIs> get steps => switch (at) {
    LiveAt.join => const [StepIs.now, StepIs.not, StepIs.not],
    LiveAt.address => const [StepIs.yes, StepIs.now, StepIs.not],
    LiveAt.web => const [StepIs.yes, StepIs.yes, StepIs.now],
    LiveAt.done when cut.isNotEmpty => [for (var i = 0; i < 3; i++) i < got ? StepIs.yes : StepIs.not],
    LiveAt.done => stepsOf(res),
    _ => const [],
  };
}

/// Why a press of CHECK NOW came to nothing.
enum NetMiss { none, notHeard, fault, paused, noc5, silent, old }

class NetFinder extends ChangeNotifier {
  NetFinder({this.persist = true, this.dir, double Function()? clock}) : now = clock ?? _wall;
  static final I = NetFinder();
  final bool persist;

  /// Where freedriver.json is kept: the app's documents folder unless a test gives one.
  final Directory? dir;

  /// The time (s): this phone's, unless a test gives its own.
  final double Function() now;
  static double _wall() => clockNow();

  // the Recon's own times (freedriver.cpp), a little longer where a line has to come over the link
  static const _heardS = 20.0; // heard this lately is heard now (told every 10 s)
  static const _doneS = 12.0; // a result stays the live one
  static const _oneS = 22.0; // a press the C5 has not got to: over
  static const _missS = 8.0; // a press that came to nothing: said for this long
  static const _oneGapS = 1.5; // a fault told this soon after a press may be from before it ...
  static const _oneFaultS = 3.5; // ... and still told this long after, it is the press's own
  static const _staleS = 25.0; // a check under way, and nothing said since: not under way any more
  static const _plainS = 600.0; // a network only ever heard: gone from the list this long after

  /// Every access point told of, by BSSID.
  final nets = <String, OpenNet>{};

  // ---- the board's check, as its last NETST said
  bool known = false; // a NETST came: the board has FREEDRIVER
  bool on = false; // CHECK

  /// CHECK as it was last said, kept while no board is on the link ([on] is its own alone): what the
  /// wardrive map's pins go by, so that they do not come and go with the link on a drive.
  bool wasOn = false;
  String st = 'off'; // off idle join dhcp dns http busy mac fault silent old noc5
  String? who; // busy and noc5: whose the C5 is ([c5User]), '' nobody's known; null a Recon that does not say
  String checking = ''; // the name of the network being checked
  String cur = ''; // ... and its access point
  int tries = 0; // which try to join it, 0 not said
  String err = ''; // which step of the C5's own failed
  int open = 0, minRssi = -90;
  double stTs = 0;
  double _curTs = 0; // the check under way: since when
  double _quietTs = 0, _quietFor = 0; // the last one's end, and how long the hop stood still for it
  String _doneMac = ''; // the last result's, what it was and when
  NetRes _doneRes = NetRes.none;
  double _doneTs = 0;
  String _doneCut = ''; // ... why it was cut short, and how many steps it had done
  int _doneGot = 0;
  String _one = ''; // the one pressed (`net one`), when, and whether the C5 was at it
  double _oneTs = 0;
  bool _oneAt = false;
  String _missMac = ''; // the one pressed that came to nothing, why and when
  NetMiss _miss = NetMiss.none;
  double _missTs = 0;

  /// Whose the C5 was as that press came to nothing ([who]).
  String? missWho;

  /// The Recon tells of each network it hears while the app looks ("seen" in its NET lines).
  bool tellsHeard = false;

  /// The Recon's C5 runs a scanner from before FREEDRIVER: its firmware has to be updated first.
  bool get old => known && st == 'old';

  /// CHECK's switch does something: the Recon and its C5 both have FREEDRIVER.
  bool get canCheck => known && !old;

  /// The Recon was asked, on a link that is not new, and said nothing: its firmware is from before
  /// FREEDRIVER.
  bool get missing => !known && _asked > 0 && now() - _asked >= 5 && settled;

  /// Goes up with every change.
  int rev = 0;

  /// Goes up when what was found of a network came or changed, not with the check's state (a line a second
  /// while it runs) nor a signal: what the map's pins listen to.
  final found = ValueNotifier<int>(0);
  bool _foundNew = false;

  StreamSubscription<ConsoleLine>? _sub;
  Console? _console;
  double _since = 0; // when the board's console was taken, 0 none
  double _asked = 0, _askTs = 0, _lookTs = 0; // a page asked it: first, last for its state, last to look

  /// The link is not new: a board just linked is still being asked for all it holds (recon_sync.dart), and
  /// its first word of FREEDRIVER may be on the way.
  bool get settled => _since == 0 || now() - _since >= 15;
  Timer? _ping, _save;
  Future<void>? _loading;
  bool _dirty = false;

  /// Follows the board on the phone's console ([c] null: none).
  void attach(Console? c) {
    if (identical(c, _console)) return;
    _sub?.cancel();
    _sub = null;
    _console = c;
    _since = c == null ? 0 : now();
    // another board: what it has, and what its C5 does, is learned again
    final had = known;
    known = on = tellsHeard = _oneAt = false;
    st = 'off';
    who = missWho = null;
    checking = cur = err = _doneMac = _doneCut = _one = _missMac = '';
    open = tries = 0;
    _asked = _askTs = _lookTs = _doneTs = _oneTs = _missTs = _quietTs = 0;
    had ? _changed(save: false) : rev++; // (what was known of it is gone: its switches go grey)
    if (c == null) return;
    load().then((_) {
      if (!identical(c, _console)) return;
      _sub = c.stream.listen((l) {
        if (l.src != 'phone') {
          line(l.line, ts: l.ts);
        } else if (_asked == 0 && l.line.trim() == 'net') {
          _asked = l.ts; // the link-up's own ask (recon_sync.dart)
        }
      });
    });
  }

  /// One console line; true when it was FREEDRIVER's.
  bool line(String raw, {double? ts}) {
    final l = raw.trimLeft();
    final t = ts ?? now();
    if (l.startsWith('NET {')) {
      final j = _json(l.substring(4));
      if (j == null) return false;
      _net(j, t);
      return true;
    }
    if (l.startsWith('NETST {')) {
      final j = _json(l.substring(6));
      if (j == null) return false;
      _state(j, t);
      return true;
    }
    return l.startsWith('NETDONE ') || l.startsWith('NETLOG ') || l.startsWith('NETAIR ');
  }

  static bool _isCheck(String st) => st == 'join' || st == 'dhcp' || st == 'dns' || st == 'http';

  void _state(Map<String, dynamic> j, double t) {
    int? n(String k) => (j[k] as num?)?.toInt();
    _settle(t);
    final was = _isCheck(st) ? cur : '';
    known = true;
    on = wasOn = j['on'] == 1 || j['on'] == true;
    st = '${j['st'] ?? 'off'}';
    who = j['who'] is String ? j['who'] as String : null;
    checking = '${j['ssid'] ?? ''}';
    cur = '${j['mac'] ?? ''}'.toUpperCase();
    tries = n('try') ?? 0;
    err = '${j['err'] ?? ''}';
    open = n('open') ?? open;
    minRssi = n('rssi') ?? minRssi;
    stTs = t;
    if (_isCheck(st) && cur.length == 17) {
      if (cur != was) {
        if (was.isNotEmpty) _checkOver(t);
        _curTs = t;
      }
      // (not told of yet, one only ever heard: its check is shown all the same)
      final n = nets.putIfAbsent(cur, () => OpenNet(cur)..first = t..last = t);
      if (n.ssid.isEmpty) n.ssid = checking;
      if (cur == _one) {
        _oneAt = true; // it is at the one pressed
        _oneTs = t;
      }
    } else {
      if (was.isNotEmpty) _checkOver(t);
      final no = switch (st) {
        'mac' || 'fault' => NetMiss.fault,
        'busy' => NetMiss.paused,
        'noc5' => NetMiss.noc5,
        'silent' => NetMiss.silent,
        'old' => NetMiss.old,
        _ => NetMiss.none,
      };
      if (_one.isNotEmpty && no != NetMiss.none && (no != NetMiss.fault || _oneAt || t - _oneTs > _oneGapS)) _pressOver(no, t);
    }
    _changed(save: false);
  }

  /// A check is over: how long the hop stood still for it, as no other channel is heard meanwhile ([heardNow]).
  void _checkOver(double t) {
    _quietTs = t;
    _quietFor = math.max(0, t - _curTs);
  }

  void _net(Map<String, dynamic> j, double t) {
    final mac = '${j['mac'] ?? ''}'.toUpperCase();
    if (mac.length != 17) return;
    double? d(String k) => (j[k] as num?)?.toDouble();
    // when that was: the board's list tells again of checks made hours ago
    final age = d('age') ?? 0, when = t - age, seen = d('seen');
    final res = netResOf('${j['res'] ?? ''}'), miss = netResOf('${j['last'] ?? ''}');
    final missAt = t - (d('lastage') ?? 0);
    final had = nets[mac], n = had ?? (nets[mac] = OpenNet(mac)..first = when);
    var news = had == null; // what was found of it, or where: kept, and drawn again

    // heard: told so, or (never checked) that is what its age is of, or a check just now got onto it
    if (seen != null) tellsHeard = true;
    final heard = seen != null
        ? t - seen
        : res == NetRes.none
        ? when
        : miss == NetRes.none && res != NetRes.nojoin && age <= _freshS
        ? t
        : 0.0;
    final newer = math.max(heard, when) + 2 >= n.newest; // (another Recon's list may be older than what is known)
    if (heard > n.heard) n.heard = heard;
    if (newer) {
      final ssid = '${j['ssid'] ?? n.ssid}', adv = '${j['adv'] ?? ''}', ant = '${j['ant'] ?? ''}';
      if (ssid != n.ssid || adv != n.adv || (ant.isNotEmpty && ant != n.ant)) news = true;
      n.ssid = ssid;
      n.adv = adv;
      if (ant.isNotEmpty) n.ant = ant;
      n.ch = (j['ch'] as num?)?.toInt() ?? n.ch;
      if ((j['rssi'] as num?)?.toInt() case final r?) {
        n.rssi = r;
        n.loud = math.max(r, n.loud ?? r);
        if ((r - (n.level ?? 127)).abs() >= 5) n.level = r;
      }
    }

    final lat = d('lat'), lon = d('lon');
    final why = '${j['why'] ?? ''}', how = '${j['how'] ?? ''}';
    if (res != NetRes.none && when + 2 >= n.checked) {
      final again = n.res != NetRes.none && when <= n.checked + 2; // the one known, told again
      // (one told hours after it: the Recon's clock and the phone's are apart by a little more)
      if (n.checked == 0 || when > n.checked + 2 + age / 10000) _count(n, res);
      if (!again) n.checked = when;
      if (!again || res != n.res) news = true;
      if (!again || res != n.res || how.isNotEmpty) n.how = how;
      n.res = res;
      n.host = '${j['host'] ?? ''}';
      n.ms = d('ms')?.toInt() ?? 0;
      n.tries = d('tries')?.toInt() ?? 0;
      n.dh = j['dh'] == 1 || j['dh'] == true;
      if (miss == NetRes.none) n.why = why; // ("why" is the later check's while there is one)
      if (!again && miss != NetRes.none) n.why = '';
      if (!again && n.missed <= when) {
        n.miss = NetRes.none;
        n.missWhy = n.missHow = '';
        n.missed = 0;
      }
      if (lat != null && lon != null) {
        n.lat = lat;
        n.lon = lon;
      }
    } else if (res == NetRes.none && n.res == NetRes.none && lat != null && lon != null && (n.lat == null || n.plain)) {
      // never checked: where it was heard loudest (a beacon's word never moves a check's place)
      if (n.lat == null) news = true;
      n.lat = lat;
      n.lon = lon;
    }
    if (miss != NetRes.none && missAt > n.checked && missAt + 2 >= n.missed) {
      if (missAt > n.missed + 2) {
        if (!isCut(miss, why) && missAt > n.missed + 2 + (d('lastage') ?? 0) / 10000) _count(n, miss);
        n.missed = missAt;
        news = true;
      }
      n.miss = miss;
      n.missWhy = why;
      n.missHow = res == NetRes.none ? how : ''; // ("how" is of "res" where there is one)
    }
    n.last = math.max(n.last, math.max(when, heard));

    // a check just over: what came of it is the live part's, and the press's answer
    final of = miss != NetRes.none ? miss : res, at = miss != NetRes.none ? missAt : when;
    if (of != NetRes.none && t - at <= _freshS && at > _doneTs + (mac == _doneMac ? 2 : -1)) {
      _doneMac = mac;
      _doneRes = of;
      _doneTs = at;
      _doneCut = isCut(of, why) ? why : '';
      _doneGot = cur != mac || !_isCheck(st) || st == 'join' ? 0 : st == 'dhcp' ? 1 : 2;
      if (_isCheck(st) && (cur == mac || cur.isEmpty)) {
        _checkOver(t);
        st = 'idle'; // (its next word is on the way)
        cur = checking = '';
      }
      if (_one == mac) _one = '';
    }
    _prune(t);
    _changed(save: news && !n.plain);
  }

  static const _freshS = 2.5; // a result this young came just now

  /// One more check of [n], which found [r].
  static void _count(OpenNet n, NetRes r) {
    final all = '${n.past}${_pastOf(r)}';
    n.past = all.substring(math.max(0, all.length - 10));
  }

  /// The networks only ever heard, and not lately: let go.
  void _prune(double t) => nets.removeWhere((_, n) => n.plain && n.mac != cur && n.mac != _one && t - n.newest > _plainS);

  // ------------------------------------------------------------ what is heard, and how many

  /// Heard just now. The hop stands still while a check runs, and no other channel is heard: what was heard
  /// just before it is not gone for that until the hop has been round again.
  bool heardNow(OpenNet n) {
    if (n.heard <= 0) return false;
    final t = now();
    var lately = _heardS;
    if (_isCheck(st) && t - stTs < _staleS) {
      lately += math.max(0, t - _curTs);
    } else if (_quietTs > 0 && t - _quietTs < _heardS) {
      lately += _quietFor;
    }
    return t - n.heard < lately;
  }

  /// The loudest access point of [w] heard now; null none is.
  OpenNet? loudest(NetGroup w) {
    OpenNet? best;
    for (final a in w.aps) {
      if (heardNow(a) && (best == null || (a.rssi ?? -127) > (best.rssi ?? -127))) best = a;
    }
    return best;
  }

  /// The one CHECK NOW takes for [n]'s network, [n] itself while it is heard, else the loudest of it that is;
  /// null: none is heard, as far as this Recon says what is.
  OpenNet? toCheck(OpenNet n) {
    if (!tellsHeard || heardNow(n)) return n;
    final w = netOf(n.mac);
    return w == null ? null : loudest(w);
  }

  /// Under MIN SIGNAL, heard and never checked: CHECK passes it by.
  bool tooWeak(NetGroup w) {
    if (!on || w.by.res != NetRes.none) return false;
    final a = loudest(w);
    return a != null && (a.rssi ?? 0) < minRssi;
  }

  /// How many networks of [all] are heard now, and whether CHECK passes every one of them by as too weak. A
  /// Recon that does not say which are heard still counts them.
  (int, bool) openNow(List<NetGroup> all) {
    if (tellsHeard) {
      var n = 0, weak = true;
      for (final w in all) {
        if (loudest(w) == null) continue;
        n++;
        weak = weak && tooWeak(w);
      }
      if (n > 0) return (n, weak);
    }
    return (open, false);
  }

  /// How many of [all] were checked, and how many of those have internet.
  static (int, int) tally(List<NetGroup> all) =>
      (all.where((w) => w.by.res != NetRes.none).length, all.where((w) => w.by.res == NetRes.inet).length);

  /// Two access points a person would call one network: one name; both heard now, else placed within 300 m of
  /// each other, else (one has no place) heard within 10 minutes of each other.
  bool _oneNet(OpenNet a, OpenNet b) {
    if (a.ssid.isEmpty || a.ssid != b.ssid) return false;
    if (heardNow(a) && heardNow(b)) return true;
    if (a.placed && b.placed) return metresBetween(a.lat!, a.lon!, b.lat!, b.lon!) <= 300;
    return (a.newest - b.newest).abs() <= 600;
  }

  /// The networks in the list's order, the Recon's: the internet works, a sign-in page, no internet, no
  /// address, no connection, not checked yet; within each, those heard now, the strongest first (in steps of
  /// 8 dB, so two about as loud keep their places), then the nearest to [lat], [lon], then the newest.
  List<NetGroup> networks({double? lat, double? lon}) {
    double dist(OpenNet n) => lat == null || lon == null || !n.placed ? double.infinity : metresBetween(lat, lon, n.lat!, n.lon!);
    int loud(int? rssi) => (((rssi ?? -127) - 4) / 8).truncate();
    final t = now();
    int rank(OpenNet a, bool ha, int? ra, OpenNet b, bool hb, int? rb) {
      if (a.group != b.group) return a.group - b.group;
      if (ha != hb) return ha ? -1 : 1;
      if (ha) {
        final s = loud(rb) - loud(ra);
        if (s != 0) return s;
        if (a.checked != b.checked) return b.checked.compareTo(a.checked);
      } else {
        final d = dist(a).compareTo(dist(b));
        if (d != 0) return d;
        if (a.newest != b.newest) return b.newest.compareTo(a.newest);
        final r = (rb ?? -127) - (ra ?? -127); // heard together: the strongest first
        if (r != 0) return r;
      }
      return a.mac.compareTo(b.mac);
    }

    final aps = [for (final n in nets.values) if (!n.plain || t - n.newest <= _plainS || n.mac == cur || n.mac == _one) n];
    final heard = {for (final n in aps) if (heardNow(n)) n};
    aps.sort((a, b) => rank(a, heard.contains(a), a.rssi, b, heard.contains(b), b.rssi));
    final out = <NetGroup>[], byName = <String, _Like>{};
    for (final n in aps) {
      final like = byName[n.ssid] ??= _Like();
      final w = (n.placed && !heard.contains(n) ? like.near(n) : like.all).where((w) => _oneNet(w.by, n)).firstOrNull;
      if (w != null) {
        w.aps.add(n);
      } else {
        out.add(NetGroup(n));
        like.add(out.last);
      }
    }
    final at = {for (final w in out) w: loudest(w)};
    out.sort((a, b) => rank(a.by, at[a] != null, at[a]?.rssi, b.by, at[b] != null, at[b]?.rssi));
    return out;
  }

  /// The network [mac] is of.
  NetGroup? netOf(String mac) {
    final n = nets[mac];
    return n == null ? null : networks().where((w) => w.aps.contains(n)).firstOrNull;
  }

  /// The networks that have a place on the map: worked out again only as one of them changes ([found]).
  List<NetGroup> get onMap {
    if (_mapRev != found.value) {
      _mapRev = found.value;
      _map = [for (final w in networks()) if (w.by.group <= 2 && w.placed != null) w];
    }
    return _map;
  }

  List<NetGroup> _map = const [];
  int _mapRev = -1;

  // ------------------------------------------------------------ what the check does now

  NetLive live() {
    final t = now();
    _settle(t);
    switch (st) {
      case 'old':
        return const NetLive(LiveAt.old);
      case 'noc5':
        return const NetLive(LiveAt.noc5);
      case 'silent':
        return const NetLive(LiveAt.silent);
      case 'busy':
        return const NetLive(LiveAt.paused);
    }
    if (_isCheck(st) && t - stTs < _staleS) {
      if (nets[cur] case final n?) {
        return NetLive(st == 'join' ? LiveAt.join : st == 'dhcp' ? LiveAt.address : LiveAt.web, net: n);
      }
    }
    final pressed = _one.isNotEmpty && t - _oneTs < _oneS ? nets[_one] : null;
    if (pressed != null && _oneTs > _doneTs) return NetLive(LiveAt.next, net: pressed);
    if (st == 'mac' || st == 'fault') return const NetLive(LiveAt.fault);
    if (_doneTs > 0 && t - _doneTs < _doneS) {
      if (nets[_doneMac] case final n?) return NetLive(LiveAt.done, net: n, res: _doneRes, cut: _doneCut, got: _doneGot);
    }
    return NetLive(on ? LiveAt.look : LiveAt.off);
  }

  /// [w] is being checked now: one of its access points.
  bool checkingNow(NetLive l, NetGroup w) => l.busy && w.aps.contains(l.net);

  // ------------------------------------------------------------ what a person presses

  /// CHECK on or off (`net on|off`): only ever by hand.
  Future<bool> setOn(bool v, Future<bool> Function(String) send) async {
    final ok = await send('net ${v ? 'on' : 'off'}');
    if (ok) {
      on = wasOn = v;
      if (!v && st == 'idle') st = 'off';
      if (v && st == 'off') st = 'idle';
      _changed(save: false);
    }
    return ok;
  }

  /// CHECK NOW (`net one`): [mac] alone, at once, CHECK on or off and whatever its signal. Only ever by hand.
  Future<bool> checkNow(String mac, Future<bool> Function(String) send) async {
    _one = mac;
    _oneTs = now();
    _oneAt = false;
    _missTs = 0;
    _changed(save: false);
    var ok = false;
    try {
      ok = await send('net one ${mac.toLowerCase()}');
    } catch (_) {}
    if (!ok && _one == mac && !_oneAt) {
      _one = '';
      _changed(save: false);
    }
    return ok;
  }

  /// [mac] was pressed, and the C5 has not got to it yet.
  bool asked(String mac) {
    final t = now();
    _settle(t);
    return _one == mac && t - _oneTs < _oneS;
  }

  /// Why the press of [mac] came to nothing, for a few seconds after.
  NetMiss missOf(String mac) {
    final t = now();
    _settle(t);
    if (_missMac == mac && _missTs > 0 && t - _missTs < _missS) return _miss;
    if (_one == mac && t - _oneTs >= _oneS && t - _oneTs < _oneS + _missS) return NetMiss.notHeard;
    return NetMiss.none;
  }

  /// A fault told right after a press, and no other word since: it was the press's.
  void _settle(double t) {
    if (_one.isNotEmpty && (st == 'mac' || st == 'fault') && t - _oneTs > _oneFaultS) _pressOver(NetMiss.fault, _oneTs + _oneFaultS);
  }

  void _pressOver(NetMiss why, double t) {
    _missMac = _one;
    _miss = why;
    _missTs = t;
    missWho = who;
    _one = '';
  }

  // ------------------------------------------------------------ what a page on view asks

  /// Called each second by a page of FREEDRIVER's on view. The C5 listens meanwhile, CHECK on or off (`net
  /// look`, 30 s at a time, asked for again every 20), so what is heard is now's; a Recon that has not said it
  /// has FREEDRIVER is asked for its state instead, every 10 s.
  void keepAsking(Future<bool> Function(String) send) {
    final t = now();
    if (known) {
      if (_lookTs > 0 && (t - _lookTs).abs() < 20) return;
      _lookTs = t;
      _say('net look 30', send);
    } else {
      if (_askTs > 0 && (t - _askTs).abs() < 10) return;
      _askTs = t;
      if (_asked == 0) _asked = t;
      _say('net', send);
    }
  }

  /// One sent as the link goes is simply lost.
  static Future<void> _say(String l, Future<bool> Function(String) send) async {
    try {
      await send(l);
    } catch (_) {}
  }

  void _changed({bool save = true}) {
    rev++;
    if (save) _foundNew = true;
    _ping ??= Timer(const Duration(milliseconds: 300), () {
      _ping = null;
      if (_foundNew) {
        _foundNew = false;
        found.value++;
      }
      notifyListeners();
    });
    if (save && persist) {
      _dirty = true;
      _save ??= Timer(const Duration(seconds: 10), flush);
    }
  }

  Future<File> _file() async => File('${(dir ?? await appOwnDir()).path}/freedriver.json');

  /// The saved networks, read once.
  Future<void> load() => _loading ??= _load();

  Future<void> _load() async {
    if (!persist) return;
    try {
      final f = await _file();
      if (!await f.exists()) return;
      final j = jsonDecode(await f.readAsString());
      if (j is! Map || j['nets'] is! List) return;
      for (final e in j['nets'] as List) {
        if (e is! Map) continue;
        final n = OpenNet.fromJson(e.cast<String, dynamic>());
        if (n != null) nets.putIfAbsent(n.mac, () => n);
      }
      rev++;
      found.value++;
      notifyListeners();
    } catch (_) {}
  }

  /// Saves every network something was found of (a few hundred at most: written whole, through a file of its
  /// own first, so a save cut short leaves the last one whole).
  Future<void> flush() async {
    _save?.cancel();
    _save = null;
    if (!persist || !_dirty) return;
    _dirty = false;
    try {
      await load(); // never write over what was not read yet
      final f = await _file();
      final tmp = File('${f.path}.tmp');
      await tmp.writeAsString(jsonEncode({'v': 1, 'nets': [for (final n in nets.values) if (!n.plain) n.toJson()]}), flush: true);
      await tmp.rename(f.path);
    } catch (_) {
      _dirty = true;
    }
  }

  static Map<String, dynamic>? _json(String s) {
    try {
      final j = jsonDecode(s);
      return j is Map ? j.cast<String, dynamic>() : null;
    } catch (_) {
      return null;
    }
  }
}

/// Metres between two points (an equirectangular guess: plenty within a drive).
double metresBetween(double lat1, double lon1, double lat2, double lon2) {
  const k = math.pi / 180;
  final x = (lon2 - lon1) * k * math.cos((lat1 + lat2) * 0.5 * k), y = (lat2 - lat1) * k;
  return math.sqrt(x * x + y * y) * 6371000;
}
