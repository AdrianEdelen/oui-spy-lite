import 'air_map.dart';
// Putting a node on the map, and aiming a mesh radar, on a page of their own (the user: "map placing
// and pointing needs to be more intuitive, i have no clue how to point them"). PLACE: the map slides
// under a cross that stays in the middle (drag it, tap a spot to bring it under the cross, or WHERE I
// AM), and PLACE HERE puts the node there. A radar goes on to AIM: its cone to scale (its field of
// view out to its presence range, a faint ring each metre, the pink arc it reads heart and breathing
// inside) swings round it to a finger put down or dragged anywhere on the map, the way it faces read
// out as it turns; SAVE keeps where it stands and the way it faces.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../data/desk.dart';
import '../data/mesh_sensors.dart';
import '../data/radar_array.dart';
import '../data/model.dart';
import '../main.dart';
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'map_edit.dart' show preciseFix;
import 'map_layers.dart' show compassOf, isMine, worldOnly;
import 'map_view.dart' show MapCredit, dashTiles, fleetCenter, nodeMarkers;
import 'sense_cone.dart';

/// Opens [PlaceNodePage] for [node]: on AIM with [aim] (a placed radar), at [at] (a fix just taken)
/// in place of where it stands now.
Future<void> placeNode(BuildContext context, String node, {bool aim = false, LatLng? at}) =>
    Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => PlaceNodePage(node: node, aim: aim, at: at)));

class PlaceNodePage extends StatefulWidget {
  const PlaceNodePage({super.key, required this.node, this.aim = false, this.at});
  final String node;
  final bool aim;
  final LatLng? at;
  @override
  State<PlaceNodePage> createState() => _PlaceNodePageState();
}

/// Metres a pixel at [zoom] where [lat] is (the map's 256 pixel tiles).
double metresPerPixel(double lat, double zoom) => 156543.03392 * math.cos(lat * math.pi / 180) / math.pow(2, zoom);

String _m(double m) => m == m.roundToDouble() ? '${m.round()}' : m.toStringAsFixed(1);

class _PlaceNodePageState extends State<PlaceNodePage> {
  final ctl = MapController();
  late LatLng _spot; // where it goes: under the cross while placing, held while aiming
  late double _zoom0;
  late bool _aiming;
  double? _aim; // the way it faces, degrees from true north
  bool _ready = false, _fixing = false;
  Size _box = Size.zero;

  FleetNode? get _n => App.I.m.nodes[widget.node];
  bool get _sensor => _n?.isSensor ?? false;
  MeshSensor? get _s => App.I.m.sensors[widget.node];
  double get _fov => _s?.fov ?? 120;
  double get _range => _s?.range ?? 6;
  double? get _vr => _s == null ? 1.5 : _s!.vitalsRange;

  @override
  void initState() {
    super.initState();
    final n = _n;
    final at = widget.at ?? (n != null && n.hasPos ? LatLng(n.lat!, n.lon!) : null);
    final start = at ?? _near();
    _spot = start ?? const LatLng(20, 0);
    _zoom0 = start == null ? 2 : 19;
    _aim = n?.aim;
    _aiming = widget.aim && _sensor && at != null;
  }

  /// Where the map starts for a node not on it yet: your Recon, else the home node, else the
  /// middle of the mesh.
  static LatLng? _near() {
    final on = App.I.m.nodes.values.where((n) => n.hasPos);
    final n = on.where(isMine).firstOrNull ?? on.where((n) => n.isHome).firstOrNull;
    return n != null ? LatLng(n.lat!, n.lon!) : fleetCenter();
  }

  /// The zoom where the cone reaches four tenths of the map's short side, so its few metres fill it.
  double _aimZoom() {
    final side = math.min(_box.width, _box.height);
    if (side <= 0) return 21;
    final mpp = _range / (side * 0.4);
    return (math.log(156543.03392 * math.cos(_spot.latitude * math.pi / 180) / mpp) / math.ln2).clamp(14.0, 22.0).toDouble();
  }

  void _toAim() {
    setState(() {
      _spot = ctl.camera.center;
      _aiming = true;
    });
    ctl.move(_spot, _aimZoom());
  }

  void _toPlace() {
    setState(() => _aiming = false);
    ctl.move(_spot, math.min(ctl.camera.zoom, 20));
  }

  /// A finger on the map while aiming: the cone faces it, to the degree.
  void _point(Offset local) {
    final o = ctl.camera.latLngToScreenOffset(_spot);
    if ((local - o).distance < 14) return; // on the radar itself: no way to point
    final p = ctl.camera.screenOffsetToLatLng(local);
    final (_, b) = metresTo(_spot.latitude, _spot.longitude, p.latitude, p.longitude);
    setState(() => _aim = b.roundToDouble() % 360);
  }

  void _turn(double by) => setState(() => _aim = ((_aim ?? 0) + by + 360) % 360);

  void _zoomBy(double by) => ctl.move(_spot, (ctl.camera.zoom + by).clamp(14.0, 22.0).toDouble());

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
    final n = _n;
    if (n == null) return;
    final m = App.I.m;
    final at = _aiming ? _spot : ctl.camera.center;
    final a = _aim;
    final put = <String, Object?>{'lat': at.latitude, 'lon': at.longitude, if (_aiming && a != null) 'aim': a};
    n.raw.addAll(put); // on the maps at once; the link keeps it (the board, the mesh)
    m.changed();
    await App.I.link.nodeSet(n.id, put);
    if (!mounted) return;
    m.toast(!_sensor ? '${n.label} placed' : (a == null ? '${n.label} placed, not aimed' : '${n.label} placed, facing ${a.round()}° ${compassOf(a)}'));
    Navigator.of(context).pop();
  }

  @override
  Widget build(BuildContext context) {
    final name = _n?.label ?? widget.node;
    final map = LayoutBuilder(
      builder: (context, box) {
        _box = box.biggest;
        return Stack(
          children: [
            _map(name),
            // aiming: a finger anywhere is the way it faces, the map holding still under it
            if (_aiming)
              Positioned.fill(
                child: GestureDetector(
                  key: const ValueKey('aim-pad'),
                  behavior: HitTestBehavior.opaque,
                  onPanDown: (d) => _point(d.localPosition),
                  onPanUpdate: (d) => _point(d.localPosition),
                ),
              ),
            if (_aiming)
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
    return BarPage(
      title: _aiming ? 'Aim $name' : 'Place $name',
      body: Builder(
        builder: (context) => CarSplit.of(context)
            ? CarSplit(side: _panelParts(name, car: true), child: map)
            : Column(children: [Expanded(child: map), _panel(name)]),
      ),
    );
  }

  Widget _mapBtn(IconData icon, VoidCallback onTap) => DecoratedBox(
    decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.9), borderRadius: BorderRadius.circular(3)),
    child: Btn('', icon: icon, kind: BtnKind.ghost, color: C.text, onTap: onTap),
  );

  Widget _map(String name) => FlutterMap(
    mapController: ctl,
    options: MapOptions(
      cameraConstraint: worldOnly,
      initialCenter: _spot,
      initialZoom: _zoom0,
      maxZoom: 22,
      backgroundColor: const Color(0xFF0A0D12),
      // north stays up, so the way it faces reads as the map does
      interactionOptions: InteractionOptions(flags: _aiming ? InteractiveFlag.none : InteractiveFlag.all & ~InteractiveFlag.rotate),
      onMapReady: () {
        if (_aiming) ctl.move(_spot, _aimZoom());
        setState(() => _ready = true);
      },
      // placing: a tap brings that spot under the cross
      onTap: (_, p) {
        if (!_aiming) ctl.move(p, ctl.camera.zoom);
      },
    ),
    children: [
      dashTiles(), const AircraftLayer(),
      ...placedOthers(except: {widget.node}),
      nodeMarkers(except: widget.node),
      // a radar's cone where it would stand: under the cross while placing, as it faces now
      if (_sensor)
        Builder(
          builder: (context) {
            final at = _aiming ? _spot : MapCamera.of(context).center;
            // not aimed: nothing while placing, a dashed circle of its reach on AIM until a finger points it
            final (cone, lines) = senseConeShapes(at, _aim, _s, live: true, present: _aiming, rings: _aiming, hint: _aiming);
            return Stack(children: [if (cone != null) PolygonLayer(polygons: [cone]), lineLayer(lines)]);
          },
        ),
      if (_aiming) Builder(builder: (context) => MarkerLayer(markers: _aimMarks(MapCamera.of(context)))),
      if (!_aiming) PlaceCross(name: name, color: _sensor ? C.person : C.teal),
      const MapCredit(),
    ],
  );

  /// The radar while aiming, and the handle at the end of its cone: how far it reaches, with the
  /// sign that it turns.
  List<Marker> _aimMarks(MapCamera cam) {
    final a = _aim;
    final out = <Marker>[
      Marker(
        point: _spot,
        width: 18,
        height: 18,
        child: Container(
          decoration: BoxDecoration(color: C.person, shape: BoxShape.circle, border: Border.all(color: C.bg, width: 3)),
        ),
      ),
    ];
    if (a != null) {
      // just past the arc's middle, clear of its line
      final (la, lo) = metresFrom(_spot.latitude, _spot.longitude, a, _range + 22 * metresPerPixel(_spot.latitude, cam.zoom));
      out.add(
        Marker(
          point: LatLng(la, lo),
          width: 84,
          height: 30,
          child: Center(
            child: Container(
              padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
              decoration: BoxDecoration(
                color: C.bg.withValues(alpha: 0.92),
                borderRadius: BorderRadius.circular(3),
                border: Border.all(color: C.person, width: 1.5),
              ),
              child: Row(
                mainAxisSize: MainAxisSize.min,
                children: [
                  const Icon(Ph.arrowsClockwise, size: 14, color: C.person),
                  const SizedBox(width: 5),
                  Text('${_m(_range)} m', style: T.code.copyWith(color: C.person, fontWeight: FontWeight.w700)),
                ],
              ),
            ),
          ),
        ),
      );
    }
    return out;
  }

  Widget _panel(String name) => Material(
    color: C.bg,
    child: SafeArea(
      top: false,
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
        child: Column(mainAxisSize: MainAxisSize.min, crossAxisAlignment: CrossAxisAlignment.stretch, children: _panelParts(name)),
      ),
    ),
  );

  /// The step, what to do, and its keys: under the map, or beside it on a [car]'s low, wide screen.
  List<Widget> _panelParts(String name, {bool car = false}) {
    final a = _aim, vr = _vr, c = _sensor ? C.person : C.teal;
    final step = !_sensor ? 'PLACE' : (_aiming ? 'STEP 2 OF 2  ·  AIM' : 'STEP 1 OF 2  ·  PLACE');
    final say = _aiming
        ? "Put a finger on the map and drag: the cone swings round to it. Point it the way the radar's face looks. "
              'It sees ${_fov.round()}° across, out to ${_m(_range)} m (the outer arc)'
              '${vr != null && vr < _range ? '; heart and breathing inside ${_m(vr)} m (the pink arc)' : ''}. A faint ring each metre.'
        : 'Drag the map until the cross is where $name stands, or tap the spot. Zoom in close: the closer, the more exact.';
    final turn = [
      Btn('', icon: Ph.arrowCounterClockwise, kind: BtnKind.ghost, color: C.text, expand: car, onTap: () => _turn(-5)),
      Btn('', icon: Ph.arrowClockwise, kind: BtnKind.ghost, color: C.text, expand: car, onTap: () => _turn(5)),
    ];
    final facing = Text(
      a == null ? 'NOT AIMED YET' : 'FACING ${a.round()}°  ${compassOf(a).toUpperCase()}',
      style: T.h2.copyWith(color: a == null ? C.silk : C.person),
    );
    final keys = _aiming
        ? [
            Btn('Move it', icon: Ph.arrowsOutCardinal, kind: BtnKind.ghost, color: C.text, expand: true, onTap: _toPlace),
            Btn('Save', icon: Ph.check, kind: BtnKind.filled, color: C.person, expand: true, onTap: _save),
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
            Btn('Place here', icon: Ph.mapPin, kind: BtnKind.filled, color: c, expand: true, onTap: !_ready ? null : (_sensor ? _toAim : _save)),
          ];
    Widget pair(List<Widget> two) => Row(children: [Expanded(child: two.first), const SizedBox(width: 8), Expanded(child: two.last)]);
    if (car) return [carStep(step, c), if (_aiming) ...[facing, pair(turn)], ...keys.reversed, Text(say, style: T.body)];
    return [
      Text(step, style: T.label.copyWith(color: c)),
      const SizedBox(height: 6),
      Text(say, style: T.body),
      if (_aiming) ...[
        const SizedBox(height: 10),
        Row(children: [Expanded(child: facing), turn.first, const SizedBox(width: 6), turn.last]),
      ],
      const SizedBox(height: 10),
      pair(keys),
    ];
  }
}

/// A node's place and aim on the map, for [arrayPlace]; null while it is not placed.
(double, double, double?)? nodeAt(String id) {
  final n = App.I.m.nodes[id];
  return n != null && n.hasPos ? (n.lat!, n.lon!, n.aim) : null;
}

/// What is placed already, so a new one goes in beside it (the user: "we also need to be able to see
/// where we placed others"): every other placed radar's cone as it faces, and each placed array's name
/// over its spot. [except]: the radars being placed; [exceptArray]: the array being placed.
List<Widget> placedOthers({Set<String> except = const {}, String? exceptArray}) {
  final m = App.I.m, now = m.now;
  final cones = <Polygon>[];
  final lines = <Polyline>[];
  for (final n in m.nodes.values) {
    if (!(n.isSensor || m.sensors.containsKey(n.id)) || !n.hasPos || except.contains(n.id)) continue;
    final s = m.sensors[n.id];
    final (cone, arcs) = senseConeShapes(LatLng(n.lat!, n.lon!), n.aim, s, live: s?.live(now) ?? false);
    if (cone != null) cones.add(cone);
    lines.addAll(arcs);
  }
  final tags = <Marker>[
    for (final a in RadarArrays.I.all)
      if (a.name != exceptArray)
        if (arrayPlace(a, nodeAt) case final p?)
          Marker(
            point: LatLng(p.lat, p.lon),
            width: 200,
            height: 52,
            alignment: Alignment.topCenter,
            child: Align(
              alignment: Alignment.topCenter,
              child: Container(
                padding: const EdgeInsets.symmetric(horizontal: 7, vertical: 2),
                decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.9), borderRadius: BorderRadius.circular(3), border: Border.all(color: C.person)),
                child: Text(a.name, style: T.code.copyWith(color: C.person, fontWeight: FontWeight.w700)),
              ),
            ),
          ),
  ];
  return [
    if (cones.isNotEmpty) PolygonLayer(polygons: cones),
    if (lines.isNotEmpty) lineLayer(lines),
    if (tags.isNotEmpty) IgnorePointer(child: MarkerLayer(markers: tags)),
  ];
}

/// The cross in the middle of the map while placing: where the node goes, its name over it and
/// the spot's coordinates under it.
class PlaceCross extends StatelessWidget {
  const PlaceCross({super.key, required this.name, required this.color});
  final String name;
  final Color color;
  @override
  Widget build(BuildContext context) {
    final c = MapCamera.of(context).center;
    Widget box(Widget child, Color edge) => Container(
      padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 3),
      decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.9), borderRadius: BorderRadius.circular(3), border: Border.all(color: edge)),
      child: child,
    );
    return IgnorePointer(
      child: Center(
        child: SizedBox(
          width: 300,
          height: 150,
          child: Stack(
            alignment: Alignment.center,
            children: [
              CustomPaint(size: const Size(60, 60), painter: _CrossPainter(color)),
              Align(alignment: Alignment.topCenter, child: box(Text(name, style: T.row.copyWith(fontSize: 13.5)), color)),
              Align(
                alignment: Alignment.bottomCenter,
                child: box(Text('${c.latitude.toStringAsFixed(6)}, ${c.longitude.toStringAsFixed(6)}', style: T.code.copyWith(color: C.text)), C.silkLine),
              ),
            ],
          ),
        ),
      ),
    );
  }
}

class _CrossPainter extends CustomPainter {
  const _CrossPainter(this.color);
  final Color color;
  @override
  void paint(Canvas canvas, Size s) {
    final o = s.center(Offset.zero);
    void draw(Paint p) {
      canvas.drawCircle(o, 11, p);
      for (final d in const [Offset(1, 0), Offset(-1, 0), Offset(0, 1), Offset(0, -1)]) {
        canvas.drawLine(o + d * 16, o + d * 28, p);
      }
    }

    // a dark edge under the line, so it shows on any map
    draw(
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 5
        ..strokeCap = StrokeCap.round
        ..color = C.bg.withValues(alpha: 0.85),
    );
    draw(
      Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2.2
        ..strokeCap = StrokeCap.round
        ..color = color,
    );
    canvas.drawCircle(o, 3.5, Paint()..color = C.bg);
    canvas.drawCircle(o, 2.2, Paint()..color = color);
  }

  @override
  bool shouldRepaint(_CrossPainter o) => o.color != color;
}
