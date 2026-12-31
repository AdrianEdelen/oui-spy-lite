// Two fingers on a list: spread them and its rows grow (fewer on screen), pinch them and the
// rows shrink (more on screen), a step at a time, as on the Recon. It listens to the raw
// pointers and joins no gesture contest, so a one-finger scroll or a tap stays the list's.
// A desktop: a trackpad's pinch does the same, and so do the keys a browser zooms with (⌘= ⌘-
// ⌘0 on the Mac, Ctrl elsewhere) while the list is on view.
import 'package:flutter/gestures.dart' show PointerPanZoomEndEvent, PointerPanZoomStartEvent, PointerPanZoomUpdateEvent;
import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/desk.dart' show deskBuild, deskModifierHeld;

/// A row's look at each step: 0 compact (more rows), 1 as it was, 2 large (fewer rows). Its
/// text wraps at every step, never cut short.
class RowZoom {
  const RowZoom._(this.text, this.padV, this.icon);
  final double text, padV, icon;
  static const steps = [
    RowZoom._(0.88, 4, 28),
    RowZoom._(1.0, 11, 36),
    RowZoom._(1.25, 15, 48),
  ];
  static RowZoom of(int level) => steps[level.clamp(0, steps.length - 1)];

  /// The row's text at this step, on top of the reader's own text size.
  Widget scaleText(BuildContext context, Widget child) {
    final mq = MediaQuery.of(context);
    final base = mq.textScaler.scale(14) / 14;
    return MediaQuery(
      data: mq.copyWith(textScaler: TextScaler.linear(base * text)),
      child: child,
    );
  }
}

class PinchZoom extends StatefulWidget {
  const PinchZoom({
    super.key,
    required this.level,
    required this.onChanged,
    required this.child,
    this.levels = 3,
  });

  /// The step now (0 .. levels - 1).
  final int level;
  final int levels;
  final ValueChanged<int> onChanged;
  final Widget child;

  @override
  State<PinchZoom> createState() => _PinchZoomState();
}

class _PinchZoomState extends State<PinchZoom> {
  /// A step takes the fingers this much further apart (or closer) than at the last step.
  static const _step = 1.3;
  final _pts = <int, Offset>{};
  double? _base;
  int? _level;

  double _span() {
    final p = _pts.values.toList();
    return (p[0] - p[1]).distance;
  }

  void _rebase() => _base = _pts.length == 2 ? _span() : null;

  void _move(PointerMoveEvent e) {
    if (!_pts.containsKey(e.pointer)) return;
    _pts[e.pointer] = e.position;
    final b = _base;
    if (b == null || b <= 0 || _pts.length != 2) return;
    final s = _span();
    var lv = _level ?? widget.level;
    if (s > b * _step && lv < widget.levels - 1) {
      lv++;
    } else if (s < b / _step && lv > 0) {
      lv--;
    } else {
      return;
    }
    _level = lv;
    _base = s; // the next step counts from here
    HapticFeedback.selectionClick();
    widget.onChanged(lv);
  }

  void _lift(PointerEvent e) {
    _pts.remove(e.pointer);
    _rebase();
    if (_pts.isEmpty) _level = null;
  }

  // ---- a desktop

  /// The trackpad's pinch so far, at the last step.
  double _padAt = 1;

  void _padStart(PointerPanZoomStartEvent e) {
    _padAt = 1;
    _level = widget.level;
  }

  void _padUpdate(PointerPanZoomUpdateEvent e) {
    var lv = _level ?? widget.level;
    if (e.scale > _padAt * _step && lv < widget.levels - 1) {
      lv++;
    } else if (e.scale < _padAt / _step && lv > 0) {
      lv--;
    } else {
      return;
    }
    _padAt = e.scale;
    _level = lv;
    widget.onChanged(lv);
  }

  void _padEnd(PointerPanZoomEndEvent e) => _level = null;

  @override
  void initState() {
    super.initState();
    if (deskBuild) HardwareKeyboard.instance.addHandler(_key);
  }

  @override
  void dispose() {
    if (deskBuild) HardwareKeyboard.instance.removeHandler(_key);
    super.dispose();
  }

  /// ⌘= larger rows, ⌘- smaller, ⌘0 as they were (Ctrl on Linux), while the list is on view
  /// (a tab out of sight has its tickers off) and nothing is over it.
  bool _key(KeyEvent e) {
    if (e is! KeyDownEvent || !mounted || !deskModifierHeld() || HardwareKeyboard.instance.isAltPressed) return false;
    if (!TickerMode.valuesOf(context).enabled || !(ModalRoute.of(context)?.isCurrent ?? true)) return false;
    final k = e.logicalKey;
    final lv = k == LogicalKeyboardKey.equal || k == LogicalKeyboardKey.add || k == LogicalKeyboardKey.numpadAdd
        ? widget.level + 1
        : k == LogicalKeyboardKey.minus || k == LogicalKeyboardKey.numpadSubtract
        ? widget.level - 1
        : k == LogicalKeyboardKey.digit0 || k == LogicalKeyboardKey.numpad0
        ? 1
        : null;
    if (lv == null) return false;
    if (lv >= 0 && lv < widget.levels && lv != widget.level) widget.onChanged(lv);
    return true;
  }

  @override
  Widget build(BuildContext context) => Listener(
    onPointerDown: (e) {
      _pts[e.pointer] = e.position;
      _level ??= widget.level;
      _rebase();
    },
    onPointerMove: _move,
    onPointerUp: _lift,
    onPointerCancel: _lift,
    onPointerPanZoomStart: _padStart,
    onPointerPanZoomUpdate: _padUpdate,
    onPointerPanZoomEnd: _padEnd,
    child: widget.child,
  );
}
