// DRONES: every Remote ID drone heard in the window (1H/4H/8H/24H/ALL or a span), live
// ones on top; a drone's page has its track, pilot, tag and past flights. Every drone shows
// who made it at once (rid_lookup.dart: the serial's maker code, then the FAA registry).
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart' hide Path;

import '../data/drone_links.dart';
import '../data/drone_log.dart' show DroneLog;
import '../data/dronescout.dart' show DroneScout;
import '../data/ds_ours.dart';
import '../data/model.dart';
import '../data/rid_facts.dart';
import '../data/rid_lookup.dart';
import '../data/street_address.dart';
import '../main.dart';
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'common.dart';
import 'det_menu.dart';
import 'drone_kit_view.dart';
import 'export_sheet.dart';
import 'fpv_view.dart';
import '../data/fpv.dart';
import '../data/rotor_mic.dart';
import 'rotor_mic_view.dart';
import 'feed_view.dart';
import 'heard_here.dart' show detLocLabel, heardLine, heardMarker, heardOf, seenAt, showDetectionCard;
import 'live_drones.dart' show TrackLayers, TrackPieces;
import 'map_layers.dart' show LabelLayer, MapKeep, perFrame;
import 'wd_flag.dart' show RedLabels, redLabelAvoid;
import 'map_view.dart';
import 'shown.dart';

class DronesView extends StatelessWidget {
  const DronesView({super.key});

  Future<void> _set(BuildContext context, DroneWindow w, {int? hours}) async {
    final a = App.I;
    a.m.droneWindow = w;
    if (hours != null) {
      a.s.droneHours = hours;
      a.s.save();
    }
    a.m.changed();
    await a.link.fetchDroneWindow();
  }

  Future<void> _span(BuildContext context) async {
    final now = timeNow();
    final r = await showDateRangePicker(
      context: context,
      firstDate: now.subtract(const Duration(days: 365)),
      lastDate: now,
      initialEntryMode: datesBy,
      initialDateRange: DateTimeRange(start: now.subtract(const Duration(days: 2)), end: now),
      builder: (c, w) => Theme(data: buildTheme(), child: w!),
    );
    if (r == null || !context.mounted) return;
    final end = DateTime(r.end.year, r.end.month, r.end.day, 23, 59, 59);
    await _set(context, DroneWindow.span(r.start.millisecondsSinceEpoch / 1000, end.millisecondsSinceEpoch / 1000));
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    return ShownBuilder(
      listenable: Listenable.merge([m, RidLookup.I, Fpv.I, RotorMic.I, droneKind]),
      builder: (context, _) {
        final w = m.droneWindow;
        // one feed: Remote ID drones and the FPV transmitters the Recon's receiver finds
        final kind = droneKind.value;
        final since = w.hours > 0 ? m.now - w.hours * 3600 : (w.hours == 0 ? w.since : 0.0);
        final fpv = kind == 'rid' || kind == 'rotor'
            ? <FpvDet>[]
            : [
                for (final d in Fpv.I.dets)
                  if (d.ts >= since && (w.hours != 0 || d.ts <= w.until)) d,
              ];
        final fpvLive = [
          for (final d in fpv)
            if (m.now - d.ts < droneLiveS) d,
        ];
        final list = kind == 'fpv' || kind == 'rotor' ? <Drone>[] : m.windowDrones;
        // the rotors this phone's microphone heard (Rotor mic): in Everything and their own
        final rot = kind == 'rid' || kind == 'fpv'
            ? <RotorDet>[]
            : [
                for (final d in RotorMic.I.dets)
                  if (d.end >= since && (w.hours != 0 || d.start <= w.until)) d,
              ];
        final rotLive = [
          for (final d in rot)
            if (RotorMic.I.isLive(d)) d,
        ];
        final live = list.where((d) => m.now - d.last < droneLiveS).toList();
        final past = list.where((d) => m.now - d.last >= droneLiveS).toList();
        for (final d in list) {
          RidLookup.I.ensure(d);
        }
        final car = CarSplit.of(context); // a car's low, wide screen: the figures and switches beside the list
        final kpis = _Kpis(all: list, live: live);
        final kinds = Seg<String>(
          items: const [('all', 'Everything'), ('rid', 'Remote ID'), ('fpv', '5.8 GHz FPV'), ('rotor', 'Rotor mic')],
          value: kind,
          onChanged: (v) => droneKind.value = v,
        );
        final window = ChipRow(
          children: [
            for (final h in [1, 4, 8, 24])
              Chip2(
                '$h h',
                on: w.hours == h,
                onTap: () => _set(context, DroneWindow.hours(h), hours: h),
              ),
            Chip2('All time', on: w.hours < 0, onTap: () => _set(context, const DroneWindow.all(), hours: 0)),
            Chip2(
              w.hours == 0 ? '${clock(w.since, date: true).split(' ').take(2).join(' ')} to ${clock(w.until, date: true).split(' ').take(2).join(' ')}' : 'Dates',
              icon: Ph.calendarBlank,
              on: w.hours == 0,
              onTap: () => _span(context),
            ),
            // every drone's logs, any period, as KML / GPX / GeoJSON / CSV
            Chip2('Export', icon: Ph.shareFat, on: false, onTap: () => exportDrones(context)),
          ],
        );
        final page = RefreshIndicator(
          color: C.accent,
          onRefresh: App.I.link.fetchDroneWindow,
          child: ListView(
            padding: const EdgeInsets.only(bottom: 20),
            children: [
              // our DroneScout bridges, each a line: on or not, heard by what
              const _DsOursLines(),
              if (!car) ...[kpis, window, Padding(padding: const EdgeInsets.fromLTRB(16, 0, 16, 4), child: kinds)],
              if (kind != 'rid' && kind != 'rotor' && Fpv.I.info != null) const _FpvReceiver(),
              // the rotor module on this phone's microphone: Listen, the level, the mark
              if (kind == 'rotor') const RotorMicPanel(),
              if (live.isNotEmpty || fpvLive.isNotEmpty || rotLive.isNotEmpty) ...[
                SectionHead('In the air now', trailing: Tag('${live.length + fpvLive.length + rotLive.length} live', color: C.hot)),
                for (final d in live) _DroneCard(d, live: true),
                if (fpvLive.isNotEmpty)
                  Panel(
                    padding: EdgeInsets.zero,
                    edge: C.orange,
                    child: Column(children: [for (final d in fpvLive) FpvDetRow(d)]),
                  ),
                if (rotLive.isNotEmpty)
                  Panel(
                    padding: EdgeInsets.zero,
                    edge: C.hot,
                    child: Column(children: [for (final d in rotLive) RotorDetRow(d)]),
                  ),
              ],
              if (list.isEmpty && fpv.isEmpty && rot.isEmpty)
                linkEmpty(
                  context,
                  'Nothing in the air',
                  switch (kind) {
                    'fpv' => 'No FPV transmitter was found in this window.',
                    'rotor' => RotorMic.I.listening ? 'The Recon heard no rotor in this window.' : "Switch on Listen: the Recon's microphone listens for rotors.",
                    _ => 'No drone was heard in this window.',
                  },
                  icon: Ph.drone,
                )
              else ...[
                SectionHead('Heard in this window', trailing: Text('${past.length + fpv.length - fpvLive.length + rot.length - rotLive.length}', style: T.code)),
                for (final d in past) _DroneCard(d, live: false),
                if (fpv.length > fpvLive.length)
                  Panel(
                    padding: EdgeInsets.zero,
                    child: Column(
                      children: [
                        for (final (k, d) in [
                          for (final d in fpv)
                            if (m.now - d.ts >= droneLiveS) d,
                        ].indexed) ...[if (k > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine), FpvDetRow(d)],
                      ],
                    ),
                  ),
                if (rot.length > rotLive.length)
                  Panel(
                    padding: EdgeInsets.zero,
                    child: Column(
                      children: [
                        for (final (k, d) in [
                          for (final d in rot)
                            if (!RotorMic.I.isLive(d)) d,
                        ].indexed) ...[if (k > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine), RotorDetRow(d)],
                      ],
                    ),
                  ),
              ],
            ],
          ),
        );
        return car ? CarSplit(side: [kinds, kpis, window], child: page) : page;
      },
    );
  }
}

/// Which kinds the Drones feed shows: all, Remote ID, FPV, or the rotors this phone heard.
final droneKind = ValueNotifier<String>('all');

/// Our DroneScout bridges (ds_ours.dart, called ours from a bridge's page), each a line at the top
/// of the tab: ON while heard in the last minute, by which node or this phone and how long ago;
/// else when it was last heard. Nothing while none is ours. A tap opens its page.
class _DsOursLines extends StatefulWidget {
  const _DsOursLines();
  @override
  State<_DsOursLines> createState() => _DsOursLinesState();
}

class _DsOursLinesState extends State<_DsOursLines> {
  Timer? _tick;

  @override
  void initState() {
    super.initState();
    // ON goes quiet with no news coming in: read again every few seconds
    _tick = Timer.periodic(const Duration(seconds: 5), (_) {
      if (mounted && App.I.s.dsOurs.isNotEmpty) setState(() {});
    });
  }

  @override
  void dispose() {
    _tick?.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([App.I.m, DroneScout.I]),
    builder: (context, _) {
      final m = App.I.m;
      final ours = App.I.s.dsOurs.toList()..sort();
      if (ours.isEmpty) return const SizedBox.shrink();
      return Column(children: [for (final mac in ours) _line(context, m, mac)]);
    },
  );

  Widget _line(BuildContext context, Model m, String mac) {
    final h = dsLastHeard(m, mac);
    final on = h != null && m.now - h.at < dsOnS;
    final alias = m.aliasOf(mac);
    final a = h == null ? '' : ago(h.at);
    final state = h == null
        ? 'not heard yet'
        : (on ? 'ON  ·  heard by ${h.by} ${a == 'now' ? 'just now' : '$a ago'}' : 'OFF  ·  last heard ${seenAt(h.at)} by ${h.by}');
    return Panel(
      key: ValueKey('dsOurs:$mac'),
      margin: const EdgeInsets.fromLTRB(16, 8, 16, 0),
      padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 10),
      edge: on ? C.green : null,
      onTap: () => openDevice(context, mac),
      child: Row(
        children: [
          Dot(on ? C.green : C.muted, size: 7),
          const SizedBox(width: 9),
          // one text that wraps, never cut short
          Expanded(
            child: Text.rich(
              TextSpan(
                children: [
                  TextSpan(text: alias.isEmpty ? 'DRONESCOUT' : 'DRONESCOUT  ·  ${alias.toUpperCase()}', style: T.silk),
                  TextSpan(text: '   $state', style: T.meta.copyWith(fontSize: 12.5, color: on ? C.green : C.muted)),
                ],
              ),
            ),
          ),
          const SizedBox(width: 6),
          const Icon(Ph.caretRight, size: 16, color: C.silkMark),
        ],
      ),
    );
  }
}

/// The receiver itself: a live thumbnail, where it is tuned, and the way to its screen.
class _FpvReceiver extends StatelessWidget {
  const _FpvReceiver();
  @override
  Widget build(BuildContext context) {
    final i = Fpv.I.info!;
    return Panel(
      edge: i.video ? C.green : null,
      padding: const EdgeInsets.all(10),
      onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const FpvView())),
      child: Row(
        children: [
          const FpvThumb(),
          const SizedBox(width: 12),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text('FPV RECEIVER', style: T.silk),
                const SizedBox(height: 4),
                Text('${i.channelName}  ${i.mhz} MHz', style: T.row),
                const SizedBox(height: 2),
                Text(
                  i.video ? 'Video, ${(i.level * 100).round()}% signal' : (i.scanning ? 'Scanning' : 'No signal'),
                  style: T.meta.copyWith(color: i.video ? C.green : C.muted),
                ),
              ],
            ),
          ),
          const Icon(Ph.caretRight, size: 16, color: C.silkMark),
        ],
      ),
    );
  }
}

class _DroneCard extends StatelessWidget {
  const _DroneCard(this.d, {required this.live});
  final Drone d;
  final bool live;
  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final h = d.hagl ?? d.alt;
    final who = RidLookup.I.describe(d);
    final what = [if (who.known) who.text, if (d.ua.isNotEmpty) d.ua].join(' · ');
    return Panel(
      edge: live ? C.hot : null,
      padding: const EdgeInsets.fromLTRB(14, 12, 14, 12),
      onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => DroneDetail(mac: d.mac))),
      // a long press (a right click on a desktop): delete the drone, its log and flights (det_menu.dart)
      onLongPress: () => deviceDetMenu(context, d.mac, title: d.label, drone: true),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              IconTile(Ph.drone, droneColor(d, live: live), art: 'assets/art/marker-mavic.png'),
              const SizedBox(width: 12),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    // the name, and the stance beside it (never over the lines below)
                    Row(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Expanded(child: Text(d.label, style: T.row)),
                        if (d.tag.isNotEmpty && d.tag != 'unknown') ...[const SizedBox(width: 8), Tag(_cap(d.tag), color: C.droneTag(d.tag))],
                      ],
                    ),
                    if (what.isNotEmpty) ...[
                      const SizedBox(height: 4),
                      // maker and type in full, wrapping; the FAA mark follows on whatever line has room
                      Wrap(
                        spacing: 6,
                        runSpacing: 4,
                        crossAxisAlignment: WrapCrossAlignment.center,
                        children: [
                          Text(what, style: T.meta),
                          if (who.known) SourceMark(who.source),
                        ],
                      ),
                    ],
                  ],
                ),
              ),
            ],
          ),
          const SizedBox(height: 12),
          Row(
            children: [
              // compact: five of these share a 360 dp card; the full time is on the detail page
              _stat('Last', shortAge(d.last), live ? C.green : C.soft),
              if (h != null) _stat(d.hagl != null ? (d.raw['href'] == 1 ? 'AGL' : 'Height') : 'GPS alt', '${h.round()}m', C.text),
              if (d.spd != null) _stat('Speed', '${d.spd!.toStringAsFixed(d.spd! < 10 ? 1 : 0)}m/s', C.text),
              if (d.pilotDist != null) _stat('Pilot', d.pilotDist! >= 10000 ? '${(d.pilotDist! / 1000).round()}km' : '${d.pilotDist}m', C.orange),
              if (d.rssi != null) _stat('Signal', '${d.rssi}', C.rssi(d.rssi)),
            ],
          ),
          if (d.closest.isNotEmpty) ...[
            const SizedBox(height: 8),
            Row(
              children: [
                Dot(C.hue(m.nodes[d.closest]?.hue), size: 6),
                const SizedBox(width: 6),
                Flexible(child: Text('Closest node: ${m.nodeName(d.closest)}', style: T.meta)),
              ],
            ),
          ],
        ],
      ),
    );
  }

  Widget _stat(String k, String v, Color c) => Expanded(
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(k, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.meta.copyWith(fontSize: 11.5)),
        const SizedBox(height: 2),
        FittedBox(
          fit: BoxFit.scaleDown,
          alignment: Alignment.centerLeft,
          child: Text(
            v,
            maxLines: 1,
            style: T.code.copyWith(color: c, fontSize: 13, fontWeight: FontWeight.w600),
          ),
        ),
      ],
    ),
  );
}

/// A compact age for tight cells: now, 12s, 5m, 3h, 2d, 6w.
String shortAge(double ts, [double? now]) {
  if (ts <= 0) return '-';
  final s = ((now ?? App.I.m.now) - ts).round();
  if (s < 5) return 'now';
  if (s < 60) return '${s}s';
  if (s < 3600) return '${s ~/ 60}m';
  if (s < 86400) return '${s ~/ 3600}h';
  if (s < 86400 * 14) return '${s ~/ 86400}d';
  return '${s ~/ (86400 * 7)}w';
}

String _cap(String s) => s.isEmpty ? s : s[0].toUpperCase() + s.substring(1);

/// A map's centre and zoom with [a] and [b] both in view, about 180 px apart (a small map's
/// height is 260): the middle of the two, as close as that allows, never closer than 17.
(LatLng, double) fitTwo(LatLng a, LatLng b) {
  final mid = LatLng((a.latitude + b.latitude) / 2, (a.longitude + b.longitude) / 2);
  final m = const Distance().as(LengthUnit.Meter, a, b);
  if (m < 20) return (mid, 17);
  final z = math.log(156543.03392 * math.cos(mid.latitude * math.pi / 180) / (m / 180)) / math.ln2;
  return (mid, z.clamp(3.0, 17.0).toDouble());
}

class DroneDetail extends StatefulWidget {
  const DroneDetail({super.key, required this.mac});
  final String mac;
  @override
  State<DroneDetail> createState() => _DroneDetailState();
}

class _DroneDetailState extends State<DroneDetail> {
  /// The drone's own map: the drone (or the flight picked), its pilot, its detection location and
  /// the nodes, opened on the drone and where it was heard from. Every name in the one look every
  /// name has, beside its mark, clear of the map's marks and lines and of one another.
  Widget _pageMap(Drone d, LatLng centre, ({LatLng at, double ts, LatLng? drone})? hd, Flight? f, bool live) {
    void card() => showDetectionCard(context, mac: d.mac, at: hd!.at, ts: hd.ts, drone: hd.drone);
    // its tracks drawn as the live map draws them: a fix on the end works out only the last piece
    final tracks = f == null ? TrackPieces.of(d, live: live) : null;
    final lines = [
      if (hd != null && d.hasPos) heardLine(hd.at, LatLng(d.lat!, d.lon!)), // to its marker
      if (f != null && f.ptrack.length > 1)
        Polyline(points: [for (final p in f.ptrack) LatLng(p[0], p[1])], color: C.orange, strokeWidth: 2.5, pattern: StrokePattern.dashed(segments: const [6, 5])),
      if (f != null && f.track.length > 1) Polyline(points: [for (final p in f.track) LatLng(p[0], p[1])], color: C.teal, strokeWidth: 3.5),
    ];
    final marks = f == null
        ? [...droneMarkers(d), if (hd != null) heardMarker(hd.at, onTap: card)]
        : [if (f.pilot != null) Marker(point: LatLng(f.pilot![0], f.pilot![1]), child: const PilotPin())];
    // (and its cones: coneKeeps)
    final keep = MapKeep(marks: [...nodeBadgeMarkers(), ...marks], lines: [...?tracks?.lines, ...lines], more: f == null ? coneKeeps(d) : const []);
    // its one box, as on every map; then the nodes' names, then the drone's and its pilot's
    final boxes = [if (hd != null) detLocLabel(hd.at, d.label, d.hasPos ? LatLng(d.lat!, d.lon!) : null, card)];
    final boxesAt = perFrame((cam, ts) => redLabelAvoid(cam, ts, boxes, keep: keep));
    final nodesAt = perFrame((cam, ts) {
      final b = boxesAt(cam, ts);
      return [...b, ...nodeMarkerRects(cam, ts, keep: keep, avoid: b)];
    });

    return MiniMap(
      // with its detection location: opened on both, the drone and where it was heard from
      center: hd == null ? centre : fitTwo(centre, hd.at).$1,
      zoom: hd == null ? 16 : fitTwo(centre, hd.at).$2,
      layers: [
        if (tracks != null) TrackLayers([(d.mac, tracks)]),
        lineLayer(lines),
        nodeMarkers(keep: keep, avoidOf: boxesAt),
        MarkerLayer(rotate: true, markers: marks),
        if (boxes.isNotEmpty) RedLabels(boxes, keep: keep),
        if (f == null) LabelLayer(labels: droneMarkNames(d), keep: keep, avoidOf: nodesAt),
      ],
    );
  }

  List<Flight>? flights;
  int? shown; // flight drawn on the map
  Drone? logged; // from the phone's drone log: a drone heard before the drones window

  @override
  void initState() {
    super.initState();
    logged = loggedDrone(widget.mac);
    App.I.link.flights(widget.mac).then((f) {
      if (mounted) setState(() => flights = f);
    });
  }

  /// The window's drone, else the logged one (with a name, tag or note given here on top:
  /// such an edit puts only those in the window's table). By any of its addresses: a page
  /// opened on one of its other radios is the drone's (drone_links.dart).
  Drone? _drone() {
    final d = App.I.m.droneOf(widget.mac);
    final l = logged;
    if (l == null || (d != null && d.last > 0)) return d;
    return d == null ? l : Drone({...l.raw, ...d.raw});
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    return ReconPage(
      title: 'Drone',
      actions: const [],

      body: ListenableBuilder(
        listenable: Listenable.merge([m, RidLookup.I, followDrone]),
        builder: (context, _) {
          final d = _drone();
          if (d == null) return const Empty('Not in this window', body: 'Widen the time window on the Drones tab to see it.', icon: Ph.drone);
          // the map draws what the window holds: a drone from the log has no place on it
          final onMap = (m.droneOf(widget.mac)?.last ?? 0) > 0;
          RidLookup.I.ensure(d);
          final live = m.now - d.last < droneLiveS;
          final who = RidLookup.I.describe(d);
          final faa = RidLookup.I.state(d);
          final following = followDrone.value == d.mac;
          final f = shown == null || flights == null || shown! >= flights!.length ? null : flights![shown!];
          // where the phone's own board first heard this flight from: its detection location
          final hd = f == null ? heardOf(m, d) : null;
          final centre = d.hasPos ? LatLng(d.lat!, d.lon!) : (d.hasPilot ? LatLng(d.plat!, d.plon!) : fleetCenter());
          final label = Row(
            children: [
              IconTile(Ph.drone, droneColor(d, live: live), size: 48, art: 'assets/art/marker-mavic.png'),
              const SizedBox(width: 14),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(d.label, style: T.title),
                    const SizedBox(height: 3),
                    Text(live ? 'In the air now' : 'Last heard ${clock(d.last, date: true)}', style: T.meta.copyWith(color: live ? C.hot : C.muted)),
                    if (who.known) ...[
                      const SizedBox(height: 3),
                      Wrap(
                        spacing: 6,
                        runSpacing: 4,
                        crossAxisAlignment: WrapCrossAlignment.center,
                        children: [
                          Text(who.text, style: T.meta.copyWith(color: C.soft)),
                          SourceMark(who.source),
                        ],
                      ),
                    ],
                  ],
                ),
              ),
            ],
          );
          final tags = Seg<String>(
            items: [for (final t in m.droneTags) (t, _cap(t))],
            value: d.tag,
            color: C.droneTag(d.tag),
            onChanged: (t) => App.I.link.droneMeta(d.mac, {'tag': t}),
          );
          final rename = Btn(
            'Rename',
            icon: Ph.pencilSimple,
            expand: true,
            onTap: () async {
              final v = await askText(context, 'Name this drone', d.alias);
              if (v != null) App.I.link.droneMeta(d.mac, {'alias': v});
            },
          );
          final notes = Btn(
            'Notes',
            icon: Ph.notePencil,
            color: C.violet,
            expand: true,
            onTap: () async {
              final v = await askText(context, 'Notes', d.notes, maxLines: 4);
              if (v != null) App.I.link.droneMeta(d.mac, {'notes': v});
            },
          );
          // (a car's narrow column: one under the other, their words whole)
          final names = CarSplit.of(context)
              ? Column(crossAxisAlignment: CrossAxisAlignment.stretch, children: [rename, const SizedBox(height: 7), notes])
              : Row(
                  children: [
                    Expanded(child: rename),
                    const SizedBox(width: 8),
                    Expanded(child: notes),
                  ],
                );
          final acts = ActionStrip([
            (
              'Show on map',
              Ph.mapPin,
              C.accent,
              onMap && (d.hasPos || d.hasPilot)
                  ? () {
                      showDrone.value = null;
                      showDrone.value = d.mac;
                      Navigator.of(context).popUntil((r) => r.isFirst);
                    }
                  : null,
            ),
            (
              following ? 'Following' : 'Follow',
              following ? PhF.gpsFix : Ph.gpsFix,
              C.hot,
              following
                  ? () => followDrone.value = null
                  : (onMap && d.hasPos
                        ? () {
                            followDrone.value = d.mac;
                            Navigator.of(context).popUntil((r) => r.isFirst);
                          }
                        : null),
            ),
            (
              faa == FaaState.pending ? 'Looking up' : 'FAA lookup',
              Ph.magnifyingGlass,
              C.green,
              d.serial.trim().isEmpty || faa == FaaState.pending
                  ? null
                  : () async {
                      final e = await RidLookup.I.lookup(d, force: true);
                      if (e == null) return;
                      m.toast(
                        !e.ok
                            ? 'FAA lookup failed: no answer'
                            : e.items.isEmpty
                            ? 'no FAA record for ${d.serial}'
                            : 'FAA: ${RidLookup.I.describe(d).text}',
                      );
                    },
            ),
          ]);
          Widget map(double height) => Panel(
            padding: EdgeInsets.zero,
            margin: const EdgeInsets.fromLTRB(16, 8, 16, 4),
            child: SizedBox(
              height: height,
              child: _pageMap(d, centre!, hd, f, live),
            ),
          );
          final more = [
            Group(
              title: 'Who made it',
              children: [
                KV('Maker', who.known ? '${who.text}  ·  ${who.source.toUpperCase()}' : '-', color: who.known ? sourceColor(who.source) : C.muted),
                if (who.idt.isNotEmpty) KV('ID type', who.idt),
                if (who.code.isNotEmpty) KV('Maker code', _codeText(d.serial), monoValue: true),
                KV('FAA record', _faaText(faa, who, d), color: faa == FaaState.found ? C.green : (faa == FaaState.failed ? C.red : C.muted)),
              ],
            ),
            Group(
              title: live ? 'In the air' : 'Last report',
              children: [
                KV('Last heard', '${clock(d.last, date: true)}  (${agoText(d.last)})', color: live ? C.green : C.text),
                KV('First heard', clock(d.first, date: true)),
                // everything its Remote ID said (rid_facts.dart): only what was sent
                for (final (k, v) in droneFacts(d, m))
                  if (k != 'ID type') ...[
                    KV(
                      k,
                      v,
                      monoValue: const {'Remote ID', 'Second ID', 'Operator', 'Position', 'Pilot at', 'MAC', 'Also as'}.contains(k),
                      color: switch (k) {
                        'Remote ID' => C.teal,
                        'Pilot at' || 'Pilot' => C.orange,
                        'Radio maker' => C.amber,
                        'Signal' => C.rssi(d.rssi),
                        _ => C.text,
                      },
                    ),
                    if (k == 'Position' && d.hasPos) AddressRow(d, pilot: false),
                    if (k == 'Pilot at' && d.hasPilot) AddressRow(d, pilot: true),
                  ],
                KV('Reports', '${d.reports}'),
                if (d.notes.isNotEmpty) KV('Notes', d.notes),
              ],
            ),
            // the same drone on its other radios: each address's own page (its detections)
            if (d.links.isNotEmpty)
              Group(
                title: 'Also heard as',
                children: [
                  for (final (lm, ls) in d.links)
                    InkWell(
                      onTap: () => openDevicePage(context, lm),
                      child: Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
                        child: Row(
                          children: [
                            Icon(ls == 'ble' ? Ph.bluetooth : Ph.wifiHigh, color: ls == 'ble' ? C.bt : C.teal, size: 18),
                            const SizedBox(width: 12),
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  Text(lm, style: T.code.copyWith(fontSize: 13.5, color: C.text)),
                                  const SizedBox(height: 2),
                                  Text(radioName(ls).isEmpty ? 'the same ID' : '${radioName(ls)}, the same ID', style: T.meta),
                                ],
                              ),
                            ),
                            const Icon(Ph.caretRight, size: 14, color: C.silkMark),
                          ],
                        ),
                      ),
                    ),
                ],
              ),
            DroneKitSection(drone: d),
            SectionHead(
              'Past flights',
              trailing: HeadKey(
                onTap: () => exportDrones(context, mac: d.mac, title: d.label),
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Icon(Ph.shareFat, size: 13, color: C.accent),
                    const SizedBox(width: 5),
                    Text('EXPORT LOGS', style: T.silk.copyWith(color: C.accent)),
                  ],
                ),
              ),
            ),
            if (flights == null)
              const Padding(
                padding: EdgeInsets.all(20),
                child: Center(child: CircularProgressIndicator()),
              )
            else if (flights!.isEmpty)
              const Empty('No stored flights', icon: Ph.path)
            else
              for (final (i, fl) in flights!.indexed)
                Panel(
                  edge: shown == i ? C.accent : null,
                  onTap: () => setState(() => shown = shown == i ? null : i),
                  padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 12),
                  child: Row(
                    children: [
                      Icon(shown == i ? PhF.path : Ph.path, color: shown == i ? C.accent : C.muted, size: 20),
                      const SizedBox(width: 12),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text('${clock(fl.start, date: true)}  ·  ${dur(fl.end - fl.start)}', style: T.row.copyWith(fontSize: 14)),
                            const SizedBox(height: 3),
                            Text(
                              [
                                if (fl.maxH != null) 'max ${fl.maxH!.round()} m ${fl.agl ? 'high' : 'GPS alt'}',
                                if (fl.maxSpd != null) '${fl.maxSpd!.toStringAsFixed(1)} m/s',
                                if (fl.dist != null) '${fl.dist} m flown',
                                if (fl.pilotMax != null) 'pilot to ${fl.pilotMax} m',
                              ].join(' · '),
                              style: T.meta,
                            ),
                          ],
                        ),
                      ),
                      Text(shown == i ? 'On map' : '${fl.reports}', style: T.code.copyWith(color: shown == i ? C.accent : C.muted)),
                      // this flight's log, every report, as a file
                      IconButton(
                        visualDensity: VisualDensity.compact,
                        icon: Icon(Ph.shareFat, size: 18, color: C.accent),
                        onPressed: () => exportDrones(
                          context,
                          mac: d.mac,
                          title: '${d.label}_flight_${DateTime.fromMillisecondsSinceEpoch((fl.start * 1000).round()).toIso8601String().substring(0, 16).replaceAll(':', '')}',
                          from: fl.start - 1,
                          to: fl.end + 1,
                        ),
                      ),
                    ],
                  ),
                ),
          ];
          // a car's low, wide screen: what it is and what can be done with it beside its map, which
          // leaves the first of the rest in sight
          if (CarSplit.of(context)) {
            return CarSplit(
              side: [label, tags, acts, names],
              child: ListView(
                padding: const EdgeInsets.only(bottom: 16),
                children: [if (centre != null) map(math.max(200, MediaQuery.sizeOf(context).height * 0.6)), ...more],
              ),
            );
          }
          return ListView(
            padding: const EdgeInsets.only(bottom: 30),
            children: [
              Padding(padding: const EdgeInsets.fromLTRB(20, 4, 20, 4), child: label),
              Padding(padding: const EdgeInsets.fromLTRB(16, 12, 16, 0), child: tags),
              Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 6), child: names),
              Padding(padding: const EdgeInsets.fromLTRB(16, 2, 16, 6), child: acts),
              if (centre != null) map(260),
              ...more,
            ],
          );
        },
      ),
    );
  }
}

String _codeText(String serial) {
  final p = RidSerial.parse(serial);
  if (p == null) return '-';
  final mk = p.maker;
  final len = p.declaredLen == null
      ? 'length char ${p.lengthChar} unreadable'
      : (p.lengthOk ? '${p.declaredLen} chars' : 'says ${p.declaredLen} chars, has ${p.body.length}');
  return '${p.code} = ${mk ?? 'not in the table'}  ·  $len';
}

String _faaText(FaaState s, RidInfo who, Drone d) => switch (s) {
  FaaState.pending => 'looking up',
  FaaState.found => [who.source == RidSource.faa ? who.text : 'on record', if (who.faaStatus.isNotEmpty) '(${who.faaStatus})'].join(' '),
  FaaState.missing => 'no record for this serial',
  FaaState.failed => 'no answer, tries again in an hour',
  FaaState.none =>
    d.serial.trim().isEmpty
        ? 'no serial broadcast yet'
        : !faaIndexable(d)
        ? 'not a serial the FAA indexes'
        : (RidLookup.I.faaLookup ? 'not looked up yet' : 'automatic lookup is off'),
};

Color sourceColor(String source) => switch (source) {
  RidSource.faa => C.green,
  RidSource.serial => C.teal,
  RidSource.vendor => C.amber,
  _ => C.muted,
};

/// Where a maker came from, as a small printed tag: FAA / SERIAL CODE / RADIO VENDOR.
class SourceMark extends StatelessWidget {
  const SourceMark(this.source, {super.key});
  final String source;
  @override
  Widget build(BuildContext context) {
    if (source.isEmpty) return const SizedBox.shrink();
    final c = sourceColor(source);
    return Container(
      padding: const EdgeInsets.symmetric(horizontal: 5, vertical: 1.5),
      decoration: BoxDecoration(
        borderRadius: BorderRadius.circular(2),
        border: Border.all(color: c.withValues(alpha: 0.5)),
      ),
      child: Text(source.toUpperCase(), style: T.silk.copyWith(fontSize: 9, letterSpacing: 0.8, color: c)),
    );
  }
}

/// A street address: under PILOT AT where the pilot stands ([pilot]), under POSITION the spot
/// under the drone. LOOK UP ADDRESS asks OpenStreetMap for it (street_address.dart: on the tap
/// only, that one position only); the answer shows in its place with OpenStreetMap's mark and
/// goes in the drone log with the report it belongs to (DroneLog.addAddressed). Moved on since:
/// the address it had, as where it was then, and LOOK UP AGAIN. [compact]: the map card's rows
/// (their narrower label column, less air) rather than a detail page's KV.
class AddressRow extends StatelessWidget {
  const AddressRow(this.d, {super.key, required this.pilot, this.compact = false});
  final Drone d;
  final bool pilot, compact;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: StreetAddress.I,
    builder: (context, _) {
      final lat = pilot ? d.plat! : d.lat!, lon = pilot ? d.plon! : d.lon!;
      final key = '${d.mac}/${pilot ? 'pilot' : 'drone'}';
      final a = StreetAddress.I.of(lat, lon), was = StreetAddress.I.lastOf(key);
      Future<void> ask() async {
        final asked = Drone(Map<String, dynamic>.of(d.raw)); // the report the address is for
        final got = await StreetAddress.I.lookup(lat, lon, key: key);
        if (got.state == AddrState.found) DroneLog.I.addAddressed(asked);
      }

      final text = compact ? T.meta.copyWith(color: C.text) : const TextStyle(fontFamily: sans, color: C.text, fontSize: 14, height: 1.4);
      Widget found(String t) => Wrap(
        spacing: 6,
        runSpacing: 4,
        crossAxisAlignment: WrapCrossAlignment.center,
        children: [SelectableText(t, style: text), const SourceMark('© OpenStreetMap')],
      );
      final Widget value = switch (a.state) {
        AddrState.found => found(a.text),
        AddrState.pending => Text('Looking up the address', style: T.meta),
        AddrState.missing => Text('No street address on the map here', style: T.meta),
        AddrState.failed => Wrap(
          spacing: 8,
          runSpacing: 6,
          crossAxisAlignment: WrapCrossAlignment.center,
          children: [
            Text('No answer: offline?', style: T.meta.copyWith(color: C.red)),
            Btn('Try again', icon: Ph.arrowClockwise, color: C.orange, onTap: ask),
          ],
        ),
        // moved on from the spot it had: that address, as where it was then
        AddrState.none when was != null && was.state == AddrState.found => Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            found(was.text),
            const SizedBox(height: 2),
            Text(
              '${pilot ? 'Where the pilot was' : 'Under the drone'} at ${clock(was.at!.millisecondsSinceEpoch / 1000)}; moved since',
              style: T.meta,
            ),
            const SizedBox(height: 6),
            Btn('Look up again', icon: Ph.arrowClockwise, color: C.orange, onTap: ask),
          ],
        ),
        AddrState.none => Align(
          alignment: Alignment.centerLeft,
          child: Btn('Look up address', icon: Ph.magnifyingGlass, color: C.orange, onTap: ask),
        ),
      };
      final label = pilot ? 'PILOT ADDRESS' : 'DRONE ADDRESS';
      return Padding(
        padding: compact ? const EdgeInsets.symmetric(horizontal: 16, vertical: 3) : const EdgeInsets.symmetric(horizontal: 16, vertical: 11),
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            SizedBox(
              width: compact ? 108 : 124,
              child: Padding(
                padding: EdgeInsets.only(top: compact ? 0 : 2),
                child: Row(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    if (!compact) ...[Icon(Ph.house, size: 13, color: C.silk), const SizedBox(width: 6)],
                    Flexible(child: Text(label, style: T.silk)),
                  ],
                ),
              ),
            ),
            Expanded(child: value),
          ],
        ),
      );
    },
  );
}

/// The drones window's readouts, as the web dashboard's: live, airborne, pilots located,
/// highest AGL, in window.
class _Kpis extends StatelessWidget {
  const _Kpis({required this.all, required this.live});
  final List<Drone> all, live;
  @override
  Widget build(BuildContext context) {
    final airborne = live.where((d) => d.status == 'Airborne').length;
    final pilots = live.where((d) => d.hasPilot).length;
    double hi = -1;
    for (final d in live) {
      if (d.hagl != null) hi = math.max(hi, d.hagl!);
    }
    return ReadoutStrip([
      ('Live', '${live.length}', live.isNotEmpty ? C.hot : C.text),
      ('Airborne', '$airborne', airborne > 0 ? C.hot : C.text),
      ('Pilots', '$pilots', pilots > 0 ? C.orange : C.text),
      ('Top height', hi >= 0 ? '${hi.round()}m' : '-', C.text),
      ('In window', '${all.length}', C.text),
    ], margin: const EdgeInsets.fromLTRB(16, 4, 16, 4));
  }
}

