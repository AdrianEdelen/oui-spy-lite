// The Sensors tab's MESH view: the fleet's mesh sensors (mesh_sensors.dart) as a list, a row each:
// its name, what it is, how it stands and what it reads now, a tap opening its own page
// (mesh_sensor_page.dart), where its cone or its motion tracker is, with its sound. Never one
// sensor's view straight away (the user: "in the mesh sensors too, we need to list what we have,
// not just go directly into the radar"). Under the list, the people they caught, listed as every
// detection list lists them (DetRow); any of them opens its sensor's page too. Nothing here needs
// the Recon's C5: any board on the fleet carries its sensors' SENSE lines. The pieces of a radar's
// readings below are its page's, the Grove radar's (sensors_view.dart) and the maximized view's.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';

import '../data/det_kinds.dart' show isSensed;
import '../data/mesh_sensors.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart';
import 'mesh_sensor_page.dart' show openMeshSensor;
import 'motion_tracker.dart';
import 'radar_array_view.dart' show RadarArraysGroup;
import 'sense_cone.dart' show SenseConePainter;
import 'shown.dart';

class MeshSensorsPane extends StatelessWidget {
  const MeshSensorsPane({super.key});

  @override
  Widget build(BuildContext context) => ShownBuilder(
    listenable: App.I.m,
    builder: (context, _) {
      final m = App.I.m;
      final now = m.now;
      final list = m.sensors.values.toList()
        ..sort((a, b) {
          final la = a.live(now), lb = b.live(now);
          if (la != lb) return la ? -1 : 1;
          return m.nodeName(a.node).toLowerCase().compareTo(m.nodeName(b.node).toLowerCase());
        });
      final live = list.where((s) => s.live(now)).length;
      final dets = [for (final d in m.dets) if (isSensed(d.type)) d];
      return ListView(
        padding: const EdgeInsets.only(bottom: 16),
        children: [
          RadarArraysGroup(now: now),
          if (list.isEmpty)
            const _NoSensors()
          else
            Group(
              title: 'Mesh sensors',
              icon: Ph.broadcast,
              trailing: Tag('$live of ${list.length} live', color: live > 0 ? C.green : C.silk),
              children: [for (final s in list) MeshSensorRow(s, now: now)],
            ),
          SectionHead('Caught by mesh sensors', icon: senseIcon, trailing: dets.isEmpty ? null : Tag('${dets.length}', color: C.person)),
          if (dets.isEmpty)
            const Panel(
              child: Text(
                'Nobody yet. Someone a radar sees is a detection: listed here, on the Feed and on the map, in purple.',
                style: T.body,
              ),
            )
          else
            for (final d in dets.take(100)) DetRow(d),
        ],
      );
    },
  );
}

class _NoSensors extends StatelessWidget {
  const _NoSensors();
  @override
  Widget build(BuildContext context) => Column(
    crossAxisAlignment: CrossAxisAlignment.stretch,
    children: [
      const SectionHead('Mesh sensors', icon: Ph.broadcast, trailing: Tag('NONE HEARD', color: C.silk)),
      Panel(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Text('No mesh sensor heard yet', style: T.h2), // a heading: the theme's title colour
            const SizedBox(height: 8),
            const Text(
              'A sensor node joins the fleet as a remote and reports here through any board: the Recon, an OUI SPY. '
              'The first is Seeed\'s 60 GHz mmWave kit (MR60BHA2) on the OUI SPY sensor firmware: someone there, '
              'heart rate, breathing, distance, how many people and where each one is.',
              style: T.body,
            ),
            const SizedBox(height: 10),
            const Text(
              'Place it on the map from its page (MOVE), then AIM it: its cone shows there, with the people in it.',
              style: T.meta,
            ),
          ],
        ),
      ),
    ],
  );
}

/// A mesh sensor's row in the list: its name, what it is and its node, how it stands, and what it
/// reads now (a radar: someone there or nobody, their heart rate, breathing and how far; another
/// sensor: its first readings), in the person's colour while someone is there. A tap opens its page.
class MeshSensorRow extends StatelessWidget {
  const MeshSensorRow(this.s, {super.key, required this.now});
  final MeshSensor s;
  final double now;

  @override
  Widget build(BuildContext context) {
    final live = s.live(now);
    final on = s.radar && s.presentAt(now);
    return Tile(
      icon: s.radar ? senseIcon : Ph.broadcast,
      color: on ? C.person : C.muted,
      title: App.I.m.nodeName(s.node),
      subtitle: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Text(meshSensorKind(s), style: T.meta),
          const SizedBox(height: 3),
          Text(meshSensorNow(s, now), style: T.code.copyWith(color: on ? C.person : (s.staleAt(now) ? C.amber : C.muted))),
        ],
      ),
      trailing: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          Tag(live ? 'Live' : 'Quiet ${senseAgo(now - s.last)}', color: live ? C.green : C.silk),
          const SizedBox(width: 8),
          const Icon(Ph.caretRight, size: 15, color: C.silkMark),
        ],
      ),
      onTap: () => openMeshSensor(context, s.node),
    );
  }
}

/// What a mesh sensor is, and its node, in a line (its page names the kit).
String meshSensorKind(MeshSensor s) => s.radar
    ? '60 GHz radar · node ${s.node}'
    : '${s.kind.isEmpty ? 'Sensor' : '${s.kind[0].toUpperCase()}${s.kind.substring(1)} sensor'} · node ${s.node}';

/// What a mesh sensor reads now, in a line: only what it sent, nothing made up. A number and its
/// unit are held together (a no-break space): never a unit alone on a line.
String meshSensorNow(MeshSensor s, double now) {
  if (s.radar) {
    if (s.staleAt(now)) return 'No report for ${senseAgo(now - s.last).replaceAll(' ', '\u00a0')}';
    if (!s.presentAt(now)) return s.live(now) ? 'Nobody there' : 'Nobody there when last heard';
    return [
      s.people > 1 ? '${s.people} people there' : 'Someone there',
      if (s.heartRate != null) '${s.heartRate!.round()}\u00a0bpm',
      if (s.breathRate != null) '${s.breathRate!.round()}\u00a0breaths/min',
      if (s.distanceAt(now) case final d?) '${d.toStringAsFixed(1)}\u00a0m',
    ].join(' · ');
  }
  final read = [
    for (final e in s.v.entries)
      if (!senseNotTiles.contains(e.key) && e.value is num)
        '${senseLabels[e.key]?.$1 ?? e.key} ${(e.value as num).toStringAsFixed(senseLabels[e.key]?.$3 ?? 1)}'
            '${(senseLabels[e.key]?.$2 ?? '').isEmpty ? '' : '\u00a0${senseLabels[e.key]!.$2}'}',
  ];
  return read.isEmpty ? 'No readings yet' : read.take(3).join(' · ');
}

/// Tiles two across.
Widget _tiles(List<SenseTile> tiles) => Builder(
  builder: (context) => CarSide.of(context)
      // a car's column: a line each, the number large
      ? Panel(
          padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 2),
          child: Column(
            children: [
              for (final (i, t) in tiles.indexed) ...[if (i > 0) const Divider(height: 1, color: C.silkLine), t.line()],
            ],
          ),
        )
      : Padding(
          padding: const EdgeInsets.symmetric(horizontal: 12),
          child: LayoutBuilder(
            builder: (context, box) {
              final w = (box.maxWidth - 8) / 2;
              return Wrap(children: [for (final t in tiles) SizedBox(width: w + 4, child: t)]);
            },
          ),
        ),
);

/// What a radar reads now: someone there or nobody, then heart rate, breathing, distance, people
/// and the room's light, each with its last minutes: the Grove radar's view under its tracker
/// (sensors_view.dart).
class SenseRadarReadings extends StatelessWidget {
  const SenseRadarReadings(this.s, {super.key, required this.now});
  final MeshSensor s;
  final double now;
  @override
  Widget build(BuildContext context) {
    final on = s.presentAt(now);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        SensePresence(s, now: now),
        _tiles([
          SenseTile('Heart rate', on ? s.heartRate?.round().toString() : null, 'bpm', Ph.heartbeat, series: s.series('hr')),
          SenseTile('Breathing', on ? s.breathRate?.round().toString() : null, '/min', Ph.wind, series: s.series('br')),
          SenseTile('Distance', s.distanceAt(now)?.toStringAsFixed(2), 'm', Ph.ruler),
          SenseTile('People', on ? '${s.people}' : '0', '', Ph.users, series: s.series('n')),
          if (s.lux != null) SenseTile('Light', '${s.lux}', 'lx', Ph.sun, series: s.series('lux')),
        ]),
      ],
    );
  }
}

/// A mesh radar's cone, or its motion tracker in the cone's place (the user: "where our cone is
/// regularly, we want a tab to switch to space marine mode there too"): [layout] puts the tab and
/// the one it picks where its place has them (the radar's page, maximized). The tab is one for every
/// mesh radar, kept (Settings.senseTracker). The tracker is the radar's own readings on the fleet's
/// clock, no taller than [maxHeight]; it sounds where [sound], or as [onSound] asks
/// (MotionTracker.onSound).
class SenseConeView extends StatefulWidget {
  const SenseConeView(this.s, {super.key, required this.cone, required this.layout, this.sound = false, this.onSound, this.maxHeight});
  final MeshSensor s;
  final Widget cone;
  final Widget Function(Widget tabs, Widget view) layout;
  final bool sound;
  final ValueChanged<bool>? onSound;
  final double? maxHeight;
  @override
  State<SenseConeView> createState() => _SenseConeViewState();
}

class _SenseConeViewState extends State<SenseConeView> {
  void _pick(bool tracker) {
    final st = App.I.s;
    if (tracker == st.senseTracker) return;
    setState(() => st.senseTracker = tracker);
    unawaited(st.save());
    App.I.m.changed(); // every other radar's cone or tracker follows
  }

  @override
  Widget build(BuildContext context) {
    final tracker = App.I.s.senseTracker;
    final tabs = Seg<bool>(items: const [(false, 'Cone'), (true, 'Tracker')], value: tracker, onChanged: _pick);
    final view = tracker
        ? MotionTracker(widget.s, clock: () => App.I.m.now, sound: widget.sound, onSound: widget.onSound, maxHeight: widget.maxHeight)
        : widget.cone;
    return widget.layout(tabs, view);
  }
}

/// [builder] built again as a radar's TRACK lines move its people (Model.senseMoved, five times a
/// second at most, as the Recon's PRESENCE redraws its cones), between its page's own rebuilds.
class SenseMoving extends StatelessWidget {
  const SenseMoving({super.key, required this.builder});
  final WidgetBuilder builder;
  @override
  Widget build(BuildContext context) {
    if (!App.ready) return builder(context);
    return ValueListenableBuilder<int>(valueListenable: App.I.m.senseMoved, builder: (context, moved, child) => builder(context));
  }
}

/// A radar's cone from above, its people where its newest reading puts them, moving with them
/// ([SenseMoving]). On [clock]'s time.
class SenseConeLive extends StatelessWidget {
  const SenseConeLive(this.s, {super.key, required this.clock});
  final MeshSensor s;
  final double Function() clock;
  @override
  Widget build(BuildContext context) => SenseMoving(
    builder: (context) {
      final now = clock(), on = s.presentAt(now);
      return CustomPaint(
        painter: SenseConePainter(fov: s.fov, range: s.range, vitals: s.vitalsRange, persons: s.personsAt(now), present: on, labels: true),
      );
    },
  );
}

/// [s] seconds as a short span: "40 s", "12 min", "1.5 h" (never less than nothing: a line can come
/// in a moment ahead of the app's clock).
String senseAgo(double s) {
  final v = math.max(0.0, s);
  return v < 60 ? '${v.round()} s' : (v < 3600 ? '${(v / 60).round()} min' : '${(v / 3600).toStringAsFixed(1)} h');
}

/// Someone there or nobody, and since when: the radar's own word. [big] on a sensor's own page.
class SensePresence extends StatelessWidget {
  const SensePresence(this.s, {super.key, required this.now, this.big = false});
  final MeshSensor s;
  final double now;
  final bool big;
  @override
  Widget build(BuildContext context) {
    final big = this.big && !CarSide.of(context); // (a car's column is narrow)
    final on = s.presentAt(now), stale = s.staleAt(now);
    final since = on ? s.presentSince : s.goneSince;
    final c = on ? C.person : C.silk;
    final live = s.live(now);
    return Panel(
      margin: const EdgeInsets.fromLTRB(16, 0, 16, 4),
      padding: EdgeInsets.fromLTRB(14, big ? 18 : 12, 14, big ? 18 : 12),
      edge: on && live ? C.person : null,
      child: Row(
        children: [
          // Bigfoot, in the person's colour while someone is there, faint while nobody is
          Tinted(senseArt, width: big ? 48 : 30, height: big ? 48 : 30, color: on ? c : C.faint),
          SizedBox(width: big ? 16 : 12),
          Expanded(
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text(
                  on ? (s.people > 1 ? '${s.people} PEOPLE THERE' : 'SOMEONE THERE') : (stale ? 'NO REPORT' : 'NOBODY THERE'),
                  style: (big ? T.title.copyWith(fontSize: 26, letterSpacing: 0.2) : T.h2).copyWith(color: c),
                ),
                if (stale) ...[
                  const SizedBox(height: 2),
                  Text('nothing from it for ${senseAgo(now - s.last)}', style: big ? T.meta.copyWith(fontSize: 13.5) : T.meta),
                ] else if (since > 0) ...[
                  const SizedBox(height: 2),
                  Text('${on ? 'for' : 'empty for'} ${senseAgo(now - since)}', style: big ? T.meta.copyWith(fontSize: 13.5) : T.meta),
                ],
                if (big && s.last > 0) ...[
                  const SizedBox(height: 2),
                  Text(
                    live ? 'last report ${senseAgo(now - s.last)} ago' : 'quiet: last heard ${senseAgo(now - s.last)} ago',
                    style: T.meta.copyWith(fontSize: 12.5, color: live ? C.muted : C.amber),
                  ),
                ],
              ],
            ),
          ),
        ],
      ),
    );
  }
}

/// One reading: its name, its value now and the last minutes of it. [big] on a sensor's own page:
/// a bigger number and graph, its low and high; [note] under a missing value (why there is none).
class SenseTile extends StatelessWidget {
  const SenseTile(this.label, this.value, this.unit, this.icon, {super.key, this.series = const [], this.big = false, this.note, this.fill = false});
  final String label, unit;
  final String? value;
  final IconData icon;
  final List<(double, double)> series;
  final bool big;
  final String? note;

  /// As tall as its place, its last minutes taking the room (heart rate and breathing maximized on a
  /// phone, sharing what the screen has left); short, its number smaller and its range left out.
  final bool fill;

  /// In a line: its icon, its name, its number and unit at the right.
  Widget line() => SizedBox(
    height: 38,
    child: Row(
      children: [
        Icon(icon, size: 16, color: C.person),
        const SizedBox(width: 7),
        Expanded(
          child: FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: Text(label.toUpperCase(), maxLines: 1, softWrap: false, style: carKeyWord.copyWith(color: C.soft))),
        ),
        const SizedBox(width: 8),
        Text(value ?? '—', style: T.num.copyWith(fontSize: 20, color: value == null ? C.faint : C.text)),
        if (unit.isNotEmpty && value != null) ...[const SizedBox(width: 4), Text(unit, style: T.meta)],
      ],
    ),
  );

  @override
  Widget build(BuildContext context) {
    if (!fill) return _tile(large: big, grow: false);
    return LayoutBuilder(
      builder: (context, box) => box.maxHeight >= 112
          ? _tile(large: big && box.maxHeight >= 150, grow: true)
          // too short for its last minutes: its label and number, scaled down to fit
          : FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.topLeft, child: SizedBox(width: box.maxWidth, child: _tile(large: false, grow: false, spark: false))),
    );
  }

  Widget _tile({required bool large, required bool grow, bool spark = true}) {
    final lo = series.isEmpty ? null : series.map((p) => p.$2).reduce(math.min);
    final hi = series.isEmpty ? null : series.map((p) => p.$2).reduce(math.max);
    String n(double v) => v % 1 == 0 || v.abs() >= 20 ? '${v.round()}' : v.toStringAsFixed(1);
    final line = SizedBox(width: double.infinity, child: CustomPaint(painter: SenseSpark(series, fill: large)));
    return Panel(
      margin: const EdgeInsets.all(4),
      padding: EdgeInsets.fromLTRB(14, 12, 14, large ? 12 : 10),
      child: Column(
        mainAxisSize: grow ? MainAxisSize.max : MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          Row(
            children: [
              Icon(icon, size: large ? 16 : 14, color: C.person),
              const SizedBox(width: 6),
              // a narrow tile: its label a little smaller, never broken inside a word
              Flexible(
                child: FittedBox(fit: BoxFit.scaleDown, alignment: Alignment.centerLeft, child: Text(label.toUpperCase(), style: T.label, maxLines: 1)),
              ),
            ],
          ),
          SizedBox(height: large ? 8 : 6),
          Row(
            crossAxisAlignment: CrossAxisAlignment.baseline,
            textBaseline: TextBaseline.alphabetic,
            children: [
              Flexible(
                child: Text(
                  value ?? '—',
                  style: (large ? T.num.copyWith(fontSize: 40, letterSpacing: -1) : T.num).copyWith(color: value == null ? C.faint : C.text),
                ),
              ),
              if (unit.isNotEmpty && value != null) ...[const SizedBox(width: 4), Text(unit, style: large ? T.meta.copyWith(fontSize: 14) : T.meta)],
            ],
          ),
          if (value == null && note != null) ...[const SizedBox(height: 2), Text(note!, style: T.meta.copyWith(fontSize: 12))],
          if (spark && series.length >= 2) ...[
            SizedBox(height: large ? 10 : 6),
            if (grow) Expanded(child: line) else SizedBox(height: large ? 52 : 22, child: line),
            if (large && lo != null && hi != null) ...[
              const SizedBox(height: 4),
              Text('${n(lo)} to ${n(hi)}${unit.isEmpty ? '' : ' $unit'} in ${senseAgo(series.last.$1 - series.first.$1)}', style: T.code.copyWith(fontSize: 11)),
            ],
          ],
        ],
      ),
    );
  }
}

/// The last minutes of one reading, a thin line ([fill]: with a faint band under it).
class SenseSpark extends CustomPainter {
  SenseSpark(this.pts, {this.fill = false});
  final List<(double, double)> pts;
  final bool fill;
  @override
  void paint(Canvas canvas, Size s) {
    final t0 = pts.first.$1, t1 = pts.last.$1;
    var lo = pts.map((p) => p.$2).reduce(math.min), hi = pts.map((p) => p.$2).reduce(math.max);
    if (hi - lo < 1e-6) {
      lo -= 1;
      hi += 1;
    }
    final span = math.max(t1 - t0, 1e-6);
    final path = Path();
    for (final (i, p) in pts.indexed) {
      final x = (p.$1 - t0) / span * s.width, y = s.height - (p.$2 - lo) / (hi - lo) * (s.height - 2) - 1;
      i == 0 ? path.moveTo(x, y) : path.lineTo(x, y);
    }
    if (fill) {
      final band = Path.from(path)
        ..lineTo(s.width, s.height)
        ..lineTo(0, s.height)
        ..close();
      canvas.drawPath(band, Paint()..color = C.person.withValues(alpha: 0.10));
    }
    canvas.drawPath(
      path,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = fill ? 1.8 : 1.4
        ..strokeJoin = StrokeJoin.round
        ..color = C.person.withValues(alpha: 0.9),
    );
  }

  @override
  bool shouldRepaint(SenseSpark o) => o.pts.length != pts.length || o.fill != fill || (pts.isNotEmpty && o.pts.last != pts.last);
}
