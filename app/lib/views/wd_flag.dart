// Wardriven devices that are on the watch list, flagged on every map (the wardrive map and
// the MAP tab), and the wardrive map's toggles, kept on the phone and shared by the small
// and the maximized map.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:latlong2/latlong.dart';
import 'package:shared_preferences/shared_preferences.dart';

import '../data/car_screen.dart' show CarScreen;
import '../data/model.dart' show Det, Model;
import '../data/steady.dart' show SteadyClock;
import '../data/wardrive.dart';
import '../data/watch.dart';
import '../main.dart';
import '../theme.dart';
import 'common.dart' show descrFor;
import 'heard_here.dart';
import 'map_layers.dart' show cornersOf, Keepout, KeptMarkers, MapKeep, NameRoom, pill, pillBox, pillPad, pillWord, RectGrid, ScreenPoints;
import 'map_view.dart' show ArtPin;

final _cache = <String, (int, String, String?)>{};

/// Why [d] is flagged (the rule or detection it matches), or null when it is not: a node
/// detected it (it is one of the Detections' targets), or it matches a watch rule.
/// Worded for the radio it was heard on: a rule written for an Axon Bluetooth device that
/// matches the same maker's Wi-Fi network never calls the network BLE (descrFor).
/// One deleted from a long press ([wdForget]) is none until it is heard again.
String? wdFlag(WdDevice d) {
  final forgotten = App.I.s.wdGone;
  if (forgotten.isNotEmpty) {
    final gone = forgotten[d.key];
    if (gone != null && d.last <= gone) return null;
  }
  final why = _wdFlag(d);
  return why == null ? null : descrFor(why, d.isWifi ? 'wifi' : (d.kind == 'ble' ? 'ble' : d.kind));
}

/// Bumps with each [wdForget]: a map's kept parts (wd_map_layer.dart) work their flags out again.
int wdGoneVer = 0;

/// A wardrive's detection deleted from a long press (det_menu.dart): off the Detections and
/// the maps' red marks until it is heard again (its [WdDevice.last] past what it is now). The
/// device stays in the wardrives that heard it. Kept in the settings; the marks of devices
/// heard again since are dropped as one is added.
void wdForget(WdDevice d) {
  final s = App.I.s;
  final w = Wardrive.I;
  s.wdGone.removeWhere((k, ts) => ((w.devices[k] ?? w.flagged[k])?.last ?? 0) > ts);
  s.wdGone[d.key] = d.last;
  wdGoneVer++;
  s.save();
  App.I.m.changed(); // the lists and the maps that show detections, drawn again
}

String? _wdFlag(WdDevice d) {
  final targets = App.I.m.targets;
  final t = targets.isEmpty ? null : targets[d.mac.toUpperCase()];
  if (t != null) return t.descr.isNotEmpty ? t.descr : (t.name.isNotEmpty ? t.name : 'detection');
  final w = Watch.I;
  // (kept with the device itself first: the lists ask every second about each one heard lately)
  final own = d.ruled;
  if (own is (int, String, String?) && own.$1 == w.ver && own.$2 == d.name) return own.$3;
  final c = _cache[d.key];
  if (c != null && c.$1 == w.ver && c.$2 == d.name) {
    d.ruled = c;
    return c.$3;
  }
  final r = matchWdRules(w.rules, mac: d.mac, name: d.name, maker: d.maker, mfr: d.mfr, svc: d.svc, wifi: d.isWifi);
  if (_cache.length > 50000) _cache.clear();
  d.ruled = _cache[d.key] = (w.ver, d.name, r);
  return r;
}

/// The wardrive's hooks into the app ([m]): a flagged device heard live by a wardriver alerts as a
/// board's detection of it does (Model.sightedFlagged: the banner, its sound, a notification; a
/// watch rule's catch as a watched device), so a flagged device alerts however it was heard; and a
/// remote wardriver's line with no position of its own goes where that node is (its GPS, or where
/// it was placed), never where the phone is.
void wireWardrive(Model m) {
  Wardrive.onHeard = (d, node, rssi, ts) {
    final why = wdFlag(d);
    if (why == null) return;
    // a watch rule's catch alerts as a watched device; one a node caught, as that node's hit does
    final caught = m.targets.containsKey(d.mac.toUpperCase());
    m.sightedFlagged(
      Det.fromJson({
        'ts': ts,
        'mac': d.mac,
        'descr': why,
        'name': d.name,
        'type': 'WD',
        'dom': d.isWifi ? 'wifi' : 'ble',
        'node': node,
        'rssi': ?rssi,
        'source': 'wardrive',
      }),
      watch: caught ? null : why,
    );
  };
  Wardrive.oneDrive = () => CarScreen.I.on;
  // a car's clock put right while it runs (steady.dart): what was heard before is dated anew
  SteadyClock.I.onSet
    ..remove(Wardrive.I.clockSet)
    ..add(Wardrive.I.clockSet);
  Wardrive.nodePlace = (id) {
    final n = m.nodes[id.toUpperCase()];
    return n != null && n.hasPos ? WdFix(n.lat!, n.lon!) : null;
  };
}

/// The detections the main map draws (flagged wardriven devices, red rings), by their own
/// button, whatever WD shows (the user, 2026-11-25: "detections session, detections all like the
/// wd button, independent from the wardriving"): [dets] 0 off; 1 SESSION, the ones heard since
/// the board connected ([since], Model.boardSince); 2 ALL, every one kept. From [flagged] (every
/// flagged device kept, however old) and [memory] (the devices in memory: one flagged a moment
/// ago may not be among [flagged] yet, so those heard in the last 10 minutes are looked at too;
/// with no database, [all] says memory holds every device, and each is looked at). Each once,
/// newest first; [flagHere] false leaves one to another layer (a target).
List<(WdDevice, String)> detsOnMap({
  required int dets,
  required double since,
  required Iterable<WdDevice> flagged,
  required Iterable<WdDevice> memory,
  required double nowS,
  bool all = false,
  String? Function(WdDevice d) flag = wdFlag,
  bool Function(WdDevice d)? flagHere,
}) {
  if (dets <= 0) return const [];
  final from = dets == 1 ? since : double.negativeInfinity;
  final out = <(WdDevice, String)>[];
  final had = <String>{};
  void take(WdDevice d) {
    if (!d.placed || d.last < from || !had.add(d.key)) return;
    final why = flag(d);
    if (why != null && (flagHere?.call(d) ?? true)) out.add((d, why));
  }

  final recent = all ? double.negativeInfinity : (dets == 1 ? math.min(since, nowS - 600) : nowS - 600);
  for (final d in memory) {
    if (d.last >= recent) take(d);
  }
  for (final d in flagged) {
    take(d);
  }
  out.sort((a, b) => b.$1.last.compareTo(a.$1.last));
  return out;
}

/// Whether a flagged device is a drone (it is flagged as the drone a node detected, "DRONE ...",
/// or as one of the Detector's drone makers: heard_here.dart droneDescr): the wardriver heard it
/// from where it is placed (the car), it was not there.
bool wdDroneFlag(WdDevice d, String why) => droneDescr(why);

/// The flags with each drone once: one drone's radios (drone_links) and its flags from several
/// sightings are one detection location, the newest of them; other flags as they come.
List<(WdDevice, String)> wdOneEach(Model m, Iterable<(WdDevice, String)> fs) {
  final out = <(WdDevice, String)>[];
  final at = <String, int>{};
  for (final f in fs) {
    if (!wdDroneFlag(f.$1, f.$2)) {
      out.add(f);
      continue;
    }
    final k = droneKey(m, f.$1.mac);
    final i = at[k];
    if (i == null) {
      at[k] = out.length;
      out.add(f);
    } else if (f.$1.last > out[i].$1.last) {
      out[i] = f;
    }
  }
  return out;
}

/// The drones (droneKey) whose detection location these flags draw: the map's other layers leave
/// those to them (one mark and one box a drone).
Set<String> wdDroneKeys(Model m, Iterable<(WdDevice, String)> fs) => wdDroneSpots(m, fs).keys.toSet();

/// Each of those drones' detection location, where its flag is: the live drones' layer draws its
/// dashed line from there to the drone's marker as it glides (LiveDrones.marked).
Map<String, LatLng> wdDroneSpots(Model m, Iterable<(WdDevice, String)> fs) => {
  for (final (d, why) in fs)
    if (wdDroneFlag(d, why)) droneKey(m, d.mac): LatLng(d.lat!, d.lon!),
};

/// A flagged device on a map: a red ring around it, over everything else (a drone's detection
/// location has the ring of its own mark, as on every map).
List<CircleMarker> wdFlagRings(Iterable<(WdDevice, String)> fs) => [
  for (final (d, why) in fs)
    if (!wdDroneFlag(d, why)) CircleMarker(point: LatLng(d.lat!, d.lon!), radius: 16, color: C.red.withValues(alpha: 0.16), borderColor: C.red, borderStrokeWidth: 2.5),
];

/// The board's art inside each ring: the groundhog for a Flock camera, else the spider; a drone's
/// detection location its mark, the same as on every map (heard_here.dart HeardHere: its ring
/// and the spider in hot pink), never the drone's picture (it was not there). Taps go through to
/// the map (it finds the device under the finger).
List<Marker> wdFlagPins(Iterable<(WdDevice, String)> fs) => [
  for (final (d, why) in fs) wdDroneFlag(d, why) ? _heardPin(d) : _pin(d, ArtPin.forDevice(mac: d.mac, descr: why, name: d.name)),
];

Marker _heardPin(WdDevice d) {
  final la = d.lat!, lo = d.lon!;
  final k = _pins[d];
  if (k != null && k.$1 == la && k.$2 == lo && k.$3 == '#heard') return k.$5;
  final m = Marker(point: LatLng(la, lo), width: 36, height: 36, child: const IgnorePointer(child: Center(child: HeardHere())));
  _pins[d] = (la, lo, '#heard', detPink, m);
  return m;
}

/// From each flagged drone's spot, a dashed line to the drone: its marker while the map draws it
/// ([drawn]: heard_here.dart drawnDrones), else its last-seen spot (wdHeardEnds marks it). A drone
/// the live drones' layer moves ([live]) has its line drawn there, to its marker as it glides
/// (LiveDrones.marked): drawn here, it ended where the drone was when the map was last built.
List<Polyline> wdHeardLines(Iterable<(WdDevice, String)> fs, Set<String> drawn, {Set<String> live = const {}}) {
  final m = App.I.m;
  return [
    for (final (d, why) in fs)
      if (wdDroneFlag(d, why) && !live.contains(droneKey(m, d.mac)))
        if (detEnd(m, d.mac, drawn) case final e?) heardLine(LatLng(d.lat!, d.lon!), e.to),
  ];
}

/// The end marks of those lines whose drone the map no longer draws: its last-seen spot, a tap
/// opening the flag ([onTap]: its card).
List<Marker> wdHeardEnds(Iterable<(WdDevice, String)> fs, Set<String> drawn, {void Function(WdDevice d)? onTap}) => [
  for (final (d, e) in _ends(fs, drawn)) detEndMark(e.to, onTap: onTap == null ? null : () => onTap(d)),
];

/// The boxes beside those end marks: the drone and when it was last seen (heard_here.dart
/// detEndLabel), while Labels is on ([WdMapPrefs.labels]) as the flags' own are.
List<RedLabel> wdHeardEndLabels(Iterable<(WdDevice, String)> fs, Set<String> drawn, {void Function(WdDevice d)? onTap}) => [
  if (WdMapPrefs.I.labels)
    for (final (d, e) in _ends(fs, drawn)) detEndLabel(e.to, e.name, e.last, onTap == null ? null : () => onTap(d)),
];

/// The flagged drones the map no longer draws, once each, with where their lines end.
List<(WdDevice, ({LatLng to, bool endMark, double last, String name}))> _ends(Iterable<(WdDevice, String)> fs, Set<String> drawn) {
  final m = App.I.m;
  final seen = <String>{};
  return [
    for (final (d, why) in fs)
      if (wdDroneFlag(d, why))
        if (detEnd(m, d.mac, drawn) case final e? when e.endMark && seen.add(droneKey(m, d.mac))) (d, e),
  ];
}

// Each device's pin, kept while it stands in the same place with the same art: a map built
// again (a busy mesh does that several times a second) hands down the very same pins, and
// Flutter goes no further into them.
final _pins = Expando<(double, double, String, Color, Marker)>();

Marker _pin(WdDevice d, String art, {Color color = C.red}) {
  final la = d.lat!, lo = d.lon!;
  final k = _pins[d];
  if (k != null && k.$1 == la && k.$2 == lo && k.$3 == art && k.$4 == color) return k.$5;
  final m = Marker(
    point: LatLng(la, lo),
    width: 22,
    height: 22,
    child: IgnorePointer(child: Center(child: ArtPin(art, color, size: 18))),
  );
  _pins[d] = (la, lo, art, color, m);
  return m;
}

// A flagged device's name: the one look every name on the maps has (map_layers.dart pill), in red,
// a drone's detection location's in hot pink.
const _flagGap = 20.0; // from the device's point to its label, clear of the ring
const _flagEdge = 4.0; // kept clear of the map's edges
const _flagLeast = 0.7; // the smallest a label is drawn, squeezed in at its device's side
const _ringR = 18.0; // a ring on the screen, its frame and its art (wdFlagRings: radius 16)

/// Where a flagged device's name goes on the screen: its device and text, the device's
/// point ([at]), the name's box ([rect]) and how large it is drawn there ([k], redLabelSpots).
typedef WdFlagSpot = ({WdDevice d, String text, Offset at, Rect rect, double k, bool drone});

/// A flagged device's name on the map: its name and why it is flagged; a drone's says this is
/// the detection location (the wardriver heard it from the car, the drone was not there) and the
/// range to the drone when its fix of that time is known.
String wdFlagText(WdDevice d, String why) {
  if (!wdDroneFlag(d, why)) return why == d.label ? why : '${d.label} · $why';
  final m = App.I.m;
  final at = LatLng(d.lat!, d.lon!);
  return detLocText(detLocName(m, d.mac, why), at, detEnd(m, d.mac, const {})?.to);
}

/// What a flagged device is and no more (a car's map): your own name for it, else why it is
/// flagged; a drone's as [wdFlagText] has it.
String wdFlagWhat(WdDevice d, String why) {
  if (wdDroneFlag(d, why)) return wdFlagText(d, why);
  final a = App.I.m.aliasOf(d.mac).trim();
  return a.isEmpty ? why : a;
}

/// Where each flagged device's name goes on the map as it is now ([cam], at the reader's text
/// size [ts]), the newest first (in a crowd they get the room): as [redLabelSpots] places them.
/// [words]: what its name says.
List<WdFlagSpot> wdFlagSpots(MapCamera cam, TextScaler ts, Iterable<(WdDevice, String)> flagged, {MapKeep? keep, String Function(WdDevice d, String why) words = wdFlagText}) {
  final fs = flagged.toList().reversed.toList();
  final texts = [for (final (d, why) in fs) words(d, why)];
  return [
    for (final s in redLabelSpots(cam, ts, [for (final (i, (d, _)) in fs.indexed) (LatLng(d.lat!, d.lon!), texts[i])], keep: keep))
      (d: fs[s.i].$1, text: texts[s.i], at: s.at, rect: s.rect, k: s.k, drone: wdDroneFlag(fs[s.i].$1, fs[s.i].$2)),
  ];
}

/// Where each of [labels] (a point on the map and its name, the first first: in a crowd it
/// gets the room) goes on the map as it is now ([cam], at the reader's text size [ts]): beside
/// its point's ring, right or else left, or else under or over it; inside the map, clear of
/// every ring and of the names put down before it, so none is ever drawn over another. A side
/// too narrow for its usual lines gets it wrapped narrower. One with no room at all now (others
/// close by) waits for a closer zoom; one whose point is off the map has none. Each comes back
/// with its place in [labels] ([i]), its point on the screen ([at]), its box ([rect]) and how large
/// it is drawn there ([k], 1 as ever: smaller only where a word of it would not fit whole). Also
/// clear of [avoid] (what the map's other layers of names put down before them) and of what the
/// map draws ([keep]: its marks always, its lines and dots wherever there is another place).
List<({int i, Offset at, Rect rect, double k})> redLabelSpots(MapCamera cam, TextScaler ts, List<(LatLng, String)> labels, {List<Rect> avoid = const [], MapKeep? keep, Keepout? keepout}) {
  final view = NameRoom.of(cam).deflate(_flagEdge);
  final on = ScreenPoints(cam);
  final at = [for (final (p, _) in labels) on.of(p)];
  // what is taken, kept by where it is: each spot is checked against the rings and names near
  // it, not against every one (a watch rule that flags hundreds did that at every frame)
  final taken = RectGrid(view)
    ..addAll([for (final p in at) Rect.fromCircle(center: p, radius: _ringR)])
    ..addAll(avoid);
  final out = <({int i, Offset at, Rect rect, double k})>[];
  final k = keepout ?? keep?.on(cam);
  for (final (i, (_, text)) in labels.indexed) {
    final p = at[i];
    if (!view.inflate(_flagEdge + _ringR).contains(p)) continue;
    final s = _flagSpot(text, ts, p, view, taken, k);
    if (s == null) continue;
    taken.add(s.$1);
    out.add((i: i, at: p, rect: s.$1, k: s.$2));
  }
  return out;
}

/// What the devices' names keep off on the map as it is now: the flagged devices' red rings
/// and their names (wdFlagSpots), drawn over them.
List<Rect> wdFlagAvoid(MapCamera cam, TextScaler ts, Iterable<(WdDevice, String)> flagged, {MapKeep? keep, String Function(WdDevice d, String why) words = wdFlagText}) {
  final on = ScreenPoints(cam);
  return [
    for (final (d, _) in flagged) Rect.fromCircle(center: on.of(LatLng(d.lat!, d.lon!)), radius: _ringR),
    if (WdMapPrefs.I.labels)
      for (final s in wdFlagSpots(cam, ts, flagged, keep: keep, words: words)) s.rect,
  ];
}

/// The first place for [text] (its device at [p]) inside [view] and clear of [taken] and of the
/// map's marks ([keep]): right of the ring, left of it, under it, over it, then at its corners;
/// clear of the map's lines and dots as well where there is such a place. Another's mark reaching
/// over its own: a step further out, where that is clear of both. And how large it is drawn there.
/// Null when there is none.
(Rect, double)? _flagSpot(String text, TextScaler ts, Offset p, Rect view, RectGrid taken, Keepout? keep) {
  // its box at the usual wrap, or wrapped narrower to fit [room] (by whole steps of 8 px: a
  // few sizes measured while the map moves, not one a frame), each of its words whole
  final word = math.max(64.0, pillWord(text, ts)), whole = pillBox(text, ts);
  Size boxIn(double room) => whole.width <= room ? whole : pillBox(text, ts, math.max(word, ((room - pillPad.horizontal - 2) / 8).floorToDouble() * 8));

  final toRight = view.right - p.dx - _flagGap, toLeft = p.dx - _flagGap - view.left;
  final right = boxIn(toRight), left = boxIn(toLeft), across = boxIn(view.width);
  // under or over the ring: centred on it, moved in from the edge when it would cross it
  final x = (p.dx - across.width / 2).clamp(view.left, math.max(view.left, view.right - across.width)).toDouble();
  final cands = [
    Rect.fromLTWH(p.dx + _flagGap, p.dy - right.height / 2, right.width, right.height),
    Rect.fromLTWH(p.dx - _flagGap - left.width, p.dy - left.height / 2, left.width, left.height),
    Rect.fromLTWH(x, p.dy + _flagGap, across.width, across.height),
    Rect.fromLTWH(x, p.dy - _flagGap - across.height, across.width, across.height),
    ...cornersOf(Rect.fromCircle(center: p, radius: _ringR), across, _flagGap - _ringR),
  ];
  bool free(Rect r, {required bool strict, bool apart = false, double over = 0}) =>
      r.left >= view.left - over &&
      r.top >= view.top &&
      r.right <= view.right + over &&
      r.bottom <= view.bottom &&
      !taken.hits(r) &&
      (keep?.clear(r, strict: strict, own: p, apart: apart) ?? true);
  Rect? near;
  for (final strict in const [true, false]) {
    for (final r in cands) {
      if (!free(r, strict: strict)) continue;
      if (free(r, strict: strict, apart: true)) return (r, 1);
      near ??= r;
    }
  }
  if (near == null) {
    // no such place: at its side up to the map's very edge, drawn smaller where its longest word asks for
    // more than that (no word is broken)
    const over = _flagEdge - 1;
    for (final (room, b, side) in [(toRight + over, right, 1), (toLeft + over, left, -1)]) {
      final k = math.min(1.0, room / b.width);
      if (k < _flagLeast) continue;
      final r = Rect.fromCenter(center: p.translate(side * (_flagGap + b.width * k / 2), 0), width: b.width * k, height: b.height * k);
      if (free(r, strict: false, over: over + 0.01)) return (r, k);
    }
    return null;
  }
  for (var k = 1; k <= 2; k++) {
    for (final (i, r) in [cands[3], cands[2], ...cands.skip(4)].indexed) {
      final out = r.translate(0, k * (across.height + 3) * (i == 0 || r.center.dy < p.dy ? -1 : 1));
      if (free(out, strict: false, apart: true)) return (out, 1);
    }
  }
  return (near, 1);
}

/// The flagged devices' names beside their red rings (wdFlagSpots: never over one another or
/// off the map), a tap on one opening it ([onTap]), while Labels is on ([WdMapPrefs.labels],
/// the wardrive map's toggle, which the MAP tab goes by too); off, the rings and their art
/// stay, without a word. Goes in FlutterMap's children.
class WdFlagLabels extends StatefulWidget {
  const WdFlagLabels(this.flagged, {super.key, this.onTap, this.keep, this.words = wdFlagText});
  final Iterable<(WdDevice, String)> flagged;
  final void Function(WdDevice d)? onTap;
  final String Function(WdDevice d, String why) words;

  /// What the map draws, which the names keep off ([MapKeep]).
  final MapKeep? keep;

  @override
  State<WdFlagLabels> createState() => _WdFlagLabelsState();
}

class _WdFlagLabelsState extends State<WdFlagLabels> {
  final _kept = KeptMarkers();

  @override
  Widget build(BuildContext context) {
    if (!WdMapPrefs.I.labels) return const SizedBox.shrink();
    final ts = MediaQuery.maybeTextScalerOf(context) ?? TextScaler.noScaling;
    final spots = wdFlagSpots(MapCamera.of(context), ts, widget.flagged, keep: widget.keep, words: widget.words);
    final tap = widget.onTap;
    return _kept.layer([
      for (final s in spots)
        _kept.get(
          s.d,
          _same(s.d.lat!, s.d.lon!, s.at, s.rect, s.text, ts, tap, s.drone ? detPink : C.red),
          () => _flagLabel(LatLng(s.d.lat!, s.d.lon!), s.at, s.rect, s.k, s.text, ts, onTap: tap == null ? null : () => tap(s.d), color: s.drone ? detPink : C.red),
        ),
    ]);
  }
}

/// A detection named on a map in a red frame: where it is, its name, and what a tap on the
/// name does; a drone's detection location's frame is hot pink ([detPink]: [color]).
typedef RedLabel = ({LatLng point, String text, VoidCallback? onTap, Color color});

/// Names in red frames beside their points on a map, as the wardrive map names its detections
/// (the Detect tab's map names each detection beside its spider): never over one another or
/// off the map ([redLabelSpots]), the first in a crowd getting the room, a tap on one doing its
/// [RedLabel.onTap]. Always shown. Goes in FlutterMap's children.
class RedLabels extends StatefulWidget {
  const RedLabels(this.labels, {super.key, this.avoid, this.keep});
  final List<RedLabel> labels;

  /// What the map draws, which the names keep off ([MapKeep]).
  final MapKeep? keep;

  /// What the map's other layers put down on the screen as it is now (their marks and names: the
  /// flags', wdFlagAvoid), kept clear of too.
  final List<Rect> Function(MapCamera cam, TextScaler ts)? avoid;

  @override
  State<RedLabels> createState() => _RedLabelsState();
}

class _RedLabelsState extends State<RedLabels> {
  final _kept = KeptMarkers();

  @override
  Widget build(BuildContext context) {
    final ts = MediaQuery.maybeTextScalerOf(context) ?? TextScaler.noScaling;
    final cam = MapCamera.of(context);
    return _kept.layer(redLabelMarkers(_kept, cam, ts, widget.labels, avoid: widget.avoid?.call(cam, ts) ?? const [], keep: widget.keep));
  }
}

/// [labels] in their places on the map as it is now ([redLabelSpots], clear of [avoid]), each in
/// its frame, kept in [kept] while it reads the same: what RedLabels draws, for a layer of names
/// of its own (live_drones.dart: the detection location boxes beside the drones' tags).
List<Marker> redLabelMarkers(KeptMarkers kept, MapCamera cam, TextScaler ts, List<RedLabel> labels, {List<Rect> avoid = const [], MapKeep? keep, Keepout? keepout}) => [
  for (final s in redLabelSpots(cam, ts, [for (final l in labels) (l.point, l.text)], avoid: avoid, keep: keep, keepout: keepout))
    kept.get(
      s.i,
      _same(labels[s.i].point.latitude, labels[s.i].point.longitude, s.at, s.rect, labels[s.i].text, ts, labels[s.i].onTap, labels[s.i].color),
      () => _flagLabel(labels[s.i].point, s.at, s.rect, s.k, labels[s.i].text, ts, onTap: labels[s.i].onTap, color: labels[s.i].color),
    ),
];

/// What a layer of [labels] (RedLabels, placed clear of [avoid]) takes on the map as it is now:
/// its points' rings and its names' boxes, for the layers drawn over it to keep off.
List<Rect> redLabelAvoid(MapCamera cam, TextScaler ts, List<RedLabel> labels, {List<Rect> avoid = const [], MapKeep? keep}) {
  final on = ScreenPoints(cam);
  return [
    for (final l in labels) Rect.fromCircle(center: on.of(l.point), radius: _ringR),
    for (final s in redLabelSpots(cam, ts, [for (final l in labels) (l.point, l.text)], avoid: avoid, keep: keep)) s.rect,
  ];
}

/// What a name in a red frame is drawn from, to keep it from one frame to the next while this
/// reads the same (KeptMarkers): its point, its text, its box and the side of its point it is
/// on, the text size, and what a tap on it does.
Object _same(double lat, double lon, Offset at, Rect rect, String text, TextScaler ts, Object? tap, Color color) =>
    (lat, lon, text, rect.width, rect.height, at.dx - rect.left, at.dy - rect.top, ts, tap, color);

/// A name in its place (its point on the map [point], on the screen [at], its box [rect], drawn [k]
/// times its size): its pill (map_layers.dart), sized to its text, never cut short however long it is
/// or however large the phone's font.
Marker _flagLabel(LatLng point, Offset at, Rect rect, double k, String text, TextScaler ts, {VoidCallback? onTap, Color color = C.red}) => Marker(
  point: point,
  width: rect.width,
  height: rect.height,
  // the box where its place is, whichever side of the point that is (the point is what the map
  // keeps it upright about)
  alignment: Marker.computePixelAlignment(width: rect.width, height: rect.height, left: at.dx - rect.left, top: at.dy - rect.top),
  child: k == 1
      ? pill(text, color, ts, onTap: onTap)
      : FittedBox(
          child: SizedBox.fromSize(size: rect.size / k, child: pill(text, color, ts, onTap: onTap)),
        ),
);

/// The wardrive maps' toggles, kept on the phone; lock (follow) starts on each launch.
class WdMapPrefs extends ChangeNotifier {
  WdMapPrefs._() {
    // the car layout put on: its maps on you, its own [drive]; taken off: the phone's again
    CarScreen.I.addListener(() {
      if (CarScreen.I.on) lock = true;
      notifyListeners();
    });
  }
  static final I = WdMapPrefs._()..load();

  /// [track]: the drives' tracks, on their own whatever the dots show (the wardrive map's
  /// SESSION or ALL, the MAP tab's WD): [trackOff] none, [trackSession] the session's (the
  /// running wardrive or the last one; a saved wardrive's own map, that one's), [trackAll]
  /// every drive's; the wardrive map and the MAP tab go by it alike. [allWd]: ALL (every
  /// wardrive) or SESSION (the running one, or the last one) on the live map; [wifi], [open],
  /// [ble], [other]: each kind shown or hidden on its own (Wi-Fi with security, open Wi-Fi,
  /// Bluetooth, the rest); [drivers]: the wardrivers' box open (never saved: it is folded at
  /// every start; the user: "wardrivers has to be collapsed by default"); [labels]: the devices' names
  /// beside their dots (zoomed in close) and the flagged ones' beside their red rings (on
  /// unless turned off; the MAP tab's wardrive layer goes by it too); [dets]: the detections
  /// (red rings, their art and names) on the wardrive maps (the spider in the bottom row; the
  /// MAP tab has its own Detections chip); [drive]: Drive, the maps turned so the way you travel
  /// is up with you in the middle, while a map is locked on you (drive_cam.dart: the MAP tab and the
  /// wardrive maps alike, kept on the phone; a car's screen has its own, and starts with it).
  bool lock = true, allWd = false;
  bool _drive = false, _driveCar = true;
  bool get drive => CarScreen.I.on ? _driveCar : _drive;
  set drive(bool on) {
    if (CarScreen.I.on) {
      _driveCar = on;
    } else {
      _drive = on;
    }
  }

  int track = trackSession;

  static const trackOff = 0, trackSession = 1, trackAll = 2;

  /// What [track] reads on its button: OFF, SESSION, ALL.
  static const trackWords = ['OFF', 'SESSION', 'ALL'];
  bool wifi = true, ble = true, other = true, open = true, drivers = false, labels = true, dets = true;

  Future<void> load() async {
    try {
      final p = await SharedPreferences.getInstance();
      allWd = p.getBool('wdmap.all') ?? allWd;
      // kept as SESSION, ALL or OFF since the tracks went their own way; before, on or off,
      // and the tracks the dots' (SESSION or ALL)
      final t = p.getInt('wdmap.track');
      track = t != null ? t.clamp(trackOff, trackAll) : ((p.getBool('wdmap.path2') ?? true) ? (allWd ? trackAll : trackSession) : trackOff);
      wifi = p.getBool('wdmap.wifi') ?? wifi;
      ble = p.getBool('wdmap.ble') ?? ble;
      other = p.getBool('wdmap.other') ?? other;
      open = p.getBool('wdmap.open2') ?? open;
      labels = p.getBool('wdmap.labels') ?? labels;
      dets = p.getBool('wdmap.dets') ?? dets;
      _drive = p.getBool('wdmap.drive') ?? _drive;
      _driveCar = p.getBool('wdmap.drive.car') ?? _driveCar;
      notifyListeners();
    } catch (_) {}
  }

  /// Put in place from elsewhere (auto_map.dart): the maps go by it, nothing is kept.
  void mirrored() => notifyListeners();

  void set(void Function(WdMapPrefs p) f) {
    f(this);
    notifyListeners();
    SharedPreferences.getInstance().then((p) {
      p.setInt('wdmap.track', track);
      p.setBool('wdmap.all', allWd);
      p.setBool('wdmap.wifi', wifi);
      p.setBool('wdmap.ble', ble);
      p.setBool('wdmap.other', other);
      p.setBool('wdmap.open2', open);
      p.setBool('wdmap.labels', labels);
      p.setBool('wdmap.dets', dets);
      p.setBool('wdmap.drive', _drive);
      p.setBool('wdmap.drive.car', _driveCar);
    }).catchError((_) {});
  }
}
