// CONNECTORS, in Settings itself: no page of their own (the user, 2026-11-27: "connectors should
// not be its own kindof menu. all that in main settings").
//   AtakSettings: ATAK on this machine (atak.dart: plain CoT), its switch and how it is going;
//   while it is on, what it shares and where it goes.
//   DashboardConnectors: Meshtastic's page, then where the home dashboard sends the fleet's news
//   (MQTT in, TAK and Reticulum out), each one's state with its switch, and the dashboard's data:
//   how long history is kept, and clearing it. Set-up (hosts, certificates, passwords) stays on
//   the dashboard: the app never shows a secret, and never sends one back (it only ever posts
//   the switch). The dashboard is asked only while it is reachable and Settings is in front.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/atak.dart';
import '../data/desk.dart' show thisApp, thisMachine;
import '../data/local_mesh.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'meshtastic_view.dart';
import 'shown.dart' show SelectBuilder;

/// A row with a checkbox; a tap anywhere on it flips it.
Widget _check(String title, bool v, ValueChanged<bool> flip, {String? note, Color? color}) => InkWell(
  onTap: () => flip(!v),
  child: Padding(
    padding: const EdgeInsets.fromLTRB(16, 4, 8, 4),
    child: Row(
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(title, style: T.item.copyWith(color: color)),
              if (note != null) ...[const SizedBox(height: 2), Text(note, style: T.meta)],
            ],
          ),
        ),
        Checkbox(value: v, onChanged: (x) => flip(x == true)),
      ],
    ),
  ),
);

/// A note under a group, in the page's small type.
Widget _note(String t, {Color? color}) => Padding(
  padding: const EdgeInsets.fromLTRB(20, 2, 20, 4),
  child: Text(t, style: T.meta.copyWith(height: 1.4, color: color)),
);

/// ATAK on this machine, from the app itself, whatever the source: its switch and how it is
/// going; while it is on, what it shares and where it goes.
class AtakSettings extends StatefulWidget {
  const AtakSettings({super.key});
  @override
  State<AtakSettings> createState() => _AtakSettingsState();
}

class _AtakSettingsState extends State<AtakSettings> with AutomaticKeepAliveClientMixin {
  @override
  bool get wantKeepAlive => true;

  @override
  void initState() {
    super.initState();
    // an ATAK installed since the app started is found when Settings opens
    Atak.I.probe();
  }

  @override
  Widget build(BuildContext context) {
    super.build(context);
    return ListenableBuilder(
      listenable: Atak.I,
      builder: (context, _) {
        final a = Atak.I;
        final (sw, sc) = switch (a.route) {
          'cot' => (a.atakPkgs.isEmpty ? 'No ATAK found' : 'Sending CoT', a.atakPkgs.isEmpty ? C.amber : C.green),
          'idle' => ('Nothing to send', C.amber),
          _ => ('Off', C.muted),
        };
        return Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Group(
              title: 'ATAK',
              trailing: Row(
                children: [
                  Dot(sc, size: 7),
                  const SizedBox(width: 6),
                  Text(sw, style: T.meta.copyWith(color: sc)),
                ],
              ),
              children: [
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 6, 10, 6),
                  child: Row(
                    children: [
                      IconTile(Ph.mapPin, a.on ? C.accent : C.muted),
                      const SizedBox(width: 12),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text('Enabled', style: T.item),
                            const SizedBox(height: 2),
                            Text('The mesh on ATAK\'s map, on $thisMachine', style: T.meta),
                          ],
                        ),
                      ),
                      Switch(
                        key: const ValueKey('atak-switch'),
                        value: a.on,
                        onChanged: (v) {
                          a.on = v;
                          a.save();
                          App.I.m.toast(v ? 'ATAK connector on' : 'ATAK connector off');
                        },
                      ),
                    ],
                  ),
                ),
                KV(
                  'ATAK',
                  a.atakPkgs.isEmpty ? 'Not installed' : a.atakPkgs.join(', '),
                  monoValue: a.atakPkgs.isNotEmpty,
                  color: a.atakPkgs.isEmpty ? C.muted : C.text,
                ),
                if (a.on && a.lastSent > 0) KV('Sent', '${a.sentCot} CoT events, last ${agoText(a.lastSent)}'),
                if (a.error.isNotEmpty) KV('Last error', a.error, color: C.red),
              ],
            ),
            // what it shares and where it goes: while it is on
            if (a.on) ...[
              Group(
                title: 'Share with ATAK',
                children: [
                  for (final l in atakLayers)
                    _check(atakLayerNames[l]!, a.layers.contains(l), (v) {
                      v ? a.layers.add(l) : a.layers.remove(l);
                      a.save();
                    }),
                ],
              ),
              Group(
                title: 'Where it goes',
                edge: a.mcast ? C.amber : null,
                children: [
                  _check(
                    'To ATAK on $thisMachine',
                    a.plainLocal,
                    (v) {
                      a.plainLocal = v;
                      a.save();
                    },
                    note: 'UDP ${localCot.$1}:${localCot.$2}',
                  ),
                  _check(
                    'Multicast on this network',
                    a.mcast,
                    (v) {
                      a.mcast = v;
                      a.save();
                    },
                    note: '${mcastCot.$1}:${mcastCot.$2}, every TAK client on the Wi-Fi sees it',
                    color: a.mcast ? C.amber : null,
                  ),
                ],
              ),
              _note(
                'ATAK gets the markers as CoT every 6 s, which any ATAK reads, the one from the Play Store too. '
                'To ATAK on $thisMachine it goes to its own input and stays on $thisMachine. Multicast leaves $thisMachine, so it stays off unless you switch it on.',
              ),
            ],
          ],
        );
      },
    );
  }
}

/// The home dashboard's connectors: Meshtastic's page, then MQTT, the TAK server and Reticulum,
/// each one's switch and state, and the dashboard's history.
class DashboardConnectors extends StatefulWidget {
  const DashboardConnectors({super.key});
  @override
  State<DashboardConnectors> createState() => _DashboardConnectorsState();
}

class _DashboardConnectorsState extends State<DashboardConnectors> with AutomaticKeepAliveClientMixin {
  Map<String, dynamic>? cfg; // GET /api/settings (secrets come back as ********; never shown)
  Map<String, dynamic>? tak, rns, mtx;
  String? err;
  Timer? _poll;
  final retention = TextEditingController();
  bool retentionDirty = false;
  bool _could = false;

  @override
  bool get wantKeepAlive => true;

  /// The app itself is the dashboard (a desktop, or a node on the phone's USB): none of the home
  /// dashboard's connectors are here.
  bool get local => desktopApp || App.I.link is LocalMesh;

  /// Whether the home dashboard is there to ask.
  bool get _can => !local && App.I.dash.reachable;

  @override
  void initState() {
    super.initState();
    _could = _can;
    if (_could) _load();
    App.I.m.addListener(_linkChanged);
    // every 6 s while the dashboard is reachable and Settings is in front (a page over it, the
    // Meshtastic one say, asks nothing)
    _poll = Timer.periodic(const Duration(seconds: 6), (_) {
      if (!mounted || !_can || !(ModalRoute.of(context)?.isCurrent ?? true)) return;
      cfg == null ? _load() : _status();
    });
  }

  /// The dashboard coming back: asked at once, not at the next poll.
  void _linkChanged() {
    final can = _can;
    if (can && !_could && mounted) _load();
    _could = can;
  }

  @override
  void dispose() {
    _poll?.cancel();
    App.I.m.removeListener(_linkChanged);
    retention.dispose();
    super.dispose();
  }

  Map<String, dynamic>? _map(Object? j) => j is Map ? j.cast<String, dynamic>() : null;

  Future<void> _load() async {
    final j = _map(await App.I.dash.getJson('/api/settings'));
    if (!mounted) return;
    setState(() {
      if (j != null) {
        cfg = j;
        err = null;
        if (!retentionDirty) retention.text = '${j['retention_days'] ?? 0}';
      } else {
        err = 'The dashboard did not answer /api/settings.';
      }
    });
    await _status();
  }

  Future<void> _status() async {
    final r = await Future.wait([App.I.dash.getJson('/api/tak'), App.I.dash.getJson('/api/rns'), App.I.dash.getJson('/api/meshtastic')]);
    if (!mounted) return;
    setState(() {
      tak = _map(r[0]);
      rns = _map(r[1]);
      mtx = _map(r[2]);
    });
  }

  /// Flip one connector: only {enabled}, so the dashboard keeps every other field (and its secrets).
  Future<void> _enable(String key, bool v) async {
    final (r, why) = await App.I.dash.postChecked('/api/settings', {
      key: {'enabled': v},
    });
    if (!mounted) return;
    if (r == null) {
      App.I.m.toast('Not changed: $why');
    } else {
      setState(() => cfg = r);
      App.I.m.toast('${_name(key)} ${v ? 'on' : 'off'}');
    }
    Future.delayed(const Duration(milliseconds: 800), () {
      if (mounted && _can) _status();
    });
  }

  String _name(String k) => switch (k) {
    'mqtt' => 'MQTT',
    'tak' => 'TAK',
    'rns' => 'Reticulum',
    _ => k,
  };

  Future<void> _saveRetention() async {
    final n = int.tryParse(retention.text.trim());
    if (n == null || n < 0) {
      App.I.m.toast('Days: a whole number, 0 keeps everything');
      return;
    }
    final (r, why) = await App.I.dash.postChecked('/api/settings', {'retention_days': n});
    if (!mounted) return;
    if (r == null) {
      App.I.m.toast('Not saved: $why');
      return;
    }
    setState(() {
      cfg = r;
      retentionDirty = false;
      retention.text = '${r['retention_days'] ?? n}';
    });
    App.I.m.toast(n == 0 ? 'History kept forever' : 'History kept $n days');
  }

  Future<void> _clear() async {
    if (!await confirm(
      context,
      'Clear detection history?',
      'Every detection the dashboard has stored, from every node, is deleted. Devices, names, groups and drones stay.',
      yes: 'Continue',
    )) {
      return;
    }
    if (!mounted) return;
    if (!await confirm(context, 'Delete it all?', 'This cannot be undone. Every open dashboard drops them too.', yes: 'Delete history')) return;
    final (r, why) = await App.I.dash.postChecked('/api/detections/clear', {});
    if (r == null) {
      App.I.m.toast('Not cleared: $why');
    } else {
      HapticFeedback.mediumImpact();
      App.I.m.toast('Cleared ${r['n'] ?? 0} detections');
    }
  }

  /// What this shows of the model: whether the app is the dashboard, whether the dashboard is
  /// reachable, and MQTT's link; not every line a Recon sends.
  String _sig() {
    final mq = App.I.m.sources['mqtt'];
    return '$local:${App.I.dash.reachable}:${mq?['connected']}:${mq?['detail']}';
  }

  @override
  Widget build(BuildContext context) {
    super.build(context);
    return SelectBuilder<String>(
      listenable: App.I.m,
      select: _sig,
      builder: (context) => Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Group(title: 'Dashboard connectors', children: [_meshtastic()]),
          if (local)
            _note(
              'MQTT, TAK server, Reticulum and Meshtastic run on the home dashboard. '
              '${desktopApp ? '${thisApp[0].toUpperCase()}${thisApp.substring(1)} is the dashboard, and has none of them.' : 'With a node on $thisMachine the app is the dashboard, and has none of them. To see them, switch Dashboard on under Connections, with the home dashboard on this network (or its address set above): the app works through it while it is up.'}',
            )
          else if (!App.I.dash.reachable)
            _note('Not connected to the dashboard: its MQTT, TAK server and Reticulum show here while it is.', color: C.amber)
          else if (cfg == null)
            Padding(
              padding: const EdgeInsets.all(24),
              child: err == null ? const Center(child: CircularProgressIndicator()) : Text(err!, style: T.meta.copyWith(color: C.amber)),
            )
          else
            ..._body(),
        ],
      ),
    );
  }

  /// Meshtastic: its own page (the inbox, a test message, its settings), its state here.
  Widget _meshtastic() {
    final on = (_map(mtx?['config'])?['enabled']) == true;
    final (w, c) = linkState('${mtx?['state'] ?? ''}', on);
    return Tile(
      icon: Ph.broadcast,
      color: mtx == null ? C.accent : (on ? c : C.muted),
      title: 'Meshtastic',
      subtitle: Text(
        mtx == null ? 'Link status, inbox, test message, settings' : '$w  ·  ${mtx!['sent'] ?? 0} sent, ${mtx!['heard'] ?? 0} heard',
        style: T.meta.copyWith(color: mtx != null && on ? c : null),
      ),
      onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => const MeshtasticView())).then((_) {
        if (mounted && _can) _status();
      }),
    );
  }

  Map<String, dynamic> _c(String k) => _map(cfg?[k]) ?? const {};

  List<Widget> _body() {
    final mq = _c('mqtt'), tk = _c('tak'), rn = _c('rns');
    final mqSrc = App.I.m.sources['mqtt'];
    return [
      // ---- MQTT: detections in from nodes that publish over Wi-Fi
      _connector(
        'MQTT',
        Ph.wifiHigh,
        'Detections in from nodes on Wi-Fi',
        mq['enabled'] == true,
        (v) => _enable('mqtt', v),
        state: mq['enabled'] != true
            ? null
            : mqSrc == null
            ? ('Unknown', C.muted)
            : (mqSrc['connected'] == true ? ('Connected', C.green) : ('Down', C.red)),
        rows: [
          if ('${mq['host'] ?? ''}'.isNotEmpty) KV('Broker', '${mq['host']}:${mq['port'] ?? 1883}', monoValue: true),
          if ('${mq['topic'] ?? ''}'.isNotEmpty) KV('Topic', '${mq['topic']}', monoValue: true),
          if (mqSrc != null && '${mqSrc['detail'] ?? ''}'.isNotEmpty) KV('Detail', '${mqSrc['detail']}'),
        ],
      ),
      // ---- TAK: the fleet on a TAK server's map
      _connector(
        'TAK server',
        Ph.mapPin,
        'Nodes, drones and pilots to a TAK server',
        tk['enabled'] == true,
        (v) => _enable('tak', v),
        state: tk['enabled'] != true ? null : _st('${tak?['state'] ?? ''}'),
        rows: [
          if ('${tk['host'] ?? ''}'.isNotEmpty) KV('Server', '${tk['proto'] ?? 'tcp'}://${tk['host']}:${tk['port'] ?? 8087}', monoValue: true),
          if ('${tk['callsign'] ?? ''}'.isNotEmpty) KV('Callsign', '${tk['callsign']}'),
          if (tak != null) KV('Sent', '${tak!['sent'] ?? 0} events${tak!['last'] is num ? ', last ${agoText((tak!['last'] as num).toDouble())}' : ''}'),
          if ('${tak?['error'] ?? ''}'.isNotEmpty) KV('Last error', '${tak!['error']}', color: C.red),
        ],
      ),
      // ---- Reticulum: alerts as LXMF messages
      _connector(
        'Reticulum',
        Ph.chatsCircle,
        'Alerts as LXMF messages',
        rn['enabled'] == true,
        (v) => _enable('rns', v),
        state: rn['enabled'] != true ? null : _st('${rns?['state'] ?? ''}'),
        rows: [
          if ('${rns?['address'] ?? ''}'.isNotEmpty) KV('Our address', '${rns!['address']}', monoValue: true),
          if (rns != null) KV('Messages', '${rns!['sent'] ?? 0} sent, ${rns!['failed'] ?? 0} failed, ${rns!['queued'] ?? 0} waiting'),
          if ('${rns?['error'] ?? ''}'.isNotEmpty) KV('Last error', '${rns!['error']}', color: C.red),
        ],
      ),
      _note('Hosts, certificates and passwords are set on the dashboard\'s Settings tab. Here each connector only switches on or off.'),
      // ---- the dashboard's data
      Group(
        title: 'Dashboard data',
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
            child: Row(
              children: [
                Expanded(
                  child: TextField(
                    controller: retention,
                    keyboardType: TextInputType.number,
                    inputFormatters: [FilteringTextInputFormatter.digitsOnly],
                    style: T.row,
                    onChanged: (_) => setState(() => retentionDirty = true),
                    decoration: const InputDecoration(labelText: 'Keep history (days)', hintText: '0 keeps everything'),
                  ),
                ),
                const SizedBox(width: 10),
                Btn('Save', icon: Ph.floppyDisk, onTap: retentionDirty ? _saveRetention : null),
              ],
            ),
          ),
          Tile(
            icon: Ph.trash,
            color: C.red,
            title: 'Clear detection history',
            titleColor: C.red,
            subtitle: Text('On the dashboard, for every node', style: T.meta),
            onTap: _clear,
          ),
        ],
      ),
    ];
  }

  (String, Color) _st(String s) => switch (s) {
    'connected' || 'ready' => ('Connected', C.green),
    'connecting' => ('Connecting', C.amber),
    'error' => ('Error', C.red),
    'off' => ('Off', C.muted),
    '' => ('Unknown', C.muted),
    _ => (s, C.muted),
  };

  Widget _connector(String name, IconData icon, String what, bool on, ValueChanged<bool> flip, {(String, Color)? state, List<Widget> rows = const []}) {
    final (sw, sc) = state ?? ('Off', C.muted);
    return Group(
      title: name,
      trailing: Row(
        children: [
          Dot(sc, size: 7),
          const SizedBox(width: 6),
          Text(sw, style: T.meta.copyWith(color: sc)),
        ],
      ),
      edge: on && sc == C.red ? C.red : null,
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 6, 10, 6),
          child: Row(
            children: [
              IconTile(icon, on ? C.accent : C.muted),
              const SizedBox(width: 12),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text('Enabled', style: T.item),
                    const SizedBox(height: 2),
                    Text(what, style: T.meta),
                  ],
                ),
              ),
              Switch(value: on, onChanged: flip),
            ],
          ),
        ),
        ...rows,
      ],
    );
  }
}
