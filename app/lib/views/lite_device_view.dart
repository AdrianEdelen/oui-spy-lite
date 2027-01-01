import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/lookup.dart';
import '../data/model.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'export_sheet.dart';
import 'follow_view.dart' show FollowPanel;

/// Lean single-device detail view for OUI-SPY Lite: identity, signal/history,
/// Mine/Known/Following panel, Mute, confirmed Rename, Show on Map, and Export.
class LiteDeviceView extends StatefulWidget {
  const LiteDeviceView({super.key, required this.mac});

  final String mac;

  @override
  State<LiteDeviceView> createState() => _LiteDeviceViewState();
}

class _LiteDeviceViewState extends State<LiteDeviceView> {
  Map<String, dynamic>? _record;
  bool _loading = true;

  String get _mac => widget.mac.toUpperCase();

  @override
  void initState() {
    super.initState();
    unawaited(_load());
  }

  Future<void> _load() async {
    try {
      final r = await App.I.link.device(_mac);
      if (!mounted) return;
      setState(() {
        _record = r;
        _loading = false;
      });
    } catch (_) {
      if (!mounted) return;
      setState(() => _loading = false);
    }
  }

  Future<void> _rename() async {
    if (await askRenameDevice(context, _mac)) {
      await _load();
    }
  }

  void _toggleMute() {
    final m = App.I.m;
    final s = App.I.s;
    m.toggleMute(_mac);
    s.muted = Set<String>.from(m.muted);
    unawaited(s.save());
    m.toast(m.muted.contains(_mac) ? 'Muted $_mac' : 'Unmuted $_mac');
  }

  @override
  Widget build(BuildContext context) {
    return ListenableBuilder(
      listenable: Listenable.merge([App.I.m, App.I.s, Board.I]),
      builder: (context, _) {
        final m = App.I.m;
        final s = App.I.s;
        final t = m.targets[_mac];
        final wd = Wardrive.I.devices[_mac];
        final muted = m.muted.contains(_mac);
        final known = s.knownDevices.contains(_mac);
        final mine = s.followMine.contains(_mac);
        final rec = _record;
        final descr = (t?.descr.isNotEmpty == true)
            ? t!.descr
            : '${rec?['descr'] ?? rec?['description'] ?? ''}';
        final title = deviceTitle(_mac, descr);
        final vendor = Lookup.I.vendor(_mac) ?? wd?.maker ?? '';
        final dom = (t?.dom.isNotEmpty == true)
            ? t!.dom.toUpperCase()
            : (wd == null ? '' : (wd.isWifi ? 'WI-FI' : 'BLE'));
        final bestRssi = t?.best ?? wd?.rssi;
        final count = t?.hits ?? (wd?.seen ?? 0);
        final first = t?.first ?? wd?.first ?? 0;
        final last = t?.last ?? wd?.last ?? 0;
        final dets = m.dets.where((d) => d.mac.toUpperCase() == _mac).take(50).toList();
        final what = detectionWhat(_mac, name: '${rec?['name'] ?? ''}', maker: vendor, deep: true);

        return ReconPage(
          title: title,
          caption: _mac,
          actions: [
            RenamePencil(
              onTap: () => unawaited(_rename()),
              named: m.aliasOf(_mac).isNotEmpty,
              size: 18,
              color: C.soft,
            ),
            const SizedBox(width: 6),
          ],
          body: ListView(
            padding: const EdgeInsets.only(bottom: 32),
            children: [
              Group(
                title: 'Identity',
                top: 12,
                children: [
                  Padding(
                    padding: const EdgeInsets.all(14),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        Row(
                          children: [
                            Expanded(
                              child: Text(
                                title,
                                style: const TextStyle(fontFamily: sans, fontSize: 17, fontWeight: FontWeight.w600, color: C.text),
                              ),
                            ),
                            if (mine) ...[const Tag('Mine', color: C.green), const SizedBox(width: 4)],
                            if (known) ...[const Tag('Known', color: C.teal), const SizedBox(width: 4)],
                            if (muted) const Tag('Muted', color: C.red),
                          ],
                        ),
                        const SizedBox(height: 6),
                        Text(_mac, style: T.code.copyWith(color: C.soft, fontSize: 12.5)),
                        if (what != null && what.isNotEmpty) ...[
                          const SizedBox(height: 6),
                          Text(what, style: T.meta.copyWith(color: C.text)),
                        ] else if (descr.isNotEmpty) ...[
                          const SizedBox(height: 6),
                          Text(descr, style: T.meta),
                        ],
                        const SizedBox(height: 12),
                        const Divider(color: C.line),
                        const SizedBox(height: 8),
                        _kv('Radio', dom.isEmpty ? '-' : dom),
                        if (vendor.isNotEmpty) _kv('Vendor', vendor),
                        _kv('Peak RSSI', bestRssi == null ? '-' : '$bestRssi dBm', valueColor: bestRssi == null ? C.muted : C.rssi(bestRssi)),
                        _kv('Sightings', count > 0 ? '$count' : '${dets.length}'),
                        if (first > 0) _kv('First seen', '${clock(first, date: true)} (${agoText(first)})'),
                        if (last > 0) _kv('Last seen', '${clock(last, date: true)} (${agoText(last)})'),
                      ],
                    ),
                  ),
                ],
              ),

              Group(
                title: 'Actions',
                children: [
                  Padding(
                    padding: const EdgeInsets.all(14),
                    child: Column(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        Row(
                          children: [
                            Expanded(
                              child: Btn(
                                muted ? 'Unmute' : 'Mute',
                                icon: muted ? Ph.bell : Ph.bellSlash,
                                color: muted ? C.green : C.red,
                                onTap: _toggleMute,
                              ),
                            ),
                            const SizedBox(width: 8),
                            Expanded(
                              child: Btn(
                                'Rename',
                                icon: Ph.pencilSimple,
                                color: C.accent,
                                onTap: () => unawaited(_rename()),
                              ),
                            ),
                          ],
                        ),
                        const SizedBox(height: 8),
                        Row(
                          children: [
                            Expanded(
                              child: Btn(
                                'Show on Map',
                                icon: Ph.mapTrifold,
                                kind: BtnKind.tonal,
                                color: C.soft,
                                onTap: () {
                                  Navigator.of(context).popUntil((r) => r.isFirst);
                                  liteTab.value = 1;
                                },
                              ),
                            ),
                            const SizedBox(width: 8),
                            Expanded(
                              child: Btn(
                                'Export',
                                icon: Ph.downloadSimple,
                                kind: BtnKind.tonal,
                                color: C.soft,
                                onTap: () => unawaited(exportDetectedDevice(context, _mac, title)),
                              ),
                            ),
                          ],
                        ),
                      ],
                    ),
                  ),
                ],
              ),

              FollowPanel(mac: _mac),

              Group(
                title: 'Recent Sightings (${dets.length})',
                children: [
                  if (_loading && dets.isEmpty)
                    const Padding(
                      padding: EdgeInsets.all(16),
                      child: Center(child: CircularProgressIndicator()),
                    )
                  else if (dets.isEmpty)
                    const Padding(
                      padding: EdgeInsets.all(16),
                      child: Text('No detections recorded for this device in the current feed.', style: T.meta),
                    )
                  else
                    for (final (i, d) in dets.indexed) ...[
                      if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.line),
                      _detRow(d),
                    ],
                ],
              ),
            ],
          ),
        );
      },
    );
  }

  Widget _kv(String k, String v, {Color? valueColor}) => Padding(
    padding: const EdgeInsets.symmetric(vertical: 3),
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        SizedBox(width: 96, child: Text(k, style: T.meta)),
        Expanded(child: Text(v, style: T.code.copyWith(color: valueColor ?? C.text, fontSize: 12))),
      ],
    ),
  );

  Widget _detRow(Det d) => Padding(
    padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 10),
    child: Row(
      children: [
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Text(
                d.descr.isNotEmpty ? d.descr : (d.type.isNotEmpty ? d.type : 'Detection'),
                maxLines: 1,
                overflow: TextOverflow.ellipsis,
                style: T.row.copyWith(fontSize: 13.5),
              ),
              const SizedBox(height: 2),
              Text('${clock(d.ts, date: true)} · ${agoText(d.ts)}', style: T.meta),
            ],
          ),
        ),
        if (d.rssi != null) ...[
          const SizedBox(width: 8),
          Text('${d.rssi} dBm', style: T.code.copyWith(color: C.rssi(d.rssi), fontSize: 12)),
        ],
      ],
    ),
  );
}
