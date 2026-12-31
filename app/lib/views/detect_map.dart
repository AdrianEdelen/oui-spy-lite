import 'air_map.dart';
// The Detect tab's map: the detections and nothing else, every one kept (the Detections list's
// Live / History toggle is the list's; the map has its own window, All by default). A hit is
// drawn where it is known to be: at its triangulated fix when the nodes have one (with its
// error); a wardrive hit where the wardrive placed it; one your own board heard (it has no
// position of its own: the phone carries it) where the phone was then; otherwise as a count on
// the node that heard it. One that cannot be placed is counted in the header, never dropped
// silently. Nothing is placed anywhere it was not heard. Each placed hit is named beside its
// spider in a red frame, as the wardrive map names its detections (RedLabels: never over one
// another or off the map, the newest getting the room in a crowd); a tap on the name opens it.
import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../data/model.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'common.dart';
import 'heard_here.dart';
import 'map_layers.dart' show MapKeep, MapPrefs, NodePings, perFrame, worldOnly;
import 'live_drones.dart' show LiveDroneOverlay, liveDronesKeep;
import 'map_view.dart' show ArtPin, MapCredit, dashTiles, fleetCenter, nodeBadgeMarkers, nodeMarkerRects, nodeMarkers;
import 'wd_flag.dart' show RedLabel, RedLabels, redLabelAvoid;

/// A triangulated fix this old (s) still places a hit (the map's TRI window).
const _fixS = 600.0;

/// A detection's name on the map, as the wardrive map names its detections: its own name (or
/// yours for it) and what it is ("linksys · Axon body camera"), or what it is alone.
String detLabel(Model m, Det d) {
  final what0 = d.descr.replaceFirst(RegExp(r'^DRONE\s+'), '').trim();
  final what = what0.isNotEmpty ? what0 : (d.type.isNotEmpty ? d.type : 'Detection');
  final alias = m.aliasOf(d.mac);
  final name = alias.isNotEmpty ? alias : (d.name.isNotEmpty ? d.name : m.nameOf(d.mac));
  return name.isEmpty || name.toLowerCase() == what.toLowerCase() ? what : '$name · $what';
}

class DetectMap extends StatefulWidget {
  const DetectMap({super.key, required this.hits, this.window});

  /// Detector hits, every one kept (any order).
  final List<Det> hits;

  /// How far back it shows, picked beside it (a car's screen: nothing over the map); null, picked on
  /// it. 0: the last hour, 1: the last day, 2: everything kept.
  final int? window;

  static const windows = [(0, '1 h'), (1, '24 h'), (2, 'All')];
  @override
  State<DetectMap> createState() => _DetectMapState();
}

class _DetectMapState extends State<DetectMap> {
  int window = 2; // everything kept, unless another is picked

  double get _span => switch (widget.window ?? window) {
    0 => 3600,
    1 => 86400,
    _ => double.infinity,
  };

  Future<void> _nodeSheet(FleetNode n, List<Det> ds) => showSheet<void>(
    context: context,
    isScrollControlled: true,
    builder: (c) => SafeArea(
      child: ConstrainedBox(
        constraints: BoxConstraints(maxHeight: sheetHeight(c, 0.7)),
        child: ListView(
          shrinkWrap: true,
          children: [
            SectionHead('${n.label} · ${ds.length} hit${ds.length == 1 ? '' : 's'}'),
            // one deleted (a long press): this list was made when it opened, so it closes
            for (final d in ds.take(100))
              DetRow(
                d,
                onDeleted: () {
                  if (c.mounted) Navigator.of(c).maybePop();
                },
              ),
          ],
        ),
      ),
    ),
  );

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final now = m.now;
    final inWin = [
      for (final d in widget.hits)
        if (now - d.ts <= _span) d,
    ]..sort((a, b) => b.ts.compareTo(a.ts));
    // the phone's own boards (USB, Bluetooth): they report no position, the phone carries them
    final own = {
      for (final l in [App.I.usb, App.I.ble])
        if (l != null && l.selfId.isNotEmpty) l.selfId.toUpperCase(),
    };
    // where wardrive placed what it flagged
    // (the ones heard lately, and every flagged one however old)
    final wdAt = <String, LatLng>{
      for (final w in Wardrive.I.withFlagged)
        if (w.lat != null && w.lon != null && !(w.lat == 0 && w.lon == 0)) w.mac.toUpperCase(): LatLng(w.lat!, w.lon!),
    };
    // where each device is known to be (its fix), else its hits go to the node that heard them
    final fixed = <String, (Target, Det)>{};
    final pinned = <String, (LatLng, Det)>{};
    final perNode = <String, List<Det>>{};
    var unplaced = 0;
    // any drone detection: a Remote ID report, or the Detector's drone makers (heard_here.dart)
    bool droneHit(Det d) => isDrone(d) || droneDescr(d.descr);
    for (final d in inWin) {
      final t = m.targets[d.mac];
      final mac = d.mac.toUpperCase();
      // a drone's hits kept by the drone (its radios are one drone): its newest placed, once
      final key = droneHit(d) ? droneKey(m, d.mac) : mac;
      final node = d.node.toUpperCase();
      if (fixed.containsKey(d.mac) || pinned.containsKey(key)) continue;
      if (MapPrefs.triOn && t != null && t.triOk && now - t.triTs < _fixS) { // only with Triangulation on
        fixed[d.mac] = (t, d);
      } else if (d.source == 'wardrive' && wdAt[mac] != null) {
        pinned[key] = (wdAt[mac]!, d);
      } else if (node.isNotEmpty && (m.nodes[node]?.hasPos ?? false)) {
        perNode.putIfAbsent(node, () => []).add(d);
      } else if ((node.isEmpty || own.contains(node)) && Wardrive.I.whereAt(d.ts) != null) {
        final f = Wardrive.I.whereAt(d.ts)!;
        pinned[key] = (LatLng(f.lat, f.lon), d);
      } else {
        unplaced++;
      }
    }
    final badges = <Marker>[
      for (final e in perNode.entries)
          Marker(
            point: LatLng(m.nodes[e.key]!.lat!, m.nodes[e.key]!.lon!),
            width: 60,
            height: 60,
            alignment: Alignment.topRight,
            child: GestureDetector(
              onTap: () => _nodeSheet(m.nodes[e.key]!, e.value),
              child: Align(
                alignment: Alignment.bottomLeft,
                child: Container(
                  padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 2),
                  decoration: BoxDecoration(
                    color: C.bg.withValues(alpha: 0.9),
                    borderRadius: BorderRadius.circular(10),
                    border: Border.all(color: C.teal, width: 1.5),
                  ),
                  child: Text('${e.value.length}', style: T.code.copyWith(color: C.teal, fontSize: 12, fontWeight: FontWeight.w700)),
                ),
              ),
            ),
          ),
    ];
    // a drone's hit pinned where it was heard from (the car, a node): its detection location, never
    // the drone's picture (it was not there), with a dashed line to where the drone was then; a
    // fix (Triangulation) is where the drone itself is, its picture there
    void card(LatLng at, Det d) => showDetectionCard(context, mac: d.mac, at: at, ts: d.ts, drone: droneAt(m, d.mac, d.ts), name: detLocName(m, d.mac, d.descr));
    Marker pin(LatLng at, Det d, {bool heard = false}) => heard && droneHit(d) ? heardMarker(at, onTap: () => card(at, d)) : Marker(
      point: at,
      width: 36,
      height: 36,
      child: GestureDetector(
        onTap: () => openDevice(context, d.mac, drone: isDrone(d)),
        // as every detection on the maps: its ring with the board's art for what it is inside
        // (spider, groundhog (Flock), quad (a drone's own fix), raccoon (hunted)), red, a drone's
        // hot pink, the colour of its name's frame
        child: Center(child: _HitRing(isDrone(d) ? C.hot : C.red, ArtPin.forDevice(mac: d.mac, type: d.type, descr: d.descr, name: d.name))),
      ),
    );
    final fixes = <Marker>[
      for (final (t, d) in fixed.values) pin(LatLng(t.triLat, t.triLon), d),
      for (final (at, d) in pinned.values) pin(at, d, heard: true),
    ];
    // each placed hit's name beside its spider, the newest first (it gets the room in a crowd)
    final named = <(LatLng, Det, bool)>[
      for (final (t, d) in fixed.values) (LatLng(t.triLat, t.triLon), d, false),
      for (final (at, d) in pinned.values) (at, d, droneHit(d)),
    ]..sort((a, b) => b.$2.ts.compareTo(a.$2.ts));
    final drawn = drawnDrones(m); // the drones the live layer draws here
    final names = <RedLabel>[
      for (final (at, d, heard) in named)
        (
          point: at,
          text: heard ? detLocText(detLocName(m, d.mac, d.descr), at, detEnd(m, d.mac, drawn)?.to) : detLabel(m, d),
          onTap: heard ? () => card(at, d) : () => openDevice(context, d.mac, drone: isDrone(d)),
          color: heard ? detPink : C.red,
        ),
    ];
    // each drone hit's dashed line to its last-seen spot, marked with the time, once the live drones
    // no longer draw it (while they do, the line is theirs, to its marker as it glides)
    final heard = <Polyline>[
      for (final (at, d) in pinned.values)
        if (droneHit(d))
          if (detEnd(m, d.mac, drawn) case final e? when e.endMark) heardLine(at, e.to),
    ];
    final ends = <Marker>[
      for (final (at, d) in pinned.values)
        if (droneHit(d))
          if (detEnd(m, d.mac, drawn) case final e? when e.endMark) detEndMark(e.to, onTap: () => card(at, d)),
    ];
    // and its last-seen spot named beside its end mark, after the hits' names (they get the room)
    names.addAll([
      for (final (at, d) in pinned.values)
        if (droneHit(d))
          if (detEnd(m, d.mac, drawn) case final e? when e.endMark) detEndLabel(e.to, e.name, e.last, () => card(at, d)),
    ]);
    final errs = <CircleMarker>[
      for (final (t, d) in fixed.values)
        if (t.triErr > 0)
          CircleMarker(
            point: LatLng(t.triLat, t.triLon),
            radius: t.triErr,
            useRadiusInMeter: true,
            color: typeColor(d).withValues(alpha: 0.08),
            borderColor: typeColor(d).withValues(alpha: 0.5),
            borderStrokeWidth: 1,
          ),
    ];
    final onNodes = perNode.values.fold(0, (n, l) => n + l.length);
    // a pinned drone's detection location, where its pin is: the live drones draw its line from there
    final marked = {
      for (final (at, d) in pinned.values)
        if (droneHit(d)) droneKey(m, d.mac): at,
    };
    // what the names keep off: every mark and line on the map, the live drones where they stand
    final keep = MapKeep(
      marks: [...nodeBadgeMarkers(), ...badges, ...fixes, ...ends],
      lines: heard,
      more: [liveDronesKeep(m.drones.values, marked: marked)],
    );
    // the hits' names, where they go (once a frame): the nodes' and drones' names keep off them
    final hitsAt = perFrame((cam, ts) => redLabelAvoid(cam, ts, names, keep: keep));
    // opened on what it shows, with room round it (every mark whole and apart): the hits placed,
    // the drones in the air and their pilots, the last-seen spots; else the fleet, else the world
    final frame = <LatLng>[
      for (final (at, _, _) in named) at,
      for (final d in m.drones.values)
        if (m.now - d.last < droneShownS) ...[if (d.hasPos) LatLng(d.lat!, d.lon!), if (d.hasPilot) LatLng(d.plat!, d.plon!)],
      for (final (_, d) in pinned.values)
        if (droneHit(d))
          if (detEnd(m, d.mac, drawn) case final e? when e.endMark) e.to,
    ];
    return Stack(
      children: [
        FlutterMap(
          options: MapOptions(
            cameraConstraint: worldOnly,
            initialCameraFit: frame.length >= 2 ? CameraFit.coordinates(coordinates: frame, padding: const EdgeInsets.fromLTRB(80, 110, 80, 90), maxZoom: 18) : null,
            initialCenter: frame.length == 1 ? frame.first : (fleetCenter() ?? const LatLng(20, 0)),
            initialZoom: frame.length == 1 ? 17 : (fleetCenter() == null ? 2 : 15),
            maxZoom: 22,
            backgroundColor: const Color(0xFF0A0D12),
          ),
          children: [
            dashTiles(), const AircraftLayer(),
            CircleLayer(circles: errs),
            const NodePings(),
            // the nodes, their names clear of the hits' names
            nodeMarkers(keep: keep, avoidOf: hitsAt),
            MarkerLayer(rotate: true, markers: badges),
            lineLayer(heard),
            if (ends.isNotEmpty) MarkerLayer(rotate: true, markers: ends),
            MarkerLayer(rotate: true, markers: fixes),
            RedLabels(names, keep: keep),
            // live drones with their tracks and rings, and a pinned drone's line from its pin to it;
            // their names clear of every other name
            LiveDroneOverlay(
              marked: marked,
              keep: keep,
              avoid: perFrame((cam, ts) {
                final hits = hitsAt(cam, ts);
                return [...hits, ...nodeMarkerRects(cam, ts, keep: keep, avoid: hits)];
              }),
            ),
            const MapCredit(),
          ],
        ),
        if (widget.window == null || inWin.isEmpty) Positioned(
          left: 10,
          right: 10,
          top: 8,
          child: Row(
            children: [
              Expanded(
                child: Container(
                  padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
                  decoration: BoxDecoration(
                    color: C.bg.withValues(alpha: 0.88),
                    borderRadius: BorderRadius.circular(3),
                    border: Border.all(color: C.silkLine),
                  ),
                  child: Text(
                    inWin.isEmpty
                        ? 'No detector hits in this window'
                        : [
                            if (fixed.isNotEmpty) '${fixed.length} triangulated',
                            if (pinned.isNotEmpty) '${pinned.length} where heard',
                            if (onNodes > 0) '$onNodes on the node that heard them',
                            if (unplaced > 0) '$unplaced with no position yet',
                          ].join('  ·  '),
                    style: T.meta.copyWith(color: C.text, fontSize: 11.5),
                  ),
                ),
              ),
              if (widget.window == null) ...[
                const SizedBox(width: 8),
                SizedBox(
                  width: 150,
                  child: Seg<int>(items: DetectMap.windows, value: window, onChanged: (v) => setState(() => window = v)),
                ),
              ],
            ],
          ),
        ),
      ],
    );
  }
}

/// A detection's ring on the detection map, as every detection has on the maps (wd_flag.dart
/// wdFlagRings: a ring of 32 with its 2.5 frame half outside it), its art inside.
class _HitRing extends StatelessWidget {
  const _HitRing(this.color, this.art);
  final Color color;
  final String art;
  @override
  Widget build(BuildContext context) => Container(
    width: 34.5,
    height: 34.5,
    alignment: Alignment.center,
    decoration: BoxDecoration(shape: BoxShape.circle, color: color.withValues(alpha: 0.16), border: Border.all(color: color, width: 2.5)),
    child: ArtPin(art, color, size: 18),
  );
}
