// The app's wardrive map on a car's own screen (Android Auto), as the engine beside the app's draws it (AutoMap.kt): the very
// map of the car layout ([WdCarMap]), behind the lists and keys the car draws, with you in the middle of what those
// leave free. What it shows comes from the app (auto_wire.dart) and is put where the map looks for it, in this
// isolate's own Wardrive, Model and settings: nothing is read, written or scanned here.
import 'dart:async';
import 'dart:io';
import 'dart:isolate';
import 'dart:math' as math;
import 'dart:ui' show IsolateNameServer;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../car_pace.dart';
import '../data/car_screen.dart';
import '../data/dashboard.dart';
import '../data/model.dart';
import '../data/net_finder.dart';
import '../data/saved_maps.dart';
import '../data/settings.dart';
import '../data/steady.dart';
import '../data/tiles.dart';
import '../data/wardrive.dart';
import '../data/watch.dart';
import '../main.dart';
import '../theme.dart';
import '../views/map_layers.dart' show NameRoom, ReconHeading;
import '../views/map_view.dart' show MapCredit;
import '../views/wardrive_view.dart' show WdCarMap, WdMapHand;
import '../views/wd_flag.dart' show WdMapPrefs, wdGoneVer;
import '../views/wd_map_about.dart';
import 'auto_wire.dart';

/// Where the engine beside the app's starts.
@pragma('vm:entry-point')
void autoMap() {
  CarBinding.start();
  final mirror = AutoMirror();
  runApp(AutoMapApp(mirror));
  mirror.begin();
}

/// The app's clock: the time since the phone was switched on, which both read, and what the app's is [ahead] of it.
class _Clock extends SteadyClock {
  double ahead = 0;
  @override
  double now() => ran + ahead;
  @override
  DateTime date() => DateTime.fromMillisecondsSinceEpoch((now() * 1000).round());
}

class _Settings extends Settings {
  void told() => notifyListeners();
}

class _Dash extends Dashboard {
  _Dash(super.m, super.s);
  @override
  String base = '';
  @override
  Map<String, String> authHeaders = const {};
}

/// The Recon's heading, told from there.
class _Heading extends ReconHeading {
  double? _deg;
  @override
  double? get value => _deg;
  set value(double? v) {
    if (v == _deg) return;
    _deg = v;
    notifyListeners();
  }

  @override
  bool get follows => false; // (no board here)
}

/// What the app knows, as far as the map goes by it, in this isolate.
class AutoMirror {
  AutoMirror({SendPort? Function()? app}) : _app = app ?? (() => IsolateNameServer.lookupPortByName(autoPort));
  final SendPort? Function() _app;
  SendPort? _to;
  final _from = ReceivePort();

  final _clock = _Clock();
  final _s = _Settings();
  late final _m = Model();
  late final _dash = _Dash(_m, _s);
  final _heading = _Heading();
  Map<String, String> _names = const {};
  String _maps = '';

  /// The first of it is here: the map can be built.
  final ready = ValueNotifier(false);
  final says = ValueNotifier(const AutoSays([], []));

  late final hand = WdMapHand(onZoom: (_) => _stand());

  final _sets = <int, ChangeNotifier>{};
  int _n = 0;

  /// The map's own places to look put in, and the app told that it is here.
  void begin() {
    SteadyClock.I = _clock;
    App.I = App.beside(_m, _s, _dash);
    CarScreen.I.wear(true); // (its names and lines as a car's screen has them)
    ReconHeading.I = _heading;
    WdDevice.aliasOf = (mac) => _names[mac.toUpperCase()] ?? '';
    WdMapSet.beside = (run) {
      final s = WdMirrorSet(Wardrive.I, run: run, onDone: _done);
      return _wants(s, run, tracks: false);
    };
    WdTrackSet.beside = (run) {
      final s = WdMirrorTracks(Wardrive.I, run: run, onDone: _done);
      return _wants(s, run, tracks: true);
    };
    WdMapPrefs.I.addListener(_stand);
    _from.listen((l) => take((l as List).cast<Object>()));
    _call();
  }

  Timer? _again;
  void _call() {
    _to = _app();
    if (_to == null) {
      _again = Timer(const Duration(milliseconds: 50), _call); // (the app is still starting)
      return;
    }
    _to!.send(AutoUp(_from.sendPort));
  }

  void end() {
    _again?.cancel();
    _from.close();
  }

  void tell(Object o) => _to?.send(o);

  S _wants<S extends ChangeNotifier>(S s, String? run, {required bool tracks}) {
    _sets[++_n] = s;
    tell(AutoWants(_n, run, tracks: tracks));
    return s;
  }

  void _done(ChangeNotifier s) {
    _sets.removeWhere((id, o) {
      if (!identical(o, s)) return false;
      tell(AutoDone(id));
      return true;
    });
  }

  void _stand() {
    if (!ready.value) return;
    final p = WdMapPrefs.I;
    tell(AutoStands(lock: p.lock, drive: p.drive, all: p.allWd, zoom: hand.at));
  }

  /// News of the app's: all of it put in place first, then the map told.
  void take(List<Object> news) {
    var model = false, wd = false, prefs = false, set = false;
    WdMapAbout? about;
    for (final n in news) {
      switch (n) {
        case final AutoSet a:
          set = true;
          _set(a);
        case AutoMaps():
          set = true;
          SavedMaps.I = SavedMaps(home: () async => Directory(_maps));
        case final AutoPrefs a:
          final p = WdMapPrefs.I;
          prefs = true;
          p
            ..allWd = a.all
            ..track = a.track
            ..wifi = a.wifi
            ..ble = a.ble
            ..other = a.other
            ..open = a.open
            ..labels = a.labels
            ..dets = a.dets;
        case final AutoFlags a:
          model = wd = true;
          Watch.I
            ..rules = a.rules
            ..ver = a.ver;
          _s.wdGone = a.gone;
          wdGoneVer++;
          _m.targets
            ..clear()
            ..addEntries([
              for (final (mac, name, descr, type) in a.caught)
                MapEntry(
                  mac,
                  Target(mac)
                    ..name = name
                    ..descr = descr
                    ..type = type,
                ),
            ]);
        case final AutoDrones a:
          model = true;
          a.gone.forEach(_m.drones.remove);
          for (final r in a.raw) {
            final d = Drone(r);
            _m.drones[d.mac] = d;
          }
          _m.droneLinks
            ..clear()
            ..addAll(a.links);
        case final AutoNets a:
          final f = NetFinder.I..wasOn = a.on;
          a.gone.forEach(f.nets.remove);
          for (final n in a.nets) {
            f.nets[n.mac] = n;
          }
          f.found.value++;
          wd = true;
        case final WdNow a:
          wd = true;
          Wardrive.I.mirror(a);
        case final WdTrailed a:
          Wardrive.I.mirrorTrail(a);
        case final AutoDevices a:
          if (_sets[a.id] case final WdMirrorSet s?) s.take(a.gen, a.devices, whole: a.whole);
        case final AutoTracks a:
          if (_sets[a.id] case final WdMirrorTracks s?) s.take(a.tracks, live: a.live, whole: a.whole);
        case final AutoHeading a:
          _heading.value = a.deg;
        case final AutoSays a:
          says.value = a;
        case final WdMapAbout a:
          about = a;
        case final AutoKey a:
          _key(a.what);
      }
    }
    if (set) _s.told();
    if (model) _m.changed();
    if (prefs) WdMapPrefs.I.mirrored();
    if (wd) Wardrive.I.mirrored();
    if (about != null) hand.about.value = about;
    for (final n in news) {
      final s = switch (n) {
        AutoDevices(:final id) || AutoTracks(:final id) => _sets[id],
        _ => null,
      };
      if (s is WdMirrorSet) s.taken();
      if (s is WdMirrorTracks) s.taken();
    }
    if (!ready.value && _maps.isNotEmpty) {
      ready.value = true;
      _stand();
    }
  }

  void _set(AutoSet a) {
    final was = _s.tileLayer, online = _s.tilesOnline;
    _clock.ahead = a.clock;
    _m.clockOffset = a.server;
    _names = a.names;
    droneLiveS = a.droneStaleS.toDouble();
    C.me = Color(a.meColor);
    _s
      ..tileLayer = a.layer
      ..tilesOnline = a.online
      ..tilesFromDash = a.dash.isNotEmpty
      ..meIcon = a.meIcon
      ..meColor = a.meColor
      ..droneHues = a.droneHues
      ..droneStaleS = a.droneStaleS;
    _dash
      ..base = a.dash
      ..authHeaders = a.dashHeaders;
    TileCache.I
      ..beside(Directory(a.tiles))
      ..dashLayers = a.dashLayers;
    if (_maps != a.maps) {
      _maps = a.maps;
      SavedMaps.I = SavedMaps(home: () async => Directory(_maps));
    }
    if (a.theme != reconTheme.value) ready.value ? pickReconTheme(a.theme) : applyReconTheme(a.theme);
    if (ready.value && (was != a.layer || online != a.online)) hand.restyle();
  }

  void _key(String what) {
    switch (what) {
      case 'lock':
        hand.nextLock();
      case 'in':
        hand.zoom(1);
      case 'out':
        hand.zoom(-1);
      case 'runs':
        hand.nextRuns();
    }
    _stand();
  }
}

/// The car's screen: the map all over it, its middle where the car's own lists and keys leave it free.
class AutoMapApp extends StatefulWidget {
  const AutoMapApp(this.mirror, {super.key});
  final AutoMirror mirror;
  @override
  State<AutoMapApp> createState() => _AutoMapAppState();
}

class _AutoMapAppState extends State<AutoMapApp> {
  static const _car = MethodChannel('ouispy/automap');

  Rect? _free; // (the surface's own pixels)
  Size? _of;
  bool _dark = true;

  WdMapHand get _hand => widget.mirror.hand;

  @override
  void initState() {
    super.initState();
    _car.setMethodCallHandler(_told);
    unawaited(_car.invokeMethod<void>('ready').catchError((_) {}));
  }

  Future<void> _told(MethodCall c) async {
    final a = c.arguments;
    double at(int i) => ((a as List)[i] as num).toDouble();
    switch (c.method) {
      case 'area':
        final m = a as Map;
        Rect? rect(Object? l) => l is List && l.length == 4 ? Rect.fromLTRB(l[0] * 1.0, l[1] * 1.0, l[2] * 1.0, l[3] * 1.0) : null;
        setState(() {
          _of = Size(m['w'] * 1.0, m['h'] * 1.0);
          _free = rect(m['sure']) ?? rect(m['seen']);
        });
      case 'dark':
        setState(() => _dark = a == true);
      case 'scroll':
        _hand.drag(-Offset(at(0), at(1)) / _dpr);
      case 'fling':
        _hand.fling(Offset(at(0), at(1)) / _dpr);
      case 'scale':
        final f = Offset(at(0), at(1));
        _hand.pinch(at(2), f.dx < 0 || f.dy < 0 ? null : _onMap(f / _dpr));
      case 'click':
        final hit = _hand.under(_onMap(Offset(at(0), at(1)) / _dpr));
        if (hit != null) widget.mirror.tell(AutoTouched(hit.$1, hit.$2));
    }
  }

  double get _dpr => View.of(context).devicePixelRatio;
  Offset _corner = Offset.zero; // where the map's own begins on the screen
  Offset _onMap(Offset p) => p - _corner;

  @override
  Widget build(BuildContext context) => ValueListenableBuilder<int>(
    valueListenable: reconTheme,
    builder: (context, _, _) => MaterialApp(
      debugShowCheckedModeBanner: false,
      theme: buildTheme(),
      themeAnimationStyle: AnimationStyle.noAnimation,
      home: ValueListenableBuilder<bool>(
        valueListenable: widget.mirror.ready,
        builder: (context, ready, _) => Material(color: const Color(0xFF0A0D12), child: ready ? LayoutBuilder(builder: _screen) : null),
      ),
    ),
  );

  Widget _screen(BuildContext context, BoxConstraints box) {
    final all = Offset.zero & box.biggest, of = _of;
    var free = all;
    if (_free case final f? when of != null && of.width > 0 && of.height > 0) {
      final k = Size(all.width / of.width, all.height / of.height);
      free = Rect.fromLTRB(f.left * k.width, f.top * k.height, f.right * k.width, f.bottom * k.height).intersect(all);
      if (free.width < 40 || free.height < 40) free = all; // (nothing to go by)
    }
    return TweenAnimationBuilder<Rect?>(
      tween: RectTween(end: free),
      duration: const Duration(milliseconds: 260),
      curve: Curves.easeOut,
      builder: (context, r, _) {
        final f = r ?? free, c = f.center;
        final half = Offset(math.max(c.dx, all.width - c.dx), math.max(c.dy, all.height - c.dy));
        final map = Rect.fromCenter(center: c, width: half.dx * 2, height: half.dy * 2);
        _corner = map.topLeft;
        // (no name under the figures, and what a page is about not either)
        final tall = f.height > AutoLook.hud * 2.5;
        NameRoom.only = (tall ? Rect.fromLTRB(f.left, f.top, f.right, f.bottom - AutoLook.hud) : f).shift(-map.topLeft);
        _hand.room = tall ? Size(f.width, f.height - AutoLook.hud) : f.size;
        return Stack(
          fit: StackFit.expand,
          children: [
            Positioned.fromRect(
              rect: map,
              child: MediaQuery(
                data: MediaQuery.of(context).copyWith(padding: EdgeInsets.zero, textScaler: const TextScaler.linear(AutoLook.names)),
                child: RepaintBoundary(
                  child: WdCarMap(hand: _hand, dim: _dark ? AutoLook.night : 0, credit: false),
                ),
              ),
            ),
            Positioned.fromRect(
              rect: f,
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.stretch,
                children: [
                  Expanded(child: AutoHud(widget.mirror.says)),
                  const Align(alignment: Alignment.centerRight, child: MapCredit()),
                ],
              ),
            ),
          ],
        );
      },
    );
  }
}

/// How large things stand on a car's own screen, in the car's own measure (dp): read at arm's length.
abstract final class AutoLook {
  /// The map's names, over the phone's size: 24 at the least, as Google asks of a car's map.
  static const names = 2.2;

  /// How much of the map's light goes at night.
  static const night = 0.3;

  /// What the figures and the map's credit take of its foot.
  static const hud = 98.0;
  static const figure = 34.0, word = 17.0, lamp = 34.0;
}

/// The drive's figures and the lamps, on the map where nothing of the car's lies over them.
class AutoHud extends StatelessWidget {
  const AutoHud(this.says, {super.key});
  final ValueNotifier<AutoSays> says;

  static const _word = TextStyle(fontFamily: sans, fontSize: AutoLook.word, height: 1.1, fontWeight: FontWeight.w700, letterSpacing: 0.4, color: C.soft);
  static const _value = TextStyle(fontFamily: sans, fontSize: AutoLook.figure, height: 1.05, fontWeight: FontWeight.w800, color: C.text);

  @override
  Widget build(BuildContext context) => ValueListenableBuilder<AutoSays>(
    valueListenable: says,
    builder: (context, s, _) => Padding(
      padding: const EdgeInsets.all(10),
      child: Align(
        alignment: Alignment.bottomLeft,
        child: s.figures.isEmpty && s.lamps.isEmpty
            ? const SizedBox.shrink()
            : FittedBox(
                fit: BoxFit.scaleDown,
                alignment: Alignment.bottomLeft,
                child: Container(
                  padding: const EdgeInsets.fromLTRB(14, 8, 14, 8),
                  decoration: BoxDecoration(color: C.bg.withValues(alpha: 0.82), borderRadius: BorderRadius.circular(8)),
                  child: Row(
                    mainAxisSize: MainAxisSize.min,
                    children: [
                      for (final l in s.lamps) ...[
                        Column(
                          mainAxisSize: MainAxisSize.min,
                          children: [
                            Icon(l.icon, size: AutoLook.lamp, color: Color(l.color)),
                            const SizedBox(height: 2),
                            Text(l.word, style: _word.copyWith(color: Color(l.color))),
                          ],
                        ),
                        const SizedBox(width: 18),
                      ],
                      for (final (i, f) in s.figures.indexed) ...[
                        if (i > 0) const SizedBox(width: 18),
                        Column(
                          mainAxisSize: MainAxisSize.min,
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            Text(f.value, style: _value),
                            Text(f.word, style: _word.copyWith(color: f.color == null ? null : Color(f.color!))),
                          ],
                        ),
                      ],
                    ],
                  ),
                ),
              ),
      ),
    ),
  );
}
