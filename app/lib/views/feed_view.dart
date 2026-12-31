// LIVE: the Tab5's overview KPIs on top, the detection feed under them.
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/ble_link.dart' show bleHere;
import '../data/usb_link.dart' show usbHere;
import '../data/desk.dart' show theMachine;
import '../data/fpv.dart';
import '../data/model.dart';
import '../data/tri.dart';
import '../data/macdb.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';

class FeedView extends StatefulWidget {
  const FeedView({super.key});
  @override
  State<FeedView> createState() => _FeedViewState();
}

class _FeedViewState extends State<FeedView> {
  String dom = ''; // '', ble, wifi, rid
  String node = ''; // '', kind:<detector|skyspy|wardrive>, or a node id
  String kind = ''; // '', tracker, meshtastic (det_kinds.dart)

  @override
  void initState() {
    super.initState();
    // the feed is always built: it starts the device trails the device page draws
    TriTrails.I.attach(App.I.m);
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    return ListenableBuilder(
      listenable: m,
      builder: (context, _) {
        final list = m.dets.where((d) => (dom == 'rid' ? isDrone(d) : (dom.isEmpty || d.dom == dom)) && nodePasses(d.node, node) && kindPasses(d, kind)).toList();
        final kinds = {for (final n in m.nodes.values) nodeKindKey(n)};
        final nodes = m.nodes.values.toList()..sort((a, b) => a.label.toLowerCase().compareTo(b.label.toLowerCase()));
        if (node.isNotEmpty && !node.startsWith('kind:') && !m.nodes.containsKey(node)) node = '';
        return RefreshIndicator(
          color: C.accent,
          backgroundColor: C.panel,
          onRefresh: App.I.link.fetchState,
          child: CustomScrollView(
            slivers: [
              SliverToBoxAdapter(child: FeedOverview(m)),
              SliverToBoxAdapter(
                child: Padding(
                  padding: const EdgeInsets.fromLTRB(16, 14, 16, 6),
                  child: Seg<String>(
                    items: const [('', 'All'), ('ble', 'Bluetooth'), ('wifi', 'Wi-Fi'), ('rid', 'Drones')],
                    value: dom,
                    onChanged: (v) => setState(() => dom = v),
                  ),
                ),
              ),
              SliverToBoxAdapter(child: KindChips(dets: m.dets, value: kind, onChanged: (v) => setState(() => kind = v))),
              if (m.nodes.length > 1 || kinds.length > 1)
                SliverToBoxAdapter(
                  child: ChipRow(
                    padding: const EdgeInsets.fromLTRB(16, 2, 16, 6),
                    children: [
                      for (final (k, l) in nodeKinds)
                        if (kinds.contains(k)) Chip2(l, on: node == 'kind:$k', onTap: () => setState(() => node = node == 'kind:$k' ? '' : 'kind:$k')),
                      if (kinds.isNotEmpty) Container(width: 1, height: 22, color: C.silkLine),
                      for (final (i, n) in nodes.indexed)
                        Chip2(n.label, on: node == n.id, color: C.hue(n.hue, i), onTap: () => setState(() => node = node == n.id ? '' : n.id)),
                    ],
                  ),
                ),
              if (list.isEmpty)
                SliverFillRemaining(hasScrollBody: false, child: linkEmpty(context, 'Nothing heard yet', 'Detections show up here the moment a node hears something.'))
              else
                SliverList.separated(itemCount: list.length, separatorBuilder: (_, _) => const Divider(indent: 64), itemBuilder: (_, i) => DetRow(list[i])),
              const SliverToBoxAdapter(child: SizedBox(height: 16)),
            ],
          ),
        );
      },
    );
  }
}

/// The empty state, or why there is no data: nothing is connected. Named for what is switched
/// on: the board (Bluetooth or USB) first, the dashboard only when it is the one way in.
Widget linkEmpty(BuildContext context, String title, String body, {IconData icon = Ph.waveform, String? art}) {
  final m = App.I.m, s = App.I.s;
  if (m.link == Link.up) return Empty(title, body: body, icon: icon, art: art);
  final searching = m.lastError.startsWith('looking') || m.link == Link.connecting;
  final dashOnly = s.useDash && !s.useBle && !s.useUsb;
  final String head, why;
  if (dashOnly) {
    head = searching ? 'Looking for the dashboard' : "Can't reach the dashboard";
    why = searching
        ? 'Searching this network. Or set its address by hand.'
        : (m.target.isNotEmpty ? '${m.target.replaceFirst(RegExp(r'^https?://'), '')} is not answering.' : 'No address is set and none was found on this network.');
  } else {
    head = searching ? 'Looking for your board' : 'No board connected';
    why = !s.useBle && !s.useUsb
        ? (bleHere ? (usbHere ? 'Switch on Bluetooth or USB in Settings.' : 'Switch on Board over Bluetooth in Settings.') : 'Switch on Board on USB in Settings.')
        : [
            if (s.useBle) 'Bluetooth: ${s.bleName.isNotEmpty ? s.bleName : 'the closest OUI-SPY board'}',
            if (s.useUsb) 'USB: plug a board into $theMachine',
          ].join('  ·  ');
  }
  return Empty(
    head,
    body: why,
    icon: searching ? Ph.magnifyingGlass : Ph.plugs,
    color: searching ? C.amber : C.red,
    action: Btn(
      'Connection settings',
      icon: Ph.gearSix,
      onTap: () => openSettings(context),
    ),
  );
}

/// The overview as one printed strip: six readouts in a row, the last 24 hours under them.
class FeedOverview extends StatelessWidget {
  const FeedOverview(this.m, {super.key});
  final Model m;
  @override
  Widget build(BuildContext context) {
    // everything heard in the last minute (here now), as the Devices list counts it: filter
    // catches, what the wardrivers hear, FPV locks (each device once)
    const liveS = nowS;
    final heard = <String>{
      for (final t in m.targets.values)
        if (m.now - t.last < liveS) t.mac.toUpperCase(),
      for (final d in Wardrive.I.devices.values)
        if (m.now - d.last < liveS) d.mac.toUpperCase(),
      for (final d in Fpv.I.dets)
        if (m.now - d.ts < liveS) 'fpv|${d.channel}',
    };
    final live = heard.length;
    // TODAY and MACS from everything this phone has (the board on it, every node through
    // the dashboard, what it kept), so they count with the dashboard away; the dashboard's
    // own figures win when they are higher (it remembers further back). With the database
    // they are its counts: every MAC ever kept, not only those in memory.
    final mid = timeNow();
    final midnight = DateTime(mid.year, mid.month, mid.day).millisecondsSinceEpoch / 1000;
    final all = <String>{}, today = <String>{};
    void add(String mac, double last) {
      final k = mac.toUpperCase();
      all.add(k);
      if (last >= midnight) today.add(k);
    }
    for (final t in m.targets.values) {
      add(t.mac, t.last);
    }
    for (final d in m.dets) {
      add(d.mac, d.ts);
    }
    final db = MacDb.I;
    if (db == null) {
      for (final d in Wardrive.I.devices.values) {
        add(d.mac, d.last);
      }
    }
    int most(Object? dash, int mine) => math.max((dash as num?)?.toInt() ?? 0, mine);
    final day = most(m.stats['day'], math.max(today.length, db?.macToday ?? 0));
    final macs = most(m.stats['macs'], math.max(all.length, db?.macTotal ?? 0));
    final allUp = m.nodesOnline == m.nodes.length && m.nodes.isNotEmpty;
    // the last 24 hours, oldest first: each device heard that hour (catches, detections and
    // every wardrive sighting, from every node), the dashboard's count when it is higher
    final nowH = (clockNow()) ~/ 3600;
    // the wardrivers' devices each hour as they are, and only the catches and detections they
    // do not already hold beside them: copying each hour's whole set to add a few (thousands
    // in the hour of a drive, on every redraw of the list) held the list up
    final wdHours = Wardrive.I.hourMacs;
    final extra = <int, Set<String>>{};
    void also(double ts, String mac) {
      final h = ts ~/ 3600, k = mac.toUpperCase();
      if (!(wdHours[h]?.contains(k) ?? false)) (extra[h] ??= <String>{}).add(k);
    }
    for (final d in m.dets) {
      also(d.ts, d.mac);
    }
    for (final t in m.targets.values) {
      also(t.last, t.mac);
    }
    int heardIn(int h) => (wdHours[h]?.length ?? 0) + (extra[h]?.length ?? 0);
    final dashHours = [for (final h in m.hourly) (h['c'] as num?)?.toInt() ?? 0];
    final dbHours = db?.perHour ?? const <int, int>{};
    final hours = [
      for (var i = 0; i < 24; i++)
        math.max(math.max(heardIn(nowH - 23 + i), dbHours[nowH - 23 + i] ?? 0), dashHours.length == 24 ? dashHours[i] : 0),
    ];
    return ReadoutStrip(
      compact: true,
      [
        ('Nodes', '${m.nodesOnline}/${m.nodes.length}', m.nodes.isEmpty ? C.text : (allUp ? C.green : C.amber)),
        ('Now', '$live', C.green),
        ('Drones', '${m.liveDrones}', m.liveDrones > 0 ? C.hot : C.pink),
        ('Today', '$day', C.cyan),
        (m.muteAll ? 'Silent' : 'Alerts', '${m.alertsUnacked}', m.alertsUnacked > 0 ? C.red : C.amber),
        ('MACs', '$macs', C.violet),
      ],
      footer: Padding(
        padding: const EdgeInsets.fromLTRB(12, 4, 12, 4),
        child: Row(
          children: [
            Text('24H', style: T.silk.copyWith(fontSize: 8.5)),
            const SizedBox(width: 8),
            Expanded(
              child: SizedBox(
                height: 12,
                child: CustomPaint(painter: _Bars(hours), size: Size.infinite),
              ),
            ),
            const SizedBox(width: 8),
            Text('${hours.fold(0, (a, b) => a + b)}', style: T.code.copyWith(fontSize: 11, color: C.soft)),
          ],
        ),
      ),
    );
  }
}

class _Bars extends CustomPainter {
  _Bars(this.v);
  final List<int> v;
  @override
  void paint(Canvas c, Size s) {
    final n = v.isEmpty ? 24 : v.length;
    final mx = v.isEmpty ? 1 : math.max(1, v.reduce(math.max));
    final w = s.width / n;
    for (var i = 0; i < n; i++) {
      final x = i < v.length ? v[i] : 0;
      final h = x == 0 ? 2.0 : math.max(4.0, s.height * x / mx);
      final r = RRect.fromRectAndRadius(Rect.fromLTWH(i * w + 1.5, s.height - h, w - 3, h), const Radius.circular(2));
      c.drawRRect(r, Paint()..color = x == 0 ? C.line2 : Color.lerp(C.accent.withValues(alpha: 0.45), C.accent, x / mx)!);
    }
  }

  @override
  bool shouldRepaint(_Bars o) => true;
}
