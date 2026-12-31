// What the phone can say about a device that asked for networks (PCAP > Probes), worked out
// here with no network: who made it (the registered owner of its MAC's prefix, IEEE OUI, from
// Lookup), or that its address is randomised and hides that; the bands it was heard on; and
// the other MACs that asked for exactly the same networks (a phone that changes its random
// address keeps asking for the same saved networks, so this is how its addresses link up).
import 'package:flutter/foundation.dart';

import 'lookup.dart';
import 'probes.dart';
import 'steady.dart';

/// Who made the device with [mac]: the registered maker of its prefix, or why there is none
/// ('' while the tables are not read yet).
String makerOf(String mac) {
  final v = Lookup.I.vendor(mac);
  if (v != null && v.isNotEmpty) return v;
  if (Lookup.randomMac(mac)) return 'Random address, maker hidden';
  return Lookup.I.ready ? 'Unregistered prefix' : '';
}

/// [maker] without its legal form ("Apple, Inc." is "Apple"), for a line with little room.
String shortMaker(String maker) {
  var m = maker.trim();
  final tail = RegExp(
    r'[\s,]+(inc\.?|incorporated|co\.?,?\s*ltd\.?|co\.?|ltd\.?|limited|corporation|corp\.?|llc|gmbh|ag|s\.a\.?|b\.v\.?|pty|plc|oy)$',
    caseSensitive: false,
  );
  for (var i = 0; i < 3; i++) {
    final n = m.replaceFirst(tail, '').trim();
    if (n == m || n.isEmpty) break;
    m = n;
  }
  return m;
}

/// The bands [d] was heard asking on, as a person reads them ('' when not known).
String bandsOf(ProbeDev d) => bandsText(d.bands);

/// Bands ([ProbeDev.bands]) as a person reads them ('' for none).
String bandsText(int bands) => switch (bands) {
  ProbeDev.band24 => '2.4 GHz',
  ProbeDev.band5 => '5 GHz',
  3 => '2.4 + 5 GHz',
  _ => '',
};

/// The MACs that asked for exactly the same set of two or more networks, by that set. Worked
/// out once per change of the database ([of] keeps the last one).
class ProbeTwins {
  ProbeTwins(Iterable<ProbeDev> devices) {
    for (final d in devices) {
      if (d.ssids.length >= 2) (_by[_sig(d)] ??= []).add(d.mac);
    }
  }
  final _by = <String, List<String>>{};

  static String _sig(ProbeDev d) => (d.ssids.keys.toList()..sort()).join('\u0000');

  /// How many other MACs asked for exactly the networks [d] asked for (two or more).
  int count(ProbeDev d) {
    if (d.ssids.length < 2) return 0;
    final l = _by[_sig(d)];
    return l == null ? 0 : l.where((m) => m != d.mac).length;
  }

  static ProbeTwins? _last;
  static Probes? _for;
  static int _rev = -1;

  /// [p]'s twins, worked out again only when it moved on.
  static ProbeTwins of(Probes p) {
    if (_last == null || !identical(p, _for) || p.rev != _rev) {
      _last = ProbeTwins(p.devices.values);
      _for = p;
      _rev = p.rev;
    }
    return _last!;
  }
}

/// The access points on the wardrives that carry the names devices asked for: how many carry
/// each name and when one was last heard ([load]: the wardrive's database, or a test's).
/// Looked up again when the names change or every 5 minutes, at most every [every].
class ProbeMapped extends ChangeNotifier {
  ProbeMapped(this.load, {this.every = const Duration(seconds: 30)});
  final Future<Map<String, (int, double)>> Function(Set<String> names) load;
  final Duration every;

  Map<String, (int, double)> _by = const {};
  Set<String> _names = const {};
  DateTime _at = DateTime(0);
  bool _busy = false, _loaded = false;

  /// The access points carrying [ssid] and when one was last heard; null when none do (or
  /// not looked up yet).
  (int, double)? of(String ssid) => _by[ssid];

  /// The names asked for now: looked up when they changed (or the last look is old).
  void want(Set<String> names) {
    final now = timeNow(), since = now.difference(_at);
    final changed = names.length != _names.length || !_names.containsAll(names);
    if (_busy || (_loaded && (since < every || (!changed && since < const Duration(minutes: 5))))) return;
    _busy = true;
    _at = now;
    final ask = Set.of(names);
    load(ask)
        .then((r) {
          _by = r;
          _names = ask;
          _loaded = true;
          notifyListeners();
        }, onError: (_) {})
        .whenComplete(() => _busy = false);
  }
}
