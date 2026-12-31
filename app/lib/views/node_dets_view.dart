// A node's detections (the user: "if we click on a node in fleet, we hsould be able to look at its
// detections per node, like if our back porch solar, we click on it in fleet or on map, somehwere
// in its info it shows everyhthing it has detected"): everything the node caught, each device once,
// newest first, from all the app keeps (node_dets.dart). Each says what it is (never "Unknown
// device": deviceTitle), its MAC with the maker the vendor table gives, why it was caught,
// the signal this node heard, and when this node first and last heard it and how many times; a tap
// opens its page. The node's page (Fleet) shows the newest few and the way to all of them; the
// map's node card has a Detections button to the same page.
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart' show Board;
import '../data/det_kinds.dart';
import '../data/fpv.dart';
import '../data/local_mesh.dart';
import '../data/lookup.dart';
import '../data/mesh_sensors.dart' show senseDesc, senseFacts;
import '../data/model.dart';
import '../data/node_dets.dart';
import '../data/signatures.dart';
import '../data/store.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'node_filters_view.dart' show nodeSigsNow;
import 'search_view.dart' show haystack, hits;
import 'wd_flag.dart' show wdFlag;

/// The names [id]'s detections are kept under: its own, and for the board on this phone or the
/// fleet's home also those its catches had before its id came ('HOME' and none: local_mesh.dart,
/// mirror.dart; 'LOCAL': the wardrive).
Set<String> nodeDetIds(String id) {
  final k = id.toUpperCase();
  final n = App.I.m.nodes[id] ?? App.I.m.nodes.values.where((x) => x.id.toUpperCase() == k).firstOrNull;
  final self = {Board.I.nodeId.toUpperCase(), (App.I.local?.selfId ?? '').toUpperCase()}..remove('');
  final home = (n?.isHome ?? false) || self.contains(k);
  return {k, if (home) ...['HOME', 'LOCAL', '']};
}

/// The phone's store the detections are in: the board link's own (a test's), else the app's.
MeshStore nodeStore() {
  final l = App.I.link;
  return l is LocalMesh ? l.store : (App.I.local?.store ?? MeshStore.I);
}

/// One node's detections, kept up to date while a page shows them: the history read once (the
/// phone's store, the database's too, and the dashboard's when it is up), what is in memory
/// folded over it as it comes (at most a few times a second).
class NodeDetsFeed extends ChangeNotifier {
  NodeDetsFeed(this.id) : ids = nodeDetIds(id) {
    _merge();
    _src.addListener(_changed);
    unawaited(load());
  }

  final String id;
  final Set<String> ids;
  late final Listenable _src = Listenable.merge([App.I.m, Wardrive.I, Fpv.I]);
  NodeHistory _h = const NodeHistory();
  Timer? _wait;
  bool _gone = false;

  /// The store's count of detections when the history was read: fewer since, some were deleted
  /// (this node's cleared, one deleted from a long press), and the history is read again.
  int _total = -1;

  /// Everything it detected, newest first.
  List<NodeCatch> list = const [];

  /// The history is being read (what is in memory is listed meanwhile).
  bool loading = true;

  /// Reads the history again (on open, and on a pull down).
  Future<void> load() async {
    var h = const NodeHistory();
    try {
      final st = nodeStore();
      await st.load();
      _total = st.total;
      final r = await st.nodeHistory(ids);
      var dash = (const <Map<String, dynamic>>[], const <Map<String, dynamic>>[]);
      final a = App.I;
      if (a.s.useDash && a.dash.c.up) dash = await dashNodeDets(id, a.dash.getJson);
      h = NodeHistory(groups: r.groups, records: r.records, dashDevices: dash.$1, dashRows: dash.$2, read: true);
    } catch (_) {
      h = _h; // nothing more could be read: what was
    }
    if (_gone) return;
    _h = h;
    loading = false;
    _merge();
    notifyListeners();
  }

  void _changed() => _wait ??= Timer(const Duration(milliseconds: 400), () {
    _wait = null;
    if (_gone) return;
    final t = nodeStore().total;
    if (_total >= 0 && t < _total) {
      _total = t;
      _h = const NodeHistory(); // what was read went with them: memory's until it is read again
      unawaited(load());
    }
    _merge();
    notifyListeners();
  });

  void _merge() {
    list = NodeDets.build(ids, _h, m: App.I.m, resident: nodeStore().devices, flagged: _flagged(), fpvs: Fpv.I.dets).list;
  }

  /// The wardrive's devices this node heard that a watch rule or a detection names, with why (a
  /// sighting no wardriver is named on is nobody's).
  Iterable<(WdDevice, String)> _flagged() sync* {
    bool heard(String n) => n.isNotEmpty && ids.contains(n.toUpperCase());
    for (final w in Wardrive.I.withFlagged) {
      if (!heard(w.node) && !w.by.any(heard)) continue;
      final why = wdFlag(w);
      if (why != null) yield (w, why);
    }
  }

  @override
  void dispose() {
    _gone = true;
    _wait?.cancel();
    _src.removeListener(_changed);
    super.dispose();
  }
}

/// A MAC's registered maker from the vendor table (lookup.dart: the longest IEEE block it is in),
/// worded as the device page words it; what no registry names is not guessed at.
String macVendor(String mac) => Lookup.I.vendor(mac) ?? (Lookup.randomMac(mac) ? 'random address' : 'not registered');

/// What matched, in words, when the node's list is not known: the signature type and what it
/// read, with the company or service the offline tables name for it ("Matched company data
/// 004C:121910 (Apple, Inc.)"; signatures.dart).
String signatureText(String type, String match) {
  final t = type.toUpperCase(), mt = match.trim();
  final known = t == 'META' || sigTypes.any((s) => s.$1 == t);
  if (!known) return mt.isEmpty ? '' : 'Matched $mt';
  if (mt.isEmpty) return 'Matched its ${sigTypeWords(t)}';
  return 'Matched ${sigTypeWords(t)} ${sigIdText(t, mt)}';
}

/// Why the node caught it, in words: its signature's own words when the title is not already them,
/// a tracker's or a Meshtastic node's kind when neither says it, and the signature that caught it
/// when the node's list ([sigs]) has it ("Caught by Axon body camera · maker prefix 00:25:DF"), else
/// what matched; a drone by its Remote ID, an FPV find by its video, a wardrive sighting by what
/// flags it.
String whyCaught(NodeCatch c, String title, {Iterable<Map<String, dynamic>>? sigs}) {
  final d = c.det('');
  if (c.dom == 'fpv') return 'Analog video found on its channel';
  // someone a mesh sensor saw: no signature caught them, the sensor did
  if (isSensed(c.type)) return 'Someone in its radar\'s cone';
  if (isDrone(d)) return 'Remote ID broadcast${c.dom == 'ble' ? ' over Bluetooth' : (c.dom == 'wifi' ? ' over Wi-Fi' : '')}';
  final what = whatOf(c.descr);
  if (c.source == 'wardrive') return what.isEmpty ? 'Heard wardriving' : 'Heard wardriving, flagged as $what';
  final k = detKind(d);
  final by = sigs == null ? null : sigOf(sigs, c.type, c.match);
  final named = by != null && '${by['d'] ?? ''}'.trim().isNotEmpty;
  final said = '$title $what${by == null ? '' : ' ${sigName(by)}'}'.toLowerCase();
  final parts = [
    if (what.isNotEmpty && what != title && (by == null || what != sigName(by))) what,
    if (k != null && !said.contains(k.what.toLowerCase())) '${kindLabel(k.kind)}: ${k.what}',
    if (by != null) 'Caught by ${sigName(by)}${named ? '  ·  ${sigText(by)}' : ''}' else if (signatureText(c.type, c.match).isNotEmpty) signatureText(c.type, c.match),
  ];
  return parts.isEmpty ? 'Caught by its signatures' : parts.join('  ·  ');
}

/// How many times this node heard it and when: "Heard 12 times · first Nov 28 14:02 · last
/// Nov 30 15:47", with its best signal when the last was weaker.
String timesText(NodeCatch c) {
  final n = c.times;
  final span = c.first > 0 && c.first < c.last;
  return [
    n == 1 ? 'Heard once' : 'Heard $n times',
    if (span) 'first ${clock(c.first, date: true)}',
    if (c.last > 0) '${span ? 'last' : 'at'} ${clock(c.last, date: true)}',
    if (c.dom != 'fpv' && !isSensed(c.type) && c.best != null && c.rssi != null && c.best! > c.rssi!) 'best ${c.best} dBm',
  ].join('  ·  ');
}

/// [list]'s size in words: "47 devices", "1 device".
String _devices(int n) => '$n ${n == 1 ? 'device' : 'devices'}';

/// One device a node detected: what it is (its name wraps, never cut short) with its kind's mark
/// as every detection list marks it, its MAC whole and its maker, why it was caught, how many
/// times and when this node heard it, and on the right how long ago and the signal it heard. A tap
/// opens its page (a drone's its drone page, an FPV channel's its channel).
class NodeDetRow extends StatelessWidget {
  const NodeDetRow(this.c, {super.key, required this.node});
  final NodeCatch c;
  final String node;

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final d = radioRight(c.det(node));
    final drone = isDrone(d);
    final kind = drone ? null : detKind(d);
    final fpv = d.dom == 'fpv';
    // someone a mesh sensor caught: what it read of them in place of an address and a maker no
    // radio has, how far in place of a signal
    final sensed = isSensed(c.type);
    final title = deviceTitle(c.key, d.descr);
    final group = fpv ? '' : (m.groupOf[c.key] ?? '');
    final vendor = fpv || sensed ? '' : macVendor(c.key);
    final facts = sensed ? senseFacts(d.descr, dist: false) : const <String>[];
    return InkWell(
      key: ValueKey('nodeDet:${c.key}'),
      onTap: () => openDevice(context, c.key, drone: drone),
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 11, 16, 11),
        child: Row(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            IconTile(kind != null ? kindIcon(kind) : domIcon(d.dom, drone: drone), typeColor(d), art: sensed ? senseArt : null),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Wrap(
                    spacing: 6,
                    runSpacing: 3,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      Text(title, style: T.row),
                      if (kind != null) Tag(kindLabel(kind.kind), color: kindColor(kind)),
                      if (group.isNotEmpty) Tag(group, color: C.orange),
                    ],
                  ),
                  const SizedBox(height: 3),
                  // its MAC whole on one line (it shrinks to fit rather than break between its
                  // bytes), its maker beside it or under it
                  Wrap(
                    spacing: 8,
                    runSpacing: 2,
                    crossAxisAlignment: WrapCrossAlignment.center,
                    children: [
                      if (sensed)
                        Text(facts.isEmpty ? 'someone there' : facts.join('  ·  '), style: T.meta.copyWith(color: C.person))
                      else
                        FittedBox(
                          fit: BoxFit.scaleDown,
                          alignment: Alignment.centerLeft,
                          child: Text(c.key, maxLines: 1, softWrap: false, style: T.code),
                        ),
                      if (vendor.isNotEmpty) Text(vendor, style: T.meta.copyWith(color: C.soft)),
                    ],
                  ),
                  const SizedBox(height: 4),
                  Text(whyCaught(c, title, sigs: nodeSigsNow(node)), style: T.meta.copyWith(color: C.text)),
                  const SizedBox(height: 3),
                  Text(timesText(c), style: T.meta),
                ],
              ),
            ),
            const SizedBox(width: 8),
            Column(
              crossAxisAlignment: CrossAxisAlignment.end,
              children: [
                Text(ago(c.last), style: T.code.copyWith(fontSize: 11.5)),
                const SizedBox(height: 5),
                if (fpv)
                  Text('${c.rssi ?? 0}%', style: T.code.copyWith(color: C.accent, fontWeight: FontWeight.w600))
                else if (sensed)
                  Text('${senseDesc(d.descr).dist?.toStringAsFixed(1) ?? '-'} m', style: T.code.copyWith(color: C.person, fontWeight: FontWeight.w600))
                else
                  Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Text('${c.rssi ?? '-'}', style: T.code.copyWith(color: C.rssi(c.rssi), fontWeight: FontWeight.w600)),
                      const SizedBox(width: 4),
                      RssiBar(c.rssi),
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

/// Opens [id]'s detections.
Future<void> openNodeDets(BuildContext context, String id) => Navigator.of(context).push(MaterialPageRoute(builder: (_) => NodeDetsView(id: id)));

/// Everything a node detected, newest first: searchable, and narrowed by radio and kind once the
/// list is long. Opened from one of its signatures ([sig]), only what that signature caught, until
/// that is let go.
class NodeDetsView extends StatefulWidget {
  const NodeDetsView({super.key, required this.id, this.sig});
  final String id;

  /// One of the node's signatures ({t, id, d}): only its catches listed.
  final Map<String, dynamic>? sig;

  /// From this many devices on, the search box and the kind filters show.
  static const filterFrom = 8;

  @override
  State<NodeDetsView> createState() => _NodeDetsViewState();
}

class _NodeDetsViewState extends State<NodeDetsView> {
  late final feed = NodeDetsFeed(widget.id);
  final q = TextEditingController();
  String dom = ''; // '', ble, wifi, rid, fpv
  String kind = ''; // '', tracker, meshtastic (det_kinds.dart)
  int shown = 60;
  late Map<String, dynamic>? sig = widget.sig;

  @override
  void dispose() {
    feed.dispose();
    q.dispose();
    super.dispose();
  }

  bool _passes(NodeCatch c, Det d, String query, List<Map<String, dynamic>>? sigs) {
    final drone = isDrone(d);
    final okDom = switch (dom) {
      '' => true,
      'rid' => drone,
      _ => d.dom == dom,
    };
    if (!okDom || !kindPasses(d, kind)) return false;
    if (sig != null && !sigCaught(sig!, c.type, c.match)) return false;
    if (query.isEmpty) return true;
    final title = deviceTitle(c.key, d.descr);
    return hits(haystack([title, c.key, if (d.dom != 'fpv') macVendor(c.key), whyCaught(c, title, sigs: sigs), c.descr, c.name, App.I.m.aliasOf(c.key), c.type, c.match]), query);
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    return ReconPage(
      title: 'Detections',
      body: ListenableBuilder(
        listenable: feed, // (it follows the model, a few times a second at most)
        builder: (context, _) {
          final n = m.nodes[widget.id];
          final all = feed.list;
          final dets = [for (final c in all) radioRight(c.det(widget.id))];
          final query = q.text.trim();
          final sigs = nodeSigsNow(widget.id);
          final rows = [
            for (final (i, c) in all.indexed)
              if (_passes(c, dets[i], query, sigs)) c,
          ];
          final filters = all.length >= NodeDetsView.filterFrom || query.isNotEmpty || dom.isNotEmpty || kind.isNotEmpty;
          final anyFpv = dets.any((d) => d.dom == 'fpv');
          // a car's low, wide screen: whose they are, the search and the kinds beside the list
          final car = CarSplit.of(context);
          EdgeInsets at(double l, double t, double r, double b) => car ? EdgeInsets.zero : EdgeInsets.fromLTRB(l, t, r, b);
          final head = <Widget>[
            Padding(
              padding: at(20, 4, 20, 2),
              child: Row(
                children: [
                  Dot(C.hue(n?.hue), size: 10),
                  const SizedBox(width: 10),
                  Expanded(child: Text(n?.label ?? m.nodeName(widget.id), style: T.title.copyWith(fontSize: 20))),
                  if (n != null) Tag(n.online ? 'Online' : (n.silent ? 'Silent' : 'Offline'), color: n.online ? C.green : (n.silent ? C.amber : C.muted)),
                ],
              ),
            ),
            Padding(
              padding: at(20, 2, 20, 6),
              child: Text(
                all.isEmpty
                    ? (feed.loading ? 'Reading what it detected' : 'Nothing detected yet. What it catches shows up here, with when and how loud it heard each one.')
                    : '${_devices(all.length)}${all.first.last > 0 ? ', the newest ${agoText(all.first.last)}' : ''}. Everything it detected, newest first.',
                style: T.meta,
              ),
            ),
            if (feed.loading && all.isNotEmpty)
              Padding(
                padding: at(16, 0, 16, 6),
                child: LinearProgressIndicator(minHeight: 2, color: C.accent, backgroundColor: C.line),
              ),
            // opened from one of its signatures: only that one's catches, until let go
            if (sig != null)
              Panel(
                key: const ValueKey('nodeDetsSig'),
                margin: at(16, 2, 16, 6),
                padding: const EdgeInsets.fromLTRB(12, 4, 4, 4),
                edge: C.violet,
                child: Row(
                  children: [
                    const Icon(Ph.fingerprint, size: 16, color: C.violet),
                    const SizedBox(width: 8),
                    Expanded(
                      child: Text('Only what ${sigName(sig!)} caught: ${rows.length} of ${_devices(all.length)}', style: T.meta.copyWith(color: C.text)),
                    ),
                    IconButton(tooltip: 'Show them all', icon: const Icon(Ph.x, size: 16, color: C.silk), onPressed: () => setState(() => sig = null)),
                  ],
                ),
              ),
            if (filters) ...[
              Padding(
                padding: at(16, 4, 16, 6),
                child: TextField(
                  key: const ValueKey('nodeDetsSearch'),
                  controller: q,
                  autocorrect: false,
                  enableSuggestions: false,
                  style: T.row,
                  onChanged: (_) => setState(() => shown = 60),
                  decoration: InputDecoration(
                    isDense: true,
                    hintText: car ? 'Search' : 'Search name, MAC, maker or why',
                    prefixIcon: const Icon(Ph.magnifyingGlass, size: 18, color: C.silk),
                    suffixIcon: query.isEmpty
                        ? null
                        : IconButton(
                            tooltip: 'Clear',
                            icon: const Icon(Ph.x, size: 16, color: C.silk),
                            onPressed: () => setState(() {
                              q.clear();
                              shown = 60;
                            }),
                          ),
                  ),
                ),
              ),
              Padding(
                padding: at(16, 4, 16, 4),
                child: Seg<String>(
                  items: [('', 'All'), ('ble', 'Bluetooth'), ('wifi', 'Wi-Fi'), ('rid', 'Drones'), if (anyFpv || dom == 'fpv') ('fpv', 'FPV')],
                  value: dom,
                  onChanged: (v) => setState(() {
                    dom = v;
                    shown = 60;
                  }),
                ),
              ),
              KindChips(
                dets: dets,
                value: kind,
                onChanged: (v) => setState(() {
                  kind = v;
                  shown = 60;
                }),
                padding: at(16, 4, 16, 2),
              ),
              if (rows.length != all.length)
                Padding(
                  padding: at(20, 4, 20, 2),
                  child: Text('${rows.length} of ${_devices(all.length)}', style: T.meta),
                ),
            ],
          ];
          final list = <Widget>[
            if (rows.isNotEmpty) ...[
              Panel(
                padding: EdgeInsets.zero,
                margin: const EdgeInsets.fromLTRB(16, 6, 16, 4),
                child: Column(
                  children: [
                    for (final (i, c) in rows.take(shown).indexed) ...[
                      if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine),
                      NodeDetRow(c, node: widget.id),
                    ],
                  ],
                ),
              ),
              if (rows.length > shown)
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 2, 16, 4),
                  child: Btn(
                    'Show ${rows.length - shown < 50 ? rows.length - shown : 50} more',
                    kind: BtnKind.ghost,
                    color: C.text,
                    expand: true,
                    onTap: () => setState(() => shown += 50),
                  ),
                ),
            ] else if (all.isNotEmpty)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 10, 20, 4),
                child: Text('None of its detections match.', style: T.meta),
              ),
          ];
          final page = RefreshIndicator(
            color: C.accent,
            backgroundColor: C.panel,
            onRefresh: feed.load,
            child: ListView(padding: const EdgeInsets.only(bottom: 30), children: car ? list : [...head, ...list]),
          );
          return car ? CarSplit(side: head, child: page) : page;
        },
      ),
    );
  }
}

/// A node's page's Detections: the newest few of everything it detected, and the way to all of it.
class NodeDetsSection extends StatefulWidget {
  const NodeDetsSection({super.key, required this.id});
  final String id;

  /// How many of the newest are on the node's page itself.
  static const newest = 3;

  @override
  State<NodeDetsSection> createState() => _NodeDetsSectionState();
}

class _NodeDetsSectionState extends State<NodeDetsSection> {
  late final feed = NodeDetsFeed(widget.id);

  @override
  void dispose() {
    feed.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: feed,
    builder: (context, _) {
      final l = feed.list;
      return Group(
        title: 'Detections',
        trailing: l.isEmpty ? null : Text(_devices(l.length), style: T.meta),
        children: [
          if (l.isEmpty)
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
              child: Text(
                feed.loading ? 'Reading what it detected' : 'Nothing detected yet. What it catches shows up here, with when and how loud it heard each one.',
                style: T.meta,
              ),
            )
          else ...[
            for (final c in l.take(NodeDetsSection.newest)) NodeDetRow(c, node: widget.id),
            Tile(
              key: const ValueKey('nodeDetsAll'),
              icon: Ph.binoculars,
              color: C.accent,
              title: 'Everything it detected',
              subtitle: Text('${_devices(l.length)}, newest first, searchable, by kind', style: T.meta),
              onTap: () => openNodeDets(context, widget.id),
            ),
          ],
        ],
      );
    },
  );
}

/// The map's node card's way to everything the node detected, with how many devices once known.
class NodeDetsBtn extends StatefulWidget {
  const NodeDetsBtn({super.key, required this.id, required this.onTap});
  final String id;
  final VoidCallback onTap;

  @override
  State<NodeDetsBtn> createState() => _NodeDetsBtnState();
}

class _NodeDetsBtnState extends State<NodeDetsBtn> {
  late final feed = NodeDetsFeed(widget.id);

  @override
  void dispose() {
    feed.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: feed,
    builder: (context, _) => Btn(
      feed.list.isEmpty ? 'Detections' : 'Detections  ·  ${_devices(feed.list.length)}',
      key: const ValueKey('nodeCardDets'),
      icon: Ph.binoculars,
      color: C.accent,
      expand: true,
      onTap: widget.onTap,
    ),
  );
}
