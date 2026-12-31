// FREEDRIVER (Board > FREEDRIVER, and WARDRIVE > Wardrive settings): the open networks the Recon's C5
// hears, and which of them really reach the internet (data/net_finder.dart), in the words of the Recon's
// own screen. At the top CHECK, and beside it what the check does now, live: Connecting to or Connected to,
// the network's name and the three steps of a check, each lit once it is done (Try 2: the second try to
// join), then the result for 12 s (Drove past it, when the road left that check no time, Signal too weak,
// when a faint one said nothing: the network stays not checked yet); between checks how many networks are
// heard, and why none is tried when all of them are too weak; with CHECK off what it does; and when the C5 is
// not free, whose it is. A step of the C5's own that failed is C5 fault, in red, never told as the network's.
// Under it how many networks there are of each kind (a tap shows those alone), and the networks: a card to
// a name near here, whatever its access points, with how good a connection it is in a word (data/net_rate.dart)
// and all that is known of it under that. The best comes first: those with internet heard now, then those out
// of range; then a sign-in page, those that go nowhere, the ones not checked yet last. A key over the cards puts
// the closest first, the last heard, the strongest or the last checked, as it was last picked, and what the list
// goes by is lit on each card. The cards stay where they are while the list is read. A tap opens a network:
// how far its check got and when, how that is known, step by step in plain words (data/net_how.dart), its
// signal, how far off it is, and CHECK NOW, which takes that one alone.
// CHECK is off at every start of the Recon, and CHECK and CHECK NOW are only ever a person's press. While
// the page is on view the C5 listens for open networks, CHECK on or off (`net look`).
// A Recon whose display or C5 is from before FREEDRIVER: the page says which to update, with the way to the
// Firmware page. An OUI SPY has no C5: it is said, and nothing here can be pressed.
// The same networks are pins on the map (More's filter at INTERNET: those with internet alone), in the
// same marks, and on the wardrive map while CHECK is on: the car at its top left ([FreedriverCar]) is the
// same switch, and held it opens this page.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart' show HapticFeedback;
import 'package:flutter_map/flutter_map.dart' show CircleMarker, Marker;
import 'package:latlong2/latlong.dart' show LatLng;

import '../data/blue_modes.dart' show Board, BoardFamily;
import '../data/car_screen.dart' show CarScreen;
import '../data/dev_intel.dart' show wifiBand;
import '../data/net_finder.dart';
import '../data/net_how.dart';
import '../data/net_rate.dart';
import '../data/recon_gps.dart';
import '../data/steady.dart';
import '../data/usb_link.dart' show boardLinks;
import '../data/wardrive.dart' show Wardrive;
import '../icons.dart' show artFor, artWide;
import '../main.dart' show App, ReconPage, deskPageW;
import '../theme.dart';
import 'firmware_view.dart' show FirmwareView;
import 'map_edit.dart' show locationAllowed, locationOk;
import 'map_layers.dart' show compassOf, fmtDist;
import 'ruler.dart' show bearingDeg;
import 'shown.dart';

/// The page of its own.
Future<void> openFreedriver(BuildContext context) => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => freedriverPage()));

/// ... as it looks, with [body] in a test. The words opposite its name are the user's: the slower, the more networks the C5
/// gets to.
ReconPage freedriverPage({Widget body = const FreedriverView(), double? maxWidth = deskPageW}) =>
    ReconPage(title: 'FREEDRIVER', mark: 'freedriver', caption: 'Drive Slow Homie', maxWidth: maxWidth, body: body);

/// What a check does and sends, for the page and the places that open it.
const freedriverText =
    'Finds the open networks that really reach the internet. With Check on, the Recon tries each one it hears: '
    'it connects with a new random name and address, asks for a web page and leaves. It never signs in.';

// ------------------------------------------------------------------ what is on the link

/// What the phone's link has, for FREEDRIVER: a Recon, an OUI SPY (no C5 to check with), a board not
/// recognised yet, or none.
enum FdLink { recon, ouispy, unknown, none }

FdLink get fdLink {
  final b = App.I.board;
  return b == null || !b.link.open ? FdLink.none : fdFamily(Board.I);
}

/// The same by the board alone (the Board page, which is that board's).
FdLink fdFamily(Board b) => b.family == BoardFamily.recon ? FdLink.recon : b.ouiSpy ? FdLink.ouispy : FdLink.unknown;

// ------------------------------------------------------------------ the words

/// CHECK as a button over a map (the wardrive map's top left; the user: "we can toggle it on in wardrive
/// screen top left of map"): the car, lit while the Recon checks the open networks it hears, wherever
/// that was switched on, here, on FREEDRIVER's page or on the Recon. A square of [size], as the map's other
/// buttons, what it is set to under it. A tap switches it; held (a right click with a mouse) it opens the
/// networks. The user: "Long press in freedrive button in app opens up the freedrive list". With nothing to check
/// with (no Recon, an OUI SPY, firmware from before FREEDRIVER) it is greyed, and a tap opens the page, which
/// says why. It follows the Recon's word and the link, coming or going, and is drawn again only as one of them
/// changes it.
class FreedriverCar extends StatefulWidget {
  const FreedriverCar({super.key, required this.size, this.finder, this.send, this.link});
  final double size;

  /// As [FreedriverView]'s: the app's own unless a test gives them.
  final NetFinder? finder;
  final Future<bool> Function(String line)? send;
  final FdLink? link;

  @override
  State<FreedriverCar> createState() => _FreedriverCarState();
}

class _FreedriverCarState extends State<FreedriverCar> {
  NetFinder get _f => widget.finder ?? NetFinder.I;

  /// What it shows: there is something to check with, and CHECK is on.
  (bool, bool) _now() {
    final can = (widget.link ?? (widget.send != null ? FdLink.recon : fdLink)) == FdLink.recon && _f.canCheck;
    return (can, can && _f.on);
  }

  late (bool, bool) _is = _now();

  // the check's word (_f), the board's kind, and the link up or gone (the model's word, as it is for all that
  // follows the link; it says much else besides)
  late final _all = Listenable.merge([_f, Board.I, App.I.m]);

  @override
  void initState() {
    super.initState();
    _all.addListener(_came);
  }

  @override
  void dispose() {
    _all.removeListener(_came);
    super.dispose();
  }

  void _came() {
    if (mounted && _now() != _is) setState(() {});
  }

  @override
  Widget build(BuildContext context) {
    Theme.of(context); // (its colours are the theme's: drawn again when another is picked)
    final (can, on) = _is = _now();
    final car = artFor('freedriver')!, ink = !can ? C.off : (on ? C.accent : C.silk);
    void list() => openFreedriver(context);
    // held: a short buzz as it takes, then the list (it switches nothing)
    void held() {
      unawaited(HapticFeedback.mediumImpact());
      list();
    }

    final k = widget.size / 36; // (the drawing and its word grow with the button)
    return Tooltip(
      message: !can ? 'FREEDRIVER' : '${on ? 'FREEDRIVER: checking open networks. Tap to stop' : 'FREEDRIVER: tap to check open networks for internet'}, hold for the list',
      triggerMode: TooltipTriggerMode.manual, // (a mouse over it alone: held, it opens the list)
      child: Material(
        color: C.bg.withValues(alpha: 0.94),
        animationDuration: Duration.zero,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(3),
          side: on ? BorderSide(color: C.accent, width: 1.6) : const BorderSide(color: C.silkLine),
        ),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: can ? () => _f.setOn(!_f.on, widget.send ?? Board.I.send) : list,
          onLongPress: held,
          onSecondaryTap: list,
          child: SizedBox.square(
            dimension: widget.size,
            child: Column(
              mainAxisAlignment: MainAxisAlignment.center,
              children: [
                Tinted(car, width: 16 * k * artWide(car), height: 16 * k, color: ink),
                SizedBox(height: 1 * k),
                FittedBox(
                  fit: BoxFit.scaleDown,
                  child: Text(on ? 'ON' : 'OFF', maxLines: 1, softWrap: false, style: T.silk.copyWith(fontSize: 8.5 * k, letterSpacing: 0.6, color: on ? C.text : ink)),
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }
}

/// The colour of a network of [group] ([OpenNet.group]): the theme's accent, its internet works or it is
/// being checked; its title colour, a sign-in page, or not checked yet; dim, nothing to be had there.
Color netColor(int group, {bool checking = false}) => checking || group == 0 ? C.accent : group == 1 || group == 5 ? C.title : C.muted;

/// What is known of a network, for its row: Checking now while the C5 is on it, what its check found, else
/// its beacon's word or why it is not checked.
String netWord(NetFinder f, NetGroup w, NetLive l) {
  if (f.checkingNow(l, w)) return 'Checking now';
  final n = w.by;
  if (n.res != NetRes.none) return netResult(n.res);
  if (n.adv == 'portal') return 'Asks for sign-in';
  if (f.tooWeak(w)) return 'Too weak to check';
  final heard = f.loudest(w), faint = n.missWhy == tooFaint && (heard?.rssi ?? 0) < weakDbm;
  return isCut(n.miss, n.missWhy) && (heard == null || faint) ? netCut(n.missWhy) : 'Not checked yet';
}

/// How long ago, as the Recon says it.
String netAgo(double ts, double now) {
  final m = (now - ts) ~/ 60;
  if (m < 1) return 'just now';
  if (m < 120) return '$m min ago';
  if (m < 48 * 60) return '${m ~/ 60} h ago';
  return '${m ~/ 1440} days ago';
}

String _cap(String s) => s.isEmpty ? s : '${s[0].toUpperCase()}${s.substring(1)}';

String _name(OpenNet n) => n.ssid.isEmpty ? 'No name' : n.ssid;

/// "2 of 10 have internet", of the networks checked; '' none was.
String _tally(List<NetGroup> all) {
  final (n, inet) = NetFinder.tally(all);
  return n == 0 ? '' : '$inet of $n ${inet == 1 || n == 1 ? 'has' : 'have'} internet.';
}

const _tries = 'tries each open network and says if its internet really works.';
const _notYet = 'Its firmware has no FREEDRIVER yet.';
const _silentC5 = 'It does not answer. If it stays so, restart the Recon.';

/// Whose the C5 is ([NetFinder.who]); [noc5]: no scanner runs on it. A Recon from before it says who (null): as much
/// as is known.
String _heldC5(String? who, {required bool noc5}) => switch (who) {
  null => noc5 ? 'FPV, the SDR or an update is using it.' : 'A mode is using the C5.',
  '' => noc5 ? 'Its scanner is not up yet.' : 'A mode is using the C5.',
  final w => '${c5User(w)} has the C5.',
};

String _faultC5(NetFinder f) => 'Its Wi-Fi failed${f.err.isEmpty ? '' : ' (${f.err})'}.';

/// Why a check stopped, beside its result: '' when that only says the result again.
String _because(NetRes r, String why) => r == NetRes.nodhcp && why == 'gave no address' ? '' : why;

/// What the check does now, for the live part: a headline, and under it the network it is about with the
/// steps of its check, or a line or two in words.
class FdSays {
  const FdSays(this.big, {this.line = '', this.more = '', this.net, this.steps = const [], this.color, this.update = false, this.round = false});
  final String big, line, more;
  final OpenNet? net;
  final List<StepIs> steps;

  /// CHECK is on its round, or one is pressed: the steps come and go, and their room is kept between.
  final bool round;

  /// The headline's, when it says something of itself.
  final Color? color;

  /// Nothing works until the firmware is updated: the way to the Firmware page.
  final bool update;
}

FdSays fdSays(NetFinder f, FdLink link, List<NetGroup> all) {
  if (link == FdLink.none) return FdSays('No Recon connected', line: 'Connect one over $boardLinks: its C5 checks the networks.');
  if (link == FdLink.ouispy) return const FdSays('Needs a Recon', line: 'An OUI SPY has no C5 to check networks with.');
  if (!f.known) {
    return f.missing && link == FdLink.recon
        ? const FdSays('Update the Recon', line: _notYet, update: true)
        : const FdSays('Check open networks', line: 'It $_tries');
  }
  final l = f.live();
  return switch (l.at) {
    LiveAt.old => const FdSays('Update the C5', line: _notYet, update: true),
    LiveAt.noc5 || LiveAt.paused => FdSays(
      l.at == LiveAt.paused || f.on && (f.who ?? '').isNotEmpty ? 'Paused' : 'C5 busy',
      line: _heldC5(f.who, noc5: l.at == LiveAt.noc5),
      more: f.on && (f.who ?? '').isNotEmpty ? 'The checks go on when it is done.' : '',
    ),
    LiveAt.silent => const FdSays('C5 silent', line: _silentC5),
    LiveAt.fault => FdSays('C5 fault', line: _faultC5(f), more: f.on ? 'Tries again in a minute.' : 'Press Check now again.', color: C.red, round: true),
    LiveAt.next => FdSays('Next', net: l.net, steps: stepsOf(NetRes.none), round: true),
    LiveAt.join => FdSays('Connecting to', net: l.net, steps: l.steps, round: true),
    LiveAt.address || LiveAt.web => FdSays('Connected to', net: l.net, steps: l.steps, round: true),
    LiveAt.done => FdSays(_cameOf(l), net: l.net, steps: l.steps, color: l.res == NetRes.inet ? C.accent : null, round: true),
    LiveAt.off => _off(all),
    LiveAt.look => _looking(f, all),
  };
}

/// What came of a check.
String _cameOf(NetLive l) => l.cut.isEmpty ? netResult(l.res) : netCut(l.cut);

FdSays _off(List<NetGroup> all) => FdSays('Check is off', line: 'Turn it on: it $_tries', more: _tally(all));

/// Between two checks: what is heard, and why nothing of it is tried when all of it is too weak.
FdSays _looking(NetFinder f, List<NetGroup> all) {
  final (n, weak) = f.openNow(all);
  final done = _tally(all);
  final (line, more) = n == 0
      ? ('No open network here ${all.isEmpty ? 'yet' : 'now'}.', done)
      : weak
      ? ('$n open, too weak to try.', 'Tap ${n == 1 ? 'it' : 'one'}, then Check now.')
      // a Recon that does not say which networks it hears: at least how loud one has to be, until one was checked
      : ('$n open heard now.', done.isNotEmpty || f.tellsHeard ? done : 'It tries those at ${f.minRssi} dBm or louder.');
  return FdSays('Looking', line: line, more: more, round: true);
}

/// The same in a line of text, for the Board's row. (With CHECK off nothing new comes to have the row drawn
/// again: it does not say what a press found, which is over in 12 s.)
String freedriverState(NetFinder f, FdLink link) {
  final all = f.networks(), over = link == FdLink.recon && f.known && !f.on && f.live().at == LiveAt.done;
  final s = over ? _off(all) : fdSays(f, link, all);
  if (s.net case final n?) return '${s.big}${s.big.endsWith(' to') ? '' : ':'} ${_name(n)}.';
  return ['${s.big}.', s.line, if (s.more.isNotEmpty) s.more].join(' ');
}

// ------------------------------------------------------------------ where we are

typedef FdHere = ({double lat, double lon, double acc});

/// Where we are, for how far off a network is: the wardrive's own place (the Recon's GPS or the phone's,
/// whichever it goes by) while it is fresh, else the phone's as it goes to the Recon. Null: not known now.
FdHere? get fdHere {
  final t = clockNow();
  final f = Wardrive.I.fix;
  if (f != null && (t - Wardrive.I.fixTs).abs() < 30) return (lat: f.lat, lon: f.lon, acc: f.acc ?? 0);
  final p = Wardrive.phoneAllowed() ? ReconGps.I.last : null;
  if (p != null && (t - p.timestamp.millisecondsSinceEpoch / 1000).abs() < 30) return (lat: p.latitude, lon: p.longitude, acc: p.accuracy);
  return null;
}

/// How far off [n] is, "68 m away"; "Here", no further than the fix can tell; '' not known.
String netAway(OpenNet? n, FdHere? here) {
  if (n == null || !n.placed || here == null) return '';
  final d = metresBetween(here.lat, here.lon, n.lat!, n.lon!);
  return d <= 30 || d <= here.acc ? 'Here' : '${fmtDist(d)} away';
}

// ------------------------------------------------------------------ the marks

/// A network's mark, as the Recon draws it: a tick on a disc, its internet works; a ! in a ring, a sign-in
/// page first; a cross in a dim ring, nothing to be had there; a dot, not checked yet. [ground]: what is
/// behind it (the map's pins have a dark disc under them).
class NetMark extends StatelessWidget {
  const NetMark(this.group, {super.key, this.size = 22, this.checking = false, this.ground, this.color});
  final int group;
  final double size;
  final bool checking;
  final Color? ground;

  /// Its own colour, not the list's ([netColor]).
  final Color? color;

  @override
  Widget build(BuildContext context) => CustomPaint(size: Size.square(size), painter: _MarkPainter(group, color ?? netColor(group, checking: checking), ground));
}

// On a map, a network whose internet works, no sign-in page first, stands out the way a detection does: lime
// green, its tick in a ring of its own (the detections' ring, wd_flag.dart wdFlagRings, theirs red), and what is
// known of it beside it in a frame of that colour. The others have their mark alone. The user: "the open network
// that has no confirmed portal and is connectible is lime green on map, and has an additional ring with some info
// like how detections is".

/// The pin of [n] at [at], a tap on it opening all that is known of it.
Marker netPin(BuildContext context, OpenNet n, LatLng at) {
  final works = n.group == 0;
  return Marker(
    point: at,
    width: works ? 36 : 26,
    height: works ? 36 : 26,
    child: GestureDetector(
      behavior: HitTestBehavior.opaque,
      onTap: () => showOpenNet(context, n),
      child: Center(child: works ? const NetMark(0, size: 20, color: C.lime) : NetMark(n.group, size: 26, ground: C.bg)),
    ),
  );
}

/// The ring round one whose internet works.
CircleMarker netRing(LatLng at) => CircleMarker(point: at, radius: 16, color: C.lime.withValues(alpha: 0.16), borderColor: C.lime, borderStrokeWidth: 2.5);

/// What a map says beside one whose internet works: its name, and how loud it was there.
String netMapText(OpenNet n) => '${n.ssid.isEmpty ? 'No name' : n.ssid}\nInternet works${n.rssi == null ? '' : ' · ${n.rssi} dBm'}';

class _MarkPainter extends CustomPainter {
  _MarkPainter(this.group, this.c, this.ground);
  final int group;
  final Color c;
  final Color? ground;

  @override
  void paint(Canvas canvas, Size s) {
    final w = s.width, o = Offset(w / 2, w / 2);
    Offset at(double x, double y) => Offset(x * w, y * w);
    final fill = Paint()..color = c;
    final line = Paint()
      ..color = c
      ..style = PaintingStyle.stroke
      ..strokeWidth = w * 0.1
      ..strokeCap = StrokeCap.round
      ..strokeJoin = StrokeJoin.round;
    if (ground case final g?) canvas.drawCircle(o, w / 2, Paint()..color = g);
    if (group > 4) {
      canvas.drawCircle(o, w * 0.17, fill);
    } else if (group == 0) {
      canvas.drawCircle(o, w * 0.46, fill);
      final tick = Path()
        ..moveTo(w * 0.29, w * 0.52)
        ..lineTo(w * 0.44, w * 0.67)
        ..lineTo(w * 0.72, w * 0.36);
      canvas.drawPath(tick, line..color = C.bg);
    } else {
      canvas.drawCircle(o, w * 0.42, line..strokeWidth = w * 0.08);
      line.strokeWidth = w * 0.1;
      if (group == 1) {
        canvas.drawLine(at(0.5, 0.29), at(0.5, 0.54), line);
        canvas.drawCircle(at(0.5, 0.71), w * 0.06, fill);
      } else {
        canvas.drawLine(at(0.37, 0.37), at(0.63, 0.63), line);
        canvas.drawLine(at(0.63, 0.37), at(0.37, 0.63), line);
      }
    }
  }

  @override
  bool shouldRepaint(_MarkPainter o) => o.group != group || o.c != c || o.ground != ground;
}

/// The three steps of a check: each filled once it is done, the one under way on a lit ground ("Try 2", the
/// second try to join), a sign-in page in the theme's other colour, the one it failed at in red, those not
/// reached faint.
class NetSteps extends StatelessWidget {
  const NetSteps(this.steps, {super.key, this.tries = 0});
  final List<StepIs> steps;
  final int tries;

  static const _names = ['Connect', 'Address', 'Internet'];

  /// How high they stand, for what takes their place while there are none.
  static double height(BuildContext context) => MediaQuery.textScalerOf(context).scale(11) * 1.35 + 14;

  @override
  Widget build(BuildContext context) => Row(
    children: [
      for (var i = 0; i < 3; i++) ...[if (i > 0) const SizedBox(width: 6), Expanded(child: _step(context, i, i < steps.length ? steps[i] : StepIs.not))],
    ],
  );

  Widget _step(BuildContext context, int i, StepIs s) {
    final (Color? bg, Color fg, IconData? icon, String how) = switch (s) {
      StepIs.yes => (C.accent, C.bg, Ph.check, 'done'),
      StepIs.ask => (C.title, C.bg, null, 'sign in first'),
      StepIs.now => (C.line2, C.text, null, 'under way'),
      StepIs.no => (null, C.red, Ph.x, 'failed'),
      StepIs.not => (null, C.faint, null, 'not reached'),
    };
    final label = s == StepIs.ask ? 'Sign-in' : i == 0 && s == StepIs.now && tries > 1 ? 'Try $tries' : _names[i];
    return Semantics(
      label: '${_names[i]}: $how',
      excludeSemantics: true,
      child: Container(
        height: height(context),
        padding: const EdgeInsets.symmetric(horizontal: 3),
        decoration: BoxDecoration(color: bg ?? C.panel2.withValues(alpha: 0.6), borderRadius: BorderRadius.circular(3)),
        alignment: Alignment.center,
        child: FittedBox(
          fit: BoxFit.scaleDown,
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              if (icon != null) ...[Icon(icon, size: 12, color: fg), const SizedBox(width: 4)],
              Text(
                label.toUpperCase(),
                maxLines: 1,
                softWrap: false,
                style: TextStyle(fontFamily: mono, fontSize: 11, height: 1.35, fontWeight: FontWeight.w700, letterSpacing: 0.6, color: fg),
              ),
            ],
          ),
        ),
      ),
    );
  }
}

// ------------------------------------------------------------------ the page

void _openFirmware(BuildContext context) => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => const FirmwareView()));

/// The page's own asks: they repeat, so they are kept out of the console's log.
Future<bool> _quiet(String l) => (Board.I.local ? Board.I.sendQuiet : Board.I.send)(l);

class FreedriverView extends StatefulWidget {
  const FreedriverView({super.key, this.finder, this.send, this.link});

  /// The networks: the app's own ([NetFinder.I]) unless a test gives one.
  final NetFinder? finder;

  /// Sends a line to the board: [Board.I.send] unless a test gives one.
  final Future<bool> Function(String line)? send;

  /// What is on the link: [fdLink] unless a test says (a Recon, when it gives [send] alone).
  final FdLink? link;

  @override
  State<FreedriverView> createState() => _FreedriverViewState();
}

class _FreedriverViewState extends State<FreedriverView> {
  static int _show = 0; // 0 every one, 1 the internet works, 2 a sign-in page, 3 the rest
  late NetFinder _f = widget.finder ?? NetFinder.I;
  Timer? _tick;
  bool _shown = true;
  bool _knew = false; // it had said it has FREEDRIVER when it was last asked
  List<NetGroup> _all = const []; // every network, as it was 2 s ago at most: the counts', and the words' beside CHECK
  double _allTs = 0;
  int _allRev = -1;
  List<Object> _rows = const []; // the list as it stands: its cards (a [NetGroup] each) and their heads
  Widget? _still; // ... as it was drawn last

  /// What the list goes by, as last picked ([Settings.fdSort]).
  NetSort get _by => NetSort.values.asNameMap()[App.I.s.fdSort] ?? NetSort.best;

  FdLink get _link => widget.link ?? (widget.send != null ? FdLink.recon : fdLink);

  void _ask() {
    _knew = _f.known;
    if (_shown && _link == FdLink.recon) _f.keepAsking(widget.send ?? _quiet);
  }

  @override
  void initState() {
    super.initState();
    _f.addListener(_came);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (!mounted) return;
      _ask();
      _watch(_shown);
    });
    // what is heard now, a result's 12 s and the ages go by the time too
    _tick = Timer.periodic(const Duration(seconds: 1), (_) {
      if (!mounted) return;
      _watch(_shown);
      if (!_shown) return;
      _ask();
      setState(() {});
    });
  }

  @override
  void didUpdateWidget(FreedriverView old) {
    super.didUpdateWidget(old);
    final f = widget.finder ?? NetFinder.I;
    if (!identical(f, _f)) {
      _f.removeListener(_came);
      _f = f..addListener(_came);
      _allRev = -1;
      _still = null;
    }
  }

  @override
  void dispose() {
    _tick?.cancel();
    _watch(false);
    _f.removeListener(_came);
    _sc.dispose();
    super.dispose();
  }

  void _came() {
    if (!mounted) return;
    if (_f.known && !_knew) _ask(); // it has FREEDRIVER: its C5 listens from now
    if (_shown) setState(() {});
  }

  bool _watching = false;

  /// Our own place, followed while the page is on view: how far off each network is, and which of them the closest. It
  /// never asks for the phone's location by itself.
  void _watch(bool on) {
    if (on == _watching) return;
    _watching = on;
    unawaited(Wardrive.I.watchGps(on, ask: false));
  }

  /// ... a person's press of CLOSEST does, where it was not allowed yet.
  Future<void> _askPlace() async {
    try {
      if (await locationAllowed() || !await locationOk() || !mounted || !_watching) return;
    } catch (_) {
      return; // (no location on this machine)
    }
    _watch(false);
    _watch(true); // (followed from now, not at its next look)
  }

  void _pick(NetSort by) {
    App.I.s.fdSort = by.name;
    unawaited(App.I.s.save());
    if (by == NetSort.closest && fdHere == null && Wardrive.phoneAllowed()) unawaited(_askPlace());
    _again();
  }

  /// Its order, or which of them it shows, was just picked: the list from its top, put in order at once.
  void _again() {
    _allRev = -1;
    _still = null;
    if (_sc.hasClients) _sc.jumpTo(0);
    setState(() {});
  }

  late final _sc = ScrollController()..addListener(_touched); // (a finger, a wheel or a car's keys)
  int _fingers = 0; // on the list
  double _readTs = 0; // when it last moved, the last finger left it, or a mouse was last moved over it

  void _touched() => _readTs = _f.now();

  void _finger(int by) {
    _fingers = math.max(0, _fingers + by);
    _touched();
  }

  /// A finger is on the list, or it moves: nothing of it changes, not a card's height either.
  bool get _moving => _fingers > 0 || _sc.hasClients && _sc.position.isScrollingNotifier.value;

  /// The list is read: further down than its top, or only just let go.
  bool get _read => _sc.hasClients && _sc.offset > 1 || (_f.now() - _readTs).abs() < 3;

  bool _wanted(NetGroup w) => switch (_show) { 1 => w.by.group == 0, 2 => w.by.group == 1, 3 => w.by.group > 1, _ => true };

  /// The networks as they are now, looked at again every 2 s at most. They are put in order only with the list at rest at
  /// its top, or as its order is picked: cards that jumped about while they are read would be no use.
  void _order(FdHere? here) {
    final t = _f.now(), first = _allRev < 0 || _all.isEmpty && _allRev != _f.rev;
    if (!first && ((t - _allTs).abs() < 2 || _moving)) return;
    _all = _f.networks(lat: here?.lat, lon: here?.lon);
    _allTs = t;
    _allRev = _f.rev;
    if (!first && _read) {
      _rows = _kept();
      return;
    }
    final list = [for (final w in inOrder(_by, _f, _all, lat: here?.lat, lon: here?.lon)) if (_wanted(w)) w];
    _rows = _goes(here) == NetSort.best ? _headed(_f, list) : list;
  }

  /// What the list really goes by: not knowing where we are there is no closest, and the best comes first.
  NetSort _goes(FdHere? here) => _by == NetSort.closest && here == null ? NetSort.best : _by;

  /// The rows where they are, each network as it is now; what came since, or is only now one of those shown, after them.
  List<Object> _kept() {
    final of = {for (final w in _all) for (final a in w.aps) a: w}, put = <NetGroup>{};
    return [
      for (final r in _rows)
        switch (r) {
          final NetGroup w => switch (of[w.by]) { final now? when put.add(now) => now, _ => w },
          _ => r,
        },
      for (final w in _all) if (_wanted(w) && put.add(w)) w,
    ];
  }

  @override
  Widget build(BuildContext context) {
    _shown = pageShown(context);
    final f = _f, link = _link, here = fdHere;
    _order(here);
    final all = _all, rows = _rows, by = _goes(here);
    final live = link == FdLink.recon ? f.live() : const NetLive(LiveAt.off);
    void open(OpenNet n) => showOpenNet(context, n, finder: f, send: widget.send, link: widget.link);
    final check = _CheckPanel(f, fdSays(f, link, all), link: link, send: widget.send ?? Board.I.send, onNet: open);
    final counts = _Counts(
      all,
      show: _show,
      onShow: (v) {
        _show = v;
        _again();
      },
    );
    final sorts = all.isEmpty ? null : _Sorts(_by, here: here != null, onPick: _pick);
    if (!_moving) _still = null;
    final nets = rows.isEmpty
        ? _nothing(f, all, link)
        : _still ??= Listener(
            onPointerDown: (_) => _finger(1),
            onPointerUp: (_) => _finger(-1),
            onPointerCancel: (_) => _finger(-1),
            onPointerHover: (_) => _touched(),
            child: ListView.builder(
              key: const ValueKey('fd-list'),
              controller: _sc,
              primary: false,
              padding: EdgeInsets.zero,
              itemCount: rows.length,
              itemBuilder: (context, i) => switch (rows[i]) {
                final NetGroup w => OpenNetCard(w, f, live, here: here, by: by, onTap: () => open(w.by)),
                (final String head, final int n) => Padding(
                  padding: carMargin(context, EdgeInsets.fromLTRB(18, i == 0 ? 0 : 6, 16, 6)),
                  child: SectionLine(title: Text(head, style: T.label), trailing: Text('$n', style: T.label)),
                ),
                _ => null,
              },
            ),
          );
    // the networks, and over them what they go by
    final cards = Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [?sorts, Expanded(child: nets)]);
    // a car's low, wide screen: the check and the counts beside the networks
    if (CarSplit.of(context)) return CarSplit(side: [check, counts], child: Padding(padding: const EdgeInsets.only(top: 8), child: cards));
    return LayoutBuilder(
      builder: (context, box) {
        // a computer's window, a phone on its side: the networks beside the check, not under it
        if (box.maxWidth >= 720) {
          return Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              SizedBox(
                width: 372,
                child: SingleChildScrollView(
                  padding: const EdgeInsets.only(bottom: 8),
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      check,
                      counts,
                      // (with nothing to list it is said there)
                      if (rows.isNotEmpty) Padding(padding: const EdgeInsets.fromLTRB(18, 8, 16, 0), child: Text(freedriverText, style: T.meta.copyWith(height: 1.45))),
                    ],
                  ),
                ),
              ),
              Expanded(child: Padding(padding: const EdgeInsets.only(top: 4), child: cards)),
            ],
          );
        }
        return Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [check, counts, Expanded(child: cards)]);
      },
    );
  }

  /// [list] with a head over each part of it, where it has more than one: those whose internet works and that are heard
  /// now, those out of range, and the others. What is best comes first in each.
  static List<Object> _headed(NetFinder f, List<NetGroup> list) {
    final parts = <String, List<NetGroup>>{};
    for (final w in list) {
      (parts[w.by.group > 0 ? 'SIGN-IN AND OTHER' : f.loudest(w) != null ? 'INTERNET, IN RANGE' : 'INTERNET, OUT OF RANGE'] ??= []).add(w);
    }
    return parts.length < 2 ? list : [for (final MapEntry(key: head, value: l) in parts.entries) ...[(head, l.length), ...l]];
  }

  /// Nothing to list: why, and what a check does.
  Widget _nothing(NetFinder f, List<NetGroup> all, FdLink link) {
    final heard = link == FdLink.recon && f.known ? f.openNow(all).$1 : 0;
    final (title, body) = all.isNotEmpty
        ? ('None of these yet', 'Tap All to see every open network found.')
        : (heard > 0 ? '$heard open heard now' : 'No open network yet', freedriverText);
    return LayoutBuilder(
      builder: (context, box) => SingleChildScrollView(
        child: Padding(
          padding: const EdgeInsets.fromLTRB(32, 12, 32, 12),
          child: Column(
            children: [
              // the car, as its tile on the Recon, where there is the room for it
              if (box.maxHeight >= MediaQuery.textScalerOf(context).scale(210)) ...[
                IconTile(Ph.wifiHigh, C.accent, size: 52, art: artFor('freedriver')),
                const SizedBox(height: 12),
              ],
              Text(title, textAlign: TextAlign.center, style: T.h2.copyWith(fontSize: 16)),
              const SizedBox(height: 6),
              Text(body, textAlign: TextAlign.center, style: T.meta.copyWith(fontSize: 13, height: 1.4)),
            ],
          ),
        ),
      ),
    );
  }
}

/// CHECK, and beside it what the check does now ([FdSays]). A tap on the network it names opens it.
class _CheckPanel extends StatelessWidget {
  const _CheckPanel(this.f, this.s, {required this.link, required this.send, required this.onNet});
  final NetFinder f;
  final FdSays s;
  final FdLink link;
  final Future<bool> Function(String) send;
  final void Function(OpenNet) onNet;

  @override
  Widget build(BuildContext context) {
    final n = s.net, on = link == FdLink.recon && f.on;
    final turn = link == FdLink.recon && f.canCheck ? (bool v) => f.setOn(v, send) : null;
    final live = Column(
      key: const ValueKey('fd-live'),
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(s.big, style: T.h2.copyWith(color: s.color)),
        const SizedBox(height: 3),
        if (n != null)
          Text(_name(n), style: T.row.copyWith(fontSize: 16, height: 1.3, fontWeight: FontWeight.w600))
        else
          Text(s.line, style: T.body.copyWith(height: 1.485)), // (as high as a name)
      ],
    );
    final car = CarSide.of(context); // (its switch a key of its own there, over the words)
    final panel = Panel(
      margin: carMargin(context, const EdgeInsets.fromLTRB(16, 4, 16, 8)),
      padding: const EdgeInsets.fromLTRB(14, 10, 12, 12),
      onTap: n == null ? null : () => onNet(n),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (car)
            live
          else
            Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Expanded(child: live),
                const SizedBox(width: 12),
                Column(
                  children: [
                    Text('CHECK', style: T.silk.copyWith(letterSpacing: 1)),
                    Switch(
                      key: const ValueKey('fd-switch'),
                      value: on,
                      materialTapTargetSize: MaterialTapTargetSize.shrinkWrap,
                      onChanged: turn,
                    ),
                  ],
                ),
              ],
            ),
          if (s.update) ...[
            const SizedBox(height: 10),
            Align(
              alignment: Alignment.centerLeft,
              child: Btn('Open Firmware', key: const ValueKey('fd-firmware'), icon: Ph.lightning, onTap: () => _openFirmware(context)),
            ),
          ] else if (s.round || s.more.isNotEmpty) ...[
            const SizedBox(height: 8),
            // (the steps' room is kept between two checks: the list below does not move at each)
            ConstrainedBox(
              constraints: BoxConstraints(minHeight: s.round ? NetSteps.height(context) : 0),
              child: s.steps.isNotEmpty ? NetSteps(s.steps, tries: f.tries) : Text(s.more, style: T.meta.copyWith(fontSize: 13)),
            ),
          ],
        ],
      ),
    );
    if (!car) return panel;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        CarSwitch('CHECK', key: const ValueKey('fd-switch'), state: on ? 'ON' : 'OFF', color: on ? C.accent : C.silk, on: on, onChanged: turn),
        const SizedBox(height: 8),
        panel,
      ],
    );
  }
}

/// How many networks there are, and of each kind; a tap shows those alone.
class _Counts extends StatelessWidget {
  const _Counts(this.all, {required this.show, required this.onShow});
  final List<NetGroup> all;
  final int show;
  final ValueChanged<int> onShow;

  @override
  Widget build(BuildContext context) {
    int n(bool Function(int) of) => all.where((w) => of(w.by.group)).length;
    final cells = [
      ('All', all.length, C.text),
      ('Internet', n((g) => g == 0), C.accent),
      ('Sign-in', n((g) => g == 1), C.title),
      ('Other', n((g) => g > 1), C.soft),
    ];
    if (CarSide.of(context)) return Seg<int>(items: [for (final (i, (k, v, _)) in cells.indexed) (i, '$k $v')], value: show, onChanged: onShow);
    final word = T.silk.copyWith(fontSize: 10, letterSpacing: 0.4), many = T.num.copyWith(fontSize: 16);
    final of = DefaultTextStyle.of(context).style, by = MediaQuery.textScalerOf(context);
    double wide(String s, TextStyle style) {
      final p = TextPainter(text: TextSpan(text: s, style: of.merge(style)), textDirection: TextDirection.ltr, textScaler: by)..layout();
      final w = p.width;
      p.dispose();
      return w + 6;
    }

    final widths = [for (final (k, v, _) in cells) math.max(wide(k.toUpperCase(), word), wide('$v', many))];
    Widget cell(int i) {
      final (k, v, c) = cells[i];
      return InkWell(
        key: ValueKey('fd-show-$i'),
        onTap: () => onShow(i),
        child: Container(
          padding: const EdgeInsets.fromLTRB(2, 7, 2, 5),
          decoration: BoxDecoration(
            color: i == show ? C.accent.withValues(alpha: 0.08) : null,
            border: Border(bottom: BorderSide(color: i == show ? C.accent : Colors.transparent, width: 2)),
          ),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text('$v', style: many.copyWith(color: v == 0 ? C.muted : c)),
              const SizedBox(height: 1),
              Text(k.toUpperCase(), maxLines: 1, softWrap: false, style: word.copyWith(color: i == show ? C.text : C.silk)),
            ],
          ),
        ),
      );
    }

    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
      padding: EdgeInsets.zero,
      child: LayoutBuilder(
        builder: (context, box) {
          // four alike; with large letters on a narrow phone each by the width of its word, or two over two
          final room = box.maxWidth - 3, alike = widths.reduce(math.max) <= room / 4, two = !alike && widths.reduce((a, b) => a + b) > room;
          final across = two ? 2 : 4;
          return Column(
            children: [
              for (var r = 0; r < 4; r += across) ...[
                if (r > 0) Container(height: 1, color: C.silkLine),
                IntrinsicHeight(
                  child: Row(
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      for (var i = r; i < r + across; i++) ...[
                        if (i > r) Container(width: 1, color: C.silkLine),
                        Expanded(flex: alike || two ? 1 : widths[i].ceil(), child: cell(i)),
                      ],
                    ],
                  ),
                ),
              ],
            ],
          );
        },
      ),
    );
  }
}

/// What the list goes by, a key to each order, the chosen one lit: every one of them in view and its words whole, in one
/// row, one word over the other, where that fits, else in rows. Not knowing where we are there is no closest: its key
/// says so, in room it always has for that, so the cards stay where they are as it comes and goes.
class _Sorts extends StatelessWidget {
  const _Sorts(this.by, {required this.here, required this.onPick});
  final NetSort by;

  /// Our own place is known.
  final bool here;
  final ValueChanged<NetSort> onPick;

  static const _words = {
    NetSort.best: 'BEST',
    NetSort.closest: 'CLOSEST',
    NetSort.heard: 'LAST HEARD',
    NetSort.signal: 'SIGNAL',
    NetSort.checked: 'LAST CHECKED',
  };
  static const _noGps = 'NO GPS', _pad = 5.0, _gap = 5.0;
  static const _style = TextStyle(fontFamily: mono, fontSize: 11.5, height: 1.25, fontWeight: FontWeight.w600, letterSpacing: 0.6);

  /// How many there can be to each row.
  static const _splits = [
    [5],
    [3, 2],
    [2, 2, 1],
    [1, 1, 1, 1, 1],
  ];

  @override
  Widget build(BuildContext context) {
    final style = DefaultTextStyle.of(context).style.merge(_style), scaler = MediaQuery.textScalerOf(context);
    double wide(String s) {
      final p = TextPainter(text: TextSpan(text: s, style: style), textDirection: TextDirection.ltr, textScaler: scaler)..layout();
      final w = p.width;
      p.dispose();
      return w + 2 * _pad;
    }

    // how wide each is, its words one over the other and all in a line
    final all = [for (final MapEntry(key: k, value: word) in _words.entries) (k, '$word${k == NetSort.closest ? ' $_noGps' : ''}')];
    final over = {for (final (k, said) in all) k: k == NetSort.closest ? math.max(wide(_words[k]!), wide(_noGps)) : said.split(' ').map(wide).reduce(math.max)};
    final flat = {for (final (k, said) in all) k: wide(said)};
    final high = scaler.scale(_style.fontSize!) * _style.height!;

    Widget key(NetSort k, {required bool line}) {
      final on = k == by, none = k == NetSort.closest && !here, next = line ? ' ' : '\n';
      return Semantics(
        selected: on,
        child: Material(
          key: ValueKey('fd-sort-${k.name}'),
          color: on ? C.accent.withValues(alpha: 0.1) : C.bg.withValues(alpha: 0.72),
          shape: RoundedRectangleBorder(
            borderRadius: BorderRadius.circular(3),
            side: BorderSide(color: on ? C.accent.withValues(alpha: 0.75) : C.silkLine),
          ),
          clipBehavior: Clip.antiAlias,
          child: InkWell(
            onTap: () => onPick(k),
            child: Center(
              child: Text.rich(
                TextSpan(
                  text: _words[k]!.replaceAll(' ', next),
                  children: [if (none) TextSpan(text: '$next$_noGps', style: TextStyle(color: on ? C.amber : C.muted))],
                ),
                textAlign: TextAlign.center,
                softWrap: false,
                style: _style.copyWith(color: on ? C.accent : C.soft),
              ),
            ),
          ),
        ),
      );
    }

    return Padding(
      padding: carMargin(context, const EdgeInsets.fromLTRB(16, 0, 16, 8)),
      child: LayoutBuilder(
        builder: (context, box) {
          bool fits(Iterable<NetSort> row, Map<NetSort, double> w) => row.fold(-_gap, (sum, k) => sum + w[k]! + _gap) <= box.maxWidth;
          List<List<NetSort>> rows(List<int> split) {
            var at = 0;
            return [for (final n in split) NetSort.values.sublist(at, at += n)];
          }

          final put = _splits.map(rows).firstWhere((s) => s.every((row) => fits(row, over)), orElse: () => rows(_splits.last));
          return Column(
            spacing: _gap,
            children: [
              for (final row in put)
                if (fits(row, flat) case final line)
                  SizedBox(
                    height: math.max(CarScreen.I.on ? carKeyH : 36, high * (line ? 1 : 2) + 12),
                    child: Row(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      spacing: _gap,
                      children: [for (final k in row) Expanded(flex: ((line ? flat : over)[k]! * 10).round(), child: key(k, line: line))],
                    ),
                  ),
            ],
          );
        },
      ),
    );
  }
}

/// The colour of a rating, from green to orange. Not rated: red, nothing to be had there; the title colour, a sign-in
/// page first; a plain light one, never checked.
Color rateColor(NetRating r, int group) => switch (r.rate) {
  NetRate.great => C.green,
  NetRate.good => C.lime,
  NetRate.fair => C.amber,
  NetRate.poor => C.orange,
  null => group == 1 ? C.title : group == 5 ? C.soft : C.red,
};

/// One network, a card: its mark and its name; how good a connection it is, in a word with as many of four steps lit
/// (data/net_rate.dart), and how sure its internet is; what that word means; and under a line all that is known of it,
/// each under its own name, in the same place on every card, the one the list goes by lit. A tap opens it.
/// The user: "lots of info and connectivity rating in the card per network".
class OpenNetCard extends StatelessWidget {
  const OpenNetCard(this.w, this.f, this.live, {super.key, this.here, this.by = NetSort.best, this.onTap});
  final NetGroup w;
  final NetFinder f;
  final NetLive live;
  final FdHere? here;
  final NetSort by;
  final VoidCallback? onTap;

  @override
  Widget build(BuildContext context) {
    final n = w.by, now = f.checkingNow(live, w), r = rateNet(f, w);
    final first = now && n.res == NetRes.none; // (nothing is known of it but that)
    final ink = first ? C.accent : rateColor(r, n.group);
    final sure = now ? (first ? '' : 'Checking it again') : n.group > 0 ? '' : netProved(n) ? 'Internet for sure' : 'Internet works';
    final name = T.row.copyWith(fontSize: 16, height: 1.3, fontWeight: FontWeight.w600), line = MediaQuery.textScalerOf(context).scale(16) * 1.3;
    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
      padding: const EdgeInsets.fromLTRB(12, 10, 12, 12),
      onTap: onTap,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              NetMark(n.group, color: ink, size: line), // (as high as the name's first line)
              SizedBox(width: line / 2),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(_name(n), style: name),
                    const SizedBox(height: 3),
                    Wrap(
                      spacing: 12,
                      runSpacing: 2,
                      crossAxisAlignment: WrapCrossAlignment.center,
                      children: [
                        _Rate(first ? 'CHECKING' : r.word, r.rate, ink),
                        if (sure.isNotEmpty) Text(sure, style: T.row.copyWith(fontSize: 13.5, color: now ? C.accent : null)),
                      ],
                    ),
                    const SizedBox(height: 3),
                    Text(first ? 'Finding out what it gives' : r.means, style: T.body.copyWith(fontSize: 13, height: 1.35)),
                  ],
                ),
              ),
            ],
          ),
          const Padding(padding: EdgeInsets.symmetric(vertical: 9), child: Divider(height: 1, color: C.silkLine)),
          _Known(_known(), by),
        ],
      ),
    );
  }

  /// All that is known of it, the same first six of every one; with each the order that goes by it.
  List<(String, String, Widget?, NetSort?)> _known() {
    final n = w.by, t = f.now(), loud = f.loudest(w), best = loudestEver(w), a = loud ?? n, at = w.placed;
    final away = netAway(at, here);
    final (online, checks) = checksOf(w);
    final last = lastChecks(w), later = last.other > last.found; // (the last of them came to something else)
    return [
      loud?.rssi != null
          ? ('Signal', '${loud!.rssi} dBm', RssiBar(loud.rssi), NetSort.signal)
          : ('Best signal', best == null ? 'Not known' : '$best dBm', null, NetSort.signal),
      ('Channel', a.ch <= 0 ? 'Not known' : [a.ch, wifiBand(a.ch)].where((x) => x != '').join(', '), null, null),
      ('Access points', '${w.aps.length}', null, null),
      ('Last heard', loud != null ? 'Now' : _cap(netAgo(lastHeard(w), t)), null, NetSort.heard),
      (
        'Where',
        at == null
            ? 'No place yet'
            : away.isEmpty
            ? 'On the map'
            : away == 'Here'
            ? away
            : '${away.replaceFirst(' away', '')} ${compassOf(bearingDeg(LatLng(here!.lat, here!.lon), LatLng(at.lat!, at.lon!)))}',
        null,
        NetSort.closest,
      ),
      (
        'Last check',
        last.found > 0
            ? _cap(netAgo(last.found, t))
            : last.at > 0
            ? '${_cap(netAgo(last.at, t))}${later ? '' : ', cut short'}'
            : 'Never',
        null,
        later ? null : NetSort.checked,
      ),
      if (n.group == 0) ...[
        if (n.ms > 0) ('Online in', '${(n.ms / 1000).toStringAsFixed(1)} s', null, null),
        ('Sign-in', 'None, free', null, null),
      ],
      if (n.group == 0 && checks > 0 || checks > 1) ('Checks', '$online of $checks online', null, null),
      if (later) ('Last try', '${netResult(last.came)}, ${netAgo(last.other, t)}', null, NetSort.checked),
    ];
  }
}

/// A rating: its word, and as many of four steps lit as it is good (under the word where there is no room beside it);
/// not rated, the word alone.
class _Rate extends StatelessWidget {
  const _Rate(this.word, this.rate, this.ink);
  final String word;
  final NetRate? rate;
  final Color ink;

  @override
  Widget build(BuildContext context) {
    final by = MediaQuery.textScalerOf(context).scale(13) / 13;
    return Wrap(
      spacing: 7 * by,
      runSpacing: 3 * by,
      crossAxisAlignment: WrapCrossAlignment.center,
      children: [
        Text(word, style: TextStyle(fontFamily: mono, fontSize: 14, height: 1.25, fontWeight: FontWeight.w700, letterSpacing: 0.8, color: ink)),
        if (rate case final r?)
          Row(
            mainAxisSize: MainAxisSize.min,
            spacing: 3 * by,
            children: [
              for (var i = 0; i < 4; i++)
                Container(
                  width: 13 * by,
                  height: 5 * by,
                  decoration: BoxDecoration(color: i < 4 - r.index ? ink : C.silkLine, borderRadius: BorderRadius.circular(1)),
                ),
            ],
          ),
      ],
    );
  }
}

/// What is known of a network, each under its name, in columns: three on a phone, two or one with large letters, six
/// in a wide window.
class _Known extends StatelessWidget {
  const _Known(this.cells, this.by);
  final List<(String, String, Widget?, NetSort?)> cells;

  /// What the list goes by: the cell that says it has its name lit.
  final NetSort by;

  @override
  Widget build(BuildContext context) {
    final by = MediaQuery.textScalerOf(context).scale(10) / 10;
    return LayoutBuilder(
      builder: (context, box) {
        final n = box.maxWidth >= 6 * 120 * by ? 6 : (box.maxWidth / (92 * by)).floor().clamp(1, 3);
        int flex(int at) => n == 3 ? const [4, 5, 4][at] : 1; // (the middle one of three has the distance and which way)
        return Column(
          children: [
            for (var i = 0; i < cells.length; i += n)
              Padding(
                padding: EdgeInsets.only(top: i == 0 ? 0 : 8),
                child: Row(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [for (var k = i; k < i + n; k++) Expanded(flex: flex(k - i), child: k < cells.length ? _cell(cells[k], by) : const SizedBox())],
                ),
              ),
          ],
        );
      },
    );
  }

  Widget _cell((String, String, Widget?, NetSort?) c, double by) {
    final (name, said, mark, order) = c;
    final words = Text(said, style: T.row.copyWith(fontSize: 13.5, height: 1.3));
    return Padding(
      padding: const EdgeInsets.only(right: 6),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(name.toUpperCase(), style: T.silk.copyWith(fontSize: 10, letterSpacing: 0.6, color: order == this.by ? C.accent : null)),
          const SizedBox(height: 1),
          if (mark == null) words else Row(children: [SizedBox(height: 11.5 * by, child: FittedBox(child: mark)), SizedBox(width: 6 * by), Flexible(child: words)]),
        ],
      ),
    );
  }
}

// ------------------------------------------------------------------ one network

/// All that is known of [n], with CHECK NOW (a row's tap, the live part's, a pin's on the map).
Future<void> showOpenNet(BuildContext context, OpenNet n, {NetFinder? finder, Future<bool> Function(String line)? send, FdLink? link}) => showSheet<void>(
  context: context,
  backgroundColor: C.panel,
  isScrollControlled: true,
  useSafeArea: true,
  builder: (_) => OpenNetSheet(n, finder: finder, send: send, link: link),
);

/// A network's own page, live: how far its check is, or got, and when; how that is known ([NetHow]), where its
/// sign-in page is among it; its signal, and how far off it is. CHECK NOW takes it alone, CHECK on or off and
/// whatever its signal, and the answer comes in here, step by step.
class OpenNetSheet extends StatefulWidget {
  const OpenNetSheet(this.net, {super.key, this.finder, this.send, this.link});
  final OpenNet net;
  final NetFinder? finder;
  final Future<bool> Function(String line)? send;
  final FdLink? link;

  @override
  State<OpenNetSheet> createState() => _OpenNetSheetState();
}

class _OpenNetSheetState extends State<OpenNetSheet> {
  late final NetFinder f = widget.finder ?? NetFinder.I;
  late OpenNet n = widget.net;
  Timer? _tick;

  FdLink get _link => widget.link ?? (widget.send != null ? FdLink.recon : fdLink);

  @override
  void initState() {
    super.initState();
    f.addListener(_came);
    WidgetsBinding.instance.addPostFrameCallback((_) => _ask());
    _tick = Timer.periodic(const Duration(seconds: 1), (_) {
      _ask();
      _came();
    });
  }

  @override
  void dispose() {
    _tick?.cancel();
    f.removeListener(_came);
    super.dispose();
  }

  void _came() {
    if (mounted) setState(() {});
  }

  /// What is heard is now's while this is open too (over the map there is no FREEDRIVER page to ask).
  void _ask() {
    if (mounted && _link == FdLink.recon) f.keepAsking(widget.send ?? _quiet);
  }

  void _check() {
    final to = f.toCheck(n);
    if (to == null) return;
    n = to; // this access point not heard: its network's loudest, whose page this is then
    unawaited(f.checkNow(to.mac, widget.send ?? Board.I.send));
    _came();
  }

  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final scale = MediaQuery.textScalerOf(context).scale(14) / 14;
      final small = box.maxHeight - MediaQuery.paddingOf(context).bottom < 580 * scale;
      return _sheet(context, small: small, beside: small && box.maxWidth >= 560 * scale);
    },
  );

  /// [small]: little room for its text. There it is how far a check is while it is under way and its steps once it is
  /// over, not both, and all of it closer together; [beside]: what else is known beside the steps (a phone on its side).
  Widget _sheet(BuildContext context, {required bool small, required bool beside}) {
    final link = _link, t = f.now();
    final w = f.netOf(n.mac) ?? NetGroup(n);
    final live = link == FdLink.recon && f.known ? f.live() : const NetLive(LiveAt.off);
    final now = live.busy && identical(live.net, n);
    final free = live.busy || live.at == LiveAt.next; // (a mode that took the C5 after the press: that is said)
    final next = link == FdLink.recon && free && f.asked(n.mac) && !now;
    final done = live.at == LiveAt.done && identical(live.net, n);
    final heard = f.heardNow(n);
    final group = done && live.cut.isEmpty ? groupOf(live.res) : n.group;
    final other = done && (live.cut.isNotEmpty || live.res != n.res); // (one that did not get on leaves what was found)
    final word = now
        ? 'Checking now'
        : next
        ? 'Next'
        : !other && netProved(n)
        ? 'Internet for sure'
        : done
        ? _cameOf(live)
        : netWord(f, NetGroup(n), live);
    final when = now || next ? '' : done ? 'just now' : n.checked > 0 ? netAgo(n.checked, t) : heard ? 'heard now' : '';
    final b = _button(live, link, busy: now || next);
    // how that is known; while the line above is of another check (one under way, or one that did not get on and leaves
    // what was found), whose steps these are
    final how = (now || next) && (small || n.res == NetRes.none) ? const <HowStep>[] : netHow(n, brief: small);
    final whose = n.res == NetRes.none
        ? 'Last try, ${netAgo(n.missed, t)}'
        : now || next || other
        ? '${netResult(n.res)}, ${netAgo(n.checked, t)}'
        : small && how.length > 5
        ? '' // (right under what it explains)
        : 'How it knows';
    final steps = NetHow(how, title: whose, took: n.res != NetRes.none && n.ms > 0 ? '${(n.ms / 1000).toStringAsFixed(1)} s' : '', close: small);
    final facts = [for (final (i, k, v) in openNetFacts(f, n, w, fdHere)) _Fact(i, k, v)];
    return SafeArea(
      child: Padding(
        padding: const EdgeInsets.fromLTRB(20, 0, 20, 14),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Flexible(
              child: SingleChildScrollView(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    Text(_name(n), style: T.title),
                    SizedBox(height: small ? 4 : 8),
                    Row(
                      children: [
                        NetMark(group, checking: now || next, size: 20),
                        const SizedBox(width: 8),
                        Expanded(
                          child: Text.rich(
                            TextSpan(
                              children: [
                                TextSpan(text: word, style: TextStyle(color: netColor(group, checking: now || next), fontWeight: FontWeight.w600)),
                                if (when.isNotEmpty) TextSpan(text: '  ·  $when', style: const TextStyle(color: C.muted)),
                              ],
                            ),
                            key: const ValueKey('fd-word'),
                            style: T.row,
                          ),
                        ),
                      ],
                    ),
                    SizedBox(height: small && how.isNotEmpty ? 4 : 12),
                    if (!small || how.isEmpty) ...[
                      NetSteps(now || done && !next ? live.steps : stepsOf(next ? NetRes.none : n.res), tries: now ? f.tries : 0),
                      const SizedBox(height: 10),
                    ],
                    if (how.isNotEmpty && beside)
                      Row(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Expanded(child: steps),
                          const SizedBox(width: 20),
                          Expanded(child: Column(children: facts)),
                        ],
                      )
                    else ...[
                      if (how.isNotEmpty) ...[steps, SizedBox(height: small ? 4 : 8)],
                      ...facts,
                    ],
                  ],
                ),
              ),
            ),
            SizedBox(height: small ? 6 : 10),
            if (b.update)
              Btn(
                'Open Firmware',
                key: const ValueKey('fd-firmware'),
                icon: Ph.lightning,
                expand: true,
                onTap: () {
                  final nav = Navigator.of(context);
                  nav.pop();
                  nav.push(MaterialPageRoute<void>(builder: (_) => const FirmwareView()));
                },
              )
            else
              Btn('Check now', key: const ValueKey('fd-check'), icon: Ph.wifiHigh, expand: true, onTap: b.ready ? _check : null),
            SizedBox(height: small ? 6 : 8),
            Text(b.say, key: const ValueKey('fd-why'), textAlign: TextAlign.center, style: T.meta.copyWith(color: b.fault ? C.red : null, height: 1.35)),
          ],
        ),
      ),
    );
  }

  static const _does = 'A new random name and address, never a sign-in.';

  /// CHECK NOW as it can be pressed now, and what is said under it: what it does, or why it cannot be, or why
  /// the last press came to nothing.
  ({bool ready, bool update, bool fault, String say}) _button(NetLive l, FdLink link, {required bool busy}) {
    ({bool ready, bool update, bool fault, String say}) no(String say, {bool update = false}) => (ready: false, update: update, fault: false, say: say);
    if (link == FdLink.none) return no('Connect a Recon to check it.');
    if (link == FdLink.ouispy) return no('An OUI SPY has no C5 to check it with.');
    if (!f.known) return f.missing && link == FdLink.recon ? no('Update the Recon: its firmware has no FREEDRIVER yet.', update: true) : no(_does);
    switch (l.at) {
      case LiveAt.old:
        return no('Update the C5: its firmware has no FREEDRIVER yet.', update: true);
      case LiveAt.noc5:
        return no('C5 busy: ${_heldC5(f.who, noc5: true)}');
      case LiveAt.silent:
        return no('C5 silent. $_silentC5');
      case LiveAt.paused:
        return no('Paused. ${_heldC5(f.who, noc5: false)}');
      default:
    }
    if (busy) return no(_does);
    final miss = f.missOf(n.mac);
    final fault = miss == NetMiss.fault || miss == NetMiss.none && l.at == LiveAt.fault;
    final say = switch (miss) {
      _ when fault => 'C5 fault: its Wi-Fi failed${f.err.isEmpty ? '' : ' (${f.err})'}. Press Check now again.',
      NetMiss.notHeard => 'Not heard: it may be out of range.',
      NetMiss.paused => 'Paused. ${_heldC5(f.missWho, noc5: false)}',
      NetMiss.noc5 => 'C5 busy: ${_heldC5(f.missWho, noc5: true)}',
      NetMiss.silent => 'C5 silent. $_silentC5',
      _ => '',
    };
    if (say.isEmpty && f.toCheck(n) == null) return no('Not heard now: it has to be in range.');
    return (ready: true, update: false, fault: fault, say: say.isEmpty ? _does : say);
  }
}

/// What else is known of a network, the most telling first: a later try that did not get on, what its beacon says,
/// its signal, when it was last heard, how far off it is. (What its check found, and how, is [netHow]'s.)
List<(IconData, String, String)> openNetFacts(NetFinder f, OpenNet n, NetGroup w, FdHere? here) {
  final t = f.now(), away = netAway(n, here), heard = f.heardNow(n);
  final signal = [if (n.rssi != null) '${n.rssi} dBm', if (n.ch > 0) 'channel ${n.ch}'].join(', ');
  final beacon = [if (n.ant.isNotEmpty) n.ant, if (n.adv == 'portal') 'sign in first' else if (n.adv == 'unsure') 'internet not promised'].join(', ');
  final missWhy = _because(n.miss, n.missWhy);
  final miss = isCut(n.miss, n.missWhy) ? netCut(n.missWhy) : '${netResult(n.miss)}${missWhy.isEmpty ? '' : ': $missWhy'}';
  return [
    if (n.res != NetRes.none && n.miss != NetRes.none) (Ph.clockCounterClockwise, 'Last try', '$miss, ${netAgo(n.missed, t)}'),
    if (beacon.isNotEmpty) (Ph.broadcast, 'Beacon', _cap(beacon)),
    if (signal.isNotEmpty) (Ph.cellSignalHigh, 'Signal', _cap(signal)),
    if (!heard) (Ph.clock, 'Last heard', _cap(netAgo(n.heard > 0 ? n.heard : n.last, t))),
    (Ph.mapPin, 'Place', !n.placed ? 'No GPS fix when heard: not on the map' : away.isEmpty ? 'On the map' : away),
    if (w.aps.length > 1) (Ph.wifiHigh, 'Access points', '${w.aps.length} of this name here'),
    (Ph.fingerprint, 'MAC', n.mac),
  ];
}

/// How it is known: the steps of the check behind what a network's sheet says of it ([netHow]), each with how it came
/// out, the last one, which decided it, the stronger; over them [title], whose they are ('': no head), and how long
/// they took in all. [close]: closer together, on a small screen.
class NetHow extends StatelessWidget {
  const NetHow(this.steps, {super.key, required this.title, this.took = '', this.close = false});
  final List<HowStep> steps;
  final String title, took;
  final bool close;

  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      if (title.isNotEmpty) ...[
        SectionLine(
          title: Text(title.toUpperCase(), style: T.label.copyWith(color: C.title)),
          trailing: took.isEmpty ? null : Text(took, style: T.body.copyWith(color: C.text, fontSize: 13.5, height: 1.35)),
        ),
        const SizedBox(height: 4),
      ],
      for (final (i, (came, say)) in steps.indexed) _row(context, came, say, last: i == steps.length - 1),
    ],
  );

  Widget _row(BuildContext context, StepIs came, String say, {required bool last}) {
    final style = T.body.copyWith(color: C.text, fontSize: 13.5, height: 1.35, fontWeight: last ? FontWeight.w600 : null);
    final (icon, ink, word) = switch (came) {
      StepIs.yes => (Ph.check, C.accent, 'Done'),
      StepIs.ask => (Ph.signIn, C.title, 'Sign-in page'),
      StepIs.no => (Ph.x, C.red, 'Failed'),
      _ => (Ph.minus, C.text, 'Nothing told'),
    };
    return Padding(
      padding: EdgeInsets.symmetric(vertical: close ? 1 : 2),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          // (beside its first line, whatever the text's size)
          SizedBox(
            height: MediaQuery.textScalerOf(context).scale(13.5) * 1.35,
            child: Icon(icon, size: 14, color: ink, semanticLabel: word),
          ),
          const SizedBox(width: 8),
          Expanded(child: Text(say, style: style)),
        ],
      ),
    );
  }
}

/// A line of what is known, its name at the left, as the app's detail rows are (KV), closer together: a
/// network's sheet fits a small phone.
class _Fact extends StatelessWidget {
  const _Fact(this.icon, this.k, this.v);
  final IconData icon;
  final String k, v;

  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 3),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        SizedBox(
          width: 122,
          child: Padding(
            padding: const EdgeInsets.only(top: 2),
            child: Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Icon(icon, size: 13, color: C.silk),
                const SizedBox(width: 6),
                Flexible(child: Text(k.toUpperCase(), style: T.silk)),
              ],
            ),
          ),
        ),
        const SizedBox(width: 4),
        Expanded(child: Text(v, style: T.body.copyWith(color: C.text, fontSize: 13.5, height: 1.35))),
      ],
    ),
  );
}
