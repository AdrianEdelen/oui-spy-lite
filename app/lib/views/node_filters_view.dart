// A node's signatures: what its Detector looks for (data/signatures.dart; the firmware calls
// them filters, the screens never do). One page for every node with a Detector. It opens from the
// node's page in Fleet, and for the board on the phone from Board and its Detector setup. Its
// tabs fit the screen; a long list scrolls inside its own box.
// - List: each signature in words, how many of the node's detections it caught (a tap opens
//   them), and taking it off. Read off the node (RFL: the board's own `filters`, the mesh's
//   `rfilters`; the dashboard's record) and checked against the list the node says it has (fcrc).
// - Presets: on and off on the board on the phone running the Recon's firmware (`det preset`, its
//   state in `det`); added one at a time elsewhere (its own console's `preset`, the home's
//   `rpreset` over the mesh). The ones a node cannot take are greyed, with why.
// - Add: one signature, of the types the node can use (the others greyed, with why).
// - Same as: the phone's watch list (Detect > Signatures), or another node's list.
// The Detector's list alone: Flock-You's own prefixes are in its panel on Board while it runs
// (FlockPrefixes, recon_ctl_view.dart); the Detector catches Flock cameras with its signatures.
import 'dart:async';
import 'dart:typed_data';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart' show Board, BoardFamily;
import '../data/dashboard.dart' show Dashboard;
import '../data/filter_undo.dart';
import '../data/local_mesh.dart';
import '../data/model.dart';
import '../data/recon_ctl.dart' show ReconCmd;
import '../data/signatures.dart';
import '../data/watch.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'fleet_view.dart' show homeIsRecon;
import 'node_dets_view.dart' show NodeDetsFeed, NodeDetsView, nodeStore;
import 'watch_view.dart' show detectorOf;

final _crcTable = List<int>.generate(256, (n) {
  var c = n;
  for (var k = 0; k < 8; k++) {
    c = (c & 1) != 0 ? 0xEDB88320 ^ (c >> 1) : c >> 1;
  }
  return c;
});

/// The standard CRC-32 (zlib.crc32, what the firmware reports as fcrc).
int crc32(Uint8List b) {
  var c = 0xFFFFFFFF;
  for (final x in b) {
    c = _crcTable[(c ^ x) & 0xFF] ^ (c >> 8);
  }
  return (c ^ 0xFFFFFFFF) & 0xFFFFFFFF;
}

/// A signature list's CRC as a node reports it: 8 upper-case hex digits.
String filtersCrc(List<Map<String, dynamic>> fs) => crc32(encodeFilters(fs)).toRadixString(16).toUpperCase().padLeft(8, '0');

/// A node's signature list as this phone last read it (null: never read).
Future<(List<Map<String, dynamic>>?, double?)> nodeFilterList(String id) => _NodeFiltersViewState.listOf(id);

/// A list as RFL or the dashboard give it, as rows: {t, id, d}.
List<Map<String, dynamic>> sigRows(Object? o) => [
  for (final f in (o is List ? o : const []))
    if (f is Map) {'t': '${f['t'] ?? ''}'.toUpperCase(), 'id': '${f['id'] ?? ''}', 'd': '${f['d'] ?? ''}'},
];

/// Node [id]'s signatures as this phone last read them, at once: null when never read, or on the
/// dashboard (whose record is fetched).
List<Map<String, dynamic>>? nodeSigsNow(String id) {
  if (App.I.link is! LocalMesh) return null;
  final fs = nodeStore().filters;
  final l = fs[id] ?? fs[id.toUpperCase()];
  return l == null ? null : sigRows(l);
}

/// Opens node [id]'s signatures on [tab] (list, presets, add, same, flock).
Future<void> openSignatures(BuildContext context, String id, {String tab = 'list'}) =>
    Navigator.of(context).push(MaterialPageRoute(builder: (_) => NodeFiltersView(id: id, tab: tab)));

/// A node as its signatures go: what it is, and how the app reaches it.
class SigNode {
  SigNode(this.id);
  final String id;

  FleetNode? get n {
    final m = App.I.m;
    return m.nodes[id] ?? m.nodes.values.where((x) => x.id.toUpperCase() == id.toUpperCase()).firstOrNull;
  }

  /// It is the board on the phone's own link: its console takes the commands.
  bool get local {
    final self = (App.I.local?.selfId ?? '').toUpperCase();
    return self.isNotEmpty && self == id.toUpperCase();
  }

  /// The board on the phone running the Recon's firmware: its presets go on and off
  /// (`det preset`), and its running mode is known.
  bool get board => local && Board.I.unified;

  /// What it runs (FleetNode.kind); the board on the phone before the fleet lists it, by its own.
  String get kind {
    final k = n?.kind;
    if (k != null) return k;
    if (board) return Board.I.family == BoardFamily.recon ? 'recon' : 'OUI SPY';
    return 'detector';
  }

  /// It runs the Recon's firmware (a Recon, or an OUI SPY on its build).
  bool get unified => kind == 'recon' || kind == 'OUI SPY';

  /// It has a Detector, so signatures are for it.
  bool get detects => n == null ? board : detectorOf(n!) != null;

  /// Its Detector is known not to run (the board on the phone in another mode): it lists and
  /// takes no signatures now.
  bool get idle => board && (Board.I.reportedIdle || (Board.I.modeId.isNotEmpty && Board.I.modeId != 'detector'));

  /// Its presets reach it on its own console: the board on the phone, or the dashboard's home.
  bool get console => local || (App.I.link is Dashboard && (n?.isHome ?? false));

  /// The fleet's home, by name.
  String get homeName {
    for (final x in App.I.m.nodes.values) {
      if (x.isHome) return x.label;
    }
    return 'The home';
  }

  /// Every preset, with whether it can go on this node and why not.
  List<PresetOffer> get presets => presetOffers(unified: unified, onPhone: console, homeUnified: homeIsRecon(App.I.m), home: homeName);

  /// The presets on now, by name: known for the board on the phone only (its `det` status).
  List<String> get presetsOn => !board
      ? const []
      : [
          for (final (id, name) in allPresets)
            if (Board.I.ctl.presetOn(id)) name,
        ];
}

/// The local watch list and the connected Detector are independent.
class ConnectedPresets extends StatefulWidget {
  const ConnectedPresets({super.key});

  @override
  State<ConnectedPresets> createState() => _ConnectedPresetsState();
}

class _ConnectedPresetsState extends State<ConnectedPresets> {
  Timer? _timer;

  bool get _active {
    final b = Board.I;
    return b.attached && b.unified && b.nodeId.isNotEmpty && SigNode(b.nodeId).local && b.modeId == 'detector';
  }

  void _refresh() {
    if (mounted && _active) Board.I.detStatus();
  }

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addPostFrameCallback((_) => _refresh());
    _timer = Timer.periodic(const Duration(seconds: 5), (_) => _refresh());
  }

  @override
  void dispose() {
    _timer?.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Board.I,
    builder: (context, _) {
      if (!_active) return const SizedBox.shrink();
      final b = Board.I, id = b.nodeId;
      final presets = b.ctl.det['presets'];
      final trackers = presets is Map ? presets['trackers'] : null;
      final label = SigNode(id).n?.label ?? b.named;
      return Group(
        title: 'Connected detector',
        children: [
          Tile(
            key: const ValueKey('connectedPresets'),
            icon: Ph.fingerprint,
            title: presets is Map ? '$label · ${b.ctl.detFilters} signatures' : label,
            subtitle: Text(
              trackers is bool ? 'Trackers ${trackers ? "on" : "off"} · Board presets are separate from this device’s watch list.' : 'Waiting for board presets',
              style: T.meta,
            ),
            onTap: () => openSignatures(context, id, tab: 'presets'),
          ),
        ],
      );
    },
  );
}

/// A node's page's Signatures: how many it has, the presets on, and the way to the page. For nodes
/// with a Detector only.
class SignaturesSection extends StatefulWidget {
  const SignaturesSection({super.key, required this.id});
  final String id;
  @override
  State<SignaturesSection> createState() => _SignaturesSectionState();
}

class _SignaturesSectionState extends State<SignaturesSection> {
  late final s = SigNode(widget.id);

  @override
  void initState() {
    super.initState();
    // the board on the phone says its presets in its Detector's status
    if (s.board) WidgetsBinding.instance.addPostFrameCallback((_) => Board.I.detStatus());
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Board.I,
    builder: (context, _) {
      final n = s.n;
      final read = nodeSigsNow(widget.id);
      final ctl = Board.I.ctl;
      final count = s.board && !s.idle && ctl.det.isNotEmpty ? ctl.detFilters : (read?.length ?? n?.filters);
      final on = s.presetsOn;
      return Group(
        title: 'Signatures',
        children: [
          Tile(
            key: const ValueKey('nodeSigs'),
            icon: Ph.fingerprint,
            color: C.violet,
            title: count == null ? 'What it looks for' : '$count signature${count == 1 ? '' : 's'}',
            subtitle: Text(
              s.idle
                  ? 'Its Detector is not running'
                  : on.isNotEmpty
                  ? '${on.join(', ')} on'
                  : 'Presets, single signatures, and what each one caught',
              style: T.meta.copyWith(color: s.idle ? C.amber : null),
            ),
            onTap: () => openSignatures(context, widget.id),
          ),
        ],
      );
    },
  );
}

class NodeFiltersView extends StatefulWidget {
  const NodeFiltersView({super.key, required this.id, this.tab = 'list'});
  final String id;

  /// The tab it opens on: list, presets, add, same, flock.
  final String tab;
  @override
  State<NodeFiltersView> createState() => _NodeFiltersViewState();
}

class _NodeFiltersViewState extends State<NodeFiltersView> {
  late final s = SigNode(widget.id);

  /// The node's detections: what each of its signatures caught.
  late final dets = NodeDetsFeed(widget.id);
  late String tab = widget.tab;
  List<Map<String, dynamic>>? list; // null = not read yet
  double? readAt;
  bool busy = false;
  Timer? _poll, _tick;
  int _pollLeft = 0;
  String _addT = 'OUI';
  final _addId = TextEditingController(), _addD = TextEditingController();
  String? _addErr;

  bool get _usb => App.I.link is LocalMesh;

  @override
  void initState() {
    super.initState();
    _load().then((_) {
      if (mounted && !s.idle && (list == null || s.board)) _read();
    });
    // the board on the phone: its presets and its mode, kept fresh while the page is up
    if (s.board) {
      WidgetsBinding.instance.addPostFrameCallback((_) => Board.I.detStatus());
      _tick = Timer.periodic(const Duration(seconds: 5), (_) => Board.I.detStatus());
    }
  }

  @override
  void dispose() {
    _poll?.cancel();
    _tick?.cancel();
    dets.dispose();
    _addId.dispose();
    _addD.dispose();
    super.dispose();
  }

  /// A node's list as the backend holds it now (null when never read).
  static Future<(List<Map<String, dynamic>>?, double?)> listOf(String id) async {
    if (App.I.link is LocalMesh) return (nodeSigsNow(id), null);
    final j = await App.I.dash.getJson('/api/nodes/$id');
    final n = j is Map ? j['node'] : null;
    if (n is! Map || n['filters'] is! List) return (null, null);
    return (sigRows(n['filters']), (n['filters_ts'] as num?)?.toDouble());
  }

  Future<void> _load() async {
    final (l, ts) = await listOf(widget.id);
    if (!mounted) return;
    final changed = l != null && (list == null || ts != readAt || filtersCrc(l) != filtersCrc(list!) || l.length != list!.length);
    if (changed) {
      _pollLeft = 0;
      _poll?.cancel();
    }
    setState(() {
      if (l != null) list = l;
      readAt = ts ?? (changed ? clockNow() : readAt);
    });
  }

  /// Asks the node for its list, then watches for the answer (from afar it comes over the mesh).
  Future<void> _read() async {
    setState(() => busy = true);
    await App.I.link.nodeCmd(widget.id, 'filters_get');
    if (!mounted) return;
    setState(() => busy = false);
    _pollLeft = 15;
    _poll?.cancel();
    _poll = Timer.periodic(const Duration(seconds: 2), (_) {
      if (--_pollLeft <= 0) _poll?.cancel();
      _load();
    });
    _load();
  }

  Future<bool> _send(String op, List<Map<String, dynamic>> fs) async {
    setState(() => busy = true);
    final r = await App.I.link.nodeCmd(widget.id, op, {'filters': fs});
    final ok = r != null && r['ok'] != false;
    if (!mounted) return ok;
    setState(() => busy = false);
    if (ok) _read();
    return ok;
  }

  String get _label => s.n?.label ?? widget.id;

  Future<void> _remove(Map<String, dynamic> f) async {
    if (!await confirm(context, 'Take this signature off?', '${sigName(f)}${'${f['d']}'.trim().isNotEmpty ? ' (${sigText(f)})' : ''} comes off $_label.', yes: 'Take off')) {
      return;
    }
    await _send('filters_del', [
      {'t': f['t'], 'id': f['id'], 'd': ''},
    ]);
  }

  Future<void> _add() async {
    final (r, err) = Rule.parse(_addT, _addId.text, _addD.text);
    setState(() => _addErr = err);
    if (r == null) return;
    final fresh = await FilterUndo.I.newOn([widget.id], [r.filter]);
    if (await _send('filters_add', [r.filter])) {
      FilterUndo.I.record(fresh, '${sigName(r.filter)} added on ${App.I.m.nodeName(widget.id)}');
    }
    if (!mounted) return;
    _addId.clear();
    _addD.clear();
  }

  Future<void> _fromWatch() async {
    final fs = [for (final r in Watch.I.rules.where((r) => r.forNodes)) r.filter];
    if (fs.isEmpty) {
      App.I.m.toast('the watch list has nothing a node can hold');
      return;
    }
    if (!await confirm(
      context,
      'Make it the watch list?',
      "$_label's ${list?.length ?? 'current'} signatures are replaced with the ${fs.length} on Detect > Signatures.",
      yes: 'Replace',
      color: C.violet,
    )) {
      return;
    }
    await _send('filters_set', fs);
  }

  Future<void> _fromNode(FleetNode other) async {
    var (fs, _) = await listOf(other.id);
    if (!mounted) return;
    if (fs == null) {
      App.I.m.toast("reading ${other.label}'s signatures first; pick it again when they arrive");
      App.I.link.nodeCmd(other.id, 'filters_get');
      return;
    }
    if (fs.isEmpty) {
      App.I.m.toast('${other.label} has no signatures');
      return;
    }
    if (!await confirm(context, 'Make it the same as ${other.label}?', "$_label's signatures are replaced with ${other.label}'s ${fs.length}.", yes: 'Replace', color: C.violet)) {
      return;
    }
    await _send('filters_set', fs);
  }

  /// The other nodes with a Detector, to copy one's list.
  Future<void> _pickNode() async {
    final others = [
      for (final x in App.I.m.nodes.values)
        if (x.id.toUpperCase() != widget.id.toUpperCase() && detectorOf(x) != null) x,
    ]..sort((a, b) => a.label.toLowerCase().compareTo(b.label.toLowerCase()));
    final pick = await showSheet<FleetNode>(
      context: context,
      builder: (c) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            const SectionHead('Same as which node?'),
            for (final x in others)
              Tile(
                icon: x.isHome ? Ph.house : Ph.cpu,
                color: C.violet,
                title: x.label,
                subtitle: Text([if (x.filters != null) '${x.filters} signatures', x.kind].join('  ·  '), style: T.meta),
                onTap: () => Navigator.pop(c, x),
              ),
          ],
        ),
      ),
    );
    if (pick != null && mounted) await _fromNode(pick);
  }

  Future<void> _preset(PresetOffer o) async {
    if (!o.ok || busy) return;
    setState(() => busy = true);
    if (s.board) {
      final wantOn = !Board.I.ctl.presetOn(o.id);
      final res = await Board.I.detSetPresetChecked(o.id, wantOn);
      if (!res.ok) {
        final msg = res.err ?? 'Board rejected the change';
        App.I.m.toast(msg.contains('not the running mode') ? 'Switch board to Detector mode first' : '${o.name} not changed: $msg');
      } else {
        App.I.m.toast('${o.name} turned ${wantOn ? 'on' : 'off'}');
      }
      await Board.I.detStatus();
    } else {
      await App.I.link.nodeCmd(widget.id, 'preset', {'name': o.id});
    }
    if (!mounted) return;
    setState(() => busy = false);
    _read(); // its list with the preset's signatures on or off
  }

  Future<void> _removeAll() async {
    if (!await confirm(context, 'Take every signature off?', '${Board.I.whoCap} then detects nothing until a preset or a signature goes back on.', yes: 'Take off')) return;
    setState(() => busy = true);
    final res = await Board.I.detClearFiltersChecked();
    if (!res.ok) {
      App.I.m.toast('Could not clear signatures: ${res.err ?? 'board busy'}');
    } else {
      App.I.m.toast('All board signatures removed');
    }
    await Board.I.detStatus();
    if (!mounted) return;
    setState(() => busy = false);
    _read();
  }

  Future<void> _runDetector() async {
    await Board.I.switchMode('detector');
    // its list once the Detector is up
    Timer(const Duration(seconds: 3), () {
      if (mounted) _read();
    });
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    return ListenableBuilder(
      listenable: Listenable.merge([m, Board.I, dets]),
      builder: (context, _) {
        final n = s.n;
        // a board link: the RFL lands in the store without a notification; picked up on any tick
        if (_usb) {
          final l = nodeSigsNow(widget.id);
          if (l != null && (list == null || l.length != list!.length || filtersCrc(l) != filtersCrc(list!))) {
            WidgetsBinding.instance.addPostFrameCallback((_) => _load());
          }
        }
        final fs = list;
        final ours = fs == null ? null : filtersCrc(fs);
        final theirs = n?.cfg['fcrc'] is num ? (n!.cfg['fcrc'] as num).toInt().toRadixString(16).toUpperCase().padLeft(8, '0') : '${n?.cfg['fcrc'] ?? ''}'.toUpperCase();
        final same = ours != null && theirs.isNotEmpty ? ours == theirs : null;
        final tabs = <(String, String)>[
          ('list', fs == null ? 'List' : 'List ${fs.length}'),
          ('presets', 'Presets'),
          ('add', 'Add'),
          ('same', 'Same as'),
        ];
        if (!tabs.any((t) => t.$1 == tab)) tab = 'list';
        final car = CarSplit.ofPage(context); // a car's low, wide screen: whose they are and the tabs beside them
        final pick = Seg<String>(items: tabs, value: tab, onChanged: (v) => setState(() => tab = v));
        final page = switch (tab) {
          'presets' => _presetsTab(),
          'add' => _addTab(),
          'same' => _sameTab(),
          _ => _listTab(fs),
        };
        return ReconPage(
          maxWidth: deskPageW,
          // (the node by name in the head, where a long name wraps: the title row has no room)
          title: 'Signatures',
          actions: [
            IconButton(
              tooltip: 'Read from the node',
              onPressed: busy || s.idle ? null : _read,
              icon: busy || _pollLeft > 0
                  ? SizedBox(width: 16, height: 16, child: CircularProgressIndicator(strokeWidth: 1.6, color: C.accent))
                  : const Icon(Ph.arrowsClockwise, color: C.silk),
            ),
          ],
          body: car
              ? CarSplit(side: [_head(n, fs, same, margin: EdgeInsets.zero), pick], child: page)
              : Column(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    _head(n, fs, same),
                    Padding(padding: const EdgeInsets.fromLTRB(16, 4, 16, 6), child: pick),
                    Expanded(child: page),
                  ],
                ),
        );
      },
    );
  }

  /// How many it has, whether the list read is the node's own, and what holds them back.
  Widget _head(FleetNode? n, List<Map<String, dynamic>>? fs, bool? same, {EdgeInsets margin = const EdgeInsets.fromLTRB(16, 4, 16, 4)}) {
    final ctl = Board.I.ctl;
    final count = s.board && !s.idle && ctl.det.isNotEmpty ? ctl.detFilters : (fs?.length ?? n?.filters);
    final ago = readAt == null ? '' : ' · read ${agoText(readAt!)}';
    final (check, color) = s.idle
        ? ('', C.muted)
        : fs == null
        ? (busy || _pollLeft > 0 ? 'Reading the list off the node' : 'Not read yet', C.muted)
        : same == true
        ? ('In step with the node$ago', C.green)
        : same == false
        ? ('Changed on the node: read it again', C.amber)
        : (readAt == null ? 'Read off the node' : 'Read ${agoText(readAt!)}', C.muted);
    final lines = <(String, Color)>[
      if (s.idle)
        ('Its Detector is not running: its signatures show and change only while it runs.', C.amber)
      else if (s.unified && !s.local)
        ('${s.kind == 'recon' ? 'A Recon' : 'An OUI SPY'} lists and takes signatures only while its Detector runs.', C.muted),
      if (s.kind == 'OUI SPY') ('An OUI SPY hears Bluetooth only: its signatures match Bluetooth devices.', C.muted),
    ];
    return Panel(
      key: const ValueKey('sigsHead'),
      margin: margin,
      padding: const EdgeInsets.fromLTRB(14, 10, 14, 10),
      edge: same == false || s.idle ? C.amber : null,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(_label, style: T.h2),
          const SizedBox(height: 2),
          Text(count == null ? 'Signatures not counted yet' : '$count signature${count == 1 ? '' : 's'}', style: T.row),
          if (check.isNotEmpty) ...[const SizedBox(height: 3), Text(check, style: T.meta.copyWith(color: color))],
          for (final (l, c) in lines) ...[const SizedBox(height: 3), Text(l, style: T.meta.copyWith(color: c))],
          if (s.idle) ...[const SizedBox(height: 8), Btn('Run the Detector', icon: Ph.play, onTap: _runDetector)],
        ],
      ),
    );
  }

  Widget _note(String text, {Color color = C.muted}) => Padding(
    padding: const EdgeInsets.fromLTRB(20, 6, 20, 6),
    child: Text(text, style: T.meta.copyWith(color: color)),
  );

  /// Each signature on the node in words, what it caught here, and taking it off.
  Widget _listTab(List<Map<String, dynamic>>? fs) {
    if (s.idle) return _note('Run the Detector to see them.');
    if (fs == null) return _note(busy || _pollLeft > 0 ? 'Asking the node for its list...' : 'Tap refresh to read the list off the node.');
    if (fs.isEmpty) {
      return _note(
        s.unified && !s.local ? 'None listed: it lists none while its Detector is off, and detects nothing with none.' : 'None: it detects nothing until a preset or a signature goes on.',
        color: C.amber,
      );
    }
    final caught = dets.list;
    return ListView(
      key: const ValueKey('sigsList'),
      padding: const EdgeInsets.only(bottom: 16),
      children: [
        UndoLastAdd(node: widget.id),
        Panel(
          padding: EdgeInsets.zero,
          margin: const EdgeInsets.fromLTRB(16, 0, 16, 6),
          child: Column(
            children: [
              for (final (i, f) in fs.indexed) ...[
                if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine),
                _row(f, caught.where((c) => sigCaught(f, c.type, c.match)).length),
              ],
            ],
          ),
        ),
        if (s.board)
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 4, 16, 0),
            child: Btn('Take them all off', icon: Ph.trash, kind: BtnKind.ghost, color: C.red, expand: true, onTap: busy ? null : _removeAll),
          ),
      ],
    );
  }

  Widget _row(Map<String, dynamic> f, int caught) => Padding(
    key: ValueKey('sig:${f['t']}:${f['id']}'),
    padding: const EdgeInsets.fromLTRB(16, 10, 6, 10),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(sigName(f), style: T.row),
              if ('${f['d']}'.trim().isNotEmpty) ...[const SizedBox(height: 2), Text(sigText(f), style: T.code)],
              if (caught > 0) ...[
                const SizedBox(height: 4),
                InkWell(
                  onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => NodeDetsView(id: widget.id, sig: f))),
                  child: Text('Caught $caught device${caught == 1 ? '' : 's'} here', style: T.meta.copyWith(color: C.accent, fontWeight: FontWeight.w600)),
                ),
              ],
            ],
          ),
        ),
        IconButton(
          tooltip: 'Take off',
          icon: const Icon(Ph.trash, size: 18, color: C.muted),
          onPressed: busy ? null : () => _remove(f),
        ),
      ],
    ),
  );

  /// The presets: on and off on the board on the phone, added one at a time elsewhere; what this
  /// node cannot take greyed, with why.
  Widget _presetsTab() {
    final offers = s.presets;
    final ctl = Board.I.ctl;
    return ListView(
      key: const ValueKey('sigsPresets'),
      padding: const EdgeInsets.fromLTRB(16, 2, 16, 16),
      children: [
        Text(
          s.board
              ? 'A tap switches a preset on or off: every signature of that device family at once.'
              : 'A tap adds a preset: every signature of that device family. Take any of them off under List.',
          style: T.meta,
        ),
        const SizedBox(height: 10),
        Wrap(
          spacing: 6,
          runSpacing: 6,
          children: [
            for (final o in offers)
              s.board
                  ? Chip2(o.name, key: ValueKey('preset:${o.id}'), on: o.ok && !s.idle && ctl.presetOn(o.id), off: !o.ok || s.idle || ctl.det['presets'] is! Map, onTap: () => _preset(o))
                  : Chip2(o.name, key: ValueKey('preset:${o.id}'), icon: Ph.plus, off: !o.ok, onTap: () => _preset(o)),
          ],
        ),
        for (final l in presetWhyLines(offers)) ...[const SizedBox(height: 8), Text(l, style: T.meta)],
      ],
    );
  }

  /// One signature by hand, of a type the node can use.
  Widget _addTab() {
    final kind = s.kind;
    final greyed = [
      for (final (t, w) in sigTypes)
        if (sigTypeWhy(kind, t).isNotEmpty) w,
    ];
    if (sigTypeWhy(kind, _addT).isNotEmpty) _addT = 'OUI';
    return ListView(
      key: const ValueKey('sigsAdd'),
      padding: const EdgeInsets.fromLTRB(16, 2, 16, 16),
      children: [
        Wrap(
          spacing: 6,
          runSpacing: 6,
          children: [
            for (final (t, w) in sigTypes)
              Chip2(w, key: ValueKey('type:$t'), on: t == _addT, off: sigTypeWhy(kind, t).isNotEmpty, color: C.violet, onTap: () => setState(() => _addT = t)),
          ],
        ),
        if (greyed.isNotEmpty) ...[const SizedBox(height: 8), Text('${greyed.join(' and ')}: ${sigTypeWhy(kind, 'PROBE')}.', style: T.meta)],
        const SizedBox(height: 10),
        TextField(
          key: const ValueKey('sigAddId'),
          controller: _addId,
          style: T.row,
          autocorrect: false,
          decoration: InputDecoration(hint: wholeHint(idHint(_addT))),
        ),
        const SizedBox(height: 8),
        TextField(
          key: const ValueKey('sigAddDesc'),
          controller: _addD,
          style: T.row,
          decoration: const InputDecoration(hintText: 'What it is (optional)'),
        ),
        if (_addErr != null) ...[const SizedBox(height: 6), Text(_addErr!, style: T.meta.copyWith(color: C.red))],
        const SizedBox(height: 10),
        Btn('Add to $_label', icon: Ph.plus, expand: true, onTap: busy || s.idle ? null : _add),
      ],
    );
  }

  /// Its whole list made a copy of another one: the watch list, or another node's.
  Widget _sameTab() {
    final rules = Watch.I.rules.where((r) => r.forNodes).length;
    final others = App.I.m.nodes.values.where((x) => x.id.toUpperCase() != widget.id.toUpperCase() && detectorOf(x) != null).length;
    return ListView(
      key: const ValueKey('sigsSame'),
      padding: const EdgeInsets.only(bottom: 16),
      children: [
        _note('Its list becomes a copy of another one: what it has now goes.'),
        Group(
          children: [
            Tile(
              icon: Ph.eye,
              color: C.violet,
              title: 'The watch list',
              subtitle: Text('The $rules signature${rules == 1 ? '' : 's'} on Detect > Signatures', style: T.meta),
              off: busy || s.idle || rules == 0,
              onTap: _fromWatch,
            ),
            Tile(
              icon: Ph.copy,
              color: C.violet,
              title: 'Another node',
              subtitle: Text(others == 0 ? 'No other node with a Detector in the fleet' : 'The list of another node with a Detector', style: T.meta),
              off: busy || s.idle || others == 0,
              onTap: _pickNode,
            ),
          ],
        ),
      ],
    );
  }
}
