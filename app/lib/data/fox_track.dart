// The hunt on a map: each second the target was heard, where the hunter was and what it read
// there. The board keeps it (`fox track [since <i>]`, recon_ctl.dart): up to 120 points a page,
// oldest first,
//   FOXPT {h, i, ago, src, rssi, max, n, lat, lon, acc, gsrc}
// then `OK fox track <hunt> <count> <last i> <more 0|1> <nofix s>`, placed with the fix the phone
// sends it or its own GPS ("gsrc"). A new hunt id is a new target and a new track. A board that
// keeps none (firmware from before `fox track`, which answers it with its usage line), or has no
// position to put a second at (nofix), has its readings placed here instead: its RSSI lines
// (blue_modes.dart FoxState.history), each second's mean at where the phone was then
// (Wardrive.whereAt), one point a second, marked as the app's ([FoxTrack.tag]). The board's
// point wins any second both have.
//
// Where the target is ([foxFix]): the walk binned into cells of about 10 m, each cell's readings
// averaged in mW and taken as a node at the middle of the readings in it, and tri.dart's grid
// fit over those nodes ([TriGrid]) on a window and a pad that suit a walk: the last
// [foxWindowS] of the hunt, and a grid as far round the walk as the walk is wide. It says how
// sure it is: rough when its radius is wide, or the walk too short or too straight to tell which
// side of it the target is; nothing at all when the walk cannot place it (too few cells, a
// signal that never changed, or a fit leaning on the grid's edge: the target further out than
// the walk reaches).
import 'dart:math' as math;

import 'tri.dart' show TriAt, TriGrid;

/// How far back the walk counts for where the target is (s): a walk round a block and back.
const foxWindowS = 1800.0;

/// A second is placed by the app this long after it (s): the phone's next fix comes in
/// meanwhile, and the second goes between the fixes round it.
const foxSettleS = 2.0;

/// The points kept of one hunt, the board's and the app's each: two hours of seconds.
const foxMaxPoints = 7200;

/// The walk's cells (m): readings within one share its multipath, and count as one node.
const foxCellM = 10.0;

/// At most this many cells go into the fit: a longer walk is binned coarser.
const foxMaxCells = 140;

/// A point placed worse than this (m) is left out of the fit: it would smear the walk.
const foxMaxAccM = 30.0;

/// Seconds of walk and cells it takes for a fit at all.
const foxMinSeconds = 10, foxMinCells = 4;

/// The loudest and the quietest cell this far apart (dB) or less: the walk never got nearer or
/// further, and the signal says nothing of where.
const foxFlatDb = 4.0;

/// The narrowest radius said (m): a walk's readings swing with every wall and body between, and
/// none places a device closer than this however many seconds agree.
const foxMinErrM = 5.0;

/// Rough: a radius wider than this (m), a walk shorter than [foxShortM] or of fewer than
/// [foxShortCells] cells, or one straighter than [foxStraight] (its narrow spread over its long
/// one): either side of a straight line reads the same.
const foxRoughM = 20.0, foxShortM = 30.0, foxStraight = 0.25;
const foxShortCells = 6;

/// A place to put a second at: where the phone was, to [acc] m (null: not said).
typedef FoxPlace = ({double lat, double lon, double? acc});

/// One second of the hunt: where the hunter was ([lat], [lon], to [acc] m) and what the target
/// read there ([rssi], the mean of its [n] readings in mW; [max] the loudest), at [ts] (the
/// phone's clock, s). [gsrc] says who placed it: the board with the fix the phone sent it
/// ('phone') or its own GPS ('onboard'), or this app ('app'). [src] is the radio it was heard on
/// (ble, wifi, zigbee, fpv, sdr; '' when not said), [i] its number in the board's hunt [h].
class FoxPt {
  const FoxPt({required this.ts, required this.lat, required this.lon, required this.rssi, int? max, this.n = 1, this.acc, this.src = '', this.gsrc = 'app', this.i = 0, this.h = 0})
    : max = max ?? 0;
  final double ts, lat, lon, rssi;
  final double? acc;
  final int max, n, i, h;
  final String src, gsrc;

  /// Placed by this app, not the board.
  bool get byApp => gsrc == 'app';
}

double? _num(Object? v) {
  final d = v is num ? v.toDouble() : (v is String ? double.tryParse(v) : null);
  return d == null || !d.isFinite ? null : d;
}

int _int(Object? v) => v is num ? v.toInt() : (v is String ? int.tryParse(v) ?? 0 : 0);

double _mw(double dbm) => math.pow(10, dbm / 10).toDouble();
double _dbm(double mw) => 10 * math.log(mw) / math.ln10;

/// The hunt's track: the board's points and the app's own, as they come in.
class FoxTrack {
  /// The board's hunt ("h"): each new one a new target and a new track. 0: none running.
  int hunt = 0;

  /// The board's points of [hunt], oldest first (by their number).
  final board = <FoxPt>[];
  final _had = <int>{};

  /// How many seconds of the hunt the board heard the target with no position to put them at.
  int nofixS = 0;

  /// Whether the board keeps a track: null until it has answered `fox track`; false when it
  /// refused it (firmware from before it): the app places the readings itself then.
  bool? kept;

  /// When the board last answered `fox track` (s, the phone's clock).
  double heardTs = 0;

  /// The app's own points: the seconds the board heard [appFor] (its target) at, placed where
  /// the phone was then ([tag]).
  final app = <FoxPt>[];
  String appFor = '';
  double _appUpTo = 0;

  /// Goes up with every change: what draws or works from the track knows a new one by it.
  int version = 0;

  /// Goes up each time the walk so far is cleared (Clear walk: [forget], `OK fox track clear`):
  /// what the maps kept of it goes too (fox_hunt.dart).
  int cleared = 0;

  // the page coming in, kept until its OK line says what it was
  final _page = <FoxPt>[];
  int _asked = -1; // the `since` of the ask out (-1: none of ours)
  double _askedTs = 0;
  int _again = 0; // the same page asked again, for lines lost on the way
  int? _next;

  /// The number of the newest point had of this hunt, to page on from (0: from its start).
  int get since => hunt == 0 || board.isEmpty ? 0 : board.last.i;

  /// An ask going out now ([now]), from [from] (the newest had when not given): returns its
  /// `since`. Its answer is waited for ([waiting]); what came of an ask before it is dropped.
  int asking(double now, {int? from}) {
    _asked = from ?? since;
    _askedTs = now;
    _page.clear();
    return _asked;
  }

  /// An ask is out and its answer not in yet.
  bool get out => _asked >= 0;

  /// The same, the ask made less than 6 s before [now] (on the clock it was made by): one whose
  /// answer never came is given up, and asked again.
  bool waiting(double now) => out && now - _askedTs < 6 && now >= _askedTs;

  /// The `since` of the page to ask for next, when the last answer left more to fetch (or lost
  /// lines on the way); given once.
  int? takeNext() {
    final n = _next;
    _next = null;
    return n;
  }

  /// A FOXPT line ([j], heard at [t]): one point of the page coming in, its time the line's
  /// less its "ago".
  void point(Map<String, dynamic> j, double t) {
    final lat = _num(j['lat']), lon = _num(j['lon']), rssi = _num(j['rssi']);
    if (lat == null || lon == null || rssi == null) return;
    if (lat.abs() > 90 || lon.abs() > 180 || (lat == 0 && lon == 0)) return;
    final acc = _num(j['acc']);
    _page.add(
      FoxPt(
        ts: t - (_num(j['ago']) ?? 0) / 1000,
        lat: lat,
        lon: lon,
        rssi: rssi,
        max: (_num(j['max']) ?? rssi).round(),
        n: math.max(1, _int(j['n'])),
        acc: acc != null && acc > 0 ? acc : null,
        src: '${j['src'] ?? ''}'.toLowerCase(),
        gsrc: '${j['gsrc'] ?? ''}'.toLowerCase(),
        i: _int(j['i']),
        h: _int(j['h']),
      ),
    );
    // a page still coming in over a busy link (the board paces it): its ask is waited for while
    // its lines keep arriving, so a long page is never given up and asked again from its start
    if (_asked >= 0 && t > _askedTs) _askedTs = t;
  }

  /// The board's answer to `fox track` ([l], its OK or ERR line, heard at [t]).
  void reply(String l, double t) {
    final w = l.trim().split(RegExp(r'\s+'));
    heardTs = t;
    final from = _asked;
    _asked = -1;
    if (w.length > 3 && w[0] == 'OK' && w[3] == 'clear') {
      _page.clear();
      _cleared();
      return;
    }
    if (w[0] != 'OK' || w.length < 8) {
      // an ERR of its own (a busy board): nothing to take this time
      _page.clear();
      return;
    }
    if (kept != true) version++;
    kept = true;
    final h = int.tryParse(w[3]) ?? 0, count = int.tryParse(w[4]) ?? 0, lastI = int.tryParse(w[5]) ?? 0;
    final more = w[6] == '1', nofix = int.tryParse(w[7]) ?? 0;
    final page = [
      for (final p in _page)
        if (p.h == h) p,
    ];
    _page.clear();
    if (h == 0) {
      // no hunt running: no track
      _drop();
      return;
    }
    if (h != hunt) {
      // a new hunt: a new target, a new track. Asked from past the start of the old one, the page
      // skipped the new one's start: asked again from its start
      _drop();
      hunt = h;
      version++;
      if (from != 0) {
        _next = 0;
        return;
      }
    }
    if (nofix != nofixS) {
      nofixS = nofix;
      version++;
    }
    var got = 0;
    for (final p in page) {
      if (_had.add(p.i)) {
        _insert(p);
        got++;
      }
    }
    if (got > 0) {
      version++;
      if (board.length > foxMaxPoints) {
        for (final p in board.sublist(0, board.length - foxMaxPoints)) {
          _had.remove(p.i);
        }
        board.removeRange(0, board.length - foxMaxPoints);
      }
    }
    // lines lost on the way (a busy link): the same page again, twice at most, then on past it
    if (page.length < count && from >= 0 && _again < 2) {
      _again++;
      _next = from;
      return;
    }
    _again = 0;
    if (more) _next = math.max(since, lastI);
  }

  /// The board refused `fox track` ([l], its usage line, at [t]): firmware from before it. The
  /// app places the board's readings itself ([tag]).
  void refused(String l, double t) {
    if (kept != false) version++; // (what the maps say of it changes)
    kept = false;
    heardTs = t;
    _asked = -1;
    _page.clear();
  }

  /// Foxhunter is not running on the board: no hunt, no track.
  void none() {
    _asked = -1;
    _page.clear();
    _drop();
  }

  /// A new board (or none): all of it goes.
  void clear() {
    _drop();
    kept = null;
    heardTs = 0;
    _asked = -1;
    _page.clear();
    _next = null;
    _again = 0;
    app.clear();
    appFor = '';
    _appUpTo = 0;
    version++;
  }

  void _drop() {
    if (hunt != 0 || board.isNotEmpty || nofixS != 0) version++;
    hunt = 0;
    nofixS = 0;
    board.clear();
    _had.clear();
    _again = 0;
  }

  /// `OK fox track clear`: the walk so far goes, the board's and the app's (the hunt goes on).
  void _cleared() {
    board.clear();
    _had.clear();
    nofixS = 0;
    app.clear();
    version++;
    cleared++;
  }

  /// Clear walk asked of the board: the app's own seconds go at once (the board's with its answer).
  void forget() {
    app.clear();
    version++;
    cleared++;
  }

  /// [p] among the board's points by its number (a page asked again fills a hole).
  void _insert(FoxPt p) {
    if (board.isEmpty || board.last.i < p.i) {
      board.add(p);
      return;
    }
    var lo = 0, hi = board.length;
    while (lo < hi) {
      final mid = (lo + hi) >> 1;
      if (board[mid].i < p.i) {
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    board.insert(lo, p);
  }

  /// Places the board's readings of [target] at where the phone was: [reads] its readings
  /// (time s, dBm), oldest first, each whole second's mean (in mW) at where [where] puts the
  /// phone in the middle of it, the seconds up to [now] less [foxSettleS]. A second with no
  /// place is left out. A new target starts afresh from [from] (what was read before it is
  /// another device's). Returns how many seconds it placed.
  int tag(String target, Iterable<(double, int)> reads, FoxPlace? Function(double t) where, double now, {double from = 0}) {
    if (target != appFor) {
      appFor = target;
      _appUpTo = from;
      if (app.isNotEmpty) {
        app.clear();
        version++;
      }
    }
    if (target.isEmpty) return 0;
    final upTo = (now - foxSettleS).floorToDouble();
    if (upTo <= _appUpTo) return 0;
    final secs = <int, (double, int, int)>{}; // second -> (mW summed, readings, loudest)
    for (final (ts, r) in reads) {
      if (ts < _appUpTo || ts >= upTo) continue;
      final s = ts.floor();
      final had = secs[s];
      secs[s] = had == null ? (_mw(r.toDouble()), 1, r) : (had.$1 + _mw(r.toDouble()), had.$2 + 1, math.max(had.$3, r));
    }
    _appUpTo = upTo;
    var placed = 0;
    for (final s in secs.keys.toList()..sort()) {
      final (mw, n, mx) = secs[s]!;
      final at = where(s + 0.5);
      if (at == null) continue;
      app.add(FoxPt(ts: s + 0.5, lat: at.lat, lon: at.lon, acc: at.acc, rssi: _dbm(mw / n), max: mx, n: n));
      placed++;
    }
    if (placed > 0) {
      version++;
      if (app.length > foxMaxPoints) app.removeRange(0, app.length - foxMaxPoints);
    }
    return placed;
  }

  List<FoxPt> _merged = const [];
  int _mergedFor = -1;

  /// The hunt's points, oldest first: the board's, and the app's at the seconds the board has
  /// none at (a board that keeps no track, or had no position then).
  List<FoxPt> get points {
    if (_mergedFor == version) return _merged;
    _mergedFor = version;
    if (app.isEmpty) return _merged = List.unmodifiable(board);
    final bs = [for (final p in board) p.ts]..sort();
    bool boardHas(double ts) {
      var lo = 0, hi = bs.length;
      while (lo < hi) {
        final mid = (lo + hi) >> 1;
        if (bs[mid] < ts) {
          lo = mid + 1;
        } else {
          hi = mid;
        }
      }
      return (lo < bs.length && bs[lo] - ts < 0.75) || (lo > 0 && ts - bs[lo - 1] < 0.75);
    }

    final out = [
      ...board,
      for (final p in app)
        if (!boardHas(p.ts)) p,
    ]..sort((a, b) => a.ts.compareTo(b.ts));
    return _merged = List.unmodifiable(out);
  }
}

// ------------------------------------------------------------------ where the target is

/// Why a walk gives no fix, or why its fix is rough.
enum FoxWhy {
  /// Too little walk yet: fewer than [foxMinSeconds] seconds or [foxMinCells] cells.
  few,

  /// The signal never changed by more than [foxFlatDb]: nothing says where.
  flat,

  /// The fit leans on the grid's edge: the target is further out than the walk reaches.
  beyond,

  /// The fit spreads over most of the grid: it could be almost anywhere round the walk.
  loose,

  /// Rough: its radius is wider than [foxRoughM].
  wide,

  /// Rough: the walk is short.
  short,

  /// Rough: the walk is nearly straight, and either side of it reads the same.
  straight,
}

/// Where the target most likely is: the middle of the posterior ([lat], [lon]) and the radius
/// round it that holds 68 % of it ([err], m). [rough] with [why] its reasons.
class FoxFix {
  const FoxFix(this.lat, this.lon, this.err, {this.why = const {}});
  final double lat, lon, err;
  final Set<FoxWhy> why;
  bool get rough => why.isNotEmpty;
}

/// What a walk says: where the target most likely is ([fix], null when it cannot say, [why]),
/// where it was loudest ([peak]: the middle of that cell's readings, their mean dBm), and how
/// much walk it had ([seconds] in the window, [cells], its size [span] in metres).
class FoxEstimate {
  const FoxEstimate({this.fix, this.peak, this.cells = 0, this.seconds = 0, this.span = 0, this.why = const {}});
  final FoxFix? fix;
  final ({double lat, double lon, double rssi})? peak;
  final int cells, seconds;
  final double span;

  /// Why there is no [fix] (with none); a fix's own reasons are in it.
  final Set<FoxWhy> why;

  static const empty = FoxEstimate(why: {FoxWhy.few});
}

/// The model a walk's fit takes ([foxFix]): tri.dart's for the target's radio, its P0 held
/// looser (the Recon's antenna in a hand is not a mesh node's).
typedef FoxModel = ({double p0, double p0Sd, double n, double sigma});

/// One cell of a walk binned ([foxBin]): its square on the grid ([gx], [gy]: [FoxBins.size] m a
/// side, counted east and north of the walk's first point), its readings summed in mW and how many
/// there were, and its seconds' places summed (m, the same frame) and how many.
class FoxCell {
  FoxCell(this.gx, this.gy);
  final int gx, gy;
  double mw = 0, sx = 0, sy = 0;
  int reads = 0, secs = 0;

  /// Its readings' mean, in mW, as dBm.
  double get rssi => _dbm(mw / reads);

  /// The middle of its seconds (m east and north of the walk's first point).
  double get x => sx / secs;
  double get y => sy / secs;
}

/// A walk binned into cells ([foxBin]): a flat frame in metres east and north of ([lat0], [lon0])
/// (tri.dart's: [kx] m a degree of longitude there, [ky] a degree of latitude), its cells [size] m
/// a side, in the order the walk first came into each.
class FoxBins {
  FoxBins(this.lat0, this.lon0, this.size, this.cells) : kx = 111320 * math.cos(lat0 * math.pi / 180);
  final double lat0, lon0, size, kx;
  final List<FoxCell> cells;
  static const ky = 110540.0;

  /// A place in the frame (m east, m north) as latitude and longitude.
  ({double lat, double lon}) place(double x, double y) => (lat: lat0 + y / ky, lon: lon0 + x / kx);
}

/// The walk's points binned into cells of [foxCellM] (the fit's, and the foxhunt map's heatmap), in a
/// flat frame from the first of them: each cell its readings summed in mW (each second's mean
/// counted for its readings) and its seconds' places summed. Coarser (half as wide again, each time
/// over) while there are more than [maxCells].
FoxBins foxBin(List<FoxPt> pts, {int maxCells = foxMaxCells}) {
  if (pts.isEmpty) return FoxBins(0, 0, foxCellM, const []);
  final lat0 = pts.first.lat, lon0 = pts.first.lon;
  final kx = 111320 * math.cos(lat0 * math.pi / 180);
  var size = foxCellM;
  while (true) {
    final cells = <(int, int), FoxCell>{};
    for (final p in pts) {
      final x = (p.lon - lon0) * kx, y = (p.lat - lat0) * FoxBins.ky;
      final gx = (x / size).floor(), gy = (y / size).floor();
      final c = cells.putIfAbsent((gx, gy), () => FoxCell(gx, gy));
      c.mw += p.n * _mw(p.rssi);
      c.reads += p.n;
      c.sx += x;
      c.sy += y;
      c.secs++;
    }
    if (cells.length <= maxCells) return FoxBins(lat0, lon0, size, cells.values.toList());
    size *= 1.5; // a long walk: coarser cells
  }
}

/// Where the target is, from a walk: [pts] (oldest first) from the last [foxWindowS] before
/// [now] (the newest point's time when not given), each placed to [foxMaxAccM] or better.
FoxEstimate foxFix(List<FoxPt> pts, FoxModel model, {double? now}) {
  if (pts.isEmpty) return FoxEstimate.empty;
  final from = (now ?? pts.last.ts) - foxWindowS;
  final use = [
    for (final p in pts)
      if (p.ts >= from && (p.acc == null || p.acc! <= foxMaxAccM)) p,
  ];
  if (use.isEmpty) return FoxEstimate.empty;
  // a flat frame in metres, east and north of the walk's first point (tri.dart's), binned
  final bins = foxBin(use);
  final lat0 = bins.lat0, lon0 = bins.lon0, kx = bins.kx, ky = FoxBins.ky;
  final at = <TriAt>[
    for (final c in bins.cells) (x: c.x, y: c.y, rssi: c.rssi, k: math.min(5, c.secs)),
  ];
  ({double lat, double lon, double rssi}) place(TriAt a) => (lat: lat0 + a.y / ky, lon: lon0 + a.x / kx, rssi: a.rssi);
  final loud = at.reduce((a, b) => b.rssi > a.rssi ? b : a);
  final quiet = at.reduce((a, b) => b.rssi < a.rssi ? b : a);
  // its size: the longer side of its box; its spread along and across (the cells' covariance)
  var xa = double.infinity, xb = -double.infinity, ya = double.infinity, yb = -double.infinity, mx = 0.0, my = 0.0;
  for (final a in at) {
    xa = math.min(xa, a.x);
    xb = math.max(xb, a.x);
    ya = math.min(ya, a.y);
    yb = math.max(yb, a.y);
    mx += a.x / at.length;
    my += a.y / at.length;
  }
  final span = math.max(xb - xa, yb - ya);
  final base = (peak: place(loud), cells: at.length, seconds: use.length, span: span);
  FoxEstimate none(FoxWhy w) => FoxEstimate(peak: base.peak, cells: base.cells, seconds: base.seconds, span: base.span, why: {w});
  if (use.length < foxMinSeconds || at.length < foxMinCells) return none(FoxWhy.few);
  if (loud.rssi - quiet.rssi < foxFlatDb) return none(FoxWhy.flat);
  var sxx = 0.0, syy = 0.0, sxy = 0.0;
  for (final a in at) {
    sxx += (a.x - mx) * (a.x - mx);
    syy += (a.y - my) * (a.y - my);
    sxy += (a.x - mx) * (a.y - my);
  }
  final tr = (sxx + syy) / 2, det = math.sqrt(math.max(0.0, (sxx - syy) * (sxx - syy) / 4 + sxy * sxy));
  final across = math.sqrt(math.max(0.0, tr - det) / math.max(1e-9, tr + det)); // narrow spread over long
  // the grid: as far round the walk as the walk is wide (60 m to 200 m)
  final g = TriGrid.fit(at, p0: model.p0, p0Sd: model.p0Sd, n: model.n, sigma: model.sigma, pad: span.clamp(60.0, 200.0), across: 110);
  if (g.edge() > 0.15) return none(FoxWhy.beyond);
  // the posterior's middle: the best cell refined, while the posterior is one hill round it; the
  // mean of all of it when not, and always after a straight walk (either side of it reads the
  // same: the middle between the two, the ring round both, never one side picked by the noise)
  final straight = across < foxStraight;
  final (bx, by) = g.near();
  final (ax, ay) = g.mean();
  final rMean = g.radius68(ax, ay);
  final one = !straight && math.sqrt((bx - ax) * (bx - ax) + (by - ay) * (by - ay)) <= math.max(4.0, 0.3 * rMean);
  var (cx, cy) = one ? (bx, by) : (ax, ay);
  var err = math.max(math.max(one ? g.radius68(bx, by) : rMean, g.cell * 0.6), foxMinErrM);
  if (err > 0.4 * math.min(g.gw, g.gh) * g.cell) return none(FoxWhy.loose);
  // further from the walk than the walk is wide: the walk says which way, not how far (how far
  // rests on P0, which a device's own power can put out by 20 dB)
  final reach = at.map((a) => math.sqrt((a.x - cx) * (a.x - cx) + (a.y - cy) * (a.y - cy))).reduce(math.min);
  if (reach > math.max(span, foxShortM)) return none(FoxWhy.beyond);
  if (straight) {
    // the line of the walk (its long axis through its middle): the fit's middle brought onto it,
    // where its two sides meet, the ring widened to reach both. A fit that leans to one side of a
    // straight walk leans on the GPS's jitter, not on the target.
    final l1 = tr + det;
    var ux = sxy, uy = l1 - sxx;
    if (ux.abs() + uy.abs() < 1e-9) (ux, uy) = sxx >= syy ? (1.0, 0.0) : (0.0, 1.0);
    final ul = math.sqrt(ux * ux + uy * uy);
    ux /= ul;
    uy /= ul;
    final along = (cx - mx) * ux + (cy - my) * uy;
    final px = mx + along * ux, py = my + along * uy;
    err += math.sqrt((cx - px) * (cx - px) + (cy - py) * (cy - py));
    (cx, cy) = (px, py);
  }
  final why = <FoxWhy>{
    if (err > foxRoughM) FoxWhy.wide,
    if (span < foxShortM || at.length < foxShortCells) FoxWhy.short,
    if (straight) FoxWhy.straight,
  };
  return FoxEstimate(
    fix: FoxFix(lat0 + cy / ky, lon0 + cx / kx, err, why: why),
    peak: base.peak,
    cells: base.cells,
    seconds: base.seconds,
    span: base.span,
  );
}
