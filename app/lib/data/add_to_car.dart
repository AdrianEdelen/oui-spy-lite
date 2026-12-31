// ADD TO CAR (desktop): puts the phone app on an Android phone over a USB cable so that Android Auto lists it.
//
// Android Auto lists an app from outside its store only when the store's name is on the install (and Unknown sources is on
// in Android Auto's developer settings, which no app can read). An app that updates itself from GitHub goes through
// Android's own installer and loses that name; no app can put it back on itself. Android's adb can: `adb install -i
// com.android.vending`. So the Mac or Linux app does it: it finds adb (Android's platform tools, from Google, installed on
// this computer), finds the phone, fetches the newest signed phone app from the public releases (UpdateSource: GitHub's
// hosts only, its size and sha256 checked against the signed manifest), installs it over the one there (its data kept)
// with the store's name on it, then reads back who Android says installed it.
import 'dart:async';
import 'dart:io';

import 'package:flutter/foundation.dart';
import 'package:path_provider/path_provider.dart';

import 'release_manifest.dart';
import 'update_source.dart';

/// The phone app's package.
const phoneApp = 'com.colonelpanic.ouispy.ouispy_mesh';

/// The name Android Auto wants on an install (car_screen.dart [CarFacts.storeTag]).
const storeTag = 'com.android.vending';

/// Where it stands.
enum CarStep { idle, noAdb, noPhone, allow, many, fetching, installing, done, failed }

/// A phone as adb lists it.
class AdbPhone {
  const AdbPhone(this.serial, this.state, this.model);
  final String serial;

  /// device (ready), unauthorized (the phone has not allowed this computer yet), offline, ...
  final String state;
  final String model;

  bool get ready => state == 'device';
}

/// `adb devices -l`, read: phones only (no emulators).
List<AdbPhone> readDevices(String out) {
  final phones = <AdbPhone>[];
  for (final line in out.split('\n').skip(1)) {
    final f = line.trim().split(RegExp(r'\s+'));
    if (f.length < 2 || f[0].isEmpty || f[0].startsWith('emulator-') || f[0].startsWith('*')) continue;
    final model = f.firstWhere((w) => w.startsWith('model:'), orElse: () => '').replaceFirst('model:', '').replaceAll('_', ' ');
    phones.add(AdbPhone(f[0], f[1], model));
  }
  return phones;
}

/// What `adb install` said, in a line for the button; null: it went in.
String? installFailure(String out) {
  if (RegExp(r'^\s*Success\s*$', multiLine: true).hasMatch(out)) return null;
  if (out.contains('INSTALL_FAILED_UPDATE_INCOMPATIBLE')) {
    return 'The app on the phone is signed by another key. Uninstall it on the phone first (its data goes with it), then try again.';
  }
  if (out.contains('INSTALL_FAILED_VERSION_DOWNGRADE')) return 'The phone has a newer build than the newest release. Nothing changed.';
  if (out.contains('INSTALL_FAILED_INSUFFICIENT_STORAGE')) return 'The phone is out of space.';
  if (out.contains('INSTALL_FAILED_USER_RESTRICTED')) return 'The phone refused: turn on Install via USB in its Developer options, then try again.';
  final why = RegExp(r'Failure \[([A-Z_]+)').firstMatch(out)?.group(1);
  return why != null ? 'The phone refused it: $why.' : 'The install did not finish. Check the cable and try again.';
}

/// Who Android says installed the app, from `dumpsys package`; null: not installed or not told.
String? readInstaller(String out) => RegExp(r'installerPackageName=(\S+)').firstMatch(out)?.group(1);

typedef Runner = Future<ProcessResult> Function(String exe, List<String> args);

class AddToCar extends ChangeNotifier {
  AddToCar({Runner? run, this.paths}) : _run = run ?? _system;
  static final I = AddToCar();

  static Future<ProcessResult> _system(String exe, List<String> args) =>
      Process.run(exe, args).timeout(const Duration(minutes: 3), onTimeout: () => ProcessResult(0, 124, '', 'timed out'));
  final Runner _run;

  /// Where adb is looked for (a test sets its own).
  final List<String>? paths;

  CarStep step = CarStep.idle;

  /// The line under the button: what it does now, or what it found.
  String says = 'Plug the phone in with a USB cable, then press ADD TO CAR. Its data stays.';

  /// Downloading: 0..1.
  double? part;
  bool get busy => step == CarStep.fetching || step == CarStep.installing;

  void _say(CarStep s, String line, {double? got}) {
    step = s;
    says = line;
    part = got;
    notifyListeners();
  }

  /// Every place Android's adb is put: Android Studio's SDK, Homebrew, Linux packages, the PATH.
  List<String> get _places {
    if (paths != null) return paths!;
    final home = Platform.environment['HOME'] ?? '';
    final path = (Platform.environment['PATH'] ?? '').split(':').where((d) => d.isNotEmpty).map((d) => '$d/adb');
    final sdk = Platform.environment['ANDROID_HOME'] ?? Platform.environment['ANDROID_SDK_ROOT'];
    return [
      if (sdk != null) '$sdk/platform-tools/adb',
      '$home/Library/Android/sdk/platform-tools/adb',
      '$home/Android/Sdk/platform-tools/adb',
      '/opt/homebrew/bin/adb',
      '/usr/local/bin/adb',
      '/usr/bin/adb',
      '$home/platform-tools/adb',
      ...path,
    ];
  }

  Future<String?> findAdb() async {
    for (final p in _places) {
      if (await File(p).exists()) return p;
    }
    return null;
  }

  /// How to get adb here, in a line.
  static String get getAdb => switch (defaultTargetPlatform) {
    TargetPlatform.macOS => 'This Mac needs Android\'s adb: in Terminal, brew install android-platform-tools (or install Android Studio). Then press ADD TO CAR again.',
    _ => 'This computer needs Android\'s adb: in a terminal, sudo apt install adb (Fedora: sudo dnf install android-tools). Then press ADD TO CAR again.',
  };

  static const allowSteps =
      'On the phone: Settings > About phone > Software information, tap Build number 7 times. Then Settings > Developer options > USB debugging on. '
      'Plug in again and tap Allow on the phone.';

  /// Fetches the newest phone app (a test passes its own file).
  Future<File> Function(void Function(double) progress)? fetch;

  Future<File> _fetch(void Function(double) progress) async {
    final src = UpdateSource(publicRepo);
    final rel = await src.newest(app: appId, suffix: '.apk');
    if (rel == null) throw const SourceError('no phone app in the releases');
    final f = rel.manifest.fileEnding('.apk')!;
    final dir = Directory('${(await getApplicationSupportDirectory()).path}/add_to_car');
    await dir.create(recursive: true);
    final apk = File('${dir.path}/${rel.build}-${f.sha256}.apk');
    if (await apk.exists() && await apk.length() == f.size && await sha256OfFile(apk) == f.sha256) return apk;
    await for (final old in dir.list()) {
      if (old is File) await old.delete();
    }
    final part = await src.download(rel, f, File('${apk.path}.part'), progress: (got, size) => progress(size > 0 ? got / size : 0));
    return part.rename(apk.path);
  }

  Future<void> run() async {
    if (busy) return;
    final adb = await findAdb();
    if (adb == null) return _say(CarStep.noAdb, getAdb);
    final ProcessResult listed;
    try {
      listed = await _run(adb, ['devices', '-l']);
    } catch (_) {
      return _say(CarStep.noAdb, getAdb);
    }
    final phones = readDevices('${listed.stdout}');
    if (phones.isEmpty) return _say(CarStep.noPhone, 'No phone found. Plug it in with a cable that carries data. $allowSteps');
    final ready = phones.where((p) => p.ready).toList();
    if (ready.isEmpty) {
      return _say(CarStep.allow, phones.any((p) => p.state == 'unauthorized') ? 'Tap Allow on the phone (always allow from this computer), then press ADD TO CAR again.' : allowSteps);
    }
    if (ready.length > 1) return _say(CarStep.many, 'More than one phone is plugged in. Leave only the one for the car, then press ADD TO CAR again.');
    final phone = ready.single;
    final named = phone.model.isEmpty ? 'the phone' : phone.model;
    _say(CarStep.fetching, 'Getting the newest OUI SPY Recon from GitHub...', got: 0);
    final File apk;
    try {
      apk = await (fetch ?? _fetch)((p) => _say(CarStep.fetching, 'Getting the newest OUI SPY Recon from GitHub: ${(p * 100).round()}%', got: p));
    } on ReleaseRefused catch (e) {
      return _say(CarStep.failed, 'The release failed its signature check, so nothing was installed ($e).');
    } catch (e) {
      return _say(CarStep.failed, 'Could not get the app from GitHub ($e). Check the internet and try again.');
    }
    _say(CarStep.installing, 'Installing on $named. Keep it plugged in...');
    final ProcessResult put;
    try {
      put = await _run(adb, ['-s', phone.serial, 'install', '-r', '-i', storeTag, apk.path]);
    } catch (e) {
      return _say(CarStep.failed, 'adb could not run ($e).');
    }
    final failed = installFailure('${put.stdout}\n${put.stderr}');
    if (failed != null) return _say(CarStep.failed, failed);
    final asked = await _run(adb, ['-s', phone.serial, 'shell', 'dumpsys', 'package', phoneApp]);
    final by = readInstaller('${asked.stdout}');
    if (by != storeTag) return _say(CarStep.failed, 'It installed, but Android names ${by ?? 'nobody'} as its installer, so the car may not list it. Try again.');
    final auto = await _run(adb, ['-s', phone.serial, 'shell', 'pm', 'list', 'packages', 'com.google.android.projection.gearhead']);
    final hasAuto = '${auto.stdout}'.contains('gearhead');
    _say(
      CarStep.done,
      hasAuto
          ? 'Done: on $named and ready for the car. Once only: in Android Auto, three dots > Developer settings > Unknown sources on '
                '(no dots: tap Version ten times). Then reconnect the car. After the app updates itself, press ADD TO CAR again.'
          : 'Installed on $named, but this phone has no Android Auto. Install it from the Play Store, then reconnect the car.',
    );
  }
}
