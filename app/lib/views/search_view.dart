// SEARCH: one bar on every tab, one query, across everything the app holds and by any field:
// devices (their detections, names, aliases, makers, the nodes that heard them), alerts,
// drones (serial, operator, maker, notes, every Remote ID field), fleet nodes, wardrive
// sightings (SSID, MAC, maker, security, channel, the node) and FPV channels. Every word
// typed must match somewhere in the item; a MAC matches with or without its colons.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/car_screen.dart' show CarScreen;
import '../data/fpv.dart';
import '../data/macdb.dart';
import '../data/steady.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'alerts_view.dart';
import 'common.dart';
import 'drones_view.dart';
import 'fleet_view.dart';
import 'fpv_view.dart';
import 'wardrive_view.dart';

/// The one query, shared by every tab.
final searchQuery = ValueNotifier<String>('');

/// The wardrive's devices that match a query: with the database (which holds every device,
/// not only those in memory) read there, once per query and again as the wardrive grows (at
/// most every few seconds); without it, memory's.
class WdSearch extends ChangeNotifier {
  WdSearch._();
  static final I = WdSearch._();

  String _q = '';
  List<WdDevice> _hits = const [];
  bool _busy = false;
  Timer? _wait;
  DateTime _at = DateTime(0);
  int _seen = -1;

  /// The matches for [q] (at most [max]): the last answer while a new one is read.
  List<WdDevice> of(String q, {int max = 999}) {
    final w = Wardrive.I;
    if (!w.onDb) {
      return [
        for (final d in w.inScope(allNodes: true))
          if (hits(haystack([d.toJson(), d.label, App.I.m.nodeName(d.node)]), q)) d,
      ].take(max).toList();
    }
    // a search reads every device: once per query, and again (as the wardrive grows) at
    // most every 30 s while it stays typed
    final g = MacDb.I?.gen ?? 0;
    if (q != _q || (g != _seen && timeNow().difference(_at).inSeconds >= 30)) _ask(q, g, max);
    return q == _q ? _hits.take(max).toList() : const [];
  }

  void _ask(String q, int g, int max) {
    if (q != _q) {
      _q = q;
      _hits = const [];
    }
    _wait?.cancel();
    _wait = Timer(const Duration(milliseconds: 250), () async {
      if (_busy) return;
      _busy = true;
      _at = timeNow();
      _seen = g;
      try {
        final r = await Wardrive.I.query(WdQuery(text: q, pick: false, limit: math.max(max, 999)));
        if (q == _q) {
          _hits = r;
          notifyListeners();
        }
      } catch (_) {
      } finally {
        _busy = false;
      }
    });
  }
}

/// A screen that filters by the shared search: rebuilt when it changes.
mixin SharedSearch<W extends StatefulWidget> on State<W> {
  String get sq => searchQuery.value;
  void _sq() {
    if (mounted) setState(() {});
  }

  @override
  void initState() {
    super.initState();
    searchQuery.addListener(_sq);
  }

  @override
  void dispose() {
    searchQuery.removeListener(_sq);
    super.dispose();
  }
}

/// Everything in [v] as lower-case text: maps and lists flattened, keys and values both.
String haystack(Object? v) {
  final b = StringBuffer();
  void add(Object? x) {
    if (x == null) return;
    if (x is Map) {
      x.forEach((k, e) {
        b
          ..write(k)
          ..write(' ');
        add(e);
      });
    } else if (x is Iterable) {
      for (final e in x) {
        add(e);
      }
    } else {
      b
        ..write(x)
        ..write(' ');
    }
  }

  add(v);
  final s = b.toString().toLowerCase();
  return '$s ${s.replaceAll(':', '').replaceAll('-', '')}'; // MACs typed bare match too
}

/// Every word of [q] is somewhere in [hay].
bool hits(String hay, String q) {
  for (final w in q.toLowerCase().split(RegExp(r'\s+'))) {
    if (w.isEmpty) continue;
    if (!hay.contains(w) && !hay.contains(w.replaceAll(':', '').replaceAll('-', ''))) return false;
  }
  return true;
}

class SearchHit {
  SearchHit(this.title, this.sub, this.icon, this.color, this.open, {this.mac = ''});
  final String title, sub;
  final IconData icon;
  final Color color;
  final void Function(BuildContext) open;

  /// The device it is, by its MAC ('' a node, an FPV channel): its row shows the MAC whole.
  final String mac;
}

/// Every match for [q], by area, at most [per] in each.
List<(String, List<SearchHit>)> searchAll(String q, {int per = 30}) {
  final m = App.I.m;
  final out = <(String, List<SearchHit>)>[];
  void area(String name, List<SearchHit> l) {
    if (l.isNotEmpty) out.add((name, l.length > per ? l.sublist(0, per) : l));
  }

  // devices: every detection of a MAC folded together, with its names and the nodes
  final byMac = <String, StringBuffer>{};
  for (final d in m.dets) {
    (byMac[d.mac] ??= StringBuffer()).write(' ${d.mac} ${d.descr} ${d.alias} ${d.type} ${d.dom} ${d.name} ${d.group} ${d.source} ${d.node} ${m.nodeName(d.node)} ${d.closest}');
  }
  for (final t in m.targets.values) {
    (byMac[t.mac] ??= StringBuffer()).write(' ${t.mac} ${t.name} ${t.descr} ${t.type} ${t.dom} ${haystack(t.info)}');
  }
  final devs = <SearchHit>[];
  for (final e in byMac.entries) {
    final mac = e.key;
    final hay = haystack('${e.value} ${m.aliasOf(mac)} ${m.nameOf(mac)} ${m.groupOf[mac] ?? ''}');
    if (!hits(hay, q)) continue;
    final t = m.targets[mac];
    devs.add(SearchHit(m.labelOf(mac), [mac, if (t != null && t.descr.isNotEmpty) t.descr].join('  ·  '), Ph.devices, C.cyan, (c) => openDevice(c, mac), mac: mac));
  }
  area('Devices', devs);

  area('Alerts', [
    for (final a in m.alerts)
      if (hits(haystack('${a.det.mac} ${a.det.descr} ${a.det.name} ${a.det.alias} ${a.det.node} ${m.nodeName(a.det.node)} ${a.watch ?? ''} ${m.aliasOf(a.det.mac)}'), q))
        SearchHit(m.labelOf(a.det.mac), [a.det.descr, if (a.watch != null) 'watch: ${a.watch}'].where((s) => s.isNotEmpty).join('  ·  '), Ph.bellRinging, C.hot,
            (c) => Navigator.of(c).push(MaterialPageRoute(builder: (_) => const AlertsView())), mac: a.det.mac),
  ]);

  area('Drones', [
    for (final d in m.drones.values)
      if (hits(haystack([d.raw, d.label, d.maker, m.nodeName(d.closest)]), q))
        SearchHit(d.label, [d.serial, d.op, d.mac].where((s) => s.isNotEmpty).join('  ·  '), Ph.drone, C.amber,
            (c) => Navigator.of(c).push(MaterialPageRoute(builder: (_) => DroneDetail(mac: d.mac))), mac: d.mac),
  ]);

  area('Nodes', [
    for (final n in m.nodes.values)
      if (hits(haystack([n.raw, n.label, n.kind]), q))
        SearchHit(n.label, [n.id, n.kind, n.role].where((s) => s.isNotEmpty).join('  ·  '), Ph.graph, C.hue(n.hue),
            (c) => Navigator.of(c).push(MaterialPageRoute(builder: (_) => NodeDetail(id: n.id)))),
  ]);

  area('Wardrive', [
    for (final d in WdSearch.I.of(q, max: per))
      SearchHit(d.label, [d.mac, d.kind.toUpperCase(), if (d.ch != null) 'ch ${d.ch}'].join('  ·  '), d.isWifi ? Ph.wifiHigh : Ph.bluetooth, d.isWifi ? C.sky : C.violet,
          (c) => wardriveDeviceSheet(c, d), mac: d.mac),
  ]);

  area('FPV', [
    for (final f in Fpv.I.contacts)
      if (hits(haystack('${f.name} ${f.mhz} mhz ${f.node} ${m.nodeName(f.node)} fpv video'), q))
        SearchHit('${f.name}  ${f.mhz} MHz', ['peak ${(f.peak * 100).round()}%', if (f.node.isNotEmpty) m.nodeName(f.node)].join('  ·  '), Ph.videoCamera, C.pink,
            (c) => Navigator.of(c).push(MaterialPageRoute(builder: (_) => const FpvView()))),
  ]);
  return out;
}

/// The search bar's focus: ⌘F on a desktop puts the cursor in it.
final searchFocus = FocusNode(debugLabel: 'search');

/// The search bar under the header, the same on every tab.
class SearchStrip extends StatefulWidget {
  const SearchStrip({super.key});
  @override
  State<SearchStrip> createState() => _SearchStripState();
}

class _SearchStripState extends State<SearchStrip> {
  late final ctl = TextEditingController(text: searchQuery.value);

  // a query set from elsewhere (a tap that filters by a network's name) shows in the bar
  void _sync() {
    final v = searchQuery.value;
    if (ctl.text.trim() != v) ctl.value = TextEditingValue(text: v, selection: TextSelection.collapsed(offset: v.length));
  }

  @override
  void initState() {
    super.initState();
    searchQuery.addListener(_sync);
  }

  @override
  void dispose() {
    searchQuery.removeListener(_sync);
    ctl.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => Padding(
    // on a phone a little more room between it and the header over it (15 px from the header's
    // rule to the field, was 9); a desktop's window as it was
    padding: EdgeInsets.fromLTRB(16, desktopApp ? 2 : 8, 16, 6),
    child: ValueListenableBuilder<String>(
      valueListenable: searchQuery,
      builder: (context, q, _) => TextField(
        controller: ctl,
        focusNode: searchFocus,
        onChanged: (v) => searchQuery.value = v.trim(),
        textInputAction: TextInputAction.search,
        decoration: InputDecoration(
          isDense: true,
          prefixIcon: const Icon(Ph.magnifyingGlass, color: C.muted, size: 19),
          hintText: CarScreen.I.on ? 'Search everything' : 'Search everything: MAC, name, alias, SSID, maker, node...',
          suffixIcon: q.isEmpty
              ? null
              : IconButton(
                  icon: const Icon(Ph.x, color: C.muted, size: 18),
                  onPressed: () {
                    ctl.clear();
                    searchQuery.value = '';
                    FocusScope.of(context).unfocus();
                  },
                ),
        ),
      ),
    ),
  );
}

/// Under the bar while there is a query: how many matches each area has, everywhere in the
/// app; a tap shows them (all of them under Everything).
class SearchElsewhere extends StatelessWidget {
  const SearchElsewhere({super.key});
  @override
  Widget build(BuildContext context) => ValueListenableBuilder<String>(
    valueListenable: searchQuery,
    builder: (context, q, _) {
      if (q.isEmpty) return const SizedBox.shrink();
      return ListenableBuilder(
        listenable: Listenable.merge([App.I.m, Wardrive.I, Fpv.I, WdSearch.I]),
        builder: (context, _) {
          final res = searchAll(q, per: 999);
          final total = res.fold<int>(0, (n, r) => n + r.$2.length);
          final car = CarScreen.I.on; // (there they are keys, a finger's height)
          Widget area(Widget chip) => car ? IntrinsicWidth(child: chip) : chip;
          final list = ListView(
            scrollDirection: Axis.horizontal,
            padding: const EdgeInsets.fromLTRB(16, 0, 16, 6),
            children: [
              area(Chip2('Everything $total', icon: Ph.magnifyingGlass, on: total > 0, onTap: total == 0 ? null : () => _sheet(context, q, null))),
              for (final (name, l) in res) ...[const SizedBox(width: 6), area(Chip2('$name ${l.length}', onTap: () => _sheet(context, q, name)))],
            ],
          );
          return car ? SizedBox(height: carKeyH + 6, child: CarSide(child: list)) : SizedBox(height: 34, child: list);
        },
      );
    },
  );

  static void _sheet(BuildContext context, String q, String? area) => showSheet<void>(
    context: context,
    isScrollControlled: true,
    backgroundColor: C.panel,
    // the last results above the phone's own bar along the bottom
    builder: (c) => SafeArea(child: SizedBox(height: sheetHeight(c, 0.8), child: SearchResults(q: q, area: area))),
  );
}

/// [text] whole on one line: with no room it shrinks to fit.
Widget _oneLine(String text, TextStyle style) => FittedBox(
  fit: BoxFit.scaleDown,
  alignment: Alignment.centerLeft,
  child: Text(text, maxLines: 1, softWrap: false, style: style),
);

/// A device's line under its name: its MAC (unless the name is its MAC) whole on one line, then
/// the rest of what the search says of it, wrapping.
Widget _macAndRest(SearchHit h) {
  final mac = h.mac.toUpperCase();
  final rest = [for (final p in h.sub.split('  ·  ')) if (p.toUpperCase() != mac && p.isNotEmpty) p].join('  ·  ');
  return Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      if (h.title.toUpperCase() != mac) _oneLine(mac, T.code),
      if (rest.isNotEmpty) Text(rest, style: T.code),
    ],
  );
}

/// What a search finds, by area (or only [area]).
class SearchResults extends StatelessWidget {
  const SearchResults({super.key, required this.q, this.area});
  final String q;
  final String? area;
  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([App.I.m, Wardrive.I, Fpv.I, WdSearch.I]),
    builder: (context, _) {
      final res = [for (final r in searchAll(q, per: 200)) if (area == null || r.$1 == area) r];
      if (res.isEmpty) {
        return Padding(
          padding: const EdgeInsets.all(28),
          child: Text('Nothing matches "$q" in devices, alerts, drones, nodes, wardrive or FPV.', textAlign: TextAlign.center, style: T.meta),
        );
      }
      return ListView(
        padding: const EdgeInsets.only(bottom: 24),
        children: [
          for (final (name, l) in res) ...[
            SectionHead('$name  ·  ${l.length}'),
            for (final h in l)
              ListTile(
                dense: true,
                leading: IconTile(h.icon, h.color),
                // its name and what it is wrap, never cut short; a device's MAC whole on one line
                // (it shrinks to fit rather than break between its bytes)
                title: h.mac.isNotEmpty && h.title.toUpperCase() == h.mac.toUpperCase() ? _oneLine(h.mac, T.row) : Text(h.title, style: T.row),
                subtitle: h.mac.isEmpty ? Text(h.sub, style: T.code) : _macAndRest(h),
                onTap: () => h.open(context),
              ),
          ],
        ],
      );
    },
  );
}
