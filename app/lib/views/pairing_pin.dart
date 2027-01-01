// Bluetooth Pairing PIN settings for the connected OUI-SPY board.
// Uses sendQuiet for queries and Board.setBlePinConfirmed for changes so secrets never hit logs.
import 'dart:async';

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/blue_modes.dart';
import '../main.dart';
import '../theme.dart';
import 'shown.dart' show SelectBuilder;

class PairingPinSettings extends StatefulWidget {
  const PairingPinSettings({super.key});
  @override
  State<PairingPinSettings> createState() => _PairingPinSettingsState();
}

class _PairingPinSettingsState extends State<PairingPinSettings> {
  static const _wait = Duration(seconds: 3);
  static const _tries = 3;

  final _b = Board.I;
  final _pin = TextEditingController();
  Timer? _again;
  int _asked = 0;
  bool _show = false, _busy = false;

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

  void _ask() {
    if (!_here || _b.ctl.blePin != null) {
      _again?.cancel();
      _again = null;
      _asked = 0;
      return;
    }
    if (_again != null || _asked >= _tries) return;
    _asked++;
    unawaited(_b.sendQuiet(ReconCmd.blePin));
    _again = Timer(_wait, () {
      _again = null;
      _ask();
      if (mounted) setState(() {});
    });
  }

  bool get _silent => _asked >= _tries && _again == null;

  Future<void> _set() async {
    if (!_here || _busy) return;
    final pin = _pin.text.trim();
    if (!RegExp(r'^[1-9]\d{5}$').hasMatch(pin)) {
      App.I.m.toast('PIN must be 6 digits and cannot start with 0');
      return;
    }
    FocusScope.of(context).unfocus();
    setState(() => _busy = true);
    try {
      final res = await _b.setBlePinConfirmed(pin);
      App.I.m.toast(
        res.ok
            ? 'PIN updated (confirmed). Existing paired phones stay paired.'
            : 'Board did not confirm PIN: ${res.error}',
      );
      if (res.ok && mounted) _pin.clear();
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  Future<void> _resetDefault() async {
    if (!_here || _busy) return;
    setState(() => _busy = true);
    try {
      final res = await _b.setBlePinConfirmed('-');
      App.I.m.toast(
        res.ok
            ? 'PIN reset to default ${BlePin.board} (confirmed)'
            : 'Board did not confirm PIN reset: ${res.error}',
      );
    } finally {
      if (mounted) setState(() => _busy = false);
    }
  }

  (String, String, Color) _now() {
    final p = _b.ctl.blePin;
    if (!_b.attached) {
      return ('Board offline', 'Connect your OUI-SPY over Bluetooth or USB to view or change the pairing PIN.', C.muted);
    }
    if (!_here) {
      return ('Unavailable on this link', 'Connect directly to the OUI-SPY over Bluetooth or USB.', C.muted);
    }
    if (p == null) {
      return !_silent
          ? ('Asking board...', '', C.muted)
          : ('PIN status unavailable', 'Update firmware to manage the Bluetooth pairing PIN from this app.', C.amber);
    }
    if (p.held) {
      return (
        p.own ? (_show ? 'Custom PIN: ${p.pin}' : 'Custom PIN set') : 'Locked',
        '3 wrong PINs were entered. Set a new PIN or restart the board to allow pairing again.',
        C.amber,
      );
    }
    if (p.own) {
      return (
        _show ? 'Custom PIN: ${p.pin}' : 'Custom PIN set',
        'Required when a new phone or computer pairs with this OUI-SPY.',
        C.accent,
      );
    }
    return (
      'Default PIN: ${BlePin.board}',
      'Default PIN 123456 — set your own 6-digit PIN so nearby phones cannot pair.',
      C.amber,
    );
  }

  String _sig() {
    final p = _b.ctl.blePin;
    return '${_b.attached}:${_b.local}:${_b.unified}:${_b.nodeId}:${p?.pin}:${p?.own}:${p?.held}:$_asked:$_silent:$_show:$_busy';
  }

  @override
  Widget build(BuildContext context) {
    return SelectBuilder<String>(
      listenable: _b,
      select: _sig,
      builder: (context) {
        final p = _b.ctl.blePin;
        final canEdit = _here && p != null && !_busy;
        final (title, sub, color) = _now();
        return ListView(
          padding: const EdgeInsets.only(bottom: 32),
          children: [
            Group(
              title: 'Pairing PIN',
              top: 12,
              children: [
                Tile(
                  icon: Ph.key,
                  color: color,
                  title: title,
                  subtitle: sub.isEmpty
                      ? null
                      : Text(sub, style: T.meta.copyWith(color: color == C.amber ? C.amber : null)),
                  trailing: (p?.own ?? false)
                      ? IconButton(
                          tooltip: _show ? 'Hide PIN' : 'Show PIN',
                          icon: Icon(_show ? Ph.eyeSlash : Ph.eye, color: C.muted, size: 19),
                          onPressed: () => setState(() => _show = !_show),
                        )
                      : null,
                ),
                Padding(
                  padding: const EdgeInsets.fromLTRB(16, 12, 16, 12),
                  child: Row(
                    children: [
                      Expanded(
                        child: TextField(
                          key: const ValueKey('pairing-pin-field'),
                          controller: _pin,
                          enabled: canEdit,
                          obscureText: true,
                          autocorrect: false,
                          enableSuggestions: false,
                          style: T.row,
                          keyboardType: TextInputType.number,
                          inputFormatters: [FilteringTextInputFormatter.digitsOnly, LengthLimitingTextInputFormatter(6)],
                          decoration: const InputDecoration(
                            labelText: 'New PIN',
                            hintText: '6 digits (not starting with 0)',
                          ),
                          onSubmitted: canEdit ? (_) => unawaited(_set()) : null,
                        ),
                      ),
                      const SizedBox(width: 10),
                      Btn('Set', icon: Ph.check, kind: BtnKind.filled, onTap: canEdit ? () => unawaited(_set()) : null),
                    ],
                  ),
                ),
                if (p?.own ?? false)
                  Tile(
                    icon: Ph.arrowCounterClockwise,
                    title: 'Reset to default ${BlePin.board}',
                    off: !canEdit,
                    onTap: canEdit ? () => unawaited(_resetDefault()) : null,
                  ),
              ],
            ),
          ],
        );
      },
    );
  }
}
