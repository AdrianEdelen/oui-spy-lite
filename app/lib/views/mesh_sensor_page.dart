// One mesh sensor's page (mesh_sensors.dart), from its card in Sensors > MESH or any of the people
// it caught (a sensed detection's page is this one, common.dart openDevice). What a radar sees now,
// big: someone there or nobody and since when, their heart rate and breathing with the last ten
// minutes of each, how far, how many and where each one is in its cone (or, by the tab over it, its
// motion tracker, with its sound), the room's light; where it
// stands on the map and which way it faces; the people it caught (one MAC for them all, 02:53:4E
// and its node's id), their alerts, export and clear; and the kit and its node.
//
// A person has no radio of their own: nothing here hunts, finds, watches or calibrates them. They
// are where the radar puts them.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart' show LatLng;

import '../data/det_kinds.dart' show isSensed;
import '../data/export.dart' show clearDetections;
import '../data/mesh_sensors.dart';
import '../data/model.dart';
import '../main.dart';
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'common.dart';
import 'export_sheet.dart' show exportDetectedDevice;
import 'fleet_view.dart' show NodeDetail;
import 'map_layers.dart' show compassOf;
import 'map_view.dart' show MiniMap, nodeMarkers;
import 'place_node_page.dart' show placeNode;
import 'mesh_sensors_view.dart' show SenseConeLive, SenseConeView, SenseMoving, SensePresence, SenseTile, senseAgo;
import 'sense_cone.dart';
import 'sense_max.dart';
import 'shown.dart';
import '../data/desk.dart' show thisMachine;

/// [node]'s page: a mesh sensor node's id (six hex digits).
void openMeshSensor(BuildContext context, String node) =>
    Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => MeshSensorPage(node: node.toUpperCase())));

/// The MAC a sensor's people are caught under (firmware sense_mac).
String senseMacOf(String node) {
  final u = node.toUpperCase();
  return '02:53:4E:${u.substring(0, 2)}:${u.substring(2, 4)}:${u.substring(4, 6)}';
}

class MeshSensorPage extends StatelessWidget {
  const MeshSensorPage({super.key, required this.node});
  final String node;

  @override
  Widget build(BuildContext context) => ReconPage(
    maxWidth: deskPageW,
    title: 'MESH SENSOR',
    body: ShownBuilder(
      listenable: App.I.m,
      builder: (context, _) {
        final m = App.I.m;
        final now = m.now;
        final s = m.sensors[node];
        final n = m.nodes[node];
        final mac = senseMacOf(node);
        final live = s != null && s.live(now);
        final radar = s == null || s.radar; // a node not heard yet is the kit it says it is: a radar
        final dets = [
          for (final d in m.dets)
            if (isSensed(d.type) && d.mac.toUpperCase() == mac) d,
        ];
        final muted = m.muted.contains(mac);
        final head = _Head(node: node, s: s, live: live, muted: muted, now: now);
        final there = s != null && radar ? SensePresence(s, now: now, big: true) : null;
        final placed = _Placed(node: node, s: s, n: n, now: now);
        final caught = _Caught(node: node, mac: mac, dets: dets, muted: muted, now: now);
        // a car's low, wide screen: what it is, who is there and the keys beside its readings
        final car = CarSplit.of(context);
        final list = ListView(
          padding: car ? const EdgeInsets.fromLTRB(0, 8, 0, 16) : const EdgeInsets.only(bottom: 30),
          children: [
            if (!car) head,
            if (s == null)
              const Panel(
                margin: EdgeInsets.fromLTRB(16, 16, 16, 4),
                child: Text('Not heard since the app started. Its readings show here the moment any board on the fleet hears it.', style: T.body),
              )
            else if (radar) ...[
              if (!car) Padding(padding: const EdgeInsets.only(top: 12), child: there),
              _Vitals(s, now: now),
              _Tiles([
                SenseTile('Distance', s.distanceAt(now)?.toStringAsFixed(2), 'm', Ph.ruler, series: s.series('dist')),
                SenseTile('People', s.presentAt(now) ? '${s.people}' : '0', '', Ph.users, series: s.series('n')),
                if (s.lux != null) SenseTile('Light', '${s.lux}', 'lx', Ph.sun, series: s.series('lux')),
              ], cols: 3),
              _Cone(s),
            ] else
              _Tiles([
                for (final e in s.v.entries)
                  if (!senseNotTiles.contains(e.key) && e.value is num)
                    SenseTile(
                      senseLabels[e.key]?.$1 ?? e.key,
                      (e.value as num).toStringAsFixed(senseLabels[e.key]?.$3 ?? 1),
                      senseLabels[e.key]?.$2 ?? '',
                      Ph.gauge,
                      series: s.series(e.key),
                    ),
              ]),
            placed,
            caught,
            if (radar) _Kit(node: node, s: s),
            _Node(node: node, s: s, n: n, now: now),
          ],
        );
        return car ? CarSplit(side: [head, ?there, if (n != null) CarKeys(placed.keys(context, n)), CarKeys(caught.keys(context))], child: list) : list;
      },
    ),
  );
}

/// Its name, what it is, its node and how it is now.
class _Head extends StatelessWidget {
  const _Head({required this.node, required this.s, required this.live, required this.muted, required this.now});
  final String node;
  final MeshSensor? s;
  final bool live, muted;
  final double now;
  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final s = this.s;
    final radar = s == null || s.radar;
    final kind = s?.kind ?? '';
    final group = m.groupOf[senseMacOf(node)] ?? '';
    return Padding(
      padding: CarSide.of(context) ? EdgeInsets.zero : const EdgeInsets.fromLTRB(20, 4, 20, 0),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(m.nodeName(node), style: T.title.copyWith(fontSize: 24)),
          const SizedBox(height: 3),
          Text(
            radar
                ? 'Seeed MR60BHA2, a 60 GHz mmWave radar: people, their heart rate and breathing'
                : (kind.isEmpty ? 'A mesh sensor' : '${kind[0].toUpperCase()}${kind.substring(1)} sensor'),
            style: T.meta.copyWith(fontSize: 13),
          ),
          const SizedBox(height: 10),
          Wrap(
            spacing: 6,
            runSpacing: 6,
            children: [
              const Tag('Mesh sensor', color: C.person),
              Tag('Node $node', color: C.soft),
              if (s == null)
                const Tag('Not heard yet')
              else
                Tag(live ? 'Live' : 'Quiet ${senseAgo(now - s.last)}', color: live ? C.green : C.silk),
              if (group.isNotEmpty) Tag(group, color: C.orange),
              if (muted) const Tag('Alerts off', color: C.red),
            ],
          ),
        ],
      ),
    );
  }
}

/// Heart rate and breathing, each as big as it gets, with its last ten minutes.
class _Vitals extends StatelessWidget {
  const _Vitals(this.s, {required this.now});
  final MeshSensor s;
  final double now;
  @override
  Widget build(BuildContext context) {
    final vr = s.vitalsRange, on = s.presentAt(now);
    // no reading while someone is further than it reads them: how near they have to be
    final far = on && vr != null && (s.distanceAt(now) ?? 0) > vr ? 'reads within ${vr.toStringAsFixed(1)} m' : null;
    return _Tiles([
      SenseTile('Heart rate', on ? s.heartRate?.round().toString() : null, 'bpm', Ph.heartbeat, series: s.series('hr'), big: true, note: far),
      SenseTile('Breathing', on ? s.breathRate?.round().toString() : null, '/min', Ph.wind, series: s.series('br'), big: true, note: far),
    ]);
  }
}

/// Tiles two across (one across on a narrow phone for the big ones).
class _Tiles extends StatelessWidget {
  const _Tiles(this.tiles, {this.cols = 2});
  final List<SenseTile> tiles;

  /// Across, where each still gets 120 px (the small readings three to a row on a phone).
  final int cols;
  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(12, 4, 12, 0),
    child: LayoutBuilder(
      builder: (context, box) {
        var n = cols;
        while (n > 2 && (box.maxWidth - 8) / n < 120) {
          n--;
        }
        final w = (box.maxWidth - 8) / n;
        return Wrap(children: [for (final t in tiles) SizedBox(width: w + 8 / n, child: t)]);
      },
    ),
  );
}

/// The cone from above, big, with each person it tracks numbered, and a line for each; or, by the tab
/// over it, its motion tracker in the cone's place, sounding here (mesh_sensors_view.dart
/// SenseConeView).
class _Cone extends StatelessWidget {
  const _Cone(this.s);
  final MeshSensor s;
  @override
  Widget build(BuildContext context) {
    return SenseConeView(
      s,
      sound: true,
      maxHeight: 360,
      cone: LayoutBuilder(
        builder: (context, box) => SizedBox(
          height: math.min(360, math.max(220, box.maxWidth * 0.62)),
          child: SenseConeLive(s, clock: () => App.I.m.now),
        ),
      ),
      layout: (tabs, view) => Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          SectionHead(
            'Where they are',
            icon: Ph.crosshairSimple,
            trailing: Text(
              '${s.fov.round()}° · ${_m(s.range)}${s.vitalsRange != null ? ' · VITALS ${_m(s.vitalsRange!)}' : ''}'.toUpperCase(),
              style: T.silk,
            ),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
            child: Row(
              children: [
                Expanded(child: tabs),
                const SizedBox(width: 10),
                SenseMaxButton(
                  () => openSenseMax(
                    context,
                    get: () => App.I.m.sensors[s.node],
                    listen: App.I.m,
                    clock: () => App.I.m.now,
                    title: App.I.m.nodeName(s.node),
                  ),
                ),
              ],
            ),
          ),
          Panel(
            margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
            padding: const EdgeInsets.fromLTRB(12, 12, 12, 12),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                view,
                const SizedBox(height: 10),
                // each person it places, a line each, moving with them as the cone does
                SenseMoving(
                  builder: (context) {
                    final now = App.I.m.now, on = s.presentAt(now);
                    if (s.personsAt(now).isEmpty) {
                      return Text(
                        on && s.peopleAt(now)
                            ? 'Someone there; the radar has not placed them yet.'
                            : (on || s.staleAt(now) ? 'No report from it just now.' : 'Nobody in its cone.'),
                        style: T.meta.copyWith(fontSize: 13),
                      );
                    }
                    return SensePersonLines(s, clock: () => App.I.m.now);
                  },
                ),
              ],
            ),
          ),
        ],
      ),
    );
  }

  static String _m(double v) => '${v.toStringAsFixed(v % 1 == 0 ? 0 : 1)} m';
}

/// One person the radar places: their number, how far, which way, moving or still.
/// Each person [s] places, a line each ([SensePersonLine]), moving with them as its cone does
/// ([SenseMoving]). On [clock]'s time; [compact] as [SensePersonLine]'s.
class SensePersonLines extends StatelessWidget {
  const SensePersonLines(this.s, {super.key, required this.clock, this.compact = false});
  final MeshSensor s;
  final double Function() clock;
  final bool compact;
  @override
  Widget build(BuildContext context) => SenseMoving(
    builder: (context) {
      final ps = s.personsAt(clock());
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [for (final (i, p) in ps.indexed) SensePersonLine(i + 1, p, compact: compact)],
      );
    },
  );
}

class SensePersonLine extends StatelessWidget {
  const SensePersonLine(this.n, this.p, {super.key, this.compact = false});
  final int n;
  final SensePerson p;

  /// Its words short, to fit a phone's line (maximized): "21° right", "0.3 m/s away".
  final bool compact;
  @override
  Widget build(BuildContext context) {
    final b = p.bearing.round();
    final moving = p.v.abs() > 0.15;
    return Padding(
      padding: EdgeInsets.symmetric(vertical: compact ? 2 : 4),
      child: Row(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Container(
            width: 22,
            height: 22,
            alignment: Alignment.center,
            decoration: BoxDecoration(color: moving ? C.orange : C.person, shape: BoxShape.circle),
            child: Text('$n', style: T.code.copyWith(color: C.bg, fontWeight: FontWeight.w700, fontSize: 11.5)),
          ),
          const SizedBox(width: 10),
          Expanded(
            child: Text.rich(
              TextSpan(
                children: [
                  TextSpan(text: '${p.range.toStringAsFixed(1)} m away', style: T.row.copyWith(fontSize: 14)),
                  TextSpan(
                    text: '  ·  ${b == 0 ? 'straight ahead' : '${b.abs()}° ${compact ? '' : 'to its '}${b > 0 ? 'right' : 'left'}'}',
                    style: T.meta.copyWith(fontSize: 13),
                  ),
                  TextSpan(
                    text: moving ? '  ·  ${compact ? '' : 'moving '}${p.v.abs().toStringAsFixed(1)} m/s ${p.v > 0 ? 'away' : 'closer'}' : '  ·  still',
                    style: T.meta.copyWith(fontSize: 13, color: moving ? C.orange : C.muted),
                  ),
                ],
              ),
            ),
          ),
        ],
      ),
    );
  }
}

/// Where it stands: its cone on the map to scale with the people in it, or how to put it there.
class _Placed extends StatelessWidget {
  const _Placed({required this.node, required this.s, required this.n, required this.now});
  final String node;
  final MeshSensor? s;
  final FleetNode? n;
  final double now;
  @override
  Widget build(BuildContext context) {
    final n = this.n, s = this.s;
    final placed = n != null && n.hasPos;
    final aim = n?.aim;
    final head = SectionHead(
      'On the map',
      icon: Ph.mapTrifold,
      trailing: Text(
        !placed ? 'NOT PLACED' : (aim == null ? 'NOT AIMED' : 'FACING ${aim.round()}° ${compassOf(aim).toUpperCase()}'),
        style: T.silk.copyWith(color: placed && aim != null ? C.person : C.silk),
      ),
    );
    if (!placed) {
      return Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          head,
          const Panel(
            margin: EdgeInsets.fromLTRB(16, 0, 16, 4),
            child: Text(
              'PLACE it: slide the map under the cross to where it stands, then drag a finger the way its face looks and its cone '
              'swings round to it. The cone shows on the MAP to scale, and the people in it where they are.',
              style: T.body,
            ),
          ),
          if (n != null && !CarList.of(context)) _buttons(context, n, placed: false),
        ],
      );
    }
    final at = LatLng(n.lat!, n.lon!);
    final live = s != null && s.live(now);
    final present = s != null && s.presentAt(now);
    final people = [
      if (s != null && aim != null)
        for (final p in s.personsAt(now)) senseSpot(at.latitude, at.longitude, aim, p),
    ];
    // the map on the middle of its cone (on the radar while it is not aimed), close enough that
    // its few metres fill it
    final range = s?.range ?? 6;
    final (cla, clo) = aim == null ? (at.latitude, at.longitude) : senseSpot(at.latitude, at.longitude, aim, SensePerson(0, range / 2, 0));
    final zoom = (21 - math.log(math.max(range, 1) / 6) / math.ln2).clamp(15.0, 21.0);
    final (cone, arcs) = senseConeShapes(at, aim, s, live: live, present: present);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        head,
        Panel(
          padding: EdgeInsets.zero,
          margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
          child: SizedBox(
            height: 240,
            child: MiniMap(
              center: LatLng(cla, clo),
              zoom: zoom,
              layers: [
                if (cone != null) PolygonLayer(polygons: [cone]),
                lineLayer(arcs),
                CircleLayer(
                  circles: [
                    for (final (la, lo) in people) CircleMarker(point: LatLng(la, lo), radius: 6, color: C.person, borderColor: C.bg, borderStrokeWidth: 2),
                  ],
                ),
                nodeMarkers(),
              ],
            ),
          ),
        ),
        // not aimed, how; aimed, its facing is in the head and its reach in THE RADAR's chips
        if (aim == null)
          Padding(
            padding: const EdgeInsets.fromLTRB(20, 4, 20, 0),
            child: Text('Not aimed: no cone until it is. AIM it: drag a finger the way its face looks.', style: T.meta.copyWith(fontSize: 13)),
          ),
        if (!CarList.of(context)) _buttons(context, n, placed: true),
      ],
    );
  }


  /// The same in a car's column, beside the map.
  List<(String, IconData, Color, VoidCallback?)> keys(BuildContext context, FleetNode n) => [
    n.hasPos ? ('Move', Ph.arrowsOutCardinal, C.text, () => placeNode(context, n.id)) : ('Place', Ph.mapPin, C.person, () => placeNode(context, n.id)),
    if (n.hasPos) ('Aim', Ph.compass, C.person, () => placeNode(context, n.id, aim: true)),
  ];

  /// PLACE (not on the map) or MOVE, and AIM: the place page (place_node_page.dart).
  Widget _buttons(BuildContext context, FleetNode n, {required bool placed}) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
    child: Row(
      children: [
        Expanded(
          child: Btn(
            placed ? 'Move' : 'Place on the map',
            icon: placed ? Ph.arrowsOutCardinal : Ph.mapPin,
            kind: placed ? BtnKind.ghost : BtnKind.filled,
            color: placed ? C.text : C.person,
            expand: true,
            onTap: () => placeNode(context, n.id),
          ),
        ),
        if (placed) ...[
          const SizedBox(width: 8),
          Expanded(
            child: Btn('Aim', icon: Ph.compass, kind: n.aim == null ? BtnKind.filled : BtnKind.ghost, color: C.person, expand: true, onTap: () => placeNode(context, n.id, aim: true)),
          ),
        ],
      ],
    ),
  );
}

/// The people it caught: every detection of its MAC, newest first, and what to do with them.
class _Caught extends StatelessWidget {
  const _Caught({required this.node, required this.mac, required this.dets, required this.muted, required this.now});
  final String node, mac;
  final List<Det> dets;
  final bool muted;
  final double now;

  Future<void> _clear(BuildContext context) async {
    final m = App.I.m;
    if (!await confirm(
      context,
      'Clear its catches?',
      'Every stored detection of ${m.nodeName(node)} is deleted from $thisMachine. Its readings, name and place on the map stay.',
      yes: 'Clear',
    )) {
      return;
    }
    final r = await clearDetections(App.I.link, m, mac: mac);
    m.toast(r == null ? "didn't clear" : '$r detection${r == 1 ? '' : 's'} cleared');
  }

  List<(String, IconData, Color, VoidCallback?)> keys(BuildContext context) => [
    (
      muted ? 'Alerts off' : 'Alerts on',
      muted ? Ph.bellSlash : Ph.bell,
      muted ? C.red : C.text,
      () {
        final m = App.I.m;
        m.toggleMute(mac);
        App.I.s.muted = m.muted;
        App.I.s.save();
      },
    ),
    ('Export', Ph.shareFat, C.text, dets.isEmpty ? null : () => exportDetectedDevice(context, mac, deviceTitle(mac))),
    ('Clear', Ph.trash, C.red, dets.isEmpty ? null : () => _clear(context)),
  ];

  @override
  Widget build(BuildContext context) {
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SectionHead('Caught', icon: senseIcon, trailing: dets.isEmpty ? null : Tag('${dets.length}', color: C.person)),
        if (!CarList.of(context)) Padding(padding: const EdgeInsets.fromLTRB(16, 0, 16, 6), child: ActionStrip(keys(context))),
        if (dets.isEmpty)
          const Panel(
            margin: EdgeInsets.fromLTRB(16, 0, 16, 4),
            child: Text('Nobody caught yet. Someone who comes after five minutes with nobody there is a new catch (as any device unheard that long); while they stay, it updates.', style: T.body),
          )
        else
          Panel(
            margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
            padding: const EdgeInsets.symmetric(vertical: 4),
            child: Column(children: [for (final (i, d) in dets.take(60).indexed) _CatchRow(d, first: i == 0, now: now)]),
          ),
      ],
    );
  }
}

/// One catch: when, how far, their pulse and breathing, how many.
class _CatchRow extends StatelessWidget {
  const _CatchRow(this.d, {required this.first, required this.now});
  final Det d;
  final bool first;
  final double now;
  @override
  Widget build(BuildContext context) {
    final r = senseDesc(d.descr);
    final fresh = now - d.ts < 60;
    final facts = [
      if (r.dist != null) '${r.dist!.toStringAsFixed(1)} m',
      if (r.hr != null) '${r.hr} bpm',
      if (r.br != null) '${r.br} breaths/min',
      if ((r.people ?? 1) > 1) '${r.people} people',
      if (r.lux != null) '${r.lux} lx',
    ];
    return Container(
      decoration: BoxDecoration(border: first ? null : const Border(top: BorderSide(color: C.silkLine, width: 0.6))),
      padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 10),
      child: Row(
        children: [
          Tinted(senseArt, width: 20, height: 20, color: fresh ? C.person : C.muted),
          const SizedBox(width: 10),
          Expanded(
            child: Text(
              facts.isEmpty ? 'Someone there' : facts.join('  ·  '),
              style: T.row.copyWith(fontSize: 14, color: fresh ? C.text : C.soft),
            ),
          ),
          const SizedBox(width: 8),
          Text(clock(d.ts, date: true), style: T.code.copyWith(fontSize: 11.5, color: fresh ? C.green : C.muted)),
        ],
      ),
    );
  }
}

/// The kit at a glance (Seeed's wiki for the MR60BHA2 kit): its reach as one row of chips, as its
/// own reports give it; how to mount it folded under one line, opened with a tap (the user: "This
/// could all be compacted significantly and look much better if it matched the other ui elements").
class _Kit extends StatefulWidget {
  const _Kit({required this.node, required this.s});
  final String node;
  final MeshSensor? s;
  @override
  State<_Kit> createState() => _KitState();
}

class _KitState extends State<_Kit> {
  bool open = false;

  /// A gate just sent and not yet said back by the radar (its cfg frame comes at once): shown
  /// meanwhile, for 20 s at most.
  (double, double, double)? _pend;

  Future<void> _gate(double m, double secs) async {
    setState(() => _pend = (m, secs, App.I.m.now));
    await App.I.link.nodeCmd(widget.node, 'gate', {'m': m, 's': secs});
  }

  /// Someone there's gate (the user: "Someone there threshold needs to change, its too loose"): the
  /// radar counts someone once it has said so this long and placed them within this range; kept on
  /// the radar, set here for each spot. Firmware from before the gate: not shown.
  List<Widget> _gateRow(MeshSensor? s) {
    final gm = s?.gateRange, gs = s?.gateSecs;
    if (gm == null || gs == null) return const [];
    final p = _pend;
    final live = p != null && App.I.m.now - p.$3 < 20 && (p.$1 != gm || p.$2 != gs);
    final m = live ? p.$1 : gm, secs = live ? p.$2 : gs;
    String mt(double v) => v >= 6 ? 'ALL IT SEES' : '${_m(v)} M';
    String st(double v) => v == 0 ? 'AT ONCE' : '${_m(v)} S';
    return [
      const SizedBox(height: 10),
      Wrap(
        spacing: 8,
        runSpacing: 6,
        crossAxisAlignment: WrapCrossAlignment.center,
        children: [
          Text('SOMEONE THERE', style: T.silk.copyWith(fontSize: 9.5)),
          PickChip<double>(
            label: 'Within',
            value: m,
            lit: false,
            text: mt,
            items: const [(1.0, '1 m'), (2.0, '2 m'), (3.0, '3 m'), (4.0, '4 m'), (5.0, '5 m'), (6.0, 'All it sees, 6 m')],
            onChanged: (v) => _gate(v, secs),
          ),
          PickChip<double>(
            label: 'After',
            value: secs,
            lit: false,
            text: st,
            items: const [(0.0, 'At once'), (1.0, '1 s'), (2.0, '2 s'), (3.0, '3 s'), (5.0, '5 s'), (10.0, '10 s'), (20.0, '20 s')],
            onChanged: (v) => _gate(m, v),
          ),
        ],
      ),
    ];
  }

  @override
  Widget build(BuildContext context) {
    final s = widget.s;
    final range = s?.range ?? 6, fov = s?.fov ?? 120;
    final vr = s == null ? 1.5 : s.vitalsRange;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        const SectionHead('The radar', icon: Ph.broadcast),
        Panel(
          margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
          padding: const EdgeInsets.fromLTRB(14, 10, 10, 10),
          onTap: () => setState(() => open = !open),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Row(
                children: [
                  Expanded(
                    child: Wrap(
                      spacing: 6,
                      runSpacing: 6,
                      children: [
                        Tag('Presence ${_m(range)} m', color: C.person),
                        if (vr != null) Tag('Vitals ${_m(vr)} m', color: C.hot),
                        Tag('${fov.round()}° cone', color: C.person),
                        const Tag('Up to 3 people', color: C.person),
                        const Tag('Light in lux', color: C.person),
                      ],
                    ),
                  ),
                  const SizedBox(width: 6),
                  Icon(open ? Ph.caretUp : Ph.caretDown, size: 15, color: C.silk),
                ],
              ),
              ..._gateRow(s),
              const SizedBox(height: 8),
              if (!open)
                Text('HOW TO MOUNT IT', style: T.silk.copyWith(fontSize: 9.5))
              else
                const Text(
                  'About a metre above where they sit or lie, tilted 45° down at them: heart rate and breathing read best there. '
                  'Walls and glass block it; thin plastic and cloth do not.',
                  style: T.meta,
                ),
            ],
          ),
        ),
      ],
    );
  }
}

String _m(double m) => m == m.roundToDouble() ? '${m.round()}' : m.toStringAsFixed(1);

/// A fact as the node page's mesh card has them (fleet_view.dart): its name printed small, its value
/// in the code face, the facts running on as the width allows (never cut: a long value wraps).
class _Pair extends StatelessWidget {
  const _Pair(this.k, this.v, {this.c = C.text});
  final String k, v;
  final Color c;
  @override
  Widget build(BuildContext context) => Row(
    mainAxisSize: MainAxisSize.min,
    crossAxisAlignment: CrossAxisAlignment.baseline,
    textBaseline: TextBaseline.alphabetic,
    children: [
      Text(k.toUpperCase(), style: T.silk.copyWith(fontSize: 9.5)),
      const SizedBox(width: 5),
      Flexible(child: Text(v, style: T.code.copyWith(color: c, fontSize: 12.5, fontWeight: FontWeight.w600))),
    ],
  );
}

/// The ESP-NOW rate a sensor says it sends at, short.
String _rate(String r) => switch (r) {
  'lr250k' => 'LR 250 kbps',
  'lr500k' => 'LR 500 kbps',
  'lr-failed' => 'LR refused, 1 Mbps',
  '1m' => '1 Mbps',
  _ => r,
};

/// Its node on the fleet, in one panel of facts as the node page's mesh card has them: id, firmware,
/// how loud it is heard, its radio (its cfg frame: transmit power, rate, why it last restarted),
/// its reports; then the page of the node itself.
class _Node extends StatelessWidget {
  const _Node({required this.node, required this.s, required this.n, required this.now});
  final String node;
  final MeshSensor? s;
  final FleetNode? n;
  final double now;
  @override
  Widget build(BuildContext context) {
    final s = this.s, n = this.n;
    final txp = s?.cfg['txp'], rate = s?.cfg['rate'], rst = s?.cfg['rst'];
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        const SectionHead('Its node', icon: Ph.graph),
        Panel(
          margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
          padding: const EdgeInsets.fromLTRB(14, 10, 14, 12),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Wrap(
                spacing: 14,
                runSpacing: 6,
                children: [
                  _Pair('Node', node),
                  if (n != null && n.fw.isNotEmpty) _Pair('FW', n.fw),
                  if (n?.rssi != null) _Pair('Heard', '${n!.rssi} dBm', c: C.rssi(n.rssi)),
                  if (txp is num && txp > 0) _Pair('TX', '${txp.toStringAsFixed(1)} dBm'),
                  if (rate is String) _Pair('Rate', _rate(rate), c: rate == 'lr-failed' ? C.amber : C.text),
                  if (rst is String) _Pair('Restart', rst, c: const {'brownout', 'crash', 'watchdog'}.contains(rst) ? C.amber : C.text),
                  if (s != null) ...[
                    _Pair('Reports', '${s.frames}${s.missed > 0 ? ' (${s.missed} lost)' : ''}'),
                    _Pair('First', clock(s.first, date: true)),
                    _Pair('Last', '${senseAgo(now - s.last)} ago'),
                  ],
                ],
              ),
              if (n != null) ...[
                const SizedBox(height: 10),
                Btn(
                  'Node page',
                  icon: Ph.graph,
                  color: C.text,
                  expand: true,
                  onTap: () => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => NodeDetail(id: node))),
                ),
              ],
            ],
          ),
        ),
      ],
    );
  }
}
