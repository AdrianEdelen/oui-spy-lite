// FREEDRIVER: how a Recon knows what it says of a network, in plain words: the steps of the check that found it out,
// in the order they were taken, each with how long it took where that is known, the last one what decided it.
//
// The C5 writes each step down as it takes it, and they come with the result (NET "how"; firmware netcheck_core.h
// nc_how_* has the letters, netcheck.cpp does the check): a letter a step, small where it came to something, capital
// where it did not, and a number: its time in tenths of a second, but after J and D the driver's reason, after E the
// DNS answer's code, after S the page's status, after W the errno. "h1j3a2d0o1d0o1".
//   the network is listened for (h H F C), joined (j J) and asked for an address (a A, D it dropped us); then each
//   page: its DNS is asked for its name (d l N E Z), and then for itself (o r p k U S B O X V Q T R W). First an
//   ordinary page (the README of Debian's package server: the test page here) and Google's check, at the same moment.
//   Another in the place of the first is a sign-in page, whatever Google's says, which some networks let through before
//   one; where those two do not settle it, a second test page (GNOME's) does. Until 2026-12-13 the C5 asked one after
//   the other, for example.com, then Google's, then Apple's, and the first that told anything settled it: the same
//   letters in the same order, and the words here are right for both.
//   A network can make pages up. So where a person pressed CHECK NOW, and from then on where the pages came without it, a
//   server proves who it is as well, over a secure connection beside the pages (s, or I K L M): the test page's, and
//   Google's where that one does not. "h1j3a2d0o2d0o2s3".
// A result from firmware before this, or kept on the phone since then, says less: what it was and why, how many tries
// the join took, where a sign-in page is. Then just that is told, with what the result cannot have come without (one
// that has internet was joined and gave an address): no times, and not which page was asked for.
import 'net_finder.dart';

/// One step in words, and how it came out: [StepIs.yes]; no; ask, a sign-in page in its place; not, nothing to go by.
typedef HowStep = (StepIs, String);

/// A server proved who it is in the check that found the internet there: for sure (netcheck_core.h nc_how_proved).
bool netProved(OpenNet n) => n.res == NetRes.inet && n.how.contains('s');

/// The steps of the check that found [OpenNet.res]; while there is no result, those of the last try, which was cut
/// short. Empty when there was neither. [brief]: for a small screen, the first two in one, and of a sign-in page that
/// came in the place of Google's check too the one line.
List<HowStep> netHow(OpenNet n, {bool brief = false}) {
  final found = n.res != NetRes.none;
  final r = found ? n.res : n.miss, why = found ? n.why : n.missWhy;
  if (r == NetRes.none) return const [];
  final how = found ? n.how : n.missHow;
  // (joined, dropped, and asked again: the tries are of both joins, and not said)
  final tries = found && n.tries > 1 && !how.contains(RegExp(r'D\d*[jJ]')) ? ', ${n.tries} tries' : '';
  final host = found ? n.host : '';
  final out = <HowStep>[];
  void yes(String s) => out.add((StepIs.yes, s));
  void no(String s) => out.add((StepIs.no, s));
  void ask(String s) => out.add((StepIs.ask, s));

  /// What it all comes to, said with the last step.
  void so(String s) => out.last = (out.last.$1, '${out.last.$2}: $s');

  var page = -1; // whose page is asked for: 0 the test page, 1 Google's check, 2 the second test page
  var last = '', before = ''; // the step's letter, and the last one of the page before
  var first = -1; // the line that says what came of the test page ...
  int? took; // ... and its number
  var local = false; // a public name was given a local address
  final steps = _steps(how).toList(), secure = [for (final s in steps) if (_secure.contains(s.$1)) s];
  bool came(String c) => secure.any((s) => s.$1 == c);
  var inPlace = -1, google = ''; // the first page another came in the place of; what came of Google's check
  for (final (c, v) in steps) {
    if (_secure.contains(c)) {
      if (last.isEmpty || !_secure.contains(last)) out.addAll(_proof(secure, brief: brief)); // (all of them at the first)
      last = c;
      continue;
    }
    if (_dns.contains(c)) {
      before = last;
      page++;
    }
    final of = const ['the test page', "Google's check", 'the second test page'][page.clamp(0, 2)];
    final its = '${of[0].toUpperCase()}${of.substring(1)}'; // (first in its line)
    // Google's check, when the test page had come to the same
    final same = page == 1 && (before == c || _silent.contains(before) && _silent.contains(c));
    final too = same ? ' too' : '', either = same ? ' either' : '';
    if (same && 'orpk'.contains(c) && first == out.length - 1) {
      // both the same: one line for the two of them, asked for at the same moment
      final t = took == null || v == null ? null : v > took ? v : took;
      if (c == 'o') {
        out.last = (StepIs.yes, "The test page and Google's check both loaded${_in(t)}");
      } else if (!brief) {
        out.last = (StepIs.ask, "${out.last.$2}, for Google's check too");
      }
      last = c;
      continue;
    }
    switch (c) {
      case 'h':
        yes('Heard again${_in(v)}');
      case 'H':
        no('Not heard again${_wait(v)}: not tried');
      case 'F':
        no('Heard again, but too faint by now: not tried');
      case 'C':
        no('The C5 could not go to its channel: not tried');
      case 'j' when last == 'D':
        yes('Joined again${_in(v)}');
      case 'j':
        final heard = brief && last == 'h';
        if (heard) out.removeLast();
        yes('${heard ? 'Heard again, joined' : 'Joined'}${_in(v)}$tries');
      case 'J':
        no('${_notJoined(v)}$tries');
      case 'a':
        yes('Got an address${_in(v)}');
      case 'A':
        no('No address given${_wait(v)}');
      case 'D' when brief && came('I'): // (what came before it says it all)
        continue;
      case 'D':
        no('${page < 0 ? 'It dropped us before an address came' : 'Then it dropped us'}${_num(v)}');
      // the DNS its lease named; of the others' names only what is new
      case 'd':
        if (page == 0) yes('DNS found the test page${_in(v)}');
      case 'l':
        final s = 'DNS gave a local address for $of';
        if (!local) r == NetRes.portal ? ask(s) : yes(s);
        local = true;
      case 'N':
        no('DNS did not answer${page < 1 ? '' : ' for $of$either'}${_wait(v, same)}');
      case 'E':
        no('DNS answered with an error for $of$too${_num(v)}');
      case 'Z':
        no('DNS had no address for $of$either');
      // what came of asking for the page
      case 'o':
        yes('$its ${page == 1 ? 'said yes' : 'loaded'}${_in(v)}');
      case 'r':
        ask('${page < 1 ? 'Sent' : '$its was sent'} to ${host.isEmpty ? 'another page' : host} instead${_after(v)}');
      case 'p':
        final what = page < 1 ? 'in its place' : 'for $of';
        ask(host.isEmpty ? 'Something else came $what${_after(v)}' : 'What came $what${_after(v)} leads to $host');
      case 'k':
        ask('It said to sign in first (511)${_after(v)}${host.isEmpty ? '' : ', at $host'}');
      case 'U':
        out.add((StepIs.not, '$its only sent us on within its own site${_after(v)}, which tells nothing'));
      case 'S':
        no('$its came back as an error$too${_num(v)}');
      case 'B':
        no('$its broke off$too${_after(v)}');
      case 'O':
        out.add((StepIs.not, '$its had other words than its own$too${_after(v)}, which tells nothing'));
      case 'X':
        no('What came for $of was no web answer$either');
      case 'V':
        no('$its did not ${page < 1 ? 'come' : 'answer'}$either${_wait(v, same)}');
      case 'Q':
        no('$its could not be asked for$either');
      case 'T':
        no('$its did not answer$either${_wait(v, same)}');
      case 'R':
        no('The connection to $of was refused$too');
      case 'W':
        no('No way out to $of$either${_num(v)}');
      default:
        continue; // (a step of firmware newer than this: what it led to is said all the same)
    }
    last = c;
    if (inPlace < 0 && 'rpk'.contains(c)) inPlace = page;
    if (page == 1) google = c;
    if (page == 0) {
      first = out.length - 1;
      took = v;
    }
  }

  if (isCut(r, why)) return out..add((StepIs.not, '${netCut(why)}: nothing learned'));
  switch (r) {
    case NetRes.inet when came('s'):
      so('internet for sure');
    case NetRes.inet when secure.isNotEmpty: // (the C5's own failure, or on the move no word of it in its time)
      yes('What came was as it should be: internet, but not proven');
    case NetRes.inet when last == 'o':
      so('internet');
    case NetRes.nouplink when came('I'):
      last == 'D' ? no('With a false certificate it is not the real internet') : so('not the real internet');
    case NetRes.nouplink when secure.isNotEmpty && !came('s') && last != 'D':
      last == 'M' ? no('The pages alone are no proof of internet') : so('the pages alone are no proof of internet');
    case NetRes.portal when last == 'r' || last == 'p' || last == 'k':
      so('a sign-in page');
    case NetRes.portal when inPlace == 0 && google == 'o':
      ask("It lets Google's check through, but not the test page: a sign-in page");
    case NetRes.portal when inPlace >= 0: // (Google's: and nothing came of the third)
      ask('Another page came in place of ${inPlace == 0 ? 'the test page' : "Google's check"}: a sign-in page');
    case NetRes.portal when local: // (no page came of it, the C5's "sent no page")
      ask('$_dnsLocal: a sign-in page');
    case NetRes.nouplink when last == 'o' && page == 1:
      so('alone it is no proof of internet');
    case NetRes.nouplink when page == 2 && last != 'D' && _failed.contains(last):
      so("Google's alone is no proof of internet");
    case NetRes.nouplink when page >= 0 && _failed.contains(last):
      so('no internet behind it');
    case NetRes.nodhcp when last == 'A':
      so('it lets you on but gives no connection');
    case NetRes.nodhcp || NetRes.nojoin when last == 'D' || last == 'J':
      so('no connection');
    case NetRes.nojoin when last == 'H' || last == 'F' || last == 'C':
      break; // (they say it themselves)
    default:
      if (out.isEmpty && r != NetRes.nojoin) {
        final given = r != NetRes.nodhcp;
        yes('Joined$tries${brief && given ? ', got an address' : ''}');
        if (!brief && given) yes('Got an address');
        if (n.dh && host.isNotEmpty) ask(_dnsLocal);
      }
      out.add(_resultOnly(r, why, host, tries, dns: n.dh));
  }
  return out;
}

/// What came of the secure connections [s]: the test page's server's, then Google's where that was asked for as well. A
/// line each, the one that settled it last (a server that proved who it is, else a false certificate), and one for the
/// two where both came to the same. [brief]: just what it came to where no server proved itself.
List<HowStep> _proof(List<(String, int?)> s, {required bool brief}) {
  final came = [for (final (c, _) in s) c].join(), two = s.length > 1;
  final a = s.first.$2, b = s.last.$2, t = a == null || b == null ? null : b > a ? b : a; // (the longer of the two)
  switch (came) {
    case 'II':
      return [(StepIs.no, 'A false certificate came for both servers${_after(t)}')];
    case 'KK':
      return [(StepIs.no, 'The secure connections to both servers failed${_after(t)}')];
    case 'LL' || 'KL' || 'LK' when brief || came == 'LL':
      return [(StepIs.no, 'No secure connection to either server${came == 'LL' ? _wait(t) : ''}')];
    case 'MM':
      return [(StepIs.not, 'The C5 could not check a certificate this time')];
  }
  HowStep line(String c, int? v, bool google) {
    final its = google ? "Google's server" : "The test page's server", of = google ? its : "the test page's server";
    final also = google && 'KL'.contains(came[0]), to = google ? ' to $its' : '';
    return switch (c) {
      's' => (StepIs.yes, two ? '$its proved who it is${_in(v)}' : 'Secure connection${_in(v)}, the server proved who it is'),
      'I' => (StepIs.no, 'A false certificate came${two && !brief ? ' for $of' : ''}${_after(v)}'),
      'K' => (StepIs.no, 'The secure connection$to failed${!also ? '' : v == null ? ' too' : ' too,'}${_after(v)}'),
      'L' => (StepIs.no, 'No secure connection$to${also ? ' either' : ''}${_wait(v, also)}'),
      _ => (StepIs.not, 'The C5 could not check ${google ? 'the certificate of $its' : 'a certificate'} this time'),
    };
  }

  final out = [for (final (i, (c, v)) in s.indexed) if (!brief || c == 'I' || !came.contains('I') || came.contains('s')) line(c, v, i == 1)];
  return came.startsWith('s') || came.startsWith('I') && !came.endsWith('s') ? out.reversed.toList() : out;
}

/// What decided it, from the result alone: no more than it says.
HowStep _resultOnly(NetRes r, String why, String host, String tries, {required bool dns}) {
  final said = why.isEmpty ? '' : '${why[0].toUpperCase()}${why.substring(1)}';
  return switch (r) {
    NetRes.inet => (StepIs.yes, 'The test page came back as it should: internet'),
    NetRes.portal when host.isNotEmpty => (StepIs.ask, 'The test page led to $host instead: a sign-in page'),
    NetRes.portal when dns => (StepIs.ask, '$_dnsLocal: a sign-in page'),
    NetRes.portal => (StepIs.ask, 'Something else came in place of the test page: a sign-in page'),
    NetRes.nouplink when why == 'only google answers' => (StepIs.no, "Only Google's check said yes: alone it is no proof of internet"),
    NetRes.nouplink when why == 'only plain pages' => (StepIs.no, 'No secure connection: the pages alone are no proof of internet'),
    NetRes.nouplink when why == 'false certificate' => (StepIs.no, 'A false certificate came: not the real internet'),
    NetRes.nouplink => (StepIs.no, '${said.isEmpty ? 'The test page did not come back as it should' : said}: no internet behind it'),
    NetRes.nodhcp when said.isEmpty || why == 'gave no address' => (StepIs.no, 'No address given: it lets you on but gives no connection'),
    _ => (StepIs.no, '${said.isEmpty ? 'The C5 did not get onto it' : said}${r == NetRes.nojoin ? tries : ''}: no connection'),
  };
}

const _dnsLocal = 'DNS gave local addresses for public names';
const _dns = 'dlNEZ'; // the steps that begin a page: its name's address
const _silent = 'NVT'; // nobody answered
const _failed = 'NEZUSBOXVQTRWD'; // a page that told nothing, or the network gone as it was asked for
const _secure = 'sIKLM'; // a server was to prove who it is

/// The letters and numbers of [how], a number not said null; none at all when it is not whole.
Iterable<(String, int?)> _steps(String how) => RegExp(r'^(?:[A-Za-z]\d*)+$').hasMatch(how)
    ? RegExp(r'([A-Za-z])(\d*)').allMatches(how).map((m) => (m[1]!, int.tryParse(m[2]!)))
    : const [];

/// Why a join came to nothing, by the driver's reason (netcheck_core.h nc_join_why, 0: no word from it).
String _notJoined(int? reason) => switch (reason) {
  null => 'The join came to nothing',
  0 || 201 || 212 => 'It was not heard any more',
  210 || 211 => 'It is not open any more',
  5 => 'It is full',
  2 || 4 => 'It did not answer the join ($reason)',
  _ => 'It refused the join ($reason)',
};

String _num(int? v) => v == null || v == 0 ? '' : ' ($v)';
String _s(int tenths) => '${(tenths / 10).toStringAsFixed(1)}\u00A0s'; // (never broken over two lines)

/// How long a step took; '' when that is not said.
String _in(int? t) => t == null ? '' : t == 0 ? ' at once' : ' in ${_s(t)}';
String _after(int? t) => t == null ? '' : t == 0 ? ' at once' : ' after ${_s(t)}';

/// How long it was waited for in vain, after "either" behind a comma; '' too when there was no wait.
String _wait(int? t, [bool comma = false]) => t == null || t == 0 ? '' : '${comma ? ',' : ''} in ${_s(t)}';
