// Who the Recon and this app owe: the people thanked, the shout-outs, and the open-source work
// they build on. On a page of their own ([CreditsView]), a row at the bottom of Settings away
// ([CreditsEntry]; the user, 2026-12-04: "make credits, shoutouts a clickable page on the bottom
// so its not on main settings area"); from 2026-11-25 to then they were Settings' last box.
// Every one is a row of the same shape (2026-11-27: "smaller/nicer/more uniform"): the name in
// the accent and what for, then their links as icons in three columns on the right (website,
// account, GitHub), so the same kind of link is always in the same place. Flat, no glow. The
// thanks are the public README's and both flashers' (app/public/README.md, app/public/flasher/,
// the Unified Blue flasher): change one, change all of them.
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:url_launcher/url_launcher.dart';

import '../main.dart';
import '../theme.dart';

class Credit {
  const Credit(this.name, this.what, {this.links = const [], this.named, this.end = ''});

  /// Who, or which project.
  final String name;

  /// What follows the name, its own punctuation first, as the README has it.
  final String what;

  /// Where they are, each a tap away: (what it is, its URL). A website by its name, an account
  /// by its platform. Each one checked to be theirs (2026-11-25: their own pages link each
  /// other); none where none could be (dz_az). At most one of each kind ([linkKind]).
  final List<(String, String)> links;

  /// A link the sentence itself names (NitekryDPaul's OUI collection), in the text after
  /// [what], then [end].
  final (String, String)? named;
  final String end;
}

/// The thanks, word for word the README's, in the user's order (2026-11-25: "wigle first then
/// niterkry then cyber tigetr then deflockjoplin"); Joe, then Konrad ("Thank konrad as well"),
/// then Hard Hat Brigade (2026-12-04: "also lets thank hardhat brigade too in there"), after.
const thanks = <Credit>[
  Credit(
    'WiGLE',
    ', the wardriving database the app uploads to.',
    links: [('wigle.net', 'https://wigle.net'), ('Mastodon', 'https://defcon.social/@WiGLEnet'), ('GitHub', 'https://github.com/wiglenet')],
  ),
  Credit(
    'NitekryDPaul',
    ', for the many OUI submissions: ',
    named: ('nite-oui-collection', 'https://github.com/nitekry/nite-oui-collection'),
    end: '.',
    links: [('X', 'https://x.com/NitekryDPaul'), ('GitHub', 'https://github.com/nitekry')],
  ),
  Credit(
    'cybertiger',
    ' at the EFF.',
    links: [('eff.org', 'https://www.eff.org'), ('Bluesky', 'https://bsky.app/profile/cooperq.com'), ('GitHub', 'https://github.com/cooperq')],
  ),
  Credit(
    'DeFlock Joplin',
    ', for the wildcard probe-request detection research.',
    links: [('deflockjoplin.today', 'https://deflockjoplin.today'), ('Bluesky', 'https://bsky.app/profile/deflockjoplin.bsky.social')],
  ),
  Credit('Joe “The Mayor” Helle', ', for help with the Android app.', links: [('X', 'https://x.com/joehelle'), ('GitHub', 'https://github.com/dievus')]),
  Credit(
    'Konrad Iturbe (KonradIT)',
    ", for the C5VRX link mode the Recon's FPV video runs on.",
    links: [('konraditurbe.dev', 'https://konraditurbe.dev'), ('Bluesky', 'https://bsky.app/profile/konraditurbe.dev'), ('GitHub', 'https://github.com/KonradIT')],
  ),
  // hardhat.rocks links these two accounts (and Mastodon, Bluesky and YouTube), 2026-12-04
  Credit(
    'Hard Hat Brigade',
    ', the hard hat hackers of DEF CON.',
    links: [('hardhat.rocks', 'https://hardhat.rocks'), ('X', 'https://x.com/hardhatbrigade'), ('GitHub', 'https://github.com/HardHatBrigade')],
  ),
];

/// The shout-outs after the thanks.
const shoutOuts = <Credit>[
  Credit('the wrew', '', links: [('Mastodon', 'https://masto.hackers.town/@Wrewdison'), ('wrewtopia.com', 'https://wrewtopia.com')]),
  Credit('dz_az', ''),
  Credit('h4d35x0', '', links: [('GitHub', 'https://github.com/h4d35x0'), ('h4d35x0.com', 'https://h4d35x0.com')]),
  Credit('Luke Switzer', '', links: [('GitHub', 'https://github.com/lukeswitz'), ('rootdowndigital.com', 'https://rootdowndigital.com')]),
];

/// The open-source work the Recon builds on. Out of the app from 2026-11-20 (the user: "we will
/// put that somewhere later") to 2026-11-25, when the bottom of Settings became that place.
const credits = <Credit>[
  Credit('OUI-APEX', ', signature catalog by Luke Switzer. MIT', links: [('GitHub', 'https://github.com/lukeswitz/oui-spy-unified-blue')]),
  Credit('C5VRX', ', created by Twotoz: 5.8 GHz FPV video on the ESP32-C5. GPL-3.0', links: [('github.com/Twotoz/C5VRX', 'https://github.com/Twotoz/C5VRX')]),
  Credit(
    'C5VRX, KonradIT fork',
    ": Konrad Iturbe (KonradIT)'s fork of C5VRX added link mode and the T-Embed display. GPL-3.0",
    links: [('github.com/KonradIT/C5VRX', 'https://github.com/KonradIT/C5VRX')],
  ),
  Credit(
    'ESP-SDR',
    ', by ESPARGOS (Florian Euchner, Zoltan Doczi and contributors): raw I/Q capture on ESP32 radios. GPL-3.0',
    links: [('github.com/ESPARGOS/esp-sdr', 'https://github.com/ESPARGOS/esp-sdr')],
  ),
];

/// A link's icon and its column: 0 a website, 1 an account (X, Mastodon, Bluesky), 2 GitHub.
(IconData, int) linkKind(String label) => switch (label) {
  'X' => (Ph.xLogo, 1),
  'Mastodon' => (Ph.mastodonLogo, 1),
  'Bluesky' => (Ph.butterfly, 1),
  'GitHub' => (Ph.githubLogo, 2),
  _ when label.startsWith('github.com/') => (Ph.githubLogo, 2),
  _ => (Ph.globe, 0),
};

/// The last row of Settings: the thanks and credits, a tap away on their own page.
class CreditsEntry extends StatelessWidget {
  const CreditsEntry({super.key});

  @override
  Widget build(BuildContext context) => Tile(
    key: const ValueKey('credits-entry'),
    icon: Ph.heart,
    color: C.pink,
    title: 'Thanks and credits',
    subtitle: Text('The people who helped, the shout-outs, and the open source the Recon builds on', style: T.meta),
    onTap: () => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => const CreditsView())),
  );
}

/// The thanks and credits on their own page.
class CreditsView extends StatelessWidget {
  const CreditsView({super.key});

  @override
  Widget build(BuildContext context) => ReconPage(
    maxWidth: deskPageW,
    title: 'Thanks and credits',
    body: ListView(padding: const EdgeInsets.only(bottom: 40), children: const [CreditsList()]),
  );
}

/// The thanks, the shout-outs and the open source, each in its box under its head, each one
/// a row of the same shape (the name in the accent, what for, the link icons in their
/// columns), a link a tap away and its address on a long press or hover. On a desktop's wide
/// page, two rows to a line.
class CreditsList extends StatelessWidget {
  const CreditsList({super.key});

  static TextStyle get _name => TextStyle(fontFamily: sans, color: C.accent, fontSize: 13, fontWeight: FontWeight.w600, height: 1.45);
  static const _what = TextStyle(fontFamily: sans, color: C.soft, fontSize: 13, height: 1.45);
  static const _link = TextStyle(fontFamily: mono, color: C.cyan, fontSize: 12, height: 1.45, letterSpacing: -0.2);

  /// One icon's room: the glyph, and a tap target around it (narrower in the shout-outs'
  /// sentence, where the icons follow a name).
  static const _icon = 15.0;
  static const _slotW = 24.0;
  static const _slotH = 21.0;
  static const _inlineW = 18.0;

  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      const SectionHead('Thanks', icon: Ph.heart, top: firstHeadTop),
      _box('credits-thanks', _rows(thanks)),
      const SectionHead('Shout-outs', icon: Ph.megaphone),
      _box('credits-shout-outs', _shoutOuts()),
      const SectionHead('Open source', icon: Ph.code),
      _box('credits-open-source', _rows(credits)),
    ],
  );

  static Widget _box(String key, Widget child) => Panel(
    key: ValueKey(key),
    padding: const EdgeInsets.fromLTRB(14, 10, 10, 10),
    margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
    child: child,
  );

  /// The rows, one to a line on a phone; two to a line where the box is wide (a desktop).
  static Widget _rows(List<Credit> cs) => LayoutBuilder(
    builder: (context, box) {
      if (box.maxWidth < 640) {
        return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [for (final c in cs) _row(c)]);
      }
      final w = (box.maxWidth - 28) / 2;
      return Wrap(spacing: 28, children: [for (final c in cs) SizedBox(width: w, child: _row(c))]);
    },
  );

  /// One of them: the name and what for, the icons in their columns on the right.
  static Widget _row(Credit c) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 2.5),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Expanded(
          child: Text.rich(
            TextSpan(
              children: [
                TextSpan(text: c.name, style: _name),
                TextSpan(text: c.what, style: _what),
                if (c.named case (final label, final url)) ...[_named(label, url), TextSpan(text: c.end, style: _what)],
              ],
            ),
          ),
        ),
        const SizedBox(width: 6),
        _columns(c),
      ],
    ),
  );

  /// [c]'s link icons in the three columns, a blank where it has none of that kind.
  static Widget _columns(Credit c) {
    final slots = List<Widget>.filled(3, const SizedBox(width: _slotW, height: _slotH));
    for (final (label, url) in c.links) {
      slots[linkKind(label).$2] = _iconLink(c.name, label, url);
    }
    return Row(mainAxisSize: MainAxisSize.min, children: slots);
  }

  /// The shout-outs, a sentence: each name with its icons after it (website, account, GitHub).
  static Widget _shoutOuts() => Text.rich(
    TextSpan(
      style: _what,
      children: [
        const TextSpan(text: 'Shout-outs to '),
        for (final (i, c) in shoutOuts.indexed) ...[
          if (i > 0) TextSpan(text: i == shoutOuts.length - 1 ? ' and ' : ', '),
          TextSpan(text: c.name.replaceAll(' ', '\u00a0'), style: _name), // a name never splits over two lines
          if (c.links.isNotEmpty)
            WidgetSpan(
              alignment: PlaceholderAlignment.middle,
              child: Padding(
                padding: const EdgeInsets.only(left: 2),
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    for (final (label, url) in [...c.links]..sort((a, b) => linkKind(a.$1).$2 - linkKind(b.$1).$2))
                      _iconLink(c.name, label, url, width: _inlineW),
                  ],
                ),
              ),
            ),
        ],
        const TextSpan(text: '.'),
      ],
    ),
  );

  /// A link as its icon: a tap opens it, a long press (or a hover) shows where it goes.
  static Widget _iconLink(String who, String label, String url, {double width = _slotW}) => Tooltip(
    message: _bare(url),
    child: Semantics(
      link: true,
      label: '$who: $label',
      child: GestureDetector(
        key: ValueKey('credit-link-$url'),
        behavior: HitTestBehavior.opaque,
        onTap: () => openLink(url),
        child: SizedBox(
          width: width,
          height: _slotH,
          child: Center(child: Icon(linkKind(label).$1, size: _icon, color: C.cyan)),
        ),
      ),
    ),
  );

  /// A link the sentence names, in its words (in one piece: never split at a hyphen). Not
  /// scaled itself: the sentence scales what it holds with the phone's text size already.
  static InlineSpan _named(String label, String url) => WidgetSpan(
    alignment: PlaceholderAlignment.baseline,
    baseline: TextBaseline.alphabetic,
    child: Semantics(
      link: true,
      child: GestureDetector(
        key: ValueKey('credit-link-$url'),
        behavior: HitTestBehavior.opaque,
        onTap: () => openLink(url),
        child: Text(label, style: _link, textScaler: TextScaler.noScaling),
      ),
    ),
  );

  /// Where a link goes, without its scheme: wigle.net, x.com/joehelle.
  static String _bare(String url) => url.replaceFirst(RegExp(r'^https?://(www\.)?'), '');
}

/// Opens a link outside the app (a test sets its own).
Future<bool> Function(Uri url) launchLink = (u) => launchUrl(u, mode: LaunchMode.externalApplication);

/// Opens [url] in the browser; where nothing can, it is copied instead, and a toast says so.
Future<void> openLink(String url) async {
  var ok = false;
  try {
    ok = await launchLink(Uri.parse(url));
  } catch (_) {}
  if (ok) return;
  await Clipboard.setData(ClipboardData(text: url));
  App.I.m.toast('Link copied: $url');
}
