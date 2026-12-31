import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/add_to_car.dart';

// The user, 12-14: Android Auto lists the app only as installed with the store's name on it, which an update from GitHub
// takes off. ADD TO CAR, on the Mac and Linux apps, puts it on over a cable.
void main() {
  late Directory dir;
  late File adb, apk;
  setUp(() async {
    dir = await Directory.systemTemp.createTemp('addcar');
    adb = await File('${dir.path}/adb').create();
    apk = await File('${dir.path}/app.apk').writeAsString('apk');
  });
  tearDown(() => dir.delete(recursive: true));

  /// A pretend adb: what it answers to each call, and what it was asked.
  AddToCar car({String devices = 'List of devices attached\nR5ABC123 device usb:1-1 product:x model:Pixel_9a device:y\n', String install = 'Performing Streamed Install\nSuccess\n',
      String installer = 'com.android.vending', bool auto = true, List<List<String>>? calls, bool withAdb = true}) {
    final c = AddToCar(
      paths: [if (withAdb) adb.path],
      run: (exe, args) async {
        calls?.add(args);
        final out = switch (args) {
          ['devices', '-l'] => devices,
          [_, _, 'install', ...] => install,
          [_, _, 'shell', 'dumpsys', ...] => '  installerPackageName=$installer\n  versionName=0.2.341\n',
          [_, _, 'shell', 'pm', ...] => auto ? 'package:com.google.android.projection.gearhead\n' : '',
          _ => '',
        };
        return ProcessResult(1, 0, out, '');
      },
    );
    c.fetch = (_) async => apk;
    return c;
  }

  test('installs the newest phone app with the store name on it, data kept', () async {
    final calls = <List<String>>[];
    final c = car(calls: calls);
    await c.run();
    expect(c.step, CarStep.done);
    expect(calls.map((c) => c.join(' ')), contains('-s R5ABC123 install -r -i com.android.vending ${apk.path}'));
    expect(c.says, contains('Pixel 9a'));
    expect(c.says, contains('Unknown sources'));
  });

  test('no adb: says how to get it', () async {
    final c = car(withAdb: false);
    await c.run();
    expect(c.step, CarStep.noAdb);
    expect(c.says, contains('adb'));
  });

  test('no phone, a phone that has not allowed this computer, two phones', () async {
    var c = car(devices: 'List of devices attached\n\n');
    await c.run();
    expect(c.step, CarStep.noPhone);
    expect(c.says, contains('USB debugging'));
    c = car(devices: 'List of devices attached\nR5ABC123 unauthorized usb:1-1\n');
    await c.run();
    expect(c.step, CarStep.allow);
    expect(c.says, contains('Allow'));
    c = car(devices: 'List of devices attached\nA device usb:1\nB device usb:2\n');
    await c.run();
    expect(c.step, CarStep.many);
  });

  test('an emulator is no phone', () async {
    final c = car(devices: 'List of devices attached\nemulator-5554 device product:sdk\n');
    await c.run();
    expect(c.step, CarStep.noPhone);
  });

  test('a copy signed by another key is left alone, with what to do', () async {
    final c = car(install: 'Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: Existing package signatures do not match]\n');
    await c.run();
    expect(c.step, CarStep.failed);
    expect(c.says, contains('Uninstall it on the phone first'));
  });

  test('installed but not named the store: not called done', () async {
    final c = car(installer: 'com.google.android.packageinstaller');
    await c.run();
    expect(c.step, CarStep.failed);
  });

  test('no Android Auto on the phone', () async {
    final c = car(auto: false);
    await c.run();
    expect(c.step, CarStep.done);
    expect(c.says, contains('no Android Auto'));
  });

  test('reads adb and dumpsys as they print', () {
    expect(readDevices('List of devices attached\nX device usb:1 model:Pixel_9\n').single.model, 'Pixel 9');
    expect(readInstaller('    installerPackageName=com.android.vending\n'), 'com.android.vending');
    expect(installFailure('Success'), isNull);
    expect(installFailure('adb: failed to install x: Failure [INSTALL_FAILED_VERSION_DOWNGRADE]'), contains('newer build'));
  });
}
