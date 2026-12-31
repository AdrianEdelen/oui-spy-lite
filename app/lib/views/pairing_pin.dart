// Settings > Pairing PIN: the PIN a phone or a computer types the first time it pairs with the board
// linked here, a Recon or an OUI SPY, whichever is connected (the user, 2026-12-11: "can set for recon
// or oui spy in the app depending on which is connected"). In place in Settings, no page of its own.
//
// The board keeps it (firmware: ble_pin_core.h, the `blepin` verb) and is asked for it when it links
// while Settings is open. With none of its owner's set, a Recon makes a new one for every pairing and
// shows it on its screen, and an OUI SPY has 123456. The line that sets one goes quietly
// (Board.sendQuiet), so the PIN is never in the app's console, and only over this machine's own link.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/blue_modes.dart';
import '../data/desk.dart' show thisMachine;
import '../data/usb_link.dart' show boardLinks;
import '../main.dart';
import '../theme.dart';
import 'shown.dart' show SelectBuilder;

class PairingPinSettings extends StatefulWidget {
  const PairingPinSettings({super.key});
  @override
  State<PairingPinSettings> createState() => _PairingPinSettingsState();
}

class _PairingPinSettingsState extends State<PairingPinSettings> with AutomaticKeepAliveClientMixin {
  // asked again after this long without an answer, this many times in all; then it has none to
  // give (firmware from before the verb)
  static const _wait = Duration(seconds: 3);
  static const _tries = 3;

  final _b = Board.I;
  final _pin = TextEditingController();
  Timer? _again;
  int _asked = 0;
  bool _show = false, _busy = false;

  @override
  bool get wantKeepAlive => true;

  /// A board that has a PIN, on this machine's own link.
  bool get _here => _b.attached && _b.local && _b.unified;

  @override
  void initState() {
    super.initState();
    _b.addListener(_ask);
    _ask();
  }

  @override
  void dispose() {
    _b.removeListener(_ask);
    _again?.cancel();
    _pin.dispose();
    super.dispose();
  }

  /// Asks the board for its PIN while it has not said: a new link forgets the last one's.
  void _ask() {
    if (!_here || _b.ctl.blePin != null) {
      _again?.cancel();
      _again = null;
      _asked = 0;
      return;
    }
    if (_again != null || _asked >= _tries) return;
    _asked++;
    unawaited(_b.send(ReconCmd.blePin));
    _again = Timer(_wait, () {
      _again = null;
      _ask();
      if (mounted) setState(() {});
    });
  }

  bool get _silent => _asked >= _tries && _again == null;

  Future<void> _set() async {
    final pin = _pin.text.trim(), why = BlePin.why(pin);
    if (why.isNotEmpty) {
      App.I.m.toast(why);
      return;
    }
    FocusScope.of(context).unfocus();
    if (await _send(pin, 'PIN set. Phones paired already stay paired')) _pin.clear();
  }

  /// [pin] to the board ('' for none of its owner's), then its answer: true when it took it.
  Future<bool> _send(String pin, String done) async {
    if (_busy) return false;
    setState(() => _busy = true);
    final c = _b.ctl, n = c.blePinHeard;
    final sent = await _b.sendQuiet(ReconCmd.blePinSet(pin));
    for (var i = 0; sent && i < 30 && c.blePinHeard == n; i++) {
      await Future<void>.delayed(const Duration(milliseconds: 100));
    }
    final ok = c.blePinHeard != n && c.blePinErr.isEmpty;
    App.I.m.toast(
      !sent
          ? 'PIN not sent: ${_b.who} is not linked to $thisMachine by USB or Bluetooth'
          : c.blePinHeard == n
          ? 'No answer from ${_b.who}: the PIN may not be set'
          : c.blePinErr.isNotEmpty
          ? 'PIN not set: ${c.blePinErr}'
          : done,
    );
    if (mounted) setState(() => _busy = false);
    return ok;
  }

  /// What the board pairs with now, and in what colour.
  (String, String, Color) _now() {
    final p = _b.ctl.blePin, oui = _b.ouiSpy;
    if (!_b.attached || (!_b.recognised && !_b.unified)) return ('No board connected', 'Connect a Recon or an OUI SPY ($boardLinks) to set its PIN', C.muted);
    if (!_here) return ('No PIN on this board', 'A Recon and an OUI SPY have one, set over their own USB or Bluetooth link', C.muted);
    if (p == null) {
      return !_silent
          ? ('Asking ${_b.who}', '', C.muted)
          : (
              'Needs newer firmware',
              oui ? 'This OUI SPY says its PIN over USB only. Update it on the Firmware page to set it over Bluetooth too' : 'This Recon has a new PIN on its screen for every pairing. Update it on the Firmware page to set your own',
              C.amber,
            );
    }
    final own = _show ? 'Your own: ${p.pin}' : 'Your own';
    if (p.held) {
      return (
        own,
        oui ? '3 wrong PINs were typed, so no new phone can pair. Set the PIN again, or restart the OUI SPY' : '3 wrong PINs were typed, so the Recon shows a new one on its screen until a phone pairs. Set yours again to use it now',
        C.amber,
      );
    }
    if (p.own) return (own, oui ? 'For every phone and computer that pairs with it' : 'For every phone and computer that pairs with it. Its screen asks for it and never shows it', C.accent);
    return oui ? (BlePin.board, 'Every OUI SPY has this one until you set your own', C.accent) : ('A new one each time', 'The Recon shows it on its screen when a phone pairs. Set your own to use the same one every time', C.accent);
  }

  String _sig() {
    final p = _b.ctl.blePin;
    return '${_b.attached}:${_b.local}:${_b.unified}:${_b.recognised}:${_b.ouiSpy}:${_b.nodeId}:${p?.pin}:${p?.own}:${p?.held}:$_asked:$_silent';
  }

  @override
  Widget build(BuildContext context) {
    super.build(context);
    return SelectBuilder<String>(
      listenable: _b,
      select: _sig,
      builder: (context) {
        final p = _b.ctl.blePin, oui = _b.ouiSpy;
        final off = !_here || p == null;
        final (title, sub, color) = _now();
        final row = Padding(
          padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
          child: Row(
            children: [
              Expanded(
                child: TextField(
                  key: const ValueKey('pairing-pin-field'),
                  controller: _pin,
                  style: T.row,
                  keyboardType: TextInputType.number,
                  inputFormatters: [FilteringTextInputFormatter.digitsOnly, LengthLimitingTextInputFormatter(6)],
                  decoration: const InputDecoration(labelText: 'New PIN', hintText: '6 digits'),
                  onSubmitted: (_) => _set(),
                ),
              ),
              const SizedBox(width: 10),
              Btn('Set', icon: Ph.check, kind: BtnKind.filled, onTap: _busy ? null : _set),
            ],
          ),
        );
        return Group(
          title: 'Pairing PIN',
          icon: Ph.key,
          trailing: _here ? Text([_b.named, _b.nodeId].where((x) => x.isNotEmpty).join(' '), style: T.meta) : null,
          children: [
            Tile(
              off: off && !_silent,
              icon: Ph.key,
              color: color,
              title: title,
              subtitle: sub.isEmpty ? null : Text(sub, style: T.meta.copyWith(color: color == C.amber ? C.amber : null)),
              trailing: p?.own ?? false
                  ? IconButton(
                      tooltip: _show ? 'Hide it' : 'Show it',
                      icon: Icon(_show ? Ph.eyeSlash : Ph.eye, color: C.muted, size: 19),
                      onPressed: () => setState(() => _show = !_show),
                    )
                  : null,
            ),
            off ? IgnorePointer(child: Opacity(opacity: 0.38, child: row)) : row,
            // (a row, whose words wrap: a button's would be cut short with large letters)
            if (p?.own ?? false)
              Tile(
                icon: Ph.arrowCounterClockwise,
                title: oui ? 'Back to ${BlePin.board}' : 'Back to a new one each time',
                trailing: const SizedBox.shrink(),
                // (an OUI SPY's firmware from before takes the number, not "none")
                onTap: _busy ? null : () => _send(oui ? BlePin.board : '', oui ? 'The PIN is ${BlePin.board} again' : 'The Recon shows a new PIN for every pairing again'),
              ),
          ],
        );
      },
    );
  }
}
