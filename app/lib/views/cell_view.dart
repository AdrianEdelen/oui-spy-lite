import 'dart:async';
import 'dart:io' show Platform;
import 'package:geolocator/geolocator.dart';
import '../data/cell_network.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';
import 'map_view.dart' show dashTiles, MapCredit;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import '../data/app_front.dart';
import '../data/blue_modes.dart';
import '../data/cell_rx.dart';
import '../theme.dart';
import 'shown.dart';

class CellView extends StatefulWidget {
  const CellView({super.key, this.board});
  final Board? board;
  @override
  State<CellView> createState() => _CellViewState();
}

class _CellViewState extends State<CellView> {
  Board get b => widget.board ?? Board.I;
  CellRx get rx => b.ctl.cell;
  Timer? timer;
  bool visible = false, active = false;
  DateTime? opened;
  int sort = 0;
  List<CellNetwork> networks = [];
  bool fetching = false;
  int generation = 0;
  String? issue;
  DateTime? next;
  Future<void> refreshNetworks({bool ask = false}) async {
    if (!Platform.isAndroid ||
        fetching ||
        !active ||
        (!ask && next != null && DateTime.now().isBefore(next!))) {
      return;
    }
    fetching = true;
    final token = generation;
    next = DateTime.now().add(const Duration(seconds: 6));
    try {
      if (ask) await Geolocator.requestPermission();
      if (!active || token != generation) return;
      final now = DateTime.now();
      final rows = await const MethodChannel(
        'ouispy/lte',
      ).invokeListMethod('read');
      if (!mounted || token != generation) return;
      networks = [
        for (final raw in (rows ?? []).whereType<Map>())
          if (raw['age'] is int)
            CellNetwork(raw, now.subtract(Duration(milliseconds: raw['age']))),
      ];
      issue = null;
    } on PlatformException catch (e) {
      if (token != generation) return;
      networks = [];
      issue = e.code == 'location'
          ? 'Allow precise location for Android LTE details'
          : 'Android LTE data unavailable';
    } on Exception {
      if (token != generation) return;
      networks = [];
      issue = 'Android LTE data unavailable';
    } finally {
      fetching = false;
      if (mounted && token == generation) setState(() {});
    }
  }

  Widget networkPanel() {
    final now = DateTime.now();
    final fresh = networks.where((n) => n.fresh(now)).toList();
    return ExpansionTile(
      tilePadding: EdgeInsets.zero,
      leading: const Icon(Icons.cell_tower),
      title: Text('Android LTE · ${fresh.length}', style: T.item),
      subtitle: Text(
        issue ??
            (fresh.isEmpty
                ? 'No recent LTE reports'
                : fresh.map((n) => n.carrier).toSet().join(' · ')),
        style: T.meta,
      ),
      children: [
        if (issue != null)
          TextButton(
            onPressed: () => refreshNetworks(ask: true),
            child: const Text('Check permission and retry'),
          ),

        for (final n in fresh)
          ListTile(
            contentPadding: EdgeInsets.zero,
            title: Text(
              '${n.carrier} · ${n.data["registered"] == true ? "Registered" : "Neighbor"}',
              style: T.item,
            ),
            subtitle: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                SelectableText(n.details, style: T.body),
                Text('Android modem · ${age(n.stamp)}', style: T.meta),
                if (n.center != null && rx.focus != null && !rx.mesh)
                  TextButton(
                    onPressed: () => b.send('cell tune ${n.center}'),
                    child: Text('Tune C5 to ${n.center! / 1000} MHz'),
                  ),
              ],
            ),
          ),
      ],
    );
  }

  String? expanded;
  @override
  void initState() {
    super.initState();
    AppFront.I.addListener(sync);
    b.addListener(sync);
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    visible = pageShown(context);
    scheduleMicrotask(sync);
  }

  void sync() {
    if (!mounted) return;
    final use = visible && AppFront.I.value && b.attached;
    if (use == active) return;
    if (use) {
      active = true;
      open();
      unawaited(refreshNetworks());
      timer = Timer.periodic(const Duration(seconds: 1), (_) {
        if (!active || !mounted) return;
        unawaited(refreshNetworks());
        if (rx.state != 'closed' && !silent) unawaited(b.send('cell poll'));
        setState(() {});
      });
    } else {
      stop();
    }
    setState(() {});
  }

  bool get silent =>
      rx.state != "closed" &&
      DateTime.now()
              .difference(rx.updated ?? opened ?? DateTime.now())
              .inSeconds >=
          6;
  void open() {
    opened = DateTime.now();
    rx.updated = null;
    rx.state = '';
    unawaited(b.send('cell open'));
  }

  void stop() {
    generation++;
    networks = [];
    next = null;
    issue = null;
    timer?.cancel();
    if (active && b.attached) unawaited(b.send('cell close'));
    active = false;
  }

  @override
  void dispose() {
    b.removeListener(sync);
    AppFront.I.removeListener(sync);
    stop();
    super.dispose();
  }

  String age(DateTime t) {
    final d = DateTime.now().difference(t);
    return d.inHours > 0
        ? '${d.inHours}h ago'
        : d.inMinutes > 0
        ? '${d.inMinutes}m ago'
        : '${d.inSeconds.clamp(0, 59)}s ago';
  }

  String clock(DateTime d) => d.toLocal().toString().substring(11, 19);
  String get status => !active
      ? 'Connect Recon by Bluetooth or USB'
      : silent
      ? 'No reply · check Recon firmware and connection'
      : switch (rx.state) {
          'rx' => 'Receiving',
          'waiting' => rx.pluto ? 'Waiting for Pluto…' : 'Mesh offline',
          'offline' => 'C5 link down · retrying',
          'busy' => 'C5 busy',
          'retry' => 'Retrying C5',
          'closed' => 'Stopped on Recon',
          'hold' => 'Paused on Recon',
          'update' => 'Update C5 SDR firmware',
          'missing' => 'Install C5 SDR firmware',
          _ => 'Starting C5…',
        };
  @override
  Widget build(BuildContext context) {
    final hits = rx.rows.values.toList()
      ..sort(
        (a, b) => switch (sort) {
          1 => b.count.compareTo(a.count),
          2 => a.khz.compareTo(b.khz),
          _ => b.last.compareTo(a.last),
        },
      );
    final live = active && !silent && rx.state == 'rx';
    return ListView(
      padding: const EdgeInsets.fromLTRB(14, 10, 14, 28),
      children: [
        Row(
          children: [
            Expanded(
              child: Text(
                'CELL  /  LTE FDD',
                style: T.label.copyWith(color: C.accent),
              ),
            ),
            if (hits.isNotEmpty)
              IconButton(
                tooltip: 'Copy observations as CSV',
                icon: const Icon(Icons.copy_rounded, size: 18),
                onPressed: () async {
                  await Clipboard.setData(ClipboardData(text: rx.csv()));
                  if (context.mounted) {
                    ScaffoldMessenger.of(context).showSnackBar(
                      const SnackBar(
                        content: Text('LTE observations copied as CSV'),
                      ),
                    );
                  }
                },
              ),
            if (active && (silent || rx.state == 'closed'))
              TextButton(
                onPressed: () => setState(open),
                child: const Text('Retry'),
              ),
          ],
        ),
        Container(
          padding: const EdgeInsets.all(12),
          decoration: BoxDecoration(
            color: C.panel2,
            borderRadius: BorderRadius.circular(12),
          ),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Wrap(
                spacing: 12,
                runSpacing: 4,
                crossAxisAlignment: WrapCrossAlignment.center,
                children: [
                  if (live)
                    Text(
                      '${(rx.khz / 1000).toStringAsFixed(1)} MHz',
                      style: T.title,
                    ),
                  Text(
                    status,
                    style: T.body.copyWith(color: live ? C.accent : C.soft),
                  ),
                ],
              ),
              if (live) ...[
                const SizedBox(height: 6),
                Text(
                  rx.mesh
                      ? '${rx.checks} mesh reports'
                      : '${rx.checks} checks  ·  pass ${rx.pass + 1}  ·  ${rx.trim} kHz trim',
                  style: T.code,
                ),
              ],
              const SizedBox(height: 6),
              if (active && (rx.mesh || rx.pluto))
                Wrap(
                  spacing: 8,
                  children: [
                    ChoiceChip(
                      label: const Text('Recon C5'),
                      selected: !rx.mesh,
                      onSelected: rx.mesh
                          ? (_) => unawaited(b.send('cell c5'))
                          : null,
                    ),
                    ChoiceChip(
                      label: const Text('Mesh Pluto'),
                      selected: rx.mesh,
                      onSelected: !rx.mesh && rx.pluto
                          ? (_) => unawaited(b.send('cell pluto'))
                          : null,
                    ),
                  ],
                ),
              Text(
                rx.mesh
                    ? 'Cardputer scans LTE while the C5 stays available. No remote GPS fix.'
                    : 'CELL uses the C5 until you leave. Wardrive skips LTE.',
                style: T.meta,
              ),
            ],
          ),
        ),
        if (active && Platform.isAndroid) networkPanel(),
        if (rx.focus == 1)
          TextButton(
            onPressed: () => b.send('cell sweep'),
            child: Text('C5 locked · ${rx.khz / 1000} MHz · Resume sweep'),
          ),
        Row(
          children: [
            Expanded(
              child: Text(
                '${hits.length} tunings  ·  ${hits.map((h) => h.pci).toSet().length} PCIs',
                style: T.body,
              ),
            ),
            PopupMenuButton<int>(
              tooltip: 'Sort observations',
              onSelected: (v) => setState(() => sort = v),
              itemBuilder: (_) => [
                for (final (i, t) in [
                  'Recent',
                  'Most hits',
                  'Frequency',
                ].indexed)
                  PopupMenuItem(value: i, child: Text(t)),
              ],
              child: Padding(
                padding: const EdgeInsets.symmetric(vertical: 14),
                child: Text(
                  '${['Recent', 'Hits', 'MHz'][sort]} ▾',
                  style: T.item,
                ),
              ),
            ),
          ],
        ),
        if (hits.isEmpty && live)
          const Text(
            'Searching B1/4/66, B30 and B7 for LTE synchronization…',
            style: T.body,
          ),
        if (hits.isNotEmpty)
          ExpansionTile(
            tilePadding: EdgeInsets.zero,
            leading: const Icon(Icons.location_on_outlined),
            title: Text('Reception map', style: T.item),
            subtitle: Text('Where LTE signals were heard', style: T.meta),
            children: [_CellMap(hits.where((h) => h.fix != null).toList())],
          ),
        for (final h in hits) row(h),
        const SizedBox(height: 12),
        const Text(
          'A physical cell ID can repeat. One signal can appear on multiple tunings. Scores measure synchronization quality. Band matches are possible downlinks. Android matches use frequency, PCI and time. They cannot confirm a site or its location.',
          style: T.meta,
        ),
      ],
    );
  }

  Widget row(CellHit h) {
    final key = '${h.khz}/${h.pci}';
    final show = key == expanded;
    final candidates = networks
        .where((n) => !rx.mesh && n.matches(h, DateTime.now()))
        .toList();
    return Material(
      color: C.panel,
      child: InkWell(
        onTap: () => setState(() => expanded = show ? null : key),
        child: Container(
          padding: const EdgeInsets.symmetric(vertical: 10, horizontal: 10),
          decoration: const BoxDecoration(
            border: Border(bottom: BorderSide(color: C.silkLine)),
          ),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Row(
                children: [
                  Text('PCI ${h.pci}', style: T.item),
                  const SizedBox(width: 12),
                  Expanded(child: Text('${h.mhz} MHz', style: T.row)),
                  Text(age(h.last), style: T.code),
                  Icon(
                    show ? Icons.expand_less : Icons.expand_more,
                    size: 18,
                    color: C.silk,
                  ),
                ],
              ),
              const SizedBox(height: 4),
              Wrap(
                spacing: 12,
                children: [
                  Text(h.bands, style: T.code.copyWith(color: C.accent)),
                  Text(
                    h.count == 1 ? '1 hit' : '${h.count} hits',
                    style: T.code,
                  ),
                  Text('PSS ${h.pss}%   SSS ${h.sss}%', style: T.code),
                ],
              ),
              if (h.broadcast case final info?)
                Text(
                  '${rx.mesh ? "Pluto" : "C5"} · ${info.identified ? info.carriers : info.summary}',
                  style: T.row.copyWith(color: C.accent),
                ),
              if (candidates.length == 1 && h.broadcast?.identified != true)
                Text(
                  'Possible Android match · ${candidates.single.carrier}',
                  style: T.row,
                ),
              if (candidates.length > 1 && h.broadcast?.identified != true)
                Text('Multiple Android matches', style: T.meta),
              if (show) ...[
                if (h.broadcast case final info?)
                  SelectableText(info.detail, style: T.body),
                if (h.broadcast?.identified != true)
                  for (final n in candidates)
                    SelectableText(
                      'Android · ${n.carrier} · ${n.details}',
                      style: T.body,
                    ),
                const SizedBox(height: 10),
                for (final (name, v, peak) in [
                  ('PSS', h.pss, h.bestP),
                  ('SSS', h.sss, h.bestS),
                ])
                  Padding(
                    padding: const EdgeInsets.symmetric(vertical: 4),
                    child: Row(
                      children: [
                        Text(name, style: T.code),
                        const SizedBox(width: 12),
                        Expanded(
                          child: LinearProgressIndicator(
                            value: v / 100,
                            color: C.accent,
                            backgroundColor: C.silkLine,
                          ),
                        ),
                        const SizedBox(width: 12),
                        Text('peak $peak%', style: T.code),
                      ],
                    ),
                  ),
                Text(
                  'Physical cell ID ${h.pci}  ·  NID1 ${h.group}  ·  NID2 ${h.sector}',
                  style: T.body,
                ),
                Text(
                  'Receiver trim ${h.trim} kHz  ·  ${h.count} observations',
                  style: T.body,
                ),
                if (h.fix case final fix?)
                  SelectableText(
                    'Heard at ${fix.lat.toStringAsFixed(5)}, ${fix.lon.toStringAsFixed(5)}  ·  ${fix.source} ±${fix.accuracy.round()} m',
                    style: T.body,
                  ),
                Text('Possible EARFCN · ${h.channels}', style: T.body),
                Text(
                  'First ${clock(h.first)}  ·  Last ${clock(h.last)}',
                  style: T.body,
                ),
                if (rx.repeated(h))
                  Text(
                    'Same PCI also seen at ${rx.rows.values.where((r) => r.pci == h.pci && r.khz != h.khz).map((r) => r.mhz).join(', ')} MHz',
                    style: T.meta,
                  ),
              ],
            ],
          ),
        ),
      ),
    );
  }
}

class _CellMap extends StatefulWidget {
  const _CellMap(this.hits);
  final List<CellHit> hits;
  @override
  State<_CellMap> createState() => _CellMapState();
}

class _CellMapState extends State<_CellMap> {
  int selected = 0;
  @override
  Widget build(BuildContext context) {
    final rows = widget.hits;
    if (rows.isEmpty) {
      return const Padding(
        padding: EdgeInsets.all(12),
        child: Text('Waiting for a fresh GPS fix at reception.', style: T.meta),
      );
    }
    final groups = <LatLng, List<CellHit>>{};
    for (final h in rows) {
      final f = h.fix!;
      groups.putIfAbsent(LatLng(f.lat, f.lon), () => []).add(h);
    }
    final points = groups.keys.toList();
    final chosen = groups.entries.firstWhere(
      (e) => e.value.any((v) => v.slot == selected),
      orElse: () => groups.entries.first,
    );
    return Column(
      children: [
        SizedBox(
          height: 232,
          child: FlutterMap(
            options: MapOptions(
              initialCenter: points.first,
              initialZoom: 15,
              initialCameraFit: points.length > 1
                  ? CameraFit.coordinates(
                      coordinates: points,
                      padding: const EdgeInsets.all(36),
                      maxZoom: 16,
                    )
                  : null,
            ),
            children: [
              dashTiles(),
              MarkerLayer(
                markers: [
                  for (final e in groups.entries)
                    Marker(
                      point: e.key,
                      width: 82,
                      height: 42,
                      child: Center(
                        child: GestureDetector(
                          onTap: () =>
                              setState(() => selected = e.value.first.slot),
                          child: Container(
                            padding: const EdgeInsets.symmetric(
                              horizontal: 5,
                              vertical: 4,
                            ),
                            decoration: BoxDecoration(
                              color: C.bg,
                              borderRadius: BorderRadius.circular(6),
                              border: Border.all(
                                color: e.key == chosen.key ? C.accent : C.soft,
                              ),
                            ),
                            child: Text(
                              e.value.length > 1
                                  ? '${e.value.length} hits'
                                  : 'PCI ${e.value.first.pci}',
                              style: T.code.copyWith(color: C.text),
                            ),
                          ),
                        ),
                      ),
                    ),
                ],
              ),
              const MapCredit(),
            ],
          ),
        ),
        Align(
          alignment: Alignment.centerLeft,
          child: Text(
            'Receiver ±${chosen.value.first.fix!.accuracy.round()} m · ${chosen.value.first.fix!.source} GPS',
            style: T.meta,
          ),
        ),
        for (final h in chosen.value)
          Align(
            alignment: Alignment.centerLeft,
            child: Text(
              '${h.broadcast?.identified == true ? "${h.broadcast!.carriers} · " : ""}PCI ${h.pci}  ·  ${h.mhz} MHz  ·  PSS ${h.pss}%  SSS ${h.sss}%',
              style: T.code,
            ),
          ),
      ],
    );
  }
}
