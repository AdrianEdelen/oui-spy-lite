// Where updates come from (update_source.dart), against a GitHub played here: the public repo is
// read with no token whatever a build carries, a private repo's token goes to api.github.com
// alone, every hop is HTTPS to a GitHub host, the newest build is the one offered (no draft, no
// pre-release) and only with a manifest signed for its own tag, and a download that is not
// exactly the signed file is deleted.
import 'dart:convert';
import 'dart:io';

import 'package:crypto/crypto.dart' as hash;
import 'package:flutter_test/flutter_test.dart';
import 'package:http/http.dart' as http;
import 'package:http/testing.dart';
import 'package:ouispy_mesh/data/release_manifest.dart';
import 'package:ouispy_mesh/data/update_source.dart';

List<int> _hex(String h) => [for (var i = 0; i < h.length; i += 2) int.parse(h.substring(i, i + 2), radix: 16)];

// test keys: RFC 8032's published ones, never a release key
final _seed = _hex('9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60');
final _pub = _hex('d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a');
final _seedOther = _hex('4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb');
final _keys = {keyIdOf(_pub): base64Encode(_pub)};

const _private = 'colonelpanichacks/oui-spy-recon-development';

/// A release on the GitHub played here: its tag and files (name: bytes).
class _Rel {
  _Rel(this.tag, this.files, {this.draft = false, this.pre = false});
  final String tag;
  final Map<String, List<int>> files;
  final bool draft, pre;
}

/// GitHub, played: the releases API, the asset API and the site's download links, each
/// redirecting to the file server as GitHub does. Every request is kept in [seen].
class _GitHub {
  _GitHub(this.repo, this.releases);
  final String repo;
  final List<_Rel> releases;
  final seen = <http.BaseRequest>[];

  /// Answers changed per URL (a redirect off GitHub, an error).
  final overrides = <String, http.Response Function()>{};
  int listStatus = 200;

  late final client = MockClient((rq) async {
    seen.add(rq);
    // every redirect is followed by the source itself, each hop checked: never by the client
    if (rq.followRedirects) fail('the client was left to follow redirects: ${rq.url}');
    final u = rq.url.toString();
    if (overrides[u] != null) return overrides[u]!();
    if (rq.url.host == 'api.github.com' && rq.url.path == '/repos/$repo/releases') {
      if (listStatus != 200) return http.Response('{"message": "API rate limit exceeded"}', listStatus);
      return http.Response(
        jsonEncode([
          for (final (i, r) in releases.indexed)
            {
              'tag_name': r.tag,
              'draft': r.draft,
              'prerelease': r.pre,
              'assets': [
                for (final (j, n) in r.files.keys.indexed) {'name': n, 'url': 'https://api.github.com/repos/$repo/releases/assets/${i * 100 + j}', 'browser_download_url': 'https://github.com/$repo/releases/download/${r.tag}/$n'},
              ],
            },
        ]),
        200,
      );
    }
    final asset = RegExp(r'^/repos/.+/releases/assets/(\d+)$').firstMatch(rq.url.path);
    if (rq.url.host == 'api.github.com' && asset != null) {
      final id = int.parse(asset.group(1)!);
      final r = releases[id ~/ 100];
      return _toServer(r.tag, r.files.keys.elementAt(id % 100));
    }
    final site = RegExp(r'^/[^/]+/[^/]+/releases/download/([^/]+)/([^/]+)$').firstMatch(rq.url.path);
    if (rq.url.host == 'github.com' && site != null) return _toServer(Uri.decodeComponent(site.group(1)!), site.group(2)!);
    final latest = RegExp(r'^/[^/]+/[^/]+/releases/latest/download/([^/]+)$').firstMatch(rq.url.path);
    if (rq.url.host == 'github.com' && latest != null) {
      final r = releases.where((r) => !r.draft && !r.pre).first;
      return _toServer(r.tag, latest.group(1)!);
    }
    if (rq.url.host == 'release-assets.githubusercontent.com') {
      final p = rq.url.pathSegments;
      final r = releases.where((r) => r.tag == p[0]).firstOrNull;
      final b = r?.files[p[1]];
      if (b == null) return http.Response('not found', 404);
      // a request for the first byte, as the file servers answer it
      if (rq.headers['Range'] == 'bytes=0-0') return http.Response.bytes(b.sublist(0, 1), 206, headers: {'content-range': 'bytes 0-0/${b.length}'});
      return http.Response.bytes(b, 200);
    }
    return http.Response('not found', 404);
  });

  http.Response _toServer(String tag, String name) => http.Response('', 302, headers: {'location': 'https://release-assets.githubusercontent.com/$tag/$name?sig=x'});

  Iterable<http.BaseRequest> at(String host) => seen.where((r) => r.url.host == host);
}

List<int> _apk(int n) => utf8.encode('an apk, build $n');

/// A release of build [b] with its signed manifest (signed by [seed], for [channel]'s apps) and files.
Future<_Rel> _signed(int b, {List<int>? seed, String? manifestTag, String channel = publicRepo, bool desk = false, bool draft = false, bool pre = false}) async {
  final v = '0.2.${b - 2}';
  final files = {'oui-spy-recon-$v.apk': _apk(b), if (desk) 'oui-spy-recon-$v-macos.zip': utf8.encode('a mac app, build $b')};
  final m = ReleaseManifest(
    app: appId,
    version: v,
    build: b,
    channel: channel,
    made: '2026-11-24T18:00:00Z',
    files: [for (final e in files.entries) ReleaseFile(e.key, e.value.length, hash.sha256.convert(e.value).toString())],
  );
  return _Rel(manifestTag ?? m.tag, {...files, manifestFile: utf8.encode(await signRelease(m, seed ?? _seed))}, draft: draft, pre: pre);
}

Future<String> _why(Future<Object?> f) async {
  try {
    await f;
  } on ReleaseRefused catch (e) {
    return 'refused: ${e.why}';
  } on SourceError catch (e) {
    return 'error: ${e.why}';
  }
  return 'taken';
}

void main() {
  late Directory tmp;
  setUp(() async => tmp = await Directory.systemTemp.createTemp('update-source-test'));
  tearDown(() async => tmp.delete(recursive: true));

  test('the public repo is read with no token, whatever the build carries', () async {
    final gh = _GitHub(publicRepo, [await _signed(232)]);
    final s = UpdateSource(publicRepo, token: 'ghp_built_in_by_mistake', client: gh.client);
    expect(s.token, '');
    final r = (await s.newest(app: appId, suffix: '.apk', keys: _keys))!;
    await s.download(r, r.manifest.fileEnding('.apk')!, File('${tmp.path}/a.apk'));
    expect(gh.seen, isNotEmpty);
    for (final rq in gh.seen) {
      expect(rq.headers.keys.map((k) => k.toLowerCase()), isNot(contains('authorization')), reason: '${rq.url}');
    }
    // the public repo's files by their links on the site, not the API
    expect(gh.at('github.com').map((r) => r.url.path), contains('/$publicRepo/releases/download/mobile-v0.2.230+232/release.json'));
  });

  test("a private repo's token goes to api.github.com and nowhere else", () async {
    final gh = _GitHub(_private, [await _signed(232, channel: _private)]);
    final s = UpdateSource(_private, token: 'read-only', client: gh.client);
    final r = (await s.newest(app: appId, suffix: '.apk', keys: _keys))!;
    await s.download(r, r.manifest.fileEnding('.apk')!, File('${tmp.path}/a.apk'));
    expect(gh.at('api.github.com'), isNotEmpty);
    for (final rq in gh.at('api.github.com')) {
      expect(rq.headers['Authorization'], 'Bearer read-only');
    }
    expect(gh.at('release-assets.githubusercontent.com'), isNotEmpty);
    for (final rq in gh.seen.where((r) => r.url.host != 'api.github.com')) {
      expect(rq.headers.keys.map((k) => k.toLowerCase()), isNot(contains('authorization')), reason: '${rq.url}');
    }
  });

  test('every hop is HTTPS to a GitHub host: a redirect anywhere else is not followed', () async {
    for (final away in ['http://release-assets.githubusercontent.com/x', 'https://release-assets.githubusercontent.com.example.net/x', 'https://example.net/x', 'https://github.com:8443/x']) {
      final rel = await _signed(232);
      final gh = _GitHub(publicRepo, [rel]);
      gh.overrides['https://github.com/$publicRepo/releases/download/mobile-v0.2.230+232/release.json'] = () => http.Response('', 302, headers: {'location': away});
      final s = UpdateSource(publicRepo, client: gh.client);
      expect(await _why(s.newest(app: appId, suffix: '.apk', keys: _keys)), startsWith('refused: a link left GitHub'), reason: away);
      expect(gh.seen.where((r) => !isGithubUri(r.url)), isEmpty, reason: away);
    }
    expect(isGithubUri(Uri.parse('https://api.github.com/repos/a/b/releases')), isTrue);
    expect(isGithubUri(Uri.parse('https://user:pw@github.com/a')), isFalse);
    // GitHub's file servers wherever they move within githubusercontent.com, and nowhere else
    expect(isGithubUri(Uri.parse('https://objects.githubusercontent.com/x')), isTrue);
    expect(isGithubUri(Uri.parse('https://release-assets.githubusercontent.com/x')), isTrue);
    expect(isGithubUri(Uri.parse('https://githubusercontent.com.example.net/x')), isFalse);
    expect(isGithubUri(Uri.parse('https://evilgithubusercontent.com/x')), isFalse);
  });

  test('the newest build is offered; drafts and pre-releases are not', () async {
    final gh = _GitHub(publicRepo, [await _signed(233, pre: true), await _signed(234, draft: true), await _signed(231), await _signed(232), await _signed(230)]);
    final r = (await UpdateSource(publicRepo, client: gh.client).newest(app: appId, suffix: '.apk', keys: _keys))!;
    expect((r.version, r.build), ('0.2.230', 232));
    final withPre = (await UpdateSource(publicRepo, client: gh.client).newest(app: appId, suffix: '.apk', keys: _keys, prereleases: true))!;
    expect(withPre.build, 233);
  });

  test('the newest release unsigned, or signed by a stranger, is refused: no older one offered in its place', () async {
    final unsigned = await _signed(233)
      ..files.remove(manifestFile);
    var gh = _GitHub(publicRepo, [unsigned, await _signed(232)]);
    expect(await _why(UpdateSource(publicRepo, client: gh.client).newest(app: appId, suffix: '.apk', keys: _keys)), 'refused: mobile-v0.2.231+233 carries no signed manifest');
    gh = _GitHub(publicRepo, [await _signed(233, seed: _seedOther), await _signed(232)]);
    expect(await _why(UpdateSource(publicRepo, client: gh.client).newest(app: appId, suffix: '.apk', keys: _keys)), 'refused: its manifest is signed with a key this app does not know');
  });

  test("a signed manifest moved onto another release's tag is refused", () async {
    final moved = await _signed(232, manifestTag: 'mobile-v0.2.240+242');
    final gh = _GitHub(publicRepo, [moved]);
    expect(await _why(UpdateSource(publicRepo, client: gh.client).newest(app: appId, suffix: '.apk', keys: _keys)), 'refused: the manifest in mobile-v0.2.240+242 is for mobile-v0.2.230+232');
  });

  test('a desktop is offered the newest release that carries its own file', () async {
    final gh = _GitHub(publicRepo, [await _signed(233), await _signed(232, desk: true), await _signed(231)]);
    final s = UpdateSource(publicRepo, client: gh.client);
    expect((await s.newest(app: appId, suffix: '-macos.zip', keys: _keys))!.build, 232);
    expect(await s.newest(app: appId, suffix: '-linux-x64.tar.gz', keys: _keys), isNull);
    expect(s.noFile, isTrue, reason: 'Settings says no release carries this app yet');
  });

  test('a download that is not exactly the signed file is deleted', () async {
    final rel = await _signed(232);
    final gh = _GitHub(publicRepo, [rel]);
    final s = UpdateSource(publicRepo, client: gh.client);
    final r = (await s.newest(app: appId, suffix: '.apk', keys: _keys))!;
    final f = r.manifest.fileEnding('.apk')!;
    final good = File('${tmp.path}/good.apk');
    var calls = 0;
    await s.download(r, f, good, progress: (got, size) => calls++);
    expect(good.readAsBytesSync(), _apk(232));
    expect(calls, greaterThan(0));
    final at = 'https://release-assets.githubusercontent.com/mobile-v0.2.230+232/${f.name}?sig=x';
    for (final (body, why) in [
      (utf8.encode('an apk, build 666'), 'refused: ${f.name} does not match its signed sha256'),
      ([..._apk(232), 0], 'refused: ${f.name} is larger than its signed size'),
      (_apk(232).sublist(1), 'error: the download stopped'),
    ]) {
      gh.overrides[at] = () => http.Response.bytes(body, 200);
      final out = File('${tmp.path}/bad.apk');
      expect(await _why(s.download(r, f, out)), why);
      expect(out.existsSync(), isFalse, reason: why);
    }
  });

  test('a download that broke off goes on from where it was; the whole file is checked all the same', () async {
    final gh = _GitHub(publicRepo, [await _signed(232)]);
    final s = UpdateSource(publicRepo, client: gh.client);
    final r = (await s.newest(app: appId, suffix: '.apk', keys: _keys))!;
    final f = r.manifest.fileEnding('.apk')!;
    final at = 'https://release-assets.githubusercontent.com/mobile-v0.2.230+232/${f.name}?sig=x';
    final all = _apk(232), out = File('${tmp.path}/part.apk');
    http.Response rest(List<int> b) => http.Response.bytes(b, 206, headers: {'content-range': 'bytes 5-${all.length - 1}/${all.length}'});
    Future<void> broken() async {
      gh.overrides[at] = () => http.Response.bytes(all.sublist(0, 5), 200);
      expect(await _why(s.download(r, f, out, goOn: true)), 'error: the download stopped');
      expect(out.readAsBytesSync(), all.sublist(0, 5));
    }

    await broken();
    gh.overrides[at] = () => rest(all.sublist(5));
    await s.download(r, f, out, goOn: true);
    expect(out.readAsBytesSync(), all);
    expect(gh.seen.last.headers['Range'], 'bytes=5-');
    // the server gives the whole file: from its start
    out.deleteSync();
    await broken();
    gh.overrides.remove(at);
    await s.download(r, f, out, goOn: true);
    expect(out.readAsBytesSync(), all);
    // a rest that does not make the signed file: refused, nothing left
    out.deleteSync();
    await broken();
    gh.overrides[at] = () => rest(List.filled(all.length - 5, 0));
    expect(await _why(s.download(r, f, out, goOn: true)), 'refused: ${f.name} does not match its signed sha256');
    expect(out.existsSync(), isFalse);
  });

  test("Android's installer gets the file server's link, the file there of its signed size; the file itself is not fetched here", () async {
    final gh = _GitHub(_private, [await _signed(232, channel: _private)]);
    final s = UpdateSource(_private, token: 'read-only', client: gh.client);
    final r = (await s.newest(app: appId, suffix: '.apk', keys: _keys))!;
    final before = gh.at('release-assets.githubusercontent.com').length;
    final f = r.manifest.fileEnding('.apk')!;
    final u = await s.directUrl(r, f);
    expect(u.host, 'release-assets.githubusercontent.com');
    expect(u.path, '/mobile-v0.2.230+232/oui-spy-recon-0.2.230.apk');
    final asked = gh.at('release-assets.githubusercontent.com').skip(before).toList();
    expect([for (final q in asked) q.headers['Range']], ['bytes=0-0'], reason: 'its size asked for, the file not fetched: the installer downloads it and checks the signed sha256');
    // a file on GitHub larger than the signed one is refused before any download
    gh.overrides['https://release-assets.githubusercontent.com/mobile-v0.2.230+232/${f.name}?sig=x'] =
        () => http.Response.bytes([0], 206, headers: {'content-range': 'bytes 0-0/2147483648'});
    expect(await _why(s.directUrl(r, f)), 'refused: ${f.name} on GitHub is not its signed size');
  });

  test('a release signed for the apps of another channel is not taken', () async {
    // a test build (its apps on the dev repo, a token built in) put on the public repo
    final gh = _GitHub(publicRepo, [await _signed(240, channel: _private), await _signed(232)]);
    expect(await _why(UpdateSource(publicRepo, client: gh.client).newest(app: appId, suffix: '.apk', keys: _keys)), 'refused: it is a release for the apps of $_private, not of $publicRepo');
  });

  test("the API's hourly allowance used up: the release marked Latest, through the site", () async {
    final gh = _GitHub(publicRepo, [await _signed(232)])..listStatus = 403;
    final s = UpdateSource(publicRepo, client: gh.client);
    final r = (await s.newest(app: appId, suffix: '.apk', keys: _keys))!;
    expect(r.build, 232);
    final out = await s.download(r, r.manifest.fileEnding('.apk')!, File('${tmp.path}/a.apk'));
    expect(out.readAsBytesSync(), _apk(232));
    expect(gh.at('github.com').map((r) => r.url.path), containsAll(['/$publicRepo/releases/latest/download/release.json', '/$publicRepo/releases/download/mobile-v0.2.230+232/oui-spy-recon-0.2.230.apk']));
  });

  test('a repo GitHub does not show, or no answer: said so, nothing taken', () async {
    final gh = _GitHub(_private, [])..listStatus = 404;
    expect(await _why(UpdateSource(_private, token: 'expired', client: gh.client).newest(app: appId, suffix: '.apk', keys: _keys)), 'error: GitHub shows no $_private (is the token still valid?)');
    final down = MockClient((_) async => throw const SocketException('no route'));
    expect(await _why(UpdateSource(publicRepo, client: down).newest(app: appId, suffix: '.apk', keys: _keys)), 'error: no connection to GitHub');
    expect(await _why(UpdateSource('not a repo', client: down).newest(app: appId, suffix: '.apk', keys: _keys)), 'error: "not a repo" is no GitHub repo');
  });

  test("a tag's rank: the app's build, the plugin's version", () {
    expect(rankOfTag(appId, 'mobile-v0.2.230+232'), 232);
    expect(rankOfTag(appId, 'mobile-v0.2.230'), isNull);
    expect(rankOfTag(appId, 'atak-v0.1.1'), isNull);
    expect(rankOfTag(takPluginId, 'atak-v0.1.1')! > rankOfTag(takPluginId, 'atak-v0.1.0')!, isTrue);
    expect(rankOfTag(takPluginId, 'atak-v0.2.0')! > rankOfTag(takPluginId, 'atak-v0.1.99')!, isTrue);
    expect(rankOfTag(takPluginId, 'mobile-v0.2.230+232'), isNull);
  });
}
