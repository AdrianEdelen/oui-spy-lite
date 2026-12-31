// The app on a car's own screen through Android Auto (AutoService.kt), the phone in a pocket. Google's host draws the lists
// and the keys in the car's own style, from what is said here (auto_pages.dart); the app's map stands behind them
// (auto_map.dart), fed by [AutoFeed]. The link to the Recon, the recording and all the rest go on in the app as ever:
// this is one more screen of it.
import 'dart:async';
import 'dart:isolate';
import 'dart:ui' show IsolateNameServer;

import 'package:flutter/services.dart';
import 'package:latlong2/latlong.dart' show LatLng;

import '../data/alerts.dart' show alertHead;
import '../data/car_drive.dart';
import '../data/car_screen.dart';
import '../data/model.dart';
import '../data/wardrive.dart';
import '../main.dart';
import '../theme.dart';
import '../views/car_view.dart' show CarDet, carFigures, carLamps, carLampsBy;
import '../views/wd_flag.dart' show WdMapPrefs;
import '../views/wd_map_about.dart';
import 'auto_feed.dart';
import 'auto_finger.dart';
import 'auto_keyboard.dart';
import 'auto_map.dart' show autoMap;
import 'auto_pages.dart';
import 'auto_wire.dart';

/// The car, and what it lets an app show at a time.
class AutoCar {
  AutoCar.of(Map<Object?, Object?> a)
    : list = (a['list'] as num?)?.toInt() ?? 6,
      grid = (a['grid'] as num?)?.toInt() ?? 6,
      pane = (a['pane'] as num?)?.toInt() ?? 4,
      fresh = a['fresh'] == true;

  /// The rows of a list, the keys of a grid, the lines of a page about one thing.
  final int list, grid, pane;

  /// A list may change as it likes. Else a row whose name changes counts as one step further, and at the fifth
  /// the car ends the app: there a list keeps its rows' names while it is on view ([AutoPage.says]).
  final bool fresh;
}

class AutoDesk {
  AutoDesk({MethodChannel? ch}) : _ch = ch ?? const MethodChannel('ouispy/auto');
  static AutoDesk I = AutoDesk();
  final MethodChannel _ch;

  /// Where the map's engine starts: named here so that it is built in (AutoMap.kt calls it by its name).
  static const mapStart = autoMap;

  /// The car whose screen the app is on; null: none.
  AutoCar? car;

  /// The driver sees it now (not another app of the car's); the car wants the map dark; a finger moves the map.
  bool shown = false, dark = true, pan = false;

  /// START, PAUSE, STOP, as on the app's own car layout.
  late final drive = DriveKeys()..addListener(draw);

  /// How the map stands, as it last said.
  AutoStands stands = const AutoStands(lock: true, drive: true, all: false, zoom: 16);

  /// The pages one over the other, the drive at the bottom.
  final List<AutoPage> pages = [DrivePage()];
  int _backs = 0;

  final _port = ReceivePort();
  AutoFeed? _feed;
  SendPort? _map;

  void start() {
    _ch.setMethodCallHandler(_told);
    _port.listen(_fromMap);
    IsolateNameServer.removePortNameMapping(autoPort);
    IsolateNameServer.registerPortWithName(_port.sendPort, autoPort);
    unawaited(_ch.invokeMethod<void>('ready').catchError((_) {}));
  }

  /// (a test's)
  void dispose() {
    _over();
    _ch.setMethodCallHandler(null);
    _port.close();
  }

  Future<void> _told(MethodCall c) async {
    final a = c.arguments;
    switch (c.method) {
      case 'here':
        _here(a as Map);
      case 'gone':
        _over();
      case 'whole':
        if (a != true || !CarScreen.I.cast) AutoFinger.I.reset();
        CarScreen.I.casts(a == true);
        a == true ? AutoKeyboard.put() : AutoKeyboard.take();
      case 'corner':
        CarScreen.I.key(left: (a as Map)['left'] == true, dots: a['dots'] as double);
      case 'leave':
        if (CarScreen.I.cast) AutoKeyboard.back();
      case 'finger':
        if (CarScreen.I.cast) AutoFinger.I.take('${(a as Map)['what']}', (a['at'] as List).cast<double>());
      case 'back':
        _backs = a['backs'] as int;
        final at = pages.indexWhere((p) => p.id == a['id']);
        if (at > 0) pages.removeRange(at, pages.length);
        draw(now: true);
      case 'tap':
        _pressed = clockNow();
        pages.where((p) => p.id == a['page']).lastOrNull?.tap(this, '${a['id']}', a['on'] as bool?);
        draw(now: true);
      case 'pan':
        pan = a == true;
        draw(now: true);
      case 'allowed':
        if (pages.any((p) => p is AllowPage)) home();
      case 'dark':
        dark = a == true;
      case 'shown':
        _show(a == true);
      case 'asked':
        _asked('$a');
    }
  }

  // ---------------------------------------------------------------- the car comes and goes

  Timer? _tick;
  List<StreamSubscription<Object?>> _heard = const [];

  void _here(Map<Object?, Object?> a) {
    if (car != null) _over();
    car = AutoCar.of(a);
    _last = null; // (a new screen: nothing stands there yet)
    _backs = (a['backs'] as num?)?.toInt() ?? 0;
    dark = a['dark'] != false;
    pages.removeRange(1, pages.length);
    _whole = a['whole'] == true;
    _tick = Timer.periodic(const Duration(seconds: 1), (_) => draw());
    _asks = !_whole && '${a['lack'] ?? ''}'.isNotEmpty;
    if (_asks) pages.add(AllowPage('${a['lack']}'));
    _heard = [
      m.allAlerts.listen((_) => draw(now: true)),
      m.alertStream.listen((a) => _alert(_News(alertHead(a), CarDet.title(a.det), 'det:${a.det.mac}', detMark(a.det, fresh: true)))),
      m.meshEvents.listen((e) {
        if (e.kind != MeshEventKind.drone || m.muted.contains(e.id)) return;
        // (video on a drone's channel has no drone's page)
        _alert(_News(e.title, e.body, m.droneOf(e.id) == null ? '' : 'drone:${e.id}', art(droneArt, C.hot)));
      }),
      m.toasts.listen(_word),
      m.actionToasts.listen((t) => _word(t.$1)),
    ];
    Wardrive.I.addListener(_ran);
    WdMapPrefs.I.addListener(draw);
    carLampsBy.addListener(draw);
    _show(a['shown'] == true);
    draw(now: true);
  }

  void _over() {
    if (car == null) return;
    _show(false);
    _watch();
    car = null;
    _tick?.cancel();
    _soon?.cancel();
    _soon = null;
    for (final h in _heard) {
      unawaited(h.cancel());
    }
    _heard = const [];
    _gather?.cancel();
    _gather = null;
    _waiting.clear();
    _held.clear();
    pan = false;
    Wardrive.I.removeListener(_ran);
    WdMapPrefs.I.removeListener(draw);
    carLampsBy.removeListener(draw);
    _feed?.end();
    _feed = null;
    _map = null;
  }

  /// In the driver's view or not: what only the screen needs (the map's news, your place followed live) goes on no longer
  /// than it is.
  void _show(bool v) {
    if (v == shown) return;
    shown = v;
    unawaited(Wardrive.I.watchGps(v, ask: false));
    unawaited(_feed?.show(v));
    if (v) {
      unawaited(_ch.invokeMethod<void>('unnote').catchError((_) {}));
      draw(now: true);
    }
  }

  /// A drive began, stopped or was paused: its keys at once.
  (bool, bool) _run = (false, false);
  void _ran() {
    final now = (Wardrive.I.running, Wardrive.I.paused);
    if (now == _run) return draw();
    _run = now;
    draw(now: true);
  }

  // ---------------------------------------------------------------- the map

  void _fromMap(Object? a) {
    switch (a) {
      case AutoUp():
        _feed?.end();
        _map = a.to;
        _feed = AutoFeed((l) => _map?.send(l), says: says);
        _feed!.about = about;
        unawaited(_feed!.show(shown));
      case AutoWants():
        _feed?.wants(a);
      case AutoDone():
        _feed?.done(a.id);
      case AutoStands():
        stands = a;
        // SESSION or ALL switched there: the phone's is the same switch
        if (WdMapPrefs.I.allWd != a.all) WdMapPrefs.I.set((p) => p.allWd = a.all);
        draw(now: true);
      case AutoTouched():
        touched(a.what, a.id);
    }
  }

  /// A key for the map: 'lock', 'in', 'out', 'runs'.
  void key(String what) {
    if (what == 'lock' && pan) {
      pan = false; // (back to you)
      if (!stands.lock) _map?.send(<Object>[const AutoKey('lock')]);
      return;
    }
    _map?.send(<Object>[AutoKey(what)]);
  }

  /// What the map is about: the page on view's to say; let go of you while it is moved about by hand.
  WdMapAbout get about {
    final a = pages.last.about(this);
    return pan ? WdMapAbout(free: true, at: a.at, name: a.name, color: a.color, run: a.run, hunt: a.hunt) : a;
  }

  /// A finger on something of the map's: its page.
  void touched(String what, String id) {
    final p = pageOf(what, id);
    if (p != null) open(p);
  }

  /// The figures and lamps that stand on the map.
  AutoSays says() => AutoSays(
    [for (final (v, word, c) in carFigures(clockNow(), last: drive.last)) (value: v, word: word, color: c?.toARGB32())],
    [for (final (icon, word, c) in carLamps()) (icon: icon, word: word, color: c.toARGB32())],
  );

  // ---------------------------------------------------------------- the pages

  /// How far a car lets an app come ([AutoCar.fresh]): five steps, the fifth a page about one thing. One more takes the
  /// last one's place.
  static const deep = 5;
  int get _steps => (_asks ? 1 : 0) + pages.length + _more.where(pages.contains).length;

  void open(AutoPage p) {
    if (car == null) return;
    final at = pages.indexWhere((x) => x.id == p.id);
    if (at > 0) pages.removeRange(at, pages.length);
    final most = p.says(this)['kind'] == 'pane' ? deep : deep - 1;
    while (pages.length > 1 && _steps >= most) {
      pages.removeLast();
    }
    pages.add(p);
    draw(now: true);
  }

  /// [p] in place of the page on top.
  void swap(AutoPage p) {
    if (pages.length > 1) pages.removeLast();
    open(p);
  }

  /// The car's own navigation taken to [p].
  void go(LatLng p) => unawaited(
    _ch.invokeMethod<bool>('go', {'lat': p.latitude, 'lon': p.longitude}).then((ok) {
      if (ok != true) toast('No navigation app took it');
    }, onError: (_) {}),
  );

  /// What is missing asked for on the phone.
  void ask() => unawaited(_ch.invokeMethod<void>('ask').catchError((_) {}));

  // ---------------------------------------------------------------- what happens meanwhile

  /// What the app says of a key just pressed here, said here too.
  double _pressed = 0;
  void _word(String t) {
    if (shown && clockNow() - _pressed < 4) toast(t);
  }

  static const _gatherFor = Duration(seconds: 8);
  Timer? _gather;
  final _waiting = <_News>[];

  /// Something caught. The drive's page has it in its list; any other page a short word; another app of the car's on view, an
  /// alert over it: the first at once, those of the next seconds together.
  void _alert(_News n) {
    if (car == null || m.muteAll) return;
    if (shown) {
      if (pages.length > 1) toast('${n.head}: ${n.what}');
      return;
    }
    if (!App.I.s.notify) return;
    if (_gather != null) return _waiting.add(n);
    _note(n.head, n.what, n.page, n.icon);
    _gather = Timer(_gatherFor, _gathered);
  }

  void _gathered() {
    _gather = null;
    if (_waiting.isEmpty || shown) return _waiting.clear();
    final l = [..._waiting];
    _waiting.clear();
    final pages = {for (final n in l) n.page};
    pages.length == 1 ? _note(l.last.head, l.last.what, l.last.page, l.last.icon) : _note('${pages.length} MORE CAUGHT', l.last.what, 'alerts', l.last.icon);
    _gather = Timer(_gatherFor, _gathered);
  }

  void _note(String title, String text, String page, Says icon) =>
      unawaited(_ch.invokeMethod<void>('note', {'title': title, 'text': text, 'page': page, 'icon': icon}).catchError((_) {}));

  void back() {
    if (pages.length > 1) pages.removeLast();
    draw(now: true);
  }

  /// The drive alone.
  void home() {
    pages.removeRange(1, pages.length);
    draw(now: true);
  }

  /// The whole app stands on the car's screen, not its map behind the car's lists (AutoWhole.kt).
  bool _whole = false;

  void _asked(String page) {
    if (_whole) return; // (the app itself is there)
    final (what, id) = switch (page.indexOf(':')) {
      -1 => (page, ''),
      final i => (page.substring(0, i), page.substring(i + 1)),
    };
    home();
    touched(what, id);
  }

  Timer? _soon;
  List<Object?>? _last;

  /// What the pages say may have changed: told to the car, once a second at the most; what a person did or was caught, at once.
  void draw({bool now = false}) {
    if (car == null || _whole) return;
    if (now) {
      _soon?.cancel();
      _soon = Timer(Duration.zero, _tell);
    } else {
      _soon ??= Timer(const Duration(milliseconds: 900), _tell);
    }
  }

  void _tell() {
    _soon = null;
    _watch();
    if (car == null || !shown) return;
    _held.removeWhere((p, _) => !pages.contains(p));
    final l = [for (final p in pages) _steady(p, p.says(this))..['id'] = p.id];
    _feed?.about = about;
    if (_same(l, _last) && _told_ == _backs) return;
    _last = l;
    _told_ = _backs;
    unawaited(_ch.invokeMethod<void>('show', {'backs': _backs, 'pages': l}).catchError((_) {}));
  }

  int _told_ = -1;

  /// The page in the driver's view told so, and one that is no more.
  AutoPage? _seen;
  void _watch() {
    final now = car != null && shown ? pages.last : null;
    if (identical(now, _seen)) return;
    _seen?.unseen(this);
    _seen = now;
    now?.seen(this);
  }

  /// The pages that were empty when they came and then were not: a step each.
  final _more = <AutoPage>{};
  bool _asks = false; // (what the phone has to allow came first: a step too)

  /// Whether [p] may take one more step: the fifth is kept for a page about one thing.
  bool _room(AutoPage p) {
    _more.removeWhere((x) => !pages.contains(x));
    return (_asks ? 1 : 0) + pages.indexOf(p) + 1 + _more.length < 4;
  }

  /// A page's title, and the names, number and order of its rows, stay as they came for as long as it is open: another
  /// counts as a step further, and at the fifth the car ends the app. Only lists may change, in a car that says so.
  final _held = <AutoPage, (String, List<Says>)>{};
  Says _steady(AutoPage p, Says s) {
    if (s['kind'] == 'message' || s['kind'] == 'list' && car!.fresh) return s;
    final rows = (s['items'] as List).cast<Says>(), was = _held[p], title = '${s['title']}';
    if (was == null || was.$2.isEmpty && _room(p)) {
      if (was != null && rows.isNotEmpty) _more.add(p);
      _held[p] = (was?.$1 ?? title, rows);
      return s..['title'] = _held[p]!.$1;
    }
    var same = rows.length == was.$2.length;
    for (var i = 0; same && i < rows.length; i++) {
      same = rows[i]['title'] == was.$2[i]['title'];
    }
    final out = same
        ? rows
        : [
            for (final o in was.$2)
              {...rows.where((r) => r['id'] == o['id']).firstOrNull ?? o, 'title': o['title']},
          ];
    _held[p] = (was.$1, out);
    return s
      ..['title'] = was.$1
      ..['items'] = out;
  }

  static bool _same(Object? a, Object? b) => switch ((a, b)) {
    (final List<Object?> x, final List<Object?> y) => x.length == y.length && Iterable.generate(x.length).every((i) => _same(x[i], y[i])),
    (final Map<Object?, Object?> x, final Map<Object?, Object?> y) => x.length == y.length && x.entries.every((e) => _same(e.value, y[e.key])),
    _ => a == b,
  };

  /// A short word over the car's screen.
  void toast(String t) => unawaited(_ch.invokeMethod<void>('toast', t).catchError((_) {}));

  Model get m => App.I.m;
}

/// Something caught, as a car's alert says it.
class _News {
  const _News(this.head, this.what, this.page, this.icon);
  final String head, what, page;
  final Says icon;
}
