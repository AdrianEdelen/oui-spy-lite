// A device's full record (/api/devices/<mac>?flat=1, the Tab5's detail page): what it
// broadcast, who heard it, companions, its group; name it, note it, group it, mute it. A device
// the phone knows only from the all-radio capture (PCAP) or its probe requests (PCAP > Probes)
// has what those heard: its signal and time, its radio and kind of address, what its advert says
// it is (ble_adv.dart), its packets and the networks it asked for.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../data/lookup.dart';
import '../data/ble_adv.dart';
import '../data/blue_modes.dart';
import '../data/capture.dart';
import '../data/dashboard.dart';
import '../data/ds_ours.dart';
import '../data/dronescout.dart' show DroneScout;
import '../data/odid.dart' show dsPing;
import '../data/mesh_sensors.dart' show senseNodeOf;
import '../data/export.dart';
import '../data/probe_intel.dart' show bandsText;
import '../data/probes.dart';
import '../data/tri.dart';
import '../data/watch.dart';
import '../main.dart';
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'common.dart';
import 'drone_kit_view.dart';
import 'export_sheet.dart';
import 'follow_view.dart' show FollowPanel, setKnownDevice;
import 'foxhunt_view.dart' show startDeviceHunt;
import 'hunt_stop.dart';
import 'map_layers.dart' show MapPrefs, noFixWhy;
import 'map_view.dart';
import 'mesh_sensor_page.dart' show MeshSensorPage;
import 'proximity_view.dart';
import 'tri_view.dart';
import 'watch_view.dart';
import '../data/desk.dart' show thisMachine;

class DeviceDetail extends StatefulWidget {
  const DeviceDetail({super.key, required this.mac});
  final String mac;
  @override
  State<DeviceDetail> createState() => _DeviceDetailState();
}

class _DeviceDetailState extends State<DeviceDetail> {
  Map<String, dynamic>? d;
  bool loading = true;
  String? what; // what it is when it is a detection (common.dart detectionWhat): never "Unknown device"
  TriCal? cal; // its calibration, when it has one
  bool calKnown = false;

  @override
  void initState() {
    super.initState();
    // looked up once as the page opens (it goes through the feed and the wardrive's devices)
    what = detectionWhat(widget.mac, maker: Lookup.I.vendor(widget.mac) ?? '', deep: true);
    _load();
  }

  Future<void> _load() async {
    _loadCal();
    final r = await App.I.link.device(widget.mac);
    if (!mounted) return;
    setState(() {
      d = r;
      loading = false;
      // again with the name its record gives (a rule may go by it)
      what = detectionWhat(widget.mac, name: '${r?['name'] ?? ''}', maker: Lookup.I.vendor(widget.mac) ?? '', deep: true) ?? what;
    });
  }

  Future<void> _loadCal() async {
    final t = await fetchTriModel();
    if (!mounted) return;
    setState(() {
      calKnown = t != null;
      cal = t?.devices[widget.mac];
    });
  }

  Future<void> _calibrate() async {
    final t = App.I.m.targets[widget.mac];
    final near = MapPrefs.triOn && t != null && t.triOk ? LatLng(t.triLat, t.triLon) : null; // only with Triangulation on
    final c = await calibrateDevice(context, widget.mac, near: near);
    if (c != null) _loadCal();
  }

  Future<void> _resetCal() async {
    if (!await confirm(context, 'Reset calibration?', 'This device goes back to the generic model.', yes: 'Reset')) return;
    final ok = await resetCalibration(widget.mac);
    App.I.m.toast(ok ? 'calibration reset' : "didn't reset");
    _loadCal();
  }

  Future<void> _clear() async {
    final n = App.I.m.dets.where((x) => x.mac == widget.mac).length;
    if (!await confirm(
      context,
      'Clear its detections?',
      'Every stored detection of ${widget.mac}${n > 0 ? ' ($n in the feed)' : ''} is deleted${App.I.link is Dashboard ? ' on the dashboard' : ' from $thisMachine'}. Its name, notes and group stay.',
      yes: 'Clear',
    )) {
      return;
    }
    final r = await clearDetections(App.I.link, App.I.m, mac: widget.mac);
    App.I.m.toast(r == null ? "didn't clear" : '$r detection${r == 1 ? '' : 's'} cleared');
    _load();
  }

  Future<void> _rename() async {
    // (the hunt's rows, FIND IT and the Foxhunter panel name it the same way: common.dart)
    if (await askRenameDevice(context, widget.mac)) _load();
  }

  Future<void> _notes() async {
    final v = await askText(context, 'Notes', '${d?['notes'] ?? ''}', maxLines: 4);
    if (v == null) return;
    await App.I.link.setNotes(widget.mac, v);
    _load();
  }

  Future<void> _group() async {
    final groups = [for (final g in (d?['groups'] as List? ?? const [])) (g as Map).cast<String, dynamic>()];
    final cur = (d?['group'] as Map?)?['name'];
    final pick = await showSheet<Object>(
      context: context,
      builder: (c) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            const SectionHead('Group'),
            for (final g in groups)
              ListTile(
                leading: Icon(g['name'] == cur ? PhF.checkCircle : Ph.folderSimple, color: g['name'] == cur ? C.accent : C.muted),
                title: Text('${g['name']}'),
                trailing: Text('${g['n']} devices', style: T.meta),
                onTap: () => Navigator.pop(c, g['id']),
              ),
            ListTile(
              leading: Icon(Ph.plus, color: C.accent),
              title: Text('New group', style: TextStyle(color: C.accent)),
              onTap: () => Navigator.pop(c, 'new'),
            ),
            if (cur != null)
              ListTile(
                leading: const Icon(Ph.minus, color: C.red),
                title: const Text('Take out of group', style: TextStyle(color: C.red)),
                onTap: () => Navigator.pop(c, 'out'),
              ),
          ],
        ),
      ),
    );
    if (pick == null || !mounted) return;
    if (pick == 'new') {
      final n = await askText(context, 'New group', '');
      if (n == null || n.isEmpty) return;
      await App.I.link.groupNew(n, widget.mac);
    } else if (pick == 'out') {
      final id = (d?['group'] as Map?)?['id'] ?? groups.where((g) => g['name'] == cur).firstOrNull?['id'];
      if (id is int) await App.I.link.groupRemove(id, widget.mac);
    } else if (pick is int) {
      await App.I.link.groupAdd(pick, widget.mac);
    }
    _load();
  }

  @override
  Widget build(BuildContext context) {
    // someone a mesh sensor caught: its sensor's page, never this one (no radio to show, hunt,
    // find, watch or calibrate). common.dart openDevice goes there; this catches any other way in
    final sensor = senseNodeOf(widget.mac);
    if (sensor != null) return MeshSensorPage(node: sensor);
    final m = App.I.m;
    return ReconPage(
      maxWidth: deskPageW,
      title: 'DEVICE',
      actions: [
        IconButton(
          onPressed: _load,
          icon: const Icon(Ph.arrowsClockwise, color: C.silk, size: 20),
        ),
      ],

      body: ListenableBuilder(
        // the capture and the probe requests too: a device only they heard has what they said
        listenable: Listenable.merge([m, Capture.I, Probes.I, App.I.s]),
        builder: (context, _) {
          final car = CarSplit.of(context);
          final t = m.targets[widget.mac];
          final last = m.dets.where((x) => x.mac == widget.mac).firstOrNull;
          final cap = CapSeen.of(widget.mac); // its packets in the capture (PCAP)
          final probe = Probes.I.devices[widget.mac]; // its probe requests (PCAP > Probes)
          final adv = cap?.adv;
          final air = _airRows(cap, probe);
          final alias = m.aliasOf(widget.mac);
          final name = '${d?['name'] ?? ''}'.isNotEmpty ? '${d!['name']}' : _first([m.nameOf(widget.mac), ...?cap?.names]);
          // a random Bluetooth address has no maker: whatever its prefix looks like
          final bleRandom = cap != null && cap.ble && cap.random;
          final vendor = bleRandom ? '' : _first([_row('MAC vendor'), _rowOf(air, 'MAC vendor')]);
          final randomMac = vendor == 'random address' || bleRandom || (probe?.random ?? false) || (cap != null && cap.wifi && Lookup.randomMac(widget.mac));
          final macKey = widget.mac.toUpperCase();
          final muted = m.muted.contains(macKey);
          final known = App.I.s.knownDevices.contains(macKey);
          final mine = App.I.s.followMine.contains(macKey);
          final group = (d?['group'] as Map?)?['name'] ?? m.groupOf[widget.mac];
          final dom = _first([t?.dom ?? '', last?.dom ?? '', cap?.dom ?? '', if (probe != null) 'wifi']);
          final type = t?.type ?? last?.type ?? '';
          final drone = type == 'RID';
          final heard = [t?.last ?? 0.0, last?.ts ?? 0.0, cap?.last ?? 0.0, probe?.last ?? 0.0].reduce(math.max);
          final live = heard > 0 && m.now - heard < 60;
          final rssi = t?.best ?? last?.rssi ?? cap?.rssi ?? probe?.rssi;
          // a detection is what it is (its reason, a drone maker's catch a drone), never "Unknown device"
          final raw = t?.descr.isNotEmpty == true ? t!.descr : last?.descr ?? '';
          final why = raw.isNotEmpty ? whatOf(raw) : (what ?? detectionWhat(widget.mac) ?? '');
          // with none of those: what its advert says it is (a tracker, the kind of device, whose
          // it is), what it looks like, its maker, at least its radio; "Unknown device" only for
          // a device nothing heard
          final kind = drone ? 'Remote ID drone' : (dom == 'ble' ? 'Bluetooth device' : (dom == 'wifi' ? 'Wi-Fi device' : ''));
          final title = [alias, name, why, adv?.what ?? '', adv?.appearanceName ?? '', vendor, kind].firstWhere(
            (x) => x.isNotEmpty && x != 'not registered' && x != 'random address',
            orElse: () => drone ? 'Remote ID drone' : 'Unknown device',
          );
          // what the advert says beside the title ("Nearby Info: an iPhone, iPad, Mac or Apple Watch nearby")
          final says = adv == null || adv.says.isEmpty ? '' : adv.says.firstWhere((x) => x.what == title, orElse: () => adv.says.first).line;
          final sub = [
            if (alias.isNotEmpty && name.isNotEmpty) 'calls itself "$name"',
            if (title != why && why.isNotEmpty) why,
            if (says.isNotEmpty && says != title && says != why) says,
          ].join('  ·  ');
          final c = drone ? C.hot : C.dom(dom);
          final trail = TriTrails.I.of(widget.mac);
          // a DroneScout bridge (its ping heard by a board or this phone): ours, or not
          final ours = dsIsOurs(widget.mac);
          final bridge = ours || dsPing(raw) || dsPing(title) || DroneScout.I.bridgeSeen.containsKey(widget.mac);
          // the part's label: what it is, its address, what kind of radio
          final label = Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(title, style: T.title.copyWith(fontSize: car ? 20 : 24)),
              if (sub.isNotEmpty) ...[const SizedBox(height: 3), Text(sub, style: T.meta.copyWith(fontSize: 13))],
              const SizedBox(height: 10),
              Row(
                children: [
                  Icon(domIcon(dom, drone: drone), size: 15, color: c),
                  const SizedBox(width: 7),
                  Flexible(
                    child: FittedBox(
                      fit: BoxFit.scaleDown,
                      alignment: Alignment.centerLeft,
                      child: SelectableText(widget.mac, style: T.code.copyWith(fontSize: 13.5, color: C.soft)),
                    ),
                  ),
                ],
              ),
              const SizedBox(height: 10),
              Wrap(
                spacing: 6,
                runSpacing: 6,
                children: [
                  Tag(drone ? 'Remote ID' : (dom == 'ble' ? 'Bluetooth' : (dom == 'wifi' ? 'Wi-Fi' : '?')), color: c),
                  if (type.isNotEmpty && !drone) Tag(type),
                  if (randomMac) const Tag('Random MAC', color: C.amber),
                  if (group != null && '$group'.isNotEmpty) Tag('$group', color: C.orange),
                  if (mine) const Tag('Mine', color: C.green),
                  if (known) const Tag('Known', color: C.teal),
                  if (muted) const Tag('Muted', color: C.red),
                ],
              ),
            ],
          );
          // the reading right now
          final reading = car
              ? ReadoutStrip([('Signal', rssi == null ? '-' : '$rssi', C.rssi(rssi)), ('Heard', heard == 0 ? '-' : (live ? 'now' : agoText(heard)), live ? C.green : C.text)])
              : Panel(
                  margin: const EdgeInsets.fromLTRB(16, 16, 16, 4),
                  padding: EdgeInsets.zero,
                  edge: live ? C.green : null,
                  child: IntrinsicHeight(
                    child: Row(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        Expanded(
                          child: Padding(
                            padding: const EdgeInsets.fromLTRB(14, 12, 10, 12),
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Text('SIGNAL', style: T.silk),
                                const SizedBox(height: 6),
                                Row(
                                  crossAxisAlignment: CrossAxisAlignment.end,
                                  children: [
                                    Text(rssi == null ? '-' : '$rssi', style: T.num.copyWith(color: C.rssi(rssi))),
                                    const SizedBox(width: 4),
                                    Padding(
                                      padding: const EdgeInsets.only(bottom: 4),
                                      child: Text('dBm', style: T.meta),
                                    ),
                                    const Spacer(),
                                    Padding(padding: const EdgeInsets.only(bottom: 6), child: RssiBar(rssi)),
                                  ],
                                ),
                              ],
                            ),
                          ),
                        ),
                        Container(width: 1, color: C.silkLine),
                        Expanded(
                          child: Padding(
                            padding: const EdgeInsets.fromLTRB(14, 12, 10, 12),
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Text('LAST HEARD', style: T.silk),
                                const SizedBox(height: 6),
                                Row(
                                  children: [
                                    if (live) ...[const Dot(C.green, size: 7), const SizedBox(width: 7)],
                                    Flexible(
                                      child: Text(heard == 0 ? '-' : (live ? 'now' : ago(heard)), style: T.num.copyWith(color: live ? C.green : C.text)),
                                    ),
                                  ],
                                ),
                                const SizedBox(height: 2),
                                Text(heard == 0 ? '' : clock(heard, date: true), style: T.code.copyWith(fontSize: 11)),
                              ],
                            ),
                          ),
                        ),
                      ],
                    ),
                  ),
                );
          // what you can do with it: one printed strip, one color
          final acts = ListenableBuilder(
            listenable: Watch.I,
            builder: (_, _) {
              final r = Rule('MAC', widget.mac.replaceAll(':', ''), title);
              final watched = Watch.I.has(r);
              return ActionStrip([
                (alias.isEmpty ? 'Name' : 'Rename', Ph.pencilSimple, C.text, _rename),
                ('Group', Ph.folderSimple, C.text, _group),
                ('Notes', Ph.notePencil, C.text, _notes),
                (
                  watched ? 'Watched' : 'Watch',
                  watched ? PhF.eye : Ph.eye,
                  watched ? C.accent : C.text,
                  () async {
                    if (watched) return Watch.I.remove([r]);
                    await addRule(context, t: 'MAC', id: widget.mac, d: title);
                  },
                ),
                (
                  known ? 'Known' : 'Mark known',
                  known ? PhF.checkCircle : Ph.shieldCheck,
                  known ? C.teal : C.text,
                  () => setKnownDevice(widget.mac, !known),
                ),
                (
                  muted ? 'Muted' : 'Alerts',
                  muted ? Ph.bellSlash : Ph.bell,
                  muted ? C.red : C.text,
                  () {
                    m.toggleMute(widget.mac);
                    App.I.s.muted = Set<String>.from(m.muted);
                    App.I.s.save();
                  },
                ),
              ]);
            },
          );
          // a DroneScout bridge: called ours here (the user: "when we hear it, we can call it
          // ours, with a button"); ours, the Drones tab's top line says whether it is on
          final oursKey = !bridge
              ? null
              : Btn(
            ours ? 'Ours' : 'This is ours',
            key: const ValueKey('dsOurs'),
            icon: ours ? PhF.checkCircle : Ph.checkCircle,
            color: ours ? C.green : C.accent,
            expand: true,
            onTap: () => dsSetOurs(widget.mac, !ours),
          );
          // where a device from the lists breaks out into its hunt (the user: "if we select
          // a device from the list we can break out into foxhunt"): HUNT IT, the raccoon,
          // hunts it on the board here and opens the foxhunt map on it, back to this page
          // (HUNTING, green, while the board hunts it); greyed, and why, while no board here
          // can hunt. FIND IT (the hunt by its signal: proximity_view.dart), and STOP HUNT
          // while hunted, with the rest under it
          final hunt = ListenableBuilder(
            listenable: Board.I,
            builder: (context, _) {
              final hunted = reconHunts(widget.mac), can = canHunt();
              return Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Btn(
                    hunted ? 'Hunting it' : 'Hunt it',
                    key: const ValueKey('deviceHunt'),
                    art: huntArt,
                    color: hunted ? C.green : C.accent,
                    expand: true,
                    onTap: () => startDeviceHunt(context, widget.mac, title: title),
                  ),
                  // no board that hunts: the same map, the app hunting it itself
                  if (!can) ...[
                    const SizedBox(height: 6),
                    Text(
                      'No board hunts here: the foxhunt map hunts it with what $thisMachine and its mesh hear of it.',
                      key: const ValueKey('deviceAppHunt'),
                      style: T.meta.copyWith(fontSize: 12.5, height: 1.35),
                    ),
                  ],
                  const SizedBox(height: 8),
                  ActionStrip([
                    (
                      'Find it',
                      Ph.crosshairSimple,
                      C.accent,
                      () => Navigator.of(context).push(
                        MaterialPageRoute(
                          builder: (_) => ProximityView(mac: widget.mac, title: title),
                        ),
                      ),
                    ),
                    if (hunted) ('Stop hunt', Ph.stop, C.red, () => stopHunt(name: title)),
                    ('Calibrate', Ph.target, C.text, _calibrate),
                    ('Export', Ph.shareFat, C.text, () => exportDetectedDevice(context, widget.mac, title)),
                    ('Clear', Ph.trash, C.red, _clear),
                  ]),
                ],
              );
            },
          );
          // where it is
          final where = [
            if ((t != null && t.triOk) || trail.isNotEmpty) ...[
              SectionHead(
                'Position',
                trailing: t != null && t.triOk
                    ? Text(
                        '±${t.triErr.round()} m${t.triRough ? ' rough' : ''}${m.now - t.triTs > 60 ? '  ${ago(t.triTs)}' : ''}'.toUpperCase(),
                        style: T.silk.copyWith(color: m.now - t.triTs > 60 ? C.muted : (t.triRough ? C.amber : C.green)),
                      )
                    : Text('LAST FIX ${ago(trail.last.ts).toUpperCase()}', style: T.silk),
              ),
              Panel(
                padding: EdgeInsets.zero,
                margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                child: SizedBox(
                  height: 220,
                  child: MiniMap(
                    center: t != null && t.triOk ? LatLng(t.triLat, t.triLon) : LatLng(trail.last.lat, trail.last.lon),
                    zoom: 17,
                    layers: [
                      // its trail: the fixes this session, oldest faintest
                      if (trail.length > 1)
                        lineLayer(
                          [
                            Polyline(points: [for (final p in trail) LatLng(p.lat, p.lon)], color: C.teal.withValues(alpha: 0.55), strokeWidth: 2),
                          ],
                        ),
                      if (trail.isNotEmpty)
                        CircleLayer(
                          circles: [
                            for (final (i, p) in trail.indexed)
                              CircleMarker(
                                point: LatLng(p.lat, p.lon),
                                radius: 2.5,
                                color: C.teal.withValues(alpha: 0.25 + 0.6 * (i + 1) / trail.length),
                              ),
                          ],
                        ),
                      if (t != null && t.triOk)
                        CircleLayer(
                          circles: [
                            CircleMarker(
                              point: LatLng(t.triLat, t.triLon),
                              radius: t.triErr,
                              useRadiusInMeter: true,
                              color: (t.triRough ? C.amber : C.green).withValues(alpha: 0.16),
                              borderColor: t.triRough ? C.amber : C.green,
                              borderStrokeWidth: 1.5,
                            ),
                          ],
                        ),
                      nodeMarkers(),
                    ],
                  ),
                ),
              ),
            ],
            // no fix lately: what the phone had to go on, so "why is it on that line" has an answer
            if (t != null && !t.triOk && t.triHeardTs > 0 && m.now - t.triHeardTs < 120) ...[
              if (trail.isEmpty) SectionHead('Position', trailing: Text('NOT TRIANGULATED', style: T.silk.copyWith(color: C.amber))),
              Panel(
                padding: const EdgeInsets.fromLTRB(14, 12, 14, 12),
                margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                child: Text(noFixWhy(m, t, Board.I.nodeId), style: T.meta.copyWith(fontSize: 13, color: C.soft)),
              ),
            ],
          ];
          // who hears it, what comes with it, and everything it said
          final more = [
            // the drone this address is (the Detector caught the drone itself), or the
            // drone kits it is part of
            DeviceKitSection(mac: widget.mac),
            if (t != null && t.seen.isNotEmpty)
              Group(
                title: 'Heard by',
                trailing: Text('${t.seen.length} ${t.seen.length == 1 ? 'node' : 'nodes'}', style: T.silk),
                children: [
                  for (final (i, s) in t.seen.indexed)
                    Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
                      child: Row(
                        children: [
                          Dot(C.hue(m.nodes[s.node]?.hue, i), size: 8),
                          const SizedBox(width: 10),
                          Expanded(child: Text(m.nodeName(s.node), style: T.row.copyWith(fontSize: 14.5))),
                          if (i == 0 && t.seen.length > 1) ...[Tag('Closest', color: C.accent), const SizedBox(width: 10)],
                          Text(
                            '${s.rssi}',
                            style: T.code.copyWith(color: C.rssi(s.rssi), fontSize: 13, fontWeight: FontWeight.w600),
                          ),
                          const SizedBox(width: 6),
                          RssiBar(s.rssi),
                        ],
                      ),
                    ),
                ],
              ),
            // following us, staying around, or passing (follow_view.dart), and "This is mine"
            FollowPanel(mac: widget.mac),
            if (!car) ...where,
            if (calKnown)
              Group(
                title: 'Calibration',
                trailing: cal == null ? null : Text('CALIBRATED', style: T.silk.copyWith(color: C.green)),
                children: [
                  Padding(
                    padding: const EdgeInsets.fromLTRB(16, 12, 8, 12),
                    child: Row(
                      children: [
                        Expanded(
                          child: Text(
                            cal == null
                                ? 'Generic model: its position can be off by several metres. Put it somewhere you can point to on the map, then Calibrate.'
                                : 'Calibrated: ${calText(cal!)}.',
                            style: T.meta.copyWith(fontSize: 13, color: cal == null ? C.muted : C.soft),
                          ),
                        ),
                        if (cal != null)
                          TextButton(
                            onPressed: _resetCal,
                            child: const Text(
                              'Reset',
                              style: TextStyle(color: C.red, fontWeight: FontWeight.w600),
                            ),
                          ),
                      ],
                    ),
                  ),
                ],
              ),
            if ('${d?['notes'] ?? ''}'.isNotEmpty)
              Group(
                title: 'Notes',
                children: [
                  Padding(
                    padding: const EdgeInsets.all(16),
                    child: Text('${d!['notes']}', style: T.body),
                  ),
                ],
              ),
            if (loading)
              const Padding(
                padding: EdgeInsets.all(30),
                child: Center(child: CircularProgressIndicator()),
              )
            else if (d == null && air.isEmpty)
              const Empty('No record', body: 'Nothing stored for this device yet.', icon: Ph.cloudSlash)
            else
              Group(
                title: 'Over the air',
                children: [
                  for (final r in (d?['rows'] as List? ?? const []))
                    if (r is List && r.length >= 2 && '${r[0]}' != 'Heard by') KV('${r[0]}', '${r[1]}', color: _rowColor('${r[0]}')),
                  // what the capture heard it say that its record has not
                  for (final (k, v) in air)
                    if (_row(k).isEmpty) KV(k, v, color: _rowColor(k)),
                  // supplementary signals: they back up an OUI hit, they never detect alone
                  if (supportingSigns(App.I.m.targets[widget.mac]?.info) case final s when s.isNotEmpty) KV('Supporting', s.join('\n'), color: C.green),
                  // the advert as heard, a structure a line
                  if (adv != null) KV('Raw advert', adv.hexLines, monoValue: true, color: C.soft),
                ],
              ),
            if (cap != null) _packets(cap, asks: probe == null),
            if (probe != null) _probes(probe),
            if ((d?['companions'] as List?)?.isNotEmpty == true)
              Group(
                title: 'Turns up with',
                children: [
                  for (final c in d!['companions'] as List)
                    InkWell(
                      onTap: () => openDevice(context, '${c['mac']}'),
                      child: Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
                        child: Row(
                          children: [
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  Text('${c['label'] ?? c['mac']}', maxLines: 1, overflow: TextOverflow.ellipsis, style: T.row.copyWith(fontSize: 14.5)),
                                  const SizedBox(height: 2),
                                  Text('${c['mac']}', style: T.code),
                                ],
                              ),
                            ),
                            Text(
                              '${c['together']} / ${c['occasions']}',
                              style: T.code.copyWith(color: C.soft, fontWeight: FontWeight.w600),
                            ),
                            const SizedBox(width: 6),
                            const Icon(Ph.caretRight, size: 14, color: C.silkMark),
                          ],
                        ),
                      ),
                    ),
                ],
              ),
          ];
          // a car's low, wide screen: what it is and what can be done with it beside the rest
          if (car) {
            return CarSplit(
              side: [label, reading, hunt, acts, ?oursKey],
              child: ListView(padding: const EdgeInsets.fromLTRB(0, 8, 0, 16), children: [...where, ...more]),
            );
          }
          const at = EdgeInsets.fromLTRB(16, 8, 16, 0);
          return RefreshIndicator(
            color: C.accent,
            onRefresh: _load,
            child: ListView(
              padding: const EdgeInsets.only(bottom: 30),
              children: [
                Padding(padding: const EdgeInsets.fromLTRB(20, 4, 20, 0), child: label),
                reading,
                Padding(padding: at, child: acts),
                if (oursKey != null) Padding(padding: at, child: oursKey),
                Padding(padding: at, child: hunt),
                ...more,
              ],
            ),
          );
        },
      ),
    );
  }

  /// A value from the record's rows ('' if it has none).
  String _row(String k) {
    for (final r in (d?['rows'] as List? ?? const [])) {
      if (r is List && r.length >= 2 && '${r[0]}' == k) return '${r[1]}';
    }
    return '';
  }

  Color _rowColor(String k) => switch (k) {
    'MAC vendor' => C.amber,
    'Broadcast name' || 'SSID' || 'Looks for' || 'Advertises' => C.accent,
    _ => C.text,
  };

  /// The first of [xs] with something in it ('' for none).
  static String _first(Iterable<String> xs) => xs.firstWhere((x) => x.isNotEmpty, orElse: () => '');

  /// [k]'s value in [rows] ('' when it has none).
  static String _rowOf(List<(String, String)> rows, String k) => rows.where((r) => r.$1 == k).firstOrNull?.$2 ?? '';

  /// What the capture and the probe requests heard it say, for "Over the air" (a row its record
  /// has wins): a Bluetooth device's advert read out and its kind of address; a Wi-Fi device's
  /// own networks (an access point's), bands and kind of address; its maker, when its address
  /// is one a maker registered. Empty when neither heard it.
  List<(String, String)> _airRows(CapSeen? cap, ProbeDev? probe) {
    final mac = widget.mac;
    final r = <(String, String)>[];
    if (cap != null && cap.ble) {
      r.addAll(cap.adv?.rows() ?? const []);
      // a board that sends no advert bytes still sends the name
      if (cap.adv == null && cap.names.isNotEmpty) r.add(('Broadcast name', cap.names.join(', ')));
      r.add(('Address', bleAddressKind(mac, random: cap.random)));
      if (!cap.random) r.add(('MAC vendor', Lookup.I.vendor(mac) ?? 'not registered'));
    } else if ((cap != null && cap.wifi) || probe != null) {
      if (cap != null && cap.names.isNotEmpty) r.add(('SSID', cap.names.join(', ')));
      // the bands it was heard on, by the capture and in its probe requests
      final bands =
          (probe?.bands ?? 0) | (cap?.bands.contains('2.4 GHz') == true ? ProbeDev.band24 : 0) | (cap?.bands.contains('5 GHz') == true ? ProbeDev.band5 : 0);
      if (bandsText(bands).isNotEmpty) r.add(('Band', bandsText(bands)));
      final rnd = Lookup.randomMac(mac);
      r.add(('Address', rnd ? 'Randomised: the device hides its real address' : 'Public: the maker registered it, it never changes'));
      if (!rnd) r.add(('MAC vendor', Lookup.I.vendor(mac) ?? 'not registered'));
    }
    return r;
  }

  /// [m]'s entries the most first, each with how many times ("HomeNet  4x"); [none] names the
  /// empty key.
  static String _times(Map<String, int> m, {String none = ''}) {
    final e = m.entries.toList()..sort((a, b) => b.value.compareTo(a.value));
    return [for (final x in e) '${x.key.isEmpty ? none : x.key}${x.value > 1 ? '  ${x.value}x' : ''}'].join('\n');
  }

  /// Its packets in the capture (the newest lines the phone keeps): how many, of what kinds,
  /// how strong, how long, when; a Wi-Fi device's channels, the networks it asks for ([asks]:
  /// unless its probe requests below have them all) and whom it talks to; the newest few, as the
  /// PCAP list shows them.
  Widget _packets(CapSeen c, {required bool asks}) {
    final n = c.pkts.length;
    return Group(
      title: 'Captured',
      trailing: Text('$n PACKET${n == 1 ? '' : 'S'}', style: T.silk),
      children: [
        KV('Kinds', _times({for (final e in c.kinds.entries) e.key.toUpperCase(): e.value})),
        if (c.wifi && c.chans.isNotEmpty) KV('Channels', (c.chans.toList()..sort()).join(', ')),
        if (asks && c.asks.isNotEmpty) KV('Asks for', _times(c.asks, none: 'any network'), color: C.accent),
        if (c.talksTo.isNotEmpty) KV('Talks to', [for (final e in (c.talksTo.entries.toList()..sort((a, b) => b.value.compareTo(a.value))).take(4)) e.key].join('\n'), monoValue: true),
        KV('Best signal', '${c.best} dBm', color: C.rssi(c.best)),
        KV('Length', c.minLen == c.maxLen ? '${c.maxLen} B' : '${c.minLen}-${c.maxLen} B'),
        KV('First heard', clock(c.first)),
        KV('Last heard', clock(c.last)),
        for (final p in c.pkts.take(8)) _PktLine(p),
      ],
    );
  }

  /// The probe requests it sent (PCAP > Probes): the networks it asked for, the most first. What
  /// it asked for, nothing to hunt: this page's hunt is this device, by its MAC (Foxhunt above).
  Widget _probes(ProbeDev p) => Group(
    title: 'Probe requests',
    trailing: Text('${p.count} PROBE${p.count == 1 ? '' : 'S'}', style: T.silk),
    children: [
      KV('Looks for', p.ssids.isEmpty ? 'Any network (it named none)' : _times(p.ssids), color: C.accent),
      if (p.rssi != null) KV('Best signal', '${p.rssi} dBm', color: C.rssi(p.rssi)),
      if (p.first > 0) KV('First heard', clock(p.first, date: true)),
      if (p.last > 0) KV('Last heard', clock(p.last, date: true)),
    ],
  );
}

/// One of its packets on a line, as the PCAP list has it: when, what kind (a Wi-Fi frame's
/// receiver after it), its signal and its length.
class _PktLine extends StatelessWidget {
  const _PktLine(this.p);
  final Pkt p;

  @override
  Widget build(BuildContext context) {
    final to = p.radio == 'ble' || p.da.isEmpty ? '' : (p.da == 'FF:FF:FF:FF:FF:FF' ? 'BROADCAST' : p.da);
    final ts = MediaQuery.textScalerOf(context);
    return Padding(
      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 8),
      child: Row(
        children: [
          Text(clock(p.ts), style: T.code.copyWith(fontSize: 11.5)),
          const SizedBox(width: 12),
          Expanded(
            // a long kind and its receiver shrink to fit, never cut short
            child: FittedBox(
              fit: BoxFit.scaleDown,
              alignment: Alignment.centerLeft,
              child: Text.rich(
                TextSpan(
                  children: [
                    TextSpan(text: p.type.toUpperCase(), style: T.silk.copyWith(color: C.text, fontSize: 10.5)),
                    if (to.isNotEmpty) TextSpan(text: '  \u2192 $to', style: T.code.copyWith(fontSize: 11, color: C.soft)),
                  ],
                ),
                maxLines: 1,
                softWrap: false,
              ),
            ),
          ),
          const SizedBox(width: 8),
          SizedBox(
            width: 58 * ts.scale(11) / 11,
            child: Text('${p.rssi} dBm', maxLines: 1, textAlign: TextAlign.right, style: T.code.copyWith(fontSize: 11, color: C.rssi(p.rssi))),
          ),
          SizedBox(
            width: 46 * ts.scale(11) / 11,
            child: Text('${p.len} B', maxLines: 1, textAlign: TextAlign.right, style: T.code.copyWith(fontSize: 11)),
          ),
        ],
      ),
    );
  }
}
