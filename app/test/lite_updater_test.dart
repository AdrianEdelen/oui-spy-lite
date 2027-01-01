import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:crypto/crypto.dart';
import 'package:flutter/material.dart';
import 'package:flutter_secure_storage/flutter_secure_storage.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:ouispy_mesh/data/blue_modes.dart';
import 'package:ouispy_mesh/data/dashboard.dart';
import 'package:ouispy_mesh/data/exp_flags.dart';
import 'package:ouispy_mesh/data/lite_updater.dart';
import 'package:ouispy_mesh/data/model.dart';
import 'package:ouispy_mesh/data/settings.dart';
import 'package:ouispy_mesh/data/wardrive.dart';
import 'package:ouispy_mesh/main.dart';
import 'package:ouispy_mesh/theme.dart';
import 'package:ouispy_mesh/views/lite_settings_view.dart';
import 'package:shared_preferences/shared_preferences.dart';

Map<String, dynamic> _manifestJson({
  int schema = 1,
  String app = 'oui-spy-lite',
  String channel = 'experimental',
  String tag = 'experimental',
  String version = '2027.1.0-exp.def5678',
  int build = 29980700,
  String commit = 'def5678',
  Map<String, dynamic>? apks,
  int size = 16,
  String sha = 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa',
}) => {
  'schema': schema,
  'app': app,
  'channel': channel,
  'tag': tag,
  'version': version,
  'build': build,
  'commit': commit,
  'builtAt': '2027-01-01T20:00:00Z',
  'apks': apks ??
      {
        'arm64-v8a': {
          'file': 'OUI-SPY-Lite-Experimental-arm64.apk',
          'size': size,
          'sha256': sha,
          'versionCode': build + 2000,
        },
        'armeabi-v7a': {
          'file': 'OUI-SPY-Lite-Experimental-armv7.apk',
          'size': size,
          'sha256': sha,
          'versionCode': build + 1000,
        },
        'universal': {
          'file': 'OUI-SPY-Lite-Experimental-universal.apk',
          'size': size,
          'sha256': sha,
          'versionCode': build,
        },
      },
};

void main() {
  TestWidgetsFlutterBinding.ensureInitialized();

  late Directory tmpDir;
  late Uint8List fakeApk;
  late String fakeSha;

  setUp(() {
    tmpDir = Directory.systemTemp.createTempSync('ouispy_lite_updater_test_');
    fakeApk = Uint8List.fromList(utf8.encode('fake-apk-payload-0123456789'));
    fakeSha = sha256.convert(fakeApk).toString();
  });

  tearDown(() {
    if (tmpDir.existsSync()) tmpDir.deleteSync(recursive: true);
  });

  LiteAppUpdater makeUpdater(
    http.Client client, {
    AppChannel channel = AppChannel.experimental,
    String repo = 'AdrianEdelen/oui-spy-lite',
    String token = '',
    InstalledAppInfo? installed,
    Future<String?> Function(String path)? installApk,
    bool isAndroid = true,
  }) => LiteAppUpdater(
    client: client,
    channel: channel,
    updatesDir: () async => tmpDir,
    readRepo: () async => repo,
    readToken: () async => token,
    readInstalled: () async =>
        installed ??
        InstalledAppInfo(
          packageName: channel.packageId,
          versionName: channel == AppChannel.experimental ? '2027.1.0-exp.abc1234' : '2027.1.0',
          versionCode: 29980600,
          supportedAbis: const ['arm64-v8a', 'armeabi-v7a'],
        ),
    installApk: installApk ?? (_) async => null,
    isAndroidOverride: isAndroid,
  );

  group('AppUpdateManifest validation & ABI selection', () {
    test('parses valid manifest and picks best ABI with universal fallback', () {
      final m = AppUpdateManifest.parse(
        _manifestJson(size: fakeApk.length, sha: fakeSha),
        expectedChannel: AppChannel.experimental,
      );
      expect(m.channel, AppChannel.experimental);
      expect(m.selectApk(['arm64-v8a', 'armeabi-v7a'])?.abi, 'arm64-v8a');
      expect(m.selectApk(['armeabi-v7a'])?.abi, 'armeabi-v7a');
      expect(m.selectApk(['x86_64'])?.abi, 'universal');
    });

    test('rejects bad schema, wrong app, cross-channel, traversal, bad sha, oversized APK', () {
      expect(
        () => AppUpdateManifest.parse(_manifestJson(schema: 2), expectedChannel: AppChannel.experimental),
        throwsA(isA<AppUpdateError>()),
      );
      expect(
        () => AppUpdateManifest.parse(_manifestJson(app: 'other-app'), expectedChannel: AppChannel.experimental),
        throwsA(isA<AppUpdateError>()),
      );
      expect(
        () => AppUpdateManifest.parse(_manifestJson(channel: 'stable'), expectedChannel: AppChannel.experimental),
        throwsA(isA<AppUpdateError>()),
      );
      expect(
        () => AppUpdateManifest.parse(
          _manifestJson(
            apks: {
              'universal': {
                'file': '../evil.apk',
                'size': 10,
                'sha256': fakeSha,
                'versionCode': 100,
              },
            },
          ),
          expectedChannel: AppChannel.experimental,
        ),
        throwsA(isA<AppUpdateError>()),
      );
      expect(
        () => AppUpdateManifest.parse(
          _manifestJson(sha: 'not-hex'),
          expectedChannel: AppChannel.experimental,
        ),
        throwsA(isA<AppUpdateError>()),
      );
      expect(
        () => AppUpdateManifest.parse(
          _manifestJson(size: 151 * 1024 * 1024),
          expectedChannel: AppChannel.experimental,
        ),
        throwsA(isA<AppUpdateError>()),
      );
    });
  });

  group('upgrade gating', () {
    test('allows higher versionCode, blocks same versionName loop, blocks downgrade', () {
      final manifest = AppUpdateManifest.parse(
        _manifestJson(version: '2027.1.0-exp.def5678', build: 29980700, size: fakeApk.length, sha: fakeSha),
        expectedChannel: AppChannel.experimental,
      );
      final arm64 = manifest.selectApk(['arm64-v8a'])!;

      final older = const InstalledAppInfo(
        packageName: 'com.ouispy.lite.experimental',
        versionName: '2027.1.0-exp.abc1234',
        versionCode: 29980600,
        supportedAbis: ['arm64-v8a'],
      );
      expect(LiteAppUpdater.isUpgradeAvailable(older, manifest, arm64), isTrue);

      // Universal APK (lower versionCode offset) with same versionName must NOT offer arm64 loop.
      final sameUniversal = const InstalledAppInfo(
        packageName: 'com.ouispy.lite.experimental',
        versionName: '2027.1.0-exp.def5678',
        versionCode: 29980700,
        supportedAbis: ['arm64-v8a'],
      );
      expect(LiteAppUpdater.isUpgradeAvailable(sameUniversal, manifest, arm64), isFalse);

      final newer = const InstalledAppInfo(
        packageName: 'com.ouispy.lite.experimental',
        versionName: '2027.1.0-exp.fff9999',
        versionCode: 29989999,
        supportedAbis: ['arm64-v8a'],
      );
      expect(LiteAppUpdater.isUpgradeAvailable(newer, manifest, arm64), isFalse);
    });
  });

  group('checkForUpdate channels & security', () {
    test('RC check skips experimental prerelease and selects newest v*-rc.* release', () async {
      final rcManifest = jsonEncode(
        _manifestJson(
          channel: 'rc',
          tag: 'v2027.1.1-rc.2',
          version: '2027.1.1-rc.2',
          build: 29980700,
          size: fakeApk.length,
          sha: fakeSha,
          apks: {
            'arm64-v8a': {
              'file': 'OUI-SPY-Lite-RC-arm64.apk',
              'size': fakeApk.length,
              'sha256': fakeSha,
              'versionCode': 29982700,
            },
          },
        ),
      );
      final client = MockClient((req) async {
        if (req.url.path == '/repos/AdrianEdelen/oui-spy-lite/releases') {
          return http.Response(
            jsonEncode([
              {
                'tag_name': 'experimental',
                'draft': false,
                'prerelease': true,
                'assets': [],
              },
              {
                'tag_name': 'v2027.1.1-rc.2',
                'draft': false,
                'prerelease': true,
                'html_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/tag/v2027.1.1-rc.2',
                'assets': [
                  {
                    'name': 'app-manifest.json',
                    'browser_download_url':
                        'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/v2027.1.1-rc.2/app-manifest.json',
                  },
                  {
                    'name': 'OUI-SPY-Lite-RC-arm64.apk',
                    'browser_download_url':
                        'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/v2027.1.1-rc.2/OUI-SPY-Lite-RC-arm64.apk',
                  },
                ],
              },
            ]),
            200,
          );
        }
        if (req.url.path.endsWith('/v2027.1.1-rc.2/app-manifest.json')) {
          return http.Response(rcManifest, 200);
        }
        return http.Response('unexpected ${req.url}', 500);
      });

      final updater = makeUpdater(client, channel: AppChannel.rc);
      final res = await updater.checkForUpdate();
      expect(res.updateAvailable, isTrue);
      expect(res.candidate!.manifest.tag, 'v2027.1.1-rc.2');
      expect(res.candidate!.apk.file, 'OUI-SPY-Lite-RC-arm64.apk');
    });

    test('unauthenticated 403 falls back to direct github.com app-manifest.json', () async {
      final manifestStr = jsonEncode(
        _manifestJson(
          channel: 'stable',
          tag: 'v2027.1.1',
          version: '2027.1.1',
          build: 20270101,
          size: fakeApk.length,
          sha: fakeSha,
          apks: {
            'arm64-v8a': {
              'file': 'OUI-SPY-Lite-arm64.apk',
              'size': fakeApk.length,
              'sha256': fakeSha,
              'versionCode': 20272101,
            },
          },
        ),
      );
      final client = MockClient((req) async {
        if (req.url.host == 'api.github.com') return http.Response('rate limited', 403);
        if (req.url.toString() ==
            'https://github.com/AdrianEdelen/oui-spy-lite/releases/latest/download/app-manifest.json') {
          return http.Response(manifestStr, 200);
        }
        return http.Response('unexpected ${req.url}', 500);
      });

      final updater = makeUpdater(
        client,
        channel: AppChannel.stable,
        installed: const InstalledAppInfo(
          packageName: 'com.ouispy.lite',
          versionName: '2027.1.0',
          versionCode: 20272100,
          supportedAbis: ['arm64-v8a'],
        ),
      );
      final res = await updater.checkForUpdate();
      expect(res.updateAvailable, isTrue);
      expect(res.candidate!.manifest.version, '2027.1.1');
      expect(
        res.candidate!.downloadUri.toString(),
        'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/v2027.1.1/OUI-SPY-Lite-arm64.apk',
      );
    });

    test('blocks redirect to non-GitHub host and never forwards token across redirect', () async {
      final seenAuth = <String, String?>{};
      final evilClient = MockClient((req) async {
        if (req.url.host == 'api.github.com') {
          return http.Response('', 302, headers: {'location': 'https://evil.example/manifest.json'});
        }
        return http.Response('should never hit', 200);
      });
      await expectLater(
        makeUpdater(evilClient, token: 'ghp_secret').checkForUpdate(),
        throwsA(isA<AppUpdateError>()),
      );

      final manifestStr = jsonEncode(
        _manifestJson(size: fakeApk.length, sha: fakeSha),
      );
      final redirectClient = MockClient((req) async {
        seenAuth[req.url.host] = req.headers['Authorization'];
        if (req.url.host == 'api.github.com') {
          return http.Response(
            '',
            302,
            headers: {
              'location': 'https://objects.githubusercontent.com/bucket/app-manifest.json',
            },
          );
        }
        if (req.url.host == 'objects.githubusercontent.com') {
          return http.Response(manifestStr, 200);
        }
        return http.Response('unexpected', 500);
      });
      final redirectRes = await makeUpdater(redirectClient, token: 'ghp_secret').checkForUpdate();
      expect(redirectRes.updateAvailable, isFalse);
      expect(seenAuth['api.github.com'], 'Bearer ghp_secret');
      expect(seenAuth['objects.githubusercontent.com'], isNull);
    });
  });

  group('downloadAndInstall', () {
    AppUpdateCandidate makeCandidate({int build = 29980700, String version = '2027.1.0-exp.def5678'}) {
      final m = AppUpdateManifest.parse(
        _manifestJson(version: version, build: build, size: fakeApk.length, sha: fakeSha),
        expectedChannel: AppChannel.experimental,
      );
      final apk = m.selectApk(['arm64-v8a'])!;
      return AppUpdateCandidate(
        manifest: m,
        apk: apk,
        downloadUri: Uri.https(
          'github.com',
          '/AdrianEdelen/oui-spy-lite/releases/download/experimental/${apk.file}',
        ),
        releaseUrl: 'https://github.com/AdrianEdelen/oui-spy-lite/releases/tag/experimental',
        repo: 'AdrianEdelen/oui-spy-lite',
      );
    }

    test('downloads, reports progress, verifies SHA-256, caches after permission, and skips re-download', () async {
      var hits = 0;
      final client = MockClient((req) async {
        hits++;
        return http.Response.bytes(fakeApk, 200);
      });
      final progress = <int>[];
      final permUpdater = makeUpdater(client, installApk: (_) async => 'permission');
      final candidate = makeCandidate();

      final first = await permUpdater.downloadAndInstall(
        candidate,
        onProgress: (got, _) => progress.add(got),
      );
      expect(first.status, AppInstallStatus.needsPermission);
      expect(hits, 1);
      expect(progress.last, fakeApk.length);
      expect(File(first.apkPath!).existsSync(), isTrue);

      final openUpdater = makeUpdater(client, installApk: (_) async => null);
      final second = await openUpdater.downloadAndInstall(candidate);
      expect(second.status, AppInstallStatus.opened);
      expect(hits, 1); // reused verified cached APK
    });

    test('deletes .part and never invokes installer on SHA-256 mismatch', () async {
      var installCalled = false;
      final badBytes = Uint8List.fromList(List<int>.filled(fakeApk.length, 0x42));
      final client = MockClient((_) async => http.Response.bytes(badBytes, 200));
      final updater = makeUpdater(
        client,
        installApk: (_) async {
          installCalled = true;
          return null;
        },
      );

      await expectLater(
        updater.downloadAndInstall(makeCandidate()),
        throwsA(isA<AppUpdateError>()),
      );
      expect(installCalled, isFalse);
      expect(tmpDir.listSync(), isEmpty);
    });

    test('deletes cached APK when native installer refuses and blocks downgrades', () async {
      final client = MockClient((_) async => http.Response.bytes(fakeApk, 200));
      final refuseUpdater = makeUpdater(client, installApk: (_) async => 'wrong key');
      final candidate = makeCandidate();

      final refused = await refuseUpdater.downloadAndInstall(candidate);
      expect(refused.status, AppInstallStatus.refused);
      expect(refused.message, contains('wrong key'));
      expect(tmpDir.listSync(), isEmpty);

      final downgrade = await refuseUpdater.downloadAndInstall(
        makeCandidate(build: 20000000, version: '2026.12.0-exp.old'),
      );
      expect(downgrade.status, AppInstallStatus.refused);
      expect(downgrade.message, contains('not newer'));
    });
  });

  testWidgets('LiteSettingsView gates App & Updates card behind ExpFlags.inAppUpdater', (tester) async {
    SharedPreferences.setMockInitialValues({});
    FlutterSecureStorage.setMockInitialValues({});
    final m = Model();
    final s = Settings();
    await s.load();
    Board.I.reset();
    Board.I.detach();
    App.I = App.forTest(m, s, Dashboard(m, s));
    App.I.rewire();
    applyReconTheme(reconThemeIndex(s.theme));

    await tester.pumpWidget(const OuiSpyApp(home: ReconPage(title: 'Settings', body: LiteSettingsView())));
    await tester.pumpAndSettle();

    if (ExpFlags.inAppUpdater) {
      await tester.drag(find.byType(ListView).first, const Offset(0, -1600));
      await tester.pumpAndSettle();
      expect(find.text('App & Updates'), findsOneWidget);
      expect(find.text('Check for Updates'), findsOneWidget);
    } else {
      expect(find.text('App & Updates', skipOffstage: false), findsNothing);
      expect(find.text('Check for Updates', skipOffstage: false), findsNothing);
    }

    await tester.pumpWidget(const SizedBox.shrink());
    await tester.pump(const Duration(milliseconds: 150));
    await tester.pump(const Duration(seconds: 5));
    Wardrive.I.cancelTimersForTest();
  }, timeout: const Timeout(Duration(seconds: 20)));
}
