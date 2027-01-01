// The Recon's position from this phone (Settings > Recon GPS): while a Recon (or an OUI SPY on the
// OUI SPY build of its firmware, which has no GPS: always the phone's) is connected on
// USB or Bluetooth and the setting is Phone or Auto, the phone's GPS goes to it about once a
// second (`gps phone <lat> <lon> <acc> <unix>`, oui-spy-recon-blue rb_gps.h), and it uses that
// wherever it would use its own GPS: wardrive lines, its detections, its place on the mesh and
// its screen, all marked phone. Onboard sends nothing and tells the Recon to use only its own.
import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:geolocator/geolocator.dart';

import 'desk.dart' show thisMachine;
import 'gps_keep.dart';
import 'linux_location.dart';
import '../main.dart';
import '../views/map_edit.dart' show locationOk;
import '../views/map_glide.dart' show fixMotion, liveLocation;
import 'blue_modes.dart';
import 'exp_flags.dart';
import 'firmware.dart' show FwRun;
import 'steady.dart';
import 'wardrive.dart' show Wardrive;

class ReconGps extends ChangeNotifier {
  ReconGps._();
  static final I = ReconGps._();

  /// What this phone is doing for the Recon, one line for Settings.
  String info = '';
  Position? last;
  int sent = 0;

  GpsKeep? _sub;
  bool _started = false, _streaming = false, _starting = false;
  String _toldSrc = ''; // the setting the connected Recon was last told
  bool _wasRecon = false;

  /// Once, from main(): follows the board and the setting.
  void start() {
    if (_started) return;
    _started = true;
    // the Recon's GPS setting rules the map (the user, 2026-12-10: "Its on recon gps", "Make sure if
    // its only on recon gps thats where we get it"): set to its own GPS (onboard) or to prefer it
    // (auto), its receiver is the frame; onboard alone, the phone's GPS is never used at all
    Wardrive.boardFrame = () => Board.I.ctl.gpsSrc == 'onboard' || Board.I.ctl.gpsSrc == 'auto';
    Wardrive.phoneAllowed = () => Board.I.ctl.gpsSrc != 'onboard';
    Board.I.addListener(_check);
    App.I.s.addListener(_check);
    Timer.periodic(const Duration(seconds: 1), (_) => _send());
    _check();
  }

  /// A Recon's setting (Settings > Recon GPS); the OUI SPY build of its firmware has no GPS of
  /// its own, so it always takes the phone's.
  String get setting => Board.I.family == BoardFamily.recon ? App.I.s.reconGps : 'phone';
  bool get _recon => Board.I.local && Board.I.unified;
  bool get wants => _recon && setting != 'onboard';
  bool get streaming => _streaming;

  /// What the Recon says it uses: phone | onboard | none ('' before it said).
  String get reconUses => Board.I.ctl.gpsUse;

  void _check() {
    final recon = _recon;
    if (!recon) {
      if (_wasRecon) {
        _wasRecon = false;
        _toldSrc = '';
      }
      _stop(tell: false);
      return;
    }
    _wasRecon = true;
    if (_toldSrc != setting) {
      _toldSrc = setting;
      // the setting, then its state (GPSST)
      Future.microtask(() async {
        if (ExpFlags.fastUsbFlash && FwRun.I.running) return;
        if (setting == 'onboard') await Board.I.send(ReconCmd.gpsPhoneOff);
        await Board.I.send(ReconCmd.gpsSrc(setting));
      });
    }
    if (wants) {
      _begin();
    } else {
      _stop(tell: false); // `gps phone off` went with the setting
    }
  }

  Future<void> _begin() async {
    if (_streaming || _starting) return;
    _starting = true;
    bool ok;
    try {
      ok = await locationOk();
    } catch (_) {
      ok = false;
    }
    // Linux with no GeoClue: nothing would ever come; said in words, not a fix waited for
    final none = ok ? await LinuxLocation.whyNone() : null;
    _starting = false;
    if (!ok || none != null) {
      info = none ?? 'location is off or not allowed on $thisMachine';
      notifyListeners();
      return;
    }
    if (!wants || _streaming) return;
    _streaming = true;
    info = 'waiting for a GPS fix on $thisMachine';
    _sub = GpsKeep(
      liveLocation,
      name: 'for the Recon',
      (p) {
        last = p;
        notifyListeners();
        _send(); // each fix as it comes, not on a timer of its own (a fix sent twice, the next missed)
      },
      onError: (_) {
        if (_sub?.off == true) return; // location is off: said by onOff
        info = 'no GPS fix on $thisMachine yet';
        notifyListeners();
      },
      // the phone's location switched off: nothing is asked for (no question popping up); on
      // again, its fixes go to the Recon again by themselves
      onOff: (off) {
        info = off ? 'location is off on $thisMachine' : 'waiting for a GPS fix on $thisMachine';
        notifyListeners();
      },
    );
    notifyListeners();
  }

  void _stop({required bool tell}) {
    if (!_streaming && _sub == null) return;
    _sub?.cancel();
    _sub = null;
    _streaming = false;
    last = null;
    info = '';
    if (tell) Board.I.send(ReconCmd.gpsPhoneOff);
    notifyListeners();
  }

  Position? _sentFix;
  DateTime _sentAt = DateTime.fromMillisecondsSinceEpoch(0);

  /// Each new fix as it comes; the timer resends the newest only when none went for over a
  /// second (a still phone may not report one each second; under 3 s old). Each carries how
  /// old it is, so the Recon places it at the time it was taken, not when it got there.
  Future<void> _send() async {
    if (ExpFlags.fastUsbFlash && FwRun.I.running) return;
    final p = last;
    if (!_streaming || p == null || !wants) return;
    final now = timeNow();
    if (identical(p, _sentFix) && now.difference(_sentAt).inMilliseconds < 1200) return;
    final ageMs = now.difference(p.timestamp).inMilliseconds.abs();
    if (ageMs >= 3000) {
      last = null;
      await Board.I.sendQuiet(ReconCmd.gpsPhoneOff).catchError((_) => false);
      if (!_streaming || last != null) return;
      info = 'the ${thisMachine.substring(5)}\'s fix is ${ageMs ~/ 1000}s old: not sent';
      notifyListeners();
      return;
    }
    if (p.accuracy <= 0 || (p.latitude == 0 && p.longitude == 0)) return;
    _sentFix = p;
    _sentAt = now;
    final (mps, crs) = fixMotion(p);
    // (a car's radio that can only guess what time it is does not set the Recon's clock by that)
    final at = SteadyClock.I.known == null ? null : now;
    if (await Board.I.sendQuiet(ReconCmd.gpsPhone(p.latitude, p.longitude, p.accuracy, at, ageMs: ageMs, mps: mps, crs: crs))) {
      sent++;
      info = 'sending $thisMachine\'s GPS, ±${p.accuracy.round()} m';
      notifyListeners();
    }
  }
}
