// DEVICES: Scan is one live list of everything heard (the Tab5's TARGETS, filter
// catches, what the wardrivers hear, the stored history), narrowed by source / radio /
// node; Detect is the watch list; Wardrive the wardrive. A tap opens the full detail page.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/blue_modes.dart' show Board, C5Gate;
import '../data/car_screen.dart' show CarScreen;
import '../data/dashboard.dart';
import '../data/export.dart';
import '../data/fpv.dart';
import '../data/det_kinds.dart' show isSensed;
import '../data/lookup.dart';
import '../data/mesh_sensors.dart' show senseDesc;
import '../data/model.dart';
import '../data/odid.dart' show dsPing;
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'search_view.dart';
import 'common.dart';
import 'det_menu.dart';
import 'pinch_zoom.dart';
import 'feed_view.dart';
import 'feed_wide.dart';
import 'foxhunt_view.dart';
import 'capture_view.dart';
import 'sdr_module.dart';
import 'pluto_direct.dart';
import 'adsb_module.dart';
import 'cell_view.dart';
import 'sensors_view.dart';
import 'fpv_view.dart';
import 'wardrive_view.dart';
import 'watch_view.dart';
import 'shown.dart';
import '../data/desk.dart' show thisMachine;

/// The Devices tab's own tabs, in the order shown (the numbers stay): on a phone a bar along
/// its top, scrolling sideways when they do not fit (theme.dart Seg), on a wide window down the
/// side rail under DEVICES (main.dart). SDR has two sides picked at its top (sdr_module.dart):
/// RX, the SDR, and TX, the Recon's SIGGEN, its C5 as a test signal generator.
List<(int,String)> get devicesTabs => <(int, String)>[(0, 'Feed'), (1, 'Detect'), (2, 'Wardrive'), (3, 'Hunt'), (6, 'SDR'), (9, 'Cell'), if (TrafficAccess.air) (7, 'ADS-B'), if (TrafficAccess.sea) (8,'AIS'), (5, 'Sensors'), (4, 'PCAP')];

/// The ones that run on a Recon's C5: the SDR (ESP-SDR). Sensors is every board's: its MESH view
/// is the fleet's mesh sensors; only its GROVE view needs the C5 (sensors_view.dart greys it).
const c5DevicesTabs = {6, 9};

/// The Devices tabs that cannot be used now: the C5's while the board on the phone has none (an
/// OUI SPY, [C5Gate]). They stay in the bar, greyed out, and take no taps.
Set<int> offDevicesTabs() => C5Gate.I.value ? const {} : directPlutoSupported ? const {9} : c5DevicesTabs;

/// The Devices tab on view: a C5 tab the board cannot use (an OUI SPY) shows the Feed.
int shownDevicesTab(int v) => offDevicesTabs().contains(v) || (v == 7 && !TrafficAccess.air || v == 8 && !TrafficAccess.sea) ? 0 : v;

/// Which of them is on view: the bar and the rail both set it.
final devicesTab = ValueNotifier<int>(0);

/// Under a side rail that lists the Devices tab's own tabs: the bar along its top is not
/// drawn (main.dart puts it over the pages of a wide window).
class RailTabs extends InheritedWidget {
  const RailTabs({super.key, required super.child});
  static bool on(BuildContext context) => context.dependOnInheritedWidgetOfExactType<RailTabs>() != null;
  @override
  bool updateShouldNotify(RailTabs oldWidget) => false;
}

class DevicesView extends StatefulWidget {
  const DevicesView({super.key});
  @override
  State<DevicesView> createState() => _DevicesViewState();
}

class _DevicesViewState extends State<DevicesView> {
  // the Feed follows the shared search bar (search_view.dart), which also searches its history
  void _shared() => _query(searchQuery.value);
  int get tab => devicesTab.value; // 0 scan, 1 detect, 2 wardrive ... (devicesTabs)
  int _tabWas = devicesTab.value;
  void _tabChanged() {
    if (!mounted) return;
    final v = devicesTab.value;
    setState(() {});
    if (v == 0 && _tabWas != 0) _load();
    _tabWas = v;
  }
  String dom = '';
  String q = '';
  String sort = 'last'; // last | signal | hits | name
  String node = ''; // '', kind:<k>, or a node id
  String group = ''; // '', none, or a group name
  String caught = ''; // '' any, or what caught it: a filter's description, or Remote ID
  String src = ''; // '' everything, kind:<node kind> (what that kind of node heard), or fpv (the Recon's FPV receiver)
  List<Map<String, dynamic>> rows = []; // the stored history (dashboard or phone), refreshed now and then
  // with the database, memory holds the wardrive devices heard lately: the list's others
  // (another sort, a search, a node or a group) come from it, with how many match
  List<WdDevice> wdRows = [];
  int wdMatch = 0;
  final feedHold = ScrollHold<Map<String, dynamic>>(); // the list holds still while scrolled down
  bool loading = false;
  Timer? _deb, _tick, _redraw, _clock;
  // The sources change many times a second on a busy mesh (each line, each sighting); the
  // list merges and sorts thousands of devices, so it redraws at most four times a second, and
  // not while a finger or a fling moves it: a redraw then, the whole list worked out again
  // under the finger, made scrolling stutter. It catches up the moment the list stops.
  final _sources = Listenable.merge([App.I.m, Wardrive.I, Fpv.I]);
  void _bump() => _redraw ??= Timer(const Duration(milliseconds: 250), () {
    _redraw = null;
    if (!mounted || !_shown) return;
    if (_scrolling) {
      _redrawDue = true;
    } else {
      setState(() {});
    }
  });
  bool _scrolling = false, _redrawDue = false;

  /// The list moving (a finger or a fling) or come to rest.
  bool _onScroll(ScrollNotification n) {
    if (n.depth != 0) return false;
    if (n is ScrollStartNotification) {
      _scrolling = true;
    } else if (n is ScrollEndNotification) {
      _scrolling = false;
      if (_redrawDue) {
        _redrawDue = false;
        _bump();
      }
    }
    return false;
  }

  // On view (shown.dart): hidden (another tab, or a page over it) it neither redraws nor
  // reloads; shown again it draws once, and reloads if a reload came due meanwhile.
  bool _shown = true, _loadDue = false;

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    final was = _shown;
    _shown = pageShown(context);
    if (_shown && !was && _loadDue) {
      _loadDue = false;
      WidgetsBinding.instance.addPostFrameCallback((_) {
        if (mounted) _load();
      });
    }
  }

  @override
  void initState() {
    super.initState();
    q = searchQuery.value;
    searchQuery.addListener(_shared);
    devicesTab.addListener(_tabChanged);
    _sources.addListener(_bump);
    feedHold.listen(() {
      if (mounted) setState(() {});
    });
    _load();
    _tick = Timer.periodic(const Duration(seconds: 30), (_) {
      if (!mounted || tab != 0) return;
      if (_shown) {
        _load();
      } else {
        _loadDue = true;
      }
    });
    // what counts by the clock (NOW, the green dots, live drones, nodes online) changes with
    // no new line at all: the feed is drawn again every 5 s while it is on view
    _clock = Timer.periodic(const Duration(seconds: 5), (_) {
      if (mounted && tab == 0) _bump();
    });
  }

  @override
  void dispose() {
    feedHold.dispose();
    searchQuery.removeListener(_shared);
    devicesTab.removeListener(_tabChanged);
    _sources.removeListener(_bump);
    _redraw?.cancel();
    _deb?.cancel();
    _tick?.cancel();
    _clock?.cancel();
    super.dispose();
  }

  Future<void> _load() async {
    if (loading) return;
    setState(() => loading = true);
    final j = await _fetch();
    final wd = await _fetchWd();
    if (!mounted) return;
    setState(() {
      loading = false;
      if (j != null) rows = [for (final r in (j['rows'] as List? ?? const [])) (r as Map).cast<String, dynamic>()];
      wdRows = wd.$1;
      wdMatch = wd.$2;
    });
  }

  /// With the database: the wardrive devices of this list past memory's, the first 1000 by
  /// its sort with its search, radio, node and group, and how many match in all.
  Future<(List<WdDevice>, int)> _fetchWd() async {
    final w = Wardrive.I;
    final wds = src.isEmpty || src == 'kind:wardrive';
    if (!w.onDb || !wds || caught.isNotEmpty || dom == 'rid') return (const <WdDevice>[], 0);
    // newest first with nothing to match: memory has the newest, and the count is kept
    if (sort == 'last' && this.q.isEmpty && node.isEmpty && group.isEmpty) return (const <WdDevice>[], 0);
    final m = App.I.m;
    Set<String>? nodes;
    if (node.startsWith('kind:')) {
      nodes = {
        for (final n in m.nodes.values)
          if (nodePasses(n.id, node)) n.id,
      };
    } else if (node.isNotEmpty) {
      nodes = {node};
    }
    Set<String>? macs;
    if (group.isNotEmpty) {
      macs = {
        for (final e in m.groupOf.entries)
          if (group == 'none' || e.value == group) e.key,
      };
    }
    final q = WdQuery(
      text: this.q,
      kinds: dom == 'wifi' ? const {'wifi'} : (dom == 'ble' ? const {'ble', 'other'} : null),
      nodes: nodes,
      macs: macs,
      notMacs: group == 'none',
      pick: false,
      sort: switch (sort) {
        'signal' => WdSort.signal,
        'hits' => WdSort.seen,
        'name' => WdSort.name,
        _ => WdSort.recent,
      },
      limit: 1000,
    );
    try {
      return (await w.query(q), await w.count(q));
    } catch (_) {
      return (const <WdDevice>[], 0);
    }
  }

  /// The stored history: the dashboard's /api/devices, or the phone's store on USB / BLE.
  /// What the wardrivers hear live is merged in at build time.
  Future<Map<String, dynamic>?> _fetch() async {
    final b = App.I.link;
    if (b is Dashboard) {
      final p = StringBuffer('/api/devices?limit=1000');
      if (src == 'fpv') return {'rows': const []};
      if (src.isNotEmpty) p.write(src == 'kind:wardrive' ? '&src=wd' : '&src=det');
      if (q.isNotEmpty) p.write('&q=${Uri.encodeQueryComponent(q)}');
      if (dom.isNotEmpty && dom != 'rid') p.write('&dom=$dom');
      if (node.isNotEmpty) p.write('&node=${Uri.encodeQueryComponent(node)}');
      final j = await b.getJson(p.toString());
      return j is Map ? j.cast<String, dynamic>() : null;
    }
    if (src == 'fpv') return {'rows': const []};
    // the phone's own store: what it heard, and what it kept from the dashboard
    return b.history(q: q, dom: dom == 'rid' ? '' : dom, limit: 1000, src: src.isEmpty ? '' : (src == 'kind:wardrive' ? 'wd' : 'det'));
  }

  void _query(String v) {
    q = v.trim();
    _deb?.cancel();
    _deb = Timer(const Duration(milliseconds: 350), _load);
    setState(() {});
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([C5Gate.I, TrafficAccess.changes]),
    builder: (context, _) => _tabs(context),
  );

  Widget _tabs(BuildContext context) {
    final tab = shownDevicesTab(this.tab);
    return Column(
      children: [
        // the bar along the top; on a wide window they are down the side rail instead
        if (!RailTabs.on(context))
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 10, 16, 0),
            child: Seg<int>(stacked: true, icons: const {7: Ph.airplaneTilt,8: Ph.boat,9: Ph.broadcast}, items: devicesTabs, value: tab, off: offDevicesTabs(), onChanged: (v) => devicesTab.value = v),
          ),
        if (tab == 9) const Expanded(child: CellView()),
        if (tab == 8) const Expanded(child: AdsbModule(marine:true)),
        if (tab == 7) const Expanded(child: AdsbModule()),
        if (tab == 6) const Expanded(child: SdrModule()),
        if (tab == 5) const Expanded(child: SensorsView()),
        if (tab == 4) const Expanded(child: CaptureView()),
        if (tab == 3) const Expanded(child: FoxhuntView()),
        if (tab == 2) const Expanded(child: WardriveView()),
        if (tab == 1) const Expanded(child: WatchView()),
        if (tab == 0) ..._scan(),
      ],
    );
  }

  /// One compact row of drop-downs: source, radio, node, sort, group, what caught it, export.
  Widget _controls() {
    return ShownBuilder(
      listenable: App.I.m,
      builder: (_, _) => ChipRow(
        padding: const EdgeInsets.fromLTRB(16, 8, 16, 6),
        children: [
          PickChip<String>(
            label: 'Source',
            value: src,
            items: sourceItems(),
            onChanged: (v) {
              setState(() => src = v);
              _load();
            },
          ),
          PickChip<String>(
            label: 'Radio',
            value: dom,
            items: const [('', 'All'), ('ble', 'Bluetooth'), ('wifi', 'Wi-Fi'), ('rid', 'Drones'), ('sense', 'Mesh sensors')],
            onChanged: (v) {
              setState(() => dom = v);
              _load();
            },
          ),
          NodePick(
            value: node,
            onChanged: (v) {
              setState(() => node = v);
              _load();
            },
          ),
          PickChip<String>(
            label: 'Sort',
            icon: Ph.sortDescending,
            value: sort,
            lit: false,
            items: const [('last', 'Last heard'), ('signal', 'Signal'), ('hits', 'Hits'), ('name', 'Name')],
            onChanged: (v) {
              setState(() => sort = v);
              _load();
            },
          ),
          PickChip<String>(
            label: 'Group',
            icon: Ph.folderSimple,
            value: groupFilterItems().any((g) => g.$1 == group) ? group : '',
            items: groupFilterItems(),
            onChanged: (v) {
              setState(() => group = v);
              _load();
            },
          ),
          if (src != 'kind:wardrive' && src != 'fpv')
            PickChip<String>(
              label: 'Caught by',
              icon: Ph.funnel,
              value: caughtItems().any((c) => c.$1 == caught) ? caught : '',
              items: caughtItems(),
              onChanged: (v) {
                setState(() => caught = v);
                _load();
              },
            ),
          Chip2(
            'Export',
            icon: Ph.export,
            onTap: () => historyTools(
              context,
              filter: ExportFilter(q: q, node: node, dom: dom),
              node: node,
            ),
          ),
        ],
      ),
    );
  }

  int Function(R, R) _cmp<R>(double Function(R) last, int? Function(R) best, int Function(R) hits, String Function(R) name) => switch (sort) {
    'signal' => (a, b) => (best(b) ?? -200).compareTo(best(a) ?? -200),
    'hits' => (a, b) => hits(b).compareTo(hits(a)),
    'name' => (a, b) => name(a).toLowerCase().compareTo(name(b).toLowerCase()),
    _ => (a, b) => last(b).compareTo(last(a)),
  };

  Widget _row(Map<String, dynamic> r) => r['fpv'] == true
      ? Builder(
          builder: (context) => RowZoom.of(App.I.s.feedZoom).scaleText(
            context,
            FpvDetRow(
              FpvDet(
                ts: (r['last'] as num).toDouble(),
                mhz: r['mhz'] as int,
                channel: r['channel'] as int,
                level: (r['level'] as num).toDouble(),
                node: (r['nodes'] as List).isEmpty ? '' : '${(r['nodes'] as List).first}',
              ),
              // the row stands for its channel: deleting it takes every find there
              channel: true,
              onDeleted: () => _deleted((x) => x['fpv'] == true && x['channel'] == r['channel']),
            ),
          ),
        )
      : _HistRow(
          r,
          zoom: App.I.s.feedZoom,
          onDeleted: () {
            final mac = '${r['mac']}'.toUpperCase();
            _deleted((x) => x['fpv'] != true && '${x['wd'] ?? ''}'.isEmpty && '${x['mac']}'.toUpperCase() == mac);
          },
        );

  /// A row deleted from its long press (det_menu.dart): out of the list at once, held still
  /// or not, and the stored rows read again.
  void _deleted(bool Function(Map<String, dynamic> r) gone) {
    if (!mounted) return;
    feedHold.drop(gone);
    setState(() => rows.removeWhere(gone));
    _load();
  }

  static const _liveS = 600.0; // "heard now": the last 10 minutes
  int _cap = 300;

  // Each row kept while what it shows reads the same ([_rowSig]): the list is drawn again up to
  // four times a second on a busy mesh, and every row on screen built again each time was the
  // most of each redraw (the list stuttered under a finger, and with it the rest of the app).
  var _rowKept = <String, (String, Widget)>{};

  /// What a row shows: its record's fields, its name and its nodes' names as they read now,
  /// whether it was heard in the last minute (its dot), the list's zoom.
  String _rowSig(Map<String, dynamic> r) {
    final m = App.I.m;
    final mac = '${r['mac']}';
    final last = (r['last'] as num?)?.toDouble() ?? 0;
    final name = '${r['name'] ?? ''}';
    return [
      mac, r['wd'], r['dom'], name, r['descr'], r['type'], r['best'], r['hits'], last, r['sec'], r['ch'], //
      r['fpv'], r['mhz'], r['channel'], r['level'], r['node'],
      App.I.s.feedZoom,
      m.now - last < nowS,
      deviceTitle(mac.toUpperCase(), name.isNotEmpty ? name : '${r['descr'] ?? ''}'),
      for (final n in (r['nodes'] as List? ?? const [])) m.nodeName('$n'),
    ].join('\u0001');
  }

  /// [r]'s row: the one already built while it reads the same, else a new one; noted in [next].
  Widget _keptRow(Map<String, dynamic> r, Map<String, (String, Widget)> next) {
    final key = r['fpv'] == true ? 'fpv|${r['channel']}' : '${r['wd'] ?? ''}|${'${r['mac']}'.toUpperCase()}';
    final sig = _rowSig(r);
    final k = _rowKept[key];
    final w = k != null && k.$1 == sig ? k.$2 : _row(r);
    next[key] = (sig, w);
    return w;
  }

  /// Everything in one list, newest first: devices your filters caught (live targets, the
  /// latest catches, the stored history) and what the wardrivers heard (live from the mesh
  /// and stored), each device once, narrowed by the chips.
  List<Widget> _scan() => [
    Expanded(
      child: Builder(
        builder: (context) {
          final m = App.I.m;
          final now = m.now;
          final ql = q.toLowerCase();
          bool text(String mac, String name, String descr) =>
              ql.isEmpty || '$mac $name $descr ${m.aliasOf(mac)} ${Lookup.I.vendor(mac) ?? ''}'.toLowerCase().contains(ql);
          bool isDrone(String type, String descr) => (type.toUpperCase() == 'RID' || descr.startsWith('DRONE')) && !dsPing(descr);
          // what each source can hold: wardrivers only wardrive rows, FPV only the receiver's
          // locks, any other kind only filter catches its nodes made
          final wds = src.isEmpty || src == 'kind:wardrive';
          final fpv = src.isEmpty || src == 'fpv';
          final dets = src != 'kind:wardrive' && src != 'fpv';
          bool srcPass(Iterable<String> nodes) => !src.startsWith('kind:') || src == 'kind:wardrive' || nodesPass(nodes, src);

          // caught and heard in the last 10 minutes: the Tab5's targets, with who hears them
          final live = !dets
              ? <Target>[]
              : (m.liveTargets.where((t) {
                  if (!domPasses(dom, t.dom, t.type, t.descr)) return false;
                  if (caught.isNotEmpty && caughtOf(t.type, t.descr) != caught) return false;
                  if (!nodesPass(t.seen.map((s) => s.node), node) || !srcPass(t.seen.map((s) => s.node))) return false;
                  if (!groupPasses(t.mac, group)) return false;
                  return text(t.mac, t.name, t.descr);
                }).toList()..sort(_cmp<Target>((t) => t.last, (t) => t.best, (t) => t.hits, (t) => deviceTitle(t.mac, t.descr))));

          // every other device once (det|mac or wd|kind|mac), the newest copy wins
          final byKey = <String, Map<String, dynamic>>{};
          void put(String key, Map<String, dynamic> r) {
            final o = byKey[key];
            if (o == null) {
              byKey[key] = r;
              return;
            }
            final last = ((r['last'] as num?) ?? 0) > ((o['last'] as num?) ?? 0);
            final hits = [(o['hits'] as num?)?.toInt() ?? 0, (r['hits'] as num?)?.toInt() ?? 0].reduce((a, b) => a > b ? a : b);
            byKey[key] = {...(last ? o : r), ...(last ? r : o), 'hits': hits};
          }

          for (final r in rows) {
            final wd = '${r['wd'] ?? ''}';
            if (wd.isEmpty ? !dets : !wds) continue;
            put(wd.isEmpty ? 'det|${'${r['mac']}'.toUpperCase()}' : 'wd|$wd|${'${r['mac']}'.toUpperCase()}', r);
          }
          for (final t in live) {
            put('det|${t.mac}', {
              'mac': t.mac,
              'dom': t.dom,
              'descr': t.descr,
              'name': t.name,
              'type': t.type,
              'first': t.first,
              'last': t.last,
              'best': t.best,
              'hits': t.hits,
              'nodes': [for (final x in t.seen) x.node],
            });
          }
          if (dets) {
            for (final d in m.dets) {
              put('det|${d.mac}', {
                'mac': d.mac,
                'dom': d.dom,
                'descr': d.descr,
                'name': d.name,
                'type': d.type,
                'last': d.ts,
                'best': d.rssi,
                'hits': 1,
                'nodes': [if (d.node.isNotEmpty) d.node],
              });
            }
          }
          // Tens of thousands of wardrive devices: listed newest first with no text, node or
          // group to match, only the newest ones the list can show are built (a record for
          // each, on every redraw, held the screen). The rest only count.
          var skipped = 0;
          if (wds) {
            final w = Wardrive.I;
            Iterable<WdDevice> wdList = w.devices.values;
            final plain = sort == 'last' && ql.isEmpty && node.isEmpty && group.isEmpty;
            if (plain) {
              final live = wdList.where((d) => now - d.last < _liveS).length;
              final int keep = math.max(_cap, live) + 300;
              if (wdList.length > keep) {
                // the newest [keep]: only they are sorted, found by the time of the [keep]-th newest
                // (one pass, [kthNewest]); sorting every device in memory (up to 20,000) four
                // times a second held the list up on a drive, scrolling or not
                final every = wdList.toList(growable: false);
                final cut = kthNewest([for (final d in every) d.last], keep);
                final newest = [for (final d in every) if (d.last >= cut) d]..sort((a, b) => b.last.compareTo(a.last));
                skipped = every.length - keep;
                wdList = newest.take(keep);
              }
            }
            var built = 0;
            void putWd(WdDevice d) {
              final dd = d.isWifi ? 'wifi' : 'ble';
              if (dom.isNotEmpty && dd != dom) return;
              final k = 'wd|${d.kind}|${d.mac}';
              if (!byKey.containsKey(k)) built++;
              put(k, {
                'mac': d.mac,
                'dom': dd,
                'descr': d.label,
                'name': '',
                'last': d.last,
                'first': d.first,
                'hits': d.seen,
                'best': d.rssi,
                'nodes': [if (d.node.isNotEmpty) d.node],
                'wd': d.kind,
                'sec': d.sec,
                'ch': d.ch,
                'dev': d, // its record, for the wide rows' intel (feed_wide.dart)
              });
            }

            for (final d in wdList) {
              putWd(d);
            }
            if (w.onDb) {
              // the database's matches past memory, and its count of every one
              for (final d in wdRows) {
                putWd(d);
              }
              final every = plain && dom != 'rid'
                  ? (dom == 'wifi' ? w.totalOf('wifi') : (dom == 'ble' ? w.total - w.totalOf('wifi') : w.total))
                  : (caught.isNotEmpty || dom == 'rid' ? 0 : wdMatch);
              skipped = math.max(0, every - built);
            }
          }

          if (fpv && dom.isEmpty && caught.isEmpty && group.isEmpty) {
            for (final d in Fpv.I.dets) {
              if (!nodePasses(d.node, node) || !text(d.name, 'FPV ${d.mhz} MHz', '')) continue;
              put('fpv|${d.channel}', {
                'fpv': true,
                'mac': d.name,
                'mhz': d.mhz,
                'channel': d.channel,
                'last': d.ts,
                'level': d.level,
                'nodes': [if (d.node.isNotEmpty) d.node],
                'hits': 1,
              });
            }
          }
          final all =
              byKey.entries
                  .where((e) {
                    final r = e.value;
                    if (r['fpv'] == true) return true;
                    final mac = '${r['mac']}'.toUpperCase();
                    final type = '${r['type'] ?? ''}', descr = '${r['descr'] ?? ''}';
                    final wd = '${r['wd'] ?? ''}'.isNotEmpty;
                    if (dom == 'rid' ? !isDrone(type, descr) : (dom.isNotEmpty && rowDom(r) != dom)) return false;
                    if (caught.isNotEmpty && (wd || caughtOf(type, descr) != caught)) return false;
                    final ns = [for (final n in (r['nodes'] as List? ?? const [])) '$n'];
                    if (!nodesPass(ns, node) || (!wd && !srcPass(ns))) return false;
                    if (!groupPasses(mac, group)) return false;
                    return text(mac, '${r['name'] ?? ''}', descr);
                  })
                  .map((e) => e.value)
                  .toList()
                ..sort(
                  _cmp<Map<String, dynamic>>(
                    (r) => (r['last'] as num?)?.toDouble() ?? 0,
                    (r) => (r['best'] as num?)?.toInt(),
                    (r) => (r['hits'] as num?)?.toInt() ?? 0,
                    (r) => deviceTitle('${r['mac']}', '${r['name'] ?? ''}'.isNotEmpty ? '${r['name']}' : '${r['descr'] ?? ''}'),
                  ),
                );
          // one stream: every device once, the one heard last on top, moving up each time
          // anything about it comes in (a catch, a sighting, a wardrive hit, an FPV lock)
          final heard = all.where((r) => now - ((r['last'] as num?)?.toDouble() ?? 0) < nowS).length;
          // scrolled down: the rows hold still (they do not move under the finger as the feed
          // comes in); back at the top they follow it again
          final (shown, fresh) = feedHold.show(all);
          final narrowed = dom.isNotEmpty || caught.isNotEmpty || node.isNotEmpty || group.isNotEmpty || ql.isNotEmpty || src.isNotEmpty;

          final kept = <String, (String, Widget)>{};
          final car = CarSplit.of(context); // a car's low, wide screen: the figures and drop-downs beside the list
          final items = <Widget>[
            if (!car) ...[
              if (!narrowed) FeedOverview(m),
              _controls(), // the drop-downs under the overview strip, scrolling with the feed
            ],
            SectionHead(
              'Devices',
              top: car ? firstHeadTop : 20,
              trailing: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  if (heard > 0) ...[const Dot(C.green, size: 7), const SizedBox(width: 6)],
                  Text('$heard LIVE  ·  ${all.length + skipped}', style: T.silk),
                ],
              ),
            ),
            if (wds && heard == 0 && (dom.isEmpty || dom == 'wifi' || dom == 'ble') && caught.isEmpty && group.isEmpty && ql.isEmpty)
              ListenableBuilder(
                listenable: Board.I,
                builder: (context, _) {
                  final b = Board.I;
                  if (!b.localLoggingOff || (node.isNotEmpty && node != b.nodeId)) return const SizedBox.shrink();
                  return Padding(
                    padding: const EdgeInsets.fromLTRB(16, 4, 16, 8),
                    child: Text('Wardriving is off on the connected OUI SPY. Saved Wi-Fi and Bluetooth entries can still appear here.', style: T.meta),
                  );
                },
              ),
            newRowsTag(fresh, feedHold.top),
            if (shown.isNotEmpty) FeedHead(zoom: App.I.s.feedZoom), // a wide list's column names
            for (final (i, r) in shown.take(_cap).indexed) ...[if (i > 0) const Divider(indent: 64), _keptRow(r, kept)],
            if (all.length > _cap || skipped > 0)
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 10, 16, 4),
                child: Btn('Show more (${all.length - _cap} left)', kind: BtnKind.ghost, onTap: () => setState(() => _cap += 300)),
              ),
            if (all.isEmpty)
              loading
                  ? const Padding(
                      padding: EdgeInsets.all(32),
                      child: Center(child: CircularProgressIndicator()),
                    )
                  : linkEmpty(
                      context,
                      narrowed ? 'No matches' : 'Nothing heard yet',
                      narrowed ? 'Loosen the filters ${car ? 'beside this' : 'above'}.' : 'Signature catches and what the wardrivers hear show here as nodes report them.',
                      icon: Ph.broadcast,
                    ),
          ];
          _rowKept = kept;
          final page = RefreshIndicator(
            color: C.accent,
            onRefresh: () async {
              await App.I.link.fetchState();
              await _load();
            },
            // two fingers on the list: its rows grow or shrink, more or fewer on screen (pinch_zoom.dart)
            child: PinchZoom(
              level: App.I.s.feedZoom,
              onChanged: (z) {
                setState(() => App.I.s.feedZoom = z);
                App.I.s.save();
              },
              child: NotificationListener<ScrollNotification>(
                onNotification: _onScroll,
                child: ListView(controller: feedHold.sc, padding: const EdgeInsets.only(bottom: 16), children: items),
              ),
            ),
          );
          return car ? CarSplit(side: [_controls(), FeedOverview(m)], child: page) : page;
        },
      ),
    ),
  ];
}

/// The [k]-th largest of [times] (1 is the largest), by quickselect: one pass on average, where
/// sorting them all takes many. [times] is reordered.
double kthNewest(List<double> times, int k) {
  assert(k >= 1 && k <= times.length);
  final want = k - 1; // the index it has sorted largest first
  var lo = 0, hi = times.length - 1;
  while (lo < hi) {
    final pivot = times[(lo + hi) >> 1];
    var i = lo, j = hi;
    while (i <= j) {
      while (times[i] > pivot) {
        i++;
      }
      while (times[j] < pivot) {
        j--;
      }
      if (i <= j) {
        final t = times[i];
        times[i] = times[j];
        times[j] = t;
        i++;
        j--;
      }
    }
    if (want <= j) {
      hi = j;
    } else if (want >= i) {
      lo = i;
    } else {
      return times[want];
    }
  }
  return times[want];
}

/// The Source choices: everything, each kind of node in the fleet (the usual ones always),
/// and the Recon's FPV receiver.
List<(String, String)> sourceItems() {
  final have = {for (final n in App.I.m.nodes.values) nodeKindKey(n)};
  return [
    ('', 'Everything'),
    for (final (k, l) in nodeKinds)
      if (k == 'detector' || k == 'skyspy' || k == 'wardrive' || have.contains(k)) ('kind:$k', l),
    ('fpv', 'FPV'),
  ];
}

/// The History tools: export detections (CSV / JSON, with the list's filters), the
/// sightings CSV, and clearing detections (the node picked, or all). Writes to the app's
/// documents folder and shows the path.
Future<void> historyTools(BuildContext context, {ExportFilter filter = const ExportFilter(), String node = ''}) async {
  final m = App.I.m;
  final dash = App.I.link is Dashboard;
  final one = node.isNotEmpty && !node.startsWith('kind:');
  final pick = await showSheet<String>(
    context: context,
    builder: (c) => SafeArea(
      child: ListView(
        shrinkWrap: true,
        children: [
          const SectionHead('Export'),
          Tile(
            icon: Ph.fileCsv,
            color: C.accent,
            title: 'Detections CSV',
            subtitle: Text(_filterText(filter), style: T.meta),
            onTap: () => Navigator.pop(c, 'csv'),
          ),
          Tile(
            icon: Ph.fileCode,
            color: C.accent,
            title: 'Detections JSON',
            subtitle: Text(_filterText(filter), style: T.meta),
            onTap: () => Navigator.pop(c, 'json'),
          ),
          Tile(
            icon: Ph.mapTrifold,
            color: C.accent,
            title: 'Detections KML',
            subtitle: Text('${_filterText(filter)}: a placemark a detection, where it was made', style: T.meta),
            onTap: () => Navigator.pop(c, 'kml'),
          ),
          Tile(
            icon: Ph.fileZip,
            color: C.accent,
            title: 'Detections KMZ',
            subtitle: Text('the KML zipped (Google Earth, ATAK)', style: T.meta),
            onTap: () => Navigator.pop(c, 'kmz'),
          ),
          Tile(
            icon: Ph.fileCsv,
            color: C.accent,
            title: dash ? 'Sightings CSV' : 'Devices CSV',
            subtitle: Text(dash ? 'every node join / leave the dashboard logged' : 'one row per device a node caught (drones too) that $thisMachine keeps; what a wardriver hears is under Wardrive, Export', style: T.meta),
            onTap: () => Navigator.pop(c, 'sightings'),
          ),
          const SectionHead('Clear'),
          if (one) Tile(icon: Ph.trash, color: C.red, title: "Clear ${m.nodeName(node)}'s detections", titleColor: C.red, onTap: () => Navigator.pop(c, 'clear-node')),
          Tile(icon: Ph.trash, color: C.red, title: 'Clear all detections', titleColor: C.red, onTap: () => Navigator.pop(c, 'clear-all')),
          const SizedBox(height: 8),
        ],
      ),
    ),
  );
  if (pick == null || !context.mounted) return;
  if (pick.startsWith('clear')) {
    await clearDetsAsk(context, node: pick == 'clear-node' ? node : null);
    return;
  }
  m.toast('exporting…');
  try {
    final path = pick == 'sightings'
        ? await exportSightings(App.I.link)
        : await exportDetections(App.I.link, fmt: pick, filter: filter, nodeOk: (id) => nodePasses(id, filter.node), model: m);
    if (context.mounted) await showPath(context, 'Export written', path);
  } catch (e) {
    m.toast("couldn't export ($e)");
  }
}

String _filterText(ExportFilter f) {
  final p = [if (f.q.isNotEmpty) '"${f.q}"', if (f.node.isNotEmpty) nodeFilterLabel(f.node), if (f.dom.isNotEmpty) f.dom == 'ble' ? 'Bluetooth' : 'Wi-Fi'];
  return p.isEmpty ? 'everything stored' : 'only ${p.join(', ')}';
}

class _HistRow extends StatelessWidget {
  const _HistRow(this.r, {this.zoom = 1, this.onDeleted});
  final Map<String, dynamic> r;
  final int zoom; // the list's step (pinch_zoom.dart): compact, as it was, large

  /// It was deleted from its long press: the list drops it at once.
  final VoidCallback? onDeleted;

  bool _drone(String mac) => domPasses('rid', '', '${r['type'] ?? ''}', '${r['descr'] ?? ''}') || knownDrone(mac);

  /// A long press (a right click on a desktop): delete it (det_menu.dart); a drone with its log.
  /// A wardriven device is no detection: the sheet says it goes with its wardrive.
  void _menu(BuildContext context) {
    final mac = '${r['mac']}'.toUpperCase();
    final name = '${r['name'] ?? ''}';
    deviceDetMenu(
      context,
      mac,
      title: deviceTitle(mac, name.isNotEmpty ? name : '${r['descr'] ?? ''}'),
      drone: _drone(mac),
      wardrive: '${r['wd'] ?? ''}'.isNotEmpty,
      deleted: onDeleted,
    );
  }

  /// Its sheet: a wardriven device's, else the device page.
  Future<void> _open(BuildContext context) async {
    final mac = '${r['mac']}'.toUpperCase();
    if (_drone(mac)) return openDevice(context, mac, drone: true);
    final wd = '${r['wd'] ?? ''}';
    final wdDev = wd.isEmpty ? null : Wardrive.I.devices['$wd|$mac'];
    if (wdDev != null) return wardriveDeviceSheet(context, wdDev);
    // heard a while ago: its record from the database
    final d = wd.isEmpty ? null : await Wardrive.I.lookup(wd, mac);
    if (!context.mounted) return;
    d != null ? await wardriveDeviceSheet(context, d) : openDevice(context, mac);
  }

  // a wide list (the Mac app): the same row with its intel in columns (feed_wide.dart)
  @override
  Widget build(BuildContext context) => LayoutBuilder(
    builder: (context, box) {
      final cols = FeedCols.of(box.maxWidth);
      if (cols != null) return FeedWideRow(r, cols: cols, zoom: zoom, onTap: () => _open(context), onLongPress: () => _menu(context));
      return _narrow(context);
    },
  );

  Widget _narrow(BuildContext context) {
    final z = RowZoom.of(zoom);
    final m = App.I.m;
    final mac = '${r['mac']}'.toUpperCase();
    final d = rowDom(r);
    final best = (r['best'] as num?)?.toInt();
    final nodes = (r['nodes'] as List? ?? const []).map((n) => m.nodeName('$n')).join(', ');
    final wd = '${r['wd'] ?? ''}';
    final wdDev = wd.isEmpty ? null : Wardrive.I.devices['$wd|$mac'];
    final title = deviceTitle(mac, '${r['name'] ?? ''}'.isNotEmpty ? '${r['name']}' : '${r['descr'] ?? ''}');
    return z.scaleText(
      context,
      InkWell(
      onTap: () => _open(context),
      onLongPress: () => _menu(context),
      onSecondaryTap: () => _menu(context),
      child: Padding(
        padding: EdgeInsets.symmetric(horizontal: 16, vertical: z.padV),
        child: Row(
          children: [
            IconTile(domIcon(d), wd.isEmpty ? C.dom(d) : (wdDev != null ? wdColor(wdDev) : C.muted), size: z.icon, art: d == 'sense' ? senseArt : null),
            const SizedBox(width: 12),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  // wraps, never cut short (compact or not)
                  Text(title, style: T.row),
                  SizedBox(height: zoom == 0 ? 1 : 3),
                  // its MAC whole on one line (it shrinks to fit rather than break between its
                  // bytes), the nodes that heard it beside it or under it
                  Wrap(
                    spacing: 8,
                    runSpacing: 1,
                    children: [
                      FittedBox(
                        fit: BoxFit.scaleDown,
                        alignment: Alignment.centerLeft,
                        child: Text(mac, maxLines: 1, softWrap: false, style: T.code),
                      ),
                      // (a car: under it, as a rule, where a dot before it says nothing)
                      if (nodes.isNotEmpty) Text(CarScreen.I.on ? nodes : '·  $nodes', style: T.code),
                    ],
                  ),
                ],
              ),
            ),
            const SizedBox(width: 8),
            Column(
              crossAxisAlignment: CrossAxisAlignment.end,
              children: [
                Row(
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    // here now (heard in the last minute): green; otherwise greyed out. Plain, no glow
                    Dot(m.now - ((r['last'] as num?)?.toDouble() ?? 0) < nowS ? C.green : C.faint, size: 6),
                    const SizedBox(width: 6),
                    Text(clock((r['last'] as num?)?.toDouble() ?? 0, date: true), style: T.meta.copyWith(fontSize: 11.5)),
                  ],
                ),
                const SizedBox(height: 4),
                // someone a mesh sensor saw was heard by no radio: how far from the sensor
                if (d == 'sense')
                  Text('${r['hits'] ?? 0}x  ${senseDesc('${r['descr'] ?? ''}').dist?.toStringAsFixed(1) ?? '-'} m', style: T.code.copyWith(fontSize: 11, color: C.person))
                else
                  Text('${r['hits'] ?? 0}x  ${best ?? '-'} dBm', style: T.code.copyWith(fontSize: 11, color: C.rssi(best))),
              ],
            ),
          ],
        ),
      ),
      ),
    );
  }
}

/// What caught a device: Remote ID for drones, the mesh sensors for the people they saw (their
/// description is their last reading, a new one with every update), else its filter's
/// description (the vendor signature it matched), so the list can be narrowed to one of your
/// filters.
String caughtOf(String type, String descr) {
  if ((type.toUpperCase() == 'RID' || descr.startsWith('DRONE')) && !dsPing(descr)) return 'Remote ID drones';
  if (isSensed(type)) return 'Mesh sensors';
  final d = descr.replaceFirst(RegExp(r'\s*\[mesh [0-9A-F]{6}\]$'), '').trim();
  return d.isEmpty ? (type.isEmpty ? 'Unknown' : type) : d;
}

/// A Feed row's radio: someone a mesh sensor caught is the sensor's ('sense'), whatever radio the
/// row says (the boards print them as Bluetooth; an app before mesh sensors stored them so).
String rowDom(Map<String, dynamic> r) => isSensed('${r['type'] ?? ''}') ? 'sense' : '${r['dom']}';

/// The radio filter, with Drones as one of its choices.
bool domPasses(String want, String dom, String type, String descr) {
  if (want.isEmpty) return true;
  if (want == 'rid') return (type.toUpperCase() == 'RID' || descr.startsWith('DRONE')) && !dsPing(descr);
  return dom == want;
}

/// The Caught by choices: every signature that caught something, most catches first.
List<(String, String)> caughtItems() {
  final n = <String, int>{};
  final seen = <String>{};
  for (final d in App.I.m.dets) {
    if (!seen.add('${d.mac}|${d.descr}')) continue;
    final k = caughtOf(d.type, d.descr);
    n[k] = (n[k] ?? 0) + 1;
  }
  final ks = n.keys.toList()..sort((a, b) => n[b]!.compareTo(n[a]!));
  return [('', 'Any signature'), for (final k in ks.take(40)) (k, '$k  (${n[k]})')];
}
