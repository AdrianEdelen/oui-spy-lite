import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/exp_flags.dart';

void main() {
  test('ExpFlags match build channel and stay false in Stable/RC', () {
    expect(ExpFlags.enabled, isExperimentalBuild);
    expect(ExpFlags.fastUsbFlash, isExperimentalBuild);
    expect(ExpFlags.customAlertTones, isExperimentalBuild);
    expect(ExpFlags.inAppUpdater, isExperimentalBuild);
    expect(ExpFlags.hideHeaderAlertsBell, isExperimentalBuild);
    expect(ExpFlags.gpsDriftFilter, isExperimentalBuild);

    if (!isExperimentalBuild) {
      expect(ExpFlags.enabled, isFalse);
      expect(ExpFlags.fastUsbFlash, isFalse);
      expect(ExpFlags.customAlertTones, isFalse);
      expect(ExpFlags.inAppUpdater, isFalse);
      expect(ExpFlags.hideHeaderAlertsBell, isFalse);
      expect(ExpFlags.gpsDriftFilter, isFalse);
    }

    // RC builds must always pass APP_CHANNEL=stable so experimental flags remain off.
    if (isRcBuild) {
      expect(isExperimentalBuild, isFalse);
      expect(ExpFlags.enabled, isFalse);
      expect(ExpFlags.fastUsbFlash, isFalse);
      expect(ExpFlags.customAlertTones, isFalse);
      expect(ExpFlags.inAppUpdater, isFalse);
      expect(ExpFlags.hideHeaderAlertsBell, isFalse);
      expect(ExpFlags.gpsDriftFilter, isFalse);
    }
  });
}
