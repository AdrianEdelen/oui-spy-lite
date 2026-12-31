// Live drones on the map, truthful and smooth: a drone and its pilot are drawn only where
// the drone said they are. A new fix is not a snap: the marker glides from where it was
// drawn to the new fix over [glideS] and then sits exactly on it. Nothing is guessed
// ahead; when reports stop the marker stays on the last fix and its tag says how old it is.
// A fix far from the drawn spot (a new drone, a wild reading) is taken at once.
//
// Stale-out as drone-mesh-mapper does it: a drone is live while it was heard within the
// stale-out ([droneLiveS], 1 min unless set): the drone and its pilot wear a green ring and
// their tracks are drawn; the second it stales out the drone, its pilot and both tracks go
// together (checked every second here, not when the map next rebuilds).
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';

import '../data/car_screen.dart' show CarScreen;
import '../data/model.dart';
import '../main.dart';
import '../theme.dart';
import 'car_lines.dart' show lineLayer;
import 'common.dart' show dur;
import 'drones_view.dart' show DroneDetail;
import 'heard_here.dart';
import 'held_layer.dart';
import 'map_layers.dart';
import 'map_view.dart' show ArtPin, Coned, LiveRing, PilotPin, coneRect, droneColor, droneHeading, pilotColor, pilotCourse, trackLines, trackPiece;
import 'wd_flag.dart' show RedLabel, redLabelMarkers;

/// How long a marker takes to glide onto a new fix (s).
const glideS = 0.2;

/// A jump this long (m) is taken at once.
const _snapM = 250.0;

/// A fix older than this (s) shows its age on the tag (drone-mesh-mapper's "broadcasting
/// now" is 5 s). The green rings stay while the drone is live (heard within [droneLiveS]):
/// a report every few seconds through the Recon is still a drone in the air.
const _staleS = 5.0;

/// One marker's glide: from where it was drawn to the fix, started at [at].
class Glide {
  Glide(this.from, this.to, this.at);
  LatLng from, to;
  double at;

  /// Where it is drawn at [now]: on the fix once the glide is over.
  LatLng pos(double now) {
    final k = ((now - at) / glideS).clamp(0.0, 1.0);
    if (k >= 1) return to;
    return LatLng(from.latitude + (to.latitude - from.latitude) * k, from.longitude + (to.longitude - from.longitude) * k);
  }

  bool moving(double now) => now - at < glideS;

  /// A new fix: glide to it from where the marker is now (or jump, when far).
  void retarget(LatLng fix, double now) {
    if (fix == to) return;
    final cur = pos(now);
    from = const Distance()(cur, fix) > _snapM ? fix : cur;
    to = fix;
    at = now;
  }
}

class LiveDrones extends StatefulWidget {
  const LiveDrones({super.key, required this.drones, required this.now, required this.onTap, this.hidden = const {}, this.marked = const {}, this.avoid, this.keep});

  /// The live drones to draw, with their tracks and their pilots' tracks. One that stales out
  /// is dropped at once, tracks and all.
  final List<Drone> drones;
  final double Function() now;
  final void Function(Drone) onTap;

  /// Drones whose tracks are switched off (their card's TRACK): the drone is still drawn.
  final Set<String> hidden;

  /// Drones (heard_here.dart droneKey) whose detection location the map marks itself (a wardrive
  /// flag, a detection map pin), at that spot: their mark and box are not drawn here again (one
  /// a drone), their dashed line from it is, to the drone's marker as it glides.
  final Map<String, LatLng> marked;

  /// What the map's other layers put down on the screen as it is now (the flags' rings and boxes:
  /// wd_flag.dart wdFlagAvoid), which the drones' tags and boxes keep clear of.
  final List<Rect> Function(MapCamera cam, TextScaler ts)? avoid;

  /// What the map draws, which the drones' names keep off as well ([MapKeep]): its marks, lines
  /// and dots.
  final MapKeep? keep;
  @override
  State<LiveDrones> createState() => _LiveDronesState();
}

class _LiveDronesState extends State<LiveDrones> {
  final _drone = <String, Glide>{}, _pilot = <String, Glide>{};
  Timer? _t;
  int _sec = 0;
  bool _gliding = false;

  // the next moment one of these drones goes quiet ([droneLiveS]) or off the maps ([droneShownS]):
  // nothing else would build the maps again then (no report comes), and their own layers (a
  // detection location's line and its end mark, the drones' count) would stay as they were
  double? _dueAt;

  static double get _wall => clockNow();

  @override
  void initState() {
    super.initState();
    _t = Timer.periodic(const Duration(milliseconds: 40), (_) {
      if (!mounted) return;
      final due = _dueAt;
      if (due != null && widget.now() >= due) {
        _dueAt = null;
        App.I.m.changed(); // every map and count that goes by it, built again now
      }
      final now = _wall;
      // redraw while something glides, and once a second for the age tags
      final glide = _drone.values.any((g) => g.moving(now)) || _pilot.values.any((g) => g.moving(now));
      final sec = now.floor();
      // and once more as a glide ends: the drone (and the line to it) on its fix exactly, not
      // where the glide's last frame left it, short of it, until the next second
      if (glide || _gliding || sec != _sec) {
        _gliding = glide;
        _sec = sec;
        setState(() {});
      }
    });
  }

  @override
  void dispose() {
    _t?.cancel();
    super.dispose();
  }

  void _sync(double now, List<Drone> drones) {
    final keep = <String>{};
    for (final d in drones) {
      keep.add(d.mac);
      if (d.hasPos) {
        final f = LatLng(d.lat!, d.lon!);
        (_drone[d.mac] ??= Glide(f, f, now - glideS)).retarget(f, now);
      }
      if (d.hasPilot) {
        final f = LatLng(d.plat!, d.plon!);
        (_pilot[d.mac] ??= Glide(f, f, now - glideS)).retarget(f, now);
      }
    }
    _drone.removeWhere((k, _) => !keep.contains(k));
    _pilot.removeWhere((k, _) => !keep.contains(k));
  }

  @override
  Widget build(BuildContext context) {
    final now = _wall, t = widget.now();
    // live while heard within its stale-out (a green ring round it and its pilot); quiet past that
    // (faded, how long ago it was heard on its tag) until its hold is over, so a gap in its
    // reports does not take it off and put it back; gone then, without waiting for the map
    final drones = [
      for (final d in widget.drones)
        if (t - d.last < droneShownS) d,
    ];
    _sync(now, drones);
    double? due;
    for (final d in drones) {
      for (final b in [d.last + droneLiveS, d.last + droneShownS]) {
        if (b > t && (due == null || b < due)) due = b;
      }
    }
    _dueAt = due;
    final mk = <Marker>[];
    // the drone's track and its pilot's (dashed), bright while it is live, faded while quiet
    final tracks = [
      for (final d in drones)
        if (!widget.hidden.contains(d.mac)) (d.mac, TrackPieces.of(d, live: t - d.last < droneLiveS)),
    ];
    final lines = <Polyline>[];
    final heard = <RedLabel>[]; // each drone's detection location's one box
    final droneTags = <_Tag>[]; // their names, placed by _DroneTags
    final pilots = <_Pilot>[]; // drawn by _DroneTags: one too close to its drone is moved clear of it
    final marks = <(LatLng, double)>[]; // what the names keep off besides the lines: rings, dots
    final cones = <(LatLng, double, double)>[]; // and the drones' cones: where, which way, how far out
    for (final d in drones) {
      final dp = _drone[d.mac]?.pos(now), pp = _pilot[d.mac]?.pos(now);
      final age = t - d.last;
      final live = age < droneLiveS; // a green ring round it and its pilot; quiet past it, faded
      final old = age >= _staleS ? ' · ${dur(age)} ago' : '';
      final dc = droneColor(d, live: live), pc = live ? pilotColor(d) : pilotColor(d).withValues(alpha: 0.6);
      if (dp != null && pp != null) {
        lines.add(Polyline(points: [pp, dp], color: pilotColor(d).withValues(alpha: 0.6), strokeWidth: 1.4, pattern: const StrokePattern.dotted(spacingFactor: 2)));
      }
      // where this flight's path begins (its first fix heard), in the drone's colour
      final tr = d.raw['track'] ?? d.raw['rtrack'];
      if (!widget.hidden.contains(d.mac) && tr is List && tr.length > 1 && tr.first is List && (tr.first as List).length >= 2) {
        final f = tr.first as List;
        double at(int i) => (f[i] as num).toDouble();
        final first = f.length >= 3 ? LatLng(at(1), at(2)) : LatLng(at(0), at(1));
        marks.add((first, 6));
        mk.add(
          Marker(
            point: first,
            width: 12,
            height: 12,
            child: IgnorePointer(
              child: DecoratedBox(
                decoration: BoxDecoration(color: droneColor(d, live: true), shape: BoxShape.circle, border: Border.all(color: C.bg, width: 2)),
              ),
            ),
          ),
        );
      }
      // where the phone's own board first detected this flight from (the car, on a drive): the
      // detection location in hot pink, not the drone (it was never there), a dashed line to where
      // the drone was and the range to it
      final spot = widget.marked[d.mac.toUpperCase()];
      if (spot != null) {
        // its detection location is the map's (a flag, a pin): the line from it is drawn here, to
        // the marker where it is now, never to where the drone was when the map was last built
        final to = dp ?? (d.hasPos ? LatLng(d.lat!, d.lon!) : null);
        if (to != null) lines.add(heardLine(spot, to));
      }
      final hd = widget.hidden.contains(d.mac) || spot != null ? null : heardOf(App.I.m, d);
      if (hd != null) {
        // a tap on the mark or its box: its card, what the pink mark means and the drone then;
        // its line ends at the drone's own marker, the range measured to it
        void card() => showDetectionCard(context, mac: d.mac, at: hd.at, ts: hd.ts, drone: hd.drone);
        final to = dp ?? (d.hasPos ? LatLng(d.lat!, d.lon!) : null);
        if (to != null) lines.add(heardLine(hd.at, to));
        mk.add(heardMarker(hd.at, onTap: card));
        marks.add((hd.at, 18));
        heard.add(detLocLabel(hd.at, d.label, d.hasPos ? LatLng(d.lat!, d.lon!) : null, card));
      }
      if (pp != null) {
        pilots.add((
          key: 'p${d.mac}',
          pilot: pp,
          drone: dp,
          rd: live ? 21 : 17, // its drone's live ring, else its picture
          rp: live ? 17 : 13, // its own live ring, else its pin
          live: live,
          course: pilotCourse(d),
          color: pc,
          text: d.pilotDist == null ? 'PILOT' : 'PILOT ${fmtDist(d.pilotDist!.toDouble())}',
          onTap: () => widget.onTap(d),
        ));
      }
      if (dp != null) {
        mk.add(
          Marker(
            point: dp,
            width: 44,
            height: 44,
            child: GestureDetector(
              onTap: () => widget.onTap(d),
              // live: a green ring round it (and its pilot), as in drone-mesh-mapper
              // turned to its heading when it sends one (the map's own turn added: the marker
              // itself is kept upright on screen)
              // and its cone the way it goes, solid (its own Remote ID heading)
              child: Coned(
                deg: droneHeading(d),
                color: dc,
                inner: Coned.droneInner,
                child: live ? LiveRing(child: _Turned(hdg: d.hdg, color: dc)) : _Turned(hdg: d.hdg, color: dc),
              ),
            ),
          ),
        );
        marks.add((dp, live ? 21 : 17));
        if (droneHeading(d) case final h?) cones.add((dp, h, Coned.droneInner));
        droneTags.add((key: 'd${d.mac}', p: dp, shift: Offset.zero, r: live ? 21 : 17, text: '${d.label}$old', color: dc, onTap: () => widget.onTap(d), always: true));
      }
    }
    // the tracks under the lines from each pilot to its drone, as they were drawn in one layer
    return Stack(
      children: [
        HeldLayer(child: TrackLayers(tracks)),
        lineLayer(lines),
        MarkerLayer(rotate: true, markers: mk),
        // the pilots, and the drones' names first (they get the room), then their pilots', then
        // the detection location boxes: never over one another, a mark, a line or the map's other
        // names
        _DroneTags(
          droneTags,
          pilots: pilots,
          heard: heard,
          avoid: widget.avoid,
          keep: widget.keep,
          marks: marks,
          cones: cones,
          lines: [
            ...lines,
            for (final (_, tp) in tracks) ...tp.lines,
          ],
        ),
      ],
    );
  }
}

/// Points in a piece of a drone's track ([TrackPieces]).
const trackPieceN = 512;

/// A drone's tracks as the maps draw them, kept with its record: its own in pieces of
/// [trackPieceN] points (and the next piece's first, so they join), each piece's lines made once
/// and kept while its points are the very same ones. A fix on the end makes only the last piece
/// again; one that came late, only the pieces it went in among (local_mesh.dart puts it in a new
/// list: a track that grows in place only ever grows on its end); and the layers of the pieces
/// that stay the same ([TrackLayers]) keep where they worked them out to be on the map: a drone
/// heard ten times a second on a track of 20000 points projects one piece's points for each fix,
/// not all of them. While the drone is live its seen runs' dark edges are lines of their own
/// ([trackPiece] outline), drawn under all of its pieces' lines, so they join as one line does;
/// quiet (faded, its track the same from then on), its track is one piece, each line with its
/// own edge. Its pilot's track (dashed) is one piece: a pilot seldom moves.
class TrackPieces {
  TrackPieces._();
  static final _of = Expando<TrackPieces>('track pieces');

  /// [d]'s, bright while it is [live], faded while quiet.
  static TrackPieces of(Drone d, {required bool live}) => (_of[d.raw] ??= TrackPieces._())._update(d, live);

  /// Its pilot's track's lines.
  List<Polyline> pilot = const [];

  /// Its own track's pieces, oldest first: each one's dark edges ([under]) and its lines ([over]).
  List<({List<Polyline> under, List<Polyline> over})> pieces = const [];

  /// Every line on the map (what the names keep off): its pilot's and its own.
  Iterable<Polyline> get lines sync* {
    yield* pilot;
    for (final p in pieces) {
      yield* p.over;
    }
  }

  _Was? _trackWas, _pilotWas;
  Object? _style;
  var _made = <({List<Object?> pts, List<bool> unseen})>[];

  static bool _unseen(Object? p) => p is List && p.length > 5 && p[5] == 1;

  // a track as it was when its lines were made: the list, its length, its last point and that
  // point's mark, the colour (the same, nothing in it changed: it only grows on its end)
  static _Was _was(Object? tr, Color c, bool live) => (tr, tr is List ? tr.length : -1, tr is List && tr.isNotEmpty ? tr.last : null, tr is List && tr.isNotEmpty && _unseen(tr.last), c, live);

  TrackPieces _update(Drone d, bool live) {
    final pt = d.raw['ptrack'], pc = pilotColor(d).withValues(alpha: 0.85);
    final pw = _was(pt, pc, live);
    if (pw != _pilotWas) {
      _pilotWas = pw;
      pilot = trackLines(pt, pc, width: 2.5, pattern: StrokePattern.dashed(segments: const [6, 5]));
    }
    final tr = d.raw['track'] ?? d.raw['rtrack'], c = droneColor(d, live: live);
    final tw = _was(tr, c, live), prev = _trackWas;
    if (tw == prev) return this;
    _trackWas = tw;
    if (tr is! List || tr.length < 2) {
      pieces = const [];
      _made = [];
      return this;
    }
    // quiet: the whole track in one piece, as one layer draws it
    final per = live ? trackPieceN : tr.length;
    // the pieces made last time, in the same colour: each one kept while its points are the same
    final had = _style == (c, live) ? _made : const <({List<Object?> pts, List<bool> unseen})>[];
    _style = (c, live);
    final was = pieces, made = <({List<Object?> pts, List<bool> unseen})>[];
    final out = <({List<Polyline> under, List<Polyline> over})>[];
    // grown on its end only (the same list, its last point of before where it was, as it was):
    // the pieces before the last one of before are the same ones, not looked through again
    var sure = 0;
    if (prev != null && live && had.isNotEmpty && identical(prev.$1, tr) && prev.$2 >= 2 && tr.length > prev.$2 && identical(tr[prev.$2 - 1], prev.$3) && _unseen(tr[prev.$2 - 1]) == prev.$4) {
      sure = (prev.$2 - 2) ~/ per;
    }
    for (var k = 0, a = 0; a < tr.length - 1; k++, a += per) {
      final b = math.min(a + per, tr.length - 1);
      if (k < sure && k < had.length && k < was.length) {
        made.add(had[k]);
        out.add(was[k]);
        continue;
      }
      final h = k < had.length && k < was.length ? had[k] : null;
      var same = h != null && h.pts.length == b - a + 1;
      for (var j = 0; same && j <= b - a; j++) {
        same = identical(tr[a + j], h!.pts[j]) && _unseen(tr[a + j]) == h.unseen[j];
      }
      if (same) {
        made.add(h!);
        out.add(was[k]);
        continue;
      }
      made.add((pts: tr.sublist(a, b + 1), unseen: [for (var j = a; j <= b; j++) _unseen(tr[j])]));
      out.add(trackPiece(tr, a, b, c, border: true, outline: live));
    }
    _made = made;
    pieces = out;
    return this;
  }
}

typedef _Was = (Object?, int, Object?, bool, Color, bool);

/// Drones' tracks on a map ([TrackPieces], each drone's by its MAC): the pilots' under the
/// drones', each drone's dark edges under all of its lines, its pieces in layers a new fix leaves
/// as they are but the last: the last piece a layer of its own, the ones before it in layers of
/// 1, 2, 4, 8 ... pieces (the oldest the biggest; a layer of 2^k pieces is made again once every
/// 2^k pieces). A layer whose lines are the very same ones is the very same layer, which keeps
/// where it worked them out to be on the map.
class TrackLayers extends StatefulWidget {
  const TrackLayers(this.tracks, {super.key});
  final List<(String, TrackPieces)> tracks;

  @override
  State<TrackLayers> createState() => _TrackLayersState();
}

class _TrackLayersState extends State<TrackLayers> {
  var _was = <Object, (List<Polyline>, Widget)>{};
  var _now = <Object, (List<Polyline>, Widget)>{};
  bool? _car;

  void _layer(List<Widget> out, Object key, List<Polyline> ls) {
    if (ls.isEmpty) return;
    final w = _was[key];
    var same = w != null && w.$1.length == ls.length;
    for (var i = 0; same && i < ls.length; i++) {
      same = identical(w!.$1[i], ls[i]);
    }
    final l = same ? w!.$2 : lineLayer(ls, key: ValueKey(key));
    _now[key] = (ls, l);
    out.add(l);
  }

  // [ps] (one drone's pieces' lines, oldest first) in layers: the ones before the last in runs of
  // 2^k from the oldest (as the bits of their count), the last on its own
  void _pieces(List<Widget> out, Object key, List<List<Polyline>> ps) {
    if (ps.isEmpty) return;
    final m = ps.length - 1;
    var at = 0;
    for (var b = m == 0 ? 0 : 1 << (m.bitLength - 1); b > 0; b >>= 1) {
      if (m & b == 0) continue;
      _layer(out, (key, at, b), [for (var i = at; i < at + b; i++) ...ps[i]]);
      at += b;
    }
    _layer(out, (key, m, 0), ps[m]);
  }

  @override
  Widget build(BuildContext context) {
    final out = <Widget>[];
    // (drawn another way on a car's screen: car_lines.dart)
    if (_car != CarScreen.I.on) _was.clear();
    _car = CarScreen.I.on;
    _layer(out, 'pilots', [for (final (_, t) in widget.tracks) ...t.pilot]);
    for (final (mac, t) in widget.tracks) {
      _pieces(out, ('under', mac), [for (final p in t.pieces) p.under]);
    }
    for (final (mac, t) in widget.tracks) {
      _pieces(out, ('over', mac), [for (final p in t.pieces) p.over]);
    }
    // what was not asked for again is let go
    final was = _was;
    _was = _now;
    _now = was..clear();
    return Stack(children: out);
  }
}

/// A live drone's art turned to its heading on the screen: its heading and the map's own turn
/// (the marker itself is kept upright). Only this follows the camera: a zoom moves the drones
/// with their layer and builds none of them again at each frame.
class _Turned extends StatelessWidget {
  const _Turned({required this.hdg, required this.color});
  final double? hdg;
  final Color color;
  @override
  Widget build(BuildContext context) => ArtPin(ArtPin.mavic, color, size: 32, deg: hdg == null ? 0 : hdg! + MapCamera.of(context).rotation);
}

/// Every live drone on a map, until it stales out: its track and its pilot's, and the drone
/// and its pilot gliding with a green ring round each, as the Map tab draws them, for the
/// other maps (Detect, Wardrive). A tap opens the drone. The Tracks chip is where you drove:
/// a drone's tracks do not follow it.
class LiveDroneOverlay extends StatelessWidget {
  const LiveDroneOverlay({super.key, this.marked = const {}, this.avoid, this.keep});

  /// Drones whose detection location the map marks itself, and where (LiveDrones.marked).
  final Map<String, LatLng> marked;

  /// What the map's other layers put down, kept clear of (LiveDrones.avoid).
  final List<Rect> Function(MapCamera cam, TextScaler ts)? avoid;

  /// What the map draws, kept off (LiveDrones.keep).
  final MapKeep? keep;
  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: App.I.m,
    builder: (context, _) {
      final m = App.I.m, now = m.now;
      final live = [
        for (final d in m.drones.values)
          if (now - d.last < droneShownS && (d.hasPos || d.hasPilot)) d,
      ];
      if (live.isEmpty) return const SizedBox.shrink();
      return LiveDrones(
        drones: live,
        now: () => App.I.m.now,
        onTap: (d) => Navigator.of(context).push(MaterialPageRoute(builder: (_) => DroneDetail(mac: d.mac))),
        marked: marked,
        avoid: avoid,
        keep: keep,
      );
    },
  );
}

/// A drone's or its pilot's name on the map: the marker it names ([p]; its mark's centre [shift]
/// from it on the screen, a pilot moved clear of its drone; the ring round it [r]), its words,
/// colour and tap. A drone's is always shown ([always]); a pilot's waits for room, as the
/// detections' names do.
typedef _Tag = ({String key, LatLng p, Offset shift, double r, String text, Color color, VoidCallback onTap, bool always});

/// A drone's pilot: where it is ([pilot]) and its drone ([drone]), their rings ([rp], [rd]), the
/// way it walks ([course], its cone), its colour, its name and tap.
typedef _Pilot = ({String key, LatLng pilot, LatLng? drone, double rd, double rp, bool live, double? course, Color color, String text, VoidCallback onTap});

/// Where a pilot's ring goes on the screen: on its point ([pp]), or, when it would sit on its
/// drone's ring ([dp]; the rings [rd] and [rp]), moved out along the line from the drone until
/// the two are clear, a short leader running back to its point. Both whole, apart.
Offset pilotSpot(Offset? dp, Offset pp, double rd, double rp) {
  if (dp == null) return pp;
  final v = pp - dp, d = v.distance, need = rd + rp + 4;
  if (d >= need) return pp;
  final u = d < 0.5 ? const Offset(0.7071, 0.7071) : v / d;
  return dp + u * need;
}

/// The live drones as what the names on a map keep off (MapKeep.more), where they stand (not
/// where a glide has them for a moment): each drone's ring, its pilot's (moved clear of the drone
/// as LiveDrones draws it), the start of its path, the detection location it marks itself, and
/// their lines.
void Function(ScreenPoints on, Keepout k) liveDronesKeep(Iterable<Drone> drones, {Map<String, LatLng> marked = const {}, Set<String> hidden = const {}}) =>
    (on, k) {
      final m = App.I.m, t = m.now;
      for (final d in drones) {
        if (t - d.last >= droneShownS) continue;
        final live = t - d.last < droneLiveS;
        final rd = live ? 21.0 : 17.0, rp = live ? 17.0 : 13.0;
        final dp = d.hasPos ? on.of(LatLng(d.lat!, d.lon!)) : null;
        if (dp != null) k.marks.add(Rect.fromCircle(center: dp, radius: rd + 1));
        // their cones ([Coned]), where they point now
        if (dp != null && droneHeading(d) != null) k.marks.add(coneRect(dp, droneHeading(d)! + on.cam.rotation, Coned.droneInner));
        if (d.hasPilot) {
          final pp = on.of(LatLng(d.plat!, d.plon!)), q = pilotSpot(dp, pp, rd, rp);
          k.marks.add(Rect.fromCircle(center: q, radius: rp + 1));
          if (pilotCourse(d) case final c?) k.marks.add(coneRect(q, c + on.cam.rotation, Coned.pilotInner));
          if (q != pp) {
            k.lines.add(pp, q);
            k.marks.add(Rect.fromCircle(center: pp, radius: 3));
          }
          if (dp != null) k.lines.add(pp, dp);
        }
        if (!hidden.contains(d.mac)) {
          k.ask(LinesAsk(on, TrackPieces.of(d, live: live).lines, k.view));
          final tr = d.raw['track'] ?? d.raw['rtrack'];
          if (tr is List && tr.length > 1 && tr.first is List && (tr.first as List).length >= 2) {
            final f = tr.first as List;
            double at(int i) => (f[i] as num).toDouble();
            k.marks.add(Rect.fromCircle(center: on.of(f.length >= 3 ? LatLng(at(1), at(2)) : LatLng(at(0), at(1))), radius: 6));
          }
        }
        final spot = marked[d.mac.toUpperCase()];
        if (spot != null) {
          if (dp != null) k.lines.add(on.of(spot), dp);
        } else if (!hidden.contains(d.mac)) {
          final hd = heardOf(m, d);
          if (hd != null) {
            final a = on.of(hd.at);
            k.marks.add(Rect.fromCircle(center: a, radius: 18));
            if (dp != null) k.lines.add(a, dp);
          }
        }
      }
    };

/// Where each tag goes on the map as it is now ([cam], at the reader's text size [ts]): under its
/// marker, else over it, right of it, left of it, then at its corners (the side it had last time
/// first, [sides], so a hovering drone's tag does not hop from side to side); inside the map, clear
/// of every marker's ring, of [avoid], of the tags put down before it and of the map's marks
/// ([keep]), and of its lines and dots too wherever there is such a place. A drone's with none of
/// those free goes a step further out, or, in a crowd with no room there either, where it lies on the
/// least of the other names, moved in from the map's edges; a pilot's waits for room.
List<({int i, Offset at, Rect rect})> _tagSpots(MapCamera cam, TextScaler ts, List<_Tag> tags, List<Rect> avoid, Map<String, int> sides, Keepout keep) {
  final view = NameRoom.of(cam).deflate(4);
  final on = ScreenPoints(cam);
  final at = [for (final t in tags) on.of(t.p)];
  final taken = RectGrid(view)
    ..addAll([for (final (i, t) in tags.indexed) Rect.fromCircle(center: at[i] + t.shift, radius: t.r)])
    ..addAll(avoid);
  final out = <({int i, Offset at, Rect rect})>[];
  for (final (i, t) in tags.indexed) {
    final p = at[i] + t.shift;
    if (!view.inflate(4 + t.r).contains(p)) {
      sides.remove(t.key);
      continue; // its marker is off the map
    }
    final b = pillBox(t.text, ts);
    final ring = Rect.fromCircle(center: p, radius: t.r);
    final cands = [
      Rect.fromLTWH(p.dx - b.width / 2, ring.bottom + 2, b.width, b.height),
      Rect.fromLTWH(p.dx - b.width / 2, ring.top - 2 - b.height, b.width, b.height),
      Rect.fromLTWH(ring.right + 4, p.dy - b.height / 2, b.width, b.height),
      Rect.fromLTWH(ring.left - 4 - b.width, p.dy - b.height / 2, b.width, b.height),
      ...cornersOf(ring, b, 2),
    ];
    final near = cands.length;
    if (t.always) {
      for (var k = 1; k <= 3; k++) {
        final dy = k * (b.height + 3);
        cands.addAll([cands[0].translate(0, dy), cands[1].translate(0, -dy), cands[2].translate(0, dy), cands[2].translate(0, -dy), cands[3].translate(0, dy), cands[3].translate(0, -dy)]);
      }
    }
    bool inside(Rect r) => r.left >= view.left && r.top >= view.top && r.right <= view.right && r.bottom <= view.bottom;
    final was = sides[t.key] ?? -1;
    Rect? r;
    search:
    for (final (strict, apart, from, to) in [(true, true, 0, near), (false, true, 0, near), (true, false, 0, near), (false, false, 0, near), (false, false, near, cands.length)]) {
      for (final s in [if (was >= from && was < to) was, for (var k = from; k < to; k++) k]) {
        final c = cands[s];
        if (inside(c) && !taken.hits(c) && keep.clear(c, strict: strict, own: p, apart: apart)) {
          r = c;
          sides[t.key] = s;
          break search;
        }
      }
    }
    if (r == null && t.always) {
      var least = double.infinity;
      for (final c in cands) {
        final q = c.shift(
          Offset(
            c.left.clamp(view.left, math.max(view.left, view.right - c.width)) - c.left,
            c.top.clamp(view.top, math.max(view.top, view.bottom - c.height)) - c.top,
          ),
        );
        var on = 0.0;
        for (final n in [...avoid, for (final o in out) o.rect]) {
          final x = q.intersect(n);
          if (x.width > 0 && x.height > 0) on += x.width * x.height;
        }
        if (on < least) (least, r) = (on, q);
      }
      sides.remove(t.key);
    }
    if (r == null) {
      sides.remove(t.key);
      continue;
    }
    taken.add(r);
    out.add((i: i, at: at[i], rect: r));
  }
  return out;
}

/// The leader from a pilot's point ([a]) to its ring moved clear of its drone ([b]): a thin line in
/// its colour and a small dot where it is.
class _Leader extends CustomPainter {
  _Leader(this.a, this.b, this.color);
  final Offset a, b;
  final Color color;
  @override
  void paint(Canvas canvas, Size size) {
    canvas.drawLine(a, b, Paint()
      ..color = color.withValues(alpha: 0.85)
      ..strokeWidth = 1.4);
    canvas.drawCircle(a, 3, Paint()..color = C.bg);
    canvas.drawCircle(a, 2.2, Paint()..color = color);
  }

  @override
  bool shouldRepaint(_Leader o) => o.a != a || o.b != b || o.color != color;
}

/// The drones' and pilots' names beside their markers ([_tagSpots]), the pilots themselves (one
/// too close to its drone moved clear of it, [pilotSpot]), and the detection location boxes of
/// the drones this layer marks ([heard]) placed after them, clear of them: one layer of names that
/// never covers one another, a mark or a line where there is room ([marks], [lines]: this layer's
/// own; [keep]: the map's), or what the map's other layers put down ([avoid]). Follows the camera;
/// the drones' markers and tracks do not.
class _DroneTags extends StatefulWidget {
  const _DroneTags(this.tags, {required this.pilots, required this.heard, this.avoid, this.keep, this.marks = const [], this.cones = const [], this.lines = const []});
  final List<_Tag> tags;
  final List<_Pilot> pilots;
  final List<RedLabel> heard;
  final List<Rect> Function(MapCamera cam, TextScaler ts)? avoid;
  final MapKeep? keep;
  final List<(LatLng, double)> marks;

  /// The drones' cones ([Coned]): where, which way (degrees from north), how far out.
  final List<(LatLng, double, double)> cones;
  final List<Polyline> lines;

  @override
  State<_DroneTags> createState() => _DroneTagsState();
}

class _DroneTagsState extends State<_DroneTags> {
  final _kept = KeptMarkers();
  final _sides = <String, int>{};

  Marker _pilotMark(_Pilot pl, Offset pp, Offset q) {
    // its cone the way it walks, an outline ([pilotCourse])
    final ring = GestureDetector(
      onTap: pl.onTap,
      child: Coned(deg: pl.course, color: pl.color, inner: Coned.pilotInner, solid: false, child: pl.live ? LiveRing(size: 32, child: PilotPin(color: pl.color)) : PilotPin(color: pl.color)),
    );
    if ((q - pp).distanceSquared < 0.25) return Marker(point: pl.pilot, width: 34, height: 34, child: ring);
    // moved clear of its drone: its ring there, a leader back to its point
    final box = Rect.fromCircle(center: q, radius: 17).expandToInclude(Rect.fromCircle(center: pp, radius: 4));
    return Marker(
      point: pl.pilot,
      width: box.width,
      height: box.height,
      alignment: Marker.computePixelAlignment(width: box.width, height: box.height, left: pp.dx - box.left, top: pp.dy - box.top),
      child: Stack(
        clipBehavior: Clip.none, // its cone's tip past the box
        children: [
          Positioned.fill(child: IgnorePointer(child: CustomPaint(painter: _Leader(pp - box.topLeft, q - box.topLeft, pl.color)))),
          Positioned(left: q.dx - box.left - 17, top: q.dy - box.top - 17, width: 34, height: 34, child: ring),
        ],
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final cam = MapCamera.of(context);
    final ts = MediaQuery.maybeTextScalerOf(context) ?? TextScaler.noScaling;
    final on = ScreenPoints(cam);
    // what the names keep off: the map's, and this layer's own marks and lines where they are now
    final keep = Keepout(Offset.zero & cam.nonRotatedSize, also: widget.keep?.on(cam));
    for (final (p, r) in widget.marks) {
      keep.marks.add(Rect.fromCircle(center: on.of(p), radius: r + 1));
    }
    keep.ask(LinesAsk(on, widget.lines, keep.view));
    for (final l in widget.heard) {
      keep.marks.add(Rect.fromCircle(center: on.of(l.point), radius: 18));
    }
    // the cones, where they point on the screen now (the map's turn added): kept clear
    for (final (p, deg, inner) in widget.cones) {
      keep.marks.add(coneRect(on.of(p), deg + cam.rotation, inner));
    }
    // each pilot on its point, or moved clear of its drone: its ring whole, apart from the drone's
    final pilotMarks = <Marker>[];
    final tags = [...widget.tags];
    for (final pl in widget.pilots) {
      final pp = on.of(pl.pilot), q = pilotSpot(pl.drone == null ? null : on.of(pl.drone!), pp, pl.rd, pl.rp);
      keep.marks.add(Rect.fromCircle(center: q, radius: pl.rp + 1));
      if (pl.course case final c?) keep.marks.add(coneRect(q, c + cam.rotation, Coned.pilotInner));
      if (q != pp) {
        keep.lines.add(pp, q);
        keep.marks.add(Rect.fromCircle(center: pp, radius: 3));
      }
      pilotMarks.add(_pilotMark(pl, pp, q));
      tags.add((key: pl.key, p: pl.pilot, shift: q - pp, r: pl.rp, text: pl.text, color: pl.color, onTap: pl.onTap, always: false));
    }
    final avoid = widget.avoid?.call(cam, ts) ?? const <Rect>[];
    final spots = _tagSpots(cam, ts, tags, avoid, _sides, keep);
    _sides.removeWhere((k, _) => !tags.any((t) => t.key == k));
    final named = [
      for (final s in spots)
        Marker(
          point: tags[s.i].p,
          width: s.rect.width,
          height: s.rect.height,
          alignment: Marker.computePixelAlignment(width: s.rect.width, height: s.rect.height, left: s.at.dx - s.rect.left, top: s.at.dy - s.rect.top),
          child: pill(tags[s.i].text, tags[s.i].color, ts, onTap: tags[s.i].onTap),
        ),
    ];
    final boxes = widget.heard.isEmpty ? const <Marker>[] : redLabelMarkers(_kept, cam, ts, widget.heard, avoid: [...avoid, for (final s in spots) s.rect], keepout: keep);
    return Stack(
      children: [
        MarkerLayer(rotate: true, markers: pilotMarks),
        MarkerLayer(rotate: true, markers: named),
        if (boxes.isNotEmpty) _kept.layer(boxes),
      ],
    );
  }
}
