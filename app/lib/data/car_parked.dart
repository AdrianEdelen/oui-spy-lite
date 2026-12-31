// Whether the car stands. The FPV receiver's picture shows on a car's screen whenever it is opened, parked or not.
import 'car_screen.dart';
import 'steady.dart';
import 'wardrive.dart';

/// Stood so long, in seconds, it is parked: longer than most lights stay red.
const carParkedS = 30.0;

/// Faster than this it rolls (m/s): a fix wanders a little where the car stands.
const _rolls = 1.5;

double? _since; // standing since then, as far as it was looked at
double _looked = double.negativeInfinity;

/// A picture that moves may show: always, on the phone and on a car's screen, parked or rolling (the user: "fpv video on the
/// head unit app whenever we feel like it"). The car's speed is still looked at for [carParked].
bool carPictureOk() => true;

/// Whether the car stands, parked: stood [carParkedS] s at under 1.5 m/s. Where nothing says how fast it goes, it is not.
bool carParked() {
  if (!CarScreen.I.on) return true;
  final now = SteadyClock.I.ran, w = Wardrive.I;
  final phone = w.phoneLiveFresh ? w.phoneLive.value : null, board = (clockNow() - w.fixTs).abs() < 5 ? w.fix : null;
  final known = phone?.mps ?? board?.mps;
  if (known == null || known > _rolls) {
    _since = null;
  } else if (_since == null || now - _looked > 5) {
    _since = now;
  }
  _looked = now;
  return _since != null && now - _since! >= carParkedS;
}

/// (a test's)
void carParkedForget() => _since = null;
