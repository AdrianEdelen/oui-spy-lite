part of 'wardrive.dart';

// What the maps draw of the wardrive: every placed device of one wardrive or of all of them,
// and their tracks, with no cap and nothing timed out. Read from the database a few thousand
// rows at a time (the map fills in as they come), then kept up to date from memory, where
// what is heard lands as it is heard. A wardrive deleted, everything cleared, or records
// merged in from elsewhere ([Wardrive.mapGen]) reads it all again.

/// The columns a map needs of a device; a tap reads the whole record ([WdMapRecords.fullRecord]).
const _mapCols =
    't.k, t.mac, t.kind, t.band, t.name, t.sec, t.maker, t.mfr, t.svc, t.ch, t.rssi, t.lat, t.lon, t.acc, t.first_ts, t.last_ts, t.bits, t.node, t.nodes, t.runs';

/// Every placed device of a wardrive ([run]), or of every wardrive and everything heard with
/// none recording (null), for a map. [devices] in draw order: as each came into the set, a new
/// one last (on top); one heard again keeps its place, so dots never trade places as a wardrive
/// goes on.
class WdMapSet extends ChangeNotifier {
  factory WdMapSet(Wardrive w, {String? run}) => beside?.call(run) ?? WdMapSet._(w, run: run);
  WdMapSet._(this.w, {this.run}) {
    w.addListener(_onW);
    unawaited(_load());
  }
  WdMapSet._bare(this.w, {this.run});

  /// A map that stands beside the app, not in it, has its devices sent over ([WdMirrorSet]).
  static WdMapSet Function(String? run)? beside;

  final Wardrive w;
  final String? run;

  var _in = _Placed();

  /// Bumps with every change (the map's dots are drawn again).
  int version = 0;

  /// Still reading the database (what is read so far is in [devices]).
  bool loading = true;

  bool _gone = false;
  int _gen = -1, _seq = 0;
  String _pickKey = '';
  int _memTick = 0; // the newest change taken from memory ([WdDevice.tick])
  Timer? _soon;

  static const _page = 4000;

  List<WdDevice> get devices => _in.list;
  int get length => _in.list.length;

  /// How often each run of [runN] of [devices] changed, for what draws them to work out again only those
  /// that did (wd_map_layer.dart WdDrawing); a new list of them when all of it was read again.
  List<int> get runs => _in.runs;
  static const runN = 256;

  /// Where in [devices] the ones with the address [mac] (as they have it) are, whatever they were heard on.
  Iterable<int> placesOf(String mac) sync* {
    for (final k in _in.kinds) {
      if (_in.at['$k|$mac'] case final i?) yield i;
    }
  }

  @override
  void dispose() {
    _gone = true;
    w.removeListener(_onW);
    _soon?.cancel();
    super.dispose();
  }

  String _pickNow() => (w.pick.toList()..sort()).join(',');

  void _onW() {
    if (_gone) return;
    if (w.mapGen != _gen || _pickNow() != _pickKey) {
      unawaited(_load());
      return;
    }
    _soon ??= Timer(_wait, () {
      _soon = null;
      if (_gone || loading) return;
      final took = Stopwatch()..start();
      _mergeMem();
      _wait = waitAfter(took.elapsed);
    });
  }

  /// What is heard is taken in a little over half a second after the last time; where that takes long (tens of
  /// thousands of finds on a car radio's chip), less often, so that it is never more than a small part of
  /// what the chip does.
  static Duration waitAfter(Duration took) => Duration(milliseconds: (took.inMilliseconds * 15).clamp(600, 3000));
  Duration _wait = const Duration(milliseconds: 600);

  Iterable<WdDevice> _mem() => run == null ? w.withFlagged : (w.sessions[run]?.devices.values ?? const <WdDevice>[]);

  /// What changed in memory since the last look: new devices (last in the draw order, on top),
  /// and ones heard again (where they are now, in the place they had: a device heard again used
  /// to go to the top, so as the user drove, dots heard over and over trade places with the
  /// ones under them, blinking). By what changed ([WdDevice.tick]), not by when it was heard: a
  /// remote wardriver's records come in minutes after they were heard, older than what the
  /// phone heard meanwhile, and are still taken in at once (they used to wait for the map to be
  /// opened again).
  void _mergeMem({bool all = false}) {
    var changed = false;
    var newest = _memTick;
    for (final d in _mem()) {
      if (d.tick > newest) newest = d.tick;
      if (!all && d.tick <= _memTick) continue;
      if (!d.placed || !w._picked(d)) continue;
      _in.put(d);
      changed = true;
    }
    _memTick = newest;
    if (changed) {
      version++;
      notifyListeners();
    }
  }

  /// Reads it all. The first time the map fills in as the pages come; again (a wardrive
  /// deleted, records merged in), what it shows stays until the new read is whole, then is
  /// swapped for it at once: no flicker, nothing missing meanwhile. The saved wardrive is
  /// read first: a map up before it was (the app just opened, no board connected yet) had no
  /// database to read, took in only what memory then held (the last day's devices), and was
  /// never read again, so WD ALL missed every older device until it was turned off and on.
  Future<void> _load() async {
    final seq = ++_seq;
    loading = true;
    try {
      await _read(seq);
    } catch (e) {
      // the database shut under it (the app closing, everything cleared): what it has stands
      if (_gone || seq != _seq) return;
      loading = false;
      debugPrint('wardrive: map devices: $e');
    }
  }

  Future<void> _read(int seq) async {
    if (!w._ready) {
      _gen = w.mapGen;
      _pickKey = _pickNow();
      await w.load();
      if (_gone || seq != _seq) return;
    }
    _gen = w.mapGen;
    final pickChanged = _pickNow() != _pickKey;
    _pickKey = _pickNow();
    final first = length == 0 || pickChanged;
    if (first) {
      _in = _Placed();
      _memTick = 0;
      version++;
      notifyListeners();
    }
    final into = first ? _in : _Placed();
    final db = w._db;
    if (db != null) {
      final (from, where, args) = w._sqlScope(WdQuery(run: run, placed: true));
      var after = '';
      while (true) {
        final rows = await db.run((x) => x.rawQuery('SELECT $_mapCols FROM $from WHERE $where AND t.k > ? ORDER BY t.k LIMIT $_page', [...args, after]));
        if (_gone || seq != _seq) return;
        for (final r in rows) {
          final d = w._resident(run, r);
          if (d.placed) into.put(d);
        }
        if (first && rows.isNotEmpty) {
          version++;
          notifyListeners();
        }
        if (rows.length < _page) break;
        after = '${rows.last['k']}';
      }
    }
    if (_gone || seq != _seq) return;
    _in = into;
    loading = false;
    _memTick = 0;
    _mergeMem(all: true);
    version++;
    notifyListeners();
  }
}

/// The devices of a [WdMapSet] as they came into it, each once.
class _Placed {
  final at = <String, int>{}; // where each is in [list]
  final list = <WdDevice>[];
  final runs = <int>[];
  final kinds = <String>{};

  void put(WdDevice d) {
    final i = at.putIfAbsent(d.key, () => list.length), r = i ~/ WdMapSet.runN;
    if (i == list.length) {
      list.add(d);
      kinds.add(d.kind);
      if (r == runs.length) runs.add(0);
    } else {
      list[i] = d;
    }
    runs[r]++;
  }
}

/// One unbroken stretch of a wardrive's track: latitude, longitude pairs.
class WdTrack {
  WdTrack(this.run, this.pts);
  final String run;
  final Float64List pts;
  int get length => pts.length ~/ 2;
}

/// The tracks a map draws: a wardrive's ([run]) or every wardrive's (null), as saved, cut
/// where the phone's fixes were more than [gapM] apart (no line across a stretch it has no
/// fixes for). The running wardrive's newest part is its live trail ([Wardrive.trail], from
/// [liveFrom] on), drawn after these.
class WdTrackSet extends ChangeNotifier {
  factory WdTrackSet(Wardrive w, {String? run}) => beside?.call(run) ?? WdTrackSet._(w, run: run);
  WdTrackSet._(this.w, {this.run}) {
    w.addListener(_onW);
    unawaited(_load());
  }
  WdTrackSet._bare(this.w, {this.run});

  /// As [WdMapSet.beside].
  static WdTrackSet Function(String? run)? beside;

  final Wardrive w;
  final String? run;

  List<WdTrack> tracks = const [];
  int version = 0;
  bool loading = true;

  static const gapM = 300.0;

  bool _gone = false;
  int _gen = -1, _seq = 0, _liveLen = 0;
  String? _cur;
  Timer? _soon;

  @override
  void dispose() {
    _gone = true;
    w.removeListener(_onW);
    _soon?.cancel();
    super.dispose();
  }

  /// The running wardrive's live trail is part of this set.
  bool get hasLive => w.currentId != null && w._trailRun == w.currentId && (run == null || run == w.currentId);

  void _onW() {
    if (_gone) return;
    if (w.mapGen != _gen || w.currentId != _cur) {
      unawaited(_load());
      return;
    }
    final n = hasLive ? w.trail.length : 0;
    if (n == _liveLen) return;
    _soon ??= Timer(const Duration(milliseconds: 500), () {
      _soon = null;
      if (_gone) return;
      _liveLen = hasLive ? w.trail.length : 0;
      version++;
      notifyListeners();
    });
  }

  Future<void> _load() async {
    final seq = ++_seq;
    loading = true;
    try {
      await _read(seq);
    } catch (e) {
      // the database shut under it (the app closing, everything cleared): what it has stands
      if (_gone || seq != _seq) return;
      loading = false;
      debugPrint('wardrive: map tracks: $e');
    }
  }

  Future<void> _read(int seq) async {
    if (!w._ready) {
      // the saved wardrive first, as [WdMapSet] does: its tracks are in its database
      _gen = w.mapGen;
      _cur = w.currentId;
      await w.load();
      if (_gone || seq != _seq) return;
    }
    _gen = w.mapGen;
    _cur = w.currentId;
    final db = w._db;
    final out = <WdTrack>[];
    if (db != null) {
      final runs = run != null ? [run!] : [for (final r in await db.run((x) => x.rawQuery('SELECT DISTINCT run FROM wd_track'))) '${r['run']}'];
      for (final id in runs) {
        // the running wardrive's live trail has what came since the app started following it
        final cut = (id == w.currentId && w._trailRun == id && w.trailTs.isNotEmpty) ? w.trailTs.first : double.infinity;
        final rows = await db.run((x) => x.rawQuery('SELECT ts, lat, lon FROM wd_track WHERE run = ? AND ts < ? ORDER BY ts', [id, cut]));
        if (_gone || seq != _seq) return;
        out.addAll(splitTrack(id, [for (final r in rows) ((r['lat'] as num).toDouble(), (r['lon'] as num).toDouble())]));
      }
    }
    if (_gone || seq != _seq) return;
    tracks = out;
    loading = false;
    _liveLen = hasLive ? w.trail.length : 0;
    version++;
    notifyListeners();
  }

  /// A track's points cut into unbroken stretches: a new one wherever two fixes in a row are
  /// more than [gapM] apart.
  static List<WdTrack> splitTrack(String run, List<(double, double)> pts) {
    final out = <WdTrack>[];
    var cur = <double>[];
    (double, double)? last;
    for (final p in pts) {
      if (last != null && _metres(last, p) > gapM) {
        if (cur.length >= 4) out.add(WdTrack(run, Float64List.fromList(cur)));
        cur = <double>[];
      }
      cur
        ..add(p.$1)
        ..add(p.$2);
      last = p;
    }
    if (cur.length >= 4) out.add(WdTrack(run, Float64List.fromList(cur)));
    return out;
  }

  static double _metres((double, double) a, (double, double) b) {
    const r = 6371000.0;
    final la = a.$1 * math.pi / 180, lb = b.$1 * math.pi / 180;
    final x = (b.$2 - a.$2) * math.pi / 180 * math.cos((la + lb) / 2);
    final y = lb - la;
    return r * math.sqrt(x * x + y * y);
  }
}

extension WdMapRecords on Wardrive {
  /// [d] as its whole record (a map holds only the fields it draws): memory's when it is
  /// there, else the database's.
  Future<WdDevice> fullRecord(WdDevice d, {String? run}) async {
    final m = run == null ? (devices[d.key] ?? flagged[d.key]) : sessions[run]?.devices[d.key];
    if (m != null) return m;
    final db = _db;
    if (db == null) return d;
    final rows = await db.run(
      (x) => x.rawQuery(run == null ? 'SELECT * FROM wd_dev WHERE k = ?' : 'SELECT * FROM wd_run_dev WHERE run = ? AND k = ?', [?run, d.key]),
    );
    if (rows.isEmpty) return d;
    final f = WdDevice.fromRow(rows.first);
    if (run != null) f.sessions = {run};
    return f;
  }
}
