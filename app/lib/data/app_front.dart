// Whether the app is in front: its screen showing. On Android the app goes on running with no
// screen (LinkService keeps the process, and since 0.2.217 the engine), its pages still built,
// so a page on view (shown.dart) can be on view to nobody. FPV and the SDR hold the Recon's C5
// only while the app is in front as well (fpv.dart, sdr.dart): held from a pocket, the C5 never
// went back to scanning, and the wardrive found nothing for as long as the phone stayed there.
import 'package:flutter/widgets.dart';

class AppFront extends ValueNotifier<bool> {
  AppFront._() : super(true);
  static final I = AppFront._();

  AppLifecycleListener? _life;

  static bool _isFront(AppLifecycleState s) => s == AppLifecycleState.resumed || s == AppLifecycleState.inactive;

  /// Follows the app's lifecycle from now on (main.dart, once the binding is up). Without a
  /// binding (a plain test) the app counts as in front, and tests set [value] themselves.
  void follow() {
    if (_life != null) return;
    try {
      final now = WidgetsBinding.instance.lifecycleState;
      if (now != null) value = _isFront(now);
      _life = AppLifecycleListener(onStateChange: (s) => value = _isFront(s));
    } catch (_) {}
  }
}
