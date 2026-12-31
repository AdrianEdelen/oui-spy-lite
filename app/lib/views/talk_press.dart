import 'dart:async';

import 'package:flutter/gestures.dart' show kPrimaryButton;
import 'package:flutter/material.dart';

import '../data/car_screen.dart';
import '../data/talk.dart';
import 'shown.dart' show pageShown;

/// Physical screens supply down and up. The projected display reports a
/// completed click, so a second click must end the same press.
class TalkPress extends StatefulWidget {
  const TalkPress({super.key, required this.child, this.conversation, this.disabledReason});
  final Widget child;
  final String? conversation;
  final String? disabledReason;
  static const limit = Duration(seconds: 30);

  @override
  State<TalkPress> createState() => _TalkPressState();
}

class _TalkPressState extends State<TalkPress> {
  final _talk = Talk.I;
  Timer? _cutoff;
  int? _pointer;

  // A release queued during disposal can run after the widget is unmounted.
  String? _conversation;
  bool get _mine => _talk.pressed && _talk.pressConv == _conversation;

  void _start({int? pointer}) {
    if (_talk.pressed) return;
    if (widget.disabledReason case final why?) {
      _talk.say(why, conv: widget.conversation);
      return;
    }
    if (!_talk.canPress) return;
    if (pointer == null) {
      if (!CarScreen.I.cast) return;
      if (_talk.state == 'busy' || _talk.silent) return;
      _cutoff = Timer(TalkPress.limit, _stop);
      CarScreen.I.addListener(_check);
    }
    _pointer = pointer;
    _conversation = widget.conversation;
    _talk.addListener(_check);
    unawaited(_talk.press(true, conv: _conversation));
  }

  void _check() {
    if (!_mine) return _stop();
    if (_cutoff == null) return;
    final unavailable = !_talk.canPress || _talk.silent || _talk.refused || _talk.state == 'busy';
    if (!CarScreen.I.cast || unavailable || _talk.note.isNotEmpty) _stop();
  }

  void _stop() {
    if (_cutoff == null && _pointer == null) return;
    _pointer = null;
    _cutoff?.cancel();
    _cutoff = null;
    CarScreen.I.removeListener(_check);
    _talk.removeListener(_check);
    if (_mine) unawaited(_talk.press(false));
  }

  @override
  void didChangeDependencies() {
    super.didChangeDependencies();
    final visible = pageShown(context) && ModalRoute.isCurrentOf(context) != false;
    if (!visible && _cutoff != null) scheduleMicrotask(_stop);
  }

  @override
  void dispose() {
    // The button can go away even while another TALK view owns a lease.
    if (_cutoff != null || _pointer != null) scheduleMicrotask(_stop);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    if (CarScreen.I.cast) {
      return Semantics(
        button: true,
        label: _cutoff != null ? 'Tap to stop' : 'Tap to talk',
        child: GestureDetector(
          behavior: HitTestBehavior.opaque,
          onTap: () => _cutoff == null ? _start() : _stop(),
          child: widget.child,
        ),
      );
    }
    return Listener(
      behavior: HitTestBehavior.opaque,
      onPointerDown: (event) {
        if (event.buttons & kPrimaryButton != 0 && _pointer == null) _start(pointer: event.pointer);
      },
      onPointerUp: (event) {
        if (_pointer == event.pointer) _stop();
      },
      onPointerCancel: (event) {
        if (_pointer == event.pointer) _stop();
      },
      child: widget.child,
    );
  }
}
