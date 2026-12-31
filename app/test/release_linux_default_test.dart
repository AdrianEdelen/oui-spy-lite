// A public release carries the Linux app unless --no-linux (since 0.2.268: a release without it
// leaves every Linux install on the one before), for x64 and for arm64 (--no-linux-arm64 leaves
// the arm64 one out), and stops before anything is built, changed or pushed when OrbStack's
// recon-linux or recon-arm, where they are built, is not up; the test channel and a bridge never
// carry it (tool/release.sh, tool/release_env.sh linux_machine_up). The real script runs
// here with a fake orb and a PATH with no flutter on it: where the Linux check lets it by, it
// stops at its next check ("needs flutter"), so nothing is ever built or changed.
@TestOn('mac-os || linux')
library;

import 'dart:io';

import 'package:flutter_test/flutter_test.dart';

void main() {
  late Directory bin;
  setUpAll(() {
    bin = Directory.systemTemp.createTempSync('fake_orb');
    // orb list: recon-linux and recon-arm in the states asked for; orb -m <machine> bash -c ...:
    // whether that machine has Flutter
    File('${bin.path}/orb')
      ..writeAsStringSync('''#!/bin/bash
if [ "\$1" = list ]; then
  echo "recon-arm    \${FAKE_ORB_ARM_STATE:-running}  ubuntu  noble  arm64  2.0 GB"
  echo "recon-linux  \${FAKE_ORB_STATE:-running}  ubuntu  noble  amd64  6.0 GB"
  exit 0
fi
if [ "\$1" = -m ] && [ "\$2" = recon-arm ]; then exit \${FAKE_ORB_ARM_FLUTTER:-0}; fi
if [ "\$1" = -m ]; then exit \${FAKE_ORB_FLUTTER:-0}; fi
exit 0
''')
      ..createSync();
    Process.runSync('chmod', ['+x', '${bin.path}/orb']);
  });
  tearDownAll(() => bin.deleteSync(recursive: true));

  /// release.sh with [args], an orb when [orb] (its machines' [state] and [armState], Flutter in
  /// them or not).
  Future<(int, String)> release(
    List<String> args, {
    bool orb = true,
    String state = 'running',
    bool flutter = true,
    String armState = 'running',
    bool armFlutter = true,
  }) async {
    final r = await Process.run(
      'bash',
      ['tool/release.sh', ...args],
      environment: {
        'HOME': Platform.environment['HOME'] ?? '/tmp',
        'PATH': [if (orb) bin.path, '/usr/bin', '/bin'].join(':'),
        'FAKE_ORB_STATE': state,
        'FAKE_ORB_FLUTTER': flutter ? '0' : '1',
        'FAKE_ORB_ARM_STATE': armState,
        'FAKE_ORB_ARM_FLUTTER': armFlutter ? '0' : '1',
      },
      includeParentEnvironment: false,
    );
    return (r.exitCode, '${r.stderr}'.trim());
  }

  const linuxStop = 'release: the Linux app cannot be built';
  const armStop = 'release: the Linux app for arm64 cannot be built';
  const next = 'release: needs flutter';

  test('a public release builds the Linux app: with recon-linux stopped it stops at once, saying how to go on', () async {
    final (code, err) = await release(['--public'], state: 'stopped');
    expect(code, 1);
    expect(err, startsWith(linuxStop));
    expect(err, contains("OrbStack's recon-linux, where it is built, is not running (orb start recon-linux)"));
    expect(err, contains('or pass --no-linux to leave Linux out of this release'));
  });

  test('no OrbStack, or no Flutter in the machine: stopped the same, with the reason', () async {
    expect((await release(['--public'], orb: false)).$2, contains('there is no OrbStack (orb) on this Mac to build it in'));
    expect((await release(['--public'], flutter: false)).$2, contains("OrbStack's recon-linux has no Flutter in ~/flutter to build it with"));
  });

  test('recon-linux up: the Linux check lets a public release by, with or without --linux', () async {
    for (final args in [
      ['--public'],
      ['--public', '--linux'],
    ]) {
      final (code, err) = await release(args);
      expect((code, err), (1, next), reason: '$args');
    }
  });

  test('--no-linux, the test channel and a bridge never ask for recon-linux', () async {
    for (final args in [
      ['--public', '--no-linux'],
      ['--test'],
      ['--test', '--linux'],
      ['--bridge'],
    ]) {
      final (code, err) = await release(args, state: 'stopped');
      expect((code, err), (1, next), reason: '$args');
    }
  });

  test('a public release builds the arm64 Linux app too: with recon-arm stopped it stops at once, saying how to go on', () async {
    final (code, err) = await release(['--public'], armState: 'stopped');
    expect(code, 1);
    expect(err, startsWith(armStop));
    expect(err, contains("OrbStack's recon-arm, where it is built, is not running (orb start recon-arm)"));
    expect(err, contains('or pass --no-linux-arm64 to leave it out of this release'));
    expect((await release(['--public'], armFlutter: false)).$2, contains("OrbStack's recon-arm has no Flutter in ~/flutter to build it with"));
  });

  test('recon-linux is asked first: both stopped, it is the one named', () async {
    final (_, err) = await release(['--public'], state: 'stopped', armState: 'stopped');
    expect(err, startsWith(linuxStop));
  });

  test('--no-linux-arm64 never asks for recon-arm; --no-linux asks for neither', () async {
    expect(await release(['--public', '--no-linux-arm64'], armState: 'stopped'), (1, next));
    expect(await release(['--public', '--no-linux'], state: 'stopped', armState: 'stopped'), (1, next));
    expect((await release(['--public', '--no-linux-arm64'], state: 'stopped')).$2, startsWith(linuxStop), reason: 'x64 is still built');
  });

  test('the test channel and a bridge never ask for recon-arm', () async {
    for (final args in [
      ['--test'],
      ['--bridge'],
    ]) {
      expect(await release(args, state: 'stopped', armState: 'stopped'), (1, next), reason: '$args');
    }
  });
}
