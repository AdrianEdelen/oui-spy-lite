import '../data/car_screen.dart';
import 'adsb_module.dart';
import 'air_map.dart';
// WARDRIVE: what a wardriver node heard, WiGLE style. The current wardrive (its counts and
// live map, how it starts and ends, the always-on / sessions mode), the past wardrives saved
// on the phone (each with its own page: KPIs, map, networks, WiGLE export and upload,
// rename, delete), the network list for the current wardrive or everything (search, sort,
// security and band filters; colored by security, as the Tab5 does), a network's sheet,
// and the WiGLE CSV export and upload to the user's own WiGLE account.
//
// WardriveView is a body: put it in a Scaffold or a tab (it scrolls itself).
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/physics.dart' show FrictionSimulation;
import 'package:flutter_map/flutter_map.dart';
import 'package:intl/intl.dart';
import 'package:latlong2/latlong.dart';

import '../data/blue_modes.dart';
import '../data/filter_undo.dart';
import '../data/model.dart' show FleetNode;
import '../data/lookup.dart';
import '../data/macdb.dart' show DbWatch;
import '../data/net_finder.dart' show NetFinder;
import '../data/probes.dart' show Probes;
import '../data/steady.dart';
import '../data/wardrive.dart';
import '../data/watch.dart' show Watch;
import '../main.dart';
import '../icons.dart' show artFor;
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'search_view.dart';
import 'common.dart';
import 'export_sheet.dart';
import 'fox_map.dart' show foxCaretSize;
import 'foxhunt_view.dart';
import 'hunt_stop.dart' show huntArt;
import 'drive_cam.dart';
import 'held_layer.dart';
import 'map_glide.dart';
import 'freedriver_view.dart' show FreedriverCar, freedriverText, netMapText, netPin, netRing, openFreedriver, showOpenNet;
import 'probes_live_view.dart' show openProbesLive, probesLiveText;
import 'you_feed.dart';
import 'map_layers.dart' show LabelLayer, MapKeep, MapLabel, MeDot, lockedFlags, meSheet, perFrame, pickMeIcon, worldOnly;
import 'map_view.dart';
import 'heard_here.dart' show drawnDrones, droneAt, droneShownS, showDetectionCard;
import 'watch_view.dart' show InstallTally, addFiltersOn, detectorOf, wifiMakerRule;
import 'wd_flag.dart';
import 'wd_map_about.dart';
import 'shown.dart';
import 'wd_map_layer.dart';
import 'live_drones.dart' show LiveDroneOverlay, liveDronesKeep;
import '../data/share_out.dart';
import '../data/desk.dart' show theMachine, thisMachine;
import 'secrets_note.dart';

/// A wardriven device's dot on a map, by zoom: small while a street of them is in view, and
/// bigger as you zoom in close, so one can be told apart and tapped (3.5 px to zoom 15, about
/// 11 px by 20).
double wdDotRadius(double zoom) => (3.5 + (zoom - 15) * 1.5).clamp(3.5, 12.0);

/// How far from a dot a tap still opens it: a finger's width at least, more as the dot grows.
double wdHitPx(double zoom) => math.max(22, wdDotRadius(zoom) + 16);

/// From this zoom in, wardriven devices carry their names beside their dots.
const wdNameZoom = 18.0;

/// The device whose dot is nearest the tap at [at] (screen px), within [wdHitPx]; null if none.
/// One lookup per tap instead of thousands of tap targets laid out again every frame.
WdDevice? wdDeviceAt(MapCamera cam, Offset at, Iterable<WdDevice> ds) {
  WdDevice? best;
  final r = wdHitPx(cam.zoom);
  var bd = r * r;
  for (final d in ds) {
    if (!d.placed) continue;
    final o = cam.latLngToScreenOffset(LatLng(d.lat!, d.lon!)) - at;
    final dd = o.dx * o.dx + o.dy * o.dy;
    if (dd < bd) {
      bd = dd;
      best = d;
    }
  }
  return best;
}

/// How many devices a map shows, short: 9,999 as is, then 12.3K, 123K. The wardrive map's
/// SESSION / ALL button and the MAP tab's WD chip say it the same way.
String wdCountText(int n) => n >= 10000 ? '${(n / 1000).toStringAsFixed(n >= 100000 ? 0 : 1)}K' : '$n';

/// Wi-Fi by its security (secColor); Bluetooth Bluetooth blue; Zigbee lime.
Color wdColor(WdDevice d) {
  if (d.kind == 'ble') return C.bt;
  if (d.kind == 'zigbee') return C.lime;
  if (!d.isWifi) return C.orange;
  return secColor(d.sec);
}

/// The security's color: open green, WEP red, WPA amber, WPA2 cyan, WPA3 violet (mixed and
/// enterprise kinds by the newest they include); not known yet (a wardriver that does not
/// report it) pink. Never grey (a node off the mesh), never blue (Bluetooth).
Color secColor(String sec) {
  final u = sec.toUpperCase();
  if (u == 'OPEN') return C.green;
  if (u.contains('WPA3') || u.contains('SAE') || u.contains('OWE')) return C.violet;
  if (u.contains('WPA2')) return C.cyan;
  if (u.contains('WPA')) return C.amber;
  if (u.contains('WEP')) return C.red;
  return C.pink;
}

IconData wdIcon(WdDevice d) => switch (d.kind) {
  'ble' => Ph.bluetooth,
  'zigbee' => Ph.hexagon,
  'wifi' => d.open ? Ph.wifiHigh : Ph.lockSimple,
  _ => Ph.broadcast,
};

String bandLabel(String b) => switch (b) {
  '2.4' => '2.4 GHz',
  '5' => '5 GHz',
  '6' => '6 GHz',
  'ble' => 'BLE',
  'zigbee' => 'Zigbee',
  _ => b.toUpperCase(),
};

String _secLabel(WdDevice d) => d.isWifi ? (d.sec.isEmpty ? '?' : d.sec) : bandLabel(d.band);

final _day = DateFormat('EEE d MMM, HH:mm');

/// A wardrive's date: "Tue 4 Nov, 09:53".
String wardriveDate(double ts) => ts <= 0 ? '-' : _day.format(DateTime.fromMillisecondsSinceEpoch((ts * 1000).round()));

/// A wardrive's miles in a line of text: in your colour, the colour of its track on the maps.
TextStyle _milesStyle() => TextStyle(color: C.me, fontWeight: FontWeight.w600);

/// The wardriver nodes of a wardrive, by their names.
String _nodeNames(WdSession s) => s.nodes.isEmpty ? '' : ([for (final n in s.nodes) App.I.m.nodeName(n)]..sort()).join(', ');

class WardriveView extends StatefulWidget {
  const WardriveView({super.key});
  @override
  State<WardriveView> createState() => _WardriveViewState();
}

class _WardriveViewState extends State<WardriveView> {
  final w = Wardrive.I;
  bool all = false; // false: the current wardrive
  int pastShown = 8;
  int car = 0; // a car's screen, one at a time: 0 the recording, 1 everything, 2 the past wardrives, 3 everything's map

  // The live map, kept from one build of the page to the next: the page is built again a few
  // times a second on a busy wardrive (its lists and counts), and the map was built again with
  // it, every layer, while it followed you. Kept, the map is built only by what it follows
  // itself (your fixes, its devices, its toggles), so the camera's glide never waits on it.
  _Map? _liveMap;
  double? _liveFit;
  _Map _live(double? fit) {
    if (_liveMap == null || fit != _liveFit) {
      _liveFit = fit;
      _liveMap = _Map(me: true, tall: true, fit: fit, key: const ValueKey('map-live'));
    }
    return _liveMap!;
  }

  // The networks list, kept the same way while it lists a recording or everything (it follows
  // the database itself): built again with the page, its 150 rows were the most of each of the
  // page's builds, every one a frame late for the map's glide.
  Widget? _listKept;
  Object? _listFor;
  Widget _networks({required bool all, required WdSession? cur, required List<WdDevice> live, List<Widget>? side}) {
    Widget make() => WdNetworkList(
      key: ValueKey('list-${all ? 'all' : (cur?.id ?? 'live')}'),
      title: 'Networks',
      side: side,
      devices: all || cur != null ? null : live,
      scope: all ? const WdQuery() : (cur != null ? WdQuery(run: cur.id) : null),
      shared: true,
      emptyTitle: all ? 'Nothing wardriven yet' : 'Nothing heard yet',
      emptyBody: all
          ? 'Plug in a node running the wardrive build. Every network and BLE device it hears lands here, placed with its own GPS or $theMachine\'s.'
          : 'What the wardrivers hear shows here as it comes in (the last 10 min, or this recording). ${wdTurnOnText()}',
    );
    // heard now (no recording): memory's last 10 minutes, a new list each time
    if (side != null || (!all && cur == null)) return make();
    final key = (all, cur?.id);
    if (_listKept == null || key != _listFor) {
      _listFor = key;
      _listKept = make();
    }
    return _listKept!;
  }
  Future<void> _refresh() async {
    if (w.onDashboard) await w.refreshDashboard(history: all);
  }

  @override
  // hidden, it holds still; on view, the changes of a busy wardrive are drawn together, a few
  // times a second (the map draws its own as they come)
  Widget build(BuildContext context) => ShownBuilder(
    listenable: Listenable.merge([w, Board.I]),
    every: const Duration(milliseconds: 300),
    builder: (context, _) {
      final cur = w.current;
      final past = w.past;
      final scope = all ? null : cur?.id;
      // not recording: what the wardrivers hear now (the last 10 min) shows anyway (worked out
      // only then: it goes through every device in memory, and the page is built again a few
      // times a second on a busy wardrive)
      final live = all || cur != null ? const <WdDevice>[] : _liveDevices(w);
      // what the list holds: everything (the database's every device), this recording (its
      // every device), or what memory heard in the last 10 minutes
      final any = all ? w.total > 0 : (cur != null ? cur.size > 0 || _liveDevices(w).isNotEmpty : live.isNotEmpty);
      // Export and WiGLE upload take what the page shows: everything, or this recording. What
      // is heard with nothing recording is in no wardrive, so nothing to send (it once sent the
      // whole database: All data does that now, by name)
      final out = all ? w.total > 0 : cur != null && any;
      Widget saved() => past.isEmpty
          ? Padding(
              padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
              child: Text(
                w.mode == WdMode.always
                    ? 'A wardrive is saved here when it ends, after ${wdSessionGapS ~/ 60} min without a report.'
                    : 'A wardrive is saved here when you stop it.',
                style: T.meta,
              ),
            )
          : Panel(
              padding: EdgeInsets.zero,
              margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
              child: Column(
                children: [
                  for (final (i, s) in past.take(pastShown).indexed) ...[
                    if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine),
                    _PastRow(s, onTap: () => openWardrive(context, s.id)),
                  ],
                  if (past.length > pastShown)
                    Padding(
                      padding: const EdgeInsets.all(10),
                      child: Btn('Show all (${past.length - pastShown} more)', kind: BtnKind.ghost, onTap: () => setState(() => pastShown = past.length)),
                    ),
                ],
              ),
            );
      final send = ActionStrip([
        ('Export', Ph.shareFat, C.accent, !out ? null : () => exportWardriveSheet(context, session: scope)),
        // the whole database, every wardrive in one file, whatever the page shows
        ('All data', Ph.database, C.accent, w.total == 0 ? null : () => exportWardriveSheet(context)),
        ('WiGLE upload', Ph.cloudArrowUp, C.cyan, !out ? null : () => exportWigle(context, session: scope, upload: true)),
        // 'login', not 'account': four to the strip, each label whole on a 360 px phone
        ('WiGLE login', Ph.userGear, C.text, () => wigleAccountSheet(context)),
      ]);
      // a car's low, wide screen: its live map is the drive page, with nothing over it; here is the
      // rest, what is picked at the left beside it
      if (CarSplit.of(context)) {
        final pick = Seg<int>(
          items: [(0, cur == null ? 'Heard now' : 'This recording'), (1, 'Everything'), (2, 'Past wardrives ${past.length}'), (3, 'Map')],
          value: car,
          onChanged: (v) {
            setState(() {
              car = v;
              all = v == 1 || v == 3;
            });
            if (all && w.onDashboard) w.refreshDashboard(history: true);
          },
        );
        return switch (car) {
          2 => CarSplit(
            side: [pick, send],
            child: ListView(
              padding: const EdgeInsets.only(bottom: 16),
              children: [SectionHead('Past wardrives', top: firstHeadTop, trailing: Text('${past.length}', style: T.code)), saved()],
            ),
          ),
          3 => CarSplit(
            side: [pick, const _Kpis(), send],
            child: LayoutBuilder(builder: (context, box) => _Map(scope: const WdQuery(), key: const ValueKey('map-all'), tall: true, fit: box.maxHeight - 10)),
          ),
          _ => _networks(all: all, cur: cur, live: live, side: [pick, if (all) const _Kpis(), send]),
        };
      }
      return RefreshIndicator(
        color: C.accent,
        onRefresh: _refresh,
        child: ValueListenableBuilder<int>(
          valueListenable: mapGrab,
          builder: (context, grab, _) => LayoutBuilder(
            builder: (context, box) => ListView(
              physics: _pagePhysics(grab),
              padding: const EdgeInsets.only(bottom: 24),
              // the sections above the past wardrives (and the live map) stay built when scrolled
              // past, so coming back up neither rebuilds the map nor shifts the page
              cacheExtent: 4000,
              children: [
                // the map first, as tall as the room the page has (its buttons above the tab bar,
                // never under it); the wardrivers, the recording and its toggles are on it
                _live(box.maxHeight.isFinite ? box.maxHeight - 12 : null),
                SectionHead('Past wardrives', trailing: Text('${past.length}', style: T.code)),
                saved(),
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 0, 16, 0),
                  child: Seg<bool>(
                    items: [(false, cur == null ? 'Heard now' : 'This recording'), (true, 'Everything')],
                    value: all,
                    onChanged: (v) {
                      setState(() => all = v);
                      if (v && w.onDashboard) w.refreshDashboard(history: true);
                    },
                  ),
                ),
                if (all) ...[const _Kpis(), const _Map(scope: WdQuery(), key: ValueKey('map-all'))],
                Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 8), child: send),
                _networks(all: all, cur: cur, live: live),
              ],
            ),
          ),
        ),
      );
    },
  );
}

/// Which wardriver nodes the map, counts, lists and exports show: All, or one or several.
/// Shown once more than one node has wardriven.
class _NodePick extends StatelessWidget {
  const _NodePick({required this.w});
  final Wardrive w;

  String _name(String id) {
    if (id == 'LOCAL') return 'This board';
    final n = App.I.m.nodeName(id);
    return n.isEmpty ? id : n;
  }

  @override
  Widget build(BuildContext context) {
    final nodes = w.wdNodes;
    if (nodes.length < 2) return const SizedBox.shrink();
    final live = w.liveNodes.toSet();
    return Padding(
      padding: const EdgeInsets.fromLTRB(16, 6, 16, 2),
      child: SingleChildScrollView(
        scrollDirection: Axis.horizontal,
        child: Row(
          children: [
            Chip2('All ${nodes.length}', on: w.pick.isEmpty, onTap: () => w.setPick({})),
            for (final n in nodes) ...[
              const SizedBox(width: 6),
              Chip2(
                '${_name(n)}${n == w.selfNode ? ' (here)' : ''}',
                icon: live.contains(n) ? Ph.broadcast : null,
                color: live.contains(n) ? C.green : C.accent,
                on: w.pick.contains(n),
                onTap: () {
                  final p = {...w.pick};
                  p.contains(n) ? p.remove(n) : p.add(n);
                  w.setPick(p.length == nodes.length ? {} : p);
                },
              ),
            ],
          ],
        ),
      ),
    );
  }
}

/// One saved wardrive in the list.
class _PastRow extends StatelessWidget {
  const _PastRow(this.s, {required this.onTap});
  final WdSession s;
  final VoidCallback onTap;
  @override
  Widget build(BuildContext context) {
    final nodes = _nodeNames(s);
    final counts = '${s.count('wifi')} networks · ${s.count('ble')} BLE · ${s.fresh} new';
    return InkWell(
      onTap: onTap,
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 10, 10, 10),
        child: Row(
          children: [
            IconTile(s.remote ? Ph.desktopTower : Ph.carProfile, C.muted),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Row(
                    children: [
                      Flexible(
                        child: Text(s.note.isNotEmpty ? s.note : wardriveDate(s.start), maxLines: 1, overflow: TextOverflow.ellipsis, style: T.row),
                      ),
                      if (s.remote) ...[const SizedBox(width: 6), const Tag('dashboard')],
                    ],
                  ),
                  const SizedBox(height: 3),
                  // how far it drove in your colour (its track's), whole however it wraps
                  Text.rich(
                    TextSpan(
                      children: [
                        TextSpan(text: '${[if (s.note.isNotEmpty) wardriveDate(s.start), dur(s.duration)].join(' · ')} · '),
                        TextSpan(text: wdMilesText(s.metres), style: _milesStyle()),
                        TextSpan(text: ' · $counts'),
                      ],
                    ),
                    style: T.meta,
                  ),
                  if (nodes.isNotEmpty) Text(nodes, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.code),
                ],
              ),
            ),
            const Icon(Ph.caretRight, size: 16, color: C.silk),
          ],
        ),
      ),
    );
  }
}

/// Opens a wardrive's page.
Future<void> openWardrive(BuildContext context, String id) => Navigator.of(context).push(
  MaterialPageRoute<void>(
    builder: (_) => ReconPage(
      title: 'WARDRIVE',
      body: WardriveDetail(id: id),
    ),
  ),
);

/// A wardrive's page: its KPIs, its map, its networks, its WiGLE export and upload, and (for
/// the phone's own) rename and delete. A dashboard wardrive is read-only. Everything on it
/// is read from the database (every device and sighting it kept).
class WardriveDetail extends StatefulWidget {
  const WardriveDetail({super.key, required this.id});
  final String id;
  @override
  State<WardriveDetail> createState() => _WardriveDetailState();
}

class _WardriveDetailState extends State<WardriveDetail> {
  final w = Wardrive.I;
  bool _list = false; // a car's screen: its networks beside the keys, or its map
  late final _stats = DbWatch<WdStats>(
    () => w.statsOf(session: widget.id),
    on: w,
    every: const Duration(seconds: 5),
  );

  @override
  void initState() {
    super.initState();
    _stats.addListener(_redraw);
  }

  void _redraw() {
    if (mounted) setState(() {});
  }

  @override
  void dispose() {
    _stats.dispose();
    super.dispose();
  }

  Future<void> _rename(BuildContext context, WdSession s) async {
    final v = await askText(context, 'Rename wardrive', s.note, hint: 'A note (blank: its date)');
    if (v != null) Wardrive.I.rename(s.id, v);
  }

  Future<void> _delete(BuildContext context, WdSession s) async {
    if (!await confirm(
      context,
      'Delete this wardrive?',
      '${s.label}: its ${s.size} devices and ${s.sightings} sightings go from $theMachine. Devices another wardrive heard stay.',
      yes: 'Delete',
    )) {
      return;
    }
    Wardrive.I.deleteWardrive(s.id);
    if (context.mounted) Navigator.of(context).maybePop();
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: w,
      builder: (context, _) {
        final s = w.sessions[widget.id];
        if (s == null) return const Empty('This wardrive is gone', icon: Ph.carProfile);
        final st = _stats.value;
        final nodes = _nodeNames(s);
        final head = Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              children: [
                Expanded(child: Text(s.note.isNotEmpty ? s.note : wardriveDate(s.start), style: T.title)),
                if (s.remote) const Tag('dashboard'),
                if (!s.ended) ...[const SizedBox(width: 6), const Tag('running', color: C.green)],
              ],
            ),
            const SizedBox(height: 4),
            Text.rich(
              TextSpan(
                children: [
                  TextSpan(text: '${wardriveDate(s.start)} to ${clock(s.end ?? s.last, date: true)} · ${dur(s.duration)} · '),
                  TextSpan(text: wdMilesText(s.metres), style: _milesStyle()),
                  if (nodes.isNotEmpty) TextSpan(text: ' · by $nodes'),
                ],
              ),
              style: T.meta,
            ),
          ],
        );
        final figures = ReadoutStrip([
          ('Networks', st == null ? '-' : '${st.byKind['wifi'] ?? 0}', C.sky),
          ('BLE', st == null ? '-' : '${st.byKind['ble'] ?? 0}', C.hot),
          ('New', '${s.fresh}', C.text),
          ('Placed', st == null ? '-' : '${st.placed}', C.text),
          ('Open', st == null ? '-' : '${st.open}', (st?.open ?? 0) > 0 ? C.green : C.text),
          ('Sightings', '${s.sightings}', C.text),
        ]);
        final acts = ActionStrip([
          ('Export', Ph.shareFat, C.accent, () => exportWardriveSheet(context, session: s.id)),
          ('WiGLE upload', Ph.cloudArrowUp, C.cyan, () => exportWigle(context, session: s.id, upload: true)),
          if (!s.remote) ('Rename', Ph.pencilSimple, C.text, () => _rename(context, s)),
          if (!s.remote && s.ended) ('Delete', Ph.trash, C.red, () => _delete(context, s)),
        ]);
        // a car's low, wide screen: its figures and keys beside its map, or beside its networks
        if (CarSplit.of(context)) {
          final side = [
            head,
            Seg<bool>(items: const [(false, 'Map'), (true, 'Networks')], value: _list, onChanged: (v) => setState(() => _list = v)),
            figures,
            acts,
          ];
          return _list
              ? WdNetworkList(side: side, scope: WdQuery(run: s.id), emptyTitle: 'Nothing heard', emptyBody: 'This wardrive kept no devices.')
              : CarSplit(
                  side: side,
                  child: LayoutBuilder(builder: (context, box) => _Map(scope: WdQuery(run: s.id), key: ValueKey('map-${s.id}'), tall: true, fit: box.maxHeight - 10)),
                );
        }
        return ValueListenableBuilder<int>(
          valueListenable: mapGrab,
          builder: (context, grab, _) => ListView(
            physics: _pagePhysics(grab),
            padding: const EdgeInsets.only(bottom: 24),
            children: [
              Padding(padding: const EdgeInsets.fromLTRB(20, 6, 16, 6), child: head),
              figures,
              _NodePick(w: w),
              _Map(
                scope: WdQuery(run: s.id),
                key: ValueKey('map-${s.id}'),
              ),
              Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 8), child: acts),
              WdNetworkList(
                title: 'Networks',
                scope: WdQuery(run: s.id),
                emptyTitle: 'Nothing heard',
                emptyBody: 'This wardrive kept no devices.',
              ),
            ],
          ),
        );
      },
    );
  }
}

/// A searchable, filterable list of wardriven devices (a wardrive's, or everything), each
/// opening its sheet. A column for a ListView, not a scroller of its own.
///
/// Either [devices] (a list in memory: what was heard in the last minutes), or [scope]: a
/// wardrive's every device or everything, read from the database a page at a time with its
/// filters, sort and counts done there.
class WdNetworkList extends StatefulWidget {
  const WdNetworkList({super.key, this.devices, this.scope, this.title, this.emptyTitle = 'Nothing here', this.emptyBody, this.shared = false, this.wardrive, this.side});

  /// On a car's low, wide screen: what stands over its own filters, beside the list, which scrolls by
  /// itself there.
  final List<Widget>? side;

  /// Filtered by the shared search bar (the Devices tab) instead of a field of its own.
  final bool shared;
  final List<WdDevice>? devices;
  final WdQuery? scope;

  /// A section head over it, with how many it holds.
  final String? title;
  final String emptyTitle;
  final String? emptyBody;

  /// Whose devices (the app's own by default; a test's).
  final Wardrive? wardrive;
  @override
  State<WdNetworkList> createState() => _WdNetworkListState();
}

class _WdNetworkListState extends State<WdNetworkList> with SharedSearch {
  String sec = ''; // '' all, or open / WEP / WPA / WPA2 / WPA3
  String band = ''; // '' all, or a band
  String own = ''; // its own field, on a wardrive's page
  String get q => widget.shared ? sq : own;
  WdSort sort = WdSort.recent;
  int show = 150;
  final _q = TextEditingController();
  late final w = widget.wardrive ?? Wardrive.I;

  // Each row kept while its device reads the same ([_row]): the list is built again whenever
  // what it follows changes (on a busy wardrive every couple of seconds), and every one of its
  // rows built again each time held up the frame (the map's glide above stuttered).
  var _rowKept = <String, (Object, Widget)>{};
  Widget _row(WdDevice d, Map<String, (Object, Widget)> next) {
    final sig = (d.label, d.name, d.mac, d.ch, d.band, d.maker, d.sec, d.open, d.hidden, d.wps, d.rssi, d.kind, d.last);
    final k = _rowKept[d.key];
    final r = k != null && k.$1 == sig ? k.$2 : _Row(d);
    next[d.key] = (sig, r);
    return r;
  }

  // with a scope: the page of rows (often), and the counts and chips (now and then)
  DbWatch<(List<WdDevice>, int)>? _rows;
  DbWatch<(int, Map<String, int>)>? _meta;

  WdQuery get _scope => widget.scope!;
  WdQuery get _filtered => WdQuery(run: _scope.run, text: q, band: band, sec: sec, sort: sort, limit: show);

  /// The scope's size from the counts kept as devices are written (no scan), when no
  /// filter or node pick narrows it; null when it must be counted.
  int? get _kept {
    if (q.isNotEmpty || band.isNotEmpty || sec.isNotEmpty || w.pick.isNotEmpty) return null;
    final run = _scope.run;
    return run == null ? w.total : w.sessions[run]?.size;
  }

  @override
  void initState() {
    super.initState();
    if (widget.scope != null) {
      _rows = DbWatch(() async => (await w.query(_filtered), _kept ?? await w.count(_filtered)), on: w)..addListener(_redraw);
      // the chips' counts scan every device: now and then (everything's, less often)
      _meta = DbWatch(
        () async {
          final n = w.pick.isEmpty ? (_scope.run == null ? w.total : (w.sessions[_scope.run]?.size ?? 0)) : await w.count(WdQuery(run: _scope.run));
          return (n, await w.facets(WdQuery(run: _scope.run)));
        },
        on: w,
        every: Duration(seconds: _scope.run == null ? 30 : 10),
      )..addListener(_redraw);
    }
  }

  void _redraw() {
    if (mounted) setState(() {});
  }

  /// The filters or the search changed: the page asked again now.
  void _again() {
    _rows?.refresh();
  }

  String _lastQ = '';

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    _lastQ = q;
  }

  @override
  void dispose() {
    _rows?.dispose();
    _meta?.dispose();
    _q.dispose();
    super.dispose();
  }

  List<WdDevice> _list() {
    final l = [
      for (final d in widget.devices!)
        if ((band.isEmpty || d.band == band) &&
            (sec.isEmpty || (sec == 'WPA3' ? (d.sec == 'WPA3' || d.sec == 'WPA2/WPA3') : d.sec == sec)) &&
            (q.isEmpty || hits(haystack([d.toJson(), d.label, App.I.m.nodeName(d.node)]), q)))
          d,
    ];
    switch (sort) {
      case WdSort.recent:
        l.sort((a, b) => b.last.compareTo(a.last));
      case WdSort.signal:
        l.sort((a, b) => (b.rssi ?? -999).compareTo(a.rssi ?? -999));
      case WdSort.name:
        l.sort((a, b) => a.label.toLowerCase().compareTo(b.label.toLowerCase()));
      case WdSort.channel:
        l.sort((a, b) => (a.ch ?? 999).compareTo(b.ch ?? 999));
      case WdSort.seen:
        l.sort((a, b) => b.seen.compareTo(a.seen));
    }
    return l;
  }

  void _set(VoidCallback f) {
    setState(f);
    _again();
  }

  @override
  Widget build(BuildContext context) {
    if (_rows != null && q != _lastQ) {
      // the shared search moved
      _lastQ = q;
      WidgetsBinding.instance.addPostFrameCallback((_) => _again());
    }
    final scoped = _rows != null;
    // the scope's size, its chips' counts, the rows shown and how many match the filters
    final int size;
    final bySec = <String, int>{}, byBand = <String, int>{};
    final List<WdDevice> list;
    final int matching;
    if (scoped) {
      size = _meta!.value?.$1 ?? 0;
      for (final e in (_meta!.value?.$2 ?? const <String, int>{}).entries) {
        if (e.key.startsWith('sec:')) bySec[e.key.substring(4)] = e.value;
        if (e.key.startsWith('band:')) byBand[e.key.substring(5)] = e.value;
      }
      list = _rows!.value?.$1 ?? const [];
      matching = _rows!.value?.$2 ?? 0;
    } else {
      size = widget.devices!.length;
      for (final d in widget.devices!) {
        if (d.isWifi) bySec[d.sec] = (bySec[d.sec] ?? 0) + 1;
        final b = d.band.isEmpty ? Wardrive.bandOf(d.kind, d.ch, null) : d.band;
        byBand[b] = (byBand[b] ?? 0) + 1;
      }
      list = _list();
      matching = list.length;
    }
    final head = widget.title == null ? null : SectionHead(widget.title!, top: widget.side == null ? 20 : firstHeadTop, trailing: Text('$size', style: T.code));
    final loading = scoped && (_rows!.loading || _meta!.loading);
    final rows = <String, (Object, Widget)>{};
    final shown = [
      for (final (i, d) in list.take(show).indexed) ...[if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine), _row(d, rows)],
    ];
    _rowKept = rows;
    final side = widget.side;
    if (size == 0 && !loading) {
      if (side != null) return CarSplit(side: side, child: SingleChildScrollView(child: Empty(widget.emptyTitle, body: widget.emptyBody, icon: Ph.carProfile)));
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          ?head,
          Empty(widget.emptyTitle, body: widget.emptyBody, icon: Ph.carProfile),
        ],
      );
    }
    final secs = ChipRow(
      padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
      children: [
        Chip2('All', on: sec.isEmpty, onTap: () => _set(() => sec = '')),
        for (final s in const ['open', 'WEP', 'WPA', 'WPA2', 'WPA3'])
          Chip2(
            s,
            on: sec == s,
            color: secColor(s),
            count: s == 'WPA3' ? (bySec['WPA3'] ?? 0) + (bySec['WPA2/WPA3'] ?? 0) : bySec[s] ?? 0,
            onTap: () => _set(() => sec = sec == s ? '' : s),
          ),
      ],
    );
    final bands = byBand.length < 2
        ? null
        : ChipRow(
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
            children: [
              Chip2('Any band', on: band.isEmpty, onTap: () => _set(() => band = '')),
              for (final b in byBand.keys.toList()..sort())
                Chip2(
                  bandLabel(b),
                  on: band == b,
                  count: byBand[b],
                  color: b == 'ble' ? C.hot : (b == 'zigbee' ? C.lime : C.sky),
                  onTap: () => _set(() => band = band == b ? '' : b),
                ),
            ],
          );
    final find = widget.shared
        ? null
        : TextField(
            controller: _q,
            style: T.row,
            onChanged: (v) => _set(() => own = v.trim()),
            decoration: InputDecoration(
              hintText: side == null ? 'Search SSID, name, MAC, maker' : 'Search',
              prefixIcon: const Icon(Ph.magnifyingGlass, size: 18, color: C.silk),
              suffixIcon: q.isEmpty
                  ? null
                  : IconButton(
                      icon: const Icon(Ph.x, size: 16, color: C.silk),
                      onPressed: () => _set(() {
                        _q.clear();
                        own = '';
                      }),
                    ),
            ),
          );
    final order = Seg<WdSort>(
      items: const [(WdSort.recent, 'Recent'), (WdSort.signal, 'Signal'), (WdSort.name, 'Name'), (WdSort.channel, 'Ch')],
      value: sort,
      onChanged: (v) => _set(() => sort = v),
    );
    final body = list.isEmpty && loading
        ? Padding(
            padding: const EdgeInsets.all(20),
            child: Center(
              child: SizedBox(width: 20, height: 20, child: CircularProgressIndicator(strokeWidth: 2, color: C.accent)),
            ),
          )
        : list.isEmpty
        ? const Empty('No match', body: 'Nothing here matches the filters.', icon: Ph.carProfile)
        : Panel(
            padding: EdgeInsets.zero,
            margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
            child: Column(
              children: [
                ...shown,
                if (matching > show)
                  Padding(
                    padding: const EdgeInsets.all(10),
                    child: Btn('Show more (${matching - show} left)', kind: BtnKind.ghost, onTap: () => _set(() => show += 300)),
                  ),
              ],
            ),
          );
    if (side != null) {
      return CarSplit(
        side: [...side, ?find, order, secs, ?bands],
        child: ListView(padding: const EdgeInsets.only(bottom: 16), children: [head ?? const SizedBox(height: 8), body]),
      );
    }
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        ?head,
        secs,
        ?bands,
        if (find != null) Padding(padding: const EdgeInsets.fromLTRB(16, 0, 16, 8), child: find),
        Padding(padding: const EdgeInsets.fromLTRB(16, 0, 16, 8), child: order),
        body,
      ],
    );
  }
}

/// Everything's KPIs, worked out over every device (the database's), every 30 s or so.
class _Kpis extends StatefulWidget {
  const _Kpis();
  @override
  State<_Kpis> createState() => _KpisState();
}

class _KpisState extends State<_Kpis> {
  late final _st = DbWatch<WdStats>(() => Wardrive.I.statsOf(), on: Wardrive.I, every: const Duration(seconds: 30));

  @override
  void initState() {
    super.initState();
    _st.addListener(_redraw);
  }

  void _redraw() {
    if (mounted) setState(() {});
  }

  @override
  void dispose() {
    _st.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final st = _st.value ?? WdStats();
    final wifi = st.byKind['wifi'] ?? 0, ble = st.byKind['ble'] ?? 0;
    if (CarSide.of(context)) {
      return ReadoutStrip([
        ('Total', '${st.total}', C.text),
        ('WiFi', '$wifi', C.sky),
        ('BLE', '$ble', C.hot),
        ('Open', '${st.open}', st.open > 0 ? C.green : C.text),
        ('Placed', '${st.placed}', C.text),
        ('New hour', '${st.newHour}', C.text),
      ]);
    }
    Widget cell(String l, String v, Color c, [String? sub]) => Expanded(
      child: Stat(l, v, color: c, sub: sub),
    );
    return Panel(
      padding: EdgeInsets.zero,
      margin: const EdgeInsets.fromLTRB(16, 10, 16, 4),
      child: Column(
        children: [
          Row(
            children: [
              cell('Total', '${st.total}', C.text, '${st.newHour} new this hour'),
              cell('WiFi', '$wifi', C.sky, st.byBand['5'] != null ? '${st.byBand['5']} on 5 GHz' : null),
              cell('BLE', '$ble', C.hot),
            ],
          ),
          const Divider(color: C.silkLine),
          Row(
            children: [
              cell('Open', '${st.open}', st.open > 0 ? C.green : C.text),
              cell('Placed', '${st.placed}', C.text, st.total == 0 ? null : '${(100 * st.placed / st.total).round()}%'),
              cell('Hidden / WPS', '${st.hidden} / ${st.wps}', C.text),
            ],
          ),
        ],
      ),
    );
  }
}

/// Fingers on a map that sits in a scrolling page: while any are down the page stops
/// scrolling, so the map gets the drag and the pinch instead of the page stealing them.
final mapGrab = ValueNotifier<int>(0);
ScrollPhysics? _pagePhysics(int grab) => grab > 0 ? const NeverScrollableScrollPhysics() : null;

/// What the Networks list shows with nothing recording ("Heard now"): what the wardrivers
/// heard in the last 10 minutes; the running wardrive's devices while one records.
List<WdDevice> _liveDevices(Wardrive w) {
  final cur = w.current;
  if (cur != null) return w.inScope(session: cur.id);
  final now = clockNow();
  return [
    for (final d in w.inScope())
      if (now - d.last < 600) d,
  ];
}

/// A wardrive map: every placed device of what it shows and the tracks, with no cap and
/// nothing timed out ([WdMapSet], [WdTrackSet]), drawn by one painter ([WdLayer]); a bar of
/// toggles across the top, Labels (the names on the map) bottom left. The live map ([me])
/// shows NOW (the running wardrive, or the last one) or ALL (every wardrive), follows the
/// phone, has the wardrivers bottom left (Labels beside them) and the recording's Start,
/// Pause and Stop bottom right; the same on the maximized map.
class _Map extends StatefulWidget {
  const _Map({super.key, this.scope, this.me = false, this.tall = false, this.full = false, this.fit, this.bare = false, this.hand, this.dim = 0, this.credit = true});

  /// A wardrive's map ([WdQuery.run]), or everything's (run null).
  final WdQuery? scope;

  /// The live map.
  final bool me;

  /// Most of the screen (the live map), or the whole of it (maximized).
  final bool tall, full;

  /// How tall the page's room is (the live map fills it, its bottom row above the tab bar).
  final double? fit;

  /// Nothing over the map but its credit: its buttons stand beside it ([WdCarMap]), and work it by
  /// [hand].
  final bool bare;
  final WdMapHand? hand;

  /// How much of the pictures' light is taken (a car's screen at night); whether their credit stands on it.
  final double dim;
  final bool credit;
  @override
  State<_Map> createState() => _MapState();
}

/// The live map on its own. The car layout adds its controls over the visible part
/// of the map so they stay clear of the side windows. Everything else is the same map:
/// the same finds, tracks, detections, lock and Drive, by the same settings.
class WdCarMap extends StatelessWidget {
  const WdCarMap({super.key, required this.hand, this.dim = 0, this.credit = true});
  final WdMapHand hand;
  final double dim;
  final bool credit;
  @override
  Widget build(BuildContext context) => _Map(me: true, full: true, bare: true, hand: hand, dim: dim, credit: credit);
}

/// What the buttons beside a [WdCarMap] work it by.
class WdMapHand {
  WdMapHand({this.at = 16, this.onZoom});
  _MapState? _map;

  /// How close in the map is: where it opens, and where it was last put by a button or two
  /// fingers ([onZoom] told, to be kept).
  double at;
  final void Function(double z)? onZoom;
  void _zoomed(double z) {
    if (z == at) return;
    at = z;
    onZoom?.call(z);
  }

  /// Closer ([by] above 0) or farther, a step at a time: about you while the map is locked on you.
  void zoom(double by) => _map?._zoomBy(by);

  /// The lock-on-me button's next step, as the wardrive map's own: LOCK, DRIVE, let go.
  void nextLock() => _map?._nextLock();

  /// SESSION or ALL, the other one, as the button on the map's own bar does.
  void nextRuns() => _map == null ? WdMapPrefs.I.set((p) => p.allWd = !p.allWd) : _map!._mode();

  /// How many devices it shows, and whether more of them are still being read.
  (int, bool) get count => (_map?._set?.length ?? 0, _map?._set?.loading ?? false);

  /// Another map style was picked: drawn in it.
  void restyle() => _map?._restyle();

  // ---- on a car's own screen, whose host takes the fingers and says what they did (auto_map.dart): places on
  // the map in its own pixels

  /// Moved along under a finger, and let go of at a speed; locked on you it stays, as ever.
  void drag(Offset by) => _map?._dragged(by);
  void fling(Offset speed) => _map?._flung(speed);

  /// Spread or closed by two fingers round [about] (null: the host does not say), [k] times as large; locked on
  /// you, about you.
  void pinch(double k, Offset? about) => _map?._pinched(k, about);

  /// What is at [at]: a live drone ('drone'), one of FREEDRIVER's networks ('net'), a device ('wd'), and its
  /// address or key; null: nothing.
  (String, String)? under(Offset at) => _map?._under(at);

  /// What the map is about besides the drive, as long as a page about one thing is open beside it.
  final about = ValueNotifier(WdMapAbout.nothing);

  /// How much of the map nothing lies over, round its middle; null: all of it.
  Size? room;
}

/// How tall the bar across the top of a wardrive map is (its toggles and their rule).
const _barH = 44.0;

class _MapState extends State<_Map> with TickerProviderStateMixin {
  final ctl = MapController();
  final w = Wardrive.I;

  // the toggles are kept on the phone and shared by the small and the maximized map
  final pr = WdMapPrefs.I;
  bool get wifi => pr.wifi;
  set wifi(bool v) => pr.set((p) => p.wifi = v);
  bool get ble => pr.ble;
  set ble(bool v) => pr.set((p) => p.ble = v);
  bool get other => pr.other;
  set other(bool v) => pr.set((p) => p.other = v);
  bool get open => pr.open;
  set open(bool v) => pr.set((p) => p.open = v);
  bool get follow => pr.lock && !_about.lets;
  set follow(bool v) => pr.set((p) => p.lock = v);
  /// The drives' tracks: OFF, SESSION or ALL ([WdMapPrefs.track]), whatever the dots show.
  int get track => pr.track;
  set track(int v) => pr.set((p) => p.track = v);
  bool ready = false;

  // Your dot glides from one GPS fix to the next instead of jumping, and the camera rides
  // along with it while following: one move per frame, no rebuild of the device layers. The
  // fixes: the phone's own GPS while it is fresh, else the board's, each once ([YouFeed], the
  // MAP tab's way too).
  late final MapGlide _glide = MapGlide(this)..addListener(_glideTick);
  late final _you = YouFeed(_glide, onFix: _onFix);
  LatLng? get _me => _glide.pos;

  // Drive (Lock on me's second step): locked on you, the map turns so the way you travel is up,
  // you kept in the middle as the lock keeps you (drive_cam.dart); it moves the camera then, in
  // place of the lock's own move. One setting with the MAP tab's Drive.
  late final DriveCam _drive = DriveCam(
    this,
    ctl: ctl,
    glide: _glide,
    locked: () => widget.me && follow,
    shown: () => ready && mounted && _onView,
    where: () => _me,
  );

  // ---- what it shows: NOW or ALL on the live map, a wardrive's or everything's elsewhere
  WdMapSet? _set;
  WdTrackSet? _tracks;
  String? _setFor;
  String? _setRun;

  void _sync() {
    _syncTracks();
    final all = widget.scope != null ? widget.scope!.run == null : (widget.me && pr.allWd && _about.run == null);
    final run = all ? null : (widget.scope?.run ?? _about.run ?? (widget.me ? (w.currentId ?? w.sessionList.firstOrNull?.id) : null));
    final key = all ? 'all' : (run == null ? 'none' : 'run:$run');
    if (key == _setFor) return;
    _setFor = key;
    _setRun = run;
    _set
      ?..removeListener(_onData)
      ..dispose();
    _set = key == 'none' ? null : (WdMapSet(w, run: run)..addListener(_onData));
    _drawnFor = null;
  }

  // The drives' tracks, on their own whatever the dots show: SESSION (this map's wardrive,
  // else the running one or the last one), ALL (every drive's) or none.
  String? _tracksFor;

  void _syncTracks() {
    final only = _about.run, track = only == null ? this.track : WdMapPrefs.trackSession;
    final run = track == WdMapPrefs.trackSession ? (widget.scope?.run ?? only ?? w.currentId ?? w.sessionList.firstOrNull?.id) : null;
    final key = switch (track) {
      WdMapPrefs.trackAll => 'all',
      WdMapPrefs.trackSession when run != null => 'run:$run',
      _ => 'off',
    };
    if (key == _tracksFor) return;
    _tracksFor = key;
    _tracks
      ?..removeListener(_onData)
      ..dispose();
    _tracks = key == 'off' ? null : (WdTrackSet(w, run: run)..addListener(_onData));
  }

  // hidden (another tab, a page over it), the map holds still and draws once, up to date,
  // when it is shown again (pageShown is a dependency of its build)
  bool _onView = true;

  // What it draws changed (devices heard, the track grown): only the layers that draw them
  // are built again ([_drawn]), not the map with its tiles, bar and buttons, which a wardrive
  // on the move did several times a second while the camera glided along.
  final _drawn = ValueNotifier<int>(0);

  void _onData() {
    if (!mounted || !_onView) return;
    _derive();
    _drawn.value++;
    _fitWhenRead();
  }

  /// Switched between SESSION and ALL: framed on all of it once it is read.
  void _fitWhenRead() {
    final st = _set;
    // (a map that comes up before the drive it shows was read, as a car's does: the drive, once it is here)
    if (_lost && _shown.isEmpty && _flagOn.isEmpty && (_tracks?.tracks.isEmpty ?? true)) return;
    if (_fitPending && ready && (st == null || !st.loading)) {
      _fitPending = false;
      WidgetsBinding.instance.addPostFrameCallback((_) => mounted ? _fitAll() : null);
    }
  }

  // ---- what is drawn: worked out when the devices or the toggles change, not every frame
  Object? _drawnFor;
  final _drawing = WdDrawing();
  WdDots _dots = WdDots.empty;
  List<WdDevice> _shown = const [];
  List<(WdDevice, String)> _flagged = const [];

  /// The detections drawn (and tapped, and framed): every one, or none with the spider off.
  // each drone once (its radios, its sightings: one detection location), kept while the flags are
  List<(WdDevice, String)> get _flagOn {
    if (!pr.dets) return const [];
    if (!identical(_oneOf, _flagged)) {
      _oneOf = _flagged;
      _one = wdOneEach(App.I.m, _flagged);
    }
    return _one;
  }

  List<(WdDevice, String)>? _oneOf;
  List<(WdDevice, String)> _one = const [];

  void _derive() {
    final key = (_setFor, _set?.version, wifi, ble, other, open, Watch.I.ver, App.I.m.targets.length);
    if (key == _drawnFor) return;
    _drawnFor = key;
    // the detections: always drawn, ringed red and named, whatever the toggles cut
    final d = _drawing.of(_set, _keep, (wifi, ble, other, open));
    _shown = d.shown;
    _flagged = d.flagged;
    _dots = d.dots;
  }

  // FREEDRIVER's networks, on the live map while its check is on (the car at the top left): a pin to
  // each where it was checked, in the marks of its list; the ones whose internet works in lime green, each
  // in a ring of its own with its name and signal beside it, as a detection has (freedriver_view.dart netPin),
  // the MAP tab's way too. SESSION: those checked since the wardrive shown began; ALL: every one. Worked out
  // again only as one of them comes or changes, or what is shown does.
  Object? _netsFor;
  List<Marker> _netPins = const [];
  List<CircleMarker> _netRings = const [];
  List<RedLabel> _netNames = const [];

  void _deriveNets() {
    final f = NetFinder.I, on = widget.me && f.wasOn;
    final since = pr.allWd ? 0.0 : (w.sessions[_setRun]?.start ?? 0);
    final key = on ? (f.found.value, since, C.accent, C.title) : null;
    if (key == _netsFor) return;
    _netsFor = key;
    final pins = <Marker>[], rings = <CircleMarker>[], names = <RedLabel>[];
    if (on) {
      for (final g in f.onMap) {
        final n = g.by, at = g.placed!, p = LatLng(at.lat!, at.lon!);
        if (n.checked < since) continue;
        pins.add(netPin(context, n, p));
        if (n.group != 0) continue;
        rings.add(netRing(p));
        names.add((point: p, text: netMapText(n), onTap: () => showOpenNet(context, n), color: C.lime));
      }
    }
    _netPins = pins;
    _netRings = rings;
    _netNames = names;
  }

  /// One of FREEDRIVER's came or changed, or its check went on or off.
  void _onNets() {
    if (!mounted || !_onView) return;
    final was = _netsFor;
    _deriveNets();
    if (_netsFor != was) _drawn.value++;
  }

  /// Each kind on or off on its own: Wi-Fi with security, open Wi-Fi, Bluetooth, the rest.
  bool _keep(WdDevice d) => switch (d.kind) {
    'wifi' => d.open ? open : wifi,
    'ble' => ble,
    _ => other,
  };

  void _prefs() {
    _sync();
    if (mounted) setState(() {});
    if (_me != null) _centre(_me!);
  }

  void _restyle() {
    if (mounted) setState(() {});
  }

  @override
  void initState() {
    super.initState();
    widget.hand?._map = this;
    widget.hand?.about.addListener(_aboutNew);
    pr.addListener(_prefs);
    App.I.m.addListener(_onModel);
    _sync();
    if (widget.me) {
      NetFinder.I.addListener(_onNets);
      w.addListener(_onWd);
      _you.start();
      _onWd();
    }
  }

  @override
  void dispose() {
    if (widget.me) {
      NetFinder.I.removeListener(_onNets);
      w.removeListener(_onWd);
      _you.stop();
    }
    pr.removeListener(_prefs);
    App.I.m.removeListener(_onModel);
    _set?.dispose();
    _tracks?.dispose();
    widget.hand?.about.removeListener(_aboutNew);
    if (identical(widget.hand?._map, this)) widget.hand?._map = null;
    _zooming?.dispose();
    _throw?.dispose();
    _drive.dispose();
    _glide.dispose();
    _drawn.dispose();
    super.dispose();
  }

  // A step closer or farther from a button ([WdMapHand.zoom]): the map glides there, and a second
  // tap on the way goes on from where the first was bound.
  AnimationController? _zooming;
  double _zoomFrom = 0, _zoomTo = 0;

  void _zoomBy(double by) {
    if (!ready || !mounted) return;
    _byHand = true;
    _zoomGo((_zooming?.isAnimating ?? false ? _zoomTo : ctl.camera.zoom) + by);
  }

  void _zoomGo(double to) {
    final a = _zooming ??= AnimationController(vsync: this, duration: const Duration(milliseconds: 220))..addListener(_zoomTick);
    _zoomTo = to.clamp(3.0, 21.0);
    _zoomFrom = ctl.camera.zoom;
    a.forward(from: 0);
  }

  void _zoomTick() {
    if (!ready || !mounted) return;
    final at = widget.me && follow ? _me : null;
    ctl.move(at ?? ctl.camera.center, _zoomFrom + (_zoomTo - _zoomFrom) * Curves.easeOut.transform(_zooming!.value));
    if (_zooming!.isCompleted) _zoomKept(_zoomTo);
  }

  /// How close in it is kept, till the map is next opened: not while it is about something else for a while.
  void _zoomKept(double z) {
    if (!_about.frames) widget.hand?._zoomed(z);
  }

  // ---- a page about one thing open beside a car's map ([WdMapAbout])
  late WdMapAbout _about = widget.hand?.about.value ?? WdMapAbout.nothing;
  bool _byHand = false; // a person put it closer or farther since: theirs it is

  void _aboutNew() {
    final was = _about, now = _about = widget.hand!.about.value;
    if (!mounted) return;
    if (!now.sameThing(was)) _byHand = false;
    if (now.run != was.run) _fitPending = now.run != null;
    setState(() {});
    if (!ready) return;
    if (was.lets && !now.lets) {
      _throw?.stop();
      if (_me != null) _centre(_me!);
    }
    if (was.frames || now.frames) _frame(always: !now.sameThing(was));
  }

  /// As far out as it takes to have what the map is about in view, you in the middle; about nothing again, as close as it
  /// was. On the way, only as it has to be: not a little at every step of the way.
  void _frame({bool always = false}) {
    if (!ready || !mounted || _byHand || _about.run != null) return;
    final hand = widget.hand!, box = _about.box, me = _me;
    var z = hand.at;
    if (box != null && me != null) {
      final (mx, my) = mercator(me.latitude, me.longitude);
      var d = 0.0;
      for (final c in box) {
        final (x, y) = mercator(c.latitude, c.longitude);
        // (turned your way it may lie along either side)
        d = math.max(d, math.sqrt((x - mx) * (x - mx) + (y - my) * (y - my)));
      }
      final room = hand.room ?? ctl.camera.nonRotatedSize;
      final half = math.max(40.0, room.shortestSide / 2 - 44);
      final most = _about.hunt == null ? hand.at : 18.5;
      if (d > 0) z = math.min(most, math.log(half / d / 256) / math.ln2);
    }
    z = z.clamp(3.0, 21.0);
    final to = _zooming?.isAnimating ?? false ? _zoomTo : ctl.camera.zoom;
    if (always ? (z - to).abs() > 0.01 : (z < to - 0.05 || z > to + 0.7)) _zoomGo(always ? z : z - 0.25);
  }

  void _dragged(Offset by) {
    if (!ready || !mounted || (widget.me && follow)) return;
    _throw?.stop();
    _moved(by);
  }

  void _moved(Offset by) {
    final cam = ctl.camera;
    ctl.move(cam.screenOffsetToLatLng(cam.nonRotatedSize.center(Offset.zero) - by), cam.zoom);
  }

  AnimationController? _throw;
  Offset _thrown = Offset.zero;

  void _flung(Offset speed) {
    if (!ready || !mounted || (widget.me && follow) || speed.distance < 60) return;
    final a = _throw ??= AnimationController.unbounded(vsync: this);
    a
      ..stop()
      ..removeListener(_flying);
    _thrown = Offset.zero;
    _way = speed / speed.distance;
    a
      ..value = 0
      ..addListener(_flying)
      ..animateWith(FrictionSimulation(0.05, 0, speed.distance));
  }

  Offset _way = Offset.zero;
  void _flying() {
    if (!ready || !mounted || (widget.me && follow)) return _throw?.stop();
    final to = _way * _throw!.value;
    _moved(to - _thrown);
    _thrown = to;
  }

  void _pinched(double k, Offset? about) {
    if (!ready || !mounted || !(k > 0)) return;
    if (k >= 1.8) return _zoomBy(1); // (a double tap is said as one leap)
    final cam = ctl.camera, z = (cam.zoom + math.log(k) / math.ln2).clamp(3.0, 21.0);
    final on = widget.me && follow ? _me : null;
    _byHand = true;
    _zooming?.stop();
    ctl.move(on ?? (about == null ? cam.center : cam.focusedZoomCenter(about, z)), z);
    _zoomKept(z);
  }

  (String, String)? _under(Offset at) {
    if (!ready || !mounted || _about.hunt != null) return null;
    final cam = ctl.camera, m = App.I.m, t = m.now;
    // a drone or a network first: their marks are over the dots, and few
    var near = 40.0;
    (String, String)? hit;
    void look(double lat, double lon, String what, String id) {
      final d = (cam.latLngToScreenOffset(LatLng(lat, lon)) - at).distance;
      if (d >= near) return;
      near = d;
      hit = (what, id);
    }

    for (final d in m.drones.values) {
      if (t - d.last < droneShownS && d.hasPos) look(d.lat!, d.lon!, 'drone', d.mac);
    }
    if (NetFinder.I.wasOn) {
      for (final g in NetFinder.I.onMap) {
        look(g.placed!.lat!, g.placed!.lon!, 'net', g.by.mac);
      }
    }
    if (hit != null) return hit;
    final flag = wdDeviceAt(cam, at, [for (final f in _flagOn) f.$1]), d = flag ?? wdDeviceAt(cam, at, _shown);
    return d == null ? null : ('wd', d.key);
  }

  // The map opened with nowhere to be (no fix yet, nothing kept to show): the whole world, until
  // the first fix takes it in to the streets round you.
  bool _lost = false;
  double get _close => widget.hand?.at ?? 16;
  void _found() {
    if (!_lost || !ready || _me == null) return;
    _lost = false;
    if (widget.me) _fitPending = false; // (you, not all there is)
    ctl.move(_me!, _close);
  }

  // the drones changed (a report, one gone): what the names keep off is made again ([_keepOut])
  int _mver = 0;
  void _onModel() => _mver++;

  /// What the names on this map keep off (map_layers.dart MapKeep): the flags' rings and pins, the
  /// detection locations' lines and end marks, the wardriven dots and tracks, the live drones where
  /// they stand, you. Made again when what the map draws changes or the drones do; each layer of
  /// names asks it for the camera as it is.
  MapKeep get _keepOut {
    final key = (_drawn.value, _mver, identical(_flagOn, _keepOf), _about);
    final was = _keepWas;
    if (was != null && key == _keepKey) return was;
    final m = App.I.m, drawn = drawnDrones(m), fs = _flagOn, ts = _tracks;
    _keepOf = fs;
    _keepKey = (_drawn.value, _mver, true, _about);
    _flagsAtNow = null;
    _boxesAtNow = null;
    _namesAtNow = null;
    return _keepWas = MapKeep(
      marks: [if (fs.isNotEmpty) ...wdFlagPins(fs), if (fs.isNotEmpty) ...wdHeardEnds(fs, drawn), ..._netPins],
      rings: [if (fs.isNotEmpty) ...wdFlagRings(fs), ..._netRings],
      lines: [if (fs.isNotEmpty) ...wdHeardLines(fs, drawn, live: drawn)],
      more: [
        liveDronesKeep(m.drones.values, marked: wdDroneSpots(m, fs)),
        wdKeep(_dots, ts?.tracks ?? const [], ts != null && ts.hasLive ? w.trail : null),
        (on, k) {
          final fix = widget.me ? w.fix : null;
          final at = _me ?? (fix == null ? null : LatLng(fix.lat, fix.lon));
          if (at != null) k.marks.add(Rect.fromCircle(center: on.of(at), radius: 20));
        },
        // what a page beside a car's map is about: its ring, and its name where it stands by itself
        if (_about.at case final p?)
          (on, k) {
            k.marks.add(Rect.fromCircle(center: on.of(p), radius: 30));
            if (!pr.labels || _about.name.isEmpty) return;
            final ts = MediaQuery.maybeTextScalerOf(context) ?? TextScaler.noScaling;
            for (final s in redLabelSpots(on.cam, ts, [(p, _about.name)])) {
              k.marks.add(s.rect.inflate(2));
            }
          },
      ],
    );
  }

  MapKeep? _keepWas;
  Object? _keepKey;
  List<(WdDevice, String)>? _keepOf;

  /// The flags' rings and boxes, then with the last-seen spots' boxes: what the names placed after
  /// them keep off (once a frame, made again with the keep-out).
  List<Rect> _flagsAt(MapCamera cam, TextScaler ts) {
    final keep = _keepOut;
    return (_flagsAtNow ??= perFrame((cam, ts) => wdFlagAvoid(cam, ts, _flagOn, keep: keep, words: _flagWords)))(cam, ts);
  }

  List<Rect> _boxesAt(MapCamera cam, TextScaler ts) {
    final keep = _keepOut;
    return (_boxesAtNow ??= perFrame((cam, ts) {
      final f = _flagsAt(cam, ts);
      return [...f, ...redLabelAvoid(cam, ts, wdHeardEndLabels(_flagOn, drawnDrones(App.I.m), onTap: _open), avoid: f, keep: keep)];
    }))(cam, ts);
  }

  /// Those, and the names of FREEDRIVER's networks: what the devices' names and the live drones' keep off.
  List<Rect> _namesAt(MapCamera cam, TextScaler ts) {
    if (_netNames.isEmpty || !pr.labels) return _boxesAt(cam, ts);
    final keep = _keepOut;
    return (_namesAtNow ??= perFrame((cam, ts) {
      final b = _boxesAt(cam, ts);
      return [...b, ...redLabelAvoid(cam, ts, _netNames, avoid: b, keep: keep)];
    }))(cam, ts);
  }

  List<Rect> Function(MapCamera cam, TextScaler ts)? _flagsAtNow, _boxesAtNow, _namesAtNow;

  // a car's map says what a detection is and no more, to be read at a glance
  String Function(WdDevice d, String why) get _flagWords => widget.bare ? wdFlagWhat : wdFlagText;

  /// A wardrive started or ended: NOW shows the new one. (Each new fix: [_you].)
  void _onWd() {
    final was = (_setFor, _tracksFor);
    _sync();
    if ((_setFor, _tracksFor) != was && mounted && _onView) setState(() {});
  }

  /// A new fix taken ([_you]): the dot glides there and the camera rides along.
  void _onFix(bool first) {
    if (first) {
      _found();
      _centre(_me!);
      if (_built && mounted && _onView) setState(() {}); // your dot on the map
    }
    if (_about.frames) _frame(always: first);
  }

  bool _built = false;

  void _glideTick() {
    if (_me != null) _centre(_me!);
  }

  void _centre(LatLng p) {
    // driving (or turning back to north up, or the lock just let go of it): Drive's to move
    if (_drive.active) return _drive.kick();
    if (!widget.me || !follow || !ready || !mounted) return;
    ctl.move(p, ctl.camera.zoom);
  }

  /// A device tapped: its whole record (the map holds only what it draws).
  Future<void> _open(WdDevice d) async {
    // a drone the wardriver caught: where it was detected from, its card
    final why = wdFlag(d);
    if (why != null && wdDroneFlag(d, why) && d.placed) {
      final at = LatLng(d.lat!, d.lon!);
      return showDetectionCard(context, mac: d.mac, at: at, ts: d.last, drone: droneAt(App.I.m, d.mac, d.last), name: why);
    }
    final full = await w.fullRecord(d, run: _setRun);
    if (mounted) await wardriveDeviceSheet(context, full);
  }

  /// Your own icon tapped: follow, your track, your icon.
  Future<void> _meSheet() async {
    final f = w.fix;
    final a = await meSheet(
      context,
      following: follow,
      track: track != WdMapPrefs.trackOff,
      where: f == null ? null : '${f.lat.toStringAsFixed(6)}, ${f.lon.toStringAsFixed(6)}',
      canHide: false,
    );
    if (!mounted || a == null) return;
    switch (a) {
      case 'follow':
        setState(() => follow = !follow);
        if (_me != null) _centre(_me!);
      case 'track':
        setState(() => track = track == WdMapPrefs.trackOff ? WdMapPrefs.trackSession : WdMapPrefs.trackOff);
      case 'icon':
        if (await pickMeIcon(context) && mounted) setState(() {});
    }
  }

  void _maximize() => Navigator.of(context).push(
    MaterialPageRoute(
      builder: (c) => Scaffold(
        backgroundColor: C.bg,
        body: _Map(scope: widget.scope, me: widget.me, full: true),
      ),
    ),
  );

  // switched between SESSION and ALL: once what it shows is read, the map takes it all in. So does a map
  // of what was driven (a saved wardrive's, everything's) as it opens, and the live one with no fix yet
  // and nothing read: all of it comes from the database, after the map is up
  late bool _fitPending = !widget.me;

  void _mode() {
    pr.set((p) => p.allWd = !p.allWd);
    // locked on you it stays so (only Lock on me lets go); else it takes in all it shows
    if (!(follow && widget.me)) _fitPending = true;
  }

  /// The map framed on everything it shows: the devices, the detections, the tracks.
  void _fitAll() {
    double? s, n, wst, e;
    void add(double la, double lo) {
      s = s == null ? la : math.min(s!, la);
      n = n == null ? la : math.max(n!, la);
      wst = wst == null ? lo : math.min(wst!, lo);
      e = e == null ? lo : math.max(e!, lo);
    }

    for (final d in _shown) {
      add(d.lat!, d.lon!);
    }
    for (final f in _flagOn) {
      add(f.$1.lat!, f.$1.lon!);
    }
    if (track != WdMapPrefs.trackOff) {
      for (final t in _tracks?.tracks ?? const <WdTrack>[]) {
        for (var i = 0; i < t.pts.length; i += 2) {
          add(t.pts[i], t.pts[i + 1]);
        }
      }
    }
    if (s == null) return;
    if (n! - s! < 1e-5 && e! - wst! < 1e-5) {
      ctl.move(LatLng(s!, wst!), 17);
      return;
    }
    // (a car's lists and keys lie over part of the map)
    final room = widget.hand?.room, size = ctl.camera.nonRotatedSize;
    final pad = room == null
        ? const EdgeInsets.fromLTRB(24, _barH + 30, 24, _rowH + 40)
        : EdgeInsets.symmetric(horizontal: math.max(24.0, (size.width - room.width) / 2 + 30), vertical: math.max(24.0, (size.height - room.height) / 2 + 30));
    ctl.fitCamera(CameraFit.bounds(bounds: LatLngBounds(LatLng(s!, wst!), LatLng(n!, e!)), padding: pad, maxZoom: 18));
  }

  /// A toggle of the bar: its icon, lit in [c] with a rule under it when on, dim when off
  /// ([plain]: a button, never lit). Its name shows on a long press.
  Widget _tog(String name, IconData i, bool on, VoidCallback f, Color c, {bool plain = false}) => Expanded(
    child: Tooltip(
      message: name,
      child: InkWell(
        onTap: () {
          f();
          if (mounted) setState(() {});
        },
        child: Container(
          height: _barH - 10,
          decoration: BoxDecoration(
            color: on && !plain ? c.withValues(alpha: 0.10) : null,
            border: Border(bottom: BorderSide(color: on && !plain ? c : Colors.transparent, width: 2)),
          ),
          child: Icon(i, size: 18, color: plain ? C.text : (on ? c : C.silk)),
        ),
      ),
    ),
  );

  /// SESSION or ALL, one button: the running wardrive (or the last one), or every wardrive,
  /// with how many devices that is on the map; a tap switches.
  Widget _modeBtn() {
    final all = pr.allWd;
    final c = all ? C.accent : C.red;
    final st = _set;
    return Tooltip(
      message: all ? 'Every wardrive: tap for this session' : 'This session: tap for every wardrive',
      child: InkWell(
        onTap: () {
          _mode();
          if (mounted) setState(() {});
        },
        child: Container(
          height: _barH - 10,
          padding: const EdgeInsets.symmetric(horizontal: 8),
          decoration: BoxDecoration(
            color: c.withValues(alpha: 0.10),
            borderRadius: BorderRadius.circular(3),
            border: Border.all(color: c, width: 1.4),
          ),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(all ? Ph.stack : Ph.record, size: 16, color: c),
              const SizedBox(width: 6),
              Text(all ? 'ALL' : 'SESSION', style: T.silk.copyWith(fontSize: 10.5, letterSpacing: 1, color: C.text)),
              const SizedBox(width: 6),
              Text('${wdCountText(st?.length ?? 0)}${st != null && st.loading ? '+' : ''}', style: T.code.copyWith(fontSize: 10.5, color: C.soft)),
            ],
          ),
        ),
      ),
    );
  }

  /// The bar across the top: SESSION or ALL, the kinds (Wi-Fi, open Wi-Fi, BLE, the rest),
  /// the recording's settings, full screen (the tracks and Lock on me are in the bottom row,
  /// beside Labels).
  Widget _bar(double topPad) => Container(
    padding: EdgeInsets.fromLTRB(6, topPad + 5, 4, 5),
    decoration: BoxDecoration(
      color: C.bg.withValues(alpha: 0.94),
      border: const Border(bottom: BorderSide(color: C.silkLine)),
    ),
    child: ListenableBuilder(listenable: TrafficAccess.controls, builder: (_, _) => Row(
      children: [
        if (widget.me) ...[_onDrawn((_) => _modeBtn()), const SizedBox(width: 6)],
        _tog('Wi-Fi', Ph.wifiHigh, wifi, () => wifi = !wifi, C.sky),
        _tog('Open Wi-Fi', Ph.lockOpen, open, () => open = !open, C.green),
        _tog('BLE', Ph.bluetooth, ble, () => ble = !ble, C.hot),
        _tog('Other', Ph.hexagon, other, () => other = !other, C.lime),
        if (CarScreen.I.on) ...[
          if (TrafficAccess.air) _tog('ADS-B', Ph.airplaneTilt, AirFeed.I.show, toggleAircraft, C.amber),
          if (TrafficAccess.sea) _tog('AIS', Ph.boat, AirFeed.sea.show, () => toggleTraffic(TrafficSource.sea), C.cyan),
        ],
        Container(width: 1, height: _barH - 18, color: C.silkLine, margin: const EdgeInsets.symmetric(horizontal: 3)),
        if (widget.me) _tog('Wardrive settings', Ph.gearSix, false, () => wdRecordingSettings(context), C.text, plain: true),
        _tog(
          widget.full ? 'Close' : 'Full screen',
          widget.full ? Ph.arrowsIn : Ph.arrowsOut,
          false,
          widget.full ? () => Navigator.of(context).pop() : _maximize,
          C.text,
          plain: true,
        ),
      ],
    )),
  );

  /// Labels, in the bottom row: every name on the map shown or hidden, the devices' beside
  /// their dots (zoomed in close) and the flagged ones' beside their red rings (the dots and
  /// rings stay), on every wardrive map and the MAP tab's wardrive layer alike. A small square
  /// as tall as the row, its tag lit in the accent when on, dim when off (at once, frame and
  /// tag together, as the bar's toggles do).
  Widget _labelsBtn() {
    final on = pr.labels;
    return Tooltip(
      message: 'Labels',
      child: Material(
        color: C.bg.withValues(alpha: 0.94),
        animationDuration: Duration.zero,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(3),
          side: on ? BorderSide(color: C.accent, width: 1.6) : const BorderSide(color: C.silkLine),
        ),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: () => pr.set((p) => p.labels = !p.labels),
          child: SizedBox(
            width: _rowH,
            height: _rowH,
            child: Icon(Ph.tag, size: 17, color: on ? C.accent : C.silk),
          ),
        ),
      ),
    );
  }

  /// Detections, in the bottom row beside Labels: the flagged devices (their red rings, their
  /// art and names) shown or hidden on this map; the spider, as Detect's own, lit red while
  /// they show. A small square as tall as the row.
  Widget _detsBtn() {
    final on = pr.dets;
    return Tooltip(
      message: 'Detections',
      child: Material(
        color: C.bg.withValues(alpha: 0.94),
        animationDuration: Duration.zero,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(3),
          side: on ? const BorderSide(color: C.red, width: 1.6) : const BorderSide(color: C.silkLine),
        ),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: () => pr.set((p) => p.dets = !p.dets),
          child: SizedBox(
            width: _rowH,
            height: _rowH,
            child: Center(
              child: Tinted('assets/art/marker-spider.png', width: 20, height: 20, color: on ? C.red : C.silk),
            ),
          ),
        ),
      ),
    );
  }

  /// The drives' tracks, in the bottom row beside Detections: SESSION (this session's), ALL
  /// (every drive's) or OFF, whatever the dots show; a tap goes to the next. As tall as the
  /// row and as wide whatever it reads ([_trackW]), the word under its line saying which (as
  /// the MAP tab's chips), lit in your colour while on.
  Widget _trackBtn() {
    final t = track, on = t != WdMapPrefs.trackOff;
    return Tooltip(
      message: switch (t) {
        WdMapPrefs.trackSession => "Track: this session's. Tap for every drive's",
        WdMapPrefs.trackAll => "Track: every drive's. Tap for none",
        _ => "Track: off. Tap for this session's",
      },
      child: Material(
        color: C.bg.withValues(alpha: 0.94),
        animationDuration: Duration.zero,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(3),
          side: on ? BorderSide(color: C.me, width: 1.6) : const BorderSide(color: C.silkLine),
        ),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: () => track = (t + 1) % 3,
          child: SizedBox(
            width: _trackW,
            height: _rowH,
            child: Column(
              mainAxisAlignment: MainAxisAlignment.center,
              children: [
                Icon(Ph.path, size: 15, color: on ? C.me : C.silk),
                const SizedBox(height: 2),
                FittedBox(
                  fit: BoxFit.scaleDown,
                  child: Text(WdMapPrefs.trackWords[t], maxLines: 1, softWrap: false, style: T.silk.copyWith(fontSize: 8.5, letterSpacing: 0.6, color: on ? C.text : C.silk)),
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }

  /// The lock's next step: locked, Drive; driving, let go; unlocked, locked (north up).
  void _nextLock() {
    final on = follow, driving = _drive.on;
    pr.set((p) {
      if (on && !driving) {
        p.drive = true;
      } else {
        p.drive = false;
        p.lock = !on;
      }
    });
    if (_me != null) _centre(_me!);
    if (mounted) setState(() {});
  }

  /// Lock on me, in the bottom row beside Track: you stay in the middle, the map zooming and
  /// turning about you. Tapped again, Drive (its wheel): the map turns so the way you go is up,
  /// you still in the middle (drive_cam.dart; the MAP tab's lock button goes the
  /// same three steps); tapped once more it lets go. A small square as tall as the row, lit in your
  /// colour while on.
  Widget _lockBtn() {
    final on = follow, driving = _drive.on;
    return Tooltip(
      message: 'Lock on me',
      child: Material(
        color: C.bg.withValues(alpha: 0.94),
        animationDuration: Duration.zero,
        shape: RoundedRectangleBorder(
          borderRadius: BorderRadius.circular(3),
          side: on ? BorderSide(color: C.me, width: 1.6) : const BorderSide(color: C.silkLine),
        ),
        clipBehavior: Clip.antiAlias,
        child: InkWell(
          onTap: _nextLock,
          // its word under it, as Track's: LOCK, or DRIVE while it drives
          child: SizedBox(
            width: _rowH,
            height: _rowH,
            child: Column(
              mainAxisAlignment: MainAxisAlignment.center,
              children: [
                Icon(driving ? PhF.steeringWheel : Ph.navigationArrow, size: 15, color: on ? C.me : C.silk),
                const SizedBox(height: 2),
                FittedBox(
                  fit: BoxFit.scaleDown,
                  child: Text(driving ? 'DRIVE' : 'LOCK', maxLines: 1, softWrap: false, style: T.silk.copyWith(fontSize: 8.5, letterSpacing: 0.6, color: on ? C.text : C.silk)),
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }

  /// From you to what the map is about, as you move.
  Widget _wayThere() => AnimatedBuilder(
    animation: _glide,
    builder: (c, _) => (_me == null ? null : _about.way(c, _me!)) ?? const SizedBox.shrink(),
  );

  /// A part of the map built again when what it draws changes ([_drawn]).
  Widget _onDrawn(Widget Function(BuildContext c) build) => ValueListenableBuilder<int>(valueListenable: _drawn, builder: (c, _, _) => build(c));

  /// A part of the map built again when what it draws changes or the drones do (a report, one
  /// going off the maps: LiveDrones says so), while the map is on view.
  Widget _onDrones(Widget Function(BuildContext c) build) => ShownBuilder(listenable: Listenable.merge([_drawn, App.I.m]), builder: (c, _) => build(c));

  @override
  Widget build(BuildContext context) {
    final opening = !_built;
    _built = true;
    _onView = pageShown(context);
    _sync();
    _derive();
    _deriveNets();
    _fitWhenRead();
    final fix = widget.me ? w.fix : null;
    final latest = _shown.isNotEmpty ? _shown.last : (_flagOn.isNotEmpty ? _flagOn.last.$1 : null);
    final center = fix != null
        ? LatLng(fix.lat, fix.lon)
        : latest != null
        ? LatLng(latest.lat!, latest.lon!)
        : const LatLng(0, 0);
    if (opening && fix == null && latest == null) _lost = _fitPending = true;
    final mq = MediaQuery.of(context);
    final topPad = widget.full ? mq.padding.top : 0.0;
    final bottomPad = widget.full ? mq.padding.bottom : 0.0;

    final map = FlutterMap(
      mapController: ctl,
      options: MapOptions(
        cameraConstraint: worldOnly,
        initialCenter: center,
        initialZoom: fix != null || latest != null ? _close : 3,
        maxZoom: 21,
        // every map takes every gesture (drag, pinch, a two-finger turn, double-tap), the one on
        // the page as the maximized one; on the scrolling page the page holds still while a
        // finger is on the map (mapGrab), and scrolls from outside it. Locked on you, it zooms
        // and turns about you and nothing moves it off (lockedFlags): only Lock on me lets go.
        // Driving, no turning it by hand: it turns with you
        interactionOptions: InteractionOptions(flags: lockedFlags(follow && widget.me, _drive.on ? InteractiveFlag.all & ~InteractiveFlag.rotate : InteractiveFlag.all)),
        backgroundColor: const Color(0xFF0A0D12),
        onMapReady: () {
          ready = true;
          _found();
          if (_me != null) _centre(_me!);
          _fitWhenRead(); // (read before the map was up)
          if (_about.frames) _frame(always: true);
        },
        // a tap opens the device under it (wdDeviceAt: nearest within a finger's width,
        // more as the dots grow zoomed in)
        onTap: (pos, _) {
          final best = pos.relative == null ? null : wdDeviceAt(ctl.camera, pos.relative!, [..._shown, for (final f in _flagOn) f.$1]);
          if (best != null) _open(best);
        },
        // a gesture while locked on you: zoomed about you, still locked (driving too: you kept
        // in the middle, the map turned your way)
        onPositionChanged: (_, gesture) {
          if (gesture && !_lost) widget.hand?._zoomed(ctl.camera.zoom);
          if (!gesture || !follow || !widget.me || _me == null) return;
          if (_drive.on) {
            _drive.place();
          } else {
            _centre(_me!);
          }
        },
      ),
      children: [
        dashTiles(), const AircraftLayer(mapButton: false),
        if (widget.dim > 0) Positioned.fill(child: IgnorePointer(child: ColoredBox(color: Color.fromRGBO(0, 0, 0, widget.dim)))),
        // (a hunt's own map: nothing of the drive's)
        if (_about.hunt == null) ...[
        // what it draws, each layer built again on its own when that changes ([_drawn])
        _onDrawn((c) {
          final ts = _tracks;
          return HeldLayer(child: WdLayer(dots: _dots, tracks: ts?.tracks ?? const [], live: ts != null && ts.hasLive ? w.trail : null));
        }),
        // zoomed in close: each one's name beside its dot (the ones in view)
        _onDrones((c) => WdNames(_shown, flagged: _flagOn, keep: _keepOut, avoidOf: _namesAt)),
        // FREEDRIVER's networks while its check is on, under the detections; their names gone with Labels
        // off, as the detections' are
        _onDrawn((c) => _netRings.isEmpty ? const SizedBox.shrink() : CircleLayer(circles: _netRings)),
        _onDrawn((c) => _netPins.isEmpty ? const SizedBox.shrink() : MarkerLayer(rotate: true, markers: _netPins)),
        _onDrones((c) => _netNames.isEmpty || !pr.labels ? const SizedBox.shrink() : RedLabels(_netNames, avoid: _boxesAt, keep: _keepOut)),
        // a flagged drone the live drones no longer draw: the line from its detection location to
        // its last-seen spot, and that spot's end mark (a live one's line is the live layer's, to
        // its marker as it glides); drawn again as the drones change too, not only the wardrive
        _onDrones((c) {
          final drawn = drawnDrones(App.I.m);
          return _flagOn.isEmpty ? const SizedBox.shrink() : lineLayer(wdHeardLines(_flagOn, drawn, live: drawn));
        }),
        _onDrones((c) => _flagOn.isEmpty ? const SizedBox.shrink() : MarkerLayer(rotate: true, markers: wdHeardEnds(_flagOn, drawnDrones(App.I.m), onTap: _open))),
        _onDrawn((c) => _flagOn.isEmpty ? const SizedBox.shrink() : CircleLayer(circles: wdFlagRings(_flagOn))),
        _onDrawn((c) => _flagOn.isEmpty ? const SizedBox.shrink() : MarkerLayer(rotate: true, markers: wdFlagPins(_flagOn))),
        // their names (gone with Labels off; the rings stay)
        _onDrones((c) => _flagOn.isEmpty ? const SizedBox.shrink() : WdFlagLabels(_flagOn, onTap: _open, keep: _keepOut, words: _flagWords)),
        // a flagged drone gone from the map: its last-seen spot named beside its end mark, clear of
        // the flags' rings and boxes
        _onDrones(
          (c) => _flagOn.isEmpty
              ? const SizedBox.shrink()
              : RedLabels(wdHeardEndLabels(_flagOn, drawnDrones(App.I.m), onTap: _open), avoid: _flagsAt, keep: _keepOut),
        ),
        // live drones with their tracks and rings, until they stale out; a drone the flags mark
        // has its detection location there, once
        _onDrones((c) => LiveDroneOverlay(marked: wdDroneSpots(App.I.m, _flagOn), avoid: _namesAt, keep: _keepOut)),
        ],
        // a car's, with a page about one thing open beside it
        if (_about.at != null) _wayThere(),
        ..._about.layers(names: pr.labels),
        if (_about.hunt != null) _wayThere(),
        // you, gliding between fixes (its own layer: only it redraws each frame)
        if (_me != null || fix != null)
          AnimatedBuilder(
            animation: _glide,
            builder: (c, _) => MarkerLayer(
              rotate: true,
              markers: [
                Marker(
                  point: _me ?? LatLng(fix!.lat, fix.lon),
                  width: 44,
                  height: 44,
                  child: GestureDetector(
                    onTap: _meSheet,
                    // the cone: the Recon's heading, else the GPS's course while you move (the MAP
                    // tab's rule)
                    child: _about.hunt != null
                        ? MeDot(course: (_you.fix?.mps ?? 0) > 0.8 ? _you.fix!.crs : null, locked: follow && widget.me, caret: true, size: foxCaretSize)
                        : MeDot(course: (_you.fix?.mps ?? 0) > 0.8 ? _you.fix!.crs : null, locked: follow && widget.me),
                  ),
                ),
              ],
            ),
          ),
        // (a car's map draws its names larger, never the credit)
        if (widget.credit) widget.bare ? MediaQuery.withNoTextScaling(child: MapCredit(bottom: bottomPad)) : MapCredit(bottom: bottomPad),
      ],
    );

    if (widget.bare) return map;
    final body = LayoutBuilder(
      builder: (context, box) => Stack(
        children: [
          Positioned.fill(
            child: widget.full
                ? map
                : Listener(
                    onPointerDown: (_) => mapGrab.value++,
                    onPointerUp: (_) => mapGrab.value = (mapGrab.value - 1).clamp(0, 99),
                    onPointerCancel: (_) => mapGrab.value = (mapGrab.value - 1).clamp(0, 99),
                    child: map,
                  ),
          ),
          // the toggles: a bar across the top
          Positioned(left: 0, top: 0, right: 0, child: _bar(topPad)),
          // miles driven, this session's and in total: small and low key, top right, under the
          // bar where the map has room (the user: "top right of screen hud small overlay where
          // there is space", "very low key there top right on wardrive page"). Built from the
          // miles alone; a touch there is the map's
          if (widget.me)
            Positioned(
              top: topPad + _barH + 6,
              right: 8,
              child: IgnorePointer(
                child: ConstrainedBox(
                  constraints: BoxConstraints(maxWidth: math.max(0.0, box.maxWidth - 180)),
                  child: FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.topRight, child: WdMilesHud(w: w)),
                ),
              ),
            ),
          // FREEDRIVER's check, top left under the bar: the car, lit while it is on, here or on the Recon
          if (widget.me) Positioned(top: topPad + _barH + 6, left: 8, child: const FreedriverCar(key: ValueKey('wd-car'), size: 48)), // (a finger's size: the user wanted it bigger, from 36)
          if (!CarScreen.I.on) Positioned(top: topPad + _barH + 6, left: widget.me ? 62 : 8, child: const TrafficKeys(prefix:'wd')),
          // the wardrivers, opened from their pill: the pill's box grows straight up from it, one
          // box (the recording's clock and Pause / Stop are at the right), compact, with Hide on
          // its top edge. The user: "the wardriver thing just should expand upward and have a
          // clear way to unexpand/collapse. use the boox thats there"
          if (widget.me && pr.drivers)
            Positioned(
              left: 8,
              bottom: MapCredit.height + 6 + bottomPad + _rowH - 1,
              child: ConstrainedBox(
                constraints: BoxConstraints(
                  minWidth: 150,
                  maxWidth: math.min(300.0, math.max(150.0, box.maxWidth * 0.62)),
                  maxHeight: math.max(60.0, math.min(box.maxHeight * 0.42, box.maxHeight - topPad - _barH - bottomPad - MapCredit.height - _rowH - 30)),
                ),
                child: _WdNodes(w: w),
              ),
            ),
          // the bottom row, along the bottom edge, one row of buttons: the wardrivers' pill,
          // Labels, Detections, Track and Lock on me left, the recording's Pause and Stop (or
          // Start) right; how long it has run and what it found just over Pause and Stop, with
          // room to be read (the other maps, a saved wardrive's and everything's: Labels,
          // Detections and Track). On a phone too narrow for Start's word it shrinks to fit
          // rather than run under its neighbours.
          Positioned(
            left: 8,
            right: 8,
            bottom: 0,
            child: CarFoot(child: Padding(padding: EdgeInsets.only(bottom: MapCredit.height + 6 + bottomPad), child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.end,
              children: [
                if (widget.me) _RecControls(w: w, part: _RecPart.state),
                Row(
                  crossAxisAlignment: CrossAxisAlignment.end,
                  children: [
                    if (widget.me) ...[_WdNodes(w: w, pill: true), const SizedBox(width: 6)],
                    _labelsBtn(),
                    const SizedBox(width: 6),
                    _detsBtn(),
                    const SizedBox(width: 6),
                    _trackBtn(),
                    if (widget.me) ...[const SizedBox(width: 6), _lockBtn()],
                    if (widget.me) ...[
                      const SizedBox(width: 6),
                      Expanded(
                        child: SizedBox(
                          height: _rowH,
                          child: Align(
                            alignment: Alignment.centerRight,
                            child: FittedBox(fit: BoxFit.scaleDown, child: _RecControls(w: w, part: _RecPart.buttons)),
                          ),
                        ),
                      ),
                    ],
                  ],
                ),
              ],
            ))),
          ),
        ],
      ),
    );
    if (widget.full) return body;
    final h = widget.fit != null ? math.max(300.0, widget.fit!) : (widget.tall ? math.max(380.0, mq.size.height * 0.62) : 300.0);
    return Container(
      height: h,
      margin: EdgeInsets.fromLTRB(widget.tall ? 0 : 16, 6, widget.tall ? 0 : 16, 4),
      decoration: BoxDecoration(
        border: widget.tall ? const Border.symmetric(horizontal: BorderSide(color: C.silkLine)) : Border.all(color: C.silkLine),
        borderRadius: widget.tall ? null : BorderRadius.circular(3),
      ),
      clipBehavior: Clip.hardEdge,
      child: body,
    );
  }
}

/// Zoomed in close (from [wdNameZoom]) with Labels on ([WdMapPrefs.labels], the toggle in the
/// wardrive map's bottom row, which the MAP tab's wardrive layer goes by too): each device's
/// name off to the side of its dot, small and in a pill (LabelLayer.compact), placed where
/// they fit, never cut short; the ones in view. They keep off the [flagged] ones' red rings
/// and names, which are drawn over them. Goes in FlutterMap's children.
class WdNames extends StatefulWidget {
  const WdNames(this.ds, {super.key, this.flagged = const [], this.keep, this.avoidOf});
  final List<WdDevice> ds;
  final Iterable<(WdDevice, String)> flagged;

  /// What the map draws, which the names keep off ([MapKeep]).
  final MapKeep? keep;

  /// The map's other names, placed before these (the flags' boxes when not given).
  final List<Rect> Function(MapCamera cam, TextScaler ts)? avoidOf;
  @override
  State<WdNames> createState() => _WdNamesState();
}

class _WdNamesState extends State<WdNames> {
  // Each device's name is kept as one label while it reads the same: a zoom draws the names
  // again at every frame, and a label handed down again costs only where it goes (LabelLayer).
  final _names = Expando<MapLabel>();

  MapLabel _name(WdDevice d) {
    final text = d.label, color = wdColor(d);
    final l = _names[d];
    if (l != null && l.text == text && l.color == color && l.point.latitude == d.lat && l.point.longitude == d.lon) return l;
    // a tap on the name opens the device, as a tap on its dot does
    return _names[d] = MapLabel(point: LatLng(d.lat!, d.lon!), text: text, color: color, onTap: () => wardriveDeviceSheet(context, d));
  }

  @override
  Widget build(BuildContext context) {
    if (!WdMapPrefs.I.labels) return const SizedBox.shrink();
    final cam = MapCamera.of(context);
    if (cam.zoom < wdNameZoom) return const SizedBox.shrink();
    final b = cam.visibleBounds;
    final pad = wdDotRadius(cam.zoom) + 4;
    // the newest first, up to 250 of those in view: each one's place against the view's edges,
    // as LatLngBounds.contains has them, without a LatLng made for each of the thousands that
    // are not in view, at every frame
    final shown = [
      for (final d in wdVisibleNames(widget.ds, b.west, b.south, b.east, b.north).take(250)) _name(d),
    ];
    final ts = MediaQuery.maybeTextScalerOf(context) ?? TextScaler.noScaling;
    return LabelLayer(
      compact: true,
      dot: Rect.fromLTRB(-pad, -pad, pad, pad),
      avoid: widget.avoidOf?.call(cam, ts) ?? wdFlagAvoid(cam, ts, widget.flagged, keep: widget.keep),
      keep: widget.keep,
      labels: shown,
    );
  }
}

/// The wardrive's settings: the recording, Auto (records whenever a wardriver reports, saved
/// after a quiet spell) or Manual (between Start and Stop); and the probe requests heard
/// nearby, watched live on a page of their own as they come in (probes_live_view.dart). It
/// scrolls when the screen is too short for it all.
void wdRecordingSettings(BuildContext context) {
  final w = Wardrive.I, live = Probes.I.live;
  showSheet<void>(
    context: context,
    backgroundColor: C.panel,
    isScrollControlled: true,
    builder: (sheet) => ListenableBuilder(
      listenable: Listenable.merge([w, live, C5Gate.I]),
      builder: (sheet, _) => SafeArea(
        child: SingleChildScrollView(
          padding: const EdgeInsets.fromLTRB(20, 16, 20, 20),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text('RECORDING', style: T.label),
              const SizedBox(height: 10),
              Seg<WdMode>(items: const [(WdMode.always, 'Auto'), (WdMode.sessions, 'Manual')], value: w.mode, onChanged: w.setMode),
              const SizedBox(height: 10),
              Text(
                w.mode == WdMode.always
                    ? 'Auto starts recording when a wardriver reports and saves it after ${wdSessionGapS ~/ 60} min of quiet.'
                    : 'Manual records only between Start and Stop.',
                style: T.meta.copyWith(fontSize: 13, height: 1.4),
              ),
              const SizedBox(height: 8),
              Text(
                'A wardrive is saved by itself, named by the date and time it began. Name it after the drive: Stop offers it, and so does its page under Past wardrives.',
                style: T.meta.copyWith(fontSize: 13, height: 1.4),
              ),
              const SizedBox(height: 20),
              Text('PROBE REQUESTS', style: T.label),
              const SizedBox(height: 10),
              Btn(
                'Watch probe requests live',
                key: const ValueKey('wd-probes-live'),
                icon: Ph.broadcast,
                color: C.amber,
                expand: true,
                onTap: () {
                  Navigator.of(sheet).pop();
                  openProbesLive(context);
                },
              ),
              const SizedBox(height: 10),
              Text(
                '${live.all.length} heard since the app opened, from ${live.devices} device${live.devices == 1 ? '' : 's'}. ${probesLiveText()}',
                style: T.meta.copyWith(fontSize: 13, height: 1.4),
              ),
              const SizedBox(height: 20),
              Text('FREEDRIVER', style: T.label),
              const SizedBox(height: 10),
              Btn(
                'Open networks with internet',
                key: const ValueKey('wd-freedriver'),
                art: artFor('freedriver'), // the car
                expand: true,
                // (an OUI SPY has no C5 to check them with: greyed)
                onTap: C5Gate.I.value
                    ? () {
                        Navigator.of(sheet).pop();
                        openFreedriver(context);
                      }
                    : null,
              ),
              const SizedBox(height: 10),
              Text(C5Gate.I.value ? freedriverText : 'Needs a Recon: an OUI SPY has no C5 to check networks with.', style: T.meta.copyWith(fontSize: 13, height: 1.4)),
            ],
          ),
        ),
      ),
    ),
  );
}

/// A saved wardrive given a name (or a note): asked after the drive, never before.
Future<void> nameWardrive(BuildContext context, WdSession s) async {
  final note = await askText(context, 'Name this wardrive', s.note, hint: s.label);
  if (note != null) Wardrive.I.rename(s.id, note);
}

/// How long a wardrive has run, as a clock: 4:07, 1:04:07.
String _clock(double s) {
  final t = s.floor(), h = t ~/ 3600, m = (t % 3600) ~/ 60, x = t % 60;
  String two(int v) => v.toString().padLeft(2, '0');
  return h > 0 ? '$h:${two(m)}:${two(x)}' : '$m:${two(x)}';
}

/// How tall the bottom row of a wardrive map is (the recording's buttons, the wardrivers'
/// pill, the Labels toggle).
const _rowH = 36.0;

/// Miles driven, small and low key, at the top right of the live wardrive map under its bar:
/// this session's (the running wardrive, or the last one: the map's SESSION) over the total
/// of all this phone's wardrives, the words in the bar's SESSION / ALL colours, the figures
/// lined up; no frame. Built again from the miles alone ([WdMiles]: a step of the running
/// wardrive, one starting or ending), never with the map, and not while out of sight.
class WdMilesHud extends StatelessWidget {
  const WdMilesHud({super.key, required this.w, this.car = false});
  final Wardrive w;
  final bool car;

  @override
  Widget build(BuildContext context) => ShownBuilder(
    listenable: w.miles,
    builder: (context, _) {
      final mi = w.miles;
      final now = wdMilesText(mi.session?.metres), all = wdMilesText(mi.allM);
      // one monospaced block: the words padded to one width, the figures to another
      final n = math.max(now.length, all.length);
      return Container(
        key: const ValueKey('wd-miles-hud'),
        padding: car ? const EdgeInsets.symmetric(horizontal: 10, vertical: 6) : const EdgeInsets.fromLTRB(6, 2, 6, 2),
        decoration: BoxDecoration(
          color: C.bg.withValues(alpha: car ? 0.94 : 0.6),
          borderRadius: BorderRadius.circular(car ? 4 : 2),
          border: car ? Border.all(color: C.silkLine) : null,
        ),
        child: Text.rich(
          TextSpan(
            style: T.code.copyWith(fontSize: car ? 16 : 10, fontWeight: FontWeight.w500, letterSpacing: 0, height: 1.3, color: C.text),
            children: [
              const TextSpan(text: 'SESSION', style: TextStyle(color: C.red)),
              TextSpan(text: ' ${now.padLeft(n)}\n'),
              TextSpan(text: 'TOTAL  ', style: TextStyle(color: C.accent)),
              TextSpan(text: ' ${all.padLeft(n)}'),
            ],
          ),
          softWrap: false,
        ),
      );
    },
  );
}

/// Track's button: as wide as SESSION needs under its line.
const _trackW = 52.0;

/// The recording's two parts on the live map: its [buttons] (Start, or Pause (Resume) and
/// Stop) at the right of the bottom row, and its [state] (how long it has run and what it
/// found) just over them while one runs.
enum _RecPart { buttons, state }

/// Start, or Pause (Resume) and Stop ([_RecPart.buttons]), or how long it has run and what it
/// found ([_RecPart.state], nothing while none runs): along the bottom edge of the live map,
/// bottom right.
class _RecControls extends StatefulWidget {
  const _RecControls({required this.w, required this.part});
  final Wardrive w;
  final _RecPart part;
  @override
  State<_RecControls> createState() => _RecControlsState();
}

class _RecControlsState extends State<_RecControls> {
  Timer? _tick;
  Wardrive get w => widget.w;
  bool _onView = true;

  @override
  void initState() {
    super.initState();
    // (only the clock ticks)
    if (widget.part == _RecPart.state) {
      _tick = Timer.periodic(const Duration(seconds: 1), (_) {
        if (mounted && _onView && w.running) setState(() {});
      });
    }
    w.addListener(_redraw);
  }

  void _redraw() {
    if (mounted && _onView) setState(() {});
  }

  @override
  void dispose() {
    _tick?.cancel();
    w.removeListener(_redraw);
    super.dispose();
  }

  void _stop() {
    final s = w.stopSession();
    if (s == null) return showToast(context, const SnackBar(content: Text('Stopped: nothing was heard, so nothing was saved')));
    showToast(
      context,
      SnackBar(
        content: Text('Saved: ${s.label}'),
        duration: const Duration(seconds: 10),
        action: SnackBarAction(label: 'NAME IT', onPressed: () => nameWardrive(context, s)),
      ),
    );
  }

  /// A small button: its icon (and a word), framed in its color.
  Widget _btn(IconData icon, Color c, VoidCallback onTap, {String? label, String? tip}) => Tooltip(
    message: tip ?? label ?? '',
    child: Material(
      color: C.bg.withValues(alpha: 0.94),
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(3),
        side: BorderSide(color: c, width: 1.6),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: onTap,
        child: SizedBox(
          height: _rowH,
          width: label == null ? _rowH : null,
          child: Padding(
            padding: EdgeInsets.symmetric(horizontal: label == null ? 0 : 11),
            child: Row(
              mainAxisSize: MainAxisSize.min,
              mainAxisAlignment: MainAxisAlignment.center,
              children: [
                Icon(icon, size: 17, color: c),
                if (label != null) ...[
                  const SizedBox(width: 6),
                  Text(label.toUpperCase(), style: T.silk.copyWith(fontSize: 10.5, letterSpacing: 1, color: C.text)),
                ],
              ],
            ),
          ),
        ),
      ),
    ),
  );

  @override
  Widget build(BuildContext context) {
    _onView = pageShown(context);
    final s = w.current;
    if (widget.part == _RecPart.buttons) {
      if (s == null) return _btn(PhF.record, C.red, () => w.startSession(), label: 'Start');
      // a dashboard's wardrive is the dashboard's to stop
      if (s.remote) return const SizedBox.shrink();
      return Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          w.paused ? _btn(PhF.play, C.green, w.resume, tip: 'Resume') : _btn(PhF.pause, C.amber, w.pause, tip: 'Pause'),
          const SizedBox(width: 6),
          _btn(PhF.stop, C.red, _stop, tip: 'Stop'),
        ],
      );
    }
    if (s == null) return const SizedBox.shrink();
    final run = math.max(0.0, clockNow() - s.start);
    final n = w.onDb || w.pick.isEmpty ? s.size : w.inScope(session: s.id).length;
    // how long it has run and what it found, over the buttons with room to be read; short of
    // room all the same (a long drive, a big count), scaled down to fit rather than cut short
    final state = Container(
      height: _rowH,
      padding: const EdgeInsets.symmetric(horizontal: 9),
      decoration: BoxDecoration(
        color: C.bg.withValues(alpha: 0.92),
        borderRadius: BorderRadius.circular(3),
        border: Border.all(color: w.paused ? C.amber : C.silkLine),
      ),
      child: Align(
        widthFactor: 1,
        child: FittedBox(
          fit: BoxFit.scaleDown,
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Dot(w.paused ? C.amber : C.red, size: 7),
              const SizedBox(width: 6),
              Text(w.paused ? 'PAUSED' : _clock(run), style: T.code.copyWith(fontSize: 11.5, color: w.paused ? C.amber : C.text)),
              Text('  $n', style: T.code.copyWith(fontSize: 11.5, color: C.soft)),
            ],
          ),
        ),
      ),
    );
    return Padding(padding: const EdgeInsets.only(bottom: 6), child: state);
  }
}

/// The wardrivers on the live map. Folded ([pill], and always at the start): a small pill
/// along the bottom edge, bottom left, how many there are and whether any is going; a tap
/// opens it. Open: the pill's box grows straight up from it, compact, with this Recon (its
/// wardriving on or off, the channels when it is set to some, its radios when one is out) and
/// every other node of the fleet that wardrives, live or quiet, with what each has found;
/// Hide on its top edge folds it, and so does the pill.
class _WdNodes extends StatefulWidget {
  const _WdNodes({required this.w, this.pill = false, this.builder});
  final Wardrive w;
  final bool pill;

  /// The same list drawn another way (a car's screen: [WdDrivers]).
  final Widget Function(BuildContext context, List<WdDriver> all)? builder;
  @override
  State<_WdNodes> createState() => _WdNodesState();
}

/// A wardriver of the fleet, as the wardrivers' box lists it.
class WdDriver {
  const WdDriver({required this.dot, required this.name, this.note, this.found, this.own = false, this.on});
  final Color dot;
  final String name;

  /// What it waits for, its channels when it is set to some, how long it has been quiet.
  final String? note;

  /// What it has found; null while the board's own is off.
  final int? found;

  /// The board on this phone: its wardriver is switched here, [on] or off (null: not known yet).
  final bool own;
  final bool? on;
}

/// The wardrivers as [builder] draws them, kept up as in their box on the map.
class WdDrivers extends StatelessWidget {
  const WdDrivers({super.key, required this.builder});
  final Widget Function(BuildContext context, List<WdDriver> all) builder;
  @override
  Widget build(BuildContext context) => _WdNodes(w: Wardrive.I, builder: builder);
}

class _WdNodesState extends State<_WdNodes> {
  // devices per node (the open panel's): every device's, the database's too, every 30 s or so
  DbWatch<Map<String, int>>? _counts;

  Wardrive get w => widget.w;

  @override
  void initState() {
    super.initState();
    if (!widget.pill) {
      _counts = DbWatch<Map<String, int>>(w.nodeCounts, on: w, every: const Duration(seconds: 30))..addListener(_redraw);
    }
    Board.I.addListener(_redraw);
    w.addListener(_redraw);
    WidgetsBinding.instance.addPostFrameCallback((_) {
      if (Board.I.unified) Board.I.wdStatus(); // its wardriver's switch (a Recon, or the OUI SPY build)
    });
  }

  void _redraw() {
    if (mounted) setState(() {});
  }

  @override
  void dispose() {
    _counts?.dispose();
    Board.I.removeListener(_redraw);
    w.removeListener(_redraw);
    super.dispose();
  }

  String _name(String id) {
    if (id == 'LOCAL') return 'This board';
    final n = App.I.m.nodeName(id);
    return n.isEmpty ? id : n;
  }

  Widget _row({required Color dot, required String name, String? note, required String count, Widget? trailing}) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 3),
    child: Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        Dot(dot, size: 7),
        const SizedBox(width: 6),
        Flexible(
          child: FittedBox(
            fit: BoxFit.scaleDown,
            alignment: Alignment.centerLeft,
            child: Text(name, maxLines: 1, softWrap: false, style: T.row.copyWith(fontSize: 12)),
          ),
        ),
        if (note != null && note.isNotEmpty) ...[const SizedBox(width: 6), Text(note, style: T.code.copyWith(fontSize: 10, color: C.amber))],
        const SizedBox(width: 6),
        Text(count, style: T.code.copyWith(fontSize: 10.5, color: C.soft)),
        if (trailing != null) ...[const SizedBox(width: 6), trailing],
      ],
    ),
  );

  @override
  Widget build(BuildContext context) {
    final b = Board.I, c = b.ctl;
    final recon = b.unified; // the board here has the wardriver's switch (a Recon, or the OUI SPY build)
    final rid = recon ? (b.nodeId.isNotEmpty ? b.nodeId : w.selfNode) : '';
    final others = [
      for (final n in w.wdNodes)
        if (n != rid && !(recon && n == 'LOCAL')) n,
    ];
    if (!recon && others.isEmpty) return widget.builder?.call(context, const []) ?? const SizedBox.shrink();
    final now = clockNow();
    final on = c.wdOn;
    final wd = c.wd;
    final liveOthers = [
      for (final id in others)
        if (now - (w.nodeLast[id] ?? 0) < 60) id,
    ];
    final going = (recon && on == true) || liveOthers.isNotEmpty;
    final pr = WdMapPrefs.I;

    if (widget.pill) {
      final total = (recon ? 1 : 0) + others.length;
      return InkWell(
        onTap: () => pr.set((p) => p.drivers = !p.drivers),
        child: Container(
          height: _rowH,
          padding: const EdgeInsets.symmetric(horizontal: 9),
          decoration: BoxDecoration(
            color: C.bg.withValues(alpha: 0.92),
            // open, the box above carries on from its top edge
            borderRadius: pr.drivers ? const BorderRadius.vertical(bottom: Radius.circular(3)) : BorderRadius.circular(3),
            border: Border.all(color: pr.drivers ? C.accent : C.silkLine),
          ),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Dot(going ? (recon && on == true && wd['fix'] != true && w.fix == null ? C.amber : C.green) : C.muted, size: 7),
              const SizedBox(width: 6),
              Icon(Ph.carProfile, size: 15, color: going ? C.text : C.silk),
              const SizedBox(width: 5),
              Text('$total', style: T.code.copyWith(fontSize: 11.5, color: C.text)),
              if (w.pick.isNotEmpty) ...[const SizedBox(width: 5), Icon(Ph.funnel, size: 13, color: C.amber)],
              const SizedBox(width: 3),
              Icon(pr.drivers ? Ph.caretDown : Ph.caretUp, size: 13, color: C.silk),
            ],
          ),
        ),
      );
    }

    final all = <WdDriver>[];
    if (recon) {
      final n = ((wd['wifi'] as num?) ?? 0) + ((wd['ble'] as num?) ?? 0) + ((wd['zb'] as num?) ?? 0);
      all.add(
        WdDriver(
          dot: on == true ? (wd['fix'] == true || w.fix != null ? C.green : C.amber) : C.muted,
          name: _name(rid) == rid ? '${b.named} $rid' : _name(rid),
          note: wdBoardNote(wd, on: on, ouiSpy: b.ouiSpy),
          found: on == true ? n.toInt() : null,
          own: true,
          on: on,
        ),
      );
    }
    for (final id in others) {
      final last = w.nodeLast[id] ?? 0;
      final live = now - last < 60;
      all.add(
        WdDriver(
          dot: live ? C.green : C.muted,
          name: _name(id),
          note: live ? null : (last <= 0 ? 'QUIET' : 'QUIET ${agoText(last).toUpperCase()}'),
          found: _counts?.value?[id] ?? 0,
        ),
      );
    }
    if (widget.builder case final draw?) return draw(context, all);
    final rows = [
      for (final d in all)
        _row(
          dot: d.dot,
          name: d.name,
          note: d.note,
          count: d.found == null ? '' : '${d.found}',
          trailing: !d.own
              ? null
              : GestureDetector(
                  onTap: on == null ? null : () => b.wdSet(on != true),
                  child: Container(
                    padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
                    decoration: BoxDecoration(
                      borderRadius: BorderRadius.circular(2),
                      border: Border.all(color: on == true ? C.green : C.silkLine),
                      color: on == true ? C.green.withValues(alpha: 0.14) : null,
                    ),
                    child: Text(on == null ? '...' : (on ? 'ON' : 'OFF'), style: T.silk.copyWith(fontSize: 9.5, color: on == true ? C.green : C.text)),
                  ),
                ),
        ),
    ];
    return Container(
      key: const ValueKey('wd-drivers-box'),
      padding: const EdgeInsets.fromLTRB(9, 4, 4, 5),
      decoration: BoxDecoration(
        color: C.bg.withValues(alpha: 0.92),
        // the pill's box grown up: its bottom-left corner runs on into the pill
        borderRadius: const BorderRadius.only(topLeft: Radius.circular(3), topRight: Radius.circular(3), bottomRight: Radius.circular(3)),
        border: Border.all(color: C.accent),
      ),
      child: IntrinsicWidth(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          mainAxisSize: MainAxisSize.min,
          children: [
            Row(
              children: [
                Text('WARDRIVERS', style: T.silk.copyWith(fontSize: 9, color: C.accent)),
                // a node picked out elsewhere (the lists, a saved wardrive): what the map leaves
                // out says so, and a tap shows every node's again
                if (w.pick.isNotEmpty) ...[
                  const SizedBox(width: 8),
                  GestureDetector(
                    onTap: () => w.setPick({}),
                    child: Text('SOME HIDDEN · SHOW ALL', style: T.silk.copyWith(fontSize: 9, color: C.amber)),
                  ),
                ],
                const Spacer(),
                const SizedBox(width: 10),
                // a clear way to fold it again (the pill under it folds it too)
                Semantics(
                  button: true,
                  label: 'Hide the wardrivers',
                  child: InkWell(
                    key: const ValueKey('wd-drivers-hide'),
                    onTap: () => pr.set((p) => p.drivers = false),
                    child: Container(
                      padding: const EdgeInsets.fromLTRB(7, 4, 5, 4),
                      decoration: BoxDecoration(borderRadius: BorderRadius.circular(2), border: Border.all(color: C.silkLine)),
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Text('HIDE', style: T.silk.copyWith(fontSize: 9, color: C.text)),
                          const SizedBox(width: 3),
                          const Icon(Ph.caretDown, size: 12, color: C.silk),
                        ],
                      ),
                    ),
                  ),
                ),
              ],
            ),
            const SizedBox(height: 2),
            Flexible(
              child: SingleChildScrollView(
                child: Column(crossAxisAlignment: CrossAxisAlignment.start, mainAxisSize: MainAxisSize.min, children: rows),
              ),
            ),
          ],
        ),
      ),
    );
  }
}

class _Row extends StatelessWidget {
  const _Row(this.d);
  final WdDevice d;
  @override
  Widget build(BuildContext context) {
    final c = wdColor(d);
    final sub = [if (d.ch != null && d.ch! > 0) 'ch ${d.ch}', bandLabel(d.band), if (d.maker.isNotEmpty) d.maker].join(' · ');
    return InkWell(
      onTap: () => wardriveDeviceSheet(context, d),
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 10, 16, 10),
        child: Row(
          children: [
            IconTile(wdIcon(d), c),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  // its name wraps, never cut short; its tags beside it, or under it with no room
                  Wrap(
                    spacing: 6,
                    runSpacing: 3,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      Text(d.label, style: T.row.copyWith(color: d.name.isEmpty ? C.muted : null)),
                      if (d.hidden) const Tag('hidden', color: C.silk),
                      if (d.wps) const Tag('WPS', color: C.orange),
                    ],
                  ),
                  const SizedBox(height: 3),
                  // whole on one line: it shrinks to fit rather than break between its bytes
                  FittedBox(
                    fit: BoxFit.scaleDown,
                    alignment: Alignment.centerLeft,
                    child: Text(d.mac, maxLines: 1, softWrap: false, style: T.code),
                  ),
                  if (sub.isNotEmpty) Text(sub, style: T.meta.copyWith(fontSize: 11.5)),
                ],
              ),
            ),
            const SizedBox(width: 8),
            Column(
              crossAxisAlignment: CrossAxisAlignment.end,
              children: [
                Tag(_secLabel(d), color: c),
                const SizedBox(height: 6),
                Row(
                  children: [
                    Text(
                      '${d.rssi ?? '-'}',
                      style: T.code.copyWith(color: C.rssi(d.rssi), fontWeight: FontWeight.w600),
                    ),
                    const SizedBox(width: 4),
                    RssiBar(d.rssi),
                  ],
                ),
              ],
            ),
          ],
        ),
      ),
    );
  }
}

/// A wardriven device's sheet: every field, and where it was heard.
Future<void> wardriveDeviceSheet(BuildContext context, WdDevice d) => showSheet<void>(
  context: context,
  isScrollControlled: true,
  builder: (c) => CarSheet.of(c)
      ? _DeviceSheet(d: d)
      : DraggableScrollableSheet(
          expand: false,
          initialChildSize: 0.8,
          maxChildSize: 0.95,
          builder: (c, sc) => _DeviceSheet(d: d, sc: sc),
        ),
);

class _DeviceSheet extends StatelessWidget {
  const _DeviceSheet({required this.d, this.sc});
  final WdDevice d;
  final ScrollController? sc;

  static const _flags = [
    (0x01, 'LE Limited Discoverable'),
    (0x02, 'LE General Discoverable'),
    (0x04, 'BR/EDR not supported'),
    (0x08, 'LE + BR/EDR (controller)'),
    (0x10, 'LE + BR/EDR (host)'),
  ];

  @override
  Widget build(BuildContext context) {
    final c = wdColor(d);
    final w = Wardrive.I;
    final rows = <Widget>[
      KV('MAC', d.mac, monoValue: true),
      KV('Kind', '${d.kind.toUpperCase()} · ${bandLabel(d.band)}'),
      KV(d.isWifi ? 'SSID' : 'Name', d.name.isEmpty ? (d.isWifi ? '(hidden)' : '-') : d.name),
      if (d.maker.isNotEmpty) KV('Maker', d.maker),
      KV('Address', d.rnd || Lookup.randomMac(d.mac) ? 'random (locally administered)' : 'public (globally unique)'),
      if (d.isWifi) KV('Security', d.sec.isEmpty ? 'unknown' : d.sec, color: secColor(d.sec)),
      if (d.ch != null) KV('Channel', '${d.ch}'),
      if (d.isWifi && d.std.isNotEmpty)
        KV('Standard', switch (d.std) {
          'ax' => 'WiFi 6 (802.11ax)',
          'ac' => 'WiFi 5 (802.11ac)',
          'n' => 'WiFi 4 (802.11n)',
          _ => d.std,
        }),
      if (d.rate != null) KV('Top legacy rate', '${d.rate} Mb/s'),
      if (d.cc.isNotEmpty) KV('Country', d.cc),
      if (d.isWifi) KV('Hidden / WPS', '${d.hidden ? 'hidden' : 'broadcast'} · ${d.wps ? 'WPS on' : 'no WPS'}'),
      if (d.vend.isNotEmpty) KV('Vendor tags', d.vend.join(', '), monoValue: true),
      if (d.mfr != null) KV('Company', '0x${d.mfr!.toRadixString(16).padLeft(4, '0').toUpperCase()} ${Lookup.I.companyName(d.mfr!) ?? ''}'.trim()),
      if (d.app != null && d.app != 0) KV('Appearance', Lookup.I.appearanceName(d.app!) ?? '${d.app}'),
      if (d.tx != null) KV('TX power', '${d.tx} dBm'),
      if (d.fl != null && d.fl != 0)
        KV(
          'Flags',
          [
            for (final (b, n) in _flags)
              if (d.fl! & b != 0) n,
          ].join(', '),
        ),
      if (d.svc.isNotEmpty) KV('Services', [for (final u in d.svc) '$u ${Lookup.I.uuidName(int.tryParse(u, radix: 16) ?? -1) ?? ''}'.trim()].join('\n')),
      KV('Best signal', d.rssi == null ? '-' : '${d.rssi} dBm', color: C.rssi(d.rssi)),
      KV(
        'Position',
        d.placed ? '${d.lat!.toStringAsFixed(6)}, ${d.lon!.toStringAsFixed(6)}${d.acc != null ? ' ±${d.acc!.round()} m' : ''}' : 'not placed (no fix)',
        monoValue: d.placed,
      ),
      KV('First seen', clock(d.first, date: true)),
      KV('Last seen', '${clock(d.last, date: true)} (${agoText(d.last)})'),
      KV('Sightings', '${d.seen} in ${d.sessions.length} wardrive${d.sessions.length == 1 ? '' : 's'}'),
      if (d.node.isNotEmpty) KV('Heard by', d.node.split(',').map((n) => App.I.m.nodeName(n.trim())).join(', ')),
    ];
    return ListView(
      controller: sc,
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: Row(
            children: [
              IconTile(wdIcon(d), c, size: 44),
              const SizedBox(width: 12),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(d.label, maxLines: 2, overflow: TextOverflow.ellipsis, style: T.h2),
                    const SizedBox(height: 4),
                    Row(
                      children: [
                        Tag(_secLabel(d), color: c),
                        const SizedBox(width: 6),
                        Text(d.mac, style: T.code),
                      ],
                    ),
                  ],
                ),
              ),
            ],
          ),
        ),
        _WdActions(d: d),
        Group(children: rows),
        FutureBuilder<(List<WdObs>, int)>(
          future: w.sightingsCounted(d),
          builder: (bc, snap) {
            final ob = snap.data?.$1 ?? const <WdObs>[];
            final total = snap.data?.$2 ?? 0;
            if (ob.isEmpty && !d.placed) return const SizedBox.shrink();
            final pts = [for (final o in ob.take(300)) LatLng(o.lat, o.lon)];
            final center = d.placed ? LatLng(d.lat!, d.lon!) : pts.first;
            return Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                SectionHead('Where it was heard', trailing: Text('$total', style: T.code)),
                Panel(
                  padding: EdgeInsets.zero,
                  margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                  child: SizedBox(
                    height: 220,
                    child: MiniMap(
                      center: center,
                      zoom: 17,
                      layers: [
                        CircleLayer(
                          circles: [
                            for (final o in ob.take(300).toList().reversed)
                              CircleMarker(point: LatLng(o.lat, o.lon), radius: 4, color: C.rssi(o.rssi).withValues(alpha: 0.75)),
                            if (d.placed) CircleMarker(point: center, radius: 7, color: c, borderColor: C.bg, borderStrokeWidth: 2),
                          ],
                        ),
                      ],
                    ),
                  ),
                ),
                if (ob.isNotEmpty)
                  Group(
                    children: [
                      for (final o in ob.take(20))
                        Padding(
                          padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 9),
                          child: Row(
                            children: [
                              Text(clock(o.ts, date: true), style: T.code),
                              const SizedBox(width: 10),
                              Expanded(
                                child: Text('${o.lat.toStringAsFixed(5)}, ${o.lon.toStringAsFixed(5)}', style: T.code.copyWith(color: C.soft)),
                              ),
                              Text(
                                '${o.rssi ?? '-'}',
                                style: T.code.copyWith(color: C.rssi(o.rssi), fontWeight: FontWeight.w600),
                              ),
                            ],
                          ),
                        ),
                    ],
                  ),
              ],
            );
          },
        ),
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 8, 16, 24),
          child: Row(
            children: [
              Expanded(
                child: Btn(
                  'Foxhunt',
                  art: huntArt,
                  expand: true,
                  // the hunt, at once, on its foxhunt map (the user: "Why does this open to this
                  // mode and not the map hybrid")
                  onTap: () => startDeviceHunt(context, d.mac, title: d.label),
                ),
              ),
              const SizedBox(width: 8),
              Expanded(
                child: Btn('Device page', icon: Ph.arrowSquareOut, kind: BtnKind.ghost, expand: true, onTap: () => openDevice(context, d.mac)),
              ),
            ],
          ),
        ),
      ],
    );
  }
}

/// How to get the wardrive list going, for the board on the phone: its own wardriver's switch
/// (a Recon, or an OUI SPY on the Recon's firmware), else a wardriver anywhere.
String wdTurnOnText() =>
    Board.I.unified ? 'Turn on Wardriving on this ${Board.I.named} above.' : 'Turn on a wardriver: a Recon or an OUI SPY on $theMachine, or a node on the mesh.';

/// The note on the wardriver row of the board on the phone ([wd]: its WDST; [on]: running): its
/// channels when they are not every one, Wi-Fi paused while a Recon's C5 shows FPV, and with no C5
/// what it hears: Bluetooth alone on a Recon whose C5 is not linked (the C5 hears Wi-Fi for it),
/// Bluetooth and 2.4 GHz Wi-Fi on an OUI SPY ([ouiSpy]: it has no C5, its S3 sniffs 2.4 GHz itself,
/// hl_sniff.cpp).
String wdBoardNote(Map<String, dynamic> wd, {required bool? on, required bool ouiSpy}) {
  final c5 = '${wd['c5'] ?? ''}', ch = '${wd['ch'] ?? ''}';
  return [
    if (on == true && ch.isNotEmpty && ch != '1-13') 'CH $ch',
    if (on == true && c5 == 'fpv') 'WI-FI PAUSED (FPV)',
    if (on == true && c5 == 'none') ouiSpy ? 'BLE + 2.4 GHZ' : 'BLE ONLY',
  ].join(' ');
}

/// Where ADD AS DETECTION puts a wardriven device ([d], named [desc]) and as what, for [node]
/// ('all', or one node's id): every node [targets] online with a Detector, whatever firmware it
/// runs (the Recon firmware's on a Recon or an OUI SPY, the older detector firmware), or the one
/// picked. Each one that can take it ([can]) gets the rule its Detector matches: this device's
/// address over Bluetooth on any Detector; a Wi-Fi maker's prefix as its Detector hears Wi-Fi
/// (watch_view.dart wifiMakerRule). Those that cannot ([cannot]): an OUI SPY for Wi-Fi (its
/// Detector hears Bluetooth only), a node with no Detector picked by name.
({List<(String, Map<String, dynamic>)> can, List<String> cannot, List<FleetNode> targets}) wdDetectionRules(Iterable<FleetNode> nodes, WdDevice d, String node, String desc) {
  final ble = d.kind == 'ble';
  final hex = d.mac.replaceAll(RegExp('[^0-9A-Fa-f]'), '').toUpperCase();
  Map<String, dynamic>? ruleFor(FleetNode n) => detectorOf(n) == null ? null : (ble ? {'t': 'MAC', 'id': hex, 'd': desc} : wifiMakerRule(n, hex.substring(0, 6), desc));
  final targets = node == 'all'
      ? [
          for (final n in nodes)
            if (n.online && detectorOf(n) != null) n,
        ]
      : [
          for (final n in nodes)
            if (n.id == node) n,
        ];
  return (
    can: [
      for (final n in targets)
        if (ruleFor(n) case final f?) (n.id, f),
    ],
    cannot: [
      for (final n in targets)
        if (ruleFor(n) == null) n.id,
    ],
    targets: targets,
  );
}

/// The Tab5's action bar on a wardriven device: NAME (an alias, every screen shows it) and
/// ADD AS DETECTION, a filter on one node or all of them so they alert on it ([wdDetectionRules]).
/// The Detectors match Bluetooth by full MAC, Wi-Fi only by maker prefix (a Recon's C5 by the
/// maker's prefix, the older detector firmware by the beacon's; an OUI SPY hears no Wi-Fi), so a
/// Wi-Fi device's filter catches every AP of that maker; the bar says so.
class _WdActions extends StatefulWidget {
  const _WdActions({required this.d});
  final WdDevice d;
  @override
  State<_WdActions> createState() => _WdActionsState();
}

class _WdActionsState extends State<_WdActions> {
  String node = 'all';

  Future<void> _name() async {
    final m = App.I.m;
    final v = await askText(context, 'Name it', m.aliasOf(widget.d.mac), hint: 'blank clears it');
    if (v == null) return;
    await renameDevice(widget.d.mac, v);
  }

  Future<void> _add() async {
    final m = App.I.m;
    final d = widget.d;
    final ble = d.kind == 'ble';
    final hex = d.mac.replaceAll(RegExp('[^0-9A-Fa-f]'), '').toUpperCase();
    if (hex.length != 12) return;
    // Wi-Fi filters can only match a maker prefix (the first 6 digits), not one MAC: a
    // randomized (locally administered) address has no maker, and a real one covers
    // every access point that maker built, so say so before adding it.
    if (!ble) {
      if (int.parse(hex.substring(0, 2), radix: 16) & 0x02 != 0) {
        return m.toast('${d.mac} is a randomized Wi-Fi address: there is no maker prefix to watch for');
      }
      if (!await confirm(
        context,
        'Watch the whole maker?',
        'Wi-Fi signatures match the first half of the address, so every access point starting ${hex.substring(0, 6)} alerts, not just this one.',
        yes: 'Add',
      )) {
        return;
      }
    }
    final al = m.aliasOf(d.mac);
    var desc = al.isNotEmpty ? al : (d.name.isNotEmpty ? d.name : d.mac);
    if (desc.length > 40) desc = desc.substring(0, 40);
    final oui = hex.substring(0, 6);
    final (:can, :cannot, :targets) = wdDetectionRules(m.nodes.values, d, node, desc);
    final what = '$desc (${ble ? 'MAC $hex' : 'Wi-Fi maker $oui'})';
    String why(List<String> ids) =>
        '${ids.map(m.nodeName).join(', ')}: ${ble ? 'no Detector to take it' : "an OUI SPY's Detector hears Bluetooth only, and a node with no Detector takes no signatures"}';
    if (can.isEmpty) {
      return m.toast(targets.isEmpty ? 'no node online with a Detector to add it to' : 'not added. ${why(cannot)}');
    }
    final tally = InstallTally();
    final done = <String, List<Map<String, dynamic>>>{};
    for (final (id, f) in can) {
      final fresh = await FilterUndo.I.newOn([id], [f]);
      if (fresh[id] == null) {
        tally.add(id, null); // on it already
        continue;
      }
      final err = await addFiltersOn(id, [f]);
      tally.add(id, err);
      if (err == null) done[id] = fresh[id]!;
    }
    final said = [
      tally.report(can.length, what: what),
      if (cannot.isNotEmpty) 'Not on ${why(cannot)}',
    ].join('. ');
    done.isEmpty ? m.toast(said) : FilterUndo.I.record(done, said);
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final d = widget.d;
    final can = d.kind == 'ble' || d.isWifi;
    return ListenableBuilder(
      listenable: m,
      builder: (_, _) {
        final al = m.aliasOf(d.mac);
        final ns = m.nodes.values.toList()..sort((a, b) => a.label.toLowerCase().compareTo(b.label.toLowerCase()));
        if (node != 'all' && !m.nodes.containsKey(node)) node = 'all';
        return Group(
          children: [
            Tile(
              icon: Ph.pencilSimple,
              color: al.isEmpty ? C.muted : C.accent,
              title: al.isEmpty ? 'Name it' : al,
              titleColor: al.isEmpty ? C.soft : null,
              subtitle: Text(al.isEmpty ? 'a name every screen shows for it' : 'its name: tap to change', style: T.meta),
              onTap: _name,
            ),
            Tile(
              icon: Ph.shareFat,
              color: C.accent,
              title: 'Export it',
              subtitle: Text('every sighting: WiGLE CSV, CSV log, JSON, KML, KMZ', style: T.meta),
              onTap: () => exportWdDeviceSheet(context, d),
            ),
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(
                    !can
                        ? 'THE DETECTORS CAN ONLY ALERT ON BLE AND WI-FI'
                        : d.kind == 'ble'
                        ? 'ALERT ON THIS DEVICE (BLE MAC)'
                        : "ALERT ON THIS MAKER'S APS (WI-FI OUI)",
                    style: T.silk,
                  ),
                  const SizedBox(height: 8),
                  Row(
                    children: [
                      PickChip<String>(
                        label: 'On',
                        icon: Ph.graph,
                        value: node,
                        lit: node != 'all',
                        items: [('all', 'All nodes'), for (final n in ns) (n.id, n.label)],
                        dots: (v) => v == 'all' ? null : C.hue(m.nodes[v]?.hue),
                        onChanged: (v) => setState(() => node = v),
                      ),
                      const SizedBox(width: 8),
                      Expanded(
                        child: Btn('Add as detection', icon: Ph.plusCircle, expand: true, onTap: can ? _add : null),
                      ),
                    ],
                  ),
                ],
              ),
            ),
          ],
        );
      },
    );
  }
}

/// Writes the WiGLE CSV (one wardrive, or all) and opens the share sheet with it; with [upload], sends it to
/// the user's WiGLE account after a confirm: only the sightings WiGLE has not had from this phone.
Future<void> exportWigle(BuildContext context, {String? session, bool upload = false}) async {
  final w = Wardrive.I;
  if (upload && !await w.hasWigle()) {
    if (!context.mounted) return;
    await wigleAccountSheet(context);
    if (!await w.hasWigle()) return;
  }
  final String path;
  try {
    path = await w.exportWigle(session: session, fresh: upload);
  } catch (e) {
    if (context.mounted) showToast(context, const SnackBar(content: Text("couldn't write the CSV")));
    return;
  }
  if (!context.mounted) return;
  if (!upload) {
    // the file sits in the app's private folder: hand it on through the share sheet
    // (Files, Drive, mail, WiGLE's own app) like the drone exports
    try {
      await shareFile(path, sub: 'Wardrive');
    } catch (_) {
      if (context.mounted) showToast(context, const SnackBar(content: Text("couldn't open the share sheet")));
    }
    return;
  }
  await exportWigleUpload(context, path, session: session);
}

/// Sends [path] (an upload's file, only what WiGLE has not had) after a confirm that says how
/// many sightings go and how many of [session]'s (or every wardrive's) WiGLE has already.
Future<void> exportWigleUpload(BuildContext context, String path, {String? session}) async {
  final w = Wardrive.I;
  if (!await w.hasWigle()) {
    if (!context.mounted) return;
    await wigleAccountSheet(context);
    if (!await w.hasWigle()) return;
  }
  final name = await w.wigleName();
  // how many sightings go up, and how many WiGLE has from before: none new is not sent
  final n = await Wardrive.wigleFileRows(path);
  final had = await w.wigleHas(session: session);
  if (!context.mounted) return;
  if (n == 0) {
    final why = had > 0 ? 'nothing new to upload: WiGLE has all $had already' : 'nothing to upload: no sighting in it has a fix and a signal level';
    showToast(context, SnackBar(content: Text(why)));
    return;
  }
  final says =
      '$n new sighting${n == 1 ? '' : 's'} (${path.split('/').last}) go${n == 1 ? 'es' : ''} to the WiGLE account "$name"'
      '${had > 0 ? '. WiGLE has $had from before; they are not sent again.' : '.'}';
  if (!await confirm(context, 'Upload to WiGLE?', says, yes: 'Upload', color: C.accent)) return;
  if (!context.mounted) return;
  showToast(context, const SnackBar(content: Text('uploading to WiGLE…')));
  final r = await w.uploadWigle(path);
  if (!context.mounted) return;
  await showDialog<void>(
    context: context,
    builder: (c) => AskBox(
      title: Text(r.ok ? 'Uploaded' : 'Upload failed'),
      content: Text(r.message, style: T.body),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(c),
          child: Text('OK', style: TextStyle(color: C.accent)),
        ),
      ],
    ),
  );
}

/// The user's own WiGLE API name and token, kept on the phone only.
Future<void> wigleAccountSheet(BuildContext context) async {
  final w = Wardrive.I;
  final name = TextEditingController(text: await w.wigleName());
  final token = TextEditingController();
  final has = await w.hasWigle();
  if (!context.mounted) return;
  await showSheet<void>(
    context: context,
    isScrollControlled: true,
    builder: (c) => SheetForm(
      bottom: 20,
      child: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text('WIGLE ACCOUNT', style: T.label),
          const SizedBox(height: 8),
          Text(
            'Your own API name and token, from wigle.net: Account, then API Token ("Encoded for use" is not needed). They stay on $thisMachine and are only sent to api.wigle.net.',
            style: T.meta.copyWith(fontSize: 13),
          ),
          const SizedBox(height: 14),
          TextField(
            controller: name,
            style: T.row,
            autocorrect: false,
            decoration: const InputDecoration(labelText: 'API name', hintText: 'AID…'),
          ),
          const SizedBox(height: 10),
          TextField(
            controller: token,
            style: T.row,
            obscureText: true,
            autocorrect: false,
            enableSuggestions: false,
            decoration: InputDecoration(labelText: 'API token', hintText: has ? 'saved (type to replace)' : ''),
          ),
          const SecretsNote(),
          const SizedBox(height: 16),
          Row(
            children: [
              if (has)
                Expanded(
                  child: Btn(
                    'Forget',
                    icon: Ph.trash,
                    color: C.red,
                    kind: BtnKind.ghost,
                    expand: true,
                    onTap: () async {
                      await w.setWigle('', '');
                      if (c.mounted) Navigator.pop(c);
                    },
                  ),
                ),
              if (has) const SizedBox(width: 10),
              Expanded(
                child: Btn(
                  'Save',
                  icon: Ph.check,
                  kind: BtnKind.filled,
                  expand: true,
                  onTap: () async {
                    if (name.text.trim().isEmpty || (token.text.trim().isEmpty && !has)) return;
                    if (token.text.trim().isNotEmpty) {
                      await w.setWigle(name.text, token.text);
                    } else {
                      await w.renameWigle(name.text);
                    }
                    if (c.mounted) Navigator.pop(c);
                  },
                ),
              ),
            ],
          ),
        ],
      ),
    ),
  );
}
