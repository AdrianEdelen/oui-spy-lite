// The car's touches as the app's own, where the whole app stands on the car's screen (AutoWhole.kt). Google's host gives no
// fingers but what they did: a tap and where, so far dragged, so far pinched. Here they are made fingers again.
import 'dart:async';
import 'dart:math' as math;

import 'package:flutter/gestures.dart';
import 'package:flutter/rendering.dart';
import 'package:flutter/widgets.dart';

class AutoFinger {
  AutoFinger._();
  static final I = AutoFinger._();

  /// No word of a drag or a pinch for so long: the finger is off the screen.
  static const _still = Duration(milliseconds: 140);

  final _ran = Stopwatch()..start();
  int _n = 900; // (the numbers of the screen's own start at 0)

  double get _dpr => WidgetsBinding.instance.platformDispatcher.implicitView?.devicePixelRatio ?? 1;

  /// What of the screen is the app's: another one may share it.
  Rect get _room {
    final v = WidgetsBinding.instance.platformDispatcher.implicitView;
    return v == null ? Rect.zero : EdgeInsets.fromViewPadding(v.padding, v.devicePixelRatio).deflateRect(Offset.zero & (v.physicalSize / v.devicePixelRatio));
  }

  void _do(PointerEvent e) => GestureBinding.instance.handlePointerEvent(e);

  /// [v] in the car's dots.
  void take(String what, List<double> v) {
    switch (what) {
      case 'click':
        _up();
        final at = Offset(v[0], v[1]) / _dpr;
        holds.value ? _hold(at) : _tap(at);
        _tapped = at;
      case 'scroll':
        _pinchUp();
        _drag(-Offset(v[0], v[1]) / _dpr);
      case 'fling':
        _fling(Offset(v[0], v[1]) / _dpr);
      case 'scale':
        final at = v[0] < 0 || v[1] < 0 ? null : Offset(v[0], v[1]) / _dpr;
        if (_two == null && v[2] >= 1.8) {
          _up();
          return _leap(v[2], at); // (a double tap is said as one)
        }
        if (_two == null) _up();
        _pinch(v[2], at);
    }
  }

  void _tap(Offset p) {
    final n = ++_n, t = _ran.elapsed;
    _do(PointerDownEvent(pointer: n, position: p, timeStamp: t));
    _do(PointerUpEvent(pointer: n, position: p, timeStamp: t + const Duration(milliseconds: 60)));
  }

  /// The next tap is a finger held down: the car has no word for one, so a key beside the page says it (car_view).
  final holds = ValueNotifier<bool>(false);
  final _presses = <int, Timer>{};

  /// A held tap is down now, or lifting: HOLD pressed again that way ends it rather than asking for another.
  bool get pressing => _presses.isNotEmpty;

  void _hold(Offset p) {
    final n = ++_n, t = _ran.elapsed;
    _do(PointerDownEvent(pointer: n, position: p, timeStamp: t));
    _presses[n] = Timer(kLongPressTimeout + const Duration(milliseconds: 120), () {
      _do(PointerUpEvent(pointer: n, position: p, timeStamp: _ran.elapsed));
      _presses.remove(n); // (after the finger is up: what it lifts on still sees a held one, [pressing])
    });
    holds.value = false;
  }

  /// The phone and car share one engine. End outstanding gestures without
  /// completing a tap on the display taking over, even during a long press.
  void reset() {
    _off?.cancel();
    _offTwo?.cancel();
    _zoom?.cancel();
    _off = _offTwo = _zoom = null;
    for (final timer in _presses.values) {
      timer.cancel();
    }
    final pointers = [
      ?_held,
      if (_two case final pair?) ...[pair.$1, pair.$2],
      ..._presses.keys,
    ];
    _presses.clear();
    _two = null;
    _held = null;
    _at = Offset.zero;
    _tapped = null;
    holds.value = false;
    for (final n in pointers) {
      _do(PointerCancelEvent(pointer: n, timeStamp: _ran.elapsed));
    }
  }

  // ---------------------------------------------------------------- a drag

  int? _held;
  Offset _at = Offset.zero;
  Duration _when = Duration.zero;
  Timer? _off;

  void _drag(Offset by) {
    final n = _held ?? (_held = ++_n), t = _ran.elapsed;
    if (_at == Offset.zero) {
      _at = _start(by);
      _do(PointerDownEvent(pointer: n, position: _at, timeStamp: t));
      // (as far as a finger must go before it counts as a drag: what the car tells is past that)
      if (by.distance > 0) _move(n, by / by.distance * (kTouchSlop + 1), t);
    }
    _move(n, by, t);
    _when = t;
    _off?.cancel();
    _off = Timer(_still, _up);
  }

  void _move(int n, Offset by, Duration t) {
    _at += by;
    _do(PointerMoveEvent(pointer: n, position: _at, delta: by, timeStamp: t));
  }

  /// The middle of the screen, where the map or the page is: the car does not say where a drag began.
  Offset get _from => _room.center;

  Offset? _tapped;

  /// Where a drag going [by] is taken to have begun: in the list that was last tapped in, else the middle's, else, with
  /// that at its end, another one beside it. Where no list stands in the middle (a map), there.
  Offset _start(Offset by) {
    final s = _room, mid = _from, last = _tapped;
    if (last != null && (_list(last, by) ?? false)) return last;
    if (_list(mid, by) != false) return mid;
    for (final x in const [0.3, 0.75, 0.2]) {
      final p = s.topLeft + Offset(s.width * x, s.height * 0.6);
      if (_list(p, by) ?? false) return p;
    }
    return mid;
  }

  /// Whether a list at [p], of some size, has more to show for a finger going [by]; null where none is.
  bool? _list(Offset p, Offset by) {
    final view = WidgetsBinding.instance.platformDispatcher.implicitView;
    if (view == null) return null;
    final hit = HitTestResult(), up = by.dy.abs() >= by.dx.abs();
    WidgetsBinding.instance.hitTestInView(hit, p, view.viewId);
    bool? any;
    for (final e in hit.path) {
      final v = e.target;
      if (v is! RenderViewportBase || v.size.height < 160) continue;
      final o = v.offset;
      if (o is! ScrollPosition || !o.hasContentDimensions) continue;
      any ??= false;
      if ((axisDirectionToAxis(v.axisDirection) == Axis.vertical) != up) continue;
      final far = (up ? by.dy : by.dx) * (axisDirectionIsReversed(v.axisDirection) ? -1 : 1);
      if (far < 0 ? o.pixels < o.maxScrollExtent - 1 : o.pixels > o.minScrollExtent + 1) return true;
    }
    return any;
  }

  void _fling(Offset v) {
    final n = _held;
    if (n == null) return;
    // the last of it at the speed the car measured
    final most = math.min(v.distance, 6000.0), by = v.distance == 0 ? Offset.zero : v / v.distance * most;
    // (well after the rest of it, which would count in with how fast it went)
    var t = _when + const Duration(milliseconds: 120);
    _do(PointerMoveEvent(pointer: n, position: _at, timeStamp: t));
    for (var i = 0; i < 4; i++) {
      t += const Duration(milliseconds: 8);
      _move(n, by * 0.008, t);
    }
    _when = t;
    _up();
  }

  void _up() {
    _pinchUp();
    _off?.cancel();
    _off = null;
    final n = _held;
    if (n == null) return;
    final t = _ran.elapsed;
    _do(PointerUpEvent(pointer: n, position: _at, timeStamp: t - _when > _still ? t : _when));
    _held = null;
    _at = Offset.zero;
  }

  // ---------------------------------------------------------------- a pinch: two fingers round its middle

  (int, int)? _two;
  Offset _mid = Offset.zero;
  Offset _way = const Offset(1, 0); // from the middle to the second finger
  double _apart = 0;
  Timer? _offTwo, _zoom;

  /// The drive's map ([MetaData]): two fingers on that page are its, whatever lies over it where they are.
  static const map = #carMap;

  /// Where two fingers round [mid] stand, which way and how far apart: both on what is there to be made larger. One of
  /// them on a key or a window beside a map would leave the map out.
  (Offset, Offset, double) _stood(Offset mid) {
    final view = WidgetsBinding.instance.platformDispatcher.implicitView;
    if (view == null) return (mid, const Offset(1, 0), 90);
    List<HitTestTarget> at(Offset p) {
      final hit = HitTestResult();
      WidgetsBinding.instance.hitTestInView(hit, p, view.viewId);
      return [for (final e in hit.path) e.target];
    }

    bool theMap(HitTestTarget t) => t is RenderMetaData && t.metaData == map;
    var on = mid, here = at(mid);
    for (var x = mid.dx - 40; x > 0 && !here.any(theMap); x -= 40) {
      final there = at(Offset(x, mid.dy));
      if (there.any(theMap)) (on, here) = (Offset(x, mid.dy), there);
    }
    // (else the nearest that is large enough for two fingers: a mark on a map is not it)
    final what = here.where(theMap).firstOrNull ?? here.whereType<RenderPointerListener>().where((l) => l.hasSize && l.size.shortestSide >= 160).firstOrNull;
    if (what == null) return (mid, const Offset(1, 0), 90);
    for (final far in const [90.0, 60.0, 40.0]) {
      for (final way in const [Offset(1, 0), Offset(0, 1)]) {
        if (at(on + way * far).contains(what) && at(on - way * far).contains(what)) return (on, way, far);
      }
    }
    return (on, const Offset(1, 0), 40);
  }

  void _pinch(double by, Offset? mid) {
    final t = _ran.elapsed;
    if (_two == null) {
      _two = (++_n, ++_n);
      final (at, way, far) = _stood(mid ?? _from);
      _mid = at;
      _way = way;
      _apart = far;
      for (final (n, s) in [(_two!.$1, -1), (_two!.$2, 1)]) {
        _do(PointerDownEvent(pointer: n, position: _mid + _way * (s * _apart), timeStamp: t));
      }
    }
    final to = (_apart * by).clamp(2.0, 4800.0), d = to - _apart;
    _apart = to;
    for (final (n, s) in [(_two!.$1, -1), (_two!.$2, 1)]) {
      _do(PointerMoveEvent(pointer: n, position: _mid + _way * (s * _apart), delta: _way * (s * d), timeStamp: t));
    }
    _offTwo?.cancel();
    _offTwo = Timer(_still, _pinchUp);
  }

  /// All of it in a fifth of a second.
  void _leap(double by, Offset? mid) {
    const n = 12;
    final k = math.pow(by, 1 / n).toDouble();
    _pinch(k, mid);
    _zoom = Timer.periodic(const Duration(milliseconds: 16), (t) {
      if (t.tick >= n || _two == null) return t.cancel();
      _pinch(k, mid);
    });
  }

  void _pinchUp() {
    _zoom?.cancel();
    _zoom = null;
    _offTwo?.cancel();
    _offTwo = null;
    final two = _two;
    if (two == null) return;
    _two = null;
    final t = _ran.elapsed;
    for (final (n, s) in [(two.$1, -1), (two.$2, 1)]) {
      _do(PointerUpEvent(pointer: n, position: _mid + _way * (s * _apart), timeStamp: t));
    }
  }
}
