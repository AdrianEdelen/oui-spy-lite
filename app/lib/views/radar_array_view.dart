// Radar arrays (data/radar_array.dart): the radars of one printed mount, each facing its own way, seen as
// one round view. In Sensors > MESH, over the radars' list: a row an array (its name, its radars, who is
// there now) opening its page, and NEW ARRAY. Its page: one circle, the array in the middle and its front
// up, a ring each metre out to its radars' reach, each radar's cone faint with its facing at the rim,
// and every person its radars place now, turned by that radar's facing into the array's frame; one
// person two radars place at the same time and place is one dot. Only placings count (the people each
// radar's own gate agreed on): never a radar's word alone. How many, its radars heard and the nearest
// beside or under it, the whole of it on the screen at once (nothing scrolls). Its edit page: its name,
// which radars are in it and each one's facing in the mount, typed on the number pad or spread evenly.
// Two colours: the theme's accent for the plot, the person's purple for people; no glow.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/mesh_sensors.dart';
import '../data/radar_array.dart';
import '../main.dart';
import '../theme.dart';
import 'array_tracker.dart';
import 'mesh_sensor_page.dart' show openMeshSensor;
import 'mesh_sensors_view.dart' show SenseMoving, SenseTile;
import 'place_array_page.dart' show placeArray;
import 'shown.dart';

/// Array [index]'s round view.
void openRadarArray(BuildContext context, int index) =>
    Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => RadarArrayPage(index: index)));

/// Array [index] to edit; null: a new one.
void editRadarArray(BuildContext context, {int? index}) =>
    Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => RadarArrayEditPage(index: index)));

/// What an array says now, in a few words: "2 people", "1 person", "Nobody", "Not heard".
String arrayWord(ArrayNow o) => o.heard == 0 ? 'Not heard' : (o.dots.isEmpty ? 'Nobody' : (o.dots.length == 1 ? '1 person' : '${o.dots.length} people'));

/// An array's radars, a row each (its name, its facing, what it says now), each opening that radar's own
/// page: its cone, its tracker, as from the radars' list.
/// With [index] (the array kept there), PLACE ON THE MAP too: its spot and front, each radar placed and
/// aimed from them (place_array_page.dart).
void showArrayRadars(BuildContext context, RadarArray a, {int? index}) => showSheet<void>(
  context: context,
  backgroundColor: C.panel,
  builder: (sheet) => SafeArea(
    child: ShownBuilder(
      listenable: App.I.m,
      builder: (context, _) {
        final now = App.I.m.now;
        return Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Padding(padding: const EdgeInsets.fromLTRB(16, 14, 16, 6), child: Text(a.name, style: T.h2)),
            for (final r in a.radars)
              Builder(
                builder: (context) {
                  final s = App.I.m.sensors[r.node];
                  final live = s?.live(now) ?? false, ppl = s != null && s.personsAt(now).isNotEmpty;
                  final word = s == null ? 'Not heard' : (!live ? 'Not heard lately' : (ppl ? 'Someone there' : 'Nobody'));
                  return ListTile(
                    dense: true,
                    leading: Icon(Ph.broadcast, color: ppl ? C.person : C.silk, size: 20),
                    title: Text(App.I.m.nodeName(r.node), style: T.body),
                    subtitle: Text('Faces ${r.facing}\u00b0 · $word', style: T.meta.copyWith(color: live ? C.soft : C.amber)),
                    trailing: const Icon(Ph.caretRight, color: C.soft, size: 16),
                    onTap: s == null
                        ? null
                        : () {
                            Navigator.of(sheet).pop();
                            openMeshSensor(context, r.node);
                          },
                  );
                },
              ),
            if (index != null)
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 0),
                child: Btn(
                  'Place on the map',
                  icon: Ph.mapPin,
                  kind: BtnKind.tonal,
                  color: C.person,
                  expand: true,
                  onTap: () {
                    Navigator.of(sheet).pop();
                    placeArray(context, index: index);
                  },
                ),
              ),
            const SizedBox(height: 8),
          ],
        );
      },
    ),
  ),
);

/// The arrays in Sensors > MESH: a row each, and NEW ARRAY (with a radar heard or an array kept).
class RadarArraysGroup extends StatelessWidget {
  const RadarArraysGroup({super.key, required this.now});
  final double now;

  @override
  Widget build(BuildContext context) => ValueListenableBuilder<int>(
    valueListenable: RadarArrays.I.changed,
    builder: (context, _, _) {
      final m = App.I.m;
      final arrays = RadarArrays.I.all;
      final radars = m.sensors.values.where((s) => s.radar).length;
      if (arrays.isEmpty && radars == 0) return const SizedBox.shrink();
      return Group(
        title: 'Radar arrays',
        icon: Ph.circleDashed,
        trailing: arrays.length < arrayMax
            ? Btn('New array', icon: Ph.plus, kind: BtnKind.ghost, onTap: () => editRadarArray(context))
            : Tag('${arrays.length} of $arrayMax', color: C.silk),
        children: [
          if (arrays.isEmpty)
            const Padding(
              padding: EdgeInsets.fromLTRB(16, 12, 16, 12),
              child: Text(
                'Radars printed into one mount, facing different ways: group them as an array, say which way each one faces, '
                'and see them as one round view.',
                style: T.meta,
              ),
            ),
          for (final (i, a) in arrays.indexed) _ArrayRow(a, index: i, now: now),
          if (arrays.length < arrayMax && radars > 0)
            Tile(
              key: const ValueKey('place-array'),
              icon: Ph.mapPin,
              color: C.person,
              title: 'Place an array on the map',
              subtitle: const Text('Its spot, its front, and which radar sits in each 120° section', style: T.meta),
              trailing: const Icon(Ph.caretRight, size: 15, color: C.silkMark),
              onTap: () => placeArray(context),
            ),
        ],
      );
    },
  );
}

class _ArrayRow extends StatelessWidget {
  const _ArrayRow(this.a, {required this.index, required this.now});
  final RadarArray a;
  final int index;
  final double now;
  @override
  Widget build(BuildContext context) {
    final o = arrayNow(a, App.I.m.sensors, now);
    final on = o.dots.isNotEmpty;
    return Tile(
      icon: Ph.circleDashed,
      color: on ? C.person : C.muted,
      title: a.name,
      subtitle: Text(
        '${a.radars.length} radar${a.radars.length == 1 ? '' : 's'} · ${o.heard} heard · ${arrayWord(o)}',
        style: T.code.copyWith(color: on ? C.person : C.muted),
      ),
      trailing: const Icon(Ph.caretRight, size: 15, color: C.silkMark),
      onTap: () => openRadarArray(context, index),
    );
  }
}

// ------------------------------------------------------------ the round view

class RadarArrayPage extends StatelessWidget {
  const RadarArrayPage({super.key, required this.index});
  final int index;

  @override
  Widget build(BuildContext context) => ReconPage(
    title: 'Radar array',
    actions: [
      ValueListenableBuilder<int>(
        valueListenable: RadarArrays.I.changed,
        builder: (context, _, _) {
          final on = RadarArrays.I.alien;
          return IconButton(
            tooltip: on ? 'Plain round view' : 'Alien look: the motion tracker, round',
            onPressed: () => RadarArrays.I.alien = !on,
            icon: Icon(on ? Ph.circleDashed : Ph.alien, color: C.silk, size: 20),
          );
        },
      ),
      IconButton(
        tooltip: 'Its radars, one by one',
        onPressed: () {
          final l = RadarArrays.I.all;
          if (index < l.length) showArrayRadars(context, l[index], index: index);
        },
        icon: const Icon(Ph.broadcast, color: C.silk, size: 20),
      ),
      IconButton(
        tooltip: 'Edit',
        onPressed: () => editRadarArray(context, index: index),
        icon: const Icon(Ph.pencilSimple, color: C.silk, size: 20),
      ),
    ],
    body: ValueListenableBuilder<int>(
      valueListenable: RadarArrays.I.changed,
      builder: (context, _, _) {
        final l = RadarArrays.I.all;
        if (index >= l.length) return const Empty('No such array', body: 'It was taken away.', icon: Ph.circleDashed);
        final a = l[index];
        return ShownBuilder(
          listenable: App.I.m,
          builder: (context, _) => SenseMoving(
            builder: (context) => RadarArrayBody(a, now: App.I.m.now, sensors: App.I.m.sensors, alien: RadarArrays.I.alien),
          ),
        );
      },
    ),
  );
}

/// An array's round view and its readings, laid out to the space it has: the circle as big as it can be,
/// the readings beside it on a wide window, under it on a phone.
class RadarArrayBody extends StatelessWidget {
  const RadarArrayBody(this.a, {super.key, required this.now, required this.sensors, this.alien = false});
  final RadarArray a;
  final double now;
  final Map<String, MeshSensor> sensors;

  /// The motion tracker's look, round ([ArrayTracker]), in the circle's place.
  final bool alien;

  @override
  Widget build(BuildContext context) {
    final o = arrayNow(a, sensors, now);
    final missing = [
      for (final r in a.radars)
        if (!(sensors[r.node]?.live(now) ?? false)) App.I.m.nodeName(r.node),
    ];
    final on = o.dots.isNotEmpty;
    final head = Padding(
      padding: const EdgeInsets.fromLTRB(16, 4, 16, 6),
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        mainAxisSize: MainAxisSize.min,
        children: [
          Text(a.name, style: T.h2),
          const SizedBox(height: 2),
          Text(arrayWord(o).toUpperCase(), style: T.label.copyWith(color: on ? C.person : C.silk, fontSize: 13)),
          if (missing.isNotEmpty) ...[
            const SizedBox(height: 2),
            Text('Not heard: ${missing.join(', ')}', style: T.meta.copyWith(color: C.amber)),
          ],
        ],
      ),
    );
    final tiles = [
      SenseTile('People', o.heard == 0 ? null : '${o.dots.length}', '', Ph.users),
      SenseTile('Radars heard', '${o.heard} of ${a.radars.length}', '', Ph.broadcast),
      SenseTile('Nearest', o.nearest?.toStringAsFixed(1), 'm', Ph.ruler),
    ];
    final plot = alien
        ? Padding(
            padding: const EdgeInsets.all(8),
            child: ClipRRect(borderRadius: BorderRadius.circular(6), child: ArrayTracker(a, sensors: sensors)),
          )
        : Padding(
      padding: const EdgeInsets.all(8),
      child: CustomPaint(
        key: const ValueKey('radar-array-plot'),
        painter: RadarArrayPainter(
          facings: [for (final r in a.radars) r.facing.toDouble()],
          fovs: [for (final r in a.radars) sensors[r.node]?.fov ?? 120],
          reach: o.reach,
          dots: o.dots,
        ),
        child: const SizedBox.expand(),
      ),
    );
    return LayoutBuilder(
      builder: (context, box) {
        final wide = box.maxWidth > box.maxHeight * 1.15;
        if (wide) {
          return Row(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Expanded(child: plot),
              // (smaller, all of it, where it is taller than the screen)
              FittedBox(
                fit: BoxFit.scaleDown,
                alignment: Alignment.topCenter,
                child: SizedBox(
                  width: math.min(320, box.maxWidth * 0.36),
                  child: Column(
                    mainAxisSize: MainAxisSize.min,
                    crossAxisAlignment: CrossAxisAlignment.stretch,
                    children: [
                      head,
                      for (final t in tiles) Padding(padding: const EdgeInsets.symmetric(horizontal: 12), child: t),
                    ],
                  ),
                ),
              ),
            ],
          );
        }
        if (box.maxHeight < 560) {
          // a short phone: the readings in a line under the circle, the circle the room the tiles took
          return Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              head,
              Expanded(child: plot),
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
                child: Text(
                  'Radars heard ${o.heard}\u00a0of\u00a0${a.radars.length} · Nearest ${o.nearest == null ? '—' : '${o.nearest!.toStringAsFixed(1)}\u00a0m'}',
                  style: T.code.copyWith(color: C.soft),
                ),
              ),
            ],
          );
        }
        return Column(
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            head,
            Expanded(child: plot),
            Padding(
              padding: const EdgeInsets.fromLTRB(12, 0, 12, 8),
              child: Row(crossAxisAlignment: CrossAxisAlignment.start, children: [for (final t in tiles) Expanded(child: t)]),
            ),
          ],
        );
      },
    );
  }
}

/// The round view: the array in the middle, its front up; a ring each metre out to [reach]; each radar's
/// cone ([facings], [fovs]: degrees) faint, its facing at the rim; each person a dot.
class RadarArrayPainter extends CustomPainter {
  const RadarArrayPainter({required this.facings, required this.fovs, required this.reach, required this.dots});
  final List<double> facings, fovs;
  final double reach;
  final List<ArrayDot> dots;

  static void _text(Canvas c, String s, Offset at, Color color, {double size = 10.5}) {
    final tp = TextPainter(
      text: TextSpan(text: s, style: TextStyle(fontFamily: mono, fontSize: size, color: color, fontWeight: FontWeight.w500)),
      textDirection: TextDirection.ltr,
    )..layout();
    tp.paint(c, at - Offset(tp.width / 2, tp.height / 2));
    tp.dispose();
  }

  @override
  void paint(Canvas canvas, Size s) {
    const label = 22.0; // room round the rim for the facings
    final r = math.max(10.0, math.min(s.width, s.height) / 2 - label);
    final o = Offset(s.width / 2, s.height / 2);
    final sc = r / reach;
    Offset at(double deg, double m) {
      final b = deg * math.pi / 180;
      return o + Offset(math.sin(b), -math.cos(b)) * (m * sc);
    }

    final accent = C.accent;
    // each radar's cone, faint, its edges a hairline
    final edge = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1
      ..color = accent.withValues(alpha: 0.35);
    for (var k = 0; k < facings.length; k++) {
      final f = facings[k], fov = math.min(fovs[k], 359.0);
      final start = (f - fov / 2 - 90) * math.pi / 180;
      final p = Path()
        ..moveTo(o.dx, o.dy)
        ..arcTo(Rect.fromCircle(center: o, radius: r), start, fov * math.pi / 180, false)
        ..close();
      canvas.drawPath(p, Paint()..color = accent.withValues(alpha: 0.05));
      canvas.drawLine(o, at(f - fov / 2, reach), edge);
      canvas.drawLine(o, at(f + fov / 2, reach), edge);
    }
    // a ring each metre, its metres along the lower left
    final ring = Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = 0.8
      ..color = C.silkLine;
    final every = sc < 26 ? 2 : 1; // rings close together (a small phone): every other one named
    for (var m = 1.0; m < reach - 1e-6; m += 1) {
      canvas.drawCircle(o, m * sc, ring);
      if (m.round() % every == 0) _text(canvas, '${m.round()} m', at(225, m) + const Offset(-4, 8), C.silk);
    }
    canvas.drawCircle(
      o,
      r,
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 1.4
        ..color = accent.withValues(alpha: 0.85),
    );
    _text(canvas, '${reach % 1 == 0 ? reach.round() : reach.toStringAsFixed(1)} m', at(225, reach) + const Offset(-10, 10), C.silk);
    // its front: a notch at the top; each radar's facing at the rim
    canvas.drawLine(at(0, reach) - const Offset(0, 4), at(0, reach) + const Offset(0, 6), Paint()
      ..strokeWidth = 2
      ..color = accent);
    for (final f in facings) {
      _text(canvas, '${f.round()}°', o + Offset(math.sin(f * math.pi / 180), -math.cos(f * math.pi / 180)) * (r + label / 2 + 2), C.silk);
    }
    // the array
    canvas.drawCircle(o, 5, Paint()..color = C.bg);
    canvas.drawCircle(o, 3.5, Paint()..color = accent);
    // its people: one dot each, however many of its radars place them
    for (final d in dots) {
      if (d.range > reach + 1e-6) continue;
      final p = o + Offset(d.x * sc, -d.y * sc);
      canvas.drawCircle(p, 9.5, Paint()..color = C.bg);
      canvas.drawCircle(p, 8, Paint()..color = C.person);
    }
  }

  @override
  bool shouldRepaint(RadarArrayPainter old) =>
      old.reach != reach ||
      !_same(old.facings, facings) ||
      !_same(old.fovs, fovs) ||
      old.dots.length != dots.length ||
      [for (var i = 0; i < dots.length; i++) dots[i].x != old.dots[i].x || dots[i].y != old.dots[i].y].any((x) => x);

  static bool _same(List<double> a, List<double> b) {
    if (a.length != b.length) return false;
    for (var i = 0; i < a.length; i++) {
      if (a[i] != b[i]) return false;
    }
    return true;
  }
}

// ------------------------------------------------------------ editing

class RadarArrayEditPage extends StatefulWidget {
  const RadarArrayEditPage({super.key, this.index});
  final int? index;
  @override
  State<RadarArrayEditPage> createState() => _RadarArrayEditPageState();
}

class _RadarArrayEditPageState extends State<RadarArrayEditPage> {
  late final TextEditingController _name;
  final _in = <String, int>{}; // node -> facing, in the order picked
  bool _byHand = false; // a facing typed: no longer spread by itself as radars come and go
  String? _err;

  @override
  void initState() {
    super.initState();
    final l = RadarArrays.I.all;
    final a = widget.index != null && widget.index! < l.length ? l[widget.index!] : null;
    _name = TextEditingController(text: a?.name ?? 'Array ${l.length + 1}');
    for (final r in a?.radars ?? const <ArrayRadar>[]) {
      _in[r.node] = r.facing;
    }
    _byHand = a != null && !_listEq(a.radars.map((r) => r.facing).toList(), spreadFacings(a.radars.length));
  }

  static bool _listEq(List<int> a, List<int> b) => a.length == b.length && [for (var i = 0; i < a.length; i++) a[i] == b[i]].every((x) => x);

  @override
  void dispose() {
    _name.dispose();
    super.dispose();
  }

  void _spread() {
    final f = spreadFacings(_in.length);
    for (final (i, k) in _in.keys.toList().indexed) {
      _in[k] = f[i];
    }
  }

  void _toggle(String node) {
    setState(() {
      _err = null;
      if (_in.containsKey(node)) {
        _in.remove(node);
      } else if (_in.length < arrayRadarsMax) {
        _in[node] = 0;
      } else {
        _err = 'At most $arrayRadarsMax radars';
        return;
      }
      if (!_byHand) _spread();
    });
  }

  Future<void> _facing(String node) async {
    final v = await _askFacing(context, App.I.m.nodeName(node), _in[node] ?? 0);
    if (v == null || !mounted) return;
    setState(() {
      _in[node] = v;
      _byHand = true;
    });
  }

  RadarArray get _array => RadarArray(name: _name.text.trim(), radars: [for (final e in _in.entries) ArrayRadar(e.key, e.value)]);

  void _save() {
    final a = _array;
    final e = arrayError(a);
    if (e != null) {
      setState(() => _err = e);
      return;
    }
    final l = RadarArrays.I.all;
    if (widget.index != null && widget.index! < l.length) {
      l[widget.index!] = a;
    } else {
      l.add(a);
    }
    RadarArrays.I.put(l);
    Navigator.of(context).maybePop();
  }

  void _delete() {
    final l = RadarArrays.I.all;
    if (widget.index == null || widget.index! >= l.length) return;
    l.removeAt(widget.index!);
    RadarArrays.I.put(l);
    // its round view goes too
    Navigator.of(context)
      ..pop()
      ..maybePop();
  }

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final now = m.now;
    // its radars first in the order picked, then every other radar heard
    final nodes = [
      ..._in.keys,
      for (final s in m.sensors.values.toList()..sort((a, b) => m.nodeName(a.node).toLowerCase().compareTo(m.nodeName(b.node).toLowerCase())))
        if (s.radar && !_in.containsKey(s.node)) s.node,
    ];
    final editing = widget.index != null;
    final name = TextField(
      controller: _name,
      maxLength: arrayNameMax,
      inputFormatters: [FilteringTextInputFormatter.allow(RegExp(r'[\x20-\x21\x23-\x5B\x5D-\x7E]'))],
      decoration: const InputDecoration(labelText: 'Name', counterText: ''),
      onChanged: (_) => setState(() => _err = null),
    );
    final even = _in.length < 2
        ? null
        : () => setState(() {
            _spread();
            _byHand = false;
          });
    const how = Text('Tick the radars in the mount. Facing: degrees clockwise from the array\'s front, as the print holds each one.', style: T.meta);
    final err = _err == null ? null : Text(_err!, style: T.meta.copyWith(color: C.red));
    final radars = nodes.isEmpty
        ? const Empty('No radar heard yet', body: 'A radar on the fleet shows here the moment any board hears it.', icon: Ph.broadcast)
        : ListView(
            padding: const EdgeInsets.only(bottom: 8),
            children: [
              Panel(
                margin: const EdgeInsets.fromLTRB(16, 0, 16, 0),
                padding: EdgeInsets.zero,
                child: Column(
                  children: [
                    for (final (i, n) in nodes.indexed) ...[
                      if (i > 0) const Divider(height: 1, indent: 16, endIndent: 16, color: C.silkLine),
                      _RadarPick(
                        node: n,
                        live: m.sensors[n]?.live(now) ?? false,
                        facing: _in[n],
                        onToggle: () => _toggle(n),
                        onFacing: () => _facing(n),
                      ),
                    ],
                  ],
                ),
              ),
            ],
          );
    return ReconPage(
      maxWidth: deskPageW,
      title: editing ? 'Edit array' : 'New array',
      // a car's low, wide screen: its name and its keys in the column, the radars beside it
      body: CarSplit.ofPage(context)
          ? CarSplit(
              side: [
                name,
                CarKeys([('Spread evenly', senseIcon, C.accent, even)]),
                CarKeys([
                  ('Save', Ph.check, C.green, _in.isEmpty ? null : _save),
                  if (editing) ('Delete', Ph.trash, C.red, _delete),
                ]),
                ?err,
                how,
              ],
              child: Padding(padding: const EdgeInsets.only(top: 8), child: radars),
            )
          : Column(
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 4), child: name),
                SectionHead('Its radars and their facing', icon: senseIcon, top: 10, trailing: Btn('Spread evenly', kind: BtnKind.ghost, onTap: even)),
                const Padding(padding: EdgeInsets.fromLTRB(16, 0, 16, 6), child: how),
                Expanded(child: radars),
                if (err != null) Padding(padding: const EdgeInsets.fromLTRB(16, 4, 16, 0), child: err),
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 8, 16, 12),
                  child: Row(
                    children: [
                      if (editing) Btn('Delete', icon: Ph.trash, kind: BtnKind.ghost, color: C.red, onTap: _delete),
                      const Spacer(),
                      Btn('Save', icon: Ph.check, kind: BtnKind.filled, onTap: _in.isEmpty ? null : _save),
                    ],
                  ),
                ),
              ],
            ),
    );
  }
}

/// A radar to pick for the array: ticked in or not, its name and node, its facing (a tap types it).
class _RadarPick extends StatelessWidget {
  const _RadarPick({required this.node, required this.live, required this.facing, required this.onToggle, required this.onFacing});
  final String node;
  final bool live;
  final int? facing;
  final VoidCallback onToggle, onFacing;
  @override
  Widget build(BuildContext context) {
    final on = facing != null;
    final name = App.I.m.nodeName(node);
    return InkWell(
      onTap: onToggle,
      child: Padding(
        padding: const EdgeInsets.fromLTRB(8, 6, 12, 6),
        child: Row(
          children: [
            Checkbox(value: on, onChanged: (_) => onToggle()),
            Expanded(
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(name, style: T.body.copyWith(color: C.text)),
                  Text('${name == node ? '' : '$node · '}${live ? 'heard' : 'not heard now'}', style: T.meta.copyWith(color: live ? C.muted : C.amber)),
                ],
              ),
            ),
            if (on) Btn('${facing!}°', icon: Ph.compass, kind: BtnKind.tonal, onTap: onFacing),
          ],
        ),
      ),
    );
  }
}

/// A radar's facing typed on the phone's number pad: 0 to 359 degrees. Null: cancelled, or out of range.
Future<int?> _askFacing(BuildContext context, String name, int now) async {
  final c = TextEditingController(text: '$now');
  final v = await showDialog<int>(
    context: context,
    builder: (ctx) => AskBox(
      title: Text('$name faces'),
      content: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          TextField(
            controller: c,
            autofocus: true,
            keyboardType: TextInputType.number, // the number pad, never the full keyboard
            inputFormatters: [FilteringTextInputFormatter.digitsOnly, LengthLimitingTextInputFormatter(3)],
            decoration: const InputDecoration(labelText: 'degrees'),
            onSubmitted: (t) => Navigator.of(ctx).pop(int.tryParse(t.trim())),
          ),
          const SizedBox(height: 10),
          const Text('Clockwise from the array\'s front: 0 to 359', style: T.meta),
        ],
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(ctx).pop(), child: const Text('Cancel')),
        TextButton(onPressed: () => Navigator.of(ctx).pop(int.tryParse(c.text.trim())), child: const Text('Set')),
      ],
    ),
  );
  return v != null && v >= 0 && v <= 359 ? v : null;
}
