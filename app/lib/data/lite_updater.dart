import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:flutter/services.dart';
import 'package:http/http.dart' as http;
import 'package:path_provider/path_provider.dart';

import 'exp_flags.dart';
import 'release_manifest.dart' show sha256OfFile;
import 'repo_firmware.dart' show RepoFwService, isAllowedGithubUri;
import 'updater.dart' show appBuild, appVersion;

const _maxAppManifestBytes = 256 * 1024;
const _maxReleaseJsonBytes = 2 * 1024 * 1024;
const _maxApkBytes = 150 * 1024 * 1024;
const _apkChannel = MethodChannel('ouispy/apk');

final _sha256Re = RegExp(r'^[0-9a-f]{64}$');
final _rcTagRe = RegExp(r'^v\d{4}\.\d{1,2}\.\d{1,2}-rc\.\d+$');
final _cachedApkRe = RegExp(r'^(\d+)-([0-9a-f]{64})\.apk(\.part)?$');

bool _isSafeSegment(String s) =>
    s.isNotEmpty && !s.contains('/') && !s.contains(r'\') && !s.contains('..');

enum AppChannel {
  stable('stable', 'Stable', 'com.ouispy.lite'),
  rc('rc', 'RC', 'com.ouispy.lite.rc'),
  experimental('experimental', 'Experimental', 'com.ouispy.lite.experimental');

  const AppChannel(this.wire, this.label, this.packageId);

  final String wire;
  final String label;
  final String packageId;

  static AppChannel? fromWire(String? raw) => switch (raw?.trim().toLowerCase()) {
    'stable' => AppChannel.stable,
    'rc' => AppChannel.rc,
    'experimental' => AppChannel.experimental,
    _ => null,
  };
}

AppChannel get currentAppChannel =>
    isExperimentalBuild ? AppChannel.experimental : (isRcBuild ? AppChannel.rc : AppChannel.stable);

class AppUpdateError implements Exception {
  const AppUpdateError(this.message);
  final String message;

  @override
  String toString() => message;
}

class InstalledAppInfo {
  const InstalledAppInfo({
    required this.packageName,
    required this.versionName,
    required this.versionCode,
    required this.supportedAbis,
  });

  final String packageName;
  final String versionName;
  final int versionCode;
  final List<String> supportedAbis;

  String get displayVersion {
    final v = versionName.trim().isNotEmpty ? versionName.trim() : appVersion;
    if (isExperimentalBuild && appBuildSha.isNotEmpty && !v.contains(appBuildSha)) {
      return '$v ($appBuildSha)';
    }
    return v;
  }
}

class AppApkAsset {
  const AppApkAsset({
    required this.abi,
    required this.file,
    required this.size,
    required this.sha256,
    required this.versionCode,
  });

  final String abi;
  final String file;
  final int size;
  final String sha256;
  final int versionCode;
}

class AppUpdateManifest {
  const AppUpdateManifest({
    required this.schema,
    required this.app,
    required this.channel,
    required this.tag,
    required this.version,
    required this.build,
    required this.commit,
    required this.builtAt,
    required this.apks,
  });

  final int schema;
  final String app;
  final AppChannel channel;
  final String tag;
  final String version;
  final int build;
  final String commit;
  final String builtAt;
  final Map<String, AppApkAsset> apks;

  static AppUpdateManifest parse(
    Map<String, dynamic> json, {
    required AppChannel expectedChannel,
  }) {
    final schema = (json['schema'] as num?)?.toInt();
    if (schema != 1) {
      throw AppUpdateError('Unsupported app-manifest.json schema ($schema)');
    }
    final app = '${json['app'] ?? ''}'.trim();
    if (app != 'oui-spy-lite') {
      throw AppUpdateError('Unexpected app id in manifest: "$app"');
    }
    final channel = AppChannel.fromWire('${json['channel'] ?? ''}');
    if (channel != expectedChannel) {
      throw AppUpdateError(
        'Manifest channel mismatch: got "${json['channel'] ?? ''}", expected "${expectedChannel.wire}"',
      );
    }
    final tag = '${json['tag'] ?? ''}'.trim();
    if (!_isSafeSegment(tag)) {
      throw const AppUpdateError('Manifest contains an invalid release tag');
    }
    final version = '${json['version'] ?? ''}'.trim();
    if (version.isEmpty) {
      throw const AppUpdateError('Manifest is missing a version string');
    }
    final build = (json['build'] as num?)?.toInt() ?? 0;
    if (build <= 0) {
      throw const AppUpdateError('Manifest is missing a valid build number');
    }
    final rawApks = json['apks'];
    if (rawApks is! Map || rawApks.isEmpty) {
      throw const AppUpdateError('Manifest lists no Android APKs');
    }
    final apks = <String, AppApkAsset>{};
    for (final entry in rawApks.entries) {
      final abi = '${entry.key}'.trim();
      final val = entry.value;
      if (abi.isEmpty || val is! Map) {
        throw AppUpdateError('Invalid APK entry for ABI "$abi"');
      }
      final m = val.cast<String, dynamic>();
      final file = '${m['file'] ?? ''}'.trim();
      if (!_isSafeSegment(file) || !file.endsWith('.apk')) {
        throw AppUpdateError('Invalid APK filename for $abi: "$file"');
      }
      final size = (m['size'] as num?)?.toInt() ?? 0;
      if (size <= 0 || size > _maxApkBytes) {
        throw AppUpdateError('Invalid APK size for $abi ($size bytes)');
      }
      final sha = '${m['sha256'] ?? ''}'.trim().toLowerCase();
      if (!_sha256Re.hasMatch(sha)) {
        throw AppUpdateError('Invalid SHA-256 digest for $abi');
      }
      final vc = (m['versionCode'] as num?)?.toInt() ?? 0;
      if (vc <= 0) {
        throw AppUpdateError('Invalid versionCode for $abi ($vc)');
      }
      apks[abi] = AppApkAsset(
        abi: abi,
        file: file,
        size: size,
        sha256: sha,
        versionCode: vc,
      );
    }
    return AppUpdateManifest(
      schema: schema!,
      app: app,
      channel: channel!,
      tag: tag,
      version: version,
      build: build,
      commit: '${json['commit'] ?? ''}'.trim(),
      builtAt: '${json['builtAt'] ?? ''}'.trim(),
      apks: apks,
    );
  }

  /// Picks the first APK matching [supportedAbis] in preference order, else `'universal'`.
  AppApkAsset? selectApk(List<String> supportedAbis) {
    for (final abi in supportedAbis) {
      final hit = apks[abi.trim()];
      if (hit != null) return hit;
    }
    return apks['universal'];
  }
}

class AppUpdateCandidate {
  const AppUpdateCandidate({
    required this.manifest,
    required this.apk,
    required this.downloadUri,
    required this.releaseUrl,
    required this.repo,
  });

  final AppUpdateManifest manifest;
  final AppApkAsset apk;
  final Uri downloadUri;
  final String releaseUrl;
  final String repo;
}

enum AppInstallStatus { opened, needsPermission, refused }

class AppInstallResult {
  const AppInstallResult({
    required this.status,
    required this.message,
    this.apkPath,
  });

  final AppInstallStatus status;
  final String message;
  final String? apkPath;
}

class AppUpdateCheckResult {
  const AppUpdateCheckResult({
    required this.installed,
    required this.updateAvailable,
    required this.alreadyDownloaded,
    required this.message,
    this.candidate,
  });

  final InstalledAppInfo installed;
  final AppUpdateCandidate? candidate;
  final bool updateAvailable;
  final bool alreadyDownloaded;
  final String message;
}

/// Lean, channel-aware in-app Android APK updater backed by `app-manifest.json`
/// and `ApkInstaller.kt` (`ouispy/apk`).
class LiteAppUpdater {
  LiteAppUpdater({
    http.Client? client,
    AppChannel? channel,
    Future<Directory> Function()? updatesDir,
    Future<String> Function()? readRepo,
    Future<String> Function()? readToken,
    Future<InstalledAppInfo> Function()? readInstalled,
    Future<String?> Function(String path)? installApk,
    bool? isAndroidOverride,
  }) : _client = client ?? http.Client(),
       _channel = channel ?? currentAppChannel,
       _updatesDir = updatesDir ?? _defaultUpdatesDir,
       _readRepo = readRepo ?? RepoFwService.I.getRepo,
       _readToken = readToken ?? RepoFwService.I.getToken,
       _readInstalledOverride = readInstalled,
       _installApk = installApk ?? _defaultInstallApk,
       _isAndroid = isAndroidOverride ?? Platform.isAndroid;

  static final I = LiteAppUpdater();

  final http.Client _client;
  final AppChannel _channel;
  final Future<Directory> Function() _updatesDir;
  final Future<String> Function() _readRepo;
  final Future<String> Function() _readToken;
  final Future<InstalledAppInfo> Function()? _readInstalledOverride;
  final Future<String?> Function(String path) _installApk;
  final bool _isAndroid;

  AppChannel get channel => _channel;

  static Future<Directory> _defaultUpdatesDir() async =>
      Directory('${(await getApplicationSupportDirectory()).path}/updates');

  static Future<String?> _defaultInstallApk(String path) =>
      _apkChannel.invokeMethod<String>('install', {'path': path});

  InstalledAppInfo _fallbackInstalled() => InstalledAppInfo(
    packageName: _channel.packageId,
    versionName: appVersion,
    versionCode: appBuild,
    supportedAbis: const ['arm64-v8a', 'armeabi-v7a'],
  );

  static String _cacheFileName(AppApkAsset apk) => '${apk.versionCode}-${apk.sha256}.apk';

  /// Returns `true` only when [manifest]/[apk] is a strict upgrade over [local].
  /// Blocks downgrades and prevents universal->split same-versionName loops.
  static bool isUpgradeAvailable(
    InstalledAppInfo local,
    AppUpdateManifest manifest,
    AppApkAsset apk,
  ) {
    if (local.versionName.trim().isNotEmpty &&
        manifest.version.trim() == local.versionName.trim()) {
      return false;
    }
    return apk.versionCode > local.versionCode;
  }

  /// Queries installed package metadata from `ApkInstaller.kt` (`ouispy/apk`).
  Future<InstalledAppInfo> readInstalledInfo() async {
    final override = _readInstalledOverride;
    if (override != null) return override();
    if (!_isAndroid) return _fallbackInstalled();
    try {
      final raw = await _apkChannel.invokeMethod<Map<Object?, Object?>>('info');
      if (raw == null) return _fallbackInstalled();
      final pkg = '${raw['packageName'] ?? _channel.packageId}'.trim();
      final ver = '${raw['versionName'] ?? appVersion}'.trim();
      final rawCode = raw['versionCode'];
      final code = rawCode is num ? rawCode.toInt() : appBuild;
      final rawAbis = raw['supportedAbis'];
      final abis = rawAbis is List
          ? rawAbis.map((e) => '$e'.trim()).where((s) => s.isNotEmpty).toList()
          : const ['arm64-v8a', 'armeabi-v7a'];
      return InstalledAppInfo(
        packageName: pkg.isNotEmpty ? pkg : _channel.packageId,
        versionName: ver.isNotEmpty ? ver : appVersion,
        versionCode: code > 0 ? code : appBuild,
        supportedAbis: abis.isNotEmpty ? abis : const ['arm64-v8a', 'armeabi-v7a'],
      );
    } on MissingPluginException {
      return _fallbackInstalled();
    } on PlatformException {
      return _fallbackInstalled();
    }
  }

  /// Sends a GET request following up to 5 HTTPS redirects strictly on GitHub hosts.
  /// Authorization is ONLY sent on hop 0 to `api.github.com` and never forwarded.
  Future<http.StreamedResponse> _sendGithubGet(
    Uri uri, {
    required String token,
    String accept = '*/*',
    Duration timeout = const Duration(seconds: 30),
  }) async {
    var cur = uri;
    for (var hop = 0; hop < 6; hop++) {
      if (!isAllowedGithubUri(cur)) {
        throw AppUpdateError('Blocked non-GitHub URL host: ${cur.host}');
      }
      final req = http.Request('GET', cur)..followRedirects = false;
      req.headers['Accept'] = accept;
      req.headers['User-Agent'] = 'OUI-SPY-Lite/$appVersion-${_channel.wire}';
      if (hop == 0 && token.isNotEmpty && cur.host.toLowerCase() == 'api.github.com') {
        req.headers['Authorization'] = 'Bearer $token';
      }
      final res = await _client.send(req).timeout(timeout);
      if (res.statusCode >= 300 && res.statusCode < 400) {
        final loc = res.headers['location'];
        await res.stream.drain<void>();
        if (loc == null || loc.isEmpty) {
          throw AppUpdateError('Redirect missing Location header from ${cur.host}');
        }
        cur = cur.resolve(loc);
        continue;
      }
      return res;
    }
    throw const AppUpdateError('Too many redirects from GitHub');
  }

  Future<Uint8List> _readBytesCapped(http.StreamedResponse res, int maxBytes) async {
    final out = BytesBuilder(copy: false);
    await for (final chunk in res.stream.timeout(const Duration(seconds: 30))) {
      if (out.length + chunk.length > maxBytes) {
        throw AppUpdateError('Response exceeded ${maxBytes ~/ 1024} KB safety cap');
      }
      out.add(chunk);
    }
    return out.takeBytes();
  }

  Future<AppUpdateCheckResult> checkForUpdate() async {
    final installed = await readInstalledInfo();
    final repo = await _readRepo();
    final token = await _readToken();

    final candidate = await switch (_channel) {
      AppChannel.experimental => _checkSingleRelease(
        repo: repo,
        token: token,
        apiPath: '/repos/$repo/releases/tags/experimental',
        fallbackManifestPath: '/$repo/releases/download/experimental/app-manifest.json',
        installed: installed,
      ),
      AppChannel.stable => _checkSingleRelease(
        repo: repo,
        token: token,
        apiPath: '/repos/$repo/releases/latest',
        fallbackManifestPath: '/$repo/releases/latest/download/app-manifest.json',
        installed: installed,
      ),
      AppChannel.rc => _checkLatestRc(repo: repo, token: token, installed: installed),
    };

    if (candidate == null) {
      return AppUpdateCheckResult(
        installed: installed,
        updateAvailable: false,
        alreadyDownloaded: false,
        message: 'No ${_channel.label} release with app-manifest.json found in $repo.',
      );
    }

    final upgrade = isUpgradeAvailable(installed, candidate.manifest, candidate.apk);
    if (!upgrade) {
      final downgrade = candidate.apk.versionCode < installed.versionCode;
      return AppUpdateCheckResult(
        installed: installed,
        candidate: candidate,
        updateAvailable: false,
        alreadyDownloaded: false,
        message: downgrade
            ? 'Up to date (installed build is newer than ${candidate.manifest.version})'
            : 'Up to date (${installed.displayVersion})',
      );
    }

    final cached = await _isCachedVerified(candidate.apk);
    return AppUpdateCheckResult(
      installed: installed,
      candidate: candidate,
      updateAvailable: true,
      alreadyDownloaded: cached,
      message: cached
          ? 'Update ${candidate.manifest.version} downloaded and ready to install.'
          : 'Update available: ${candidate.manifest.version} (${candidate.apk.abi})',
    );
  }

  Future<AppUpdateCandidate?> _checkSingleRelease({
    required String repo,
    required String token,
    required String apiPath,
    required String fallbackManifestPath,
    required InstalledAppInfo installed,
  }) async {
    final apiUri = Uri.https('api.github.com', apiPath);
    final res = await _sendGithubGet(apiUri, token: token, accept: 'application/vnd.github+json');

    if (res.statusCode == 200) {
      final raw = await _readBytesCapped(res, _maxReleaseJsonBytes);
      final decoded = jsonDecode(utf8.decode(raw));
      if (decoded is! Map) throw const AppUpdateError('Unreadable release JSON from GitHub');
      return _candidateFromReleaseJson(
        decoded.cast<String, dynamic>(),
        repo: repo,
        token: token,
        installed: installed,
      );
    }

    await res.stream.drain<void>();

    if ((res.statusCode == 403 || res.statusCode == 429) && token.isEmpty) {
      return _candidateFromDirectManifest(
        repo: repo,
        manifestPath: fallbackManifestPath,
        installed: installed,
      );
    }
    if (res.statusCode == 404) return null;
    if (res.statusCode == 401) {
      throw const AppUpdateError('GitHub token was rejected (HTTP 401). Update or clear it in Board Firmware.');
    }
    throw AppUpdateError('GitHub returned HTTP ${res.statusCode}');
  }

  Future<AppUpdateCandidate?> _checkLatestRc({
    required String repo,
    required String token,
    required InstalledAppInfo installed,
  }) async {
    final listUri = Uri.https('api.github.com', '/repos/$repo/releases', {'per_page': '20'});
    final res = await _sendGithubGet(listUri, token: token, accept: 'application/vnd.github+json');

    if (res.statusCode != 200) {
      await res.stream.drain<void>();
      if (res.statusCode == 404) return null;
      if (res.statusCode == 401) {
        throw const AppUpdateError('GitHub token was rejected (HTTP 401). Update or clear it in Board Firmware.');
      }
      throw AppUpdateError('GitHub returned HTTP ${res.statusCode}');
    }

    final raw = await _readBytesCapped(res, _maxReleaseJsonBytes);
    final decoded = jsonDecode(utf8.decode(raw));
    if (decoded is! List) throw const AppUpdateError('Unreadable release list from GitHub');

    for (final entry in decoded) {
      if (entry is! Map) continue;
      final rel = entry.cast<String, dynamic>();
      if (rel['draft'] == true || rel['prerelease'] != true) continue;
      final tag = '${rel['tag_name'] ?? ''}'.trim();
      if (!_rcTagRe.hasMatch(tag)) continue;
      final candidate = await _candidateFromReleaseJson(
        rel,
        repo: repo,
        token: token,
        installed: installed,
      );
      if (candidate != null) return candidate;
    }
    return null;
  }

  Future<AppUpdateCandidate?> _candidateFromDirectManifest({
    required String repo,
    required String manifestPath,
    required InstalledAppInfo installed,
  }) async {
    final manifestUri = Uri.https('github.com', manifestPath);
    final res = await _sendGithubGet(manifestUri, token: '');
    if (res.statusCode != 200) {
      await res.stream.drain<void>();
      if (res.statusCode == 404) return null;
      throw AppUpdateError('GitHub rate-limited and direct fallback returned HTTP ${res.statusCode}');
    }
    final raw = await _readBytesCapped(res, _maxAppManifestBytes);
    final decoded = jsonDecode(utf8.decode(raw));
    if (decoded is! Map) throw const AppUpdateError('Unreadable app-manifest.json');
    final manifest = AppUpdateManifest.parse(
      decoded.cast<String, dynamic>(),
      expectedChannel: _channel,
    );
    final apk = manifest.selectApk(installed.supportedAbis);
    if (apk == null) {
      throw AppUpdateError('No compatible APK found in ${manifest.version} manifest');
    }
    final dlUri = Uri.https('github.com', '/$repo/releases/download/${manifest.tag}/${apk.file}');
    if (!isAllowedGithubUri(dlUri)) {
      throw const AppUpdateError('Resolved APK URL is not an allowed GitHub HTTPS link');
    }
    return AppUpdateCandidate(
      manifest: manifest,
      apk: apk,
      downloadUri: dlUri,
      releaseUrl: 'https://github.com/$repo/releases/tag/${manifest.tag}',
      repo: repo,
    );
  }

  Future<AppUpdateCandidate?> _candidateFromReleaseJson(
    Map<String, dynamic> rel, {
    required String repo,
    required String token,
    required InstalledAppInfo installed,
  }) async {
    final rawAssets = rel['assets'];
    if (rawAssets is! List) return null;

    Uri? assetUri(Map<String, dynamic> a) {
      final rawUrl = token.isNotEmpty ? a['url'] : a['browser_download_url'];
      final u = Uri.tryParse('${rawUrl ?? ''}');
      return (u != null && isAllowedGithubUri(u)) ? u : null;
    }

    Map<String, dynamic>? manifestAsset;
    final apkAssets = <String, Map<String, dynamic>>{};
    for (final entry in rawAssets) {
      if (entry is! Map) continue;
      final a = entry.cast<String, dynamic>();
      final name = '${a['name'] ?? ''}'.trim();
      if (name == 'app-manifest.json') {
        manifestAsset = a;
      } else if (name.endsWith('.apk')) {
        apkAssets[name] = a;
      }
    }
    if (manifestAsset == null) return null;

    final manifestUri = assetUri(manifestAsset);
    if (manifestUri == null) {
      throw const AppUpdateError('app-manifest.json URL is not an allowed GitHub HTTPS link');
    }
    final mr = await _sendGithubGet(
      manifestUri,
      token: token,
      accept: manifestUri.host.toLowerCase() == 'api.github.com' ? 'application/octet-stream' : '*/*',
    );
    if (mr.statusCode != 200) {
      await mr.stream.drain<void>();
      throw AppUpdateError('Failed to fetch app-manifest.json (HTTP ${mr.statusCode})');
    }
    final rawManifest = await _readBytesCapped(mr, _maxAppManifestBytes);
    final decoded = jsonDecode(utf8.decode(rawManifest));
    if (decoded is! Map) throw const AppUpdateError('Unreadable app-manifest.json');

    final manifest = AppUpdateManifest.parse(
      decoded.cast<String, dynamic>(),
      expectedChannel: _channel,
    );
    final apk = manifest.selectApk(installed.supportedAbis);
    if (apk == null) {
      throw AppUpdateError('No compatible APK found in ${manifest.version} manifest');
    }
    final assetMap = apkAssets[apk.file];
    if (assetMap == null) {
      throw AppUpdateError('Release is missing APK asset "${apk.file}"');
    }
    final dlUri = assetUri(assetMap);
    if (dlUri == null) {
      throw const AppUpdateError('APK asset URL is not an allowed GitHub HTTPS link');
    }
    final tag = '${rel['tag_name'] ?? manifest.tag}'.trim();
    final releaseUrl = '${rel['html_url'] ?? 'https://github.com/$repo/releases/tag/$tag'}';
    return AppUpdateCandidate(
      manifest: manifest,
      apk: apk,
      downloadUri: dlUri,
      releaseUrl: releaseUrl,
      repo: repo,
    );
  }

  Future<bool> _isCachedVerified(AppApkAsset apk) async {
    try {
      final dir = await _updatesDir();
      final f = File('${dir.path}/${_cacheFileName(apk)}');
      return await f.exists() &&
          await f.length() == apk.size &&
          await sha256OfFile(f) == apk.sha256;
    } catch (_) {
      return false;
    }
  }

  Future<void> _pruneOldApks(Directory dir, {required String keepName}) async {
    if (!await dir.exists()) return;
    await for (final entity in dir.list()) {
      final name = entity.uri.pathSegments.isNotEmpty
          ? entity.uri.pathSegments.last
          : entity.path.split(Platform.pathSeparator).last;
      if (entity is File && (name == keepName || name == '$keepName.part')) continue;
      if (_cachedApkRe.hasMatch(name)) {
        try {
          await entity.delete();
        } catch (_) {}
      }
    }
  }

  /// Downloads (or reuses cached verified APK), validates exact byte size and SHA-256,
  /// and hands the APK to `ApkInstaller.kt` (`ouispy/apk`).
  Future<AppInstallResult> downloadAndInstall(
    AppUpdateCandidate candidate, {
    void Function(int got, int total)? onProgress,
  }) async {
    if (!_isAndroid) {
      return const AppInstallResult(
        status: AppInstallStatus.refused,
        message: 'In-app APK updates are supported on Android only.',
      );
    }
    if (candidate.manifest.channel != _channel) {
      return AppInstallResult(
        status: AppInstallStatus.refused,
        message:
            'Channel mismatch: refusing ${candidate.manifest.channel.label} build on ${_channel.label}.',
      );
    }
    final installed = await readInstalledInfo();
    if (!isUpgradeAvailable(installed, candidate.manifest, candidate.apk)) {
      return AppInstallResult(
        status: AppInstallStatus.refused,
        message: 'Refusing install: ${candidate.manifest.version} is not newer than ${installed.displayVersion}.',
      );
    }
    if (!isAllowedGithubUri(candidate.downloadUri)) {
      return const AppInstallResult(
        status: AppInstallStatus.refused,
        message: 'Blocked non-GitHub APK download URL.',
      );
    }

    final apk = candidate.apk;
    final dir = await _updatesDir();
    await dir.create(recursive: true);
    final fileName = _cacheFileName(apk);
    await _pruneOldApks(dir, keepName: fileName);

    final apkFile = File('${dir.path}/$fileName');
    final partFile = File('${apkFile.path}.part');

    final alreadyValid = await apkFile.exists() &&
        await apkFile.length() == apk.size &&
        await sha256OfFile(apkFile) == apk.sha256;

    if (!alreadyValid) {
      if (await apkFile.exists()) await apkFile.delete();
      if (await partFile.exists()) await partFile.delete();

      final token = await _readToken();
      final res = await _sendGithubGet(
        candidate.downloadUri,
        token: token,
        accept: candidate.downloadUri.host.toLowerCase() == 'api.github.com'
            ? 'application/octet-stream'
            : '*/*',
        timeout: const Duration(seconds: 60),
      );
      if (res.statusCode != 200) {
        await res.stream.drain<void>();
        throw AppUpdateError('APK download failed (HTTP ${res.statusCode})');
      }

      final sink = partFile.openWrite();
      var got = 0;
      try {
        await for (final chunk in res.stream.timeout(const Duration(seconds: 60))) {
          got += chunk.length;
          if (got > _maxApkBytes || got > apk.size) {
            throw const AppUpdateError('Downloaded APK exceeded expected size');
          }
          sink.add(chunk);
          onProgress?.call(got, apk.size);
        }
        await sink.flush();
        await sink.close();
      } catch (_) {
        await sink.close();
        if (await partFile.exists()) await partFile.delete();
        rethrow;
      }

      final actualSize = await partFile.length();
      if (actualSize != apk.size) {
        await partFile.delete();
        throw AppUpdateError('Downloaded APK size mismatch ($actualSize != ${apk.size} bytes)');
      }
      final digest = await sha256OfFile(partFile);
      if (digest != apk.sha256) {
        await partFile.delete();
        throw const AppUpdateError('Downloaded APK failed SHA-256 verification and was deleted');
      }
      await partFile.rename(apkFile.path);
    } else {
      onProgress?.call(apk.size, apk.size);
    }

    final why = await _installApk(apkFile.path);
    if (why == null) {
      return AppInstallResult(
        status: AppInstallStatus.opened,
        message: 'Android installer opened for ${candidate.manifest.version}.',
        apkPath: apkFile.path,
      );
    }
    if (why == 'permission') {
      return AppInstallResult(
        status: AppInstallStatus.needsPermission,
        message: 'Allow installs from this app in Android Settings, then tap Install Update again.',
        apkPath: apkFile.path,
      );
    }
    if (await apkFile.exists()) await apkFile.delete();
    return AppInstallResult(
      status: AppInstallStatus.refused,
      message: 'Install refused: $why',
    );
  }
}
