// The updater (updater.dart) takes only what its source verified, and only a build higher than
// its own: an older or equal one is never offered nor installed, a refusal is said as one. A
// build pointed at the public repo carries no token, and a token once typed into Settings is
// not kept. On the Mac a new version must pass codesign, under this app's team when it has one.
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/release_manifest.dart';
import 'package:ouispy_mesh/data/update_source.dart';
import 'package:ouispy_mesh/data/updater.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _sum = 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad';

FoundRelease _rel(int build) {
  final v = '0.2.${build - 2}';
  return FoundRelease(ReleaseManifest(app: appId, version: v, build: build, channel: publicRepo, files: [ReleaseFile('oui-spy-recon-$v.apk', 3, _sum)]), {});
}

FoundRelease _plugin(String version) =>
    FoundRelease(ReleaseManifest(app: takPluginId, version: version, build: 1, channel: publicRepo, files: [ReleaseFile('oui-spy-tak-plugin-$version.apk', 3, _sum)]), {});

/// A source that answers as told, without GitHub.
class _Source extends UpdateSource {
  _Source(this.answer) : super(publicRepo);
  Object? answer;
  @override
  Future<FoundRelease?> newest({required String app, required String suffix, bool prereleases = false, Map<String, String> keys = releaseKeys}) async {
    final a = answer;
    if (a is Exception) throw a;
    return a as FoundRelease?;
  }
}

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();
  setUp(() => SharedPreferences.setMockInitialValues({}));

  test('only a build higher than its own is offered', () async {
    final u = Updater.I..build = 231;
    for (final (b, state) in [(230, 'up to date'), (231, 'up to date'), (232, 'version 0.2.230 is ready (signed, from GitHub)')]) {
      u.source = _Source(_rel(b));
      final f = await u.check();
      expect(u.state, state, reason: 'build $b');
      expect(f?.build, b > 231 ? b : null, reason: 'build $b');
      expect(u.found?.build, b > 231 ? b : null);
    }
  });

  test('a refusal is said as one, and nothing is offered', () async {
    final u = Updater.I..build = 231;
    u.source = _Source(const ReleaseRefused('its signature does not verify'));
    expect(await u.check(), isNull);
    expect(u.state, 'refused: its signature does not verify');
    u.source = _Source(const SourceError('no connection to GitHub'));
    expect(await u.check(), isNull);
    expect(u.state, 'no connection to GitHub');
    u.source = _Source(null);
    expect(await u.check(), isNull);
    expect(u.state, 'no release on ${Updater.repo} yet');
  });

  test('install refuses a build that is not newer, before fetching anything', () async {
    final u = Updater.I..build = 231;
    final said = <String>[];
    await u.install(_rel(231), say: said.add);
    await u.install(_rel(200), say: said.add);
    expect(said, ['refused: build 231 is not newer than this one (231)', 'refused: build 200 is not newer than this one (231)']);
  });

  test("nothing that is not this app's is installed: the TAK plugin went (2026-11-25)", () async {
    final said = <String>[];
    await Updater.I.install(_plugin('0.1.1'), say: said.add);
    expect(said, ['refused: oui-spy-tak-plugin is not this app']);
  });

  test("Linux: the update swaps only a folder holding the bundle alone, never one with the user's files", () async {
    final d = await Directory.systemTemp.createTemp('bundle-test');
    try {
      File('${d.path}/ouispy_mesh').writeAsStringSync('');
      Directory('${d.path}/lib').createSync();
      Directory('${d.path}/data').createSync();
      expect(await Updater.linuxBundleAlone(d.path, 'ouispy_mesh'), isTrue);
      File('${d.path}/holiday.jpg').writeAsStringSync('');
      expect(await Updater.linuxBundleAlone(d.path, 'ouispy_mesh'), isFalse, reason: 'unpacked loose into Downloads');
      File('${d.path}/holiday.jpg').deleteSync();
      Directory('${d.path}/data').deleteSync();
      expect(await Updater.linuxBundleAlone(d.path, 'ouispy_mesh'), isFalse, reason: 'no bundle');
    } finally {
      await d.delete(recursive: true);
    }
  });

  test('a build for the public repo carries no token; a typed token and repo are not kept', () async {
    expect(Updater.repo, publicRepo, reason: 'a build names another repo only for a test channel');
    expect(Updater.token, '');
    SharedPreferences.setMockInitialValues({'updateToken': 'ghp_typed', 'updateRepo': 'someone/else', 'updateAuto': false});
    await Updater.I.load();
    final p = await SharedPreferences.getInstance();
    expect(p.containsKey('updateToken'), isFalse);
    expect(p.containsKey('updateRepo'), isFalse);
    expect(Updater.I.auto, isFalse);
  });

  group('the Mac', () {
    test("a team read from codesign's words", () {
      expect(Updater.macTeamIn('Executable=/x\nTeamIdentifier=AB12CD34EF\nSealed Resources version=2'), 'AB12CD34EF');
      expect(Updater.macTeamIn('Signature=adhoc\nTeamIdentifier=not set'), '');
      expect(Updater.macTeamRequirement('AB12CD34EF'), 'anchor apple generic and certificate leaf[subject.OU] = "AB12CD34EF"');
    });

    test('a new version must pass codesign, and carry the team when this app has one', () async {
      final d = await Directory.systemTemp.createTemp('mac-sign-test');
      try {
        // an app bundle of one executable, signed ad hoc as this Mac's own builds are
        final app = Directory('${d.path}/OUI SPY.app/Contents/MacOS')..createSync(recursive: true);
        File('/usr/bin/true').copySync('${app.path}/OUI SPY');
        File('${d.path}/OUI SPY.app/Contents/Info.plist').writeAsStringSync(
          '<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>CFBundleExecutable</key><string>OUI SPY</string><key>CFBundleIdentifier</key><string>test.ouispy.sign</string></dict></plist>',
        );
        final bundle = '${d.path}/OUI SPY.app';
        expect((await Process.run('/usr/bin/codesign', ['--force', '--deep', '-s', '-', bundle])).exitCode, 0);
        expect(await Updater.macTeamOf(bundle), '', reason: 'ad hoc: no team');
        expect(await Updater.macSignatureProblem(bundle), isNull);
        expect(await Updater.macSignatureProblem(bundle, team: 'AB12CD34EF'), "it is not signed by this app's developer (AB12CD34EF)");
        // a file slipped into the signed bundle, then its sealed Info.plist changed
        final extra = File('${d.path}/OUI SPY.app/Contents/MacOS/helper')..writeAsStringSync('#!/bin/sh\n');
        expect(await Updater.macSignatureProblem(bundle), 'its code signature does not check out');
        extra.deleteSync();
        expect(await Updater.macSignatureProblem(bundle), isNull);
        final plist = File('${d.path}/OUI SPY.app/Contents/Info.plist');
        plist.writeAsStringSync(plist.readAsStringSync().replaceFirst('test.ouispy.sign', 'test.ouispy.other'));
        expect(await Updater.macSignatureProblem(bundle), 'its code signature does not check out');
      } finally {
        await d.delete(recursive: true);
      }
    }, skip: !Platform.isMacOS ? 'codesign is the Mac' : false);

    test("the team check against an app really signed with a Developer ID: its own team passes, another's does not", () async {
      // any small Developer ID app on this Mac (a USB serial driver's here)
      final app = ['/Applications/CP210xVCPDriver.app', '/Applications/TigerVNC.app', '/Applications/Steam.app'].where((a) => Directory(a).existsSync()).firstOrNull;
      if (app == null) return markTestSkipped('no small Developer ID app on this Mac');
      final team = await Updater.macTeamOf(app);
      expect(team, matches(RegExp(r'^[A-Z0-9]{10}$')));
      expect(await Updater.macSignatureProblem(app, team: team), isNull);
      expect(await Updater.macSignatureProblem(app, team: team == 'AB12CD34EF' ? 'ZZ12CD34EF' : 'AB12CD34EF'), startsWith("it is not signed by this app's developer"));
    }, skip: !Platform.isMacOS ? 'codesign is the Mac' : false);
  });
}
