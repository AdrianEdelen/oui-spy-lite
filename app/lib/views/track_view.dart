import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/det_kinds.dart';
import '../data/follow.dart';
import '../data/model.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'follow_view.dart' show setFollowMine, setKnownDevice;

/// Unified row for the All Signals list: combines wardrive devices, detections, and alerts.
class SignalEntry {
  const SignalEntry({
    required this.mac,
    required this.title,
    required this.last,
    required this.isWifi,
    required this.dom,
    this.rssi,
    this.alertLabel,
    this.alertColor,
    this.hasAlert = false,
  });

  final String mac;
  final String title;
  final double last;
  final bool isWifi;
  final String dom;
  final int? rssi;
  final String? alertLabel;
  final Color? alertColor;
  final bool hasAlert;
}

/// Meta icon, color, and short label for an [Alert].
(IconData, Color, String) alertMetaOf(Alert a) {
  if (a.follow != null) return (Ph.warning, C.red, 'Following you');
  if (a.stay != null) return (Ph.clockCountdown, C.amber, 'Staying around');
  if (a.watch != null) return (Ph.flag, C.amber, a.watch!);
  return switch (a.kind?.kind) {
    DetKind.flock => (Ph.videoCamera, C.red, a.kind!.what),
    DetKind.police => (Ph.shieldWarning, C.amber, a.kind!.what),
    DetKind.glasses => (Ph.eyeglasses, C.violet, a.kind!.what),
    DetKind.tracker => (Ph.tag, C.orange, a.kind!.what),
    DetKind.drone => (Ph.drone, C.sky, a.kind!.what),
    DetKind.meshtastic => (Ph.broadcast, C.teal, 'Meshtastic'),
    DetKind.person => (Ph.user, C.person, 'Presence'),
    DetKind.sensor => (Ph.cpu, C.cyan, a.kind!.what),
    null => (Ph.broadcast, C.accent, a.det.type.isEmpty ? 'Signature hit' : a.det.type),
  };
}

/// Merges [Wardrive.devices], [Model.alerts], and [Model.targets] by uppercase MAC so every alert
/// appears in All Signals even if no matching WD packet was logged.
List<SignalEntry> mergedSignals(Model m, Wardrive wd) {
  final byMac = <String, SignalEntry>{};
  for (final d in wd.devices.values) {
    final k = d.mac.toUpperCase();
    byMac[k] = SignalEntry(
      mac: d.mac,
      title: d.label,
      last: d.last,
      isWifi: d.isWifi,
      dom: d.isWifi ? 'wifi' : 'ble',
      rssi: d.rssi,
    );
  }
  for (final t in m.targets.values) {
    final k = t.mac.toUpperCase();
    final dom = t.dom.toLowerCase();
    final isWifi = dom == 'wifi' || dom == 'wlan';
    final cur = byMac[k];
    if (cur == null) {
      byMac[k] = SignalEntry(
        mac: t.mac,
        title: deviceTitle(t.mac, t.descr.isNotEmpty ? t.descr : t.name),
        last: t.last,
        isWifi: isWifi,
        dom: dom.isEmpty ? 'ble' : dom,
        rssi: t.best,
      );
    } else if (t.last > cur.last) {
      byMac[k] = SignalEntry(
        mac: cur.mac,
        title: cur.title,
        last: t.last,
        isWifi: cur.isWifi,
        dom: cur.dom,
        rssi: cur.rssi ?? t.best,
        alertLabel: cur.alertLabel,
        alertColor: cur.alertColor,
        hasAlert: cur.hasAlert,
      );
    }
  }
  for (final a in m.alerts) {
    final d = a.det;
    final k = d.mac.toUpperCase();
    final (_, color, label) = alertMetaOf(a);
    final cur = byMac[k];
    final dom = d.dom.toLowerCase();
    final isWifi = cur?.isWifi ?? (dom == 'wifi' || dom == 'wlan');
    if (cur == null) {
      byMac[k] = SignalEntry(
        mac: d.mac,
        title: deviceTitle(d.mac, d.descr),
        last: d.ts,
        isWifi: isWifi,
        dom: dom.isEmpty ? 'ble' : dom,
        rssi: d.rssi,
        alertLabel: label,
        alertColor: color,
        hasAlert: true,
      );
    } else {
      byMac[k] = SignalEntry(
        mac: cur.mac,
        title: cur.title.isEmpty ? deviceTitle(d.mac, d.descr) : cur.title,
        last: d.ts > cur.last ? d.ts : cur.last,
        isWifi: cur.isWifi,
        dom: cur.dom,
        rssi: d.ts >= cur.last ? (d.rssi ?? cur.rssi) : (cur.rssi ?? d.rssi),
        alertLabel: cur.alertLabel ?? label,
        alertColor: cur.alertColor ?? color,
        hasAlert: true,
      );
    }
  }
  return byMac.values.toList()..sort((a, b) => b.last.compareTo(a.last));
}

/// Tab 0: Unified Tracking screen — alerts + GPS-tagged RF logging in one task.
class TrackView extends StatefulWidget {
  const TrackView({super.key});

  @override
  State<TrackView> createState() => _TrackViewState();
}

class _TrackViewState extends State<TrackView> {
  int _seg = 0; // 0 Alerts, 1 All Signals
  String _signalFilter = 'all'; // all | alerts | wifi | ble
  final _search = TextEditingController();
  bool _busy = false;

  void _onTrackSegment() {
    final target = trackSegment.value.clamp(0, 1);
    if (target != _seg && mounted) {
      setState(() => _seg = target);
    }
  }

  @override
  void initState() {
    super.initState();
    _seg = trackSegment.value.clamp(0, 1);
    trackSegment.addListener(_onTrackSegment);
  }

  @override
  void dispose() {
    trackSegment.removeListener(_onTrackSegment);
    _search.dispose();
    super.dispose();
  }

  Future<void> _toggleTrack() async {
    if (_busy || !Board.I.attached || Board.I.ctl.wdOn == null) return;
    final target = !Board.I.isTracking;
    setState(() => _busy = true);
    try {
      final res = await Board.I.setTracking(target);
      App.I.m.toast(
        res.ok
            ? (target ? 'Tracking started (confirmed)' : 'Tracking paused (confirmed)')
            : 'Board did not confirm: ${res.error}',
      );
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  void _openQuickVolume() {
    final b = Board.I;
    if (!b.hasLiteFw) {
      liteTab.value = 2;
      return;
    }
    if (b.buzzVol == null) {
      App.I.m.toast('Waiting for board volume report...');
      return;
    }
    int vol = b.buzzVol!.clamp(0, 100);
    bool busy = false;
    showSheet(
      context: context,
      builder: (c) => StatefulBuilder(
        builder: (c, setSheet) => SafeArea(
          child: Padding(
            padding: const EdgeInsets.fromLTRB(20, 4, 20, 20),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Row(
                  children: [
                    const Expanded(child: Text('Board Buzzer Volume', style: TextStyle(fontFamily: sans, fontSize: 16, fontWeight: FontWeight.w600, color: C.text))),
                    if (busy) ...[
                      const SizedBox(width: 14, height: 14, child: CircularProgressIndicator(strokeWidth: 2)),
                      const SizedBox(width: 8),
                    ],
                    Text('$vol%', style: T.code.copyWith(color: C.text, fontSize: 14)),
                  ],
                ),
                const SizedBox(height: 8),
                Slider(
                  value: vol.toDouble(),
                  min: 0,
                  max: 100,
                  divisions: 20,
                  onChanged: busy ? null : (v) => setSheet(() => vol = v.round()),
                  onChangeEnd: busy
                      ? null
                      : (v) async {
                          final target = v.round();
                          setSheet(() {
                            vol = target;
                            busy = true;
                          });
                          try {
                            final res = await b.setBuzzVol(target, pip: true);
                            if (res.ok) {
                              App.I.m.toast('Board volume set to ${b.buzzVol ?? target}% (confirmed)');
                            } else {
                              App.I.m.toast('Board did not confirm volume: ${res.error}');
                            }
                          } finally {
                            if (c.mounted) {
                              setSheet(() {
                                busy = false;
                                if (b.buzzVol != null) vol = b.buzzVol!.clamp(0, 100);
                              });
                            }
                          }
                        },
                ),
                const SizedBox(height: 8),
                Row(
                  children: [
                    Expanded(
                      child: Btn('Test Flock', icon: Ph.videoCamera, onTap: () async {
                        if (b.buzzerOn == false || (b.buzzVol ?? 0) == 0) {
                          App.I.m.toast(b.buzzerOn == false ? 'Board buzzer is muted — unmute to hear it' : 'Board buzzer volume is 0%');
                        }
                        final res = await b.testBoardBeep('flock');
                        if (!res.ok) App.I.m.toast('Board did not confirm test: ${res.error}');
                      }),
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      child: Btn('Test Police', icon: Ph.shieldWarning, onTap: () async {
                        if (b.buzzerOn == false || (b.buzzVol ?? 0) == 0) {
                          App.I.m.toast(b.buzzerOn == false ? 'Board buzzer is muted — unmute to hear it' : 'Board buzzer volume is 0%');
                        }
                        final res = await b.testBoardBeep('police');
                        if (!res.ok) App.I.m.toast('Board did not confirm test: ${res.error}');
                      }),
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      child: Btn('Test Follow', icon: Ph.warning, color: C.red, onTap: () async {
                        if (b.buzzerOn == false || (b.buzzVol ?? 0) == 0) {
                          App.I.m.toast(b.buzzerOn == false ? 'Board buzzer is muted — unmute to hear it' : 'Board buzzer volume is 0%');
                        }
                        final res = await b.testBoardBeep('follow');
                        if (!res.ok) App.I.m.toast('Board did not confirm test: ${res.error}');
                      }),
                    ),
                  ],
                ),
              ],
            ),
          ),
        ),
      ),
    );
  }

  void _toggleMute(String mac) {
    final m = App.I.m;
    final s = App.I.s;
    m.toggleMute(mac);
    s.muted = Set<String>.from(m.muted);
    s.save();
    m.toast(m.muted.contains(mac.toUpperCase()) ? 'Muted $mac' : 'Unmuted $mac');
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([App.I.m, Board.I, Wardrive.I, FollowLog.I, App.I.s]),
      builder: (context, _) {
        final m = App.I.m;
        final s = App.I.s;
        final b = Board.I;
        final wd = Wardrive.I;
        final connected = b.attached;
        final tracking = b.isTracking;
        final via = b.viaLabel;
        final followers = FollowLog.I.followingSince(clockNow() - 3600);
        final signals = mergedSignals(m, wd);
        final silenceText = !connected || s.pendingBoardSilence == true
            ? 'Phone silenced — board will silence on connect. Tap to unmute.'
            : 'Silenced — phone alerts & board buzzer are muted. Tap to unmute.';

        return Column(
          children: [
            _trackingCard(connected, tracking, via, b, m, signals.length),
            if (s.quickSilence)
              Panel(
                edge: C.red,
                margin: const EdgeInsets.fromLTRB(16, 4, 16, 0),
                padding: EdgeInsets.zero,
                child: InkWell(
                  borderRadius: BorderRadius.circular(4),
                  onTap: () => unawaited(setQuickSilence(false)),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 9),
                    child: Row(
                      children: [
                        const Icon(Ph.speakerSlash, size: 16, color: C.red),
                        const SizedBox(width: 8),
                        Expanded(
                          child: Text(
                            silenceText,
                            style: const TextStyle(fontFamily: sans, color: C.text, fontSize: 12.5, fontWeight: FontWeight.w500),
                          ),
                        ),
                      ],
                    ),
                  ),
                ),
              ),
            if (followers.isNotEmpty) _followBanner(followers.last.$1, followers.last.$2),
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 8, 16, 8),
              child: Seg<int>(
                value: _seg,
                onChanged: (v) {
                  trackSegment.value = v;
                  setState(() => _seg = v);
                },
                items: [
                  (0, 'Alerts (${m.alerts.length})'),
                  (1, 'All Signals (${signals.length})'),
                ],
              ),
            ),
            Expanded(child: _seg == 0 ? _alertsList(m, wd) : _signalsList(signals, wd)),
          ],
        );
      },
    );
  }

  Widget _trackingCard(bool connected, bool tracking, String via, Board b, Model m, int signalCount) {
    if (!connected) {
      final s = App.I.s;
      final localSession = Wardrive.I.current != null;
      final hint = (s.useBle && s.bleName.isNotEmpty)
          ? 'Saved board: ${s.bleName} (offline). Power it on to reconnect over Bluetooth, or plug in via USB.'
          : 'Connect over Bluetooth or USB to start scanning and GPS logging.';
      return Panel(
        margin: const EdgeInsets.fromLTRB(16, 12, 16, 4),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                Container(width: 8, height: 8, decoration: const BoxDecoration(color: C.faint, shape: BoxShape.circle)),
                const SizedBox(width: 8),
                const Text('No OUI-SPY connected', style: TextStyle(fontFamily: sans, color: C.text, fontSize: 15, fontWeight: FontWeight.w600)),
              ],
            ),
            const SizedBox(height: 6),
            Text(hint, style: T.meta),
            const SizedBox(height: 12),
            Btn('Connect Board', icon: Ph.bluetooth, kind: BtnKind.filled, expand: true, onTap: () => liteTab.value = 2),
            if (localSession) ...[
              const SizedBox(height: 8),
              Btn(
                'Stop Local Session',
                icon: Ph.stop,
                color: C.amber,
                kind: BtnKind.tonal,
                expand: true,
                onTap: () {
                  Board.I.stopLocalTrackingOffline();
                  App.I.m.toast('Local session saved');
                },
              ),
            ],
          ],
        ),
      );
    }

    final wdKnown = b.ctl.wdOn != null;
    final statusTitle = !wdKnown ? 'Syncing...' : (tracking ? 'Tracking' : 'Paused');
    final volText = !b.hasLiteFw ? 'Stock FW' : (b.buzzVol == null ? '--' : '${b.buzzVol}%');
    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 12, 16, 4),
      padding: EdgeInsets.zero,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 14, 16, 12),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Row(
                  children: [
                    Container(
                      width: 8,
                      height: 8,
                      decoration: BoxDecoration(
                        color: !wdKnown ? C.amber : (tracking ? C.green : C.muted),
                        shape: BoxShape.circle,
                      ),
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      child: Text(
                        statusTitle,
                        style: const TextStyle(fontFamily: sans, color: C.text, fontSize: 15, fontWeight: FontWeight.w600),
                      ),
                    ),
                    Tag(via, color: C.soft),
                    const SizedBox(width: 6),
                    Tag(b.hasLiteFw ? 'Lite FW' : 'Stock FW', color: b.hasLiteFw ? C.green : C.amber),
                  ],
                ),
                const SizedBox(height: 12),
                Btn(
                  _busy
                      ? 'Working...'
                      : !wdKnown
                      ? 'Syncing board state...'
                      : tracking
                      ? 'Pause Tracking'
                      : 'Start Tracking',
                  icon: !wdKnown ? Ph.arrowsClockwise : (tracking ? Ph.pause : Ph.play),
                  color: !wdKnown ? C.muted : (tracking ? C.amber : C.green),
                  kind: tracking ? BtnKind.tonal : BtnKind.filled,
                  expand: true,
                  onTap: (_busy || !wdKnown) ? null : _toggleTrack,
                ),
              ],
            ),
          ),
          const Divider(color: C.line),
          IntrinsicHeight(
            child: Row(
              children: [
                Expanded(child: _stat('Alerts', '${m.alerts.length}', null)),
                const VerticalDivider(width: 1, color: C.line),
                Expanded(child: _stat('Signals', '$signalCount', null)),
                const VerticalDivider(width: 1, color: C.line),
                Expanded(
                  child: InkWell(
                    onTap: _openQuickVolume,
                    child: _stat('Board Vol', volText, b.hasLiteFw ? C.accent : C.amber),
                  ),
                ),
              ],
            ),
          ),
        ],
      ),
    );
  }

  Widget _stat(String label, String value, Color? valueColor) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 10, horizontal: 8),
    child: Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        Text(value, style: TextStyle(fontFamily: mono, color: valueColor ?? C.text, fontSize: 14, fontWeight: FontWeight.w600)),
        const SizedBox(height: 2),
        Text(label, style: const TextStyle(fontFamily: sans, color: C.muted, fontSize: 11.5)),
      ],
    ),
  );

  Widget _followBanner(FollowRec r, FollowEpisode e) {
    final who = deviceTitle(r.mac);
    final km = e.pathM >= 1000 ? '${(e.pathM / 1000).toStringAsFixed(1)} km' : '${e.pathM.round()} m';
    return Panel(
      edge: C.red,
      margin: const EdgeInsets.fromLTRB(16, 4, 16, 0),
      padding: const EdgeInsets.all(12),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Row(
            children: [
              const IconTile(Ph.warning, C.red, size: 32),
              const SizedBox(width: 10),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text('Following you: $who', style: const TextStyle(fontFamily: sans, color: C.text, fontSize: 14, fontWeight: FontWeight.w600)),
                    Text('$km · ${e.places} places · ${r.mac}', style: T.code.copyWith(fontSize: 11.5)),
                  ],
                ),
              ),
            ],
          ),
          const SizedBox(height: 10),
          Btn('Show on Map', icon: Ph.mapPin, kind: BtnKind.tonal, color: C.red, expand: true, onTap: () => liteTab.value = 1),
          const SizedBox(height: 6),
          Row(
            children: [
              Expanded(
                child: Btn(
                  'Known',
                  icon: Ph.shieldCheck,
                  kind: BtnKind.ghost,
                  color: C.teal,
                  onTap: () {
                    setKnownDevice(r.mac, true);
                    App.I.m.toast('Marked ${r.mac} as known');
                  },
                ),
              ),
              const SizedBox(width: 8),
              Expanded(
                child: Btn(
                  'This is mine',
                  icon: Ph.check,
                  kind: BtnKind.ghost,
                  color: C.soft,
                  onTap: () {
                    setFollowMine(r.mac, true);
                    App.I.m.toast('Marked ${r.mac} as yours');
                  },
                ),
              ),
            ],
          ),
        ],
      ),
    );
  }

  Widget _alertsList(Model m, Wardrive wd) {
    final s = App.I.s;
    if (m.alerts.isEmpty) {
      return const Center(
        child: SingleChildScrollView(
          padding: EdgeInsets.all(24),
          child: Empty('No alerts yet', body: 'Matches for Flock cameras, police gear, smart glasses, trackers, drones, and followers show up here.', icon: Ph.broadcast, color: C.muted),
        ),
      );
    }
    return Column(
      children: [
        if (m.alertsUnacked > 0)
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 0, 12, 4),
            child: Row(
              children: [
                Text('${m.alertsUnacked} unacknowledged', style: T.meta),
                const Spacer(),
                TextButton(
                  onPressed: m.ackAlerts,
                  child: const Text('Dismiss', style: TextStyle(fontFamily: sans, fontWeight: FontWeight.w600)),
                ),
              ],
            ),
          ),
        Expanded(
          child: ListView.separated(
            padding: const EdgeInsets.only(bottom: 24),
            itemCount: m.alerts.length,
            separatorBuilder: (_, _) => const Divider(indent: 64, color: C.line),
            itemBuilder: (context, i) {
              final a = m.alerts[i];
              final d = a.det;
              final k = d.mac.toUpperCase();
              final (icon, color, what) = alertMetaOf(a);
              final muted = m.muted.contains(k);
              final known = s.knownDevices.contains(k);
              final mine = s.followMine.contains(k);
              return InkWell(
                onTap: () => openDevice(context, d.mac),
                child: Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 10),
                  child: Row(
                    children: [
                      IconTile(icon, muted ? C.muted : color, size: 36),
                      const SizedBox(width: 12),
                      Expanded(
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Row(
                              children: [
                                Expanded(
                                  child: Text(
                                    deviceTitle(d.mac, d.descr),
                                    maxLines: 1,
                                    overflow: TextOverflow.ellipsis,
                                    style: TextStyle(fontFamily: sans, color: muted ? C.muted : C.text, fontSize: 14.5, fontWeight: FontWeight.w500),
                                  ),
                                ),
                                if (mine) ...[const SizedBox(width: 6), const Tag('Mine', color: C.green)],
                                if (known) ...[const SizedBox(width: 6), const Tag('Known', color: C.teal)],
                              ],
                            ),
                            const SizedBox(height: 2),
                            Text(
                              '$what · ${d.rssi != null ? '${d.rssi} dBm · ' : ''}${ago(d.ts)}',
                              maxLines: 1,
                              overflow: TextOverflow.ellipsis,
                              style: T.meta,
                            ),
                          ],
                        ),
                      ),
                      IconButton(
                        tooltip: muted ? 'Unmute device' : 'Mute device',
                        icon: Icon(muted ? Ph.bellSlash : Ph.bell, size: 19, color: muted ? C.red : C.muted),
                        onPressed: () => _toggleMute(d.mac),
                      ),
                    ],
                  ),
                ),
              );
            },
          ),
        ),
      ],
    );
  }

  Widget _signalsList(List<SignalEntry> signals, Wardrive wd) {
    final s = App.I.s;
    final q = _search.text.trim().toLowerCase();
    final filtered = signals.where((e) {
      if (_signalFilter == 'alerts' && !e.hasAlert) return false;
      if (_signalFilter == 'wifi' && !e.isWifi) return false;
      if (_signalFilter == 'ble' && e.isWifi) return false;
      if (q.isEmpty) return true;
      final maker = wd.devices[e.mac.toUpperCase()]?.maker ?? '';
      return e.title.toLowerCase().contains(q) ||
          e.mac.toLowerCase().contains(q) ||
          maker.toLowerCase().contains(q) ||
          (e.alertLabel?.toLowerCase().contains(q) ?? false);
    }).toList();

    return Column(
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: TextField(
            controller: _search,
            onChanged: (_) => setState(() {}),
            decoration: InputDecoration(
              hintText: 'Filter name, maker, alert, or MAC',
              prefixIcon: const Icon(Ph.magnifyingGlass, size: 16, color: C.muted),
              suffixIcon: _search.text.isEmpty
                  ? null
                  : IconButton(
                      icon: const Icon(Ph.x, size: 15, color: C.muted),
                      onPressed: () {
                        _search.clear();
                        setState(() {});
                      },
                    ),
            ),
          ),
        ),
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: SingleChildScrollView(
            scrollDirection: Axis.horizontal,
            child: Row(
              children: [
                Chip2('All', on: _signalFilter == 'all', onTap: () => setState(() => _signalFilter = 'all')),
                const SizedBox(width: 6),
                Chip2('Alerts', icon: Ph.warning, color: C.amber, on: _signalFilter == 'alerts', onTap: () => setState(() => _signalFilter = 'alerts')),
                const SizedBox(width: 6),
                Chip2('Wi-Fi', icon: Ph.wifiHigh, on: _signalFilter == 'wifi', onTap: () => setState(() => _signalFilter = 'wifi')),
                const SizedBox(width: 6),
                Chip2('BLE', icon: Ph.bluetooth, on: _signalFilter == 'ble', onTap: () => setState(() => _signalFilter = 'ble')),
              ],
            ),
          ),
        ),
        Expanded(
          child: filtered.isEmpty
              ? const Center(
                  child: SingleChildScrollView(
                    padding: EdgeInsets.all(24),
                    child: Empty('No signals yet', body: 'Nearby Wi-Fi, Bluetooth devices, and alerts appear here as you track.', icon: Ph.listBullets, color: C.muted),
                  ),
                )
              : ListView.separated(
                  padding: const EdgeInsets.only(bottom: 24),
                  itemCount: filtered.length,
                  separatorBuilder: (_, _) => const Divider(indent: 64, color: C.line),
                  itemBuilder: (context, i) {
                    final e = filtered[i];
                    final k = e.mac.toUpperCase();
                    final known = s.knownDevices.contains(k);
                    final mine = s.followMine.contains(k);
                    final col = e.alertColor ?? (e.isWifi ? C.sky : C.violet);
                    return InkWell(
                      onTap: () => openDevice(context, e.mac),
                      child: Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 10),
                        child: Row(
                          children: [
                            IconTile(e.isWifi ? Ph.wifiHigh : Ph.bluetooth, col, size: 34),
                            const SizedBox(width: 12),
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  Text(e.title, maxLines: 1, overflow: TextOverflow.ellipsis, style: const TextStyle(fontFamily: sans, color: C.text, fontSize: 14, fontWeight: FontWeight.w500)),
                                  const SizedBox(height: 3),
                                  Wrap(
                                    spacing: 6,
                                    runSpacing: 4,
                                    crossAxisAlignment: WrapCrossAlignment.center,
                                    children: [
                                      Text('${e.mac} · ${ago(e.last)}', style: T.code.copyWith(fontSize: 11.5)),
                                      if (e.hasAlert && e.alertLabel != null) Tag(e.alertLabel!, color: e.alertColor ?? C.amber),
                                      if (mine) const Tag('Mine', color: C.green),
                                      if (known) const Tag('Known', color: C.teal),
                                    ],
                                  ),
                                ],
                              ),
                            ),
                            if (e.rssi != null) Text('${e.rssi} dBm', style: T.code.copyWith(color: C.rssi(e.rssi))),
                          ],
                        ),
                      ),
                    );
                  },
                ),
        ),
      ],
    );
  }
}
