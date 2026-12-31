// The sound key from the phone (Board > Mesh > Fleet key): the board on this phone gives its fleet
// key to the Recon held next to it, or a Recon takes one from the board held next to it, by sound
// and radio (firmware skey_link.cpp; data/sound_key.dart). A sheet that follows the board's SKEY
// lines: the steps as a strip, what it is doing in a word or two, the key's fingerprint large (the
// other board shows the same: comparing the two before a key is taken is a step of its own), one
// line on what to do, and the buttons the step has. Closed before the end, the board stops too
// (`skey stop`). A Recon's own screen shows the same session throughout (SOUND KEY).
import 'dart:async';

import 'package:flutter/material.dart';

import '../data/blue_modes.dart';
import '../data/sound_key.dart';
import '../theme.dart';

/// Gives ([give]) or takes the fleet key by sound on [b], in a sheet; done when it closes.
Future<void> showSoundKey(BuildContext context, Board b, {required bool give}) => showSheet<void>(
  context: context,
  isScrollControlled: true,
  builder: (c) => SoundKeySheet(b, give: give),
);

/// A board this long silent after `skey give|take` (s): its firmware is older than the sound key.
const soundKeyNoAnswerS = 5.0;

class SoundKeySheet extends StatefulWidget {
  const SoundKeySheet(this.b, {super.key, required this.give});
  final Board b;
  final bool give;
  @override
  State<SoundKeySheet> createState() => _SoundKeySheetState();
}

class _SoundKeySheetState extends State<SoundKeySheet> {
  double _asked = 0; // when this sheet last asked, on the board's clock
  bool _seen = false; // a step of this session seen (the board started it)
  bool _statusAsked = false;
  Timer? _tick;

  Board get b => widget.b;
  SoundKeyState get k => b.ctl.skey;

  // this session's lines: a session from before this sheet asked is not its
  bool get _fresh => k.ts >= _asked;

  @override
  void initState() {
    super.initState();
    b.addListener(_changed);
    // the time left counts down, and a board that never answers is found out
    _tick = Timer.periodic(const Duration(seconds: 1), (_) {
      if (mounted) setState(() {});
    });
    _start();
  }

  @override
  void dispose() {
    _tick?.cancel();
    b.removeListener(_changed);
    // closed before the end: the board stops too (nothing to stop after the end, and the Recon's
    // screen keeps showing how it ended)
    if (!(_seen && _fresh && k.over)) unawaited(b.send('skey stop'));
    super.dispose();
  }

  void _start() {
    _asked = b.now;
    _seen = false;
    _statusAsked = false;
    unawaited(b.send(widget.give ? 'skey give' : 'skey take'));
  }

  void _changed() {
    if (!mounted) return;
    if (_fresh && k.running) _seen = true;
    // a key taken: the board's status says the new one (its fingerprint on the Fleet key tile)
    if (_seen && _fresh && k.over && k.end == 'taken' && k.joined && !_statusAsked) {
      _statusAsked = true;
      Future<void>.delayed(const Duration(milliseconds: 500), () => b.send('status'));
    }
    setState(() {});
  }

  static Color _color(SoundKeyTone t) => switch (t) {
    SoundKeyTone.going => C.accent,
    SoundKeyTone.ask => C.text,
    SoundKeyTone.good => C.green,
    SoundKeyTone.warn => C.amber,
    SoundKeyTone.bad => C.red,
  };

  static String _cap(String s) => s.isEmpty ? s : s[0].toUpperCase() + s.substring(1);

  @override
  Widget build(BuildContext context) {
    final named = b.named;
    final give = widget.give;
    final steps = give ? SoundKeyState.giveSteps : SoundKeyState.takeSteps;
    final errNow = k.err.isNotEmpty && k.errTs >= _asked;
    final silent = k.heardTs < _asked;
    final live = _seen && _fresh;
    // what shows: the board's own session, or how asking went
    final String title, hint;
    final Color color;
    var at = -1; // the step under way (-1 none yet; steps.length: all done)
    var stripColor = C.accent;
    final List<Widget> buttons;
    Widget again() => Btn('Again', kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => setState(_start));
    Widget close(String label) => Btn(label, kind: BtnKind.filled, color: C.accent, expand: true, onTap: () => Navigator.pop(context));
    Widget stop() => Btn('Stop', kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => unawaited(b.send('skey stop')));
    if (live && k.st == 'idle') {
      // stopped on the board itself (a Recon's own back, its STOP)
      title = 'Stopped';
      hint = 'Stopped on the $named';
      color = C.text;
      buttons = [again(), close('Done')];
    } else if (live && k.over) {
      title = k.title;
      hint = k.hint(named);
      color = _color(k.tone);
      if (k.tone == SoundKeyTone.good) {
        at = steps.length;
        stripColor = C.green;
      }
      buttons = [again(), close('Done')];
    } else if (live) {
      title = k.title;
      hint = k.hint(named);
      color = _color(k.tone);
      at = k.stepAt;
      buttons = switch ((give, k.st)) {
        (true, 'press') => [stop(), Btn('Send key', kind: BtnKind.filled, color: C.accent, expand: true, onTap: () => unawaited(b.send('skey go')))],
        (false, 'ask') => [
          Btn('Not this one', kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => unawaited(b.send('skey decline'))),
          Btn('Take key', kind: BtnKind.filled, color: C.green, expand: true, onTap: () => unawaited(b.send('skey accept'))),
        ],
        _ => [stop()],
      };
    } else if (errNow) {
      title = 'Not started';
      hint = _cap(k.err);
      color = C.red;
      buttons = [Btn('Try again', kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => setState(_start)), close('Close')];
    } else if (silent && b.now - _asked >= soundKeyNoAnswerS) {
      title = 'No answer';
      hint = 'The $named did not answer: its firmware may be older than the sound key. Update it, then try again';
      color = C.amber;
      buttons = [Btn('Try again', kind: BtnKind.ghost, color: C.text, expand: true, onTap: () => setState(_start)), close('Close')];
    } else {
      title = 'Starting';
      hint = give ? 'Asking the $named to give its key' : 'Asking the Recon to listen';
      color = C.accent;
      buttons = [stop()];
    }
    // the key's fingerprint, large: the giver's own; the taker's once one came
    final fp = live ? k.fp : '';
    // the board's word on a button pressed meanwhile (`skey go` too early, say)
    final note = live && k.err.isNotEmpty && k.errTs > k.ts && k.errTs >= _asked ? _cap(k.err) : '';
    final left = live && k.running ? k.leftAt(b.now) : 0;
    // on a car's low screen closer together; what finds no room still scrolls, the keys stay under it
    final car = CarSheet.of(context);
    SizedBox gap(double h) => SizedBox(height: car ? h * 0.5 : h);
    return SafeArea(
      child: Padding(
        padding: EdgeInsets.fromLTRB(20, 0, 20, car ? 12 : 20),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.stretch,
          children: [
            Flexible(
              child: SingleChildScrollView(
                child: Column(
                  mainAxisSize: MainAxisSize.min,
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    Text(give ? 'Give by sound' : 'Take by sound', style: T.h2),
                    const SizedBox(height: 3),
                    Text(
                      give ? "This $named's fleet key, to the Recon held next to it" : 'A fleet key for this Recon, from the board held next to it',
                      style: T.meta,
                    ),
                    gap(18),
                    _Strip(steps, at, stripColor),
                    gap(22),
                    Text(title, key: const ValueKey('skeyTitle'), style: T.title.copyWith(color: color)),
                    if (fp.isNotEmpty) ...[
                      gap(16),
                      Text('KEY', style: T.label),
                      gap(4),
                      Text(
                        fp,
                        key: const ValueKey('skeyFp'),
                        style: const TextStyle(fontFamily: mono, color: C.text, fontSize: 34, fontWeight: FontWeight.w600, letterSpacing: 3, height: 1.1),
                      ),
                    ],
                    if (hint.isNotEmpty) ...[gap(12), Text(hint, style: T.body)],
                    if (note.isNotEmpty) ...[gap(8), Text(note, style: T.meta.copyWith(color: C.red))],
                    if (left > 0) ...[gap(8), Text('$left s left', style: T.meta)],
                  ],
                ),
              ),
            ),
            gap(22),
            Row(
              children: [
                for (final (i, w) in buttons.indexed) ...[if (i > 0) const SizedBox(width: 10), Expanded(child: SizedBox(height: 52, child: w))],
              ],
            ),
          ],
        ),
      ),
    );
  }
}

/// The steps as a strip: a bar each, lit up to the one under way ([at]; -1 none, all at the end),
/// its name under it.
class _Strip extends StatelessWidget {
  const _Strip(this.steps, this.at, this.color);
  final List<String> steps;
  final int at;
  final Color color;
  @override
  Widget build(BuildContext context) => Row(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      for (final (i, s) in steps.indexed) ...[
        if (i > 0) const SizedBox(width: 6),
        Expanded(
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Container(
                height: 6,
                decoration: BoxDecoration(color: i <= at ? color : C.line2, borderRadius: BorderRadius.circular(1)),
              ),
              const SizedBox(height: 6),
              Text(s.toUpperCase(), style: T.silk.copyWith(color: i == at ? C.text : C.silk)),
            ],
          ),
        ),
      ],
    ],
  );
}
