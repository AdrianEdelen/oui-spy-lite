import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:crypto/crypto.dart';
import 'package:http/http.dart' as http;
import 'package:path_provider/path_provider.dart';
import 'package:shared_preferences/shared_preferences.dart';

import 'blue_modes.dart' show ouispyBlueKind;
import 'firmware.dart';
import 'secrets.dart';
import 'updater.dart' show appVersion;
import 'whole_file.dart' show writeWhole;

const liteDefaultRepo = 'AdrianEdelen/oui-spy-lite';
const liteRepoPrefKey = 'lite_fw_repo';
const liteChannelPrefKey = 'lite_fw_channel';
const liteTokenSecretKey = 'lite_gh_token';
const appBuildChannel = String.fromEnvironment('APP_CHANNEL', defaultValue: 'stable');
const appBuildSha = String.fromEnvironment('APP_BUILD_SHA', defaultValue: '');
const bool isNightlyBuild = appBuildChannel == 'nightly';
const _maxManifestBytes = 256 * 1024;
const _maxFirmwareBytes = 4 * 1024 * 1024; // 4 MB safety cap (OTA slot is 3.2 MB)
final _repoPat = RegExp(r'^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$');
final _shaPat = RegExp(r'^[0-9a-f]{64}$');
final _commitPat = RegExp(r'^[0-9a-fA-F]{7,40}$');

enum FwChannel {
  stable('stable', 'Stable'),
  nightly('nightly', 'Nightly');

  const FwChannel(this.wire, this.label);
  final String wire;
  final String label;

  static FwChannel? fromWire(String? raw) => switch (raw?.trim().toLowerCase()) {
    'stable' => FwChannel.stable,
    'nightly' => FwChannel.nightly,
    _ => null,
  };
}

FwChannel get defaultFwChannel => isNightlyBuild ? FwChannel.nightly : FwChannel.stable;

/// HTTPS strictly to GitHub hosts on standard port 443 with no userInfo.
bool isAllowedGithubUri(Uri u) {
  final h = u.host.toLowerCase();
  final okHost = h == 'api.github.com' || h == 'github.com' || h.endsWith('.githubusercontent.com');
  return u.scheme == 'https' && okHost && (!u.hasPort || u.port == 443) && u.userInfo.isEmpty;
}

class RepoFwError implements Exception {
  const RepoFwError(this.message);
  final String message;
  @override
  String toString() => message;
}

class RepoFwRelease {
  const RepoFwRelease({
    required this.tag,
    required this.repo,
    required this.assetName,
    required this.assetUrl,
    required this.sha256,
    this.size,
    this.build = '',
    this.elf = '',
    this.publishedAt = '',
    this.releaseUrl = '',
    this.appApkUrl,
    this.appApkName,
    this.channel = 'stable',
    this.commit = '',
    this.isPrerelease = false,
  });

  final String tag;
  final String repo;
  final String assetName;
  final Uri assetUrl;
  final String sha256; // lowercase 64-hex SHA-256 required for verification
  final int? size;
  final String build;
  final String elf;
  final String publishedAt;
  final String releaseUrl;
  final Uri? appApkUrl;
  final String? appApkName;
  final String channel;
  final String commit;
  final bool isPrerelease;
}

/// Fetches, verifies (SHA-256 + FwImage.parse), and caches OUI-SPY Lite firmware
/// releases from GitHub (public or private with an optional read-only token).
class RepoFwService {
  RepoFwService({
    http.Client? client,
    Future<Directory> Function()? cacheDir,
    Future<String> Function()? readRepo,
    Future<void> Function(String repo)? writeRepo,
    Future<FwChannel> Function()? readChannel,
    Future<void> Function(FwChannel channel)? writeChannel,
    Future<String> Function()? readToken,
    Future<void> Function(String token)? writeToken,
  }) : _client = client ?? http.Client(),
       _cacheDir = cacheDir ?? _defaultCacheDir,
       _readRepo = readRepo ?? _defaultReadRepo,
       _writeRepo = writeRepo ?? _defaultWriteRepo,
       _readChannel = readChannel ?? _defaultReadChannel,
       _writeChannel = writeChannel ?? _defaultWriteChannel,
       _readToken = readToken ?? _defaultReadToken,
       _writeToken = writeToken ?? _defaultWriteToken;

  static final I = RepoFwService();

  final http.Client _client;
  final Future<Directory> Function() _cacheDir;
  final Future<String> Function() _readRepo;
  final Future<void> Function(String repo) _writeRepo;
  final Future<FwChannel> Function() _readChannel;
  final Future<void> Function(FwChannel channel) _writeChannel;
  final Future<String> Function() _readToken;
  final Future<void> Function(String token) _writeToken;

  static Future<Directory> _defaultCacheDir() async =>
      Directory('${(await getApplicationSupportDirectory()).path}/repo_fw');

  static Future<String> _defaultReadRepo() async {
    final p = await SharedPreferences.getInstance();
    final v = (p.getString(liteRepoPrefKey) ?? '').trim();
    return _repoPat.hasMatch(v) ? v : liteDefaultRepo;
  }

  static Future<void> _defaultWriteRepo(String repo) async {
    final p = await SharedPreferences.getInstance();
    await p.setString(liteRepoPrefKey, repo);
  }

  static Future<FwChannel> _defaultReadChannel() async {
    try {
      final p = await SharedPreferences.getInstance();
      return FwChannel.fromWire(p.getString(liteChannelPrefKey)) ?? defaultFwChannel;
    } catch (_) {
      return defaultFwChannel;
    }
  }

  static Future<void> _defaultWriteChannel(FwChannel channel) async {
    final p = await SharedPreferences.getInstance();
    await p.setString(liteChannelPrefKey, channel.wire);
  }

  static Future<String> _defaultReadToken() async =>
      ((await Secrets.get(Secrets.store, liteTokenSecretKey)) ?? '').trim();

  static Future<void> _defaultWriteToken(String token) async {
    final clean = token.trim();
    await Secrets.put(Secrets.store, liteTokenSecretKey, clean);
  }

  static String formatCachedTag(Map<String, dynamic> meta) {
    final tag = '${meta['tag'] ?? ''}'.trim();
    final commit = '${meta['commit'] ?? ''}'.trim();
    if (tag.isEmpty) return '';
    if (tag == 'nightly' && _commitPat.hasMatch(commit)) {
      final short = commit.length > 7 ? commit.substring(0, 7) : commit;
      return '$tag ($short)';
    }
    return tag;
  }

  Future<String> getRepo() async {
    final r = (await _readRepo()).trim();
    return _repoPat.hasMatch(r) ? r : liteDefaultRepo;
  }

  Future<void> setRepo(String repo) async {
    final clean = repo.trim();
    if (!_repoPat.hasMatch(clean)) {
      throw RepoFwError('Invalid repository "$clean" — use owner/repo');
    }
    final prev = await getRepo();
    await _writeRepo(clean);
    if (clean != prev) {
      await _writeToken('');
    }
  }

  Future<FwChannel> getChannel() => _readChannel();

  Future<void> setChannel(FwChannel channel) => _writeChannel(channel);

  Future<String> getToken() async => (await _readToken()).trim();

  Future<void> setToken(String token) async => _writeToken(token.trim());

  /// Sends a GET request following up to 5 HTTPS redirects strictly on GitHub hosts.
  /// Authorization header is ONLY sent on hop 0 to api.github.com and never forwarded to redirects.
  Future<http.StreamedResponse> _sendGithubGet(
    Uri uri, {
    required String token,
    String accept = '*/*',
    Duration timeout = const Duration(seconds: 30),
  }) async {
    var cur = uri;
    for (var hop = 0; hop < 6; hop++) {
      if (!isAllowedGithubUri(cur)) {
        throw RepoFwError('Blocked non-GitHub URL host: ${cur.host}');
      }
      final req = http.Request('GET', cur)..followRedirects = false;
      req.headers['Accept'] = accept;
      req.headers['User-Agent'] = 'OUI-SPY-Lite/$appVersion${isNightlyBuild ? '-nightly' : ''}';
      if (hop == 0 && token.isNotEmpty && cur.host.toLowerCase() == 'api.github.com') {
        req.headers['Authorization'] = 'Bearer $token';
      }
      final res = await _client.send(req).timeout(timeout);
      if (res.statusCode >= 300 && res.statusCode < 400) {
        final loc = res.headers['location'];
        await res.stream.drain<void>();
        if (loc == null || loc.isEmpty) {
          throw RepoFwError('Redirect missing Location header from ${cur.host}');
        }
        cur = cur.resolve(loc);
        continue;
      }
      return res;
    }
    throw const RepoFwError('Too many redirects from GitHub');
  }

  Future<Uint8List> _readBytesCapped(http.StreamedResponse res, int maxBytes) async {
    final out = BytesBuilder(copy: false);
    await for (final chunk in res.stream.timeout(const Duration(seconds: 30))) {
      if (out.length + chunk.length > maxBytes) {
        throw RepoFwError('Response exceeded ${maxBytes ~/ 1024} KB safety cap');
      }
      out.add(chunk);
    }
    return out.takeBytes();
  }

  Future<RepoFwRelease?> checkLatest({FwChannel? channel, bool includePrereleases = false}) async {
    final ch = channel ?? await getChannel();
    final repo = await getRepo();
    final token = await getToken();
    final isNightly = ch == FwChannel.nightly;
    final apiUri = Uri.https(
      'api.github.com',
      isNightly ? '/repos/$repo/releases/tags/nightly' : '/repos/$repo/releases/latest',
    );
    final res = await _sendGithubGet(apiUri, token: token, accept: 'application/vnd.github+json');

    if (res.statusCode == 200) {
      final raw = await _readBytesCapped(res, _maxManifestBytes * 4);
      final obj = jsonDecode(utf8.decode(raw));
      if (obj is! Map) throw const RepoFwError('Unreadable release JSON from GitHub');
      return _parseReleaseJson(obj.cast<String, dynamic>(), repo: repo, token: token, fallbackChannel: ch.wire);
    }

    await res.stream.drain<void>();

    // Unauthenticated API rate limit fallback: direct release manifest download URL.
    if ((res.statusCode == 403 || res.statusCode == 429) && token.isEmpty) {
      return _checkDirectSite(
        repo,
        manifestPath: isNightly
            ? '/$repo/releases/download/nightly/firmware-manifest.json'
            : '/$repo/releases/latest/download/firmware-manifest.json',
        fallbackChannel: ch.wire,
      );
    }

    if (res.statusCode == 404) {
      final listUri = Uri.https(
        'api.github.com',
        '/repos/$repo/releases',
        {'per_page': isNightly ? '15' : '10'},
      );
      final lr = await _sendGithubGet(listUri, token: token, accept: 'application/vnd.github+json');
      if (lr.statusCode == 200) {
        final raw = await _readBytesCapped(lr, _maxManifestBytes * 8);
        final list = jsonDecode(utf8.decode(raw));
        if (list is List) {
          for (final item in list) {
            if (item is! Map) continue;
            if (item['draft'] == true) continue;
            if (isNightly) {
              if (item['prerelease'] != true) continue;
            } else {
              if (item['prerelease'] == true && !includePrereleases) continue;
            }
            final parsed = await _parseReleaseJson(
              item.cast<String, dynamic>(),
              repo: repo,
              token: token,
              fallbackChannel: ch.wire,
            );
            if (parsed != null) return parsed;
          }
          return null;
        }
      } else {
        await lr.stream.drain<void>();
      }
      if (token.isEmpty) {
        throw RepoFwError('Repository not found or private. If $repo is private, add a read-only GitHub token in Board Firmware → Configure.');
      }
      throw RepoFwError('No release found in $repo (check token repo access)');
    }

    if (res.statusCode == 401) {
      throw const RepoFwError('GitHub token was rejected (HTTP 401). Update or clear it in Board Firmware → Configure.');
    }

    throw RepoFwError('GitHub returned HTTP ${res.statusCode}');
  }

  Future<RepoFwRelease?> _checkDirectSite(
    String repo, {
    required String manifestPath,
    required String fallbackChannel,
  }) async {
    final uri = Uri.https('github.com', manifestPath);
    final res = await _sendGithubGet(uri, token: '');
    if (res.statusCode != 200) {
      await res.stream.drain<void>();
      if (res.statusCode == 404) return null;
      throw RepoFwError('GitHub rate-limited and site fallback returned HTTP ${res.statusCode}');
    }
    final raw = await _readBytesCapped(res, _maxManifestBytes);
    final j = (jsonDecode(utf8.decode(raw)) as Map).cast<String, dynamic>();
    final tag = '${j['tag'] ?? ''}'.trim();
    final file = '${j['file'] ?? 'ouispyblue-lite.bin'}'.trim();
    final sha = '${j['sha256'] ?? ''}'.trim().toLowerCase();
    bool badSeg(String s) => s.isEmpty || s.contains('/') || s.contains(r'\') || s.contains('..');
    if (!_shaPat.hasMatch(sha) || badSeg(tag) || badSeg(file)) {
      throw const RepoFwError('firmware-manifest.json has an invalid tag, file, or sha256');
    }
    final ch = FwChannel.fromWire('${j['channel'] ?? ''}')?.wire ?? fallbackChannel;
    final rawCommit = '${j['commit'] ?? ''}'.trim();
    final commit = _commitPat.hasMatch(rawCommit) ? rawCommit : '';
    return RepoFwRelease(
      tag: tag,
      repo: repo,
      assetName: file,
      assetUrl: Uri.https('github.com', '/$repo/releases/download/$tag/$file'),
      sha256: sha,
      size: (j['size'] as num?)?.toInt(),
      build: '${j['build'] ?? ''}',
      elf: '${j['elf'] ?? ''}',
      releaseUrl: 'https://github.com/$repo/releases/tag/$tag',
      channel: ch,
      commit: commit,
      isPrerelease: ch == 'nightly',
    );
  }

  Future<RepoFwRelease?> _parseReleaseJson(
    Map<String, dynamic> rel, {
    required String repo,
    required String token,
    String fallbackChannel = 'stable',
  }) async {
    final tag = '${rel['tag_name'] ?? ''}'.trim();
    final publishedAt = '${rel['published_at'] ?? ''}'.trim();
    final releaseUrl = '${rel['html_url'] ?? 'https://github.com/$repo/releases/tag/$tag'}';
    final isPrerelease = rel['prerelease'] == true;
    final rawAssets = rel['assets'];
    if (rawAssets is! List) return null;

    Map<String, dynamic>? fwAsset;
    Map<String, dynamic>? manifestAsset;
    Map<String, dynamic>? sumsAsset;
    Map<String, dynamic>? apkAsset;

    Uri? assetUriOf(Map<String, dynamic> a) {
      final rawUrl = token.isNotEmpty ? a['url'] : a['browser_download_url'];
      final u = Uri.tryParse('${rawUrl ?? ''}');
      return (u != null && isAllowedGithubUri(u)) ? u : null;
    }

    for (final entry in rawAssets) {
      if (entry is! Map) continue;
      final a = entry.cast<String, dynamic>();
      final name = '${a['name'] ?? ''}';
      if (name == 'firmware-manifest.json') {
        manifestAsset = a;
      } else if (name == 'SHA256SUMS.txt') {
        sumsAsset = a;
      } else if (name == 'ouispyblue-lite.bin' || name == 'ouispyblue.bin') {
        fwAsset ??= a;
        if (name == 'ouispyblue-lite.bin') fwAsset = a;
      } else if (name.endsWith('-arm64.apk') || name.endsWith('.apk')) {
        if (apkAsset == null || name.contains('arm64')) apkAsset = a;
      }
    }

    if (fwAsset == null) return null;
    final fwName = '${fwAsset['name']}';
    final fwUrl = assetUriOf(fwAsset);
    if (fwUrl == null) throw const RepoFwError('Firmware asset URL is not an allowed GitHub HTTPS link');

    String sha = '';
    int? size = (fwAsset['size'] as num?)?.toInt();
    String build = '';
    String elf = '';
    String channel = isPrerelease ? 'nightly' : fallbackChannel;
    String commit = '';

    if (manifestAsset != null) {
      final mu = assetUriOf(manifestAsset);
      if (mu != null) {
        final mr = await _sendGithubGet(
          mu,
          token: token,
          accept: mu.host == 'api.github.com' ? 'application/octet-stream' : '*/*',
        );
        if (mr.statusCode == 200) {
          final bytes = await _readBytesCapped(mr, _maxManifestBytes);
          final j = (jsonDecode(utf8.decode(bytes)) as Map).cast<String, dynamic>();
          final candidateSha = '${j['sha256'] ?? ''}'.trim().toLowerCase();
          if (_shaPat.hasMatch(candidateSha)) sha = candidateSha;
          size = (j['size'] as num?)?.toInt() ?? size;
          build = '${j['build'] ?? ''}';
          elf = '${j['elf'] ?? ''}';
          channel = FwChannel.fromWire('${j['channel'] ?? ''}')?.wire ?? channel;
          final rawCommit = '${j['commit'] ?? ''}'.trim();
          if (_commitPat.hasMatch(rawCommit)) commit = rawCommit;
        } else {
          await mr.stream.drain<void>();
        }
      }
    }

    if (sha.isEmpty && sumsAsset != null) {
      final su = assetUriOf(sumsAsset);
      if (su != null) {
        final sr = await _sendGithubGet(
          su,
          token: token,
          accept: su.host == 'api.github.com' ? 'application/octet-stream' : '*/*',
        );
        if (sr.statusCode == 200) {
          final text = utf8.decode(await _readBytesCapped(sr, _maxManifestBytes));
          for (final line in LineSplitter.split(text)) {
            final parts = line.trim().split(RegExp(r'\s+'));
            if (parts.length >= 2) {
              final fName = parts[1].replaceFirst(RegExp(r'^\*'), '');
              if (fName == fwName && _shaPat.hasMatch(parts[0].toLowerCase())) {
                sha = parts[0].toLowerCase();
                break;
              }
            }
          }
        } else {
          await sr.stream.drain<void>();
        }
      }
    }

    if (sha.isEmpty) {
      throw RepoFwError('Release $tag has no firmware-manifest.json or matching SHA256SUMS.txt entry (refusing unverified firmware)');
    }

    return RepoFwRelease(
      tag: tag,
      repo: repo,
      assetName: fwName,
      assetUrl: fwUrl,
      sha256: sha,
      size: size,
      build: build,
      elf: elf,
      publishedAt: publishedAt,
      releaseUrl: releaseUrl,
      appApkUrl: apkAsset == null ? null : assetUriOf(apkAsset),
      appApkName: apkAsset == null ? null : '${apkAsset['name']}',
      channel: channel,
      commit: commit,
      isPrerelease: isPrerelease,
    );
  }

  Future<FwImage> downloadAndVerify(
    RepoFwRelease rel, {
    void Function(int got, int total)? onProgress,
  }) async {
    final token = await getToken();
    final dir = await _cacheDir();
    await dir.create(recursive: true);
    final partFile = File('${dir.path}/ouispyblue-repo.bin.part');
    final finalFile = File('${dir.path}/ouispyblue-repo.bin');
    final metaFile = File('${dir.path}/repo-meta.json');

    try {
      final res = await _sendGithubGet(
        rel.assetUrl,
        token: token,
        accept: rel.assetUrl.host == 'api.github.com' ? 'application/octet-stream' : '*/*',
        timeout: const Duration(seconds: 60),
      );
      if (res.statusCode != 200) {
        await res.stream.drain<void>();
        throw RepoFwError('Download failed with HTTP ${res.statusCode}');
      }
      final total = rel.size ?? res.contentLength ?? 0;
      final sink = partFile.openWrite();
      var got = 0;
      try {
        await for (final chunk in res.stream.timeout(const Duration(seconds: 30))) {
          got += chunk.length;
          if (got > _maxFirmwareBytes) {
            throw const RepoFwError('Firmware download exceeded 4 MB safety limit');
          }
          sink.add(chunk);
          onProgress?.call(got, total);
        }
        await sink.flush();
      } finally {
        await sink.close();
      }

      final bytes = await partFile.readAsBytes();
      if (rel.size != null && bytes.length != rel.size) {
        throw RepoFwError('Size mismatch: expected ${rel.size} bytes, got ${bytes.length}');
      }
      final actualSha = sha256.convert(bytes).toString().toLowerCase();
      if (actualSha != rel.sha256.toLowerCase()) {
        throw RepoFwError('SHA-256 mismatch: expected ${rel.sha256.substring(0, 12)}..., got ${actualSha.substring(0, 12)}...');
      }

      final img = FwImage.parse(bytes, name: rel.assetName);
      if (img.chip != chipEsp32s3 || img.kind != ouispyBlueKind) {
        throw RepoFwError('Unexpected image: chip=${img.chip} kind=${img.kind} (expected ESP32-S3 ouispyblue)');
      }

      await partFile.rename(finalFile.path);
      final meta = <String, dynamic>{
        'tag': rel.tag,
        'repo': rel.repo,
        'file': rel.assetName,
        'size': img.size,
        'sha256': img.sha256,
        'build': img.build,
        'elf': img.elf,
        'channel': rel.channel,
        if (rel.commit.isNotEmpty) 'commit': rel.commit,
        'fetchedAt': DateTime.now().toUtc().toIso8601String(),
      };
      await writeWhole(metaFile, '${jsonEncode(meta)}\n');
      return img;
    } catch (_) {
      if (await partFile.exists()) {
        try {
          await partFile.delete();
        } catch (_) {}
      }
      rethrow;
    }
  }

  Future<({FwImage img, Map<String, dynamic> meta})?> loadCached() async {
    try {
      final dir = await _cacheDir();
      final bin = File('${dir.path}/ouispyblue-repo.bin');
      final metaFile = File('${dir.path}/repo-meta.json');
      if (!await bin.exists() || !await metaFile.exists()) return null;
      final meta = (jsonDecode(await metaFile.readAsString()) as Map).cast<String, dynamic>();
      final bytes = await bin.readAsBytes();
      final img = FwImage.parse(bytes, name: '${meta['file'] ?? 'ouispyblue-lite.bin'}');
      final expectedSha = '${meta['sha256'] ?? ''}'.trim().toLowerCase();
      if (!_shaPat.hasMatch(expectedSha) || img.sha256.toLowerCase() != expectedSha) return null;
      if (img.chip != chipEsp32s3 || img.kind != ouispyBlueKind) return null;
      return (img: img, meta: meta);
    } catch (_) {
      return null;
    }
  }

  Future<void> clearCache() async {
    try {
      final dir = await _cacheDir();
      for (final name in const ['ouispyblue-repo.bin', 'ouispyblue-repo.bin.part', 'repo-meta.json']) {
        final f = File('${dir.path}/$name');
        if (await f.exists()) await f.delete();
      }
    } catch (_) {}
  }
}
