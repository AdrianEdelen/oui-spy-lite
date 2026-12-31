// GAMES: the Recon's own screen here (the phone, a car's screen through it), and the phone's controller and keyboard on
// the Recon, so its games (DOOM, Wolfenstein 3D, Quake 2, deathmatch and all) and every other screen of it are played
// from here. The Recon (firmware remote_play.cpp):
//
//   mirror on <fps> <quality> [half]   its screen as JPEG frames, link packets type 0x32 (LINK_T_SCREEN): a = the frame's
//                                      number, b = the packet's; packet 0's payload starts w, h (16 bits, low first), the
//                                      packet count, the JPEG's length (24 bits). Said again every 2 s: 6 s without, it stops.
//   gp <buttons hex> <lx> <ly> <rx> <ry> <lt> <rt>   a controller as it is now (usb_in_core.h's layout, slot 3)
//   gk <codes>                          the keys held now (HID usage codes)
//   gp off                              let go
//   uitap x y, uidrag x0 y0 x1 y1, uibtn top|bottom press|double|hold   its touch screen and its two buttons
//
// Nothing here leaves the phone except to the Recon it is linked to.
import 'dart:async';
import 'dart:io' show Platform;
import 'dart:typed_data';
import 'dart:ui' as ui;

import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import 'blue_modes.dart';
import 'fpv.dart' show linkCrc16;
import 'steady.dart';

const screenPacket = 0x32;

/// How the picture comes: sharp (the whole screen, fewer a second) or smooth (half the size each way, more a second).
enum PlayLook { sharp, smooth }

/// A game the Recon has (its GAMES page).
class PlayGame {
  const PlayGame(this.id, this.name);
  final String id, name;
}

class RemotePlay {
  RemotePlay._();
  static final I = RemotePlay._();

  /// The newest picture of the Recon's screen (null: none yet).
  final frame = ValueNotifier<ui.Image?>(null);

  /// Pictures a second, as they come in (the last two seconds).
  final fps = ValueNotifier<double>(0);

  /// A controller is plugged into or paired with this phone.
  final padHere = ValueNotifier<bool>(false);

  PlayLook look = PlayLook.sharp;

  /// The Recon's games (GAMES line); null: not heard yet (an older firmware never says).
  final games = ValueNotifier<List<PlayGame>?>(null);

  /// The game on the Recon's screen now ('' none: its menus, which never come here).
  final gameOn = ValueNotifier<String>('');

  /// `GAMES {"list":[{"id","name"}],"on":"doom"}`.
  void gamesLine(Map<String, dynamic> j) {
    games.value = [
      for (final g in (j['list'] as List? ?? const []))
        if (g is Map) PlayGame('${g['id']}', '${g['name']}'),
    ];
    final on = '${j['on'] ?? ''}';
    if (on != gameOn.value) {
      gameOn.value = on;
      if (on.isEmpty) {
        final old = frame.value;
        frame.value = null; // left the game: its last picture goes with it
        old?.dispose();
      }
    }
  }

  /// [id] started on the Recon; [leave] back to its menu.
  Future<bool> start(String id) => send('game $id');
  Future<bool> leave() => send('game off');

  /// The Recon's screen in pixels (its touch is in these).
  static const screenW = 320, screenH = 172;

  /// Where the lines go: the board on this phone (a test's own).
  @visibleForTesting
  static Future<bool> Function(String line) send = (l) => Board.I.send(l);

  int _open = 0;
  Timer? _lease, _padKeep;
  final _parts = <int, Map<int, Uint8List>>{};
  bool _decoding = false;
  Uint8List? _waiting;
  final _times = <double>[];

  static const _ctl = MethodChannel('ouispy/gamepad_ctl');
  static const _events = EventChannel('ouispy/gamepad');
  StreamSubscription<dynamic>? _padSub;
  List<int> _pad = const [0, 0, 0, 0, 0, 0, 0];
  String _padSent = '';
  final _keys = <int>{};

  String get _ask => look == PlayLook.sharp ? 'mirror on 12 45' : 'mirror on 20 50 half';

  /// A GAMES screen opened: the Recon's screen starts coming, the controller and the keyboard are the Recon's.
  void open() {
    if (_open++ > 0) return;
    unawaited(send('games'));
    unawaited(send(_ask));
    _lease = Timer.periodic(const Duration(seconds: 2), (_) => unawaited(send(_ask)));
    HardwareKeyboard.instance.addHandler(_key);
    _capture(true);
  }

  /// ... and closed: it stops, and whatever was held is let go.
  void close() {
    if (_open == 0 || --_open > 0) return;
    _lease?.cancel();
    _lease = null;
    _padKeep?.cancel();
    _padKeep = null;
    HardwareKeyboard.instance.removeHandler(_key);
    _capture(false);
    _keys.clear();
    _padSent = '';
    unawaited(send('mirror off'));
    unawaited(send('gp off'));
    _parts.clear();
  }

  void setLook(PlayLook l) {
    look = l;
    if (_open > 0) unawaited(send(_ask));
  }

  // ---------------------------------------------------------------- the picture

  /// A link packet from the board (ConsoleDemux.onScreen): a piece of a frame.
  void packet(List<int> p) {
    if (p.length < 8 || p[0] != 0xA5 || p[1] != 0x5A || p[2] != screenPacket) return;
    final n = p[5];
    if (p.length < 8 + n) return;
    final crc = linkCrc16(p, 2, 6 + n);
    if ((crc & 0xFF) != p[6 + n] || (crc >> 8) != p[7 + n]) return;
    final no = p[3], at = p[4];
    final parts = _parts.putIfAbsent(no, () => {});
    parts[at] = Uint8List.fromList(p.sublist(6, 6 + n));
    // older frames left half-made (a packet lost): gone
    _parts.removeWhere((k, _) => ((no - k) & 0xFF) > 4 && ((no - k) & 0xFF) < 128);
    final head = parts[0];
    if (head == null || head.length < 8) return;
    final count = head[4], len = head[5] | head[6] << 8 | head[7] << 16;
    if (parts.length < count) return;
    final b = BytesBuilder(copy: false)..add(head.sublist(8));
    for (var i = 1; i < count; i++) {
      final q = parts[i];
      if (q == null) return;
      b.add(q);
    }
    _parts.remove(no);
    final jpg = b.takeBytes();
    if (jpg.length != len) return;
    _count();
    _show(jpg);
  }

  void _count() {
    final now = SteadyClock.I.ran;
    _times
      ..add(now)
      ..removeWhere((t) => now - t > 2);
    fps.value = _times.length < 2 ? _times.length.toDouble() : (_times.length - 1) / (now - _times.first).clamp(0.001, 2);
  }

  /// One picture decoded at a time; a newer one that came meanwhile is the next (the ones between are skipped).
  void _show(Uint8List jpg) {
    if (_decoding) {
      _waiting = jpg;
      return;
    }
    _decoding = true;
    unawaited(() async {
      try {
        final codec = await ui.instantiateImageCodec(jpg);
        final f = await codec.getNextFrame();
        final old = frame.value;
        frame.value = f.image;
        old?.dispose();
      } catch (_) {
        // a picture that would not decode: the next one
      } finally {
        _decoding = false;
        final w = _waiting;
        _waiting = null;
        if (w != null) _show(w);
      }
    }());
  }

  // ---------------------------------------------------------------- the touch screen and the two buttons

  Future<bool> tap(int x, int y) => send('uitap ${x.clamp(0, screenW - 1)} ${y.clamp(0, screenH - 1)}');
  Future<bool> hold(int x, int y) => send('uihold ${x.clamp(0, screenW - 1)} ${y.clamp(0, screenH - 1)}');
  Future<bool> drag(int x0, int y0, int x1, int y1) => send(
    'uidrag ${x0.clamp(0, screenW - 1)} ${y0.clamp(0, screenH - 1)} ${x1.clamp(0, screenW - 1)} ${y1.clamp(0, screenH - 1)}',
  );

  /// USR1 is the top button, USR2 the bottom one; [how] press, double or hold.
  Future<bool> button(int usr, String how) => send('uibtn ${usr == 1 ? 'top' : 'bottom'} $how');

  // ---------------------------------------------------------------- the controller

  void _capture(bool on) {
    if (!Platform.isAndroid) return; // (the controller channel is the Android app's: Gamepad.kt)
    if (on) {
      _padSub ??= _events.receiveBroadcastStream().listen((e) {
        if (e is List && e.length >= 7) _padIn([for (final v in e) (v as num).toInt()]);
      }, onError: (_) {});
      unawaited(() async {
        try {
          await _ctl.invokeMethod<void>('capture', true);
          padHere.value = await _ctl.invokeMethod<bool>('here') ?? false;
        } catch (_) {
          // no controller channel (a desktop, a test): the keyboard alone
        }
      }());
    } else {
      unawaited(() async {
        try {
          await _ctl.invokeMethod<void>('capture', false);
        } catch (_) {}
      }());
      _padSub?.cancel();
      _padSub = null;
    }
  }

  /// The controller as it is now (Gamepad.kt): to the Recon on each change, and every half second while anything is
  /// held (the Recon lets go after 2 s without).
  @visibleForTesting
  void padIn(List<int> s) => _padIn(s);
  void _padIn(List<int> s) {
    _pad = s;
    padHere.value = true;
    _padSay();
    final held = s[0] != 0 || s.skip(1).any((v) => v.abs() > 8);
    _padKeep?.cancel();
    _padKeep = held ? Timer.periodic(const Duration(milliseconds: 500), (_) => _padSay(again: true)) : null;
  }

  void _padSay({bool again = false}) {
    final l = 'gp ${_pad[0].toRadixString(16)} ${_pad.skip(1).join(' ')}';
    if (!again && l == _padSent) return;
    _padSent = l;
    unawaited(send(l));
  }

  // ---------------------------------------------------------------- the keyboard

  /// A key on a keyboard (Bluetooth or USB) while GAMES is open: the keys held go to the Recon by their HID codes.
  bool _key(KeyEvent e) {
    final hid = e.physicalKey.usbHidUsage;
    if (hid >> 16 != 0x07) return false; // not a keyboard's key (a controller's are Gamepad.kt's)
    final code = hid & 0xFFFF;
    if (code <= 0 || code >= 256) return false;
    if (e is KeyDownEvent) {
      if (!_keys.add(code)) return true;
    } else if (e is KeyUpEvent) {
      if (!_keys.remove(code)) return true;
    } else {
      return true; // a repeat: the Recon has it held already
    }
    unawaited(send('gk ${_keys.join(' ')}'));
    return true;
  }
}
