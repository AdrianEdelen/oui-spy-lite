// FREEDRIVER: how good a connection each network is, in a word and what that word means, for the list's cards; and the
// orders the list can be put in: the best connection first, the closest, the last heard, the strongest, the last checked.
//
// Only a network whose internet works is rated: GREAT, GOOD, FAIR or POOR. A rating is no better than the network's
// weakest point, and says which that is:
//   its signal      the loudest of its access points heard now; out of range, the loudest it ever was here (driven past,
//                   a network is last heard as it fades: that says nothing of it)
//   its checks      at how many of the last ones its internet was there, and whether the very last try got on
//   its speed       how long it took to get online (a check downloads next to nothing: no word of megabits)
//   its age         how long ago that was found
// Any other is not rated, it is said what it is: a sign-in page first, no internet, no address, no connection, or never
// checked.
import 'dart:math' as math;

import 'net_finder.dart';

/// Best first.
enum NetRate { great, good, fair, poor }

/// What a card says of its network: [word], in large letters, and what it [means]. [rate]: null when it is not rated.
class NetRating {
  const NetRating(this.word, this.means, [this.rate]);
  final String word, means;
  final NetRate? rate;
}

NetRating rateNet(NetFinder f, NetGroup w) {
  final n = w.by;
  String so(String s, String why) => why.isEmpty ? s : '$s: $why';
  return switch (n.res) {
    NetRes.inet => _rate(f, w),
    NetRes.portal => NetRating('SIGN-IN', so(n.host.isEmpty ? 'A sign-in or terms page comes first' : 'A sign-in page comes first', n.host)),
    NetRes.nouplink => NetRating('NO INTERNET', so('It lets you on, but the internet is not there', n.why)),
    NetRes.nodhcp => NetRating('NO ADDRESS', so('It lets you on, but gives no address', n.why == 'gave no address' ? '' : n.why)),
    NetRes.nojoin => NetRating('NO CONNECTION', so('It did not let the Recon on', n.why)),
    NetRes.none when n.adv == 'portal' => const NetRating('SIGN-IN', 'Its beacon says to sign in first. Not checked yet'),
    NetRes.none => NetRating('NOT CHECKED', _unknown(f, w)),
  };
}

/// Why nothing is known of it yet.
String _unknown(NetFinder f, NetGroup w) {
  if (f.tooWeak(w)) return 'Too weak to check: tap it, then Check now';
  final n = w.by, heard = f.loudest(w), faint = n.missWhy == tooFaint && (heard?.rssi ?? 0) < weakDbm;
  if (!isCut(n.miss, n.missWhy) || heard != null && !faint) return 'Open, but not checked yet';
  return switch (n.missWhy) {
    drovePast => 'Drove past it before its check was over',
    tooFaint => 'Its signal was too weak for a check',
    _ => 'Its check ran out of time',
  };
}

/// How loud [w] is, for its rating and its place in the list: now (held still: [OpenNet.level]), else at its loudest.
int? _loud(NetFinder f, NetGroup w) => f.loudest(w)?.level ?? loudestEver(w);

/// The loudest any of it was ever heard.
int? loudestEver(NetGroup w) {
  int? best;
  for (final a in w.aps) {
    if (a.loud case final r? when best == null || r > best) best = r;
  }
  return best;
}

/// At how many of the last checks of [w] its internet was there, and how many those were.
(int, int) checksOf(NetGroup w) {
  var online = 0, all = 0;
  for (final a in w.aps) {
    all += a.past.length;
    online += 'i'.allMatches(a.past).length;
  }
  return (online, all);
}

/// When [w] was last checked, by any of its access points, 0 never: when a check last [found] what its card says; when
/// one last came to something else, and what ([other], [came]); when one was last cut short ([cut], which found nothing).
/// [at]: the last of those its card tells of.
({double found, double other, NetRes came, double cut, double at}) lastChecks(NetGroup w) {
  var found = 0.0, other = 0.0, cut = 0.0, came = NetRes.none;
  for (final a in w.aps) {
    for (final (at, res, short) in [(a.checked, a.res, false), (a.missed, a.miss, isCut(a.miss, a.missWhy))]) {
      if (res == NetRes.none) continue;
      if (short) {
        cut = math.max(cut, at);
      } else if (res == w.by.res) {
        found = math.max(found, at);
      } else if (at > other) {
        (other, came) = (at, res);
      }
    }
  }
  final told = math.max(found, other);
  return (found: found, other: other, came: came, cut: cut, at: told > 0 ? told : cut);
}

/// When any of [w] was last heard, or checked.
double lastHeard(NetGroup w) => [for (final a in w.aps) a.heard > 0 ? a.heard : a.last].reduce(math.max);

NetRating _rate(NetFinder f, NetGroup w) {
  final n = w.by;
  // each point, and what there is to say of it
  final points = <(NetRate, String)>[];
  if (_loud(f, w) case final r?) {
    points.add(
      r >= -67
          ? (NetRate.great, 'strong signal')
          : r >= -75
          ? (NetRate.good, 'the signal could be stronger')
          : r >= weakDbm
          ? (NetRate.fair, 'weak signal')
          : (NetRate.poor, 'very weak signal'),
    );
  }
  if (n.ms > 0) points.add(n.ms <= 3000 ? (NetRate.great, 'quick to connect') : n.ms <= 6000 ? (NetRate.good, 'not the quickest to connect') : (NetRate.fair, 'slow to connect'));
  final (online, all) = checksOf(w);
  if (n.miss != NetRes.none && !isCut(n.miss, n.missWhy)) {
    points.add((NetRate.fair, n.miss == NetRes.nodhcp ? 'the last try got no address' : 'the last try did not connect'));
  }
  if (all > 1) {
    points.add(
      online == all
          ? (NetRate.great, 'online at every check')
          : (online * 4 >= all * 3 ? NetRate.good : online * 2 >= all ? NetRate.fair : NetRate.poor, 'online at $online of $all checks'),
    );
  }
  final days = (f.now() - lastChecks(w).found) ~/ 86400;
  if (days > 0) points.add((days <= 14 ? NetRate.good : NetRate.fair, 'checked ${days == 1 ? 'a day' : '$days days'} ago'));

  final rate = points.fold(NetRate.great, (worst, p) => p.$1.index > worst.index ? p.$1 : worst);
  final why = [for (final (r, s) in points) if (r == rate) s].join(', ');
  final (word, means) = switch (rate) {
    NetRate.great => ('GREAT', 'Should work well'),
    NetRate.good => ('GOOD', 'Should work'),
    NetRate.fair => ('FAIR', "Don't count on it"),
    NetRate.poor => ('POOR', 'A last resort'),
  };
  return NetRating(word, why.isEmpty ? means : '$means: $why', rate);
}

/// [all] with the best connection first, [lat] and [lon] where we are. The ones whose internet works lead: those heard
/// now, then those a few minutes off (2 km), a drive off (10 km), farther (50 km), and the rest; in each the best rated
/// first, then the strongest (in steps of 8 dB) or the nearest. The others follow in the order they came in
/// ([NetFinder.networks]): a sign-in page, no internet, no address, no connection, not checked yet.
List<NetGroup> bestFirst(NetFinder f, List<NetGroup> all, {double? lat, double? lon}) {
  double off(NetGroup w) {
    final at = w.placed;
    return at == null || lat == null || lon == null ? double.infinity : metresBetween(lat, lon, at.lat!, at.lon!);
  }

  List<num> key(int i, NetGroup w) {
    if (w.by.res != NetRes.inet) return [1, i];
    final rate = (_rate(f, w).rate ?? NetRate.poor).index;
    if (f.loudest(w) != null) return [0, 0, rate, -((_loud(f, w) ?? -127) / 8).round(), i];
    final m = off(w);
    return [0, m <= 2000 ? 1 : m <= 10000 ? 2 : m <= 50000 ? 3 : 4, rate, m, i];
  }

  return _sorted(all, key);
}

/// [all] by their keys, each compared number by number.
List<NetGroup> _sorted(List<NetGroup> all, List<num> Function(int i, NetGroup w) key) {
  int by(List<num> a, List<num> b) {
    for (var i = 0; i < math.min(a.length, b.length); i++) {
      final c = a[i].compareTo(b[i]);
      if (c != 0) return c;
    }
    return 0;
  }

  final keyed = [for (final (i, w) in all.indexed) (key(i, w), w)]..sort((a, b) => by(a.$1, b.$1));
  return [for (final (_, w) in keyed) w];
}

/// What the list goes by, its keys in their order.
enum NetSort { best, closest, heard, signal, checked }

/// [all] in the order of [by], [lat] and [lon] where we are: by what each network's card says, and two that say the same
/// the better connection first. The ones that have nothing to say come last: no place (with none of our own there is no
/// closest: the best first then), never checked, no signal known. Those heard now are all heard last, and the strongest
/// before any out of range, whose signal is the best it ever was.
List<NetGroup> inOrder(NetSort by, NetFinder f, List<NetGroup> all, {double? lat, double? lon}) {
  final best = bestFirst(f, all, lat: lat, lon: lon);
  if (by == NetSort.best || by == NetSort.closest && (lat == null || lon == null)) return best;
  List<num> key(int i, NetGroup w) {
    final now = f.loudest(w);
    return switch (by) {
      NetSort.closest => [w.placed == null ? 1 : 0, if (w.placed case final at?) metresBetween(lat!, lon!, at.lat!, at.lon!), i],
      NetSort.heard => [now == null ? 1 : 0, if (now == null) -lastHeard(w), i],
      NetSort.signal => [now == null ? 1 : 0, -(now?.rssi ?? loudestEver(w) ?? -1000), i],
      NetSort.checked || NetSort.best => [-lastChecks(w).at, i],
    };
  }

  return _sorted(best, key);
}
