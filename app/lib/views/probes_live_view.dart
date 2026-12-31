// PROBES LIVE (WARDRIVE > Wardrive settings > Probe requests): the Wi-Fi probe requests heard
// nearby as they come in, newest first (data/probes.dart ProbeLive). Every one since the app
// started is kept, however many: the list is never cut. They come from the board on this phone:
// a Recon's C5 scanner in every role, an OUI SPY's own radio while it listens to Wi-Fi, and a
// capture's frames (each a device's first ask for a network at once, the same ask once a minute:
// firmware probe_gate.h). A row is one probe request: the device (its MAC whole, RANDOM for a
// randomised address, its maker from its MAC looked up on this phone or that a random address
// hides it, the name you gave it, what a detector matched), the network it asked for or ANY
// NETWORK for a wildcard ask, its signal, its band and channel, and when (the time and how long
// ago). A tap opens the device. Scrolled down, the rows hold still under the finger while the
// new ones wait above (+N NEW, a tap for the top).
//
// Each row has HUNT: that device, and only it, hunted by its MAC (`fox target <mac>`, the board
// switched to Foxhunter as FIND IT's Hunt it does, then FIND IT on it), here and in the hunt's
// Probes. The network a row names is what it asked for, nothing to tap: hunting whatever device
// probes for a network is the picker's (the hunt's ANY DEVICE PROBING FOR A NETWORK). HUNTING
// marks one row at most, the device the board hunts (its newest probe request here), never a row
// for the network it asked for. One hunt at a time: a new one takes the running one's place.
//
// A long press on a row (a right-click on a computer) deletes its device from this page, or every
// device on it (hunt_delete.dart): nothing is destroyed, and a device probing again shows again.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:intl/intl.dart';

import '../data/blue_modes.dart' show Board;
import '../data/desk.dart' show thisMachine;
import '../data/hunt_deletes.dart';
import '../data/lookup.dart';
import '../data/probe_intel.dart';
import '../data/probes.dart';
import '../data/steady.dart';
import '../main.dart' show App, ReconPage;
import '../theme.dart';
import 'common.dart';
import 'drones_view.dart' show shortAge;
import 'foxhunt_view.dart' show startDeviceHunt;
import 'hunt_delete.dart' show huntDelete, huntShows, huntedNow;
import 'probes_view.dart' show ProbeKnown, probeKnown;
import 'row_hunt.dart' show RowHunt;
import 'shown.dart';

/// The live probe requests, on a page of their own.
Future<void> openProbesLive(BuildContext context) => Navigator.of(context).push(
  MaterialPageRoute<void>(builder: (_) => const ReconPage(title: 'Probes live', body: ProbesLiveView())),
);

/// What the live list is, for its page and the wardrive's settings.
String probesLiveText() =>
    'Phones and laptops nearby asking for Wi-Fi networks, as ${Board.I.who} hears them, newest first: '
    'every one since the app opened. A device\'s first ask for a network comes at once, the same ask again once a minute.';

/// Where they come from, for an empty list: what hears them on the board on this phone.
String probesLiveWhere() {
  if (App.I.board == null) return 'Connect a Recon or an OUI SPY: the board on $thisMachine hears them.';
  if (Board.I.ouiSpy) return 'The OUI SPY hears them while it listens to Wi-Fi: wardriving, the PCAP mode or a capture.';
  return '${Board.I.whoCap} hears them whenever its scanner runs.';
}

/// The live list: the counts, the choice of all, the asks by name or the wildcard asks, then
/// the probe requests, newest first.
class ProbesLiveView extends StatefulWidget {
  const ProbesLiveView({super.key, this.live, this.know});

  /// The live list: the app's own ([Probes.I]'s) unless a test gives one.
  final ProbeLive? live;

  /// What the app knows of a MAC: [probeKnown] unless a test gives it.
  final ProbeKnown Function(String mac)? know;

  /// Back to every probe request (tests).
  static void reset() => _ProbesLiveViewState._show = 0;

  @override
  State<ProbesLiveView> createState() => _ProbesLiveViewState();
}

class _ProbesLiveViewState extends State<ProbesLiveView> {
  static int _show = 0; // 0 every one, 1 the asks for a network by name, 2 the wildcard asks
  static const _shows = [(0, 'All'), (1, 'By name'), (2, 'Any network')];

  // one list for every choice: a new choice starts at its top ([_pick]), never at an offset kept
  // from before
  final _sc = ScrollController(keepScrollOffset: false);
  int? _held; // scrolled down: how many there were then, the rows held still at that
  bool _shown = true;
  Timer? _tick;
  late ProbeLive _live = widget.live ?? Probes.I.live;

  List<ProbeHeard> get _list => switch (_show) {
    1 => _live.named,
    2 => _live.wildcard,
    _ => _live.all,
  };

  late final HuntDeletes _del = HuntDeletes.I;

  @override
  void initState() {
    super.initState();
    _live.addListener(_came);
    _del.addListener(_came);
    _sc.addListener(_scrolled);
    // the ages ("12s") move on while nothing new comes
    _tick = Timer.periodic(const Duration(seconds: 1), (_) {
      if (mounted && _shown) setState(() {});
    });
  }

  @override
  void didUpdateWidget(ProbesLiveView old) {
    super.didUpdateWidget(old);
    final l = widget.live ?? Probes.I.live;
    if (!identical(l, _live)) {
      _live.removeListener(_came);
      _live = l..addListener(_came);
      _held = null;
    }
  }

  @override
  void dispose() {
    _tick?.cancel();
    _live.removeListener(_came);
    _del.removeListener(_came);
    _sc.dispose();
    super.dispose();
  }

  // with something deleted from this page (hunt_delete.dart): the places in [_list] of the rows
  // that show, oldest first; worked out again only when a delete or the hunt moved or the list
  // was cleared, added to as new ones come
  List<int> _vis = [];
  List<ProbeHeard>? _visOf;
  int _visRev = -1, _visLen = 0;
  String _visKeep = '';
  ProbeHeard? _visLast;

  List<int> _visible(List<ProbeHeard> list, Set<String> keep) {
    final k = keep.join(',');
    final cleared = _visLen > list.length || (_visLen > 0 && !identical(list[_visLen - 1], _visLast));
    if (!identical(list, _visOf) || _visRev != _del.rev || _visKeep != k || cleared) {
      _vis = [];
      _visLen = 0;
      _visOf = list;
      _visRev = _del.rev;
      _visKeep = k;
    }
    for (var j = _visLen; j < list.length; j++) {
      final h = list[j];
      if (huntShows(h.mac, HuntList.probesLive, h.ts, keep)) _vis.add(j);
    }
    _visLen = list.length;
    _visLast = list.isEmpty ? null : list.last;
    return _vis;
  }

  /// A row held (a long press, a right-click): the hunt lists' sheet for its device; Delete all
  /// counts the devices it takes off the page (the one hunted stays). Drawn again at once.
  Future<void> _hold(ProbeHeard h) async {
    final keep = huntedNow();
    final macs = <String>{};
    for (final r in _live.all) {
      if (!keep.contains(r.mac) && huntShows(r.mac, HuntList.probesLive, r.ts, keep)) macs.add(r.mac);
    }
    final done = await huntDelete(
      context,
      mac: h.mac,
      name: (widget.know ?? probeKnown)(h.mac).alias,
      list: HuntList.probesLive,
      count: macs.length,
      keepsHunted: keep.any((k) => _live.asker(k) != null),
    );
    if (done != null && mounted) setState(() {});
  }

  // new ones: drawn while on view (the list itself says so at most every 120 ms)
  void _came() {
    if (mounted && _shown) setState(() {});
  }

  bool get _down => _sc.hasClients && _sc.offset > 24;

  // scrolled down, the rows hold still; back at the top, the list follows again
  void _scrolled() {
    final down = _down;
    if (down == (_held != null)) return;
    setState(() => _held = down ? _list.length : null);
  }

  void _top() {
    if (_sc.hasClients) _sc.animateTo(0, duration: const Duration(milliseconds: 250), curve: Curves.easeOut);
  }

  void _pick(int v) {
    if (v == _show) return;
    setState(() {
      _show = v;
      _held = null;
    });
    if (_sc.hasClients) _sc.jumpTo(0);
  }

  @override
  Widget build(BuildContext context) {
    _shown = pageShown(context);
    final l = _live, list = _list;
    // held only while scrolled down (a hold left from a list since cleared lets go at the top)
    final held = _down ? _held : null;
    final upTo = math.min(held ?? list.length, list.length);
    // with something deleted from the page, the rows that show of those (of every one: [vis])
    final cut = !_del.none(HuntList.probesLive);
    final vis = cut ? _visible(list, huntedNow()) : null;
    final n = vis == null ? upTo : _below(vis, upTo);
    final fresh = (vis?.length ?? list.length) - n;
    final now = clockNow();
    final know = widget.know ?? probeKnown;
    // the device the board hunts, on one row: its newest probe request (a device sends many)
    final b = Board.I;
    final target = b.unified && b.modeId == 'foxhunter' ? b.ctl.foxTarget : '';
    final huntedRow = target.isEmpty ? null : _live.asker(target)?.last;
    final car = CarSplit.of(context); // a car's low, wide screen: the counts and the switch beside the list
    final counts = ReadoutStrip([
      ('Heard', '${l.all.length}', C.green),
      ('Devices', '${l.devices}', C.cyan),
      ('Networks', '${l.networks}', C.amber),
      ('Last min', '${l.within(now)}', C.violet),
    ]);
    final pick = Seg<int>(items: _shows, value: _show, color: C.amber, onChanged: _pick);
    final page = n == 0
        ? SingleChildScrollView(
            child: cut && list.isNotEmpty
                // every one here deleted (hunt_delete.dart): back as each device probes again
                ? const Empty(
                    'Deleted from this page',
                    body: 'A device shows here again the next time it is heard probing.',
                    icon: Ph.broadcast,
                    color: C.amber,
                  )
                : Empty(
                    l.all.isEmpty ? 'No probe request heard yet' : (_show == 1 ? 'None asked for a network by name yet' : 'No wildcard ask yet'),
                    body: l.all.isEmpty
                        ? probesLiveWhere()
                        : (_show == 1 ? 'Phones asking for a network they know by name land here.' : 'Phones asking for any network land here.'),
                    icon: Ph.broadcast,
                    color: C.amber,
                  ),
          )
        : Panel(
            padding: EdgeInsets.zero,
            margin: car ? const EdgeInsets.all(8) : const EdgeInsets.fromLTRB(16, 0, 16, 8),
            // the new ones' tag floats over the list: it coming never moves the rows
            child: Stack(
              children: [
                RawScrollbar(
                  controller: _sc,
                  thumbColor: C.amber.withValues(alpha: 0.5),
                  thickness: 3,
                  radius: const Radius.circular(2),
                  crossAxisMargin: 1.5,
                  mainAxisMargin: 4,
                  child: ListView.builder(
                    controller: _sc,
                    padding: EdgeInsets.zero,
                    itemCount: n,
                    // the newest first: row 0 is the last that came (of those held, while held)
                    itemBuilder: (context, i) {
                      final h = vis == null ? list[n - 1 - i] : list[vis[n - 1 - i]];
                      return HeardRow(
                        h,
                        now: now,
                        known: know(h.mac),
                        rule: i > 0,
                        // that device, by its MAC; HUNTING on its newest row alone
                        hunted: identical(h, huntedRow),
                        onHunt: () => startDeviceHunt(context, h.mac, title: App.I.m.labelOf(h.mac, Lookup.I.vendor(h.mac) ?? '')),
                        // its name drawn again at once
                        onRename: () async {
                          if (await askRenameDevice(context, h.mac) && mounted) setState(() {});
                        },
                        // that device off the page, or every one (hunt_delete.dart)
                        onLongPress: () => _hold(h),
                      );
                    },
                  ),
                ),
                if (fresh > 0) Positioned(top: 8, left: 0, right: 0, child: Center(child: _NewTag(fresh, _top))),
              ],
            ),
          );
    if (car) return CarSplit(side: [pick, counts], child: page);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        counts,
        Padding(
          padding: const EdgeInsets.fromLTRB(18, 10, 16, 0),
          child: Text(probesLiveText(), style: T.meta),
        ),
        Padding(padding: const EdgeInsets.fromLTRB(16, 10, 16, 8), child: pick),
        Expanded(child: page),
      ],
    );
  }
}

/// How many of [vis] (ascending) are below [upTo].
int _below(List<int> vis, int upTo) {
  var lo = 0, hi = vis.length;
  while (lo < hi) {
    final mid = (lo + hi) >> 1;
    if (vis[mid] < upTo) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo;
}

/// How many new ones wait above the held rows; a tap goes up to them.
class _NewTag extends StatelessWidget {
  const _NewTag(this.n, this.onTap);
  final int n;
  final VoidCallback onTap;
  @override
  Widget build(BuildContext context) => Material(
    color: C.bg,
    shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(3), side: const BorderSide(color: C.amber, width: 1.4)),
    clipBehavior: Clip.antiAlias,
    child: InkWell(
      onTap: onTap,
      child: Padding(
        padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 7),
        child: Text('+$n NEW  \u00b7  TAP FOR THE TOP', style: T.code.copyWith(color: C.amber, fontSize: 11, fontWeight: FontWeight.w700)),
      ),
    ),
  );
}

/// The small capitals a row's facts are printed in.
final _facts = T.silk.copyWith(fontSize: 9.5, letterSpacing: 0.9, height: 1.5);

/// The time a probe request came, to the second.
final _clock = DateFormat('HH:mm:ss');

/// One probe request as it came: the device's MAC (on one line, whole; RANDOM beside it for a
/// randomised address, under it when there is no room) and its signal; its maker (or that a random
/// address hides it) and when it came, the time and how long ago (green under a minute); the
/// name you gave the device and what a detector matched; the network it asked for, or ANY
/// NETWORK for a wildcard ask, and its band and channel. A tap opens the device. A device heard
/// probing (the hunt's Probes) is its newest probe request with [nets], every network it asked
/// for. With [onHunt], HUNT at its end (the raccoon: row_hunt.dart) hunts that device by its MAC
/// and opens the foxhunt map on it (HUNTING beside its MAC, green, while the board hunts it:
/// [hunted]); the networks it names are what it asked for, nothing to tap. With [onRename], a
/// pencil by its signal names it (and a tap on the name it has names it again). With
/// [onLongPress], a long press (a right-click) opens the hunt lists' sheet (hunt_delete.dart).
class HeardRow extends StatelessWidget {
  const HeardRow(this.h, {super.key, required this.now, required this.known, this.rule = false, this.nets, this.onTap, this.hunted = false, this.onHunt, this.onRename, this.onLongPress});
  final ProbeHeard h;
  final double now;
  final ProbeKnown known;

  /// A rule above it (every row but the first).
  final bool rule;

  /// Every network the device asked for by name, the newest ask first, in place of the one
  /// this probe request asked for; empty: it only ever asked for any network.
  final List<String>? nets;

  /// What a tap does; by default it opens the device.
  final VoidCallback? onTap;

  /// The device the board on this phone hunts now: its MAC in green, HUNTING at its end.
  final bool hunted;

  /// HUNT: this device, and only it, hunted by its MAC ([startDeviceHunt]); none without it.
  final VoidCallback? onHunt;

  /// Names the device, or names it again ([askRenameDevice], as its page does); none without it.
  final VoidCallback? onRename;

  /// A long press, and a right-click on a computer: the hunt lists' sheet; none without it.
  final VoidCallback? onLongPress;

  @override
  Widget build(BuildContext context) {
    final random = Lookup.randomMac(h.mac);
    final maker = makerOf(h.mac);
    final where = [if (bandsText(h.band).isNotEmpty) bandsText(h.band), if (h.ch > 0) 'CH ${h.ch}'];
    final age = shortAge(h.ts, now);
    return Material(
      type: MaterialType.transparency,
      child: InkWell(
        onTap: onTap ?? () => openDevice(context, h.mac),
        onLongPress: onLongPress,
        onSecondaryTap: onLongPress,
        child: Container(
          decoration: rule ? const BoxDecoration(border: Border(top: BorderSide(color: C.silkLine))) : null,
          padding: const EdgeInsets.fromLTRB(14, 10, 12, 10),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Expanded(
                    child: Wrap(
                      spacing: 7,
                      runSpacing: 3,
                      crossAxisAlignment: WrapCrossAlignment.center,
                      children: [
                        // one line, whole: with no room (large text on a narrow phone) it shrinks
                        // to fit rather than break between its bytes
                        FittedBox(
                          fit: BoxFit.scaleDown,
                          alignment: Alignment.centerLeft,
                          child: Text(h.mac, maxLines: 1, softWrap: false, style: T.code.copyWith(color: hunted ? C.green : C.text, fontSize: 13, height: 1.25)),
                        ),
                        if (random) const Tag('Random', color: C.violet),
                        if (hunted) const Tag('Hunting', color: C.green),
                      ],
                    ),
                  ),
                  const SizedBox(width: 10),
                  Text(
                    '${h.rssi ?? '-'} dBm',
                    style: T.code.copyWith(color: C.rssi(h.rssi), fontSize: 12.5, height: 1.25, fontWeight: FontWeight.w600),
                  ),
                  const SizedBox(width: 3),
                  Padding(padding: const EdgeInsets.only(top: 2), child: RssiBar(h.rssi)),
                  // its name: given, changed or cleared from here, as on its page
                  if (onRename != null) ...[
                    const SizedBox(width: 4),
                    RenamePencil(onTap: onRename!, named: known.alias.isNotEmpty),
                  ],
                ],
              ),
              const SizedBox(height: 3),
              Row(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Expanded(
                    // wraps, never cut short
                    child: Text(maker.isEmpty ? '-' : maker, style: T.meta.copyWith(fontSize: 12.5, height: 1.3, color: random ? C.violet : C.soft)),
                  ),
                  const SizedBox(width: 10),
                  Text(h.ts > 0 ? _clock.format(DateTime.fromMillisecondsSinceEpoch((h.ts * 1000).round())) : '-', style: T.code.copyWith(fontSize: 11, height: 1.3, color: C.soft)),
                  const SizedBox(width: 6),
                  Text(age, style: T.code.copyWith(fontSize: 11, height: 1.3, color: h.ts > 0 && now - h.ts < 60 ? C.green : C.muted)),
                ],
              ),
              if (known.alias.isNotEmpty || known.detected.isNotEmpty) ...[
                const SizedBox(height: 3),
                Wrap(
                  spacing: 12,
                  runSpacing: 2,
                  children: [
                    if (known.alias.isNotEmpty)
                      onRename == null
                          ? _known(Ph.tag, known.alias, C.accent)
                          // the name it has, a tap to change it
                          : InkWell(key: const ValueKey('heardAlias'), onTap: onRename, child: _known(Ph.tag, known.alias, C.accent)),
                    if (known.detected.isNotEmpty) _known(PhF.warning, known.detected, C.hot),
                  ],
                ),
              ],
              const SizedBox(height: 7),
              Row(
                crossAxisAlignment: CrossAxisAlignment.center,
                children: [
                  Expanded(
                    child: Align(
                      alignment: Alignment.centerLeft,
                      child: switch (nets) {
                        null => h.wildcard ? Text('ANY NETWORK', style: _facts.copyWith(color: C.soft)) : _NetBox(h.ssid),
                        [] => Text('ANY NETWORK', style: _facts.copyWith(color: C.soft)),
                        final n => Wrap(spacing: 6, runSpacing: 5, children: [for (final s in n) _NetBox(s)]),
                      },
                    ),
                  ),
                  if (where.isNotEmpty) ...[const SizedBox(width: 10), Text(where.join('  \u00b7  '), style: _facts)],
                  // the device itself, by its MAC: the row's hunt
                  if (onHunt != null) ...[const SizedBox(width: 10), RowHunt(h.mac, title: known.alias, onHunt: onHunt, hunted: hunted)],
                ],
              ),
            ],
          ),
        ),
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

/// The network a device asked for, in a printed box; a long name wraps, never cut short.
class _NetBox extends StatelessWidget {
  const _NetBox(this.name);
  final String name;
  @override
  Widget build(BuildContext context) => Container(
    padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
    decoration: BoxDecoration(
      color: C.amber.withValues(alpha: 0.06),
      borderRadius: BorderRadius.circular(3),
      border: Border.all(color: C.amber.withValues(alpha: 0.55)),
    ),
    child: WholeWords(name, style: T.row.copyWith(fontSize: 13, height: 1.25, color: C.text)),
  );
}

