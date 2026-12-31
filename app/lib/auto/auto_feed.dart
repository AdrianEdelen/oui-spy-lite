// What the app's map on a car's own screen shows (auto_map.dart), sent to it as it changes: first all of it, then only
// what is new. Only while that screen shows the app: it costs nothing otherwise.
import 'dart:async';

import '../data/net_finder.dart';
import '../data/saved_maps.dart';
import '../data/steady.dart';
import '../data/tiles.dart';
import '../data/wardrive.dart';
import '../data/watch.dart';
import '../main.dart';
import '../theme.dart';
import '../views/map_layers.dart' show ReconHeading;
import '../views/wd_flag.dart';
import '../views/wd_map_about.dart';
import 'auto_wire.dart';

/// One map's: from [AutoUp] till the car is gone, or another map takes its place.
class AutoFeed {
  AutoFeed(this.send, {required this.says});
  final void Function(List<Object> news) send;

  /// The figures and lamps on the map, as they are now.
  final AutoSays Function() says;

  /// How often what is new is looked for; and, while the map is behind (a wardrive of tens of thousands just opened), the next
  /// lot of devices.
  static const every = Duration(milliseconds: 500), behind = Duration(milliseconds: 24);

  final _w = Wardrive.I;
  final _m = App.I.m;
  final _sets = <int, (WdMapSet, WdSetNews)>{};
  final _tracks = <int, _Tracks>{};
  Timer? _tick, _soonT, _next;
  bool _on = false, _gone = false;
  String _tiles = '', _maps = '';

  /// What the map is about, besides the drive.
  WdMapAbout _about = WdMapAbout.nothing;
  bool _aboutNew = false;
  set about(WdMapAbout a) {
    if (a.same(_about)) return;
    _about = a;
    _aboutNew = true;
    if (_set != null) _look(); // (else with the first of it all)
  }

  /// The driver sees the app ([v]) or something else.
  Future<void> show(bool v) async {
    if (_gone || v == _on) return;
    _on = v;
    if (!v) return _rest();
    if (_tiles.isEmpty) {
      _tiles = (await TileCache.I.dir()).path;
      _maps = (await SavedMaps.I.home()).path;
      if (_gone || !_on) return;
    }
    for (final (l, f) in _live) {
      l.addListener(f);
    }
    _tick = Timer.periodic(every, (_) => _look(all: true));
    _look(all: true);
  }

  late final _live = [
    (_w, _moved),
    (_w.phoneLive, _moved),
    (WdMapPrefs.I, _now),
    (ReconHeading.I, _turned),
    (NetFinder.I.found, _soon),
    (SavedMaps.I, _mapsNew),
    (_m, _soon),
    (App.I.s, _now),
    (reconTheme, _now),
  ];

  void _rest() {
    _tick?.cancel();
    _soonT?.cancel();
    _next?.cancel();
    _tick = _soonT = _next = null;
    for (final (l, f) in _live) {
      l.removeListener(f);
    }
  }

  void end() {
    if (_gone) return;
    _gone = true;
    if (_on) _rest();
    _on = false;
    for (final (s, _) in _sets.values) {
      s.dispose();
    }
    for (final t in _tracks.values) {
      t.set.dispose();
    }
    _sets.clear();
    _tracks.clear();
  }

  void _send(List<Object> l) {
    if (l.isNotEmpty && _on && !_gone) send(l);
  }

  // ---------------------------------------------------------------- what the map asked for

  void wants(AutoWants a) {
    if (_gone) return;
    if (a.tracks) {
      _tracks[a.id] = _Tracks(WdTrackSet(_w, run: a.run))..set.addListener(_soon);
    } else {
      final s = WdMapSet(_w, run: a.run)..addListener(_more);
      _sets[a.id] = (s, WdSetNews(s));
    }
    _soon();
    _more();
  }

  void done(int id) {
    _sets.remove(id)?.$1.dispose();
    _tracks.remove(id)?.set.dispose();
  }

  /// The next devices of each set that has some: at once, and the rest in lots, so that no frame waits for them.
  void _more() {
    if (_next != null || !_on) return;
    _next = Timer(Duration.zero, _lots);
  }

  void _lots() {
    _next = null;
    final out = <Object>[];
    final left = _devices(out);
    _send(out);
    if (left) _next = Timer(behind, _lots);
  }

  bool _devices(List<Object> out) {
    var left = false;
    for (final MapEntry(key: id, value: (_, news)) in _sets.entries) {
      final n = news.next();
      if (n == null) continue;
      out.add(
        AutoDevices(id, news.gen, [
          for (final d in n.$1)
            () {
              wdFlag(d); // (found here, where the rules are and what is known of the makers: it goes with it)
              return wdForMap(d);
            }(),
        ], whole: n.$2),
      );
      left |= news.left;
    }
    return left;
  }

  // ---------------------------------------------------------------- what is new

  void _soon() => _soonT ??= Timer(const Duration(milliseconds: 100), () {
    _soonT = null;
    _look();
  });

  void _now() => _look(all: true);

  void _mapsNew() => _send(const [AutoMaps()]);

  void _turned() => _send([AutoHeading(ReconHeading.I.value)]);

  WdNow? _wd;
  int _trail = 0;

  /// You, and the drive.
  void _moved() => _send(_place());
  List<Object> _place() {
    final n = _w.forMap, was = _wd;
    if (was != null && n.same(was)) return const [];
    _wd = n;
    if (n.trailRun != was?.trailRun || n.trailLen < _trail) _trail = 0;
    final t = n.trailLen > _trail || was == null || n.trailRun != was.trailRun ? _w.trailFrom(_trail) : null;
    _trail = n.trailLen;
    return [n, ?t];
  }

  AutoSet? _set;
  AutoPrefs? _prefs;
  AutoFlags? _flags;
  AutoSays? _says;
  final _drones = <String, int>{}, _nets = <String, int>{};
  Map<String, String> _links = const {};
  bool? _netsOn;

  void _look({bool all = false}) {
    if (!_on || _gone) return;
    final out = <Object>[];
    if (all) {
      final set = _setNow();
      if (_set?.same(set) != true) out.add(_set = set);
      final p = _prefsNow();
      if (_prefs?.same(p) != true) out.add(_prefs = p);
      final f = _flagsNow();
      if (_flags?.same(f) != true) {
        out.add(_flags = f);
        for (final (_, news) in _sets.values) {
          news.again(); // each with the rule it matches now
        }
        _more();
      }
      final s = says();
      if (_says?.same(s) != true) out.add(_says = s);
    }
    if (_aboutNew && _on) {
      _aboutNew = false;
      out.add(_about);
    }
    out.addAll(_place());
    _droneNews(out);
    _netNews(out);
    for (final MapEntry(key: id, value: t) in _tracks.entries) {
      final n = t.news(id);
      if (n != null) out.add(n);
    }
    _send(out);
  }

  AutoSet _setNow() {
    final s = App.I.s, d = App.I.dash;
    return AutoSet(
      layer: currentLayerId(s.tileLayer),
      online: s.tilesOnline,
      dash: s.tilesFromDash && d.c.up ? d.base : '',
      dashHeaders: d.authHeaders,
      dashLayers: {...TileCache.I.dashLayers},
      tiles: _tiles,
      maps: _maps,
      meIcon: s.meIcon,
      meColor: s.meColor,
      droneHues: {...s.droneHues},
      droneStaleS: s.droneStaleS,
      theme: reconTheme.value,
      clock: clockNow() - SteadyClock.I.ran,
      server: _m.clockOffset,
      names: {for (final e in _m.aliases.entries) e.key: '${e.value['alias'] ?? ''}'},
    );
  }

  AutoPrefs _prefsNow() {
    final p = WdMapPrefs.I;
    return AutoPrefs(all: p.allWd, track: p.track, wifi: p.wifi, ble: p.ble, other: p.other, open: p.open, labels: p.labels, dets: p.dets);
  }

  AutoFlags _flagsNow() => AutoFlags(
    rules: Watch.I.rules,
    ver: Watch.I.ver,
    gone: {...App.I.s.wdGone},
    caught: [for (final t in _m.targets.values) (t.mac, t.name, t.descr, t.type)],
  );

  void _droneNews(List<Object> out) {
    final news = <Map<String, dynamic>>[];
    for (final d in _m.drones.values) {
      final now = Object.hash(d.last, d.reports, (d.raw['track'] as List?)?.length, (d.raw['rtrack'] as List?)?.length, d.alias, d.maker, d.tag, d.lat, d.lon);
      if (_drones[d.mac] == now) continue;
      _drones[d.mac] = now;
      news.add(d.raw);
    }
    final gone = [
      for (final k in _drones.keys)
        if (!_m.drones.containsKey(k)) k,
    ];
    gone.forEach(_drones.remove);
    final links = _m.droneLinks.length == _links.length && _links.entries.every((e) => _m.droneLinks[e.key] == e.value) ? _links : {..._m.droneLinks};
    if (news.isEmpty && gone.isEmpty && identical(links, _links)) return;
    _links = links;
    out.add(AutoDrones(raw: news, gone: gone, links: links));
  }

  void _netNews(List<Object> out) {
    final f = NetFinder.I, news = <OpenNet>[];
    if (f.wasOn) {
      for (final n in f.nets.values) {
        final now = Object.hash(n.newest, n.res, n.adv, n.lat, n.lon, n.ssid, n.miss);
        if (_nets[n.mac] == now) continue;
        _nets[n.mac] = now;
        news.add(n);
      }
    }
    final gone = [
      for (final k in _nets.keys)
        if (!f.nets.containsKey(k)) k,
    ];
    gone.forEach(_nets.remove);
    if (news.isEmpty && gone.isEmpty && _netsOn == f.wasOn) return;
    _netsOn = f.wasOn;
    out.add(AutoNets(on: f.wasOn, nets: news, gone: gone));
  }
}

/// A set of tracks the map shows, and what it was told of it.
class _Tracks {
  _Tracks(this.set);
  final WdTrackSet set;
  List<WdTrack>? _l;
  int _v = -1;
  bool _live = false;

  AutoTracks? news(int id) {
    if (set.loading && _l == null) return null;
    if (set.version == _v && set.hasLive == _live) return null;
    final same = identical(set.tracks, _l);
    _l = set.tracks;
    _v = set.version;
    _live = set.hasLive;
    return AutoTracks(id, same ? null : _l, live: _live, whole: !set.loading);
  }
}
