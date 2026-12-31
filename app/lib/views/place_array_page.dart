import 'air_map.dart';
// Putting a radar array on the map in one go (the user: "need a way to place an array on the map, so we
// can have a place array with 3 120 degree sections and then put which 3 sensors that are in our mesh
// list we can assign there"). Three steps on one page:
//   RADARS: its name, and which radar of the mesh list sits in each section of the mount (three, 120
//           degrees apart; an array kept with other facings keeps its own).
//   PLACE:  the map slides under a cross, as for one radar (place_node_page.dart).
//   AIM:    a finger on the map turns the mount's front; every section's cone swings with it.
// SAVE keeps the array (radar_array.dart, sent to a linked Recon as ever) and puts each of its radars on
// that spot facing the front plus its section ([arrayAims]): the same place and aim a radar placed on its
// own keeps, so the fleet, every app and the map have it, and nobody aims three radars by hand. The map
// then draws the array as one: its cones round the spot, its people merged ([arrayNow]).
//
// Radars and arrays placed already show the whole way ([placedOthers]), so a new one goes in beside them.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../data/desk.dart';
import '../data/mesh_sensors.dart';
import '../data/radar_array.dart';
import '../main.dart';
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'map_edit.dart' show preciseFix;
import 'map_layers.dart' show compassOf, worldOnly;
import 'map_view.dart' show MapCredit, dashTiles, nodeMarkers;
import 'place_node_page.dart' show PlaceCross, metresPerPixel, nodeAt, placedOthers;
import 'sense_cone.dart';

/// Opens [PlaceArrayPage]: for the array kept at [index], else a new one.
Future<void> placeArray(BuildContext context, {int? index}) =>
    Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => PlaceArrayPage(index: index)));

/// The sections of a new array: three, 120 degrees apart, the first facing its front.
const arraySections = [0, 120, 240];

class PlaceArrayPage extends StatefulWidget {
  const PlaceArrayPage({super.key, this.index});
  final int? index;
  @override
  State<PlaceArrayPage> createState() => _PlaceArrayPageState();
}

enum _Step { radars, place, aim }

class _PlaceArrayPageState extends State<PlaceArrayPage> {
  final ctl = MapController();
  late final TextEditingController _name;
  late final List<int> _facing; // each section's facing in the mount
  late final List<String?> _pick; // the radar in each section
  _Step _step = _Step.radars;
  LatLng? _spot; // where it stands: set by PLACE HERE
  double? _front; // the way its front faces, degrees from true north
  bool _ready = false, _fixing = false;
  Size _box = Size.zero;
  String? _err;

  RadarArray? get _kept {
    final l = RadarArrays.I.all, i = widget.index;
    return i != null && i < l.length ? l[i] : null;
  }

  @override
  void initState() {
    super.initState();
    final a = _kept;
    final n = RadarArrays.I.all.length;
    _name = TextEditingController(text: a?.name ?? 'Array ${n + 1}');
    _facing = a == null ? [...arraySections] : [for (final r in a.radars) r.facing];
    _pick = a == null ? List<String?>.filled(arraySections.length, null) : [for (final r in a.radars) r.node];
    final p = a == null ? null : arrayPlace(a, nodeAt);
    if (p != null) {
      _spot = LatLng(p.lat, p.lon);
      _front = p.front;
    }
  }

  @override
  void dispose() {
    _name.dispose();
    super.dispose();
  }

  RadarArray get _array => RadarArray(
    name: _name.text.trim(),
    radars: [for (final (i, n) in _pick.indexed) if (n != null) ArrayRadar(n, _facing[i])],
  );

  /// The radars to pick from: every radar the mesh has heard or the fleet knows, by name.
  List<String> _radars() {
    final m = App.I.m;
    final ids = {
      for (final s in m.sensors.values) if (s.radar) s.node,
      for (final n in m.nodes.values) if (n.isSensor) n.id,
    }.toList()..sort((a, b) => m.nodeName(a).toLowerCase().compareTo(m.nodeName(b).toLowerCase()));
    return ids;
  }

  String? _radarsError() {
    if (_pick.any((p) => p == null)) return 'Pick a radar for each section';
    final e = arrayError(_array);
    if (e != null) return e;
    if (_kept == null && RadarArrays.I.all.length >= arrayMax) return 'At most $arrayMax arrays: take one away first';
    return null;
  }

  void _toPlace() {
    final e = _radarsError();
    if (e != null) {
      setState(() => _err = e);
      return;
    }
    setState(() {
      _err = null;
      _step = _Step.place;
      _ready = false;
    });
  }

  LatLng _startAt() {
    if (_spot != null) return _spot!;
    // a radar of it placed already, else where the place page starts for a node
    for (final n in _pick) {
      final p = n == null ? null : nodeAt(n);
      if (p != null) return LatLng(p.$1, p.$2);
    }
    final on = App.I.m.nodes.values.where((n) => n.hasPos);
    final n = on.where((n) => n.isHome).firstOrNull ?? on.firstOrNull;
    return n != null ? LatLng(n.lat!, n.lon!) : const LatLng(20, 0);
  }

  double get _range {
    var r = 0.0;
    for (final n in _pick) {
      r = math.max(r, (n == null ? null : App.I.m.sensors[n]?.range) ?? 6);
    }
    return r > 0 ? r : 6;
  }

  /// The zoom where the cones reach a third of the map's short side, FRONT clear of its edge.
  double _aimZoom(LatLng at) {
    final side = math.min(_box.width, _box.height);
    if (side <= 0) return 21;
    final mpp = _range / (side * 0.32);
    return (math.log(156543.03392 * math.cos(at.latitude * math.pi / 180) / mpp) / math.ln2).clamp(14.0, 22.0).toDouble();
  }

  void _toAim() {
    final at = ctl.camera.center;
    setState(() {
      _spot = at;
      _step = _Step.aim;
      _front ??= 0;
    });
    ctl.move(at, _aimZoom(at));
  }

  void _point(Offset local) {
    final at = _spot;
    if (at == null) return;
    final o = ctl.camera.latLngToScreenOffset(at);
    if ((local - o).distance < 14) return;
    final p = ctl.camera.screenOffsetToLatLng(local);
    final (_, b) = metresTo(at.latitude, at.longitude, p.latitude, p.longitude);
    setState(() => _front = b.roundToDouble() % 360);
  }

  void _turn(double by) => setState(() => _front = ((_front ?? 0) + by + 360) % 360);

  void _zoomBy(double by) => ctl.move(ctl.camera.center, (ctl.camera.zoom + by).clamp(14.0, 22.0).toDouble());

  Future<void> _whereIAm() async {
    final m = App.I.m;
    setState(() => _fixing = true);
    m.toast(deskBuild ? 'finding where $thisMachine is' : 'getting a precise GPS fix, hold still');
    final f = await preciseFix();
    if (!mounted) return;
    setState(() => _fixing = false);
    if (f == null) {
      m.toast("$theMachine can't tell where it is (location off or not allowed)");
      return;
    }
    final (lat, lon, acc) = f;
    ctl.move(LatLng(lat, lon), math.max(ctl.camera.zoom, 19));
    m.toast('within ${acc.toStringAsFixed(acc < 10 ? 1 : 0)} m${acc > 15 ? ', rough: drag the map to the exact spot' : ''}');
  }

  Future<void> _save() async {
    final at = _spot, front = _front;
    if (at == null || front == null) return;
    final a = _array;
    final l = RadarArrays.I.all;
    final i = widget.index;
    if (i != null && i < l.length) {
      l[i] = a;
    } else {
      l.add(a);
    }
    RadarArrays.I.put(l);
    final m = App.I.m;
    final puts = {
      for (final MapEntry(key: node, value: aim) in arrayAims(a, front).entries) node: <String, Object?>{'lat': at.latitude, 'lon': at.longitude, 'aim': aim},
    };
    for (final e in puts.entries) {
      m.nodes[e.key]?.raw.addAll(e.value); // on the maps at once; the link keeps it (the board, the mesh)
    }
    m.changed();
    await Future.wait([for (final e in puts.entries) App.I.link.nodeSet(e.key, e.value)]);
    if (!mounted) return;
    m.toast('${a.name} placed, front facing ${front.round()}° ${compassOf(front)}');
    Navigator.of(context).pop();
  }

  @override
  Widget build(BuildContext context) {
    final name = _name.text.trim().isEmpty ? 'Array' : _name.text.trim();
    // back steps back a step; from RADARS it leaves
    return PopScope(
      canPop: _step == _Step.radars,
      onPopInvokedWithResult: (did, _) {
        if (did) return;
        setState(() {
          _step = _step == _Step.aim ? _Step.place : _Step.radars;
          _ready = false;
        });
      },
      child: BarPage(
        title: switch (_step) {
          _Step.radars => 'Place an array',
          _Step.place => 'Place $name',
          _Step.aim => 'Aim $name',
        },
        body: Builder(builder: (context) => _step == _Step.radars ? _radarsStep(CarSplit.of(context)) : _mapStep(name, CarSplit.of(context))),
      ),
    );
  }

  // ------------------------------------------------------------ RADARS

  Widget _radarsStep(bool car) {
    final m = App.I.m, now = m.now;
    final all = _radars();
    final step = Text('STEP 1 OF 3  ·  RADARS', style: T.label.copyWith(color: C.person));
    final name = TextField(
      key: const ValueKey('array-name'),
      controller: _name,
      maxLength: arrayNameMax,
      inputFormatters: [FilteringTextInputFormatter.allow(RegExp(r'[\x20-\x21\x23-\x5B\x5D-\x7E]'))],
      decoration: const InputDecoration(labelText: 'Name', counterText: ''),
      onChanged: (_) => setState(() => _err = null),
    );
    final say = Text(
      'Which radar sits in each section of the mount. Section 1 faces the mount\'s front; '
      'the others ${_facing.length == 3 ? '120° apart, ' : ''}clockwise from it.',
      style: T.meta,
    );
    final sections = all.isEmpty
        ? const Empty('No radar heard yet', body: 'A radar on the fleet shows here the moment any board hears it.', icon: Ph.broadcast)
        : ListView(
            padding: EdgeInsets.fromLTRB(car ? 8 : 16, car ? 8 : 0, car ? 8 : 16, 8),
            children: [
              for (final (i, f) in _facing.indexed) _section(i, f, all, now),
            ],
          );
    final err = _err == null ? null : Text(_err!, style: T.meta.copyWith(color: C.red));
    final next = Btn('Next: place it', icon: Ph.mapPin, kind: BtnKind.filled, color: C.person, expand: true, onTap: _toPlace);
    if (car) return CarSplit(side: [carStep('STEP 1 OF 3  ·  RADARS', C.person), name, next, ?err, say], child: sections);
    return SafeArea(
      top: false,
      child: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Padding(padding: const EdgeInsets.fromLTRB(16, 10, 16, 4), child: step),
          Padding(padding: const EdgeInsets.fromLTRB(16, 0, 16, 4), child: name),
          Padding(padding: const EdgeInsets.fromLTRB(16, 4, 16, 6), child: say),
          Expanded(child: sections),
          if (err != null) Padding(padding: const EdgeInsets.fromLTRB(16, 4, 16, 0), child: err),
          Padding(padding: const EdgeInsets.fromLTRB(16, 8, 16, 12), child: next),
        ],
      ),
    );
  }

  Widget _section(int i, int facing, List<String> all, double now) {
    final m = App.I.m;
    final taken = {for (final (j, p) in _pick.indexed) if (j != i && p != null) p};
    return Panel(
      margin: const EdgeInsets.only(bottom: 8),
      padding: const EdgeInsets.fromLTRB(12, 8, 12, 8),
      child: Row(
        children: [
          SizedBox(
            width: CarSplit.of(context) ? 108 : 92,
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Text('SECTION ${i + 1}', style: T.label.copyWith(color: C.person)),
                Text(facing == 0 ? 'the front' : '$facing° round', style: T.meta),
              ],
            ),
          ),
          Expanded(
            child: DropdownButton<String>(
              key: ValueKey('section-$i'),
              isExpanded: true,
              value: _pick[i],
              hint: const Text('Pick a radar', style: T.body),
              underline: const SizedBox.shrink(),
              items: [
                for (final n in all)
                  if (!taken.contains(n))
                    DropdownMenuItem(
                      value: n,
                      child: Text(
                        '${m.nodeName(n)}${(m.sensors[n]?.live(now) ?? false) ? '' : '  (not heard now)'}',
                        style: T.body.copyWith(color: C.text),
                      ),
                    ),
              ],
              onChanged: (v) => setState(() {
                _pick[i] = v;
                _err = null;
              }),
            ),
          ),
        ],
      ),
    );
  }

  // ------------------------------------------------------------ PLACE and AIM

  Widget _mapStep(String name, bool car) {
    final aiming = _step == _Step.aim;
    final start = _startAt();
    final map = LayoutBuilder(
      builder: (context, box) {
        _box = box.biggest;
        return Stack(
          children: [
            FlutterMap(
              key: ValueKey(_step),
              mapController: ctl,
              options: MapOptions(
                cameraConstraint: worldOnly,
                initialCenter: aiming ? _spot! : start,
                initialZoom: aiming ? 20 : 20.5,
                maxZoom: 22,
                backgroundColor: const Color(0xFF0A0D12),
                interactionOptions: InteractionOptions(flags: aiming ? InteractiveFlag.none : InteractiveFlag.all & ~InteractiveFlag.rotate),
                onMapReady: () {
                  if (aiming) ctl.move(_spot!, _aimZoom(_spot!));
                  setState(() => _ready = true);
                },
                onTap: (_, p) {
                  if (!aiming) ctl.move(p, ctl.camera.zoom);
                },
              ),
              children: [
                dashTiles(), const AircraftLayer(),
                ...placedOthers(except: {for (final n in _pick) ?n}, exceptArray: _kept?.name),
                nodeMarkers(),
                // its cones round where it would stand: under the cross while placing, as it faces
                Builder(builder: (context) => _cones(aiming ? _spot! : MapCamera.of(context).center, aiming)),
                if (aiming) Builder(builder: (context) => MarkerLayer(markers: _aimMarks(MapCamera.of(context)))),
                if (!aiming) PlaceCross(name: name, color: C.person),
                const MapCredit(),
              ],
            ),
            if (aiming)
              Positioned.fill(
                child: GestureDetector(
                  key: const ValueKey('array-aim-pad'),
                  behavior: HitTestBehavior.opaque,
                  onPanDown: (d) => _point(d.localPosition),
                  onPanUpdate: (d) => _point(d.localPosition),
                ),
              ),
            if (aiming)
              Positioned(
                right: 10,
                top: 10,
                child: Column(
                  children: [
                    _mapBtn(Ph.plus, () => _zoomBy(1)),
                    const SizedBox(height: 8),
                    _mapBtn(Ph.minus, () => _zoomBy(-1)),
                  ],
                ),
              ),
          ],
        );
      },
    );
    return car ? CarSplit(side: _panelParts(car: true), child: map) : Column(children: [Expanded(child: map), _panel()]);
  }

  Widget _mapBtn(IconData icon, VoidCallback onTap) => DecoratedBox(
    decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.9), borderRadius: BorderRadius.circular(3)),
    child: Btn('', icon: icon, kind: BtnKind.ghost, color: C.text, onTap: onTap),
  );

  /// Each section's cone round [at], facing the front plus its facing; while placing (the front not
  /// turned yet) as it last faced, else its whole reach dashed.
  Widget _cones(LatLng at, bool aiming) {
    final m = App.I.m;
    final cones = <Polygon>[];
    final lines = <Polyline>[];
    for (final (i, n) in _pick.indexed) {
      final aim = _front == null ? null : (_front! + _facing[i]) % 360;
      final (cone, arcs) = senseConeShapes(at, aim, n == null ? null : m.sensors[n], live: true, present: aiming, hint: i == 0);
      if (cone != null) cones.add(cone);
      lines.addAll(arcs);
    }
    return Stack(children: [PolygonLayer(polygons: cones), lineLayer(lines)]);
  }

  /// The mount at its spot, FRONT at the end of the way it faces, and each section's radar named in
  /// its cone.
  List<Marker> _aimMarks(MapCamera cam) {
    final at = _spot!, front = _front ?? 0;
    final m = App.I.m;
    final out = <Marker>[
      Marker(
        point: at,
        width: 18,
        height: 18,
        child: Container(decoration: BoxDecoration(color: C.person, shape: BoxShape.circle, border: Border.all(color: C.bg, width: 3))),
      ),
    ];
    Marker tag(double deg, double metres, String text, {bool strong = false}) {
      final (la, lo) = metresFrom(at.latitude, at.longitude, deg, metres);
      return Marker(
        point: LatLng(la, lo),
        width: 150,
        height: 28,
        child: Center(
          child: Container(
            padding: const EdgeInsets.symmetric(horizontal: 7, vertical: 3),
            decoration: BoxDecoration(
              color: C.bg.withValues(alpha: 0.92),
              borderRadius: BorderRadius.circular(3),
              border: Border.all(color: C.person, width: strong ? 1.5 : 1),
            ),
            child: Text(text, style: T.code.copyWith(color: C.person, fontWeight: strong ? FontWeight.w700 : FontWeight.w400)),
          ),
        ),
      );
    }

    final px = metresPerPixel(at.latitude, cam.zoom);
    out.add(tag(front, _range + 22 * px, 'FRONT', strong: true));
    for (final (i, n) in _pick.indexed) {
      if (n == null) continue;
      out.add(tag(front + _facing[i], _range * 0.55, m.nodeName(n)));
    }
    return out;
  }

  Widget _panel() => Material(
    color: C.bg,
    child: SafeArea(
      top: false,
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
        child: Column(mainAxisSize: MainAxisSize.min, crossAxisAlignment: CrossAxisAlignment.stretch, children: _panelParts()),
      ),
    ),
  );

  /// The step, what to do, and its keys: under the map, or beside it on a [car]'s low, wide screen.
  List<Widget> _panelParts({bool car = false}) {
    final aiming = _step == _Step.aim;
    final f = _front;
    final say = aiming
        ? 'Put a finger on the map and drag: the mount\'s front swings round to it, every section with it. '
              'Point FRONT the way section 1\'s radar looks.'
        : 'Drag the map until the cross is where the mount stands, or tap the spot. Zoom in close: the closer, the more exact.';
    final words = aiming ? 'STEP 3 OF 3  ·  AIM' : 'STEP 2 OF 3  ·  PLACE';
    final step = Text(words, style: T.label.copyWith(color: C.person));
    final turn = [
      Btn('', icon: Ph.arrowCounterClockwise, kind: BtnKind.ghost, color: C.text, expand: car, onTap: () => _turn(-5)),
      Btn('', icon: Ph.arrowClockwise, kind: BtnKind.ghost, color: C.text, expand: car, onTap: () => _turn(5)),
    ];
    final facing = Text(
      f == null ? 'NOT AIMED YET' : 'FRONT ${f.round()}°  ${compassOf(f).toUpperCase()}',
      style: T.h2.copyWith(color: C.person),
    );
    final keys = aiming
        ? [
            Btn('Move it', icon: Ph.arrowsOutCardinal, kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => setState(() {
              _step = _Step.place;
              _ready = false;
            })),
            Btn('Save', icon: Ph.check, kind: BtnKind.filled, color: C.person, expand: true, onTap: f == null ? null : _save),
          ]
        : [
            Btn(
              deskBuild ? 'Where this $deskName is' : 'Where I am',
              icon: Ph.gpsFix,
              kind: BtnKind.ghost,
              color: C.me,
              expand: true,
              onTap: _fixing ? null : _whereIAm,
            ),
            Btn('Place here', icon: Ph.mapPin, kind: BtnKind.filled, color: C.person, expand: true, onTap: !_ready ? null : _toAim),
          ];
    Widget pair(List<Widget> two) => Row(children: [Expanded(child: two.first), const SizedBox(width: 8), Expanded(child: two.last)]);
    if (car) return [carStep(words, C.person), if (aiming) ...[facing, pair(turn)], ...keys.reversed, Text(say, style: T.body)];
    return [
      step,
      const SizedBox(height: 6),
      Text(say, style: T.body),
      if (aiming) ...[
        const SizedBox(height: 10),
        Row(children: [Expanded(child: facing), turn.first, const SizedBox(width: 6), turn.last]),
      ],
      const SizedBox(height: 10),
      pair(keys),
    ];
  }
}
