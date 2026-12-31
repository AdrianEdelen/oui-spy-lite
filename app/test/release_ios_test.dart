// A public release carries the iPhone app unless --no-ios (an unsigned .ipa for AltStore or
// SideStore, tool/pack_ipa.sh), and stops before anything is built, changed or pushed when this
// Mac cannot build it: no iOS SDK in Xcode, or no CocoaPods; the test channel and a bridge never
// carry it (tool/release.sh, tool/release_env.sh ios_tools_up). The real script runs here with
// a fake xcrun and pod, the other tools it looks for faked too, a HOME of its own and an empty
// Android SDK: where the iPhone check lets it by, it stops at its next check ("no Android build
// tools"), so nothing is ever built or changed. And the iPhone build starts afresh (iosfresh), run
// in a folder of its own.
@TestOn('mac-os')
library;

import 'dart:io';

import 'package:flutter_test/flutter_test.dart';

void main() {
  late Directory tmp, tools, pod, sdk;
  setUpAll(() {
    tmp = Directory.systemTemp.createTempSync('release_ios');
    tools = Directory('${tmp.path}/tools')..createSync();
    pod = Directory('${tmp.path}/pod')..createSync();
    sdk = Directory('${tmp.path}/sdk')..createSync();
    void tool(Directory d, String name, String body) {
      File('${d.path}/$name').writeAsStringSync('#!/bin/bash\n$body\n');
      Process.runSync('chmod', ['+x', '${d.path}/$name']);
    }

    // only looked for on PATH before the stop, never run
    for (final n in ['flutter', 'dart', 'gh', 'python3']) {
      tool(tools, n, 'exit 0');
    }
    // xcrun --sdk iphoneos --show-sdk-path: the iOS SDK there or not
    tool(tools, 'xcrun', 'exit \${FAKE_XCRUN:-0}');
    tool(pod, 'pod', 'exit 0');
  });
  tearDownAll(() => tmp.deleteSync(recursive: true));

  /// release.sh with [args], Xcode's iOS SDK there when [sdkThere], CocoaPods when [podThere].
  Future<(int, String)> release(List<String> args, {bool sdkThere = true, bool podThere = true}) async {
    final r = await Process.run(
      'bash',
      ['tool/release.sh', ...args],
      environment: {
        'HOME': tmp.path,
        'PATH': [tools.path, if (podThere) pod.path, '/usr/bin', '/bin'].join(':'),
        'ANDROID_HOME': sdk.path,
        'OUISPY_RELEASE_DIR': '${tmp.path}/keys',
        'FAKE_XCRUN': sdkThere ? '0' : '1',
      },
      includeParentEnvironment: false,
    );
    return (r.exitCode, '${r.stderr}'.trim());
  }

  const iosStop = 'release: the iPhone app cannot be built';
  String next() => 'no Android build tools under ${sdk.path}';

  test('a public release builds the iPhone app: with no iOS SDK in Xcode it stops at once, saying how to go on', () async {
    final (code, err) = await release(['--public', '--no-linux'], sdkThere: false);
    expect(code, 1);
    expect(err, startsWith(iosStop));
    expect(err, contains('Xcode has no iOS SDK on this Mac (Xcode, Settings, Components: iOS)'));
    expect(err, contains('or pass --no-ios to leave the iPhone out of this release'));
  });

  test('no CocoaPods: stopped the same, with the reason', () async {
    final (code, err) = await release(['--public', '--no-linux'], podThere: false);
    expect(code, 1);
    expect(err, startsWith(iosStop));
    expect(err, contains('there is no CocoaPods (pod) on this Mac (brew install cocoapods)'));
  });

  test('the iOS SDK and CocoaPods here: the iPhone check lets a public release by, with or without --ios', () async {
    for (final args in [
      ['--public', '--no-linux'],
      ['--public', '--no-linux', '--ios'],
    ]) {
      expect(await release(args), (1, next()), reason: '$args');
    }
  });

  test("the iPhone app is built afresh: a simulator build's libraries and Flutter's iOS records go, the Mac's and Android's stay", () async {
    // Flutter keeps the native libraries it builds in one folder for the iPhone and the
    // simulator, and a release build after a simulator one found its record up to date and took
    // the simulator's (tool/pack_ipa.sh refused them): release.sh's iosfresh, run as it is
    final w = Directory('${tmp.path}/work')..createSync();
    void touch(String p) => File('${w.path}/$p').createSync(recursive: true);
    for (final p in [
      'build/native_assets/ios/objective_c.framework/objective_c',
      'build/native_assets/macos/objective_c.framework/objective_c',
      'build/ios/iphoneos/Runner.app/Runner',
      '.dart_tool/flutter_build/sim/debug_unpack_ios.stamp',
      '.dart_tool/flutter_build/run/debug_ios_lldb_init.stamp',
      '.dart_tool/flutter_build/dev/release_unpack_ios.stamp',
      '.dart_tool/flutter_build/mac/compile_macos_framework.stamp',
      '.dart_tool/flutter_build/apk/android_aot_release_android-arm64.stamp',
    ]) {
      touch(p);
    }
    final fn = RegExp(r'^iosfresh\(\) \{\n[\s\S]*?\n\}', multiLine: true).firstMatch(File('tool/release.sh').readAsStringSync())![0]!;
    final r = await Process.run('bash', ['-c', 'set -euo pipefail\n$fn\niosfresh'], workingDirectory: w.path);
    expect(r.exitCode, 0, reason: '${r.stderr}');
    bool there(String p) => FileSystemEntity.typeSync('${w.path}/$p') != FileSystemEntityType.notFound;
    expect(there('build/native_assets/ios'), isFalse);
    expect(there('build/ios/iphoneos/Runner.app'), isFalse);
    for (final d in ['sim', 'run', 'dev']) {
      expect(there('.dart_tool/flutter_build/$d'), isFalse, reason: d);
    }
    expect(there('build/native_assets/macos/objective_c.framework/objective_c'), isTrue);
    for (final d in ['mac', 'apk']) {
      expect(there('.dart_tool/flutter_build/$d'), isTrue, reason: d);
    }
  });

  test('--no-ios, the test channel and a bridge never ask for Xcode or CocoaPods', () async {
    for (final args in [
      ['--public', '--no-linux', '--no-ios'],
      ['--test'],
      ['--test', '--ios'],
      ['--bridge'],
    ]) {
      expect(await release(args, sdkThere: false, podThere: false), (1, next()), reason: '$args');
    }
  });
}
