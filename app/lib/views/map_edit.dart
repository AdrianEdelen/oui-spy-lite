import 'dart:async';
// Drawing on the map, as the Tab5 and the dashboard do (marks.cpp / marks.js): pins with a
// name, color and icon; areas tapped out corner by corner; nodes moved or placed where
// the phone stands. Marks go to the dashboard (POST /api/marks) or, when the app is the
// dashboard, are kept on the phone.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:geolocator/geolocator.dart';
import 'package:latlong2/latlong.dart' show LatLng;

import '../data/car_screen.dart' show CarScreen;
import '../data/desk.dart' show deskBuild, theMachine, thisMachine;
import '../data/geofence.dart';
import '../data/gps_keep.dart' show gpsRefused, gpsSettings;
import '../data/linux_location.dart' show LinuxLocation, allowedHere;
import '../data/one_question.dart';
import '../data/rid_facts.dart';
import '../data/rid_lookup.dart';
import '../data/model.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'drones_view.dart' show AddressRow, SourceMark;
import 'fleet_view.dart';
import 'map_layers.dart' show HeadingNote, isMine, pickMeIcon, pickNodeIcon;
import 'node_dets_view.dart';
import 'map_view.dart' show droneColor;
import 'place_node_page.dart' show placeNode;

/// The Tab5's pin icons (marks.cpp), drawn with Phosphor.
const markIcons = <String, IconData>{
  'pin': PhF.mapPin,
  'flag': PhF.flag,
  'target': PhF.crosshair,
  'house': PhF.house,
  'car': PhF.car,
  'person': PhF.person,
  'drone': PhF.drone,
  'camera': PhF.camera,
  'warning': PhF.warning,
  'star': PhF.star,
  'camp': PhF.tent,
  'radio': PhF.radio,
};

/// Pick a color (one of the nodes' hues), or none (-1): null when dismissed.
Future<int?> pickHue(BuildContext context, int? current, {String title = 'COLOR'}) => showSheet<int>(
  context: context,
  builder: (c) => SafeArea(
    child: SingleChildScrollView(
      padding: const EdgeInsets.fromLTRB(18, 4, 18, 18),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Text(title, style: T.label),
          const SizedBox(height: 12),
          Wrap(
            spacing: 12,
            runSpacing: 12,
            children: [
              for (final h in nodeHues)
                GestureDetector(
                  onTap: () => Navigator.pop(c, h),
                  child: Container(
                    width: 40,
                    height: 40,
                    decoration: BoxDecoration(
                      color: C.hue(h),
                      shape: BoxShape.circle,
                      border: Border.all(color: h == current ? C.text : C.bg, width: 3),
                    ),
                  ),
                ),
              GestureDetector(
                onTap: () => Navigator.pop(c, -1),
                child: Container(
                  width: 40,
                  height: 40,
                  decoration: BoxDecoration(shape: BoxShape.circle, border: Border.all(color: C.silkLine)),
                  child: const Icon(Ph.x, size: 18, color: C.silk),
                ),
              ),
            ],
          ),
        ],
      ),
    ),
  ),
);

/// A mark id as the dashboard takes them: 4-24 of [0-9A-Za-z_-].
String newMarkId() => 'p${timeNow().millisecondsSinceEpoch.toRadixString(36)}${math.Random().nextInt(1296).toRadixString(36)}';

/// Name, color and (for pins) icon; save or delete. Returns true when something changed.
Future<bool> editMark(BuildContext context, Map<String, dynamic> mark, {bool isNew = false}) async {
  final name = TextEditingController(text: '${mark['name'] ?? ''}');
  var hue = (mark['hue'] as num?)?.toInt() ?? 190;
  var icon = '${mark['icon'] ?? 'pin'}';
  final pin = mark['kind'] == 'pin';
  final id = '${mark['id'] ?? newMarkId()}';
  final fence = Geofence.I.ruleOf(id);
  final r = await showSheet<String>(
    context: context,
    isScrollControlled: true,
    builder: (c) => StatefulBuilder(
      builder: (c, set) => SheetForm(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text(isNew ? (pin ? 'NEW PIN' : 'NEW AREA') : (pin ? 'PIN' : 'AREA'), style: T.label),
            const SizedBox(height: 10),
            TextField(
              controller: name,
              autofocus: isNew,
              maxLength: 40,
              style: T.row,
              decoration: const InputDecoration(labelText: 'Name', counterText: ''),
            ),
            const SizedBox(height: 14),
            Text('COLOR', style: T.silk),
            const SizedBox(height: 8),
            SizedBox(
              height: CarScreen.I.on ? carKeyH : 30,
              child: ListView(
                scrollDirection: Axis.horizontal,
                children: [
                  for (var h = 0; h < 360; h += 10)
                    GestureDetector(
                      onTap: () => set(() => hue = h),
                      child: Container(
                        width: CarScreen.I.on ? 38 : 26,
                        margin: const EdgeInsets.only(right: 4),
                        decoration: BoxDecoration(
                          color: C.hue(h),
                          borderRadius: BorderRadius.circular(3),
                          border: Border.all(color: h == hue ? C.text : Colors.transparent, width: 2),
                        ),
                      ),
                    ),
                ],
              ),
            ),
            if (pin) ...[
              const SizedBox(height: 14),
              Text('ICON', style: T.silk),
              const SizedBox(height: 8),
              Wrap(
                spacing: 6,
                runSpacing: 6,
                children: [
                  for (final e in markIcons.entries)
                    GestureDetector(
                      onTap: () => set(() => icon = e.key),
                      child: Container(
                        width: 42,
                        height: 42,
                        decoration: BoxDecoration(
                          borderRadius: BorderRadius.circular(3),
                          border: Border.all(color: e.key == icon ? C.hue(hue) : C.silkLine, width: e.key == icon ? 2 : 1),
                        ),
                        child: Icon(e.value, color: e.key == icon ? C.hue(hue) : C.silk, size: 22),
                      ),
                    ),
                ],
              ),
            ],
            if (!pin) ...[
              const SizedBox(height: 14),
              Row(
                children: [
                  Expanded(child: Text('GEOFENCE', style: T.silk)),
                  Text(fence.on ? 'alerts on' : 'off', style: T.meta.copyWith(color: fence.on ? C.green : C.silk)),
                  Switch(value: fence.on, onChanged: (v) => set(() => fence.on = v)),
                ],
              ),
              if (fence.on) ...[
                Text('Alert when one of these crosses into the area:', style: T.meta),
                const SizedBox(height: 8),
                Wrap(
                  spacing: 6,
                  runSpacing: 6,
                  children: [
                    for (final (l, on, f) in [
                      ('Drones', fence.drones, () => fence.drones = !fence.drones),
                      ('Pilots', fence.pilots, () => fence.pilots = !fence.pilots),
                      ('Targets', fence.targets, () => fence.targets = !fence.targets),
                      ('Nodes', fence.nodes, () => fence.nodes = !fence.nodes),
                      ('Me', fence.me, () => fence.me = !fence.me),
                    ])
                      Chip2(l, icon: on ? PhF.checkSquare : Ph.square, on: on, onTap: () => set(f)),
                  ],
                ),
                Row(
                  children: [
                    Expanded(child: Text('Also when it leaves', style: T.item)),
                    Switch(value: fence.exit, onChanged: (v) => set(() => fence.exit = v)),
                  ],
                ),
                Text('Targets count once triangulated; Me uses $theMachine\'s GPS.', style: T.meta),
              ],
            ],
            const SizedBox(height: 16),
            Row(
              children: [
                if (!isNew) ...[Btn('Delete', icon: Ph.trash, color: C.red, kind: BtnKind.ghost, onTap: () => Navigator.pop(c, 'delete')), const SizedBox(width: 8)],
                Expanded(
                  child: Btn('Save', icon: Ph.check, kind: BtnKind.filled, expand: true, onTap: () => Navigator.pop(c, 'save')),
                ),
              ],
            ),
          ],
        ),
      ),
    ),
  );
  if (r == null) return false;
  if (r == 'delete') {
    if (!context.mounted || !await confirm(context, 'Delete ${mark['name'] ?? 'this mark'}?', 'It goes from every map.', yes: 'Delete')) return false;
    await App.I.link.addMark({'id': mark['id'], 'delete': true});
    Geofence.I.forget(id);
    return true;
  }
  final n = name.text.trim();
  if (!pin) Geofence.I.setRule(id, fence);
  await App.I.link.addMark({...mark, 'id': id, 'name': n.isEmpty ? (pin ? 'Pin' : 'Area') : n, 'hue': hue, if (pin) 'icon': icon});
  return true;
}

/// Where the phone is (asks for location the first time); null if it can't say.
Future<Position?> phonePosition() async {
  try {
    if (!await _locationOk()) return null;
    return await Geolocator.getCurrentPosition(
      locationSettings: gpsSettings(const LocationSettings(accuracy: LocationAccuracy.high, timeLimit: Duration(seconds: 20))),
    );
  } catch (e) {
    await gpsRefused(e); // Google's check refused with location on: the phone's own GPS next time
    return null;
  }
}

/// Location on and allowed (asks once).
Future<bool> locationOk() => _locationOk();

Future<bool> _locationOk() async {
  if (!await Geolocator.isLocationServiceEnabled()) return false;
  var p = await Geolocator.checkPermission();
  if (p == LocationPermission.denied) p = await oneQuestion(Geolocator.requestPermission);
  await LinuxLocation.asked(p);
  return p != LocationPermission.denied && p != LocationPermission.deniedForever;
}

/// Location on and allowed already: never asks (a map that only shows you where you are, not
/// a reason to stop the person with a question). Linux, which cannot tell beforehand: once the
/// person has asked for it in the app (linux_location.dart).
Future<bool> locationAllowed() async {
  if (!await Geolocator.isLocationServiceEnabled()) return false;
  return allowedHere(await Geolocator.checkPermission());
}

/// A precise fix: the phone's best GPS for up to [wait] (done early once it is within 4 m),
/// the good fixes averaged, weighted by their accuracy. Returns (lat, lon, ±m).
Future<(double, double, double)?> preciseFix({Duration wait = const Duration(seconds: 12)}) async {
  try {
    if (!await _locationOk()) return null;
    final fixes = <Position>[];
    final done = Completer<void>();
    final sub = Geolocator.getPositionStream(locationSettings: gpsSettings(const LocationSettings(accuracy: LocationAccuracy.bestForNavigation))).listen(
      (p) {
        if (p.accuracy <= 0 || p.accuracy > 100) return;
        fixes.add(p);
        if (fixes.length >= 3 && p.accuracy <= 4 && !done.isCompleted) done.complete();
      },
      onError: (Object e) {
        gpsRefused(e); // Google's check refused with location on: the phone's own GPS next time
        if (!done.isCompleted) done.complete();
      },
    );
    await Future.any([done.future, Future.delayed(wait)]);
    await sub.cancel();
    if (fixes.isEmpty) {
      final p = await phonePosition();
      return p == null ? null : (p.latitude, p.longitude, p.accuracy);
    }
    final best = fixes.map((p) => p.accuracy).reduce(math.min);
    final good = fixes.where((p) => p.accuracy <= best * 2).toList();
    var w = 0.0, lat = 0.0, lon = 0.0;
    for (final p in good) {
      final k = 1 / (p.accuracy * p.accuracy);
      w += k;
      lat += p.latitude * k;
      lon += p.longitude * k;
    }
    return (lat / w, lon / w, best);
  } catch (_) {
    return null;
  }
}

/// Place [n] where the phone is: a precise fix, the accuracy shown, then a confirm.
Future<bool> placeHere(BuildContext context, FleetNode n) async {
  final m = App.I.m;
  m.toast(deskBuild ? 'finding where $thisMachine is' : 'getting a precise GPS fix, hold still');
  final f = await preciseFix();
  if (f == null) {
    m.toast("$theMachine can't tell where it is (location off or not allowed)");
    return false;
  }
  if (!context.mounted) return false;
  final (lat, lon, acc) = f;
  if (!await confirm(
    context,
    'Place ${m.nodeName(n.id)} here?',
    '${lat.toStringAsFixed(6)}, ${lon.toStringAsFixed(6)}  (±${acc.toStringAsFixed(acc < 10 ? 1 : 0)} m)${acc > 15 ? '\nThe fix is rough: step outside or wait a moment and try again for a better one.' : ''}',
    yes: 'Place',
    color: C.accent,
  )) {
    return false;
  }
  await App.I.link.nodeSet(n.id, {'lat': lat, 'lon': lon});
  // a radar is not done until it faces somewhere: straight on to AIM, where it was just put
  if (n.isSensor && context.mounted) await placeNode(context, n.id, aim: true, at: LatLng(lat, lon));
  return true;
}

/// A node's card on the map: what it is, everything it detected, and moving, placing, coloring
/// it. [tracking] (a GPS node's trail shown, or null when it has none) adds TRACK; [locked] lights
/// LOCK. Returns dets / move / here / color / settings / unplace / track / lock.
Future<String?> nodeCard(BuildContext context, FleetNode n, {bool? tracking, bool locked = false}) => showSheet<String>(
  context: context,
  builder: (c) => SafeArea(
    child: SingleChildScrollView(
      padding: const EdgeInsets.fromLTRB(4, 0, 4, 12),
      child: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 4),
            child: Row(
              children: [
                Dot(C.hue(n.hue), size: 10),
                const SizedBox(width: 10),
                Expanded(child: Text(n.label, style: T.title.copyWith(fontSize: 20))),
                Tag(n.online ? 'Online' : (n.silent ? 'Silent' : 'Offline'), color: n.online ? C.green : (n.silent ? C.amber : C.muted)),
              ],
            ),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 10),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Text([n.id, n.isHome ? 'home' : n.role, n.kind].where((s) => s.isNotEmpty).join('  ·  '), style: T.code),
                // your Recon is you: the cone on its marker, the way it points (or how to give it north)
                if (isMine(n)) const HeadingNote(),
              ],
            ),
          ),
          // everything it detected (node_dets_view.dart), as its page in Fleet has it
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 12),
            child: NodeDetsBtn(id: n.id, onTap: () => Navigator.pop(c, 'dets')),
          ),
          const SizedBox(height: 8),
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 12),
            child: Row(
              children: [
                Expanded(
                  child: Btn('Move', icon: Ph.arrowsOutCardinal, kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => Navigator.pop(c, 'move')),
                ),
                const SizedBox(width: 8),
                Expanded(
                  child: Btn('Here', icon: Ph.gpsFix, kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => Navigator.pop(c, 'here')),
                ),
                // a mesh sensor placed: which way it faces, for its cone (the next tap on the map)
                if (n.isSensor && n.hasPos) ...[
                  const SizedBox(width: 8),
                  Expanded(
                    child: Btn('Aim', icon: Ph.compass, kind: BtnKind.ghost, color: C.person, expand: true, onTap: () => Navigator.pop(c, 'aim')),
                  ),
                ],
              ],
            ),
          ),
          const SizedBox(height: 8),
          // its look on a row of its own, so neither label is cut short: your Recon wears your
          // icon and color (you and it are one marker), the others the node icon and their hue
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 12),
            child: Row(
              children: [
                Expanded(
                  child: Btn('Name', icon: Ph.pencilSimple, kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => Navigator.pop(c, 'name')),
                ),
                const SizedBox(width: 8),
                Expanded(
                  child: Btn('Color', icon: Ph.palette, kind: BtnKind.ghost, color: isMine(n) ? C.me : C.hue(n.hue), expand: true, onTap: () => Navigator.pop(c, 'color')),
                ),
                const SizedBox(width: 8),
                Expanded(
                  child: Btn('Icon', icon: Ph.userCircle, kind: BtnKind.ghost, color: isMine(n) ? C.me : C.accent, expand: true, onTap: () => Navigator.pop(c, 'icon')),
                ),
              ],
            ),
          ),
          const SizedBox(height: 8),
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 12),
            child: Row(
              children: [
                Expanded(
                  child: Btn('Settings', icon: Ph.sliders, kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => Navigator.pop(c, 'settings')),
                ),
                const SizedBox(width: 8),
                if (n.hasPos)
                  Expanded(
                    child: Btn('Off the map', icon: Ph.mapPinSimpleArea, kind: BtnKind.ghost, color: C.silk, expand: true, onTap: () => Navigator.pop(c, 'unplace')),
                  ),
              ],
            ),
          ),
          if (n.hasPos) ...[
            const SizedBox(height: 8),
            Padding(
              padding: const EdgeInsets.symmetric(horizontal: 12),
              child: Row(
                children: [
                  if (tracking != null) ...[
                    Expanded(
                      child: Btn(
                        tracking ? 'Track on' : 'Track off',
                        icon: Ph.path,
                        kind: tracking ? BtnKind.tonal : BtnKind.ghost,
                        color: tracking ? C.green : C.silk,
                        expand: true,
                        onTap: () => Navigator.pop(c, 'track'),
                      ),
                    ),
                    const SizedBox(width: 8),
                  ],
                  Expanded(
                    child: Btn(
                      locked ? 'Locked' : 'Lock',
                      icon: locked ? PhF.lockSimple : Ph.lockSimple,
                      kind: locked ? BtnKind.tonal : BtnKind.ghost,
                      color: locked ? C.hot : C.text,
                      expand: true,
                      onTap: () => Navigator.pop(c, 'lock'),
                    ),
                  ),
                ],
              ),
            ),
          ],
        ],
      ),
    ),
  ),
);

/// Runs a node card's choice. 'move' and 'aim' are handed back to the map (its place page,
/// place_node_page.dart).
Future<bool> nodeAction(BuildContext context, FleetNode n, String? a) async {
  switch (a) {
    case 'name':
      if (!context.mounted) return false;
      final v = await askText(context, 'Name this node', n.alias, hint: n.id);
      if (v == null) return false;
      // on the map at once; the board (and the mesh, the Tab5) keeps it
      n.raw['alias'] = v.trim();
      App.I.m.changed();
      await App.I.link.nodeSet(n.id, {'alias': v.trim()});
      return true;
    case 'icon':
      return isMine(n) ? pickMeIcon(context) : pickNodeIcon(context, node: n.id, label: n.label);
    case 'here':
      return placeHere(context, n);
    case 'unplace':
      await App.I.link.nodeSet(n.id, {'lat': null, 'lon': null});
      return true;
    case 'color':
      if (!context.mounted) return false;
      if (isMine(n)) return pickMeIcon(context); // your Recon is you: your color (and icon), at once
      final h = await showSheet<int>(
        context: context,
        builder: (c) => SafeArea(
          child: Padding(
            padding: const EdgeInsets.fromLTRB(18, 0, 18, 18),
            child: Wrap(
              spacing: 12,
              runSpacing: 12,
              children: [
                for (final h in nodeHues)
                  GestureDetector(
                    onTap: () => Navigator.pop(c, h),
                    child: Container(
                      width: 40,
                      height: 40,
                      decoration: BoxDecoration(
                        color: C.hue(h),
                        shape: BoxShape.circle,
                        border: Border.all(color: h == n.hue ? C.text : C.bg, width: 3),
                      ),
                    ),
                  ),
                GestureDetector(
                  onTap: () => Navigator.pop(c, -1),
                  child: Container(
                    width: 40,
                    height: 40,
                    decoration: BoxDecoration(
                      shape: BoxShape.circle,
                      border: Border.all(color: C.silkLine),
                    ),
                    child: const Icon(Ph.x, size: 18, color: C.silk),
                  ),
                ),
              ],
            ),
          ),
        ),
      );
      if (h == null) return false;
      // on the map at once; the board (or dashboard) keeps it
      if (h < 0) {
        n.raw.remove('color');
      } else {
        n.raw['color'] = h;
      }
      App.I.m.changed();
      await App.I.link.nodeSet(n.id, {'color': h < 0 ? null : h});
      return true;
    case 'settings':
      if (context.mounted) await Navigator.of(context).push(MaterialPageRoute(builder: (_) => NodeDetail(id: n.id)));
      return false;
    case 'dets':
      if (context.mounted) await openNodeDets(context, n.id);
      return false;
  }
  return false;
}

/// A drone's card on the map: what it is (make and model with where that came from, only
/// what the drone or the FAA said, nothing guessed), its Remote ID, how high and fast, its
/// pilot, with LOOK UP ADDRESS under each place (AddressRow); LOCK on the drone or the pilot
/// (the map keeps it centred), its track on / off, past FLIGHTS, RENAME, DETAILS (its page).
/// Returns lockDrone / lockPilot / track / flights / rename / export / details.
Future<String?> droneCard(BuildContext context, Drone d, {required bool lockedDrone, required bool lockedPilot, required bool tracking}) {
  final m = App.I.m;
  RidLookup.I.ensure(d);
  return showSheet<String>(
    context: context,
    isScrollControlled: true,
    builder: (c) => SafeArea(
      child: ConstrainedBox(
        constraints: BoxConstraints(maxHeight: sheetHeight(c, 0.75)),
        // live: the numbers move with each report, the model lands when the FAA answers
        child: ListenableBuilder(
          listenable: Listenable.merge([m, RidLookup.I]),
          builder: (c, _) {
            final cur = m.droneOf(d.mac) ?? d;
            final live = m.now - cur.last < droneLiveS;
            final who = RidLookup.I.describe(cur);
            final faa = RidLookup.I.state(cur);
            final rows = [
              ...droneFacts(cur, m),
              ('Last heard', live ? 'now' : agoText(cur.last)),
            ];
            return ListView(
              shrinkWrap: true,
              padding: const EdgeInsets.fromLTRB(0, 0, 0, 12),
              children: [
                Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 16),
                  child: Row(
                    children: [
                      Icon(PhF.drone, size: 18, color: live ? C.hot : C.soft),
                      const SizedBox(width: 10),
                      Expanded(
                        child: Text(cur.label, style: T.title.copyWith(fontSize: 20)),
                      ),
                      Tag(cur.tag, color: C.droneTag(cur.tag)),
                    ],
                  ),
                ),
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 6, 16, 4),
                  child: Wrap(
                    spacing: 6,
                    runSpacing: 4,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      if (who.known) ...[Text(who.text, style: T.row.copyWith(color: C.soft)), SourceMark(who.source)]
                      else
                        Text(
                          faa == FaaState.pending ? 'Make and model: asking the FAA' : 'Make and model not known',
                          style: T.meta,
                        ),
                    ],
                  ),
                ),
                for (final (k, v) in rows) ...[
                  Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 3),
                    child: Row(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        SizedBox(width: 108, child: Text(k.toUpperCase(), style: T.silk)),
                        Expanded(
                          child: Text(v, style: const {'Remote ID', 'Second ID', 'Operator', 'Position', 'Pilot at', 'MAC'}.contains(k) ? T.code : T.meta.copyWith(color: C.text)),
                        ),
                      ],
                    ),
                  ),
                  // its street address under each place, on a tap (drones_view.dart AddressRow)
                  if (k == 'Position' && cur.hasPos) AddressRow(cur, pilot: false, compact: true),
                  if (k == 'Pilot at' && cur.hasPilot) AddressRow(cur, pilot: true, compact: true),
                ],
                const SizedBox(height: 10),
                Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 16),
                  child: ActionStrip([
                    (lockedDrone ? 'Locked' : 'Lock drone', lockedDrone ? PhF.lockSimple : Ph.lockSimple, C.hot, cur.hasPos ? () => Navigator.pop(c, 'lockDrone') : null),
                    (lockedPilot ? 'Locked' : 'Lock pilot', lockedPilot ? PhF.user : Ph.user, C.amber, cur.hasPilot ? () => Navigator.pop(c, 'lockPilot') : null),
                    (tracking ? 'Track on' : 'Track off', Ph.path, tracking ? C.green : C.text, () => Navigator.pop(c, 'track')),
                    ('Flights', Ph.clockCounterClockwise, C.sky, () => Navigator.pop(c, 'flights')),
                    ('Color', Ph.palette, droneColor(cur, live: true), () => Navigator.pop(c, 'color')),
                    ('Rename', Ph.pencilSimple, C.accent, () => Navigator.pop(c, 'rename')),
                    ('Export', Ph.shareFat, C.sky, () => Navigator.pop(c, 'export')),
                    ('Details', Ph.info, C.text, () => Navigator.pop(c, 'details')),
                  ]),
                ),
              ],
            );
          },
        ),
      ),
    ),
  );
}
