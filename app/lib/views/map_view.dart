import 'car_view.dart' show CarAlert;
import 'adsb_module.dart';
import 'air_map.dart';
// MAP: nodes, mesh links, triangulated targets, drones with their tracks and pilots, and
// the dashboard's marks, over the dashboard's tiles (cached on the phone for offline use).
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/foundation.dart' show listEquals;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../data/car_screen.dart' show CarScreen;
import '../data/recon_gps.dart';
import '../data/blue_modes.dart' show Board;
import '../data/desk.dart' show deskBuild, machineName, theMachine, thisMachine;
import '../data/det_kinds.dart' show isSensed;
import '../data/follow.dart' show FollowLog;
import '../data/fpv.dart';
import '../data/net_finder.dart';
import '../data/mesh_sensors.dart' show senseNodeOf, senseSpot;
import '../data/saved_maps.dart';
import '../data/geofence.dart';
import '../data/model.dart';
import '../data/odid.dart' show dsPing;
import '../data/tiles.dart';
import '../data/tiles_again.dart';
import '../main.dart';
import '../icons.dart' show artFor, artWide;
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'common.dart';
import 'heard_here.dart';
import 'drones_view.dart';
import 'map_edit.dart';
import 'live_drones.dart';
import 'export_sheet.dart';
import 'follow_view.dart' show followOnMap;
import 'map_maker_view.dart' show openMapMaker;
import 'drive_cam.dart';
import 'map_glide.dart';
import 'you_feed.dart';
import 'map_layers.dart';
import 'freedriver_view.dart' show FreedriverCar, netMapText, netPin, netRing, openFreedriver, showOpenNet;
import '../data/radar_array.dart';
import 'place_node_page.dart';
import 'ruler.dart';
import 'sense_cone.dart';
import '../data/share_out.dart' show shareFile;
import 'wardrive_view.dart' show WdNames, exportWigle, wdCountText, wdDeviceAt, wardriveDeviceSheet;
import 'wd_flag.dart';
import 'shown.dart';
import 'wd_map_layer.dart';
import '../data/rid_lookup.dart';
import '../data/wardrive.dart';
import '../data/watch.dart' show Watch;

/// The base layer, and its labels on top when it has them (tiles.dart mapLayers).
TileLayer _tiles(String id, {bool over = false, bool? online}) {
  final a = App.I;
  final l = layerById(id);
  return TileLayer(
    tileProvider: DashboardTileProvider(
      base: a.s.tilesFromDash ? a.dash.base : '',
      authHeaders: a.dash.authHeaders,
      layer: l.id,
      online: online ?? a.s.tilesOnline,
      again: CarScreen.I.on ? TilesAgain.I : null,
    ),
    maxNativeZoom: l.maxZoom,
    maxZoom: 22,
    keepBuffer: over ? 1 : 3,
    // a community server that forbids prefetching (OpenStreetMap, OpenTopoMap) is asked only
    // for the tiles on screen, not the ring round them
    panBuffer: l.bulk ? 1 : 0,
    errorImage: null,
    // (one put right in its place does not fade in from nothing again; not 1.0: flutter_map 8.3 then never
    // shows a tile that had failed at first)
    tileDisplay: CarScreen.I.on ? const TileDisplay.fadeIn(reloadStartOpacity: 0.99) : const TileDisplay.fadeIn(),
    tileBuilder: (context, w, tile) => w,
    tileUpdateTransformer: CarScreen.I.on ? _unhurried : null,
    errorTileCallback: CarScreen.I.on ? (t, _, _) => TilesAgain.I.failed(t) : null,
  );
}

/// Which tiles a car's map needs, gone over a few times a second: driving it moves and turns at every picture,
/// and a tile is wanted every few seconds. (Each map its own wait: the library's throttle shares one.)
final TileUpdateTransformer _unhurried = StreamTransformer.fromBind((events) {
  late final StreamController<TileUpdateEvent> out;
  StreamSubscription<TileUpdateEvent>? from;
  Timer? wait;
  TileUpdateEvent? last;
  void send(TileUpdateEvent e) {
    out.add(e);
    wait = Timer(const Duration(milliseconds: 150), () {
      wait = null;
      final l = last;
      last = null;
      if (l != null) send(l);
    });
  }

  out = StreamController(
    sync: true,
    onListen: () => from = events.listen((e) {
      if (e.wasTriggeredByTap()) return;
      wait == null ? send(e) : last = e;
    }, onError: out.addError, onDone: out.close),
    onCancel: () {
      wait?.cancel();
      return from?.cancel();
    },
  );
  return out.stream;
});

Widget dashTiles() {
  final a = App.I;
  final l = layerById(a.s.tileLayer);
  // the same layers while what makes them reads the same: a map builds its tiles again with
  // itself (the MAP tab with every few sightings on a busy mesh), and the very same ones are
  // then left as they are, not gone over again
  final h = a.dash.authHeaders;
  final same = (l, CarScreen.I.on, a.s.tilesFromDash ? a.dash.base : '', a.s.tilesOnline, [for (final e in h.entries) '${e.key}: ${e.value}'].join('\n'));
  final k = _tilesKept;
  if (k != null && k.$1 == same) return k.$2;
  final w = l.labels == null ? _tiles(l.id) : Stack(children: [_tiles(l.id), _tiles(l.labels!, over: true)]);
  _tilesKept = (same, w);
  return w;
}

(Object, Widget)? _tilesKept;

/// One layer's tiles whatever the app's maps wear, and online whatever they are set to: what the map
/// maker shows, which is what it will save (map_maker_view.dart).
Widget layerTiles(MapLayer l) =>
    l.labels == null ? _tiles(l.id, online: true) : Stack(children: [_tiles(l.id, online: true), _tiles(l.labels!, over: true, online: true)]);

/// The map's credit, bottom right on every map: the tile providers' own words, and
/// "Powered by Esri" on Esri's layers. Esri, OpenStreetMap and OpenTopoMap all ask for it on
/// the map, where it can be read and not under anything; what doesn't fit the line is a
/// tap away (MapCredit.sheet). A map keeps its own buttons [height] clear of the bottom.
class MapCredit extends StatelessWidget {
  const MapCredit({super.key, this.bottom = 0, this.layer});

  static const height = 15.0;

  /// Room left under it: a full-screen map's system inset (not a SafeArea: a small map in
  /// the middle of a page would be pushed up by the screen's inset too).
  final double bottom;

  /// The layer its map shows, when that is not the app's picked one.
  final MapLayer? layer;

  // It follows the settings, not its map: a map built with the same const MapCredit would
  // otherwise keep the last layer's credit after a new layer is picked.
  @override
  Widget build(BuildContext context) => ListenableBuilder(listenable: Listenable.merge([App.I.s, SavedMaps.I]), builder: (context, _) => _line(context));

  Widget _line(BuildContext context) {
    final l = layer ?? layerById(App.I.s.tileLayer);
    final credit = creditLine(l);
    const st = TextStyle(fontFamily: sans, color: C.soft, fontSize: 10, height: 1.2);
    return Padding(
      padding: EdgeInsets.only(bottom: bottom),
      child: Align(
        alignment: Alignment.bottomRight,
        child: GestureDetector(
          behavior: HitTestBehavior.opaque,
          onTap: () => sheet(context, l),
          child: Container(
            height: height,
            padding: const EdgeInsets.symmetric(horizontal: 5),
            color: C.bg.withValues(alpha: 0.75),
            child: CarScreen.I.on
                // a car's screen: all of it, smaller on a small map
                ? FittedBox(
                    fit: BoxFit.scaleDown,
                    child: Text.rich(
                      TextSpan(
                        text: credit,
                        children: [if (shownLayers(l).any((x) => x.esri)) TextSpan(text: '${credit.isEmpty ? '' : '  |  '}Powered by Esri', style: const TextStyle(color: C.text))],
                      ),
                      maxLines: 1,
                      softWrap: false,
                      style: st,
                    ),
                  )
                : Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      Flexible(child: Text(credit, maxLines: 1, overflow: TextOverflow.ellipsis, style: st)),
                      if (shownLayers(l).any((x) => x.esri)) Text('${credit.isEmpty ? '' : '  |  '}Powered by Esri', style: st.copyWith(color: C.text)),
                    ],
                  ),
          ),
        ),
      ),
    );
  }

  /// All of it: every provider's credit in full and where their terms are (copied, as the
  /// app opens no browser).
  static Future<void> sheet(BuildContext context, MapLayer l) => showSheet<void>(
    context: context,
    builder: (c) => SafeArea(
      child: ListView(
        shrinkWrap: true,
        children: [
          SectionHead('Map data: ${l.name}'),
          Padding(
            padding: const EdgeInsets.fromLTRB(18, 0, 16, 6),
            child: Column(
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                if (shownLayers(l).any((x) => x.esri)) Text('Powered by Esri', style: T.row),
                for (final s in {for (final x in creditedLayers(l)) if (x.credit.isNotEmpty) x.credit}) ...[
                  const SizedBox(height: 6),
                  Text(s, style: T.body),
                ],
              ],
            ),
          ),
          for (final u in {for (final x in creditedLayers(l)) ...x.links})
            ListTile(
              dense: true,
              leading: const Icon(Ph.copy, size: 16, color: C.silk),
              title: Text(u, style: T.code.copyWith(color: C.soft)),
              onTap: () {
                Clipboard.setData(ClipboardData(text: u));
                Navigator.pop(c);
                App.I.m.toast('Link copied: open it in your browser');
              },
            ),
        ],
      ),
    ),
  );
}

LatLng? fleetCenter() {
  final pts = [
    for (final n in App.I.m.nodes.values)
      if (n.hasPos) LatLng(n.lat!, n.lon!),
  ];
  if (pts.isEmpty) return null;
  return LatLng(pts.map((p) => p.latitude).reduce((a, b) => a + b) / pts.length, pts.map((p) => p.longitude).reduce((a, b) => a + b) / pts.length);
}

/// The mesh's placed nodes on a map: each one's badge on its own point (lines to it end there),
/// its name beside it, placed as every name is: clear of what the map draws ([keep]) and of the
/// names [avoidOf] gives (another layer's, placed before them). [except]: a node left off (the one
/// being placed, place_node_page.dart).
Widget nodeMarkers({void Function(FleetNode)? onTap, MapKeep? keep, List<Rect> Function(MapCamera cam, TextScaler ts)? avoidOf, String? except}) => Stack(
  children: [
    MarkerLayer(rotate: true, markers: nodeBadgeMarkers(onTap: onTap, except: except)),
    LabelLayer(labels: nodeNames(onTap: onTap, except: except), keep: keep, avoidOf: avoidOf),
  ],
);

const _nodeBadge = 26.0;

Color _nodeColor(FleetNode n, int i) => n.online ? C.hue(n.hue, i) : (n.silent ? C.amber : C.muted);

/// Each placed node's badge, on its point ([nodeMarkers]).
List<Marker> nodeBadgeMarkers({void Function(FleetNode)? onTap, String? except}) => [
  for (final (i, n) in App.I.m.nodes.values.indexed)
    if (n.hasPos && n.id != except)
      Marker(
        point: LatLng(n.lat!, n.lon!),
        width: _nodeBadge,
        height: _nodeBadge,
        child: GestureDetector(
          onTap: onTap == null ? null : () => onTap(n),
          child: Center(child: isMine(n) ? MeBadge(icon: App.I.s.meIcon, size: 22) : NodeBadge(_nodeColor(n, i), size: 20, node: n.id)),
        ),
      ),
];

/// Each placed node's name ([nodeMarkers]): white in a frame of its colour, as every name.
List<MapLabel> nodeNames({void Function(FleetNode)? onTap, String? except}) => [
  for (final (i, n) in App.I.m.nodes.values.indexed)
    if (n.hasPos && n.id != except)
      MapLabel(
        point: LatLng(n.lat!, n.lon!),
        text: n.label,
        color: C.text,
        edge: _nodeColor(n, i),
        dot: const Rect.fromLTRB(-_nodeBadge / 2, -_nodeBadge / 2, _nodeBadge / 2, _nodeBadge / 2),
        onTap: onTap == null ? null : () => onTap(n),
      ),
];

/// What [nodeMarkers] takes on the map as it is now: each node's badge and its name, for the
/// names of a layer drawn over them to keep off (live_drones.dart).
List<Rect> nodeMarkerRects(MapCamera cam, TextScaler ts, {MapKeep? keep, List<Rect> avoid = const []}) => labelLayerRects(cam, ts, nodeNames(), keep: keep, avoid: avoid);

/// A small map for detail pages.
class MiniMap extends StatelessWidget {
  const MiniMap({super.key, required this.center, this.zoom = 16, required this.layers, this.fit});
  final LatLng center;
  final double zoom;
  final List<Widget> layers;

  /// Shows these whole at first, in place of [center] and [zoom] (a trip: follow_view.dart).
  final LatLngBounds? fit;
  @override
  Widget build(BuildContext context) => FlutterMap(
    options: MapOptions(
            cameraConstraint: worldOnly,initialCenter: center, initialZoom: zoom, backgroundColor: const Color(0xFF0A0D12), maxZoom: 21,
            initialCameraFit: fit == null ? null : CameraFit.bounds(bounds: fit!, padding: const EdgeInsets.all(28), maxZoom: 17)),
    children: [dashTiles(), const AircraftLayer(), ...layers, const MapCredit()],
  );
}

/// drone-mesh-mapper's hue for a MAC (its colorFromMac, on the MAC in small letters as it keeps
/// them): the same drone the same colour there and here.
int macHue(String mac) {
  int i32(int x) {
    x &= 0xFFFFFFFF;
    return x >= 0x80000000 ? x - 0x100000000 : x;
  }

  var h = 0;
  for (final c in mac.toLowerCase().codeUnits) {
    h = c + (i32(i32(h) << 5) - h);
  }
  return h.abs() % 360;
}

/// A drone's colour: its own when one was picked (by MAC, kept on the phone), else
/// drone-mesh-mapper's for its MAC, so each drone, its pilot and their paths share one colour
/// and two drones are told apart at a glance; dimmed once quiet.
Color droneColor(Drone d, {required bool live}) {
  final c = C.hue(App.I.s.droneHues[d.mac.toUpperCase()] ?? macHue(d.mac));
  return live ? c : c.withValues(alpha: 0.6);
}

/// Its pilot's colour: the drone's (drone-mesh-mapper draws a pilot and its path in it too).
Color pilotColor(Drone d) => C.hue(App.I.s.droneHues[d.mac.toUpperCase()] ?? macHue(d.mac));

/// A track's lines, its points `[t, lat, lon, alt, hagl, 1 when reached unseen]` (this phone's
/// mesh, local_mesh.dart) or `[lat, lon]`: solid where the drone was seen, and where it flew
/// [droneUnseenS] or more with no fix a thin dotted line, the straight line there a guess
/// (drone-mesh-mapper draws it as if seen). [pattern] dashes the seen runs (a pilot's).
List<Polyline> trackLines(Object? raw, Color c, {double width = 3, bool border = false, StrokePattern pattern = const StrokePattern.solid()}) {
  if (raw is! List || raw.length < 2) return const [];
  return trackPiece(raw, 0, raw.length - 1, c, width: width, border: border, pattern: pattern).over;
}

/// [trackLines] of a piece of a track, its points [from] to [to] of [raw] (the stretch to the
/// first is the piece before's): its lines ([over]); with [outline], the dark edge of its seen
/// runs apart from them ([under]), for drawing under every piece's lines so the pieces join as
/// one line does (live_drones.dart TrackPieces); else each line with its own.
({List<Polyline> under, List<Polyline> over}) trackPiece(List raw, int from, int to, Color c, {double width = 3, bool border = false, bool outline = false, StrokePattern pattern = const StrokePattern.solid()}) {
  final under = <Polyline>[], over = <Polyline>[];
  var run = <LatLng>[];
  LatLng? prev;
  void flush() {
    if (run.length > 1) {
      if (border && outline) under.add(Polyline(points: run, color: C.bg, strokeWidth: width + 1, pattern: pattern));
      over.add(Polyline(points: run, color: c, strokeWidth: width, borderColor: C.bg, borderStrokeWidth: border && !outline ? 1 : 0, pattern: pattern));
    }
  }

  for (var i = from; i <= to; i++) {
    final p = raw[i];
    if (p is! List || p.length < 2) continue;
    double at(int i) => (p[i] as num).toDouble();
    final ll = p.length >= 3 ? LatLng(at(1), at(2)) : LatLng(at(0), at(1));
    if (prev != null && p.length > 5 && at(5) == 1) {
      flush();
      over.add(Polyline(points: [prev, ll], color: c.withValues(alpha: 0.7), strokeWidth: width * 0.7, pattern: const StrokePattern.dotted(spacingFactor: 2)));
      run = [ll];
    } else {
      run.add(ll);
    }
    prev = ll;
  }
  flush();
  return (under: under, over: over);
}

/// A drone's track and its pilot's (dashed), each with its unseen stretches dotted ([trackLines]).
List<Polyline> droneLines(Drone d, {bool hot = true}) => [
  ...trackLines(d.raw['ptrack'], pilotColor(d).withValues(alpha: 0.85), width: 2.5, pattern: StrokePattern.dashed(segments: const [6, 5])),
  ...trackLines(d.raw['track'] ?? d.raw['rtrack'], droneColor(d, live: hot), border: true),
];

List<Marker> droneMarkers(Drone d, {VoidCallback? onTap, double rot = 0}) {
  final live = App.I.m.now - d.last < droneLiveS;
  final c = droneColor(d, live: live);
  return [
    if (d.hasPilot)
      Marker(
        point: LatLng(d.plat!, d.plon!),
        width: 34,
        height: 34,
        child: Coned(deg: pilotCourse(d), color: pilotColor(d), inner: Coned.pilotInner, solid: false, child: LiveRing(on: live, size: 32, child: PilotPin(color: pilotColor(d)))),
      ),
    if (d.hasPos)
      Marker(
        point: LatLng(d.lat!, d.lon!),
        width: 44,
        height: 44,
        // the ring on the drone's own point (its track and the line from its detection location end
        // there); its name placed beside it as every name is (droneMarkNames)
        child: GestureDetector(
          onTap: onTap,
          // turned to its heading when it sends one ([rot]: the map's own turn), its cone that way
          child: Center(
            child: Coned(deg: droneHeading(d), color: c, inner: Coned.droneInner, child: LiveRing(on: live, child: ArtPin(ArtPin.mavic, c, size: 32, deg: d.hdg == null ? 0 : d.hdg! + rot))),
          ),
        ),
      ),
  ];
}

/// The names of [droneMarkers]' drone and its pilot, in the one look every name has, each in its
/// mark's colour.
List<MapLabel> droneMarkNames(Drone d, {VoidCallback? onTap}) {
  final live = App.I.m.now - d.last < droneLiveS;
  return [
    if (d.hasPos)
      MapLabel(point: LatLng(d.lat!, d.lon!), text: d.label, color: C.text, edge: droneColor(d, live: live), dot: const Rect.fromLTRB(-21, -21, 21, 21), onTap: onTap),
    if (d.hasPilot)
      MapLabel(
        point: LatLng(d.plat!, d.plon!),
        text: d.pilotDist == null ? 'PILOT' : 'PILOT ${fmtDist(d.pilotDist!.toDouble())}',
        color: C.text,
        edge: pilotColor(d),
        dot: const Rect.fromLTRB(-17, -17, 17, 17),
        onTap: onTap,
      ),
  ];
}

class MapView extends StatefulWidget {
  const MapView({super.key});
  @override
  State<MapView> createState() => _MapViewState();
}

class _MapViewState extends State<MapView> with TickerProviderStateMixin {
  final ctl = MapController();
  final prefs = MapPrefs();
  Map<String, String> layers = {};
  String? prefetch;
  List<LatLng>? area; // corners of the area being drawn
  bool placingPin = false;
  bool _cancel = false;

  // ME: the phone's dot; follow keeps it centred (only the lock's button lets go)
  bool meOn = false, meFollow = false;
  // You on this map, the wardrive map's way ([YouFeed]; the user: "the main map needs to be just
  // as smooth as the wardreiving one if we are moving", "why not have it do it the same way the
  // wardrive map does"): your Recon (the board on this phone: it is you, one marker) or the
  // phone's dot rides the phone's own GPS while it is fresh, else the board's fix, each fix once,
  // gliding from one to the next ([MapGlide]); drawn on its own layer, the only one built again
  // each frame, and the camera locked on you moves with it each frame. A lock on a drone, its
  // pilot or another node glides the camera the same way ([camGlide]).
  late final MapGlide meGlide = MapGlide(this)..addListener(_meTick);
  late final _you = YouFeed(meGlide, onFix: _onYouFix, ask: false, maxAgeS: _youFreshS);
  static const _youFreshS = 30.0; // a fix older than this: your Recon's own word instead
  late final MapGlide camGlide = MapGlide(this)..addListener(_camTick);
  // Drive (the lock button's second step, DRIVE in the lock's banner): locked on you, the map
  // turns so the way you travel is up, you kept in the middle as the lock keeps you
  // (drive_cam.dart); it moves the camera then, in place of the lock's own move
  late final DriveCam _drive = DriveCam(
    this,
    ctl: ctl,
    glide: meGlide,
    locked: () => _lockedOnMe && !_otherLock,
    shown: () => _ready && _visible && mounted,
    where: () => _youAt,
  );
  bool _driveWas = false; // Drive as this map last built with it (the wardrive map may change it)
  // LOCK (a card's): this node, or this drone's pilot, stays centred (a drone: followDrone)
  String? lockNode, lockPilot;
  bool _mineLocked = false; // the map locked on your Recon by itself once (an unlock then stays)
  bool _youByItself = false; // a car: locked on you by itself while your Recon has not said where it is ([_youInACar])
  String? _mineId; // your Recon, as last placed
  // RANGE: the device whose distance circles are drawn (picked, or the last one opened here)
  bool rangeOn = false;
  String? rangeMac, lastOpened;

  // the ruler: point to point ranging (ruler.dart), its bar at the foot of the map
  final ruler = Ruler();

  void _rulerTap() => setState(() {
    ruler.on = !ruler.on;
    ruler.clear();
    if (ruler.on) {
      placingPin = false;
      area = null;
    }
  });
  final hiddenTracks = <String>{}; // drones whose track is off (their card's TRACK)
  (String, Flight)? flight; // a past flight drawn on the map (drone mac, flight)

  bool _ready = false, _visible = true, _userMoved = false;
  String _source = '';
  int _fitCount = 0; // placed nodes when the view was last fitted on its own

  // Opened with nowhere to be (no node placed, no fix yet): the whole world, until the first place there
  // is takes it in to the streets round it, locked on it already or not (the wardrive map's way). Moved
  // by hand meanwhile, it stays where it was put.
  bool _lost = false;

  void _found() {
    if (!_lost || !_visible || !_ready || _userMoved || (_here == null && _placed.isEmpty)) return;
    _lost = false;
    _fitCount = _placed.length;
    _later(() => _fit(targets: false));
  }

  // What the mesh puts on the map: the model, the wardrive and its map toggles. Its changes (several
  // a second on a busy mesh) build again only the layers they draw and the toggles over the map,
  // never the map itself with its tiles (the wardrive map's way: the camera's glide never waits
  // on a map built again), and each is worked out once for all of them ([_drawnNow]).
  late final Listenable _mesh = Listenable.merge([App.I.m, Wardrive.I, WdMapPrefs.I, _wdTick, FollowLog.I, NetFinder.I.found]);
  late final Listenable _meshOrYou = Listenable.merge([_mesh, meGlide]);
  late final Listenable _overListens = Listenable.merge([_mesh, _youFound, _drive]);
  int _gen = 0; // bumped by every change of the mesh or of this map: what is drawn is worked out again

  @override
  void initState() {
    super.initState();
    // (before the layers listen: they build with what this has worked out)
    App.I.m.addListener(_onModel);
    Wardrive.I.addListener(_bump);
    WdMapPrefs.I.addListener(_bump);
    WdMapPrefs.I.addListener(_onWdPrefs);
    FollowLog.I.addListener(_bump);
    NetFinder.I.found.addListener(_bump);
    _onModel();
    showDrone.addListener(_show);
    followDrone.addListener(_onFollow);
    showArea.addListener(_showArea);
    prefs.load().then((_) {
      if (!mounted) return;
      setState(() {});
      if (prefs.wd > 0) Wardrive.I.refreshDashboard(history: prefs.wd == 2);
    });
    if (App.I.s.tilesFromDash) {
      App.I.dash.tileLayers().then((l) {
        TileCache.I.dashLayers = l.keys.toSet();
        if (mounted && l.isNotEmpty) setState(() => layers = l);
      });
    }
    _sync();
  }

  void _bump() => _gen++;

  /// The wardrive maps' toggles changed: Drive turned on or off there too, this map's gestures
  /// (no turning by hand while it drives) and its buttons built again.
  void _onWdPrefs() {
    if (WdMapPrefs.I.drive == _driveWas || !mounted) return;
    setState(() {});
  }

  /// Each change of the model, shown or not: a new source starts afresh (and fits the fleet
  /// again as its nodes come in); the map locks on your Recon by itself once it is placed; you
  /// and a lock's target take what is new.
  void _onModel() {
    _gen++;
    final m = App.I.m;
    final src = '${App.I.link.runtimeType}|${m.target}';
    final mine = _mine;
    // (a car: a Recon gone with its plug takes no lock along: the map stays on you, by the radio's GPS)
    if (CarScreen.I.on && lockNode != null && lockNode == _mineId && (mine == null || src != _source)) {
      lockNode = null;
      _youByItself = meOn = meFollow = true;
      _mineLocked = false;
      _later(() => setState(_sync));
    }
    if (src != _source) {
      _source = src;
      _userMoved = false;
      _fitCount = 0;
      flight = null;
      rangeMac = null;
      rangeOn = false;
      lockNode = null;
      lockPilot = null;
    }
    // the Recon on this phone is you: the map is locked on it by default (once; an unlock or
    // another lock stays the person's choice)
    if (mine != null && !_mineLocked && !_otherLock && (!meFollow || _youByItself)) {
      _mineLocked = true;
      if (_youByItself) _youByItself = meOn = meFollow = false; // (one marker, its own, and the lock goes on on that)
      lockNode = mine.id;
      _later(() => setState(() {}));
    }
    if (mine != null) _mineId = mine.id;
    if ((mine != null) != _youOnMap) _later(_sync);
    _youFromRecon();
    _feedCam();
    // nodes coming in: framed again on their own (until the map is moved by hand or locked)
    _found();
    final placed = _placed;
    if (_visible && _ready && !_userMoved && placed.length > _fitCount && _lockAt(m) == null) {
      _fitCount = placed.length;
      _later(() => _fit(targets: false));
    }
  }

  /// After this frame (never inside one's build), while the map is here.
  void _later(VoidCallback f) => WidgetsBinding.instance.addPostFrameCallback((_) {
    if (mounted) f();
  });

  @override
  void dispose() {
    App.I.m.removeListener(_onModel);
    Wardrive.I.removeListener(_bump);
    WdMapPrefs.I.removeListener(_bump);
    WdMapPrefs.I.removeListener(_onWdPrefs);
    FollowLog.I.removeListener(_bump);
    NetFinder.I.found.removeListener(_bump);
    showDrone.removeListener(_show);
    followDrone.removeListener(_onFollow);
    showArea.removeListener(_showArea);
    _you.stop();
    _youFound.dispose();
    _course.dispose();
    _drive.dispose();
    meGlide.dispose();
    camGlide.dispose();
    _wdSet?.dispose();
    _wdTracks?.dispose();
    _wdTick.dispose();
    super.dispose();
  }

  // WD NOW (the running wardrive, or the last one) or WD ALL (every wardrive): every placed
  // device and the tracks, with no cap and nothing timed out ([WdMapSet], [WdTrackSet]).
  // What is drawn is worked out when they or the toggles change, not on each of the map's
  // many rebuilds.
  WdMapSet? _wdSet;
  WdTrackSet? _wdTracks;
  String? _wdFor, _wdRun;
  Object? _wdKey;
  List<WdDevice> _wdPlain = const [];
  // the detections (detsOnMap), worked out again only when what they read changes
  Object? _detsKey;
  List<(WdDevice, String)> _dets = const [];
  WdDots _wdDots = WdDots.empty;
  final _drawing = WdDrawing();
  int? _wdOfKind; // how many of WD's are of the kind picked, null: every kind is

  void _wdSync() {
    _trkSync();
    final w = Wardrive.I;
    final run = prefs.wd == 1 ? (w.currentId ?? w.sessionList.firstOrNull?.id) : null;
    final key = prefs.wd == 0 ? 'off' : (prefs.wd == 2 ? 'all' : (run == null ? 'none' : 'run:$run'));
    if (key == _wdFor) return;
    _wdFor = key;
    _wdRun = run;
    _wdSet
      ?..removeListener(_wdData)
      ..dispose();
    final on = key == 'all' || key.startsWith('run:');
    _wdSet = on ? (WdMapSet(w, run: run)..addListener(_wdData)) : null;
    _wdKey = null;
  }

  // The drives' tracks, on their own whatever WD is set to ([WdMapPrefs.track], the Track chip
  // here and the wardrive map's Track alike): SESSION (the running wardrive or the last one),
  // ALL (every drive's) or none.
  String? _trkFor;

  void _trkSync() {
    final w = Wardrive.I;
    final t = WdMapPrefs.I.track;
    final run = t == WdMapPrefs.trackSession ? (w.currentId ?? w.sessionList.firstOrNull?.id) : null;
    final key = switch (t) {
      WdMapPrefs.trackAll => 'all',
      WdMapPrefs.trackSession when run != null => 'run:$run',
      _ => 'off',
    };
    if (key == _trkFor) return;
    _trkFor = key;
    _wdTracks
      ?..removeListener(_wdData)
      ..dispose();
    _wdTracks = key == 'off' ? null : (WdTrackSet(w, run: run)..addListener(_wdData));
  }

  // The wardrive's dots or tracks changed (a page of them read, devices heard): the layers that
  // draw them and the toggles over the map are built again (they listen to [_mesh]), never the
  // map itself, and nothing while another tab is in front (ShownBuilder). With WD ALL this built
  // the whole map, tiles and all, for each page read and each change of a wardrive going on, even
  // behind another tab: on the phone the map stopped being usable.
  final _wdTick = ValueNotifier<int>(0);

  void _wdData() {
    _gen++;
    _wdTick.value++;
  }

  void _show() {
    final d = App.I.m.droneOf(showDrone.value ?? '');
    if (d == null || !mounted) return;
    final p = d.hasPos ? LatLng(d.lat!, d.lon!) : (d.hasPilot ? LatLng(d.plat!, d.plon!) : null);
    showDrone.value = null;
    // asked to see this drone: drones on (live, or History for one that has gone quiet)
    final live = App.I.m.now - d.last < droneLiveS;
    if (prefs.drones == 0 || (!live && prefs.drones == 1)) _savePrefs(() => prefs.drones = live ? 1 : 2);
    if (p != null) WidgetsBinding.instance.addPostFrameCallback((_) => _ready ? ctl.move(p, 17) : null);
  }

  /// A saved map asked for (saved_maps_view.dart): all of it on the map, which lets go of what it is
  /// locked on.
  void _showArea() {
    if (showArea.value == null || !mounted || !_ready) return; // (not ready: once it is)
    final a = showArea.value!;
    showArea.value = null;
    setState(_unlock);
    _userMoved = true;
    _later(() => ctl.fitCamera(CameraFit.bounds(bounds: LatLngBounds(LatLng(a.south, a.west), LatLng(a.north, a.east)), padding: _fitPad)));
    if (!savedOn.contains(App.I.s.tileLayer)) App.I.m.toast('Its pictures are on the Satellite layer: pick that with Layer');
  }

  void _onFollow() {
    if (followDrone.value == null || !mounted) return;
    setState(() {
      lockNode = null;
      lockPilot = null;
      meFollow = false;
    });
  }

  /// A fix taken for you ([_you]): your dot glides there on its own layer; the first one gives
  /// the lock's note where you are (the toggles over the map: not the map itself). Its course
  /// turns the cone on your Recon's marker while you move (the Recon's own heading wins: MeDot).
  void _onYouFix(bool first) {
    if (first) {
      _youFound.value = true;
      _found();
    }
    final f = _you.fix;
    _course.value = f != null && (f.mps ?? 0) > 0.8 ? f.crs : null;
    _driving.value = f != null && (f.mps ?? 0) > MeDot.drivingMps;
  }

  final _youFound = ValueNotifier<bool>(false);

  /// The GPS's course while you move (null standing), for your Recon's marker.
  final _course = ValueNotifier<double?>(null);

  /// FREEDRIVER's car on a car's screen, bottom right: a finger's size.
  static const _carFdSize = 56.0;

  /// Moving faster than a walk: the course turns your marker, not the Recon's compass (MeDot.driving).
  final _driving = ValueNotifier<bool>(false);

  /// Your Recon: the board on this phone, placed. It is you: one marker, drawn where you are.
  FleetNode? get _mine => App.I.m.nodes.values.where((n) => n.hasPos && isMine(n)).firstOrNull;

  /// Where you are drawn: gliding between fixes; before the first, where your Recon said it was.
  LatLng? get _youAt {
    final p = meGlide.pos;
    if (p != null) return p;
    final n = _mine;
    return n == null ? null : LatLng(n.lat!, n.lon!);
  }

  /// With no fix from the phone or the board lately, you are where your Recon last said it
  /// stood: each new place once, and the same place again only after a while (standing there;
  /// the same word again with every build of the map read as standing still, and the camera
  /// stopped dead at each fix).
  LatLng? _reconSaid;
  int _reconSaidMs = 0;

  void _youFromRecon() {
    final n = _mine;
    if (n == null || _you.freshWithin(_youFreshS)) return;
    final p = LatLng(n.lat!, n.lon!);
    final ms = timeNow().millisecondsSinceEpoch;
    if (p == _reconSaid && ms - _reconSaidMs < 3000) return;
    _reconSaid = p;
    _reconSaidMs = ms;
    meGlide.to(p);
  }

  /// Locked on you: your Recon's marker (the board on this phone), or the phone's dot.
  bool get _lockedOnMe {
    final n = lockNode == null ? null : App.I.m.nodes[lockNode!];
    return meFollow || (n != null && isMine(n));
  }

  /// Locked on something else: a drone, its pilot, a node not yours (the camera glides to it).
  bool get _otherLock => followDrone.value != null || lockPilot != null || (lockNode != null && !_lockedOnMe);

  /// Each frame of your glide, the camera locked on you moves with it (the wardrive map's way);
  /// driving, Drive moves it, turned your way with you still in the middle.
  void _meTick() {
    if (_drive.active) return _drive.kick();
    final p = meGlide.pos;
    if (p == null || !_lockedOnMe || _otherLock || !_ready || !mounted) return;
    ctl.move(p, ctl.camera.zoom);
  }

  void _camTick() {
    final p = camGlide.pos;
    if (p == null || !_otherLock || !_ready || !mounted) return;
    ctl.move(p, ctl.camera.zoom);
  }

  /// Locked on you: the camera on you now (a lock just taken, the map just ready); your glide
  /// moves it on from there.
  void _centreOnYou() {
    // driving (or turning back to north up, or the lock just let go of it): Drive's to move
    if (_drive.active) return _drive.kick();
    if (!_lockedOnMe || _otherLock || !_ready || !mounted) return;
    final p = _youAt;
    if (p == null) return;
    final c = ctl.camera.center;
    if (distM(c.latitude, c.longitude, p.latitude, p.longitude) > 0.3) ctl.move(p, ctl.camera.zoom);
  }

  /// The camera locked on something else glides to it: each new fix once (a drone's new report
  /// in the same place counts), the same again only after a while. Handed the same fix with every
  /// build of the map, the glide read it as standing still and stopped dead at each fix.
  Object? _camKey;
  int _camKeyMs = 0;

  void _feedCam() {
    if (!_otherLock) {
      if (_camKey != null) camGlide.reset();
      _camKey = null;
      return;
    }
    final m = App.I.m;
    final at = _lockAt(m);
    if (at == null) return;
    final fd = followDrone.value == null ? null : m.droneOf(followDrone.value!);
    final pd = lockPilot == null ? null : m.droneOf(lockPilot!);
    final key = (at, fd?.last ?? pd?.last);
    final ms = timeNow().millisecondsSinceEpoch;
    if (key == _camKey && ms - _camKeyMs < 3000) return;
    _camKey = key;
    _camKeyMs = ms;
    camGlide.to(at);
  }

  /// A car's screen: you on the map, and the map on you, by whatever says where you are, the radio's GPS
  /// as well, until your Recon has said its place and its own marker is you. Once: an unlock stays.
  void _youInACar() {
    if (!CarScreen.I.on || !_visible || _mineLocked || _youByItself || _anyLock || _userMoved || _mine != null) return;
    _youByItself = meOn = meFollow = true;
    _later(() => setState(() {}));
  }

  bool _youOnMap = false; // your Recon on the map when [_sync] last looked

  /// You are followed (the phone's GPS, the board's fixes) only while the map is on screen and
  /// shows you: your Recon, or the phone's dot.
  void _sync() {
    _youInACar();
    _youOnMap = _mine != null;
    if (_visible && (meOn || _youOnMap)) {
      _you.start();
    } else {
      _you.stop();
    }
  }

  /// Locked on something: you, a node, a drone or its pilot.
  bool get _anyLock => lockNode != null || lockPilot != null || meFollow || followDrone.value != null;

  /// A gesture's re-centring under way (its own move is no gesture, but never twice at once).
  bool _holding = false;

  void _unlock() {
    if (_drive.on) WdMapPrefs.I.set((p) => p.drive = false); // let go: Drive ends with it
    if (_youByItself) _mineLocked = true;
    lockNode = null;
    lockPilot = null;
    meFollow = false;
    if (followDrone.value != null) followDrone.value = null;
  }

  void _savePrefs(void Function() f) {
    setState(f);
    prefs.save();
  }

  Map<String, FleetNode> get _placed => {
    for (final n in App.I.m.nodes.values)
      if (n.hasPos) n.id: n,
  };

  /// Where you are: your Recon's own marker (where you glide to), else the phone's dot while
  /// the map shows it. Null without either.
  LatLng? get _here {
    if (_mine != null) return _youAt;
    if (!meOn) return null;
    return meGlide.pos;
  }

  /// Whether the map draws a live detection ([drone]: a drone's): only while the Detections
  /// button shows detections, off hides every one; a drone's (where it is heard from while it
  /// says nowhere, its only mark) while the Drones button shows drones as well.
  bool _shows({required bool drone}) => prefs.dets > 0 || (drone && prefs.drones > 0);

  /// How far round you the crosshair's view reaches for your things (metres).
  static const nearM = 3000.0;

  /// The view the crosshair (and the map, as it fills in) goes to. With a position: you,
  /// with what of yours is round you (nodes, located devices, drones on the air, within
  /// [nearM]), so the mesh at home does not shrink the car's Recon to a dot. Without one:
  /// the whole mesh on screen (and, from the button, the located devices too).
  void _fit({bool targets = true}) {
    if (!_ready) return;
    final m = App.I.m;
    final here = _here;
    final all = <LatLng>[
      for (final n in m.nodes.values)
        if (n.hasPos) LatLng(n.lat!, n.lon!),
      if (targets)
        for (final t in m.targets.values)
          if (prefs.tri && t.triOk && m.now - t.triTs < 600 && _shows(drone: t.type.toUpperCase() == 'RID' || droneDescr(t.descr)))
            LatLng(t.triLat, t.triLon),
      if (here != null)
        for (final d in m.drones.values)
          if (d.hasPos && m.now - d.last < droneLiveS) LatLng(d.lat!, d.lon!),
    ];
    final pts = here == null
        ? all
        : [here, for (final p in all) if (distM(here.latitude, here.longitude, p.latitude, p.longitude) <= nearM) p];
    if (pts.isEmpty) return;
    if (pts.length == 1) {
      ctl.move(pts.first, 17);
    } else {
      ctl.fitCamera(CameraFit.coordinates(coordinates: pts, padding: _fitPad, maxZoom: 18));
    }
  }

  // clear of the toggles at the top and the row of buttons along the bottom
  EdgeInsets get _fitPad {
    final top = prefs.more ? 130.0 : 84.0;
    final bottom = _rowAt(MediaQuery.paddingOf(context)) + _fabSize + 20;
    // Leave room for the alert strip and a node label above the traffic keys.
    final spare = MediaQuery.sizeOf(context).height - top - bottom - 90;
    final extra = CarScreen.I.on && CarAlert.visible ? spare.clamp(0.0, 104.0) : 0.0;
    return EdgeInsets.fromLTRB(40, top, 40, bottom + extra);
  }

  /// The map's buttons: squares this big, in one row along the bottom of the map.
  static const _fabSize = 46.0;

  /// How high the row of buttons sits: just over the credit, and over the screen's own inset
  /// at the foot of the map where the map reaches it (no tab bar under it).
  static double _rowAt(EdgeInsets pad) => MapCredit.height + 4 + pad.bottom;

  Future<void> _download() async {
    final b = ctl.camera.visibleBounds;
    final layer = layerById(App.I.s.tileLayer);
    // zoomed past the layer's deepest tiles (the map enlarges them): save the deepest
    final z = math.min(ctl.camera.zoom.floor(), layer.maxZoom);
    final zMax = math.min(z + 3, layer.maxZoom);
    final to = await showSheet<String>(
      context: context,
      isScrollControlled: true,
      builder: (c) => SafeArea(
        child: SingleChildScrollView(
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              const SectionHead('Save a map', top: 4),
              Tile(
                key: const ValueKey('save-area'),
                icon: Ph.frameCorners,
                color: C.accent,
                title: 'Pick an area',
                subtitle: Text("Satellite pictures of the US, for this app with no internet, for the Recon's SD card, or for both.", style: T.meta),
                onTap: () => Navigator.pop(c, 'area'),
              ),
              Tile(
                key: const ValueKey('save-here'),
                off: !layer.bulk,
                icon: deskBuild ? Ph.desktop : Ph.deviceMobile,
                color: C.accent,
                title: 'Just this view, for this app',
                subtitle: Text(
                  layer.bulk ? 'The ${layer.name} map as it is here, on $thisMachine: zoom $z to $zMax, up to 4000 tiles.' : "${layer.name} doesn't allow saving areas offline: pick another layer.",
                  style: T.meta,
                ),
                onTap: () => Navigator.pop(c, 'here'),
              ),
              const SizedBox(height: 10),
            ],
          ),
        ),
      ),
    );
    if (!mounted || to == null) return;
    if (to == 'area') {
      // (half the world in view is no place yet: the map maker starts where it would by itself)
      final far = ctl.camera.zoom < 4;
      return openMapMaker(context, at: far ? null : ctl.camera.center, zoom: far ? null : math.min(ctl.camera.zoom, 16));
    }
    _cancel = false;
    setState(() => prefetch = '0%');
    final got = await TileCache.I.prefetch(
      App.I.s.tilesFromDash ? App.I.dash.base : '',
      App.I.dash.authHeaders,
      App.I.s.tileLayer,
      LatLngBoundsLike(b.north, b.south, b.east, b.west),
      z,
      zMax,
      progress: (d, t) {
        if (mounted) setState(() => prefetch = '${(100 * d / t).round()}%');
      },
      cancelled: () => _cancel,
    );
    if (!mounted) return;
    setState(() => prefetch = null);
    App.I.m.toast('$got tiles saved for offline');
  }

  void _layerPick() async {
    final pick = await showSheet<String>(
      context: context,
      builder: (c) => SafeArea(
        child: ListView(
          shrinkWrap: true,
          children: [
            const SectionHead('Map layer'),
            for (final l in mapLayers)
              ListTile(
                dense: true,
                leading: Icon(l.id == App.I.s.tileLayer ? PhF.checkCircle : Ph.stack, color: l.id == App.I.s.tileLayer ? C.accent : C.silk),
                title: Text(l.name),
                subtitle: CarScreen.I.on ? Text(l.credit, style: T.meta.copyWith(fontSize: 11.5)) : Text(l.credit, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.meta.copyWith(fontSize: 11.5)),
                trailing: layers.containsKey(l.id) ? Tag('Dashboard', color: C.accent) : null,
                onTap: () => Navigator.pop(c, l.id),
              ),
            SwitchListTile(
              title: const Text('Fetch new tiles'),
              subtitle: Text('Off: only tiles already saved on $theMachine'),
              value: App.I.s.tilesOnline,
              onChanged: (v) {
                App.I.s.tilesOnline = v;
                App.I.s.save();
                Navigator.pop(c);
                setState(() {});
              },
            ),
          ],
        ),
      ),
    );
    if (pick == null) return;
    App.I.s.tileLayer = pick;
    await App.I.s.save();
    setState(() {});
  }

  Future<void> _dropPin(LatLng p) => editMark(context, {'kind': 'pin', 'lat': p.latitude, 'lon': p.longitude, 'hue': 190, 'icon': 'pin'}, isNew: true);

  Future<void> _nodeSheet(FleetNode n) async {
    final a = await nodeCard(context, n, locked: lockNode == n.id);
    if (!mounted) return;
    switch (a) {
      // placing and aiming on a page of their own (place_node_page.dart): the map slides under a
      // cross, a radar's cone swings to a finger
      case 'move':
        await placeNode(context, n.id);
        if (mounted) setState(() {});
        return;
      case 'aim':
        await placeNode(context, n.id, aim: true);
        if (mounted) setState(() {});
        return;
      case 'lock':
        final on = lockNode != n.id;
        setState(() {
          _unlock();
          lockNode = on ? n.id : null;
        });
        return;
    }
    if (!mounted) return;
    if (await nodeAction(context, n, a) && mounted) setState(() {});
  }

  Future<void> _droneSheet(Drone d) async {
    final a = await droneCard(context, d, lockedDrone: followDrone.value == d.mac, lockedPilot: lockPilot == d.mac, tracking: !hiddenTracks.contains(d.mac));
    if (!mounted) return;
    switch (a) {
      case 'lockDrone':
        final on = followDrone.value != d.mac;
        setState(_unlock);
        if (on) followDrone.value = d.mac;
      case 'lockPilot':
        final on = lockPilot != d.mac;
        setState(() {
          _unlock();
          lockPilot = on ? d.mac : null;
        });
      case 'track':
        setState(() => hiddenTracks.contains(d.mac) ? hiddenTracks.remove(d.mac) : hiddenTracks.add(d.mac));
      case 'flights':
        await _flights(d);
      case 'export':
        await exportDrones(context, mac: d.mac, title: d.label);
      case 'color':
        final h = await pickHue(context, App.I.s.droneHues[d.mac.toUpperCase()], title: 'COLOR FOR ${d.label.toUpperCase()} AND ITS PILOT');
        if (h == null) return;
        setState(() => h < 0 ? App.I.s.droneHues.remove(d.mac.toUpperCase()) : App.I.s.droneHues[d.mac.toUpperCase()] = h);
        await App.I.s.save();
        App.I.m.changed();
      case 'rename':
        final v = await askText(context, 'Name this drone', d.alias);
        if (v != null) await App.I.link.droneMeta(d.mac, {'alias': v.trim()});
      case 'details':
        await Navigator.of(context).push(MaterialPageRoute(builder: (_) => DroneDetail(mac: d.mac)));
    }
  }

  /// A drone's past flights: pick one to draw it on the map (the banner clears it).
  Future<void> _flights(Drone d) async {
    final list = await App.I.link.flights(d.mac);
    if (!mounted) return;
    if (list.isEmpty) {
      App.I.m.toast('no stored flights for ${d.label}');
      return;
    }
    final pick = await showSheet<int>(
      context: context,
      isScrollControlled: true,
      builder: (c) => SafeArea(
        child: ConstrainedBox(
          constraints: BoxConstraints(maxHeight: sheetHeight(c, 0.7)),
          child: ListView(
            shrinkWrap: true,
            children: [
              SectionHead('${d.label} · flights'),
              for (final (i, fl) in list.indexed)
                ListTile(
                  dense: true,
                  leading: Icon(flight?.$2.start == fl.start ? PhF.path : Ph.path, color: flight?.$2.start == fl.start ? C.accent : C.silk),
                  title: Text('${clock(fl.start, date: true)}  ·  ${dur(fl.end - fl.start)}'),
                  subtitle: Text(
                    [
                      if (fl.maxH != null) 'max ${fl.maxH!.round()} m ${fl.agl ? 'high' : 'GPS alt'}',
                      if (fl.dist != null) '${fl.dist} m flown',
                      if (fl.pilotMax != null) 'pilot to ${fl.pilotMax} m',
                      '${fl.reports} reports',
                    ].join(' · '),
                    style: T.meta.copyWith(fontSize: 11.5),
                  ),
                  onTap: () => Navigator.pop(c, i),
                ),
              Padding(
                padding: const EdgeInsets.fromLTRB(16, 4, 16, 8),
                child: Btn('Open the drone page', icon: Ph.drone, kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => Navigator.pop(c, -1)),
              ),
            ],
          ),
        ),
      ),
    );
    if (pick == null || !mounted) return;
    if (pick < 0) {
      await Navigator.of(context).push(MaterialPageRoute(builder: (_) => DroneDetail(mac: d.mac)));
      return;
    }
    final fl = list[pick];
    setState(() {
      _unlock();
      flight = (d.mac, fl);
    });
    final pts = [
      for (final p in [...fl.track, ...fl.ptrack])
        if (p.length >= 2) LatLng(p[0], p[1]),
    ];
    if (pts.length > 1 && _ready) ctl.fitCamera(CameraFit.coordinates(coordinates: pts, padding: _fitPad, maxZoom: 18));
  }

  /// RANGE's device: the last one opened from the map first, then everything heard lately.
  Future<String?> _pickRange() {
    final m = App.I.m;
    final ts = m.liveTargets.where((t) => t.seen.isNotEmpty).take(40).toList();
    final last = lastOpened == null ? null : m.targets[lastOpened!];
    if (last != null) {
      ts
        ..remove(last)
        ..insert(0, last);
    }
    if (ts.isEmpty) {
      m.toast('nothing heard lately to range');
      return Future.value(null);
    }
    return showSheet<String>(
      context: context,
      isScrollControlled: true,
      builder: (c) => SafeArea(
        child: ConstrainedBox(
          constraints: BoxConstraints(maxHeight: sheetHeight(c, 0.7)),
          child: ListView(
            shrinkWrap: true,
            children: [
              const SectionHead('Range circles for'),
              for (final t in ts)
                ListTile(
                  dense: true,
                  leading: Dot(C.dom(t.dom), size: 9),
                  title: Text(m.labelOf(t.mac, t.descr), maxLines: 1, overflow: TextOverflow.ellipsis),
                  subtitle: Text('${t.mac}  ·  ${t.seen.length} node${t.seen.length == 1 ? '' : 's'}', style: T.code.copyWith(fontSize: 11)),
                  trailing: t.mac == lastOpened ? Tag('Last opened', color: C.accent) : RssiBar(t.best),
                  onTap: () => Navigator.pop(c, t.mac),
                ),
            ],
          ),
        ),
      ),
    );
  }

  Future<void> _rangeTap({bool change = false}) async {
    if (rangeOn && !change) {
      setState(() => rangeOn = false);
      return;
    }
    final mac = await _pickRange();
    if (mac == null || !mounted) return;
    setState(() {
      rangeOn = true;
      rangeMac = mac;
    });
  }

  /// Your own icon tapped: follow, your icon, hide.
  Future<void> _meSheet() async {
    final f = _you.fix;
    final at = f == null ? null : LatLng(f.lat, f.lon);
    final a = await meSheet(
      context,
      following: meFollow,
      where: at == null ? null : '${at.latitude.toStringAsFixed(6)}, ${at.longitude.toStringAsFixed(6)}',
    );
    if (!mounted || a == null) return;
    switch (a) {
      case 'follow':
        setState(() {
          final on = !meFollow;
          _unlock();
          meFollow = on;
        });
      case 'icon':
        if (await pickMeIcon(context) && mounted) setState(() {});
      case 'hide':
        setState(() {
          meOn = false;
          meFollow = false;
        });
        _sync();
    }
  }

  /// WD: off, SESSION (the running wardrive, or the last one) or ALL (every wardrive).
  void _wdTap() {
    _savePrefs(() => prefs.wd = (prefs.wd + 1) % 3);
    if (prefs.wd > 0) Wardrive.I.refreshDashboard(history: prefs.wd == 2);
  }

  /// MORE's filter: the next kind ([MapKind]). With WD off there would be nothing of a kind to see, so
  /// WD comes on with it, at SESSION (not for INTERNET, whose pins are FREEDRIVER's).
  void _kindTap() {
    final k = prefs.kind.next, on = prefs.wd == 0 && k != MapKind.all && k != MapKind.internet;
    _savePrefs(() {
      prefs.kind = k;
      if (on) prefs.wd = 1;
    });
    if (on) Wardrive.I.refreshDashboard();
  }

  /// Track: off, SESSION (the running wardrive's drive, or the last one's) or ALL (every
  /// drive), whatever WD is set to.
  void _trackTap() {
    final t = (WdMapPrefs.I.track + 1) % 3;
    WdMapPrefs.I.set((p) => p.track = t);
    if (t != WdMapPrefs.trackOff) Wardrive.I.refreshDashboard(history: t == WdMapPrefs.trackAll);
    if (mounted) setState(() {});
  }

  void _openTarget(Target t) {
    lastOpened = t.mac;
    if (rangeOn) setState(() => rangeMac = t.mac);
    openDevice(context, t.mac);
  }

  /// A tap on the map: adds an area corner, drops a pin, measures, or opens what it landed on (a
  /// wardriven device, a radar's cone, an area).
  /// The wardriven devices on the map now (plain and flagged), for a tap to find: the lists the
  /// map drew, gone through when it is tapped (copied into one at each build, a busy mesh's few
  /// a second, they were tens of thousands of copies a build with WD ALL on).
  List<WdDevice> _wdPlainShown = const [];
  List<(WdDevice, String)> _wdFlagShown = const [];

  /// A wardriven device tapped: its whole record (the map holds only what it draws).
  /// A drone heard with no fix yet, marked where the nodes that hear it are: its card.
  void _heardCard(Target t, LatLng at) => showDetectionCard(context, mac: t.mac, at: at, ts: t.last, name: App.I.m.labelOf(t.mac, t.descr));

  Future<void> _wdOpen(WdDevice d) async {
    // a drone the wardriver caught: where it was detected from, its card
    final why = wdFlag(d);
    if (why != null && wdDroneFlag(d, why) && d.placed) {
      final at = LatLng(d.lat!, d.lon!);
      return showDetectionCard(context, mac: d.mac, at: at, ts: d.last, drone: droneAt(App.I.m, d.mac, d.last), name: why);
    }
    final full = await Wardrive.I.fullRecord(d, run: prefs.wd == 1 ? _wdRun : null);
    if (mounted) await wardriveDeviceSheet(context, full);
  }

  Future<void> _tap(LatLng p, {Offset? at}) async {
    if (area != null) {
      if (area!.length < 24) setState(() => area!.add(p));
      return;
    }
    if (placingPin) {
      setState(() => placingPin = false);
      await _dropPin(p);
      return;
    }
    // the ruler out: A, then B, then B again (A stays)
    if (ruler.on) {
      setState(() => ruler.tap(p));
      return;
    }
    // a wardriven device under the finger opens it (nearest within wdHitPx, more zoomed in)
    final d = at == null || !_ready ? null : wdDeviceAt(ctl.camera, at, _wdPlainShown.followedBy(_wdFlagShown.map((f) => f.$1)));
    if (d != null) {
      await _wdOpen(d);
      return;
    }
    // inside a radar's cone: its card, MOVE and AIM on it (one not aimed has no cone: its mark)
    final m = App.I.m;
    for (final n in m.nodes.values) {
      if (!n.isSensor || !n.hasPos || n.aim == null) continue;
      final s = m.sensors[n.id];
      if (inSenseCone(LatLng(n.lat!, n.lon!), n.aim, s?.fov ?? 120, s?.range ?? 6, p)) {
        await _nodeSheet(n);
        return;
      }
    }
    for (final mk in App.I.m.marks.reversed) {
      if (mk.kind == 'area' && mk.pts.length >= 3 && _inside(p, mk.pts)) {
        await editMark(context, Map.of(mk.raw));
        return;
      }
    }
  }

  static bool _inside(LatLng p, List<List<double>> poly) {
    var c = false;
    for (var i = 0, j = poly.length - 1; i < poly.length; j = i++) {
      final yi = poly[i][0], xi = poly[i][1], yj = poly[j][0], xj = poly[j][1];
      if ((yi > p.latitude) != (yj > p.latitude) && p.longitude < (xj - xi) * (p.latitude - yi) / (yj - yi) + xi) c = !c;
    }
    return c;
  }

  Future<void> _finishArea() async {
    final pts = area!;
    setState(() => area = null);
    if (pts.length < 3) return;
    await editMark(context, {
      'kind': 'area',
      'pts': [
        for (final q in pts) [q.latitude, q.longitude],
      ],
      'hue': 30,
    }, isNew: true);
  }

  /// What the next tap does, with its way out.
  Widget? _modeBar() {
    if (ruler.on && !placingPin && area == null) {
      final me = _here;
      return RulerBar(
        ruler: ruler,
        onFromMe: me == null ? null : () => setState(() => ruler.a = me),
        onClear: () => setState(ruler.clear),
        onClose: () => setState(() {
          ruler.on = false;
          ruler.clear();
        }),
      );
    }
    String? text;
    final acts = <Widget>[];
    if (placingPin) {
      text = 'Tap where the pin goes';
    } else if (area != null) {
      text = area!.isEmpty ? 'Tap the corners of the area' : '${area!.length} corner${area!.length == 1 ? '' : 's'}${area!.length < 3 ? ', at least 3' : ''}';
      acts.addAll([
        if (area!.isNotEmpty) Btn('', icon: Ph.arrowCounterClockwise, kind: BtnKind.ghost, color: C.text, onTap: () => setState(() => area!.removeLast())),
        const SizedBox(width: 6),
        Btn('Done', icon: Ph.check, kind: BtnKind.filled, onTap: area!.length >= 3 ? _finishArea : null),
      ]);
    }
    if (text == null) return null;
    return Container(
      padding: const EdgeInsets.fromLTRB(14, 6, 6, 6),
      decoration: BoxDecoration(
        color: C.bg.withValues(alpha: 0.92),
        borderRadius: BorderRadius.circular(3),
        border: Border.all(color: C.accent.withValues(alpha: 0.6)),
      ),
      child: Row(
        children: [
          Expanded(child: Text(text, style: T.row.copyWith(fontSize: 14))),
          ...acts,
          const SizedBox(width: 6),
          Btn(
            '',
            icon: Ph.x,
            kind: BtnKind.ghost,
            color: C.silk,
            onTap: () => setState(() {
              area = null;
              placingPin = false;
            }),
          ),
        ],
      ),
    );
  }

  /// Where a lock or ME wants the camera, if anywhere: locked on you, where you are drawn.
  LatLng? _lockAt(Model m) {
    if (_lockedOnMe) return _youAt;
    final fd = followDrone.value == null ? null : m.droneOf(followDrone.value!);
    if (fd != null && fd.hasPos) return LatLng(fd.lat!, fd.lon!);
    final pd = lockPilot == null ? null : m.droneOf(lockPilot!);
    if (pd != null && pd.hasPilot) return LatLng(pd.plat!, pd.plon!);
    final n = lockNode == null ? null : m.nodes[lockNode!];
    if (n != null && n.hasPos) return LatLng(n.lat!, n.lon!);
    return null;
  }

  /// What the map is locked on: its name, all the row under the toggles says beside its lock (the user:
  /// "the locked on thing is kinda too wide/imposing"), and the whole of it, on a long press there.
  (String, String)? _lockText(Model m) {
    if (followDrone.value != null) {
      final d = m.droneOf(followDrone.value!)?.label ?? 'drone';
      return (d, 'Locked on $d');
    }
    if (lockPilot != null) {
      final d = m.droneOf(lockPilot!)?.label ?? 'drone';
      return ('Pilot of $d', 'Locked on the pilot of $d');
    }
    final on = lockNode == null ? null : m.nodeName(lockNode!);
    if (_drive.on) return (on ?? 'You', _drive.turning ? 'Driving: your way is up' : 'Driving: turns as you move');
    if (on != null) return (on, 'Locked on $on');
    if (meFollow) return meGlide.pos == null ? ('Finding you', 'Finding where you are') : ('You', 'Following you');
    return null;
  }

  /// A part of the map built again as the mesh changes (and only then: [_mesh]), while the map
  /// is on view.
  Widget _onMesh(Widget Function(BuildContext c) build) => ShownBuilder(listenable: _mesh, builder: (c, _) => build(c));

  @override
  Widget build(BuildContext context) {
    final vis = Visibility.of(context);
    if (vis != _visible) {
      _visible = vis;
      _later(_sync);
      _later(_found);
    }
    // the map's own state changed (a lock, a toggle, a tap's mode): what it draws, worked out
    // again; locked on you, the camera on you; locked on something else, gliding to it
    _gen++;
    _driveWas = WdMapPrefs.I.drive;
    _later(_centreOnYou);
    _later(_feedCam);
    final placed = _placed;
    final pad = MediaQuery.paddingOf(context);
    // The map itself, its tiles and how it is held, is built here: by what this map does, never
    // by the mesh. A busy mesh changes several times a second, and each build of the map with it
    // was a frame its camera's glide waited on (the wardrive map's way: the map is built only by
    // what it follows itself). What the mesh puts on it is built again as it changes (_onMesh),
    // over and under you, and the toggles and buttons over the map with it; hidden (another
    // tab, a page over it), the map holds still, and draws once, up to date, when it is shown
    // again.
    final map = FlutterMap(
      mapController: ctl,
      options: MapOptions(
        cameraConstraint: worldOnly,
        // on your Recon when it has a position (onMapReady frames what is round it), else the
        // whole mesh
        initialCenter: _here ?? fleetCenter() ?? const LatLng(20, 0),
        initialZoom: placed.isEmpty && _here == null ? 2 : 16,
        initialCameraFit: _here == null && placed.length > 1
            ? CameraFit.coordinates(coordinates: [for (final n in placed.values) LatLng(n.lat!, n.lon!)], padding: _fitPad, maxZoom: 18)
            : null,
        maxZoom: 22,
        backgroundColor: const Color(0xFF0A0D12),
        onMapReady: () {
          _ready = true;
          _fitCount = _placed.length;
          _lost = _here == null && _fitCount == 0;
          if (_here != null) _later(() => _fit(targets: false));
          if (mounted) setState(() {});
          if (showArea.value != null) _later(_showArea);
        },
        onLongPress: (_, p) => _dropPin(p),
        onSecondaryTap: (_, p) => _dropPin(p), // a desktop: a right-click, as a long-press
        onTap: (pos, p) => _tap(p, at: pos.relative),
        // a lock holds through every gesture: the map zooms and turns about what it is locked on
        // (lockedFlags leaves no gesture that would move it off) and only the lock's own button
        // lets go; a gesture stops fitting on its own. Driving, no turning it by hand: it turns
        // with you, and a zoom keeps you in the middle
        interactionOptions: InteractionOptions(flags: lockedFlags(_anyLock, _drive.on ? InteractiveFlag.all & ~InteractiveFlag.rotate : InteractiveFlag.all)),
        onPositionChanged: (cam, gesture) {
          if (!gesture) return;
          _userMoved = true;
          final want = _lockAt(App.I.m);
          if (want == null || _holding) return;
          _holding = true;
          if (_drive.on) {
            _drive.place();
          } else {
            ctl.move(want, cam.zoom);
          }
          _holding = false;
        },
      ),
      children: [
        dashTiles(),
        _onMesh((c) => Stack(children: _drawnNow().under)),
        // the phone's dot (no Recon on this phone: with one, it is you, its own marker), gliding
        // between fixes on its own layer: only it redraws each frame
        ShownBuilder(listenable: _meshOrYou, builder: (c, _) => _meDot()),
        _onMesh((c) => Stack(children: _drawnNow().over)),
        const AircraftLayer(mapButton: false),
        MapCredit(bottom: pad.bottom),
      ],
    );
    return ShownBuilder(listenable: _overListens, child: map, builder: (context, map) => _overMap(context, map!));
  }

  /// The phone's dot and its name, where it glides to now (ME on, no Recon on this phone).
  Widget _meDot() {
    final at = meGlide.pos;
    if (!meOn || _mine != null || at == null) return const SizedBox.shrink();
    final d = _drawnNow();
    final f = _you.fix;
    final heading = f != null && (f.mps ?? 0) > 0.8 ? f.crs : null;
    return Stack(
      children: [
        MarkerLayer(
          rotate: true,
          markers: [
            Marker(
              point: at,
              width: 44,
              height: 44,
              child: GestureDetector(onTap: _meSheet, child: MeDot(course: heading, driving: (f?.mps ?? 0) > MeDot.drivingMps, locked: meFollow)),
            ),
          ],
        ),
        // with a Recon on the phone it is you: one marker, under its name. A Recon on its own GPS
        // with no fix is not placed by it: the dot is this phone's, and says so (the user, driving,
        // 2026-12-09: "why would it follow us if we don't have gps")
        LabelLayer(
          labels: [MapLabel(point: at, text: _meLabel(), color: C.text, edge: C.me, dot: const Rect.fromLTRB(-20, -20, 20, 20))],
          keep: d.keep,
          avoidOf: d.namesAt,
        ),
      ],
    );
  }

  /// Your dot's name: the Recon on this phone's, or YOU; while that Recon is on its own GPS and has
  /// no fix (ReconGps.reconUses 'none'), YOU with it said beside: the place is this phone's.
  String _meLabel() {
    final mine = App.I.m.nodes.values.where(isMine).firstOrNull?.label;
    if (mine == null) return 'YOU';
    return ReconGps.I.reconUses == 'none' ? 'YOU ($machineName GPS) · $mine: no fix' : mine;
  }

  // What the mesh puts on the map, worked out once for each change of it or of this map ([_gen]):
  // the layers under the phone's dot and over it, and what the toggles count, all from the one pass.
  _Drawn? _drawn;

  _Drawn _drawnNow() {
    final d = _drawn;
    if (d != null && d.gen == _gen) return d;
    return _drawn = _compute(App.I.m, _placed);
  }

  _Drawn _compute(Model m, Map<String, FleetNode> placed) {
    final gen = _gen;
    final now = m.now;
    final hueOf = {for (final (i, n) in m.nodes.values.indexed) n.id: C.hue(n.hue, i)};
    final labels = <MapLabel>[];
    final lines = <Polyline>[];
    final circles = <CircleMarker>[];
    final markers = <Marker>[];
    final targetPins = <Marker>[]; // under the rest of the markers, as they came first among them
    final openPins = <Marker>[]; // FREEDRIVER's, under them too
    final openRings = <CircleMarker>[]; // ... and the rings of those whose internet works
    final heardPins = <Marker>[]; // a drone heard with no fix yet: over the nodes that hear it
    final detLabels = <RedLabel>[]; // each drone detection location's one box (heard_here.dart)

    // ---- nodes (home first: its label wins a crowded spot)
    final nodes = placed.values.toList()..sort((a, b) => (b.isHome ? 1 : 0) - (a.isHome ? 1 : 0));
    final nodeMk = <Marker>[];
    // your Recon is you: its marker and its name (at these places in their layers, as every
    // node's) are drawn where you glide to each frame, not where its last word put it ([_atYou])
    var youMk = -1, youName = -1;
    if (prefs.nodes) {
      for (final n in nodes) {
        // your Recon (the board on this phone, home or remote) is you: its own marker, always
        final c = n.online ? hueOf[n.id]! : (n.silent ? C.amber : C.muted);
        final p = LatLng(n.lat!, n.lon!);
        final locked = lockNode == n.id;
        final mine = isMine(n);
        if (mine) {
          youMk = nodeMk.length;
          youName = labels.length;
          // you: your icon with the cone the way you face (the Recon's own heading, solid, else the
          // GPS's course while you move, an outline: MeDot), the lock's ring round it when locked on
          nodeMk.add(
            Marker(
              point: p,
              width: 44,
              height: 44,
              child: GestureDetector(
                onTap: () => _nodeSheet(n),
                child: Center(
                  child: ListenableBuilder(
                    listenable: Listenable.merge([_course, _driving]),
                    builder: (_, _) => MeDot(course: _course.value, driving: _driving.value, locked: locked, size: 22),
                  ),
                ),
              ),
            ),
          );
        } else {
          final badge = NodeBadge(c, node: n.id); // (not const: a new icon or color shows at once)
          nodeMk.add(
            Marker(
              point: p,
              width: locked ? 44 : (CarScreen.I.on ? 38 : 22), // (a car: room for a finger round it)
              height: locked ? 44 : (CarScreen.I.on ? 38 : 22),
              child: GestureDetector(
                behavior: CarScreen.I.on ? HitTestBehavior.opaque : null,
                onTap: () => _nodeSheet(n),
                // locked on: the same marker, a ring round it (nothing new on the map)
                child: Center(child: locked ? LockRing(child: badge) : badge),
              ),
            ),
          );
        }
        labels.add(
          MapLabel(
            point: p,
            text: n.label,
            color: n.online ? C.text : (n.silent ? C.amber : C.muted),
            edge: c,
            // the room its marker takes: its badge, with the lock's ring when locked on (yours: with
            // the cone round it, whichever way it points)
            dot: locked || mine ? const Rect.fromLTRB(-23, -23, 23, 23) : const Rect.fromLTRB(-12, -12, 12, 12),
            onTap: () => _nodeSheet(n),
          ),
        );
      }
    }

    // ---- links: home to each remote, or every first-hand mesh link
    if (prefs.links == LinkMode.home) {
      final home = nodes.where((n) => n.isHome).firstOrNull;
      if (home != null) {
        for (final n in nodes) {
          if (n.isHome || !n.online) continue;
          _link(lines, home, n, n.rssi, faded: n.silent, oneWay: false);
        }
      }
    } else if (prefs.links == LinkMode.mesh) {
      final pairs = <String, (FleetNode, FleetNode, Map<String, Seen>)>{};
      for (final n in nodes) {
        for (final s in n.nbr) {
          final o = placed[s.node];
          if (o == null || o.id == n.id) continue;
          final ab = n.id.compareTo(o.id) < 0;
          final k = ab ? '${n.id}|${o.id}' : '${o.id}|${n.id}';
          final e = pairs.putIfAbsent(k, () => ab ? (n, o, <String, Seen>{}) : (o, n, <String, Seen>{}));
          e.$3[n.id] = s;
        }
      }
      for (final (a, b, seen) in pairs.values) {
        final rs = [for (final s in seen.values) s.rssi].where((r) => r > -127).toList();
        final fresh = seen.values.any((s) => s.age < 30) && a.online && b.online;
        _link(lines, a, b, rs.isEmpty ? null : rs.reduce(math.max), faded: !fresh, oneWay: seen.length < 2);
      }
    }

    // ---- wardriven devices (drawn by one painter with the tracks, and tapped, below)
    final w = Wardrive.I;
    final nowS = clockNow();
    _wdSync();
    // flagged: a detection, not already a target on the map (those draw as targets); a drone's is
    // its detection location whatever it is (the targets draw none for a drone the flags mark)
    bool flagHere(WdDevice d) {
      final t = m.targets[d.mac.toUpperCase()];
      return t == null || t.type.toUpperCase() == 'RID' || droneDescr(t.descr);
    }

    final List<WdDevice> wd;
    if (prefs.wd == 0) {
      wd = const [];
    } else {
      final key = (_wdFor, _wdSet?.version, Watch.I.ver, m.targets.length, prefs.kind);
      if (key != _wdKey) {
        _wdKey = key;
        // the wardrive map's way (WdDrawing): each device's part (its place, its colour, why it is
        // a detection) is kept with it while it holds, so only the devices just heard are worked
        // out again. Working out every device's flag each time (wdOnMap), tens of thousands with
        // WD ALL, took frames on the phone for each page read and each change of a wardrive.
        final ds = _wdSet?.devices ?? const <WdDevice>[];
        final drawn = _drawing.of(_wdSet, prefs.kind.has, prefs.kind); // everything, or the kind MORE's filter is at
        _wdPlain = drawn.shown;
        _wdDots = drawn.dots;
        _wdOfKind = prefs.kind == MapKind.all ? null : ds.where(prefs.kind.has).length;
      }
      wd = _wdPlain;
    }
    // the detections, their own button whatever WD shows (wd_flag.dart detsOnMap): SESSION the
    // ones heard since the board connected, ALL every one kept. Worked out again when what they
    // read changes (at most once a second while lines come in), never each frame.
    final dkey = (prefs.dets, m.boardSince, Watch.I.ver, wdGoneVer, w.flagged.length, w.devices.length, w.lastLine.floor(), m.targets.length);
    if (dkey != _detsKey) {
      _detsKey = dkey;
      _dets = detsOnMap(dets: prefs.dets, since: m.boardSince, flagged: w.flagged.values, memory: w.devices.values, nowS: nowS, all: !w.onDb, flagHere: flagHere);
    }
    var wdFlagged = _dets;
    final wdTracks = _wdTracks;

    // each drone once (its radios, its sightings): one mark and one box, and the drones and the
    // targets below leave a drone the flags mark to them
    wdFlagged = wdOneEach(m, wdFlagged);
    final flaggedSpots = wdDroneSpots(m, wdFlagged); // each one's detection location, its flag
    final flaggedDrones = flaggedSpots.keys.toSet();
    _wdPlainShown = wd;
    _wdFlagShown = wdFlagged;

    // following us (follow_view.dart), under the Dets button too: each device that came with us,
    // our way while it was heard, its places on it and its name at the last (SESSION: since the
    // board connected)
    if (prefs.dets > 0) {
      final f = followOnMap(prefs.dets == 1 ? m.boardSince : 0, m, onTap: (mac) => openDevice(context, mac));
      lines.addAll(f.lines);
      circles.addAll(f.dots);
      labels.addAll(f.labels);
    }

    // ---- mesh sensors (mesh_sensors.dart): each placed and aimed sensor's cone to scale, facing where
    // it was aimed (one not aimed: its node's mark alone); the people its radar tracks, purple dots in it;
    // the person it caught, a purple mark where they are (else at the sensor), its pulse beside
    final senseCones = <Polygon>[];
    final senseLines = <Polyline>[];
    final senseTargets = <Target>[];
    // a placed array (radar_array.dart, PLACE ARRAY) is one round view: its radars' cones round its
    // spot, as each is placed and aimed, and its people merged across them, one dot each (never each
    // radar's own dot as well)
    final inArray = <String>{};
    for (final a in RadarArrays.I.all) {
      final p = arrayPlace(a, nodeAt);
      if (p == null) continue;
      inArray.addAll(a.radars.map((r) => r.node));
      for (final d in arrayNow(a, m.sensors, now).dots) {
        final (la, lo) = arrayDotSpot(p, d);
        circles.add(CircleMarker(point: LatLng(la, lo), radius: 5, color: C.person, borderColor: C.bg, borderStrokeWidth: 2));
      }
    }
    for (final id in {...m.sensors.keys, for (final n in placed.values) if (n.isSensor) n.id}) {
      final n = placed[id];
      if (n == null) continue;
      final s = m.sensors[id];
      final at = LatLng(n.lat!, n.lon!);
      final live = s != null && s.live(now);
      final present = s != null && s.presentAt(now);
      final aim = n.aim;
      final (cone, arcs) = senseConeShapes(at, aim, s, live: live, present: present);
      if (cone != null) senseCones.add(cone);
      senseLines.addAll(arcs);
      if (!present || aim == null || inArray.contains(id)) continue;
      for (final p in s.personsAt(now)) {
        final (la, lo) = senseSpot(at.latitude, at.longitude, aim, p);
        circles.add(CircleMarker(point: LatLng(la, lo), radius: 5, color: C.person, borderColor: C.bg, borderStrokeWidth: 2));
      }
    }

    // ---- targets (detections, the spider): at the fix (TRI), else between the nodes that hear them;
    // none while the Detections button is off (_shows)
    {
      for (final t in m.targets.values) {
        // someone a mesh sensor caught: where its sensor puts them (below), never by signal
        if (isSensed(t.type)) {
          senseTargets.add(t);
          continue;
        }
        // a drone is drawn where it says it is (the drones below), never its picture where it
        // is heard ("it just looks like we detected a drone there"); one with no fix yet is
        // marked where it is heard from
        final drone = t.type.toUpperCase() == 'RID' || droneDescr(t.descr);
        if (!_shows(drone: drone)) continue;
        if (drone && (m.droneOf(t.mac)?.hasPos ?? false)) continue;
        if (drone && flaggedDrones.contains(droneKey(m, t.mac))) continue; // its flag marks it
        final tri = prefs.tri && t.triOk && now - t.triTs < 600;
        if (!tri && now - t.last > targetLiveS) continue;
        final p = tri ? LatLng(t.triLat, t.triLon) : signalCentre(t, placed);
        if (p == null) continue;
        final heard = drone && !tri; // where the nodes that hear it are, not where it is
        final c = m.muted.contains(t.mac) ? C.muted : C.dom(t.dom);
        if (tri) {
          for (final s in t.seen) {
            final n = placed[s.node];
            if (n == null) continue;
            lines.add(
              Polyline(
                points: [LatLng(n.lat!, n.lon!), p],
                color: C.rssi(s.rssi).withValues(alpha: 0.55),
                strokeWidth: 1.4,
                pattern: StrokePattern.dashed(segments: const [5, 5]),
              ),
            );
          }
          final rc = t.triRough ? C.amber : C.green;
          circles.add(
            CircleMarker(
              point: p,
              radius: math.max(3, t.triErr),
              useRadiusInMeter: true,
              color: rc.withValues(alpha: 0.1),
              borderColor: rc.withValues(alpha: 0.8),
              borderStrokeWidth: 1.5,
            ),
          );
        }
        // the board's art for what it is (spider, groundhog, quad; never the hunt's raccoon here);
        // smaller and faded while placed only between the nodes that hear it. Kept while it
        // reads the same: the map is built again with every few sightings, with every detection
        // on it each time (hundreds round a Recon in a crowd)
        if (heard) {
          // its detection location: a hot pink badge at the top right of where the nodes that hear
          // it are (one node: on that node, whose own mark stays whole), over the nodes so a tap
          // opens its card
          heardPins.add(
            Marker(
              point: p,
              width: 36,
              height: 36,
              alignment: Marker.computePixelAlignment(width: 36, height: 36, left: -8, top: 44),
              child: GestureDetector(onTap: () => _heardCard(t, p), child: const Center(child: HeardHere())),
            ),
          );
          detLabels.add(detLocLabel(p, detLocName(m, t.mac, t.descr), null, () => _heardCard(t, p)));
          continue;
        }
        final art = ArtPin.forDevice(mac: t.mac, type: t.type, descr: t.descr, name: t.name, hunt: false);
        targetPins.add(
          _targetPins.get(
            t.mac,
            (t, p, tri, art, c),
            () => Marker(
              point: p,
              width: 22,
              height: 22,
              child: GestureDetector(
                onTap: () => _openTarget(t),
                child: Center(
                  child: Opacity(opacity: tri ? 1 : 0.8, child: ArtPin(art, c, size: tri ? 18 : 14)),
                ),
              ),
            ),
          ),
        );
      }
    }

    // ---- the people mesh sensors caught (heard lately): at the first person its radar places, or
    // at the sensor (beside its node's mark) when it is not aimed or places nobody
    for (final t in senseTargets) {
      if (now - t.last > targetLiveS) continue;
      final id = senseNodeOf(t.mac);
      final n = id == null ? null : placed[id];
      if (n == null) continue;
      final s = m.sensors[id];
      final aim = n.aim;
      // only while its radar says someone is there now: gone from the map the moment it says
      // nobody, or its reports stop ([sensePeopleS]; the user: "We want more realtime, instant")
      if (s == null || !s.peopleAt(now)) continue;
      final ps = s.persons;
      final onSpot = aim != null && ps.isNotEmpty;
      final (la, lo) = onSpot ? senseSpot(n.lat!, n.lon!, aim, ps.first) : (n.lat!, n.lon!);
      final p = LatLng(la, lo);
      // a small circle (sense_cone.dart SensePin), its label beside it: where the person is, or by
      // the radar's own mark, off its lower right corner, while it places nobody
      const pin = 18.0; // the circle's tap target round it
      final dot = onSpot ? const Rect.fromLTRB(-pin / 2, -pin / 2, pin / 2, pin / 2) : const Rect.fromLTRB(12, 12, 12 + pin, 12 + pin);
      markers.add(
        Marker(
          point: p,
          width: pin,
          height: pin,
          alignment: onSpot ? null : Marker.computePixelAlignment(width: pin, height: pin, left: -12, top: -12),
          child: GestureDetector(onTap: () => _openTarget(t), child: const Center(child: SensePin())),
        ),
      );
      final hr = s.heartRate?.round();
      final who = m.muted.contains(t.mac) ? 'PRESENCE (muted)' : (s.people > 1 ? '${s.people} PEOPLE' : 'PRESENCE');
      labels.add(
        MapLabel(
          point: p,
          text: hr == null ? who : '$who · $hr bpm',
          color: C.text,
          edge: C.person,
          dot: dot,
          onTap: () => _openTarget(t),
        ),
      );
    }

    // ---- range: a circle round each node at the distance it puts the device
    final rt = rangeOn ? m.targets[rangeMac ?? ''] : null;
    if (rt != null) {
      for (final e in rangeFor(rt, placed).entries) {
        final n = placed[e.key]!, c = hueOf[n.id] ?? C.cyan;
        final p = LatLng(n.lat!, n.lon!);
        circles.add(
          CircleMarker(
            point: p,
            radius: e.value,
            useRadiusInMeter: true,
            color: c.withValues(alpha: 0.05),
            borderColor: c.withValues(alpha: 0.85),
            borderStrokeWidth: 1.6,
          ),
        );
      }
    }

    // ---- drones, their pilots and tracks
    final drones = switch (prefs.drones) {
      0 => <Drone>[],
      1 => [
        for (final d in m.drones.values)
          if (now - d.last < droneShownS) d,
      ],
      _ => m.drones.values.toList(),
    };
    // the drones this map draws (their marker): a detection location's line ends at its drone's
    // marker when it is here, else at its last-seen spot, marked
    final drawnHere = {
      for (final d in drones)
        if (d.hasPos) d.mac.toUpperCase(),
    };
    // a flagged drone the map no longer draws: its line's end, its last-seen spot, named
    final endLabels = wdHeardEndLabels(wdFlagged, drawnHere, onTap: _wdOpen);
    final droneLabels = <MapLabel>[], pilotLabels = <MapLabel>[];
    final quietCones = <void Function(ScreenPoints on, Keepout k)>[]; // the names keep off them
    final liveDrones = <Drone>[]; // drawn smooth by LiveDrones (live_drones.dart)
    for (final d in drones) {
      final live = now - d.last < droneLiveS;
      // heard within its hold: the drone, its pilot and both tracks are LiveDrones' (a green ring
      // round each while it is live, faded with how long ago it was heard while quiet), which
      // drops them together once the hold is over; a gap in its reports takes nothing off
      if (now - d.last < droneShownS) {
        liveDrones.add(d);
        continue;
      }
      final dp = d.hasPos ? LatLng(d.lat!, d.lon!) : null;
      final pp = d.hasPilot ? LatLng(d.plat!, d.plon!) : null;
      quietCones.addAll(coneKeeps(d));
      // a quiet drone's tracks: in History only
      final tracking = prefs.drones == 2 && !hiddenTracks.contains(d.mac);
      if (tracking) lines.addAll(droneLines(d, hot: live));
      // where the phone's own board first heard its flight from (History, with its tracks)
      final hd = tracking && !flaggedDrones.contains(d.mac.toUpperCase()) ? heardOf(m, d) : null;
      if (hd != null) {
        void card() => showDetectionCard(context, mac: d.mac, at: hd.at, ts: hd.ts, drone: hd.drone);
        if (dp != null) lines.add(heardLine(hd.at, dp)); // to its marker, drawn below
        markers.add(heardMarker(hd.at, onTap: card));
        detLabels.add(detLocLabel(hd.at, d.label, dp, card));
      }
      if (dp != null && pp != null) {
        lines.add(Polyline(points: [pp, dp], color: pilotColor(d).withValues(alpha: 0.6), strokeWidth: 1.4, pattern: const StrokePattern.dotted(spacingFactor: 2)));
      }
      if (pp != null) {
        markers.add(
          Marker(
            point: pp,
            width: 26,
            height: 26,
            child: GestureDetector(
              onTap: () => _droneSheet(d),
              child: Coned(deg: pilotCourse(d), color: pilotColor(d), inner: Coned.pilotInner, solid: false, child: PilotPin(color: pilotColor(d))),
            ),
          ),
        );
        pilotLabels.add(
          MapLabel(
            point: pp,
            text: d.pilotDist == null ? 'PILOT' : 'PILOT ${fmtDist(d.pilotDist!.toDouble())}',
            color: C.text,
            edge: pilotColor(d),
            dot: const Rect.fromLTRB(-13, -13, 13, 13),
            onTap: () => _droneSheet(d),
          ),
        );
      }
      if (dp != null) {
        final c = droneColor(d, live: live);
        markers.add(
          Marker(
            point: dp,
            width: 38,
            height: 38,
            child: GestureDetector(
              onTap: () => _droneSheet(d),
              child: Coned(
                deg: droneHeading(d),
                color: c,
                inner: Coned.droneInner,
                child: ArtPin(ArtPin.mavic, c, size: 32, deg: d.hdg == null ? 0 : d.hdg! + (_ready ? ctl.camera.rotation : 0)),
              ),
            ),
          ),
        );
        droneLabels.add(MapLabel(point: dp, text: d.label, color: C.text, edge: c, dot: const Rect.fromLTRB(-19, -19, 19, 19), onTap: () => _droneSheet(d)));
      }
    }

    // ---- a past flight: its track solid, the pilot's dashed, takeoff and landing marked
    final fl = flight?.$2;
    if (fl != null) {
      final tr = [
        for (final p in fl.track)
          if (p.length >= 2) LatLng(p[0], p[1]),
      ];
      final ptr = [
        for (final p in fl.ptrack)
          if (p.length >= 2) LatLng(p[0], p[1]),
      ];
      if (ptr.length > 1) {
        lines.add(
          Polyline(
            points: ptr,
            color: C.orange,
            strokeWidth: 2.5,
            pattern: StrokePattern.dashed(segments: const [6, 5]),
          ),
        );
      }
      if (tr.length > 1) lines.add(Polyline(points: tr, color: C.teal, strokeWidth: 3.5, borderColor: C.bg, borderStrokeWidth: 1));
      if (tr.isNotEmpty) {
        circles.add(CircleMarker(point: tr.first, radius: 6, color: C.green, borderColor: C.bg, borderStrokeWidth: 2));
        labels.add(MapLabel(point: tr.first, text: 'TAKEOFF', color: C.text, edge: C.green, dot: const Rect.fromLTRB(-8, -8, 8, 8)));
      }
      if (tr.length > 1) {
        circles.add(CircleMarker(point: tr.last, radius: 6, color: C.red, borderColor: C.bg, borderStrokeWidth: 2));
        labels.add(MapLabel(point: tr.last, text: 'LANDING', color: C.text, edge: C.red, dot: const Rect.fromLTRB(-8, -8, 8, 8)));
      }
      if (fl.pilot != null && fl.pilot!.length >= 2) markers.add(Marker(point: LatLng(fl.pilot![0], fl.pilot![1]), width: 26, height: 26, child: const PilotPin()));
    }

    // ---- FPV finds: pinned where we were when each was heard (near it, not on it)
    var nFpv = 0;
    if (prefs.fpv) {
      final seen = <String>{};
      for (final d in Fpv.I.dets) {
        if (!d.placed) continue;
        // one pin per channel per spot (~50 m): a lock heard again and again while parked
        if (!seen.add('${d.channel}:${(d.lat! * 2000).round()}:${(d.lon! * 2000).round()}')) continue;
        nFpv++;
        final p = LatLng(d.lat!, d.lon!);
        // a Remote ID drone on the air at the same time: possibly the same drone
        final rid = fpvRidMatch(d, m.drones.values);
        if (rid != null && rid.hasPos) {
          lines.add(Polyline(points: [p, LatLng(rid.lat!, rid.lon!)], color: C.orange.withValues(alpha: 0.7), strokeWidth: 1.5, pattern: StrokePattern.dashed(segments: const [4, 5])));
        }
        markers.add(
          Marker(
            point: p,
            width: 26,
            height: 26,
            child: GestureDetector(
              onTap: () => App.I.m.toast(
                'FPV ${d.name} ${d.mhz} MHz  ·  ${(d.level * 100).round()} %  ·  ${clock(d.ts, date: true)}  ·  heard near here'
                '${rid == null ? '' : '  ·  possibly ${rid.label} (Remote ID at the same time)'}',
              ),
              child: ArtPin('assets/art/fpv.png', C.orange, size: 20),
            ),
          ),
        );
        labels.add(MapLabel(point: p, text: rid == null ? 'FPV ${d.name}' : 'FPV ${d.name} · ${rid.label}?', color: C.text, edge: C.orange, dot: const Rect.fromLTRB(-13, -13, 13, 13)));
      }
    }

    // ---- FREEDRIVER: the open networks checked, one pin to a network, where it was checked, in the marks
    // of its list (freedriver_view.dart netPin): a tick, its internet works, lime green in a ring of its own
    // with its name and signal beside it, as a detection has; a !, a sign-in page first; a cross, no internet.
    // A tap says all that is known of it. The ones that gave no address or did not connect are in the list
    // alone. They go by MORE's filter too: INTERNET, the ticks alone; Bluetooth or Zigbee, none.
    var nOpen = 0;
    if (prefs.kind != MapKind.ble && prefs.kind != MapKind.zigbee) {
      for (final w in NetFinder.I.onMap) {
        if (prefs.kind == MapKind.internet && w.by.group != 0) continue;
        final n = w.by, at = w.placed!;
        nOpen++;
        final p = LatLng(at.lat!, at.lon!);
        openPins.add(_openPins.get(n.mac, (p, C.accent, C.title, n.group), () => netPin(context, n, p)));
        if (n.group != 0) continue;
        openRings.add(netRing(p));
        labels.add(MapLabel(point: p, text: netMapText(n), color: C.text, edge: C.lime, dot: const Rect.fromLTRB(-18, -18, 18, 18), onTap: () => showOpenNet(context, n)));
      }
    }

    // ---- target labels (after nodes, drones: those win a crowded spot)
    labels.addAll(droneLabels);
    {
      for (final t in m.targets.values) {
        // as the targets above: a drone with a fix is labelled where it is, by the drones; one
        // with no fix has its detection location's box (above), one the flags mark theirs
        final drone = t.type.toUpperCase() == 'RID' || droneDescr(t.descr);
        if (!_shows(drone: drone)) continue;
        if (drone && (m.droneOf(t.mac)?.hasPos ?? false)) continue;
        if (drone && flaggedDrones.contains(droneKey(m, t.mac))) continue;
        final tri = prefs.tri && t.triOk && now - t.triTs < 600;
        if (drone && !tri) continue;
        if (!tri && now - t.last > targetLiveS) continue;
        final p = tri ? LatLng(t.triLat, t.triLon) : signalCentre(t, placed);
        if (p == null) continue;
        final name = m.labelOf(t.mac, t.descr.isNotEmpty ? t.descr : t.type);
        labels.add(
          MapLabel(
            point: p,
            text: tri ? '$name ±${t.triErr.round()} m${t.triRough ? ' rough' : ''}' : name,
            color: m.muted.contains(t.mac) ? C.muted : C.text,
            edge: C.dom(t.dom),
            dot: const Rect.fromLTRB(-11, -11, 11, 11),
            onTap: () => _openTarget(t),
          ),
        );
      }
    }
    labels.addAll(pilotLabels);

    // ---- marks
    final pins = <Marker>[];
    if (prefs.marks) {
      for (final mk in m.marks) {
        if (mk.kind == 'pin' && mk.lat != null && mk.lon != null) {
          final p = LatLng(mk.lat!, mk.lon!);
          pins.add(
            Marker(
              point: p,
              width: CarScreen.I.on ? 42 : 28,
              height: CarScreen.I.on ? 42 : 28,
              alignment: Alignment.topCenter,
              child: GestureDetector(
                behavior: CarScreen.I.on ? HitTestBehavior.opaque : null,
                onTap: () => editMark(context, Map.of(mk.raw)),
                child: Align(
                  alignment: Alignment.bottomCenter,
                  child: SizedBox.square(
                    dimension: 28,
                    child: Icon(markIcons[mk.icon] ?? PhF.mapPin, color: C.hue(mk.hue), size: 26, shadows: edgeOf(C.bg, 4)),
                  ),
                ),
              ),
            ),
          );
          if (mk.name.isNotEmpty) {
            labels.add(
              MapLabel(
                point: p,
                text: mk.name,
                color: C.text,
                edge: C.hue(mk.hue),
                dot: const Rect.fromLTRB(-13, -27, 13, 1),
                onTap: () => editMark(context, Map.of(mk.raw)),
              ),
            );
          }
        } else if (mk.kind == 'area' && mk.pts.length >= 3 && mk.name.isNotEmpty) {
          final la = mk.pts.map((q) => q[0]).reduce((a, b) => a + b) / mk.pts.length, lo = mk.pts.map((q) => q[1]).reduce((a, b) => a + b) / mk.pts.length;
          labels.add(MapLabel(point: LatLng(la, lo), text: mk.name, color: C.hue(mk.hue), dot: Rect.zero, centred: true, onTap: () => editMark(context, Map.of(mk.raw))));
        }
      }
    }

    // ---- range labels, then link distances: the least important, placed last
    if (rt != null) {
      for (final e in rangeFor(rt, placed).entries) {
        final n = placed[e.key]!;
        labels.add(
          MapLabel(point: northOf(LatLng(n.lat!, n.lon!), e.value), text: '${n.label} ${fmtDist(e.value)}', color: hueOf[n.id] ?? C.cyan, dot: Rect.zero, centred: true),
        );
      }
    }
    labels.addAll(_linkLabels);
    _linkLabels.clear();
    final youLinks = [..._youLinks];
    _youLinks.clear();

    // You (your Recon, the board on this phone): its marker and its name, at their places in their
    // layers as every node's, and its links, drawn where you glide to each frame (the wardrive
    // map's way: one smooth you, the camera locked on you moving with it), not where its last
    // word put it, which came over Bluetooth late and in bursts
    final mineMk = youMk < 0 ? null : nodeMk[youMk];
    final mineName = youName < 0 ? null : labels[youName];
    final youId = _mine?.id;
    // each worked out once for each place you are drawn: your marker, your name (the very same
    // pill, moved) and your links
    Marker? markWas;
    Marker markAt(LatLng at) {
      final was = markWas;
      if (was != null && was.point == at) return was;
      return markWas = _atYou(mineMk!, at);
    }

    MapLabel? nameWas;
    MapLabel nameAt(LatLng at) {
      final was = nameWas;
      if (was != null && was.point == at) return was;
      return nameWas = movedLabel(was ?? mineName!, at);
    }

    LatLng? linksFor;
    var linksNow = const <(Polyline, MapLabel)>[];
    List<(Polyline, MapLabel)> linksAt(LatLng at) {
      if (at != linksFor) {
        linksFor = at;
        linksNow = [for (final k in youLinks) k.at(at)];
      }
      return linksNow;
    }

    List<Marker> nodesNow() {
      final at = _youAt;
      if (mineMk == null || at == null) return nodeMk;
      return [for (final (i, k) in nodeMk.indexed) i == youMk ? markAt(at) : k];
    }

    // the names as they are now: your Recon's where you are, your links' at their middles (with
    // the other links' names, last)
    List<MapLabel> labelsNow() {
      final at = _youAt;
      if (at == null || (mineName == null && youLinks.isEmpty)) return labels;
      return [
        for (final (i, l) in labels.indexed) i == youName ? nameAt(at) : l,
        for (final k in linksAt(at)) k.$2,
      ];
    }

    // what the names on the map keep off: every mark, line and wardriven dot on it, the live drones
    // where they stand, you; each layer of names asks it for the camera as it is (and for where
    // you are now). The names go down in turn, each layer clear of those before it: the flags',
    // the detection locations' and last-seen spots' boxes, the map's names (nodes, places), then
    // the drones' and pilots'
    final liveKeys = {for (final d in liveDrones) d.mac.toUpperCase()};
    final flagLines = wdFlagged.isEmpty ? const <Polyline>[] : wdHeardLines(wdFlagged, drawnHere, live: liveKeys);
    final flagEnds = wdFlagged.isEmpty ? const <Marker>[] : wdHeardEnds(wdFlagged, drawnHere, onTap: _wdOpen);
    final keep = MapKeep(
      marks: [
        for (final (i, k) in nodeMk.indexed)
          if (i != youMk) k,
        ...targetPins,
        ...openPins,
        ...heardPins,
        ...markers,
        ...pins,
        if (wdFlagged.isNotEmpty) ...wdFlagPins(wdFlagged),
        ...flagEnds,
      ],
      rings: [...circles, ...openRings, if (wdFlagged.isNotEmpty) ...wdFlagRings(wdFlagged)],
      lines: [...lines, ...flagLines],
      more: [
        if (liveDrones.isNotEmpty) liveDronesKeep(liveDrones, marked: flaggedSpots, hidden: hiddenTracks),
        ...quietCones,
        if (prefs.wd > 0 || wdTracks != null) wdKeep(prefs.wd > 0 ? _wdDots : WdDots.empty, wdTracks?.tracks ?? const [], wdTracks != null && wdTracks.hasLive ? w.trail : null),
        // your Recon's marker and its links, where you are now
        if (mineMk != null || youLinks.isNotEmpty)
          (on, k) {
            final at = _youAt;
            if (at == null) return;
            if (mineMk != null) k.marks.add(markerBox(on, markAt(at)));
            final s = on.of(at);
            for (final l in youLinks) {
              k.lines.add(s, on.of(l.end));
            }
          },
        if (meOn && !placed.values.any(isMine))
          (on, k) {
            final at = meGlide.pos;
            if (at != null) k.marks.add(Rect.fromCircle(center: on.of(at), radius: 20));
          },
        // a car's big keys: what is under one cannot be read
        if (CarScreen.I.on)
          (_, k) {
            for (final r in _rowsAt) {
              k.dots.add(r);
            }
          },
      ],
      also: _youKey,
    );
    final boxes = [...detLabels, ...endLabels];
    final flagsAt = perFrame((cam, ts) => wdFlagAvoid(cam, ts, wdFlagged, keep: keep), also: _youKey);
    final boxesAt = perFrame((cam, ts) {
      final f = flagsAt(cam, ts);
      return [...f, ...redLabelAvoid(cam, ts, boxes, avoid: f, keep: keep)];
    }, also: _youKey);
    final namesAt = perFrame((cam, ts) {
      final b = boxesAt(cam, ts);
      return [...b, ...labelLayerRects(cam, ts, labelsNow(), keep: keep, avoid: b)];
    }, also: _youKey);
    final youMoves = mineMk != null || youLinks.isNotEmpty;

    // the layers under the phone's dot (in the order they always went down)
    final under = <Widget>[
      if (prefs.marks)
        PolygonLayer(
          polygons: [
            for (final mk in m.marks)
              if (mk.kind == 'area' && mk.pts.length >= 3)
                Polygon(
                  points: [for (final p in mk.pts) LatLng(p[0], p[1])],
                  color: C.hue(mk.hue).withValues(alpha: 0.14),
                  borderColor: C.hue(mk.hue),
                  // a geofence: a heavier dashed edge
                  borderStrokeWidth: Geofence.I.fenced(mk.id) ? 3 : 2,
                  pattern: Geofence.I.fenced(mk.id) ? StrokePattern.dashed(segments: const [10, 6]) : const StrokePattern.solid(),
                ),
          ],
        ),
      // every wardriven device a dot growing with the zoom, over the tracks; tapped via _tap
      if (prefs.wd > 0 || wdTracks != null)
        WdLayer(dots: prefs.wd > 0 ? _wdDots : WdDots.empty, tracks: wdTracks?.tracks ?? const [], live: wdTracks != null && wdTracks.hasLive ? w.trail : null),
      // zoomed in close, their names, unless the wardrive map's Labels toggle hides them
      // (WdNames goes by WdMapPrefs.labels, so the two maps agree)
      if (wd.isNotEmpty) WdNames(wd, flagged: wdFlagged, keep: keep, avoidOf: namesAt),
      // a flagged drone's line: the live drones draw it to their marker as it glides; here, the
      // ones History draws, and to the last-seen spot of one no longer drawn
      if (flagLines.isNotEmpty) lineLayer(flagLines),
      if (flagEnds.isNotEmpty) MarkerLayer(rotate: true, markers: flagEnds),
      if (wdFlagged.isNotEmpty) CircleLayer(circles: wdFlagRings(wdFlagged)),
      if (wdFlagged.isNotEmpty) MarkerLayer(rotate: true, markers: wdFlagPins(wdFlagged)),
      // the mesh sensors' cones, under the people in them
      if (senseCones.isNotEmpty) PolygonLayer(polygons: senseCones),
      if (senseLines.isNotEmpty) lineLayer(senseLines),
      CircleLayer(circles: circles),
      lineLayer(lines),
      // your Recon's links, from where you are each frame
      if (youLinks.isNotEmpty)
        ListenableBuilder(
          listenable: meGlide,
          builder: (c, _) {
            final at = _youAt;
            return at == null ? const SizedBox.shrink() : lineLayer([for (final k in linksAt(at)) k.$1]);
          },
        ),
      if (area != null && area!.isNotEmpty) ...[
        lineLayer(
          [
            Polyline(
              points: [...area!, if (area!.length >= 3) area!.first],
              color: C.teal,
              strokeWidth: 2,
              pattern: StrokePattern.dashed(segments: const [8, 5]),
            ),
          ],
        ),
        CircleLayer(
          circles: [for (final q in area!) CircleMarker(point: q, radius: 5, color: C.teal, borderColor: C.bg, borderStrokeWidth: 2)],
        ),
      ],
      _targetPins.layer(targetPins),
      if (openRings.isNotEmpty) CircleLayer(circles: openRings),
      _openPins.layer(openPins),
      MarkerLayer(rotate: true, markers: markers),
      if (liveDrones.isNotEmpty)
        LiveDrones(
          drones: liveDrones,
          now: () => App.I.m.now,
          onTap: _droneSheet,
          hidden: hiddenTracks,
          marked: flaggedSpots,
          // their names clear of every other name and of what the map draws
          avoid: namesAt,
          keep: keep,
        ),
      // a detection on a node flashes rings round it: round your Recon where you are
      NodePings(you: youId, youAt: () => _youAt),
      if (mineMk == null)
        MarkerLayer(rotate: true, markers: nodeMk)
      else
        ListenableBuilder(listenable: meGlide, builder: (c, _) => MarkerLayer(rotate: true, markers: nodesNow())),
      if (heardPins.isNotEmpty) MarkerLayer(rotate: true, markers: heardPins),
      MarkerLayer(rotate: true, markers: pins),
      if (!youMoves)
        LabelLayer(labels: labels, keep: keep, avoidOf: boxesAt)
      else
        ListenableBuilder(listenable: meGlide, builder: (c, _) => LabelLayer(labels: labelsNow(), keep: keep, avoidOf: boxesAt)),
      ...rulerLayers(ruler),
    ];
    // and over it
    final over = <Widget>[
      // the flagged ones' names, unless the wardrive map's Labels toggle hides them (their
      // rings stay)
      if (wdFlagged.isNotEmpty) WdFlagLabels(wdFlagged, onTap: _wdOpen, keep: keep),
      // the detection locations' boxes and the last-seen spots' beside their marks, clear of
      // the flags' rings and boxes
      if (boxes.isNotEmpty) RedLabels(boxes, avoid: flagsAt, keep: keep),
    ];
    return _Drawn(
      gen: gen,
      under: under,
      over: over,
      keep: keep,
      namesAt: namesAt,
      drones: drones.length,
      fpv: nFpv,
      freedriver: nOpen,
      flagged: wdFlagged.length,
      placed: placed.length,
      range: rt,
      flight: fl,
    );
  }

  /// Where you are (and where the rows over the map are), for what is worked out again when you move
  /// though the camera stands.
  Object? _youKey() => (meGlide.pos, _rowsAt);

  // a car's screen: where the rows over the map are on it, each of those at the top and the keys at its foot
  final _mapBox = GlobalKey(), _topRows = GlobalKey(), _footKeys = GlobalKey(), _trafficKeys = GlobalKey();
  List<Rect> _rowsAt = const [];

  /// Looked up once they are laid out; moved since, the map's names are placed again.
  void _measureRows() {
    final map = _mapBox.currentContext?.findRenderObject();
    if (map is! RenderBox || !map.hasSize) return;
    final at = <Rect>[];
    void add(RenderObject? o) {
      if (o is RenderBox && o.attached && o.hasSize && !o.size.isEmpty) at.add(o.localToGlobal(Offset.zero, ancestor: map) & o.size);
    }

    _topRows.currentContext?.findRenderObject()?.visitChildren(add);
    add(_footKeys.currentContext?.findRenderObject());
    add(_trafficKeys.currentContext?.findRenderObject());
    if (!listEquals(at, _rowsAt)) setState(() => _rowsAt = at);
  }

  /// Your Recon's marker where you are: the very same marker, moved.
  static Marker _atYou(Marker k, LatLng at) =>
      Marker(key: k.key, point: at, width: k.width, height: k.height, alignment: k.alignment, rotate: k.rotate, child: k.child);

  /// Over the map: the toggles, the buttons, the tiles' notes and what the next tap does, built
  /// again as the mesh changes (what they count) with the map itself kept as it is.
  Widget _overMap(BuildContext context, Widget map) {
    final d = _drawnNow();
    final m = App.I.m;
    final rt = d.range;
    final fl = d.flight;
    final lockText = _lockText(m);
    final fd = flight == null ? null : m.droneOf(flight!.$1);
    final pad = MediaQuery.paddingOf(context);
    final rowAt = _rowAt(pad);
    final mode = _modeBar();
    final tileNotes = <Widget>[
      // INTERNET picked and none found yet: why the map shows none, and where to look for them
      if (prefs.kind == MapKind.internet && d.freedriver == 0)
        GestureDetector(
          key: const ValueKey('map-no-inet'),
          onTap: () => openFreedriver(context),
          child: _float(
            Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                Tinted(artFor('freedriver')!, width: 15 * artWide(artFor('freedriver')!), height: 15, color: C.accent),
                const SizedBox(width: 6),
                Text('None yet: open FREEDRIVER', style: T.meta.copyWith(color: C.text)),
              ],
            ),
          ),
        ),
      if (!App.I.s.tilesOnline)
        _float(
          Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              const Icon(Ph.cloudSlash, size: 15, color: C.amber),
              const SizedBox(width: 6),
              Text('Saved tiles only', style: T.meta.copyWith(color: C.amber)),
            ],
          ),
        ),
      if (prefetch != null)
        _float(
          Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              const SizedBox(width: 14, height: 14, child: CircularProgressIndicator(strokeWidth: 2)),
              const SizedBox(width: 8),
              Text('Saving tiles  $prefetch', style: T.meta.copyWith(color: C.text)),
            ],
          ),
        ),
    ];
    // a car's screen built upright: each cell as wide as the longest word it can have, so that their words
    // are of one size there (in cells all as wide as the next, TRACK SESSION would be half as large as FPV)
    final upright = CarScreen.I.on && !CarSplit.of(context);
    if (CarScreen.I.on) _later(_measureRows);
    return Stack(
      key: _mapBox,
      children: [
        map,
        // the toggles: one printed strip that always fits the width, MORE opens a second; the
        // same widgets while what they show reads the same (see _keep)
        _keep(
          'toggles',
          (
            (prefs.wd, _wdCount, WdMapPrefs.I.track, prefs.drones, d.drones, prefs.fpv, d.fpv, prefs.dets, d.flagged, prefs.more, upright),
            (prefs.marks, prefs.nodes, d.placed, prefs.links, prefs.tri, prefs.kind, d.freedriver),
            (lockText, meFollow, followDrone.value != null, C.me, _drive.on),
            rt == null ? null : 'Range: ${m.labelOf(rt.mac, rt.descr)}  ·  tap to change',
            fl == null ? null : '${fd?.label ?? 'Flight'} ${clock(fl.start, date: true)}  ·  tap to clear',
          ),
          // snug with the top of the map, each row under it snug with the one above (the user: "the
          // options on top fo screen should be snug with the top of the map and not have space
          // between top and bottom rows of opetions"), the cells as big as ever
          () => Positioned(
            top: 0,
            left: 8,
            right: 8,
            child: Column(
              key: _topRows,
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                // the top row: what is on the map day to day; More opens the rest. Every button
                // as wide as the next (a long name shrinks to fit its cell), the short names (FPV)
                // and More narrower; none moves when another is tapped. (The hunt has a map of its
                // own: fox_hunt_map.dart)
                ListenableBuilder(listenable: TrafficAccess.controls, builder: (context, _) {
                  final air = CarScreen.I.on && TrafficAccess.air;
                  final sea = CarScreen.I.on && TrafficAccess.sea;
                  return _strip(key: const ValueKey('mapRow:toggles'), flex: [
                    ...upright ? [10, 12, 11, 11, 9] : [5, 5, 5, 5, 4],
                    if (air) 5, if (sea) 5, upright ? 8 : 4,
                  ], [
                  _chip(['WD off', 'WD session', 'WD all'][prefs.wd], prefs.kind.icon, prefs.wd > 0, _wdTap, count: _wdCount, art: prefs.kind.art),
                  _chip(['Track off', 'Track session', 'Track all'][WdMapPrefs.I.track], Ph.path, WdMapPrefs.I.track > 0, _trackTap),
                  _chip(
                    ['Drones off', 'Drones', 'Drones hist'][prefs.drones],
                    Ph.drone,
                    prefs.drones > 0,
                    () => _savePrefs(() => prefs.drones = (prefs.drones + 1) % 3),
                    n: d.drones,
                  ),
                  _chip(
                    ['Dets off', 'Dets session', 'Dets all'][prefs.dets],
                    Ph.warning,
                    prefs.dets > 0,
                    () => _savePrefs(() => prefs.dets = (prefs.dets + 1) % 3),
                    n: prefs.dets > 0 ? d.flagged : null,
                  ),
                  _chip('Rides', Ph.downloadSimple, false, () => _showRidesSheet(context), lit: false),
                  if (air) GestureDetector(key: const ValueKey('car-maptab-adsb'), onLongPress: () => openAircraft(context),
                    child: _chip('ADS-B', Ph.airplaneTilt, AirFeed.I.show, toggleAircraft)),
                  if (sea) GestureDetector(key: const ValueKey('car-maptab-ais'), onLongPress: () => openAircraft(context, marine: true),
                    child: _chip('AIS', Ph.boat, AirFeed.sea.show, () => toggleTraffic(TrafficSource.sea))),
                  _chip('More', prefs.more ? Ph.caretUp : Ph.caretDown, prefs.more, () => _savePrefs(() => prefs.more = !prefs.more), lit: false),
                ]);
                }),
                if (prefs.more) ...[
                  _strip(key: const ValueKey('mapRow:more'), flex: upright ? const [12, 22, 12] : null, [
                    _chip('Marks', Ph.mapPin, prefs.marks, () => _savePrefs(() => prefs.marks = !prefs.marks)),
                    _chip(
                      prefs.kind.word,
                      prefs.kind == MapKind.all ? Ph.funnel : prefs.kind.icon,
                      true,
                      _kindTap,
                      n: prefs.kind == MapKind.internet ? d.freedriver : null,
                      lit: prefs.kind != MapKind.all,
                      art: prefs.kind.art,
                    ),
                    _chip('Layer', Ph.stack, true, _layerPick, lit: false),
                  ]),
                ],
                if (lockText case (final name, final says))
                  _banner(
                    meFollow && !_drive.on ? Ph.navigationArrow : PhF.lockSimple,
                    followDrone.value != null ? C.hot : (_lockedOnMe || meFollow || _drive.on ? C.me : C.amber),
                    name,
                    () => setState(_unlock),
                    key: const ValueKey('mapRow:lock'),
                    tip: says,
                    extra: _lockedOnMe && !_otherLock && !CarScreen.I.on ? _driveToggle() : null, // (a car: the lock's key below does it)
                  ),
                if (rt != null)
                  GestureDetector(
                    onTap: () => _rangeTap(change: true),
                    child: _banner(
                      Ph.circleDashed,
                      C.cyan,
                      'Range: ${m.labelOf(rt.mac, rt.descr)}  ·  tap to change',
                      () => setState(() => rangeOn = false),
                      key: const ValueKey('mapRow:range'),
                    ),
                  ),
                if (fl != null)
                  GestureDetector(
                    onTap: () => setState(() => flight = null),
                    child: _banner(
                      PhF.path,
                      C.teal,
                      '${fd?.label ?? 'Flight'} ${clock(fl.start, date: true)}  ·  tap to clear',
                      () => setState(() => flight = null),
                      key: const ValueKey('mapRow:flight'),
                    ),
                  ),
              ],
            ),
          ),
        ),
        // the buttons: one row, centred along the bottom of the map just over its credit, in the
        // order they ran down the right side. A window too narrow for all of them scrolls the row
        // sideways: a button is never wrapped onto a second row or shrunk. Beside and between
        // the buttons a touch is the map's: a drag there moves the map.
        _keep(
          'buttons',
          (pad, rowAt, _lockedOnMe, C.me, prefetch == null, ruler.on, _drive.on, CarScreen.I.on),
          () => Positioned(
            left: 8 + pad.left,
            right: 8 + pad.right + (CarScreen.I.on ? _carFdSize + 8 : 0), // (a car's screen: FREEDRIVER's car beside them)
            bottom: 0,
            child: CarFoot(child: Padding(padding: EdgeInsets.only(bottom: rowAt), child: Align(
              child: SingleChildScrollView(
                key: const ValueKey('map-buttons'),
                scrollDirection: Axis.horizontal,
                hitTestBehavior: HitTestBehavior.deferToChild,
                child: Row(
                  key: _footKeys,
                  mainAxisSize: MainAxisSize.min,
                  children: [
                    _fab(
                      Ph.mapPin,
                      () => setState(() {
                        placingPin = true;
                        area = null;
                        ruler.on = false;
                      }),
                    ),
                    const SizedBox(width: 10),
                    _fab(
                      Ph.selection,
                      () => setState(() {
                        area = [];
                        placingPin = false;
                        ruler.on = false;
                      }),
                    ),
                    const SizedBox(width: 10),
                    // point to point ranging: its bar at the foot of the map while it is out
                    _fab(Ph.ruler, _rulerTap, lit: ruler.on ? C.cyan : null),
                    const SizedBox(width: 10),
                    // locked on you, tapped again: Drive (the wheel), the map turned your way
                    _fab(
                      _drive.on ? PhF.steeringWheel : (_lockedOnMe ? PhF.navigationArrow : Ph.navigationArrow),
                      _lockMe,
                      lit: _lockedOnMe ? C.me : null,
                      tip: 'Lock on me',
                      word: _drive.on ? 'DRIVE' : 'LOCK',
                    ),
                    const SizedBox(width: 10),
                    _fab(Ph.crosshair, () {
                      setState(_unlock);
                      _fit();
                    }),
                    const SizedBox(width: 10),
                    _fab(prefetch == null ? Ph.downloadSimple : Ph.x, prefetch == null ? _download : () => _cancel = true),
                  ],
                ),
              ),
            ))),
          ),
        ),
        // over the row: the tiles' notes side by side (one over the other when they do not
        // fit), and under them what the next tap does, with its way out
        if (tileNotes.isNotEmpty || mode != null)
          Positioned(
            left: 8 + pad.left,
            right: 8 + pad.right,
            bottom: 0,
            child: CarFoot(child: Padding(padding: EdgeInsets.only(bottom: rowAt + _fabSize + 8), child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                if (tileNotes.isNotEmpty) Wrap(spacing: 6, runSpacing: 6, children: tileNotes),
                if (tileNotes.isNotEmpty && mode != null) const SizedBox(height: 6),
                ?mode,
              ],
            ))),
          ),
      ],
    );
  }

  // link distance labels, gathered by _link and placed after everything else
  final _linkLabels = <MapLabel>[];

  // the detections' pins as the map last drew them (see _map), and FREEDRIVER's
  final _targetPins = KeptMarkers();
  final _openPins = KeptMarkers();

  // what was built last for each of the map's toggles and buttons, with what it showed
  final _kept = <String, (Object, Widget)>{};

  /// [slot]'s widget of last time while [same] (all it shows) reads as it did then, else
  /// [make]'s: the map is built again with every few sightings on a busy mesh, and its toggles
  /// and buttons were built and laid out again each time, showing the same.
  Widget _keep(String slot, Object same, Widget Function() make) {
    final k = _kept[slot];
    if (k != null && k.$1 == same) return k.$2;
    final w = make();
    _kept[slot] = (same, w);
    return w;
  }

  /// One link line: solid when both ends hear each other lately, dashed one-way or quiet;
  /// its signal and length at the middle when there is room.
  /// A link with your Recon at one end ([_YouLink]): drawn each frame from where you glide to.
  void _link(List<Polyline> lines, FleetNode a, FleetNode b, int? rssi, {required bool faded, required bool oneWay}) {
    if (isMine(a) || isMine(b)) {
      _youLinks.add(_YouLink(isMine(a) ? b : a, youFirst: isMine(a), rssi: rssi, faded: faded, oneWay: oneWay));
      return;
    }
    final (l, name) = _linkOf(LatLng(a.lat!, a.lon!), LatLng(b.lat!, b.lon!), rssi, faded: faded, oneWay: oneWay);
    lines.add(l);
    _linkLabels.add(name);
  }

  // the links with your Recon at an end, gathered by _link
  final _youLinks = <_YouLink>[];

  /// A link's line from [pa] to [pb] and its name (its signal and length) at the middle.
  static (Polyline, MapLabel) _linkOf(LatLng pa, LatLng pb, int? rssi, {required bool faded, required bool oneWay}) {
    // a failed link (not heard lately, or an end off the mesh) is grey, like the node that fell off
    final c = faded ? C.muted : C.rssi(rssi);
    final line = Polyline(
      points: [pa, pb],
      color: c.withValues(alpha: faded ? 0.35 : 0.75),
      strokeWidth: 2,
      pattern: oneWay
          ? const StrokePattern.dotted(spacingFactor: 2.2)
          : faded
          ? StrokePattern.dashed(segments: const [6, 6])
          : const StrokePattern.solid(),
    );
    final mid = LatLng((pa.latitude + pb.latitude) / 2, (pa.longitude + pb.longitude) / 2);
    final d = distM(pa.latitude, pa.longitude, pb.latitude, pb.longitude);
    return (line, MapLabel(point: mid, text: '${rssi == null ? '' : '$rssi dBm · '}${fmtDist(d)}', color: c, dot: Rect.zero, centred: true, span: pa, minSpan: 130));
  }

  /// A row of chips, each in its own cell ([mapStrip], the rows every map's stack has).
  Widget _strip(List<Widget> cells, {List<int>? flex, Key? key}) => mapStrip(cells, flex: flex, key: key);

  /// A row of the stack under the toggles (what the map is locked on, a range, a flight): as low and as
  /// narrow as its words, what can be tapped on it ([extra], the cross) as tall as it is. [tip]: more of
  /// what it means, on a long press. On a car's screen, with nothing on it but the cross, all of it is the
  /// cross's: a finger at arm's length wants more than that.
  Widget _banner(IconData icon, Color c, String text, VoidCallback clear, {Key? key, Widget? extra, String? tip}) {
    final car = CarScreen.I.on, all = car && extra == null;
    final says = Padding(
      padding: const EdgeInsets.fromLTRB(9, 4, 5, 4),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          Icon(icon, size: 12, color: c),
          const SizedBox(width: 5),
          Flexible(
            child: Text(text, maxLines: 1, overflow: TextOverflow.ellipsis, style: T.meta.copyWith(fontSize: 12, height: 1.25, color: C.text)),
          ),
        ],
      ),
    );
    final cross = car
        ? const Padding(padding: EdgeInsets.fromLTRB(8, 10, 12, 10), child: Icon(Ph.x, size: 17, color: C.silk))
        : const Padding(padding: EdgeInsets.fromLTRB(6, 5, 9, 5), child: Icon(Ph.x, size: 13, color: C.silk));
    final row = Container(
      key: key,
      decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.9), border: mapRowEdge),
      child: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          Flexible(child: tip == null ? says : Tooltip(message: tip, child: says)),
          ?extra,
          all ? cross : GestureDetector(behavior: HitTestBehavior.opaque, onTap: clear, child: cross),
        ],
      ),
    );
    return all ? GestureDetector(behavior: HitTestBehavior.opaque, onTap: clear, child: row) : row;
  }

  /// A floating note on the map.
  Widget _float(Widget child, {Key? key}) => Container(
    key: key,
    padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
    decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.9), borderRadius: BorderRadius.circular(3), border: Border.all(color: C.silkLine)),
    child: child,
  );

  /// One cell of the toggle strip: icon over a silk label, lit with an accent rule when on.
  /// The WD chip's count: the devices WD SESSION or WD ALL puts on the map, said as the wardrive
  /// map's SESSION / ALL button says it ("+" while they are still being read); none with WD off.
  /// With one kind picked, that kind's (none for INTERNET: FREEDRIVER's pins are not WD's).
  String? get _wdCount {
    final st = _wdSet;
    if (prefs.wd == 0 || st == null || prefs.kind == MapKind.internet) return null;
    return '${wdCountText(_wdOfKind ?? st.length)}${st.loading ? '+' : ''}';
  }

  Widget _chip(String l, IconData i, bool on, VoidCallback f, {int? n, String? count, bool lit = true, String? art}) => mapChip(l, i, on, f, n: n, count: count, lit: lit, art: art);

  /// One of the buttons along the bottom; [word], what it is set to under its icon (the lock's
  /// LOCK or DRIVE).
  Widget _fab(IconData i, VoidCallback f, {Color? lit, String? tip, String? word}) {
    final b = Material(
      color: C.bg.withValues(alpha: 0.9),
      shape: RoundedRectangleBorder(
        borderRadius: BorderRadius.circular(3),
        side: BorderSide(color: lit ?? C.silkLine, width: lit == null ? 1 : 2),
      ),
      clipBehavior: Clip.antiAlias,
      child: InkWell(
        onTap: f,
        child: SizedBox(
          width: _fabSize,
          height: _fabSize,
          child: word == null
              ? Icon(i, color: lit ?? C.text, size: 21)
              : Column(
                  mainAxisAlignment: MainAxisAlignment.center,
                  children: [
                    Icon(i, color: lit ?? C.text, size: 19),
                    const SizedBox(height: 2),
                    FittedBox(
                      fit: BoxFit.scaleDown,
                      child: Text(word, maxLines: 1, softWrap: false, style: T.silk.copyWith(fontSize: 9, letterSpacing: 0.6, color: lit ?? C.silk)),
                    ),
                  ],
                ),
        ),
      ),
    );
    return tip == null ? b : Tooltip(message: tip, child: b);
  }

  /// Drive in the lock's row while the map is locked on you: its wheel, a toggle, lit while the map is
  /// turned so the way you go is up with you still in the middle, else north up (still locked). The user: "there
  /// should be a button toggle so the map always advances in front of us like google maps". The lock's own
  /// button in the bottom row goes there too, and says DRIVE.
  Widget _driveToggle() {
    final on = _drive.on;
    return Tooltip(
      message: 'Drive',
      child: GestureDetector(
        behavior: HitTestBehavior.opaque,
        onTap: () {
          WdMapPrefs.I.set((p) => p.drive = !on);
          setState(() {});
        },
        child: Padding(
          padding: const EdgeInsets.symmetric(horizontal: 6, vertical: 4),
          child: Icon(on ? PhF.steeringWheel : Ph.steeringWheel, size: 15, color: on ? C.me : C.silk),
        ),
      ),
    );
  }


  /// The lock-on-me button, three steps the way a phone's map's own button goes: it shows you and
  /// keeps you centred, north up; tapped again, Drive: the map turns so the way you go is up, you
  /// still centred (drive_cam.dart; the user: "there should be a button
  /// toggle so the map always advances in front of us like google maps"); tapped once more, it
  /// lets go (you stay on the map), north up again. A new lock starts north up.
  Future<void> _lockMe() async {
    if (_lockedOnMe && !_otherLock && !_drive.on) {
      WdMapPrefs.I.set((p) => p.drive = true);
      setState(() {});
      return;
    }
    // letting go while driving, or a new lock (north up first): Drive off either way
    if (WdMapPrefs.I.drive) WdMapPrefs.I.set((p) => p.drive = false);
    final mine = _placed.values.where(isMine).firstOrNull;
    if (mine != null) {                         // your Recon is you: lock on its own marker
      setState(() {
        final on = !_lockedOnMe || _otherLock;
        _unlock();
        meOn = false;
        lockNode = on ? mine.id : null;
      });
      return;
    }
    if (meOn && meFollow) {
      setState(() => meFollow = false);
      return;
    }
    if (!meOn && (!await askLocation(context) || !mounted)) return;
    setState(() {
      _unlock();
      meOn = true;
      meFollow = true;
    });
    _sync();
  }
}

/// What the mesh puts on the MAP tab, worked out once each time it or the map changes
/// ([_MapViewState._drawnNow]): the layers under the phone's dot and over it, what their names
/// keep off, and what the toggles count.
class _Drawn {
  _Drawn({
    required this.gen,
    required this.under,
    required this.over,
    required this.keep,
    required this.namesAt,
    required this.drones,
    required this.fpv,
    required this.freedriver,
    required this.flagged,
    required this.placed,
    required this.range,
    required this.flight,
  });
  final int gen;
  final List<Widget> under, over;
  final MapKeep keep;
  final List<Rect> Function(MapCamera cam, TextScaler ts) namesAt;

  /// What the toggles count: drones, FPV finds, open networks, detections, placed nodes.
  final int drones, fpv, freedriver, flagged, placed;
  final Target? range;
  final Flight? flight;
}

/// A link with your Recon at one end: its other end ([node]), drawn from where you are
/// ([at]) as every link is ([_MapViewState._linkOf]).
class _YouLink {
  _YouLink(this.node, {required this.youFirst, required this.rssi, required this.faded, required this.oneWay});
  final FleetNode node;
  final bool youFirst, faded, oneWay;
  final int? rssi;

  LatLng get end => LatLng(node.lat!, node.lon!);

  /// Its line and its name with your end at [you] (the ends in the order they always went).
  (Polyline, MapLabel) at(LatLng you) =>
      _MapViewState._linkOf(youFirst ? you : end, youFirst ? end : you, rssi, faded: faded, oneWay: oneWay);
}

/// The Remote ID drone on the air when FPV find [d] was heard (seen within [fpvRidWindowS]
/// of it), the nearest in time: possibly the same drone. Null when none was.
Drone? fpvRidMatch(FpvDet d, Iterable<Drone> drones) {
  Drone? best;
  var bd = double.infinity;
  for (final r in drones) {
    if (r.last < d.ts - fpvRidWindowS || r.first > d.ts + fpvRidWindowS) continue;
    final dt = r.last < d.ts ? d.ts - r.last : (r.first > d.ts ? r.first - d.ts : 0.0);
    if (dt < bd) {
      bd = dt;
      best = r;
    }
  }
  return best;
}

const fpvRidWindowS = 60.0;

/// A map marker drawn from the board's silkscreen art (assets/art/marker-*.png, made by
/// tool/make_markers.py), the same on every map: the Mavic for drones (tool/make_mavic_marker.py), the mushroom skull for mesh nodes, the
/// spider for detections, the groundhog for Flock cameras, the raccoon for the device being
/// hunted, the mason jar for captures. A thin
/// dark outline (the shape stamped 1.5 px out all round) keeps it readable on any tiles.
class ArtPin extends StatelessWidget {
  const ArtPin(this.art, this.color, {super.key, this.size = 24, this.deg = 0});
  final String art;
  final Color color;
  final double size, deg;
  static const quad = 'assets/art/marker-quad.png', skull = 'assets/art/marker-skull.png',
      spider = 'assets/art/marker-spider.png', marmot = 'assets/art/marker-marmot.png',
      raccoon = 'assets/art/marker-raccoon.png', squirrel = 'assets/art/marker-squirrel.png',
      jar = 'assets/art/marker-jar.png', hawk = 'assets/art/marker-hawk.png',
      bear = 'assets/art/marker-bear.png', mavic = 'assets/art/marker-mavic.png', car = 'assets/art/marker-car.png',
      bigfoot = senseArt; // someone a mesh sensor sees, and a node's own pick (Settings, map_layers.dart meIcons)

  /// The board's art for a detected device: the raccoon while the Recon hunts it, the quad
  /// for a drone, the groundhog for a Flock camera, else the spider (it felt the web). The
  /// main MAP tab passes [hunt] false: no hunt shows there (the user: "No.fox on main map"),
  /// the hunted device keeps its own art; the hunt has its foxhunt map.
  static String forDevice({String mac = '', String type = '', String descr = '', String name = '', bool hunt = true}) {
    final fox = Board.I.ctl.foxTarget;
    if (hunt && fox.isNotEmpty && mac.toUpperCase() == fox) return raccoon;
    if ((type.toUpperCase() == 'RID' || descr.toUpperCase().startsWith('DRONE')) && !dsPing(descr)) return mavic;
    if ('$type $descr $name'.toLowerCase().contains('flock')) return marmot;
    return spider;
  }

  static IconData _iconFor(String a) => switch (a) {
    marmot => Ph.camera,
    mavic || quad => Ph.drone,
    raccoon => Ph.crosshair,
    hawk => Ph.navigationArrow,
    skull => Ph.cpu,
    jar => Ph.fileArchive,
    bigfoot => Ph.userFocus,
    car => Ph.car,
    bear => Ph.mapPin,
    squirrel => Ph.wifiHigh,
    spider => Ph.broadcast,
    'assets/art/fpv.png' => Ph.videoCamera,
    _ => Ph.broadcast,
  };

  @override
  Widget build(BuildContext context) {
    final d = size.clamp(18.0, 38.0);
    final pin = Container(
      width: d,
      height: d,
      decoration: BoxDecoration(
        color: C.bg.withValues(alpha: 0.92),
        shape: BoxShape.circle,
        border: Border.all(color: color, width: 1.8),
        boxShadow: [
          BoxShadow(color: Colors.black.withValues(alpha: 0.45), blurRadius: 4, offset: const Offset(0, 1)),
        ],
      ),
      child: Center(
        child: Icon(_iconFor(art), size: d * 0.56, color: color),
      ),
    );
    return deg == 0 ? pin : Transform.rotate(angle: deg * math.pi / 180, child: pin);
  }
}

/// A live drone or pilot (heard within the stale-out): a green ring round its marker, as in
/// drone-mesh-mapper; it goes once the drone falls quiet.
class LiveRing extends StatelessWidget {
  const LiveRing({super.key, required this.child, this.on = true, this.size = 40});
  final Widget child;
  final bool on;
  final double size;
  @override
  Widget build(BuildContext context) => on
      ? Stack(
          alignment: Alignment.center,
          children: [
            Container(
              width: size,
              height: size,
              decoration: BoxDecoration(shape: BoxShape.circle, border: Border.all(color: C.green, width: 2.5)),
            ),
            child,
          ],
        )
      : child;
}

/// A drone's heading as its Remote ID sent it (degrees from north), null when it sent none.
double? droneHeading(Drone d) {
  final h = d.hdg;
  return h == null || h < 0 || h > 360 ? null : h % 360;
}

/// Which way a drone's pilot is walking (degrees from north), from its track: Remote ID sends
/// where the pilot is, never which way they face. From where they were at least [walkM] back to
/// where they are now, walked within [walkS], their last step within [walkS] of the drone's last
/// report. Null while they stand, or when the track has no times.
double? pilotCourse(Drone d, {double walkM = 8, double walkS = 30}) {
  final pt = d.raw['ptrack'];
  if (pt is! List || pt.length < 2) return null;
  // [[ts, lat, lon], ...] (local_mesh.dart); a track of bare points has no times to go by
  (double, double, double)? at(int i) => switch (pt[i]) {
    [final num t, final num la, final num lo, ...] => (t.toDouble(), la.toDouble(), lo.toDouble()),
    _ => null,
  };
  final last = at(pt.length - 1);
  if (last == null || d.last - last.$1 > walkS) return null;
  final to = LatLng(last.$2, last.$3);
  for (var i = pt.length - 2; i >= 0; i--) {
    final p = at(i);
    if (p == null || last.$1 - p.$1 > walkS) return null;
    final from = LatLng(p.$2, p.$3);
    if (const Distance().distance(from, to) >= walkM) return bearingDeg(from, to);
  }
  return null;
}

/// The middle of a cone [inner] px out from [at] on the screen, pointing [deg] there (the map's
/// turn added): what the names on a map keep off ([Coned]).
Rect coneRect(Offset at, double deg, double inner) {
  final a = deg * math.pi / 180, r = inner + HeadingCone.coneLen / 2;
  return Rect.fromCircle(center: at + Offset(math.sin(a) * r, -math.cos(a) * r), radius: HeadingCone.coneLen / 2 + 1);
}

/// What the names on a map keep off for [d]'s cones, where they point now (MapKeep.more): its
/// marker and its pilot's drawn on their own points (not the live layer's, live_drones.dart).
List<void Function(ScreenPoints on, Keepout k)> coneKeeps(Drone d) {
  final h = d.hasPos ? droneHeading(d) : null, c = d.hasPilot ? pilotCourse(d) : null;
  return [
    if (h != null) (on, k) => k.marks.add(coneRect(on.of(LatLng(d.lat!, d.lon!)), h + on.cam.rotation, Coned.droneInner)),
    if (c != null) (on, k) => k.marks.add(coneRect(on.of(LatLng(d.plat!, d.plon!)), c + on.cam.rotation, Coned.pilotInner)),
  ];
}

/// A drone or its pilot with a cone the way it goes, as your own icon has yours ([MeDot],
/// [HeadingCone]; the user: "also heading like on our icon per pilot and drone"): out from
/// [inner] px off its middle, clear of its picture, turned with the map (its marker is kept
/// upright on screen). Solid for the drone's own Remote ID heading ([droneHeading]), an outline
/// for its pilot's way while walking ([pilotCourse]), as yours is for your GPS's course. No way
/// known ([deg] null): the mark alone.
class Coned extends StatelessWidget {
  const Coned({super.key, required this.deg, required this.color, required this.inner, required this.child, this.solid = true});
  final double? deg;
  final Color color;
  final double inner;
  final bool solid;
  final Widget child;

  /// The cone's base off a drone's middle (its 32 px picture, 3 px clear) and off a pilot's (its
  /// 24 px pin).
  static const droneInner = 19.0, pilotInner = 15.0;

  @override
  Widget build(BuildContext context) {
    final h = deg;
    final turn = h == null ? 0.0 : MapCamera.maybeOf(context)?.rotation ?? 0;
    // (the cone's tip reaches past the marker's box: not clipped to it)
    return Stack(
      alignment: Alignment.center,
      clipBehavior: Clip.none,
      children: [
        child,
        if (h != null) IgnorePointer(child: CustomPaint(size: const Size.square(44), painter: HeadingCone(h + turn, solid: solid, color: color, inner: inner))),
      ],
    );
  }
}

/// The pilot's position.
class PilotPin extends StatelessWidget {
  const PilotPin({super.key, this.color = C.orange});
  final Color color; // its drone's color when one was picked
  @override
  Widget build(BuildContext context) => Container(
    width: 24,
    height: 24,
    decoration: BoxDecoration(
      color: C.bg,
      shape: BoxShape.circle,
      border: Border.all(color: color, width: 2),
    ),
    child: Icon(PhF.user, size: 13, color: color),
  );
}

Future<void> _showRidesSheet(BuildContext context) async {
  final sessions = Wardrive.I.sessions.values.toList()..sort((a, b) => b.start.compareTo(a.start));
  await showModalBottomSheet<void>(
    context: context,
    backgroundColor: C.panel,
    isScrollControlled: true,
    shape: const RoundedRectangleBorder(borderRadius: BorderRadius.vertical(top: Radius.circular(8))),
    builder: (ctx) => SafeArea(
      child: ConstrainedBox(
        constraints: BoxConstraints(maxHeight: MediaQuery.sizeOf(ctx).height * 0.72),
        child: Padding(
          padding: const EdgeInsets.fromLTRB(16, 14, 16, 16),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Row(
                children: [
                  Text('Recorded rides', style: T.h2),
                  const Spacer(),
                  IconButton(
                    icon: const Icon(Ph.x, size: 18, color: C.muted),
                    onPressed: () => Navigator.of(ctx).pop(),
                  ),
                ],
              ),
              const SizedBox(height: 6),
              if (sessions.isEmpty)
                Padding(
                  padding: const EdgeInsets.symmetric(vertical: 28),
                  child: Text(
                    'No recorded rides yet. Start Tracking on the Track tab to log GPS points and detections.',
                    textAlign: TextAlign.center,
                    style: T.body.copyWith(color: C.muted),
                  ),
                )
              else
                Flexible(
                  child: ListView.separated(
                    shrinkWrap: true,
                    itemCount: sessions.length,
                    separatorBuilder: (_, _) => const Divider(height: 1, color: C.line),
                    itemBuilder: (_, i) {
                      final s = sessions[i];
                      final mins = (s.duration / 60).round();
                      final meta = '${s.size} devices · ${s.sightings} sightings · ${mins}m${s.ended ? '' : ' (active)'}';
                      return Padding(
                        padding: const EdgeInsets.symmetric(vertical: 10),
                        child: Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text(s.label, style: T.item),
                            const SizedBox(height: 2),
                            Text(meta, style: T.meta),
                            const SizedBox(height: 8),
                            Row(
                              children: [
                                Expanded(
                                  child: Btn(
                                    'WiGLE CSV',
                                    icon: Ph.fileCsv,
                                    expand: true,
                                    onTap: () async {
                                      Navigator.of(ctx).pop();
                                      await exportWigle(context, session: s.id);
                                    },
                                  ),
                                ),
                                const SizedBox(width: 8),
                                Expanded(
                                  child: Btn(
                                    'KML',
                                    icon: Ph.mapTrifold,
                                    expand: true,
                                    onTap: () async {
                                      Navigator.of(ctx).pop();
                                      try {
                                        final path = await Wardrive.I.exportWardrive(WdOut.kml, session: s.id);
                                        await shareFile(path, subject: s.label, sub: 'Wardrive');
                                      } catch (e) {
                                        App.I.m.toast('KML export failed: $e');
                                      }
                                    },
                                  ),
                                ),
                              ],
                            ),
                          ],
                        ),
                      );
                    },
                  ),
                ),
            ],
          ),
        ),
      ),
    ),
  );
}

