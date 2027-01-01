import 'dart:convert';
import 'dart:io';

import 'package:crypto/crypto.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:ouispy_mesh/data/repo_firmware.dart';
import 'package:ouispy_mesh/data/secrets.dart';

void main() {
  late Directory tmpDir;
  late List<int> realBinBytes;
  late String realSha;

  setUp(() {
    tmpDir = Directory.systemTemp.createTempSync('ouispy_repo_fw_test_');
    final f = File('assets/firmware/ouispyblue.bin');
    expect(f.existsSync(), isTrue);
    realBinBytes = f.readAsBytesSync();
    realSha = sha256.convert(realBinBytes).toString();
  });

  tearDown(() {
    if (tmpDir.existsSync()) tmpDir.deleteSync(recursive: true);
  });

  RepoFwService makeService(
    http.Client client, {
    String repo = 'AdrianEdelen/oui-spy-lite',
    FwChannel channel = FwChannel.stable,
    String token = '',
  }) => RepoFwService(
    client: client,
    cacheDir: () async => tmpDir,
    readRepo: () async => repo,
    writeRepo: (_) async {},
    readChannel: () async => channel,
    writeChannel: (_) async {},
    readToken: () async => token,
    writeToken: (_) async {},
  );

  test('public release fetch via firmware-manifest.json verifies SHA-256, parses image, and caches', () async {
    final manifestJson = jsonEncode({
      'kind': 'ouispyblue',
      'file': 'ouispyblue-lite.bin',
      'size': realBinBytes.length,
      'sha256': realSha,
      'build': 'Dec 31 2026 21:59:23',
      'chip': 9,
      'elf': '5cd69d0b',
      'tag': 'v0.1.0',
    });
    final client = MockClient((req) async {
      if (req.url.toString() == 'https://api.github.com/repos/AdrianEdelen/oui-spy-lite/releases/latest') {
        return http.Response(
          jsonEncode({
            'tag_name': 'v0.1.0',
            'html_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/tag/v0.1.0',
            'assets': [
              {
                'name': 'firmware-manifest.json',
                'size': manifestJson.length,
                'browser_download_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/v0.1.0/firmware-manifest.json',
              },
              {
                'name': 'ouispyblue-lite.bin',
                'size': realBinBytes.length,
                'browser_download_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/v0.1.0/ouispyblue-lite.bin',
              },
              {
                'name': 'OUI-SPY-Lite-arm64.apk',
                'size': 28000000,
                'browser_download_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/v0.1.0/OUI-SPY-Lite-arm64.apk',
              },
            ],
          }),
          200,
        );
      }
      if (req.url.path.endsWith('/firmware-manifest.json')) {
        return http.Response(manifestJson, 200);
      }
      if (req.url.path.endsWith('/ouispyblue-lite.bin')) {
        return http.Response.bytes(realBinBytes, 200);
      }
      return http.Response('unexpected ${req.url}', 500);
    });

    final svc = makeService(client);
    final rel = await svc.checkLatest();
    expect(rel, isNotNull);
    expect(rel!.tag, 'v0.1.0');
    expect(rel.sha256, realSha);
    expect(rel.appApkName, 'OUI-SPY-Lite-arm64.apk');

    final img = await svc.downloadAndVerify(rel);
    expect(img.kind, 'ouispyblue');
    expect(img.size, realBinBytes.length);
    expect(img.sha256, realSha);

    final cached = await svc.loadCached();
    expect(cached, isNotNull);
    expect(cached!.img.sha256, realSha);
    expect(cached.meta['tag'], 'v0.1.0');
  });

  test('private repo sends Authorization ONLY to api.github.com and strips it on redirect', () async {
    String? apiAuth;
    String? cdnAuth;
    final client = MockClient((req) async {
      if (req.url.host == 'api.github.com' && req.url.path.endsWith('/releases/latest')) {
        apiAuth = req.headers['authorization'];
        return http.Response(
          jsonEncode({
            'tag_name': 'v0.1.0',
            'assets': [
              {
                'name': 'SHA256SUMS.txt',
                'size': 86,
                'url': 'https://api.github.com/repos/AdrianEdelen/oui-spy-lite/releases/assets/101',
              },
              {
                'name': 'ouispyblue-lite.bin',
                'size': realBinBytes.length,
                'url': 'https://api.github.com/repos/AdrianEdelen/oui-spy-lite/releases/assets/102',
              },
            ],
          }),
          200,
        );
      }
      if (req.url.path.endsWith('/assets/101')) {
        return http.Response('$realSha  ouispyblue-lite.bin\n', 200);
      }
      if (req.url.path.endsWith('/assets/102')) {
        expect(req.headers['authorization'], 'Bearer secret-pat');
        return http.Response(
          '',
          302,
          headers: {'location': 'https://objects.githubusercontent.com/gh-assets/ouispyblue-lite.bin'},
        );
      }
      if (req.url.host == 'objects.githubusercontent.com') {
        cdnAuth = req.headers['authorization'];
        return http.Response.bytes(realBinBytes, 200);
      }
      return http.Response('unexpected ${req.url}', 500);
    });

    final svc = makeService(client, token: 'secret-pat');
    final rel = await svc.checkLatest();
    expect(rel, isNotNull);
    expect(apiAuth, 'Bearer secret-pat');
    expect(rel!.sha256, realSha);

    final img = await svc.downloadAndVerify(rel);
    expect(cdnAuth, isNull, reason: 'Bearer token must NEVER be forwarded off api.github.com');
    expect(img.sha256, realSha);
  });

  test('rejects SHA-256 mismatch and deletes .part file', () async {
    final client = MockClient((req) async => http.Response.bytes(realBinBytes, 200));
    final svc = makeService(client);
    final badRel = RepoFwRelease(
      tag: 'v0.1.0',
      repo: 'AdrianEdelen/oui-spy-lite',
      assetName: 'ouispyblue-lite.bin',
      assetUrl: Uri.https('github.com', '/AdrianEdelen/oui-spy-lite/releases/download/v0.1.0/ouispyblue-lite.bin'),
      sha256: '0' * 64,
      size: realBinBytes.length,
    );
    await expectLater(svc.downloadAndVerify(badRel), throwsA(isA<RepoFwError>()));
    expect(File('${tmpDir.path}/ouispyblue-repo.bin.part').existsSync(), isFalse);
    expect(File('${tmpDir.path}/ouispyblue-repo.bin').existsSync(), isFalse);
  });

  test('rejects invalid non-ESP32 binary even when SHA-256 matches and deletes .part file', () async {
    final garbage = List<int>.filled(100 * 1024, 0x42);
    final garbageSha = sha256.convert(garbage).toString();
    final client = MockClient((req) async => http.Response.bytes(garbage, 200));
    final svc = makeService(client);
    final rel = RepoFwRelease(
      tag: 'v0.1.0',
      repo: 'AdrianEdelen/oui-spy-lite',
      assetName: 'ouispyblue-lite.bin',
      assetUrl: Uri.https('github.com', '/AdrianEdelen/oui-spy-lite/releases/download/v0.1.0/ouispyblue-lite.bin'),
      sha256: garbageSha,
      size: garbage.length,
    );
    await expectLater(svc.downloadAndVerify(rel), throwsA(anything));
    expect(File('${tmpDir.path}/ouispyblue-repo.bin.part').existsSync(), isFalse);
    expect(File('${tmpDir.path}/ouispyblue-repo.bin').existsSync(), isFalse);
  });

  test('blocks non-GitHub redirect host', () async {
    final client = MockClient((req) async => http.Response('', 302, headers: {'location': 'https://evil.example.com/payload.bin'}));
    final svc = makeService(client);
    final rel = RepoFwRelease(
      tag: 'v0.1.0',
      repo: 'AdrianEdelen/oui-spy-lite',
      assetName: 'ouispyblue-lite.bin',
      assetUrl: Uri.https('github.com', '/AdrianEdelen/oui-spy-lite/releases/download/v0.1.0/ouispyblue-lite.bin'),
      sha256: realSha,
      size: realBinBytes.length,
    );
    await expectLater(svc.downloadAndVerify(rel), throwsA(isA<RepoFwError>()));
  });

  test('404 without token returns actionable private-repo message', () async {
    final client = MockClient((req) async => http.Response('Not Found', 404));
    final svc = makeService(client);
    await expectLater(
      svc.checkLatest(),
      throwsA(isA<RepoFwError>().having((e) => e.message, 'message', contains('private'))),
    );
  });

  test('403 rate limit without token falls back to direct latest firmware-manifest.json', () async {
    final client = MockClient((req) async {
      if (req.url.host == 'api.github.com') return http.Response('rate limit exceeded', 403);
      if (req.url.toString() == 'https://github.com/AdrianEdelen/oui-spy-lite/releases/latest/download/firmware-manifest.json') {
        return http.Response(
          jsonEncode({
            'tag': 'v0.1.0',
            'file': 'ouispyblue-lite.bin',
            'size': realBinBytes.length,
            'sha256': realSha,
            'build': 'Dec 31 2026 21:59:23',
            'chip': 9,
            'elf': '5cd69d0b',
          }),
          200,
        );
      }
      return http.Response('unexpected ${req.url}', 500);
    });
    final svc = makeService(client);
    final rel = await svc.checkLatest();
    expect(rel, isNotNull);
    expect(rel!.tag, 'v0.1.0');
    expect(rel.sha256, realSha);
    expect(rel.assetUrl.toString(), 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/v0.1.0/ouispyblue-lite.bin');
  });

  test('setRepo clears saved PAT when switching repos and keeps it when unchanged', () async {
    var repo = 'AdrianEdelen/oui-spy-lite';
    var token = 'secret-pat';
    final svc = RepoFwService(
      cacheDir: () async => tmpDir,
      readRepo: () async => repo,
      writeRepo: (r) async => repo = r,
      readToken: () async => token,
      writeToken: (t) async => token = t,
    );

    await svc.setRepo('AdrianEdelen/oui-spy-lite');
    expect(token, 'secret-pat');

    await svc.setRepo('other-owner/other-repo');
    expect(repo, 'other-owner/other-repo');
    expect(token, isEmpty);
  });

  test('Authorization header is sent ONLY on hop 0 even if api.github.com redirects to api.github.com', () async {
    final authSeen = <String?>[];
    final client = MockClient((req) async {
      authSeen.add(req.headers['authorization']);
      if (authSeen.length == 1) {
        return http.Response(
          '',
          302,
          headers: {'location': 'https://api.github.com/repos/AdrianEdelen/oui-spy-lite/releases/123'},
        );
      }
      return http.Response(
        jsonEncode({
          'tag_name': 'v0.3.0',
          'assets': [
            {
              'name': 'SHA256SUMS.txt',
              'size': 86,
              'url': 'https://api.github.com/repos/AdrianEdelen/oui-spy-lite/releases/assets/101',
            },
            {
              'name': 'ouispyblue-lite.bin',
              'size': realBinBytes.length,
              'url': 'https://api.github.com/repos/AdrianEdelen/oui-spy-lite/releases/assets/102',
            },
          ],
        }),
        200,
      );
    });
    final svc = makeService(client, token: 'secret-pat');
    await expectLater(svc.checkLatest(), throwsA(anything));
    expect(authSeen.first, 'Bearer secret-pat');
    expect(authSeen.length, greaterThanOrEqualTo(2));
    expect(authSeen[1], isNull);
  });

  test('direct site fallback rejects path traversal in tag or file', () async {
    final client = MockClient((req) async {
      if (req.url.host == 'api.github.com') return http.Response('rate limit', 403);
      return http.Response(
        jsonEncode({
          'tag': '../evil',
          'file': 'ouispyblue-lite.bin',
          'sha256': realSha,
        }),
        200,
      );
    });
    final svc = makeService(client);
    await expectLater(svc.checkLatest(), throwsA(isA<RepoFwError>()));
  });

  test('loadCached fails closed on empty or malformed sha256', () async {
    await File('${tmpDir.path}/ouispyblue-repo.bin').writeAsBytes(realBinBytes);
    await File('${tmpDir.path}/repo-meta.json').writeAsString(jsonEncode({'file': 'ouispyblue-lite.bin', 'sha256': ''}));
    final svc = makeService(MockClient((_) async => http.Response('', 500)));
    expect(await svc.loadCached(), isNull);

    await File('${tmpDir.path}/repo-meta.json').writeAsString(jsonEncode({'file': 'ouispyblue-lite.bin', 'sha256': 'not-a-sha'}));
    expect(await svc.loadCached(), isNull);
  });

  test('Secrets.plainFallback is disabled on all platforms', () {
    expect(Secrets.plainFallback, isFalse);
  });

  test('experimental channel fetches /releases/tags/experimental, parses channel/commit, and caches metadata', () async {
    final manifestJson = jsonEncode({
      'kind': 'ouispyblue',
      'file': 'ouispyblue-lite.bin',
      'size': realBinBytes.length,
      'sha256': realSha,
      'build': 'Dec 31 2026 21:59:23',
      'chip': 9,
      'elf': '5cd69d0b',
      'tag': 'experimental',
      'channel': 'experimental',
      'commit': '95f158a',
    });
    final client = MockClient((req) async {
      if (req.url.toString() == 'https://api.github.com/repos/AdrianEdelen/oui-spy-lite/releases/tags/experimental') {
        return http.Response(
          jsonEncode({
            'tag_name': 'experimental',
            'prerelease': true,
            'html_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/tag/experimental',
            'assets': [
              {
                'name': 'firmware-manifest.json',
                'size': manifestJson.length,
                'browser_download_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/experimental/firmware-manifest.json',
              },
              {
                'name': 'ouispyblue-lite.bin',
                'size': realBinBytes.length,
                'browser_download_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/experimental/ouispyblue-lite.bin',
              },
            ],
          }),
          200,
        );
      }
      if (req.url.path.endsWith('/firmware-manifest.json')) {
        return http.Response(manifestJson, 200);
      }
      if (req.url.path.endsWith('/ouispyblue-lite.bin')) {
        return http.Response.bytes(realBinBytes, 200);
      }
      return http.Response('unexpected ${req.url}', 500);
    });

    final svc = makeService(client);
    final rel = await svc.checkLatest(channel: FwChannel.experimental);
    expect(rel, isNotNull);
    expect(rel!.tag, 'experimental');
    expect(rel.channel, 'experimental');
    expect(rel.commit, '95f158a');
    expect(rel.isPrerelease, isTrue);

    await svc.downloadAndVerify(rel);
    final cached = await svc.loadCached();
    expect(cached, isNotNull);
    expect(cached!.meta['channel'], 'experimental');
    expect(cached.meta['commit'], '95f158a');
    expect(RepoFwService.formatCachedTag(cached.meta), 'experimental (95f158a)');
  });

  test('experimental channel 404 falls back to first non-draft prerelease or returns null when only stable exist', () async {
    final manifestJson = jsonEncode({
      'kind': 'ouispyblue',
      'file': 'ouispyblue-lite.bin',
      'size': realBinBytes.length,
      'sha256': realSha,
      'tag': 'v0.4.0-rc.1',
      'channel': 'experimental',
      'commit': 'abcdef1',
    });
    final clientWithPre = MockClient((req) async {
      if (req.url.path.endsWith('/releases/tags/experimental')) return http.Response('Not Found', 404);
      if (req.url.path.endsWith('/releases')) {
        return http.Response(
          jsonEncode([
            {'tag_name': 'v0.5.0-draft', 'draft': true, 'prerelease': true, 'assets': []},
            {'tag_name': 'v0.3.0', 'draft': false, 'prerelease': false, 'assets': []},
            {
              'tag_name': 'v0.4.0-rc.1',
              'draft': false,
              'prerelease': true,
              'assets': [
                {
                  'name': 'firmware-manifest.json',
                  'size': manifestJson.length,
                  'browser_download_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/v0.4.0-rc.1/firmware-manifest.json',
                },
                {
                  'name': 'ouispyblue-lite.bin',
                  'size': realBinBytes.length,
                  'browser_download_url': 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/v0.4.0-rc.1/ouispyblue-lite.bin',
                },
              ],
            },
          ]),
          200,
        );
      }
      if (req.url.path.endsWith('/firmware-manifest.json')) return http.Response(manifestJson, 200);
      return http.Response('unexpected ${req.url}', 500);
    });
    final rel = await makeService(clientWithPre).checkLatest(channel: FwChannel.experimental);
    expect(rel, isNotNull);
    expect(rel!.tag, 'v0.4.0-rc.1');
    expect(rel.isPrerelease, isTrue);

    final clientStableOnly = MockClient((req) async {
      if (req.url.path.endsWith('/releases/tags/experimental')) return http.Response('Not Found', 404);
      if (req.url.path.endsWith('/releases')) {
        return http.Response(
          jsonEncode([
            {'tag_name': 'v0.3.0', 'draft': false, 'prerelease': false, 'assets': []},
          ]),
          200,
        );
      }
      return http.Response('unexpected ${req.url}', 500);
    });
    expect(await makeService(clientStableOnly).checkLatest(channel: FwChannel.experimental), isNull);
  });

  test('experimental channel 403 rate limit falls back to direct experimental firmware-manifest.json', () async {
    final client = MockClient((req) async {
      if (req.url.host == 'api.github.com') return http.Response('rate limit exceeded', 403);
      if (req.url.toString() == 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/experimental/firmware-manifest.json') {
        return http.Response(
          jsonEncode({
            'tag': 'experimental',
            'file': 'ouispyblue-lite.bin',
            'size': realBinBytes.length,
            'sha256': realSha,
            'build': 'Dec 31 2026 21:59:23',
            'chip': 9,
            'elf': '5cd69d0b',
            'channel': 'experimental',
            'commit': '95f158a',
          }),
          200,
        );
      }
      return http.Response('unexpected ${req.url}', 500);
    });
    final rel = await makeService(client).checkLatest(channel: FwChannel.experimental);
    expect(rel, isNotNull);
    expect(rel!.tag, 'experimental');
    expect(rel.channel, 'experimental');
    expect(rel.commit, '95f158a');
    expect(rel.isPrerelease, isTrue);
    expect(rel.assetUrl.toString(), 'https://github.com/AdrianEdelen/oui-spy-lite/releases/download/experimental/ouispyblue-lite.bin');
  });

  test('getChannel, setChannel, fromWire, and ExpFlags alignment', () async {
    var stored = FwChannel.stable;
    final svc = RepoFwService(
      cacheDir: () async => tmpDir,
      readChannel: () async => stored,
      writeChannel: (c) async => stored = c,
    );
    expect(await svc.getChannel(), FwChannel.stable);
    await svc.setChannel(FwChannel.experimental);
    expect(await svc.getChannel(), FwChannel.experimental);
    expect(FwChannel.fromWire('experimental'), FwChannel.experimental);
    expect(FwChannel.fromWire('stable'), FwChannel.stable);
    expect(RepoFwService.formatCachedTag({'tag': 'experimental', 'commit': '95f158a1234'}), 'experimental (95f158a)');
    expect(RepoFwService.formatCachedTag({'tag': 'v0.3.0', 'commit': '95f158a'}), 'v0.3.0');
    expect(ExpFlags.enabled, isExperimentalBuild);
    expect(defaultFwChannel, isExperimentalBuild ? FwChannel.experimental : FwChannel.stable);
  });
}
