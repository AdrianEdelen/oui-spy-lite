// The drive worked from a car's screen, the app's own car layout (car_view.dart) and the car's (auto/auto_desk.dart).
import 'dart:async';

import 'package:flutter/foundation.dart';

import 'blue_modes.dart';
import 'wardrive.dart';

/// The drive started, paused and stopped from the keys. The page shows each at once (the wardrive
/// tells its listeners up to a third of a second later), and for a while what a STOP did: nothing
/// asks, and no note lies over the map or the keys.
class DriveKeys extends ChangeNotifier {
  DriveKeys() {
    Wardrive.I.addListener(_swap);
  }

  /// START is where STOP and PAUSE are: a second tap in a hurry, or one on its way as a drive begins by
  /// itself, is not meant for what came in its place.
  void _swap() {
    if (Wardrive.I.running == _runs) return;
    _runs = !_runs;
    _swapped?.cancel();
    _swapped = Timer(const Duration(milliseconds: 700), () {});
  }

  bool _runs = Wardrive.I.running;
  Timer? _swapped;
  bool get _justCame => _swapped?.isActive ?? false;

  /// One tap starts the drive, all of it: the recording, and the Recon's own wardriver when it
  /// was left off (a recording with nothing heard otherwise).
  void start() {
    if (_justCame) return;
    _clear();
    unawaited(Wardrive.I.startSession());
    if (Board.I.unified && Board.I.ctl.wdOn == false) unawaited(Board.I.wdSet(true));
    _swap();
    notifyListeners();
  }

  void pause() {
    if (_justCame) return;
    Wardrive.I.paused ? Wardrive.I.resume() : Wardrive.I.pause();
    notifyListeners();
  }

  /// Stopped, kept, and nothing more recorded until START or the next trip ([Wardrive.held]). Its
  /// name can wait until the car does: the wardrives' list names it.
  void stop() {
    if (_justCame) return;
    _clear();
    last = Wardrive.I.stopSession();
    _swap();
    said = last == null ? 'NOTHING\nHEARD' : 'SAVED';
    _quiet = Timer(const Duration(seconds: 8), () {
      said = null;
      notifyListeners();
    });
    _gone = Timer(const Duration(minutes: 1), () {
      last = null;
      notifyListeners();
    });
    notifyListeners();
  }

  /// The drive just stopped: its figures stay for a minute.
  WdSession? last;

  /// What the STOP did, under START for a few seconds.
  String? said;

  Timer? _quiet, _gone;
  void _clear() {
    _quiet?.cancel();
    _gone?.cancel();
    last = null;
    said = null;
  }

  @override
  void dispose() {
    Wardrive.I.removeListener(_swap);
    _swapped?.cancel();
    _clear();
    super.dispose();
  }
}
