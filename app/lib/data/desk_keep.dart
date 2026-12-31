// A desktop kept going for what it is doing, as a phone's foreground service keeps the app
// running (LinkService, wd_keep.dart): while a board is linked the Mac does not nap the app in the
// background (App Nap slows its timers, and the feed with them); while wardriving the computer
// does not go to sleep when left idle either (the screen may still go dark), nor while a map is made
// for the Recon's SD card (map_maker.dart: an hour of it, for a big one). On the Mac through
// an activity of the app's own (MainFlutterWindow.swift, channel ouispy/desk); Linux naps no app,
// and there systemd-inhibit holds off idle sleep meanwhile, for as long as the app runs.
import 'dart:async';
import 'dart:io';

import 'package:flutter/services.dart';

class DeskKeep {
  DeskKeep._();
  static final I = DeskKeep._();
  static const _ch = MethodChannel('ouispy/desk');

  bool _linked = false, _wardriving = false, _making = false;

  /// 0 nothing held; 1 the app kept awake (the Mac: no App Nap); 2 the computer too (no idle sleep).
  int level = 0;
  Process? _inhibit; // Linux: systemd-inhibit, while at 2

  /// A board is linked (USB or Bluetooth) or not.
  void linked(bool on) {
    if (on == _linked) return;
    _linked = on;
    _apply();
  }

  /// A wardrive records, or a wardriver reports (wd_keep.dart), or not.
  void wardriving(bool on) {
    if (on == _wardriving) return;
    _wardriving = on;
    _apply();
  }

  /// A map is being made for the SD card, or not.
  void making(bool on) {
    if (on == _making) return;
    _making = on;
    _apply();
  }

  void _apply() {
    final lv = _wardriving || _making ? 2 : (_linked ? 1 : 0);
    if (lv == level) return;
    level = lv;
    if (Platform.isMacOS) {
      unawaited(_ch.invokeMethod<void>('keep', {'level': lv, 'why': _wardriving ? 'Wardriving' : (_making ? 'Making a map' : 'Linked to a board')}).then((_) {}, onError: (_) {}));
    } else if (Platform.isLinux) {
      unawaited(_linux(lv == 2));
    }
  }

  Future<void> _linux(bool on) async {
    if (!on) {
      final p = _inhibit;
      _inhibit = null;
      if (p != null) {
        unawaited(p.stdin.close().then((_) {}, onError: (_) {})); // cat ends, and the hold with it
        p.kill();
      }
      return;
    }
    if (_inhibit != null) return;
    try {
      // held while `cat` runs: it reads the app's end of a pipe, so it ends (and the hold with
      // it) when the app does, however the app ends
      final p = await Process.start('systemd-inhibit', ['--what=idle:sleep', '--who=OUI SPY', _wardriving ? '--why=Wardriving' : '--why=Making a map', '--mode=block', 'cat']);
      _inhibit = p;
      unawaited(p.stdout.drain<void>());
      unawaited(p.stderr.drain<void>());
      unawaited(p.exitCode.then((_) {
        if (identical(_inhibit, p)) _inhibit = null;
      }));
    } catch (_) {
      _inhibit = null; // no systemd here: nothing held
    }
  }
}
