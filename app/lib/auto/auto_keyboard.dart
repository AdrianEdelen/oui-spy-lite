// The keys to type with where the whole app stands on a car's screen (AutoWhole.kt): Android has none to give there. They
// stand at the foot of the screen while a field is being typed in, and the page moves up for them as it does on a phone.
import 'dart:math' as math;

import 'package:flutter/material.dart';
import 'package:flutter/services.dart';

import '../data/car_screen.dart';
import '../theme.dart';

class AutoKeyboard extends ChangeNotifier with TextInputControl {
  AutoKeyboard._();
  static final I = AutoKeyboard._();

  static bool _put = false;

  /// In place of Android's, and Android's again.
  static void put() {
    if (_put) return;
    _put = true;
    TextInput.setInputControl(I);
  }

  static void take() {
    if (!_put) return;
    _put = false;
    I._close();
    TextInput.restorePlatformInputControl();
  }

  TextInputClient? _to;
  TextInputConfiguration _as = const TextInputConfiguration();
  TextEditingValue _v = TextEditingValue.empty;
  bool open = false, upper = false, signs = false;

  bool get numbers => _as.inputType.index == TextInputType.number.index || _as.inputType.index == TextInputType.phone.index;
  bool get lines => _as.inputAction == TextInputAction.newline;

  void _close() {
    if (!open) return;
    open = false;
    notifyListeners();
  }

  @override
  void attach(TextInputClient client, TextInputConfiguration configuration) {
    _to = client;
    updateConfig(configuration);
    upper = signs = false;
  }

  @override
  void detach(TextInputClient client) {
    _to = null;
    _close();
  }

  @override
  void updateConfig(TextInputConfiguration configuration) {
    _as = configuration;
    if (open) notifyListeners();
  }

  @override
  void setEditingState(TextEditingValue value) => _v = value;

  @override
  void show() {
    if (open) return;
    open = true;
    notifyListeners();
  }

  @override
  void hide() => _close();

  /// The car's BACK key: the keys away first, then the page as Android's does it.
  static void back() {
    if (I.open) {
      FocusManager.instance.primaryFocus?.unfocus();
      return I._close();
    }
    ServicesBinding.instance.channelBuffers.push(SystemChannels.navigation.name, SystemChannels.navigation.codec.encodeMethodCall(const MethodCall('popRoute')), (_) {});
  }

  void _say(TextEditingValue v) => TextInput.updateEditingValue(_v = v);

  void type(String s) {
    final r = _v.selection.isValid ? _v.selection : TextSelection.collapsed(offset: _v.text.length);
    _say(TextEditingValue(text: _v.text.replaceRange(r.start, r.end, s), selection: TextSelection.collapsed(offset: r.start + s.length)));
    if (upper) {
      upper = false;
      notifyListeners();
    }
  }

  void rub() {
    final r = _v.selection.isValid ? _v.selection : TextSelection.collapsed(offset: _v.text.length);
    var from = r.start;
    if (r.isCollapsed) {
      if (from == 0) return;
      from -= _v.text.substring(0, from).characters.last.length;
    }
    _say(TextEditingValue(text: _v.text.replaceRange(from, r.end, ''), selection: TextSelection.collapsed(offset: from)));
  }

  void done() => lines ? type('\n') : _to?.performAction(_as.inputAction);

  void shift() {
    upper = !upper;
    notifyListeners();
  }

  void sign() {
    signs = !signs;
    notifyListeners();
  }
}

/// [child], and the keys under it while something is typed. On a car's screen that another app shares, all of it in the part
/// that is ours, as if that were the screen.
class AutoKeys extends StatelessWidget {
  const AutoKeys({super.key, required this.child});
  final Widget child;

  static const _letters = ['1234567890', 'qwertyuiop', 'asdfghjkl', 'zxcvbnm'];
  static const _signs = ['1234567890', r'@#$%&-+()/', r'*":;!?_=', r".,'<>[]"];

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: CarScreen.I,
    builder: (context, all) {
      final mq = MediaQuery.of(context), pad = CarScreen.I.cast ? mq.padding : EdgeInsets.zero;
      return Padding(
        padding: pad,
        child: MediaQuery(
          data: CarScreen.I.cast ? mq.copyWith(size: pad.deflateSize(mq.size), padding: EdgeInsets.zero, viewPadding: EdgeInsets.zero) : mq,
          child: all!,
        ),
      );
    },
    child: _withKeys(),
  );

  Widget _withKeys() => ListenableBuilder(
    listenable: AutoKeyboard.I,
    builder: (context, page) {
      final k = AutoKeyboard.I, mq = MediaQuery.of(context), room = mq.padding.deflateSize(mq.size);
      final rows = k.numbers ? 4 : 5, h = k.open ? math.min(room.height * 0.56, rows * 64.0) : 0.0;
      return Stack(
        children: [
          Positioned.fill(
            child: MediaQuery(
              data: k.open ? mq.copyWith(viewInsets: mq.viewInsets.copyWith(bottom: h + mq.padding.bottom), padding: mq.padding.copyWith(bottom: 0)) : mq,
              child: page!,
            ),
          ),
          if (k.open) Positioned(left: 0, right: 0, bottom: 0, height: h + mq.padding.bottom, child: _board(k, mq.padding)),
        ],
      );
    },
    child: child,
  );

  Widget _board(AutoKeyboard k, EdgeInsets pad) {
    Widget key(Object what, VoidCallback tap, {int wide = 2, Color c = C.text, Key? at}) => Expanded(
      flex: wide,
      child: GestureDetector(
        behavior: HitTestBehavior.opaque, // (the gap between two keys is one of the two)
        onTap: tap,
        child: Padding(
          padding: const EdgeInsets.all(2.5),
          child: Material(
            key: at,
            color: C.panel,
            shape: RoundedRectangleBorder(borderRadius: BorderRadius.circular(6), side: BorderSide(color: c == C.text ? C.silkLine : c)),
            clipBehavior: Clip.antiAlias,
            child: InkWell(
              canRequestFocus: false, // (the field keeps it)
              onTap: tap,
              child: Center(
                child: what is IconData
                    ? Icon(what, color: c, size: 26)
                    : FittedBox(child: Text('$what', style: TextStyle(fontFamily: sans, fontSize: 24, fontWeight: FontWeight.w600, color: c))),
              ),
            ),
          ),
        ),
      ),
    );
    Widget row(List<Widget> l) => Expanded(child: Row(crossAxisAlignment: CrossAxisAlignment.stretch, children: l));
    final rub = key(Ph.backspace, k.rub, wide: 3, c: C.amber, at: const ValueKey('key-rub'));
    final done = key(k.lines ? Ph.arrowElbowDownLeft : PhF.check, k.done, wide: 4, c: C.green, at: const ValueKey('key-done'));
    return TextFieldTapRegion(
      child: Material(
        color: C.bg,
        child: Padding(
          padding: EdgeInsets.fromLTRB(pad.left + 4, 3, pad.right + 4, pad.bottom + 3),
          child: Column(
            children: k.numbers
                ? [
                    for (final l in ['123', '456', '789']) row([for (final c in l.split('')) key(c, () => k.type(c))]),
                    row([key('.', () => k.type('.')), key('-', () => k.type('-')), key('0', () => k.type('0')), rub, done]),
                  ]
                : [
                    for (final (i, l) in (k.signs ? _signs : _letters).indexed)
                      row([
                        if (i == 2) const Spacer(),
                        if (i == 3) key(Ph.arrowFatUp, k.shift, wide: 3, c: k.upper ? C.green : C.text, at: const ValueKey('key-shift')),
                        for (final c in l.split('')) key(k.upper ? c.toUpperCase() : c, () => k.type(k.upper ? c.toUpperCase() : c)),
                        if (i == 2) const Spacer(),
                        if (i == 3) rub,
                      ]),
                    row([
                      key(k.signs ? 'ABC' : '#+=', k.sign, wide: 3),
                      key(',', () => k.type(',')),
                      key('space', () => k.type(' '), wide: 9, at: const ValueKey('key-space')),
                      key('.', () => k.type('.')),
                      done,
                    ]),
                  ],
          ),
        ),
      ),
    );
  }
}
