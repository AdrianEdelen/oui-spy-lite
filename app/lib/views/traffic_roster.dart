import 'package:flutter/material.dart';
import '../data/pluto_air.dart';
import '../theme.dart';
import 'aircraft_page.dart';
import 'air_map.dart';

/// Keep a stable reading order while the receiver moves the most recent
/// address to the end of its packet cache.
class TrafficRoster extends StatefulWidget {
  const TrafficRoster(this.feed, {super.key, required this.locate});
  final AirFeed feed;
  final ValueChanged<AirContact> locate;
  @override
  State<TrafficRoster> createState() => _TrafficRosterState();
}

class _TrafficRosterState extends State<TrafficRoster> {
  final ids = <String>{};
  String? open;
  @override
  Widget build(BuildContext context) {
    final f = widget.feed;
    return ListenableBuilder(
      listenable: f,
      builder: (_, _) {
        final contacts = f.traffic.contacts;
        ids.removeWhere((id) => !contacts.containsKey(id));
        ids.addAll(contacts.keys);
        final rows = [for (final id in ids) contacts[id]!];
        final positioned = rows.where(f.hasPosition).length;
        return Column(
          children: [
            Padding(
              padding: const EdgeInsets.symmetric(vertical: 5, horizontal: 6),
              child: Row(
                children: [
                  Expanded(
                    child: Text(
                      '${rows.length} ${f.marine ? 'vessels' : 'aircraft'}',
                      style: T.meta.copyWith(
                        color: C.text,
                        fontWeight: FontWeight.w600,
                      ),
                    ),
                  ),
                  Text(
                    '$positioned with position',
                    style: T.meta.copyWith(
                      color: positioned > 0 ? C.accent : C.muted,
                    ),
                  ),
                ],
              ),
            ),
            if (rows.isEmpty)
              Expanded(
                child: Center(
                  child: Text(
                    f.connected
                        ? (f.online
                              ? 'No recent positions nearby'
                              : 'Listening for aircraft…')
                        : f.marine
                        ? 'Set up AIS Friends in Settings.'
                        : 'Start Pluto RX or enable Online in Settings.',
                    textAlign: TextAlign.center,
                    style: T.meta,
                  ),
                ),
              )
            else
              Expanded(
                child: ListView.builder(
                  itemCount: rows.length,
                  itemBuilder: (_, i) {
                    final p = rows[i];
                    return TrafficRow(
                      p,
                      f,
                      f.now,
                      key: ValueKey(p.icao),
                      expanded: open == p.icao,
                      toggle: () =>
                          setState(() => open = open == p.icao ? null : p.icao),
                      locate: () => widget.locate(p),
                    );
                  },
                ),
              ),
          ],
        );
      },
    );
  }
}

class TrafficRow extends StatelessWidget {
  const TrafficRow(
    this.p,
    this.feed,
    this.now, {
    super.key,
    required this.expanded,
    required this.toggle,
    this.locate,
  });
  final AirContact p;
  final AirFeed feed;
  final int now;
  final bool expanded;
  final VoidCallback toggle;
  final VoidCallback? locate;
  @override
  Widget build(BuildContext context) {
    final f = feed, sea = f.marine, flagged = f.watched.contains(p.icao);
    final fresh =
        p.latitude != null &&
        p.longitude != null &&
        now - p.positionAt < f.lifetime;
    final warning = p.emergency.isNotEmpty && now - p.emergencyAt < 30000;
    final age = (now - p.seen) ~/ 1000;
    final color = warning || flagged
        ? C.hot
        : sea
        ? C.cyan
        : C.accent;
    final metrics = [
      if (p.altitude != null) '${p.altitude} ft',
      if (p.speed != null) '${p.speed} kt',
      if (p.track != null) '${p.track}°',
    ];
    final sub = [
      if (!fresh) p.latitude == null ? 'No fix' : 'Stale fix',
      if (sea || metrics.isEmpty) p.category,
      ...metrics,
    ];
    return Material(
      color: expanded ? C.panel2 : C.panel,
      child: DecoratedBox(
        decoration: BoxDecoration(
          border: Border(bottom: BorderSide(color: C.silkLine)),
        ),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                Expanded(
                  child: InkWell(
                    onTap: toggle,
                    child: Padding(
                      padding: const EdgeInsets.symmetric(
                        horizontal: 6,
                        vertical: 6,
                      ),
                      child: ConstrainedBox(
                        constraints: const BoxConstraints(minHeight: 40),
                        child: Row(
                          children: [
                            SizedBox(
                              width: 26,
                              child: Center(
                                child: sea
                                    ? Icon(PhF.boat, color: color, size: 21)
                                    : AirIcon(p),
                              ),
                            ),
                            const SizedBox(width: 8),
                            Expanded(
                              child: Column(
                                crossAxisAlignment: CrossAxisAlignment.start,
                                children: [
                                  Row(
                                    children: [
                                      if (flagged)
                                        Icon(PhF.flag, color: C.hot, size: 14),
                                      Expanded(
                                        child: Text(
                                          p.label,
                                          maxLines: 1,
                                          overflow: TextOverflow.ellipsis,
                                          style: T.code.copyWith(
                                            fontSize: 14,
                                            fontWeight: FontWeight.bold,
                                            color: C.text,
                                          ),
                                        ),
                                      ),
                                      Text(
                                        age < 60 ? '${age}s' : '${age ~/ 60}m',
                                        style: T.meta,
                                      ),
                                    ],
                                  ),
                                  Text(
                                    sub.join(' · '),
                                    maxLines: 1,
                                    overflow: TextOverflow.ellipsis,
                                    style: T.meta,
                                  ),
                                  if (warning)
                                    Text(
                                      p.emergency,
                                      style: T.meta.copyWith(
                                        color: C.hot,
                                        fontWeight: FontWeight.bold,
                                      ),
                                    ),
                                ],
                              ),
                            ),
                            Icon(
                              expanded ? Icons.expand_less : Icons.expand_more,
                              color: C.muted,
                              size: 18,
                            ),
                          ],
                        ),
                      ),
                    ),
                  ),
                ),
                if (locate != null)
                  IconButton(
                    tooltip: !fresh
                        ? 'Waiting for position'
                        : !f.allowed(p)
                        ? 'Hidden by filters'
                        : 'Show ${p.label} on map',
                    onPressed: fresh && f.allowed(p) ? locate : null,
                    icon: Icon(
                      fresh ? Icons.my_location : Icons.location_off_outlined,
                      size: 19,
                    ),
                    color: color,
                  ),
              ],
            ),
            if (expanded)
              Padding(
                padding: const EdgeInsets.fromLTRB(10, 0, 10, 5),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      '${sea ? 'MMSI' : 'ICAO'} ${p.icao} · ${p.category}',
                      style: T.code,
                    ),
                    if (p.callsign.isNotEmpty) Text(p.callsign, style: T.meta),
                    Text(
                      [
                        ...metrics,
                        if (p.vertical != null) '${p.vertical} ft/min',
                        if (!sea) '${p.messages} msg',
                      ].join(' · '),
                      style: T.meta,
                    ),
                    if (fresh)
                      Text(
                        '${p.latitude!.toStringAsFixed(4)}°, ${p.longitude!.toStringAsFixed(4)}°',
                        style: T.code.copyWith(color: color),
                      ),
                    Wrap(
                      spacing: 12,
                      crossAxisAlignment: WrapCrossAlignment.center,
                      children: [
                        TextButton.icon(
                          icon: Icon(flagged ? PhF.flag : Ph.flag, size: 17),
                          label: Text(flagged ? 'Unflag' : 'Flag'),
                          onPressed: () {
                            if (!f.watched.remove(p.icao)) {
                              f.watched.add(p.icao);
                            }
                            f.save();
                          },
                        ),
                        if (!sea)
                          TextButton(
                            onPressed: () => aircraftPage(context, p, feed: f),
                            child: const Text('Aircraft details'),
                          ),
                        if (!sea)
                          PopupMenuButton<String>(
                            onSelected: (tag) {
                              if (tag == 'Unknown') {
                                f.tags.remove(p.icao);
                              } else {
                                f.tags[p.icao] = tag;
                              }
                              f.save();
                            },
                            itemBuilder: (_) => [
                              for (final op in [
                                'Unknown',
                                'Government',
                                'Police',
                              ])
                                PopupMenuItem(value: op, child: Text(op)),
                            ],
                            child: Padding(
                              padding: const EdgeInsets.symmetric(vertical: 14),
                              child: Text(
                                '${f.tags[p.icao] ?? 'Tag operator'} ▾',
                                style: T.meta.copyWith(color: C.text),
                              ),
                            ),
                          ),
                      ],
                    ),
                  ],
                ),
              ),
          ],
        ),
      ),
    );
  }
}
