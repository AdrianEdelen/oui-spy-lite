// FREEDRIVER: how a Recon knows that a network has internet, or that it has not (data/net_how.dart): the steps of its
// check, as the C5 wrote them down, in plain words, each with its time, the last one what decided it. From a Recon
// with older firmware, or kept on the phone since then: no more than the result itself says, never nothing. And the
// letters are the firmware's: every one it writes has its words, and every way a check can go that the firmware's own
// test runs through (test/host/netcheck_run_test.cpp) ends in what was found. Every name and host here is made up.
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/net_finder.dart';
import 'package:ouispy_mesh/data/net_how.dart';

/// What is told of a network whose NET line has [j] in it, a line a step, how it came out before it: + it came to
/// something, - it did not, > a sign-in page in its place, . nothing to go by.
List<String> _told(Map<String, dynamic> j, {bool brief = false}) {
  final f = NetFinder(persist: false, clock: () => 1790000000)
    ..line('NET ${jsonEncode({'mac': 'aa:bb:cc:00:00:01', 'ssid': 'Harbor', 'ch': 6, 'rssi': -61, 'res': '', 'adv': '', 'age': 0, ...j})}');
  return [for (final (c, s) in netHow(f.nets.values.single, brief: brief)) '${switch (c) { StepIs.yes => '+', StepIs.no => '-', StepIs.ask => '>', _ => '.' }} ${s.replaceAll('\u00A0', ' ')}'];
}

const _fw = '../firmware/oui-spy-recon-blue';

void main() {
  group('each step of the check, and what decided it', () {
    const on = ['+ Heard again in 0.1 s', '+ Joined in 0.3 s', '+ Got an address in 0.2 s'], found = '+ DNS found the test page at once';

    test('internet: the test page and Google\'s check, asked for at the same moment, one line for both', () {
      expect(_told({'res': 'inet', 'ms': 890, 'tries': 1, 'how': 'h1j3a2d0o1d0o2'}), [...on, found, '+ The test page and Google\'s check both loaded in 0.2 s: internet']);
      // on a small screen the first two are one
      expect(_told({'res': 'inet', 'how': 'h1j3a2d0o2d0o1'}, brief: true), [
        '+ Heard again, joined in 0.3 s',
        '+ Got an address in 0.2 s',
        found,
        '+ The test page and Google\'s check both loaded in 0.2 s: internet',
      ]);
    });

    test('internet: the test page alone, Google\'s check late or not to be had', () {
      expect(_told({'res': 'inet', 'how': 'h1j3a2d0o2'}), [...on, found, '+ The test page loaded in 0.2 s: internet']);
      expect(_told({'res': 'inet', 'how': 'h1j3a2d0o2d0R1'}).skip(4), ['+ The test page loaded in 0.2 s', '- The connection to Google\'s check was refused', '+ The test page came back as it should: internet']);
    });

    test('internet: the test page tells nothing; Google\'s check and a second test page agree', () {
      expect(_told({'res': 'inet', 'how': 'h1j3a2d0S503d0o2d1o4'}), [
        ...on,
        found,
        '- The test page came back as an error (503)',
        '+ Google\'s check said yes in 0.2 s',
        '+ The second test page loaded in 0.4 s: internet',
      ]);
      String third(String how) => _told({'res': 'inet', 'how': how})[4];
      expect(third('h1j3a2d0U3d0o3d0o3'), '. The test page only sent us on within its own site after 0.3 s, which tells nothing');
      expect(third('h1j3a2d0O2d0o2d0o2'), '. The test page had other words than its own after 0.2 s, which tells nothing');
      expect(third('h1j3a2d0T7d0o2d0o2'), '- The test page did not answer in 0.7 s');
    });

    test('a sign-in page by a redirect, and where it leads', () {
      expect(_told({'res': 'portal', 'host': 'portal.example.net', 'tries': 2, 'how': 'h1j14a2d0r2d0r1'}), [
        '+ Heard again in 0.1 s',
        '+ Joined in 1.4 s, 2 tries',
        '+ Got an address in 0.2 s',
        found,
        '> Sent to portal.example.net instead after 0.2 s, for Google\'s check too: a sign-in page',
      ]);
      expect(_told({'res': 'portal', 'how': 'h1j3a2d0r2d0r2'}).last, '> Sent to another page instead after 0.2 s, for Google\'s check too: a sign-in page', reason: 'one that names no host');
      expect(_told({'res': 'portal', 'host': 'portal.example.net', 'how': 'h1j3a2d0r2d0r1'}, brief: true), [
        '+ Heard again, joined in 0.3 s',
        '+ Got an address in 0.2 s',
        found,
        '> Sent to portal.example.net instead after 0.2 s: a sign-in page',
      ], reason: 'on a small screen');
      expect(_told({'res': 'portal', 'host': 'portal.example.net', 'how': 'h1j3a2d0r2'}).last, '> Sent to portal.example.net instead after 0.2 s: a sign-in page', reason: 'Google\'s check not waited for');
    });

    test('a sign-in page in place of the test page, or the network\'s own word for it', () {
      String last(String how, [String? host]) => _told({'res': 'portal', 'host': ?host, 'how': how}).last;
      const too = ', for Google\'s check too: a sign-in page';
      expect(last('h1j3a2d0p3d0p3', 'login.example'), '> What came in its place after 0.3 s leads to login.example$too');
      expect(last('h1j3a2d0p3d0p3'), '> Something else came in its place after 0.3 s$too');
      expect(last('h1j3a2d0k3d0k3'), '> It said to sign in first (511) after 0.3 s$too');
      expect(last('h1j3a2d0k3d0k3', 'login.example'), '> It said to sign in first (511) after 0.3 s, at login.example$too');
      expect(last('h1j3a2d0V30d0p3'), '> Something else came for Google\'s check after 0.3 s: a sign-in page');
      expect(_told({'res': 'portal', 'host': 'login.example', 'how': 'h1j3a2d0r2d0p2'}).skip(4), [
        '> Sent to login.example instead after 0.2 s',
        '> What came for Google\'s check after 0.2 s leads to login.example: a sign-in page',
      ], reason: 'each its own way: a line each');
    });

    test('a sign-in page that lets Google\'s check through', () {
      expect(_told({'res': 'portal', 'host': 'login.example', 'how': 'h1j3a2d0r2d0o2'}), [
        ...on,
        found,
        '> Sent to login.example instead after 0.2 s',
        '+ Google\'s check said yes in 0.2 s',
        '> It lets Google\'s check through, but not the test page: a sign-in page',
      ]);
      expect(_told({'res': 'portal', 'host': 'login.example', 'how': 'h1j3a2d0r2d0S503'}).last, '> Another page came in place of the test page: a sign-in page');
    });

    test('another page in place of Google\'s check alone: the second test page settles it', () {
      expect(_told({'res': 'portal', 'host': 'login.example', 'how': 'h1j3a2d0o2d0r2d0r3'}), [
        ...on,
        found,
        '+ The test page loaded in 0.2 s',
        '> Google\'s check was sent to login.example instead after 0.2 s',
        '> The second test page was sent to login.example instead after 0.3 s: a sign-in page',
      ]);
      expect(_told({'res': 'inet', 'how': 'h1j3a2d0o2d0p2d0o2'}).skip(5), ['> Something else came for Google\'s check after 0.2 s', '+ The second test page loaded in 0.2 s: internet']);
      // nothing from that one: a sign-in page, to be safe
      expect(_told({'res': 'portal', 'host': 'login.example', 'how': 'h1j3a2d0o2d0r2d0V41'}).last, '> Another page came in place of Google\'s check: a sign-in page');
    });

    test('a sign-in page by the DNS: local addresses for public names, said once', () {
      expect(_told({'res': 'portal', 'dh': 1, 'why': 'sent no page', 'how': 'h1j3a2l0T30l0T30'}), [
        ...on,
        '> DNS gave a local address for the test page',
        '- The test page did not answer in 3.0 s',
        '- Google\'s check did not answer either, in 3.0 s',
        '> DNS gave local addresses for public names: a sign-in page',
      ]);
      expect(_told({'res': 'portal', 'dh': 1, 'host': 'login.example', 'how': 'h1j3a2l0r3l0r3'}).skip(3), [
        '> DNS gave a local address for the test page',
        '> Sent to login.example instead after 0.3 s, for Google\'s check too: a sign-in page',
      ]);
      // a box with no internet that answers the test pages itself
      expect(_told({'res': 'portal', 'dh': 1, 'why': 'sent no page', 'how': 'h1j3a2E3l0o1'}).skip(3), [
        '- DNS answered with an error for the test page (3)',
        '> DNS gave a local address for Google\'s check',
        '+ Google\'s check said yes in 0.1 s',
        '> DNS gave local addresses for public names: a sign-in page',
      ]);
      expect(_told({'res': 'portal', 'dh': 1, 'why': 'sent no page', 'how': 'h1j3a2d0R1d0o2l0o2'}).last, '> DNS gave local addresses for public names: a sign-in page');
      expect(_told({'res': 'inet', 'dh': 1, 'how': 'h1j3a2l0o3l0o3'})[3], '+ DNS gave a local address for the test page', reason: 'the page itself came all the same: no sign-in');
    });

    test('no internet: only Google\'s check says yes', () {
      expect(_told({'res': 'nouplink', 'why': 'only google answers', 'how': 'h1j3a2d0S503d0o3d0V41'}).skip(5), [
        '+ Google\'s check said yes in 0.3 s',
        '- The second test page did not answer in 4.1 s: Google\'s alone is no proof of internet',
      ]);
      expect(_told({'res': 'nouplink', 'why': 'only google answers', 'how': 'h1j3a2d0V30d0o3'}).last, '+ Google\'s check said yes in 0.3 s: alone it is no proof of internet', reason: 'no time left for another');
    });

    test('no internet: its DNS does not answer', () {
      expect(_told({'res': 'nouplink', 'why': 'DNS does not answer', 'how': 'h1j3a2N30N30'}), [
        ...on,
        '- DNS did not answer in 3.0 s',
        '- DNS did not answer for Google\'s check either, in 3.0 s: no internet behind it',
      ]);
    });

    test('no internet: every other way a page can fail to come', () {
      for (final (how, want) in [
        ('E3E3', ['- DNS answered with an error for the test page (3)', '- DNS answered with an error for Google\'s check too (3): no internet behind it']),
        ('Z1Z1', ['- DNS had no address for the test page', '- DNS had no address for Google\'s check either: no internet behind it']),
        ('d0T30d0T30', [found, '- The test page did not answer in 3.0 s', '- Google\'s check did not answer either, in 3.0 s: no internet behind it']),
        ('d0R1d0R1', [found, '- The connection to the test page was refused', '- The connection to Google\'s check was refused too: no internet behind it']),
        ('d0W118d0W118', [found, '- No way out to the test page (118)', '- No way out to Google\'s check either (118): no internet behind it']),
        ('d0Q1d0Q1', [found, '- The test page could not be asked for', '- Google\'s check could not be asked for either: no internet behind it']),
        ('d0B41d0X3', [found, '- The test page broke off after 4.1 s', '- What came for Google\'s check was no web answer: no internet behind it']),
        ('d0V41d0S500', [found, '- The test page did not come in 4.1 s', '- Google\'s check came back as an error (500): no internet behind it']),
        ('d0T30N30D8', [found, '- The test page did not answer in 3.0 s', '- DNS did not answer for Google\'s check either, in 3.0 s', '- Then it dropped us (8): no internet behind it']),
      ]) {
        expect(_told({'res': 'nouplink', 'why': 'made up', 'how': 'h1j3a2$how'}).skip(3), want, reason: how);
      }
    });

    group('pressed: a server has to prove who it is too', () {
      const pages = '+ The test page and Google\'s check both loaded in 0.2 s';
      const plain = 'the pages alone are no proof of internet', google = 'Google\'s server', first = 'the test page\'s server';
      /// What is told after the first four steps, the pages right and the proof so.
      List<String> then(String res, String proof, {String? why, bool brief = false}) =>
          _told({'res': res, 'why': ?why, 'how': 'h1j3a2d0o2d0o2$proof'}, brief: brief).skip(brief ? 4 : 5).toList();

      test('it did: internet for sure, said last, whichever of the two it was', () {
        expect(_told({'res': 'inet', 'ms': 900, 'tries': 1, 'how': 'h1j3a2d0o2d0o2s3'}), [...on, found, pages, '+ Secure connection in 0.3 s, the server proved who it is: internet for sure']);
        expect(then('inet', 'K2s2'), ['- The secure connection failed after 0.2 s', '+ $google proved who it is in 0.2 s: internet for sure']);
        expect(then('inet', 'L30s2', brief: true), ['- No secure connection in 3.0 s', '+ $google proved who it is in 0.2 s: internet for sure']);
        expect(then('inet', 'I2s2'), ['- A false certificate came for $first after 0.2 s', '+ $google proved who it is in 0.2 s: internet for sure']);
        expect(then('inet', 's18K2'), ['- The secure connection to $google failed after 0.2 s', '+ The test page\'s server proved who it is in 1.8 s: internet for sure']);
        expect(_told({'res': 'inet', 'how': 'h1j3a2d0T17s2'}).skip(4), ['- The test page did not answer in 1.7 s', '+ Secure connection in 0.2 s, the server proved who it is: internet for sure'], reason: 'a network for secure connections alone');
      });

      test('it did not, and that says nothing of the network: internet, but not proven', () {
        const so = '+ What came was as it should be: internet, but not proven';
        expect(then('inet', 'M0M0'), ['. The C5 could not check a certificate this time', so]);
        expect(then('inet', 'L4'), ['- No secure connection in 0.4 s', so], reason: 'on the move');
        expect(then('inet', 'K2M0'), ['- The secure connection failed after 0.2 s', '. The C5 could not check the certificate of $google this time', so]);
        expect(_told({'res': 'inet', 'how': 'h1j3a2d0S503d0o2d1o4M0M0'}).last, so, reason: 'the test page was not among what came');
      });

      test('nobody did: the pages alone are no proof', () {
        expect(then('nouplink', 'K2K4', why: 'only plain pages'), ['- The secure connections to both servers failed after 0.4 s: $plain']);
        expect(then('nouplink', 'L41L30', why: 'only plain pages'), ['- No secure connection to either server in 4.1 s: $plain']);
        expect(then('nouplink', 'K2L30', why: 'only plain pages'), ['- The secure connection failed after 0.2 s', '- No secure connection to $google either, in 3.0 s: $plain']);
        expect(then('nouplink', 'L30K2', why: 'only plain pages'), ['- No secure connection in 3.0 s', '- The secure connection to $google failed too, after 0.2 s: $plain']);
        expect(then('nouplink', 'L30K2', why: 'only plain pages', brief: true), ['- No secure connection to either server: $plain'], reason: 'on a small screen');
        // known for it before, and the C5 could not check it this time
        expect(then('nouplink', 'M0M0', why: 'only plain pages'), ['. The C5 could not check a certificate this time', '- The pages alone are no proof of internet']);
        expect(then('nouplink', 'M0K2', why: 'only plain pages'), ['. The C5 could not check a certificate this time', '- The secure connection to $google failed after 0.2 s: $plain']);
        expect(then('nouplink', 'L4D8', why: 'dropped us (8)'), ['- No secure connection in 0.4 s', '- Then it dropped us (8): no internet behind it']);
      });

      test('somebody else in its place: not the real internet, said last', () {
        const other = 'not the real internet', why = 'false certificate';
        expect(then('nouplink', 'I2I3', why: why), ['- A false certificate came for both servers after 0.3 s: $other']);
        expect(then('nouplink', 'I2K2', why: why), ['- The secure connection to $google failed after 0.2 s', '- A false certificate came for $first after 0.2 s: $other']);
        expect(then('nouplink', 'M0I2', why: why), ['. The C5 could not check a certificate this time', '- A false certificate came for $google after 0.2 s: $other']);
        expect(then('nouplink', 'I2L2D8', why: why), [
          '- No secure connection to $google in 0.2 s',
          '- A false certificate came for $first after 0.2 s',
          '- Then it dropped us (8)',
          '- With a false certificate it is $other',
        ]);
        for (final how in ['I2K2', 'K1I2', 'M0I2', 'I2L2D8']) {
          expect(then('nouplink', how, why: why, brief: true), ['- A false certificate came after 0.2 s: $other'], reason: 'on a small screen: $how');
        }
      });

      test('the times left out: the same without them', () {
        expect(_told({'res': 'inet', 'how': 'hjadodos'}).last, '+ Secure connection, the server proved who it is: internet for sure');
        expect(_told({'res': 'nouplink', 'why': 'only plain pages', 'how': 'hjadodoLL'}).last, '- No secure connection to either server: $plain');
        expect(_told({'res': 'nouplink', 'why': 'only plain pages', 'how': 'hjadodoLK'}).last, '- The secure connection to $google failed too: $plain');
      });
    });

    test('a scanner from before: example.com, Google\'s and Apple\'s, one after the other, told the same way', () {
      expect(_told({'res': 'inet', 'ms': 2310, 'tries': 1, 'how': 'h1j3a12d1o5'}), [
        '+ Heard again in 0.1 s',
        '+ Joined in 0.3 s',
        '+ Got an address in 1.2 s',
        '+ DNS found the test page in 0.1 s',
        '+ The test page loaded in 0.5 s: internet',
      ]);
      expect(_told({'res': 'portal', 'host': 'login.example', 'how': 'h1j3a12d0r3'}).last, '> Sent to login.example instead after 0.3 s: a sign-in page');
      expect(_told({'res': 'portal', 'host': 'login.example', 'how': 'h1j3a12d0S503d0o3d0r3'}).last, '> The second test page was sent to login.example instead after 0.3 s: a sign-in page');
    });

    test('no address given', () {
      expect(_told({'res': 'nodhcp', 'why': 'gave no address', 'ms': 9450, 'how': 'h1j3A90'}), [
        '+ Heard again in 0.1 s',
        '+ Joined in 0.3 s',
        '- No address given in 9.0 s: it lets you on but gives no connection',
      ]);
    });

    test('dropped before an address came: joined once more, and how that went', () {
      expect(_told({'res': 'inet', 'tries': 2, 'how': 'h1j3D7j5a9d0o2d0o2'}).sublist(1, 5), [
        '+ Joined in 0.3 s',
        '- It dropped us before an address came (7)',
        '+ Joined again in 0.5 s',
        '+ Got an address in 0.9 s',
      ]);
      expect(_told({'res': 'nodhcp', 'why': 'dropped us (7)', 'tries': 2, 'how': 'h1j3D7j5D7'}).last, '- It dropped us before an address came (7): no connection');
      expect(_told({'res': 'nojoin', 'why': 'join refused (17)', 'tries': 2, 'how': 'h1j3D7J17'}).last, '- It refused the join (17): no connection', reason: 'the tries are of both joins');
      expect(_told({'res': 'nouplink', 'why': 'dropped us (8)', 'tries': 2, 'how': 'h1j9a2d0T10d0T10D8'})[1], '+ Joined in 0.9 s, 2 tries', reason: 'dropped later: the tries are this join\'s');
    });

    test('the join refused, unanswered, or the network full, closed or out of reach', () {
      expect(_told({'res': 'nojoin', 'why': 'join refused (203)', 'tries': 3, 'how': 'h1J203'}), ['+ Heard again in 0.1 s', '- It refused the join (203), 3 tries: no connection']);
      for (final (reason, want) in [
        (2, 'It did not answer the join (2)'),
        (5, 'It is full'),
        (210, 'It is not open any more'),
        (0, 'It was not heard any more'),
        (201, 'It was not heard any more'),
      ]) {
        expect(_told({'res': 'nojoin', 'tries': 1, 'how': 'h1J$reason'}).last, '- $want: no connection');
      }
    });

    test('not tried at all: not heard, too faint, or not on its channel', () {
      for (final (how, want) in [('H6', 'Not heard again in 0.6 s: not tried'), ('F1', 'Heard again, but too faint by now: not tried'), ('C0', 'The C5 could not go to its channel: not tried')]) {
        expect(_told({'res': 'nojoin', 'why': 'not heard any more', 'how': how}), ['- $want']);
      }
    });

    test('cut short on the move: how far it got, and that it says nothing of the network', () {
      Map<String, dynamic> cut(String why, String how) => {'last': 'nojoin', 'lastage': 0, 'why': why, 'how': how};
      expect(_told(cut('drove past it', 'h1j3A39')), ['+ Heard again in 0.1 s', '+ Joined in 0.3 s', '- No address given in 3.9 s', '. Drove past it: nothing learned']);
      expect(_told(cut('no answer in time', 'h1j3a2d0T27d0T27')).last, '. Ran out of time: nothing learned');
      expect(_told(cut('drove past it', '')), ['. Drove past it: nothing learned'], reason: 'from an older Recon');
    });

    test('times the C5 had no room for are left out, the steps stay', () {
      expect(_told({'res': 'portal', 'host': 'login.example', 'how': 'h1j3a2dS503dodr'}), [
        ...on,
        '+ DNS found the test page',
        '- The test page came back as an error (503)',
        '+ Google\'s check said yes',
        '> The second test page was sent to login.example instead: a sign-in page',
      ]);
      expect(_told({'res': 'inet', 'how': 'h1j3a2d0o2do'}).last, '+ The test page and Google\'s check both loaded: internet');
      expect(_told({'res': 'nouplink', 'why': 'DNS does not answer', 'how': 'hjaNN'}), [
        '+ Heard again',
        '+ Joined',
        '+ Got an address',
        '- DNS did not answer',
        '- DNS did not answer for Google\'s check either: no internet behind it',
      ]);
    });
  });

  group('from a Recon with older firmware, or kept since then: what the result itself says', () {
    for (final (what, j, want) in <(String, Map<String, dynamic>, List<String>)>[
      ('internet', {'res': 'inet', 'ms': 1900, 'tries': 2}, ['+ Joined, 2 tries', '+ Got an address', '+ The test page came back as it should: internet']),
      ('a sign-in page', {'res': 'portal', 'host': 'login.example'}, ['+ Joined', '+ Got an address', '> The test page led to login.example instead: a sign-in page']),
      ('a sign-in page that names no host', {'res': 'portal'}, ['+ Joined', '+ Got an address', '> Something else came in place of the test page: a sign-in page']),
      ('a sign-in page by the DNS alone', {'res': 'portal', 'dh': 1}, ['+ Joined', '+ Got an address', '> DNS gave local addresses for public names: a sign-in page']),
      (
        'a sign-in page, and a DNS that leads to it',
        {'res': 'portal', 'dh': 1, 'host': 'login.example'},
        ['+ Joined', '+ Got an address', '> DNS gave local addresses for public names', '> The test page led to login.example instead: a sign-in page'],
      ),
      ('no internet', {'res': 'nouplink', 'why': 'DNS does not answer'}, ['+ Joined', '+ Got an address', '- DNS does not answer: no internet behind it']),
      ('no internet, Google\'s alone', {'res': 'nouplink', 'why': 'only google answers'}, ['+ Joined', '+ Got an address', '- Only Google\'s check said yes: alone it is no proof of internet']),
      ('no internet, no proof', {'res': 'nouplink', 'why': 'only plain pages'}, ['+ Joined', '+ Got an address', '- No secure connection: the pages alone are no proof of internet']),
      ('no internet, an impostor', {'res': 'nouplink', 'why': 'false certificate'}, ['+ Joined', '+ Got an address', '- A false certificate came: not the real internet']),
      ('no internet, why not said', {'res': 'nouplink'}, ['+ Joined', '+ Got an address', '- The test page did not come back as it should: no internet behind it']),
      ('no address', {'res': 'nodhcp', 'why': 'gave no address'}, ['+ Joined', '- No address given: it lets you on but gives no connection']),
      ('dropped before an address', {'res': 'nodhcp', 'why': 'dropped us (7)', 'tries': 2}, ['+ Joined, 2 tries', '- Dropped us (7): no connection']),
      ('the join refused', {'res': 'nojoin', 'why': 'join refused (203)', 'tries': 3}, ['- Join refused (203), 3 tries: no connection']),
      ('no connection, why not said', {'res': 'nojoin'}, ['- The C5 did not get onto it: no connection']),
    ]) {
      test(what, () => expect(_told(j), want));
    }

    test('never nothing, and no time or page it does not say; only heard so far: nothing to tell', () {
      for (final r in ['inet', 'portal', 'nouplink', 'nodhcp', 'nojoin']) {
        for (final brief in [false, true]) {
          final l = _told({'res': r, 'ms': 2310}, brief: brief);
          expect(l, isNotEmpty, reason: r);
          expect(l.join(' '), isNot(matches(RegExp(r'\d s\b|Google'))), reason: r);
        }
      }
      expect(_told({'res': 'inet'}, brief: true), ['+ Joined, got an address', '+ The test page came back as it should: internet']);
      expect(_told({}), isEmpty);
      expect(_told({'adv': 'portal'}), isEmpty, reason: 'its beacon\'s word alone is no check');
    });

    test('a later try that did not get on changes nothing of how the result is known, nor lends it its reason', () {
      expect(_told({'res': 'nouplink', 'how': 'h1j3a2N30N30', 'last': 'nojoin', 'lastage': 0, 'why': 'it is full', 'age': 900}).last, '- DNS did not answer for Google\'s check either, in 3.0 s: no internet behind it');
      expect(_told({'res': 'nouplink', 'last': 'nojoin', 'lastage': 0, 'why': 'it is full', 'age': 900}).last, '- The test page did not come back as it should: no internet behind it');
    });
  });

  // (firmware from before the steps tells none: nothing to hold these words against until this tree has the newer one)
  final tells = File('$_fw/lib/recon_shell/src/netcheck_core.h').readAsStringSync().contains('nc_page_step');
  group('the letters are the firmware\'s', skip: tells ? false : 'this tree\'s firmware does not tell the steps of a check yet', () {
    test('every step it writes down has its words; a step of firmware newer than this is left out, the rest told', () {
      final core = File('$_fw/lib/recon_shell/src/netcheck_core.h').readAsStringSync();
      final c5 = File('$_fw/sky-spy-c5/src/netcheck.cpp').readAsStringSync();
      final letters = {
        for (final m in RegExp(r"(?:did_step\(|nc_how_(?:n|ms)\(s_how, |page_over\(k, \w+, |\.step\[0\] = )(?:[\w.]+ \? '(\w)' : )?'(\w)'").allMatches(c5)) ...[?m[1], m[2]!],
        for (final m in RegExp(r"'(\w)'").allMatches(RegExp(r'char nc_page_step\(.*?\n\}', dotAll: true).firstMatch(core)![0]!)) m[1]!,
        for (final m in RegExp(r"'(\w)'").allMatches(RegExp(r'char k_step\[\] = \{(.*?)\}').firstMatch(c5)![1]!)) m[1]!,
      };
      expect((letters.toList()..sort()).join(), 'ABCDEFHIJKLMNOQRSTUVWXZadhjkloprs');
      final reasons = RegExp(r'strchr\("(\w+)", step\)').firstMatch(core)![1]!;
      for (final l in letters) {
        final s = _told({'res': 'nouplink', 'how': '${l}15'}).first;
        expect(s, isNot('+ Joined'), reason: '$l: not told, the result alone');
        // the number: a reason, a code or a status, not a time, and the other way round
        expect(s, isNot(contains(reasons.contains(l) ? '1.5 s' : '(15)')), reason: l);
      }
      expect(_told({'res': 'inet', 'how': 'h1j3a2y7d0o2d0o2'}), _told({'res': 'inet', 'how': 'h1j3a2d0o2d0o2'}));
      expect(_told({'res': 'inet', 'how': 'h1j3a2d0y5'}).last, '+ The test page came back as it should: internet', reason: 'a way to internet this does not know');
      for (final bad in ['?', 'h1 j3', '3h', 'h1j3a2d0o2d0o2}']) {
        expect(_told({'res': 'inet', 'how': bad}), ['+ Joined', '+ Got an address', '+ The test page came back as it should: internet'], reason: bad);
      }
    });

    test('every check the firmware\'s own test runs ends in what was found, each step told', () {
      final run = File('$_fw/test/host/netcheck_run_test.cpp').readAsStringSync(), core = File('$_fw/lib/recon_shell/src/netcheck_core.h').readAsStringSync();
      // standing(what, network, res, why, host, how), driving(what, network, res, why, how), pressed(the same)
      final all = RegExp(r'"(inet|portal|nouplink|nodhcp|nojoin)",\s*(?:"([^"]*)"|(NC_WHY_[A-Z]+)),\s*(?:"([^"]*)",\s*)?"((?:[A-Za-z]\d+)+)"\)').allMatches(run).toList();
      expect(all.length, greaterThan(100));
      expect(all.where((m) => m[5]!.contains(RegExp('[sIKLM]'))).length, greaterThan(25), reason: 'the ones with a proof, or none');
      for (final m in all) {
        String text(String? s) => s == null || s == '-' ? '' : s;
        final res = m[1]!, why = m[3] == null ? text(m[2]) : RegExp('#define ${m[3]} +"([^"]+)"').firstMatch(core)![1]!, host = text(m[4]), how = m[5]!;
        final cut = isCut(NetRes.nojoin, why);
        List<String> tell(bool brief) => _told({if (cut) ...{'last': res, 'lastage': 0} else 'res': res, 'why': why, 'host': host, 'how': how, if (how.contains('l')) 'dh': 1}, brief: brief);
        final l = tell(false), small = tell(true);
        final said = '$res, $why, $how: ${l.join(' / ')}';
        for (final last in [l.last, small.last]) {
          expect(last, switch (res) {
            'inet' when how.contains('s') => allOf(startsWith('+'), endsWith(': internet for sure')),
            'inet' when how.contains(RegExp('[IKLM]')) => allOf(startsWith('+'), endsWith(': internet, but not proven')),
            'inet' => allOf(startsWith('+'), endsWith(': internet')),
            'portal' => allOf(startsWith('>'), endsWith(': a sign-in page')),
            'nouplink' when how.contains('I') => allOf(startsWith('-'), endsWith(' not the real internet')),
            'nouplink' => allOf(startsWith('-'), matches(r': no internet behind it$| (?:is|are) no proof of internet$')),
            'nodhcp' => allOf(startsWith('-'), matches(r'no connection$')),
            _ when cut => startsWith('. '),
            _ => allOf(startsWith('-'), matches(r': no connection$|: not tried$')),
          }, reason: said);
        }
        expect(small.length, lessThanOrEqualTo(l.length), reason: said);
        expect(l.join('\n'), contains(host), reason: said);
        // (a later page's DNS is told only where it went wrong, a local address once; the test page and Google's check, both
        // the same, in one line)
        final untold = RegExp('[dlNEZ]').allMatches(how).skip(1).where((m) => m[0] == 'd').length;
        // (a proof: the two servers alike, in one line as well)
        final both = (how.contains(RegExp(r'a\d+(?:d\d+([orpk])\d+d\d+\1|l\d+([orpk])\d+[dl]\d+\2)')) ? 1 : 0) + (how.contains(RegExp(r'([IKLM])\d+\1')) ? 1 : 0);
        final steps = RegExp('[A-Za-z]').allMatches(how).length - untold - (how.contains(RegExp('l.*l')) ? 1 : 0) - both;
        expect(l.length, inInclusiveRange(steps, steps + 1), reason: '$steps: $said');
      }
    });
  });
}
