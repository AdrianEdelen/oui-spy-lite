// Where updates come from: GitHub releases only, fetched over HTTPS from GitHub's own hosts
// ([githubHosts]) at every step and every redirect, and only releases that carry a manifest
// signed with a release key (release_manifest.dart). Pure Dart (no Flutter), so the release dry
// run (tool/update_check.dart) runs exactly what the app runs.
//
// The public releases repo ([publicRepo]) is read with no token at all. A private one (a test
// channel: a build with --dart-define=UPDATE_REPO=owner/name and --dart-define=GH_TOKEN, a
// read-only token) is read through GitHub's API with it, and the token goes to api.github.com
// and nowhere else (never to where GitHub redirects a download).
import 'dart:async';
import 'dart:convert';
import 'dart:io';
import 'dart:typed_data';

import 'package:http/http.dart' as http;

import 'release_manifest.dart';

/// The public releases repo: where every build looks for updates unless it names another.
const publicRepo = 'colonelpanichacks/oui-spy-recon-app';

/// The hosts an update is fetched from: GitHub's API, its site (release links), and the servers
/// it hands a release file out from, any of githubusercontent.com (release-assets today,
/// objects before it), so its next move does not strand every app that is out there.
bool isGithubHost(String host) => host == 'api.github.com' || host == 'github.com' || host.endsWith('.githubusercontent.com');

/// HTTPS to one of GitHub's hosts ([isGithubHost]), on the standard port.
bool isGithubUri(Uri u) => u.scheme == 'https' && isGithubHost(u.host) && (!u.hasPort || u.port == 443) && u.userInfo.isEmpty;

final _repoName = RegExp(r'^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$');

/// A release found and verified: its signed manifest, and where each of its files is.
class FoundRelease {
  FoundRelease(this.manifest, this.links);
  final ReleaseManifest manifest;

  /// Each file's link, by name: the API's link to the asset (a private repo's, fetched with the
  /// token) or its download link.
  final Map<String, Uri> links;

  String get version => manifest.version;
  int get build => manifest.build;
}

/// GitHub did not answer as it should (no network, an error page): not a refusal.
class SourceError implements Exception {
  const SourceError(this.why);
  final String why;
  @override
  String toString() => why;
}

class UpdateSource {
  UpdateSource(this.repo, {String token = '', http.Client? client}) : token = repo == publicRepo ? '' : token.trim(), _client = client ?? http.Client();

  /// "owner/name".
  final String repo;

  /// Read-only, for a private repo; always empty for the public one.
  final String token;
  final http.Client _client;

  /// The last [newest] found releases for the tag, but none with a file for this build (a
  /// desktop's, before releases carried one).
  bool noFile = false;

  /// The newest release of [app] (by the build in its tag; the TAK plugin's by version), not a
  /// draft, nor a pre-release unless [prereleases], with a file whose name ends [suffix]: its
  /// manifest verified against [keys], for [app], under the release's own tag and naming that
  /// file. Null when there is none. Throws [ReleaseRefused] when the newest one fails a check:
  /// nothing older is offered in its place, since a release that fails is news.
  Future<FoundRelease?> newest({required String app, required String suffix, bool prereleases = false, Map<String, String> keys = releaseKeys}) async {
    noFile = false;
    if (!_repoName.hasMatch(repo)) throw SourceError('"$repo" is no GitHub repo');
    final r = await _send(Uri.https('api.github.com', '/repos/$repo/releases', {'per_page': '50'}), accept: 'application/vnd.github+json');
    if (r.statusCode != 200) {
      await _drop(r);
      // the API's hourly allowance used up (60 an hour for an address without a token): the
      // release marked Latest, by its link on the site
      if ((r.statusCode == 403 || r.statusCode == 429) && token.isEmpty && app == appId) return _latestBySite(app: app, suffix: suffix, keys: keys);
      if (r.statusCode == 404) throw SourceError(token.isEmpty ? 'GitHub shows no $repo' : 'GitHub shows no $repo (is the token still valid?)');
      throw SourceError('GitHub answered ${r.statusCode}');
    }
    final body = await _read(r, max: 8 << 20);
    Object? list;
    try {
      list = jsonDecode(utf8.decode(body));
    } catch (_) {
      throw const SourceError("GitHub's answer was not readable");
    }
    if (list is! List) throw const SourceError("GitHub's answer was not readable");
    (int, String, Map<String, Uri>)? best;
    for (final rel in list) {
      if (rel is! Map || rel['draft'] == true || (rel['prerelease'] == true && !prereleases)) continue;
      final tag = '${rel['tag_name']}';
      final rank = rankOfTag(app, tag);
      if (rank == null) continue;
      final links = <String, Uri>{};
      for (final a in (rel['assets'] is List ? rel['assets'] as List : const [])) {
        if (a is! Map) continue;
        final u = Uri.tryParse('${token.isNotEmpty ? a['url'] : a['browser_download_url']}');
        if (u != null && isGithubUri(u)) links['${a['name']}'] = u;
      }
      if (!links.keys.any((n) => n.endsWith(suffix))) {
        noFile = true;
        continue;
      }
      if (best == null || rank > best.$1) best = (rank, tag, links);
    }
    if (best == null) return null;
    noFile = false;
    final (_, tag, links) = best;
    final at = links[manifestFile];
    if (at == null) throw ReleaseRefused('$tag carries no signed manifest');
    final m = await verifyRelease(await _bytes(at, max: maxManifestBytes), app: app, channel: repo, keys: keys);
    if (m.tag != tag) throw ReleaseRefused('the manifest in $tag is for ${m.tag}');
    final f = m.fileEnding(suffix);
    if (f == null) throw ReleaseRefused('the manifest in $tag does not name its $suffix file');
    if (links[f.name] == null) throw ReleaseRefused('$tag does not carry ${f.name}');
    return FoundRelease(m, links);
  }

  /// The release marked Latest, through the site (no API): its manifest, then its files by the
  /// signed tag.
  Future<FoundRelease?> _latestBySite({required String app, required String suffix, required Map<String, String> keys}) async {
    final r = await _send(Uri.https('github.com', '/$repo/releases/latest/download/$manifestFile'));
    if (r.statusCode != 200) {
      await _drop(r);
      if (r.statusCode == 404) return null;
      throw SourceError('GitHub answered ${r.statusCode}');
    }
    final m = await verifyRelease(await _read(r, max: maxManifestBytes), app: app, channel: repo, keys: keys);
    if (rankOfTag(app, m.tag) == null) throw ReleaseRefused('its manifest has tag ${m.tag}');
    final f = m.fileEnding(suffix);
    if (f == null) {
      noFile = true;
      return null;
    }
    return FoundRelease(m, {for (final x in m.files) x.name: Uri.https('github.com', '/$repo/releases/download/${m.tag}/${x.name}')});
  }

  /// [f] of [rel] downloaded into [into], its size and sha256 checked against the manifest; a
  /// file that does not match is deleted and [ReleaseRefused] thrown. [progress] gets the bytes
  /// so far and the size. [goOn]: what a broken off download left in [into] stays there, and the
  /// next one asks GitHub for the rest only; the whole file is checked all the same.
  Future<File> download(FoundRelease rel, ReleaseFile f, File into, {void Function(int got, int size)? progress, bool goOn = false}) async {
    final at = rel.links[f.name];
    if (at == null) throw ReleaseRefused('the release does not carry ${f.name}');
    var got = goOn && await into.exists() ? await into.length() : 0;
    if (got >= f.size) got = 0;
    final r = await _send(at, from: got);
    if (got > 0 && !(r.statusCode == 206 && (r.headers['content-range'] ?? '').startsWith('bytes $got-'))) {
      got = 0; // it does not give the rest alone: the whole file, from its start
      if (r.statusCode != 200) {
        await _drop(r);
        await into.delete();
        throw const SourceError('the download stopped');
      }
    }
    if (r.statusCode != 200 && got == 0) {
      await _drop(r);
      throw SourceError('the download failed (HTTP ${r.statusCode})');
    }
    final sink = into.openWrite(mode: got > 0 ? FileMode.append : FileMode.write);
    var ok = false;
    var broke = false; // the connection went, nothing wrong with what came
    try {
      await for (final chunk in r.stream.timeout(const Duration(seconds: 60))) {
        got += chunk.length;
        if (got > f.size) throw ReleaseRefused('${f.name} is larger than its signed size');
        sink.add(chunk);
        progress?.call(got, f.size);
      }
      await sink.close();
      if (got < f.size) {
        broke = true;
        throw const SourceError('the download stopped');
      }
      if (got != f.size) throw ReleaseRefused('${f.name} is not its signed size');
      if (await sha256OfFile(into) != f.sha256) throw ReleaseRefused('${f.name} does not match its signed sha256');
      ok = true;
      return into;
    } on TimeoutException {
      broke = true;
      throw const SourceError('the download stopped');
    } on http.ClientException {
      broke = true;
      throw const SourceError('the download stopped');
    } on SocketException {
      broke = true;
      throw const SourceError('the download stopped');
    } finally {
      if (!ok) {
        try {
          await sink.close();
        } catch (_) {}
        if (!(goOn && broke)) {
          try {
            await into.delete();
          } catch (_) {}
        }
      }
    }
  }

  /// A link to [f] that the Android installer can fetch itself, needing no token: the file
  /// server's link GitHub redirects to (short-lived), each hop checked as every other, and the
  /// file behind it of the signed size (asked for its first byte, not fetched). The installer
  /// checks what it downloads against the signed sha256.
  Future<Uri> directUrl(FoundRelease rel, ReleaseFile f) async {
    var u = rel.links[f.name];
    if (u == null) throw ReleaseRefused('the release does not carry ${f.name}');
    for (var hop = 0; hop < 6; hop++) {
      if (!isGithubUri(u!)) throw ReleaseRefused('a link left GitHub (${u.scheme}://${u.host})');
      if (u.host.endsWith('.githubusercontent.com')) {
        final size = await _sizeAt(u);
        if (size != f.size) throw ReleaseRefused('${f.name} on GitHub is not its signed size');
        return u;
      }
      final r = await _sendOnce(u, accept: 'application/octet-stream');
      await _drop(r);
      final loc = r.headers['location'];
      // served straight from a link that needs no token
      if (r.statusCode == 200 && !(token.isNotEmpty && u.host == 'api.github.com')) return u;
      if (!_redirect(r.statusCode) || loc == null) throw SourceError("GitHub didn't hand over the download (HTTP ${r.statusCode})");
      u = u.resolve(loc);
    }
    throw const SourceError('too many redirects');
  }

  Future<List<int>> _bytes(Uri u, {required int max}) async {
    final r = await _send(u, accept: 'application/octet-stream');
    if (r.statusCode != 200) {
      await _drop(r);
      throw SourceError('GitHub answered ${r.statusCode}');
    }
    return _read(r, max: max);
  }

  /// The size of the file at [u] (a file server's), from the answer to a request for its first
  /// byte; null when it does not say.
  Future<int?> _sizeAt(Uri u) async {
    if (!isGithubUri(u)) throw ReleaseRefused('a link left GitHub (${u.scheme}://${u.host})');
    final rq = http.Request('GET', u)
      ..followRedirects = false
      ..headers['Range'] = 'bytes=0-0'
      ..headers['User-Agent'] = 'OUI-SPY-Recon';
    http.StreamedResponse r;
    try {
      r = await _client.send(rq).timeout(const Duration(seconds: 20));
    } catch (_) {
      throw const SourceError('no connection to GitHub');
    }
    await _drop(r);
    final range = RegExp(r'/(\d+)$').firstMatch(r.headers['content-range'] ?? '');
    if (r.statusCode == 206 && range != null) return int.parse(range.group(1)!);
    if (r.statusCode == 200) return r.contentLength;
    throw SourceError("GitHub didn't hand over the download (HTTP ${r.statusCode})");
  }

  static bool _redirect(int code) => const {301, 302, 303, 307, 308}.contains(code);

  /// GET [u], following GitHub's redirects here, not in the client: every hop HTTPS to a GitHub
  /// host, the token sent only to api.github.com. [from]: the file from this byte on.
  Future<http.StreamedResponse> _send(Uri u, {String accept = 'application/octet-stream', int from = 0}) async {
    for (var hop = 0; hop < 6; hop++) {
      final r = await _sendOnce(u, accept: accept, from: from);
      final loc = r.headers['location'];
      if (!_redirect(r.statusCode) || loc == null) return r;
      await _drop(r);
      u = u.resolve(loc);
    }
    throw const SourceError('too many redirects');
  }

  Future<http.StreamedResponse> _sendOnce(Uri u, {required String accept, int from = 0}) async {
    if (!isGithubUri(u)) throw ReleaseRefused('a link left GitHub (${u.scheme}://${u.host})');
    final rq = http.Request('GET', u)
      ..followRedirects = false
      ..headers['Accept'] = accept
      ..headers['User-Agent'] = 'OUI-SPY-Recon';
    if (from > 0) rq.headers['Range'] = 'bytes=$from-';
    if (token.isNotEmpty && u.host == 'api.github.com') rq.headers['Authorization'] = 'Bearer $token';
    try {
      return await _client.send(rq).timeout(const Duration(seconds: 20));
    } on TimeoutException {
      throw const SourceError('GitHub did not answer');
    } on SocketException {
      throw const SourceError('no connection to GitHub');
    } on http.ClientException {
      throw const SourceError('no connection to GitHub');
    } on HandshakeException {
      throw const SourceError("GitHub's certificate was refused");
    }
  }

  /// A response's body, at most [max] bytes.
  static Future<List<int>> _read(http.StreamedResponse r, {required int max}) async {
    final out = BytesBuilder(copy: false);
    await for (final chunk in r.stream.timeout(const Duration(seconds: 30))) {
      out.add(chunk);
      if (out.length > max) throw const SourceError('an answer from GitHub was too large');
    }
    return out.takeBytes();
  }

  static Future<void> _drop(http.StreamedResponse r) async {
    try {
      await r.stream.listen(null).cancel();
    } catch (_) {}
  }
}

/// How new a release is, from its tag: the app's by the build in its tag (mobile-v0.2.230+232),
/// the TAK plugin's by its version (atak-v0.1.1). Null for a tag that is not [app]'s.
int? rankOfTag(String app, String tag) {
  if (app == appId) {
    final m = RegExp(r'^mobile-v\d{1,4}\.\d{1,4}\.\d{1,4}\+(\d{1,9})$').firstMatch(tag);
    return m == null ? null : int.parse(m.group(1)!);
  }
  if (app == takPluginId) {
    final m = RegExp(r'^atak-v(\d{1,4})\.(\d{1,4})\.(\d{1,4})$').firstMatch(tag);
    return m == null ? null : (int.parse(m.group(1)!) * 10000 + int.parse(m.group(2)!)) * 10000 + int.parse(m.group(3)!);
  }
  return null;
}
