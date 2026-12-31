// DETECTIONS: what the phone and the nodes alert on. The signature library (the
// dashboard's: firmware presets plus the repo's OUI lists), your own rules, and
// installing them on OUI-SPY nodes as their filter list.
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/apex.dart';
import '../data/desk.dart' show machineCap, machineName, theMachine;
import '../data/filter_undo.dart';
import '../data/local_mesh.dart' show LocalMesh, filtersRefused, noAck, noAnswer;
import '../data/model.dart';
import '../data/watch.dart';
import '../main.dart';
import '../theme.dart';
import 'search_view.dart';
import 'common.dart';
import 'detect_map.dart';
import 'shown.dart';
import 'node_filters_view.dart' show ConnectedPresets;

class WatchView extends StatefulWidget {
  const WatchView({super.key});
  @override
  State<WatchView> createState() => _WatchViewState();
}

/// The library's sections, in order: the first whose words appear in a vendor's
/// category, name or key takes it.
const _sections = [
  (
    'Police & public safety',
    ['body cam', 'law enforcement', 'police', 'alpr', 'plate', 'gunshot', 'router', 'axon', 'ipro', 'i-pro', 'watchguard', 'motorola', 'flock', 'cradlepoint', 'genetec'],
  ),
  ('Drones', ['drone', 'dji', 'skydio', 'parrot', 'remote id']),
  ('Trackers', ['tracker', 'airtag', 'tile', 'smarttag']),
  ('Mesh radios', ['meshtastic', 'lora']),
  ('Hacking gear', ['pentest', 'hacking', 'flipper', 'hobbyist', 'pineapple', 'pwnagotchi', 'raspberry']),
  ('Cameras & doorbells', ['camera', 'doorbell', 'surveillance', 'ring', 'verkada', 'axis', 'hanwha']),
  ('Glasses & wearables', ['glasses', 'wearable', 'meta', 'snap', 'vr']),
  ('Vehicles', ['vehicle', 'tesla', 'obd']),
  ('Business devices', ['payment', 'access', 'rugged', 'handheld', 'scanner', 'satellite', 'starlink', 'zebra', 'honeywell']),
];

/// How the sections are listed: A to Z, Other last (the order above is only for sorting
/// a vendor into one).
List<String> _shown(Iterable<String> present) => [
  ...([for (final (n, _) in _sections) n]..sort()).where(present.contains),
  if (present.contains('Other')) 'Other',
];

/// A detector's own hit on one of its filters: not a drone's Remote ID (the Drones tab)
/// and not a wardrive sighting.

String _sectionOf(Vendor v) {
  final hay = '${v.meta['Category'] ?? ''} ${v.label} ${v.key}'.toLowerCase();
  for (final (name, words) in _sections) {
    if (words.any(hay.contains)) return name;
  }
  return 'Other';
}

class _WatchViewState extends State<WatchView> with SharedSearch {
  String get q => sq; // the shared search bar
  final open = <String>{}; // expanded vendors
  final openSec = <String>{}; // expanded library sections
  bool mineOpen = true, libOpen = true;
  final watchOpen = <String>{}; // expanded groups in Watching
  int tab = 0; // 0 detections, 1 map, 2 signatures
  bool live = true; // Detections: Live (heard in the last 5 min) or History (everything)
  int span = 2; // Map, on a car's screen: how far back (DetectMap.window)
  String kind = ''; // '', tracker, meshtastic: one kind only (det_kinds.dart)
  final hold = ScrollHold<Det>(); // the list holds still while scrolled down

  @override
  void initState() {
    super.initState();
    hold.listen(() {
      if (mounted) setState(() {});
    });
  }

  @override
  void dispose() {
    hold.dispose();
    super.dispose();
  }
  int detsShown = 25;

  /// A section head that opens and closes: its name, a count, a caret ([sub]: a library
  /// section, set in under the Signatures head).
  Widget _head(String title, int n, bool isOpen, VoidCallback toggle, {bool sub = false, Widget? extra}) => InkWell(
    onTap: toggle,
    child: SectionHead(
      title,
      trailing: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          ?extra,
          Text('$n', style: T.silk),
          const SizedBox(width: 6),
          Icon(isOpen ? Ph.caretUp : Ph.caretDown, size: 14, color: sub ? C.silkMark : C.silk),
        ],
      ),
    ),
  );

  bool _match(Vendor v) {
    if (q.isEmpty) return true;
    if (Apex.hasPrefix(v.key, q)) return true;
    final ql = q.toLowerCase();
    return '${v.label} ${v.key} ${v.meta.values.join(' ')} ${v.rows.map((r) => '${r.id} ${r.d}').join(' ')}'.toLowerCase().contains(ql);
  }

  @override
  Widget build(BuildContext context) {
    final w = Watch.I;
    return ShownBuilder(
      // drawn at most four times a second, as the Feed: the detections change with every line
      every: const Duration(milliseconds: 250),
      listenable: Listenable.merge([w, App.I.m]),
      builder: (context, _) {
        // Signatures' own (worked out only when that tab is drawn: the library is long, and
        // the page is drawn again with each change of the feed)
        // everything watched, by where it came from: a library family, or your own
        late final watching = () {
          final out = <String, List<Rule>>{};
          for (final r in w.rules) {
            out.putIfAbsent(r.group, () => []).add(r);
          }
          return out;
        }();
        late final watchKeys = watching.keys.toList()
          ..sort((a, b) => a.isEmpty ? -1 : (b.isEmpty ? 1 : _groupLabel(w, a).compareTo(_groupLabel(w, b))));
        late final groups = () {
          final out = <String, List<Vendor>>{};
          for (final v in w.library.where(_match)) {
            out.putIfAbsent(_sectionOf(v), () => []).add(v);
          }
          return out;
        }();
        late final order = _shown(groups.keys);
        final m = App.I.m;
        // every board's detections, the mesh's targets and the Remote ID drones (common.dart)
        final all = allDetections(m);
        final nowS = m.now;
        final inTime = live ? [for (final d in all) if (nowS - d.ts < detLiveS) d] : all;
        final (hits, fresh) = hold.show([for (final d in inTime) if (kindPasses(d, kind)) d]);
        late final vendorsOn = w.library.where((v) => w.vendorState(v) > 0).length;
        final car = CarSplit.of(context); // a car's low, wide screen: the switches beside the list
        final pick = Seg<int>(
          items: [(0, 'Detections${hits.isEmpty ? '' : ' ${hits.length}'}'), (1, 'Map'), (2, 'Signatures')],
          value: tab,
          onChanged: (v) => setState(() => tab = v),
        );
        final when = Seg<bool>(
          items: const [(true, 'Live'), (false, 'History')],
          value: live,
          onChanged: (v) => setState(() => live = v),
        );
        final kinds = KindChips(dets: inTime, value: kind, onChanged: (v) => setState(() => kind = v), padding: const EdgeInsets.fromLTRB(16, 0, 16, 6));
        final count = T.code.copyWith(color: C.accent, fontSize: 17, fontWeight: FontWeight.w700);
        final vendors = vendorsOn > 0 ? '$vendorsOn VENDOR${vendorsOn == 1 ? '' : 'S'}' : null;
        final watched = car
            // in the column: the words on lines of their own beside their number
            ? Row(
                children: [
                  Text('${w.rules.length}', style: count),
                  const SizedBox(width: 10),
                  Expanded(child: Text(['SIGNATURES WATCHED', ?vendors].join('\n'), style: T.silk)),
                ],
              )
            : Text.rich(
                TextSpan(
                  children: [
                    TextSpan(text: '${w.rules.length}', style: count),
                    TextSpan(text: '  SIGNATURES WATCHED', style: T.silk),
                    if (vendors != null) TextSpan(text: '  ·  $vendors', style: T.silk),
                  ],
                ),
              );
        final add = Btn('Add a rule', icon: Ph.plus, kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => addRule(context));
        final put = Btn('Put on nodes', icon: Ph.uploadSimple, expand: true, onTap: w.rules.any((r) => r.forNodes) ? () => install(context) : null);
        final tabs = Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 4), child: pick);
        final Widget body = switch (tab) {
          // what the detectors caught on their signatures, newest first
          0 => ListView(
            controller: hold.sc,
            padding: const EdgeInsets.only(top: 6, bottom: 24),
            children: [
              if (!car) ...[Padding(padding: const EdgeInsets.fromLTRB(16, 0, 16, 6), child: when), kinds],
              newRowsTag(fresh, hold.top),
              if (!car || hits.isEmpty) Padding(
                padding: const EdgeInsets.fromLTRB(20, 2, 20, 8),
                child: Text(
                  hits.isEmpty
                      ? (live ? 'Nothing detected in the last 5 minutes. History has everything.' : 'Hits from your detectors on their signatures show up here as they happen.')
                      : '${hits.length} hits on ${hits.map((d) => d.mac).toSet().length} devices, newest first: every board\u2019s detections on the mesh and the Remote ID drones heard.',
                  style: T.meta,
                ),
              ),
              // what the detectors caught on their signatures, newest first
              if (hits.isEmpty)
                Padding(
                  padding: const EdgeInsets.fromLTRB(20, 0, 20, 4),
                  child: Text('No detector has matched one of its signatures yet.', style: T.meta),
                )
              else ...[
                Panel(
                  padding: EdgeInsets.zero,
                  margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
                  child: Column(
                    children: [
                      for (final (i, d) in hits.take(detsShown).indexed) ...[
                        if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine),
                        DetRow(d, onDeleted: () => hold.drop((x) => x.mac == d.mac)),
                      ],
                    ],
                  ),
                ),
                if (hits.length > detsShown)
                  Padding(
                    padding: const EdgeInsets.fromLTRB(16, 2, 16, 4),
                    child: Btn('Show ${math.min(50, hits.length - detsShown)} more', kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => setState(() => detsShown += 50)),
                  ),
              ],
            ],
          ),
          1 => DetectMap(hits: all, window: car ? span : null), // every kept detection: the map's own window picks, not the list's Live / History
          _ => ListView(
          padding: const EdgeInsets.only(bottom: 24),
          children: [
            const ConnectedPresets(),
            // what is being watched, and the two things to do with it
            if (!car) Panel(
              margin: const EdgeInsets.fromLTRB(16, 10, 16, 4),
              padding: const EdgeInsets.fromLTRB(14, 12, 14, 12),
              edge: w.rules.isEmpty ? null : C.accent,
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  watched,
                  const SizedBox(height: 6),
                  Text(
                    w.rules.isEmpty
                        ? 'Tick what to watch for below. The $machineName alerts when a node catches one or a wardriver hears one; Put on nodes adds the same signatures to your nodes, so they catch them and beep and flash for them too.'
                        : 'The $machineName alerts when a node catches one or a wardriver hears one: a node detects only the signatures on it (Put on nodes adds these; each node lists its own in Fleet).',
                    style: T.meta.copyWith(fontSize: 12.5, height: 1.4),
                  ),
                  const SizedBox(height: 10),
                  Row(
                    children: [
                      Expanded(child: add),
                      const SizedBox(width: 8),
                      Expanded(child: put),
                    ],
                  ),
                  const UndoLastAdd(),
                ],
              ),
            ),
            // everything the phone watches for, by family: stop a whole family, or one rule
            SectionHead(
              'Watching',
              top: car ? firstHeadTop : 20,
              trailing: HeadKey(
                onTap: () => setState(() => mineOpen = !mineOpen),
                child: Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    Text('${w.rules.length}', style: T.silk),
                    const SizedBox(width: 6),
                    Icon(mineOpen ? Ph.caretUp : Ph.caretDown, size: 14, color: C.silk),
                  ],
                ),
              ),
            ),
            if (mineOpen && w.rules.isEmpty)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 0, 20, 4),
                child: Text('Nothing. Tick a family in Signatures below, add a rule, or tap Watch on any device.', style: T.meta),
              )
            else if (mineOpen) ...[
              Panel(
                padding: EdgeInsets.zero,
                margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
                child: Column(
                  children: [
                    for (final (i, g) in watchKeys.indexed) ...[
                      if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine),
                      InkWell(
                        onTap: () => setState(() => watchOpen.contains(g) ? watchOpen.remove(g) : watchOpen.add(g)),
                        child: Padding(
                          padding: const EdgeInsets.fromLTRB(12, 10, 6, 10),
                          child: Row(
                            children: [
                              Icon(watchOpen.contains(g) ? Ph.caretDown : Ph.caretRight, size: 15, color: C.silk),
                              const SizedBox(width: 10),
                              Expanded(
                                child: Column(
                                  crossAxisAlignment: CrossAxisAlignment.start,
                                  children: [
                                    Text(_groupLabel(w, g), style: T.row.copyWith(fontSize: 14.5)),
                                    const SizedBox(height: 2),
                                    Text('${watching[g]!.length} signature${watching[g]!.length == 1 ? '' : 's'} watched', style: T.meta.copyWith(fontSize: 12, color: C.accent)),
                                  ],
                                ),
                              ),
                              Btn(
                                'Stop',
                                icon: Ph.eyeSlash,
                                kind: BtnKind.ghost,
                                color: C.red,
                                onTap: () async {
                                  final rs = List.of(watching[g]!);
                                  if (await confirm(
                                    context,
                                    'Stop watching ${_groupLabel(w, g)}?',
                                    'Its ${rs.length} signature${rs.length == 1 ? '' : 's'} come off $theMachine\'s list: no more alerts or red flags on the maps for them. Nodes keep what was put on them (putting them on again only adds): take one off a node on its Signatures, in Fleet.',
                                    yes: 'Stop watching',
                                  )) {
                                    await w.remove(rs);
                                    App.I.m.toastAction('${_groupLabel(w, g)} no longer watched', 'Undo', () => w.add(rs));
                                  }
                                },
                              ),
                            ],
                          ),
                        ),
                      ),
                      if (watchOpen.contains(g))
                        for (final r in watching[g]!) Padding(padding: const EdgeInsets.only(left: 22), child: _RuleRow(r)),
                    ],
                  ],
                ),
              ),
              if (w.rules.length > 1)
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 2, 16, 4),
                  child: Btn(
                    'Stop watching everything',
                    icon: Ph.trash,
                    kind: BtnKind.ghost,
                    color: C.red,
                    expand: true,
                    onTap: () async {
                      final rs = List.of(w.rules);
                      if (await confirm(context, 'Stop watching everything?', 'All ${rs.length} signatures come off $theMachine\'s list.', yes: 'Stop watching')) {
                        await w.remove(rs);
                        App.I.m.toastAction('Watch list emptied', 'Undo', () => w.add(rs));
                      }
                    },
                  ),
                ),
            ],
            if (groups.isEmpty)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 16, 20, 4),
                child: Text(q.isEmpty ? 'The signature library is empty.' : 'Nothing in the library matches "$q".', style: T.meta),
              ),
            // the signature library: the whole of it, and each section, open and close
            if (groups.isNotEmpty)
              _head(
                'Signatures',
                groups.values.fold(0, (n, l) => n + l.length),
                libOpen,
                () => setState(() => libOpen = !libOpen),
                extra: libOpen
                    ? GestureDetector(
                        onTap: () => setState(() => openSec.length == order.length ? openSec.clear() : openSec.addAll(order)),
                        child: Padding(
                          padding: const EdgeInsets.only(right: 12),
                          child: Text(openSec.length == order.length ? 'COLLAPSE ALL' : 'EXPAND ALL', style: T.silk.copyWith(color: C.accent)),
                        ),
                      )
                    : null,
              ),
            for (final g in libOpen ? order : const <String>[]) ...[
              _head(g, groups[g]!.length, openSec.contains(g) || q.isNotEmpty, () => setState(() => openSec.contains(g) ? openSec.remove(g) : openSec.add(g)), sub: true),
              if (openSec.contains(g) || q.isNotEmpty) Panel(
                padding: EdgeInsets.zero,
                margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
                child: Column(
                  children: [
                    for (final (i, v) in groups[g]!.indexed) ...[
                      if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine),
                      _VendorRow(
                        v,
                        open: open.contains(v.key) || (q.isNotEmpty && groups.values.fold(0, (n, l) => n + l.length) <= 3),
                        onToggle: () => setState(() => open.contains(v.key) ? open.remove(v.key) : open.add(v.key)),
                      ),
                    ],
                  ],
                ),
              ),
            ],
          ],
          ),
        };
        if (car) {
          return CarSplit(
            side: [
              pick,
              if (tab == 0) ...[when, if (inTime.isNotEmpty) kinds],
              if (tab == 1) Seg<int>(items: DetectMap.windows, value: span, onChanged: (v) => setState(() => span = v)),
              if (tab == 2) ...[
                Padding(padding: const EdgeInsets.fromLTRB(4, 4, 4, 2), child: watched),
                add,
                put,
                const UndoLastAdd(),
              ],
            ],
            child: body,
          );
        }
        return Column(children: [tabs, Expanded(child: body)]);
      },
    );
  }
}

/// A watched rule's family by name: the library vendor it came from, or your own.
String _groupLabel(Watch w, String g) {
  if (g.isEmpty) return 'Your own rules';
  for (final v in w.library) {
    if (v.key == g) return v.label;
  }
  return g.toUpperCase();
}

class _RuleRow extends StatelessWidget {
  const _RuleRow(this.r);
  final Rule r;
  @override
  Widget build(BuildContext context) => Padding(
    padding: const EdgeInsets.fromLTRB(16, 10, 6, 10),
    child: Row(
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(r.d.isNotEmpty ? r.d : r.id, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.row.copyWith(fontSize: 14.5)),
              const SizedBox(height: 3),
              Row(
                children: [
                  Tag(!r.forNodes ? '$machineCap only' : r.t, color: r.forNodes ? C.silk : C.amber),
                  const SizedBox(width: 8),
                  Flexible(
                    child: Text(r.id, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.code),
                  ),
                ],
              ),
            ],
          ),
        ),
        IconButton(
          icon: const Icon(Ph.trash, size: 18, color: C.silk),
          onPressed: () => Watch.I.remove([r]),
        ),
      ],
    ),
  );
}

/// A vendor: tap to open it (what it is, and each signature with its own tick); the box on
/// the right ticks or clears all of them.
class _VendorRow extends StatelessWidget {
  const _VendorRow(this.v, {required this.open, required this.onToggle});
  final Vendor v;
  final bool open;
  final VoidCallback onToggle;
  @override
  Widget build(BuildContext context) {
    final w = Watch.I;
    final st = w.vendorState(v);
    final on = v.rows.where(w.has).length;
    final cat = '${v.meta['Category'] ?? ''}';
    final devices = '${v.meta['Common Devices'] ?? ''}'.replaceAll('`', '');
    final range = '${v.meta['Detection Range'] ?? v.meta['Frame Types'] ?? ''}'.replaceAll('`', '');
    void all() => st == 2 ? w.remove(v.rows) : w.add([for (final r in v.rows) Rule(r.t, r.id, r.d, group: v.key)]);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        InkWell(
          onTap: onToggle,
          child: Padding(
            padding: const EdgeInsets.fromLTRB(12, 12, 6, 12),
            child: Row(
              children: [
                Icon(open ? Ph.caretDown : Ph.caretRight, size: 15, color: C.silk),
                const SizedBox(width: 10),
                Expanded(
                  child: Column(
                    crossAxisAlignment: CrossAxisAlignment.start,
                    children: [
                      Text(v.label, style: T.row.copyWith(fontSize: 14.5)),
                      const SizedBox(height: 2),
                      Text(
                        [if (cat.isNotEmpty) cat, '${v.rows.length} signature${v.rows.length == 1 ? '' : 's'}', if (on > 0 && on < v.rows.length) '$on on'].join('  ·  '),
                        style: T.meta.copyWith(fontSize: 12, color: on > 0 ? C.accent : null),
                      ),
                    ],
                  ),
                ),
                IconButton(
                  onPressed: all,
                  icon: Icon(st == 2 ? PhF.checkSquare : (st == 1 ? Ph.minusSquare : Ph.square), color: st == 0 ? C.silk : C.accent, size: 24),
                ),
              ],
            ),
          ),
        ),
        if (open) ...[
          if (devices.isNotEmpty || range.isNotEmpty)
            Padding(
              padding: const EdgeInsets.fromLTRB(37, 0, 16, 8),
              child: Text([if (devices.isNotEmpty) devices, if (range.isNotEmpty) range].join('\n'), style: T.meta.copyWith(fontSize: 12.5, height: 1.4)),
            ),
          for (final r in v.rows)
            InkWell(
              onTap: () => w.has(r) ? w.remove([r]) : w.add([Rule(r.t, r.id, r.d, group: v.key)]),
              child: Padding(
                padding: const EdgeInsets.fromLTRB(37, 6, 14, 6),
                child: Row(
                  children: [
                    // (BEACON is as wide as its place and more: smaller, never cut)
                    SizedBox(width: 56, child: FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: Tag(r.t, color: C.silk))),
                    const SizedBox(width: 8),
                    Expanded(
                      child: Column(
                        crossAxisAlignment: CrossAxisAlignment.start,
                        children: [
                          Text(r.t == 'WIFI-SET' ? 'Wi-Fi maker prefixes' : r.id, style: T.code.copyWith(color: C.text)),
                          if (r.d.isNotEmpty) Text(r.forNodes ? r.d : "${r.d} · $machineCap only", style: T.meta.copyWith(fontSize: 12)),
                        ],
                      ),
                    ),
                    Icon(w.has(r) ? PhF.checkSquare : Ph.square, size: 20, color: w.has(r) ? C.accent : C.silk),
                  ],
                ),
              ),
            ),
          const SizedBox(height: 6),
        ],
      ],
    );
  }
}

/// Add a rule by hand (also used by a device's Watch button, prefilled).
Future<void> addRule(BuildContext context, {String t = 'OUI', String id = '', String d = ''}) async {
  var type = t;
  final idc = TextEditingController(text: id), dc = TextEditingController(text: d);
  String? err;
  await showSheet<void>(
    context: context,
    isScrollControlled: true,
    builder: (c) => StatefulBuilder(
      builder: (c, set) => SheetForm(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text('WATCH FOR', style: T.label),
            const SizedBox(height: 10),
            Wrap(
              spacing: 6,
              runSpacing: 6,
              children: [
                for (final k in const ['OUI', 'MAC', 'NAME', 'PFX', 'PAT', 'VENDOR', 'CID', 'MFR', 'SVC', 'UUID', 'PROBE', 'BEACON'])
                  Chip2(k == 'VENDOR' ? 'Maker' : k, on: type == k, onTap: () => set(() => type = k)),
              ],
            ),
            const SizedBox(height: 6),
            Text(typeLabel[type]! + (type == 'VENDOR' ? '  ($machineName only)' : ''), style: T.meta),
            const SizedBox(height: 12),
            TextField(
              controller: idc,
              style: T.row,
              autofocus: true,
              decoration: InputDecoration(labelText: idHint(type)),
            ),
            const SizedBox(height: 10),
            TextField(
              controller: dc,
              style: T.row,
              decoration: const InputDecoration(labelText: 'Label (shown in the alert)'),
            ),
            if (err != null) ...[const SizedBox(height: 8), Text(err!, style: T.meta.copyWith(color: C.red))],
            const SizedBox(height: 14),
            Btn(
              'Watch for it',
              icon: Ph.eye,
              kind: BtnKind.filled,
              expand: true,
              onTap: () {
                final (r, e) = Rule.parse(type, idc.text, dc.text);
                if (r == null) return set(() => err = e);
                final fresh = !Watch.I.has(r);
                Watch.I.add([r]);
                Navigator.pop(c);
                if (fresh) App.I.m.toastAction('${r.id} added to the watch list', 'Undo', () => Watch.I.remove([r]));
              },
            ),
          ],
        ),
      ),
    ),
  );
}

/// Install the list on the nodes you pick (detectors and Recons ticked to start).
Future<void> install(BuildContext context) async {
  final m = App.I.m;
  final rules = [
    for (final r in Watch.I.rules)
      if (r.forNodes) r,
  ];
  // a node with a Detector (a Recon, an OUI SPY, the older detector firmware) is what filters
  // are for; wardrivers record everything, a Sky-Spy watches Remote ID and a mesh link relays,
  // so they start unticked (the same nodes as a wardriven device's ADD AS DETECTION)
  bool usesFilters(FleetNode n) => detectorOf(n) != null;
  final nodes = m.nodes.values.toList()..sort((a, b) => a.isHome != b.isHome ? (a.isHome ? -1 : 1) : a.label.compareTo(b.label));
  final picked = <String>{
    for (final n in nodes)
      if (usesFilters(n) && n.online) n.id,
  };
  final go = await showSheet<bool>(
    context: context,
    isScrollControlled: true,
    builder: (c) => StatefulBuilder(
      builder: (c, set) => SafeArea(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 0, 8, 4),
              child: Row(
                children: [
                  Expanded(child: Text('PUT ${rules.length} SIGNATURES ON', style: T.label)),
                  TextButton(
                    onPressed: () => set(() => picked.length == nodes.length ? picked.clear() : picked.addAll(nodes.map((n) => n.id))),
                    child: Text(picked.length == nodes.length ? 'None' : 'All', style: T.silk.copyWith(color: C.accent)),
                  ),
                ],
              ),
            ),
            Flexible(
              child: ListView(
                shrinkWrap: true,
                children: [
                  for (final n in nodes)
                    CheckboxListTile(
                      value: picked.contains(n.id),
                      onChanged: (v) => set(() => v == true ? picked.add(n.id) : picked.remove(n.id)),
                      activeColor: C.accent,
                      secondary: Icon(n.isHome ? Ph.house : Ph.cpu, color: n.online ? C.text : C.silk),
                      title: Text(n.label),
                      subtitle: Text(
                        [n.id, n.online ? 'online' : 'offline', if (!usesFilters(n)) '${n.kind}: no use for signatures'].join('  ·  '),
                        style: T.code.copyWith(fontSize: 11.5),
                      ),
                    ),
                ],
              ),
            ),
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 8, 16, 12),
              child: Btn(
                picked.isEmpty ? 'Pick nodes' : 'Put on ${picked.length} node${picked.length == 1 ? '' : 's'}',
                icon: Ph.uploadSimple,
                kind: BtnKind.filled,
                expand: true,
                onTap: picked.isEmpty ? null : () => Navigator.pop(c, true),
              ),
            ),
          ],
        ),
      ),
    ),
  );
  if (go != true || picked.isEmpty || !context.mounted) return;
  // one transfer holds 4000 bytes: send the list in parts that fit
  final parts = <List<Map<String, dynamic>>>[];
  var cur = <Map<String, dynamic>>[], size = 0;
  for (final r in rules) {
    final n = 4 + r.id.length + r.d.length;
    if (cur.isNotEmpty && size + n > 3900) {
      parts.add(cur);
      cur = [];
      size = 0;
    }
    cur.add(r.filter);
    size += n;
  }
  if (cur.isNotEmpty) parts.add(cur);
  final ids = picked.toList();
  final fresh = await FilterUndo.I.newOn(ids, [for (final r in rules) r.filter]);
  final done = <String, List<Map<String, dynamic>>>{};
  // what each node made of them: taken, or why not (in the board's own words when it gave them;
  // a node outside its Detector refuses filters)
  final tally = InstallTally();
  for (final id in ids) {
    String? err;
    for (final p in parts) {
      err = await addFiltersOn(id, p);
      if (err != null) break;
    }
    tally.add(id, err);
    if (err == null && fresh[id] != null) done[id] = fresh[id]!;
  }
  final what = tally.report(ids.length);
  done.isEmpty ? App.I.m.toast(what) : FilterUndo.I.record(done, what);
}

/// What each node made of an install of filters, from its [addFiltersOn] answer, for
/// [installReport].
class InstallTally {
  final took = <String>[], refused = <String>[], busy = <String>[], silent = <String>[];

  /// The nodes that refused them for another reason, with it (the fleet key, a replay).
  final other = <String, String>{};

  /// Node [id]'s answer [err]: null, it took them; no answer; busy, still "not now" after the
  /// transfer's retries (the mesh sending another command's rounds, or its Detector's scan that
  /// would not stop for them), so nothing changed; refused, as a node outside its Detector
  /// refuses them; or refused for [other] reasons.
  void add(String id, String? err) {
    if (err == null) return took.add(id);
    if (unanswered(err)) return silent.add(id);
    if (err.contains('mesh busy') || err.contains('would not stop')) return busy.add(id);
    if (err == filtersRefused || err.contains('not the running mode')) return refused.add(id);
    other[id] = err;
  }

  String report(int picked, {String what = 'Signatures'}) => installReport(picked, took: took, refused: refused, busy: busy, silent: silent, other: other, what: what);
}

/// Adds [filters] to node [id]'s Detector, quietly (the caller says what came of it): null when the
/// node took them, else why not (its refusal in its own words, or [noAnswer] / [noAck]).
Future<String?> addFiltersOn(String id, List<Map<String, dynamic>> filters) async {
  final link = App.I.link;
  final res = link is LocalMesh ? await link.nodeRun(id, 'filters_add', {'filters': filters, 'quiet': true}) : (r: await link.nodeCmd(id, 'filters_add', {'filters': filters}), err: null);
  if (res.r == null || res.r!['ok'] == false) return res.err ?? noAnswer;
  return null;
}

/// A filter push that came to nothing for want of an answer, not a refusal.
bool unanswered(String err) => err == noAnswer || err == noAck;

/// Which Detector node [n] runs, as filters go: 'blue' (the Recon's firmware: a Recon, or an OUI
/// SPY on its build; Bluetooth rules, and on a Recon Wi-Fi too, through its C5, by maker prefix,
/// address and network name), 'detector' (the older detector firmware: Bluetooth rules and the
/// Wi-Fi beacon and probe prefixes), or null (none: a wardriver, a Sky-Spy, a GPS node, a mesh
/// link: no use for filters).
String? detectorOf(FleetNode n) => switch (n.kind) {
  'recon' || 'OUI SPY' => 'blue',
  'detector' => 'detector',
  _ => null,
};

/// The rule that makes node [n] alert on a Wi-Fi maker's access points ([oui], its 6 hex digits),
/// as its Detector matches them: the beacon prefix on the older detector firmware; the maker
/// prefix on a Recon (its C5 matches it on Wi-Fi transmitters and access points: the Recon
/// firmware's Detector skips the Wi-Fi beacon and probe types); none on an OUI SPY (its Detector
/// hears Bluetooth only) or a node with no Detector.
Map<String, dynamic>? wifiMakerRule(FleetNode n, String oui, String d) => switch (detectorOf(n)) {
  'detector' => {'t': 'BEACON', 'id': oui, 'd': d},
  'blue' when n.kind == 'recon' => {'t': 'OUI', 'id': oui, 'd': '$d (WiFi)'},
  _ => null,
};

/// What an install of filters ([what]: the watch list's, one device's) on [picked] nodes came to,
/// in words: on how many it is, the ones that refused it (a Recon or an OUI SPY takes filters
/// only into its running Detector) and how to fix that, the ones busy (installing again does
/// it), and the ones that did not answer.
String installReport(
  int picked, {
  required List<String> took,
  required List<String> refused,
  List<String> busy = const [],
  required List<String> silent,
  Map<String, String> other = const {},
  String what = 'Signatures',
}) {
  final m = App.I.m;
  String names(List<String> ids) => ids.map(m.nodeName).join(', ');
  String nodes(int n) => '$n node${n == 1 ? '' : 's'}';
  return [
    if (took.length == picked) '$what on ${nodes(picked)}' else '$what on ${took.length} of ${nodes(picked)}',
    if (refused.isNotEmpty)
      'refused by ${names(refused)}: signatures go on only while its Detector runs. Put ${refused.length == 1 ? 'it' : 'each'} in Detector mode (Board > Switch mode with that board on the phone, or a Recon\'s own screen), then put them on again',
    if (busy.isNotEmpty) '${names(busy)} ${busy.length == 1 ? 'was' : 'were'} busy, nothing changed: put them on again',
    for (final MapEntry(key: id, value: why) in other.entries)
      why.startsWith('refused: ') ? 'refused by ${m.nodeName(id)}: ${why.substring(9)}' : '${m.nodeName(id)}: $why',
    if (silent.isNotEmpty) 'no answer from ${names(silent)}: ${silent.length == 1 ? 'it may be' : 'they may be'} out of range or off; put them on again to be sure',
  ].join('. ');
}
