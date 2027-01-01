/// Compile-time channel and feature flags for single-branch trunk development.
///
/// Stable builds (`v*` tags, default) compile with `APP_CHANNEL=stable` so Dart's
/// AOT compiler tree-shakes code guarded by `if (ExpFlags.foo)` out of release APKs.
/// Experimental builds pass `--dart-define=APP_CHANNEL=experimental` and
/// `--dart-define=APP_BUILD_SHA=<short_sha>`.
library;

const appBuildChannel = String.fromEnvironment('APP_CHANNEL', defaultValue: 'stable');
const appBuildSha = String.fromEnvironment('APP_BUILD_SHA', defaultValue: '');
const bool isExperimentalBuild = appBuildChannel == 'experimental';

/// Release-candidate packaging flag (`--dart-define=APP_RC=true`).
/// RC builds always compile with `APP_CHANNEL=stable` so all [ExpFlags] stay false,
/// while packaging side-by-side as `com.ouispy.lite.rc` (`OUI-SPY Lite RC`).
const bool isRcBuild = bool.fromEnvironment('APP_RC', defaultValue: false);

/// Registry of in-progress compile-time feature flags.
///
/// - To add an experiment: define `static const bool myFeature = isExperimentalBuild;`
///   and guard the new behavior with `if (ExpFlags.myFeature) { ... }`.
/// - To graduate to Stable: replace the guard with unconditional code (or set it
///   to `true`) and remove the flag in a small PR.
/// - To discard an experiment: delete the flag and its guarded code (or revert the PR).
abstract final class ExpFlags {
  static const bool enabled = isExperimentalBuild;

  /// Faster USB/BLE firmware flashing (`fwdata64` 4 KB Base64 chunks, legacy mode pause,
  /// and faster reconnect polling during self-update).
  static const bool fastUsbFlash = isExperimentalBuild;

  /// Catalog-driven alert categories & per-category customizable board piezo tones
  /// (`buzzcfg`, `buzztone`, `buzzplay`, and board tone picker in Settings).
  static const bool customAlertTones = isExperimentalBuild;

  /// In-app Android APK self-updater (`app-manifest.json` + `ApkInstaller`) and
  /// always-visible app version/channel summary in Settings.
  static const bool inAppUpdater = isExperimentalBuild;

  /// Hide the redundant top-bar and side-rail Alerts bell buttons (alerts live
  /// inline on the default Track -> Alerts view and via `_AlertBanner`).
  static const bool hideHeaderAlertsBell = isExperimentalBuild;

  /// Accuracy-aware stationary GPS drift filter and trail-recording gate to
  /// suppress indoor/multipath position bouncing without adding motion lag.
  static const bool gpsDriftFilter = isExperimentalBuild;
}
