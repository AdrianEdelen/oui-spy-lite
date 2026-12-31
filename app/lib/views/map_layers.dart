// The map's extra layers and their state, as the Tab5 map has them (tab5-dashboard/src/ui.cpp
// draw_map) and the dashboard's map (home-dashboard/static/js/app.js): the toggles (TRI,
// RANGE, TRACKS, PILOT, WD, ME, LINKS), labels placed so they never overlap, the phone's own
// position and trail, GPS nodes' trails, and the distance a target is from each node.
import 'dart:async';
import 'dart:convert';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter/scheduler.dart';
import 'package:flutter_map/flutter_map.dart';
import 'package:geolocator/geolocator.dart';
import 'package:latlong2/latlong.dart';
import 'package:shared_preferences/shared_preferences.dart';

import '../data/blue_modes.dart' show Board;
import '../data/desk.dart' show theMachine, thisMachine;
import '../data/linux_location.dart';
import '../data/model.dart';
import '../data/recon_ctl.dart' show ReconCtl, hdgFreshS;
import '../data/tri.dart';
import '../data/wardrive.dart' show WdDevice;
import '../main.dart';
import '../icons.dart' show artFor, artWide;
import '../theme.dart';
import 'common.dart';
import 'map_view.dart' show ArtPin;
import 'shown.dart' show SelectBuilder;

/// Map lines: home to each remote, every link a node reports hearing, or none.
enum LinkMode { home, mesh, off }

/// What the MAP tab shows of what was wardriven, its filter in MORE's row going round them: everything,
/// as it starts, then one kind alone. [open]: the Wi-Fi networks with no password. [internet]: those of
/// FREEDRIVER's whose internet works, no sign-in page first; they are its own pins, there whatever WD is
/// set to. The detections and the drones have buttons of their own, and stay. The user: "we have room for a
/// toggle there that will cycle through wifi/bluetooth/zigbee/open/and freedrive confirmed no captive portal
/// networks", "it must default to everyhting, then we can cycle throuhg".
enum MapKind {
  all('Everything', Ph.wifiHigh),
  wifi('Wi-Fi', Ph.wifiHigh),
  ble('Bluetooth', Ph.bluetooth),
  zigbee('Zigbee', Ph.hexagon),
  open('Open', Ph.lockOpen),
  internet('Internet', Ph.wifiHigh);

  const MapKind(this.word, this.icon);

  /// Its name on the filter, and the icon of what it leaves on the map.
  final String word;
  final IconData icon;

  /// FREEDRIVER's car, in place of the icon.
  String? get art => this == internet ? artFor('freedriver') : null;

  MapKind get next => values[(index + 1) % values.length];

  /// Whether [d] is one of them.
  bool has(WdDevice d) => switch (this) {
    all => true,
    wifi => d.isWifi,
    ble => d.kind == 'ble',
    zigbee => d.kind == 'zigbee',
    open => d.open,
    internet => false,
  };
}

/// The map's toggles, kept on the phone between runs.
class MapPrefs {
  bool nodes = true, targets = true, marks = true, more = false;
  bool tri = false, tracks = true, fpv = true; // triangulation only when switched on
  /// The detections (wardriven devices flagged red), their own button whatever WD is set to:
  /// 0 off (none on the map, the ones heard live as well), 1 SESSION (since the board
  /// connected), 2 ALL (wd_flag.dart detsOnMap).
  int dets = 1;
  /// The Triangulation button's state for every view (Detect's map, a device's page): off
  /// unless switched on.
  static bool triOn = false;
  int drones = 1; // 0 off, 1 live (heard in the last minutes), 2 history (every drone kept)
  int wd = 0; // 0 off, 1 this run, 2 every past wardrive together (Hist)
  MapKind kind = MapKind.all; // of what was wardriven: everything, or one kind
  // (the hunt has a map of its own, its HEAT and BUZZ kept there: fox_hunt_map.dart FoxMapPrefs)
  LinkMode links = LinkMode.mesh;

  static const _key = 'map.prefs.v1';

  Map<String, dynamic> toJson() => {
    'nodes': nodes,
    'targets': targets,
    'drones': drones,
    'marks': marks,
    'more': more,
    'tri2': tri, // (a new key: the old default was on, and it is off unless switched on)
    'tracks': tracks,
    'fpv': fpv,
    'wd': wd,
    'kind': kind.name,
    'dets3': dets,
    'links': links.name,
  };

  void fromJson(Map<String, dynamic> j) {
    bool b(String k, bool d) => j[k] is bool ? j[k] as bool : d;
    nodes = b('nodes', nodes);
    targets = b('targets', targets);
    final dj = j['drones'];
    drones = dj is int ? dj.clamp(0, 2) : (dj == false ? 0 : drones);
    marks = b('marks', marks);
    more = b('more', more);
    tri = b('tri2', false);
    MapPrefs.triOn = tri;
    tracks = b('tracks', tracks);
    fpv = b('fpv', fpv);
    wd = j['wd'] is int ? (j['wd'] as int).clamp(0, 2) : wd;
    kind = MapKind.values.firstWhere((k) => k.name == j['kind'], orElse: () => kind);
    // an older build's on/off: on is SESSION, the detections of now
    dets = j['dets3'] is int ? (j['dets3'] as int).clamp(0, 2) : (j['dets'] is bool ? (j['dets'] as bool ? 1 : 0) : dets);
    links = LinkMode.values.firstWhere((l) => l.name == j['links'], orElse: () => links);
  }

  Future<void> load() async {
    try {
      final p = await SharedPreferences.getInstance();
      final s = p.getString(_key);
      if (s != null) fromJson((jsonDecode(s) as Map).cast<String, dynamic>());
    } catch (_) {}
  }

  Future<void> save() async {
    try {
      final p = await SharedPreferences.getInstance();
      await p.setString(_key, jsonEncode(toJson()));
    } catch (_) {}
  }
}

LinkMode nextLinkMode(LinkMode l) => switch (l) {
  LinkMode.home => LinkMode.mesh,
  LinkMode.mesh => LinkMode.off,
  LinkMode.off => LinkMode.home,
};

// ------------------------------------------------------------------ the rows over a map

/// A row of the stack at the top of a map: snug with the map's top or the row above it, which is
/// its top edge (no line of its own there: two lines read as a gap), square where they meet.
const mapRowEdge = Border(left: BorderSide(color: C.silkLine), right: BorderSide(color: C.silkLine), bottom: BorderSide(color: C.silkLine));

/// A row of chips over a map, each in its own cell: as wide as one another, or by [flex] (each
/// cell's share, for the longest name it can show: TRACK SESSION wants more than FPV).
Widget mapStrip(List<Widget> cells, {List<int>? flex, Key? key}) => Container(
  key: key,
  decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.88), border: mapRowEdge),
  child: IntrinsicHeight(
    child: Row(
      crossAxisAlignment: CrossAxisAlignment.stretch,
      children: [
        for (final (i, w) in cells.indexed) ...[if (i > 0) Container(width: 1, color: C.silkLine), Expanded(flex: flex?[i] ?? 1, child: w)],
      ],
    ),
  ),
);

/// One cell of a map's strip: its icon (and [count], or [n] when above 0) over its name in silk,
/// lit with a rule of [color] under it when on ([lit] false: a button, never lit). [off]: what
/// this machine cannot do (a computer's Buzz), greyed out, taking no taps. [art]: a picture in
/// place of the icon (FREEDRIVER's car), tinted as the icon is.
Widget mapChip(String l, IconData i, bool on, VoidCallback f, {int? n, String? count, bool lit = true, Color? color, bool off = false, String? art}) =>
    _mapChip(l, i, on, f, n: n, count: count, lit: lit, color: color ?? C.accent, off: off, art: art); // lit in the theme's accent unless given a colour

Widget _mapChip(String l, IconData i, bool on, VoidCallback f, {int? n, String? count, required bool lit, required Color color, required bool off, String? art}) => off
    ? IgnorePointer(
        child: Container(
          padding: const EdgeInsets.fromLTRB(2, 7, 2, 6),
          child: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              FittedBox(fit: BoxFit.scaleDown, child: Icon(i, size: 17, color: C.off)),
              const SizedBox(height: 3),
              FittedBox(
                fit: BoxFit.scaleDown,
                child: Text(l.toUpperCase(), maxLines: 1, softWrap: false, style: T.silk.copyWith(fontSize: 9, letterSpacing: 0.8, color: C.off)),
              ),
            ],
          ),
        ),
      )
    : InkWell(
  onTap: f,
  child: Container(
    padding: const EdgeInsets.fromLTRB(2, 7, 2, 6),
    decoration: BoxDecoration(
      color: on && lit ? color.withValues(alpha: 0.08) : null,
      border: Border(bottom: BorderSide(color: on && lit ? color : Colors.transparent, width: 2)),
    ),
    child: Column(
      mainAxisSize: MainAxisSize.min,
      children: [
        // its icon and count, shrunk to fit a narrow cell (a window narrower than a phone) as
        // its name is, never run past its edge
        FittedBox(
          fit: BoxFit.scaleDown,
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              if (art != null)
                Tinted(art, width: 17 * artWide(art), height: 17, color: on ? (lit ? color : C.text) : C.silk)
              else
                Icon(i, size: 17, color: on ? (lit ? color : C.text) : C.silk),
              if (count ?? (n != null && n > 0 ? '$n' : null) case final c?) ...[
                const SizedBox(width: 3),
                Text(c, style: T.code.copyWith(fontSize: 10.5, color: on ? color : C.silk)),
              ],
            ],
          ),
        ),
        const SizedBox(height: 3),
        // never cut short: a long label (TRIANGULATION, DRONES HIST) shrinks to fit its cell
        FittedBox(
          fit: BoxFit.scaleDown,
          child: Text(
            l.toUpperCase(),
            maxLines: 1,
            softWrap: false,
            style: T.silk.copyWith(fontSize: 9, letterSpacing: 0.8, color: on ? C.text : C.silk),
          ),
        ),
      ],
    ),
  ),
);

// ------------------------------------------------------------------ distances

/// Metres from a node to a device heard at [rssi], the log-distance model tri.dart's fix
/// uses: the phone's calibrated model (triModelNotifier) unless [model] is given, the
/// device's own p0 and n when [mac] is calibrated, and [node]'s RSSI offset taken off.
double rssiDistance(int rssi, String dom, {TriModel? model, String mac = '', String node = ''}) {
  final m = model ?? triModelNotifier.value;
  final dm = m.forDevice(mac, dom);
  final off = node.isEmpty ? 0.0 : (m.offsets[node] ?? m.offsets[node.toUpperCase()] ?? 0.0);
  return math.pow(10, (dm.p0 - (rssi - off)) / (10 * dm.n)).toDouble();
}

/// Each placed node that hears [t] and how far it puts it: {node id: metres}. A fix that
/// carried its own per-node distances (a `tri` reply's nodes [{id, d}]) wins; otherwise
/// they come from the RSSI each node last heard it at.
Map<String, double> rangeFor(Target t, Map<String, FleetNode> placed, {List<Map<String, dynamic>>? fixNodes, TriModel? model}) {
  final out = <String, double>{};
  for (final f in fixNodes ?? const <Map<String, dynamic>>[]) {
    final id = '${f['id'] ?? ''}', d = f['d'];
    if (placed.containsKey(id) && d is num && d > 0) out[id] = d.toDouble();
  }
  if (out.isNotEmpty) return out;
  for (final s in t.seen) {
    if (!placed.containsKey(s.node) || s.rssi <= -127) continue;
    out[s.node] = rssiDistance(s.rssi, t.dom, model: model, mac: t.mac, node: s.node);
  }
  return out;
}

/// Where a target is without a fix: among the nodes that hear it, each pulling it by how
/// near its reading puts it (1 / its distance on the model, its offset and the device's
/// calibration applied). Weighing them by received power (the Tab5's target_pos) pulled a
/// node 10 dB louder ten times as hard: the device sat on the line between the two loudest
/// nodes, next to the loudest, never among three. Two nodes still only say how far along the
/// line between them it is.
LatLng? signalCentre(Target t, Map<String, FleetNode> placed, {TriModel? model}) {
  var sw = 0.0, a = 0.0, o = 0.0;
  for (final s in t.seen) {
    final n = placed[s.node];
    if (n == null) continue;
    final w = 1 / math.max(0.5, rssiDistance(s.rssi, t.dom, model: model, mac: t.mac, node: s.node));
    sw += w;
    a += w * n.lat!;
    o += w * n.lon!;
  }
  return sw == 0 ? null : LatLng(a / sw, o / sw);
}

/// "A", "A and B", "A, B and C".
String andList(List<String> xs) =>
    xs.length <= 1 ? xs.join() : '${xs.sublist(0, xs.length - 1).join(', ')} and ${xs.last}';

/// Why [t] has no fix, from what the phone's last try had to go on: the placed nodes that
/// heard it in the window (a fix needs three), the nodes that heard it but have no place on
/// the map, and, when the linked Recon ([own]) is not among them, that it adds a reading of
/// its own only while one of its detecting modes catches the device.
String noFixWhy(Model m, Target t, String own) {
  final heard = t.triHeard;
  final unplaced = <String>[
    for (final s in t.seen)
      if (!heard.contains(s.node) && !(m.nodes[s.node]?.hasPos ?? false)) m.nodeName(s.node),
  ];
  final b = StringBuffer(
    heard.isEmpty
        ? 'No node on the map has heard it in the last ${triWindowS.round()} s.'
        : 'Heard by ${andList([for (final id in heard) m.nodeName(id)])}: ${heard.length} of the 3 nodes on the map a fix needs.',
  );
  if (unplaced.isNotEmpty) b.write(' ${andList(unplaced)} heard it too but ${unplaced.length == 1 ? 'has' : 'have'} no place on the map.');
  if (own.isNotEmpty && !heard.contains(own.toUpperCase())) {
    b.write(' Your Recon adds its own reading only while its DETECTOR, or another detecting mode, catches it.');
  }
  return b.toString();
}

/// A point [m] metres north of [p].
LatLng northOf(LatLng p, double m) => LatLng(p.latitude + m / 110540, p.longitude);

String fmtDist(double m) => m >= 1000 ? '${(m / 1000).toStringAsFixed(m >= 10000 ? 0 : 1)} km' : '${m.round()} m';

// ------------------------------------------------------------------ labels

/// A label on the map: a small pill placed beside its dot (below, above, right or left),
/// or centred on its point (link distances, range circles). [dot] is the dot's box around
/// the point in screen pixels; labels keep off every dot.
class MapLabel {
  const MapLabel({
    required this.point,
    required this.text,
    this.color = C.text,
    this.edge,
    this.dot = const Rect.fromLTRB(-8, -8, 8, 8),
    this.onTap,
    this.centred = false,
    this.span,
    this.minSpan = 0,
  });
  final LatLng point;
  final String text;
  final Color color;
  final Color? edge;
  final Rect dot;
  final VoidCallback? onTap;
  final bool centred;

  /// The far end of a line the label sits on: the label is dropped when the line is
  /// shorter than [minSpan] on screen.
  final LatLng? span;
  final double minSpan;
}

/// The part of a map its names stand in: all of it; on a car's own screen what the car's lists and keys leave
/// free of it ([only]: auto_map.dart).
abstract final class NameRoom {
  static Rect? only;

  /// The same for the one map of this size: the drive's in a car, with windows over its side (car_windows.dart).
  static (Size, Rect)? part;
  static Rect within(Size map) => only ?? (part != null && part!.$1 == map ? part!.$2 : Offset.zero & map);
  static Rect of(MapCamera cam) => within(cam.nonRotatedSize);
}

/// Greedy placement in screen space, in list order (first = most important). Each label
/// tries below, above, right and left of its dot (centred ones try the point itself first),
/// and is skipped (null) when every spot collides with a dot, a placed label, something to
/// [avoid] (another layer's marks and names, in screen space) or the edge.
List<Rect?> placeLabels(
  List<Offset> anchors,
  List<Rect> dots,
  List<Size> sizes,
  Size view, {
  List<bool>? centred,
  List<bool>? skip,
  double gap = 3,
  List<Rect> avoid = const [],
  Keepout? keep,
}) {
  final bounds = NameRoom.within(view);
  // what is taken, kept by where it is on the screen: each spot is checked against what is
  // near it, not against every dot and label placed so far (a crowd of a few hundred names
  // did that, a frame's worth of work, at every frame of a zoom)
  final placed = RectGrid(bounds)..addAll(avoid);
  for (var i = 0; i < anchors.length; i++) {
    if (!dots[i].isEmpty) placed.add(dots[i].shift(anchors[i]).inflate(1));
  }
  bool fits(Rect r, bool strict, Offset own) =>
      r.left >= bounds.left &&
      r.top >= bounds.top &&
      r.right <= bounds.right &&
      r.bottom <= bounds.bottom &&
      !placed.hits(r) &&
      (keep?.clear(r, strict: strict, own: own) ?? true);
  final out = List<Rect?>.filled(anchors.length, null);
  for (var i = 0; i < anchors.length; i++) {
    if (skip != null && skip[i]) continue;
    final a = anchors[i], d = dots[i], s = sizes[i];
    if (!bounds.inflate(40).contains(a)) continue;
    final cands = <Rect>[
      if (centred != null && centred[i]) Rect.fromCenter(center: a, width: s.width, height: s.height),
      Rect.fromLTWH(a.dx - s.width / 2, a.dy + d.bottom + gap, s.width, s.height), // below
      Rect.fromLTWH(a.dx - s.width / 2, a.dy + d.top - gap - s.height, s.width, s.height), // above
      Rect.fromLTWH(a.dx + d.right + gap, a.dy - s.height / 2, s.width, s.height), // right
      Rect.fromLTWH(a.dx + d.left - gap - s.width, a.dy - s.height / 2, s.width, s.height), // left
      ...cornersOf(d.shift(a), s, gap),
    ];
    // clear of the map's lines and dots as well where it can be (nearly always); else of its marks
    search:
    for (final strict in const [true, false]) {
      for (final r in cands) {
        if (fits(r, strict, a)) {
          out[i] = r;
          placed.add(r);
          break search;
        }
      }
    }
  }
  return out;
}

/// What a [LabelLayer] of [labels] takes on the map as it is now ([cam], at the reader's text size
/// [ts]): its dots and its names where it places them, for the names of a layer drawn under it to
/// keep off (live_drones.dart: the drones' tags).
List<Rect> labelLayerRects(MapCamera cam, TextScaler ts, List<MapLabel> labels, {bool compact = false, List<Rect> avoid = const [], Rect? dot, MapKeep? keep}) {
  final on = ScreenPoints(cam);
  final kept = [for (final l in labels) _keptOf(l, cam.crs)];
  final anchors = [for (final k in kept) on.projected(k.x, k.y)];
  final dots = [for (final l in labels) dot ?? l.dot];
  final rects = placeLabels(
    anchors,
    dots,
    [for (final l in labels) _measure(l.text, ts, compact: compact)],
    cam.nonRotatedSize,
    centred: [for (final l in labels) l.centred],
    skip: [for (final (i, l) in labels.indexed) l.span != null && l.minSpan > 0 && (on.projected(kept[i].sx, kept[i].sy) - anchors[i]).distance * 2 < l.minSpan],
    avoid: avoid,
    keep: keep?.on(cam),
  );
  return [
    for (final (i, d) in dots.indexed)
      if (!d.isEmpty) d.shift(anchors[i]),
    for (final r in rects) ?r,
  ];
}

// ------------------------------------------------------------------ one look for every name

/// Every name on the maps (a detection's, a drone's detection location, a drone's, its pilot's, a
/// node's, a place's): white on the map's black in a frame of its mark's colour with that colour's
/// glow, a pill (its ends rounded to half the height of one line). Everything that sets its size
/// is set here (the app's default type would add letter spacing), so it is drawn as measured.
const pillStyle = TextStyle(fontFamily: sans, color: C.text, fontSize: 9, fontWeight: FontWeight.w500, letterSpacing: 0.2, height: 1.2);
const pillPad = EdgeInsets.symmetric(horizontal: 5, vertical: 1.5);

/// Where a name wraps (at the usual text size), onto as many lines as it takes.
const pillMaxW = 188.0;
final _pillSizes = <(double, double, String), Size>{};

/// A name as it is set on its plate: "Wi-Fi" is one word, never two lines.
String _onPlate(String s) => s.replaceAll('Wi-Fi', 'Wi\u2011Fi');

/// The narrowest a name's box may wrap with every one of its words whole (no wider than the usual wrap).
double pillWord(String s, TextScaler ts) {
  final widest = s.split(' ').fold(0.0, (w, word) => math.max(w, pillBox(word, ts, double.infinity).width));
  return math.min(widest - pillPad.horizontal - 2, pillMaxW * ts.scale(pillStyle.fontSize!) / pillStyle.fontSize!);
}

/// A name's box: its text at the reader's own text size ([ts], the phone's font size, which it
/// is drawn at), wrapped at [wrap] (the usual width at that size when not given), hugging its
/// longest line, with its padding and frame.
Size pillBox(String s, TextScaler ts, [double? wrap]) {
  final w = wrap ?? pillMaxW * ts.scale(pillStyle.fontSize!) / pillStyle.fontSize!;
  if (_pillSizes.length > 2000) _pillSizes.clear();
  return _pillSizes.putIfAbsent((ts.scale(pillStyle.fontSize!), w, s), () {
    final tp = TextPainter(
      text: TextSpan(text: _onPlate(s), style: pillStyle),
      textScaler: ts,
      textWidthBasis: TextWidthBasis.longestLine,
      textDirection: TextDirection.ltr,
    )..layout(maxWidth: w);
    final b = Size((tp.width + pillPad.horizontal + 2).ceilToDouble(), (tp.height + pillPad.vertical + 2).ceilToDouble());
    tp.dispose();
    return b;
  });
}

/// A name in its frame of [color] with its glow, filling the box it was measured for
/// ([pillBox]); a tap on it does [onTap].
Widget pill(String text, Color color, TextScaler ts, {VoidCallback? onTap, TextAlign align = TextAlign.start}) => IgnorePointer(
  ignoring: onTap == null,
  child: GestureDetector(
    onTap: onTap,
    child: Container(
      padding: pillPad,
      alignment: Alignment.center,
      decoration: BoxDecoration(
        color: C.bg.withValues(alpha: 0.9),
        // half the height of a name of one line: that one is a pill, a longer one keeps the
        // same round corners, clear of its text
        borderRadius: BorderRadius.circular(pillBox('x', ts, double.infinity).height / 2),
        border: Border.all(color: color),
      ),
      child: Text(_onPlate(text), textScaler: ts, textWidthBasis: TextWidthBasis.longestLine, textAlign: align, style: pillStyle),
    ),
  ),
);

/// The four places at the corners of a mark's room [mark] for a name of [s], after the four
/// beside it: a name whose sides are all taken (lines out of its mark that way) still finds one.
List<Rect> cornersOf(Rect mark, Size s, double gap) => [
  Rect.fromLTWH(mark.right + gap, mark.bottom + gap - s.height / 2, s.width, s.height),
  Rect.fromLTWH(mark.left - gap - s.width, mark.bottom + gap - s.height / 2, s.width, s.height),
  Rect.fromLTWH(mark.right + gap, mark.top - gap - s.height / 2, s.width, s.height),
  Rect.fromLTWH(mark.left - gap - s.width, mark.top - gap - s.height / 2, s.width, s.height),
];

// ------------------------------------------------------------------ what names keep off

/// Whether the line from [a] to [b] crosses [r] or lies in it.
bool segHitsRect(Offset a, Offset b, Rect r) {
  if (r.contains(a) || r.contains(b)) return true;
  if (math.max(a.dx, b.dx) < r.left || math.min(a.dx, b.dx) > r.right || math.max(a.dy, b.dy) < r.top || math.min(a.dy, b.dy) > r.bottom) return false;
  double side(Offset p, Offset q, Offset x) => (q.dx - p.dx) * (x.dy - p.dy) - (q.dy - p.dy) * (x.dx - p.dx);
  bool crosses(Offset p, Offset q) {
    final d1 = side(p, q, a), d2 = side(p, q, b), d3 = side(a, b, p), d4 = side(a, b, q);
    return ((d1 > 0 && d2 < 0) || (d1 < 0 && d2 > 0)) && ((d3 > 0 && d4 < 0) || (d3 < 0 && d4 > 0));
  }

  return crosses(r.topLeft, r.topRight) || crosses(r.topRight, r.bottomRight) || crosses(r.bottomRight, r.bottomLeft) || crosses(r.bottomLeft, r.topLeft);
}

/// Line segments on the screen kept by where they are, as [RectGrid] keeps rects: whether a
/// name's box would sit on a line asks only the segments in the cells the box covers.
class SegGrid {
  SegGrid(this.area, {this.cell = 48}) : _nx = RectGrid._across(area.width, cell), _ny = RectGrid._across(area.height, cell);
  final Rect area;
  final double cell;
  final int _nx, _ny;
  late final _cells = List<List<int>?>.filled(_nx * _ny, null);
  final _xy = <double>[]; // each segment's two ends, four numbers

  int _col(double x) => ((x - area.left) / cell).clamp(0.0, _nx - 1.0).floor();
  int _row(double y) => ((y - area.top) / cell).clamp(0.0, _ny - 1.0).floor();

  /// The segment from [a] to [b], the part of it near [area].
  void add(Offset a, Offset b) {
    if (!a.isFinite || !b.isFinite) return;
    // one in a single cell (nearly every one of a long track's): that cell
    if (area.contains(a) && area.contains(b)) {
      final c = _row(a.dy) * _nx + _col(a.dx);
      if (c == _row(b.dy) * _nx + _col(b.dx)) {
        (_cells[c] ??= <int>[]).add(_xy.length ~/ 4);
        _xy
          ..add(a.dx)
          ..add(a.dy)
          ..add(b.dx)
          ..add(b.dy);
        return;
      }
    }
    final near = area.inflate(cell);
    if (math.max(a.dx, b.dx) < near.left || math.min(a.dx, b.dx) > near.right || math.max(a.dy, b.dy) < near.top || math.min(a.dy, b.dy) > near.bottom) return;
    final i = _xy.length ~/ 4;
    _xy
      ..add(a.dx)
      ..add(a.dy)
      ..add(b.dx)
      ..add(b.dy);
    // the cells it passes: points along it a quarter of a cell apart, those near the area (hits
    // looks a quarter of a cell round a box, so none is missed between them)
    var t0 = 0.0, t1 = 1.0;
    final d = b - a;
    // its part inside the area and a cell round it (Liang-Barsky)
    for (final (p, q) in [(-d.dx, a.dx - near.left), (d.dx, near.right - a.dx), (-d.dy, a.dy - near.top), (d.dy, near.bottom - a.dy)]) {
      if (p == 0) {
        if (q < 0) return;
      } else {
        final t = q / p;
        if (p < 0) {
          if (t > t1) return;
          if (t > t0) t0 = t;
        } else {
          if (t < t0) return;
          if (t < t1) t1 = t;
        }
      }
    }
    final n = math.max(1, (d.distance * (t1 - t0) / (cell / 4)).ceil());
    var last = -1;
    for (var k = 0; k <= n; k++) {
      final p = a + d * (t0 + (t1 - t0) * k / n);
      final c = _row(p.dy) * _nx + _col(p.dx);
      if (c == last) continue;
      last = c;
      final l = _cells[c] ??= <int>[];
      if (l.isEmpty || l.last != i) l.add(i);
    }
  }

  /// Every segment of a line through [pts].
  void addLine(List<Offset> pts) {
    for (var i = 1; i < pts.length; i++) {
      add(pts[i - 1], pts[i]);
    }
  }

  /// [l]'s segments where [on] puts them on the screen: a point within a pixel of the one before
  /// left out (a long track's come a fraction of a pixel apart), and none of a line whose box is
  /// nowhere near the screen. Its points are put on the map once ([_onMap]) and only scaled to
  /// the screen after that: a drone's track of thousands of points, asked at every frame.
  void addPolyline(ScreenPoints on, Polyline l) {
    final m = _onMap(l, on.cam.crs.projection), xy = m.xy, n = xy.length ~/ 2;
    if (n < 2) return;
    // its box on the screen (turned with the map), off the area and a cell round it: none of it
    final near = area.inflate(cell);
    var bx0 = double.infinity, by0 = double.infinity, bx1 = double.negativeInfinity, by1 = double.negativeInfinity;
    for (final c in [on.projected(m.x0, m.y0), on.projected(m.x1, m.y0), on.projected(m.x0, m.y1), on.projected(m.x1, m.y1)]) {
      bx0 = math.min(bx0, c.dx);
      by0 = math.min(by0, c.dy);
      bx1 = math.max(bx1, c.dx);
      by1 = math.max(by1, c.dy);
    }
    if (bx1 < near.left || bx0 > near.right || by1 < near.top || by0 > near.bottom) return;
    var prev = on.projected(xy[0], xy[1]);
    for (var i = 1; i < n; i++) {
      final p = on.projected(xy[2 * i], xy[2 * i + 1]);
      if (i < n - 1 && (p - prev).distanceSquared < 1) continue;
      add(prev, p);
      prev = p;
    }
  }

  /// Whether a segment crosses [r] or lies in it.
  bool hits(Rect r) {
    if (_xy.isEmpty) return false;
    final q = r.inflate(cell / 4);
    final x0 = _col(q.left), x1 = _col(q.right), y1 = _row(q.bottom);
    for (var y = _row(q.top); y <= y1; y++) {
      for (var x = x0; x <= x1; x++) {
        final c = _cells[y * _nx + x];
        if (c == null) continue;
        for (final i in c) {
          if (segHitsRect(Offset(_xy[i * 4], _xy[i * 4 + 1]), Offset(_xy[i * 4 + 2], _xy[i * 4 + 3]), r)) return true;
        }
      }
    }
    return false;
  }
}

/// Where [l]'s points are on the map at every zoom ([Projection.projectXY], x and y in turn), and
/// the box round them: worked out once for each line ([SegGrid.addPolyline]).
class _OnMap {
  _OnMap(this.by, this.xy, this.x0, this.y0, this.x1, this.y1);
  final Projection by;
  final Float64List xy;
  final double x0, y0, x1, y1;
  late final runs = LineRuns()..sync(xy);
}

final _onMaps = Expando<_OnMap>('line on the map');

/// A long line's points in runs of [run], the box round each run kept: the part of it near a place is
/// found without looking at all of it. The line may grow at its end ([sync]).
class LineRuns {
  static const run = 16;
  final _box = <double>[]; // x0, y0, x1, y1 of each run, the next run's first point with it
  int _n = 0;

  /// [xy] (each point's x and y in turn) taken in as far as it goes now.
  void sync(List<double> xy) {
    final n = xy.length ~/ 2;
    if (n < _n) {
      _box.clear();
      _n = 0;
    }
    for (var i = math.max(1, _n); i < n; i++) {
      final j = (i - 1) ~/ run * 4;
      final ax = xy[2 * i - 2], ay = xy[2 * i - 1], bx = xy[2 * i], by = xy[2 * i + 1];
      if (j == _box.length) {
        _box
          ..add(math.min(ax, bx))
          ..add(math.min(ay, by))
          ..add(math.max(ax, bx))
          ..add(math.max(ay, by));
        continue;
      }
      if (bx < _box[j]) _box[j] = bx;
      if (by < _box[j + 1]) _box[j + 1] = by;
      if (bx > _box[j + 2]) _box[j + 2] = bx;
      if (by > _box[j + 3]) _box[j + 3] = by;
    }
    _n = n;
  }

  // The shared endpoint is part of both boxes. A crossing cannot be skipped
  // even if neither endpoint falls inside the viewport.
  bool outside(int segment, double left, double top, double right, double bottom) {
    final j = segment ~/ run * 4;
    return _box[j] > right || _box[j+2] < left || _box[j+1] > bottom || _box[j+3] < top;
  }

  /// Whether a part of the line [xy] whose box meets ([x0], [y0], [x1], [y1]) is [on] it, as asked of its
  /// two ends.
  bool any(List<double> xy, (double, double, double, double) near, bool Function(double ax, double ay, double bx, double by) on) {
    final (x0, y0, x1, y1) = near;
    for (var j = 0, at = 0; j < _box.length; j += 4, at += run) {
      if (_box[j] > x1 || _box[j + 2] < x0 || _box[j + 1] > y1 || _box[j + 3] < y0) continue;
      final end = math.min(at + run, _n - 1);
      for (var i = at; i < end; i++) {
        final ax = xy[2 * i], ay = xy[2 * i + 1], bx = xy[2 * i + 2], by = xy[2 * i + 3];
        if (math.max(ax, bx) < x0 || math.min(ax, bx) > x1 || math.max(ay, by) < y0 || math.min(ay, by) > y1) continue;
        if (on(ax, ay, bx, by)) return true;
      }
    }
    return false;
  }
}

_OnMap _onMap(Polyline l, Projection by) {
  final had = _onMaps[l];
  if (had != null && identical(had.by, by)) return had;
  final pts = l.points, xy = Float64List(pts.length * 2);
  var x0 = double.infinity, y0 = double.infinity, x1 = double.negativeInfinity, y1 = double.negativeInfinity;
  for (var i = 0; i < pts.length; i++) {
    final (x, y) = by.projectXY(pts[i]);
    xy[2 * i] = x;
    xy[2 * i + 1] = y;
    x0 = math.min(x0, x);
    y0 = math.min(y0, y);
    x1 = math.max(x1, x);
    y1 = math.max(y1, y);
  }
  return _onMaps[l] = _OnMap(by, xy, x0, y0, x1, y1);
}

/// [l]'s points as [by] gives them, x and y in turn: worked out once for each line.
Float64List lineOnMap(Polyline l, Projection by) => _onMap(l, by).xy;

/// What a layer keeps the names off that is asked about one box at a time ([Keepout.ask]) and not put on
/// the screen whole at every frame: thousands of dots, a drive's track, a drone's. Mostly a few names are
/// on a map, and each looks at a few places.
abstract interface class KeepAsk {
  /// Whether a name's box [r] is on it; a dot of its own, round its point [own], left out.
  bool hits(Rect r, Offset? own);

  /// All of it put down at once: for a map with so many names that asking each time would cost more.
  void into(Keepout k);
}

/// Long lines as names keep off them.
class LinesAsk implements KeepAsk {
  LinesAsk(this.on, Iterable<Polyline> lines, Rect view) {
    final by = on.cam.crs.projection;
    final (x0, y0, x1, y1) = on.projectedBox(view);
    for (final l in lines) {
      final m = _onMap(l, by);
      if (m.xy.length < 4 || m.x1 < x0 || m.x0 > x1 || m.y1 < y0 || m.y0 > y1) continue;
      _ls.add((l, m));
    }
  }
  final ScreenPoints on;
  final _ls = <(Polyline, _OnMap)>[];

  @override
  bool hits(Rect r, Offset? own) {
    if (_ls.isEmpty) return false;
    final q = r.inflate(Keepout.lineClear), near = on.projectedBox(q);
    final (x0, y0, x1, y1) = near;
    for (final (_, m) in _ls) {
      if (m.x1 < x0 || m.x0 > x1 || m.y1 < y0 || m.y0 > y1) continue;
      if (m.runs.any(m.xy, near, (ax, ay, bx, by) => segHitsRect(on.projected(ax, ay), on.projected(bx, by), q))) return true;
    }
    return false;
  }

  @override
  void into(Keepout k) {
    for (final (l, _) in _ls) {
      k.lines.addPolyline(on, l);
    }
  }
}

/// What the names on a map keep off, on the screen as it is now ([view]): its marks (rings, pins,
/// badges: never under a name), its lines and its dots (the wardriven devices': kept off too
/// wherever a name has another place, which is nearly always).
class Keepout {
  Keepout(this.view, {this.also}) : marks = RectGrid(view), dots = RectGrid(view), lines = SegGrid(view);
  final Rect view;
  final RectGrid marks, dots;
  final SegGrid lines;

  /// Another one kept off as well (the map's, under a layer's own: live_drones.dart).
  final Keepout? also;

  /// Lines and dots asked about, not put down ([KeepAsk]).
  void ask(KeepAsk a) => _asks.add(a);
  final _asks = <KeepAsk>[];
  int _asked = 0;

  /// Asked more often than this on one frame (a map full of names), they are put down after all.
  static const manyAsked = 200;

  bool _onAsked(Rect r, Offset? own) {
    if (_asks.isEmpty) return false;
    if (++_asked > manyAsked) {
      for (final a in _asks) {
        a.into(this);
      }
      _asks.clear();
      return dots.hits(r, own: own) || lines.hits(r.inflate(lineClear));
    }
    for (final a in _asks) {
      if (a.hits(r, own)) return true;
    }
    return false;
  }

  /// A line's half width and a hair: a name that only touches one is on it.
  static const lineClear = 2.0;

  /// Whether a name's box [r] is clear of the marks; [strict], of the lines and dots as well. Its
  /// own mark, round its point [own], is the one it goes beside, not one it keeps off; [apart], that
  /// one alone: another's that reaches over its point is kept off too.
  bool clear(Rect r, {bool strict = true, Offset? own, bool apart = false}) =>
      !marks.hits(r, own: own, apart: apart) &&
      (!strict || (!dots.hits(r, own: own) && !lines.hits(r.inflate(lineClear)) && !_onAsked(r, own))) &&
      (also?.clear(r, strict: strict, own: own, apart: apart) ?? true);
}

/// [f] worked out once for each camera and text size: the layers of names on a map ask the same
/// thing in one frame (where the names before theirs went), each layer a time. With [also], once
/// for each of what it gives too (you, gliding while the camera stands).
List<Rect> Function(MapCamera cam, TextScaler ts) perFrame(List<Rect> Function(MapCamera cam, TextScaler ts) f, {Object? Function()? also}) {
  Object? key;
  var val = const <Rect>[];
  return (cam, ts) {
    final k = (cam.center, cam.zoom, cam.rotation, cam.nonRotatedSize, ts, NameRoom.of(cam), also?.call());
    if (k != key) {
      key = k;
      val = f(cam, ts);
    }
    return val;
  };
}

/// Where a marker's box is on the screen ([on]): its point, its size, and where in the box the
/// point is (its alignment), as flutter_map's MarkerLayer puts it (upright: rotate on).
Rect markerBox(ScreenPoints on, Marker m) {
  final p = on.of(m.point);
  final a = m.alignment ?? Alignment.center;
  return Rect.fromLTWH(p.dx - 0.5 * m.width * (1 - a.x), p.dy - 0.5 * m.height * (1 - a.y), m.width, m.height);
}

/// What a map draws that the names on it keep off: its marks ([marks]: markers, each box its mark;
/// [rings]: a CircleLayer's rings), its lines ([lines]), and what its own layers put down on the
/// screen ([more]: the wardrive's dots and tracks, the live drones). [on] works it out for the
/// camera as it is, once for all the layers of names that ask in that frame.
class MapKeep {
  MapKeep({this.marks = const [], this.rings = const [], this.lines = const [], this.more = const [], this.also});
  final List<Marker> marks;
  final List<CircleMarker> rings;
  final List<Polyline> lines;
  final List<void Function(ScreenPoints on, Keepout k)> more;

  /// What else [more] puts down by besides the camera (you, gliding while the camera stands):
  /// worked out again when it changes.
  final Object? Function()? also;
  (Object, Keepout)? _last;

  Keepout on(MapCamera cam) {
    final key = (cam.center, cam.zoom, cam.rotation, cam.nonRotatedSize, also?.call());
    final last = _last;
    if (last != null && last.$1 == key) return last.$2;
    final view = Offset.zero & cam.nonRotatedSize;
    final k = Keepout(view);
    final on = ScreenPoints(cam);
    final near = view.inflate(64);
    for (final m in marks) {
      final r = markerBox(on, m);
      if (r.overlaps(near)) k.marks.add(r);
    }
    for (final c in rings) {
      if (c.useRadiusInMeter) continue; // an area (a fix's error), not a mark
      final p = on.of(c.point);
      if (near.contains(p)) k.marks.add(Rect.fromCircle(center: p, radius: c.radius + c.borderStrokeWidth / 2));
    }
    for (final l in lines) {
      k.lines.addPolyline(on, l);
    }
    for (final f in more) {
      f(on, k);
    }
    _last = (key, k);
    return k;
  }
}

/// Rects on the screen kept by where they are, for asking whether a rect inside [area]
/// overlaps any of them: only the few in the cells it covers are asked, not every one. The
/// answer is the one asking each in turn gives (Rect.overlaps): two rects that overlap share a
/// point inside [area], and so a cell. A rect that misses [area] can overlap nothing inside it
/// and is left out, and so is one the same as one kept already (a crowd heard by one node has
/// its dots all on the node); one that is not all numbers is asked every time.
class RectGrid {
  RectGrid(this.area, {this.cell = 64}) : _nx = _across(area.width, cell), _ny = _across(area.height, cell);
  final Rect area;
  final double cell;
  final int _nx, _ny;
  late final _cells = List<List<Rect>?>.filled(_nx * _ny, null);
  final _odd = <Rect>[];
  final _seen = <Rect>{};

  // (an area with no size yet, or a huge one, is fewer cells: still the same answers)
  static int _across(double w, double cell) => w.isFinite && w > 0 ? (w / cell).ceil().clamp(1, 256) : 1;

  int _col(double x) => ((x - area.left) / cell).clamp(0.0, _nx - 1.0).floor();
  int _row(double y) => ((y - area.top) / cell).clamp(0.0, _ny - 1.0).floor();

  void add(Rect r) {
    if (!r.isFinite) {
      _odd.add(r);
      return;
    }
    if (r.right <= area.left || r.left >= area.right || r.bottom <= area.top || r.top >= area.bottom) return;
    if (!_seen.add(r)) return;
    final x0 = _col(r.left), x1 = _col(r.right), y1 = _row(r.bottom);
    for (var y = _row(r.top); y <= y1; y++) {
      for (var x = x0; x <= x1; x++) {
        (_cells[y * _nx + x] ??= <Rect>[]).add(r);
      }
    }
  }

  void addAll(Iterable<Rect> rs) {
    for (final r in rs) {
      add(r);
    }
  }

  /// Whether [r], inside [area], overlaps any rect added; one round [own] (a name's own mark)
  /// left out ([apart]: only one whose middle is there).
  bool hits(Rect r, {Offset? own, bool apart = false}) {
    bool its(Rect o) => own != null && o.contains(own) && (!apart || (o.center - own).distanceSquared < 144);
    for (final o in _odd) {
      if (o.overlaps(r) && !its(o)) return true;
    }
    final x0 = _col(r.left), x1 = _col(r.right), y1 = _row(r.bottom);
    for (var y = _row(r.top); y <= y1; y++) {
      for (var x = x0; x <= x1; x++) {
        final c = _cells[y * _nx + x];
        if (c == null) continue;
        for (final o in c) {
          if (o.overlaps(r) && !its(o)) return true;
        }
      }
    }
    return false;
  }
}

const _labelStyle = TextStyle(fontFamily: mono, fontSize: 10, fontWeight: FontWeight.w600, letterSpacing: 0.3, height: 1.2);
const _labelPad = EdgeInsets.symmetric(horizontal: 6, vertical: 2.5);
// compact (LabelLayer.compact): a size smaller, closer in
const _smallStyle = TextStyle(fontFamily: mono, fontSize: 8.5, fontWeight: FontWeight.w600, letterSpacing: 0.2, height: 1.2);
const _smallPad = EdgeInsets.symmetric(horizontal: 5, vertical: 1.5);
const _labelMaxW = 180.0; // a longer name wraps (up to 3 lines) rather than being cut short
final _sizes = <(bool, double, String), Size>{};

/// A label's box: its text at the reader's own text size ([ts], the phone's font size, which
/// the label is drawn at too; measured without it, a label outgrew its box and lost its end),
/// wrapped where it would be at the usual size, and its padding and frame.
Size _measure(String s, TextScaler ts, {bool compact = false}) {
  if (!compact) return pillBox(s, ts);
  final style = compact ? _smallStyle : _labelStyle;
  final fs = ts.scale(style.fontSize!);
  return _sizes.putIfAbsent((compact, fs, s), () {
    if (_sizes.length > 4000) _sizes.clear();
    final pad = compact ? _smallPad : _labelPad;
    final tp = TextPainter(
      text: TextSpan(text: s, style: style),
      textScaler: ts,
      maxLines: 3,
      textDirection: TextDirection.ltr,
    )..layout(maxWidth: _labelMaxW * fs / style.fontSize!);
    final w = tp.width + pad.horizontal + 2, h = tp.height + pad.vertical + 2;
    tp.dispose();
    return Size(w.ceilToDouble(), h.ceilToDouble());
  });
}

/// A compact label's corners: half the height of a label of one line, so that one is a pill;
/// a long name wrapped onto more lines keeps the same round corners, clear of its text.
double _smallRadius(TextScaler ts) => _measure('x', ts, compact: true).height / 2;

/// What a label needs at each frame worked out once and kept with it (see [_keptOf]): its
/// point and its line's far end as the map projects them (the same for every zoom), and its
/// box and its pill at the reader's text size. A zoom moves the map every frame, a busy one
/// with hundreds of names on it; the same labels handed down again cost only where they go.
class _Kept {
  _Kept(this.crs, this.x, this.y, this.sx, this.sy);
  final Crs crs;
  final double x, y, sx, sy;
  TextScaler? ts;
  bool compact = false;
  Size size = Size.zero;
  Widget? pill;
}

final _kept = Expando<_Kept>();

_Kept _keptOf(MapLabel l, Crs crs) {
  final k = _kept[l];
  if (k != null && k.crs == crs) return k;
  final (x, y) = crs.projection.projectXY(l.point);
  final s = l.span;
  final (sx, sy) = s == null ? (double.nan, double.nan) : crs.projection.projectXY(s);
  return _kept[l] = _Kept(crs, x, y, sx, sy);
}

/// [l] moved to [p]: the same name, its measured box and its pill kept with it (a name that moves
/// with you each frame is neither measured nor built again each frame).
MapLabel movedLabel(MapLabel l, LatLng p) {
  final n = MapLabel(point: p, text: l.text, color: l.color, edge: l.edge, dot: l.dot, onTap: l.onTap, centred: l.centred, span: l.span, minSpan: l.minSpan);
  final k = _kept[l];
  if (k != null) {
    final (x, y) = k.crs.projection.projectXY(p);
    _kept[n] = _Kept(k.crs, x, y, k.sx, k.sy)
      ..ts = k.ts
      ..compact = k.compact
      ..size = k.size
      ..pill = k.pill;
  }
  return n;
}

/// Where [cam] puts points on the screen: MapCamera.latLngToScreenOffset step for step, with
/// the camera's part worked out once for all of a frame's points (it projects the map's centre
/// twice over for every point it is asked for), and a point projected beforehand ([projected])
/// taken as it is.
class ScreenPoints {
  ScreenPoints(this.cam)
    : scale = cam.crs.scale(cam.zoom),
      mid = cam.crs.latLngToOffset(cam.center, cam.zoom),
      half = cam.nonRotatedSize.center(Offset.zero),
      _cos = math.cos(cam.rotationRad),
      _sin = math.sin(cam.rotationRad);
  final MapCamera cam;
  final double scale;
  final Offset mid, half;
  final double _cos, _sin;

  // a point of the world at this zoom on the screen: turned about the map's middle (MapCamera.rotatePoint
  // makes a matrix for each point it is asked for)
  Offset _at(double px, double py) {
    final dx = px - mid.dx, dy = py - mid.dy;
    if (cam.rotation == 0.0) return Offset(half.dx + dx, half.dy + dy);
    return Offset(half.dx + dx * _cos - dy * _sin, half.dy + dx * _sin + dy * _cos);
  }

  // and back: the part of the world at this zoom that [r] on the screen lies in
  Rect _world(Rect r) {
    final c = r.center - half, w = r.width / 2, h = r.height / 2, co = _cos.abs(), si = _sin.abs();
    return Rect.fromCenter(
      center: Offset(mid.dx + c.dx * _cos + c.dy * _sin, mid.dy - c.dx * _sin + c.dy * _cos),
      width: 2 * (w * co + h * si),
      height: 2 * (w * si + h * co),
    );
  }

  /// The box round [r] (on the screen) as [mercator] takes its points: x0, y0, x1, y1.
  (double, double, double, double) mercatorBox(Rect r) {
    final b = _world(r);
    return (b.left / scale, b.top / scale, b.right / scale, b.bottom / scale);
  }

  /// The box round [r] (on the screen) as [projected] takes its points: x0, y0, x1, y1.
  (double, double, double, double) projectedBox(Rect r) {
    final b = _world(r);
    final (ax, ay) = cam.crs.untransform(b.left, b.top, scale);
    final (bx, by) = cam.crs.untransform(b.right, b.bottom, scale);
    return (math.min(ax, bx), math.min(ay, by), math.max(ax, bx), math.max(ay, by));
  }

  Offset of(LatLng p) {
    final (x, y) = cam.crs.projection.projectXY(p);
    return projected(x, y);
  }

  /// A point as the wardrive layer keeps it (wd_map_layer.dart mercator: Web Mercator on a square
  /// of side 1, the world's pixels at this zoom being [scale] to a side).
  Offset mercator(double x, double y) => _at(x * scale, y * scale);

  /// A point the camera's projection gave ([Projection.projectXY]: the same at every zoom).
  Offset projected(double x, double y) {
    final (px, py) = cam.crs.transform(x, y, scale);
    return _at(px, py);
  }
}

/// A layer of markers as a map drew it last time, each marker kept while it reads the same: a
/// map built again (at each frame of a zoom, or several times a second on a busy mesh) hands
/// down the very same markers, which Flutter goes no further into, and with none changed the
/// very same layer, which keeps where it worked them out to be on the map.
class KeptMarkers {
  var _was = <Object, (Object, Marker)>{};
  var _now = <Object, (Object, Marker)>{};
  List<Marker> _ms = const [];
  MarkerLayer? _layer;

  /// [key]'s marker of last time while [same] reads as it did then; else [make]'s.
  Marker get(Object key, Object same, Marker Function() make) {
    final w = _was[key];
    final m = w != null && w.$1 == same ? w.$2 : make();
    _now[key] = (same, m);
    return m;
  }

  /// The layer of [ms] (upright on a turned map), last time's when they are the very same
  /// markers. What was not asked for again since is let go.
  MarkerLayer layer(List<Marker> ms) {
    final was = _was;
    _was = _now;
    _now = was..clear();
    final l = _layer;
    if (l != null && ms.length == _ms.length) {
      var same = true;
      for (var i = 0; i < ms.length && same; i++) {
        same = identical(ms[i], _ms[i]);
      }
      if (same) return l;
    }
    _ms = ms;
    return _layer = MarkerLayer(rotate: true, markers: ms);
  }
}

/// The labels of every dot, placed where they fit. Goes last in FlutterMap's children.
/// [compact]: smaller, each a pill (rounded to half its height), for many names close
/// together (the wardriven devices'); the other maps' labels keep the regular size.
class LabelLayer extends StatelessWidget {
  const LabelLayer({super.key, required this.labels, this.compact = false, this.avoid = const [], this.avoidOf, this.dot, this.keep});
  final List<MapLabel> labels;
  final bool compact;

  /// What the labels keep off besides the dots (screen rects: another layer's marks and names
  /// drawn over them).
  final List<Rect> avoid;

  /// What they keep off worked out for the camera as it is (another layer's names, placed
  /// before them), with [avoid].
  final List<Rect> Function(MapCamera cam, TextScaler ts)? avoidOf;

  /// Every label's dot when given, in place of each one's own [MapLabel.dot] (the wardriven
  /// devices' dots, one size that grows with the zoom): the labels can then be the same from
  /// one frame of a zoom to the next.
  final Rect? dot;

  /// What the map draws, which the names keep off: its marks, lines and dots ([MapKeep]).
  final MapKeep? keep;

  @override
  Widget build(BuildContext context) {
    final cam = MapCamera.of(context);
    final view = cam.nonRotatedSize;
    final ts = MediaQuery.maybeTextScalerOf(context) ?? TextScaler.noScaling;
    final on = ScreenPoints(cam);
    final kept = [for (final l in labels) _keptOf(l, cam.crs)];
    final anchors = [for (final k in kept) on.projected(k.x, k.y)];
    final skip = [for (final (i, l) in labels.indexed) l.span != null && l.minSpan > 0 && (on.projected(kept[i].sx, kept[i].sy) - anchors[i]).distance * 2 < l.minSpan];
    // each label's box, measured when it is first drawn (or the text size changes) and kept
    // with it; its pill is made when it is first placed
    for (final (i, l) in labels.indexed) {
      final k = kept[i];
      if (k.ts == ts && k.compact == compact) continue;
      k
        ..ts = ts
        ..compact = compact
        ..size = _measure(l.text, ts, compact: compact)
        ..pill = null;
    }
    final rects = placeLabels(
      anchors,
      [for (final l in labels) dot ?? l.dot],
      [for (final k in kept) k.size],
      view,
      centred: [for (final l in labels) l.centred],
      skip: skip,
      avoid: [...avoid, ...?avoidOf?.call(cam, ts)],
      keep: keep?.on(cam),
    );
    // a regular name in the one look every name on the maps has (pill: white in a frame of its
    // mark's colour, flat); the wardriven devices' many small ones plainer
    final round = BorderRadius.circular(_smallRadius(ts));
    Widget pillOf(MapLabel l) => !compact
        ? pill(l.text, l.edge ?? l.color, ts, onTap: l.onTap, align: TextAlign.center)
        : GestureDetector(
            onTap: l.onTap,
            child: Container(
              padding: _smallPad,
              alignment: Alignment.center,
              decoration: BoxDecoration(
                color: C.bg.withValues(alpha: 0.86),
                borderRadius: round,
                border: Border.all(color: (l.edge ?? l.color).withValues(alpha: 0.7)),
              ),
              child: Text(l.text, maxLines: 3, textAlign: TextAlign.center, textScaler: ts, style: _smallStyle.copyWith(color: l.color)),
            ),
          );
    // each pill keyed by its text (and which of that text it is): from frame to frame, and when
    // the map is built again with the same names, a name keeps its own pill on the screen
    // instead of taking over the one of whichever name was placed before it
    final nth = <String, int>{};
    return OverflowBox(
      minWidth: view.width,
      maxWidth: view.width,
      minHeight: view.height,
      maxHeight: view.height,
      child: Stack(
        children: [
          for (final (i, l) in labels.indexed)
            if (rects[i] case final r?) Positioned.fromRect(key: ValueKey((l.text, nth[l.text] = (nth[l.text] ?? -1) + 1)), rect: r, child: kept[i].pill ??= pillOf(l)),
        ],
      ),
    );
  }
}

// ------------------------------------------------------------------ trails

// ------------------------------------------------------------------ the phone

/// Asks for the phone's location the polite way: says why first, and where to go when it
/// was refused for good. True when the map may use it. A computer with nothing to give it
/// (Linux with no GeoClue) says so.
Future<bool> askLocation(BuildContext context) async {
  try {
    if (!await Geolocator.isLocationServiceEnabled()) {
      App.I.m.toast('location is off on $thisMachine: turn it on to see yourself on the map');
      return false;
    }
    if (await LinuxLocation.whyNone() case final why?) {
      App.I.m.toast(why);
      return false;
    }
    var p = await Geolocator.checkPermission();
    if (p == LocationPermission.deniedForever) {
      App.I.m.toast("location isn't allowed for this app: allow it in $theMachine's settings");
      return false;
    }
    if (p == LocationPermission.denied) {
      if (!context.mounted) return false;
      final ok = await confirm(
        context,
        'Show where you are?',
        'The map puts a dot where $theMachine is, which way it moves and the way it came. The position stays on $theMachine.',
        yes: 'Allow',
        color: C.me,
      );
      if (!ok) return false;
      p = await Geolocator.requestPermission();
    }
    await LinuxLocation.asked(p);
    return allowedHere(p);
  } catch (_) {
    return false;
  }
}

/// What you (you and your Recon: one marker) and the mesh's other nodes can be on the maps:
/// id -> (name, the board's art). No plain dot: every choice is a picture. Ids from before (the ninja, the
/// Phosphor icons) show as the default ([meIconId], [nodeIconId]).
const meIcons = <String, (String, String?)>{
  'hawk': ('Hawk', ArtPin.hawk),
  'bear': ('Bear', ArtPin.bear),
  'bigfoot': ('Bigfoot', ArtPin.bigfoot),
  'raccoon': ('Raccoon', ArtPin.raccoon),
  'squirrel': ('Squirrel', ArtPin.squirrel),
  'groundhog': ('Groundhog', ArtPin.marmot),
  'spider': ('Spider', ArtPin.spider),
  'skull': ('Skull', ArtPin.skull),
  'jar': ('Jar', ArtPin.jar),
  'quad': ('Quad', ArtPin.quad),
  'car': ('Car', ArtPin.car),
};

/// The node that is you: the board on this phone (its own node id, from its status), home
/// of the mesh or a remote. Not the mesh's home as such: that may be a hub back at base.
/// The gestures a map takes while it is locked on something (you, a node, a drone, a pilot): it
/// zooms (a pinch, a double tap, the wheel) and turns about what it is locked on, and nothing moves
/// it off it (no drag, no fling, no two-finger move): only the lock's own button lets go. Not
/// locked, [base].
int lockedFlags(bool locked, [int base = InteractiveFlag.all]) =>
    locked ? base & ~(InteractiveFlag.drag | InteractiveFlag.flingAnimation | InteractiveFlag.pinchMove) : base;

bool isMine(FleetNode n) {
  final id = Board.I.nodeId;
  return id.isNotEmpty && n.id.toUpperCase() == id.toUpperCase();
}

/// The icon id to draw for [id]: itself when it is one of [meIcons], else the hawk.
String meIconId(String id) => meIcons.containsKey(id) ? id : 'hawk';

/// The node icon id to draw for [id]: itself when it is one of [meIcons], else the skull.
String nodeIconId(String id) => meIcons.containsKey(id) ? id : 'skull';

/// A mesh node (not yours) as picked in Settings: the board's art in [color], or a dot.
class NodeBadge extends StatelessWidget {
  const NodeBadge(this.color, {super.key, this.size = 18, this.icon, this.node});
  final Color color;
  final double size;
  final String? icon;
  final String? node; // the node's id: its own icon when it has one
  @override
  Widget build(BuildContext context) {
    final art = meIcons[nodeIconId(icon ?? nodeIconOf(node))]!.$2;
    if (art == null) {
      return Container(
        width: size * 0.7,
        height: size * 0.7,
        decoration: BoxDecoration(color: color, shape: BoxShape.circle, border: Border.all(color: C.bg, width: 1.5)),
      );
    }
    return ArtPin(art, color, size: size);
  }
}

/// The icon node [id] wears: its own, else the one every node wears.
String nodeIconOf(String? id) => App.I.s.nodeIcons[id] ?? App.I.s.nodeIcon;

/// An icon's name under it: one word, never broken in two.
Widget _iconName(String name, Color? color) => FittedBox(
  fit: BoxFit.scaleDown,
  child: Text(name, maxLines: 1, softWrap: false, style: T.meta.copyWith(fontSize: 11, color: color)),
);

/// Pick the icon the mesh's other nodes wear on the maps, or with [node] that one node's
/// own (Same as the others drops it). True when it changed.
Future<bool> pickNodeIcon(BuildContext context, {String? node, String? label}) async {
  final s = App.I.s;
  final own = node == null ? null : s.nodeIcons[node];
  final cur = node == null ? nodeIconId(s.nodeIcon) : (own == null ? '' : nodeIconId(own));
  final id = await showSheet<String>(
    context: context,
    builder: (c) => SafeArea(
      child: SingleChildScrollView(
        padding: const EdgeInsets.fromLTRB(16, 4, 16, 16),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text(node == null ? 'NODE ICON (EVERY NODE)' : 'ICON FOR ${(label ?? node).toUpperCase()}', style: T.label),
            const SizedBox(height: 14),
            Wrap(
              spacing: CarSheet.of(c) ? 6 : 10,
              runSpacing: 12,
              children: [
                if (node != null)
                  GestureDetector(
                    onTap: () => Navigator.pop(c, ''),
                    child: SizedBox(
                      width: CarSheet.of(c) ? 76 : 68, // (a car's words are larger)
                      child: Column(
                        children: [
                          Container(
                            width: 52,
                            height: 52,
                            alignment: Alignment.center,
                            decoration: BoxDecoration(
                              borderRadius: BorderRadius.circular(3),
                              border: Border.all(color: cur.isEmpty ? C.accent : C.silkLine, width: cur.isEmpty ? 2 : 1),
                            ),
                            child: NodeBadge(C.accent, icon: s.nodeIcon, size: 34),
                          ),
                          const SizedBox(height: 4),
                          Text('As the others', style: T.meta.copyWith(fontSize: 11, color: cur.isEmpty ? C.accent : null)),
                        ],
                      ),
                    ),
                  ),
                for (final e in meIcons.entries)
                  GestureDetector(
                    onTap: () => Navigator.pop(c, e.key),
                    child: SizedBox(
                      width: CarSheet.of(c) ? 76 : 68, // (a car's words are larger)
                      child: Column(
                        children: [
                          Container(
                            width: 52,
                            height: 52,
                            alignment: Alignment.center,
                            decoration: BoxDecoration(
                              borderRadius: BorderRadius.circular(3),
                              border: Border.all(color: e.key == cur ? C.accent : C.silkLine, width: e.key == cur ? 2 : 1),
                            ),
                            child: NodeBadge(C.accent, icon: e.key, size: 34),
                          ),
                          const SizedBox(height: 4),
                          _iconName(e.value.$1, e.key == cur ? C.accent : null),
                        ],
                      ),
                    ),
                  ),
              ],
            ),
          ],
        ),
      ),
    ),
  );
  if (id == null || id == cur) return false;
  if (node == null) {
    s.nodeIcon = id;
  } else if (id.isEmpty) {
    s.nodeIcons.remove(node);
  } else {
    s.nodeIcons[node] = id;
  }
  await s.save();
  App.I.m.changed();
  return true;
}

/// A ninja's head: black hood, a band of your color across it, the eye slit, the knot.
class NinjaGlyph extends StatelessWidget {
  const NinjaGlyph({super.key, this.size = 22, this.color});
  final double size;
  final Color? color; // yours (C.me) when not given
  @override
  Widget build(BuildContext context) => CustomPaint(size: Size.square(size), painter: _Ninja(color ?? C.me));
}

class _Ninja extends CustomPainter {
  _Ninja(this.c);
  final Color c;
  @override
  void paint(Canvas cv, Size sz) {
    final w = sz.width, r = w * 0.42, ctr = Offset(w * 0.48, w * 0.52);
    // the knot's tails, behind the head
    final tail = Paint()..color = c;
    final t = ui.Path()
      ..moveTo(ctr.dx + r * 0.75, ctr.dy - r * 0.25)
      ..lineTo(w * 0.99, ctr.dy - r * 0.62)
      ..lineTo(w * 0.94, ctr.dy - r * 0.05)
      ..close()
      ..moveTo(ctr.dx + r * 0.75, ctr.dy - r * 0.1)
      ..lineTo(w * 0.97, ctr.dy + r * 0.42)
      ..lineTo(w * 0.86, ctr.dy + r * 0.5)
      ..close();
    cv.drawPath(t, tail);
    // the hood
    cv.drawCircle(ctr, r, Paint()..color = const Color(0xFF0B0E12));
    cv.drawCircle(
      ctr,
      r,
      Paint()
        ..color = c
        ..style = PaintingStyle.stroke
        ..strokeWidth = w * 0.07,
    );
    // the band and the slit in it
    final band = Rect.fromCenter(center: ctr.translate(0, -r * 0.12), width: r * 2, height: r * 0.62);
    cv.save();
    cv.clipPath(ui.Path()..addOval(Rect.fromCircle(center: ctr, radius: r)));
    cv.drawRect(band, Paint()..color = c);
    final slit = RRect.fromRectAndRadius(Rect.fromCenter(center: band.center, width: r * 1.5, height: r * 0.34), Radius.circular(r * 0.17));
    cv.drawRRect(slit, Paint()..color = const Color(0xFF0B0E12));
    // the eyes
    final eye = Paint()..color = const Color(0xFFF2F5F8);
    cv.drawOval(Rect.fromCenter(center: band.center.translate(-r * 0.36, 0), width: r * 0.42, height: r * 0.2), eye);
    cv.drawOval(Rect.fromCenter(center: band.center.translate(r * 0.36, 0), width: r * 0.42, height: r * 0.2), eye);
    cv.restore();
  }

  @override
  bool shouldRepaint(_Ninja o) => o.c != c;
}

/// You, as picked in Settings (meIcons): the board's art in your color, dark-edged like
/// every map marker.
class MeBadge extends StatelessWidget {
  const MeBadge({super.key, this.icon, this.size = 26});
  final String? icon;
  final double size;
  @override
  Widget build(BuildContext context) {
    final id = meIconId(icon ?? App.I.s.meIcon);
    final art = meIcons[id]?.$2;
    if (art == null) {
      return Container(
        width: size * 0.7,
        height: size * 0.7,
        decoration: BoxDecoration(
          color: C.me,
          shape: BoxShape.circle,
          border: Border.all(color: C.text, width: 2),
        ),
      );
    }
    return ArtPin(art, C.me, size: size);
  }
}

/// A marker that is locked on: the same marker, a green ring round it.
class LockRing extends StatelessWidget {
  const LockRing({super.key, required this.child});
  final Widget child;
  @override
  Widget build(BuildContext context) => Stack(
    alignment: Alignment.center,
    children: [
      Container(
        width: 40,
        height: 40,
        decoration: BoxDecoration(
          shape: BoxShape.circle,
          color: C.green.withValues(alpha: 0.12),
          border: Border.all(color: C.green, width: 2.5),
        ),
      ),
      child,
    ],
  );
}

/// The way the Recon on this phone points, for the maps' you ([MeDot]): its last HDG line's true
/// heading (recon_ctl.dart), to the degree, while that line is under [hdgFreshS] old; null with
/// none (no Recon on the phone, firmware without HDG, no north yet, the lines stopped). Listened
/// to, it follows the board and goes back to null by itself once the lines stop coming.
class ReconHeading extends ChangeNotifier {
  ReconHeading({Board? board}) : _board = board;
  static ReconHeading I = ReconHeading();
  final Board? _board;
  Board get board => _board ?? Board.I;

  bool _on = false;
  double? _v;
  Timer? _stale;
  double _staleFor = -1; // the line the stale timer is set for (its time)

  /// The heading to draw now (degrees true, 0 to 359), or null.
  double? get value => _on ? _v : _read();

  double? _read() {
    final d = board.ctl.headingAt(board.now);
    return d == null ? null : d.roundToDouble() % 360;
  }

  /// It goes by the board's own lines (else it is told: auto_map.dart).
  bool get follows => true;

  @override
  void addListener(VoidCallback listener) {
    super.addListener(listener);
    if (_on || !follows) return;
    _on = true;
    board.addListener(_check);
    _check(quiet: true);
  }

  @override
  void removeListener(VoidCallback listener) {
    super.removeListener(listener);
    if (hasListeners || !_on) return;
    _on = false;
    board.removeListener(_check);
    _stale?.cancel();
    _stale = null;
    _staleFor = -1;
  }

  void _check({bool quiet = false}) {
    final v = _read();
    // stale by itself once its line is [hdgFreshS] old: looked at again then (set once a line,
    // not at every change of the board)
    final ts = board.ctl.hdgTs;
    if (v == null) {
      _stale?.cancel();
      _stale = null;
      _staleFor = -1;
    } else if (ts != _staleFor) {
      _staleFor = ts;
      _stale?.cancel();
      _stale = Timer(Duration(milliseconds: ((ts + hdgFreshS - board.now) * 1000).ceil().clamp(0, 60000) + 20), () {
        _staleFor = -1;
        _check();
      });
    }
    if (v == _v) return;
    _v = v;
    if (!quiet) notifyListeners();
  }

  @override
  void dispose() {
    _stale?.cancel();
    if (_on) board.removeListener(_check);
    super.dispose();
  }
}

/// The way you face, as a cone out from your icon ([MeDot]), turned [deg] (degrees, clockwise from
/// the top): [solid] for the Recon's own heading (its motion sensor, from a true north), an
/// outline for the GPS's course while you move. Its base [inner] px out from the middle, clear of
/// your icon, its tip [coneLen] further (through the lock's ring, past the marker's box: it paints
/// outside it). Flat, as everything on the maps: a dark edge, no glow.
class HeadingCone extends CustomPainter {
  const HeadingCone(this.deg, {required this.solid, required this.color, this.inner = 16});
  final double deg, inner;
  final bool solid;
  final Color color;

  /// How long the cone is, half its base, and how deep the notch in its base (px): an arrowhead,
  /// long and notched, so which way it points reads at a glance (an even triangle points nowhere).
  static const coneLen = 12.0, halfBase = 6.5, notch = 3.5;

  @override
  void paint(Canvas canvas, Size s) {
    canvas.save();
    canvas.translate(s.width / 2, s.height / 2);
    canvas.rotate(deg * math.pi / 180);
    final cone = ui.Path()
      ..moveTo(0, -inner - coneLen)
      ..lineTo(halfBase, -inner)
      ..lineTo(0, -inner - notch)
      ..lineTo(-halfBase, -inner)
      ..close();
    Paint edge(double w, Color c) => Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = w
      ..strokeJoin = StrokeJoin.round
      ..color = c;
    if (solid) {
      canvas.drawPath(cone, edge(3, C.bg));
      canvas.drawPath(cone, Paint()..color = color);
    } else {
      canvas.drawPath(cone, edge(4.2, C.bg));
      canvas.drawPath(cone, edge(2, color));
    }
    canvas.restore();
  }

  @override
  bool shouldRepaint(HeadingCone o) => o.deg != deg || o.solid != solid || o.color != color || o.inner != inner;
}

/// You on the map: your icon, a cone the way you face, and a green ring round it while the map is
/// locked on you (following): flat, as every lock's ring ([LockRing]). The cone is the Recon's own
/// heading, drawn solid, while the Recon on this phone gives one ([ReconHeading]: its HDG lines);
/// else the GPS's [course] while you move, drawn as an outline; else none. On a map it turns with
/// the map (its marker is kept upright: MarkerLayer rotate). On the foxhunt map ([caret]) you are a
/// caret instead (the user: "Caret only on foxhunt"): [MeCaret], its lock a faint ring well out.
class MeDot extends StatelessWidget {
  const MeDot({super.key, this.course, this.locked = false, this.size = 26, this.heading, this.caret = false, this.driving = false});

  /// The GPS's course (degrees from north) while you move, null standing.
  final double? course;

  /// Moving faster than a walk ([drivingMps]): the GPS's course wins over the Recon's own heading, whose compass a
  /// car's metal and a board lying any way in it throw off. Standing or walking, the Recon's heading wins.
  final bool driving;

  /// Faster than this (m/s, about 9 km/h) you are driving, not walking.
  static const drivingMps = 2.5;
  final bool locked;

  /// Your icon's size (your Recon's marker on the MAP tab is a little smaller); the caret's.
  final double size;

  /// The Recon's heading to go by instead of [ReconHeading.I] (tests).
  final ReconHeading? heading;

  /// The foxhunt map's you: one caret the way you face (solid, outlined, or with no way known a
  /// plain dot), in place of your icon and its cone; locked on you, a faint ring well out round
  /// it ([MeCaret.locked]) in place of the lock's ring.
  final bool caret;

  @override
  Widget build(BuildContext context) {
    final h = heading ?? ReconHeading.I;
    return ListenableBuilder(
      listenable: h,
      builder: (context, _) {
        final recon = h.value;
        final deg = driving && course != null ? course : recon ?? course;
        final turn = MapCamera.maybeOf(context)?.rotation ?? 0;
        // (the cone's tip reaches past the marker's box: not clipped to it)
        return Stack(
          alignment: Alignment.center,
          clipBehavior: Clip.none,
          children: [
            if (locked && !caret)
              Container(
                width: 40,
                height: 40,
                decoration: BoxDecoration(
                  shape: BoxShape.circle,
                  color: C.green.withValues(alpha: 0.12),
                  border: Border.all(color: C.green, width: 2.5),
                ),
              ),
            if (caret)
              // the foxhunt map: the caret the way you face, or the plain dot; the lock's faint ring
              // painted by it, well out
              CustomPaint(size: Size.square(size), painter: MeCaret(deg == null ? null : deg + turn, solid: recon != null, color: C.me, locked: locked))
            else ...[
              MeBadge(icon: App.I.s.meIcon, size: size), // not const: your new icon or color shows at once
              // over your icon and the ring, a gap clear of the icon: never hidden by either
              if (deg != null) CustomPaint(size: const Size.square(44), painter: HeadingCone(deg + turn, solid: recon != null, color: C.me, inner: size / 2 + 3)),
            ],
          ],
        );
      },
    );
  }
}

/// You on the foxhunt map ([MeDot.caret]), drawn to read at a glance on any tiles (the user, in
/// SPIN: "i cant tell which way this thing is pointed"): with a way known, a big caret (an
/// arrowhead, its back notched) pointing [deg] degrees from the top of the screen, filled in your
/// colour for the Recon's own heading ([solid]), else for the GPS's course a thick line of your
/// colour round a dark inside, so it reads on satellite pictures as on the yellow of the heat; a
/// dark edge round either. With no way known ([deg] null) one plain dot, no ring: nothing that
/// points, nothing like the hunt's rings and marks. Locked on you ([locked]) a faint thin ring
/// well out round it, never a target with it. Flat: no glow.
class MeCaret extends CustomPainter {
  const MeCaret(this.deg, {required this.solid, required this.color, this.locked = false});
  final double? deg;
  final bool solid;
  final Color color;
  final bool locked;

  /// The lock's ring: its radius (px, past the caret's tip), its line and how strong it is.
  static const lockR = 29.0, lockW = 1.5, lockA = 0.55;

  /// The plain dot (no way known): its radius and its dark edge, as parts of the caret's.
  static const dotK = 0.4, dotEdge = 2.5;

  /// The caret's dark edge (filled); the outlined caret's dark line under its line of colour.
  static const solidEdge = 3.5, outEdge = 7.0, outLine = 3.25;

  @override
  void paint(Canvas canvas, Size s) {
    final r = s.shortestSide / 2, mid = s.center(Offset.zero);
    Paint stroke(double w, Color c) => Paint()
      ..style = PaintingStyle.stroke
      ..strokeWidth = w
      ..strokeJoin = StrokeJoin.round
      ..color = c;
    if (locked) canvas.drawCircle(mid, lockR, stroke(lockW, C.green.withValues(alpha: lockA)));
    final d = deg;
    if (d == null) {
      // no way known: you here, a dot and nothing more
      canvas.drawCircle(mid, r * dotK + dotEdge, Paint()..color = C.bg);
      canvas.drawCircle(mid, r * dotK, Paint()..color = color);
      return;
    }
    canvas.save();
    canvas.translate(mid.dx, mid.dy);
    canvas.rotate(d * math.pi / 180);
    final caret = ui.Path()
      ..moveTo(0, -r)
      ..lineTo(r * 0.78, r * 0.8)
      ..lineTo(0, r * 0.34)
      ..lineTo(-r * 0.78, r * 0.8)
      ..close();
    if (solid) {
      canvas.drawPath(caret, stroke(solidEdge, C.bg));
      canvas.drawPath(caret, Paint()..color = color);
    } else {
      canvas.drawPath(caret, stroke(outEdge, C.bg));
      canvas.drawPath(caret, Paint()..color = C.bg);
      canvas.drawPath(caret, stroke(outLine, color));
    }
    canvas.restore();
  }

  @override
  bool shouldRepaint(MeCaret o) => o.deg != deg || o.solid != solid || o.color != color || o.locked != locked;
}

/// [deg] (degrees from north) in words: north, north east, ... north west.
String compassOf(double deg) => const ['north', 'north east', 'east', 'south east', 'south', 'south west', 'west', 'north west'][((deg % 360 + 22.5) % 360 / 45).floor()];

/// What your card says of the cone on your icon, from the Recon on this phone's HDG lines ([c],
/// as of [now]): the way it points and where its north came from; with no north yet, how to give
/// it one; its lines stopped, that the cone is the GPS's. Null with no HDG ever heard on this link.
String? headingNoteText(ReconCtl c, double now) {
  if (c.hdgTs <= 0) return null;
  if (now - c.hdgTs >= hdgFreshS) return 'The Recon\'s heading has stopped coming: an outlined arrow on your icon is your GPS course while you move.';
  final d = c.hdgDeg;
  if (d == null || c.hdgNorth == 'none') return 'The Recon has no north yet: walk a few steps with the Recon pointing ahead.';
  final from = c.hdgNorth == 'set' ? 'north set by hand' : 'north from a straight walk';
  return 'The solid arrow on your icon is the way the Recon points: ${d.round() % 360}° ${compassOf(d)}, $from.';
}

/// The line on your card about the cone on your icon ([headingNoteText]), following the Recon as
/// its lines come; nothing without them.
class HeadingNote extends StatelessWidget {
  const HeadingNote({super.key, this.board});
  final Board? board; // Board.I unless given (tests)

  @override
  Widget build(BuildContext context) {
    final b = board ?? Board.I;
    return SelectBuilder<String?>(
      listenable: b,
      select: () => headingNoteText(b.ctl, b.now),
      builder: (context) {
        final t = headingNoteText(b.ctl, b.now);
        if (t == null) return const SizedBox.shrink();
        final none = b.ctl.hdgDeg == null;
        return Padding(
          padding: const EdgeInsets.only(top: 8),
          child: Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Icon(none ? Ph.compass : PhF.navigationArrow, size: 15, color: none ? C.amber : C.me),
              const SizedBox(width: 8),
              Expanded(child: Text(t, style: T.meta.copyWith(fontSize: 12.5, height: 1.35, color: C.soft))),
            ],
          ),
        );
      },
    );
  }
}

/// Every map keeps the world filling the screen: it never zooms or pans out to where the
/// background shows above or below the map (the Mercator world ends at ±85.05°).
const worldOnly = CameraConstraint.containLatitude(85.05112878, -85.05112878);

/// How long a node radiates after a detection (s), and how many rings are out at once.
const pingS = 3.0;

/// Red rings radiating out of a node each time it detects something (a device or a drone),
/// like the Tab5. Only while a ping is fresh;
/// nothing is drawn, and no frame is spent, when the fleet is quiet.
class NodePings extends StatefulWidget {
  const NodePings({super.key, this.you, this.youAt});

  /// Your Recon's id, and where you are drawn now: its rings go round you there.
  final String? you;
  final LatLng? Function()? youAt;
  @override
  State<NodePings> createState() => _NodePingsState();
}

class _NodePingsState extends State<NodePings> with SingleTickerProviderStateMixin {
  late final Ticker _t;
  @override
  void initState() {
    super.initState();
    _t = createTicker((_) {
      if (mounted) setState(() {});
    });
    App.I.m.addListener(_wake);
    _wake();
  }

  static double get _now => clockNow();

  bool get _any => App.I.m.nodePings.values.any((p) => _now - p.$1 < pingS);

  void _wake() {
    if (_any && !_t.isActive) _t.start();
  }

  @override
  void dispose() {
    App.I.m.removeListener(_wake);
    _t.dispose();
    super.dispose();
  }

  // a detection on a node flashes red rings round it, whatever caught it
  static Color _col(String kind) => C.red;

  @override
  Widget build(BuildContext context) {
    final m = App.I.m;
    final now = _now;
    if (!_any && _t.isActive) _t.stop();
    final you = widget.you?.toUpperCase();
    LatLng at(String id) {
      final n = m.nodes[id]!;
      return (id.toUpperCase() == you ? widget.youAt?.call() : null) ?? LatLng(n.lat!, n.lon!);
    }

    return MarkerLayer(rotate: true, 
      markers: [
        for (final e in m.nodePings.entries)
          if (now - e.value.$1 < pingS && (m.nodes[e.key]?.hasPos ?? false))
            Marker(
              point: at(e.key),
              width: 140,
              height: 140,
              child: IgnorePointer(
                child: CustomPaint(painter: _Rings((now - e.value.$1) / pingS, _col(e.value.$2))),
              ),
            ),
      ],
    );
  }
}

class _Rings extends CustomPainter {
  _Rings(this.t, this.c);
  final double t; // 0..1 through the ping
  final Color c;
  @override
  void paint(Canvas canvas, Size s) {
    final o = s.center(Offset.zero);
    const rings = 3;
    for (var i = 0; i < rings; i++) {
      // each ring leaves the node a third of a second after the one before, and fades out
      final k = ((t * pingS - i * 0.35) / 1.4).clamp(0.0, 1.0);
      if (k <= 0 || k >= 1) continue;
      final r = 10 + 58 * k;
      final p = Paint()
        ..style = PaintingStyle.stroke
        ..strokeWidth = 2.5 * (1 - k) + 0.8
        ..color = c.withValues(alpha: 0.85 * (1 - k));
      canvas.drawCircle(o, r, p);
    }
  }

  @override
  bool shouldRepaint(_Rings old) => old.t != t || old.c != c;
}


/// Your icon on the maps: a grid of them, the current one ringed. True when it changed.
Future<bool> pickMeIcon(BuildContext context) async {
  final s = App.I.s;
  final id = await showSheet<String>(
    context: context,
    builder: (c) => SafeArea(
      child: SingleChildScrollView(
        padding: const EdgeInsets.fromLTRB(16, 4, 16, 16),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Text('YOUR ICON (YOU AND YOUR RECON)', style: T.label),
            const SizedBox(height: 10),
            StatefulBuilder(
              builder: (c2, set) => Wrap(
                spacing: 8,
                runSpacing: 8,
                children: [
                  for (final col in C.mePalette)
                    GestureDetector(
                      onTap: () async {
                        s.meColor = col.toARGB32();
                        C.me = col;
                        await s.save();
                        App.I.m.changed();
                        set(() {});
                        if (c.mounted) (c as Element).markNeedsBuild();
                      },
                      child: Container(
                        width: CarSheet.of(c) ? carKeyH : 30,
                        height: CarSheet.of(c) ? carKeyH : 30,
                        decoration: BoxDecoration(
                          color: col,
                          shape: BoxShape.circle,
                          border: Border.all(color: col.toARGB32() == C.me.toARGB32() ? C.text : C.bg, width: 3),
                        ),
                      ),
                    ),
                ],
              ),
            ),
            const SizedBox(height: 14),
            Wrap(
              spacing: CarSheet.of(c) ? 6 : 10,
              runSpacing: 12,
              children: [
                for (final e in meIcons.entries)
                  GestureDetector(
                    onTap: () => Navigator.pop(c, e.key),
                    child: SizedBox(
                      width: CarSheet.of(c) ? 76 : 68, // (a car's words are larger)
                      child: Column(
                        children: [
                          Container(
                            width: 52,
                            height: 52,
                            alignment: Alignment.center,
                            decoration: BoxDecoration(
                              borderRadius: BorderRadius.circular(3),
                              border: Border.all(color: e.key == meIconId(s.meIcon) ? C.me : C.silkLine, width: e.key == meIconId(s.meIcon) ? 2 : 1),
                            ),
                            child: MeBadge(icon: e.key, size: 34),
                          ),
                          const SizedBox(height: 4),
                          _iconName(e.value.$1, e.key == meIconId(s.meIcon) ? C.me : null),
                        ],
                      ),
                    ),
                  ),
              ],
            ),
          ],
        ),
      ),
    ),
  );
  if (id == null || id == meIconId(s.meIcon)) return false;
  s.meIcon = id;
  await s.save();
  App.I.m.changed();
  return true;
}

/// Your card on a map (tap your own icon): follow you, your track on or off ([track]: the
/// wardrive map's; null, none), your icon, and a line on the cone on your icon ([HeadingNote]: the
/// Recon's heading, or how to give it a north). Returns follow / track / icon / hide, or null.
Future<String?> meSheet(BuildContext context, {required bool following, bool? track, String? where, bool canHide = true}) {
  return showSheet<String>(
    context: context,
    builder: (c) => SafeArea(
      child: SingleChildScrollView(
        padding: const EdgeInsets.fromLTRB(16, 0, 16, 12),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Row(
              children: [
                MeBadge(icon: App.I.s.meIcon, size: 30),
                const SizedBox(width: 12),
                Expanded(child: Text('You', style: T.title.copyWith(fontSize: 20))),
                if (following) Tag('Following', color: C.me),
              ],
            ),
            if (where != null) ...[const SizedBox(height: 6), Text(where, style: T.code)],
            const HeadingNote(),
            const SizedBox(height: 12),
            ActionStrip([
              (following ? 'Following' : 'Follow me', following ? PhF.navigationArrow : Ph.navigationArrow, C.me, () => Navigator.pop(c, 'follow')),
              if (track != null) (track ? 'Track on' : 'Track off', Ph.path, track ? C.green : C.text, () => Navigator.pop(c, 'track')),
              ('My icon', Ph.userCircle, C.accent, () => Navigator.pop(c, 'icon')),
              if (canHide) ('Hide me', Ph.eyeSlash, C.text, () => Navigator.pop(c, 'hide')),
            ]),
          ],
        ),
      ),
    ),
  );
}
