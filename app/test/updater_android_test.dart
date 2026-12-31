// Android's update path (updater.dart androidInstall), every check before the next and none
// skipped (a security review, 2026-11-25: the ota_update plugin it replaces could be driven past
// its own checksum, and skipped it when given none):
//   - a release whose APK has no sha256 in the signed manifest is refused, nothing downloaded;
//   - the app downloads the APK itself and a download that does not match its signed sha256
//     never reaches the installer;
//   - a checked APK goes to the installer (ApkInstaller.kt), which takes this app only, signed
//     with this app's key; a release of anything else (the TAK plugin's, gone 2026-11-25) is
//     refused before anything is fetched; the installer's refusal is said and the APK deleted;
//   - a checked APK is kept until it is installed: the installer closed, its permission still to
//     give or the app left, it is not downloaded again, its sha256 checked again all the same;
//   - a download that breaks off goes on by itself, and the installer waits for the app in front.
import 'dart:io';

import 'package:flutter_test/flutter_test.dart';
import 'package:ouispy_mesh/data/app_front.dart';
import 'package:ouispy_mesh/data/release_manifest.dart';
import 'package:ouispy_mesh/data/update_source.dart';
import 'package:ouispy_mesh/data/updater.dart';
import 'package:shared_preferences/shared_preferences.dart';

const _sum = '039058c6f2c0cb492c533b0a4d14ef77cc0f78abccced5287d84a1a2011cfb81'; // of the bytes 1 2 3

FoundRelease _app({String sum = _sum}) =>
    FoundRelease(ReleaseManifest(app: appId, version: '0.2.999', build: 99999, channel: publicRepo, files: [ReleaseFile('oui-spy-recon-0.2.999.apk', 3, sum)]), {});

FoundRelease _plugin() => FoundRelease(
  ReleaseManifest(app: takPluginId, version: '0.1.2', build: 1, channel: publicRepo, files: [ReleaseFile('oui-spy-tak-plugin-0.1.2.apk', 3, _sum)]),
  {},
);

/// A source whose download writes the file (it matched its signed sha256) or refuses it.
class _Source extends UpdateSource {
  _Source({this.refuse, this.breaks = 0}) : super(publicRepo);
  final String? refuse;
  int breaks; // downloads that stop after a byte more
  int downloads = 0;
  @override
  Future<File> download(FoundRelease rel, ReleaseFile f, File into, {void Function(int got, int size)? progress, bool goOn = false}) async {
    downloads++;
    if (refuse != null) throw ReleaseRefused(refuse!);
    if (breaks-- > 0) {
      final has = await into.exists() ? await into.readAsBytes() : const <int>[];
      if (has.length < 2) await into.writeAsBytes([...has, has.length + 1]);
      throw const SourceError('the download stopped');
    }
    await into.writeAsBytes([1, 2, 3]);
    progress?.call(3, 3);
    return into;
  }
}

void main() {
  late Directory dir;
  late List<String> said;
  late List<String> installs;
  late Updater u;

  setUp(() async {
    SharedPreferences.setMockInitialValues({});
    dir = await Directory.systemTemp.createTemp('updates-test');
    said = [];
    installs = [];
    u = Updater.I..again = Duration.zero;
    AppFront.I.value = true;
  });
  tearDown(() {
    AppFront.I.value = true;
    return dir.delete(recursive: true);
  });

  void installer(String? answer) => u.apkInstaller = (path) async {
    installs.add(path);
    return answer;
  };

  test('a release whose APK has no sha256 is refused before anything is downloaded', () async {
    final s = _Source();
    u.source = s;
    installer(null);
    for (final sum in ['', 'not-a-digest', _sum.substring(1)]) {
      await u.androidInstall(_app(sum: sum), said.add, into: dir);
    }
    expect(said, List.filled(3, 'refused: the release gives its APK no sha256'));
    expect(s.downloads, 0);
    expect(installs, isEmpty);
  });

  test('a download that does not match its signed sha256 never reaches the installer', () async {
    u.source = _Source(refuse: 'oui-spy-recon-0.2.999.apk does not match its signed sha256');
    installer(null);
    await u.androidInstall(_app(), said.add, into: dir);
    expect(said.last, 'refused: oui-spy-recon-0.2.999.apk does not match its signed sha256');
    expect(said, isNot(contains('checking the APK')));
    expect(installs, isEmpty);
    expect(dir.listSync(), isEmpty, reason: 'nothing left behind');
  });

  test("a checked APK goes to the installer, this app's only; another app's release is refused before anything is fetched", () async {
    final s = _Source();
    u.source = s;
    installer(null);
    await u.androidInstall(_app(), said.add, into: dir);
    expect(said, ['downloading 0%', 'downloading 100%', 'checking the APK', 'downloaded: tap to open the installer again']);
    expect(File(installs.single).existsSync(), isTrue, reason: 'the installer reads it now');
    // the TAK plugin went (2026-11-25): its release, or any not this app's, is never installed
    said.clear();
    await u.install(_plugin(), say: said.add);
    expect(said, ['refused: $takPluginId is not this app']);
    expect(s.downloads, 1, reason: 'only the app above was downloaded');
    expect(installs, hasLength(1));
  });

  test("the installer's refusal is said and the APK deleted; one waiting on Android's permission stays", () async {
    final s = _Source();
    u.source = s;
    installer("it is not signed with this app's key");
    await u.androidInstall(_app(), said.add, into: dir);
    expect(said.last, "refused: it is not signed with this app's key");
    expect(File(installs.last).existsSync(), isFalse);
    installer('permission');
    await u.androidInstall(_app(), said.add, into: dir);
    expect(said.last, 'allow installs from this app (Android asks once), then tap to install: it is downloaded');
    expect(File(installs.last).existsSync(), isTrue);
    installer(null);
    await u.androidInstall(_app(), said.add, into: dir);
    expect(s.downloads, 2, reason: 'the one deleted and the one kept');
  });

  test('the installer closed or the app left: the download stays and is not fetched again, but checked again', () async {
    final s = _Source();
    u.source = s;
    installer(null);
    await u.androidInstall(_app(), said.add, into: dir);
    said.clear();
    await u.androidInstall(_app(), said.add, into: dir);
    expect(said, ['checking the APK', 'downloaded: tap to open the installer again']);
    expect((s.downloads, installs.length), (1, 2));
    // opened again: the newer version's stays, what is installed by now and anything else goes
    File('${dir.path}/7-$_sum.apk').writeAsBytesSync([1]);
    File('${dir.path}/1797176603249-oui-spy-recon-0.2.999.apk').writeAsBytesSync([1]);
    await Updater.clearInstalled(dir, mine: 8);
    expect([for (final e in dir.listSync()) e.path.split('/').last], ['99999-$_sum.apk']);
    await Updater.clearInstalled(dir, mine: 99999);
    expect(dir.listSync(), isEmpty, reason: 'installed: no APK lingers');
    // changed on the disk meanwhile: never installed, fetched anew
    await u.androidInstall(_app(), said.add, into: dir);
    File(installs.last).writeAsBytesSync([1, 2, 4]);
    await u.androidInstall(_app(), said.add, into: dir);
    expect(s.downloads, 3);
    expect(File(installs.last).readAsBytesSync(), [1, 2, 3]);
  });

  test('a download that breaks off goes on by itself, and one that gets no further says so and keeps what it has', () async {
    final s = _Source(breaks: 2);
    u.source = s;
    installer(null);
    await u.androidInstall(_app(), said.add, into: dir);
    expect(said.last, 'downloaded: tap to open the installer again');
    expect(s.downloads, 3);
    await Updater.clearInstalled(dir, mine: 99999);
    u.source = _Source(breaks: 99);
    await u.androidInstall(_app(), said.add, into: dir);
    expect(said.last, 'the download stopped at 0%: tap to go on');
    expect(File('${dir.path}/99999-$_sum.apk.part').readAsBytesSync(), [1, 2]);
  });

  test('the app left while it downloads: the installer opens when it is in front again', () async {
    u.source = _Source();
    installer(null);
    AppFront.I.value = false;
    final done = u.androidInstall(_app(), said.add, into: dir);
    await Future<void>.delayed(const Duration(milliseconds: 100));
    expect(said.last, 'downloaded: the installer opens when you are back here');
    expect(installs, isEmpty);
    AppFront.I.value = true;
    await done;
    expect(installs, hasLength(1));
  });
}
