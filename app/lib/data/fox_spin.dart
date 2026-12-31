// The yagi's spins on the hunt's maps (the user: "think about when we spin with a yagi we get
// heatmap", and "So the idea is we spin then walk. Can be kind of hybrid"): each spin sweep the
// Recon made where true north was known, where it was taken and how strongly each true heading
// heard the target within it.
//
// FOXGEO lists every spin's line: where it was taken, its bearing (true once north is known, null
// before) and its lobe's width. The newest spin's FOXSWEEP has its every heading's signal (bins,
// 5 degrees each, relative to the way the Recon faced as it started): turned to true by FOXGEO's
// true bearing for that spin, they give its whole lobe; an older spin's lobe is its line's, round
// its bearing as wide as its lobe was. A spin with no true north is left out: a fan pointing the
// wrong way is worse than none.
//
// The newest spin counts most (it is the one being walked); each older one half the one after it,
// never under [foxSpinMinW], so old spins still add where their fans meet.
//
// Each heading also keeps what it heard, in dBm ([FoxSpin.dbms]: the heat colours a fan's
// hexagons by it, on the same RSSI ramp as the walk's, absolute; the user: "Based on rssi"): the
// newest spin's its own headings', an older one's from its strength between the dBm its sweep
// heard at its weakest and its strongest ([foxSpinFloor] to [foxSpinPeak] where not known). The
// spin under way ([foxSpinLive]) is a fan too, as far as it has turned: each heading heard so far,
// turned to true by the Recon's heading now, lights its slice of it at once.
import 'dart:math' as math;

import 'recon_ctl.dart' show FoxGeo, FoxSweep;

/// An older spin counts at least this much against the newest's 1.
const foxSpinMinW = 0.2;

/// A heading's beam: the target that way heats this many degrees either side of it.
const foxBeamDeg = 17.5;

/// A spin's weakest and strongest heading (dBm) where its sweep's own are not known.
const foxSpinFloor = -90.0, foxSpinPeak = -60.0;

/// One spin: where it was taken, its strongest bearing (true), how strongly each true heading heard
/// the target within it ([lobe]: heading in degrees from north, 0 its weakest to 1 its strongest)
/// and what it heard that way ([dbms], dBm, as [lobe]: by default from its strength between
/// [floor] and [peak]), how much it counts ([weight]: the newest 1), and how long ago it was made.
class FoxSpin {
  FoxSpin({
    required this.lat,
    required this.lon,
    required this.brg,
    required this.lobe,
    required this.weight,
    this.agoS = 0,
    this.bins = false,
    List<double>? dbms,
    double floor = foxSpinFloor,
    double peak = foxSpinPeak,
    this.live = false,
  }) : dbms = dbms ?? [for (final (_, s) in lobe) floor + s * (peak - floor)];
  final double lat, lon, brg, weight;
  final List<(double, double)> lobe;
  final List<double> dbms;
  final int agoS;

  /// Its lobe is its own headings' (the newest spin's FOXSWEEP), not only its line's.
  final bool bins;

  /// The spin under way ([foxSpinLive]): its headings so far.
  final bool live;

  /// How strongly it says the target lies toward [deg] (degrees from north): its headings within
  /// [foxBeamDeg] of it, each as strong as it was, the nearer the more (0 to 1).
  double toward(double deg) => _tables.$1[_deg(deg)];

  /// What it heard toward [deg] (dBm): the heading that says most of it ([toward]).
  double towardDbm(double deg) => _tables.$2[_deg(deg)];

  static int _deg(double deg) => ((deg % 360 + 360) % 360).floor() % 360;

  late final (List<double>, List<double>) _tables = _beamTables(lobe, dbms);

  /// What tells it apart from another (the heat is worked out again when the spins change).
  String get key =>
      '${lat.toStringAsFixed(6)},${lon.toStringAsFixed(6)},${brg.toStringAsFixed(1)},${weight.toStringAsFixed(3)},$bins,$live,${lobe.length},${lobe.fold<double>(0, (a, e) => a + e.$2).toStringAsFixed(3)},${dbms.fold<double>(0, (a, e) => a + e).toStringAsFixed(1)}';
}

/// [lobe] spread over its beams: for each whole degree, the strongest of its headings within
/// [foxBeamDeg], each falling off to nothing at the beam's edge; and what that heading heard
/// ([dbms]).
(List<double>, List<double>) _beamTables(List<(double, double)> lobe, List<double> dbms) {
  final t = List<double>.filled(360, 0), db = List<double>.filled(360, foxSpinFloor);
  for (final (i, (h, s)) in lobe.indexed) {
    if (s <= 0) continue;
    for (var d = -foxBeamDeg.floor(); d <= foxBeamDeg.ceil(); d++) {
      final a = ((h + d).round() % 360 + 360) % 360;
      final v = s * (1 - (d.abs() / foxBeamDeg)).clamp(0.0, 1.0);
      if (v > t[a]) {
        t[a] = v;
        db[a] = dbms[i];
      }
    }
  }
  return (t, db);
}

/// The smallest turn from [a] to [b] (degrees, -180 to 180).
double foxTurn(double a, double b) => ((b - a) % 360 + 540) % 360 - 180;

/// A spin's lobe from its line alone: round its true bearing [brg], as wide as its lobe was
/// ([width], degrees; a narrow or unknown one taken as 16), strongest on the bearing.
List<(double, double)> foxLineLobe(double brg, int width) {
  final sd = math.max(8.0, width / 2);
  return [
    for (var d = -3 * sd; d <= 3 * sd + 1e-9; d += 5) ((brg + d) % 360, math.exp(-0.5 * (d / sd) * (d / sd))),
  ];
}

/// The newest spin's own lobe, turned to true ([brg] its true bearing): its smoothed headings (or
/// its raw ones) as strong as each was within it, and what each heard (dBm). Null unless the spin
/// is done, gave a bearing, FOXGEO knows true north for it and its headings differ by 3 dB or more.
List<(double, double, double)>? foxSweepLobe(FoxGeo geo, FoxSweep? sweep, double brg) {
  final tb = geo.trueBearing;
  if (sweep == null || !sweep.done || !sweep.fix || !geo.north || tb == null) return null;
  // (FOXGEO's true bearing is this spin's, the newest line's)
  if (foxTurn(tb, brg).abs() > 2) return null;
  final raw = sweep.bins, sm = sweep.smooth;
  final bins = sm.length == raw.length && sm.whereType<int>().isNotEmpty ? sm : raw;
  final heard = bins.whereType<int>().toList();
  if (bins.isEmpty || heard.length < 6) return null;
  final lo = heard.reduce(math.min), hi = heard.reduce(math.max);
  if (hi - lo < 3) return null;
  final step = 360 / bins.length, off = tb - sweep.bearing;
  return [
    for (final (i, v) in bins.indexed)
      if (v != null) (((i + 0.5) * step + off) % 360, (v - lo) / (hi - lo), v.toDouble()),
  ];
}

/// How strong a heading of the spin under way is by its own signal alone (0 to 1), so each heading
/// lights its slice once and for all as it comes: -95 dBm next to nothing, -35 the most.
double foxLiveStrength(double dbm) => ((dbm + 95) / 60).clamp(0.05, 1.0);

/// The spin under way (FOXSWEEP sweeping), as a fan as far as it has turned: each heading heard so
/// far, turned to true by the Recon's heading now ([hdg], true; its relative heading now [FoxSweep.rel]),
/// as strong as its own signal ([foxLiveStrength]) and its dBm. Null unless the Recon knows true
/// north and where it stands (FOXGEO), [hdg] is known and a heading has been heard.
FoxSpin? foxSpinLive(FoxGeo? geo, FoxSweep? sweep, double? hdg) {
  if (geo == null || sweep == null || !sweep.sweeping || !geo.north || !geo.pos || hdg == null) return null;
  final bins = sweep.bins;
  if (bins.isEmpty) return null;
  final step = 360 / bins.length, off = hdg - sweep.rel;
  final lobe = <(double, double)>[], dbms = <double>[];
  var top = -999.0, brg = 0.0;
  for (final (i, v) in bins.indexed) {
    if (v == null) continue;
    final h = (((i + 0.5) * step + off) % 360 + 360) % 360;
    lobe.add((h, foxLiveStrength(v.toDouble())));
    dbms.add(v.toDouble());
    if (v > top) {
      top = v.toDouble();
      brg = h;
    }
  }
  if (lobe.isEmpty) return null;
  return FoxSpin(lat: geo.lat, lon: geo.lon, brg: brg, lobe: lobe, dbms: dbms, weight: 1, bins: true, live: true);
}

/// The spins a map can draw, the newest first: FOXGEO's lines with a true bearing, the newest
/// with its own FOXSWEEP headings when it has them.
List<FoxSpin> foxSpins(FoxGeo? geo, FoxSweep? sweep) {
  if (geo == null) return const [];
  final lines = geo.lines;
  final out = <FoxSpin>[];
  for (var i = lines.length - 1; i >= 0; i--) {
    final l = lines[i];
    final b = l.brg;
    if (b == null) continue; // no true north for it: no fan
    final own = i == lines.length - 1 ? foxSweepLobe(geo, sweep, b) : null;
    // an older spin's headings from its strength between its sweep's weakest and strongest (the
    // newest done sweep's, where it is this one's; else the usual)
    final sw = own != null || (sweep != null && sweep.done && i == lines.length - 1) ? sweep : null;
    out.add(
      FoxSpin(
        lat: l.lat,
        lon: l.lon,
        brg: b,
        lobe: own == null ? foxLineLobe(b, l.width) : [for (final (h, s, _) in own) (h, s)],
        dbms: own == null ? null : [for (final (_, _, d) in own) d],
        floor: sw != null && sw.floor < 0 ? sw.floor.toDouble() : foxSpinFloor,
        peak: sw != null && sw.peak < 0 ? sw.peak.toDouble() : foxSpinPeak,
        weight: math.max(foxSpinMinW, math.pow(0.5, out.length).toDouble()),
        agoS: l.agoS,
        bins: own != null,
      ),
    );
  }
  return out;
}
