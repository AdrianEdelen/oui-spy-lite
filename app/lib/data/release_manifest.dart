// Signed releases. Every release carries release.json: a manifest naming what the release is
// (the app it is for, its version, build and tag) and every file in it with its size and sha256,
// signed with a release key (Ed25519). The updater installs nothing that a manifest it has
// verified does not name, at the size and hash it names, and only a build newer than its own
// (updater.dart). GitHub itself is not trusted: whoever could change the releases there still
// can't sign one.
//
// release.json:
//   {"format": 1, "key": "<key id>", "sig": "<Ed25519 signature, base64>", "manifest": "<JSON text>"}
// The signature is over the manifest text's own bytes (UTF-8), so what is checked is exactly
// what is read: no re-encoding on either side. The manifest:
//   {"app": "oui-spy-recon", "version": "0.2.230", "build": 232, "tag": "mobile-v0.2.230+232",
//    "channel": "colonelpanichacks/oui-spy-recon-app", "made": "2026-11-24T18:00:00Z",
//    "files": [{"name": "...", "size": 123, "sha256": "..."}]}
// The channel is the repo the apps in the release look for updates in, and an app takes only a
// release of its own channel: a test build (another repo, a token built in) is never an update for
// the public apps, nor a public build one for a test channel, wherever either is put.
//
// Pure Dart (no Flutter): tool/sign_release.dart signs with this file and checks every manifest
// it writes against [releaseKeys], so no release goes out that the app would refuse.
import 'dart:convert';
import 'dart:io';

import 'package:crypto/crypto.dart' as hash;
import 'package:cryptography/cryptography.dart';
import 'package:cryptography/dart.dart';

/// The manifest's name in every release.
const manifestFile = 'release.json';

/// What a manifest is for: the app, or the TAK plugin.
const appId = 'oui-spy-recon';
const takPluginId = 'oui-spy-tak-plugin';


/// The release keys' public halves (Ed25519, base64), by key id ([keyIdOf]). A manifest signed by
/// any one of them is a release. The first is the release key, kept in the build Mac's Keychain;
/// the second is the backup, kept apart from it (never in the Keychain or a repo), to sign with if
/// the first is ever lost or exposed. A key is retired by a build that leaves it out.
const releaseKeys = <String, String>{
  '6ad53ce485f65f52': 'phdKnWp0AJpsdG6yLKhh1QnRfKKSJhblLxJyaTX2ncg=', // the release key (2026-11-22)
  '821ea02daccd2157': 'ugIS4St2DCwoBcIUkUAr7OKlV1QCe97PIQSIai6KWgA=', // the backup key (2026-11-24)
};

/// The largest manifest read (a release's is about 1 KB).
const maxManifestBytes = 64 * 1024;

/// Why a release was not taken: shown as it is, after "refused: ".
class ReleaseRefused implements Exception {
  const ReleaseRefused(this.why);
  final String why;
  @override
  String toString() => why;
}

/// A key's id: the first 8 bytes of the sha256 of its 32 public bytes, in hex.
String keyIdOf(List<int> publicKey) => hash.sha256.convert(publicKey).toString().substring(0, 16);

/// The tag a release of [app] at [version] and [build] is published under; null for an app this
/// build doesn't know.
String? tagFor(String app, String version, int build) => switch (app) {
  appId => 'mobile-v$version+$build',
  takPluginId => 'atak-v$version',
  _ => null,
};

final _version = RegExp(r'^\d{1,4}\.\d{1,4}\.\d{1,4}$');
final _repoName = RegExp(r'^[A-Za-z0-9_.-]{1,100}/[A-Za-z0-9_.-]{1,100}$');
final _fileName = RegExp(r'^[A-Za-z0-9][A-Za-z0-9._+-]{0,127}$');
final _hex64 = RegExp(r'^[0-9a-f]{64}$');

/// One file a release names.
class ReleaseFile {
  const ReleaseFile(this.name, this.size, this.sha256);
  final String name;
  final int size;

  /// Lower-case hex.
  final String sha256;

  Map<String, Object> toJson() => {'name': name, 'size': size, 'sha256': sha256};
}

/// A release, as its signed manifest names it.
class ReleaseManifest {
  ReleaseManifest({required this.app, required this.version, required this.build, required this.channel, required this.files, String? tag, this.made = ''})
    : tag = tag ?? tagFor(app, version, build) ?? '';
  final String app, version, tag, made;

  /// The repo ("owner/name") the apps in this release look for updates in.
  final String channel;
  final int build;
  final List<ReleaseFile> files;

  /// The file named [name].
  ReleaseFile? file(String name) => files.where((f) => f.name == name).firstOrNull;

  /// The file whose name ends [suffix] (the APK, this desktop's archive).
  ReleaseFile? fileEnding(String suffix) => files.where((f) => f.name.endsWith(suffix)).firstOrNull;

  /// The text that is signed: the fields in this order, no spaces.
  String encode() => jsonEncode({'app': app, 'version': version, 'build': build, 'tag': tag, 'channel': channel, 'made': made, 'files': [for (final f in files) f.toJson()]});

  /// A manifest's text, every field checked: what is not as a release writes it is refused.
  static ReleaseManifest parse(String text) {
    Object? j;
    try {
      j = jsonDecode(text);
    } catch (_) {
      throw const ReleaseRefused('its manifest is not readable');
    }
    if (j is! Map) throw const ReleaseRefused('its manifest is not readable');
    final app = j['app'], version = j['version'], build = j['build'], tag = j['tag'], channel = j['channel'], made = j['made'] ?? '', files = j['files'];
    if (app is! String || version is! String || build is! int || tag is! String || channel is! String || made is! String || files is! List) {
      throw const ReleaseRefused('its manifest is missing a field');
    }
    if (!_repoName.hasMatch(channel)) throw const ReleaseRefused('its manifest names no proper channel');
    if (!_version.hasMatch(version) || build < 1 || build > 999999999) throw const ReleaseRefused('its manifest has no proper version');
    final want = tagFor(app, version, build);
    if (want == null) throw ReleaseRefused('its manifest is for $app, which this app does not know');
    if (tag != want) throw ReleaseRefused('its manifest says tag $tag, not $want');
    if (files.isEmpty || files.length > 32) throw const ReleaseRefused('its manifest names no files');
    final out = <ReleaseFile>[];
    for (final f in files) {
      if (f is! Map) throw const ReleaseRefused('its manifest names a file badly');
      final name = f['name'], size = f['size'], sum = f['sha256'];
      if (name is! String || !_fileName.hasMatch(name) || name.contains('..')) throw const ReleaseRefused('its manifest names a file badly');
      if (size is! int || size < 0 || size > 4 << 30) throw ReleaseRefused('its manifest gives $name no proper size');
      if (sum is! String || !_hex64.hasMatch(sum)) throw ReleaseRefused('its manifest gives $name no proper sha256');
      if (out.any((o) => o.name == name)) throw ReleaseRefused('its manifest names $name twice');
      out.add(ReleaseFile(name, size, sum));
    }
    return ReleaseManifest(app: app, version: version, build: build, tag: tag, channel: channel, made: made, files: out);
  }
}

/// A release.json checked: its signature by one of [keys] over its manifest's bytes, then every
/// field of the manifest, which must be for [app] and its [channel] (the repo the checking app looks
/// for updates in). Throws [ReleaseRefused] saying why it is not a release.
Future<ReleaseManifest> verifyRelease(List<int> bytes, {required String app, required String channel, Map<String, String> keys = releaseKeys}) async {
  if (bytes.length > maxManifestBytes) throw const ReleaseRefused('its manifest is too large');
  Object? env;
  try {
    env = jsonDecode(utf8.decode(bytes));
  } catch (_) {
    throw const ReleaseRefused('its manifest is not readable');
  }
  if (env is! Map || env['format'] != 1 || env['manifest'] is! String || env['key'] is! String || env['sig'] is! String) {
    throw const ReleaseRefused('its manifest is not signed');
  }
  final pubText = keys[env['key']];
  if (pubText == null) throw const ReleaseRefused('its manifest is signed with a key this app does not know');
  final text = env['manifest'] as String;
  List<int> sig, pub;
  try {
    sig = base64Decode(env['sig'] as String);
    pub = base64Decode(pubText);
  } catch (_) {
    throw const ReleaseRefused('its signature is malformed');
  }
  if (sig.length != 64 || pub.length != 32) throw const ReleaseRefused('its signature is malformed');
  if (!await ed25519Verify(pub, utf8.encode(text), sig)) throw const ReleaseRefused('its signature does not verify');
  final m = ReleaseManifest.parse(text);
  if (m.app != app) throw ReleaseRefused('its manifest is for ${m.app}, not this');
  if (m.channel != channel) throw ReleaseRefused('it is a release for the apps of ${m.channel}, not of $channel');
  return m;
}

/// Ed25519 (RFC 8032) in pure Dart, the same on every platform: package:cryptography's check and
/// RFC 8032's own ([ed25519VerifyStrict]), both. The package compares a point by its x alone, so it
/// also takes a signature RFC 8032 refuses (no forgery without the key, but not the standard); the
/// two together take exactly what RFC 8032 takes, and a fault in either can only refuse. False for
/// anything malformed.
Future<bool> ed25519Verify(List<int> publicKey, List<int> message, List<int> signature) async {
  if (publicKey.length != 32 || signature.length != 64) return false;
  try {
    if (!ed25519VerifyStrict(publicKey, message, signature)) return false;
    return await DartEd25519().verify(message, signature: Signature(signature, publicKey: SimplePublicKey(publicKey, type: KeyPairType.ed25519)));
  } catch (_) {
    return false;
  }
}

// RFC 8032 section 6, its reference verification step by step, in extended coordinates.
final _p = (BigInt.one << 255) - BigInt.from(19);
final _l = (BigInt.one << 252) + BigInt.parse('27742317777372353535851937790883648493');
final _d = (BigInt.from(-121665) * _inv(BigInt.from(121666))) % _p;
final _sqrtM1 = BigInt.two.modPow((_p - BigInt.one) ~/ BigInt.from(4), _p);
final _g = () {
  final y = (BigInt.from(4) * _inv(BigInt.from(5))) % _p;
  final x = _recoverX(y, 0)!;
  return [x, y, BigInt.one, (x * y) % _p];
}();

BigInt _inv(BigInt x) => x.modPow(_p - BigInt.two, _p);

List<BigInt> _add(List<BigInt> p, List<BigInt> q) {
  final a = ((p[1] - p[0]) * (q[1] - q[0])) % _p, b = ((p[1] + p[0]) * (q[1] + q[0])) % _p;
  final c = (BigInt.two * p[3] * q[3] * _d) % _p, d = (BigInt.two * p[2] * q[2]) % _p;
  final e = b - a, f = d - c, g = d + c, h = b + a;
  return [(e * f) % _p, (g * h) % _p, (f * g) % _p, (e * h) % _p];
}

List<BigInt> _mul(BigInt s, List<BigInt> p) {
  var q = [BigInt.zero, BigInt.one, BigInt.one, BigInt.zero];
  while (s > BigInt.zero) {
    if (s.isOdd) q = _add(q, p);
    p = _add(p, p);
    s = s >> 1;
  }
  return q;
}

bool _equal(List<BigInt> p, List<BigInt> q) => (p[0] * q[2] - q[0] * p[2]) % _p == BigInt.zero && (p[1] * q[2] - q[1] * p[2]) % _p == BigInt.zero;

BigInt? _recoverX(BigInt y, int sign) {
  if (y >= _p) return null;
  final x2 = ((y * y - BigInt.one) * _inv(_d * y * y + BigInt.one)) % _p;
  if (x2 == BigInt.zero) return sign == 1 ? null : BigInt.zero;
  var x = x2.modPow((_p + BigInt.from(3)) ~/ BigInt.from(8), _p);
  if ((x * x - x2) % _p != BigInt.zero) x = (x * _sqrtM1) % _p;
  if ((x * x - x2) % _p != BigInt.zero) return null;
  if ((x.isOdd ? 1 : 0) != sign) x = _p - x;
  return x;
}

BigInt _le(List<int> b) {
  var n = BigInt.zero;
  for (var i = b.length - 1; i >= 0; i--) {
    n = (n << 8) | BigInt.from(b[i]);
  }
  return n;
}

List<BigInt>? _decompress(List<int> s) {
  var y = _le(s);
  final sign = (y >> 255).toInt();
  y = y & ((BigInt.one << 255) - BigInt.one);
  final x = _recoverX(y, sign);
  return x == null ? null : [x, y, BigInt.one, (x * y) % _p];
}

/// RFC 8032's verification of an Ed25519 signature, exactly: [S]B = R + [k]A, both coordinates.
bool ed25519VerifyStrict(List<int> publicKey, List<int> message, List<int> signature) {
  if (publicKey.length != 32 || signature.length != 64) return false;
  final a = _decompress(publicKey);
  if (a == null) return false;
  final rs = signature.sublist(0, 32);
  final r = _decompress(rs);
  if (r == null) return false;
  final s = _le(signature.sublist(32));
  if (s >= _l) return false;
  final k = _le(hash.sha512.convert([...rs, ...publicKey, ...message]).bytes) % _l;
  return _equal(_mul(s, _g), _add(r, _mul(k, a)));
}

/// release.json for [m], signed with the key whose 32-byte seed is [seed] (tool/sign_release.dart).
Future<String> signRelease(ReleaseManifest m, List<int> seed) async {
  if (seed.length != 32) throw ArgumentError('a seed is 32 bytes');
  final ed = DartEd25519();
  final kp = await ed.newKeyPairFromSeed(seed);
  final pub = await kp.extractPublicKey();
  final text = m.encode();
  final sig = await ed.sign(utf8.encode(text), keyPair: kp);
  return '${const JsonEncoder.withIndent('  ').convert({'format': 1, 'key': keyIdOf(pub.bytes), 'sig': base64Encode(sig.bytes), 'manifest': text})}\n';
}

/// The public half of the key whose seed is [seed], base64.
Future<String> publicKeyOf(List<int> seed) async {
  final kp = await DartEd25519().newKeyPairFromSeed(seed);
  return base64Encode((await kp.extractPublicKey()).bytes);
}

/// A file's sha256 (lower-case hex), read in pieces.
Future<String> sha256OfFile(File f) async => (await hash.sha256.bind(f.openRead()).first).toString();
