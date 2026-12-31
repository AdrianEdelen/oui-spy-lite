// Linux: a board's pairing PIN, typed into the app. When the app pairs a board, BlueZ asks the
// app's own agent for its PIN (bluez.dart blePinAsk): a Recon shows a new one on its screen, the
// OUI SPY build of its firmware and a Meshtastic radio have theirs. The phones and the Mac ask in
// the system's own box.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/bluez.dart';
import '../theme.dart';

/// Follows [blePinAsk] for the shell: the box comes up with an ask and goes with it (answered,
/// BlueZ gave up, the link went). [onRefused] runs when the person cancels.
class PinBoxes {
  PinBoxes(this._context, {required this.onRefused}) {
    blePinAsk.addListener(_changed);
    _changed();
  }
  final BuildContext _context;
  final void Function(BlePinAsk ask) onRefused;
  BlePinAsk? _shown;
  BuildContext? _box;

  void dispose() => blePinAsk.removeListener(_changed);

  void _changed() {
    final ask = blePinAsk.value, shown = _shown;
    if (shown != null && !identical(ask, shown)) {
      // the ask it was for went unanswered: its box comes down
      final b = _box;
      _shown = null;
      _box = null;
      if (b != null && b.mounted) Navigator.of(b).pop();
    }
    if (ask != null && !identical(ask, _shown) && !ask.answered && _context.mounted) unawaited(_show(ask));
  }

  Future<void> _show(BlePinAsk ask) async {
    _shown = ask;
    final pin = await showDialog<int>(
      context: _context,
      barrierDismissible: false,
      builder: (c) {
        if (identical(_shown, ask)) _box = c;
        return _PinBox(ask);
      },
    );
    if (identical(_shown, ask)) {
      _shown = null;
      _box = null;
    }
    if (ask.answered) return; // BlueZ gave up on it meanwhile: nothing to say
    ask.answer(pin);
    if (pin == null) onRefused(ask);
  }
}

class _PinBox extends StatefulWidget {
  const _PinBox(this.ask);
  final BlePinAsk ask;
  @override
  State<_PinBox> createState() => _PinBoxState();
}

class _PinBoxState extends State<_PinBox> {
  final _ctl = TextEditingController();

  @override
  void dispose() {
    _ctl.dispose();
    super.dispose();
  }

  void _pair() {
    final pin = int.tryParse(_ctl.text.trim());
    if (pin != null) Navigator.pop(context, pin);
  }

  @override
  Widget build(BuildContext context) {
    final a = widget.ask, n = a.passkey;
    return AskBox(
      title: Text('Pair with ${a.name}'),
      content: Column(
        mainAxisSize: MainAxisSize.min,
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          // a number to compare (a board with a screen and a yes button): the board's number
          Text(n == null ? a.hint : 'Does ${a.name} show ${'$n'.padLeft(6, '0')}?', style: T.body),
          if (n == null) ...[
            const SizedBox(height: 14),
            TextField(
              controller: _ctl,
              autofocus: true,
              keyboardType: TextInputType.number,
              inputFormatters: [FilteringTextInputFormatter.digitsOnly, LengthLimitingTextInputFormatter(6)],
              style: T.title.copyWith(fontFamily: T.code.fontFamily, letterSpacing: 6),
              decoration: const InputDecoration(hintText: 'PIN'),
              onSubmitted: (_) => _pair(),
            ),
          ],
        ],
      ),
      actions: [
        TextButton(
          onPressed: () => Navigator.pop(context),
          child: Text(n == null ? 'Cancel' : 'No', style: const TextStyle(color: C.muted)),
        ),
        TextButton(
          onPressed: n == null ? _pair : () => Navigator.pop(context, n),
          child: Text(
            n == null ? 'Pair' : 'Yes',
            style: TextStyle(color: C.accent, fontWeight: FontWeight.w600),
          ),
        ),
      ],
    );
  }
}
