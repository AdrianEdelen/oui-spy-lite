part of 'wardrive.dart';

// The wardrive as a map beside the app has it (auto_map.dart): what of it the maps draw, sent over by the app and
// put in place here, so that the same map draws it. Nothing is read or written there.

/// The wardrive at a moment, less its devices and tracks: what a map goes by besides.
class WdNow {
  WdNow._(Wardrive w)
    : current = w.currentId,
      runs = [for (final s in {?w.current, ?w.sessionList.firstOrNull}) (s.id, s.start, s.end)],
      fix = w.fix,
      fixTs = w.fixTs,
      phone = w.phoneLive.value,
      phoneTs = w.phoneLiveTs,
      phoneTo = w.phoneLive.value == null ? null : w.inFrame(w.phoneLive.value!, board: false),
      phoneAllowed = Wardrive.phoneAllowed(),
      trailRun = w._trailRun,
      trailLen = w.trail.length;

  final String? current;
  final List<(String id, double start, double? end)> runs; // the running one and the last one begun
  final WdFix? fix, phone, phoneTo;
  final double fixTs, phoneTs;
  final bool phoneAllowed;
  final String? trailRun;
  final int trailLen;

  bool same(WdNow o) =>
      current == o.current &&
      listEquals(runs, o.runs) &&
      identical(fix, o.fix) &&
      fixTs == o.fixTs &&
      identical(phone, o.phone) &&
      phoneTs == o.phoneTs &&
      phoneAllowed == o.phoneAllowed &&
      trailRun == o.trailRun &&
      trailLen == o.trailLen;
}

/// Points of the live trail ([pts]: latitude, longitude pairs) from its point [from] on.
class WdTrailed {
  const WdTrailed(this.from, this.pts);
  final int from;
  final Float64List pts;
}

extension WdMirror on Wardrive {
  /// As a map has to know it now.
  WdNow get forMap => WdNow._(this);

  /// The live trail from its point [from] on.
  WdTrailed trailFrom(int from) {
    final n = trail.length, out = Float64List(math.max(0, n - from) * 2);
    for (var i = from; i < n; i++) {
      out[(i - from) * 2] = trail[i].lat;
      out[(i - from) * 2 + 1] = trail[i].lon;
    }
    return WdTrailed(from, out);
  }

  /// [n] of the app's, put in place here.
  void mirror(WdNow n) {
    currentId = n.current;
    sessions
      ..clear()
      ..addEntries([for (final (id, start, end) in n.runs) MapEntry(id, WdSession(id, start, end: end, remote: id.startsWith('D')))]);
    fix = n.fix;
    fixTs = n.fixTs;
    _trailRun = n.trailRun;
    Wardrive.phoneAllowed = n.phoneAllowed ? Wardrive._yes : Wardrive._no;
    // (in the track's frame already: there is no offset known here to put it there)
    phoneLiveTs = n.phoneTs;
    phoneLive.value = n.phoneTo;
  }

  void mirrorTrail(WdTrailed t) {
    if (t.from > trail.length) return;
    trail.length = t.from;
    for (var i = 0; i < t.pts.length; i += 2) {
      trail.add(WdFix(t.pts[i], t.pts[i + 1]));
    }
  }

  /// All of it in place: the map takes it in.
  void mirrored() => _mapsAgain();
}

/// [d] as a map needs it, with the rule it matches found already ([WdDevice.ruled]).
WdDevice wdForMap(WdDevice d) => WdDevice(d.mac, d.kind)
  ..band = d.band
  ..name = d.name
  ..sec = d.sec
  ..maker = d.maker
  ..node = d.node
  ..ch = d.ch
  ..rssi = d.rssi
  ..mfr = d.mfr
  ..lat = d.lat
  ..lon = d.lon
  ..acc = d.acc
  ..first = d.first
  ..last = d.last
  ..rnd = d.rnd
  ..hidden = d.hidden
  ..wps = d.wps
  ..svc = d.svc
  ..sessions = d.sessions
  ..ruled = d.ruled;

/// What a set of the app's ([WdMapSet]) has to tell the same one elsewhere ([WdMirrorSet]) since the last time: the devices
/// new in it and those heard again, some at a time.
class WdSetNews {
  WdSetNews(this.set);
  final WdMapSet set;

  /// The most devices in one go.
  static const most = 1500;

  /// All of it once more: what is known of them changed (the watch rules).
  void again() => _runs = null;

  int gen = 0;
  List<int>? _runs; // the set's own counts of its runs, as of the last time
  final _told = <(int count, int tick)>[]; // of each run: its count, and the newest change in it, as told
  int _len = 0;
  bool _whole = false;

  /// There is more than went in the last go.
  bool get left => _left;
  bool _left = false;

  /// What is new, and whether it is all there is for now; null: nothing.
  (List<WdDevice>, bool)? next() {
    final runs = set.runs, l = set.devices;
    if (!identical(runs, _runs)) {
      _runs = runs;
      _told.clear();
      _len = 0;
      _whole = false;
      gen++;
    }
    final out = <WdDevice>[];
    var left = false;
    for (var r = 0; r < runs.length; r++) {
      final was = r < _told.length ? _told[r] : (-1, -1);
      if (was.$1 == runs[r]) continue;
      if (out.length >= most) {
        left = true;
        break;
      }
      final from = r * WdMapSet.runN, to = math.min(l.length, from + WdMapSet.runN);
      var newest = was.$2;
      for (var i = from; i < to; i++) {
        final d = l[i];
        if (i < _len && d.tick <= was.$2) continue;
        newest = math.max(newest, d.tick);
        out.add(d);
      }
      final now = (runs[r], newest);
      r < _told.length ? _told[r] = now : _told.add(now);
      _len = math.max(_len, to);
    }
    _left = left;
    final whole = !left && !set.loading;
    if (out.isEmpty && whole == _whole) return null;
    _whole = whole;
    return (out, whole);
  }
}

/// A map's devices as the app's own set has them ([WdSetNews]), in its order.
class WdMirrorSet extends WdMapSet {
  WdMirrorSet(super.w, {super.run, this.onDone}) : super._bare();
  final void Function(WdMirrorSet s)? onDone;
  int? _of;
  _Placed? _next; // read again: what it shows stays till all of the new is there

  void take(int gen, List<WdDevice> l, {required bool whole}) {
    if (_gone) return;
    if (gen != _of) {
      _of = gen;
      _next = _in.list.isEmpty ? (_in = _Placed()) : _Placed();
    }
    final into = _next ?? _in;
    l.forEach(into.put);
    if (whole) {
      _in = into;
      _next = null;
    }
    loading = !whole;
    if (identical(into, _in)) version++;
  }

  /// Taken in: the map draws it.
  void taken() {
    if (!_gone) notifyListeners();
  }

  @override
  void dispose() {
    onDone?.call(this);
    super.dispose();
  }
}

/// A map's tracks as the app's own set has them.
class WdMirrorTracks extends WdTrackSet {
  WdMirrorTracks(super.w, {super.run, this.onDone}) : super._bare();
  final void Function(WdMirrorTracks s)? onDone;
  bool _live = false;

  @override
  bool get hasLive => _live;

  void take(List<WdTrack>? l, {required bool live, required bool whole}) {
    if (l != null) tracks = l;
    _live = live;
    loading = !whole;
    version++;
  }

  void taken() {
    if (!_gone) notifyListeners();
  }

  @override
  void dispose() {
    onDone?.call(this);
    super.dispose();
  }
}
