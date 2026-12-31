// FLEET: the home node's link counters and every node, as the Tab5's FLEET view; a node's
// page drives it through the dashboard (/api/nodes/<id>/cmd, the same ops as the Tab5).
import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/firmware.dart';
import '../data/link_counters.dart';
import '../data/local_mesh.dart';
import '../data/model.dart';
import '../data/node_ops.dart';
import '../data/recon_gps.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'board_view.dart';
import 'console_view.dart';
import 'feed_view.dart';
import 'firmware_view.dart';
import 'fleet_control_view.dart';
import 'map_edit.dart';
import 'mesh_sensor_page.dart' show openMeshSensor;
import 'mesh_status_view.dart';
import 'metrics_view.dart';
import 'node_dets_view.dart';
import 'node_filters_view.dart';
import 'place_node_page.dart' show placeNode;
import 'shown.dart';
import 'tx_fail_sheet.dart';
import 'watch_view.dart' show detectorOf;
import '../data/desk.dart' show deskBuild, deskName, machineName, thisMachine;

class FleetView extends StatelessWidget {
  const FleetView({super.key});
  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    return ShownBuilder(
      listenable: m,
      builder: (context, _) {
        final nodes = m.nodes.values.toList()..sort((a, b) => a.isHome != b.isHome ? (a.isHome ? -1 : 1) : (a.online != b.online ? (a.online ? -1 : 1) : a.label.compareTo(b.label)));
        final h = m.home;
        final up = h['alive'] != false;
        final car = CarSplit.of(context); // a car's low, wide screen: what there is to open beside the nodes
        final state = Row(
          mainAxisSize: MainAxisSize.min,
          children: [
            Dot(up ? C.green : C.amber, size: 7),
            const SizedBox(width: 6),
            Text(up ? 'Up via ${_via(h['source'])}' : 'Down', style: T.meta.copyWith(color: up ? C.green : C.amber)),
          ],
        );
        final pages = ListenableBuilder(
          listenable: ReconFw.I,
          builder: (context, _) => ActionStrip([
            ('Control', Ph.slidersHorizontal, C.text, () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const FleetControlView()))),
            ('Mesh', Ph.graph, C.text, () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const MeshStatusView()))),
            // the Recon on the link runs older builds than this app carries: said here, no pop-up
            (ReconFw.I.any ? 'Update' : 'Firmware', Ph.lightning, ReconFw.I.any ? C.amber : C.text, () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const FirmwareView()))),
            ('Metrics', Ph.chartBar, C.text, () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const MetricsView()))),
            ('Board', Ph.cpu, C.text, () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const BoardView()))),
            ('Console', Ph.terminalWindow, C.text, () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const ConsoleView()))),
          ]),
        );
        final page = RefreshIndicator(
          color: C.accent,
          onRefresh: App.I.link.fetchState,
          child: ListView(
            padding: const EdgeInsets.only(bottom: 20),
            children: [
              if (h.isNotEmpty) ...[
                // the first on the screen: up under the search bar
                SectionHead('Home link', top: firstHeadTop, trailing: state),
                _HomeLink(h),
              ],
              if (!car) Padding(padding: const EdgeInsets.fromLTRB(16, 10, 16, 0), child: pages),
              SectionHead('Nodes', top: car && h.isEmpty ? firstHeadTop : 20, trailing: Text('${m.nodesOnline} of ${nodes.length} online', style: T.meta)),
              if (nodes.isEmpty) linkEmpty(context, 'No nodes yet', 'Nodes appear once the home node hears them.', icon: Ph.graph),
              for (final (i, n) in nodes.indexed) _NodeCard(n, i),
            ],
          ),
        );
        return car ? CarSplit(side: [pages], child: page) : page;
      },
    );
  }
}

String _cap(String s) => s.isEmpty ? s : s[0].toUpperCase() + s.substring(1);

/// The home link's way in, in words: the board on this machine's USB or Bluetooth, else what
/// the dashboard says (its serial port, MQTT).
String _via(Object? source) => switch ('${source ?? ''}') {
  'usb' => 'USB',
  'ble' => 'Bluetooth',
  '' => '-',
  final s => s,
};

class _NodeCard extends StatelessWidget {
  const _NodeCard(this.n, this.i);
  final FleetNode n;
  final int i;
  @override
  Widget build(BuildContext context) {
    final c = C.hue(n.hue, i);
    final st = n.online ? C.green : (n.silent ? C.amber : C.muted);
    final ota = '${n.ota['state'] ?? ''}';
    final icon = switch (n.kind) {
      'sky-spy' => Ph.drone,
      'wardriver' || 'wardriver gps' => Ph.mapPin,
      'gps' => Ph.gpsFix,
      'recon' => Ph.monitor,
      'OUI SPY' => Ph.broadcast,
      'sensor' => senseIcon, // a mesh sensor node (the mmWave radar kit)
      _ => n.isHome ? Ph.house : Ph.cpu,
    };
    final details = [if (n.fw.isNotEmpty) n.fw, if (n.filters != null && !n.isSensor) '${n.filters} signatures', if (n.peers != null) '${n.peers} peers', if (n.up != null) 'up ${dur(n.up!)}'].join('  ·  ').toUpperCase();
    final updating = ota.isNotEmpty && ota != 'done' && ota != 'failed', lost = n.raw['lost'] == true;
    return Panel(
      padding: const EdgeInsets.fromLTRB(14, 12, 14, 12),
      onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => NodeDetail(id: n.id))),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              IconTile(icon, c, art: n.isSensor ? senseArt : null),
              const SizedBox(width: 12),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Row(
                      children: [
                        Flexible(
                          child: Text(n.label, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.row),
                        ),
                        // (a board just linked has not said what it is in the mesh yet)
                        if (n.isHome || n.role.isNotEmpty) ...[const SizedBox(width: 8), Tag(n.isHome ? 'Home' : _cap(n.role), color: n.isHome ? C.accent : C.muted)],
                      ],
                    ),
                    const SizedBox(height: 3),
                    Row(
                      children: [
                        Text(n.id, style: T.code),
                        const SizedBox(width: 8),
                        Text(_cap(n.kind), style: T.meta),
                      ],
                    ),
                  ],
                ),
              ),
              Column(
                crossAxisAlignment: CrossAxisAlignment.end,
                children: [
                  Row(
                    children: [
                      Dot(st, size: 7),
                      const SizedBox(width: 6),
                      Text(
                        n.online ? 'Online' : (n.silent ? 'Silent' : 'Offline'),
                        style: T.meta.copyWith(color: st, fontWeight: FontWeight.w600),
                      ),
                    ],
                  ),
                  const SizedBox(height: 4),
                  if (n.online && n.rssi != null)
                    Row(
                      children: [
                        Text('${n.rssi}', style: T.code.copyWith(fontSize: 11.5, color: C.rssi(n.rssi))),
                        const SizedBox(width: 4),
                        RssiBar(n.rssi),
                      ],
                    )
                  else if (!n.online)
                    Text(dur(n.age), style: T.code.copyWith(fontSize: 11.5)),
                ],
              ),
            ],
          ),
          // the details on one silk line: build, filters, peers, uptime; alarms as tags
          if (details.isNotEmpty || updating || lost) ...[
            const SizedBox(height: 6),
            Row(
              children: [
                const SizedBox(width: 48),
                Expanded(
                  child: Text(
                    details,
                    maxLines: 1,
                    overflow: TextOverflow.ellipsis,
                    style: T.silk.copyWith(fontSize: 9.5, color: n.filtersFresh == false ? C.amber : C.silk),
                  ),
                ),
                if (updating) ...[const SizedBox(width: 6), Tag('${n.ota['pct'] ?? ''}%', icon: Ph.arrowsClockwise, color: C.accent)],
                if (lost) ...[const SizedBox(width: 6), const Tag('Lost', icon: Ph.warning, color: C.red)],
              ],
            ),
          ],
        ],
      ),
    );
  }
}

/// The home's link in one compact printed line; tap it for the counters.
class _HomeLink extends StatefulWidget {
  const _HomeLink(this.h);
  final Map<String, dynamic> h;
  @override
  State<_HomeLink> createState() => _HomeLinkState();
}

class _HomeLinkState extends State<_HomeLink> {
  bool open = false, clearing = false;

  Widget _pair(String k, String v, {Color c = C.text, IconData? after}) => Row(
    mainAxisSize: MainAxisSize.min,
    children: [
      Text(k.toUpperCase(), style: T.silk.copyWith(fontSize: 9.5)),
      const SizedBox(width: 5),
      // (why it restarted can be a line long: it wraps, it never runs off)
      Flexible(
        child: Text(
          v,
          style: T.code.copyWith(color: c, fontSize: 12.5, fontWeight: FontWeight.w600),
        ),
      ),
      if (after != null) ...[const SizedBox(width: 4), Icon(after, size: 12, color: C.silk)],
    ],
  );

  /// A small printed action on the card; greyed, and untappable, with no [onTap].
  Widget _act(String key, String label, IconData icon, VoidCallback? onTap) => InkWell(
    key: ValueKey(key),
    onTap: onTap,
    borderRadius: BorderRadius.circular(2),
    child: Padding(
      padding: const EdgeInsets.symmetric(horizontal: 2, vertical: 6),
      child: Tag(label, icon: icon, color: onTap == null ? C.faint : C.text),
    ),
  );

  /// The board on this phone's link the counters come from: null when they are the
  /// dashboard's, or another board's.
  LocalMesh? _board(Map<String, dynamic> h) {
    final id = '${h['id'] ?? ''}'.toUpperCase();
    for (final l in [App.I.usb, App.I.ble]) {
      if (l != null && l.link.open && id.isNotEmpty && l.selfId.toUpperCase() == id) return l;
    }
    return null;
  }

  /// Why Clear is greyed for [h] (the counters' board [b]); '' when it is not.
  String _noClear(Map<String, dynamic> h, LocalMesh? b) {
    if (b == null) return "Only for the board on $thisMachine's USB or Bluetooth.";
    if (!TxFail(h).explained) {
      return TxFail(h).ours ? "This board's firmware can't clear them: update its firmware. A restart clears them." : "This board's firmware can't clear them: a restart does.";
    }
    if (!TxFail(h).meshUp) return 'The mesh is off: nothing is counted.';
    return '';
  }

  Future<String?> _clear(LocalMesh b) async {
    setState(() => clearing = true);
    final r = await b.nodeRun(b.selfId, 'count_clear');
    if (mounted) setState(() => clearing = false);
    return r.err;
  }

  /// Clear from the card: a failure said in a toast (the sheet says it under its button).
  Future<void> _clearHere(LocalMesh b) async {
    final e = await _clear(b);
    if (e != null) App.I.m.toast('Counters not cleared: $e');
  }

  void _why(BuildContext context) {
    final h = widget.h, b = _board(h);
    final no = _noClear(h, b);
    txFailSheet(context, live: App.I.m, home: () => App.I.m.home, clear: no.isEmpty ? () => _clear(b!) : null, noClear: no);
  }

  @override
  Widget build(BuildContext context) {
    final h = widget.h;
    final enc = h['enc'] == 1 || h['enc'] == true;
    final meshOff = h['role'] == 'solo'; // mesh switched off: nothing on the air to encrypt
    int n(String k) => (h[k] as num?)?.toInt() ?? 0;
    final bad = n('txf') + n('bad');
    final board = _board(h);
    final canClear = _noClear(h, board).isEmpty && !clearing;
    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
      padding: const EdgeInsets.fromLTRB(14, 10, 10, 10),
      onTap: () => setState(() => open = !open),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Expanded(
                child: Wrap(
                  spacing: 14,
                  runSpacing: 6,
                  children: [
                    _pair('Node', '${h['id'] ?? '-'}'),
                    _pair('Ch', '${h['ch'] ?? '-'}'),
                    _pair('Rate', '${h['rate'] ?? '-'}'.toUpperCase()),
                    _pair('Peers', '${h['n'] ?? '-'}'),
                    _pair('Up', h['up'] is num ? dur(h['up']) : '-'),
                    Row(
                      mainAxisSize: MainAxisSize.min,
                      children: [
                        Icon(meshOff ? Ph.lock : (enc ? PhF.lock : Ph.lockOpen), size: 13, color: meshOff ? C.muted : (enc ? C.green : C.red)),
                        const SizedBox(width: 4),
                        Text(meshOff ? 'MESH OFF' : (enc ? 'ENCRYPTED' : 'PLAINTEXT'), style: T.silk.copyWith(fontSize: 9.5, color: meshOff ? C.muted : (enc ? C.green : C.red))),
                      ],
                    ),
                  ],
                ),
              ),
              if (bad > 0 && !open) ...[const Tag('Errors', color: C.red), const SizedBox(width: 6)],
              Icon(open ? Ph.caretUp : Ph.caretDown, size: 15, color: C.silk),
            ],
          ),
          if (open) ...[
            const SizedBox(height: 10),
            Container(height: 1, color: C.silkLine),
            const SizedBox(height: 10),
            Wrap(
              spacing: 14,
              runSpacing: 6,
              children: [
                _pair('RX', '${n('rx')}'),
                _pair('TX', '${n('tx')}'),
                _pair('Dupes', '${n('dup')}'),
                // what a TX fail is, and why the board refused: its sheet
                GestureDetector(
                  key: const ValueKey('homeLink-txf'),
                  behavior: HitTestBehavior.opaque,
                  onTap: () => _why(context),
                  child: _pair('TX fail', '${n('txf')}', c: n('txf') == 0 ? C.text : C.red, after: Ph.info),
                ),
                _pair('Bad', '${n('bad')}', c: n('bad') == 0 ? C.text : C.red),
                if (h['pend'] != null) _pair('Pending', '${n('pend')}'),
                if (h['lrssi'] != null) _pair('Best nbr', '${h['lrssi']} dBm', c: C.rssi((h['lrssi'] as num?)?.toInt())),
                if (h['heap'] != null) _pair('Heap', '${(n('heap') / 1024).round()} KB'),
                if (h['boots'] != null) _pair('Boots', '${h['boots']}'),
                if (resetReasonText(h['rr']) != null)
                  _pair('Last restart', resetReasonText(h['rr'])!, c: const {'POWERON', 'BROWNOUT', 'PANIC', 'TASK_WDT', 'INT_WDT', 'WDT'}.contains(h['rr']) ? C.amber : C.text),
              ],
            ),
            const SizedBox(height: 6),
            // how long the counters have run; why TX fails, and the counters back to 0 (no restart)
            Row(
              children: [
                Expanded(
                  child: Text(countedText(TxFail(h)).toUpperCase(), key: const ValueKey('homeLink-counted'), style: T.silk.copyWith(fontSize: 9.5)),
                ),
                _act('homeLink-why', 'Why', Ph.info, () => _why(context)),
                const SizedBox(width: 8),
                _act('homeLink-clear', clearing ? 'Clearing' : 'Clear', Ph.eraser, canClear ? () => _clearHere(board!) : null),
              ],
            ),
          ],
        ],
      ),
    );
  }
}

/// The home runs the Recon's firmware (a Recon, or an OUI SPY on its build: the same rb_mesh.cpp):
/// its `rpreset` relays only Axon, Meta, I-PRO and Verkada (data/signatures.dart
/// unifiedHomePresetIds), and its raudio carries no boot-sound byte.
bool homeIsRecon(Model m) => m.nodes.values.any((n) {
  final k = nodeKindOf(n.fw);
  return n.isHome && (isReconKind(k) || isOuispyUnified(k));
});
const nodeHues = [0, 25, 45, 90, 140, 175, 195, 220, 260, 285, 310, 335];

class NodeDetail extends StatefulWidget {
  const NodeDetail({super.key, required this.id});
  final String id;
  @override
  State<NodeDetail> createState() => _NodeDetailState();
}

class _NodeDetailState extends State<NodeDetail> {
  bool locating = false;

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final dash = App.I.link;
    return ReconPage(
      title: 'Node',
      actions: const [],

      body: ListenableBuilder(
        listenable: m,
        builder: (context, _) {
          final n = m.nodes[widget.id];
          if (n == null) return const Empty('Not in the fleet', body: 'This node is not in the fleet any more.', icon: Ph.graph);
          final c = C.hue(n.hue);
          final st = n.online ? C.green : (n.silent ? C.amber : C.muted);
          final cfg = n.cfg;
          final named = Row(
            children: [
              IconTile(n.isHome ? Ph.house : (n.isSensor ? senseIcon : Ph.cpu), c, size: 48, art: n.isSensor && !n.isHome ? senseArt : null),
              const SizedBox(width: 14),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(n.label, style: T.title),
                    const SizedBox(height: 4),
                    Row(
                      children: [
                        Dot(st, size: 7),
                        const SizedBox(width: 6),
                        // wraps on a narrow screen, never runs off it
                        Flexible(
                          child: Text(
                            n.online
                                ? ['Online', n.isHome ? 'home' : n.role, n.kind].where((w) => w.isNotEmpty).join(' · ')
                                : '${n.silent ? 'Silent' : 'Offline'} for ${dur(n.age)}',
                            style: T.meta.copyWith(color: st),
                          ),
                        ),
                      ],
                    ),
                  ],
                ),
              ),
            ],
          );
          final rename = Btn(
            'Rename',
            icon: Ph.pencilSimple,
            expand: true,
            onTap: () async {
              final v = await askText(context, 'Name this node', n.alias);
              if (v != null) dash.nodeSet(n.id, {'alias': v});
            },
          );
          final color = Btn('Color', icon: Ph.palette, color: c, expand: true, onTap: () => _color(n));
          // a mesh sensor node: its readings, its page (mesh_sensor_page.dart)
          final readings = n.isSensor ? Btn('Its readings', icon: senseIcon, color: C.person, expand: true, onTap: () => openMeshSensor(context, n.id)) : null;
          final rest = [
            // everything it detected: the newest few here, all of it a tap away (node_dets_view.dart)
            NodeDetsSection(key: ValueKey('nodeDets:${n.id}'), id: n.id),
            // what it looks for, right under what it detected (node_filters_view.dart)
            if (detectorOf(n) != null) SignaturesSection(key: ValueKey('nodeSigs:${n.id}'), id: n.id),
            // a sensor node has no buzzer: its LED says how it is, and on or off is all there is
            if (n.isSensor)
              Group(
                title: 'Its LED',
                children: [
                  _toggle(
                    Ph.lightbulb,
                    'LED',
                    'Purple while someone is there, dim blue while it is on the mesh, slow amber while it hears no other node',
                    n.led,
                    (v) => dash.nodeCmd(n.id, 'audio', {'buzzer': 0, 'led': v ? 1 : 0}),
                  ),
                ],
              )
            else
            Group(
              title: 'On a detection',
              children: [
                _toggle(
                  Ph.speakerHigh,
                  'Buzzer',
                  'Beeps each time it detects something',
                  n.buzzer,
                  (v) => dash.nodeCmd(n.id, 'audio', {'buzzer': v ? 1 : 0, 'led': n.led == 0 ? 0 : 1, if (n.boot != null) 'boot': n.boot}),
                ),
                _toggle(
                  Ph.lightbulb,
                  'Alert LED',
                  'Its LED flashes each time it detects something',
                  n.led,
                  (v) => dash.nodeCmd(n.id, 'audio', {'buzzer': n.buzzer == 1 ? 1 : 0, 'led': v ? 1 : 0, if (n.boot != null) 'boot': n.boot}),
                ),
                if (!homeIsRecon(m))
                  _toggle(
                    Ph.musicNotes,
                    'Boot sound',
                    n.boot == null ? 'The power-on tune (update its firmware to switch it)' : 'The power-on tune and the ready jingle',
                    n.boot ?? 1,
                    (v) => dash.nodeCmd(n.id, 'audio', {'buzzer': n.buzzer == 1 ? 1 : 0, 'led': n.led == 0 ? 0 : 1, 'boot': v ? 1 : 0}),
                  ),
              ],
            ),
            Group(
              title: 'Actions',
              children: [
                Tile(
                  icon: Ph.lightbulb,
                  color: C.cyan,
                  title: 'Identify',
                  subtitle: Text('Blinks its LED for 10 seconds', style: T.meta),
                  onTap: () => dash.nodeCmd(n.id, 'identify', {'secs': 10}),
                ),
                // (a sensor node has no buzzer: it flashes its LED amber instead)
                Tile(
                  icon: n.isSensor ? Ph.lightbulb : Ph.speakerHigh,
                  color: C.amber,
                  title: n.isSensor ? 'Flash three times' : 'Beep three times',
                  onTap: () => dash.nodeCmd(n.id, 'locate', {'mode': 1}),
                ),
                Tile(
                  icon: Ph.gpsFix,
                  color: C.orange,
                  title: locating ? 'Stop locating' : 'Locate',
                  subtitle: Text(
                    n.isSensor
                        ? (locating ? 'Flashing amber until you stop it' : 'Flashes its LED amber until you stop it, to find it')
                        : (locating ? 'Beeping until you stop it' : 'Beeps until you stop it, to find it'),
                    style: T.meta.copyWith(color: locating ? C.orange : null),
                  ),
                  trailing: locating ? const Dot(C.orange) : null,
                  onTap: () {
                    setState(() => locating = !locating);
                    dash.nodeCmd(n.id, 'locate', {'mode': locating ? 2 : 0});
                  },
                ),
                Tile(icon: Ph.arrowsClockwise, color: C.green, title: 'Read status', onTap: () => dash.nodeCmd(n.id, 'status')),
                Tile(
                  icon: Ph.lightning,
                  color: C.accent,
                  title: 'Firmware',
                  subtitle: Text('Runs ${fwNames[nodeKindOf(n.fw)] ?? 'detector'}. Update it or turn it into another', style: T.meta),
                  onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => FirmwareView(node: n.id))),
                ),
                Tile(
                  icon: Ph.gpsFix,
                  color: C.me,
                  title: deskBuild ? "Place here with this $deskName's location" : 'Place here with $machineName GPS',
                  subtitle: Text(
                    deskBuild ? 'Where this $deskName is, with its accuracy, before it is saved' : 'A precise fix where you stand, with its accuracy, before it is saved',
                    style: T.meta,
                  ),
                  onTap: () => placeHere(context, n),
                ),
                Tile(
                  icon: Ph.mapPin,
                  color: n.isSensor ? C.person : C.accent,
                  title: n.hasPos ? 'Move it on the map' : 'Place it on the map',
                  subtitle: Text(
                    n.isSensor ? 'Slide the map under the cross to where it stands, then swing its cone the way it faces' : 'Slide the map under the cross to where it stands',
                    style: T.meta,
                  ),
                  onTap: () => placeNode(context, n.id),
                ),
                if (n.isSensor && n.hasPos)
                  Tile(
                    icon: Ph.compass,
                    color: C.person,
                    title: n.aim == null ? 'Aim its cone (not aimed yet)' : 'Aim its cone (facing ${n.aim!.round()}°)',
                    subtitle: Text('Drag a finger the way its face looks: the cone, to scale, swings round to it', style: T.meta),
                    onTap: () => placeNode(context, n.id, aim: true),
                  ),
                ListenableBuilder(
                  listenable: Listenable.merge([Carry.I, ReconGps.I, Board.I]),
                  builder: (context, _) {
                    // the board on this phone's link (a Recon, or an OUI SPY on the Blue firmware)
                    // gets the phone's GPS, and carries the nodes riding with it: they need no phone
                    final b = Board.I, linked = b.local && b.unified;
                    final way = keepWay(
                      n.id,
                      board: linked ? b.nodeId : '',
                      phoneGps: ReconGps.I.wants,
                      carried: Carry.I.carrying(n.id),
                      rideKnown: linked && b.ctl.rideKnown,
                      riders: b.ctl.riders,
                      rideMax: b.ctl.rideMax,
                    );
                    switch (way) {
                      // these two say how it is placed, not what it cannot do: no grey (Tile.off)
                      case KeepWay.gps:
                        return Tile(
                          icon: Ph.personSimpleWalk,
                          color: C.me,
                          title: "Gets $thisMachine's GPS",
                          subtitle: Text("Linked to $thisMachine, so it has its GPS already. The nodes riding with it go where it goes.", style: T.meta),
                          trailing: Dot(C.me),
                        );
                      case KeepWay.ownGps:
                        // what the Recon says it uses: 'onboard' only with a fix of its own now
                        final uses = ReconGps.I.reconUses;
                        // its receiver in words from the TLM (satellites, signal), '' from older firmware
                        final says = b.ctl.gpsOnbWords;
                        final (String title, String sub, Color col) = switch (uses) {
                          'onboard' => ('Uses its own GPS: fixed', 'Its onboard GPS${says.isEmpty ? '' : ' ($says)'} puts it on the map and the mesh (Settings > Recon GPS). The nodes riding with it go where it goes.', C.green),
                          'none' => ('Uses its own GPS: no fix yet', '${says.isEmpty ? 'Its onboard GPS is still looking' : 'Its onboard GPS: $says'} (Settings > Recon GPS); it goes on the map with its first fix. The nodes riding with it go where it goes.', C.amber),
                          _ => ('Uses its own GPS', 'Set to its onboard GPS in Settings > Recon GPS. The nodes riding with it go where it goes.', C.muted),
                        };
                        return Tile(
                          icon: Ph.personSimpleWalk,
                          color: col,
                          title: title,
                          subtitle: Text(sub, style: T.meta),
                          trailing: Dot(col),
                        );
                      case KeepWay.riding:
                        return Tile(
                          icon: Ph.personSimpleWalk,
                          color: C.me,
                          title: 'Riding with ${b.who}',
                          subtitle: Text(
                            b.ctl.rideKept
                                ? 'Placed where ${b.who} is, on its map and the mesh, with or without $thisMachine'
                                : 'Placed where ${b.who} is, but not kept over a restart: its storage is full',
                            style: T.meta.copyWith(color: C.me),
                          ),
                          trailing: Dot(C.me),
                          onTap: () => b.send(ReconCmd.rideDel(n.id)),
                        );
                      case KeepWay.ride:
                        return Tile(
                          icon: Ph.personSimpleWalk,
                          color: C.muted,
                          title: 'Ride with ${b.who}',
                          subtitle: Text('Goes where ${b.who} goes: placed by its GPS on its map and the mesh, with or without $thisMachine', style: T.meta),
                          onTap: () => b.send(ReconCmd.rideAdd(n.id)),
                        );
                      case KeepWay.rideFull:
                        return Tile(
                          off: true,
                          icon: Ph.personSimpleWalk,
                          color: C.muted,
                          title: 'Ride with ${b.who}',
                          subtitle: Text('${b.ctl.rideMax} ride with ${b.who} already: take one off first', style: T.meta),
                        );
                      case KeepWay.carry:
                        break;
                    }
                    final mine = Carry.I.carrying(n.id);
                    return Tile(
                      icon: Ph.personSimpleWalk,
                      color: mine ? C.me : C.muted,
                      title: mine ? 'Stop carrying' : 'Carry with $thisMachine',
                      subtitle: Text(
                        mine
                            ? Carry.I.info
                            : deskBuild
                            ? "This $deskName's location positions the node while the app is open"
                            : "This $machineName's GPS positions the node while it is open",
                        style: T.meta.copyWith(color: mine ? C.me : null),
                      ),
                      trailing: mine ? Dot(C.me) : null,
                      onTap: () => mine ? Carry.I.stop(n.id) : Carry.I.start(n.id),
                    );
                  },
                ),
                Tile(
                  icon: Ph.trash,
                  color: C.red,
                  title: "Clear this node's detections",
                  titleColor: C.red,
                  subtitle: Text('Everything ${n.label} detected goes from the feed, alerts and map', style: T.meta),
                  onTap: () => clearDetsAsk(context, node: n.id),
                ),
                Tile(
                  icon: Ph.power,
                  color: C.red,
                  title: 'Reboot',
                  titleColor: C.red,
                  onTap: () async {
                    if (await confirm(context, 'Reboot ${n.label}?', 'It restarts and drops off the mesh for a few seconds.', yes: 'Reboot')) {
                      dash.nodeCmd(n.id, 'reboot');
                    }
                  },
                ),
              ],
            ),
            Group(
              title: 'Status',
              children: [
                KV('Node ID', n.id, monoValue: true),
                if (n.fw.isNotEmpty) KV('Firmware', n.fw, monoValue: true),
                if (n.ch != null) KV('Mesh channel', '${n.ch}'),
                if (n.filters != null && !n.isSensor) KV('Signatures', '${n.filters}${n.filtersFresh == false ? '\nNot the list the dashboard has' : ''}', color: n.filtersFresh == false ? C.amber : C.text),
                if (n.rssi != null) KV('Link to home', '${n.rssi} dBm', color: C.rssi(n.rssi)),
                if (n.lrssi != null) KV('Best neighbour', '${n.lrssi} dBm', color: C.rssi(n.lrssi)),
                if (n.peers != null) KV('Peers', '${n.peers}'),
                if (n.up != null) KV('Uptime', dur(n.up!)),
                if (resetReasonText(n.tlm['rr'] ?? cfg['rr']) case final why?)
                  KV('Last restart', '$why${(n.tlm['boots'] ?? cfg['boots']) != null ? '\nBoot ${n.tlm['boots'] ?? cfg['boots']}' : ''}'),
                if (n.heap != null) KV('Free heap', '${(n.heap! / 1024).round()} KB'),
                if (cfg['mode'] != null) KV('Mode', '${cfg['mode']}${cfg['locked'] == 1 ? ', burned in' : ''}'),
                if (cfg['key'] != null) KV('Fleet key', cfg['key'] == 1 ? 'Set (fp ${cfg['kfp'] ?? '?'})' : 'None', color: cfg['key'] == 1 ? C.green : C.red),
                if (n.hasPos) KV('Placed at', '${n.lat!.toStringAsFixed(5)}, ${n.lon!.toStringAsFixed(5)}', monoValue: true),
                if (n.ota.isNotEmpty) _OtaRow(n.ota),
              ],
            ),
            Group(
              title: 'Notes',
              children: [
                Tile(
                  icon: Ph.notePencil,
                  color: C.soft,
                  title: '${n.raw['notes'] ?? ''}'.isEmpty ? 'Add a note' : '${n.raw['notes']}',
                  subtitle: Text('${n.raw['notes'] ?? ''}'.isEmpty ? 'Where it is, who has it, what it is for' : 'Tap to edit', style: T.meta),
                  onTap: () async {
                    final v = await askText(context, 'Notes for ${n.label}', '${n.raw['notes'] ?? ''}', maxLines: 5);
                    if (v != null) dash.nodeSet(n.id, {'notes': v});
                  },
                ),
              ],
            ),
            Group(
              title: 'Security',
              edge: n.raw['lost'] == true ? C.red : null,
              children: [
                Tile(
                  icon: n.raw['lost'] == true ? Ph.checkCircle : Ph.warning,
                  color: n.raw['lost'] == true ? C.green : C.amber,
                  title: n.raw['lost'] == true ? 'Found (clear lost)' : 'Report lost',
                  subtitle: Text(
                    n.raw['lost'] == true ? 'Reported lost: the fleet drops it and reports it if it shows up' : 'Every node drops it and reports it if it shows up again',
                    style: T.meta.copyWith(color: n.raw['lost'] == true ? C.red : null),
                  ),
                  onTap: () => _lost(n),
                ),
                Tile(
                  icon: Ph.eraser,
                  color: C.red,
                  title: 'Wipe',
                  titleColor: C.red,
                  subtitle: Text('Erases its key, settings, signatures, logs and firmware', style: T.meta),
                  onTap: () => _wipe(n),
                ),
                if (!n.flagOnline)
                  Tile(
                    icon: Ph.trash,
                    color: C.red,
                    title: 'Forget',
                    titleColor: C.red,
                    subtitle: Text('Off the fleet list and the map (it comes back if it is heard)', style: T.meta),
                    onTap: () => _forget(n),
                  ),
              ],
            ),
            if (n.nbr.isNotEmpty)
              Group(
                title: 'Mesh neighbours',
                children: [
                  for (final s in n.nbr)
                    Padding(
                      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 12),
                      child: Row(
                        children: [
                          Dot(C.hue(m.nodes[s.node]?.hue), size: 9),
                          const SizedBox(width: 10),
                          Expanded(child: Text(m.nodeName(s.node), style: T.row)),
                          // every entry is heard first-hand; rssi 0 = no sniffed reading
                          Text('${s.age.round()} s ago', style: T.meta),
                          const SizedBox(width: 10),
                          Text(s.rssi < 0 ? '${s.rssi} dBm' : '? dBm', style: T.code.copyWith(color: s.rssi < 0 ? C.rssi(s.rssi) : C.muted, fontSize: 12.5)),
                          const SizedBox(width: 6),
                          RssiBar(s.rssi < 0 ? s.rssi : null),
                        ],
                      ),
                    ),
                ],
              ),
          ];
          // a car's low, wide screen: which node it is beside all it has
          if (CarSplit.of(context)) {
            return CarSplit(
              side: [named, ?readings, rename, color],
              child: ListView(padding: const EdgeInsets.only(bottom: 16), children: rest),
            );
          }
          return ListView(
            padding: const EdgeInsets.only(bottom: 30),
            children: [
              Padding(padding: const EdgeInsets.fromLTRB(20, 4, 20, 4), child: named),
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 14, 16, 0),
                child: Row(
                  children: [
                    Expanded(child: rename),
                    const SizedBox(width: 8),
                    Expanded(child: color),
                  ],
                ),
              ),
              if (readings != null) Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 0), child: readings),
              ...rest,
            ],
          );
        },
      ),
    );
  }

  Future<void> _lost(FleetNode n) async {
    final lost = n.raw['lost'] != true;
    var note = '';
    if (lost) {
      final v = await askText(context, 'Report ${n.label} lost?', '', hint: 'Optional note');
      if (v == null) return;
      note = v;
    } else if (!await confirm(context, 'Clear ${n.label} as lost?', 'The fleet takes it back.', yes: 'Found', color: C.green)) {
      return;
    }
    final e = await reportLost(n.id, lost, note: note);
    if (e != null) App.I.m.toast(e);
  }

  Future<void> _wipe(FleetNode n) async {
    final want = 'WIPE ${n.id}';
    if (await askTyped(
      context,
      'Wipe ${n.label}?',
      'Its fleet key, settings, signatures, logs and firmware are erased${n.isHome ? '' : ' over the mesh'}. It will not work again until it is reflashed over USB.',
      want,
    )) {
      App.I.link.nodeCmd(n.id, 'wipe', {'confirm': want});
    }
  }

  Future<void> _forget(FleetNode n) async {
    if (!await confirm(context, 'Forget ${n.label}?', 'It leaves the fleet list and the map. Its detections stay; it comes back if it is heard again.', yes: 'Forget')) {
      return;
    }
    final e = await forgetNode(n.id);
    if (e != null) {
      App.I.m.toast(e);
    } else if (mounted) {
      Navigator.of(context).pop();
    }
  }

  Widget _toggle(IconData i, String t, String sub, int? v, ValueChanged<bool> f) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 6, 10, 6),
    child: Row(
      children: [
        IconTile(i, v == 1 ? C.accent : C.muted),
        const SizedBox(width: 12),
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(t, style: T.item),
              const SizedBox(height: 2),
              Text(v == null ? '$sub. State not reported yet.' : sub, style: T.meta),
            ],
          ),
        ),
        Switch(value: v == 1, onChanged: f),
      ],
    ),
  );
  void _color(FleetNode n) => showSheet(
    context: context,
    builder: (c) => SafeArea(
      child: Padding(
        padding: const EdgeInsets.all(18),
        child: Wrap(
          spacing: 14,
          runSpacing: 14,
          children: [
            for (final h in nodeHues)
              GestureDetector(
                onTap: () {
                  App.I.link.nodeSet(n.id, {'color': h});
                  Navigator.pop(c);
                },
                child: Container(
                  width: 40,
                  height: 40,
                  decoration: BoxDecoration(
                    color: C.hue(h),
                    shape: BoxShape.circle,
                    border: Border.all(color: C.bg, width: 3),
                  ),
                ),
              ),
          ],
        ),
      ),
    ),
  );
}

/// A node's last (or current) firmware update, with its progress while it runs.
class _OtaRow extends StatelessWidget {
  const _OtaRow(this.o);
  final Map<String, dynamic> o;
  @override
  Widget build(BuildContext context) {
    final st = '${o['state'] ?? '-'}';
    final pct = (o['pct'] as num?)?.toInt() ?? 0;
    final live = st == 'offered' || st == 'sending';
    final err = '${o['err'] ?? ''}';
    final c = switch (st) {
      'done' => C.green,
      'failed' => C.red,
      _ => live ? C.accent : C.amber,
    };
    return Padding(
      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 11),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              SizedBox(width: 124, child: Text('LAST UPDATE', style: T.silk)),
              Expanded(
                child: Text(
                  [
                    live ? (st == 'offered' ? 'starting' : 'updating') : st,
                    '$pct%',
                    if (o['kbps'] is num && (o['kbps'] as num) > 0) '${o['kbps']} kbps',
                    if (o['direct'] == 1) 'direct',
                    if (err.isNotEmpty) err,
                  ].join('  ·  '),
                  style: T.body.copyWith(color: c),
                ),
              ),
            ],
          ),
          if (live || st == 'failed') ...[
            const SizedBox(height: 8),
            ClipRRect(
              borderRadius: BorderRadius.circular(2),
              child: LinearProgressIndicator(value: pct.clamp(0, 100) / 100, minHeight: 4, color: c),
            ),
          ],
        ],
      ),
    );
  }
}

/// A dangerous op's confirm: the button only works once [want] is typed exactly.
Future<bool> askTyped(BuildContext context, String title, String body, String want) async {
  final ok = await showDialog<bool>(
    context: context,
    builder: (c) => WithController(
      builder: (c, ctl) => StatefulBuilder(
        builder: (c, set) {
          final match = ctl.text.trim().toUpperCase() == want;
          return AskBox(
            title: Text(title),
            content: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(body, style: T.body),
                const SizedBox(height: 14),
                Text('TYPE $want TO CONFIRM', style: T.silk.copyWith(color: C.red)),
                const SizedBox(height: 6),
                TextField(
                  controller: ctl,
                  autofocus: true,
                  textCapitalization: TextCapitalization.characters,
                  style: const TextStyle(fontFamily: mono, color: C.text),
                  decoration: InputDecoration(hintText: want),
                  onChanged: (_) => set(() {}),
                ),
              ],
            ),
            actions: [
              TextButton(
                onPressed: () => Navigator.pop(c, false),
                child: const Text('Cancel', style: TextStyle(color: C.muted)),
              ),
              TextButton(
                onPressed: match ? () => Navigator.pop(c, true) : null,
                child: Text(
                  'Wipe',
                  style: TextStyle(color: match ? C.red : C.faint, fontWeight: FontWeight.w600),
                ),
              ),
            ],
          );
        },
      ),
    ),
  );
  return ok ?? false;
}
