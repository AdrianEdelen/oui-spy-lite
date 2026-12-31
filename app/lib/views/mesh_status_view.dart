// MESH STATUS: both meshes at a glance (meshstatus.js). The ESP-NOW fleet (who is up,
// channel, rate, encryption, wrong-key frames, replays), who hears whom from each node's
// reported neighbours (cfg.nbr), the Meshtastic link and the dashboard's USB feeds
// (/api/meshstatus), the fleet key's status (present and fingerprint only: a key is never
// shown or made here), and the commands the dashboard ran (/api/jobs, polled while open).
// On a node's USB the dashboard-only parts give way to what the phone knows itself.
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:intl/intl.dart' show DateFormat;
import 'package:shared_preferences/shared_preferences.dart';

import '../data/car_screen.dart';
import '../data/dashboard.dart';
import '../data/model.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'fleet_control_view.dart';
import '../data/desk.dart' show thisMachine;

class MeshStatusView extends StatefulWidget {
  const MeshStatusView({super.key});
  @override
  State<MeshStatusView> createState() => _MeshStatusViewState();
}

class _MeshStatusViewState extends State<MeshStatusView> {
  Map<String, dynamic>? ms, key;
  List<Map<String, dynamic>> jobs = [];
  Timer? _t;
  int _n = 0;

  Dashboard? get dash => App.I.link is Dashboard ? App.I.link as Dashboard : null;

  /// The counters as they stood at the last RESET here (null: never, or cleared).
  MeshCountBase? _base;

  @override
  void initState() {
    super.initState();
    _poll();
    _t = Timer.periodic(const Duration(seconds: 3), (_) => _poll());
    unawaited(
      MeshCountBase.load().then((b) {
        if (mounted) setState(() => _base = b);
      }),
    );
  }

  @override
  void dispose() {
    _t?.cancel();
    super.dispose();
  }

  bool _busy = false; // a poll in flight: a slow dashboard must not stack them up

  Future<void> _poll() async {
    final d = dash;
    if (d == null || _busy) return;
    _busy = true;
    final Object? j, s, k;
    try {
      final n = _n++;
      j = await d.getJson('/api/jobs');
      s = n % 2 == 0 ? await d.getJson('/api/meshstatus') : null;
      k = n % 10 == 0 ? await d.getJson('/api/fleetkey/status') : null;
    } finally {
      _busy = false;
    }
    if (!mounted) return;
    setState(() {
      if (j is List) jobs = [for (final x in j.take(40)) (x as Map).cast<String, dynamic>()];
      if (s is Map) ms = s.cast<String, dynamic>();
      if (k is Map) key = k.cast<String, dynamic>();
    });
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    return ReconPage(
      maxWidth: deskPageW,
      title: 'MESH STATUS',
      body: ListenableBuilder(
        listenable: m,
        builder: (context, _) {
          final nodes = m.nodes.values.toList()..sort((a, b) => a.isHome != b.isHome ? (a.isHome ? -1 : 1) : a.label.compareTo(b.label));
          return RefreshIndicator(
            color: C.accent,
            onRefresh: () async {
              _n = 0;
              await _poll();
            },
            child: ListView(
              padding: const EdgeInsets.only(bottom: 30),
              children: [
                _espnow(m, nodes),
                if (dash != null) ...[_meshtastic(), _usb()],
                _key(m),
                SectionHead('Who hears whom', trailing: Text('rows hear columns', style: T.meta)),
                if (nodes.isEmpty) Panel(child: Text('No nodes yet.', style: T.meta)) else _matrix(m, nodes),
                Padding(
                  padding: const EdgeInsets.fromLTRB(20, 2, 20, 0),
                  child: Text('What each node last reported hearing. Strong >= -60 dBm, good >= -72, weak >= -85, poor below.', style: T.meta.copyWith(fontSize: 11.5)),
                ),
                ..._jobs(),
              ],
            ),
          );
        },
      ),
    );
  }

  // ---- tiles

  Widget _tile(String title, Color c, String big, List<String> lines, {List<Color?> colors = const []}) => Panel(
    edge: c == C.muted ? null : c,
    padding: const EdgeInsets.fromLTRB(14, 12, 14, 12),
    child: Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Dot(c, size: 7),
            const SizedBox(width: 8),
            Text(title.toUpperCase(), style: T.label),
            const Spacer(),
            if (big.isNotEmpty) Text(big, style: T.num.copyWith(fontSize: 20, color: c == C.muted ? C.text : c)),
          ],
        ),
        for (final (i, l) in lines.indexed)
          if (l.isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(top: 6),
              child: Text(l, style: T.meta.copyWith(color: i < colors.length ? colors[i] : null)),
            ),
      ],
    ),
  );

  /// The TLM of the board on the phone (USB or Bluetooth), or empty.
  Map<String, dynamic> _boardTlm(Model m) {
    final id = App.I.local?.selfId ?? '';
    return id.isEmpty ? const {} : (m.nodes[id]?.tlm ?? const {});
  }

  Widget _espnow(Model m, List<FleetNode> nodes) {
    final e = (ms?['espnow'] as Map?)?.cast<String, dynamic>();
    // with no home on a link (a Recon, a remote), the board on the phone says how its mesh
    // is: its own TLM's channel, rate, key and counters (it reported "NOT encrypted" before,
    // reading an empty home)
    final h = m.home.isNotEmpty ? m.home : _boardTlm(m);
    final on = nodes.where((n) => n.online).length;
    final total = nodes.length;
    final ch = e?['ch'] ?? h['ch'];
    final rate = '${e?['rate'] ?? h['rate'] ?? '?'}';
    final rateName = const {'lr250k': 'LR 250 kbps', 'lr500k': 'LR 500 kbps'}[rate] ?? rate;
    final enc = e != null ? e['enc'] == true : h['enc'] == 1 || h['enc'] == true;
    // a board with its mesh switched off (role solo) sends nothing over the air: no key
    // to report, and no plaintext either
    final meshOff = e == null && h['role'] == 'solo';
    int n(String k, String hk) => ((e?[k] ?? h[hk]) as num?)?.toInt() ?? 0;
    final homeUp = h['alive'] != false && h.isNotEmpty;
    final node = '${h['id'] ?? ''}';
    final up = (h['up'] as num?)?.toInt() ?? 0;
    final shown = meshCountsShown(node, up, n('auth_fail', 'eauth'), n('replays', 'ereplay'), n('lost', 'dlost'), _base);
    // the outline lights only for what is wrong with this mesh: the home silent, frames in the
    // clear, a node down. Frames under another key are other boards' (the user's own still on an
    // older fleet key, anyone's ESP-NOW gear): counted, never an alarm (it lit the whole card red
    // over "wrong key 6968" with 2 of 2 up; the user: "Mesh status red box looks like shit")
    final edge = !homeUp || (!enc && !meshOff) ? C.red : (total > 0 && on < total ? C.amber : null);
    final any = shown.auth + shown.rep + shown.lost > 0;
    return Group(
      title: 'ESP-NOW mesh',
      top: firstHeadTop,
      edge: edge,
      children: [
        KV('Nodes', total == 0 ? 'None heard yet' : '$on of $total up', color: total == 0 ? C.muted : (on == total ? C.green : (on == 0 ? C.red : C.amber))),
        if (meshOff)
          const KV('Mesh', 'Switched off on this board', color: C.muted)
        else ...[
          KV('Channel', '${ch ?? '?'}, $rateName'),
          KV('Sealed', enc ? 'With the fleet key' : 'NOT encrypted', color: enc ? C.green : C.red, icon: Ph.lockKey),
        ],
        KV('Home', homeUp ? (up > 0 ? 'Up ${dur(up)}' : 'Up') : 'Silent', color: homeUp ? C.text : C.red),
        // the board's counters, since it started or since RESET here
        Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 12, 12, 0),
              child: Row(
                children: [
                  Expanded(child: Text((shown.since == null ? 'Counted since the board started' : 'Counted since ${_when(shown.since!)}').toUpperCase(), style: T.silk)),
                  if (any && node.isNotEmpty)
                    InkWell(
                      key: const ValueKey('mesh-counts-reset'),
                      onTap: () => unawaited(_reset(node, up, n('auth_fail', 'eauth'), n('replays', 'ereplay'), n('lost', 'dlost'))),
                      child: Tag('Reset', color: C.accent),
                    ),
                ],
              ),
            ),
            Row(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Expanded(child: Stat('Other keys', '${shown.auth}', sub: 'not this mesh')),
                Expanded(child: Stat('Replays', '${shown.rep}', color: shown.rep > 0 ? C.amber : C.text)),
                Expanded(child: Stat('Undelivered', '${shown.lost}', color: shown.lost > 0 ? C.amber : C.text)),
              ],
            ),
          ],
        ),
      ],
    );
  }

  /// RESET: the counters count again from now (here only: the board's own run on).
  Future<void> _reset(String node, int up, int auth, int rep, int lost) async {
    final b = MeshCountBase(node: node, up: up, auth: auth, rep: rep, lost: lost, at: timeNow());
    setState(() => _base = b);
    await b.save();
  }

  static String _when(DateTime t) {
    final now = timeNow();
    final today = t.year == now.year && t.month == now.month && t.day == now.day;
    return DateFormat(today ? 'HH:mm' : 'd MMM HH:mm').format(t);
  }

  Widget _meshtastic() {
    final t = (ms?['meshtastic'] as Map?)?.cast<String, dynamic>();
    if (t == null) return _tile('Meshtastic', C.muted, '', ['reading the dashboard']);
    final enabled = t['enabled'] == true;
    final link = (t['link'] as Map?)?.cast<String, dynamic>();
    final ready = t['state'] == 'ready';
    final linked = link != null && ((link['age'] as num?) ?? 1e9) < 900;
    final c = !enabled ? C.muted : (!ready ? C.red : (linked ? C.green : C.amber));
    final linkLine = link == null
        ? 'field Tab5: not heard since the dashboard started'
        : 'field Tab5${link['node'] != null ? ' (on ${App.I.m.nodeName('${link['node']}')})' : ''}, radio ${link['from'] ?? '?'}: ${dur((link['age'] as num?) ?? 0)} ago'
              '${link['rssi'] != null ? ', ${link['rssi']} dBm' : ''}${link['snr'] != null ? ', SNR ${link['snr']}' : ''}${link['wifi'] == true ? ', on Wi-Fi' : ', over LoRa'}';
    return _tile(
      'Meshtastic',
      c,
      (enabled ? '${t['state'] ?? '?'}' : 'off').toUpperCase(),
      [
        enabled ? '${t['radio'] ?? 'radio ?'} on ${t['channel'] ?? '?'}' : 'turn it on in the dashboard\'s Settings',
        if (enabled) 'sent ${t['sent'] ?? 0}, failed ${t['failed'] ?? 0}, waiting ${t['queued'] ?? 0}, nodes heard ${t['heard'] ?? 0}',
        if ('${t['error'] ?? ''}'.isNotEmpty) '${t['error']}' else if (enabled) linkLine,
      ],
      colors: [null, null, '${t['error'] ?? ''}'.isNotEmpty ? C.red : null],
    );
  }

  Widget _usb() {
    final u = (ms?['usb'] as Map?)?.cast<String, dynamic>() ?? const {};
    const names = {'serial': 'Home node', 'bridge': 'Tab5 bridge', 'wardrive-usb': 'Wardriver'};
    final t = (ms?['meshtastic'] as Map?)?.cast<String, dynamic>();
    final rows = <(String, bool, String)>[
      for (final e in u.entries)
        if (e.value is Map) (names[e.key] ?? e.key, (e.value as Map)['connected'] == true, '${(e.value as Map)['port'] ?? (e.value as Map)['detail'] ?? ''}'),
      if (t?['port'] != null) ('Meshtastic radio', t?['state'] == 'ready', '${t?['port']}'),
    ];
    return Group(
      title: 'USB on the dashboard',
      children: [
        if (rows.isEmpty)
          Padding(
            padding: const EdgeInsets.all(16),
            child: Text(ms == null ? 'reading the dashboard' : 'nothing reported', style: T.meta),
          ),
        for (final (name, up, detail) in rows)
          Padding(
            padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 11),
            child: Row(
              children: [
                Dot(up ? C.green : (name == 'Wardriver' ? C.muted : C.amber), size: 7),
                const SizedBox(width: 10),
                Text(name, style: T.row.copyWith(fontSize: 14)),
                const SizedBox(width: 10),
                Expanded(
                  child: Text(detail, maxLines: 1, overflow: TextOverflow.ellipsis, textAlign: TextAlign.right, style: T.code),
                ),
              ],
            ),
          ),
      ],
    );
  }

  Widget _key(Model m) {
    final home = m.nodes.values.where((n) => n.isHome).firstOrNull;
    final hk = home?.cfg['key'];
    final hfp = '${home?.cfg['kfp'] ?? ''}';
    final present = key != null ? key!['present'] == true : hk == 1;
    final fp = key != null ? '${key!['fp'] ?? ''}' : hfp;
    final others = [
      for (final n in m.nodes.values)
        if (hfp.isNotEmpty && '${n.cfg['kfp'] ?? ''}'.isNotEmpty && '${n.cfg['kfp']}' != hfp) n.label,
    ];
    return Group(
      title: 'Fleet key',
      children: [
        KV('Key', key == null && hk == null ? 'not reported yet' : (present ? 'Present' : 'None'), color: present ? C.green : C.red),
        if (fp.isNotEmpty && fp != 'null') KV('Fingerprint', fp, monoValue: true),
        if (key != null && hfp.isNotEmpty && fp.isNotEmpty && hfp != fp) KV('Home reports', hfp, monoValue: true, color: C.red),
        if (others.isNotEmpty) KV('Other key', others.join(', '), color: C.red),
      ],
    );
  }

  // ---- who hears whom

  Widget _matrix(Model m, List<FleetNode> nodes) {
    final car = CarScreen.I.on;
    final small = T.silk.copyWith(fontSize: car ? 12 : 9.5), name = T.row.copyWith(fontSize: car ? 14 : 12.5);
    final plain = DefaultTextStyle.of(context).style, scaler = MediaQuery.textScalerOf(context);
    double wide(Iterable<String> words, TextStyle st) => [
      for (final s in words) TextPainter.computeWidth(text: TextSpan(text: s, style: plain.merge(st)), textDirection: TextDirection.ltr, textScaler: scaler),
    ].fold(0, math.max);
    // the names whole: over a column each word on a line of its own where need be, beside a row on one
    final w = math.max(car ? 74.0 : 62.0, wide([for (final n in nodes) ...n.label.split(' ')], small).ceilToDouble() + 8);
    final first = math.max(110.0, math.min(240.0, wide([for (final n in nodes) n.label], name).ceilToDouble() + 16));
    Widget head(String s, double width) => SizedBox(
      width: width,
      child: Text(s, textAlign: TextAlign.center, style: small),
    );
    return Panel(
      padding: const EdgeInsets.fromLTRB(10, 10, 10, 10),
      child: SingleChildScrollView(
        scrollDirection: Axis.horizontal,
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(crossAxisAlignment: CrossAxisAlignment.end, children: [head('HEARS', first), for (final n in nodes) head(n.label, w)]),
            const SizedBox(height: 6),
            for (final r in nodes)
              Opacity(
                opacity: r.online ? 1 : 0.5,
                child: Padding(
                  padding: const EdgeInsets.symmetric(vertical: 3),
                  child: Row(
                    children: [
                      SizedBox(
                        width: first,
                        child: Row(
                          children: [
                            Dot(r.online ? C.green : C.red, size: 6),
                            const SizedBox(width: 6),
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  Text(r.label, style: name),
                                  Text(r.online ? (r.isHome ? 'home' : '${r.peers ?? 0} peers') : 'down ${dur(r.age)}', maxLines: 1, style: T.meta.copyWith(fontSize: car ? 12 : 10.5)),
                                ],
                              ),
                            ),
                          ],
                        ),
                      ),
                      for (final c in nodes) _cell(r, c, w),
                    ],
                  ),
                ),
              ),
          ],
        ),
      ),
    );
  }

  Widget _cell(FleetNode r, FleetNode c, double w) {
    if (r.id == c.id) {
      return Container(width: w - 4, height: 30, margin: const EdgeInsets.symmetric(horizontal: 2), color: C.panel2);
    }
    final s = r.nbr.where((x) => x.node == c.id).firstOrNull;
    final known = s != null && s.rssi < 0; // 0: heard, but no sniffed RSSI yet
    final col = s == null ? C.faint : (known ? C.rssi(s.rssi) : C.muted);
    return Container(
      width: w - 4,
      height: 30,
      margin: const EdgeInsets.symmetric(horizontal: 2),
      decoration: BoxDecoration(
        borderRadius: BorderRadius.circular(2),
        border: Border.all(color: s == null ? C.silkLine : col.withValues(alpha: 0.5)),
        color: s == null ? null : col.withValues(alpha: 0.08),
      ),
      alignment: Alignment.center,
      child: s == null
          ? Text('-', style: T.code.copyWith(color: C.faint))
          : Row(
              mainAxisAlignment: MainAxisAlignment.center,
              children: [
                RssiBar(known ? s.rssi : null),
                const SizedBox(width: 4),
                Text(known ? '${s.rssi}' : '?', style: T.code.copyWith(fontSize: 11, color: col)),
              ],
            ),
    );
  }

  // ---- commands

  List<Widget> _jobs() {
    if (dash == null) {
      // on USB the phone runs the commands itself: its own log
      return [
        SectionHead('Commands', trailing: Text(thisMachine, style: T.meta)),
        ValueListenableBuilder(
          valueListenable: cmdLog,
          builder: (context, log, _) => log.isEmpty
              ? Panel(child: Text('Nothing sent yet.', style: T.meta))
              : Group(children: [for (final e in log.take(40)) _jobRow(e.label, e.target, e.ts, e.ok == null ? 'sending' : (e.ok! ? 'done' : 'failed'), e.detail, null)]),
        ),
      ];
    }
    return [
      SectionHead('Dashboard commands', trailing: Text('${jobs.length}', style: T.meta)),
      if (jobs.isEmpty)
        Panel(child: Text('No commands yet.', style: T.meta))
      else
        Group(
          children: [
            for (final j in jobs)
              _jobRow(
                '${j['label'] ?? j['op'] ?? ''}',
                '${j['target'] ?? ''}',
                (j['created'] as num?)?.toDouble() ?? 0,
                '${j['state'] ?? ''}',
                [
                  if ('${j['error'] ?? ''}'.isNotEmpty) '${j['error']}',
                  if (j['replies'] is Map && (j['replies'] as Map).isNotEmpty)
                    (j['replies'] as Map).entries.map((e) => '${App.I.m.nodeName('${e.key}')}: ${e.value is Map ? (e.value as Map)['text'] : e.value}').join(', '),
                ].join('  ·  '),
                (j['progress'] as num?)?.toInt(),
              ),
          ],
        ),
    ];
  }

  Widget _jobRow(String label, String target, double ts, String state, String detail, int? pct) {
    final c = switch (state) {
      'done' => C.green,
      'failed' => C.red,
      'partial' => C.amber,
      _ => C.accent,
    };
    final live = !const ['done', 'failed', 'partial'].contains(state);
    return Padding(
      padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 10),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(ts > 0 ? clock(ts) : '--:--', style: T.code.copyWith(fontSize: 11.5)),
              const SizedBox(width: 10),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(label, style: T.row.copyWith(fontSize: 14)),
                    const SizedBox(height: 2),
                    Text('${target == 'all' ? 'fleet' : App.I.m.nodeName(target)}${detail.isNotEmpty ? '  ·  $detail' : ''}', maxLines: 2, overflow: TextOverflow.ellipsis, style: T.meta),
                  ],
                ),
              ),
              const SizedBox(width: 8),
              Tag(state.isEmpty ? '?' : state, color: c),
            ],
          ),
          if (live && pct != null) ...[const SizedBox(height: 6), LinearProgressIndicator(value: pct.clamp(0, 100) / 100, minHeight: 3)],
        ],
      ),
    );
  }
}

/// The mesh's counters at a RESET on the mesh status page. A board counts frames under other
/// keys, replays and undelivered messages from its start, so a board up for hours near others
/// on another key showed thousands; after a reset the page counts from then. Kept on this
/// device; void once that board restarts (its uptime or a counter lower than at the reset).
class MeshCountBase {
  const MeshCountBase({required this.node, required this.up, required this.auth, required this.rep, required this.lost, required this.at});
  final String node;
  final int up, auth, rep, lost;
  final DateTime at;

  static const _prefs = 'mesh_count_base';

  Map<String, dynamic> toJson() => {'node': node, 'up': up, 'auth': auth, 'rep': rep, 'lost': lost, 'at': at.millisecondsSinceEpoch};

  static MeshCountBase? fromJson(Object? j) {
    if (j is! Map) return null;
    final node = j['node'], at = j['at'];
    if (node is! String || at is! int) return null;
    int v(String k) => (j[k] as num?)?.toInt() ?? 0;
    return MeshCountBase(node: node, up: v('up'), auth: v('auth'), rep: v('rep'), lost: v('lost'), at: DateTime.fromMillisecondsSinceEpoch(at));
  }

  static Future<MeshCountBase?> load() async {
    try {
      final raw = (await SharedPreferences.getInstance()).getString(_prefs);
      return raw == null ? null : fromJson(jsonDecode(raw));
    } catch (_) {
      return null;
    }
  }

  Future<void> save() async {
    try {
      await (await SharedPreferences.getInstance()).setString(_prefs, jsonEncode(toJson()));
    } catch (_) {}
  }
}

/// The counters to show for [node] (up [up] s): since [base] when it is that board's and the
/// board has not restarted since, else since the board started ([since] null).
@visibleForTesting
({int auth, int rep, int lost, DateTime? since}) meshCountsShown(String node, int up, int auth, int rep, int lost, MeshCountBase? base) {
  final b = base;
  if (b == null || node.isEmpty || b.node != node || up < b.up || auth < b.auth || rep < b.rep || lost < b.lost) {
    return (auth: auth, rep: rep, lost: lost, since: null);
  }
  return (auth: auth - b.auth, rep: rep - b.rep, lost: lost - b.lost, since: b.at);
}
