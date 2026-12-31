// PCAP > Probes: the probe database (data/probes.dart) to explore. The counts, then the
// networks asked for by name or the devices that asked, each sortable, in a panel of its own
// that scrolls inside the page. A network shows how many devices ask for it and how often,
// the bands, how many of them hide behind a random address, their makers, the access points
// on your wardrives that carry its name, and the devices asking (a few, or all). A device
// shows every network it asked for, its maker (from its MAC, looked up on this phone), the
// name you gave it and what a detector matched, its probes, signal and bands, and the other
// MACs that asked for exactly the same networks.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/car_screen.dart' show CarScreen;
import '../data/lookup.dart';
import '../data/probe_intel.dart';
import '../data/probe_ranks.dart';
import '../data/probes.dart';
import '../theme.dart';
import 'common.dart';
import 'drones_view.dart' show shortAge;
import 'search_view.dart';
import '../data/desk.dart' show thisMachine;
import '../data/blue_modes.dart' show Board;
import '../data/steady.dart';
import '../main.dart' show App;

/// The page's first lines: who hears the probes (the board on the phone: a Recon whenever its C5
/// scans, an OUI SPY whenever its own radio listens to Wi-Fi), and where the makers and the
/// database live.
String probesIntroText() =>
    'Phones and laptops asking for Wi-Fi networks they know, heard by ${Board.I.who} '
    '${Board.I.ouiSpy ? 'whenever it listens to Wi-Fi (wardriving, the PCAP mode or a capture)' : 'whenever it scans (more during a capture)'}. '
    'Makers come from each MAC, looked up on $thisMachine. Kept on $thisMachine.';

/// What the app already knows of a MAC: the name you gave it, what a detector matched.
typedef ProbeKnown = ({String alias, String detected});

/// What the app knows of [mac] (upper case, as the probe database keys it): the name you gave
/// it, what a detector matched.
ProbeKnown probeKnown(String mac) {
  final m = App.I.m;
  return (alias: m.aliasOf(mac), detected: m.targets[mac]?.descr ?? '');
}

/// The probe database to explore: the counts, then the networks or the devices, sortable.
class ProbesView extends StatelessWidget {
  const ProbesView({super.key, required this.q, this.probes, this.know, this.mapped, this.lead});

  /// The shared search, in lower case.
  final String q;

  /// The database: the app's own ([Probes.I]) unless a test gives one.
  final Probes? probes;

  /// What the app knows of a MAC (nothing unless given).
  final ProbeKnown Function(String mac)? know;

  /// The access points on the wardrives by network name (none unless given).
  final ProbeMapped? mapped;

  /// On a car's low, wide screen: what the page it is in has over its controls, which stand beside
  /// the list there. Null: the page is as tall as it is, inside one that scrolls.
  final List<Widget>? lead;

  @override
  Widget build(BuildContext context) {
    final p = probes ?? Probes.I;
    return ListenableBuilder(
      listenable: p,
      builder: (context, _) {
        final counts = ReadoutStrip([
          ('Devices', '${p.devices.length}', C.cyan),
          ('Named', '${p.named}', C.violet),
          ('Networks', '${p.networks}', C.amber),
          ('This run', '${p.total}', C.green),
        ]);
        if (lead != null) return ProbeBoard(probes: p, q: q, know: know, mapped: mapped, side: [...lead!, counts]);
        return Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            counts,
            Padding(
              padding: const EdgeInsets.fromLTRB(18, 10, 16, 0),
              child: Text(probesIntroText(), style: T.meta),
            ),
            ProbeBoard(probes: p, q: q, know: know, mapped: mapped),
          ],
        );
      },
    );
  }
}

/// The networks or the devices, sortable, in a panel of its own height that scrolls inside the
/// page (the page takes over at its ends). Put in order once per change of the database, the
/// search or the sort, and held still while a finger is on the list. Networks: each name asked
/// for (the most devices asking, asked for last, asked the most times, or A to Z). Devices:
/// every device that asked (the most networks, heard last, the strongest, the most probes, or
/// by maker). The view and the sorts stay while the app runs.
class ProbeBoard extends StatefulWidget {
  const ProbeBoard({super.key, required this.probes, required this.q, this.know, this.mapped, this.side});
  final Probes probes;

  /// The shared search, in lower case.
  final String q;

  /// What the app knows of a MAC (nothing unless given).
  final ProbeKnown Function(String mac)? know;

  /// The access points on the wardrives by network name (none unless given).
  final ProbeMapped? mapped;

  /// On a car's low, wide screen: what stands over its own switches, beside the list, which then has
  /// all of the page's height.
  final List<Widget>? side;

  /// Back to the networks, sorted by devices (tests).
  static void reset() {
    _ProbeBoardState._view = 0;
    _ProbeBoardState._netSort = NetSort.devices;
    _ProbeBoardState._devSort = DevSort.networks;
  }

  @override
  State<ProbeBoard> createState() => _ProbeBoardState();
}

class _ProbeBoardState extends State<ProbeBoard> {
  static int _view = 0; // 0 networks, 1 devices
  static NetSort _netSort = NetSort.devices;
  static DevSort _devSort = DevSort.networks;

  static const _netSorts = [(NetSort.devices, 'Most devices'), (NetSort.recent, 'Recent'), (NetSort.asked, 'Asked'), (NetSort.name, 'A-Z')];
  static const _devSorts = [
    (DevSort.networks, 'Most networks'),
    (DevSort.recent, 'Recent'),
    (DevSort.signal, 'Signal'),
    (DevSort.probes, 'Probes'),
    (DevSort.maker, 'Maker'),
  ];

  final _sc = [ScrollController(), ScrollController()];
  final _nets = _Memo<Ranking<NetRank>>();
  final _devs = _Memo<Ranking<ProbeDev>>();
  final _names = _Memo<Set<String>>();
  final _twins = _Memo<ProbeTwins>();
  Timer? _later; // a big database's catch-up, once its turn comes
  final _sums = <String, NetSummary>{};
  final _askers = <String, List<ProbeDev>>{};
  int _perRev = -1; // the database's rev the summaries and askers are for
  final _openNets = <String>{}; // networks showing every device that asks for them
  int _touch = 0; // fingers on the list
  Timer? _tick;

  /// The cards stay where they are under a finger or a scroll: a tap lands on the card it was
  /// aimed at, however fast the probes come in.
  bool get _hold => _touch > 0 || (_sc[_view].hasClients && _sc[_view].position.isScrollingNotifier.value);

  @override
  void initState() {
    super.initState();
    // the ages ("5m") move on while nothing new is heard
    _tick = Timer.periodic(const Duration(seconds: 30), (_) {
      if (mounted && !_hold) setState(() {});
    });
    widget.mapped?.addListener(_mappedIn);
  }

  @override
  void didUpdateWidget(ProbeBoard old) {
    super.didUpdateWidget(old);
    if (!identical(old.probes, widget.probes)) {
      for (final m in [_nets, _devs, _names, _twins]) {
        m.clear();
      }
      _perRev = -1;
    }
    if (!identical(old.mapped, widget.mapped)) {
      old.mapped?.removeListener(_mappedIn);
      widget.mapped?.addListener(_mappedIn);
    }
  }

  @override
  void dispose() {
    _tick?.cancel();
    _later?.cancel();
    widget.mapped?.removeListener(_mappedIn);
    for (final c in _sc) {
      c.dispose();
    }
    super.dispose();
  }

  void _mappedIn() {
    if (mounted) setState(() {});
  }

  /// A big database's turn to be put in order again comes in [d]: catch up then, if nothing
  /// else has by then.
  void _catchUp(Duration d) {
    _later ??= Timer(d + const Duration(milliseconds: 20), () {
      _later = null;
      if (mounted && !_hold) setState(() {});
    });
  }

  /// Let go: catch up with what came in meanwhile.
  void _release() {
    if (_hold || !mounted) return;
    final rev = widget.probes.rev;
    if (_nets.stale(rev) || _devs.stale(rev)) setState(() {});
  }

  bool _onScroll(ScrollNotification n) {
    // still scrolling while the end goes out: catch up once it has
    if (n.depth == 0 && n is ScrollEndNotification) Future.microtask(_release);
    return false;
  }

  /// The search set to [name], or cleared when it already is.
  void _filter(String name) => searchQuery.value = widget.q == name.trim().toLowerCase() ? '' : name;

  /// A network's summary and the devices asking for it, worked out once per change of the
  /// database (when a card first shows).
  void _fresh(Probes p) {
    if (_perRev == p.rev) return;
    _perRev = p.rev;
    _sums.clear();
    _askers.clear();
  }

  @override
  Widget build(BuildContext context) {
    final p = widget.probes, q = widget.q, hold = _hold, v = _view;
    // a database past this many devices is put in order as often as its size allows (see
    // [_Memo]): every device stays in it
    final big = p.devices.length > 20000;
    final color = v == 0 ? C.amber : C.cyan;
    final now = clockNow();
    late final int total, shown;
    late final Widget Function(BuildContext, int) item;
    if (v == 0) {
      final r = _nets.of(p.rev, '$q|${_netSort.name}', () => rankNetworks(p.devices.values, q, _netSort), hold: hold, big: big);
      final nets = r.list;
      total = r.total;
      shown = nets.length;
      final mapped = widget.mapped;
      if (mapped != null && total > 0) {
        final names = _names.of(p.rev, '', () => {...p.ssidDevices().keys}, hold: hold);
        WidgetsBinding.instance.addPostFrameCallback((_) => mapped.want(names));
      }
      _fresh(p);
      item = (context, i) {
        final n = nets[i];
        return _NetCard(
          n,
          place: i + 1,
          now: now,
          rule: i > 0,
          sum: _sums.putIfAbsent(n.ssid, () => NetSummary(n)),
          askers: _askers.putIfAbsent(n.ssid, () => askersOf(n)),
          open: _openNets.contains(n.ssid),
          onMore: () => setState(() => _openNets.contains(n.ssid) ? _openNets.remove(n.ssid) : _openNets.add(n.ssid)),
          mapped: mapped?.of(n.ssid),
        );
      };
    } else {
      final r = _devs.of(p.rev, '$q|${_devSort.name}', () => rankDevices(p.devices.values, q, _devSort, true), hold: hold, big: big);
      final devs = r.list;
      total = r.total;
      shown = devs.length;
      final twins = _twins.of(p.rev, '', () => ProbeTwins(p.devices.values), hold: hold, big: big);
      item = (context, i) {
        final d = devs[i];
        return _DevCard(d, place: i + 1, now: now, q: q, onFilter: _filter, twins: twins.count(d), known: widget.know?.call(d.mac), rule: i > 0);
      };
    }
    final shownFor = v == 0 ? _nets : _devs;
    if (!hold && shownFor.stale(p.rev)) _catchUp(shownFor.wait);
    final unit = v == 0 ? 'network' : 'device';
    final side = widget.side, car = side != null;
    final maxH = car ? double.infinity : math.max(320.0, MediaQuery.sizeOf(context).height * 0.72);
    final pick = Seg<int>(items: const [(0, 'Networks'), (1, 'Devices')], value: v, color: color, onChanged: (x) => setState(() => _view = x));
    // how the list is put in order: every choice in view (on a second line when they do
    // not fit on one), none scrolled off
    final sorts = [
      if (v == 0)
        for (final (k, label) in _netSorts) Chip2(label, on: k == _netSort, color: color, onTap: () => setState(() => _netSort = k))
      else
        for (final (k, label) in _devSorts) Chip2(label, on: k == _devSort, color: color, onTap: () => setState(() => _devSort = k)),
    ];
    Future<void> clear() async {
      if (await confirm(context, 'Clear the probe database?', 'Every saved probe request goes.', yes: 'Clear')) p.clear();
    }

    final count = q.isEmpty || total == 0 ? '$total ${unit.toUpperCase()}${total == 1 ? '' : 'S'}' : '$shown OF $total';
    final list = Panel(
      padding: EdgeInsets.zero,
      margin: car ? const EdgeInsets.all(8) : const EdgeInsets.fromLTRB(16, 0, 16, 4),
      child: shown == 0
          ? Empty(
              total == 0 ? (v == 0 ? 'No network asked for yet' : 'No device heard asking yet') : 'Nothing matches',
              body: total == 0
                  ? (v == 0
                        ? 'Phones and laptops asking for networks they know by name land here.'
                        : 'Phones and laptops asking for Wi-Fi networks land here, with every network each one names.')
                  : 'No $unit here has "$q" in ${v == 0 ? 'its name, or in the MAC of a device asking for it' : 'its MAC, its maker or the names it asks for'}.',
              icon: total == 0 ? Ph.ranking : Ph.magnifyingGlass,
              color: color,
            )
          : ConstrainedBox(
              constraints: BoxConstraints(maxHeight: maxH),
              child: Listener(
                onPointerDown: (_) => _touch++,
                onPointerUp: (_) {
                  _touch = math.max(0, _touch - 1);
                  _release();
                },
                onPointerCancel: (_) {
                  _touch = math.max(0, _touch - 1);
                  _release();
                },
                child: ScrollChain(
                  child: NotificationListener<ScrollNotification>(
                    onNotification: _onScroll,
                    child: RawScrollbar(
                      controller: _sc[v],
                      thumbColor: color.withValues(alpha: 0.5),
                      thickness: 3,
                      radius: const Radius.circular(2),
                      crossAxisMargin: 1.5,
                      mainAxisMargin: 4,
                      child: ListView.builder(
                        key: PageStorageKey('probe-board-$v'),
                        controller: _sc[v],
                        // a few cards: the panel only as tall as they are
                        shrinkWrap: shown <= 8,
                        physics: const ClampingScrollPhysics(),
                        padding: EdgeInsets.zero,
                        itemCount: shown,
                        itemBuilder: item,
                      ),
                    ),
                  ),
                ),
              ),
            ),
    );
    if (side != null) {
      return CarSplit(
        side: [...side, pick, CarWrap(children: sorts), Btn('Clear', icon: Ph.trash, kind: BtnKind.ghost, color: C.red, onTap: clear)],
        child: list,
      );
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead(
          'Explore',
          icon: Ph.magnifyingGlass,
          trailing: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Text(count, style: T.silk),
              IconButton(tooltip: 'Clear the probe database', icon: const Icon(Ph.trash, size: 18), onPressed: clear),
            ],
          ),
        ),
        Padding(padding: const EdgeInsets.fromLTRB(16, 0, 16, 0), child: pick),
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 8, 16, 8),
          child: Wrap(spacing: 8, runSpacing: 8, children: sorts),
        ),
        list,
      ],
    );
  }
}

/// A value worked out again only when the database moved on ([rev]) or what it is for
/// changed ([id]: the search and the sort); while [hold], a new rev keeps the old. For a
/// [big] database a value that takes long to work out (over 20 ms) is worked out again at
/// most every eight times as long as it took, never more than 3 s apart, so the screen keeps
/// drawing however many devices there are; a new search or sort is always worked out at once.
class _Memo<V> {
  V? _v;
  int _rev = -1;
  String? _id;
  bool _big = false;
  int _took = 0; // microseconds the last one took
  final _since = Stopwatch();

  /// How long until a new rev is worked out ([Duration.zero]: at once).
  Duration get wait {
    if (!_big || _took < 20000) return Duration.zero;
    final left = math.min(_took * 8, 3000000) - _since.elapsedMicroseconds;
    return left > 0 ? Duration(microseconds: left) : Duration.zero;
  }

  V of(int rev, String id, V Function() make, {bool hold = false, bool big = false}) {
    _big = big;
    if (_v == null || id != _id || (rev != _rev && !hold && wait == Duration.zero)) {
      final sw = Stopwatch()..start();
      _v = make();
      _took = sw.elapsedMicroseconds;
      _since
        ..reset()
        ..start();
      _rev = rev;
      _id = id;
    }
    return _v as V;
  }

  /// Worked out before the database last moved on.
  bool stale(int rev) => _v != null && rev != _rev;

  void clear() {
    _v = null;
    _id = null;
  }
}

/// The small capitals the cards' facts are printed in.
final _facts = T.silk.copyWith(fontSize: 9.5, letterSpacing: 0.9, height: 1.5);

/// [s] as one piece: a line breaks between facts, never inside one.
String _whole(String s) => s.replaceAll(' ', '\u00A0');

/// When [ts] was, for a fact: "just now" or "3H AGO".
String _ago(double ts, double now) {
  final a = shortAge(ts, now);
  return a == 'now' ? 'JUST NOW' : '${a.toUpperCase()} AGO';
}

/// A card's place in the list, the top three lit.
class _Place extends StatelessWidget {
  const _Place(this.place, this.color);
  final int place;
  final Color color;
  @override
  Widget build(BuildContext context) {
    final podium = place <= 3;
    return SizedBox(
      width: 36,
      // a place in the thousands shrinks to fit
      child: FittedBox(
        fit: BoxFit.scaleDown,
        alignment: Alignment.centerRight,
        child: Text(
          '$place',
          maxLines: 1,
          style: TextStyle(
            fontFamily: mono,
            fontSize: 13,
            height: 1.25,
            fontWeight: podium ? FontWeight.w700 : FontWeight.w500,
            color: podium ? color : C.silk,
          ),
        ),
      ),
    );
  }
}

/// A card in the panel: its place, then what it shows; a rule above it but the first's.
class _Card extends StatelessWidget {
  const _Card({required this.place, required this.color, required this.rule, required this.child, this.onTap});
  final int place;
  final Color color;
  final bool rule;
  final Widget child;
  final VoidCallback? onTap;
  @override
  Widget build(BuildContext context) => Material(
    type: MaterialType.transparency,
    child: InkWell(
      onTap: onTap,
      child: Container(
        decoration: rule ? const BoxDecoration(border: Border(top: BorderSide(color: C.silkLine))) : null,
        padding: const EdgeInsets.fromLTRB(0, 11, 12, 11),
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Padding(padding: const EdgeInsets.only(top: 1), child: _Place(place, color)),
            const SizedBox(width: 12),
            Expanded(child: child),
          ],
        ),
      ),
    ),
  );
}

/// A count and its unit ("31 devices"), the count in [color].
Widget _count(int n, String unit, Color color) => Text.rich(
  TextSpan(
    children: [
      TextSpan(
        text: '$n',
        style: TextStyle(fontFamily: mono, fontSize: 13.5, fontWeight: FontWeight.w600, color: color),
      ),
      TextSpan(text: ' $unit${n == 1 ? '' : 's'}', style: T.silk.copyWith(fontSize: 10, letterSpacing: 0.3)),
    ],
  ),
  maxLines: 1,
  style: const TextStyle(height: 1.25),
);

/// How long since [ts], green under a minute.
Widget _age(double ts, double now) => Text(
  shortAge(ts, now),
  maxLines: 1,
  style: T.code.copyWith(fontSize: 10.5, height: 1.3, color: ts > 0 && now - ts < 60 ? C.green : C.muted),
);

/// A labelled fact on a card of its own line: "MAKERS  Apple 9 · Samsung 4".
Widget _labelled(String label, String text, {Color labelColor = C.silk}) => Text.rich(
  TextSpan(
    children: [
      TextSpan(text: '$label  ', style: _facts.copyWith(color: labelColor)),
      TextSpan(text: text, style: T.meta.copyWith(fontSize: 12.5, height: 1.35, color: C.soft)),
    ],
  ),
);

/// A network asked for by name: its place, its name and how many devices ask for it; how
/// many times they asked and when last; the bands, how many hide behind a random address, and
/// that only one device asks for it (often a home or a work network); the makers of the
/// devices asking; the access points on your wardrives that carry its name; and the devices
/// asking, the first few or all (a tap on the card), each a tap from its page.
class _NetCard extends StatelessWidget {
  const _NetCard(
    this.r, {
    required this.place,
    required this.now,
    required this.sum,
    required this.askers,
    required this.open,
    required this.onMore,
    this.mapped,
    this.rule = false,
  });
  final NetRank r;
  final int place;
  final double now;
  final NetSummary sum;
  final List<ProbeDev> askers;
  final bool open, rule;
  final VoidCallback onMore;
  final (int, double)? mapped;

  static const _few = 3;

  /// Every device, or fewer again. Closing a long list whose top ran off the panel brings the
  /// card's top back first, so the list does not end up past it.
  void _more(BuildContext context) {
    if (open) Scrollable.ensureVisible(context, alignmentPolicy: ScrollPositionAlignmentPolicy.keepVisibleAtStart);
    onMore();
  }

  @override
  Widget build(BuildContext context) {
    final n = r.devices;
    final more = askers.length > _few;
    final facts = [
      if (bandsText(sum.bands).isNotEmpty) bandsText(sum.bands),
      if (sum.random > 0) '${sum.random} RANDOM ADDRESS${sum.random == 1 ? '' : 'ES'}',
    ];
    final makers = [for (final (m, k) in sum.makers.take(4)) '$m\u00A0$k'];
    final m = mapped;
    return _Card(
      place: place,
      color: C.amber,
      rule: rule,
      onTap: more ? () => _more(context) : null,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Expanded(
                child: Text(r.ssid, style: T.row.copyWith(fontSize: 14.5, height: 1.25)), // wraps, never cut short
              ),
              const SizedBox(width: 10),
              _count(n, 'device', C.amber),
            ],
          ),
          const SizedBox(height: 3),
          Row(
            children: [
              Expanded(
                child: Text('Asked ${r.times} time${r.times == 1 ? '' : 's'}', style: T.meta.copyWith(fontSize: 12.5, height: 1.3, color: C.soft)),
              ),
              _age(r.last, now),
            ],
          ),
          if (facts.isNotEmpty) Text(facts.map(_whole).join('  ·  '), style: _facts),
          if (n == 1) Text('ONLY ONE DEVICE ASKS FOR IT', style: _facts.copyWith(color: C.hot)),
          if (makers.isNotEmpty) ...[
            const SizedBox(height: 2),
            _labelled('MAKERS', [...makers, if (sum.makers.length > 4) '${sum.makers.length - 4} more'].join('  ·  ')),
          ],
          if (m != null) ...[
            const SizedBox(height: 2),
            _labelled(
              'ON YOUR WARDRIVES',
              '${m.$1} access point${m.$1 == 1 ? '' : 's'}, ${_whole('last heard ${shortAge(m.$2, now) == 'now' ? 'just now' : '${shortAge(m.$2, now)} ago'}')}',
              labelColor: C.green,
            ),
          ],
          const SizedBox(height: 8),
          Wrap(
            spacing: 6,
            runSpacing: 6,
            crossAxisAlignment: WrapCrossAlignment.center,
            children: [
              for (final d in open ? askers : askers.take(_few)) _DevChip(d, d.ssids[r.ssid] ?? 0),
              if (more)
                InkWell(
                  onTap: () => _more(context),
                  child: Padding(
                    padding: CarScreen.I.on ? const EdgeInsets.symmetric(horizontal: 10, vertical: 13) : const EdgeInsets.symmetric(horizontal: 4, vertical: 4),
                    child: Text(
                      open ? 'SHOW FEWER' : 'SHOW ALL ${askers.length}',
                      style: T.silk.copyWith(fontSize: 10, letterSpacing: 1, height: 1.2, color: C.amber),
                    ),
                  ),
                ),
            ],
          ),
        ],
      ),
    );
  }
}

/// A device asking for a network: its MAC, RANDOM or its maker, and how many times it asked;
/// a tap opens it.
class _DevChip extends StatelessWidget {
  const _DevChip(this.d, this.times);
  final ProbeDev d;
  final int times;
  @override
  Widget build(BuildContext context) {
    final v = d.random ? null : Lookup.I.vendor(d.mac);
    return Material(
      color: C.cyan.withValues(alpha: 0.05),
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(3),
        side: BorderSide(color: C.cyan.withValues(alpha: 0.4)),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: () => openDevice(context, d.mac),
        child: Padding(
          padding: EdgeInsets.symmetric(horizontal: 7, vertical: CarScreen.I.on ? 10 : 4),
          child: Text.rich(
            TextSpan(
              children: [
                TextSpan(text: d.mac, style: T.code.copyWith(color: C.text, fontSize: 12, height: 1.25)),
                if (d.random)
                  const TextSpan(
                    text: '  RANDOM',
                    style: TextStyle(fontFamily: mono, fontSize: 10, fontWeight: FontWeight.w600, letterSpacing: 0.8, color: C.violet),
                  )
                else if (v != null && v.isNotEmpty)
                  TextSpan(text: '  ${shortMaker(v)}', style: T.meta.copyWith(fontSize: 12, height: 1.25, color: C.soft)),
                if (times > 1)
                  TextSpan(
                    text: '  ${times}x',
                    style: const TextStyle(fontFamily: mono, fontSize: 11.5, fontWeight: FontWeight.w600, color: C.amber),
                  ),
              ],
            ),
          ),
        ),
      ),
    );
  }
}

/// A device that asked for networks, all of it at a glance: its place, its MAC (RANDOM when
/// the address is randomised) and how many networks it asked for; who made it (the registered
/// maker of its prefix, or that a random address hides it) and when it was last heard; the
/// name you gave it and what a detector matched; every network it asked for, the most asked
/// first (a tap filters the page by it, lit while it does); and its facts: probes, the
/// strongest signal, the bands it was heard on, when it was first heard, and the other MACs
/// that asked for exactly the same networks (a phone changing its random address keeps asking
/// for the same saved networks). A tap anywhere else opens the device.
class _DevCard extends StatelessWidget {
  const _DevCard(this.d, {required this.place, required this.now, required this.q, required this.onFilter, this.twins = 0, this.known, this.rule = false});
  final ProbeDev d;
  final int place;
  final double now;

  /// The search, lower case: the network it names is lit.
  final String q;
  final ValueChanged<String> onFilter;
  final int twins;
  final ProbeKnown? known;
  final bool rule;

  @override
  Widget build(BuildContext context) {
    final names = namesOf(d);
    final maker = makerOf(d.mac);
    final alias = known?.alias ?? '', det = known?.detected ?? '';
    final facts = [
      '${d.count} PROBE${d.count == 1 ? '' : 'S'}',
      if (bandsOf(d).isNotEmpty) bandsOf(d),
      if (d.first > 0) 'FIRST HEARD ${_ago(d.first, now)}',
    ];
    return _Card(
      place: place,
      color: C.cyan,
      rule: rule,
      onTap: () => openDevice(context, d.mac),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              Expanded(
                // the MAC is never cut short, whole on one line (with no room, large text on a
                // narrow phone, it shrinks to fit rather than break between its bytes): RANDOM goes
                // under it when there is no room beside it
                child: Wrap(
                  spacing: 7,
                  runSpacing: 3,
                  crossAxisAlignment: WrapCrossAlignment.center,
                  children: [
                    FittedBox(
                      fit: BoxFit.scaleDown,
                      alignment: Alignment.centerLeft,
                      child: Text(d.mac, maxLines: 1, softWrap: false, style: T.code.copyWith(color: C.text, fontSize: 13, height: 1.25)),
                    ),
                    if (d.random) const Tag('Random', color: C.violet),
                  ],
                ),
              ),
              const SizedBox(width: 10),
              if (names.isEmpty) Text('ANY NETWORK', style: _facts) else _count(names.length, 'network', C.cyan),
            ],
          ),
          const SizedBox(height: 3),
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Expanded(
                child: Text(maker.isEmpty ? '-' : maker, style: T.meta.copyWith(fontSize: 12.5, height: 1.3, color: d.random ? C.violet : C.soft)),
              ),
              const SizedBox(width: 10),
              _age(d.last, now),
            ],
          ),
          if (alias.isNotEmpty || det.isNotEmpty) ...[
            const SizedBox(height: 3),
            Wrap(
              spacing: 12,
              runSpacing: 2,
              children: [if (alias.isNotEmpty) _known(Ph.tag, alias, C.accent), if (det.isNotEmpty) _known(PhF.warning, det, C.hot)],
            ),
          ],
          const SizedBox(height: 8),
          if (names.isEmpty)
            Text('Asks for any network, never one by name', style: T.meta.copyWith(fontSize: 12.5, height: 1.3))
          else
            Wrap(
              spacing: 6,
              runSpacing: 6,
              children: [for (final (s, n) in names) _NetChip(s, n, on: q.isNotEmpty && q == s.trim().toLowerCase(), onTap: () => onFilter(s))],
            ),
          const SizedBox(height: 7),
          Text.rich(
            TextSpan(
              children: [
                TextSpan(text: _whole(facts.first)),
                const TextSpan(text: '  ·  '),
                TextSpan(
                  text: _whole('${d.rssi ?? '-'} DBM'),
                  style: TextStyle(color: C.rssi(d.rssi)),
                ),
                for (final f in facts.skip(1)) TextSpan(text: '  ·  ${_whole(f)}'),
              ],
            ),
            style: _facts,
          ),
          if (twins > 0)
            Text('SAME ${names.length} NETWORKS AS $twins OTHER MAC${twins == 1 ? '' : 'S'}', style: _facts.copyWith(color: C.violet)),
        ],
      ),
    );
  }

  static Widget _known(IconData icon, String text, Color color) => Row(
    mainAxisSize: MainAxisSize.min,
    children: [
      Icon(icon, size: 12, color: color),
      const SizedBox(width: 5),
      Flexible(
        child: Text(text, style: T.row.copyWith(fontSize: 13, height: 1.3, color: color)),
      ),
    ],
  );
}

/// A network a device asked for, and how many times: a tap filters the page by it (lit while
/// it does).
class _NetChip extends StatelessWidget {
  const _NetChip(this.name, this.times, {required this.on, required this.onTap});
  final String name;
  final int times;
  final bool on;
  final VoidCallback onTap;
  @override
  Widget build(BuildContext context) => Material(
    color: C.amber.withValues(alpha: on ? 0.16 : 0.05),
    shape: RoundedRectangleBorder(
      borderRadius: BorderRadius.circular(3),
      side: BorderSide(color: C.amber.withValues(alpha: on ? 0.95 : 0.45)),
    ),
    clipBehavior: Clip.antiAlias,
    child: InkWell(
      onTap: onTap,
      child: Padding(
        padding: EdgeInsets.symmetric(horizontal: 8, vertical: CarScreen.I.on ? 10 : 4),
        child: Text.rich(
          TextSpan(
            children: [
              TextSpan(text: name, style: T.row.copyWith(fontSize: 13, height: 1.25, color: on ? C.amber : C.text)),
              if (times > 1)
                TextSpan(
                  text: '  ${times}x',
                  style: const TextStyle(fontFamily: mono, fontSize: 11.5, fontWeight: FontWeight.w600, color: C.amber),
                ),
            ],
          ),
        ),
      ),
    ),
  );
}
