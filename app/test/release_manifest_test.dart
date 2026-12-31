// Signed releases (release_manifest.dart): the Ed25519 check agrees with RFC 8032's own test
// vectors (OpenSSL signs the same), a release.json signed with a known key is a release, and
// anything else is refused: one changed byte, another key, a key the app doesn't know, a tag
// that is not the version's, a file name that could leave its folder.
import 'dart:convert';
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/release_manifest.dart';

List<int> _hex(String h) => [for (var i = 0; i < h.length; i += 2) int.parse(h.substring(i, i + 2), radix: 16)];

// RFC 8032 section 7.1, tests 1 to 3: secret key (seed), public key, message, signature
const _rfc = [
  (
    '9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60',
    'd75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a',
    '',
    'e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b',
  ),
  (
    '4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb',
    '3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c',
    '72',
    '92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00',
  ),
  (
    'c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7',
    'fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025',
    'af82',
    '6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a',
  ),
];

// test keys: RFC 8032's published ones, never a release key
final _seedA = _hex(_rfc[0].$1), _seedB = _hex(_rfc[1].$1);
final _keysA = {keyIdOf(_hex(_rfc[0].$2)): base64Encode(_hex(_rfc[0].$2))};

const _sumAbc = 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad'; // sha256("abc")
const _chan = 'colonelpanichacks/oui-spy-recon-app';

ReleaseManifest _m({String app = appId, String version = '0.2.230', int build = 232, String? tag, String channel = _chan, List<ReleaseFile>? files}) => ReleaseManifest(
  app: app,
  version: version,
  build: build,
  tag: tag,
  channel: channel,
  made: '2026-11-24T18:00:00Z',
  files: files ?? const [ReleaseFile('oui-spy-recon-0.2.230.apk', 3, _sumAbc), ReleaseFile('oui-spy-recon-0.2.230-macos.zip', 3, _sumAbc)],
);

/// A release.json as [verifyRelease] reads it.
List<int> _b(String s) => utf8.encode(s);

/// release.json with its JSON fields changed by [edit].
String _edit(String signed, void Function(Map<String, dynamic>) edit) {
  final j = jsonDecode(signed) as Map<String, dynamic>;
  edit(j);
  return jsonEncode(j);
}

Future<String> _refusal(Future<Object?> f) async {
  try {
    await f;
  } on ReleaseRefused catch (e) {
    return e.why;
  }
  return 'not refused';
}

void main() {
  group('Ed25519', () {
    test("verifies RFC 8032's test vectors, and nothing with one bit changed", () async {
      for (final (_, pub, msg, sig) in _rfc) {
        expect(await ed25519Verify(_hex(pub), _hex(msg), _hex(sig)), isTrue);
        final s = _hex(sig)..[5] ^= 1;
        expect(await ed25519Verify(_hex(pub), _hex(msg), s), isFalse, reason: 'signature changed');
        final p = _hex(pub)..[3] ^= 1;
        expect(await ed25519Verify(p, _hex(msg), _hex(sig)), isFalse, reason: 'key changed');
        expect(await ed25519Verify(_hex(pub), [..._hex(msg), 0], _hex(sig)), isFalse, reason: 'message changed');
      }
    });

    test('signs as RFC 8032 does', () async {
      for (final (seed, pub, _, _) in _rfc) {
        expect(base64Decode(await publicKeyOf(_hex(seed))), _hex(pub));
      }
    });

    test('refuses a signature whose S is not reduced (S + L): no second signature for the same message', () async {
      final (_, pub, msg, sig) = _rfc[0];
      final b = _hex(sig);
      var s = BigInt.zero;
      for (var i = 31; i >= 0; i--) {
        s = (s << 8) | BigInt.from(b[32 + i]);
      }
      s += BigInt.two.pow(252) + BigInt.parse('27742317777372353535851937790883648493'); // + L
      for (var i = 0; i < 32; i++) {
        b[32 + i] = ((s >> (8 * i)) & BigInt.from(255)).toInt();
      }
      expect(await ed25519Verify(_hex(pub), _hex(msg), b), isFalse);
    });

    test("refuses what only a comparison of x alone would take (package:cryptography's): RFC 8032's check is also made", () async {
      // made with RFC 8032 test 1's key: R = rB + T (T of order 2), S = -r - kA's scalar; [S]B and
      // R + [k]A then share x, not y (tool: the reference arithmetic of RFC 8032, section 6)
      final (_, pub, _, _) = _rfc[0];
      final msg = utf8.encode('release.json, not signed by its key');
      final sig = _hex(
        'a19642cfc0581b3025c4a64d9cf2376ed0bbcfa122df82dcd9f01a0ff3a7726ffe493cd49d3ad2472379ea7800d78aa0cc3f845883c042c6abe2f352af24c70d',
      );
      expect(ed25519VerifyStrict(_hex(pub), msg, sig), isFalse);
      expect(await ed25519Verify(_hex(pub), msg, sig), isFalse);
    });

    test("RFC 8032's own check on its own: its test vectors, and nothing with one bit changed", () {
      for (final (_, pub, msg, sig) in _rfc) {
        expect(ed25519VerifyStrict(_hex(pub), _hex(msg), _hex(sig)), isTrue);
        expect(ed25519VerifyStrict(_hex(pub), _hex(msg), _hex(sig)..[40] ^= 4), isFalse);
        expect(ed25519VerifyStrict(_hex(pub), [..._hex(msg), 1], _hex(sig)), isFalse);
      }
    });

    test('says false for a key or signature of the wrong length, never throws', () async {
      expect(await ed25519Verify(List.filled(31, 1), [], List.filled(64, 0)), isFalse);
      expect(await ed25519Verify(List.filled(32, 1), [], List.filled(63, 0)), isFalse);
      expect(await ed25519Verify(List.filled(32, 0xff), [], List.filled(64, 0)), isFalse, reason: 'no point at all');
    });
  });

  group('release.json', () {
    test('signed with a known key: the release, every field as signed', () async {
      final m = await verifyRelease(_b(await signRelease(_m(), _seedA)), app: appId, channel: _chan, keys: _keysA);
      expect((m.app, m.version, m.build, m.tag, m.made), (appId, '0.2.230', 232, 'mobile-v0.2.230+232', '2026-11-24T18:00:00Z'));
      expect([for (final f in m.files) (f.name, f.size, f.sha256)], [('oui-spy-recon-0.2.230.apk', 3, _sumAbc), ('oui-spy-recon-0.2.230-macos.zip', 3, _sumAbc)]);
      expect(m.fileEnding('.apk')!.name, 'oui-spy-recon-0.2.230.apk');
      expect(m.fileEnding('-linux-x64.tar.gz'), isNull);
    });

    test('one character of the manifest changed: refused', () async {
      final signed = await signRelease(_m(), _seedA);
      // a hash, a size, the build: each changed by one character
      for (final (from, to) in [(_sumAbc.substring(0, 8), 'ca7816bf'), ('"size":3', '"size":4'), ('"build":232', '"build":233')]) {
        final t = _edit(signed, (j) => j['manifest'] = (j['manifest'] as String).replaceFirst(from, to));
        expect(t, isNot(signed));
        expect(await _refusal(verifyRelease(_b(t), app: appId, channel: _chan, keys: _keysA)), 'its signature does not verify');
      }
    });

    test('signed with another key, even under a known key id: refused', () async {
      final other = await signRelease(_m(), _seedB);
      expect(await _refusal(verifyRelease(_b(other), app: appId, channel: _chan, keys: _keysA)), 'its manifest is signed with a key this app does not know');
      final posing = _edit(other, (j) => j['key'] = _keysA.keys.single);
      expect(await _refusal(verifyRelease(_b(posing), app: appId, channel: _chan, keys: _keysA)), 'its signature does not verify');
    });

    test('a signature moved onto another manifest: refused', () async {
      final a = jsonDecode(await signRelease(_m(), _seedA)) as Map;
      final b = jsonDecode(await signRelease(_m(build: 240, version: '0.2.238'), _seedA)) as Map;
      final swapped = jsonEncode({...a, 'sig': b['sig']});
      expect(await _refusal(verifyRelease(_b(swapped), app: appId, channel: _chan, keys: _keysA)), 'its signature does not verify');
    });

    test('unsigned, unreadable or too large: refused', () async {
      final signed = await signRelease(_m(), _seedA);
      expect(await _refusal(verifyRelease(_b(_edit(signed, (j) => j.remove('sig'))), app: appId, channel: _chan, keys: _keysA)), 'its manifest is not signed');
      expect(await _refusal(verifyRelease(_b(_edit(signed, (j) => j['format'] = 2)), app: appId, channel: _chan, keys: _keysA)), 'its manifest is not signed');
      expect(await _refusal(verifyRelease(_b(_edit(signed, (j) => j['sig'] = '!!')), app: appId, channel: _chan, keys: _keysA)), 'its signature is malformed');
      expect(await _refusal(verifyRelease(_b((jsonDecode(signed) as Map)['manifest'] as String), app: appId, channel: _chan, keys: _keysA)), 'its manifest is not signed');
      expect(await _refusal(verifyRelease(_b('<html>'), app: appId, channel: _chan, keys: _keysA)), 'its manifest is not readable');
      expect(await _refusal(verifyRelease(List.filled(maxManifestBytes + 1, 32), app: appId, channel: _chan, keys: _keysA)), 'its manifest is too large');
      expect(await _refusal(verifyRelease(_b(signed), app: appId, channel: _chan, keys: const {})), 'its manifest is signed with a key this app does not know');
    });

    test("a release for another channel's apps is refused: a test build is never a public update, nor the other way", () async {
      final test = await signRelease(_m(channel: 'colonelpanichacks/oui-spy-recon-development'), _seedA);
      expect(await _refusal(verifyRelease(_b(test), app: appId, channel: _chan, keys: _keysA)), 'it is a release for the apps of colonelpanichacks/oui-spy-recon-development, not of $_chan');
      expect((await verifyRelease(_b(test), app: appId, channel: 'colonelpanichacks/oui-spy-recon-development', keys: _keysA)).build, 232);
      // the channel is signed: changed after signing, the signature fails
      final moved = _edit(await signRelease(_m(), _seedA), (j) => j['manifest'] = (j['manifest'] as String).replaceFirst(_chan, 'colonelpanichacks/oui-spy-recon-development'));
      expect(await _refusal(verifyRelease(_b(moved), app: appId, channel: 'colonelpanichacks/oui-spy-recon-development', keys: _keysA)), 'its signature does not verify');
      expect(await _refusal(verifyRelease(_b(await signRelease(_m(channel: 'no channel'), _seedA)), app: appId, channel: _chan, keys: _keysA)), 'its manifest names no proper channel');
    });

    test("the TAK plugin's release is not the app's, nor the app's the plugin's", () async {
      final plugin = _m(app: takPluginId, version: '0.1.1', build: 2, files: const [ReleaseFile('oui-spy-tak-plugin-0.1.1.apk', 3, _sumAbc)]);
      expect(plugin.tag, 'atak-v0.1.1');
      final signed = await signRelease(plugin, _seedA);
      expect((await verifyRelease(_b(signed), app: takPluginId, channel: _chan, keys: _keysA)).tag, 'atak-v0.1.1');
      expect(await _refusal(verifyRelease(_b(signed), app: appId, channel: _chan, keys: _keysA)), 'its manifest is for $takPluginId, not this');
    });

    test('a signed manifest that breaks its own rules: refused all the same', () async {
      Future<String> why(ReleaseManifest m) async => _refusal(verifyRelease(_b(await signRelease(m, _seedA)), app: appId, channel: _chan, keys: _keysA));
      expect(await why(_m(tag: 'mobile-v9.9.9+999999')), 'its manifest says tag mobile-v9.9.9+999999, not mobile-v0.2.230+232');
      expect(await why(_m(version: '0.2')), 'its manifest has no proper version');
      expect(await why(_m(build: 0)), 'its manifest has no proper version');
      expect(await why(_m(app: 'something-else', tag: 'x')), 'its manifest is for something-else, which this app does not know');
      expect(await why(_m(files: const [])), 'its manifest names no files');
      for (final bad in ['../oui-spy-recon.apk', '.hidden.apk', 'a/b.apk', '', 'x..apk', r'a\b.apk', 'a b.apk']) {
        expect(await why(_m(files: [ReleaseFile(bad, 3, _sumAbc)])), 'its manifest names a file badly', reason: bad);
      }
      expect(await why(_m(files: const [ReleaseFile('a.apk', 3, _sumAbc), ReleaseFile('a.apk', 3, _sumAbc)])), 'its manifest names a.apk twice');
      expect(await why(_m(files: [ReleaseFile('a.apk', 3, _sumAbc.toUpperCase())])), 'its manifest gives a.apk no proper sha256');
      expect(await why(_m(files: const [ReleaseFile('a.apk', 3, 'abc')])), 'its manifest gives a.apk no proper sha256');
      expect(await why(_m(files: const [ReleaseFile('a.apk', -1, _sumAbc)])), 'its manifest gives a.apk no proper size');
    });

    test('what is signed is the manifest text exactly as it is read back', () async {
      final signed = jsonDecode(await signRelease(_m(), _seedA)) as Map;
      expect(signed.keys, ['format', 'key', 'sig', 'manifest']);
      expect(signed['manifest'], _m().encode());
      expect(ReleaseManifest.parse(_m().encode()).encode(), _m().encode());
    });
  });

  group('the keys built in', () {
    test('each is 32 bytes under its own id, and none is a test key', () {
      expect(releaseKeys, isNotEmpty, reason: 'with no key built in, no update could ever install');
      for (final MapEntry(key: id, value: pub) in releaseKeys.entries) {
        final b = base64Decode(pub);
        expect(b.length, 32);
        expect(keyIdOf(b), id);
        for (final (_, rfcPub, _, _) in _rfc) {
          expect(b, isNot(_hex(rfcPub)));
        }
      }
    });

    test('the release key and its backup: two keys, each its own', () {
      // a public release needs both (tool/release.sh --public refuses with one), so a lost or
      // exposed key never strands the apps out there; the release key first, the backup second
      expect(releaseKeys.length, 2);
      expect(releaseKeys.values.toSet().length, 2);
      expect(releaseKeys.keys, ['6ad53ce485f65f52', '821ea02daccd2157']);
    });
  });

  test("a file's sha256, read in pieces", () async {
    final d = await Directory.systemTemp.createTemp('rm-test');
    final f = File('${d.path}/abc')..writeAsStringSync('abc');
    expect(await sha256OfFile(f), _sumAbc);
    await d.delete(recursive: true);
  });
}
