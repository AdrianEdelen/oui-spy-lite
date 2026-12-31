// The hunt's heat (the foxhunt map's HEAT, under the walk and every mark). The user: "Heat map needs
// to be better. Square is way too big think about when we spin with a yagi we get heatmap and
// smaller hexagons that fill in", and "So the idea is we spin then walk. Can be kind of hybrid".
//
// Hexagons, pointy-top, on an axial grid (q, r) from the walk's first point, fine (the user:
// "Hexagon much much even smaller"): [foxHexM] across where the map is zoomed in close, never
// under [foxHexMinPx] on the screen, so coarser as it zooms out (each whole zoom its own grid,
// [foxHexAcross]). The fit keeps its own 10 m cells (fox_track.dart foxBin); the heat does not
// use them.
//
// Each hexagon heat-mapped on its own (the user: "The hexagons should be individual heatmapped as we
// spin and walk, builds as we go too", and "Based on rssi"), its colour its signal on the RSSI
// ramp, absolute ([foxRssiColor]: C.rssi's colours as one ramp; -45 dBm always reads as -45, and a
// walk that is all weak stays in the weak colours):
// - Measured, where you walked and heard it: each hexagon its own seconds' readings, their mean in
//   mW (as the fit takes them), so neighbours show their own: a real gradient, never one even blob.
//   Drawn a little inside a thin dark edge so one alone reads on a satellite picture.
// - Filled in: the walk's band out to [foxHexBandM] round its seconds ([foxHexRing] of a second a
//   ring, less each ring out), only where no second was heard, lighter ([foxFillAlpha]):
//   secondary, never over a hexagon heard in, never averaging the measured ones flat.
// - Inferred, from the yagi's spins (fox_spin.dart: FOXGEO's lines with true north, the newest
//   spin with its own FOXSWEEP headings): each spin a fan out from where it was taken, every
//   hexagon within a heading's beam coloured by what that heading heard (dBm, the same ramp; an
//   older spin's from its strength), as see-through as how strongly the spins point there, level
//   out to most of the fan's reach and fading to none at it ([foxFanM], or out past the estimate's
//   ring). Spins add up, so where their strong headings meet is the most opaque; the newest counts
//   most, older ones less, still adding where they meet. With no true north a spin has no fan:
//   never one pointing the wrong way. The spin under way is a fan as far as it has turned, each
//   heading heard lighting its slice at once; done, it settles into the others.
// - One family, the same ramp: the spins' hexagons lighter and under the walk's; a walk's hexagon
//   the spins agree with (strong there and in their fans) stands out, more opaque. No glow.
//
// Built as it goes: the same heat for as long as it is the same walk ([foxHeatOf]), each new
// second (the app's own each second, the board's pages) patched into its hexagon and its band at
// once, slot by slot in the batch, nothing else worked out again; the spin under way's fan worked
// out again as it turns (one spin's, small); a spin done or the best guess moved works the grids
// out again. Each zoom's grid the first time a map shows that zoom, never in a frame: the map draws
// the nearest grid it has while the one for its zoom is worked out just after
// ([FoxHeat.drawable]), and a patch waits for just after the frame too. Its hexagons in Web
// Mercator about the origin (each one's middle exactly, its corners by the scale there) and scaled
// to a deep zoom's pixels, laid down as one batch of triangles; each frame moves and scales that
// batch to the camera and draws it in one [Canvas.drawVertices] (the wardrive layer's way,
// wd_map_layer.dart; fox_map.dart's walk). At most [foxHexCap] of each kind, tens of thousands: a
// walk or fans bigger than that go on coarser hexagons. The last [foxHeatKeepLevels] zooms' grids
// are kept.
import 'dart:async';
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/material.dart';
import 'package:flutter_map/flutter_map.dart';

import '../data/fox_hunt.dart';
import '../data/fox_spin.dart';
import '../data/fox_track.dart';
import '../theme.dart';
import 'fox_map.dart' show foxRssiColor;
import 'wd_map_layer.dart' show mercator;

/// A hexagon is this many metres across (flat to flat) where the map is zoomed in close...
const foxHexM = 1.0;

/// ...and never fewer than this many pixels across on the screen.
const foxHexMinPx = 3.0;

/// At most this many hexagons of each kind (the walk's, the spins'): more go on coarser ones.
const foxHexCap = 40000;

/// The zooms' grids kept at once (the newest used): a long hunt's are a few MB each.
const foxHeatKeepLevels = 4;

/// A walk's band reaches this far either side of it (m): rings of hexagons out to it, at least
/// one, at most three.
const foxHexBandM = 2.0;

/// The zooms with a grid of their own (a map zoomed out further uses the coarsest).
const foxHeatMinZoom = 3, foxHeatMaxZoom = 22;

/// A second of the walk heats the ring of hexagons round its own by this much of its readings,
/// and each ring further out by this much of the one inside it.
const foxHexRing = 0.35;

/// A spin's fan reaches this far (m); with an estimate, out past its ring, within the two after.
const foxFanM = 300.0, foxFanMinM = 120.0, foxFanMaxM = 600.0;

/// A fan is level out to this much of its reach, then fades to nothing at it.
const foxFanLevel = 0.6;

/// The walk's hexagons show this much of their colour, and up to [foxHeatAgreeAlpha] more where
/// the spins agree.
const foxHeatAlpha = 0.42, foxHeatAgreeAlpha = 0.33;

/// The spins' hexagons show [foxFanAlpha0] to [foxFanAlpha1] of theirs, as their heat goes from
/// none to the most; under [foxFanFloor] of the most, none is drawn.
const foxFanAlpha0 = 0.06, foxFanAlpha1 = 0.28, foxFanFloor = 0.06;

/// The hexagons' corners are kept in pixels at this zoom (deeper than any map of the hunt goes),
/// about the origin.
const _refZoom = 22;
final _ref = 256.0 * math.pow(2, _refZoom);

/// Metres a degree of latitude spans (the fit's: fox_track.dart).
const _ky = FoxBins.ky;

/// Pixels a metre spans on a map at [zoom], at latitude [lat] (Web Mercator).
double foxPxPerM(double zoom, double lat) => math.pow(2, zoom) / (156543.03392804097 * math.cos(lat * math.pi / 180));

/// How far across (m, flat to flat) the heat's hexagons are at the whole [zoom], at latitude
/// [lat]: [foxHexM], or more where that would be under [foxHexMinPx] on the screen.
double foxHexAcross(int zoom, double lat) => math.max(foxHexM, foxHexMinPx / foxPxPerM(zoom.toDouble(), lat));

/// The hexagon (axial q, r) a point lies in, [x] and [y] metres east and north of the grid's
/// origin, on a grid of hexagons [across] metres flat to flat.
(int, int) foxHexOf(double x, double y, double across) {
  final rr = across / math.sqrt(3); // its corners' radius
  final qf = (math.sqrt(3) / 3 * x - y / 3) / rr, rf = (2 / 3 * y) / rr, sf = -qf - rf;
  var q = qf.round(), r = rf.round();
  final s = sf.round();
  final dq = (q - qf).abs(), dr = (r - rf).abs(), ds = (s - sf).abs();
  if (dq > dr && dq > ds) {
    q = -r - s;
  } else if (dr > ds) {
    r = -q - s;
  }
  return (q, r);
}

/// The middle of hexagon (q, r), metres east and north of the grid's origin.
(double, double) foxHexMid(int q, int r, double across) {
  final rr = across / math.sqrt(3);
  return (rr * math.sqrt(3) * (q + r / 2), rr * 1.5 * r);
}

/// The six round a hexagon.
const foxHexRound = [(1, 0), (1, -1), (0, -1), (-1, 0), (-1, 1), (0, 1)];

/// The hexagons round one out to [rings] rings: their steps (dq, dr) and how far out each is.
List<(int, int, int)> foxHexRings(int rings) => [
  for (var dq = -rings; dq <= rings; dq++)
    for (var dr = math.max(-rings, -dq - rings); dr <= math.min(rings, -dq + rings); dr++)
      if (dq != 0 || dr != 0) (dq, dr, math.max(dq.abs(), math.max(dr.abs(), (dq + dr).abs()))),
];

/// How many rings a walk's band is on hexagons [across] metres flat to flat ([foxHexBandM]).
int foxHexBandRings(double across) => (foxHexBandM / across).round().clamp(1, 3);

/// How much of a fan's heat is left [d] metres out of [reach]: all of it out to [foxFanLevel] of
/// the way, then fading to none.
double foxFanFade(double d, double reach) {
  if (d >= reach) return 0;
  final level = reach * foxFanLevel;
  return d <= level ? 1 : 1 - (d - level) / (reach - level);
}

// a hexagon's place as one number (a million hexagons either way of the origin)
const _off = 0x100000, _bits = 21, _mask = (1 << _bits) - 1;
int _key(int q, int r) => ((q + _off) << _bits) | ((r + _off) & _mask);
int _q(int k) => (k >> _bits) - _off;
int _r(int k) => (k & _mask) - _off;

double _mw(double dbm) => math.pow(10, dbm / 10).toDouble();
double _dbm(double mw) => 10 * math.log(mw) / math.ln10;

/// What a hexagon of the heat is: a spin's fan's (inferred from the yagi), one the walk's band fills
/// in round its seconds (a fill: no reading of its own), or one the walk heard in (measured).
enum FoxHexKind { fan, fill, measured }

/// A hexagon the walk's band fills in (no reading of its own) shows this much of its colour:
/// lighter than one the walk heard in, secondary.
const foxFillAlpha = 0.2;

/// A measured hexagon is drawn this much of its size inside a thin dark edge of this alpha, so one
/// alone reads on a satellite picture. Flat: no glow.
const foxHexInset = 0.84, foxHexEdgeAlpha = 0.5;

/// One hexagon of the heat: its place on its grid ([q], [r]) and its middle ([lat], [lon]), how far
/// across it is (m), its signal ([rssi], dBm: a measured one's own readings' mean in mW, a fill's
/// the band's round it, a fan's what the headings pointing there heard), how strongly the spins say
/// the target lies there ([fan], 0 to 1 of the most), its [kind], and its colour: its [rssi] on the
/// RSSI ramp, absolute ([foxRssiColor]: -45 dBm always reads as -45), its alpha by its kind.
class FoxHex {
  const FoxHex({required this.q, required this.r, required this.lat, required this.lon, required this.across, required this.rssi, required this.fan, required this.color, this.kind = FoxHexKind.measured});
  final int q, r;
  final double lat, lon, across, fan;
  final double? rssi;
  final Color color;
  final FoxHexKind kind;

  /// The walk heard the target in it (its own readings): not filled in, nor only where the spins
  /// point.
  bool get measured => kind == FoxHexKind.measured;

  /// The walk's band filled in, no reading of its own.
  bool get fill => kind == FoxHexKind.fill;
}

/// A hexagon of the walk as readings come: its own (Σ weight·mW, Σ weight) and its band's from
/// the seconds round it, and its slot in the batch (-1 none yet).
class _Cell {
  double mw = 0, w = 0, fmw = 0, fw = 0;
  int slot = -1;

  /// Its slot is among the measured ones (two hexagons), not the fills (one).
  bool own = false;
}

/// Hexagons laid down as triangles in slots of their own ([per] vertices a slot), in [_refZoom]'s
/// pixels about the heat's origin: a slot written alone when its hexagon changes, new ones at the
/// end, emptied ones taken again. Nothing else moves.
class _Slots {
  _Slots(this.per);
  final int per;
  Float32List pos = Float32List(0);
  Int32List col = Int32List(0);
  int n = 0;
  final _free = <int>[];

  int take() {
    if (_free.isNotEmpty) return _free.removeLast();
    if ((n + 1) * per > col.length) {
      final cap = math.max(64, (n + 1) * 3 ~/ 2) * per;
      pos = Float32List(cap * 2)..setRange(0, n * per * 2, pos);
      col = Int32List(cap)..setRange(0, n * per, col);
    }
    return n++;
  }

  /// Emptied: nothing drawn there (a hexagon of no size, no colour) till it is taken again.
  void free(int slot) {
    pos.fillRange(slot * per * 2, (slot + 1) * per * 2, 0);
    col.fillRange(slot * per, (slot + 1) * per, 0);
    _free.add(slot);
  }

  void clear() {
    pos = Float32List(0);
    col = Int32List(0);
    n = 0;
    _free.clear();
  }
}

/// One zoom's heat: its hexagons' size (the walk's, the spins'), the hexagons as they are now
/// ([hexes]: the fans first, under the walk's) and the one batch a frame draws of them (null with
/// none). The walk's hexagons are patched as its seconds come ([FoxHeat] takes the new ones in),
/// each touched slot alone; the spins' fans worked out whole when they change.
class FoxHeatLevel {
  FoxHeatLevel._(this._heat, this.zoom, this.across, this.fanAcross);
  final FoxHeat _heat;
  final int zoom;
  final double across, fanAcross;

  // the walk: each hexagon's readings by its place ([_key]); a measured one two hexagons a slot
  // (its dark edge and itself inside it), a fill one
  final _cells = <int, _Cell>{};
  final _meas = _Slots(24), _fill = _Slots(12);
  // the done spins' fans, and the spin under way's: each hexagon's (q, r, rssi, fan), one a slot
  final _fans = _Slots(12), _live = _Slots(12);
  final _fanHex = <(int, int, double, double)>[], _liveHex = <(int, int, double, double)>[];
  double _liveAcross = 0;

  // the done fans' most (their scale) and the ring steps of the walk's band
  double _most = 1;
  late final _rings = foxHexRings(foxHexBandRings(across));
  static final _ringW = [for (var k = 0; k <= 3; k++) math.pow(foxHexRing, k).toDouble()];
  static final _edge = C.bg.withValues(alpha: foxHexEdgeAlpha).toARGB32();

  ui.Vertices? _v;

  /// The batch a frame draws (sealed after every change, off the frame).
  ui.Vertices? get vertices => _v;

  /// How many walk hexagons it has (measured and filled in).
  int get cells => _cells.length;

  /// The hexagons as they are now: the fans (the done spins', then the one under way's), then the
  /// walk's, in the order the batch draws them.
  List<FoxHex> get hexes {
    final out = <FoxHex>[];
    FoxHex fan((int, int, double, double) h, double a) {
      final (q, r, rssi, f) = h;
      final (x, y) = foxHexMid(q, r, a);
      return FoxHex(q: q, r: r, lat: _heat.lat0 + y / _ky, lon: _heat.lon0 + x / _heat.kx, across: a, rssi: rssi, fan: f, color: _fanColor(rssi, f), kind: FoxHexKind.fan);
    }

    out.addAll([for (final h in _fanHex) fan(h, fanAcross)]);
    out.addAll([for (final h in _liveHex) fan(h, _liveAcross)]);
    // (the fills, then the measured: as the batch draws them)
    final walk = _cells.entries.where((e) => e.value.slot >= 0).toList()..sort((a, b) => a.value.own == b.value.own ? a.value.slot.compareTo(b.value.slot) : (a.value.own ? 1 : -1));
    for (final MapEntry(key: k, value: c) in walk) {
      final q = _q(k), r = _r(k);
      final (x, y) = foxHexMid(q, r, across);
      final own = c.w > _tiny;
      final rssi = own ? _dbm(c.mw / c.w) : _dbm(c.fmw / c.fw);
      final f = own ? _heat._fanNorm(x, y, _most) : 0.0;
      out.add(
        FoxHex(
          q: q,
          r: r,
          lat: _heat.lat0 + y / _ky,
          lon: _heat.lon0 + x / _heat.kx,
          across: across,
          rssi: rssi,
          fan: f,
          color: own ? _measuredColor(rssi, f) : foxRssiColor(rssi).withValues(alpha: foxFillAlpha),
          kind: own ? FoxHexKind.measured : FoxHexKind.fill,
        ),
      );
    }
    return out;
  }

  Iterable<FoxHex> get measured => hexes.where((h) => h.measured);
  Iterable<FoxHex> get fills => hexes.where((h) => h.fill);
  Iterable<FoxHex> get fans => hexes.where((h) => h.kind == FoxHexKind.fan);

  /// Not heard in by the walk: the fans and the walk's fills.
  Iterable<FoxHex> get inferred => hexes.where((h) => !h.measured);

  static const _tiny = 1e-6;

  static Color _measuredColor(double rssi, double f) {
    // strong here and in the spins' fans: the two agree, and it stands out
    final agree = ((rssi + 95) / 60).clamp(0.0, 1.0) * f;
    return foxRssiColor(rssi).withValues(alpha: foxHeatAlpha + foxHeatAgreeAlpha * agree);
  }

  static Color _fanColor(double rssi, double f) => foxRssiColor(rssi).withValues(alpha: foxFanAlpha0 + (foxFanAlpha1 - foxFanAlpha0) * f);

  /// [p]'s readings into (sign 1) or out of (-1) its hexagon and its band round it; every hexagon
  /// it touched in [touched].
  void _point(FoxPt p, double sign, Set<int> touched) {
    final (x, y) = _heat._local(p.lat, p.lon);
    final (q, r) = foxHexOf(x, y, across);
    final w = math.max(1, p.n) * sign, mw = _mw(p.rssi);
    final k0 = _key(q, r);
    final c0 = _cells.putIfAbsent(k0, _Cell.new);
    c0.mw += w * mw;
    c0.w += w;
    touched.add(k0);
    for (final (dq, dr, k) in _rings) {
      final kk = _key(q + dq, r + dr);
      final c = _cells.putIfAbsent(kk, _Cell.new);
      final ww = w * _ringW[k];
      c.fmw += ww * mw;
      c.fw += ww;
      touched.add(kk);
    }
  }

  /// Each of [touched] drawn as it is now, its slot alone: measured (its own readings' colour,
  /// inside its dark edge), a fill (the band's, lighter; never over one with readings of its own),
  /// or gone.
  void _redraw(Iterable<int> touched) {
    for (final k in touched) {
      final c = _cells[k];
      if (c == null) continue;
      final own = c.w > _tiny, band = c.fw > _tiny;
      // gone, or measured now where it was a fill (or the other way): its old slot emptied
      if (c.slot >= 0 && (c.own != own || (!own && !band))) {
        (c.own ? _meas : _fill).free(c.slot);
        c.slot = -1;
      }
      if (!own && !band) {
        _cells.remove(k);
        continue;
      }
      c.own = own;
      if (c.slot < 0) c.slot = (own ? _meas : _fill).take();
      final q = _q(k), r = _r(k);
      if (own) {
        final rssi = _dbm(c.mw / c.w), v = c.slot * 24;
        final (x, y) = foxHexMid(q, r, across);
        _heat._hexInto(_meas, v, q, r, across, 1, _edge);
        _heat._hexInto(_meas, v + 12, q, r, across, foxHexInset, _measuredColor(rssi, _heat._fanNorm(x, y, _most)).toARGB32());
      } else {
        _heat._hexInto(_fill, c.slot * 12, q, r, across, 1, foxRssiColor(_dbm(c.fmw / c.fw)).withValues(alpha: foxFillAlpha).toARGB32());
      }
    }
  }

  /// The done spins' fans, worked out whole on [fanAcross]: every hexagon in each one's reach
  /// heated by its headings toward it, coloured by what they heard there (dBm: each heading's
  /// reading, weighed in mW), as see-through as how strongly they point there.
  void _fansWhole() {
    _fans.clear();
    _fanHex.clear();
    final sums = _heat._fanSums(_heat.spins, _heat.reach, fanAcross);
    _most = sums.values.fold(1e-9, (m, s) => math.max(m, s.$2));
    final floor = foxFanFloor * math.max(1.0, _most);
    final norm = math.max(1.0, _most);
    for (final MapEntry(key: k, value: (mwSum, wSum)) in sums.entries) {
      if (wSum < floor) continue;
      final q = _q(k), r = _r(k), rssi = _dbm(mwSum / wSum), f = (wSum / norm).clamp(0.0, 1.0);
      _heat._hexInto(_fans, _fans.take() * 12, q, r, fanAcross, 1, _fanColor(rssi, f).toARGB32());
      _fanHex.add((q, r, rssi, f));
    }
    _most = norm;
  }

  /// The spin under way's fan, as far as it has turned: worked out whole (one spin, on a grid of
  /// at most the cap in its reach) each time it turns on; only the headings heard so far.
  void _liveWhole() {
    _live.clear();
    _liveHex.clear();
    final s = _heat.live;
    if (s == null) return;
    final reach = _heat.liveReach;
    var a = fanAcross;
    while (3 * math.pow(reach / a + 1, 2) > foxHexCap) {
      a *= 2;
    }
    _liveAcross = a;
    final sums = _heat._fanSums([s], [reach], a);
    for (final MapEntry(key: k, value: (mwSum, wSum)) in sums.entries) {
      if (wSum < foxFanFloor) continue;
      final q = _q(k), r = _r(k), rssi = _dbm(mwSum / wSum), f = wSum.clamp(0.0, 1.0);
      _heat._hexInto(_live, _live.take() * 12, q, r, a, 1, _fanColor(rssi, f).toARGB32());
      _liveHex.add((q, r, rssi, f));
    }
  }

  /// The one batch a frame draws, made again from the slots: the fans first (under the walk's),
  /// then the walk's fills, then its measured hexagons.
  void _seal() {
    final total = _fans.n * 12 + _live.n * 12 + _fill.n * 12 + _meas.n * 24;
    if (total == 0) {
      _v = null;
      return;
    }
    final pos = Float32List(total * 2), col = Int32List(total);
    var o = 0;
    for (final s in [_fans, _live, _fill, _meas]) {
      final m = s.n * s.per;
      pos.setRange(o * 2, (o + m) * 2, s.pos);
      col.setRange(o, o + m, s.col);
      o += m;
    }
    _v = ui.Vertices.raw(ui.VertexMode.triangles, pos, colors: col);
  }
}

/// The heat of a walk ([pts]) and its spins ([spins], the newest first; [live] the one under way):
/// each zoom's grid ([at]) worked out the first time it is asked for, then kept, and patched as
/// the hunt goes on ([foxHeatOf]): each new second lights or updates its hexagon and its band at
/// once, slot by slot, without a grid worked out again; the spin under way's fan as it turns; a
/// spin done (or the best guess moved) works its grids out again.
class FoxHeat {
  FoxHeat._(this.pts, this.spins, this.reach, this.lat0, this.lon0, {this.live, this.liveReach = foxFanM}) : kx = 111320 * math.cos(lat0 * math.pi / 180) {
    final (x, y) = mercator(lat0, lon0);
    ox = x;
    oy = y;
    _have.addAll(pts);
    _origin = pts.isEmpty ? null : pts.first;
  }

  List<FoxPt> pts;
  List<FoxSpin> spins;

  /// How far each spin's fan reaches (m), as [spins].
  List<double> reach;

  /// The spin under way (its headings so far) and how far its fan reaches.
  FoxSpin? live;
  double liveReach;

  /// The grids' origin (the walk's first point, else the newest spin), metres a degree of
  /// longitude spans there, and its place in Web Mercator.
  final double lat0, lon0, kx;
  late final double ox, oy;

  /// How many zooms' grids were worked out whole (tests: never one each frame, nor each second).
  int builds = 0;

  /// How many times new seconds or a turning spin were patched in, and the walk's hexagons the
  /// last patch touched ((q, r) on each grid's own: tests).
  int patches = 0;
  final lastTouched = <int, List<(int, int)>>{};

  final _levels = <int, FoxHeatLevel>{};

  /// A grid worked out or patched after the frame that asked for it: the maps drawing this heat
  /// paint again.
  final ready = ValueNotifier<int>(0);
  final _soon = <int>{};

  // the walk's seconds taken in (each once), and the one it began with (a new walk is a new heat)
  final _have = Set<FoxPt>.identity();
  FoxPt? _origin;

  // the scene to take in just after the frame, and what the spins were made of (their key)
  (FoxScene, ({double lat, double lon, double err})?)? _next;
  FoxScene? _taken;
  bool _taking = false;
  String _spinKey = '', _liveKey = '';

  bool get isEmpty => pts.isEmpty && spins.isEmpty && live == null;

  static final empty = FoxHeat._(const [], const [], const [], 0, 0);

  /// [pts] and [spins] ([live] the one under way): each fan out to [foxFanM], or past the [best]
  /// estimate's ring.
  factory FoxHeat.of(List<FoxPt> pts, {List<FoxSpin> spins = const [], ({double lat, double lon, double err})? best, FoxSpin? live}) {
    if (pts.isEmpty && spins.isEmpty && live == null) return empty;
    final o = pts.isNotEmpty ? (pts.first.lat, pts.first.lon) : (spins.isNotEmpty ? (spins.first.lat, spins.first.lon) : (live!.lat, live.lon));
    final h = FoxHeat._(List.of(pts), spins, [for (final s in spins) _reachOf(s, best)], o.$1, o.$2, live: live, liveReach: live == null ? foxFanM : _reachOf(live, best));
    h._spinKey = _keyOf(spins, best);
    h._liveKey = live?.key ?? '';
    return h;
  }

  static double _reachOf(FoxSpin s, ({double lat, double lon, double err})? best) =>
      best == null ? foxFanM : (_dist(s.lat, s.lon, best.lat, best.lon) + best.err).clamp(foxFanMinM, foxFanMaxM).toDouble();

  static String _keyOf(List<FoxSpin> spins, ({double lat, double lon, double err})? best) =>
      '${spins.map((x) => x.key).join(';')}|${best == null ? '' : '${best.lat.toStringAsFixed(6)},${best.lon.toStringAsFixed(6)},${best.err.round()}'}';

  static double _dist(double la1, double lo1, double la2, double lo2) {
    final kx = 111320 * math.cos((la1 + la2) / 2 * math.pi / 180);
    final dx = (lo2 - lo1) * kx, dy = (la2 - la1) * _ky;
    return math.sqrt(dx * dx + dy * dy);
  }

  /// The same walk as [s]'s (it still has the second this heat began with), or both with none.
  bool _continues(FoxScene s) {
    final o = _origin;
    if (o == null) return s.pts.isEmpty;
    return s.pts.isNotEmpty && (identical(s.pts.first, o) || s.pts.contains(o));
  }

  /// [s] to take in just after the frame that asked ([at] takes it at once): the maps paint again
  /// when it has been.
  void _want(FoxScene s, ({double lat, double lon, double err})? best) {
    final n = _next;
    if (identical(s, _taken) || (n != null && identical(n.$1, s))) return;
    _next = (s, best);
    if (_taking) return;
    _taking = true;
    Timer.run(() {
      _taking = false;
      if (_takeNext()) ready.value++;
    });
  }

  /// The scene waiting, taken in: true when anything changed.
  bool _takeNext() {
    final n = _next;
    if (n == null) return false;
    _next = null;
    final (s, best) = n;
    _taken = s;
    var changed = false;
    // the done spins or the best guess moved: every grid worked out again
    final sk = _keyOf(s.spins, best);
    if (sk != _spinKey) {
      _spinKey = sk;
      spins = s.spins;
      reach = [for (final sp in spins) _reachOf(sp, best)];
      _walkTo(s.pts, patch: false);
      live = s.spinning;
      _liveKey = live?.key ?? '';
      liveReach = live == null ? foxFanM : _reachOf(live!, best);
      for (final z in _levels.keys.toList()) {
        _levels[z] = _build(z);
      }
      return true;
    }
    // the walk's new seconds (and those gone): patched in, hexagon by hexagon
    if (!identical(s.pts, pts)) changed |= _walkTo(s.pts, patch: true);
    // the spin under way, turned on: its fan again (one spin's, small)
    final lk = s.spinning?.key ?? '';
    if (lk != _liveKey) {
      _liveKey = lk;
      live = s.spinning;
      liveReach = live == null ? foxFanM : _reachOf(live!, best);
      for (final l in _levels.values) {
        l._liveWhole();
        l._seal();
      }
      changed = true;
    }
    return changed;
  }

  /// The walk as [now]: the seconds it has not got patched in, those gone out ([patch]); with
  /// [patch] false only taken as the walk, for a whole working out after. True when it changed.
  bool _walkTo(List<FoxPt> now, {required bool patch}) {
    final had = _have;
    final next = Set<FoxPt>.identity()..addAll(now);
    final added = [for (final p in now) if (!had.contains(p)) p];
    final gone = [for (final p in pts) if (!next.contains(p)) p];
    pts = List.of(now);
    _have
      ..clear()
      ..addAll(next);
    if (!patch || (added.isEmpty && gone.isEmpty)) return added.isNotEmpty || gone.isNotEmpty;
    patches++;
    lastTouched.clear();
    for (final z in _levels.keys.toList()) {
      final l = _levels[z]!;
      final touched = <int>{};
      for (final p in gone) {
        l._point(p, -1, touched);
      }
      for (final p in added) {
        l._point(p, 1, touched);
      }
      if (l._cells.length > foxHexCap) {
        // too many for its hexagons now: worked out whole, on coarser ones
        _levels[z] = _build(z);
        continue;
      }
      l._redraw(touched);
      l._seal();
      lastTouched[z] = [for (final k in touched) (_q(k), _r(k))];
    }
    return true;
  }

  /// The grid for a map at [zoom]: its whole zoom's, within [foxHeatMinZoom] and [foxHeatMaxZoom],
  /// worked out now if it was not yet (with what waits to be taken in, first).
  FoxHeatLevel at(double zoom) {
    _takeNext();
    final z = _zoomOf(zoom);
    final had = _levels.remove(z);
    final lv = had ?? _build(z);
    _levels[z] = lv; // (the newest used last)
    while (_levels.length > foxHeatKeepLevels) {
      _levels.remove(_levels.keys.first);
    }
    return lv;
  }

  static int _zoomOf(double zoom) => zoom.floor().clamp(foxHeatMinZoom, foxHeatMaxZoom);

  /// What a frame at [zoom] draws, never working a grid out in it: its zoom's grid when it has
  /// it, else the nearest it has while that one is worked out just after the frame ([ready] then
  /// says so); null with none yet.
  FoxHeatLevel? drawable(double zoom) {
    final z = _zoomOf(zoom);
    final lv = _levels[z];
    if (lv != null) return lv;
    if (_soon.add(z)) {
      Timer.run(() {
        _soon.remove(z);
        at(z.toDouble());
        ready.value++;
      });
    }
    FoxHeatLevel? near;
    for (final l in _levels.values) {
      if (near == null || (l.zoom - z).abs() < (near.zoom - z).abs()) near = l;
    }
    return near;
  }

  (double, double) _local(double lat, double lon) => ((lon - lon0) * kx, (lat - lat0) * _ky);

  /// How strongly the done spins say the target lies at (x, y) metres from the origin, the newest
  /// counting most, as a share of [most] (0 to 1).
  double _fanNorm(double x, double y, double most) {
    if (spins.isEmpty) return 0;
    var h = 0.0;
    for (final (i, s) in spins.indexed) {
      final (sx, sy) = _local(s.lat, s.lon);
      final ex = x - sx, ey = y - sy, d = math.sqrt(ex * ex + ey * ey);
      if (d >= reach[i]) continue;
      h += s.weight * s.toward(math.atan2(ex, ey) * 180 / math.pi) * foxFanFade(d, reach[i]);
    }
    return (h / most).clamp(0.0, 1.0);
  }

  /// Every hexagon of a grid [a] metres across within [reaches] of [ss]: (Σ weight·mW of what the
  /// headings pointing there heard, Σ weight), each spin as much as it counts, its headings toward
  /// the hexagon and fading at its reach.
  Map<int, (double, double)> _fanSums(List<FoxSpin> ss, List<double> reaches, double a) {
    final out = <int, (double, double)>{};
    for (final (i, s) in ss.indexed) {
      final (sx, sy) = _local(s.lat, s.lon);
      final (cq, cr) = foxHexOf(sx, sy, a);
      final k = (reaches[i] / a).ceil() + 1;
      for (var dq = -k; dq <= k; dq++) {
        for (var dr = math.max(-k, -dq - k); dr <= math.min(k, -dq + k); dr++) {
          final q = cq + dq, r = cr + dr;
          final (hx, hy) = foxHexMid(q, r, a);
          final ex = hx - sx, ey = hy - sy, d = math.sqrt(ex * ex + ey * ey);
          if (d >= reaches[i]) continue;
          final deg = math.atan2(ex, ey) * 180 / math.pi;
          final w = s.weight * s.toward(deg) * foxFanFade(d, reaches[i]);
          if (w <= 0) continue;
          final key = _key(q, r), had = out[key], mw = w * _mw(s.towardDbm(deg));
          out[key] = had == null ? (mw, w) : (had.$1 + mw, had.$2 + w);
        }
      }
    }
    return out;
  }

  FoxHeatLevel _build(int zoom) {
    builds++;
    // the walk: on its fine hexagons, coarser while its hexagons (with their band) are too many
    var across = foxHexAcross(zoom, lat0);
    FoxHeatLevel lv;
    while (true) {
      // the fans' grid: the walk's, unless every hexagon in their reach is too many to look at,
      // or too many are heated
      var fanAcross = across;
      if (spins.isNotEmpty) {
        double looks(double a) => reach.fold(0.0, (n, r) => n + 3 * math.pow((r / a).ceil() + 1, 2));
        while (looks(fanAcross) > 4e6) {
          fanAcross *= 2;
        }
        while (true) {
          final heated = _fanSums(spins, reach, fanAcross);
          final most = heated.values.fold(0.0, (m, s) => math.max(m, s.$2));
          final floor = foxFanFloor * math.max(1.0, most);
          if (heated.values.where((s) => s.$2 >= floor).length <= foxHexCap) break;
          fanAcross *= 2;
        }
      }
      lv = FoxHeatLevel._(this, zoom, across, fanAcross);
      final touched = <int>{};
      for (final p in pts) {
        lv._point(p, 1, touched);
      }
      if (lv._cells.length <= foxHexCap) {
        // the fans first: the walk's agreement with them goes by their most
        lv._fansWhole();
        lv._redraw(touched);
        break;
      }
      across *= 2;
    }
    lv._liveWhole();
    lv._seal();
    return lv;
  }

  /// Hexagon (q, r) of a grid [across] metres flat to flat, [k] of its size, as four triangles from
  /// its first corner at vertex [v] of [s], coloured [argb]: its middle exactly, its corners by the
  /// scale there (Web Mercator: a degree east is 1/360, a degree north 1/360 of the secant of the
  /// latitude, southward), in [_refZoom]'s pixels about ([ox], [oy]).
  void _hexInto(_Slots s, int v, int q, int r, double across, double k, int argb) {
    final (x, y) = foxHexMid(q, r, across);
    final lat = lat0 + y / _ky, lon = lon0 + x / kx;
    final rr = across / math.sqrt(3) * k;
    final (px, py) = mercator(lat, lon);
    final c = math.cos(lat * math.pi / 180);
    final sx = _ref / (360 * 111320 * c), sy = _ref / (360 * _ky * c);
    final mx0 = (px - ox) * _ref, my0 = (py - oy) * _ref;
    for (var i = 0; i < 6; i++) {
      _cx[i] = mx0 + rr * _ux[i] * sx;
      _cy[i] = my0 - rr * _uy[i] * sy;
    }
    final pos = s.pos;
    var p = v * 2;
    for (var t = 1; t <= 4; t++) {
      pos[p++] = _cx[0];
      pos[p++] = _cy[0];
      pos[p++] = _cx[t];
      pos[p++] = _cy[t];
      pos[p++] = _cx[t + 1];
      pos[p++] = _cy[t + 1];
    }
    s.col.fillRange(v, v + 12, argb);
  }

  static final _cx = List<double>.filled(6, 0), _cy = List<double>.filled(6, 0);

  // a corner's step from the middle at 30 + 60 i degrees, for a corner radius of one
  static final _ux = [for (var i = 0; i < 6; i++) math.cos((60 * i + 30) * math.pi / 180)], _uy = [for (var i = 0; i < 6; i++) math.sin((60 * i + 30) * math.pi / 180)];
}

/// The best guess the fans reach out past: the walk and the spins together, else the walk's fit,
/// else where the spins' lines cross.
({double lat, double lon, double err})? _bestOf(FoxScene s) {
  final f = s.est.fix;
  return s.together ?? (f == null ? s.crossing : (lat: f.lat, lon: f.lon, err: f.err));
}

// the heat of the walk on the maps now: kept while the walk goes on, patched as it does
FoxHeat? _latest;

/// The heat of [s] (its walk, its spins, the one under way, its estimate for the fans' reach): the
/// same heat for as long as it is the same walk, its new seconds and the turning spin patched in
/// just after the frame that asked (the maps paint again then); a new walk, a new heat.
FoxHeat foxHeatOf(FoxScene s) {
  if (s.pts.isEmpty && s.spins.isEmpty && s.spinning == null) return FoxHeat.empty;
  final best = _bestOf(s);
  final h = _latest;
  if (h != null && h._continues(s)) {
    h._want(s, best);
    return h;
  }
  return _latest = FoxHeat.of(s.pts, spins: s.spins, best: best, live: s.spinning);
}

/// The hunt's heat ([FoxHeat]) in a flutter_map's children: under the walk and the marks.
class FoxHeatLayer extends StatelessWidget {
  const FoxHeatLayer(this.scene, {super.key});
  final FoxScene scene;

  @override
  Widget build(BuildContext context) {
    final heat = foxHeatOf(scene);
    if (heat.isEmpty) return const SizedBox.shrink();
    final cam = MapCamera.of(context);
    return MobileLayerTransformer(
      child: IgnorePointer(
        child: CustomPaint(size: cam.size, painter: _HeatPainter(cam, heat)),
      ),
    );
  }
}

class _HeatPainter extends CustomPainter {
  _HeatPainter(this.cam, this.heat) : super(repaint: heat.ready);
  final MapCamera cam;
  final FoxHeat heat;
  static final _plain = Paint();

  @override
  void paint(Canvas canvas, Size size) {
    // (never a grid worked out in a frame: the nearest one it has meanwhile)
    final v = heat.drawable(cam.zoom)?.vertices;
    if (v == null) return;
    final s = cam.crs.scale(cam.zoom);
    final o = cam.pixelOrigin;
    canvas.save();
    canvas.translate(heat.ox * s - o.dx, heat.oy * s - o.dy);
    canvas.scale(s / _ref);
    // each corner's own colour, see-through (the paint's is not used)
    canvas.drawVertices(v, BlendMode.dst, _plain);
    canvas.restore();
  }

  @override
  bool shouldRepaint(_HeatPainter old) => !identical(old.cam, cam) || !identical(old.heat, heat);
}
