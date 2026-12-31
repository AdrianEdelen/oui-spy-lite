// The desktop builds (macOS, Linux; Windows builds too): what they are called in the app's
// words, the key their shortcuts hold, and their window.
//
// The Mac app and the Linux app are the phone app on a computer: the same screens, with what a
// phone does through Android (USB OTG, a foreground service, notification-channel tones, an APK
// installer) done the computer's way. Tests run as a phone unless they override the platform
// (debugDefaultTargetPlatformOverride), so these read [defaultTargetPlatform].
import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

import 'car_screen.dart';

/// A desktop build: macOS, Linux or Windows.
bool get deskBuild => switch (defaultTargetPlatform) {
  TargetPlatform.macOS || TargetPlatform.windows || TargetPlatform.linux => true,
  _ => false,
};

/// The Mac app (its words say Mac; Linux and Windows say computer).
bool get deskMac => defaultTargetPlatform == TargetPlatform.macOS;

/// The machine the app runs on, as its words name it: "Mac" or "computer".
String get deskName => deskMac ? 'Mac' : 'computer';

/// Where the app runs, in its words: "phone", "car radio" (one that runs Android itself: car_screen.dart),
/// "Mac" or "computer".
String get machineName => deskBuild ? deskName : (CarScreen.I.facts.radio() ? 'car radio' : 'phone');

/// "this phone", "this car radio", "this Mac", "this computer".
String get thisMachine => 'this $machineName';

/// "the phone", "the car radio", "the Mac", "the computer".
String get theMachine => 'the $machineName';

/// [machineName] at the start of a label: "Phone", "Car radio", "Mac", "Computer".
String get machineCap => machineName[0].toUpperCase() + machineName.substring(1);

/// The app as its words name it on this machine: "the Mac app", "the desktop app", "the phone app".
String get thisApp => deskBuild ? (deskMac ? 'the Mac app' : 'the desktop app') : 'the $machineName app';

/// The key a desktop's shortcuts hold: Command on the Mac, Control on Linux and Windows (where the
/// Super key belongs to the desktop itself).
bool deskModifierHeld() {
  final k = HardwareKeyboard.instance;
  return deskMac ? k.isMetaPressed && !k.isControlPressed : k.isControlPressed && !k.isMetaPressed;
}

/// How a shortcut is written on this machine: "⌘F" on the Mac, "Ctrl+F" elsewhere.
String deskKey(String key) => deskMac ? '⌘$key' : 'Ctrl+$key';

/// The desktop's window, through the runner (MainFlutterWindow.swift, my_application.cc).
class DeskWindow {
  static const _ch = MethodChannel('ouispy/desk');

  /// The window fills the screen ([on]), or goes back to how it was. Nothing on a phone.
  static Future<void> fullScreen(bool on) async {
    if (!deskBuild) return;
    try {
      await _ch.invokeMethod<void>('fullScreen', {'on': on});
    } catch (_) {} // a runner without it (Windows): the page fills the window, as before
  }
}
