// One FPV transmitter's page: a channel the receiver found video on. It is what an FPV
// detection opens wherever it is listed (Detect, the Feed, the Drones tab, search), as a device's
// page is for a device: an FPV find has no MAC, so the device page had nothing for it but dashes
// (the user, 2026-11-25: "if we drill into the detection it dont have much"). Here: what it is
// (its name if you gave it one, its channel, frequency and band), on the air now or when it last
// was, its signal, the Remote ID drone that was up at the same time, its lock snaps, where it was
// heard, and every find; Watch live (the FPV tab, tuned to it), Rename and Delete.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../data/blue_modes.dart' show C5Gate;
import '../data/desk.dart' show theMachine, thisMachine;
import '../data/fpv.dart';
import '../data/steady.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'det_menu.dart';
import 'drones_view.dart' show DroneDetail;
import 'fpv_view.dart' show FpvDetRow, FpvSnapStrip, fpvHeat;
import 'map_view.dart' show ArtPin, MiniMap, fpvRidMatch, nodeMarkers;

/// The key an FPV channel's detection goes by in the lists, and its name and notes: "FPV B8".
String fpvKey(int ch) => 'FPV ${fpvChannelName(ch)}';

/// The channel an FPV detection's key names ("FPV B8"), or -1 when it is not one.
int fpvKeyChannel(String key) {
  final k = key.trim().toUpperCase();
  return k.startsWith('FPV ') ? fpvChannelIndex(k.substring(4)) : -1;
}

/// Opens channel [ch]'s page.
void openFpv(BuildContext context, int ch) => Navigator.of(context).push(MaterialPageRoute(builder: (_) => FpvDetail(channel: ch)));

class FpvDetail extends StatefulWidget {
  const FpvDetail({super.key, required this.channel});
  final int channel;
  @override
  State<FpvDetail> createState() => _FpvDetailState();
}

class _FpvDetailState extends State<FpvDetail> {
  int _shown = 20; // finds listed, more on a tap

  int get ch => widget.channel;
  String get key => fpvKey(ch);

  static double get _wall => clockNow();

  Future<void> _rename() async {
    final v = await askText(context, 'Name this transmitter', App.I.m.aliasOf(key), hint: 'blank clears it');
    if (v == null) return;
    await renameDevice(key, v);
  }

  void _watch() {
    final f = Fpv.I;
    if (!f.enabled) f.setEnabled(true);
    f.tune(ch);
    Navigator.of(context).popUntil((r) => r.isFirst);
    fpvWatchAsked.value = ch;
  }

  void _delete(double last) => fpvDetMenu(
    context,
    FpvDet(ts: last, mhz: fpvMhz[ch], channel: ch, level: 0),
    channel: true,
    deleted: () {
      if (mounted) Navigator.of(context).maybePop();
    },
  );

  @override
  Widget build(BuildContext context) => ReconPage(
    maxWidth: deskPageW,
    title: 'FPV',
    body: ListenableBuilder(
      listenable: Listenable.merge([Fpv.I, App.I.m, C5Gate.I]),
      builder: (context, _) {
        final f = Fpv.I, m = App.I.m;
        final finds = [for (final d in f.dets) if (d.channel == ch) d]; // newest first
        final c = f.contacts.where((x) => x.channel == ch).firstOrNull;
        final newest = finds.firstOrNull;
        final last = math.max(newest?.ts ?? 0, c?.last ?? 0);
        final first = [if (c != null) c.first, for (final d in finds) d.ts].fold<double>(0, (a, b) => a == 0 || b < a ? b : a);
        final live = last > 0 && _wall - last < fpvRunGapS;
        final alias = m.aliasOf(key);
        final mhz = fpvMhz[ch];
        final band = fpvBandNames[ch ~/ 8];
        final level = newest?.level;
        final peak = math.max(c?.peak ?? 0, finds.fold<double>(0, (a, d) => math.max(a, d.level)));
        final rid = newest == null ? null : fpvRidMatch(newest, m.drones.values);
        final nodes = {for (final d in finds) if (d.node.isNotEmpty) d.node, if (c != null && c.node.isNotEmpty) c.node};
        final placed = [for (final d in finds) if (d.placed) d];
        final video = finds.any((d) => d.video) || (c?.video ?? false);
        final snaps = f.snaps.where((s) => s.channel == ch).length;
        final none = finds.isEmpty && c == null;
        final car = CarSplit.of(context);
        // what it is
        final label = Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text(alias.isNotEmpty ? alias : key, key: const ValueKey('fpv-title'), style: T.title.copyWith(fontSize: car ? 20 : 24)),
            if (alias.isNotEmpty) ...[const SizedBox(height: 3), Text(key, style: T.meta.copyWith(fontSize: 13))],
            const SizedBox(height: 10),
            Row(
              children: [
                const Icon(Ph.videoCamera, size: 15, color: C.orange),
                const SizedBox(width: 7),
                Flexible(child: SelectableText('${fpvChannelName(ch)}  ·  $mhz MHz  ·  $band', style: T.code.copyWith(fontSize: 13.5, color: C.soft))),
              ],
            ),
            const SizedBox(height: 10),
            Wrap(
              spacing: 6,
              runSpacing: 6,
              children: [
                const Tag('5.8 GHz analog video', color: C.orange),
                if (live) const Tag('On the air', color: C.green),
                if (rid != null)
                  GestureDetector(
                    onTap: () => Navigator.of(context).push(MaterialPageRoute(builder: (_) => DroneDetail(mac: rid.mac))),
                    child: Tag('Possibly ${rid.label}', color: C.hot),
                  ),
              ],
            ),
          ],
        );
        // the reading: its signal and when it was last heard
        final reading = car
            ? ReadoutStrip([
                ('Signal', level == null ? '-' : '${(level * 100).round()}%', level == null ? C.text : fpvHeat(level)),
                ('Heard', last == 0 ? '-' : (live ? 'now' : agoText(last)), live ? C.green : C.text),
              ])
            : Panel(
                  margin: const EdgeInsets.fromLTRB(16, 16, 16, 4),
                  padding: EdgeInsets.zero,
                  edge: live ? C.green : null,
                  child: IntrinsicHeight(
                    child: Row(
                      crossAxisAlignment: CrossAxisAlignment.stretch,
                      children: [
                        Expanded(
                          child: Padding(
                            padding: const EdgeInsets.fromLTRB(14, 12, 10, 12),
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Text('SIGNAL', style: T.silk),
                                const SizedBox(height: 6),
                                Text(level == null ? '-' : '${(level * 100).round()}%', key: const ValueKey('fpv-signal'), style: T.num.copyWith(color: level == null ? C.text : fpvHeat(level))),
                                const SizedBox(height: 2),
                                Text(peak > 0 ? 'strongest ${(peak * 100).round()}%' : '', style: T.code.copyWith(fontSize: 11)),
                              ],
                            ),
                          ),
                        ),
                        Container(width: 1, color: C.silkLine),
                        Expanded(
                          child: Padding(
                            padding: const EdgeInsets.fromLTRB(14, 12, 10, 12),
                            child: Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                Text('LAST HEARD', style: T.silk),
                                const SizedBox(height: 6),
                                Row(
                                  children: [
                                    if (live) ...[const Dot(C.green, size: 7), const SizedBox(width: 7)],
                                    Flexible(
                                      child: Text(last == 0 ? '-' : (live ? 'now' : ago(last)), key: const ValueKey('fpv-last'), style: T.num.copyWith(color: live ? C.green : C.text)),
                                    ),
                                  ],
                                ),
                                const SizedBox(height: 2),
                                Text(last == 0 ? '' : clock(last, date: true), style: T.code.copyWith(fontSize: 11)),
                              ],
                            ),
                          ),
                        ),
                      ],
                    ),
                  ),
                );
        // what you can do with it
        final acts = ActionStrip([
          // greyed on a board with no C5 (an OUI SPY): it has no receiver
          ('Watch live', Ph.videoCamera, C.accent, C5Gate.I.value ? _watch : null),
          (alias.isEmpty ? 'Name' : 'Rename', Ph.pencilSimple, C.text, _rename),
          ('Delete', Ph.trash, C.red, none ? null : () => _delete(last)),
        ]);
        final more = [
            if (none)
              Padding(
                padding: const EdgeInsets.fromLTRB(20, 24, 20, 0),
                child: Text(
                  'No finds on ${fpvChannelName(ch)} kept on $thisMachine. Each time the receiver locks onto video on this channel, it shows here.',
                  style: T.meta.copyWith(fontSize: 13),
                ),
              )
            else ...[
              Group(
                title: 'On the air',
                children: [
                  KV('Frequency', '$mhz MHz, ${fpvChannelName(ch)} ($band)'),
                  if (first > 0) KV('First heard', clock(first, date: true)),
                  if (last > 0) KV('Last heard', clock(last, date: true)),
                  KV('Finds', '${finds.length}'),
                  if (c != null && c.runs > 1) KV('Times on the air', '${c.runs}'),
                  if (c != null && c.onAir >= 1) KV('Time on the air', dur(c.onAir)),
                  if (peak > 0) KV('Strongest', '${(peak * 100).round()}%'),
                  KV('Picture', video ? 'video seen' : 'a signal only, no picture'),
                  if (nodes.isNotEmpty) KV('Heard by', nodes.map(m.nodeName).join(', ')),
                  if (rid != null) KV('Possibly', '${rid.label} (Remote ID on the air at the same time)', color: C.hot),
                ],
              ),
              if (snaps > 0) ...[
                SectionHead('Lock snaps', trailing: Text('$snaps', style: T.silk)),
                FpvSnapStrip(channel: ch),
              ],
              if (placed.isNotEmpty) ...[
                SectionHead('Where it was heard', trailing: Text('${placed.length}', style: T.silk)),
                Padding(
                  padding: const EdgeInsets.fromLTRB(20, 0, 20, 8),
                  child: Text('Where $theMachine was at each find: near the transmitter, not on it.', style: T.meta.copyWith(fontSize: 12.5)),
                ),
                Panel(
                  padding: EdgeInsets.zero,
                  margin: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                  child: SizedBox(
                    height: 220,
                    child: MiniMap(
                      center: LatLng(placed.first.lat!, placed.first.lon!),
                      zoom: 16,
                      layers: [
                        MarkerLayer(
                          markers: [
                            for (final d in placed.take(200))
                              Marker(point: LatLng(d.lat!, d.lon!), width: 22, height: 22, child: ArtPin('assets/art/fpv.png', C.orange, size: 18)),
                          ],
                        ),
                        nodeMarkers(),
                      ],
                    ),
                  ),
                ),
              ],
              if (finds.isNotEmpty) ...[
                SectionHead('Finds', trailing: Text('${finds.length}', style: T.silk)),
                Panel(
                  padding: EdgeInsets.zero,
                  margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
                  child: Column(
                    children: [
                      for (final (i, d) in finds.take(_shown).indexed) ...[
                        if (i > 0) const Divider(indent: 16, endIndent: 16, color: C.silkLine),
                        // here a find's tap tunes the receiver to it, as on the FPV tab
                        FpvDetRow(d, onTap: () => Fpv.I.tune(d.channel)),
                      ],
                    ],
                  ),
                ),
                if (finds.length > _shown)
                  Padding(
                    padding: const EdgeInsets.fromLTRB(16, 8, 16, 0),
                    child: Btn('Show all ${finds.length}', kind: BtnKind.ghost, onTap: () => setState(() => _shown = finds.length)),
                  ),
              ],
            ],
        ];
        // a car's low, wide screen: what it is and what can be done with it beside the rest
        if (car) {
          return CarSplit(
            side: [label, reading, acts],
            child: ListView(padding: const EdgeInsets.only(bottom: 16), children: more),
          );
        }
        return ListView(
          padding: const EdgeInsets.only(bottom: 30),
          children: [
            Padding(padding: const EdgeInsets.fromLTRB(20, 4, 20, 0), child: label),
            reading,
            Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 0), child: acts),
            ...more,
          ],
        );
      },
    ),
  );
}

