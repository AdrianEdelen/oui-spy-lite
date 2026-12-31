import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/det_kinds.dart';
import '../data/follow.dart';
import '../data/model.dart';
import '../data/steady.dart' show clockNow;
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'follow_view.dart' show setFollowMine;

/// Tab 0: Unified Tracking screen — alerts + GPS-tagged RF logging in one task.
class TrackView extends StatefulWidget {
  const TrackView({super.key});

  @override
  State<TrackView> createState() => _TrackViewState();
}

class _TrackViewState extends State<TrackView> {
  int _seg = 0; // 0 Alerts, 1 All Logged
  String _loggedFilter = 'all'; // all | wifi | ble
  final _search = TextEditingController();
  bool _busy = false;

  @override
  void dispose() {
    _search.dispose();
    super.dispose();
  }

  Future<void> _toggleTrack() async {
    if (_busy) return;
    setState(() => _busy = true);
    try {
      await Board.I.setTracking(!Board.I.isTracking);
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
    int vol = (b.buzzVol ?? 45).clamp(0, 100);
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
                    Text('$vol%', style: T.code.copyWith(color: C.text, fontSize: 14)),
                  ],
                ),
                const SizedBox(height: 8),
                Slider(
                  value: vol.toDouble(),
                  min: 0,
                  max: 100,
                  divisions: 20,
                  onChanged: (v) => setSheet(() => vol = v.round()),
                  onChangeEnd: (v) => unawaited(b.setBuzzVol(v.round(), pip: true)),
                ),
                const SizedBox(height: 8),
                Row(
                  children: [
                    Expanded(child: Btn('Test Flock', icon: Ph.videoCamera, onTap: () => unawaited(b.testBoardBeep('flock')))),
                    const SizedBox(width: 8),
                    Expanded(child: Btn('Test Police', icon: Ph.shieldWarning, onTap: () => unawaited(b.testBoardBeep('police')))),
                    const SizedBox(width: 8),
                    Expanded(child: Btn('Test Follow', icon: Ph.warning, color: C.red, onTap: () => unawaited(b.testBoardBeep('follow')))),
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
    s.muted = m.muted;
    s.save();
    m.toast(m.muted.contains(mac.toUpperCase()) ? 'Muted $mac' : 'Unmuted $mac');
  }

  (IconData, Color, String) _alertMeta(Alert a) {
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

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([App.I.m, Board.I, Wardrive.I, FollowLog.I]),
      builder: (context, _) {
        final m = App.I.m;
        final b = Board.I;
        final wd = Wardrive.I;
        final connected = b.attached;
        final tracking = b.isTracking;
        final via = App.I.onCable ? 'USB' : 'Bluetooth';
        final followers = FollowLog.I.followingSince(clockNow() - 3600);

        return Column(
          children: [
            _trackingCard(connected, tracking, via, b, m, wd),
            if (followers.isNotEmpty) _followBanner(followers.last.$1, followers.last.$2),
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 8, 16, 8),
              child: Seg<int>(
                value: _seg,
                onChanged: (v) => setState(() => _seg = v),
                items: [
                  (0, 'Alerts (${m.alerts.length})'),
                  (1, 'All Logged (${wd.devices.length})'),
                ],
              ),
            ),
            Expanded(child: _seg == 0 ? _alertsList(m) : _loggedList(wd)),
          ],
        );
      },
    );
  }

  Widget _trackingCard(bool connected, bool tracking, String via, Board b, Model m, Wardrive wd) {
    if (!connected) {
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
            const Text('Connect over Bluetooth or USB to start scanning and GPS logging.', style: T.meta),
            const SizedBox(height: 12),
            Btn('Connect Board', icon: Ph.bluetooth, kind: BtnKind.filled, expand: true, onTap: () => liteTab.value = 2),
          ],
        ),
      );
    }

    final volText = b.hasLiteFw ? '${b.buzzVol ?? 0}%' : 'Stock FW';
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
                      decoration: BoxDecoration(color: tracking ? C.green : C.muted, shape: BoxShape.circle),
                    ),
                    const SizedBox(width: 8),
                    Expanded(
                      child: Text(
                        tracking ? 'Tracking' : 'Paused',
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
                      : tracking
                      ? 'Pause Tracking'
                      : 'Start Tracking',
                  icon: tracking ? Ph.pause : Ph.play,
                  color: tracking ? C.amber : C.green,
                  kind: tracking ? BtnKind.tonal : BtnKind.filled,
                  expand: true,
                  onTap: _busy ? null : _toggleTrack,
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
                Expanded(child: _stat('Logged', '${wd.devices.length}', null)),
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
          Row(
            children: [
              Expanded(child: Btn('Show on Map', icon: Ph.mapPin, kind: BtnKind.tonal, color: C.red, onTap: () => liteTab.value = 1)),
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

  Widget _alertsList(Model m) {
    if (m.alerts.isEmpty) {
      return const Center(
        child: Padding(
          padding: EdgeInsets.all(24),
          child: Empty('No alerts yet', body: 'Matches for Flock cameras, police gear, smart glasses, trackers, drones, and followers show up here.', icon: Ph.broadcast, color: C.muted),
        ),
      );
    }
    return ListView.separated(
      padding: const EdgeInsets.only(bottom: 24),
      itemCount: m.alerts.length,
      separatorBuilder: (_, _) => const Divider(indent: 64, color: C.line),
      itemBuilder: (context, i) {
        final a = m.alerts[i];
        final d = a.det;
        final (icon, color, what) = _alertMeta(a);
        final muted = m.muted.contains(d.mac.toUpperCase());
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
                      Text(
                        deviceTitle(d.mac, d.descr),
                        maxLines: 1,
                        overflow: TextOverflow.ellipsis,
                        style: TextStyle(fontFamily: sans, color: muted ? C.muted : C.text, fontSize: 14.5, fontWeight: FontWeight.w500),
                      ),
                      const SizedBox(height: 2),
                      Row(
                        children: [
                          Flexible(
                            child: Text(
                              '$what · ${d.rssi != null ? '${d.rssi} dBm · ' : ''}${ago(d.ts)}',
                              maxLines: 1,
                              overflow: TextOverflow.ellipsis,
                              style: T.meta,
                            ),
                          ),
                        ],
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
    );
  }

  Widget _loggedList(Wardrive wd) {
    final q = _search.text.trim().toLowerCase();
    final all = wd.devices.values.where((d) {
      if (_loggedFilter == 'wifi' && !d.isWifi) return false;
      if (_loggedFilter == 'ble' && d.isWifi) return false;
      if (q.isEmpty) return true;
      return d.label.toLowerCase().contains(q) || d.mac.toLowerCase().contains(q) || d.maker.toLowerCase().contains(q);
    }).toList()
      ..sort((a, b) => b.last.compareTo(a.last));

    return Column(
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: Row(
            children: [
              Expanded(
                child: TextField(
                  controller: _search,
                  onChanged: (_) => setState(() {}),
                  decoration: InputDecoration(
                    hintText: 'Filter name, maker, or MAC',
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
            ],
          ),
        ),
        Padding(
          padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
          child: Row(
            children: [
              Chip2('All', on: _loggedFilter == 'all', onTap: () => setState(() => _loggedFilter = 'all')),
              const SizedBox(width: 6),
              Chip2('Wi-Fi', icon: Ph.wifiHigh, on: _loggedFilter == 'wifi', onTap: () => setState(() => _loggedFilter = 'wifi')),
              const SizedBox(width: 6),
              Chip2('BLE', icon: Ph.bluetooth, on: _loggedFilter == 'ble', onTap: () => setState(() => _loggedFilter = 'ble')),
            ],
          ),
        ),
        Expanded(
          child: all.isEmpty
              ? const Center(child: Empty('Nothing logged yet', body: 'Nearby Wi-Fi and Bluetooth devices appear here as you track.', icon: Ph.listBullets, color: C.muted))
              : ListView.separated(
                  padding: const EdgeInsets.only(bottom: 24),
                  itemCount: all.length,
                  separatorBuilder: (_, _) => const Divider(indent: 64, color: C.line),
                  itemBuilder: (context, i) {
                    final d = all[i];
                    final col = d.isWifi ? C.sky : C.violet;
                    return InkWell(
                      onTap: () => openDevice(context, d.mac),
                      child: Padding(
                        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 10),
                        child: Row(
                          children: [
                            IconTile(d.isWifi ? Ph.wifiHigh : Ph.bluetooth, col, size: 34),
                            const SizedBox(width: 12),
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  Text(d.label, maxLines: 1, overflow: TextOverflow.ellipsis, style: const TextStyle(fontFamily: sans, color: C.text, fontSize: 14, fontWeight: FontWeight.w500)),
                                  const SizedBox(height: 2),
                                  Text('${d.mac} · ${ago(d.last)}', maxLines: 1, overflow: TextOverflow.ellipsis, style: T.code.copyWith(fontSize: 11.5)),
                                ],
                              ),
                            ),
                            if (d.rssi != null) Text('${d.rssi} dBm', style: T.code.copyWith(color: C.rssi(d.rssi))),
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
